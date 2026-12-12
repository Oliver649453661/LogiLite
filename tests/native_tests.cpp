#include "../src/d2d_panel.hpp"
#include "../src/panel_state.hpp"
#include "../src/tray_icon.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>
#include <thread>

namespace checore {
using namespace panel;

namespace {
void Print(const std::string& text) {
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text.data(), DWORD(text.size()), &written, nullptr);
}

int Difference(const uint32_t* first, const uint32_t* second, int stride, RECT area) {
    int changed = 0;
    for (int y = area.top; y < area.bottom; ++y) {
        for (int x = area.left; x < area.right; ++x) {
            int i = y * stride + x;
            if (first[i] == second[i]) continue;
            for (int shift : {0, 8, 16, 24}) {
                int a = (first[i] >> shift) & 255, b = (second[i] >> shift) & 255;
                if (std::abs(a - b) > 24) {
                    ++changed;
                    break;
                }
            }
        }
    }
    return changed;
}
} // namespace

bool D2dPanelApp::SelfTest(std::string& report) {
    int assertions = 0, frames = 0, maxSliceDiff = 0, maxScrollDiff = 0;
    std::string context;
    auto check = [&](bool pass, const char* expression, int line) {
        ++assertions;
        if (pass) return true;
        report = "FAIL " + context + " at line " + std::to_string(line) + ": " + expression + "\r\n";
        return false;
    };
#define REQUIRE(test)                                                                                              \
    do {                                                                                                           \
        if (!check((test), #test, __LINE__)) return false;                                                         \
    } while (false)
    // No daemon, IPC, config files or hardware workers are started in this executable.
    for (int dpi : {96, 120, 144, 168, 192, 240}) {
        for (bool dark : {false, true}) {
            D2dPanelApp a(0, 0, true);
            a._useDwmAcrylic = true;
            a._dpi = float(dpi);
            a._isDark = dark;
            a.PopulateSample();
            a.SyncLiveSlidersFromState();
            REQUIRE(a.InitGraphics());
            const float sc = dpi / 96.0f;
            for (auto page : {Page::Mouse, Page::Cooling, Page::Lighting}) {
                for (int state : {0, 1, 2, 3}) {
                    context = std::to_string(dpi) + " DPI " + (dark ? "dark" : "light") + " page " +
                              std::to_string(int(page)) + " state " + std::to_string(state);
                    a._page = page;
                    a._dpiFineTuneOpen = state == 1;
                    a._showAllFans = state == 2;
                    a._fanDrawerOpen = state == 1 || state == 2;
                    a._selectedFanIndex = state == 2 ? 1 : 0;
                    a._confirmFlashVisible = a._confirmLightVisible = state == 2;
                    a._config.syncRamWithMotherboard = state == 0;
                    a._snap.fans.channels[1].isAuto = state != 2;
                    a._workAreaPx = {};
                    a._scrollOffset = 0;
                    a.SyncLiveSlidersFromState();
                    if (state == 3) a.PopulateSample(true);
                    REQUIRE(a.LayoutAndPaint(false));
                    ++frames;
                    REQUIRE(a._layout.MaxScroll() == 0);
                    REQUIRE(a.Hit(CID_PAGE_MOUSE) && a.Hit(CID_PAGE_COOLING) && a.Hit(CID_PAGE_LIGHTING));
                    REQUIRE(bool(a.Hit(CID_DPI_SLIDER)) == (page == Page::Mouse));
                    REQUIRE(bool(a.Hit(CID_FAN_PROFILE_0)) == (page == Page::Cooling));
                    REQUIRE(bool(a.Hit(CID_LIGHT_BRI_SLIDER)) == (page == Page::Lighting));
                    std::array<bool, CID_COUNT> registered{};
                    for (const auto& h : a._hits) {
                        REQUIRE(h.id > CID_NONE && h.id < CID_COUNT && !registered[h.id]);
                        registered[h.id] = true;
                        REQUIRE(h.x >= 0 && h.x + h.w <= kChassisW && h.w >= 20 && h.h >= 20);
                        REQUIRE(!h.inScrollArea ||
                                (h.y >= a._layout.ViewTop() && h.y + h.h <= a._layout.FooterY()));
                        REQUIRE(a.HitTest(h.x + h.w / 2, h.y + h.h / 2) == h.id);
                    }
                    if (state == 3) {
                        if (page == Page::Mouse)
                            REQUIRE(!a.Hit(CID_FLASH_SLOT1)->enabled && !a.Hit(CID_DPI_SLIDER)->enabled);
                        if (page == Page::Cooling)
                            REQUIRE(!a.Hit(CID_FAN_PROFILE_1)->enabled && a.Hit(CID_ADMIN_ELEVATE));
                        if (page == Page::Lighting)
                            REQUIRE(!a.Hit(CID_LIGHT_SAVE_FLASH)->enabled && !a.Hit(CID_RAM_ENABLE_TOGGLE));
                    }
                    // Repaint on displaced tile boundaries. This catches a text row
                    // incorrectly culled when it spans two tiles at just one DPI.
                    auto* px = static_cast<uint32_t*>(a._dibBits);
                    std::vector<uint32_t> original(px, px + a._surfPxW * a._surfPxH);
                    RECT body{LONG(10 * sc), LONG(kHeaderH * sc) + 2, a._surfPxW - LONG(10 * sc),
                              LONG(a._layout.FooterY() * sc) - 2};
                    REQUIRE(a.LayoutAndPaint(false, &body));
                    int diff = Difference(original.data(), px, a._surfPxW, body);
                    maxSliceDiff = std::max(diff, maxSliceDiff);
                    context += " sliceDiff " + std::to_string(diff);
                    // Small coverage differences on antialiased edges are expected.
                    REQUIRE(diff < 64);

                    a._workAreaPx = {0, 0, LONG(1000 * sc), LONG(430 * sc)};
                    REQUIRE(a.LayoutAndPaint(false));
                    REQUIRE(a._layout.MaxScroll() > 100);
                    int baseY = int(std::lround(a._layout.ViewTop() * sc));
                    int endY = int(std::lround(a._layout.FooterY() * sc));
                    px = static_cast<uint32_t*>(a._dibBits);
                    original.assign(px, px + a._surfPxW * a._surfPxH);
                    REQUIRE(a.TryFastScroll(0, 34, false));
                    REQUIRE(std::abs(a._scrollOffset - 34) < 0.51f);
                    REQUIRE(std::memcmp(px, original.data(), sizeof(uint32_t) * a._surfPxW * baseY) == 0);
                    REQUIRE(std::memcmp(px + endY * a._surfPxW, original.data() + endY * a._surfPxW,
                                        sizeof(uint32_t) * a._surfPxW * (a._surfPxH - endY)) == 0);
                    const auto* bottom = a.Hit(page == Page::Mouse     ? CID_FLASH_SLOT1
                                               : page == Page::Cooling ? CID_FAN_PROFILE_0
                                                                       : CID_LIGHT_BRI_SLIDER);
                    REQUIRE(bottom);
                    if (bottom->y >= a._layout.FooterY())
                        REQUIRE(a.HitTest(bottom->x + 3, bottom->y + 5) != bottom->id);
                    RECT view{LONG(10 * sc), baseY, a._surfPxW - LONG(10 * sc), endY};
                    REQUIRE(!a._heroPixels.empty() && a._heroPixels.size() * sizeof(uint32_t) <= 512 * 1024);
                    REQUIRE(a.TryFastScroll(a._scrollOffset, 0, false));
                    REQUIRE(Difference(original.data(), px, a._surfPxW, view) < 64);
                    REQUIRE(a.TryFastScroll(a._scrollOffset, 34, false));
                    original.assign(px, px + a._surfPxW * a._surfPxH);
                    REQUIRE(a.LayoutAndPaint(false));
                    REQUIRE(a._heroPixels.empty());
                    int scrollDiff = Difference(original.data(), px, a._surfPxW, view);
                    maxScrollDiff = std::max(scrollDiff, maxScrollDiff);
                    context += " scrollDiff " + std::to_string(scrollDiff);
                    REQUIRE(scrollDiff < 64);
                    if (state != 3) {
                        auto last = page == Page::Mouse     ? CID_FLASH_SLOT1
                                    : page == Page::Cooling ? CID_FAN_TILE_4
                                                            : CID_RAM_ENABLE_TOGGLE;
                        a.Reveal(last);
                        REQUIRE(a.LayoutAndPaint(false));
                        auto* hit = a.Hit(last);
                        REQUIRE(hit && a.HitTest(hit->x + hit->w / 2, hit->y + hit->h / 2) == last);
                    }
                    if (state == 3) a.PopulateSample();
                }
            }
        }
    }
    context = "keyboard, input and command guards";
    D2dPanelApp a(0, 0, true);
    a._useDwmAcrylic = true;
    a.PopulateSample();
    a.SyncLiveSlidersFromState();
    auto click = [&](ControlId id) {
        const auto* hit = a.Hit(id);
        if (!hit || !hit->enabled) return false;
        a.HandleClick(id);
        return a.LayoutAndPaint(false);
    };
    REQUIRE(a.LayoutAndPaint(false));
    REQUIRE(click(CID_DPI_FINETUNE_TOGGLE));
    REQUIRE(click(CID_DPI_CUSTOM_INPUT));
    for (wchar_t c : std::wstring_view(L"3124")) a.HandleChar(c);
    REQUIRE(a._dpiEditText == "3124");
    a.HandleKeyDown(VK_RETURN);
    REQUIRE(a._pendingDpi == 3100 && a._focusedInput == CID_NONE);
    REQUIRE(click(CID_DPI_PRESET_2) && a._pendingDpi == 3000);
    REQUIRE(click(CID_RATE_0) && a._snap.mouse.currentReportRateHz == 125);
    REQUIRE(click(CID_FLASH_SLOT1) && a.Hit(CID_CONFIRM_NO));
    REQUIRE(click(CID_CONFIRM_NO) && !a.Hit(CID_CONFIRM_YES));
    REQUIRE(click(CID_PAGE_COOLING));
    REQUIRE(click(CID_FAN_TILE_0));
    REQUIRE(a.Hit(CID_FAN_DRAWER_MANUAL) && !a.Hit(CID_FAN_DRAWER_MANUAL)->enabled);
    REQUIRE(click(CID_FAN_ALL_TOGGLE));
    for (int i : {0, 4, 5}) {
        if (a._selectedFanIndex != i) REQUIRE(click(ControlId(CID_FAN_TILE_0 + i)));
        REQUIRE(!a.Hit(CID_FAN_DRAWER_MANUAL)->enabled);
        a._keyFocus = CID_FAN_CURVE_FULL_TEMP;
        a._liveCurveFullTemp = 80;
        a.HandleKeyDown(VK_RIGHT);
        REQUIRE(a._liveCurveFullTemp == 80);
    }
    a._snap.fans.hasTrustedBiosBaseline = false;
    REQUIRE(a.LayoutAndPaint(false) && !a.Hit(CID_FAN_PROFILE_0)->enabled);
    REQUIRE(click(CID_PAGE_LIGHTING));
    REQUIRE(click(CID_LIGHT_HEX_INPUT));
    for (wchar_t c : std::wstring_view(L"#fa6b07")) a.HandleChar(c);
    REQUIRE(a._hexEditText == "#FA6B07");
    a._caretVisible = false;
    REQUIRE(a.LayoutAndPaint(false));
    auto* pixels = static_cast<uint32_t*>(a._dibBits);
    std::vector<uint32_t> background(pixels, pixels + a._surfPxW * a._surfPxH);
    for (int i = 0; i < 6; ++i) {
        a._caretVisible = !a._caretVisible;
        REQUIRE(a.ToggleCaretDirectPixels(false));
        REQUIRE((std::memcmp(pixels, background.data(), background.size() * 4) != 0) == a._caretVisible);
    }
    a._caretVisible = true;
    a.HandleKeyDown(VK_RETURN);
    REQUIRE(a._config.mbColorHex == "#FA6B07");
    REQUIRE(click(CID_LIGHT_SAVE_FLASH) && a._confirmLightVisible);
    REQUIRE(click(CID_LIGHT_CANCEL) && !a._confirmLightVisible);
    REQUIRE(click(CID_RAM_SYNC_BTN) && a.Hit(CID_RAM_BRI_SLIDER));
    REQUIRE(click(CID_RAM_SWATCH_3) && a._config.ramColorHex == "#2563EB");
    REQUIRE(click(CID_PAGE_MOUSE) && a._focusedInput == CID_NONE);
    a.MoveKeyboardFocus(1);
    REQUIRE(a.Hit(a._keyFocus) && a.Hit(a._keyFocus)->enabled);
    REQUIRE(a._mouseQ.empty() && a._mbQ.empty() && !a._hasCoalescedLight);
    REQUIRE(!a._pendingConfig && !a._shm.IsOpen());

    context = "zero brightness, cancellation, focus and startup switch";
    a.SelectPage(Page::Lighting);
    REQUIRE(a.LayoutAndPaint(false));
    a._config.mbBrightness = 65;
    a.SetMasterLighting(true);
    a._config.mbBrightness = 0;
    a.SetMasterLighting(false);
    REQUIRE(click(CID_LIGHT_MASTER_TOGGLE) && a._config.mbBrightness == 65 && a._config.lightsEnabled);
    REQUIRE(click(CID_LIGHT_SAVE_FLASH) && a._confirmLightVisible);
    REQUIRE(click(CID_LIGHT_SWATCH_2) && !a._confirmLightVisible && a._config.mbColorHex == "#38BDF8");
    REQUIRE(click(CID_AUTOSTART_TOGGLE) && a._autoStartChecked);
    REQUIRE(click(CID_LIGHT_HEX_INPUT));
    a.HandleChar(L'E');
    a.HandleKeyDown(VK_RETURN);
    REQUIRE(a._focusedInput == CID_LIGHT_HEX_INPUT && a._config.mbColorHex == "#38BDF8");
    a.HandleKeyDown(VK_ESCAPE);
    REQUIRE(a._focusedInput == CID_NONE);
    REQUIRE(click(CID_PAGE_MOUSE));
    a._draggingSlider = CID_DPI_SLIDER;
    a._dpiBeforeDrag = a._pendingDpi;
    a._pendingDpi = 500;
    a.HandleKeyDown(VK_ESCAPE);
    REQUIRE(a._pendingDpi == a._dpiBeforeDrag && a._draggingSlider == CID_NONE);

    context = "mouse FIFO and DPI coalescing";
    std::vector<int> completed;
    for (int i : {1, 2, 3, 4, 5, 6, 7}) {
        a.QueueMouseWrite([&, i](uint64_t) { completed.push_back(i); }, i != 3 && i != 6);
    }
    while (!a._mouseQ.empty()) {
        auto work = std::move(a._mouseQ.front());
        a._mouseQ.pop();
        work.run(work.gen);
    }
    const std::vector<int> expected{2, 3, 5, 6, 7};
    REQUIRE(completed == expected);

    context = "snapshot consistency";
    const auto mapping = std::wstring(L"Local\\CheCore_Test_") + std::to_wstring(GetCurrentProcessId());
    SnapshotShmClient reader, mouseWriter, boardWriter;
    REQUIRE(reader.OpenOrCreate(true, mapping.c_str()));
    REQUIRE(mouseWriter.OpenOrCreate(false, mapping.c_str()));
    REQUIRE(boardWriter.OpenOrCreate(false, mapping.c_str()));
    std::atomic<int> done = 0;
    std::thread first([&] {
        MouseSnapshot ms;
        ms.connected = true;
        ms.hasDpi = true;
        ms.hasReportRate = true;
        for (int i = 1; i <= 4000; ++i) {
            ms.currentDpi = i;
            ms.currentReportRateHz = i * 2;
            mouseWriter.WriteMouse(ms);
        }
        ++done;
    });
    std::thread second([&] {
        SystemSnapshot mb;
        mb.fans.connected = true;
        for (int i = 1; i <= 4000; ++i) {
            mb.fans.cpuTempC = i;
            mb.fans.systemTempC = -i;
            boardWriter.WriteMotherboard(mb, false);
        }
        ++done;
    });
    SharedSnapshotShm sample{};
    int copies = 0;
    bool consistent = true;
    while (done.load() != 2) {
        if (reader.ReadCopy(sample)) {
            ++copies;
            consistent &= !(sample.seq & 1) && sample.mouseReportRateHz == 2 * sample.mouseCurrentDpi &&
                          sample.cpuTempC == -sample.sysTempC;
        }
        SwitchToThread();
    }
    first.join();
    second.join();
    REQUIRE(consistent && copies > 0);
    REQUIRE(reader.ReadCopy(sample) && sample.mouseCurrentDpi == 4000 && sample.cpuTempC == 4000);
    mouseWriter.WriteMouseSetting(4800, 1000);
    reader.SetAutoStartState(true);
    REQUIRE(reader.ReadCopy(sample) && sample.mouseCurrentDpi == 4800 && sample.mouseReportRateHz == 1000 &&
            sample.autoStartState == 2 && sample.cpuTempC == 4000);

    context = "hardware-independent helpers";
    AppConfig cfg;
    cfg.dpiPresets[0] = -1;
    cfg.dpiPresets[1] = 30001;
    for (auto& c : cfg.customChannels) {
        c.customManual = true;
        c.startPercent = 1;
        c.fullTempC = 110;
    }
    cfg.Normalize();
    REQUIRE(cfg.dpiPresets[0] == 100 && cfg.dpiPresets[1] == 25600);
    for (int i : {0, 4, 5}) {
        const auto& c = cfg.customChannels[i];
        REQUIRE(!c.customManual && c.startPercent >= 25 && c.fullTempC <= 80);
    }
    REQUIRE(AppConfig::NormalizeHex(" 123abf ", "") == "#123ABF");
    REQUIRE(AppConfig::NormalizeHex("#xxxxxx", "").empty());
    REQUIRE(HidppClient::Crc16Ccitt(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0x29B1);
    MouseSnapshot mouse = a._snap.mouse;
    for (int size : {16, 20, 24, 32, 40, 48})
        for (bool light : {true, false}) {
            std::vector<uint32_t> pixels(size * size);
            for (int mode = 0; mode < 5; ++mode) {
                mouse.connected = mode > 0;
                mouse.hasBattery = mode > 1;
                mouse.batteryPercent = mode == 2 ? 8 : 88;
                mouse.chargingState = mode == 4 ? ChargingState::Recharging : ChargingState::Discharging;
                RasterizeBattery(pixels.data(), size, mouse, 20, light);
                int opaque = 0;
                for (auto pixel : pixels) {
                    unsigned alpha = pixel >> 24;
                    if (alpha == 255) ++opaque;
                    REQUIRE(((pixel >> 16) & 255) <= alpha && ((pixel >> 8) & 255) <= alpha &&
                            (pixel & 255) <= alpha);
                }
                context = "Tray " + std::to_string(size) + "px, mode " + std::to_string(mode) +
                          " opaque=" + std::to_string(opaque);
                REQUIRE(opaque >= size && !pixels.front() && !pixels.back());
            }
        }
    context = "hidden Win32 window";
    WNDCLASSW cls{};
    cls.lpfnWndProc = WndProcThunk;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"CheCore_Offline_Test_Window";
    REQUIRE(RegisterClassW(&cls));
    HWND hw = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls.lpszClassName, L"CheCore test", WS_POPUP, 0,
                              0, 1, 1, nullptr, nullptr, cls.hInstance, &a);
    REQUIRE(hw && !IsWindowVisible(hw));
    a._workAreaPx = {0, 0, 1920, 1080};
    a._useDwmAcrylic = a.ApplyDwmBackdrop();
    if (!a._useDwmAcrylic) SetWindowLongPtrW(hw, GWL_EXSTYLE, WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
    REQUIRE(a.LayoutAndPaint(true));
    for (int i = 0; i < 6; ++i) {
        auto* nav = a.Hit(ControlId(CID_PAGE_MOUSE + (i + 1) % 3));
        REQUIRE(nav);
        auto pos = MAKELPARAM(int((nav->x + nav->w / 2) * a._dpi / 96), int((nav->y + nav->h / 2) * a._dpi / 96));
        SendMessageW(hw, WM_LBUTTONDOWN, MK_LBUTTON, pos);
        SendMessageW(hw, WM_LBUTTONUP, 0, pos);
        SendMessageW(hw, WM_APP_PAINT_PANEL, 0, 0);
        REQUIRE(a._page == Page((i + 1) % 3) && !IsWindowVisible(hw));
        // A page change animates the underline. Idle trimming must wait for
        // the spring to settle even when another part of the panel repaints.
        if (a._selectionAnimating) {
            a.RepaintFooter();
            SendMessageW(hw, WM_TIMER, kTimerIdleTrim, 0);
            REQUIRE(a._rt && a._selectionAnimating);
            for (int frame = 0; frame < 60 && a._selectionAnimating; ++frame) {
                a._lastFrameTick = GetTickCount64() - 32;
                SendMessageW(hw, WM_TIMER, kTimerAnim, 0);
            }
            REQUIRE(!a._selectionAnimating);
        }
        SendMessageW(hw, WM_TIMER, kTimerIdleTrim, 0);
        REQUIRE(!a._rt && a._frameValid && a._d2dFactory);
        if (i == 3) {
            SendMessageW(hw, WM_TIMER, kTimerDeepHibernate, 0);
            REQUIRE(!a._d2dFactory && !a._dwriteFactory && a._frameValid);
        }
        REQUIRE(a.LayoutAndPaint(true));
    }
    SendMessageW(hw, WM_APP_CLOSE_PANEL, 0, 0);
    REQUIRE(!a._hwnd && !IsWindow(hw));
    REQUIRE(UnregisterClassW(cls.lpszClassName, cls.hInstance));

    report = "PASS " + std::to_string(frames) + " layout cases, " + std::to_string(assertions) +
             " checks, max slice/scroll deviation " + std::to_string(maxSliceDiff) + "/" +
             std::to_string(maxScrollDiff) + " pixels\r\n";
    return true;
#undef REQUIRE
}

} // namespace checore

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    std::string report;
    bool ok = checore::D2dPanelApp::SelfTest(report);
    checore::Print(report);
    return ok ? 0 : 1;
}
