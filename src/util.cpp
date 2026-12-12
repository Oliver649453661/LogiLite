#include "util.hpp"
#include <aclapi.h>
#include <malloc.h>
#include <psapi.h>
#include <sddl.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace checore {

// ---- String conversions ----

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

std::string WideToUtf8(const std::wstring& s) {
    if (s.empty()) return "";
    int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return "";
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], n, nullptr, nullptr);
    return out;
}

std::string ToLowerAscii(const std::string& s) {
    std::string r = s;
    for (char& c : r) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return r;
}

std::string TrimAscii(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (unsigned char)s[a] <= ' ') a++;
    size_t b = s.size();
    while (b > a && (unsigned char)s[b - 1] <= ' ') b--;
    return s.substr(a, b - a);
}

const std::wstring& GetExePath() {
    static const std::wstring cached = []() {
        wchar_t buf[MAX_PATH * 2] = {};
        DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
        return std::wstring(buf, n);
    }();
    return cached;
}

const std::wstring& GetExeDir() {
    static const std::wstring cached = []() {
        std::wstring p = GetExePath();
        size_t pos = p.find_last_of(L"\\/");
        return pos == std::wstring::npos ? L"." : p.substr(0, pos);
    }();
    return cached;
}

std::wstring GetConfigPath() { return GetExeDir() + L"\\config.json"; }
std::wstring GetBaselinePath() { return GetExeDir() + L"\\bios_baseline.json"; }

bool FileExistsW(const std::wstring& path) {
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool ReadFileUtf8(const std::wstring& path, std::string& out) {
    out.clear();
    UniqueHandle h(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!h.Valid()) return false;
    LARGE_INTEGER sz = {};
    if (!GetFileSizeEx(h.Get(), &sz) || sz.QuadPart < 0 || sz.QuadPart > 8 * 1024 * 1024) return false;
    out.resize((size_t)sz.QuadPart);
    DWORD total = 0;
    while (total < (DWORD)sz.QuadPart) {
        DWORD rd = 0;
        if (!ReadFile(h.Get(), &out[total], (DWORD)sz.QuadPart - total, &rd, nullptr) || rd == 0) break;
        total += rd;
    }
    if (total != sz.QuadPart) {
        out.clear();
        return false;
    }
    // Strip UTF-8 BOM if present
    if (out.size() >= 3 && (uint8_t)out[0] == 0xEF && (uint8_t)out[1] == 0xBB && (uint8_t)out[2] == 0xBF)
        out.erase(0, 3);
    return true;
}

bool WriteFileAtomicUtf8(const std::wstring& path, const std::string& content, std::string& err) {
    err.clear();
    std::wstring tmp = path + L".tmp." + std::to_wstring(GetCurrentProcessId());
    {
        UniqueHandle h(CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!h.Valid()) {
            err = "无法创建临时文件";
            return false;
        }
        DWORD written = 0;
        if ((!content.empty() && (!WriteFile(h.Get(), content.data(), (DWORD)content.size(), &written, nullptr) ||
                                  written != content.size())) ||
            !FlushFileBuffers(h.Get())) {
            h.Reset();
            DeleteFileW(tmp.c_str());
            err = "写入临时文件失败";
            return false;
        }
    }
    if (FileExistsW(path)) {
        if (!ReplaceFileW(path.c_str(), tmp.c_str(), nullptr, REPLACEFILE_IGNORE_MERGE_ERRORS, nullptr, nullptr)) {
            if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                DeleteFileW(tmp.c_str());
                err = "原子替换文件失败";
                return false;
            }
        }
    } else {
        if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(tmp.c_str());
            err = "移动文件失败";
            return false;
        }
    }
    return true;
}

void LogCrash(const char* scope, const std::string& msg) {
    std::wstring path = GetExeDir() + L"\\CheCore.err.log";
    UniqueHandle h(CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!h.Valid()) return;
    SYSTEMTIME st = {};
    GetLocalTime(&st);
    char hdr[96];
    std::snprintf(hdr, sizeof(hdr), "[%04d-%02d-%02d %02d:%02d:%02d] [%s] ",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, scope ? scope : "ERR");
    std::string line = std::string(hdr) + msg + "\r\n";
    DWORD w = 0;
    WriteFile(h.Get(), line.data(), (DWORD)line.size(), &w, nullptr);
}

// ---- Minimal Recursive-Descent JSON Parser & Escaping-Safe Dumper ----

namespace {
struct JsonParser {
    const std::string& s;
    size_t p = 0;

    void SkipWs() {
        while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\r' || s[p] == '\n')) p++;
    }

    bool ParseValue(JsonValue& out, int depth = 0) {
        if (depth > 32) return false;
        SkipWs();
        if (p >= s.size()) return false;
        char c = s[p];
        if (c == '{') return ParseObject(out, depth + 1);
        if (c == '[') return ParseArray(out, depth + 1);
        if (c == '"') { out = JsonValue::MakeString(""); return ParseString(out.str); }
        if (c == 't') {
            if (s.compare(p, 4, "true") == 0) { p += 4; out = JsonValue::MakeBool(true); return true; }
            return false;
        }
        if (c == 'f') {
            if (s.compare(p, 5, "false") == 0) { p += 5; out = JsonValue::MakeBool(false); return true; }
            return false;
        }
        if (c == 'n') {
            if (s.compare(p, 4, "null") == 0) { p += 4; out = JsonValue::MakeNull(); return true; }
            return false;
        }
        if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber(out);
        return false;
    }

    bool ParseString(std::string& out) {
        if (p >= s.size() || s[p] != '"') return false;
        p++;
        out.clear();
        while (p < s.size()) {
            char c = s[p++];
            if (c == '"') return true;
            if (c == '\\') {
                if (p >= s.size()) return false;
                char e = s[p++];
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (p + 4 > s.size()) return false;
                        unsigned cp = 0;
                        for (int i = 0; i < 4; i++) {
                            char h = s[p++];
                            cp <<= 4;
                            if (h >= '0' && h <= '9') cp |= (unsigned)(h - '0');
                            else if (h >= 'a' && h <= 'f') cp |= (unsigned)(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') cp |= (unsigned)(h - 'A' + 10);
                            else return false;
                        }
                        if (cp < 0x80) out.push_back((char)cp);
                        else if (cp < 0x800) {
                            out.push_back((char)(0xC0 | (cp >> 6)));
                            out.push_back((char)(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back((char)(0xE0 | (cp >> 12)));
                            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back((char)(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default: return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool ParseNumber(JsonValue& out) {
        size_t start = p;
        if (s[p] == '-') p++;
        if (p >= s.size() || s[p] < '0' || s[p] > '9') return false;
        while (p < s.size() && s[p] >= '0' && s[p] <= '9') p++;
        if (p < s.size() && s[p] == '.') {
            p++;
            while (p < s.size() && s[p] >= '0' && s[p] <= '9') p++;
        }
        if (p < s.size() && (s[p] == 'e' || s[p] == 'E')) {
            p++;
            if (p < s.size() && (s[p] == '+' || s[p] == '-')) p++;
            while (p < s.size() && s[p] >= '0' && s[p] <= '9') p++;
        }
        char* endPtr = nullptr;
        double v = std::strtod(s.c_str() + start, &endPtr);
        if (endPtr == s.c_str() + start) return false;
        out = JsonValue::MakeDouble(v);
        return true;
    }

    bool ParseArray(JsonValue& out, int depth) {
        out = JsonValue::MakeArray();
        p++; // '['
        SkipWs();
        if (p < s.size() && s[p] == ']') { p++; return true; }
        while (p < s.size()) {
            JsonValue elem;
            if (!ParseValue(elem, depth)) return false;
            out.arr.push_back(std::move(elem));
            SkipWs();
            if (p < s.size() && s[p] == ',') { p++; continue; }
            if (p < s.size() && s[p] == ']') { p++; return true; }
            return false;
        }
        return false;
    }

    bool ParseObject(JsonValue& out, int depth) {
        out = JsonValue::MakeObject();
        p++; // '{'
        SkipWs();
        if (p < s.size() && s[p] == '}') { p++; return true; }
        while (p < s.size()) {
            SkipWs();
            std::string key;
            if (!ParseString(key)) return false;
            SkipWs();
            if (p >= s.size() || s[p] != ':') return false;
            p++;
            JsonValue val;
            if (!ParseValue(val, depth)) return false;
            out.Set(key, std::move(val));
            SkipWs();
            if (p < s.size() && s[p] == ',') { p++; continue; }
            if (p < s.size() && s[p] == '}') { p++; return true; }
            return false;
        }
        return false;
    }
};

void EscapeJsonString(const std::string& s, std::string& out) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back((char)c);
                }
                break;
        }
    }
    out.push_back('"');
}

void DumpJsonRec(const JsonValue& v, bool pretty, int indent, std::string& out) {
    auto nl = [&]() {
        if (!pretty) return;
        out += "\r\n";
        out.append((size_t)indent, ' ');
    };
    switch (v.type) {
        case JsonValue::Type::Null: out += "null"; break;
        case JsonValue::Type::Bool: out += (v.b ? "true" : "false"); break;
        case JsonValue::Type::Number: {
            char buf[64];
            if (std::fabs(v.num - std::round(v.num)) < 1e-9 && std::fabs(v.num) < 1e15)
                std::snprintf(buf, sizeof(buf), "%lld", (long long)std::llround(v.num));
            else
                std::snprintf(buf, sizeof(buf), "%.6g", v.num);
            out += buf;
            break;
        }
        case JsonValue::Type::String: EscapeJsonString(v.str, out); break;
        case JsonValue::Type::Array: {
            if (v.arr.empty()) { out += "[]"; break; }
            bool simple = true;
            for (const auto& e : v.arr) {
                if (e.type == JsonValue::Type::Object || e.type == JsonValue::Type::Array) { simple = false; break; }
            }
            out.push_back('[');
            if (!simple) indent += 2;
            for (size_t i = 0; i < v.arr.size(); i++) {
                if (i > 0) out += (simple && pretty) ? ", " : ",";
                if (!simple) nl();
                DumpJsonRec(v.arr[i], pretty, indent, out);
            }
            if (!simple) { indent -= 2; nl(); }
            out.push_back(']');
            break;
        }
        case JsonValue::Type::Object: {
            if (v.obj.empty()) { out += "{}"; break; }
            out.push_back('{');
            indent += 2;
            for (size_t i = 0; i < v.obj.size(); i++) {
                if (i > 0) out.push_back(',');
                nl();
                EscapeJsonString(v.obj[i].first, out);
                out += pretty ? ": " : ":";
                DumpJsonRec(v.obj[i].second, pretty, indent, out);
            }
            indent -= 2;
            nl();
            out.push_back('}');
            break;
        }
    }
}
} // namespace

bool ParseJson(const std::string& input, JsonValue& out) {
    JsonParser parser{ input, 0 };
    if (!parser.ParseValue(out)) return false;
    parser.SkipWs();
    return parser.p == input.size();
}

std::string DumpJson(const JsonValue& val, bool pretty) {
    std::string out;
    out.reserve(512);
    DumpJsonRec(val, pretty, 0, out);
    return out;
}

// ---- AppConfig ----

static bool IsCriticalChannel(int i) { return i == 0 || i == 4 || i == 5; }
static int ClampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

AppConfig::AppConfig() {
    const char* names[6] = { "CPU", "System 1", "System 2", "System 3", "CPU OPT", "Pump" };
    const int manP[6]   = { 50, 40, 40, 40, 60, 65 };
    const int startT[6] = { 50, 34, 34, 34, 50, 40 };
    const int fullT[6]  = { 80, 55, 55, 55, 80, 74 };
    const int startP[6] = { 32, 32, 32, 32, 30, 65 };
    for (int i = 0; i < 6; i++) {
        customChannels[i].index = i;
        customChannels[i].name = names[i];
        customChannels[i].overrideEnabled = false;
        customChannels[i].customManual = false;
        customChannels[i].manualPercent = manP[i];
        customChannels[i].startTempC = startT[i];
        customChannels[i].fullTempC = fullT[i];
        customChannels[i].startPercent = startP[i];
    }
}

bool AppConfig::TryParseFanProfile(const std::string& input, std::string& canonical) {
    std::string lo = ToLowerAscii(TrimAscii(input));
    if (lo == "bios") { canonical = "Bios"; return true; }
    if (lo == "silent") { canonical = "Silent"; return true; }
    if (lo == "standard") { canonical = "Standard"; return true; }
    if (lo == "turbo") { canonical = "Turbo"; return true; }
    if (lo == "full") { canonical = "Full"; return true; }
    if (lo == "custom") { canonical = "Custom"; return true; }
    return false;
}

std::string AppConfig::NormalizeHex(const std::string& hex, const std::string& fallback) {
    std::string s = TrimAscii(hex);
    if (s.empty()) return fallback;
    if (s[0] != '#') s = "#" + s;
    if (s.size() != 7) return fallback;
    for (size_t i = 1; i < 7; i++) {
        char c = s[i];
        bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!ok) return fallback;
        if (c >= 'a' && c <= 'f') s[i] = (char)(c - 'a' + 'A');
    }
    return s;
}

void AppConfig::ParseHexRgb(const std::string& hex, uint8_t& r, uint8_t& g, uint8_t& b) {
    std::string s = NormalizeHex(hex, "#FFFFFF");
    auto hexByte = [&](size_t off) -> uint8_t {
        auto hd = [](char c) -> uint8_t {
            if (c >= '0' && c <= '9') return (uint8_t)(c - '0');
            if (c >= 'A' && c <= 'F') return (uint8_t)(c - 'A' + 10);
            return 0;
        };
        return (uint8_t)((hd(s[off]) << 4) | hd(s[off + 1]));
    };
    r = hexByte(1);
    g = hexByte(3);
    b = hexByte(5);
}

void AppConfig::SetLightsEnabled(bool enabled, int restoreBrightness) {
    lightsEnabled = enabled;
    if (!enabled) return;
    if (mbBrightness == 0) mbBrightness = std::clamp(restoreBrightness, 5, 100);
    if (_stricmp(mbMode.c_str(), "off") == 0) mbMode = "Static";
}

void AppConfig::Normalize() {
    if (theme != "auto" && theme != "light" && theme != "dark") theme = "auto";
    pollIntervalSeconds = ClampInt(pollIntervalSeconds, 2, 30);
    mousePollIntervalSeconds = ClampInt(mousePollIntervalSeconds, 15, 600);

    for (int i = 0; i < 5; i++) {
        int d = ClampInt(dpiPresets[i], 100, 25600);
        dpiPresets[i] = ((d + 25) / 50) * 50;
    }
    defaultDpiIndex = ClampInt(defaultDpiIndex, 0, 4);
    if (preferredReportRateHz != 125 && preferredReportRateHz != 250 && preferredReportRateHz != 500 && preferredReportRateHz != 1000)
        preferredReportRateHz = 1000;
    lowBatteryThreshold = ClampInt(lowBatteryThreshold, 5, 50);

    if (mbMode.empty()) mbMode = "Static";
    mbColorHex = NormalizeHex(mbColorHex, "#DCEEFF");
    mbBrightness = ClampInt(mbBrightness, 0, 100);
    mbSpeed = ClampInt(mbSpeed, 1, 6);

    if (ramMode.empty()) ramMode = "Static";
    ramColorHex = NormalizeHex(ramColorHex, "#FFFFFF");
    ramBrightness = ClampInt(ramBrightness, 0, 100);
    ramSpeed = ClampInt(ramSpeed, 1, 5);

    std::string canonical;
    fanProfile = TryParseFanProfile(fanProfile, canonical) ? canonical : "Bios";

    const char* defaultNames[6] = { "CPU", "System 1", "System 2", "System 3", "CPU OPT", "Pump" };
    for (int i = 0; i < 6; i++) {
        auto& ch = customChannels[i];
        ch.index = i;
        if (ch.name.empty()) ch.name = defaultNames[i];
        bool crit = IsCriticalChannel(i);
        if (crit) ch.customManual = false;
        ch.manualPercent = ClampInt(ch.manualPercent, 25, 100);
        ch.startTempC = ClampInt(ch.startTempC, 15, 60);
        int maxFull = crit ? 80 : 85;
        ch.fullTempC = ClampInt(ch.fullTempC, ch.startTempC + 10, maxFull);
        ch.startPercent = ClampInt(ch.startPercent, 25, 100);
    }
}

bool AppConfig::ResolveIsDarkTheme() const {
    if (theme == "dark") return true;
    if (theme == "light") return false;
    return !IsWindowsLightTheme(L"AppsUseLightTheme");
}

AppConfig AppConfig::Load() {
    AppConfig cfg;
    UniqueHandle mtx(CreateMutexW(nullptr, FALSE, L"Local\\CheCore_Config_Mutex"));
    DWORD wr = mtx.Valid() ? WaitForSingleObject(mtx.Get(), 2000) : WAIT_FAILED;
    bool owned = (wr == WAIT_OBJECT_0 || wr == WAIT_ABANDONED);

    std::wstring path = GetConfigPath();
    std::string raw;
    bool loaded = false;
    const bool exists = FileExistsW(path);
    if (exists && ReadFileUtf8(path, raw)) {
        JsonValue root;
        if (ParseJson(raw, root) && root.type == JsonValue::Type::Object) {
            if (auto* v = root.Find("Theme")) cfg.theme = v->AsString(cfg.theme);
            if (auto* v = root.Find("PollIntervalSeconds")) cfg.pollIntervalSeconds = v->AsInt(cfg.pollIntervalSeconds);
            if (auto* v = root.Find("MousePollIntervalSeconds")) cfg.mousePollIntervalSeconds = v->AsInt(cfg.mousePollIntervalSeconds);
            if (auto* v = root.Find("ApplyOnStartup")) cfg.applyOnStartup = v->AsBool(cfg.applyOnStartup);

            if (auto* v = root.Find("DpiPresets"); v && v->type == JsonValue::Type::Array && v->arr.size() == 5) {
                for (int i = 0; i < 5; i++) cfg.dpiPresets[i] = v->arr[i].AsInt(cfg.dpiPresets[i]);
            }
            if (auto* v = root.Find("DefaultDpiIndex")) cfg.defaultDpiIndex = v->AsInt(cfg.defaultDpiIndex);
            if (auto* v = root.Find("PreferredReportRateHz")) cfg.preferredReportRateHz = v->AsInt(cfg.preferredReportRateHz);
            if (auto* v = root.Find("LowBatteryThreshold")) cfg.lowBatteryThreshold = v->AsInt(cfg.lowBatteryThreshold);

            if (auto* v = root.Find("LightsEnabled")) cfg.lightsEnabled = v->AsBool(cfg.lightsEnabled);
            if (auto* v = root.Find("SyncRamWithMotherboard")) cfg.syncRamWithMotherboard = v->AsBool(cfg.syncRamWithMotherboard);
            if (auto* v = root.Find("MbMode")) cfg.mbMode = v->AsString(cfg.mbMode);
            if (auto* v = root.Find("MbColorHex")) cfg.mbColorHex = v->AsString(cfg.mbColorHex);
            if (auto* v = root.Find("MbBrightness")) cfg.mbBrightness = v->AsInt(cfg.mbBrightness);
            if (auto* v = root.Find("MbSpeed")) cfg.mbSpeed = v->AsInt(cfg.mbSpeed);

            if (auto* v = root.Find("RamEnabled")) cfg.ramEnabled = v->AsBool(cfg.ramEnabled);
            if (auto* v = root.Find("RamMode")) cfg.ramMode = v->AsString(cfg.ramMode);
            if (auto* v = root.Find("RamColorHex")) cfg.ramColorHex = v->AsString(cfg.ramColorHex);
            if (auto* v = root.Find("RamBrightness")) cfg.ramBrightness = v->AsInt(cfg.ramBrightness);
            if (auto* v = root.Find("RamSpeed")) cfg.ramSpeed = v->AsInt(cfg.ramSpeed);

            if (auto* v = root.Find("FanProfile")) cfg.fanProfile = v->AsString(cfg.fanProfile);
            if (auto* v = root.Find("CustomChannels"); v && v->type == JsonValue::Type::Array) {
                for (size_t i = 0; i < v->arr.size() && i < 6; i++) {
                    const auto& o = v->arr[i];
                    if (o.type != JsonValue::Type::Object) continue;
                    auto& ch = cfg.customChannels[i];
                    if (auto* f = o.Find("Name")) ch.name = f->AsString(ch.name);
                    if (auto* f = o.Find("OverrideEnabled")) ch.overrideEnabled = f->AsBool(ch.overrideEnabled);
                    if (auto* f = o.Find("CustomManual")) ch.customManual = f->AsBool(ch.customManual);
                    if (auto* f = o.Find("ManualPercent")) ch.manualPercent = f->AsInt(ch.manualPercent);
                    if (auto* f = o.Find("StartTempC")) ch.startTempC = f->AsInt(ch.startTempC);
                    if (auto* f = o.Find("FullTempC")) ch.fullTempC = f->AsInt(ch.fullTempC);
                    if (auto* f = o.Find("StartPercent")) ch.startPercent = f->AsInt(ch.startPercent);
                }
            }
            cfg.Normalize();
            loaded = true;
        } else if (owned) {
            // Preserve corrupt config instead of silent overwrite
            SYSTEMTIME st = {};
            GetLocalTime(&st);
            wchar_t ts[32];
            std::swprintf(ts, 32, L"%04d%02d%02d-%02d%02d%02d",
                          st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
            std::wstring backup = path + L".corrupt." + ts;
            CopyFileW(path.c_str(), backup.c_str(), FALSE);
        }
    }

    if (owned) ReleaseMutex(mtx.Get());
    if (!loaded && !exists && owned) {
        cfg.Normalize();
        std::string ignored;
        cfg.Save(ignored);
    }
    return cfg;
}

bool AppConfig::Save(std::string& err) {
    Normalize();
    JsonValue root = JsonValue::MakeObject();
    root.Set("Theme", JsonValue::MakeString(theme));
    root.Set("PollIntervalSeconds", JsonValue::MakeInt(pollIntervalSeconds));
    root.Set("MousePollIntervalSeconds", JsonValue::MakeInt(mousePollIntervalSeconds));
    root.Set("ApplyOnStartup", JsonValue::MakeBool(applyOnStartup));

    JsonValue dpis = JsonValue::MakeArray();
    for (int i = 0; i < 5; i++) dpis.Push(JsonValue::MakeInt(dpiPresets[i]));
    root.Set("DpiPresets", std::move(dpis));
    root.Set("DefaultDpiIndex", JsonValue::MakeInt(defaultDpiIndex));
    root.Set("PreferredReportRateHz", JsonValue::MakeInt(preferredReportRateHz));
    root.Set("LowBatteryThreshold", JsonValue::MakeInt(lowBatteryThreshold));

    root.Set("LightsEnabled", JsonValue::MakeBool(lightsEnabled));
    root.Set("SyncRamWithMotherboard", JsonValue::MakeBool(syncRamWithMotherboard));
    root.Set("MbMode", JsonValue::MakeString(mbMode));
    root.Set("MbColorHex", JsonValue::MakeString(mbColorHex));
    root.Set("MbBrightness", JsonValue::MakeInt(mbBrightness));
    root.Set("MbSpeed", JsonValue::MakeInt(mbSpeed));

    root.Set("RamEnabled", JsonValue::MakeBool(ramEnabled));
    root.Set("RamMode", JsonValue::MakeString(ramMode));
    root.Set("RamColorHex", JsonValue::MakeString(ramColorHex));
    root.Set("RamBrightness", JsonValue::MakeInt(ramBrightness));
    root.Set("RamSpeed", JsonValue::MakeInt(ramSpeed));

    root.Set("FanProfile", JsonValue::MakeString(fanProfile));
    JsonValue chs = JsonValue::MakeArray();
    for (int i = 0; i < 6; i++) {
        JsonValue c = JsonValue::MakeObject();
        c.Set("Index", JsonValue::MakeInt(customChannels[i].index));
        c.Set("Name", JsonValue::MakeString(customChannels[i].name));
        c.Set("OverrideEnabled", JsonValue::MakeBool(customChannels[i].overrideEnabled));
        c.Set("CustomManual", JsonValue::MakeBool(customChannels[i].customManual));
        c.Set("ManualPercent", JsonValue::MakeInt(customChannels[i].manualPercent));
        c.Set("StartTempC", JsonValue::MakeInt(customChannels[i].startTempC));
        c.Set("FullTempC", JsonValue::MakeInt(customChannels[i].fullTempC));
        c.Set("StartPercent", JsonValue::MakeInt(customChannels[i].startPercent));
        chs.Push(std::move(c));
    }
    root.Set("CustomChannels", std::move(chs));

    UniqueHandle mtx(CreateMutexW(nullptr, FALSE, L"Local\\CheCore_Config_Mutex"));
    DWORD wr = mtx.Valid() ? WaitForSingleObject(mtx.Get(), 2000) : WAIT_FAILED;
    bool owned = (wr == WAIT_OBJECT_0 || wr == WAIT_ABANDONED);
    if (!owned) {
        err = "配置文件正在使用，请稍后重试";
        return false;
    }
    bool ok = WriteFileAtomicUtf8(GetConfigPath(), DumpJson(root, true), err);
    if (owned) ReleaseMutex(mtx.Get());
    return ok;
}

// ---- System / Security / Theme / Memory ----

bool IsAdministrator() {
    static const bool cached = []() {
        SID_IDENTIFIER_AUTHORITY ntAuth = SECURITY_NT_AUTHORITY;
        PSID adminGroup = nullptr;
        if (!AllocateAndInitializeSid(&ntAuth, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                      0, 0, 0, 0, 0, 0, &adminGroup))
            return false;
        BOOL isMember = FALSE;
        CheckTokenMembership(nullptr, adminGroup, &isMember);
        FreeSid(adminGroup);
        return isMember != FALSE;
    }();
    return cached;
}

bool IsWindowsLightTheme(const wchar_t* valueName) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                      0, KEY_READ, &key) != ERROR_SUCCESS)
        return true;
    DWORD val = 1, sz = sizeof(val), type = 0;
    LONG rc = RegQueryValueExW(key, valueName, nullptr, &type, (LPBYTE)&val, &sz);
    RegCloseKey(key);
    return (rc == ERROR_SUCCESS && type == REG_DWORD) ? (val != 0) : true;
}

void TrimProcessMemory() {
    _heapmin();
    HeapCompact(GetProcessHeap(), 0);
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}

// ---- Hardened Task Scheduler Auto-Start (H7 & M11) ----

std::wstring GetProtectedRuntimeExePath() {
    std::wstring curExe = GetExePath();
    std::wstring curDir = GetExeDir();
    size_t slash = curDir.find_last_of(L"\\/");
    std::wstring dirName = (slash == std::wstring::npos) ? curDir : curDir.substr(slash + 1);
    if (_wcsicmp(dirName.c_str(), L"runtime") == 0) return curExe;
    std::wstring baseRoot = (slash == std::wstring::npos) ? curDir : curDir.substr(0, slash);
    return baseRoot + L"\\runtime\\CheCore.exe";
}

static bool RunSchtasks(const std::wstring& args, DWORD timeoutMs, DWORD& exitCode, std::string& stdoutText, std::string& stderrText) {
    exitCode = (DWORD)-1;
    stdoutText.clear();
    stderrText.clear();

    wchar_t sysDir[MAX_PATH] = {};
    GetSystemDirectoryW(sysDir, MAX_PATH);
    std::wstring exe = std::wstring(sysDir) + L"\\schtasks.exe";
    std::wstring cmdLine = L"\"" + exe + L"\" " + args;

    SECURITY_ATTRIBUTES sa = { sizeof(sa), nullptr, TRUE };
    HANDLE outRd = nullptr, outWr = nullptr, errRd = nullptr, errWr = nullptr;
    if (!CreatePipe(&outRd, &outWr, &sa, 0)) return false;
    if (!CreatePipe(&errRd, &errWr, &sa, 0)) { CloseHandle(outRd); CloseHandle(outWr); return false; }
    SetHandleInformation(outRd, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errRd, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = outWr;
    si.hStdError = errWr;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    PROCESS_INFORMATION pi = {};
    std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');

    BOOL ok = CreateProcessW(exe.c_str(), mutableCmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(outWr);
    CloseHandle(errWr);
    if (!ok) {
        CloseHandle(outRd);
        CloseHandle(errRd);
        stderrText = "无法启动 schtasks.exe";
        return false;
    }

    // Drain pipes concurrently with timeout
    auto drainPipe = [](HANDLE pipe, std::string& dst) {
        char buf[1024];
        DWORD avail = 0;
        while (PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            DWORD rd = 0;
            if (!ReadFile(pipe, buf, std::min<DWORD>(avail, sizeof(buf)), &rd, nullptr) || rd == 0) break;
            dst.append(buf, rd);
        }
    };

    ULONGLONG deadline = GetTickCount64() + timeoutMs;
    bool finished = false;
    while (GetTickCount64() < deadline) {
        drainPipe(outRd, stdoutText);
        drainPipe(errRd, stderrText);
        if (WaitForSingleObject(pi.hProcess, 25) == WAIT_OBJECT_0) {
            finished = true;
            break;
        }
    }
    drainPipe(outRd, stdoutText);
    drainPipe(errRd, stderrText);

    if (!finished) {
        TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        CloseHandle(outRd);
        CloseHandle(errRd);
        stderrText = "schtasks 执行超时";
        return false;
    }

    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(outRd);
    CloseHandle(errRd);
    return true;
}

static bool CheckDaclAdminOnly(const std::wstring& path, const char* label, std::string& reason) {
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    DWORD rc = GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                     nullptr, nullptr, &dacl, nullptr, &sd);
    if (rc != ERROR_SUCCESS || !dacl) {
        if (sd) LocalFree(sd);
        reason = std::string(label) + " 无法读取安全描述符";
        return false;
    }

    PSID adminSid = nullptr, systemSid = nullptr;
    ConvertStringSidToSidW(L"S-1-5-32-544", &adminSid);
    ConvertStringSidToSidW(L"S-1-5-18", &systemSid);

    const DWORD dangerous = FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES
                          | DELETE | FILE_DELETE_CHILD | WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL;

    ACL_SIZE_INFORMATION info = {};
    bool ok = true;
    if (GetAclInformation(dacl, &info, sizeof(info), AclSizeInformation)) {
        for (DWORD i = 0; i < info.AceCount; i++) {
            LPVOID acePtr = nullptr;
            if (!GetAce(dacl, i, &acePtr)) continue;
            auto* hdr = (ACE_HEADER*)acePtr;
            if (hdr->AceType != ACCESS_ALLOWED_ACE_TYPE) continue;
            auto* allow = (ACCESS_ALLOWED_ACE*)acePtr;
            PSID sid = (PSID)&allow->SidStart;
            if ((adminSid && EqualSid(sid, adminSid)) || (systemSid && EqualSid(sid, systemSid))) continue;
            if ((allow->Mask & dangerous) != 0) {
                LPWSTR sidStr = nullptr;
                ConvertSidToStringSidW(sid, &sidStr);
                reason = std::string(label) + " 存在非管理员写入权限 (" + (sidStr ? WideToUtf8(sidStr) : "?") + ")";
                if (sidStr) LocalFree(sidStr);
                ok = false;
                break;
            }
        }
    }

    if (adminSid) LocalFree(adminSid);
    if (systemSid) LocalFree(systemSid);
    LocalFree(sd);
    return ok;
}

bool VerifyAdminOnlyWriteAcl(const std::wstring& exePath, std::string& reason) {
    if (!FileExistsW(exePath)) { reason = "目标程序文件不存在"; return false; }
    size_t slash = exePath.find_last_of(L"\\/");
    if (slash == std::wstring::npos) { reason = "目标目录无效"; return false; }
    std::wstring dir = exePath.substr(0, slash);
    if (!CheckDaclAdminOnly(dir, "目录", reason)) return false;
    if (!CheckDaclAdminOnly(exePath, "程序文件", reason)) return false;
    return true;
}

static bool ApplyAdminOnlyAcl(const std::wstring& dirPath, const std::wstring& exePath) {
    PSID adminSid = nullptr, systemSid = nullptr, usersSid = nullptr;
    ConvertStringSidToSidW(L"S-1-5-32-544", &adminSid);
    ConvertStringSidToSidW(L"S-1-5-18", &systemSid);
    ConvertStringSidToSidW(L"S-1-5-32-545", &usersSid);

    EXPLICIT_ACCESSW ea[3] = {};
    auto initEa = [](EXPLICIT_ACCESSW& e, PSID sid, DWORD perms, DWORD inherit) {
        e.grfAccessPermissions = perms;
        e.grfAccessMode = SET_ACCESS;
        e.grfInheritance = inherit;
        e.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        e.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
        e.Trustee.ptstrName = (LPWSTR)sid;
    };

    PACL dirAcl = nullptr, fileAcl = nullptr;
    initEa(ea[0], systemSid, FILE_ALL_ACCESS, SUB_CONTAINERS_AND_OBJECTS_INHERIT);
    initEa(ea[1], adminSid, FILE_ALL_ACCESS, SUB_CONTAINERS_AND_OBJECTS_INHERIT);
    initEa(ea[2], usersSid, FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, SUB_CONTAINERS_AND_OBJECTS_INHERIT);
    bool ok1 = (SetEntriesInAclW(3, ea, nullptr, &dirAcl) == ERROR_SUCCESS) &&
               (SetNamedSecurityInfoW((LPWSTR)dirPath.c_str(), SE_FILE_OBJECT,
                                      DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                      nullptr, nullptr, dirAcl, nullptr) == ERROR_SUCCESS);

    initEa(ea[0], systemSid, FILE_ALL_ACCESS, NO_INHERITANCE);
    initEa(ea[1], adminSid, FILE_ALL_ACCESS, NO_INHERITANCE);
    initEa(ea[2], usersSid, FILE_GENERIC_READ | FILE_GENERIC_EXECUTE, NO_INHERITANCE);
    bool ok2 = (SetEntriesInAclW(3, ea, nullptr, &fileAcl) == ERROR_SUCCESS) &&
               (SetNamedSecurityInfoW((LPWSTR)exePath.c_str(), SE_FILE_OBJECT,
                                      DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                                      nullptr, nullptr, fileAcl, nullptr) == ERROR_SUCCESS);

    if (dirAcl) LocalFree(dirAcl);
    if (fileAcl) LocalFree(fileAcl);
    if (adminSid) LocalFree(adminSid);
    if (systemSid) LocalFree(systemSid);
    if (usersSid) LocalFree(usersSid);
    return ok1 && ok2;
}

static std::string ExtractXmlTag(const std::string& xml, const char* tag) {
    std::string open = std::string("<") + tag + ">";
    std::string close = std::string("</") + tag + ">";
    size_t a = xml.find(open);
    if (a == std::string::npos) return "";
    a += open.size();
    size_t b = xml.find(close, a);
    if (b == std::string::npos) return "";
    return TrimAscii(xml.substr(a, b - a));
}

bool IsAutoStartEnabled() {
    DWORD code = 0;
    std::string xml, errOut;
    if (!RunSchtasks(L"/Query /TN \"CheCore_AutoStart\" /XML", 4000, code, xml, errOut) || code != 0)
        return false;
    // schtasks /XML outputs UTF-16LE on some locales; convert if NUL bytes found
    if (xml.size() >= 4 && xml[1] == '\0') {
        size_t wlen = xml.size() / 2;
        std::wstring ws((const wchar_t*)xml.data(), wlen);
        if (!ws.empty() && ws[0] == 0xFEFF) ws.erase(0, 1);
        xml = WideToUtf8(ws);
    }
    std::string enabled = ToLowerAscii(ExtractXmlTag(xml, "Enabled"));
    if (enabled == "false") return false;
    std::string rl = ToLowerAscii(ExtractXmlTag(xml, "RunLevel"));
    if (rl != "highestavailable") return false;
    std::string cmd = ExtractXmlTag(xml, "Command");
    if (cmd.size() >= 2 && cmd.front() == '"' && cmd.back() == '"') cmd = cmd.substr(1, cmd.size() - 2);
    if (cmd.empty()) return false;

    wchar_t fullCmd[MAX_PATH * 2] = {}, fullExp[MAX_PATH * 2] = {};
    GetFullPathNameW(Utf8ToWide(cmd).c_str(), MAX_PATH * 2, fullCmd, nullptr);
    GetFullPathNameW(GetProtectedRuntimeExePath().c_str(), MAX_PATH * 2, fullExp, nullptr);
    if (_wcsicmp(fullCmd, fullExp) != 0) return false;

    std::string reason;
    return VerifyAdminOnlyWriteAcl(fullCmd, reason);
}

bool SetAutoStart(bool enable, std::string& err) {
    err.clear();
    if (!IsAdministrator()) {
        err = "配置开机自启需要管理员权限";
        return false;
    }
    DWORD code = 0;
    std::string out, errOut;
    if (!enable) {
        if (!RunSchtasks(L"/Delete /F /TN \"CheCore_AutoStart\"", 5000, code, out, errOut)) {
            err = errOut;
            return false;
        }
        if (code == 0) return true;
        DWORD qCode = 0;
        std::string qOut, qErr;
        if (RunSchtasks(L"/Query /TN \"CheCore_AutoStart\"", 3000, qCode, qOut, qErr) && qCode != 0)
            return true;
        err = "删除开机计划任务失败";
        return false;
    }

    std::wstring curExe = GetExePath();
    std::wstring targetExe = GetProtectedRuntimeExePath();
    size_t slash = targetExe.find_last_of(L"\\/");
    std::wstring targetDir = targetExe.substr(0, slash);
    CreateDirectoryW(targetDir.c_str(), nullptr);

    wchar_t fCur[MAX_PATH * 2] = {}, fTgt[MAX_PATH * 2] = {};
    GetFullPathNameW(curExe.c_str(), MAX_PATH * 2, fCur, nullptr);
    GetFullPathNameW(targetExe.c_str(), MAX_PATH * 2, fTgt, nullptr);
    if (_wcsicmp(fCur, fTgt) != 0) {
        if (!CopyFileW(curExe.c_str(), targetExe.c_str(), FALSE)) {
            err = "部署受保护程序副本失败";
            return false;
        }
        std::wstring cfgSrc = GetConfigPath();
        std::wstring cfgDst = targetDir + L"\\config.json";
        if (FileExistsW(cfgSrc)) CopyFileW(cfgSrc.c_str(), cfgDst.c_str(), FALSE);
    }

    if (!ApplyAdminOnlyAcl(targetDir, targetExe)) {
        err = "设置 runtime 目录管理员 ACL 失败";
        return false;
    }

    std::string aclReason;
    if (!VerifyAdminOnlyWriteAcl(targetExe, aclReason)) {
        err = "安全校验未通过: " + aclReason;
        return false;
    }

    std::wstring tr = L"\\\"" + targetExe + L"\\\" --startup";
    std::wstring createArgs = L"/Create /F /TN \"CheCore_AutoStart\" /SC ONLOGON /RL HIGHEST /TR \"" + tr + L"\"";
    if (!RunSchtasks(createArgs, 5000, code, out, errOut) || code != 0) {
        err = "创建开机计划任务失败";
        return false;
    }
    if (!IsAutoStartEnabled()) {
        err = "计划任务创建后校验失败";
        return false;
    }
    return true;
}

// ---- Shared Memory Snapshot IPC ----

namespace {
// Seqlock readers stay lock-free. A named mutex makes the daemon, both
// panel workers and CLI helpers ONE writer even when their fields differ.
// Never keep this guard across I/O or a hardware call.
class SnapshotWrite {
    HANDLE mutex;
    SharedSnapshotShm* view;

public:
    SnapshotWrite(HANDLE h, SharedSnapshotShm* ptr) : mutex(h), view(nullptr) {
        if (!ptr || !h) return;
        const DWORD wait = WaitForSingleObject(h, 500);
        if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) return;
        view = ptr;
        if (!(InterlockedCompareExchange(&view->seq, 0, 0) & 1))
            InterlockedIncrement(&view->seq);
        else {
            // A process died mid-copy. Keep shutdown metadata, but never
            // advertise partially published hardware state as connected.
            view->mouseConnected = view->fansConnected = view->ramAvailable = view->mbRgbConnected = 0;
        }
    }
    ~SnapshotWrite() {
        if (view) {
            InterlockedIncrement(&view->seq);
            ReleaseMutex(mutex);
        }
    }
    explicit operator bool() const { return view != nullptr; }
    SnapshotWrite(const SnapshotWrite&) = delete;
    SnapshotWrite& operator=(const SnapshotWrite&) = delete;
};
} // namespace

bool SnapshotShmClient::OpenOrCreate(bool create, const wchar_t* name) {
    Close();
    const std::wstring lockName = std::wstring(name) + L".Writer";
    _writer.Reset(CreateMutexW(nullptr, FALSE, lockName.c_str()));
    if (!_writer.Valid()) return false;
    if (!create) _mapping.Reset(OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name));
    if (!_mapping.Valid()) {
        _mapping.Reset(
            CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(SharedSnapshotShm), name));
    }
    if (!_mapping.Valid()) {
        Close();
        return false;
    }
    _view = static_cast<SharedSnapshotShm*>(
        MapViewOfFile(_mapping.Get(), FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedSnapshotShm)));
    if (!_view) {
        Close();
        return false;
    }
    bool ready = false;
    {
        SnapshotWrite guard(_writer.Get(), _view);
        if (guard) {
            // A fresh pagefile-backed mapping starts zeroed. Never clear a
            // different version that may belong to a running process.
            if (!_view->magic) {
                _view->version = kShmVersion;
                _view->magic = kShmMagic;
            }
            ready = _view->magic == kShmMagic && _view->version == kShmVersion;
        }
    }
    if (!ready) Close();
    return ready;
}

void SnapshotShmClient::Close() {
    if (_view) {
        UnmapViewOfFile(_view);
        _view = nullptr;
    }
    _mapping.Reset();
    _writer.Reset();
}

bool SnapshotShmClient::ReadCopy(SharedSnapshotShm& out) const {
    if (!_view) return false;
    for (int i = 0; i < 16; ++i) {
        const LONG before = InterlockedCompareExchange(&_view->seq, 0, 0);
        if (before & 1) {
            SwitchToThread();
            continue;
        }
        std::memcpy(&out, _view, sizeof(out));
        MemoryBarrier();
        if (before == InterlockedCompareExchange(&_view->seq, 0, 0))
            return out.magic == kShmMagic && out.version == kShmVersion;
    }
    // Don't return an unverified memcpy when a writer was preempted.
    const auto wait = WaitForSingleObject(_writer.Get(), 20);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) return false;
    std::memcpy(&out, _view, sizeof(out));
    ReleaseMutex(_writer.Get());
    return !(out.seq & 1) && out.magic == kShmMagic && out.version == kShmVersion;
}

void SnapshotShmClient::SetDaemon(HWND hwnd, bool admin) {
    SnapshotWrite guard(_writer.Get(), _view);
    if (!guard) return;
    _view->daemonPid = GetCurrentProcessId();
    _view->daemonHwnd = reinterpret_cast<uintptr_t>(hwnd);
    _view->isAdmin = admin;
}

void SnapshotShmClient::SetPanel(HWND hwnd) {
    SnapshotWrite guard(_writer.Get(), _view);
    if (guard) _view->panelHwnd = reinterpret_cast<uintptr_t>(hwnd);
}

void SnapshotShmClient::SetPanelClosedTick(ULONGLONG tick) {
    SnapshotWrite guard(_writer.Get(), _view);
    if (guard) _view->lastPanelClosedTick = tick;
}

void SnapshotShmClient::SetAutoStartState(bool enabled) {
    SnapshotWrite guard(_writer.Get(), _view);
    if (guard) _view->autoStartState = enabled ? 2 : 1;
}

void SnapshotShmClient::WriteMouseSetting(int dpi, int hz) {
    SnapshotWrite guard(_writer.Get(), _view);
    if (!guard) return;
    if (dpi > 0) {
        _view->mouseHasDpi = 1;
        _view->mouseCurrentDpi = dpi;
    }
    if (hz > 0) {
        _view->mouseHasReportRate = 1;
        _view->mouseReportRateHz = hz;
    }
}

void SnapshotShmClient::WriteMouse(const MouseSnapshot& m) {
    SnapshotWrite guard(_writer.Get(), _view);
    if (!guard) return;
    _view->mouseConnected = m.connected ? 1 : 0;
    _view->mouseIsWired = m.isWired ? 1 : 0;
    _view->mouseHasBattery = m.hasBattery ? 1 : 0;
    _view->mouseHasDpi = m.hasDpi ? 1 : 0;
    _view->mouseHasReportRate = m.hasReportRate ? 1 : 0;
    _view->mouseHasOnboard = m.hasOnboardProfiles ? 1 : 0;
    _view->mouseIsOnboardMode = m.isOnboardMode ? 1 : 0;
    _view->mouseOnboardFmt = m.onboardProfileFormat;
    _view->mouseBatteryPct = m.batteryPercent;
    _view->mouseChargingState = (int32_t)m.chargingState;
    _view->mouseCurrentDpi = m.currentDpi;
    _view->mouseReportRateHz = m.currentReportRateHz;
    uint8_t mask = 0;
    for (int hz : m.supportedReportRatesHz) {
        if (hz == 125) mask |= 1;
        else if (hz == 250) mask |= 2;
        else if (hz == 500) mask |= 4;
        else if (hz == 1000) mask |= 8;
    }
    _view->mouseRateMask = mask;
    _view->mouseHasSlot1 = m.hasSlot1Data ? 1 : 0;
    for (int i = 0; i < 5; i++) _view->mouseSlot1Dpis[i] = m.onboardSlot1Dpis[i];
    _view->mouseSlot1DefaultIdx = m.onboardSlot1DefaultIndex;
    _view->mouseSlot1RateHz = m.onboardSlot1ReportRateHz;
    std::snprintf(_view->mouseName, sizeof(_view->mouseName), "%s", m.deviceName.c_str());
    std::snprintf(_view->mouseProto, sizeof(_view->mouseProto), "%s", m.protocolVersion.c_str());
}

void SnapshotShmClient::WriteMotherboard(const SystemSnapshot& s, bool fanManualOverride) {
    SnapshotWrite guard(_writer.Get(), _view);
    if (!guard) return;
    _view->isAdmin = s.isAdmin ? 1 : 0;
    _view->mbRgbConnected = s.motherboardRgb.connected ? 1 : 0;
    _view->fansConnected = s.fans.connected ? 1 : 0;
    _view->fansHasBaseline = s.fans.hasTrustedBiosBaseline ? 1 : 0;
    _view->ramAvailable = s.ramRgb.available ? 1 : 0;
    _view->ramDimmCount = (uint8_t)std::min<size_t>(s.ramRgb.dimms.size(), 8);
    bool anyManual = fanManualOverride;
    if (s.fans.connected && !s.fans.channels.empty()) {
        for (const auto& c : s.fans.channels) {
            if (!c.isAuto) { anyManual = true; break; }
        }
        _view->fanManualOverrideActive = anyManual ? 1 : 0;
    } else if (fanManualOverride) {
        _view->fanManualOverrideActive = 1;
    }
    _view->cpuTempC = s.fans.cpuTempC;
    _view->sysTempC = s.fans.systemTempC;
    _view->vrmTempC = s.fans.vrmTempC;
    _view->pchTempC = s.fans.pchTempC;
    for (int i = 0; i < 6 && i < (int)s.fans.channels.size(); i++) {
        const auto& c = s.fans.channels[i];
        _view->fans[i].rpm = c.rpm;
        _view->fans[i].effectivePercent = c.effectivePercent;
        _view->fans[i].startTempC = c.startTempC;
        _view->fans[i].fullTempC = c.fullTempC;
        _view->fans[i].startPercent = c.startPercent;
        _view->fans[i].isAuto = c.isAuto ? 1 : 0;
        _view->fans[i].hasExtraVectors = c.hasExtraVectors ? 1 : 0;
        _view->fans[i].manualAllowed = c.manualAllowed ? 1 : 0;
        _view->fans[i].isPresent = c.isPresent ? 1 : 0;
    }
    std::snprintf(_view->ramSummary, sizeof(_view->ramSummary), "%s", s.ramRgb.summary.c_str());
    std::snprintf(_view->mbChipName, sizeof(_view->mbChipName), "%s", s.fans.chipName.c_str());
}

void SnapshotShmClient::DecodeMouse(const SharedSnapshotShm& c, MouseSnapshot& mouse) {
    mouse.connected = c.mouseConnected != 0;
    mouse.isWired = c.mouseIsWired != 0;
    mouse.hasBattery = c.mouseHasBattery != 0;
    mouse.hasDpi = c.mouseHasDpi != 0;
    mouse.hasReportRate = c.mouseHasReportRate != 0;
    mouse.hasOnboardProfiles = c.mouseHasOnboard != 0;
    mouse.isOnboardMode = c.mouseIsOnboardMode != 0;
    mouse.onboardProfileFormat = c.mouseOnboardFmt;
    mouse.batteryPercent = c.mouseBatteryPct;
    mouse.chargingState = (ChargingState)c.mouseChargingState;
    mouse.currentDpi = c.mouseCurrentDpi;
    mouse.currentReportRateHz = c.mouseReportRateHz;
    mouse.supportedReportRatesHz.clear();
    if (c.mouseRateMask & 1) mouse.supportedReportRatesHz.push_back(125);
    if (c.mouseRateMask & 2) mouse.supportedReportRatesHz.push_back(250);
    if (c.mouseRateMask & 4) mouse.supportedReportRatesHz.push_back(500);
    if (c.mouseRateMask & 8) mouse.supportedReportRatesHz.push_back(1000);
    mouse.hasSlot1Data = c.mouseHasSlot1 != 0;
    for (int i = 0; i < 5; i++) mouse.onboardSlot1Dpis[i] = c.mouseSlot1Dpis[i];
    mouse.onboardSlot1DefaultIndex = c.mouseSlot1DefaultIdx;
    mouse.onboardSlot1ReportRateHz = c.mouseSlot1RateHz;
    mouse.deviceName.assign(c.mouseName, strnlen(c.mouseName, sizeof(c.mouseName)));
    mouse.protocolVersion.assign(c.mouseProto, strnlen(c.mouseProto, sizeof(c.mouseProto)));
}

bool SnapshotShmClient::ReadIntoSnapshot(SystemSnapshot& s) const {
    SharedSnapshotShm c{};
    if (!ReadCopy(c)) return false;
    s.isAdmin = IsAdministrator();
    DecodeMouse(c, s.mouse);
    s.motherboardRgb.connected = c.mbRgbConnected != 0;
    s.fans.connected = c.fansConnected != 0;
    s.fans.hasTrustedBiosBaseline = c.fansHasBaseline != 0;
    s.fans.cpuTempC = c.cpuTempC;
    s.fans.systemTempC = c.sysTempC;
    s.fans.vrmTempC = c.vrmTempC;
    s.fans.pchTempC = c.pchTempC;
    s.fans.chipName.assign(c.mbChipName, strnlen(c.mbChipName, sizeof(c.mbChipName)));
    s.fans.channels.clear();
    if (s.fans.connected) {
        const char* names[6] = { "CPU", "System 1", "System 2", "System 3", "CPU OPT", "Pump" };
        s.fans.channels.reserve(6);
        for (int i = 0; i < 6; i++) {
            FanChannelSnapshot fc;
            fc.index = i;
            fc.name = names[i];
            fc.rpm = c.fans[i].rpm;
            fc.effectivePercent = c.fans[i].effectivePercent;
            fc.startTempC = c.fans[i].startTempC;
            fc.fullTempC = c.fans[i].fullTempC;
            fc.startPercent = c.fans[i].startPercent;
            fc.isAuto = c.fans[i].isAuto != 0;
            fc.hasExtraVectors = c.fans[i].hasExtraVectors != 0;
            fc.manualAllowed = c.fans[i].manualAllowed != 0;
            fc.isPresent = c.fans[i].isPresent != 0;
            s.fans.channels.push_back(fc);
        }
    }
    s.ramRgb.available = c.ramAvailable != 0;
    s.ramRgb.summary.assign(c.ramSummary, strnlen(c.ramSummary, sizeof(c.ramSummary)));
    s.ramRgb.dimms.resize(std::min<int>(c.ramDimmCount, 8));
    return true;
}

} // namespace checore
