#include "acpi_wmi.hpp"
#include <wbemidl.h>
#include <cstdio>
#include <cstring>

namespace checore {

// Inline COM GUIDs so we never statically link wbemuuid/ole32/oleaut32 into the resident daemon
static const GUID kClsidWbemLocator = { 0x4590f811, 0x1d3a, 0x11d0, { 0x89, 0x1f, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24 } };
static const GUID kIidIWbemLocator  = { 0xdc12a687, 0x737f, 0x11cf, { 0x88, 0x4d, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24 } };
static const GUID kIidIWbemClassObj = { 0xdc12a681, 0x737f, 0x11cf, { 0x88, 0x4d, 0x00, 0xaa, 0x00, 0x4b, 0x2e, 0x24 } };

namespace {

struct DynOleApi {
    HMODULE ole32 = nullptr;
    HMODULE oleaut32 = nullptr;

    HRESULT (WINAPI* pCoInitializeEx)(LPVOID, DWORD) = nullptr;
    void    (WINAPI* pCoUninitialize)() = nullptr;
    HRESULT (WINAPI* pCoInitializeSecurity)(PSECURITY_DESCRIPTOR, LONG, SOLE_AUTHENTICATION_SERVICE*, void*, DWORD, DWORD, void*, DWORD, void*) = nullptr;
    HRESULT (WINAPI* pCoCreateInstance)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID*) = nullptr;
    HRESULT (WINAPI* pCoSetProxyBlanket)(IUnknown*, DWORD, DWORD, OLECHAR*, DWORD, DWORD, RPC_AUTH_IDENTITY_HANDLE, DWORD) = nullptr;

    BSTR    (WINAPI* pSysAllocString)(const OLECHAR*) = nullptr;
    void    (WINAPI* pSysFreeString)(BSTR) = nullptr;
    void    (WINAPI* pVariantInit)(VARIANTARG*) = nullptr;
    HRESULT (WINAPI* pVariantClear)(VARIANTARG*) = nullptr;

    bool loaded = false;

    bool EnsureLoaded() {
        if (loaded) return true;
        ole32 = LoadLibraryW(L"ole32.dll");
        oleaut32 = LoadLibraryW(L"oleaut32.dll");
        if (!ole32 || !oleaut32) return false;
        pCoInitializeEx = reinterpret_cast<decltype(pCoInitializeEx)>(reinterpret_cast<void*>(GetProcAddress(ole32, "CoInitializeEx")));
        pCoUninitialize = reinterpret_cast<decltype(pCoUninitialize)>(reinterpret_cast<void*>(GetProcAddress(ole32, "CoUninitialize")));
        pCoInitializeSecurity = reinterpret_cast<decltype(pCoInitializeSecurity)>(reinterpret_cast<void*>(GetProcAddress(ole32, "CoInitializeSecurity")));
        pCoCreateInstance = reinterpret_cast<decltype(pCoCreateInstance)>(reinterpret_cast<void*>(GetProcAddress(ole32, "CoCreateInstance")));
        pCoSetProxyBlanket = reinterpret_cast<decltype(pCoSetProxyBlanket)>(reinterpret_cast<void*>(GetProcAddress(ole32, "CoSetProxyBlanket")));
        pSysAllocString = reinterpret_cast<decltype(pSysAllocString)>(reinterpret_cast<void*>(GetProcAddress(oleaut32, "SysAllocString")));
        pSysFreeString = reinterpret_cast<decltype(pSysFreeString)>(reinterpret_cast<void*>(GetProcAddress(oleaut32, "SysFreeString")));
        pVariantInit = reinterpret_cast<decltype(pVariantInit)>(reinterpret_cast<void*>(GetProcAddress(oleaut32, "VariantInit")));
        pVariantClear = reinterpret_cast<decltype(pVariantClear)>(reinterpret_cast<void*>(GetProcAddress(oleaut32, "VariantClear")));
        loaded = pCoInitializeEx && pCoUninitialize && pCoInitializeSecurity && pCoCreateInstance &&
                 pCoSetProxyBlanket && pSysAllocString && pSysFreeString && pVariantInit && pVariantClear;
        return loaded;
    }
};

DynOleApi& Ole() {
    static DynOleApi api;
    return api;
}

struct ScopedBstr {
    BSTR b = nullptr;
    explicit ScopedBstr(const wchar_t* s) {
        if (s && Ole().pSysAllocString) b = Ole().pSysAllocString(s);
    }
    ~ScopedBstr() { if (b && Ole().pSysFreeString) Ole().pSysFreeString(b); }
    ScopedBstr(const ScopedBstr&) = delete;
    ScopedBstr& operator=(const ScopedBstr&) = delete;
};

struct ScopedVariant {
    VARIANT v;
    ScopedVariant() { if (Ole().pVariantInit) Ole().pVariantInit(&v); else std::memset(&v, 0, sizeof(v)); }
    ~ScopedVariant() { if (Ole().pVariantClear) Ole().pVariantClear(&v); }
    ScopedVariant(const ScopedVariant&) = delete;
    ScopedVariant& operator=(const ScopedVariant&) = delete;
};

template <typename T>
struct ComPtr {
    T* p = nullptr;
    ComPtr() = default;
    explicit ComPtr(T* ptr) : p(ptr) {}
    ~ComPtr() { Reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    void Reset(T* np = nullptr) { if (p) p->Release(); p = np; }
    T* operator->() const { return p; }
    T** Put() { Reset(); return &p; }
    explicit operator bool() const { return p != nullptr; }
};

bool PutUintProp(IWbemClassObject* obj, const wchar_t* name, uint32_t val, bool preferByte) {
    if (!obj) return false;
    ScopedVariant sv;
    if (preferByte) {
        sv.v.vt = VT_UI1;
        sv.v.bVal = (BYTE)(val & 0xFF);
        if (SUCCEEDED(obj->Put(name, 0, &sv.v, 0))) return true;
        Ole().pVariantClear(&sv.v);
    }
    sv.v.vt = VT_I4;
    sv.v.lVal = (LONG)val;
    if (SUCCEEDED(obj->Put(name, 0, &sv.v, 0))) return true;
    Ole().pVariantClear(&sv.v);
    sv.v.vt = VT_UI4;
    sv.v.ulVal = val;
    return SUCCEEDED(obj->Put(name, 0, &sv.v, 0));
}

bool ExtractUint32FromVariant(const VARIANT& v, uint32_t& out) {
    switch (v.vt) {
        case VT_UI1: out = v.bVal; return true;
        case VT_I1:  out = (uint8_t)v.cVal; return true;
        case VT_UI2: out = v.uiVal; return true;
        case VT_I2:  out = (uint16_t)v.iVal; return true;
        case VT_UI4: out = v.ulVal; return true;
        case VT_I4:  out = (uint32_t)v.lVal; return true;
        case VT_UINT: out = v.uintVal; return true;
        case VT_INT:  out = (uint32_t)v.intVal; return true;
        default: return false;
    }
}

bool ExtractRet32(IWbemClassObject* outObj, uint32_t& out) {
    out = 0xFFFFFFFFu;
    if (!outObj) return false;
    ScopedVariant vr;
    if (FAILED(outObj->Get(L"ret", 0, &vr.v, nullptr, nullptr))) return false;
    if (ExtractUint32FromVariant(vr.v, out)) return true;
    if ((vr.v.vt == VT_UNKNOWN || vr.v.vt == VT_DISPATCH) && vr.v.punkVal) {
        ComPtr<IWbemClassObject> nested;
        if (SUCCEEDED(vr.v.punkVal->QueryInterface(kIidIWbemClassObj, (void**)nested.Put())) && nested) {
            ScopedVariant vd;
            if (SUCCEEDED(nested->Get(L"data", 0, &vd.v, nullptr, nullptr)))
                return ExtractUint32FromVariant(vd.v, out);
        }
    }
    return false;
}

} // namespace

// ---- BusLockGuard ----

bool BusLockGuard::Acquire(const wchar_t* name, DWORD timeoutMs, std::string& err) {
    Release();
    err.clear();
    HANDLE m = CreateMutexW(nullptr, FALSE, name);
    if (!m) {
        DWORD le = GetLastError();
        if (le == ERROR_ACCESS_DENIED) err = "无权访问系统硬件总线锁";
        else err = "无法创建/打开系统硬件总线锁";
        return false;
    }
    DWORD wr = WaitForSingleObject(m, timeoutMs);
    if (wr == WAIT_OBJECT_0 || wr == WAIT_ABANDONED) {
        _mutex.Reset(m);
        _owned = true;
        return true;
    }
    CloseHandle(m);
    err = (wr == WAIT_TIMEOUT) ? "等待系统硬件总线锁超时" : "获取系统硬件总线锁失败";
    return false;
}

void BusLockGuard::Release() {
    if (_mutex.Valid()) {
        if (_owned) {
            ReleaseMutex(_mutex.Get());
            _owned = false;
        }
        _mutex.Reset();
    }
}

// ---- AcpiWmiBridge ----

AcpiWmiBridge::~AcpiWmiBridge() {
    std::lock_guard<std::mutex> lk(_lock);
    DisconnectLocked();
    if (_comOwned && Ole().pCoUninitialize) {
        Ole().pCoUninitialize();
        _comOwned = false;
    }
}

bool AcpiWmiBridge::GuardSafeSmbusWriteAddress(uint8_t addr7, std::string& err) {
    char buf[96];
    if (addr7 < 0x08 || addr7 > 0x77) {
        std::snprintf(buf, sizeof(buf), "安全拦截：无效的 7-bit SMBus 地址 0x%02X", addr7);
        err = buf;
        return false;
    }
    if (addr7 >= 0x50 && addr7 <= 0x57) {
        std::snprintf(buf, sizeof(buf), "安全拦截：禁止向 SPD EEPROM 地址 0x%02X 写入", addr7);
        err = buf;
        return false;
    }
    if (addr7 >= 0x48 && addr7 <= 0x4F) {
        std::snprintf(buf, sizeof(buf), "安全拦截：禁止向 DDR5 PMIC 地址 0x%02X 写入", addr7);
        err = buf;
        return false;
    }
    return true;
}

std::string AcpiWmiBridge::LastError() const {
    std::lock_guard<std::mutex> lk(_lock);
    return _lastError;
}

bool AcpiWmiBridge::AcquireIsaLock(BusLockGuard& guard, DWORD timeoutMs, std::string& err) const {
    return guard.Acquire(L"Global\\Access_ISABUS.HTP.Method", timeoutMs, err);
}

bool AcpiWmiBridge::AcquireSmbusLock(BusLockGuard& guard, DWORD timeoutMs, std::string& err) const {
    return guard.Acquire(L"Global\\Access_SMBUS.HTP.Method", timeoutMs, err);
}

void AcpiWmiBridge::DisconnectLocked() {
    if (_gsaClass) { _gsaClass->Release(); _gsaClass = nullptr; }
    if (_svc) { _svc->Release(); _svc = nullptr; }
    _instancePath.clear();
    _available = false;
}

void AcpiWmiBridge::Disconnect() {
    std::lock_guard<std::mutex> lk(_lock);
    DisconnectLocked();
}

bool AcpiWmiBridge::Connect() {
    std::lock_guard<std::mutex> lk(_lock);
    return EnsureConnectedLocked();
}

bool AcpiWmiBridge::EnsureConnectedLocked() {
    if (_available && _svc && _gsaClass && !_instancePath.empty()) return true;
    DisconnectLocked();

    if (!Ole().EnsureLoaded()) {
        _lastError = "无法加载系统 COM/WMI 运行库";
        return false;
    }

    if (!_comOwned) {
        HRESULT hrInit = Ole().pCoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (hrInit == S_OK || hrInit == S_FALSE) _comOwned = true;
        else if (hrInit != RPC_E_CHANGED_MODE) {
            _lastError = "COM 初始化失败";
            return false;
        }
        Ole().pCoInitializeSecurity(nullptr, -1, nullptr, nullptr,
                                    RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE,
                                    nullptr, EOAC_NONE, nullptr);
    }

    ComPtr<IWbemLocator> loc;
    HRESULT hr = Ole().pCoCreateInstance(kClsidWbemLocator, nullptr, CLSCTX_INPROC_SERVER, kIidIWbemLocator, (void**)loc.Put());
    if (FAILED(hr) || !loc) {
        _lastError = "创建 WbemLocator 失败";
        DisconnectLocked();
        return false;
    }

    ScopedBstr ns(L"ROOT\\WMI");
    hr = loc->ConnectServer(ns.b, nullptr, nullptr, nullptr, 0, nullptr, nullptr, &_svc);
    if (FAILED(hr) || !_svc) {
        _lastError = (hr == (HRESULT)WBEM_E_ACCESS_DENIED || hr == E_ACCESSDENIED)
            ? "访问 BIOS ACPI 接口需要管理员权限 (AccessDenied)"
            : "连接 root\\wmi 命名空间失败";
        DisconnectLocked();
        return false;
    }

    Ole().pCoSetProxyBlanket(_svc, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                             RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);

    ScopedBstr clsName(L"GSA1_ACPIMethod");
    hr = _svc->GetObject(clsName.b, 0, nullptr, &_gsaClass, nullptr);
    if (FAILED(hr) || !_gsaClass) {
        _lastError = (hr == (HRESULT)WBEM_E_ACCESS_DENIED)
            ? "访问 BIOS ACPI 接口需要管理员权限 (AccessDenied)"
            : "未找到主板 BIOS ACPI 接口 GSA1_ACPIMethod";
        DisconnectLocked();
        return false;
    }

    ComPtr<IEnumWbemClassObject> enumerator;
    hr = _svc->CreateInstanceEnum(clsName.b, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, enumerator.Put());
    if (FAILED(hr) || !enumerator) {
        _lastError = (hr == (HRESULT)WBEM_E_ACCESS_DENIED)
            ? "访问 BIOS ACPI 接口需要管理员权限 (AccessDenied)"
            : "枚举 GSA1_ACPIMethod 实例失败";
        DisconnectLocked();
        return false;
    }

    ComPtr<IWbemClassObject> inst;
    ULONG returned = 0;
    hr = enumerator->Next(3000, 1, inst.Put(), &returned);
    if (FAILED(hr) || returned == 0 || !inst) {
        _lastError = (hr == (HRESULT)WBEM_E_ACCESS_DENIED)
            ? "访问 BIOS ACPI 接口需要管理员权限 (AccessDenied)"
            : "未找到 GSA1_ACPIMethod 实例";
        DisconnectLocked();
        return false;
    }

    ScopedVariant relPath;
    if (SUCCEEDED(inst->Get(L"__RELPATH", 0, &relPath.v, nullptr, nullptr)) && relPath.v.vt == VT_BSTR && relPath.v.bstrVal) {
        _instancePath = relPath.v.bstrVal;
    } else {
        ScopedVariant instName;
        if (SUCCEEDED(inst->Get(L"InstanceName", 0, &instName.v, nullptr, nullptr)) && instName.v.vt == VT_BSTR && instName.v.bstrVal) {
            std::wstring escaped;
            for (const wchar_t* p = instName.v.bstrVal; *p; ++p) {
                if (*p == L'\\' || *p == L'"') escaped.push_back(L'\\');
                escaped.push_back(*p);
            }
            _instancePath = L"GSA1_ACPIMethod.InstanceName=\"" + escaped + L"\"";
        }
    }

    if (_instancePath.empty()) {
        _lastError = "无法解析 GSA1_ACPIMethod 实例路径";
        DisconnectLocked();
        return false;
    }

    _available = true;
    _lastError.clear();
    return true;
}

template <typename ArgFn>
static bool ExecGsaMethod(IWbemServices* svc, IWbemClassObject* cls, const std::wstring& instPath,
                          const wchar_t* methodName, ArgFn setArgs, ComPtr<IWbemClassObject>& outParams,
                          HRESULT& outHr) {
    outParams.Reset();
    ComPtr<IWbemClassObject> inDef;
    outHr = cls->GetMethod(methodName, 0, inDef.Put(), nullptr);
    if (FAILED(outHr)) return false;

    ComPtr<IWbemClassObject> inInst;
    if (inDef) {
        outHr = inDef->SpawnInstance(0, inInst.Put());
        if (FAILED(outHr)) return false;
        if (!setArgs(inInst.p)) { outHr = E_INVALIDARG; return false; }
    }

    ScopedBstr pathB(instPath.c_str());
    ScopedBstr methB(methodName);
    outHr = svc->ExecMethod(pathB.b, methB.b, 0, nullptr, inInst.p, outParams.Put(), nullptr);
    return SUCCEEDED(outHr);
}

bool AcpiWmiBridge::GetFwVerString(std::string& out, std::string& err) {
    out.clear();
    err.clear();
    std::lock_guard<std::mutex> lk(_lock);
    if (!EnsureConnectedLocked()) { err = _lastError; return false; }
    ComPtr<IWbemClassObject> outObj;
    HRESULT hr = S_OK;
    if (!ExecGsaMethod(_svc, _gsaClass, _instancePath, L"GsaGetFWVerString",
                       [](IWbemClassObject*) { return true; }, outObj, hr)) {
        err = "GsaGetFWVerString 调用失败";
        return false;
    }
    if (outObj) {
        ScopedVariant v;
        if (SUCCEEDED(outObj->Get(L"Value", 0, &v.v, nullptr, nullptr)) && v.v.vt == VT_BSTR && v.v.bstrVal)
            out = WideToUtf8(v.v.bstrVal);
    }
    return true;
}

bool AcpiWmiBridge::ReadLastBootUpTime(std::string& out) {
    out.clear();
    std::lock_guard<std::mutex> lk(_lock);
    if (!EnsureConnectedLocked()) return false;

    ComPtr<IWbemLocator> loc;
    if (FAILED(Ole().pCoCreateInstance(kClsidWbemLocator, nullptr, CLSCTX_INPROC_SERVER, kIidIWbemLocator, (void**)loc.Put())) || !loc)
        return false;

    ScopedBstr ns(L"ROOT\\CIMV2");
    ComPtr<IWbemServices> cim;
    if (FAILED(loc->ConnectServer(ns.b, nullptr, nullptr, nullptr, 0, nullptr, nullptr, cim.Put())) || !cim)
        return false;

    Ole().pCoSetProxyBlanket(cim.p, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                             RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);

    ScopedBstr wql(L"WQL"), q(L"SELECT LastBootUpTime FROM Win32_OperatingSystem");
    ComPtr<IEnumWbemClassObject> en;
    if (FAILED(cim->ExecQuery(wql.b, q.b, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, en.Put())) || !en)
        return false;

    ComPtr<IWbemClassObject> obj;
    ULONG ret = 0;
    if (SUCCEEDED(en->Next(3000, 1, obj.Put(), &ret)) && ret > 0 && obj) {
        ScopedVariant v;
        if (SUCCEEDED(obj->Get(L"LastBootUpTime", 0, &v.v, nullptr, nullptr)) && v.v.vt == VT_BSTR && v.v.bstrVal) {
            out = WideToUtf8(v.v.bstrVal);
            return !out.empty();
        }
    }
    return false;
}

bool AcpiWmiBridge::PioRead8(uint16_t port, uint8_t& outData, std::string& err) {
    outData = 0;
    err.clear();
    std::lock_guard<std::mutex> lk(_lock);
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!EnsureConnectedLocked()) { err = _lastError; return false; }
        ComPtr<IWbemClassObject> outObj;
        HRESULT hr = S_OK;
        bool ok = ExecGsaMethod(_svc, _gsaClass, _instancePath, L"PIORead8",
                                [&](IWbemClassObject* p) { return PutUintProp(p, L"port", port, false); },
                                outObj, hr);
        if (ok && outObj) {
            ScopedVariant v;
            uint32_t raw = 0;
            if (SUCCEEDED(outObj->Get(L"data", 0, &v.v, nullptr, nullptr)) && ExtractUint32FromVariant(v.v, raw)) {
                outData = (uint8_t)(raw & 0xFF);
                return true;
            }
        }
        DisconnectLocked();
    }
    err = "WMI PIORead8 调用失败";
    return false;
}

bool AcpiWmiBridge::PioWrite8(uint16_t port, uint8_t data, std::string& err) {
    err.clear();
    std::lock_guard<std::mutex> lk(_lock);
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!EnsureConnectedLocked()) { err = _lastError; return false; }
        ComPtr<IWbemClassObject> outObj;
        HRESULT hr = S_OK;
        bool ok = ExecGsaMethod(_svc, _gsaClass, _instancePath, L"PIOWrite8",
                                [&](IWbemClassObject* p) {
                                    return PutUintProp(p, L"port", port, false) && PutUintProp(p, L"data", data, true);
                                },
                                outObj, hr);
        if (ok) return true;
        DisconnectLocked();
    }
    err = "WMI PIOWrite8 调用失败";
    return false;
}

bool AcpiWmiBridge::SmbReadByteOk(uint8_t bus, uint8_t addr7, uint8_t cmd, uint8_t& outVal, std::string& err) {
    outVal = 0;
    err.clear();
    if (addr7 < 0x08 || addr7 > 0x77) { err = "无效 SMBus 地址"; return false; }
    uint8_t addr8 = (uint8_t)(addr7 << 1);

    std::lock_guard<std::mutex> lk(_lock);
    if (!EnsureConnectedLocked()) { err = _lastError; return false; }

    ComPtr<IWbemClassObject> outObj;
    HRESULT hr = S_OK;
    bool ok = ExecGsaMethod(_svc, _gsaClass, _instancePath, L"SMBReadByte",
                            [&](IWbemClassObject* p) {
                                return PutUintProp(p, L"bus", bus, true)
                                    && PutUintProp(p, L"addr", addr8, true)
                                    && PutUintProp(p, L"cmd", cmd, true);
                            },
                            outObj, hr);
    if (!ok || !outObj) {
        DisconnectLocked();
        err = "WMI SMBReadByte 失败";
        return false;
    }
    uint32_t raw = 0xFFFFFFFFu;
    if (!ExtractRet32(outObj.p, raw) || raw > 0xFFu) return false;
    outVal = (uint8_t)raw;
    return true;
}

bool AcpiWmiBridge::SmbWriteByteOk(uint8_t bus, uint8_t addr7, uint8_t cmd, uint8_t data, std::string& err) {
    err.clear();
    if (!GuardSafeSmbusWriteAddress(addr7, err)) return false;
    uint8_t addr8 = (uint8_t)(addr7 << 1);

    std::lock_guard<std::mutex> lk(_lock);
    if (!EnsureConnectedLocked()) { err = _lastError; return false; }

    ComPtr<IWbemClassObject> outObj;
    HRESULT hr = S_OK;
    bool ok = ExecGsaMethod(_svc, _gsaClass, _instancePath, L"SMBWriteByte",
                            [&](IWbemClassObject* p) {
                                return PutUintProp(p, L"bus", bus, true)
                                    && PutUintProp(p, L"addr", addr8, true)
                                    && PutUintProp(p, L"cmd", cmd, true)
                                    && PutUintProp(p, L"data", data, true);
                            },
                            outObj, hr);
    if (!ok || !outObj) {
        DisconnectLocked();
        err = "WMI SMBWriteByte 失败";
        return false;
    }
    uint32_t raw = 0;
    return ExtractRet32(outObj.p, raw) && raw == 1u;
}

bool AcpiWmiBridge::SmbWriteWordOk(uint8_t bus, uint8_t addr7, uint8_t cmd, uint16_t data, std::string& err) {
    err.clear();
    if (!GuardSafeSmbusWriteAddress(addr7, err)) return false;
    uint8_t addr8 = (uint8_t)(addr7 << 1);

    std::lock_guard<std::mutex> lk(_lock);
    if (!EnsureConnectedLocked()) { err = _lastError; return false; }

    ComPtr<IWbemClassObject> outObj;
    HRESULT hr = S_OK;
    bool ok = ExecGsaMethod(_svc, _gsaClass, _instancePath, L"SMBWriteWord",
                            [&](IWbemClassObject* p) {
                                return PutUintProp(p, L"bus", bus, true)
                                    && PutUintProp(p, L"addr", addr8, true)
                                    && PutUintProp(p, L"cmd", cmd, true)
                                    && PutUintProp(p, L"data", data, false);
                            },
                            outObj, hr);
    if (!ok || !outObj) {
        DisconnectLocked();
        err = "WMI SMBWriteWord 失败";
        return false;
    }
    uint32_t raw = 0;
    return ExtractRet32(outObj.p, raw) && raw == 1u;
}

} // namespace checore
