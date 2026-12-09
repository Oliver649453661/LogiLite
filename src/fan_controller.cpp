#include "fan_controller.hpp"
#include "util.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace checore {

static constexpr uint8_t kTachMsb[6] = { 0x18, 0x19, 0x1A, 0x81, 0x83, 0x4D };
static constexpr uint8_t kTachLsb[6] = { 0x0D, 0x0E, 0x0F, 0x80, 0x82, 0x4C };
static constexpr uint8_t kPwmCtrl[6] = { 0x15, 0x16, 0x17, 0x7F, 0xA7, 0xAF };
static constexpr uint8_t kSgBase[6]  = { 0x60, 0x68, 0x70, 0x78, 0xA0, 0xA8 };
static const char* kChNames[6] = { "CPU", "System 1", "System 2", "System 3", "CPU OPT", "Pump" };

// RAII guard restoring EC Bank register 0x06 on scope exit
struct ScopedEcBank {
    AcpiWmiBridge& wmi;
    uint16_t idxPort;
    uint16_t datPort;
    uint8_t savedBankReg = 0;
    bool active = false;

    bool Enter(std::string& err) {
        if (!wmi.PioWrite8(idxPort, 0x06, err) || !wmi.PioRead8(datPort, savedBankReg, err))
            return false;
        active = true;
        uint8_t bank0 = (uint8_t)(savedBankReg & 0x9F);
        if (bank0 != savedBankReg) {
            if (!wmi.PioWrite8(idxPort, 0x06, err) || !wmi.PioWrite8(datPort, bank0, err))
                return false;
        }
        return true;
    }
    ~ScopedEcBank() {
        if (active) {
            std::string ignored;
            wmi.PioWrite8(idxPort, 0x06, ignored);
            wmi.PioWrite8(datPort, savedBankReg, ignored);
        }
    }
};

// RAII guard exiting SuperIO MB PnP mode (0x02 <- 0x02)
struct ScopedPnpExit {
    AcpiWmiBridge& wmi;
    uint16_t regPort;
    uint16_t valPort;
    bool active = false;

    void Dismiss() { active = false; }
    ~ScopedPnpExit() {
        if (active) {
            std::string ignored;
            wmi.PioWrite8(regPort, 0x02, ignored);
            wmi.PioWrite8(valPort, 0x02, ignored);
        }
    }
};

bool SuperIoFanController::ReadSio(uint16_t regPort, uint16_t valPort, uint8_t reg, uint8_t& val, std::string& err) {
    return _wmi.PioWrite8(regPort, reg, err) && _wmi.PioRead8(valPort, val, err);
}

bool SuperIoFanController::WriteSio(uint16_t regPort, uint16_t valPort, uint8_t reg, uint8_t val, std::string& err) {
    return _wmi.PioWrite8(regPort, reg, err) && _wmi.PioWrite8(valPort, val, err);
}

bool SuperIoFanController::ReadEc(uint8_t reg, uint8_t& val, std::string& err) {
    return _wmi.PioWrite8(_idxPort, reg, err) && _wmi.PioRead8(_datPort, val, err);
}

bool SuperIoFanController::WriteEc(uint8_t reg, uint8_t val, std::string& err) {
    return _wmi.PioWrite8(_idxPort, reg, err) && _wmi.PioWrite8(_datPort, val, err);
}

bool SuperIoFanController::SelectBank(uint8_t bank, std::string& err) {
    uint8_t cur = 0;
    if (!ReadEc(0x06, cur, err)) return false;
    uint8_t next = (uint8_t)((cur & 0x9F) | ((bank & 0x03) << 5));
    if (next == cur) return true;
    return WriteEc(0x06, next, err);
}

bool SuperIoFanController::HasAnyExtraVectorEnabled(const ChannelRegisterState& st) {
    return (st.bank2EvZa & 0x80) != 0
        || (st.bank2EvZb & 0x80) != 0
        || (st.bank2EvZc & 0x80) != 0
        || (st.bank3EvZdi & 0x3F) != 0;
}

bool SuperIoFanController::IsBaselineFromDifferentBoot(const std::string& currentBootId) {
    std::string raw;
    if (!ReadFileUtf8(GetBaselinePath(), raw)) return false;
    JsonValue j;
    if (!ParseJson(raw, j) || j.type != JsonValue::Type::Object) return false;
    auto* v = j.Find("BootSessionId");
    return v && v->type == JsonValue::Type::String && v->str != currentBootId;
}

bool SuperIoFanController::TryLoadMatchingBootBaseline(const std::string& bootId, const std::string& fwVer,
                                                       uint16_t chipId, uint16_t idxPort, uint16_t datPort,
                                                       std::array<ChannelRegisterState, 6>& out) {
    if (bootId.empty()) return false;
    std::string raw;
    if (!ReadFileUtf8(GetBaselinePath(), raw)) return false;
    JsonValue j;
    if (!ParseJson(raw, j) || j.type != JsonValue::Type::Object) return false;
    if (j.Find("BootSessionId") == nullptr || j.Find("BootSessionId")->AsString() != bootId) return false;
    if (j.Find("BiosFwVer") && j.Find("BiosFwVer")->AsString() != fwVer) return false;
    if (!j.Find("ChipId") || j.Find("ChipId")->AsInt() != (int)chipId) return false;
    if (!j.Find("IdxPort") || j.Find("IdxPort")->AsInt() != (int)idxPort) return false;
    if (!j.Find("DatPort") || j.Find("DatPort")->AsInt() != (int)datPort) return false;

    auto* chs = j.Find("Channels");
    if (!chs || chs->type != JsonValue::Type::Array || chs->arr.size() != 6) return false;
    for (int i = 0; i < 6; i++) {
        const auto& o = chs->arr[i];
        if (o.type != JsonValue::Type::Object) return false;
        auto getB = [&](const char* k) -> uint8_t {
            auto* f = o.Find(k);
            return f ? (uint8_t)(f->AsInt() & 0xFF) : 0;
        };
        out[i].pwmCtrl = getB("PwmCtrl");
        out[i].offTemp = getB("OffTemp");
        out[i].startTemp = getB("StartTemp");
        out[i].fullTemp = getB("FullTemp");
        out[i].startPwm = getB("StartPwm");
        out[i].slopeCtl = getB("SlopeCtl");
        out[i].delta = getB("Delta");
        out[i].target = getB("Target");
        out[i].bank2SlopeDec = getB("Bank2SlopeDec");
        out[i].bank2EvZa = getB("Bank2EvZa");
        out[i].bank2EvZb = getB("Bank2EvZb");
        out[i].bank2EvZc = getB("Bank2EvZc");
        out[i].bank3EvZdi = getB("Bank3EvZdi");
    }
    return true;
}

bool SuperIoFanController::TrySaveBootBaseline(const std::string& bootId, const std::string& fwVer,
                                               uint16_t chipId, uint16_t idxPort, uint16_t datPort,
                                               const std::array<ChannelRegisterState, 6>& channels) {
    JsonValue root = JsonValue::MakeObject();
    root.Set("BootSessionId", JsonValue::MakeString(bootId));
    root.Set("BiosFwVer", JsonValue::MakeString(fwVer));
    root.Set("ChipId", JsonValue::MakeInt(chipId));
    root.Set("IdxPort", JsonValue::MakeInt(idxPort));
    root.Set("DatPort", JsonValue::MakeInt(datPort));
    JsonValue arr = JsonValue::MakeArray();
    for (int i = 0; i < 6; i++) {
        JsonValue c = JsonValue::MakeObject();
        c.Set("PwmCtrl", JsonValue::MakeInt(channels[i].pwmCtrl));
        c.Set("OffTemp", JsonValue::MakeInt(channels[i].offTemp));
        c.Set("StartTemp", JsonValue::MakeInt(channels[i].startTemp));
        c.Set("FullTemp", JsonValue::MakeInt(channels[i].fullTemp));
        c.Set("StartPwm", JsonValue::MakeInt(channels[i].startPwm));
        c.Set("SlopeCtl", JsonValue::MakeInt(channels[i].slopeCtl));
        c.Set("Delta", JsonValue::MakeInt(channels[i].delta));
        c.Set("Target", JsonValue::MakeInt(channels[i].target));
        c.Set("Bank2SlopeDec", JsonValue::MakeInt(channels[i].bank2SlopeDec));
        c.Set("Bank2EvZa", JsonValue::MakeInt(channels[i].bank2EvZa));
        c.Set("Bank2EvZb", JsonValue::MakeInt(channels[i].bank2EvZb));
        c.Set("Bank2EvZc", JsonValue::MakeInt(channels[i].bank2EvZc));
        c.Set("Bank3EvZdi", JsonValue::MakeInt(channels[i].bank3EvZdi));
        arr.Push(std::move(c));
    }
    root.Set("Channels", std::move(arr));
    std::string ignored;
    return WriteFileAtomicUtf8(GetBaselinePath(), DumpJson(root, false), ignored);
}

bool SuperIoFanController::CaptureAllChannelsLocked(std::array<ChannelRegisterState, 6>& out, std::string& err) {
    ScopedEcBank bankGuard{ _wmi, _idxPort, _datPort };
    if (!bankGuard.Enter(err)) return false;

    if (!SelectBank(0, err)) return false;
    for (int i = 0; i < 6; i++) {
        uint8_t sg = kSgBase[i];
        if (!ReadEc(kPwmCtrl[i], out[i].pwmCtrl, err) ||
            !ReadEc((uint8_t)(sg + 0), out[i].offTemp, err) ||
            !ReadEc((uint8_t)(sg + 1), out[i].startTemp, err) ||
            !ReadEc((uint8_t)(sg + 2), out[i].fullTemp, err) ||
            !ReadEc((uint8_t)(sg + 3), out[i].startPwm, err) ||
            !ReadEc((uint8_t)(sg + 4), out[i].slopeCtl, err) ||
            !ReadEc((uint8_t)(sg + 5), out[i].delta, err) ||
            !ReadEc((uint8_t)(sg + 6), out[i].target, err))
            return false;
    }

    if (!SelectBank(2, err)) return false;
    for (int i = 0; i < 6; i++) {
        uint8_t ev = (uint8_t)(0x10 + i * 0x10);
        if (!ReadEc((uint8_t)(ev + 0x0C), out[i].bank2SlopeDec, err) ||
            !ReadEc((uint8_t)(ev + 0x02), out[i].bank2EvZa, err) ||
            !ReadEc((uint8_t)(ev + 0x06), out[i].bank2EvZb, err) ||
            !ReadEc((uint8_t)(ev + 0x0A), out[i].bank2EvZc, err))
            return false;
    }

    if (!SelectBank(3, err)) return false;
    for (int i = 0; i < 6; i++) {
        uint8_t ev = (uint8_t)(0x10 + i * 0x10);
        if (!ReadEc((uint8_t)(ev + 0x0C), out[i].bank3EvZdi, err))
            return false;
    }
    return true;
}

bool SuperIoFanController::EnsureInitializedLocked(std::string& err) {
    err.clear();
    if (_initialized) return true;
    if (!_wmi.Connect()) {
        err = _wmi.LastError();
        if (err.empty()) err = "BIOS ACPI 接口不可用";
        return false;
    }

    std::string fwVer, ignored;
    _wmi.GetFwVerString(fwVer, ignored);
    std::string bootId;
    _wmi.ReadLastBootUpTime(bootId);

    BusLockGuard isa;
    if (!_wmi.AcquireIsaLock(isa, 2000, err)) return false;

    uint16_t foundChip = 0, foundIdx = 0, foundDat = 0;
    const uint16_t ports[2] = { 0x2E, 0x4E };
    for (uint16_t regPort : ports) {
        uint16_t valPort = (uint16_t)(regPort + 1);
        ScopedPnpExit pnp{ _wmi, regPort, valPort };
        std::string stepErr;
        if (!_wmi.PioWrite8(regPort, 0x87, stepErr) ||
            !_wmi.PioWrite8(regPort, 0x01, stepErr) ||
            !_wmi.PioWrite8(regPort, 0x55, stepErr) ||
            !_wmi.PioWrite8(regPort, regPort == 0x2E ? 0x55 : 0xAA, stepErr))
            continue;
        pnp.active = true;

        uint8_t hi = 0, lo = 0;
        if (!ReadSio(regPort, valPort, 0x20, hi, stepErr) || !ReadSio(regPort, valPort, 0x21, lo, stepErr))
            continue;
        uint16_t cid = (uint16_t)((hi << 8) | lo);
        if (cid == 0x8689 || cid == 0x8688 || cid == 0x8686 || cid == 0x8696 || cid == 0x8698) {
            uint8_t bHi = 0, bLo = 0;
            if (!WriteSio(regPort, valPort, 0x07, 0x04, stepErr) ||
                !ReadSio(regPort, valPort, 0x60, bHi, stepErr) ||
                !ReadSio(regPort, valPort, 0x61, bLo, stepErr))
                continue;
            uint16_t ecBase = (uint16_t)((bHi << 8) | bLo);
            WriteSio(regPort, valPort, 0x02, 0x02, stepErr);
            pnp.Dismiss();

            if (ecBase >= 0x0100 && ecBase < 0xFFF0) {
                _idxPort = (uint16_t)(ecBase + 5);
                _datPort = (uint16_t)(ecBase + 6);
                uint8_t vendor = 0;
                ScopedEcBank bg{ _wmi, _idxPort, _datPort };
                if (bg.Enter(stepErr) && ReadEc(0x58, vendor, stepErr) && vendor == 0x90) {
                    foundChip = cid;
                    foundIdx = _idxPort;
                    foundDat = _datPort;
                    break;
                }
            }
        }
    }

    if (foundChip == 0) {
        _idxPort = _datPort = 0;
        err = "未检测到支持的 ITE SuperIO 风扇芯片 (IT8689E/IT8688E)";
        return false;
    }

    std::array<ChannelRegisterState, 6> trusted{};
    bool trustedOk = TryLoadMatchingBootBaseline(bootId, fwVer, foundChip, foundIdx, foundDat, trusted);
    if (!trustedOk) {
        std::array<ChannelRegisterState, 6> live{};
        if (!CaptureAllChannelsLocked(live, err)) {
            _idxPort = _datPort = 0;
            return false;
        }
        if (!bootId.empty() && (!FileExistsW(GetBaselinePath()) || IsBaselineFromDifferentBoot(bootId))) {
            if (TrySaveBootBaseline(bootId, fwVer, foundChip, foundIdx, foundDat, live)) {
                trusted = live;
                trustedOk = true;
            }
        }
        if (!trustedOk) trusted = live;
    }

    _chipId = foundChip;
    _idxPort = foundIdx;
    _datPort = foundDat;
    _biosFwVer = fwVer;
    _bootSessionId = bootId;
    _biosBaseline = trusted;
    _hasTrustedBiosBaseline = trustedOk;
    _initialized = true;
    return true;
}

FanSystemSnapshot SuperIoFanController::ReadSnapshot() {
    FanSystemSnapshot snap;
    std::lock_guard<std::mutex> lk(_lock);
    std::string err;
    if (!EnsureInitializedLocked(err)) {
        snap.connected = false;
        snap.error = err;
        return snap;
    }

    BusLockGuard isa;
    if (!_wmi.AcquireIsaLock(isa, 1500, err)) {
        snap.connected = false;
        snap.error = err;
        return snap;
    }

    std::array<ChannelRegisterState, 6> liveStates{};
    if (!CaptureAllChannelsLocked(liveStates, err)) {
        snap.connected = false;
        snap.error = err;
        return snap;
    }

    ScopedEcBank bg{ _wmi, _idxPort, _datPort };
    if (!bg.Enter(err)) {
        snap.connected = false;
        snap.error = err;
        return snap;
    }

    for (int t = 0; t < 6; t++) {
        uint8_t tv = 0;
        if (!ReadEc((uint8_t)(0x29 + t), tv, err)) { snap.connected = false; snap.error = err; return snap; }
        snap.allTempsC[t] = (int8_t)tv;
    }
    snap.systemTempC = snap.allTempsC[0];
    snap.vrmTempC = snap.allTempsC[1];
    snap.cpuTempC = snap.allTempsC[2];
    snap.pchTempC = snap.allTempsC[3];

    for (int i = 0; i < 6; i++) {
        uint8_t lsb = 0, msb = 0;
        if (!ReadEc(kTachLsb[i], lsb, err) || !ReadEc(kTachMsb[i], msb, err)) {
            snap.connected = false;
            snap.error = err;
            return snap;
        }
        int raw = (msb << 8) | lsb;
        int rpm = (raw > 0x3F && raw < 0xFFFF) ? (int)std::lround(1350000.0 / (2.0 * raw)) : 0;
        if (rpm > 0) _everSeenSpinning[i] = true;

        const auto& st = liveStates[i];
        bool isAuto = (st.pwmCtrl & 0x80) != 0;
        int tempSrc = (st.pwmCtrl >> 3) & 0x07;
        int srcTemp = (tempSrc >= 0 && tempSrc < 6) ? snap.allTempsC[tempSrc] : snap.cpuTempC;
        int startTemp = (int8_t)st.startTemp;
        int fullTemp = (int8_t)st.fullTemp;

        int effPwm = 0;
        if (!isAuto) {
            effPwm = st.startPwm;
        } else {
            double slope = (st.slopeCtl & 0x7F) + (((st.bank2SlopeDec & 0x70) >> 4) / 8.0);
            if (srcTemp >= fullTemp) effPwm = 255;
            else if (srcTemp <= startTemp) effPwm = st.startPwm;
            else effPwm = std::min(255, std::max((int)st.startPwm, (int)std::lround(st.startPwm + (srcTemp - startTemp) * slope)));
        }

        FanChannelSnapshot ch;
        ch.index = i;
        ch.name = kChNames[i];
        ch.rpm = rpm;
        ch.isAuto = isAuto;
        ch.hasExtraVectors = HasAnyExtraVectorEnabled(st);
        ch.manualAllowed = !IsCriticalAutonomousOnlyChannel(i);
        ch.tempSourceIndex = tempSrc;
        ch.sourceTempC = srcTemp;
        ch.effectivePercent = (int)std::lround(effPwm * 100.0 / 255.0);
        ch.startTempC = startTemp;
        ch.fullTempC = fullTemp;
        ch.startPercent = (int)std::lround(st.startPwm * 100.0 / 255.0);
        ch.isPresent = (rpm > 0) || _everSeenSpinning[i] || (i == 0);
        snap.channels.push_back(std::move(ch));
    }

    char buf[32];
    std::snprintf(buf, sizeof(buf), "ITE IT%04XE", _chipId);
    snap.chipName = buf;
    std::snprintf(buf, sizeof(buf), "0x%04X/0x%04X", _idxPort, _datPort);
    snap.ecPorts = buf;
    snap.connected = true;
    snap.hasTrustedBiosBaseline = _hasTrustedBiosBaseline;
    return snap;
}

bool SuperIoFanController::DisableExtraVectorsLocked(int idx, std::string& err) {
    uint8_t ev = (uint8_t)(0x10 + idx * 0x10);
    if (!SelectBank(2, err)) return false;
    uint8_t v = 0;
    if (!ReadEc((uint8_t)(ev + 0x02), v, err)) return false;
    if ((v & 0x80) && !WriteEc((uint8_t)(ev + 0x02), (uint8_t)(v & 0x7F), err)) return false;
    if (!ReadEc((uint8_t)(ev + 0x06), v, err)) return false;
    if ((v & 0x80) && !WriteEc((uint8_t)(ev + 0x06), (uint8_t)(v & 0x7F), err)) return false;
    if (!ReadEc((uint8_t)(ev + 0x0A), v, err)) return false;
    if ((v & 0x80) && !WriteEc((uint8_t)(ev + 0x0A), (uint8_t)(v & 0x7F), err)) return false;

    if (!SelectBank(3, err)) return false;
    if (!ReadEc((uint8_t)(ev + 0x0C), v, err)) return false;
    if ((v & 0x3F) && !WriteEc((uint8_t)(ev + 0x0C), (uint8_t)(v & 0xC0), err)) return false;
    return true;
}

bool SuperIoFanController::RestoreSingleChannelLocked(int i, const ChannelRegisterState& b, std::string& err) {
    ScopedEcBank bg{ _wmi, _idxPort, _datPort };
    if (!bg.Enter(err)) return false;

    uint8_t ev = (uint8_t)(0x10 + i * 0x10);
    if (!SelectBank(2, err) ||
        !WriteEc((uint8_t)(ev + 0x0C), b.bank2SlopeDec, err) ||
        !WriteEc((uint8_t)(ev + 0x02), b.bank2EvZa, err) ||
        !WriteEc((uint8_t)(ev + 0x06), b.bank2EvZb, err) ||
        !WriteEc((uint8_t)(ev + 0x0A), b.bank2EvZc, err))
        return false;

    if (!SelectBank(3, err) || !WriteEc((uint8_t)(ev + 0x0C), b.bank3EvZdi, err))
        return false;

    uint8_t sg = kSgBase[i];
    if (!SelectBank(0, err) ||
        !WriteEc((uint8_t)(sg + 0), b.offTemp, err) ||
        !WriteEc((uint8_t)(sg + 1), b.startTemp, err) ||
        !WriteEc((uint8_t)(sg + 2), b.fullTemp, err) ||
        !WriteEc((uint8_t)(sg + 3), b.startPwm, err) ||
        !WriteEc((uint8_t)(sg + 4), b.slopeCtl, err) ||
        !WriteEc((uint8_t)(sg + 5), b.delta, err) ||
        !WriteEc((uint8_t)(sg + 6), b.target, err) ||
        !WriteEc(kPwmCtrl[i], b.pwmCtrl, err))
        return false;
    return true;
}

bool SuperIoFanController::WriteManualPercentLocked(int index, int percent, std::string& err) {
    int clamped = std::max(25, std::min(100, percent));
    uint8_t pwm = (uint8_t)std::lround(clamped * 255.0 / 100.0);

    ScopedEcBank bg{ _wmi, _idxPort, _datPort };
    if (!bg.Enter(err)) return false;
    if (!DisableExtraVectorsLocked(index, err)) return false;

    if (!SelectBank(0, err)) return false;
    uint8_t pwmReg = (uint8_t)(kSgBase[index] + 3);
    if (!WriteEc(pwmReg, pwm, err)) return false;

    uint8_t curCtrl = 0;
    if (!ReadEc(kPwmCtrl[index], curCtrl, err)) return false;
    if (!WriteEc(kPwmCtrl[index], (uint8_t)(curCtrl & 0x7F), err)) return false;

    uint8_t rbPwm = 0, rbCtrl = 0;
    if (!ReadEc(pwmReg, rbPwm, err) || !ReadEc(kPwmCtrl[index], rbCtrl, err) || rbPwm != pwm || (rbCtrl & 0x80) != 0) {
        err = std::string(kChNames[index]) + " 定速寄存器回读校验失败";
        return false;
    }
    return true;
}

bool SuperIoFanController::WriteSmartGuardianCurveLocked(int index, int startTempC, int fullTempC,
                                                         int startPercent, int tempSource, int deltaC, std::string& err) {
    bool isCpu = IsCriticalAutonomousOnlyChannel(index);
    int sPct = std::max(25, std::min(100, startPercent));
    int sTemp = std::max(15, std::min(60, startTempC));
    int maxFull = isCpu ? 80 : 85;
    int fTemp = std::max(sTemp + 10, std::min(maxFull, fullTempC));
    uint8_t startPwm = (uint8_t)std::lround(sPct * 255.0 / 100.0);

    double slope = (255.0 - startPwm) / (double)(fTemp - sTemp);
    slope = std::max(0.125, std::min(127.0, slope));
    int intPart = (int)std::floor(slope);
    int frac3 = (int)std::lround((slope - intPart) * 8.0);
    if (frac3 >= 8) { intPart = std::min(127, intPart + 1); frac3 = 0; }

    ScopedEcBank bg{ _wmi, _idxPort, _datPort };
    if (!bg.Enter(err)) return false;
    if (!DisableExtraVectorsLocked(index, err)) return false;

    if (!SelectBank(2, err)) return false;
    uint8_t decReg = (uint8_t)(0x1C + index * 0x10);
    uint8_t oldDec = 0;
    if (!ReadEc(decReg, oldDec, err)) return false;
    if (!WriteEc(decReg, (uint8_t)((oldDec & 0x8F) | ((frac3 & 0x07) << 4)), err)) return false;

    if (!SelectBank(0, err)) return false;
    uint8_t sg = kSgBase[index];
    uint8_t oldSlopeCtl = 0, curCtrl = 0;
    if (!WriteEc((uint8_t)(sg + 0), 0, err) ||
        !WriteEc((uint8_t)(sg + 1), (uint8_t)sTemp, err) ||
        !WriteEc((uint8_t)(sg + 2), (uint8_t)fTemp, err) ||
        !WriteEc((uint8_t)(sg + 3), startPwm, err) ||
        !ReadEc((uint8_t)(sg + 4), oldSlopeCtl, err) ||
        !WriteEc((uint8_t)(sg + 4), (uint8_t)((oldSlopeCtl & 0x80) | (intPart & 0x7F)), err) ||
        !WriteEc((uint8_t)(sg + 5), (uint8_t)std::max(1, std::min(5, deltaC)), err) ||
        !WriteEc((uint8_t)(sg + 6), 0, err) ||
        !ReadEc(kPwmCtrl[index], curCtrl, err))
        return false;

    uint8_t nextCtrl = (uint8_t)((curCtrl & 0x47) | 0x80 | ((tempSource & 0x07) << 3));
    if (!WriteEc(kPwmCtrl[index], nextCtrl, err)) return false;

    uint8_t rbCtrl = 0, rbFull = 0, rbStart = 0;
    if (!ReadEc(kPwmCtrl[index], rbCtrl, err) || !ReadEc((uint8_t)(sg + 2), rbFull, err) || !ReadEc((uint8_t)(sg + 3), rbStart, err) ||
        (rbCtrl & 0x80) == 0 || rbFull != (uint8_t)fTemp || rbStart != startPwm) {
        err = std::string(kChNames[index]) + " 硬件曲线寄存器回读校验失败";
        return false;
    }
    return true;
}

std::string SuperIoFanController::RollbackChannelsLocked(const std::array<ChannelRegisterState, 6>& snap, const std::vector<int>& indices) {
    std::string failed;
    for (int idx : indices) {
        std::string e;
        if (!RestoreSingleChannelLocked(idx, snap[idx], e)) {
            if (!failed.empty()) failed += ", ";
            failed += std::string(kChNames[idx]) + ":" + e;
        }
    }
    return failed;
}

bool SuperIoFanController::ApplyProfile(const std::string& profileName, const FanChannelConfig customChannels[6], std::string& err) {
    std::lock_guard<std::mutex> lk(_lock);
    if (!EnsureInitializedLocked(err)) return false;

    BusLockGuard isa;
    if (!_wmi.AcquireIsaLock(isa, 2000, err)) return false;

    std::string lo = ToLowerAscii(TrimAscii(profileName));
    if (lo == "bios") {
        if (!_hasTrustedBiosBaseline) {
            err = "当前启动周期无可用 BIOS 基线（重启电脑后首次运行将自动捕获）";
            return false;
        }
        for (int i = 0; i < 6; i++) {
            if (!RestoreSingleChannelLocked(i, _biosBaseline[i], err)) return false;
        }
        return true;
    }

    // Read tachs first if _everSeenSpinning hasn't been populated yet (e.g. CLI --fan-profile)
    {
        ScopedEcBank bg{ _wmi, _idxPort, _datPort };
        std::string ignored;
        if (bg.Enter(ignored)) {
            for (int i = 0; i < 6; i++) {
                uint8_t lsb = 0, msb = 0;
                if (ReadEc(kTachLsb[i], lsb, ignored) && ReadEc(kTachMsb[i], msb, ignored)) {
                    int raw = (msb << 8) | lsb;
                    if (raw > 0x3F && raw < 0xFFFF) _everSeenSpinning[i] = true;
                }
            }
        }
    }

    std::array<ChannelRegisterState, 6> preWrite{};
    if (!CaptureAllChannelsLocked(preWrite, err)) return false;

    std::vector<int> modified;
    for (int i = 0; i < 6; i++) {
        bool isCpu = IsCriticalAutonomousOnlyChannel(i);
        bool ok = true;
        if (lo == "custom") {
            if (!customChannels || !customChannels[i].overrideEnabled) continue;
            modified.push_back(i);
            const auto& ch = customChannels[i];
            ok = (ch.customManual && !isCpu)
                ? WriteManualPercentLocked(i, ch.manualPercent, err)
                : WriteSmartGuardianCurveLocked(i, ch.startTempC, ch.fullTempC, ch.startPercent, isCpu ? 2 : 0, 2, err);
        } else {
            if (!_everSeenSpinning[i] && i != 0 && i != 4) continue;
            modified.push_back(i);
            if (lo == "silent") {
                ok = isCpu ? WriteSmartGuardianCurveLocked(i, 20, 75, 25, 2, 2, err)
                           : WriteSmartGuardianCurveLocked(i, 20, 65, 25, 0, 1, err);
            } else if (lo == "standard") {
                ok = isCpu ? WriteSmartGuardianCurveLocked(i, 20, 68, 38, 2, 2, err)
                           : WriteSmartGuardianCurveLocked(i, 20, 58, 35, 0, 1, err);
            } else if (lo == "turbo") {
                ok = isCpu ? WriteSmartGuardianCurveLocked(i, 20, 60, 58, 2, 1, err)
                           : WriteSmartGuardianCurveLocked(i, 20, 52, 55, 0, 1, err);
            } else if (lo == "full") {
                ok = WriteSmartGuardianCurveLocked(i, 20, 55, 100, isCpu ? 2 : 0, 1, err);
            }
        }
        if (!ok) {
            std::string rb = RollbackChannelsLocked(preWrite, modified);
            err = rb.empty() ? ("写入风扇预设失败（已回滚）: " + err) : ("写入失败且回滚不完整: " + err + " / " + rb);
            return false;
        }
    }
    err.clear();
    return true;
}

bool SuperIoFanController::SetSingleChannelManual(int channelIndex, int percent, std::string& err) {
    std::lock_guard<std::mutex> lk(_lock);
    if (!EnsureInitializedLocked(err)) return false;
    if (channelIndex < 0 || channelIndex >= 6) { err = "无效的风扇通道索引"; return false; }
    if (IsCriticalAutonomousOnlyChannel(channelIndex)) {
        err = std::string(kChNames[channelIndex]) + " 为核心散热通道，仅允许硬件智能温控曲线（防过热）";
        return false;
    }
    BusLockGuard isa;
    if (!_wmi.AcquireIsaLock(isa, 2000, err)) return false;
    std::array<ChannelRegisterState, 6> pre{};
    if (!CaptureAllChannelsLocked(pre, err)) return false;
    if (!WriteManualPercentLocked(channelIndex, percent, err)) {
        RollbackChannelsLocked(pre, { channelIndex });
        return false;
    }
    return true;
}

bool SuperIoFanController::SetSingleChannelCurve(int channelIndex, int startTempC, int fullTempC, int startPercent, std::string& err) {
    std::lock_guard<std::mutex> lk(_lock);
    if (!EnsureInitializedLocked(err)) return false;
    if (channelIndex < 0 || channelIndex >= 6) { err = "无效的风扇通道索引"; return false; }
    BusLockGuard isa;
    if (!_wmi.AcquireIsaLock(isa, 2000, err)) return false;
    std::array<ChannelRegisterState, 6> pre{};
    if (!CaptureAllChannelsLocked(pre, err)) return false;
    bool isCpu = IsCriticalAutonomousOnlyChannel(channelIndex);
    if (!WriteSmartGuardianCurveLocked(channelIndex, startTempC, fullTempC, startPercent, isCpu ? 2 : 0, 2, err)) {
        RollbackChannelsLocked(pre, { channelIndex });
        return false;
    }
    return true;
}

void SuperIoFanController::RestoreSafeOnExit() {
    std::lock_guard<std::mutex> lk(_lock);
    std::string err;
    if (!_initialized && !EnsureInitializedLocked(err)) return;

    BusLockGuard isa;
    if (!_wmi.AcquireIsaLock(isa, 1500, err)) return;
    ScopedEcBank bg{ _wmi, _idxPort, _datPort };
    if (!bg.Enter(err)) return;

    for (int i = 0; i < 6; i++) {
        uint8_t ctrl = 0;
        if (!SelectBank(0, err) || !ReadEc(kPwmCtrl[i], ctrl, err)) continue;
        if ((ctrl & 0x80) != 0) continue; // already autonomous hardware curve
        if (_hasTrustedBiosBaseline && (_biosBaseline[i].pwmCtrl & 0x80) != 0) {
            RestoreSingleChannelLocked(i, _biosBaseline[i], err);
        } else {
            bool isCpu = IsCriticalAutonomousOnlyChannel(i);
            WriteSmartGuardianCurveLocked(i, 20, isCpu ? 72 : 62, 35, isCpu ? 2 : 0, 2, err);
        }
    }
}

} // namespace checore
