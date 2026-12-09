#include "d2d_panel.hpp"
#include "hardware_hub.hpp"
#include "tray_daemon.hpp"
#include "types.hpp"
#include "util.hpp"
#include <windows.h>
#include <shellapi.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

using namespace checore;

void EnablePerMonitorDpiV2() {
    if (HMODULE u32 = GetModuleHandleW(L"user32.dll")) {
        auto pSetCtx = reinterpret_cast<BOOL(WINAPI*)(HANDLE)>(reinterpret_cast<void*>(GetProcAddress(u32, "SetProcessDpiAwarenessContext")));
        if (pSetCtx && pSetCtx((HANDLE)(intptr_t)-4)) return;
        auto pSetAware = reinterpret_cast<BOOL(WINAPI*)()>(reinterpret_cast<void*>(GetProcAddress(u32, "SetProcessDPIAware")));
        if (pSetAware) pSetAware();
    }
}

bool SignalExistingInstance() {
    UniqueHandle ev(OpenEventW(EVENT_MODIFY_STATE, FALSE, kShowFlyoutEvent));
    if (!ev.Valid()) return false;
    SetEvent(ev.Get());
    return true;
}

void WaitForParentExit(DWORD pid, DWORD timeoutMs) {
    if (pid == 0) return;
    UniqueHandle p(OpenProcess(SYNCHRONIZE, FALSE, pid));
    if (p.Valid()) WaitForSingleObject(p.Get(), timeoutMs);
}

std::wstring FindFlagValue(const std::vector<std::wstring>& args, const wchar_t* flag) {
    for (size_t i = 0; i + 1 < args.size(); i++) {
        if (_wcsicmp(args[i].c_str(), flag) == 0) return args[i + 1];
    }
    return L"";
}

bool HasFlag(const std::vector<std::wstring>& args, const wchar_t* flag) {
    for (const auto& a : args) {
        if (_wcsicmp(a.c_str(), flag) == 0) return true;
    }
    return false;
}

void PrintStdoutUtf8(const std::string& text) {
    HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!hOut || hOut == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(hOut, text.data(), (DWORD)text.size(), &written, nullptr);
}

void PrintStderrUtf8(const std::string& text) {
    HANDLE hErr = GetStdHandle(STD_ERROR_HANDLE);
    if (!hErr || hErr == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(hErr, text.data(), (DWORD)text.size(), &written, nullptr);
}

int RunCli(const std::vector<std::wstring>& args) {
    std::string cmd = ToLowerAscii(WideToUtf8(args[0]));

    if (cmd == "--panel") {
        DWORD ownerPid = (DWORD)_wtoi(FindFlagValue(args, L"--owner-pid").c_str());
        int ax = _wtoi(FindFlagValue(args, L"--anchor-x").c_str());
        int ay = _wtoi(FindFlagValue(args, L"--anchor-y").c_str());
        D2dPanelApp panel(ownerPid, ax, ay);
        return panel.RunInteractive();
    }

    if (cmd == "--render-preview" && args.size() >= 2) {
        std::wstring pngPath = args[1];
        std::string theme = args.size() >= 3 ? ToLowerAscii(WideToUtf8(args[2])) : "dark";
        bool expanded = HasFlag(args, L"--expanded");
        bool ok = D2dPanelApp::RenderPreviewToPng(pngPath, theme, expanded, 144.0);
        PrintStdoutUtf8(ok ? ("RENDERED_OK: " + WideToUtf8(pngPath) + "\r\n") : "RENDER_FAILED\r\n");
        return ok ? 0 : 1;
    }

    if (cmd == "--apply-saved") {
        AppConfig cfg = AppConfig::Load();
        HardwareHub hub;
        SnapshotShmClient shm;
        shm.OpenOrCreate(false);
        SystemSnapshot mb = hub.ReadMotherboardSnapshot(true);
        hub.ApplyLighting(LightingRequest::FromConfig(cfg, false));
        if (mb.isAdmin && ToLowerAscii(cfg.fanProfile) != "bios") {
            std::string ignored;
            hub.ApplyFanProfile(cfg.fanProfile, cfg.customChannels, ignored);
        }
        mb = hub.ReadMotherboardSnapshot(false);
        shm.WriteMotherboard(mb, false);
        return 0;
    }

    if (cmd == "--restore-safe") {
        HardwareHub hub;
        hub.RestoreSafeOnExit();
        return 0;
    }

    // Standard CLI commands
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        SetConsoleOutputCP(CP_UTF8);
    }

    HardwareHub hub;

    if (cmd == "--probe" || cmd == "-p") {
        JsonValue report = hub.RunFullProbeJson();
        std::string json = DumpJson(report, false) + "\r\n";
        std::wstring outPath = FindFlagValue(args, L"--out");
        if (!outPath.empty()) {
            std::string err;
            WriteFileAtomicUtf8(outPath, json, err);
            return err.empty() ? 0 : 1;
        }
        PrintStdoutUtf8(json);
        return 0;
    }

    if (cmd == "--set-dpi" && args.size() >= 2) {
        int dpi = _wtoi(args[1].c_str());
        if (dpi < 100 || dpi > 25600) {
            PrintStderrUtf8("ERR: 无效 DPI，范围 100–25600\r\n");
            return 2;
        }
        dpi = ((dpi + 25) / 50) * 50;
        std::string err;
        bool ok = hub.SetMouseDpi(dpi, err);
        PrintStdoutUtf8(ok ? ("OK: DPI=" + std::to_string(dpi) + "\r\n") : ("ERR: " + err + "\r\n"));
        return ok ? 0 : 1;
    }

    if (cmd == "--set-rate" && args.size() >= 2) {
        int hz = _wtoi(args[1].c_str());
        if (hz != 125 && hz != 250 && hz != 500 && hz != 1000) {
            PrintStderrUtf8("ERR: 无效回报率，有效值 125 | 250 | 500 | 1000\r\n");
            return 2;
        }
        std::string err;
        bool ok = hub.SetMouseReportRateHz(hz, err);
        PrintStdoutUtf8(ok ? ("OK: Rate=" + std::to_string(hz) + "Hz\r\n") : ("ERR: " + err + "\r\n"));
        return ok ? 0 : 1;
    }

    if (cmd == "--diag-ram") {
        AppConfig cfg = AppConfig::Load();
        std::string hex = (args.size() >= 2 && args[1][0] == L'#') ? WideToUtf8(args[1]) : cfg.ramColorHex;
        JsonValue data = hub.RamRgb().DiagnoseAndTestApply(hex, cfg.ramBrightness);
        std::string json = DumpJson(data, false) + "\r\n";
        std::wstring outPath = FindFlagValue(args, L"--out");
        if (!outPath.empty()) {
            std::string err;
            WriteFileAtomicUtf8(outPath, json, err);
            return err.empty() ? 0 : 1;
        }
        PrintStdoutUtf8(json);
        return 0;
    }

    if (cmd == "--lights-off" || cmd == "--lights-on") {
        AppConfig cfg = AppConfig::Load();
        cfg.lightsEnabled = (cmd == "--lights-on");
        std::string ignored;
        cfg.Save(ignored);
        LightingApplyResult res = hub.ApplyLighting(LightingRequest::FromConfig(cfg, false));
        std::string lbl = cfg.lightsEnabled ? "Lights on" : "Lights off";
        PrintStdoutUtf8((res.AllSucceeded() ? "OK: " : "ERR: ") + res.BuildStatusSummary(lbl) + "\r\n");
        return res.AllSucceeded() ? 0 : 1;
    }

    if (cmd == "--rgb" && args.size() >= 3) {
        AppConfig cfg = AppConfig::Load();
        std::string mode = WideToUtf8(args[1]);
        cfg.lightsEnabled = (ToLowerAscii(mode) != "off");
        cfg.mbMode = mode;
        cfg.mbColorHex = AppConfig::NormalizeHex(WideToUtf8(args[2]), cfg.mbColorHex);
        if (args.size() >= 4 && args[3][0] != L'-') cfg.mbBrightness = _wtoi(args[3].c_str());
        if (args.size() >= 5 && args[4][0] != L'-') cfg.mbSpeed = _wtoi(args[4].c_str());
        bool saveFlash = HasFlag(args, L"--save");
        std::string ignored;
        cfg.Save(ignored);
        LightingApplyResult res = hub.ApplyLighting(LightingRequest::FromConfig(cfg, saveFlash));
        PrintStdoutUtf8((res.AllSucceeded() ? "OK: " : "ERR: ") + res.BuildStatusSummary("RGB applied") + "\r\n");
        return res.AllSucceeded() ? 0 : 1;
    }

    if (cmd == "--fan-profile" && args.size() >= 2) {
        std::string canonical;
        std::string rawProf = WideToUtf8(args[1]);
        if (!AppConfig::TryParseFanProfile(rawProf, canonical)) {
            PrintStderrUtf8("ERR: 无效的风扇档位 \"" + rawProf + "\"，有效值: Bios | Silent | Standard | Turbo | Full | Custom\r\n");
            return 2;
        }
        AppConfig cfg = AppConfig::Load();
        std::string err;
        bool ok = hub.ApplyFanProfile(canonical, cfg.customChannels, err);
        if (ok) {
            cfg.fanProfile = canonical;
            std::string ignored;
            cfg.Save(ignored);
            PrintStdoutUtf8("OK: Fan profile " + canonical + "\r\n");
            return 0;
        }
        PrintStderrUtf8("ERR: " + err + "\r\n");
        return 1;
    }

    PrintStdoutUtf8(
        "CheCore Native C++20 Control Center CLI:\r\n"
        "  --probe [--out file.json]                   Probe Mouse HID++, IT5701, IT8689E & DDR5\r\n"
        "  --set-dpi <100..25600>                      Set Logitech mouse DPI\r\n"
        "  --set-rate <125|250|500|1000>               Set Logitech mouse polling rate (Hz)\r\n"
        "  --lights-off | --lights-on                  Master toggle motherboard & RAM lights\r\n"
        "  --rgb <mode> <#RRGGBB> [bri] [spd] [--save] Set RGB effect\r\n"
        "  --fan-profile <Bios|Silent|Standard|Turbo|Full>\r\n"
        "  --diag-ram [#RRGGBB] [--out file.json]      Diagnose ENE 6K5830 DDR5 RAM RGB\r\n"
        "  --render-preview <png> <light|dark> [--expanded]\r\n"
    );
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    EnablePerMonitorDpiV2();

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args;
    if (argv) {
        for (int i = 1; i < argc; i++) args.emplace_back(argv[i]);
        LocalFree(argv);
    }

    bool isStartup = false;
    bool skipElevate = false;
    DWORD waitPid = 0;

    if (!args.empty()) {
        std::string first = ToLowerAscii(WideToUtf8(args[0]));
        if (first == "--startup") {
            isStartup = true;
            skipElevate = true;
        } else if (first == "--elevated" || first == "--no-elevate") {
            skipElevate = true;
            std::wstring wp = FindFlagValue(args, L"--wait-pid");
            if (!wp.empty()) waitPid = (DWORD)_wtoi(wp.c_str());
        } else {
            return RunCli(args);
        }
    }

    if (waitPid > 0) {
        WaitForParentExit(waitPid, 4000);
    } else if (SignalExistingInstance()) {
        // Check existing instance BEFORE triggering UAC
        return 0;
    }

    if (!skipElevate && !IsAdministrator()) {
        std::wstring exe = GetExePath();
        wchar_t argBuf[96];
        std::swprintf(argBuf, 96, L"--elevated --wait-pid %lu", (unsigned long)GetCurrentProcessId());
        if ((INT_PTR)ShellExecuteW(nullptr, L"runas", exe.c_str(), argBuf, nullptr, SW_SHOWNORMAL) > 32) {
            return 0;
        }
        // User declined UAC -> continue cleanly in user-mode (mouse + motherboard HID lighting still active)
    }

    UniqueHandle singleMtx(CreateMutexW(nullptr, TRUE, kSingleInstanceMutex));
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        SignalExistingInstance();
        return 0;
    }

    TrayDaemon daemon(isStartup);
    return daemon.Run();
}
