#include "d2d_panel.hpp"
#include "d2d_icons.hpp"
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <windowsx.h>
#include <psapi.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <memory>
#include <numeric>

namespace checore {

namespace {

// Inline GUIDs for WIC & D2D/DWrite so we never statically import ole32/d2d1/dwrite into the daemon IAT
static const GUID kClsidWicFactory   = { 0xcacaf262, 0x9370, 0x4615, { 0xa1, 0x3b, 0x9f, 0x55, 0x39, 0xda, 0x4c, 0x0a } };
static const GUID kIidWicFactory     = { 0xec5ec8a9, 0xc395, 0x4314, { 0x9c, 0x77, 0x54, 0xd7, 0xa9, 0x35, 0xff, 0x70 } };
static const GUID kWicFmt32bppPBGRA  = { 0x6fddc324, 0x4e03, 0x4bfe, { 0xb1, 0x85, 0x3d, 0x77, 0x76, 0x8d, 0xc9, 0x10 } };
static const GUID kWicContainerPng   = { 0x1b7cfaf4, 0x713f, 0x473c, { 0xbb, 0xcd, 0x61, 0x37, 0x42, 0x5f, 0xae, 0xaf } };
static const GUID kIidD2D1Factory    = { 0x06152247, 0x6f50, 0x465a, { 0x92, 0x45, 0x11, 0x8b, 0xfd, 0x3b, 0x60, 0x07 } };
static const GUID kIidDWriteFactory  = { 0xb859ee5a, 0xd838, 0x4b5b, { 0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48 } };

struct DwmMargins { int cxLeftWidth, cxRightWidth, cyTopHeight, cyBottomHeight; };

struct DynGfxApi {
    HMODULE d2d1 = nullptr;
    HMODULE dwrite = nullptr;
    HMODULE ole32 = nullptr;
    HMODULE dwmapi = nullptr;
    HRESULT (WINAPI* pD2D1CreateFactory)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS*, void**) = nullptr;
    HRESULT (WINAPI* pDWriteCreateFactory)(DWRITE_FACTORY_TYPE, REFIID, IUnknown**) = nullptr;
    HRESULT (WINAPI* pCoInitializeEx)(LPVOID, DWORD) = nullptr;
    void    (WINAPI* pCoUninitialize)() = nullptr;
    HRESULT (WINAPI* pCoCreateInstance)(REFCLSID, LPUNKNOWN, DWORD, REFIID, LPVOID*) = nullptr;
    HRESULT (WINAPI* pDwmExtendFrameIntoClientArea)(HWND, const DwmMargins*) = nullptr;
    HRESULT (WINAPI* pDwmSetWindowAttribute)(HWND, DWORD, LPCVOID, DWORD) = nullptr;
    bool loaded = false;

    bool EnsureLoaded() {
        if (loaded) return true;
        if (!d2d1) d2d1 = LoadLibraryW(L"d2d1.dll");
        if (!dwrite) dwrite = LoadLibraryW(L"dwrite.dll");
        if (!dwmapi) dwmapi = LoadLibraryW(L"dwmapi.dll");
        if (!d2d1 || !dwrite) return false;
        pD2D1CreateFactory = reinterpret_cast<decltype(pD2D1CreateFactory)>(reinterpret_cast<void*>(GetProcAddress(d2d1, "D2D1CreateFactory")));
        pDWriteCreateFactory = reinterpret_cast<decltype(pDWriteCreateFactory)>(reinterpret_cast<void*>(GetProcAddress(dwrite, "DWriteCreateFactory")));
        if (dwmapi && !pDwmSetWindowAttribute) {
            pDwmExtendFrameIntoClientArea = reinterpret_cast<decltype(pDwmExtendFrameIntoClientArea)>(reinterpret_cast<void*>(GetProcAddress(dwmapi, "DwmExtendFrameIntoClientArea")));
            pDwmSetWindowAttribute = reinterpret_cast<decltype(pDwmSetWindowAttribute)>(reinterpret_cast<void*>(GetProcAddress(dwmapi, "DwmSetWindowAttribute")));
        }
        loaded = pD2D1CreateFactory && pDWriteCreateFactory;
        return loaded;
    }

    void UnloadD2D() {
        // Free d2d1.dll (and its transitively loaded D3D10Warp/d3d11 stack) while panel idles on its cached DIB
        if (d2d1) {
            FreeLibrary(d2d1);
            d2d1 = nullptr;
            pD2D1CreateFactory = nullptr;
        }
        if (dwrite) {
            FreeLibrary(dwrite);
            dwrite = nullptr;
            pDWriteCreateFactory = nullptr;
        }
        loaded = false;
    }

    bool EnsureCom() {
        if (!ole32) {
            ole32 = LoadLibraryW(L"ole32.dll");
            if (!ole32) return false;
            pCoInitializeEx = reinterpret_cast<decltype(pCoInitializeEx)>(reinterpret_cast<void*>(GetProcAddress(ole32, "CoInitializeEx")));
            pCoUninitialize = reinterpret_cast<decltype(pCoUninitialize)>(reinterpret_cast<void*>(GetProcAddress(ole32, "CoUninitialize")));
            pCoCreateInstance = reinterpret_cast<decltype(pCoCreateInstance)>(reinterpret_cast<void*>(GetProcAddress(ole32, "CoCreateInstance")));
        }
        return pCoInitializeEx && pCoUninitialize && pCoCreateInstance;
    }
};

DynGfxApi& Gfx() {
    static DynGfxApi api;
    return api;
}

bool MbVisualEquals(const SystemSnapshot& a, const SystemSnapshot& b) {
    if (a.isAdmin != b.isAdmin) return false;
    if (a.motherboardRgb.connected != b.motherboardRgb.connected) return false;
    if (a.ramRgb.available != b.ramRgb.available || a.ramRgb.dimms.size() != b.ramRgb.dimms.size()) return false;
    const auto& fa = a.fans;
    const auto& fb = b.fans;
    if (fa.connected != fb.connected || fa.cpuTempC != fb.cpuTempC || fa.systemTempC != fb.systemTempC ||
        fa.vrmTempC != fb.vrmTempC || fa.pchTempC != fb.pchTempC || fa.channels.size() != fb.channels.size())
        return false;
    for (size_t i = 0; i < fa.channels.size(); ++i) {
        const auto& ca = fa.channels[i];
        const auto& cb = fb.channels[i];
        if (ca.rpm != cb.rpm || ca.isAuto != cb.isAuto || ca.effectivePercent != cb.effectivePercent ||
            ca.isPresent != cb.isPresent || ca.startTempC != cb.startTempC || ca.fullTempC != cb.fullTempC ||
            ca.startPercent != cb.startPercent || ca.hasExtraVectors != cb.hasExtraVectors)
            return false;
    }
    return true;
}

bool MouseVisualEquals(const MouseSnapshot& a, const MouseSnapshot& b) {
    if (a.connected != b.connected || a.isWired != b.isWired ||
        a.hasBattery != b.hasBattery || a.batteryPercent != b.batteryPercent || a.chargingState != b.chargingState ||
        a.hasDpi != b.hasDpi || a.currentDpi != b.currentDpi ||
        a.hasReportRate != b.hasReportRate || a.currentReportRateHz != b.currentReportRateHz ||
        a.hasOnboardProfiles != b.hasOnboardProfiles || a.isOnboardMode != b.isOnboardMode ||
        a.hasSlot1Data != b.hasSlot1Data || a.deviceName != b.deviceName || a.protocolVersion != b.protocolVersion)
        return false;
    if (a.hasSlot1Data) {
        if (a.onboardSlot1DefaultIndex != b.onboardSlot1DefaultIndex ||
            a.onboardSlot1ReportRateHz != b.onboardSlot1ReportRateHz)
            return false;
        for (int i = 0; i < 5; ++i) {
            if (a.onboardSlot1Dpis[i] != b.onboardSlot1Dpis[i]) return false;
        }
    }
    return true;
}

static inline D2D1_COLOR_F Argb(unsigned int argb) {
    return D2D1::ColorF(
        ((argb >> 16) & 0xFF) / 255.0f,
        ((argb >> 8) & 0xFF) / 255.0f,
        (argb & 0xFF) / 255.0f,
        ((argb >> 24) & 0xFF) / 255.0f
    );
}

static inline D2D1_COLOR_F RgbColor(uint8_t r, uint8_t g, uint8_t b, float a = 1.0f) {
    return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a);
}

static inline float ClampF(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

D2D1_ROUNDED_RECT RoundRect(float x, float y, float w, float h, float radius) {
    return D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), radius, radius);
}

struct SegmentOption {
    std::wstring label;
    bool enabled = true;
    std::wstring tooltip{};
};

static const char* kSwatchHexes[8] = {
    "#DCEEFF", "#FFFFFF", "#38BDF8", "#2563EB",
    "#22C55E", "#F59E0B", "#EF4444", "#A855F7"
};
static const wchar_t* kSwatchNamesW[8] = {
    L"冰雕雪白", L"纯白", L"极光冰蓝", L"钴蓝",
    L"翡翠绿", L"暖琥珀", L"珊瑚红", L"星云紫"
};
static const char* kSwatchNamesU8[8] = {
    "冰雕雪白", "纯白", "极光冰蓝", "钴蓝",
    "翡翠绿", "暖琥珀", "珊瑚红", "星云紫"
};
static const char* kMbModeIds[5] = { "Static", "Pulse", "ColorCycle", "Wave", "Flash" };
static const wchar_t* kMbModeLabelsW[5] = { L"常亮", L"呼吸", L"循环", L"波浪", L"闪烁" };
static const char* kMbModeLabelsU8[5] = { "常亮", "呼吸", "循环", "波浪", "闪烁" };

static const char* kFanProfIds[5] = { "Bios", "Silent", "Standard", "Turbo", "Full" };
static const wchar_t* kFanProfLabelsW[5] = { L"BIOS", L"静音", L"标准", L"性能", L"满速" };
static const char* kFanProfLabelsU8[5] = { "BIOS", "静音", "标准", "性能", "满速" };
static const int kRateVals[4] = { 125, 250, 500, 1000 };

static constexpr float kShadowPadL = 18.0f;
static constexpr float kShadowPadT = 16.0f;
static constexpr float kShadowPadR = 18.0f;
static constexpr float kShadowPadB = 20.0f;
static constexpr float kChassisW = 408.0f;
static constexpr float kPadX = 18.0f;
static constexpr float kContentW = kChassisW - kPadX * 2.0f; // 372 DIP
static constexpr float kDockHeight = 108.0f;
static constexpr float kSliderInset = 11.0f; // matches resting Liquid Glass pill half-width (22 DIP / 2)

static constexpr UINT_PTR kTimerAnim = 201;
static constexpr UINT_PTR kTimerMbPoll = 202;
static constexpr UINT_PTR kTimerMousePoll = 203;
static constexpr UINT_PTR kTimerCaret = 204;
static constexpr UINT_PTR kTimerHoverTip = 205;
static constexpr UINT_PTR kTimerIdleTrim = 206;
static constexpr UINT_PTR kTimerDeepHibernate = 207;
static constexpr UINT WM_APP_UI_CALLBACK = WM_APP + 50;
static constexpr UINT WM_APP_PAINT_PANEL = WM_APP + 51;

} // namespace

D2dPanelApp::D2dPanelApp(DWORD ownerPid, int anchorX, int anchorY)
    : _ownerPid(ownerPid), _anchorX(anchorX), _anchorY(anchorY) {
    _config = AppConfig::Load();
    _isDark = _config.ResolveIsDarkTheme();
    _selectedPresetSlot = _config.defaultDpiIndex;
    _pendingDpi = _config.dpiPresets[_selectedPresetSlot];
    _hexEditText = _config.mbColorHex;
    _dpiEditText = std::to_string(_pendingDpi);
    _liveBri = _config.mbBrightness;
    _liveSpd = _config.mbSpeed;
}

D2dPanelApp::~D2dPanelApp() {
    StopAndDrainWorkers();
    ShutdownGraphics();
    _shm.Close();
}

// Analytical damped harmonic spring ported from bilalgursen/liquid-glass controls/glass/physics.ts
bool D2dPanelApp::GlassSpring::Step(float target, float omega, float zeta, float dt) {
    if (!initialized) {
        Snap(target);
        return false;
    }
    if (dt <= 0.0f) {
        return !(std::fabs(x - target) < 5e-4f * std::max(1.0f, std::fabs(target)) && std::fabs(v) < 0.005f);
    }
    const float d = x - target;
    if (zeta > 0.9995f) {
        const float b = v + omega * d;
        const float e = std::exp(-omega * dt);
        x = target + (d + b * dt) * e;
        v = (v - omega * b * dt) * e;
    } else {
        const float wd = omega * std::sqrt(1.0f - zeta * zeta);
        const float b = (v + zeta * omega * d) / wd;
        const float e = std::exp(-zeta * omega * dt);
        const float cs = std::cos(wd * dt);
        const float sn = std::sin(wd * dt);
        const float dx = (d * cs + b * sn) * e;
        x = target + dx;
        v = e * wd * (b * cs - d * sn) - zeta * omega * dx;
    }
    const bool settled = std::fabs(x - target) < 5e-4f * std::max(1.0f, std::fabs(target)) && std::fabs(v) < 0.005f;
    if (settled) {
        x = target;
        v = 0.0f;
    }
    return !settled;
}

float D2dPanelApp::SegmentSelection::Position(int selectedSlot, float dt, bool animate,
                                              bool& activeOut, float& stretchOut, float& landGlowOut, uint32_t frameSeq) {
    if (selectedSlot < 0) {
        targetSlot = -1;
        pos.initialized = false;
        landGlow = 0.0f;
        stretchOut = 0.0f;
        landGlowOut = 0.0f;
        return -1.0f;
    }
    const float target = static_cast<float>(selectedSlot);
    if (!animate || !pos.initialized || targetSlot < 0) {
        targetSlot = selectedSlot;
        pos.Snap(target);
        landGlow = 0.0f;
        stretchOut = 0.0f;
        landGlowOut = 0.0f;
        lastStepSeq = frameSeq;
        return target;
    }
    if (frameSeq == lastStepSeq) {
        dt = 0.0f;
    } else {
        lastStepSeq = frameSeq;
        if (selectedSlot != targetSlot) {
            targetSlot = selectedSlot;
            landGlow = 1.0f; // GLOW_BRIEF landing pulse as the travelling lens arrives
        }
    }
    const bool moving = pos.Step(target, 28.0f, 0.78f, dt); // QUICK tempo spring (~200ms)
    if (dt > 0.0f) {
        if (landGlow > 0.004f) {
            landGlow *= std::exp(-11.0f * dt); // GLOW_BRIEF fadeSpeed = 11
        } else {
            landGlow = 0.0f;
        }
    }
    if (moving || landGlow > 0.0f) activeOut = true;
    stretchOut = ClampF(std::fabs(pos.v) * 0.035f, 0.0f, 0.14f);
    landGlowOut = landGlow;
    return pos.x;
}

void D2dPanelApp::ToggleAnim::Step(bool on, bool pressed, float dt, bool animate, bool& activeOut, uint32_t frameSeq) {
    const float targetPos = on ? 1.0f : 0.0f;
    if (!animate || !pos.initialized) {
        pos.Snap(targetPos);
        lens.Snap(pressed ? 1.0f : 0.0f);
        lastStepSeq = frameSeq;
        return;
    }
    if (frameSeq == lastStepSeq) dt = 0.0f;
    else lastStepSeq = frameSeq;
    const bool travelling = std::fabs(pos.x - targetPos) > 0.08f;
    const bool a = pos.Step(targetPos, 15.0f, 0.70f, dt);       // knobBounce = 0.3
    const bool b = lens.Step((pressed || travelling) ? 1.0f : 0.0f, 16.0f, 0.60f, dt); // PRESS spring
    if (a || b) activeOut = true;
}

D2dPanelApp::Palette D2dPanelApp::GetPalette() const {
    Palette p = {};
    if (_isDark) {
        // True Neutral Obsidian Chassis (Glass on the controls, plain panels — zero blue-purple AI fog)
        p.chassisBg        = 0xEB0B0C0Eu; // translucent smoky neutral over live Win11 DWM Acrylic
        p.dockBg           = 0xF508090Bu;
        p.stageSurface     = 0xFF121316u;
        p.tileSurface      = 0xB8141519u;
        p.tileSelectedBg   = 0x243291FFu;
        p.tileBorder       = 0x16FFFFFFu;
        p.recessedTrack    = 0xCC131418u;
        p.recessedBorder   = 0x14FFFFFFu;
        p.drawerBg         = 0xD4111216u;
        p.inputBg          = 0xE80A0B0Du;
        p.outerBorder      = 0x26FFFFFFu;
        p.topHighlight     = 0x36FFFFFFu;
        p.divider          = 0x14FFFFFFu;
        p.hoverTint        = 0x12FFFFFFu;
        p.pressTint        = 0x1EFFFFFFu;
        p.textPrimary      = 0xFFF4F4F5u; // WCAG AAA on #0B0C0E
        p.textSecondary    = 0xFFA6A7B0u; // WCAG AA (> 7:1)
        p.textMuted        = 0xFF7E808Au; // WCAG AA (> 4.6:1)
        p.accent           = 0xFF3291FFu; // Liquid Glass official --brand blue
        p.accentBright     = 0xFF5CA8FFu;
        p.accentTint       = 0x243291FFu;
        p.accentBorder     = 0x7A3291FFu;
        p.onAccent         = 0xFFFFFFFFu;
        // Clear Liquid Glass (neutral optical specular)
        p.glassClearTop    = 0x32FFFFFFu;
        p.glassClearMid    = 0x14FFFFFFu;
        p.glassClearBot    = 0x1EFFFFFFu;
        p.glassClearRimTop = 0x74FFFFFFu;
        p.glassClearRimMid = 0x1EFFFFFFu;
        p.glassClearRimBot = 0x38FFFFFFu;
        // Tinted Liquid Glass (luminous brand blue)
        p.glassTintedTop   = 0xFF479FFFu;
        p.glassTintedBot   = 0xFF1F74E0u;
        p.glassTintedRimTop= 0x8CFFFFFFu;
        p.glassTintedRimBot= 0x4580C2FFu;
        p.trackRail        = 0x22FFFFFFu;
        p.knobTop          = 0xFFFFFFFFu;
        p.knobBot          = 0xFFE6E8ECu;
        p.knobRim          = 0x44000000u;
        p.emerald          = 0xFF4FD6A0u;
        p.amber            = 0xFFF2C27Bu;
        p.crimson          = 0xFFF58AA6u;
        p.shadowAlpha      = 0.52f;
    } else {
        // True Neutral Porcelain Chassis (aligned with Liquid Glass --background #fbfbfc / --stage #ececee)
        p.chassisBg        = 0xEFFBFBFCu;
        p.dockBg           = 0xF7F2F2F5u;
        p.stageSurface     = 0xFFECECEEu;
        p.tileSurface      = 0xD8F2F3F6u;
        p.tileSelectedBg   = 0x1A2788F5u;
        p.tileBorder       = 0x140B0B0Cu;
        p.recessedTrack    = 0xD8E8E9EDu;
        p.recessedBorder   = 0x140B0B0Cu;
        p.drawerBg         = 0xE6F2F3F6u;
        p.inputBg          = 0xFFFFFFFFu;
        p.outerBorder      = 0x200B0B0Cu;
        p.topHighlight     = 0xE6FFFFFFu;
        p.divider          = 0x140B0B0Cu;
        p.hoverTint        = 0x0B0B0B0Cu;
        p.pressTint        = 0x140B0B0Cu;
        p.textPrimary      = 0xFF0B0B0Cu;
        p.textSecondary    = 0xFF52525Bu;
        p.textMuted        = 0xFF6E6E75u; // WCAG AA (> 4.8:1)
        p.accent           = 0xFF217CEEu; // Crisp AA blue on white & white-on-blue
        p.accentBright     = 0xFF3291FFu;
        p.accentTint       = 0x1A217CEEu;
        p.accentBorder     = 0x6E217CEEu;
        p.onAccent         = 0xFFFFFFFFu;
        // Clear Liquid Glass (bright optical crystal over neutral porcelain)
        p.glassClearTop    = 0xFAFFFFFFu;
        p.glassClearMid    = 0xD6FFFFFFu;
        p.glassClearBot    = 0xECEDEEF2u;
        p.glassClearRimTop = 0xFFFFFFFFu;
        p.glassClearRimMid = 0x380B0B0Cu;
        p.glassClearRimBot = 0xA8FFFFFFu;
        // Tinted Liquid Glass
        p.glassTintedTop   = 0xFF3B95FFu;
        p.glassTintedBot   = 0xFF1A6FD8u;
        p.glassTintedRimTop= 0x99FFFFFFu;
        p.glassTintedRimBot= 0x45124B96u;
        p.trackRail        = 0x220B0B0Cu;
        p.knobTop          = 0xFFFFFFFFu;
        p.knobBot          = 0xFFEEEFF3u;
        p.knobRim          = 0x360B0B0Cu;
        p.emerald          = 0xFF007044u;
        p.amber            = 0xFF954F00u;
        p.crimson          = 0xFFB4234Au;
        p.shadowAlpha      = 0.20f;
    }
    return p;
}

void D2dPanelApp::BrushCache::Release() {
    auto rel = [](auto*& p) { if (p) { p->Release(); p = nullptr; } };
    rel(offscreenBg);
    rel(clearBody);
    rel(clearHoverBody);
    rel(tintedBody);
    rel(tintedHoverBody);
    rel(clearMeniscus);
    rel(tintedMeniscus);
    rel(clearCaustic);
    rel(tintedCaustic);
    rel(clearRim);
    rel(tintedRim);
    rel(knobRest);
    rel(knobLens);
    rel(lensMeniscus);
    rel(toggleFill);
    rel(topSpecBar);
    rel(pressLightClear);
    rel(pressLightTinted);
    valid = false;
}

void D2dPanelApp::EnsureBrushCache(const Palette& pal) {
    if (!_rt) return;
    if (_brushes.valid && _brushes.isDark == _isDark) return;
    _brushes.Release();

    auto makeLin = [&](const D2D1_GRADIENT_STOP* stops, UINT32 count) -> ID2D1LinearGradientBrush* {
        ID2D1GradientStopCollection* sc = nullptr;
        ID2D1LinearGradientBrush* lb = nullptr;
        if (SUCCEEDED(_rt->CreateGradientStopCollection(stops, count, &sc)) && sc) {
            _rt->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 1)), sc, &lb);
            sc->Release();
        }
        return lb;
    };
    auto makeRad = [&](const D2D1_GRADIENT_STOP* stops, UINT32 count) -> ID2D1RadialGradientBrush* {
        ID2D1GradientStopCollection* sc = nullptr;
        ID2D1RadialGradientBrush* rb = nullptr;
        if (SUCCEEDED(_rt->CreateGradientStopCollection(stops, count, &sc)) && sc) {
            _rt->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 0), 1.0f, 1.0f), sc, &rb);
            sc->Release();
        }
        return rb;
    };

    const D2D1_GRADIENT_STOP bgStops[2] = {
        { 0.0f, Argb(_isDark ? 0xFF0E0F12u : 0xFFECEEF2u) },
        { 1.0f, Argb(_isDark ? 0xFF060709u : 0xFFE0E2E8u) }
    };
    _brushes.offscreenBg = makeLin(bgStops, 2);

    const D2D1_COLOR_F c0 = Argb(pal.glassClearTop);
    const D2D1_COLOR_F c1 = Argb(pal.glassClearMid);
    const D2D1_COLOR_F c2 = Argb(pal.glassClearBot);
    const D2D1_GRADIENT_STOP clearStops[3] = { { 0.0f, c0 }, { 0.48f, c1 }, { 1.0f, c2 } };
    _brushes.clearBody = makeLin(clearStops, 3);

    const float boost = _isDark ? 0.06f : 0.04f;
    const D2D1_GRADIENT_STOP clearHovStops[3] = {
        { 0.0f,  D2D1::ColorF(c0.r, c0.g, c0.b, std::min(1.0f, c0.a + boost)) },
        { 0.48f, D2D1::ColorF(c1.r, c1.g, c1.b, std::min(1.0f, c1.a + boost * 0.7f)) },
        { 1.0f,  D2D1::ColorF(c2.r, c2.g, c2.b, std::min(1.0f, c2.a + boost * 0.7f)) }
    };
    _brushes.clearHoverBody = makeLin(clearHovStops, 3);

    const D2D1_COLOR_F tTop = Argb(pal.glassTintedTop);
    const D2D1_COLOR_F tBot = Argb(pal.glassTintedBot);
    const D2D1_COLOR_F tMid = D2D1::ColorF(std::lerp(tTop.r, tBot.r, 0.45f),
                                           std::lerp(tTop.g, tBot.g, 0.45f),
                                           std::lerp(tTop.b, tBot.b, 0.45f), 1.0f);
    const D2D1_GRADIENT_STOP tintedStops[3] = { { 0.0f, tTop }, { 0.48f, tMid }, { 1.0f, tBot } };
    _brushes.tintedBody = makeLin(tintedStops, 3);

    const D2D1_COLOR_F thTop = D2D1::ColorF(std::min(1.0f, tTop.r + 0.05f), std::min(1.0f, tTop.g + 0.05f), std::min(1.0f, tTop.b + 0.05f), 1.0f);
    const D2D1_GRADIENT_STOP tintedHovStops[3] = { { 0.0f, thTop }, { 0.48f, tMid }, { 1.0f, tBot } };
    _brushes.tintedHoverBody = makeLin(tintedHovStops, 3);

    const D2D1_GRADIENT_STOP clearMen[2] = {
        { 0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, _isDark ? 0.19f : 0.76f) },
        { 1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f) }
    };
    _brushes.clearMeniscus = makeLin(clearMen, 2);

    const D2D1_GRADIENT_STOP tintedMen[2] = {
        { 0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.30f) },
        { 1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f) }
    };
    _brushes.tintedMeniscus = makeLin(tintedMen, 2);

    const D2D1_GRADIENT_STOP clearCau[3] = {
        { 0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f) },
        { 0.5f, D2D1::ColorF(1.0f, 1.0f, 1.0f, _isDark ? 0.22f : 0.70f) },
        { 1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f) }
    };
    _brushes.clearCaustic = makeLin(clearCau, 3);

    const D2D1_GRADIENT_STOP tintedCau[3] = {
        { 0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f) },
        { 0.5f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.32f) },
        { 1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f) }
    };
    _brushes.tintedCaustic = makeLin(tintedCau, 3);

    const D2D1_GRADIENT_STOP clearRim[3] = {
        { 0.0f,  Argb(pal.glassClearRimTop) },
        { 0.52f, Argb(pal.glassClearRimMid) },
        { 1.0f,  Argb(pal.glassClearRimBot) }
    };
    _brushes.clearRim = makeLin(clearRim, 3);

    const D2D1_GRADIENT_STOP tintedRim[3] = {
        { 0.0f,  Argb(pal.glassTintedRimTop) },
        { 0.52f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.12f) },
        { 1.0f,  Argb(pal.glassTintedRimBot) }
    };
    _brushes.tintedRim = makeLin(tintedRim, 3);

    const D2D1_COLOR_F kTop = Argb(pal.knobTop);
    const D2D1_COLOR_F kBot = Argb(pal.knobBot);
    const D2D1_GRADIENT_STOP knobRestStops[3] = {
        { 0.0f,  kTop },
        { 0.52f, d2d_icons::WithAlpha(kTop, 0.98f) },
        { 1.0f,  kBot }
    };
    _brushes.knobRest = makeLin(knobRestStops, 3);

    const float lensA = _isDark ? 0.24f : 0.38f;
    const D2D1_GRADIENT_STOP knobLensStops[3] = {
        { 0.0f,  d2d_icons::WithAlpha(kTop, lensA) },
        { 0.52f, d2d_icons::WithAlpha(kTop, lensA * 0.38f) },
        { 1.0f,  d2d_icons::WithAlpha(kBot, lensA * 0.72f) }
    };
    _brushes.knobLens = makeLin(knobLensStops, 3);

    const D2D1_GRADIENT_STOP lMenStops[2] = {
        { 0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.75f) },
        { 1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f) }
    };
    _brushes.lensMeniscus = makeLin(lMenStops, 2);

    const D2D1_GRADIENT_STOP togStops[2] = { { 0.0f, tTop }, { 1.0f, tBot } };
    _brushes.toggleFill = makeLin(togStops, 2);

    const D2D1_GRADIENT_STOP topBarStops[3] = {
        { 0.0f, D2D1::ColorF(1, 1, 1, 0.0f) },
        { 0.5f, Argb(pal.topHighlight) },
        { 1.0f, D2D1::ColorF(1, 1, 1, 0.0f) }
    };
    _brushes.topSpecBar = makeLin(topBarStops, 3);

    const float pClearA = _isDark ? 0.18f : 0.34f;
    const D2D1_GRADIENT_STOP pClearStops[3] = {
        { 0.0f, D2D1::ColorF(1, 1, 1, pClearA) },
        { 0.6f, D2D1::ColorF(1, 1, 1, pClearA * 0.35f) },
        { 1.0f, D2D1::ColorF(1, 1, 1, 0.0f) }
    };
    _brushes.pressLightClear = makeRad(pClearStops, 3);

    const D2D1_GRADIENT_STOP pTintedStops[3] = {
        { 0.0f, D2D1::ColorF(1, 1, 1, 0.28f) },
        { 0.6f, D2D1::ColorF(1, 1, 1, 0.10f) },
        { 1.0f, D2D1::ColorF(1, 1, 1, 0.0f) }
    };
    _brushes.pressLightTinted = makeRad(pTintedStops, 3);

    _brushes.isDark = _isDark;
    _brushes.valid = true;
}

bool D2dPanelApp::ApplyDwmBackdrop() {
    if (!_hwnd || !Gfx().pDwmExtendFrameIntoClientArea || !Gfx().pDwmSetWindowAttribute)
        return false;

    DwmMargins margins = { -1, -1, -1, -1 };
    if (FAILED(Gfx().pDwmExtendFrameIntoClientArea(_hwnd, &margins)))
        return false;

    BOOL darkMode = _isDark ? TRUE : FALSE;
    Gfx().pDwmSetWindowAttribute(_hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &darkMode, sizeof(darkMode));

    DWORD cornerPref = 2 /*DWMWCP_ROUND*/;
    Gfx().pDwmSetWindowAttribute(_hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &cornerPref, sizeof(cornerPref));

    DWORD noBorder = 0xFFFFFFFEu /*DWMWA_COLOR_NONE*/;
    Gfx().pDwmSetWindowAttribute(_hwnd, 34 /*DWMWA_BORDER_COLOR*/, &noBorder, sizeof(noBorder));

    DWORD backdrop = 3 /*DWMSBT_TRANSIENTWINDOW (Win11 Acrylic)*/;
    HRESULT hr = Gfx().pDwmSetWindowAttribute(_hwnd, 38 /*DWMWA_SYSTEMBACKDROP_TYPE*/, &backdrop, sizeof(backdrop));
    return SUCCEEDED(hr);
}

void D2dPanelApp::EnsureFrostNoiseBrush() {
    if (!_rt || _noiseBrush) return;
    constexpr UINT kN = 128;
    std::vector<uint32_t> px(kN * kN);
    uint32_t rng = 0xA0B1C2D3u;
    for (UINT i = 0; i < kN * kN; i++) {
        rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
        // Fine tactile etched-glass frost micro-grain (subtle cool-white speckles)
        uint32_t a = (rng & 0xFFu) % 10u; // alpha 0..9 (~0..3.5%)
        uint32_t v = (rng & 0x100u) ? a : (a * 7u / 10u); // premultiplied BGRA
        px[i] = (a << 24) | (v << 16) | (v << 8) | v;
    }
    D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (SUCCEEDED(_rt->CreateBitmap(D2D1::SizeU(kN, kN), px.data(), kN * 4, &bp, &_noiseBmp)) && _noiseBmp) {
        D2D1_BITMAP_BRUSH_PROPERTIES bbp = D2D1::BitmapBrushProperties(
            D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        _rt->CreateBitmapBrush(_noiseBmp, bbp, &_noiseBrush);
    }
}

bool D2dPanelApp::InitGraphics() {
    if (!Gfx().EnsureLoaded()) return false;

    if (FAILED(Gfx().pD2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, kIidD2D1Factory, nullptr, (void**)&_d2dFactory)) || !_d2dFactory)
        return false;
    if (FAILED(Gfx().pDWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, kIidDWriteFactory, (IUnknown**)&_dwriteFactory)) || !_dwriteFactory)
        return false;

    D2D1_STROKE_STYLE_PROPERTIES ssp = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    _d2dFactory->CreateStrokeStyle(&ssp, nullptr, 0, &_roundStroke);
    if (!_iconCache) _iconCache = new d2d_icons::IconGeometryCache();
    _iconCache->Init(_d2dFactory);
    _curArrow = LoadCursorW(nullptr, IDC_ARROW);
    _curHand  = LoadCursorW(nullptr, IDC_HAND);
    _curIbeam = LoadCursorW(nullptr, IDC_IBEAM);

    auto makeFont = [&](const wchar_t* family, float size, DWRITE_FONT_WEIGHT weight, IDWriteTextFormat** out) {
        _dwriteFactory->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                         DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", out);
        if (*out) {
            (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            (*out)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        }
    };

    const wchar_t* uiFam = L"Segoe UI Variable Display";
    const wchar_t* monoFam = L"Cascadia Mono";
    makeFont(uiFam, 13.2f, DWRITE_FONT_WEIGHT_SEMI_BOLD, &_tfTitle);
    makeFont(uiFam, 11.8f, DWRITE_FONT_WEIGHT_MEDIUM, &_tfBody);
    makeFont(uiFam, 10.8f, DWRITE_FONT_WEIGHT_NORMAL, &_tfSmall);
    makeFont(uiFam, 9.8f,  DWRITE_FONT_WEIGHT_NORMAL, &_tfMicro);
    makeFont(monoFam, 18.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, &_tfMonoLg);
    makeFont(monoFam, 12.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, &_tfMonoMd);
    makeFont(monoFam, 11.0f, DWRITE_FONT_WEIGHT_MEDIUM, &_tfMonoSm);
    makeFont(monoFam, 9.8f,  DWRITE_FONT_WEIGHT_NORMAL, &_tfMonoXs);
    return _tfTitle && _tfMonoLg;
}

bool D2dPanelApp::EnsureWicFactory() {
    if (_wicFactory) return true;
    if (!Gfx().EnsureCom()) return false;
    if (!_comOwned) {
        const HRESULT hr = Gfx().pCoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) return false;
        _comOwned = SUCCEEDED(hr);
    }
    return SUCCEEDED(Gfx().pCoCreateInstance(kClsidWicFactory, nullptr, CLSCTX_INPROC_SERVER,
                                             kIidWicFactory, reinterpret_cast<void**>(&_wicFactory))) && _wicFactory;
}

void D2dPanelApp::MonoDigitFontCache::Release() {
    for (auto*& g : glyphs) {
        if (g) { g->Release(); g = nullptr; }
    }
    tf = nullptr;
    advance = 0.0f;
    glyphH = 0.0f;
    ready = false;
}

void D2dPanelApp::ClearTextLayoutCache() {
    for (auto& e : _textCache) {
        if (e.layout) { e.layout->Release(); e.layout = nullptr; }
    }
    _textCache.clear();
    _textBuckets.fill(-1);
    _textCacheGen = 0;
    for (auto& mc : _monoCache) mc.Release();
}

static uint64_t HashTextKey(const void* tf, int wQ, int hQ, int align, const std::wstring& txt) {
    uint64_t h = 14695981039346656037ULL;
    auto mix = [&](uint64_t v) { h ^= v; h *= 1099511628211ULL; };
    mix(reinterpret_cast<uintptr_t>(tf));
    mix((uint64_t)(uint32_t)wQ | ((uint64_t)(uint32_t)hQ << 32));
    mix((uint64_t)(uint32_t)align);
    for (wchar_t c : txt) mix((uint64_t)c);
    return h ? h : 1ULL;
}

IDWriteTextLayout* D2dPanelApp::GetCachedTextLayout(const std::wstring& txt, IDWriteTextFormat* tf, float w, float h, int align) {
    if (!_dwriteFactory || !tf || txt.empty()) return nullptr;
    if (_textCache.empty()) _textBuckets.fill(-1);
    const int wQ = (int)std::lround(w * 4.0f);
    const int hQ = (int)std::lround(h * 4.0f);
    const uint64_t hash = HashTextKey(tf, wQ, hQ, align, txt);
    const uint32_t gen = ++_textCacheGen;

    constexpr size_t kMask = 255;
    size_t slot = (size_t)hash & kMask;
    for (size_t probe = 0; probe < 256; ++probe) {
        const int16_t idx = _textBuckets[(slot + probe) & kMask];
        if (idx < 0) break;
        auto& e = _textCache[(size_t)idx];
        if (e.hash == hash && e.tf == tf && e.wQ == wQ && e.hQ == hQ && e.align == align && e.text == txt) {
            e.lastUse = gen;
            return e.layout;
        }
    }

    IDWriteTextLayout* lay = nullptr;
    if (FAILED(_dwriteFactory->CreateTextLayout(txt.c_str(), (UINT32)txt.size(), tf, std::max(1.0f, w), std::max(1.0f, h), &lay)) || !lay)
        return nullptr;
    lay->SetTextAlignment(static_cast<DWRITE_TEXT_ALIGNMENT>(align));
    lay->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    lay->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    constexpr size_t kMaxCache = 160;
    size_t storeIdx = 0;
    if (_textCache.size() < kMaxCache) {
        storeIdx = _textCache.size();
        _textCache.push_back(TextLayoutEntry{ hash, tf, txt, wQ, hQ, align, lay, gen });
    } else {
        size_t victim = 0;
        for (size_t i = 1; i < _textCache.size(); ++i) {
            if (_textCache[i].lastUse < _textCache[victim].lastUse) victim = i;
        }
        if (_textCache[victim].layout) _textCache[victim].layout->Release();
        _textCache[victim] = TextLayoutEntry{ hash, tf, txt, wQ, hQ, align, lay, gen };
        storeIdx = victim;
        // Rebuild small 256-slot bucket index on rare eviction
        _textBuckets.fill(-1);
        for (size_t i = 0; i < _textCache.size(); ++i) {
            size_t b = (size_t)_textCache[i].hash & kMask;
            while (_textBuckets[b] >= 0) b = (b + 1) & kMask;
            _textBuckets[b] = (int16_t)i;
        }
        return lay;
    }

    size_t b = (size_t)hash & kMask;
    while (_textBuckets[b] >= 0) b = (b + 1) & kMask;
    _textBuckets[b] = (int16_t)storeIdx;
    return lay;
}

bool D2dPanelApp::TryDrawMonoNumber(const std::wstring& txt, IDWriteTextFormat* tf, float x, float y, float w, float h, int align) {
    if (!_dwriteFactory || !_rt || !_br || txt.empty() || txt.size() > 16) return false;
    int fontSlot = -1;
    if (tf == _tfMonoLg) fontSlot = 0;
    else if (tf == _tfMonoMd) fontSlot = 1;
    else if (tf == _tfMonoSm) fontSlot = 2;
    else if (tf == _tfMonoXs) fontSlot = 3;
    if (fontSlot < 0) return false;

    uint8_t indices[16];
    const size_t n = txt.size();
    for (size_t i = 0; i < n; ++i) {
        wchar_t c = txt[i];
        if (c >= L'0' && c <= L'9') indices[i] = (uint8_t)(c - L'0');
        else if (c == L'%') indices[i] = 10;
        else if (c == L'°') indices[i] = 11;
        else if (c == L'-') indices[i] = 12;
        else if (c == L'~') indices[i] = 13;
        else if (c == L'C') indices[i] = 14;
        else if (c == L'L') indices[i] = 15;
        else return false;
    }

    auto& mc = _monoCache[fontSlot];
    if (!mc.ready || mc.tf != tf) {
        mc.Release();
        mc.tf = tf;
        static const wchar_t kGlyphChars[16] = { L'0',L'1',L'2',L'3',L'4',L'5',L'6',L'7',L'8',L'9',L'%',L'°',L'-',L'~',L'C',L'L' };
        for (int i = 0; i < 16; ++i) {
            IDWriteTextLayout* g = nullptr;
            if (FAILED(_dwriteFactory->CreateTextLayout(&kGlyphChars[i], 1, tf, 64.0f, 64.0f, &g)) || !g) {
                mc.Release();
                return false;
            }
            g->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            g->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
            g->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            mc.glyphs[i] = g;
            if (i == 0) {
                DWRITE_TEXT_METRICS m = {};
                g->GetMetrics(&m);
                mc.advance = m.widthIncludingTrailingWhitespace;
                mc.glyphH = m.height;
            }
        }
        mc.ready = (mc.advance > 1.0f && mc.glyphH > 1.0f);
        if (!mc.ready) { mc.Release(); return false; }
    }

    const float totalW = mc.advance * (float)n;
    if (totalW > w + 1.0f) return false; // fall back to clipped full layout if tight
    float gx = x;
    if (align == (int)DWRITE_TEXT_ALIGNMENT_TRAILING) gx = x + (w - totalW);
    else if (align == (int)DWRITE_TEXT_ALIGNMENT_CENTER) gx = x + (w - totalW) * 0.5f;
    const float gy = y + (h - mc.glyphH) * 0.5f;

    for (size_t i = 0; i < n; ++i) {
        _rt->DrawTextLayout(D2D1::Point2F(gx + (float)i * mc.advance, gy), mc.glyphs[indices[i]], _br, D2D1_DRAW_TEXT_OPTIONS_NONE);
    }
    return true;
}

void D2dPanelApp::RestoreCaretPixels() {
    if (!_caretBackup.valid || !_caretBackup.drawn || !_dibBits) return;
    const RECT& rc = _caretBackup.pxRect;
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w > 0 && h > 0 && (int)_caretBackup.saved.size() == w * h &&
        rc.left >= 0 && rc.top >= 0 && rc.right <= _surfPxW && rc.bottom <= _surfPxH) {
        auto* bits = static_cast<uint32_t*>(_dibBits);
        for (int row = 0; row < h; ++row) {
            std::memcpy(bits + (rc.top + row) * _surfPxW + rc.left,
                        _caretBackup.saved.data() + row * w, (size_t)w * sizeof(uint32_t));
        }
    }
    _caretBackup.drawn = false;
    _caretBackup.valid = false;
}

bool D2dPanelApp::ToggleCaretDirectPixels(bool presentToWindow) {
    if (!_frameValid || !_dibBits || _focusedInput == CID_NONE) return false;
    const float sc = _dpi / 96.0f;

    if (!_caretVisible) {
        if (!_caretBackup.valid || !_caretBackup.drawn) return false;
        RECT rc = _caretBackup.pxRect;
        RestoreCaretPixels();
        if (presentToWindow && !_offscreenMode) PresentWindow(&rc);
        return true;
    }

    // Locate focused input hit rect and compute exact caret pixel box (zero D2D/DWrite cost!)
    float dipX = 0, dipY = 0, dipW = 1.5f, dipH = 14.0f;
    bool found = false;
    const float advSm = (_monoCache[2].ready && _monoCache[2].advance > 1.0f) ? _monoCache[2].advance : 6.45f;
    const float advMd = (_monoCache[1].ready && _monoCache[1].advance > 1.0f) ? _monoCache[1].advance : 7.04f;
    for (const auto& hr : _hits) {
        if (hr.id == _focusedInput) {
            if (_focusedInput == CID_LIGHT_HEX_INPUT) {
                dipX = std::min(hr.x + 78.0f, hr.x + 21.0f + (float)_hexEditText.size() * advSm);
                dipY = hr.y + 7.0f;
                dipH = 14.0f;
            } else if (_focusedInput == CID_DPI_CUSTOM_INPUT) {
                float estW = (float)_dpiEditText.size() * advMd;
                dipX = hr.x + 45.0f + estW * 0.5f + 1.0f;
                dipY = hr.y + 5.5f;
                dipH = 15.0f;
            }
            found = true;
            break;
        }
    }
    if (!found) return false;

    // Clip caret strictly within the upper scroll viewport so a scrolled-off input never paints over the dock
    const float viewTop = (_useDwmAcrylic && !_offscreenMode) ? 1.0f : kShadowPadT;
    const float viewBot = viewTop + _viewportUpperHeight - 1.0f;
    const float clipTop = std::max(dipY, viewTop);
    const float clipBot = std::min(dipY + dipH, viewBot);
    if (clipBot <= clipTop) return true;

    RECT rc{
        std::max(0, (int)std::floor(dipX * sc)),
        std::max(0, (int)std::floor(clipTop * sc)),
        std::min(_surfPxW, (int)std::ceil((dipX + dipW) * sc)),
        std::min(_surfPxH, (int)std::ceil(clipBot * sc))
    };
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return false;

    if (_caretBackup.valid && _caretBackup.drawn) RestoreCaretPixels();
    _caretBackup.pxRect = rc;
    _caretBackup.saved.resize((size_t)(w * h));
    auto* bits = static_cast<uint32_t*>(_dibBits);
    const unsigned int acc = GetPalette().accent; // opaque premultiplied BGRA == ARGB on LE
    for (int row = 0; row < h; ++row) {
        uint32_t* dst = bits + (rc.top + row) * _surfPxW + rc.left;
        std::memcpy(_caretBackup.saved.data() + row * w, dst, (size_t)w * sizeof(uint32_t));
        for (int col = 0; col < w; ++col) dst[col] = acc;
    }
    _caretBackup.valid = true;
    _caretBackup.drawn = true;
    if (presentToWindow && !_offscreenMode) PresentWindow(&rc);
    return true;
}

void D2dPanelApp::HibernateGraphics() {
    auto rel = [](auto*& p) { if (p) { p->Release(); p = nullptr; } };
    ReleaseRenderTargetOnly();
    ClearTextLayoutCache();
    if (_iconCache) {
        _iconCache->Release();
        delete _iconCache;
        _iconCache = nullptr;
    }
    rel(_tfTitle); rel(_tfBody); rel(_tfSmall); rel(_tfMicro);
    rel(_tfMonoLg); rel(_tfMonoMd); rel(_tfMonoSm); rel(_tfMonoXs);
    rel(_roundStroke); rel(_dwriteFactory); rel(_d2dFactory);
    Gfx().UnloadD2D();
    TrimProcessMemory();
}

void D2dPanelApp::ShutdownGraphics() {
    auto rel = [](auto*& p) { if (p) { p->Release(); p = nullptr; } };
    ReleaseSurface();
    HibernateGraphics();
    rel(_wicFactory);
    if (_comOwned && Gfx().pCoUninitialize) {
        Gfx().pCoUninitialize();
        _comOwned = false;
    }
}

void D2dPanelApp::ReleaseRenderTargetOnly() {
    auto release = [](auto*& resource) {
        if (resource) { resource->Release(); resource = nullptr; }
    };
    _brushes.Release();
    release(_noiseBrush);
    release(_noiseBmp);
    release(_br);
    _rt = nullptr;
    release(_dcRt);
    _tileBound = false;
}

void D2dPanelApp::ReleaseSurface() {
    RestoreCaretPixels();
    ReleaseRenderTargetOnly();
    if (_tileDc) { DeleteDC(_tileDc); _tileDc = nullptr; }
    if (_tileBmp) { DeleteObject(_tileBmp); _tileBmp = nullptr; _tileBits = nullptr; }
    _tilePxW = 0;
    _tilePxH = 0;
    if (_dibDc) { DeleteDC(_dibDc); _dibDc = nullptr; }
    if (_dibBmp) { DeleteObject(_dibBmp); _dibBmp = nullptr; _dibBits = nullptr; }
    _frameValid = false;
    _surfPxW = 0;
    _surfPxH = 0;
}

bool D2dPanelApp::EnsureRenderTarget() {
    if (_dcRt && _rt && _br && _d2dFactory && _dwriteFactory) {
        if (!_tileBound && _tileDc && _tilePxW > 0 && _tilePxH > 0) {
            RECT tr{ 0, 0, _tilePxW, _tilePxH };
            if (FAILED(_dcRt->BindDC(_tileDc, &tr))) {
                ReleaseRenderTargetOnly();
                return false;
            }
            _tileBound = true;
        }
        return _tileBound;
    }
    ReleaseRenderTargetOnly();
    if (!_d2dFactory || !_dwriteFactory || !_iconCache) {
        if (!InitGraphics()) return false;
    }

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        _dpi, _dpi, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);

    if (FAILED(_d2dFactory->CreateDCRenderTarget(&props, &_dcRt)) || !_dcRt) {
        ReleaseRenderTargetOnly();
        return false;
    }
    _rt = _dcRt;
    _rt->SetDpi(_dpi, _dpi);
    _rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    _rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    if (FAILED(_rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &_br))) {
        ReleaseRenderTargetOnly();
        return false;
    }
    if (_offscreenMode) EnsureFrostNoiseBrush();
    if (_tileDc && _tilePxW > 0 && _tilePxH > 0) {
        RECT tr{ 0, 0, _tilePxW, _tilePxH };
        if (FAILED(_dcRt->BindDC(_tileDc, &tr))) {
            ReleaseRenderTargetOnly();
            return false;
        }
        _tileBound = true;
    }
    return _tileBound;
}

bool D2dPanelApp::EnsureSurface(int pxW, int pxH) {
    pxW = std::max(16, pxW);
    pxH = std::max(16, pxH);
    constexpr int kTileMaxPxH = 224; // ~149 DIP at 144 DPI: covers sliders, tabs, dock & scroll strips in 1 pass!
    const int wantTileH = std::min(pxH, kTileMaxPxH);
    if (_dibBmp && _dibDc && _tileBmp && _tileDc && _surfPxW == pxW && _surfPxH == pxH)
        return EnsureRenderTarget();

    auto makeDib = [](int w, int h, HDC& outDc, HBITMAP& outBmp, void*& outBits) -> bool {
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h; // top-down 32bpp PBGRA
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        outBmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &outBits, nullptr, 0);
        outDc = CreateCompatibleDC(nullptr);
        return outBmp && outDc && SelectObject(outDc, outBmp);
    };

    // Preserve _dcRt & _tileBmp when only full-surface height changes (e.g. opening drawers)!
    RestoreCaretPixels();
    _frameValid = false;
    if (_dibDc) { DeleteDC(_dibDc); _dibDc = nullptr; }
    if (_dibBmp) { DeleteObject(_dibBmp); _dibBmp = nullptr; _dibBits = nullptr; }
    _surfPxW = 0;
    _surfPxH = 0;

    if (!makeDib(pxW, pxH, _dibDc, _dibBmp, _dibBits)) {
        ReleaseSurface();
        return false;
    }
    _surfPxW = pxW;
    _surfPxH = pxH;

    if (!_tileBmp || !_tileDc || _tilePxW != pxW || _tilePxH < wantTileH) {
        if (_tileDc) { DeleteDC(_tileDc); _tileDc = nullptr; }
        if (_tileBmp) { DeleteObject(_tileBmp); _tileBmp = nullptr; _tileBits = nullptr; }
        _tilePxW = 0;
        _tilePxH = 0;
        _tileBound = false;
        if (!makeDib(pxW, wantTileH, _tileDc, _tileBmp, _tileBits)) {
            ReleaseSurface();
            return false;
        }
        _tilePxW = pxW;
        _tilePxH = wantTileH;
    }
    return EnsureRenderTarget();
}

std::array<float, 4> D2dPanelApp::ComputeUpperSectionHeights() const {
    std::array<float, 4> heights{};
    auto& [lighting, fans, feedback, dpi] = heights;

    // Band 1: Motherboard & DDR5 Lighting
    lighting += 14.0f + 24.0f + 10.0f; // top pad + header + gap
    lighting += 32.0f + 11.0f;         // mode GlassTabs + gap
    lighting += 28.0f + 10.0f;         // color swatches + #HEX input + gap
    lighting += 24.0f + 6.0f;          // brightness RangeSlider + gap
    bool isDyn = _config.lightsEnabled && ToLowerAscii(_config.mbMode) != "static";
    if (isDyn) lighting += 24.0f + 6.0f;
    lighting += 26.0f;                 // DDR5 RAM sub-row
    if (_config.ramEnabled && !_config.syncRamWithMotherboard) lighting += 8.0f + 34.0f;
    lighting += 14.0f;

    // Band 2: Motherboard Thermal & Fan Control
    fans += 13.0f;
    if (!_snap.isAdmin) fans += 36.0f + 10.0f;
    fans += 24.0f + 10.0f;             // header + telemetry temps + gap
    fans += 32.0f + 10.0f;             // profile GlassTabs + gap
    if (_snap.fans.connected) {
        int vis = 0;
        for (const auto& c : _snap.fans.channels) {
            if (_showAllFans || c.isPresent) vis++;
        }
        int rows = (vis + 1) / 2;
        if (rows < 1) rows = 1;
        fans += rows * 46.0f + (rows - 1) * 7.0f;
        if (_fanDrawerOpen) {
            bool isCrit = SuperIoFanController::IsCriticalAutonomousOnlyChannel(_selectedFanIndex);
            bool isMan = !isCrit && (_selectedFanIndex < (int)_snap.fans.channels.size()
                ? !_snap.fans.channels[_selectedFanIndex].isAuto
                : _config.customChannels[_selectedFanIndex].customManual);
            fans += 9.0f + (isMan ? 68.0f : 120.0f);
        }
    } else {
        fans += 24.0f;
    }
    fans += 14.0f;

    // Band 3: Mouse Polling Rate & Onboard Slot 1
    feedback += 13.0f + 22.0f + 10.0f; // header
    feedback += 32.0f + 11.0f;         // polling GlassTabs
    feedback += 28.0f;                 // onboard row
    if (_confirmFlashVisible) feedback += 9.0f + 40.0f;
    feedback += 14.0f;

    // Band 4: Mouse Precision DPI
    dpi += 13.0f + 24.0f + 7.0f;       // header
    dpi += 24.0f + 18.0f + 8.0f;       // RangeSlider + optical ticks + gap
    dpi += 32.0f;                      // preset GlassTabs
    if (_dpiFineTuneOpen) dpi += 9.0f + 40.0f;
    dpi += 14.0f;

    return heights;
}

float D2dPanelApp::ComputeDesiredWindowHeight() const {
    float maxChassisH = 2000.0f;
    if (!_offscreenMode && _workAreaPx.bottom > _workAreaPx.top) {
        float workDipH = (_workAreaPx.bottom - _workAreaPx.top) * 96.0f / _dpi;
        maxChassisH = std::max(460.0f, workDipH - 28.0f);
    }
    float chassisH = std::min(maxChassisH, _contentUpperHeight + kDockHeight);
    if (_useDwmAcrylic && !_offscreenMode) return chassisH;
    float padT = _offscreenMode ? 28.0f : kShadowPadT;
    float padB = _offscreenMode ? 32.0f : kShadowPadB;
    return chassisH + padT + padB;
}

bool D2dPanelApp::GetControlPixelRect(ControlId id, float padDip, RECT& outRect) const {
    outRect = {};
    if (id == CID_NONE || _surfPxW <= 0 || _surfPxH <= 0) return false;
    const float sc = _dpi / 96.0f;
    const float viewTop = (_useDwmAcrylic && !_offscreenMode) ? 0.0f : kShadowPadT;
    const float viewBot = viewTop + _viewportUpperHeight;
    for (const auto& hit : _hits) {
        if (hit.id != id) continue;
        float top = hit.y - padDip;
        float bot = hit.y + hit.h + padDip;
        if (hit.inScrollArea) {
            top = std::max(top, viewTop);
            bot = std::min(bot, viewBot);
            if (bot <= top) return false;
        }
        RECT rc{
            static_cast<LONG>(std::floor((hit.x - padDip) * sc)),
            static_cast<LONG>(std::floor(top * sc)),
            static_cast<LONG>(std::ceil((hit.x + hit.w + padDip) * sc)),
            static_cast<LONG>(std::ceil(bot * sc))
        };
        const RECT surf{ 0, 0, _surfPxW, _surfPxH };
        return IntersectRect(&outRect, &rc, &surf) != FALSE;
    }
    return false;
}

bool D2dPanelApp::LayoutAndPaint(bool pushToWindow, const RECT* dirtyPixels, bool isAnimTick) {
    const auto sectionHeights = ComputeUpperSectionHeights();
    _contentUpperHeight = std::accumulate(sectionHeights.begin(), sectionHeights.end(), 0.0f);
    const bool wasSelectionAnimating = _selectionAnimating;
    const RECT prevSelectionArea = _selectionArea;
    const bool animateSelection = pushToWindow && _hwnd && _animateSelection && !_closing;

    const bool liveDwm = (_useDwmAcrylic && !_offscreenMode);
    const float padL = liveDwm ? 0.0f : (_offscreenMode ? 30.0f : kShadowPadL);
    const float padR = liveDwm ? 0.0f : (_offscreenMode ? 30.0f : kShadowPadR);
    const float padT = liveDwm ? 0.0f : (_offscreenMode ? 28.0f : kShadowPadT);
    const float padB = liveDwm ? 0.0f : (_offscreenMode ? 32.0f : kShadowPadB);
    const float cornerR = liveDwm ? 8.0f : 18.0f;

    _winWidthDip = kChassisW + padL + padR;
    _winHeightDip = ComputeDesiredWindowHeight();

    float chassisH = _winHeightDip - padT - padB;
    _viewportUpperHeight = std::max(120.0f, chassisH - kDockHeight);
    float maxScroll = std::max(0.0f, _contentUpperHeight - _viewportUpperHeight);
    _scrollOffset = ClampF(_scrollOffset, 0.0f, maxScroll);

    int pxW = (int)std::ceil(_winWidthDip * _dpi / 96.0f);
    int pxH = (int)std::ceil(_winHeightDip * _dpi / 96.0f);
    RestoreCaretPixels();
    if (!_frameValid || pxW != _surfPxW || pxH != _surfPxH) dirtyPixels = nullptr;
    if (!dirtyPixels) _paintQueued = false;
    if (!EnsureSurface(pxW, pxH)) return false;

    RECT reqRect = dirtyPixels ? *dirtyPixels : RECT{ 0, 0, _surfPxW, _surfPxH };
    reqRect.left   = std::max(0L, std::min((LONG)_surfPxW, reqRect.left));
    reqRect.top    = std::max(0L, std::min((LONG)_surfPxH, reqRect.top));
    reqRect.right  = std::max(0L, std::min((LONG)_surfPxW, reqRect.right));
    reqRect.bottom = std::max(0L, std::min((LONG)_surfPxH, reqRect.bottom));
    if (reqRect.right <= reqRect.left || reqRect.bottom <= reqRect.top) return true;
    const RECT* activeDirty = dirtyPixels ? &reqRect : nullptr;

    // Only replace _selectionArea on full repaints or dedicated kTimerAnim ticks; unrelated partial dirty paints
    // (e.g. SetStatus in Band 5 or hover in another band) preserve active animations in other bands cleanly!
    const bool replaceAnimState = (!activeDirty || isAnimTick);
    bool newlyAnimated = false;
    RECT newAnimArea{};

    const ULONGLONG frameTick = GetTickCount64();
    float dt = 1.0f / 60.0f;
    if (wasSelectionAnimating && _lastFrameTick != 0 && frameTick > _lastFrameTick) {
        dt = ClampF(static_cast<float>(frameTick - _lastFrameTick) / 1000.0f, 1.0f / 240.0f, 0.05f);
    }
    if (replaceAnimState || !wasSelectionAnimating) _lastFrameTick = frameTick;

    auto rectHitsReq = [&](const RECT& r) {
        if (!activeDirty) return true;
        RECT tmp{};
        return IntersectRect(&tmp, &r, &reqRect) != FALSE;
    };

    // Advance press-light & active slider lens spring only when their target control is in this pass
    if (animateSelection) {
        if (_pressLight.id != CID_NONE) {
            RECT plRc{};
            const bool hasPlRc = GetControlPixelRect(_pressLight.id, 8.0f, plRc);
            if (replaceAnimState || !hasPlRc || rectHitsReq(plRc)) {
                if (_pressLight.held) {
                    _pressLight.intensity = std::min(1.0f, _pressLight.intensity + dt * 8.5f);
                    if (_pressLight.intensity < 0.995f) {
                        newlyAnimated = true;
                        if (hasPlRc) UnionRect(&newAnimArea, &newAnimArea, &plRc);
                    }
                } else if (_pressLight.intensity > 0.005f) {
                    _pressLight.intensity *= std::exp(-7.5f * dt);
                    if (_pressLight.intensity <= 0.005f) {
                        _pressLight.intensity = 0.0f;
                        _pressLight.id = CID_NONE;
                    } else {
                        newlyAnimated = true;
                        if (hasPlRc) UnionRect(&newAnimArea, &newAnimArea, &plRc);
                    }
                }
            }
        }
        if (_sliderAnimId != CID_NONE) {
            RECT slRc{};
            const bool hasSlRc = GetControlPixelRect(_sliderAnimId, 12.0f, slRc);
            if (replaceAnimState || !hasSlRc || rectHitsReq(slRc)) {
                const float target = (_draggingSlider == _sliderAnimId) ? 1.0f : 0.0f;
                const bool moving = _sliderLensSpring.Step(target, 16.0f, 0.60f, dt);
                if (moving) {
                    newlyAnimated = true;
                    if (hasSlRc) UnionRect(&newAnimArea, &newAnimArea, &slRc);
                } else if (target == 0.0f) {
                    _sliderAnimId = CID_NONE;
                }
            }
        }
    } else {
        _pressLight.intensity = _pressLight.held ? 1.0f : 0.0f;
        if (_draggingSlider != CID_NONE) _sliderLensSpring.Snap(1.0f);
        else { _sliderLensSpring.Snap(0.0f); _sliderAnimId = CID_NONE; }
    }

    if (!activeDirty) {
        _hits.clear();
        if (_hits.capacity() < 64) _hits.reserve(64);
    }
    const uint32_t frameSeq = ++_paintSeq;
    const Palette pal = GetPalette();
    EnsureBrushCache(pal);
    const auto& icons = *_iconCache;

    const float dipPerPixel = 96.0f / _dpi;
    float cx = padL;
    float cy = padT;
    float cw = kChassisW;
    float ch = chassisH;
    float rx = cx + kPadX;
    float dockY = cy + _viewportUpperHeight;
    D2D1_ROUNDED_RECT chassisRR = D2D1::RoundedRect(D2D1::RectF(cx, cy, cx + cw, cy + ch), cornerR, cornerR);

    auto markAnimRect = [&](float left, float top, float right, float bottom, bool inScroll) {
        if (inScroll) {
            top = std::max(top, padT);
            bottom = std::min(bottom, padT + _viewportUpperHeight);
            if (top >= bottom) return;
        }
        const RECT rc{
            static_cast<LONG>(std::floor(left / dipPerPixel)),
            static_cast<LONG>(std::floor(top / dipPerPixel)),
            static_cast<LONG>(std::ceil(right / dipPerPixel)),
            static_cast<LONG>(std::ceil(bottom / dipPerPixel))
        };
        UnionRect(&newAnimArea, &newAnimArea, &rc);
        newlyAnimated = true;
    };

    // Single Fixed-Tile Zero-Rebind Loop: _dcRt stays permanently bound to _tileDc (<= 224px tall).
    // 99% of dirty updates finish in 1 pass with ZERO BindDC calls and ZERO D3D10Warp staging accumulation!
    for (int sliceTop = reqRect.top; sliceTop < reqRect.bottom; sliceTop += _tilePxH) {
        const int sliceBot = std::min<int>(reqRect.bottom, sliceTop + _tilePxH);
        const int sliceW = reqRect.right - reqRect.left;
        const int sliceH = sliceBot - sliceTop;
        const auto dirty = D2D1::RectF(reqRect.left * dipPerPixel, sliceTop * dipPerPixel,
                                       reqRect.right * dipPerPixel, sliceBot * dipPerPixel);
        auto intersects = [&](float left, float top, float right, float bottom) {
            return left < dirty.right && right > dirty.left && top < dirty.bottom && bottom > dirty.top;
        };

        // Fast path: when slice lies strictly inside the interior of the chassis, skip backdrop, shadows, noise & rim!
        const bool dirtyInteriorUpper = dirtyPixels && !_offscreenMode &&
            dirty.left >= cx + 2.0f && dirty.right <= cx + cw - 2.0f &&
            dirty.top >= cy + cornerR && dirty.bottom <= dockY - 0.5f;
        const bool dirtyInteriorDock = dirtyPixels && !_offscreenMode &&
            dirty.left >= cx + 2.0f && dirty.right <= cx + cw - 2.0f &&
            dirty.top >= dockY + 1.0f && dirty.bottom <= cy + ch - cornerR;
        const bool dirtyInteriorOffscreenUpper = dirtyPixels && _offscreenMode &&
            dirty.left >= cx + 2.0f && dirty.right <= cx + cw - 2.0f &&
            dirty.top >= cy + cornerR && dirty.bottom <= dockY - 0.5f;
        const bool fastInterior = dirtyInteriorUpper || dirtyInteriorDock || dirtyInteriorOffscreenUpper;

        _rt->BeginDraw();
        _rt->SetTransform(D2D1::Matrix3x2F::Identity());
        _rt->PushAxisAlignedClip(D2D1::RectF(0.0f, 0.0f, sliceW * dipPerPixel, sliceH * dipPerPixel), D2D1_ANTIALIAS_MODE_ALIASED);
        _rt->SetTransform(D2D1::Matrix3x2F::Translation(-dirty.left, -dirty.top));

        if (fastInterior) {
            if (dirtyInteriorOffscreenUpper) {
                _rt->Clear(Argb(_isDark ? 0xFF0A0B0Du : 0xFFECEEF1u));
                _br->SetColor(Argb(pal.chassisBg));
                _rt->FillRectangle(dirty, _br);
            } else {
                _rt->Clear(Argb(dirtyInteriorDock ? pal.dockBg : pal.chassisBg));
            }
        } else {
        _rt->Clear(D2D1::ColorF(0, 0, 0, 0));

        // 0. Offscreen Neutral Studio Backdrop (cached linear brush, zero COM alloc)
        if (_offscreenMode && _brushes.offscreenBg) {
            _brushes.offscreenBg->SetStartPoint(D2D1::Point2F(0, 0));
            _brushes.offscreenBg->SetEndPoint(D2D1::Point2F(_winWidthDip * 0.4f, _winHeightDip));
            _rt->FillRectangle(D2D1::RectF(0, 0, _winWidthDip, _winHeightDip), _brushes.offscreenBg);
        }

        // 1. Multi-Pass Soft Directional Shadow (only when not using native Win11 DWM shadow)
        if (!liveDwm) {
            const struct { float spread; float offY; float alphaMul; } layers[5] = {
                { 16.0f, 13.0f, 0.11f },
                { 11.0f,  9.0f, 0.16f },
                {  7.0f,  5.5f, 0.21f },
                {  3.5f,  2.8f, 0.25f },
                {  1.2f,  1.2f, 0.22f }
            };
            for (const auto& l : layers) {
                _br->SetColor(D2D1::ColorF(0, 0, 0, pal.shadowAlpha * l.alphaMul));
                D2D1_ROUNDED_RECT sr = D2D1::RoundedRect(
                    D2D1::RectF(cx - l.spread, cy - l.spread * 0.35f + l.offY, cx + cw + l.spread, cy + ch + l.spread * 0.65f + l.offY),
                    cornerR + l.spread * 0.5f, cornerR + l.spread * 0.5f);
                _rt->FillRoundedRectangle(sr, _br);
            }
        }

        // 2. Plain Neutral Precision Chassis (clip upper chassisBg strictly to [cy, dockY] so dockBg
        // never double-blends over chassisBg — keeps full frame & dirtyInteriorDock bit-exact!)
        _rt->PushAxisAlignedClip(D2D1::RectF(cx, cy, cx + cw, dockY), D2D1_ANTIALIAS_MODE_ALIASED);
        _br->SetColor(Argb(pal.chassisBg));
        _rt->FillRoundedRectangle(chassisRR, _br);
        if (_noiseBrush && !dirtyPixels) {
            _noiseBrush->SetOpacity(_isDark ? 0.16f : 0.12f);
            _rt->FillRoundedRectangle(chassisRR, _noiseBrush);
        }
        _rt->PopAxisAlignedClip();
    }

    // --- Zero-Allocation Drawing Helpers (MonoDigitCache + O(1) Hash TextLayoutCache!) ---
    auto drawText = [&](const std::wstring& txt, IDWriteTextFormat* tf, float x, float y, float w, float h,
                        unsigned int argb, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
        if (!tf || txt.empty() || !intersects(x, y, x + w, y + h)) return;
        _br->SetColor(Argb(argb));
        if (TryDrawMonoNumber(txt, tf, x, y, w, h, (int)align)) return;
        if (IDWriteTextLayout* lay = GetCachedTextLayout(txt, tf, w, h, (int)align)) {
            _rt->DrawTextLayout(D2D1::Point2F(x, y), lay, _br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        } else {
            tf->SetTextAlignment(align);
            _rt->DrawTextW(txt.c_str(), (UINT32)txt.size(), tf, D2D1::RectF(x, y, x + w, y + h), _br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    };

    auto registerHit = [&](ControlId id, float x, float y, float w, float h, bool enabled, bool inScroll, const std::wstring& tip = L"") {
        if (dirtyPixels) return;
        for (const auto& e : _hits) if (e.id == id) return;
        _hits.push_back(HitRect{ id, x, y, w, h, enabled, inScroll, tip });
    };

    auto drawHairline = [&](float y, bool fullBleed = false) {
        const float x0 = fullBleed ? cx : (cx + kPadX);
        const float x1 = fullBleed ? (cx + cw) : (cx + cw - kPadX);
        if (!intersects(x0, y - 1.0f, x1, y + 2.0f)) return;
        _br->SetColor(Argb(pal.divider));
        _rt->FillRectangle(D2D1::RectF(x0, y, x1, y + 1.0f), _br);
    };

    auto drawRecessed = [&](float x, float y, float w, float h, float rad, unsigned int fillArgb, unsigned int borderArgb) {
        if (!intersects(x - 1.0f, y - 1.0f, x + w + 1.0f, y + h + 1.0f)) return;
        const auto rr = RoundRect(x, y, w, h, rad);
        _br->SetColor(Argb(fillArgb));
        _rt->FillRoundedRectangle(rr, _br);
        _br->SetColor(Argb(borderArgb));
        _rt->DrawRoundedRectangle(rr, _br, 0.75f);
    };

    auto drawPressLight = [&](ControlId id, const D2D1_ROUNDED_RECT& shape, bool inScroll, bool tinted = false) {
        if (_pressLight.id != id || _pressLight.intensity <= 0.005f) return;
        const auto& r = shape.rect;
        if (!intersects(r.left - 3.0f, r.top - 3.0f, r.right + 3.0f, r.bottom + 3.0f)) return;
        markAnimRect(r.left - 3.0f, r.top - 3.0f, r.right + 3.0f, r.bottom + 3.0f, inScroll);
        ID2D1RadialGradientBrush* rgb = tinted ? _brushes.pressLightTinted : _brushes.pressLightClear;
        if (!rgb) return;
        rgb->SetCenter(D2D1::Point2F(ClampF(_pressLight.x, r.left, r.right), ClampF(_pressLight.y, r.top, r.bottom)));
        rgb->SetRadiusX(std::max(28.0f, (r.right - r.left) * 0.85f));
        rgb->SetRadiusY(std::max(24.0f, (r.bottom - r.top) * 1.15f));
        rgb->SetOpacity(_pressLight.intensity);
        _rt->FillRoundedRectangle(shape, rgb);
    };

    // Zero-allocation Liquid Glass Surface (reuses cached gradient brushes via SetStartPoint/SetEndPoint)
    auto drawLiquidGlass = [&](float x, float y, float w, float h, float rad,
                               bool tinted, bool hovered, bool pressed, float opacity,
                               ControlId lightId, bool inScroll, float extraGlow = 0.0f) {
        if (!intersects(x - 3.0f, y - 2.0f, x + w + 3.0f, y + h + 5.0f)) return;

        const float swellX = pressed ? 0.7f : (hovered ? 0.35f : 0.0f);
        const float swellY = pressed ? 0.5f : (hovered ? 0.25f : 0.0f);
        const float gx = x - swellX;
        const float gy = y - swellY;
        const float gw = w + swellX * 2.0f;
        const float gh = h + swellY * 2.0f;
        const float gr = std::min(rad + swellY * 0.5f, gh * 0.5f);
        const auto shape = RoundRect(gx, gy, gw, gh, gr);

        // 1. Soft directional drop shadow
        const float shBase = opacity * (tinted ? (_isDark ? 0.38f : 0.24f) : (_isDark ? 0.34f : 0.13f));
        _br->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, shBase * 0.55f));
        _rt->FillRoundedRectangle(RoundRect(gx - 0.6f, gy + 2.0f, gw + 1.2f, gh, gr), _br);
        _br->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, shBase * 0.75f));
        _rt->FillRoundedRectangle(RoundRect(gx, gy + 0.9f, gw, gh, gr), _br);

        // 2. Cached optical glass body brush
        if (auto* bodyBr = tinted ? (hovered ? _brushes.tintedHoverBody : _brushes.tintedBody)
                                  : (hovered ? _brushes.clearHoverBody : _brushes.clearBody)) {
            bodyBr->SetStartPoint(D2D1::Point2F(gx, gy));
            bodyBr->SetEndPoint(D2D1::Point2F(gx + gw * 0.08f, gy + gh));
            bodyBr->SetOpacity(opacity);
            _rt->FillRoundedRectangle(shape, bodyBr);
        }

        // 3. Cached Top Specular Meniscus
        if (gh >= 14.0f) {
            if (auto* menBr = tinted ? _brushes.tintedMeniscus : _brushes.clearMeniscus) {
                const float menH = std::max(5.0f, gh * 0.46f);
                menBr->SetStartPoint(D2D1::Point2F(gx, gy + 0.8f));
                menBr->SetEndPoint(D2D1::Point2F(gx, gy + 0.8f + menH));
                menBr->SetOpacity(opacity);
                _rt->FillRoundedRectangle(RoundRect(gx + 1.0f, gy + 0.8f, std::max(2.0f, gw - 2.0f), menH, std::max(2.0f, gr - 1.0f)), menBr);
            }
        }

        // 4. Cached Bottom Caustic Glint
        if (gw >= 18.0f) {
            if (auto* cauBr = tinted ? _brushes.tintedCaustic : _brushes.clearCaustic) {
                const float insetX = std::min(gw * 0.25f, gr * 0.75f + 2.0f);
                cauBr->SetStartPoint(D2D1::Point2F(gx + insetX, gy + gh - 1.3f));
                cauBr->SetEndPoint(D2D1::Point2F(gx + gw - insetX, gy + gh - 1.3f));
                cauBr->SetOpacity(opacity);
                _rt->FillRectangle(D2D1::RectF(gx + insetX, gy + gh - 1.7f, gx + gw - insetX, gy + gh - 0.8f), cauBr);
            }
        }

        // 5. Brief landing glow
        if (extraGlow > 0.01f) {
            _br->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, extraGlow * (_isDark ? 0.13f : 0.24f) * opacity));
            _rt->FillRoundedRectangle(shape, _br);
        }

        // 6. Press LIGHT
        if (lightId != CID_NONE) drawPressLight(lightId, shape, inScroll, tinted);

        // 7. Cached Refractive Bezel Rim
        if (!_isDark && !tinted) {
            _br->SetColor(D2D1::ColorF(0.04f, 0.04f, 0.05f, 0.11f * opacity));
            _rt->DrawRoundedRectangle(shape, _br, 0.8f);
        }
        if (auto* rimBr = tinted ? _brushes.tintedRim : _brushes.clearRim) {
            rimBr->SetStartPoint(D2D1::Point2F(gx, gy));
            rimBr->SetEndPoint(D2D1::Point2F(gx + gw * 0.15f, gy + gh));
            rimBr->SetOpacity(opacity);
            const auto innerRim = RoundRect(gx + 0.35f, gy + 0.35f, std::max(1.0f, gw - 0.7f), std::max(1.0f, gh - 0.7f), std::max(1.0f, gr - 0.35f));
            _rt->DrawRoundedRectangle(innerRim, rimBr, 0.95f);
        }
    };

    // Zero-allocation Liquid Glass Pill Knob / Expanding Clear Lens
    auto drawGlassPillThumb = [&](float cxPos, float cyPos, float restW, float restH,
                                  float lensW, float lensH, float lensT, float opacity, bool inScroll) {
        const float w = std::lerp(restW, lensW, lensT);
        const float h = std::lerp(restH, lensH, lensT);
        const float x = cxPos - w * 0.5f;
        const float y = cyPos - h * 0.5f;
        if (!intersects(x - 3.0f, y - 3.0f, x + w + 3.0f, y + h + 5.0f)) return;
        const float r = h * 0.5f;
        const auto shape = RoundRect(x, y, w, h, r);

        const float shOff = std::lerp(1.3f, 2.8f, lensT);
        _br->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, opacity * (_isDark ? 0.42f : 0.26f)));
        _rt->FillRoundedRectangle(RoundRect(x - 0.5f * lensT, y + shOff, w + 1.0f * lensT, h, r), _br);

        if (lensT < 0.98f && _brushes.knobRest) {
            _brushes.knobRest->SetStartPoint(D2D1::Point2F(x, y));
            _brushes.knobRest->SetEndPoint(D2D1::Point2F(x, y + h));
            _brushes.knobRest->SetOpacity((1.0f - lensT) * opacity);
            _rt->FillRoundedRectangle(shape, _brushes.knobRest);
        }
        if (lensT > 0.02f && _brushes.knobLens) {
            _brushes.knobLens->SetStartPoint(D2D1::Point2F(x, y));
            _brushes.knobLens->SetEndPoint(D2D1::Point2F(x, y + h));
            _brushes.knobLens->SetOpacity(lensT * opacity);
            _rt->FillRoundedRectangle(shape, _brushes.knobLens);
        }

        if (lensT > 0.03f) {
            if (_brushes.lensMeniscus) {
                const float menH = h * 0.46f;
                _brushes.lensMeniscus->SetStartPoint(D2D1::Point2F(x, y + 0.8f));
                _brushes.lensMeniscus->SetEndPoint(D2D1::Point2F(x, y + 0.8f + menH));
                _brushes.lensMeniscus->SetOpacity(opacity * lensT);
                _rt->FillRoundedRectangle(RoundRect(x + 1.2f, y + 0.8f, w - 2.4f, menH, std::max(2.0f, r - 1.0f)), _brushes.lensMeniscus);
            }
            _br->SetColor(D2D1::ColorF(0.60f, 0.85f, 1.0f, opacity * 0.42f * lensT));
            _rt->DrawRoundedRectangle(RoundRect(x + 1.0f, y + 1.0f, w - 2.0f, h - 2.0f, std::max(1.5f, r - 1.0f)), _br, 0.85f);
            markAnimRect(x - 4.0f, y - 4.0f, x + w + 4.0f, y + h + 6.0f, inScroll);
        }

        const D2D1_COLOR_F rimCol = lensT > 0.2f
            ? D2D1::ColorF(1.0f, 1.0f, 1.0f, opacity * std::lerp(0.35f, 0.85f, lensT))
            : d2d_icons::WithAlpha(Argb(pal.knobRim), opacity);
        _br->SetColor(rimCol);
        _rt->DrawRoundedRectangle(shape, _br, lensT > 0.2f ? 1.05f : 0.65f);
    };

    // Liquid Glass Switch (early-out culled & zero COM alloc)
    auto drawToggle = [&](ControlId id, ToggleAnim& anim, float x, float y, bool on, bool enabled,
                          bool inScroll, const std::wstring& tip, bool compact = false) {
        const float tw = compact ? 34.0f : 38.0f;
        const float th = compact ? 19.0f : 21.0f;
        registerHit(id, x - 1.0f, y - 1.0f, tw + 2.0f, th + 2.0f, enabled, inScroll, tip);

        bool animActive = false;
        anim.Step(on, enabled && _pressedId == id, dt, animateSelection, animActive, frameSeq);
        if (animActive) markAnimRect(x - 6.0f, y - 6.0f, x + tw + 6.0f, y + th + 6.0f, inScroll);
        if (!intersects(x - 6.0f, y - 6.0f, x + tw + 6.0f, y + th + 6.0f)) return;

        const float pos = ClampF(anim.pos.x, 0.0f, 1.0f);
        const float lensT = ClampF(anim.lens.x, 0.0f, 1.0f);
        const auto track = RoundRect(x, y, tw, th, th * 0.5f);

        _br->SetColor(Argb(pal.trackRail));
        _rt->FillRoundedRectangle(track, _br);

        if (pos > 0.01f && _brushes.toggleFill) {
            _brushes.toggleFill->SetStartPoint(D2D1::Point2F(x, y));
            _brushes.toggleFill->SetEndPoint(D2D1::Point2F(x, y + th));
            _brushes.toggleFill->SetOpacity(pos * (enabled ? 0.96f : 0.45f));
            _rt->FillRoundedRectangle(track, _brushes.toggleFill);
        }
        _br->SetColor(Argb(enabled && _hoverId == id ? pal.accentBorder : pal.recessedBorder));
        _rt->DrawRoundedRectangle(track, _br, 0.75f);

        const float pad = compact ? 2.2f : 2.5f;
        const float restW = compact ? 19.0f : 21.5f;
        const float restH = th - pad * 2.0f;
        const float travel = tw - restW - pad * 2.0f;
        const float knobCx = x + pad + restW * 0.5f + pos * travel;
        drawGlassPillThumb(knobCx, y + th * 0.5f, restW, restH, restW * 1.24f, restH * 1.32f,
                           lensT, enabled ? 1.0f : 0.68f, inScroll);
    };

    // Liquid Glass Segmented Control (early-out culled)
    auto drawSegments = [&](ControlId firstId, float x, float y, float w, float h, const auto& options,
                            int selected, IDWriteTextFormat* font, SegmentSelection* lens = nullptr) {
        constexpr float inset = 2.5f;
        const int count = static_cast<int>(options.size());
        const float slotWidth = (w - 2.0f * inset) / count;
        const float slotHeight = h - 2.0f * inset;
        const float slotX = x + inset;
        const float slotY = y + inset;
        const float radius = slotHeight * 0.5f;

        if (!dirtyPixels) {
            for (int i = 0; i < count; ++i) {
                registerHit(static_cast<ControlId>(firstId + i), slotX + i * slotWidth, slotY, slotWidth, slotHeight,
                            options[i].enabled, true, options[i].tooltip);
            }
        }

        const bool activeEnabled = selected >= 0 && options[selected].enabled;
        float position = static_cast<float>(selected);
        float stretch = 0.0f;
        float landGlow = 0.0f;
        if (lens) {
            bool active = false;
            position = lens->Position(selected, dt, animateSelection && activeEnabled, active, stretch, landGlow, frameSeq);
            if (active) markAnimRect(x - 3.0f, y - 3.0f, x + w + 3.0f, y + h + 3.0f, true);
        }

        if (!intersects(x - 3.0f, y - 3.0f, x + w + 3.0f, y + h + 4.0f)) return;

        drawRecessed(x, y, w, h, h * 0.5f, pal.recessedTrack, pal.recessedBorder);

        if (selected >= 0 && position >= -0.5f) {
            const float stretchPx = slotWidth * stretch;
            const float rawX = slotX + position * slotWidth + 0.5f - stretchPx * 0.5f;
            const float lensW = std::min(w - 2.0f * inset - 1.0f, slotWidth - 1.0f + stretchPx);
            const float lensX = ClampF(rawX, slotX + 0.5f, slotX + w - 2.0f * inset - lensW - 0.5f);
            const ControlId activeId = static_cast<ControlId>(firstId + selected);
            drawLiquidGlass(lensX, slotY, lensW, slotHeight, radius, false,
                            activeEnabled && _hoverId == activeId,
                            activeEnabled && _pressedId == activeId,
                            activeEnabled ? 1.0f : 0.42f, activeId, true, landGlow);
        }

        for (int i = 0; i < count; ++i) {
            const auto& option = options[i];
            const auto id = static_cast<ControlId>(firstId + i);
            const float buttonX = slotX + i * slotWidth;
            if (!intersects(buttonX - 1.0f, slotY - 1.0f, buttonX + slotWidth + 1.0f, slotY + slotHeight + 1.0f)) continue;
            const auto shape = RoundRect(buttonX + 0.5f, slotY, slotWidth - 1.0f, slotHeight, radius);
            if (option.enabled && i != selected) {
                if (_hoverId == id) {
                    _br->SetColor(Argb(pal.hoverTint));
                    _rt->FillRoundedRectangle(shape, _br);
                }
                drawPressLight(id, shape, true, false);
            }
            const unsigned int color = option.enabled ? (i == selected ? pal.textPrimary : pal.textSecondary)
                : ((pal.textMuted & 0x00FFFFFFu) | 0x80000000u);
            drawText(option.label, font, buttonX, slotY, slotWidth, slotHeight, color, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
    };

    // Liquid Glass RangeSlider (early-out culled)
    auto drawSlider = [&](ControlId id, float x, float y, float w, float ratio, bool enabled) {
        const float h = 24.0f;
        registerHit(id, x, y, w, h, enabled, true);
        if (!intersects(x - 10.0f, y - 6.0f, x + w + 10.0f, y + h + 8.0f)) return;

        const float usable = std::max(10.0f, w - 2.0f * kSliderInset);
        const float thumbCx = x + kSliderInset + ClampF(ratio, 0.0f, 1.0f) * usable;
        const float midY = y + h * 0.5f;
        const bool held = enabled && _draggingSlider == id;
        const bool hovered = enabled && _hoverId == id;

        const float trackX = x + 2.0f;
        const float trackH = 4.0f;
        const auto rail = RoundRect(trackX, midY - trackH * 0.5f, w - 4.0f, trackH, trackH * 0.5f);
        const auto filled = RoundRect(trackX, midY - trackH * 0.5f, std::max(trackH, thumbCx - trackX), trackH, trackH * 0.5f);

        _br->SetColor(Argb(pal.trackRail));
        _rt->FillRoundedRectangle(rail, _br);
        _br->SetColor(d2d_icons::WithAlpha(Argb(pal.accent), enabled ? 0.96f : 0.40f));
        _rt->FillRoundedRectangle(filled, _br);

        const float lensT = (_sliderAnimId == id) ? ClampF(_sliderLensSpring.x, 0.0f, 1.0f) : (held ? 1.0f : 0.0f);
        const float restW = hovered && !held ? 23.0f : 21.5f;
        const float restH = hovered && !held ? 13.0f : 12.2f;
        const float maxLensW = std::min(34.0f, std::max(restW, std::min(thumbCx - x, x + w - thumbCx) * 2.0f));
        drawGlassPillThumb(thumbCx, midY, restW, restH, maxLensW, 17.5f, lensT, enabled ? 1.0f : 0.62f, true);
    };

    // =========================================================================
    // UPPER SCROLLABLE VIEWPORT (Bands 1 -> 4, Top to Bottom — Zero Nested Cards)
    // =========================================================================
    const bool upperDirty = intersects(cx, cy, cx + cw, dockY);
    if (upperDirty) {
        _rt->PushAxisAlignedClip(D2D1::RectF(cx, cy, cx + cw, dockY), D2D1_ANTIALIAS_MODE_ALIASED);
        float sectionY = cy - _scrollOffset;
        std::array<float, 4> sectionStarts{};
        std::array<bool, 4> redrawSection{};
        for (size_t i = 0; i < sectionStarts.size(); ++i) {
            const float height = sectionHeights[i];
            sectionStarts[i] = sectionY;
            redrawSection[i] = intersects(cx, sectionY, cx + cw, std::min(sectionY + height, dockY));
            if (i > 0 && redrawSection[i]) {
                drawHairline(sectionY, false);
            }
            sectionY += height;
        }

        // ---------------------------------------------------------------------
        // BAND 1: 主板灯光 (IT5701 + DDR5 ENE 6K5830)
        // ---------------------------------------------------------------------
        if (redrawSection[0]) {
            float y = sectionStarts[0] + 14.0f;
            bool lit = _config.lightsEnabled;
            const float swW = 38.0f;

            if (intersects(rx, y - 2.0f, rx + kContentW + 6.0f, y + 26.0f)) {
                if (intersects(rx, y, rx + 20.0f, y + 24.0f)) {
                    uint8_t curR = 50, curG = 145, curB = 255;
                    if (lit) AppConfig::ParseHexRgb(_config.mbColorHex, curR, curG, curB);
                    d2d_icons::DrawLightBulb(_rt, icons, _br, _roundStroke, rx, y + 4.5f, 15.0f,
                                             lit ? RgbColor(curR, curG, curB, 0.92f) : Argb(pal.textMuted), lit);
                }
                drawText(L"主板灯光", _tfTitle, rx + 21.0f, y, 76.0f, 24.0f, pal.textPrimary);
                drawText(_snap.motherboardRgb.connected ? L"IT5701" : L"RGB 离线", _tfMonoXs, rx + 84.0f, y + 1.0f, 90.0f, 24.0f, pal.textMuted);

                const float sfW = 28.0f;
                const float sfX = rx + kContentW - swW - 8.0f - sfW;
                registerHit(CID_LIGHT_SAVE_FLASH, sfX, y, sfW, 24.0f, true, true, L"将当前主板灯效写入硬件闪存（断电保持）");
                if (intersects(sfX - 3.0f, y - 3.0f, sfX + sfW + 3.0f, y + 28.0f)) {
                    drawLiquidGlass(sfX, y, sfW, 24.0f, 12.0f, false,
                                    _hoverId == CID_LIGHT_SAVE_FLASH, _pressedId == CID_LIGHT_SAVE_FLASH,
                                    1.0f, CID_LIGHT_SAVE_FLASH, true);
                    d2d_icons::DrawSaveFlash(_rt, _br, _roundStroke, sfX + 7.5f, y + 5.5f, 13.0f, Argb(pal.textSecondary));
                }
                drawToggle(CID_LIGHT_MASTER_TOGGLE, _lightToggleAnim, rx + kContentW - swW, y + 1.5f, lit, true, true,
                           L"总开关：一键全关灯 / 恢复灯光");
            }
            y += 24.0f + 10.0f;

            std::array<SegmentOption, 5> lightModes;
            int selectedMode = -1;
            const std::string mode = ToLowerAscii(_config.mbMode);
            for (int i = 0; i < 5; ++i) {
                lightModes[i].label = kMbModeLabelsW[i];
                if (lit && mode == ToLowerAscii(kMbModeIds[i])) selectedMode = i;
            }
            drawSegments(CID_LIGHT_MODE_0, rx, y, kContentW, 32.0f, lightModes, selectedMode, _tfBody, &_lightModeLens);
            y += 32.0f + 11.0f;

            // Color swatches (8) + Inline #HEX Input
            float hexW = 108.0f;
            float swAreaW = kContentW - hexW - 10.0f;
            float swPitch = (swAreaW - 22.0f) / 7.0f;
            if (intersects(rx - 2.0f, y - 2.0f, rx + swAreaW + 4.0f, y + 30.0f)) {
                for (int i = 0; i < 8; i++) {
                    float sx = rx + i * swPitch;
                    ControlId cid = (ControlId)(CID_LIGHT_SWATCH_0 + i);
                    registerHit(cid, sx - 1.0f, y, 24.0f, 28.0f, true, true, std::wstring(kSwatchNamesW[i]) + L" (" + Utf8ToWide(kSwatchHexes[i]) + L")");
                    if (!intersects(sx - 3.0f, y - 1.0f, sx + 25.0f, y + 29.0f)) continue;

                    float scx = sx + 11.0f;
                    float scy = y + 14.0f;
                    uint8_t sr, sg, sb;
                    AppConfig::ParseHexRgb(kSwatchHexes[i], sr, sg, sb);
                    bool sel = lit && (ToLowerAscii(_config.mbColorHex) == ToLowerAscii(kSwatchHexes[i]));
                    bool hov = (_hoverId == cid);
                    float rad = sel ? 8.8f : (hov ? 10.2f : 9.4f);

                    if (sel) {
                        _br->SetColor(Argb(pal.textPrimary));
                        _rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(scx, scy), 11.4f, 11.4f), _br, 1.5f);
                    }
                    _br->SetColor(RgbColor(sr, sg, sb));
                    _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(scx, scy), rad, rad), _br);
                    _br->SetColor(D2D1::ColorF(0, 0, 0, _isDark ? 0.28f : 0.16f));
                    _rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(scx, scy), rad, rad), _br, 0.75f);
                }
            }

            float hx = rx + kContentW - hexW;
            registerHit(CID_LIGHT_HEX_INPUT, hx, y, hexW - 26.0f, 28.0f, true, true, L"点击输入 #RRGGBB 回车应用");
            float applyX = hx + hexW - 24.5f;
            registerHit(CID_LIGHT_HEX_APPLY, applyX, y + 3.5f, 21.0f, 21.0f, true, true, L"应用自定义色值");
            if (intersects(hx - 2.0f, y - 2.0f, hx + hexW + 3.0f, y + 30.0f)) {
                bool hexFocused = (_focusedInput == CID_LIGHT_HEX_INPUT);
                drawRecessed(hx, y + 1.0f, hexW, 26.0f, 13.0f, pal.inputBg, hexFocused ? pal.accent : pal.recessedBorder);

                uint8_t pr, pg, pb;
                AppConfig::ParseHexRgb(hexFocused ? _hexEditText : _config.mbColorHex, pr, pg, pb);
                _br->SetColor(RgbColor(pr, pg, pb));
                _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(hx + 12.0f, y + 14.0f), 4.8f, 4.8f), _br);
                _br->SetColor(D2D1::ColorF(0, 0, 0, _isDark ? 0.30f : 0.16f));
                _rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(hx + 12.0f, y + 14.0f), 4.8f, 4.8f), _br, 0.75f);

                std::wstring hexWstr = Utf8ToWide(hexFocused ? _hexEditText : _config.mbColorHex);
                drawText(hexWstr, _tfMonoSm, hx + 21.0f, y + 1.0f, 59.0f, 26.0f, pal.textPrimary);
                if (hexFocused && _caretVisible) {
                    const float advSm = (_monoCache[2].ready && _monoCache[2].advance > 1.0f) ? _monoCache[2].advance : 6.45f;
                    float caretX = std::min(hx + 78.0f, hx + 21.0f + (float)hexWstr.size() * advSm);
                    _br->SetColor(Argb(pal.accent));
                    _rt->FillRectangle(D2D1::RectF(caretX, y + 7.0f, caretX + 1.4f, y + 21.0f), _br);
                }

                drawLiquidGlass(applyX, y + 3.5f, 21.0f, 21.0f, 10.5f, hexFocused,
                                _hoverId == CID_LIGHT_HEX_APPLY, _pressedId == CID_LIGHT_HEX_APPLY,
                                1.0f, CID_LIGHT_HEX_APPLY, true);
                d2d_icons::DrawCheck(_rt, _br, _roundStroke, applyX + 5.0f, y + 8.2f, 11.0f,
                                     Argb(hexFocused ? pal.onAccent : pal.textPrimary));
            }
            y += 28.0f + 10.0f;

            // Brightness slider
            if (intersects(rx - 4.0f, y - 6.0f, rx + kContentW + 4.0f, y + 30.0f)) {
                drawText(L"亮度", _tfSmall, rx, y, 34.0f, 24.0f, pal.textSecondary);
                int briDisp = (_draggingSlider == CID_LIGHT_BRI_SLIDER) ? _liveBri : _config.mbBrightness;
                drawSlider(CID_LIGHT_BRI_SLIDER, rx + 36.0f, y, kContentW - 76.0f, briDisp / 100.0f, true);
                drawText(std::to_wstring(briDisp) + L"%", _tfMonoSm, rx + kContentW - 38.0f, y, 38.0f, 24.0f,
                         _draggingSlider == CID_LIGHT_BRI_SLIDER ? pal.accent : pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
            y += 24.0f + 6.0f;

            // Speed slider (dynamic modes only)
            bool isDyn = lit && mode != "static";
            if (isDyn) {
                if (intersects(rx - 4.0f, y - 6.0f, rx + kContentW + 4.0f, y + 30.0f)) {
                    drawText(L"速度", _tfSmall, rx, y, 34.0f, 24.0f, pal.textSecondary);
                    int spdDisp = (_draggingSlider == CID_LIGHT_SPD_SLIDER) ? _liveSpd : _config.mbSpeed;
                    drawSlider(CID_LIGHT_SPD_SLIDER, rx + 36.0f, y, kContentW - 76.0f, (spdDisp - 1.0f) / 5.0f, true);
                    drawText(L"L" + std::to_wstring(spdDisp), _tfMonoSm, rx + kContentW - 38.0f, y, 38.0f, 24.0f,
                             _draggingSlider == CID_LIGHT_SPD_SLIDER ? pal.accent : pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
                }
                y += 24.0f + 6.0f;
            }

            // DDR5 RAM Sub-row
            bool synced = _config.syncRamWithMotherboard;
            if (intersects(rx - 2.0f, y - 4.0f, rx + kContentW + 6.0f, y + 32.0f)) {
                if (intersects(rx, y, rx + 20.0f, y + 26.0f)) {
                    d2d_icons::DrawRam(_rt, _br, _roundStroke, rx, y + 6.0f, 13.5f, Argb(pal.textSecondary));
                }
                drawText(L"内存灯", _tfBody, rx + 20.0f, y, 48.0f, 26.0f, pal.textPrimary);
                std::wstring ramTag = L"未检测到";
                if (_snap.ramRgb.available) {
                    int cnt = _snap.ramRgb.dimms.empty() ? 2 : (int)_snap.ramRgb.dimms.size();
                    ramTag = std::to_wstring(cnt) + L"×DDR5 · ENE";
                } else if (!_snap.isAdmin) {
                    ramTag = L"需管理员";
                }
                drawText(ramTag, _tfMonoXs, rx + 68.0f, y + 0.5f, 136.0f, 26.0f, pal.textMuted);

                float syncW = 72.0f;
                float syncX = rx + kContentW - swW - 8.0f - syncW;
                registerHit(CID_RAM_SYNC_BTN, syncX, y + 1.0f, syncW, 24.0f, true, true, L"切换内存灯与主板同步或独立调色");
                if (intersects(syncX - 3.0f, y - 2.0f, syncX + syncW + 3.0f, y + 29.0f)) {
                    drawLiquidGlass(syncX, y + 1.0f, syncW, 24.0f, 12.0f, false,
                                    _hoverId == CID_RAM_SYNC_BTN, _pressedId == CID_RAM_SYNC_BTN,
                                    1.0f, CID_RAM_SYNC_BTN, true);
                    if (synced) {
                        _br->SetColor(Argb(pal.accent));
                        _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(syncX + 10.5f, y + 13.0f), 2.8f, 2.8f), _br);
                        drawText(L"同步主板", _tfSmall, syncX + 16.0f, y + 1.0f, syncW - 20.0f, 24.0f, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
                    } else {
                        drawText(L"独立调色", _tfSmall, syncX, y + 1.0f, syncW, 24.0f, pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
                    }
                }
                drawToggle(CID_RAM_ENABLE_TOGGLE, _ramToggleAnim, rx + kContentW - swW, y + 2.5f, _config.ramEnabled, true, true,
                           L"独立开关 DDR5 内存条灯光");
            }
            y += 26.0f;

            if (_config.ramEnabled && !synced) {
                y += 8.0f;
                if (intersects(rx - 2.0f, y - 2.0f, rx + kContentW + 2.0f, y + 36.0f)) {
                    drawRecessed(rx, y, kContentW, 34.0f, 10.0f, pal.drawerBg, pal.recessedBorder);
                    float rp = (kContentW - 24.0f - 18.0f) / 7.0f;
                    for (int i = 0; i < 8; i++) {
                        float sx = rx + 12.0f + i * rp;
                        float scx = sx + 9.0f, scy = y + 17.0f;
                        ControlId cid = (ControlId)(CID_RAM_SWATCH_0 + i);
                        registerHit(cid, sx - 2.0f, y + 5.0f, 22.0f, 24.0f, true, true, L"内存独立色: " + std::wstring(kSwatchNamesW[i]));
                        uint8_t sr, sg, sb;
                        AppConfig::ParseHexRgb(kSwatchHexes[i], sr, sg, sb);
                        bool sel = ToLowerAscii(_config.ramColorHex) == ToLowerAscii(kSwatchHexes[i]);
                        if (sel) {
                            _br->SetColor(Argb(pal.textPrimary));
                            _rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(scx, scy), 10.6f, 10.6f), _br, 1.5f);
                        }
                        _br->SetColor(RgbColor(sr, sg, sb));
                        _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(scx, scy), sel ? 8.2f : 8.8f, sel ? 8.2f : 8.8f), _br);
                    }
                }
            }
        }

        // ---------------------------------------------------------------------
        // BAND 2: 主板风扇 (IT8689E Thermal & Fan Control)
        // ---------------------------------------------------------------------
        if (redrawSection[1]) {
            float y = sectionStarts[1] + 13.0f;
            if (!_snap.isAdmin) {
                float bx = rx + kContentW - 72.0f;
                registerHit(CID_ADMIN_ELEVATE, bx, y + 6.0f, 64.0f, 24.0f, true, true, L"以管理员权限重启控制中心");
                if (intersects(rx - 2.0f, y - 2.0f, rx + kContentW + 2.0f, y + 38.0f)) {
                    drawRecessed(rx, y, kContentW, 36.0f, 10.0f, pal.drawerBg, pal.accentBorder);
                    d2d_icons::DrawShield(_rt, icons, _br, _roundStroke, rx + 10.0f, y + 11.0f, 14.0f, Argb(pal.accent));
                    drawText(L"风扇与内存灯需管理员权限", _tfBody, rx + 30.0f, y, 214.0f, 36.0f, pal.textPrimary);
                    drawLiquidGlass(bx, y + 6.0f, 64.0f, 24.0f, 12.0f, true,
                                    _hoverId == CID_ADMIN_ELEVATE, _pressedId == CID_ADMIN_ELEVATE,
                                    1.0f, CID_ADMIN_ELEVATE, true);
                    drawText(L"授权重启", _tfSmall, bx, y + 6.0f, 64.0f, 24.0f, pal.onAccent, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
                y += 36.0f + 10.0f;
            }

            bool hf = _snap.fans.connected;
            if (intersects(rx - 2.0f, y - 2.0f, rx + kContentW + 2.0f, y + 26.0f)) {
                if (intersects(rx, y, rx + 20.0f, y + 24.0f)) {
                    d2d_icons::DrawFan(_rt, icons, _br, rx, y + 4.5f, 14.5f, Argb(pal.textSecondary));
                }
                drawText(L"主板风扇", _tfTitle, rx + 21.0f, y, 64.0f, 24.0f, pal.textPrimary);
                if (hf) {
                    float allX = rx + 82.0f;
                    registerHit(CID_FAN_ALL_TOGGLE, allX, y + 2.0f, 38.0f, 20.0f, true, true, L"切换在线通道 / 全部 6 路插座");
                    drawLiquidGlass(allX, y + 2.0f, 38.0f, 20.0f, 10.0f, false,
                                    _hoverId == CID_FAN_ALL_TOGGLE, _pressedId == CID_FAN_ALL_TOGGLE,
                                    1.0f, CID_FAN_ALL_TOGGLE, true);
                    drawText(_showAllFans ? L"在线" : L"全部", _tfMicro, allX, y + 2.0f, 38.0f, 20.0f, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
                auto drawTempPair = [&](float& rightEdge, const wchar_t* lbl, int val, bool hasVal, bool isCpu) {
                    std::wstring vStr = hasVal ? (std::to_wstring(val) + L"°") : L"--°";
                    unsigned int vCol = !hasVal ? pal.textMuted : (isCpu && val >= 85 ? pal.crimson : (isCpu && val >= 75 ? pal.amber : pal.textPrimary));
                    float valW = hasVal && (val >= 100 || val <= -10) ? 28.0f : 24.0f;
                    float lblW = (wcslen(lbl) <= 2) ? 23.0f : 25.0f;
                    rightEdge -= valW;
                    drawText(vStr, _tfMonoMd, rightEdge, y, valW, 24.0f, vCol, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    rightEdge -= lblW;
                    drawText(lbl, _tfMicro, rightEdge, y + 0.5f, lblW, 24.0f, pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    rightEdge -= 5.0f;
                };
                float tRight = rx + kContentW;
                drawTempPair(tRight, L"PCH", _snap.fans.pchTempC, hf, false);
                drawTempPair(tRight, L"VRM", _snap.fans.vrmTempC, hf, false);
                drawTempPair(tRight, L"主板", _snap.fans.systemTempC, hf, false);
                drawTempPair(tRight, L"CPU", _snap.fans.cpuTempC, hf, true);
            }
            y += 24.0f + 10.0f;

            std::array<SegmentOption, 5> fanProfiles;
            int selectedProfile = -1;
            const std::string profile = ToLowerAscii(_config.fanProfile);
            const bool missingBaseline = hf && !_snap.fans.hasTrustedBiosBaseline;
            for (int i = 0; i < 5; ++i) {
                fanProfiles[i] = { kFanProfLabelsW[i], hf && !(i == 0 && missingBaseline) };
                if (profile == ToLowerAscii(kFanProfIds[i])) selectedProfile = i;
            }
            if (missingBaseline) fanProfiles.front().tooltip = L"当前启动无原始 BIOS 基线，重启电脑后首次运行将自动捕获";
            drawSegments(CID_FAN_PROFILE_0, rx, y, kContentW, 32.0f, fanProfiles, selectedProfile, _tfBody, &_fanProfileLens);
            y += 32.0f + 10.0f;

            if (hf) {
                std::vector<const FanChannelSnapshot*> vis;
                vis.reserve(6);
                for (const auto& c : _snap.fans.channels) {
                    if (_showAllFans || c.isPresent) vis.push_back(&c);
                }
                float colW = (kContentW - 8.0f) * 0.5f;
                float tileH = 46.0f;
                const int rows = std::max(1, (static_cast<int>(vis.size()) + 1) / 2);
                if (vis.empty()) {
                    drawText(L"未检测到在线风扇通道", _tfSmall, rx, y, kContentW, tileH, pal.textMuted);
                }
                for (int i = 0; i < (int)vis.size(); i++) {
                    const FanChannelSnapshot& ch = *vis[i];
                    int r = i / 2, col = i % 2;
                    float tx = rx + col * (colW + 8.0f);
                    float ty = y + r * (tileH + 7.0f);
                    ControlId tid = (ControlId)(CID_FAN_TILE_0 + ch.index);
                    registerHit(tid, tx, ty, colW, tileH, true, true, L"点击精调 " + Utf8ToWide(ch.name));
                    if (!intersects(tx - 2.0f, ty - 2.0f, tx + colW + 2.0f, ty + tileH + 2.0f)) continue;

                    bool sel = _fanDrawerOpen && (_selectedFanIndex == ch.index);
                    bool hov = (_hoverId == tid);
                    const auto tileRR = RoundRect(tx, ty, colW, tileH, 10.0f);
                    drawRecessed(tx, ty, colW, tileH, 10.0f, sel ? pal.tileSelectedBg : pal.tileSurface,
                                 sel ? pal.accentBorder : pal.tileBorder);
                    if (hov && !sel) {
                        _br->SetColor(Argb(pal.hoverTint));
                        _rt->FillRoundedRectangle(tileRR, _br);
                    }
                    drawPressLight(tid, tileRR, true, false);

                    drawText(Utf8ToWide(ch.name), _tfBody, tx + 10.0f, ty + 6.0f, 82.0f, 16.0f, ch.isPresent ? pal.textPrimary : pal.textMuted);
                    std::wstring mLbl = !ch.isAuto ? L"定速" : (ch.hasExtraVectors ? L"BIOS多段" : L"智能曲线");
                    drawText(mLbl, _tfMicro, tx + 10.0f, ty + 23.0f, 72.0f, 14.0f, !ch.isAuto ? pal.accent : pal.textMuted);

                    std::wstring rpmStr = ch.rpm > 0 ? std::to_wstring(ch.rpm) : L"--";
                    drawText(rpmStr, _tfMonoMd, tx + colW - 88.0f, ty + 6.0f, 54.0f, 16.0f, ch.rpm > 0 ? pal.textPrimary : pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    drawText(L"RPM", _tfMonoXs, tx + colW - 32.0f, ty + 7.0f, 23.0f, 15.0f, pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);

                    std::wstring pctStr = (ch.isAuto ? L"~" : L"") + std::to_wstring(ch.effectivePercent) + L"%";
                    drawText(pctStr, _tfMonoXs, tx + colW - 58.0f, ty + 23.0f, 49.0f, 14.0f, pal.textSecondary, DWRITE_TEXT_ALIGNMENT_TRAILING);

                    float pctRatio = ClampF(ch.effectivePercent / 100.0f, 0.0f, 1.0f);
                    float barW = (colW - 20.0f) * pctRatio;
                    unsigned int barCol = ch.effectivePercent >= 85 ? pal.crimson : (ch.effectivePercent >= 70 ? pal.amber : pal.accent);
                    _br->SetColor(Argb(pal.trackRail));
                    _rt->FillRoundedRectangle(RoundRect(tx + 10.0f, ty + tileH - 5.5f, colW - 20.0f, 2.0f, 1.0f), _br);
                    if (barW > 1.0f) {
                        _br->SetColor(d2d_icons::WithAlpha(Argb(barCol), 0.78f));
                        _rt->FillRoundedRectangle(RoundRect(tx + 10.0f, ty + tileH - 5.5f, barW, 2.0f, 1.0f), _br);
                    }
                }
                y += rows * tileH + (rows - 1) * 7.0f;

                if (_fanDrawerOpen && _selectedFanIndex >= 0 && _selectedFanIndex < 6) {
                    y += 9.0f;
                    const auto& chCfg = _config.customChannels[_selectedFanIndex];
                    const FanChannelSnapshot* live = _selectedFanIndex < (int)_snap.fans.channels.size() ? &_snap.fans.channels[_selectedFanIndex] : nullptr;
                    bool isCrit = SuperIoFanController::IsCriticalAutonomousOnlyChannel(_selectedFanIndex);
                    bool isMan = !isCrit && (live ? !live->isAuto : chCfg.customManual);
                    float dh = isMan ? 68.0f : 120.0f;

                    if (intersects(rx - 2.0f, y - 2.0f, rx + kContentW + 2.0f, y + dh + 2.0f)) {
                        drawRecessed(rx, y, kContentW, dh, 11.0f, pal.drawerBg, pal.recessedBorder);

                        float closeX = rx + kContentW - 30.0f;
                        float autoX = closeX - 124.0f;
                        if (intersects(rx, y + 4.0f, rx + kContentW, y + 34.0f)) {
                            std::wstring dTitle = L"精调 · " + Utf8ToWide(live ? live->name : chCfg.name) +
                                                  (isCrit ? L"（自主温控）" : L"（下限 25%）");
                            drawText(dTitle, _tfBody, rx + 12.0f, y + 7.0f, std::max(80.0f, autoX - (rx + 18.0f)), 24.0f, pal.textPrimary);

                            registerHit(CID_FAN_DRAWER_CLOSE, closeX, y + 8.0f, 22.0f, 22.0f, true, true, L"收起精调");
                            drawLiquidGlass(closeX, y + 8.0f, 22.0f, 22.0f, 11.0f, false,
                                            _hoverId == CID_FAN_DRAWER_CLOSE, _pressedId == CID_FAN_DRAWER_CLOSE,
                                            1.0f, CID_FAN_DRAWER_CLOSE, true);
                            d2d_icons::DrawCross(_rt, _br, _roundStroke, closeX + 6.0f, y + 14.0f, 10.0f, Argb(pal.textSecondary));

                            const std::array modes{
                                SegmentOption{ L"智能曲线" },
                                SegmentOption{ L"定速", !isCrit, isCrit ? L"核心散热通道仅使用硬件智能温控曲线（防过热）" : L"机箱风扇定速模式" }
                            };
                            drawSegments(CID_FAN_DRAWER_AUTO, autoX, y + 7.0f, 116.0f, 24.0f, modes, isMan ? 1 : 0, _tfSmall);
                        }

                        float sy = y + 37.0f;
                        if (isMan) {
                            int pct = std::max(25, std::min(100, _liveFanManual));
                            drawText(L"目标转速", _tfSmall, rx + 12.0f, sy, 54.0f, 24.0f, pal.textSecondary);
                            drawSlider(CID_FAN_MANUAL_SLIDER, rx + 68.0f, sy, kContentW - 122.0f, (pct - 25.0f) / 75.0f, true);
                            drawText(std::to_wstring(pct) + L"%", _tfMonoSm, rx + kContentW - 50.0f, sy, 38.0f, 24.0f, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
                        } else {
                            int maxFull = isCrit ? 80 : 85;
                            int sPct = std::max(25, std::min(90, _liveCurveStartPct));
                            int sTmp = std::max(20, std::min(60, _liveCurveStartTemp));
                            int fTmp = std::max(sTmp + 10, std::min(maxFull, _liveCurveFullTemp));

                            drawText(L"基础转速", _tfSmall, rx + 12.0f, sy, 54.0f, 24.0f, pal.textSecondary);
                            drawSlider(CID_FAN_CURVE_START_PCT, rx + 68.0f, sy, kContentW - 122.0f, (sPct - 25.0f) / 65.0f, true);
                            drawText(std::to_wstring(sPct) + L"%", _tfMonoSm, rx + kContentW - 50.0f, sy, 38.0f, 24.0f, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
                            sy += 26.0f;

                            drawText(L"起升温度", _tfSmall, rx + 12.0f, sy, 54.0f, 24.0f, pal.textSecondary);
                            drawSlider(CID_FAN_CURVE_START_TEMP, rx + 68.0f, sy, kContentW - 122.0f, (sTmp - 20.0f) / 40.0f, true);
                            drawText(std::to_wstring(sTmp) + L"°C", _tfMonoSm, rx + kContentW - 50.0f, sy, 38.0f, 24.0f, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
                            sy += 26.0f;

                            drawText(L"满速温度", _tfSmall, rx + 12.0f, sy, 54.0f, 24.0f, pal.textSecondary);
                            drawSlider(CID_FAN_CURVE_FULL_TEMP, rx + 68.0f, sy, kContentW - 122.0f, (fTmp - 45.0f) / (float)(maxFull - 45), true);
                            drawText(std::to_wstring(fTmp) + L"°C", _tfMonoSm, rx + kContentW - 50.0f, sy, 38.0f, 24.0f, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
                        }
                    }
                }
            } else {
                std::wstring offMsg = !_snap.isAdmin ? L"点击上方「授权重启」即可实时读取与调节 IT8689E 风扇"
                    : (!_snap.fans.error.empty() ? Utf8ToWide(_snap.fans.error) : L"未检测到主板风扇控制器");
                drawText(offMsg, _tfSmall, rx + 2.0f, y, kContentW - 4.0f, 24.0f, pal.textMuted);
            }
        }

        // ---------------------------------------------------------------------
        // BAND 3: 反馈 (Polling Rate & Onboard Slot 1)
        // ---------------------------------------------------------------------
        if (redrawSection[2]) {
            float y = sectionStarts[2] + 13.0f;
            const MouseSnapshot& m = _snap.mouse;
            if (intersects(rx, y, rx + kContentW, y + 22.0f)) {
                if (intersects(rx, y, rx + 20.0f, y + 22.0f)) {
                    d2d_icons::DrawPollingPulse(_rt, _br, _roundStroke, rx, y + 3.5f, 14.5f, Argb(pal.textSecondary));
                }
                drawText(L"反馈", _tfTitle, rx + 21.0f, y, 50.0f, 22.0f, pal.textPrimary);

                std::wstring obMeta = m.hasOnboardProfiles ? L"S1 就绪" : L"无板载";
                if (m.hasSlot1Data) {
                    int di = std::max(0, std::min(4, m.onboardSlot1DefaultIndex));
                    obMeta = L"S1 · " + std::to_wstring(m.onboardSlot1Dpis[di]) + L" · " + std::to_wstring(m.onboardSlot1ReportRateHz) + L"Hz";
                }
                drawText(obMeta, _tfMonoSm, rx + 90.0f, y, kContentW - 90.0f, 22.0f, pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
            y += 22.0f + 10.0f;

            std::array<SegmentOption, 4> reportRates;
            int selectedRate = -1;
            for (int i = 0; i < 4; ++i) {
                const int hz = kRateVals[i];
                const bool supported = m.supportedReportRatesHz.empty() ||
                    std::find(m.supportedReportRatesHz.begin(), m.supportedReportRatesHz.end(), hz) != m.supportedReportRatesHz.end();
                reportRates[i] = { std::to_wstring(hz) + L" Hz", m.connected && supported };
                if (m.connected && m.hasReportRate && m.currentReportRateHz == hz) selectedRate = i;
            }
            drawSegments(CID_RATE_0, rx, y, kContentW, 32.0f, reportRates, selectedRate, _tfMonoSm, &_reportRateLens);
            y += 32.0f + 11.0f;

            if (intersects(rx - 2.0f, y - 3.0f, rx + kContentW + 3.0f, y + 33.0f)) {
                if (intersects(rx, y, rx + 20.0f, y + 28.0f)) {
                    d2d_icons::DrawMicrochip(_rt, _br, _roundStroke, rx, y + 7.0f, 13.5f, Argb(pal.textSecondary));
                }
                drawText(L"板载内存", _tfBody, rx + 20.0f, y, 74.0f, 28.0f, pal.textSecondary);

                bool hasOb = m.connected && m.hasOnboardProfiles;
                float flashW = 76.0f;
                float flashX = rx + kContentW - flashW;
                float modeTrackW = 108.0f;
                float modeTrackX = flashX - 8.0f - modeTrackW;

                const std::array mouseModes{
                    SegmentOption{ L"板载", hasOb, L"硬件板载模式（脱机生效）" },
                    SegmentOption{ L"主机", hasOb, L"主机软件模式" }
                };
                const int selectedMouseMode = hasOb ? (m.isOnboardMode ? 0 : 1) : -1;
                drawSegments(CID_ONBOARD_MODE, modeTrackX, y, modeTrackW, 28.0f, mouseModes, selectedMouseMode, _tfBody, &_mouseModeLens);

                bool canFlash = hasOb && (m.onboardProfileFormat == 0x04);
                registerHit(CID_FLASH_SLOT1, flashX, y, flashW, 28.0f, canFlash, true, L"将当前 5 档 DPI 与回报率写入板载槽位 1 并校验 CRC16");
                if (intersects(flashX - 3.0f, y - 3.0f, flashX + flashW + 3.0f, y + 33.0f)) {
                    drawLiquidGlass(flashX, y, flashW, 28.0f, 14.0f, canFlash,
                                    canFlash && _hoverId == CID_FLASH_SLOT1, canFlash && _pressedId == CID_FLASH_SLOT1,
                                    canFlash ? 1.0f : 0.42f, CID_FLASH_SLOT1, true);
                    unsigned int fc = canFlash ? pal.onAccent : pal.textMuted;
                    d2d_icons::DrawSaveFlash(_rt, _br, _roundStroke, flashX + 12.0f, y + 8.0f, 12.0f, Argb(fc));
                    drawText(L"写入 S1", _tfSmall, flashX + 26.0f, y, 42.0f, 28.0f, fc);
                }
            }
            y += 28.0f;

            if (_confirmFlashVisible) {
                y += 9.0f;
                float yesW = 46.0f, noW = 46.0f;
                float yesX = rx + kContentW - 8.0f - yesW;
                float noX = yesX - 8.0f - noW;
                registerHit(CID_CONFIRM_NO, noX, y + 7.0f, noW, 26.0f, true, true, L"取消");
                registerHit(CID_CONFIRM_YES, yesX, y + 7.0f, yesW, 26.0f, true, true, L"确认写入板载 S1");
                if (intersects(rx - 2.0f, y - 2.0f, rx + kContentW + 2.0f, y + 42.0f)) {
                    drawRecessed(rx, y, kContentW, 40.0f, 10.0f, pal.drawerBg, pal.accentBorder);
                    int hz = m.hasReportRate ? m.currentReportRateHz : _config.preferredReportRateHz;
                    wchar_t sum[128];
                    std::swprintf(sum, 128, L"S1 [%d/%d/%d/%d/%d] · %dHz",
                                  _config.dpiPresets[0], _config.dpiPresets[1], _config.dpiPresets[2],
                                  _config.dpiPresets[3], _config.dpiPresets[4], hz);
                    drawText(sum, _tfMonoXs, rx + 10.0f, y, kContentW - 118.0f, 40.0f, pal.textPrimary);

                    drawLiquidGlass(noX, y + 7.0f, noW, 26.0f, 13.0f, false,
                                    _hoverId == CID_CONFIRM_NO, _pressedId == CID_CONFIRM_NO, 1.0f, CID_CONFIRM_NO, true);
                    drawText(L"取消", _tfSmall, noX, y + 7.0f, noW, 26.0f, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);

                    drawLiquidGlass(yesX, y + 7.0f, yesW, 26.0f, 13.0f, true,
                                    _hoverId == CID_CONFIRM_YES, _pressedId == CID_CONFIRM_YES, 1.0f, CID_CONFIRM_YES, true);
                    drawText(L"写入", _tfSmall, yesX, y + 7.0f, yesW, 26.0f, pal.onAccent, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
            }
        }

        // ---------------------------------------------------------------------
        // BAND 4: 精密 DPI 控制
        // ---------------------------------------------------------------------
        if (redrawSection[3]) {
            float y = sectionStarts[3] + 13.0f;
            int dispDpi = _pendingDpi;
            float ftW = 28.0f;
            float ftX = rx + kContentW - ftW;
            registerHit(CID_DPI_FINETUNE_TOGGLE, ftX, y, ftW, 24.0f, true, true, L"精确数值输入 / 存入预设档位");

            if (intersects(rx - 2.0f, y - 3.0f, rx + kContentW + 3.0f, y + 28.0f)) {
                if (intersects(rx, y, rx + 20.0f, y + 24.0f)) {
                    d2d_icons::DrawDpiReticle(_rt, _br, _roundStroke, rx, y + 4.5f, 14.5f, Argb(pal.textSecondary));
                }
                drawText(L"DPI", _tfTitle, rx + 21.0f, y, 42.0f, 24.0f, pal.textPrimary);
                if (intersects(ftX - 3.0f, y - 3.0f, ftX + ftW + 3.0f, y + 28.0f)) {
                    drawLiquidGlass(ftX, y, ftW, 24.0f, 12.0f, _dpiFineTuneOpen,
                                    _hoverId == CID_DPI_FINETUNE_TOGGLE, _pressedId == CID_DPI_FINETUNE_TOGGLE,
                                    1.0f, CID_DPI_FINETUNE_TOGGLE, true);
                    d2d_icons::DrawFineTune(_rt, _br, _roundStroke, ftX + 7.5f, y + 5.5f, 13.0f,
                                            Argb(_dpiFineTuneOpen ? pal.onAccent : pal.textSecondary));
                }
                drawText(L"DPI", _tfMonoXs, ftX - 36.0f, y + 3.0f, 26.0f, 20.0f, pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
                drawText(std::to_wstring(dispDpi), _tfMonoLg, ftX - 124.0f, y - 1.0f, 86.0f, 26.0f,
                         _draggingSlider == CID_DPI_SLIDER ? pal.accent : pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
            }
            y += 24.0f + 7.0f;

            float dpiRatio = ClampF((dispDpi - 400.0f) / 6000.0f, 0.0f, 1.0f);
            drawSlider(CID_DPI_SLIDER, rx, y, kContentW, dpiRatio, true);
            y += 24.0f;

            if (intersects(rx, y - 1.0f, rx + kContentW, y + 18.0f)) {
                const int ticks[5] = { 400, 1600, 3200, 4800, 6400 };
                float usable = kContentW - 2.0f * kSliderInset;
                for (int i = 0; i < 5; i++) {
                    float tr = (ticks[i] - 400.0f) / 6000.0f;
                    float tcx = rx + kSliderInset + tr * usable;
                    _br->SetColor(Argb(pal.divider));
                    _rt->FillRectangle(D2D1::RectF(tcx - 0.5f, y, tcx + 0.5f, y + 3.5f), _br);

                    std::wstring ts = std::to_wstring(ticks[i]);
                    float tw = 36.0f;
                    DWRITE_TEXT_ALIGNMENT al = (i == 0) ? DWRITE_TEXT_ALIGNMENT_LEADING
                                             : (i == 4 ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_CENTER);
                    float tx = (i == 0) ? (rx + 1.0f) : (i == 4 ? (rx + kContentW - tw - 1.0f) : (tcx - tw * 0.5f));
                    drawText(ts, _tfMonoXs, tx, y + 4.0f, tw, 13.0f, pal.textMuted, al);
                }
            }
            y += 18.0f + 8.0f;

            std::array<SegmentOption, 5> dpiPresets;
            const int selectedDpi = FindDpiPresetSlot(_pendingDpi);
            for (int i = 0; i < 5; ++i) {
                dpiPresets[i].label = std::to_wstring(_config.dpiPresets[i]);
            }
            drawSegments(CID_DPI_PRESET_0, rx, y, kContentW, 32.0f, dpiPresets, selectedDpi, _tfMonoSm, &_dpiPresetLens);
            y += 32.0f;

            if (_dpiFineTuneOpen) {
                y += 9.0f;
                float ix = rx + 58.0f;
                float saveX = rx + kContentW - 40.0f;
                float appX = saveX - 8.0f - 32.0f;
                registerHit(CID_DPI_CUSTOM_INPUT, ix, y + 7.0f, 90.0f, 26.0f, true, true, L"输入 100–25600（步进 50）回车应用");
                registerHit(CID_DPI_CUSTOM_APPLY, appX, y + 7.0f, 32.0f, 26.0f, true, true, L"立即应用此 DPI");
                registerHit(CID_DPI_CUSTOM_SAVE, saveX, y + 7.0f, 32.0f, 26.0f, true, true, L"存入当前选中 DPI 预设槽位");
                if (intersects(rx - 2.0f, y - 2.0f, rx + kContentW + 2.0f, y + 42.0f)) {
                    drawRecessed(rx, y, kContentW, 40.0f, 10.0f, pal.drawerBg, pal.recessedBorder);
                    drawText(L"自定义", _tfSmall, rx + 12.0f, y, 44.0f, 40.0f, pal.textSecondary);

                    bool dpiFocused = (_focusedInput == CID_DPI_CUSTOM_INPUT);
                    drawRecessed(ix, y + 7.0f, 90.0f, 26.0f, 13.0f, pal.inputBg, dpiFocused ? pal.accent : pal.recessedBorder);
                    std::wstring dpiTxt = Utf8ToWide(dpiFocused ? _dpiEditText : std::to_string(_pendingDpi));
                    drawText(dpiTxt, _tfMonoMd, ix, y + 7.0f, 90.0f, 26.0f, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
                    if (dpiFocused && _caretVisible) {
                        const float advMd = (_monoCache[1].ready && _monoCache[1].advance > 1.0f) ? _monoCache[1].advance : 7.04f;
                        float estW = (float)dpiTxt.size() * advMd;
                        float caretX = ix + 45.0f + estW * 0.5f + 1.0f;
                        _br->SetColor(Argb(pal.accent));
                        _rt->FillRectangle(D2D1::RectF(caretX, y + 12.5f, caretX + 1.4f, y + 27.5f), _br);
                    }

                    drawLiquidGlass(appX, y + 7.0f, 32.0f, 26.0f, 13.0f, true,
                                    _hoverId == CID_DPI_CUSTOM_APPLY, _pressedId == CID_DPI_CUSTOM_APPLY,
                                    1.0f, CID_DPI_CUSTOM_APPLY, true);
                    d2d_icons::DrawCheck(_rt, _br, _roundStroke, appX + 9.5f, y + 13.5f, 13.0f, Argb(pal.onAccent));

                    drawLiquidGlass(saveX, y + 7.0f, 32.0f, 26.0f, 13.0f, false,
                                    _hoverId == CID_DPI_CUSTOM_SAVE, _pressedId == CID_DPI_CUSTOM_SAVE,
                                    1.0f, CID_DPI_CUSTOM_SAVE, true);
                    d2d_icons::DrawSavePreset(_rt, icons, _br, _roundStroke, saveX + 9.5f, y + 13.5f, 13.0f, Argb(pal.textPrimary));
                }
            }
        }

        if (_contentUpperHeight > _viewportUpperHeight + 1.0f && intersects(cx + cw - 7.0f, cy, cx + cw, dockY)) {
            float sbH = std::max(28.0f, (_viewportUpperHeight / _contentUpperHeight) * (_viewportUpperHeight - 16.0f));
            float sbY = cy + 8.0f + (_scrollOffset / (_contentUpperHeight - _viewportUpperHeight)) * (_viewportUpperHeight - 16.0f - sbH);
            _br->SetColor(d2d_icons::WithAlpha(Argb(pal.textMuted), 0.42f));
            _rt->FillRoundedRectangle(RoundRect(cx + cw - 5.5f, sbY, 3.0f, sbH, 1.5f), _br);
        }

        _rt->PopAxisAlignedClip();
    }

    // =========================================================================
    // BAND 5 (BOTTOM / 最下 · 紧贴托盘): 鼠标状态 + Liquid Glass ButtonGroup 工具栏
    // =========================================================================
    if (intersects(cx, dockY, cx + cw, cy + ch)) {
        if (!dirtyInteriorDock) {
            _br->SetColor(Argb(pal.dockBg));
            const auto dock = D2D1::RectF(cx, dockY, cx + cw, cy + ch);
            _rt->PushAxisAlignedClip(dock, D2D1_ANTIALIAS_MODE_ALIASED);
            _rt->FillRoundedRectangle(chassisRR, _br);
            _rt->PopAxisAlignedClip();
            drawHairline(dockY, true);
        }

        const MouseSnapshot& m = _snap.mouse;
        float hy = dockY + 13.0f;

        if (intersects(rx - 2.0f, hy - 2.0f, rx + kContentW + 2.0f, hy + 40.0f)) {
            drawLiquidGlass(rx, hy, 36.0f, 36.0f, 11.0f, false, false, false, 1.0f, CID_NONE, false);
            d2d_icons::DrawMouseHero(_rt, _br, _roundStroke, rx + 8.0f, hy + 8.0f, 20.0f,
                                     Argb(m.connected ? pal.textPrimary : pal.textMuted));

            std::wstring mName = m.connected ? Utf8ToWide(m.deviceName) : L"未检测到在线鼠标";
            drawText(mName, _tfTitle, rx + 47.0f, hy + 1.0f, 200.0f, 18.0f, pal.textPrimary);

            _br->SetColor(Argb(m.connected ? pal.emerald : pal.textMuted));
            _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rx + 50.0f, hy + 28.0f), 3.0f, 3.0f), _br);

            if (!m.connected) {
                d2d_icons::DrawMoon(_rt, icons, _br, _roundStroke, rx + 58.0f, hy + 22.0f, 12.0f, Argb(pal.textMuted));
                drawText(L"休眠中或未连接", _tfSmall, rx + 74.0f, hy + 20.0f, 160.0f, 16.0f, pal.textMuted);
            } else if (m.isWired) {
                d2d_icons::DrawWiredUsb(_rt, _br, _roundStroke, rx + 58.0f, hy + 22.0f, 12.0f, Argb(pal.textSecondary));
                drawText(L"USB 有线 · HID++ " + Utf8ToWide(m.protocolVersion), _tfSmall, rx + 74.0f, hy + 20.0f, 174.0f, 16.0f, pal.textSecondary);
            } else {
                d2d_icons::DrawWireless(_rt, icons, _br, _roundStroke, rx + 58.0f, hy + 22.0f, 12.0f, Argb(pal.textSecondary));
                drawText(L"LIGHTSPEED 无线 · HID++ " + Utf8ToWide(m.protocolVersion), _tfSmall, rx + 74.0f, hy + 20.0f, 184.0f, 16.0f, pal.textSecondary);
            }

            bool hasBat = m.connected && m.hasBattery;
            int pct = hasBat ? std::max(0, std::min(100, m.batteryPercent)) : 0;
            bool charging = hasBat && (m.chargingState == ChargingState::Recharging ||
                                       m.chargingState == ChargingState::SlowCharging ||
                                       m.chargingState == ChargingState::AlmostFull);
            bool isLow = hasBat && !charging && pct <= _config.lowBatteryThreshold;

            unsigned int bCol = !hasBat ? pal.textMuted : (charging ? pal.accent : (isLow ? pal.crimson : pal.textPrimary));
            unsigned int frameCol = !hasBat ? pal.textMuted : (charging ? pal.accent : (isLow ? pal.crimson : pal.textSecondary));

            float bx = rx + kContentW - 35.5f;
            float by = hy + 10.0f;
            drawText(hasBat ? (std::to_wstring(pct) + L"%") : L"--%", _tfMonoLg, bx - 68.0f, hy + 5.0f, 60.0f, 26.0f, bCol, DWRITE_TEXT_ALIGNMENT_TRAILING);

            D2D1_ROUNDED_RECT bOut = D2D1::RoundedRect(D2D1::RectF(bx, by, bx + 32.0f, by + 16.0f), 4.5f, 4.5f);
            _br->SetColor(Argb(frameCol));
            _rt->DrawRoundedRectangle(bOut, _br, 1.3f);
            _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx + 33.2f, by + 4.9f, bx + 35.6f, by + 11.1f), 1.2f, 1.2f), _br);
            if (hasBat && pct > 0) {
                float fw = std::max(2.4f, 25.4f * (pct / 100.0f));
                _br->SetColor(Argb(bCol));
                _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx + 3.2f, by + 3.2f, bx + 3.2f + fw, by + 12.8f), 2.0f, 2.0f), _br);
            }
            if (charging) {
                d2d_icons::DrawBolt(_rt, icons, _br, bx + 11.0f, by + 2.5f, 11.0f, D2D1::ColorF(1, 1, 1, 1));
            }
        }

        // Utility Dock Strip
        float uy = dockY + 61.0f;
        drawHairline(uy, false);
        uy += 9.0f;

        if (intersects(rx - 4.0f, uy - 4.0f, rx + kContentW + 4.0f, uy + 34.0f)) {
            drawToggle(CID_AUTOSTART_TOGGLE, _autoStartToggleAnim, rx, uy + 4.5f, _autoStartChecked, !_autoStartBusy, false,
                       L"开机静默自启（部署至受管理员 ACL 保护的 runtime 目录，无 UAC 弹窗）", true);
            drawText(L"自启", _tfSmall, rx + 40.0f, uy, 32.0f, 28.0f, pal.textMuted);

            unsigned int stCol = _footerTone == 1 ? pal.accent : (_footerTone == 2 ? pal.amber : (_footerTone == 3 ? pal.crimson : pal.textMuted));
            drawText(_footerStatus, _tfSmall, rx + 74.0f, uy, kContentW - 178.0f, 28.0f, stCol, DWRITE_TEXT_ALIGNMENT_CENTER);

            const float grpW = 96.0f;
            const float grpH = 28.0f;
            const float grpX = rx + kContentW - grpW;
            const float itemW = grpW / 3.0f;
            registerHit(CID_REFRESH_BTN, grpX, uy, itemW, grpH, true, false, L"重探全部硬件并刷新状态");
            registerHit(CID_THEME_BTN, grpX + itemW, uy, itemW, grpH, true, false, _isDark ? L"切换到浅色外观" : L"切换到深色外观");
            registerHit(CID_EXIT_BTN, grpX + itemW * 2.0f, uy, itemW, grpH, true, false, L"退出控制中心");

            if (intersects(grpX - 3.0f, uy - 3.0f, grpX + grpW + 3.0f, uy + grpH + 5.0f)) {
                const bool grpHov = (_hoverId == CID_REFRESH_BTN || _hoverId == CID_THEME_BTN || _hoverId == CID_EXIT_BTN);
                const bool grpPrs = (_pressedId == CID_REFRESH_BTN || _pressedId == CID_THEME_BTN || _pressedId == CID_EXIT_BTN);
                drawLiquidGlass(grpX, uy, grpW, grpH, 14.0f, false, grpHov, grpPrs, 1.0f, CID_NONE, false);

                _br->SetColor(Argb(pal.divider));
                for (int s = 1; s <= 2; ++s) {
                    const float dx = grpX + itemW * s;
                    _rt->DrawLine(D2D1::Point2F(dx, uy + 7.5f), D2D1::Point2F(dx, uy + grpH - 7.5f), _br, 0.8f);
                }

                auto drawGroupItem = [&](ControlId id, int slotIdx, auto drawIconFn) {
                    const float ix = grpX + slotIdx * itemW;
                    const auto itemRR = RoundRect(ix + 2.0f, uy + 2.0f, itemW - 4.0f, grpH - 4.0f, 12.0f);
                    if (_hoverId == id) {
                        _br->SetColor(Argb(pal.hoverTint));
                        _rt->FillRoundedRectangle(itemRR, _br);
                    }
                    drawPressLight(id, itemRR, false, false);
                    drawIconFn(ix + (itemW - 13.0f) * 0.5f, uy + (grpH - 13.0f) * 0.5f);
                };

                drawGroupItem(CID_REFRESH_BTN, 0, [&](float ix, float iy) {
                    d2d_icons::DrawRefresh(_rt, icons, _br, _roundStroke, ix, iy, 13.0f, Argb(pal.textPrimary));
                });
                drawGroupItem(CID_THEME_BTN, 1, [&](float ix, float iy) {
                    if (_isDark) d2d_icons::DrawSun(_rt, _br, _roundStroke, ix - 0.5f, iy - 0.5f, 14.0f, Argb(pal.textPrimary));
                    else d2d_icons::DrawMoon(_rt, icons, _br, _roundStroke, ix, iy, 13.0f, Argb(pal.textPrimary));
                });
                drawGroupItem(CID_EXIT_BTN, 2, [&](float ix, float iy) {
                    d2d_icons::DrawQuit(_rt, _br, _roundStroke, ix, iy, 13.0f, Argb(pal.textPrimary));
                });
            }
        }
    }

    // Floating Hover Tooltip Pill (if hovered >= 450ms)
    if (_tooltipShown && _hoverId != CID_NONE) {
        for (const auto& hr : _hits) {
            if (hr.id == _hoverId && !hr.tooltip.empty()) {
                float tw = std::min(kContentW - 12.0f, (float)hr.tooltip.size() * 9.5f + 22.0f);
                float th = 22.0f;
                float ttx = ClampF(hr.x + hr.w * 0.5f - tw * 0.5f, cx + 10.0f, cx + cw - tw - 10.0f);
                float tty = hr.y - th - 6.0f;
                if (tty < cy + 8.0f) tty = hr.y + hr.h + 6.0f;
                D2D1_ROUNDED_RECT ttRR = D2D1::RoundedRect(D2D1::RectF(ttx, tty, ttx + tw, tty + th), 7.0f, 7.0f);
                _br->SetColor(Argb(_isDark ? 0xF215171Bu : 0xF2141518u));
                _rt->FillRoundedRectangle(ttRR, _br);
                _br->SetColor(Argb(0x30FFFFFFu));
                _rt->DrawRoundedRectangle(ttRR, _br, 0.75f);
                drawText(hr.tooltip, _tfMicro, ttx + 6.0f, tty, tw - 12.0f, th, 0xFFF4F4F5u, DWRITE_TEXT_ALIGNMENT_CENTER);
                break;
            }
        }
    }

    // 3. Restrained Precision Neutral Outer Border (skipped completely on fast interior dirty updates)
    if (!fastInterior) {
        D2D1_ROUNDED_RECT rimOuter = D2D1::RoundedRect(
            D2D1::RectF(cx + 0.5f, cy + 0.5f, cx + cw - 0.5f, cy + ch - 0.5f),
            std::max(1.0f, cornerR - 0.5f), std::max(1.0f, cornerR - 0.5f));
        _br->SetColor(Argb(pal.outerBorder));
        _rt->DrawRoundedRectangle(rimOuter, _br, 1.0f);

        if (_brushes.topSpecBar && intersects(cx, cy, cx + cw, cy + 2.0f)) {
            _brushes.topSpecBar->SetStartPoint(D2D1::Point2F(cx + 16.0f, cy + 0.8f));
            _brushes.topSpecBar->SetEndPoint(D2D1::Point2F(cx + cw - 16.0f, cy + 0.8f));
            _rt->FillRectangle(D2D1::RectF(cx + 16.0f, cy + 0.6f, cx + cw - 16.0f, cy + 1.5f), _brushes.topSpecBar);
        }
    }

        _rt->PopAxisAlignedClip();
        if (FAILED(_rt->EndDraw())) {
            ReleaseRenderTargetOnly();
            return false;
        }

        // Blit rendered tile slice into full backing DIB (~8 us in L2 cache!)
        const auto* src = static_cast<const uint32_t*>(_tileBits);
        auto* dst = static_cast<uint32_t*>(_dibBits);
        const size_t rowBytes = (size_t)sliceW * sizeof(uint32_t);
        for (int r = 0; r < sliceH; ++r) {
            std::memcpy(dst + (sliceTop + r) * _surfPxW + reqRect.left, src + r * _tilePxW, rowBytes);
        }
    }
    _frameValid = true;
    const RECT surfaceRc{ 0, 0, _surfPxW, _surfPxH };
    if (replaceAnimState) {
        _selectionAnimating = newlyAnimated && !IsRectEmpty(&newAnimArea);
        if (_selectionAnimating) IntersectRect(&_selectionArea, &newAnimArea, &surfaceRc);
        else _selectionArea = {};
    } else {
        RECT merged = prevSelectionArea;
        if (newlyAnimated && !IsRectEmpty(&newAnimArea)) UnionRect(&merged, &merged, &newAnimArea);
        _selectionAnimating = (wasSelectionAnimating || newlyAnimated) && !IsRectEmpty(&merged);
        if (_selectionAnimating) IntersectRect(&_selectionArea, &merged, &surfaceRc);
        else _selectionArea = {};
    }

    if (pushToWindow && !_offscreenMode) {
        PresentWindow(activeDirty);
        if (_selectionAnimating && !wasSelectionAnimating) SetTimer(_hwnd, kTimerAnim, 16, nullptr);
        if (!_selectionAnimating && wasSelectionAnimating) KillTimer(_hwnd, kTimerAnim);
        if (!_selectionAnimating && _draggingSlider == CID_NONE) {
            SetTimer(_hwnd, kTimerIdleTrim, 1500, nullptr);
            SetTimer(_hwnd, kTimerDeepHibernate, 30000, nullptr);
        } else {
            KillTimer(_hwnd, kTimerIdleTrim);
            KillTimer(_hwnd, kTimerDeepHibernate);
        }
    }
    return true;
}

void D2dPanelApp::PresentWindow(const RECT* dirtyPixels) {
    if (!_hwnd || !_dibDc) return;
    RECT area = dirtyPixels ? *dirtyPixels : RECT{ 0, 0, _surfPxW, _surfPxH };
    const int w = area.right - area.left;
    const int h = area.bottom - area.top;
    if (w <= 0 || h <= 0) return;

    if (_useDwmAcrylic) {
        int marginPx = (int)std::lround(10.0f * _dpi / 96.0f);
        int left = _workAreaPx.right - _surfPxW - marginPx;
        int top  = _workAreaPx.bottom - _surfPxH - marginPx;
        if (left < _workAreaPx.left) left = _workAreaPx.left;
        if (top < _workAreaPx.top) top = _workAreaPx.top;

        if (left != _lastWinLeft || top != _lastWinTop || _surfPxW != _lastWinW || _surfPxH != _lastWinH) {
            SetWindowPos(_hwnd, HWND_TOPMOST, left, top, _surfPxW, _surfPxH,
                         SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOREDRAW);
            _lastWinLeft = left; _lastWinTop = top;
            _lastWinW = _surfPxW; _lastWinH = _surfPxH;
        }

        HDC wdc = GetDC(_hwnd);
        if (wdc) {
            BitBlt(wdc, area.left, area.top, w, h, _dibDc, area.left, area.top, SRCCOPY);
            GdiFlush();
            ReleaseDC(_hwnd, wdc);
        }
        return;
    }

    // Legacy fallback: layered per-pixel alpha window
    int left = _workAreaPx.right - _surfPxW + (int)std::lround(6.0f * _dpi / 96.0f);
    int top  = _workAreaPx.bottom - _surfPxH + (int)std::lround(8.0f * _dpi / 96.0f);
    if (left < _workAreaPx.left) left = _workAreaPx.left;
    if (top < _workAreaPx.top) top = _workAreaPx.top;

    POINT dstPt = { left, top };
    SIZE sz = { _surfPxW, _surfPxH };
    POINT srcPt = { 0, 0 };
    BLENDFUNCTION bf = {};
    bf.BlendOp = AC_SRC_OVER;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat = AC_SRC_ALPHA;

    if (dirtyPixels) {
        const UPDATELAYEREDWINDOWINFO update = { sizeof(update), nullptr, &dstPt, &sz, _dibDc, &srcPt,
                                               0, &bf, ULW_ALPHA, &area };
        if (UpdateLayeredWindowIndirect(_hwnd, &update)) return;
    }
    UpdateLayeredWindow(_hwnd, nullptr, &dstPt, &sz, _dibDc, &srcPt, 0, &bf, ULW_ALPHA);
}

void D2dPanelApp::RequestPaint() {
    if (!_hwnd || _closing || _paintQueued) return;
    _paintQueued = PostMessageW(_hwnd, WM_APP_PAINT_PANEL, 0, 0) != FALSE;
    if (!_paintQueued) LayoutAndPaint(true);
}

void D2dPanelApp::PaintControls(ControlId first, ControlId second) {
    if (_paintQueued || _closing) return;
    if (!_frameValid) {
        RequestPaint();
        return;
    }

    auto matches = [&](ControlId candidate, ControlId target) -> bool {
        if (target == CID_NONE) return false;
        if (candidate == target) return true;
        // Unified Liquid Glass ButtonGroup (Refresh | Theme | Exit) swells as a single pill — repaint whole group!
        const bool tDockGrp = (target == CID_REFRESH_BTN || target == CID_THEME_BTN || target == CID_EXIT_BTN);
        const bool cDockGrp = (candidate == CID_REFRESH_BTN || candidate == CID_THEME_BTN || candidate == CID_EXIT_BTN);
        if (tDockGrp && cDockGrp) return true;
        // Unified #HEX input + Apply pill share one recessed border
        const bool tHex = (target == CID_LIGHT_HEX_INPUT || target == CID_LIGHT_HEX_APPLY);
        const bool cHex = (candidate == CID_LIGHT_HEX_INPUT || candidate == CID_LIGHT_HEX_APPLY);
        if (tHex && cHex) return true;
        return false;
    };

    RECT dirty{};
    const float scale = _dpi / 96.0f;
    const float viewportTop = (_useDwmAcrylic && !_offscreenMode) ? 0.0f : kShadowPadT;
    for (const auto& hit : _hits) {
        if (!matches(hit.id, first) && !matches(hit.id, second)) continue;
        constexpr float pad = 8.0f;
        float top = hit.y - pad;
        float bottom = hit.y + hit.h + pad;
        if (hit.inScrollArea) {
            top = std::max(top, viewportTop);
            bottom = std::min(bottom, viewportTop + _viewportUpperHeight);
        }
        const RECT bounds{ static_cast<LONG>(std::floor((hit.x - pad) * scale)), static_cast<LONG>(std::floor(top * scale)),
                           static_cast<LONG>(std::ceil((hit.x + hit.w + pad) * scale)), static_cast<LONG>(std::ceil(bottom * scale)) };
        UnionRect(&dirty, &dirty, &bounds);
    }
    if (IsRectEmpty(&dirty)) return;
    const RECT surface{ 0, 0, _surfPxW, _surfPxH };
    if (IntersectRect(&dirty, &dirty, &surface) && !LayoutAndPaint(true, &dirty, false)) RequestPaint();
}

void D2dPanelApp::PaintControlRow(ControlId id, float extraTopDip, float extraBotDip) {
    if (_paintQueued || _closing) return;
    if (!_frameValid) {
        RequestPaint();
        return;
    }
    const float scale = _dpi / 96.0f;
    const float viewportTop = (_useDwmAcrylic && !_offscreenMode) ? 0.0f : kShadowPadT;
    const float leftDip = ((_useDwmAcrylic && !_offscreenMode) ? 0.0f : kShadowPadL) + 4.0f;
    const float rightDip = ((_useDwmAcrylic && !_offscreenMode) ? 0.0f : kShadowPadL) + kChassisW - 4.0f;
    RECT dirty{};
    for (const auto& hit : _hits) {
        if (hit.id != id) continue;
        float top = hit.y - extraTopDip;
        float bottom = hit.y + hit.h + extraBotDip;
        if (hit.inScrollArea) {
            top = std::max(top, viewportTop);
            bottom = std::min(bottom, viewportTop + _viewportUpperHeight);
        }
        const RECT bounds{ static_cast<LONG>(std::floor(leftDip * scale)), static_cast<LONG>(std::floor(top * scale)),
                           static_cast<LONG>(std::ceil(rightDip * scale)), static_cast<LONG>(std::ceil(bottom * scale)) };
        UnionRect(&dirty, &dirty, &bounds);
        break;
    }
    if (IsRectEmpty(&dirty)) {
        RequestPaint();
        return;
    }
    const RECT surface{ 0, 0, _surfPxW, _surfPxH };
    if (IntersectRect(&dirty, &dirty, &surface) && !LayoutAndPaint(true, &dirty, false)) RequestPaint();
}

void D2dPanelApp::PaintBand(int bandIdx) {
    if (_paintQueued || _closing) return;
    if (!_frameValid) {
        RequestPaint();
        return;
    }
    const float sc = _dpi / 96.0f;
    const bool liveDwm = (_useDwmAcrylic && !_offscreenMode);
    const float padL = liveDwm ? 0.0f : (_offscreenMode ? 30.0f : kShadowPadL);
    const float padT = liveDwm ? 0.0f : (_offscreenMode ? 28.0f : kShadowPadT);
    const float leftDip = padL + 3.0f;
    const float rightDip = padL + kChassisW - 3.0f;

    float topDip = padT;
    float botDip = padT + _viewportUpperHeight;
    if (bandIdx == 4) {
        topDip = padT + _viewportUpperHeight + 1.5f;
        const float padB = liveDwm ? 0.0f : (_offscreenMode ? 32.0f : kShadowPadB);
        botDip = _winHeightDip - padB - (liveDwm ? 1.5f : 2.0f);
    } else if (bandIdx >= 0 && bandIdx < 4) {
        const auto heights = ComputeUpperSectionHeights();
        float y = padT - _scrollOffset;
        for (int i = 0; i < bandIdx; ++i) y += heights[i];
        topDip = std::max(padT + (liveDwm ? 1.0f : 18.5f), y - 2.0f);
        botDip = std::min(padT + _viewportUpperHeight - 1.0f, y + heights[bandIdx] + 2.0f);
    }
    if (botDip <= topDip) return;

    RECT dirty{
        static_cast<LONG>(std::floor(leftDip * sc)),
        static_cast<LONG>(std::floor(topDip * sc)),
        static_cast<LONG>(std::ceil(rightDip * sc)),
        static_cast<LONG>(std::ceil(botDip * sc))
    };
    const RECT surface{ 0, 0, _surfPxW, _surfPxH };
    if (IntersectRect(&dirty, &dirty, &surface) && !LayoutAndPaint(true, &dirty, false)) RequestPaint();
}

bool D2dPanelApp::TryFastScroll(float oldScroll, float newScroll, bool presentToWindow) {
    if (!_frameValid || !_dibBits || !_useDwmAcrylic || _offscreenMode || _tooltipShown || _selectionAnimating) return false;
    const float sc = _dpi / 96.0f;
    const int dyPx = (int)std::lround((newScroll - oldScroll) * sc);
    if (dyPx == 0) return true;

    const float exactScroll = oldScroll + (float)dyPx / sc;
    const float maxScroll = std::max(0.0f, _contentUpperHeight - _viewportUpperHeight);
    if (exactScroll < -0.25f || exactScroll > maxScroll + 0.25f) return false;

    // Scroll interior safely between the 8.5-DIP rounded corners (left/right content starts at 18 DIP!)
    // and right below the 2-DIP top rim so zero top-edge tearing or rounded-corner smearing can ever occur.
    const int topPx = std::max(2, (int)std::ceil(2.0f * sc));
    const int botPx = std::min(_surfPxH - 2, (int)std::floor(_viewportUpperHeight * sc) - 1);
    const int leftPx = (int)std::ceil(9.0f * sc);
    const int rightPx = _surfPxW - (int)std::ceil(9.0f * sc);
    const int copyW = rightPx - leftPx;
    const int viewH = botPx - topPx;
    const int shift = std::abs(dyPx);
    if (copyW <= 16 || viewH <= shift + 24) return false;

    RestoreCaretPixels();
    const float prevScroll = _scrollOffset;
    _scrollOffset = ClampF(exactScroll, 0.0f, maxScroll);
    const float dipShift = (float)dyPx * (96.0f / _dpi);
    for (auto& hr : _hits) {
        if (hr.inScrollArea) hr.y -= dipShift;
    }

    auto* bits = static_cast<uint32_t*>(_dibBits);
    const size_t rowBytes = (size_t)copyW * sizeof(uint32_t);
    RECT exposed{};
    if (dyPx > 0) {
        for (int row = topPx; row < botPx - shift; ++row) {
            std::memmove(bits + row * _surfPxW + leftPx, bits + (row + shift) * _surfPxW + leftPx, rowBytes);
        }
        exposed = { leftPx, std::max(topPx, botPx - shift - 2), rightPx, botPx };
    } else {
        for (int row = botPx - 1; row >= topPx + shift; --row) {
            std::memmove(bits + row * _surfPxW + leftPx, bits + (row - shift) * _surfPxW + leftPx, rowBytes);
        }
        exposed = { leftPx, topPx, rightPx, std::min(botPx, topPx + shift + 2) };
    }

    if (!LayoutAndPaint(false, &exposed, false)) {
        _scrollOffset = prevScroll;
        for (auto& hr : _hits) {
            if (hr.inScrollArea) hr.y += dipShift;
        }
        return false;
    }
    if (_contentUpperHeight > _viewportUpperHeight + 1.0f) {
        // Direct-pixel 3-DIP scrollbar strip update (~0.4 us, zero BindDC switch!)
        const Palette pal = GetPalette();
        auto premul = [](unsigned int argb) -> uint32_t {
            uint32_t a = (argb >> 24) & 0xFFu;
            uint32_t r = (((argb >> 16) & 0xFFu) * a + 127u) / 255u;
            uint32_t g = (((argb >> 8) & 0xFFu) * a + 127u) / 255u;
            uint32_t b = ((argb & 0xFFu) * a + 127u) / 255u;
            return (a << 24) | (r << 16) | (g << 8) | b;
        };
        const uint32_t bgPx = premul(pal.chassisBg);
        const uint32_t bgA = (bgPx >> 24) & 0xFFu, bgR = (bgPx >> 16) & 0xFFu, bgG = (bgPx >> 8) & 0xFFu, bgB = bgPx & 0xFFu;
        const uint32_t thA = 107u; // 0.42 * 255
        const uint32_t thR = (((pal.textMuted >> 16) & 0xFFu) * thA + 127u) / 255u;
        const uint32_t thG = (((pal.textMuted >> 8) & 0xFFu) * thA + 127u) / 255u;
        const uint32_t thB = ((pal.textMuted & 0xFFu) * thA + 127u) / 255u;
        const uint32_t inv = 255u - thA;
        const uint32_t thumbPx =
            ((thA + (bgA * inv + 127u) / 255u) << 24) |
            ((thR + (bgR * inv + 127u) / 255u) << 16) |
            ((thG + (bgG * inv + 127u) / 255u) << 8) |
            (thB + (bgB * inv + 127u) / 255u);

        const float sbH = std::max(28.0f, (_viewportUpperHeight / _contentUpperHeight) * (_viewportUpperHeight - 16.0f));
        const float sbY = 8.0f + (_scrollOffset / (_contentUpperHeight - _viewportUpperHeight)) * (_viewportUpperHeight - 16.0f - sbH);
        const int sbX0 = std::max(rightPx, (int)std::floor((kChassisW - 5.5f) * sc));
        const int sbX1 = std::min(_surfPxW - 2, (int)std::ceil((kChassisW - 2.5f) * sc));
        const int sbY0 = std::max((int)std::ceil(8.5f * sc), (int)std::floor(sbY * sc));
        const int sbY1 = std::min(botPx, (int)std::ceil((sbY + sbH) * sc));
        const int sbStripTop = std::max(topPx, (int)std::ceil(8.5f * sc));
        for (int row = sbStripTop; row < botPx; ++row) {
            uint32_t* dst = bits + row * _surfPxW;
            for (int col = rightPx; col < _surfPxW - 2; ++col) {
                dst[col] = (row >= sbY0 && row < sbY1 && col >= sbX0 && col < sbX1) ? thumbPx : bgPx;
            }
        }
    }
    if (presentToWindow) {
        RECT fullView{ leftPx, topPx, _surfPxW - 2, botPx };
        PresentWindow(&fullView);
        // Re-sync hover target under stationary cursor after scrolling content underneath it
        if (_hwnd) {
            POINT pt{};
            if (GetCursorPos(&pt) && ScreenToClient(_hwnd, &pt)) {
                const ControlId oldHov = _hoverId;
                HitRect hr;
                const ControlId newHov = HitTest(pt.x * 96.0f / _dpi, pt.y * 96.0f / _dpi, &hr);
                if (newHov != oldHov) {
                    _hoverId = newHov;
                    PaintControls(oldHov, newHov);
                }
            }
        }
    }
    return true;
}

// =============================================================================
// Interactive Workers & Message Loop
// =============================================================================

void D2dPanelApp::PostUi(std::function<void()> fn) {
    std::lock_guard<std::mutex> lk(_uiSyncLock);
    const bool wakeUi = _uiCallbacks.empty() && _hwnd;
    _uiCallbacks.push(std::move(fn));
    if (wakeUi) PostMessageW(_hwnd, WM_APP_UI_CALLBACK, 0, 0);
}

void D2dPanelApp::DrainUiCallbacks() {
    std::queue<std::function<void()>> batch;
    {
        std::lock_guard<std::mutex> lk(_uiSyncLock);
        std::swap(batch, _uiCallbacks);
    }
    while (!batch.empty()) { batch.front()(); batch.pop(); }
}

void D2dPanelApp::SetStatus(const std::string& utf8Msg, int tone) {
    PostUi([this, utf8Msg, tone]() {
        std::wstring next = Utf8ToWide(utf8Msg);
        if (_footerStatus == next && _footerTone == tone) return;
        _footerStatus = std::move(next);
        _footerTone = tone;
        if (_frameValid && !_paintQueued && !_closing) {
            const float scale = _dpi / 96.0f;
            const float padL = _useDwmAcrylic ? 0.0f : kShadowPadL;
            const float padT = _useDwmAcrylic ? 0.0f : kShadowPadT;
            const float rx = padL + kPadX;
            const float uy = padT + _viewportUpperHeight + 70.0f;
            RECT dirty{
                static_cast<LONG>(std::floor((rx + 72.0f) * scale)),
                static_cast<LONG>(std::floor((uy - 2.0f) * scale)),
                static_cast<LONG>(std::ceil((rx + kContentW - 100.0f) * scale)),
                static_cast<LONG>(std::ceil((uy + 30.0f) * scale))
            };
            const RECT surface{ 0, 0, _surfPxW, _surfPxH };
            if (IntersectRect(&dirty, &dirty, &surface) && LayoutAndPaint(true, &dirty)) return;
        }
        RequestPaint();
    });
}

void D2dPanelApp::NotifyDaemonSync() {
    SharedSnapshotShm cur = {};
    if (_shm.ReadCopy(cur)) {
        HWND dh = reinterpret_cast<HWND>((uintptr_t)cur.daemonHwnd);
        if (dh && IsWindow(dh)) PostMessageW(dh, WM_APP_SYNC_FROM_PANEL, 0, 0);
    }
}

DWORD WINAPI D2dPanelApp::MbWorkerThunk(LPVOID param) {
    if (auto* self = reinterpret_cast<D2dPanelApp*>(param)) self->MbWorkerLoop();
    return 0;
}

DWORD WINAPI D2dPanelApp::MouseWorkerThunk(LPVOID param) {
    if (auto* self = reinterpret_cast<D2dPanelApp*>(param)) self->MouseWorkerLoop();
    return 0;
}

void D2dPanelApp::StartWorkers() {
    _stopWorkersEvent.Reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    _mbQSignal.Reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    _mouseQSignal.Reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    _mbWorker.Reset(CreateThread(nullptr, 128 * 1024, &D2dPanelApp::MbWorkerThunk, this,
                                 STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr));
    _mouseWorker.Reset(CreateThread(nullptr, 64 * 1024, &D2dPanelApp::MouseWorkerThunk, this,
                                    STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr));
}

void D2dPanelApp::StopAndDrainWorkers() {
    if (!_stopWorkersEvent.Valid()) return;
    // Wait briefly so any queued hardware write (light/DPI/fan) finishes before exit!
    SetEvent(_stopWorkersEvent.Get());
    if (_mbQSignal.Valid()) SetEvent(_mbQSignal.Get());
    if (_mouseQSignal.Valid()) SetEvent(_mouseQSignal.Get());
    if (_mbWorker.Valid()) { WaitForSingleObject(_mbWorker.Get(), 4000); _mbWorker.Reset(); }
    if (_mouseWorker.Valid()) { WaitForSingleObject(_mouseWorker.Get(), 4000); _mouseWorker.Reset(); }
}

void D2dPanelApp::MbWorkerLoop() {
    HANDLE waits[2] = { _stopWorkersEvent.Get(), _mbQSignal.Get() };
    while (true) {
        std::function<void()> action;
        std::optional<AppConfig> configToSave;
        bool hasLight = false;
        LightingRequest lReq;
        std::string lLabel;
        bool doRefresh = false, force = false;
        bool stopping = (WaitForSingleObject(_stopWorkersEvent.Get(), 0) == WAIT_OBJECT_0);

        {
            std::lock_guard<std::mutex> lk(_mbQMutex);
            configToSave.swap(_pendingConfig);
            if (!_mbQ.empty()) {
                action = std::move(_mbQ.front());
                _mbQ.pop();
            } else if (_hasCoalescedLight) {
                hasLight = true;
                lReq = _coalescedLightReq;
                lLabel = _coalescedLightLabel;
                _hasCoalescedLight = false;
            } else if (!stopping && _mbRefreshPending.exchange(false)) {
                doRefresh = true;
                force = _mbForceRescan.exchange(false);
            }
        }

        if (!configToSave && !action && !hasLight && !doRefresh) {
            if (stopping) break;
            WaitForMultipleObjects(2, waits, FALSE, 250);
            continue;
        }

        if (configToSave) {
            std::string err;
            if (!configToSave->Save(err)) SetStatus(err, 2);
            else if (!stopping) NotifyDaemonSync();
        }

        if (action) {
            action();
        } else if (hasLight) {
            LightingApplyResult res = _hub.ApplyLighting(lReq);
            std::string sum = res.BuildStatusSummary(lLabel);
            int tone = res.AllSucceeded() ? 1 : (res.mbOk ? 2 : 3);
            if (!stopping) {
                SetStatus(sum, tone);
                PostUi([this, res]() {
                    bool changed = false;
                    if (_snap.motherboardRgb.connected != res.mbOk) {
                        _snap.motherboardRgb.connected = res.mbOk;
                        changed = true;
                    }
                    if (res.ramAttempted && res.ramOk && !_snap.ramRgb.available) {
                        _snap.ramRgb.available = true;
                        changed = true;
                    }
                    if (changed) PaintBand(0);
                });
            }
        } else if (doRefresh) {
            const uint64_t genBefore = _mbWriteGen.load();
            SystemSnapshot mb = _hub.ReadMotherboardSnapshot(force);
            if (_mbWriteGen.load() != genBefore) continue; // a user write superseded this background poll
            _shm.WriteMotherboard(mb, false);
            PostUi([this, mb, genBefore]() {
                if (_mbWriteGen.load() != genBefore) return;
                const bool unchanged = MbVisualEquals(_snap, mb);
                const bool sameLayout = (_snap.isAdmin == mb.isAdmin &&
                                         _snap.motherboardRgb.connected == mb.motherboardRgb.connected &&
                                         _snap.ramRgb.available == mb.ramRgb.available &&
                                         _snap.ramRgb.dimms.size() == mb.ramRgb.dimms.size() &&
                                         _snap.fans.connected == mb.fans.connected &&
                                         _snap.fans.channels.size() == mb.fans.channels.size());
                _snap.isAdmin = mb.isAdmin;
                _snap.motherboardRgb = mb.motherboardRgb;
                _snap.fans = mb.fans;
                _snap.ramRgb = mb.ramRgb;
                SyncLiveSlidersFromState();
                if (unchanged) return;
                if (sameLayout) PaintBand(1);
                else RequestPaint();
            });
        }
    }
    // CRITICAL: Release all WMI COM proxies and call CoUninitialize on THIS exact worker thread before exit!
    _hub.ShutdownWmi();
}

void D2dPanelApp::MouseWorkerLoop() {
    HANDLE waits[2] = { _stopWorkersEvent.Get(), _mouseQSignal.Get() };
    while (true) {
        std::function<void()> action;
        bool hasDpi = false;
        int dpiVal = 0;
        bool doRefresh = false, force = false;
        bool stopping = (WaitForSingleObject(_stopWorkersEvent.Get(), 0) == WAIT_OBJECT_0);

        {
            std::lock_guard<std::mutex> lk(_mouseQMutex);
            if (!_mouseQ.empty()) {
                action = std::move(_mouseQ.front());
                _mouseQ.pop();
            } else if (_hasCoalescedDpi) {
                hasDpi = true;
                dpiVal = _coalescedDpiVal;
                _hasCoalescedDpi = false;
            } else if (!stopping && _mouseRefreshPending.exchange(false)) {
                doRefresh = true;
                force = _mouseForceRescan.exchange(false);
            }
        }

        if (!action && !hasDpi && !doRefresh) {
            if (stopping) break;
            WaitForMultipleObjects(2, waits, FALSE, 250);
            continue;
        }

        if (action) {
            action();
        } else if (hasDpi) {
            const uint64_t gen = _mouseWriteGen.load();
            std::string err;
            bool ok = _hub.SetMouseDpi(dpiVal, err);
            if (!stopping) {
                SetStatus(ok ? (std::to_string(dpiVal) + " DPI ✓") : err, ok ? 1 : 3);
                if (ok) {
                    // Fast lossless path: mouse acknowledged exact dpiVal — update SHM directly without burning 35ms on 4 RF reads!
                    if (auto* raw = _shm.Raw()) {
                        InterlockedIncrement(&raw->seq);
                        raw->mouseHasDpi = 1;
                        raw->mouseCurrentDpi = dpiVal;
                        InterlockedIncrement(&raw->seq);
                    }
                    NotifyDaemonSync();
                } else {
                    MouseSnapshot ms = _hub.ReadMouseSnapshot(false);
                    _shm.WriteMouse(ms);
                    NotifyDaemonSync();
                    PostUi([this, ms, gen]() {
                        if (_mouseWriteGen.load() != gen) return;
                        _snap.mouse = ms;
                        SyncLiveSlidersFromState();
                        PaintBand(3);
                    });
                }
            }
        } else if (doRefresh) {
            const uint64_t genBefore = _mouseWriteGen.load();
            MouseSnapshot ms = _hub.ReadMouseSnapshot(force);
            if (_mouseWriteGen.load() != genBefore) continue;
            _shm.WriteMouse(ms);
            PostUi([this, ms, genBefore]() {
                if (_mouseWriteGen.load() != genBefore) return;
                const bool unchanged = MouseVisualEquals(_snap.mouse, ms);
                _snap.mouse = ms;
                SyncLiveSlidersFromState();
                if (unchanged) return;
                NotifyDaemonSync();
                PaintBand(4);
                PaintBand(2);
                PaintBand(3);
            });
        }
    }
}

void D2dPanelApp::SyncLiveSlidersFromState() {
    if (_draggingSlider == CID_NONE) {
        _liveBri = _config.mbBrightness;
        _liveSpd = _config.mbSpeed;
        if (_snap.mouse.connected && _snap.mouse.hasDpi) {
            _pendingDpi = _snap.mouse.currentDpi;
            if (_focusedInput != CID_DPI_CUSTOM_INPUT)
                _dpiEditText = std::to_string(_pendingDpi);
            const int slot = FindDpiPresetSlot(_pendingDpi);
            if (slot >= 0) _selectedPresetSlot = slot;
        }
        if (_fanDrawerOpen && _selectedFanIndex >= 0 && _selectedFanIndex < (int)_snap.fans.channels.size()) {
            const auto& live = _snap.fans.channels[_selectedFanIndex];
            const int maxF = SuperIoFanController::IsCriticalAutonomousOnlyChannel(_selectedFanIndex) ? 80 : 85;
            _liveFanManual = std::max(25, live.effectivePercent);
            _liveCurveStartPct = std::max(25, std::min(90, live.startPercent));
            _liveCurveStartTemp = std::max(20, std::min(60, live.startTempC));
            _liveCurveFullTemp = std::max(_liveCurveStartTemp + 10, std::min(maxF, live.fullTempC));
        }
    }
}

// =============================================================================
// Input & Command Handlers
// =============================================================================

D2dPanelApp::ControlId D2dPanelApp::HitTest(float dipX, float dipY, HitRect* outRect) const {
    // Check in reverse order so later/overlay rects match first
    for (int i = (int)_hits.size() - 1; i >= 0; i--) {
        const auto& r = _hits[i];
        if (r.inScrollArea) {
            float topClip = _useDwmAcrylic ? 0.0f : kShadowPadT;
            float botClip = topClip + _viewportUpperHeight;
            if (dipY < topClip || dipY > botClip) continue;
        }
        if (dipX >= r.x && dipX <= r.x + r.w && dipY >= r.y && dipY <= r.y + r.h) {
            if (outRect) *outRect = r;
            return r.id;
        }
    }
    return CID_NONE;
}

void D2dPanelApp::QueueConfigSave() {
    _config.Normalize();
    {
        std::lock_guard<std::mutex> lk(_mbQMutex);
        _pendingConfig = _config;
    }
    SetEvent(_mbQSignal.Get());
}

void D2dPanelApp::DispatchLighting(bool saveFlash, const std::string& okLabel) {
    SetStatus(saveFlash ? "正在写入闪存···" : "正在应用灯效···", 0);
    LightingRequest req = LightingRequest::FromConfig(_config, saveFlash);
    {
        std::lock_guard<std::mutex> lk(_mbQMutex);
        _coalescedLightReq = req;
        _coalescedLightLabel = okLabel;
        _hasCoalescedLight = true;
    }
    SetEvent(_mbQSignal.Get());
}

void D2dPanelApp::DispatchFanProfile(const std::string& profId, const std::string& label) {
    const std::string prevProf = _config.fanProfile;
    _config.fanProfile = profId; // instant optimistic pill glide!
    const uint64_t gen = ++_mbWriteGen;
    SetStatus("切换风扇档位···", 0);
    AppConfig cfgCopy = _config;
    {
        std::lock_guard<std::mutex> lk(_mbQMutex);
        _mbQ.push([this, profId, prevProf, label, cfgCopy, gen]() {
            std::string err;
            bool ok = _hub.ApplyFanProfile(profId, cfgCopy.customChannels, err);
            SystemSnapshot mb = _hub.ReadMotherboardSnapshot(false);
            _shm.WriteMotherboard(mb, false);
            PostUi([this, ok, err, profId, prevProf, label, mb, gen]() {
                if (_mbWriteGen.load() != gen) return;
                _snap.fans = mb.fans;
                SyncLiveSlidersFromState();
                if (ok) {
                    _config.fanProfile = profId;
                    QueueConfigSave();
                    _footerStatus = Utf8ToWide("风扇: " + label + " ✓");
                    _footerTone = 1;
                } else {
                    _config.fanProfile = prevProf;
                    _footerStatus = Utf8ToWide(err.empty() ? "切换档位失败" : err);
                    _footerTone = 3;
                }
                PaintBand(1);
                PaintBand(4);
            });
        });
    }
    SetEvent(_mbQSignal.Get());
}

void D2dPanelApp::SetSelectedFanMode(bool manual) {
    if (manual && SuperIoFanController::IsCriticalAutonomousOnlyChannel(_selectedFanIndex)) return;
    auto& ch = _config.customChannels[_selectedFanIndex];
    ch.overrideEnabled = true;
    ch.customManual = manual;
    _config.fanProfile = "Custom";
    // Optimistically reflect mode in snapshot so drawer resizes & glides on frame 0!
    if (_selectedFanIndex >= 0 && _selectedFanIndex < (int)_snap.fans.channels.size()) {
        _snap.fans.channels[_selectedFanIndex].isAuto = !manual;
    }
    if (manual) {
        _liveFanManual = ch.manualPercent;
        CommitSingleFanManual();
    } else {
        _liveCurveStartPct = ch.startPercent;
        _liveCurveStartTemp = ch.startTempC;
        _liveCurveFullTemp = ch.fullTempC;
        CommitSingleFanCurve();
    }
}

void D2dPanelApp::CommitSingleFanManual() {
    int idx = _selectedFanIndex;
    if (SuperIoFanController::IsCriticalAutonomousOnlyChannel(idx)) return;
    int pct = std::max(25, std::min(100, _liveFanManual));
    _config.fanProfile = "Custom";
    _config.customChannels[idx].overrideEnabled = true;
    _config.customChannels[idx].customManual = true;
    _config.customChannels[idx].manualPercent = pct;
    const uint64_t gen = ++_mbWriteGen;
    QueueConfigSave();
    std::string chName = _config.customChannels[idx].name;
    SetStatus("调速中···", 0);

    {
        std::lock_guard<std::mutex> lk(_mbQMutex);
        _mbQ.push([this, idx, pct, chName, gen]() {
            std::string err;
            bool ok = _hub.SetSingleFanManual(idx, pct, err);
            SystemSnapshot mb = _hub.ReadMotherboardSnapshot(false);
            _shm.WriteMotherboard(mb, ok);
            PostUi([this, ok, err, pct, chName, mb, gen]() {
                if (_mbWriteGen.load() != gen) return;
                _snap.fans = mb.fans;
                SyncLiveSlidersFromState();
                _footerStatus = Utf8ToWide(ok ? (chName + " 定速 " + std::to_string(pct) + "% ✓") : err);
                _footerTone = ok ? 1 : 3;
                RequestPaint();
            });
        });
    }
    SetEvent(_mbQSignal.Get());
}

void D2dPanelApp::CommitSingleFanCurve() {
    int idx = _selectedFanIndex;
    bool crit = SuperIoFanController::IsCriticalAutonomousOnlyChannel(idx);
    int sPct = std::max(25, std::min(90, _liveCurveStartPct));
    int sTmp = std::max(20, std::min(60, _liveCurveStartTemp));
    int fTmp = std::max(sTmp + 10, std::min(crit ? 80 : 85, _liveCurveFullTemp));
    _liveCurveFullTemp = fTmp;

    _config.fanProfile = "Custom";
    auto& ch = _config.customChannels[idx];
    ch.overrideEnabled = true;
    ch.customManual = false;
    ch.startPercent = sPct;
    ch.startTempC = sTmp;
    ch.fullTempC = fTmp;
    const uint64_t gen = ++_mbWriteGen;
    QueueConfigSave();
    std::string chName = ch.name;
    SetStatus("写入曲线···", 0);

    {
        std::lock_guard<std::mutex> lk(_mbQMutex);
        _mbQ.push([this, idx, sTmp, fTmp, sPct, chName, gen]() {
            std::string err;
            bool ok = _hub.SetSingleFanCurve(idx, sTmp, fTmp, sPct, err);
            SystemSnapshot mb = _hub.ReadMotherboardSnapshot(false);
            _shm.WriteMotherboard(mb, false);
            PostUi([this, ok, err, chName, mb, gen]() {
                if (_mbWriteGen.load() != gen) return;
                _snap.fans = mb.fans;
                SyncLiveSlidersFromState();
                _footerStatus = Utf8ToWide(ok ? (chName + " 硬件曲线 ✓") : err);
                _footerTone = ok ? 1 : 3;
                RequestPaint();
            });
        });
    }
    SetEvent(_mbQSignal.Get());
}

void D2dPanelApp::ApplyTypedHex() {
    std::string norm = AppConfig::NormalizeHex(_hexEditText, "");
    if (norm.empty()) {
        _footerStatus = L"请输入如 #DCEEFF";
        _footerTone = 3;
        RequestPaint();
        return;
    }
    _focusedInput = CID_NONE;
    _config.lightsEnabled = true;
    _config.mbColorHex = norm;
    _hexEditText = norm;
    if (_config.mbMode == "Off") _config.mbMode = "Static";
    QueueConfigSave();
    RequestPaint();
    DispatchLighting(false, norm + " ✓");
}

int D2dPanelApp::FindDpiPresetSlot(int dpi) const {
    if (_config.dpiPresets[_selectedPresetSlot] == dpi) return _selectedPresetSlot;
    for (int slot = static_cast<int>(std::size(_config.dpiPresets)) - 1; slot >= 0; --slot) {
        if (_config.dpiPresets[slot] == dpi) return slot;
    }
    return -1;
}

void D2dPanelApp::ApplyDpi(int dpi) {
    dpi = std::max(100, std::min(25600, ((dpi + 25) / 50) * 50));
    _pendingDpi = dpi;
    _dpiEditText = std::to_string(dpi);
    if (_snap.mouse.connected) {
        _snap.mouse.hasDpi = true;
        _snap.mouse.currentDpi = dpi;
    }
    const int slot = FindDpiPresetSlot(dpi);
    if (slot >= 0) _selectedPresetSlot = slot;
    ++_mouseWriteGen;
    SetStatus("应用 " + std::to_string(dpi) + " DPI···", 0);
    {
        std::lock_guard<std::mutex> lk(_mouseQMutex);
        _coalescedDpiVal = dpi;
        _hasCoalescedDpi = true;
    }
    SetEvent(_mouseQSignal.Get());
}

void D2dPanelApp::ApplyTypedDpi() {
    int v = std::atoi(_dpiEditText.c_str());
    if (v < 100 || v > 25600) {
        _footerStatus = L"DPI 范围 100–25600";
        _footerTone = 3;
        PaintBand(4);
        return;
    }
    _focusedInput = CID_NONE;
    v = ((v + 25) / 50) * 50;
    ApplyDpi(v);
    PaintBand(3);
}

void D2dPanelApp::ApplyReportRate(int hz) {
    const int prevHz = _snap.mouse.currentReportRateHz;
    _config.preferredReportRateHz = hz;
    if (_snap.mouse.connected) {
        _snap.mouse.hasReportRate = true;
        _snap.mouse.currentReportRateHz = hz; // instant optimistic pill glide!
    }
    const uint64_t gen = ++_mouseWriteGen;
    QueueConfigSave();
    SetStatus("切换 " + std::to_string(hz) + " Hz···", 0);
    {
        std::lock_guard<std::mutex> lk(_mouseQMutex);
        _mouseQ.push([this, hz, prevHz, gen]() {
            std::string err;
            bool ok = _hub.SetMouseReportRateHz(hz, err);
            if (ok) {
                if (auto* raw = _shm.Raw()) {
                    InterlockedIncrement(&raw->seq);
                    raw->mouseHasReportRate = 1;
                    raw->mouseReportRateHz = hz;
                    InterlockedIncrement(&raw->seq);
                }
                NotifyDaemonSync();
                SetStatus(std::to_string(hz) + " Hz ✓", 1);
            } else {
                MouseSnapshot ms = _hub.ReadMouseSnapshot(false);
                _shm.WriteMouse(ms);
                NotifyDaemonSync();
                PostUi([this, err, prevHz, ms, gen]() {
                    if (_mouseWriteGen.load() != gen) return;
                    _snap.mouse = ms;
                    if (!ms.hasReportRate) _snap.mouse.currentReportRateHz = prevHz;
                    _footerStatus = Utf8ToWide(err.empty() ? "切换回报率失败" : err);
                    _footerTone = 3;
                    PaintBand(2);
                    PaintBand(4);
                });
            }
        });
    }
    SetEvent(_mouseQSignal.Get());
}

void D2dPanelApp::ApplyOnboardMode(bool onboard) {
    const bool prevMode = _snap.mouse.isOnboardMode;
    if (_snap.mouse.connected) _snap.mouse.isOnboardMode = onboard; // instant optimistic pill glide!
    const uint64_t gen = ++_mouseWriteGen;
    SetStatus(onboard ? "切换板载模式···" : "切换主机模式···", 0);
    {
        std::lock_guard<std::mutex> lk(_mouseQMutex);
        _mouseQ.push([this, onboard, prevMode, gen]() {
            std::string err;
            bool ok = _hub.SetMouseOnboardMode(onboard, err);
            MouseSnapshot ms = _hub.ReadMouseSnapshot(false);
            _shm.WriteMouse(ms);
            NotifyDaemonSync();
            PostUi([this, ok, err, onboard, prevMode, ms, gen]() {
                if (_mouseWriteGen.load() != gen) return;
                _snap.mouse = ms;
                if (!ok) _snap.mouse.isOnboardMode = prevMode;
                SyncLiveSlidersFromState();
                _footerStatus = Utf8ToWide(ok ? (onboard ? "板载模式 ✓" : "主机模式 ✓") : err);
                _footerTone = ok ? 1 : 3;
                PaintBand(2);
                PaintBand(3);
                PaintBand(4);
            });
        });
    }
    SetEvent(_mouseQSignal.Get());
}

void D2dPanelApp::ExecuteFlashSlot1() {
    int hz = _snap.mouse.hasReportRate ? _snap.mouse.currentReportRateHz : _config.preferredReportRateHz;
    int defIdx = std::max(0, std::min(4, _selectedPresetSlot));
    int presets[5];
    for (int i = 0; i < 5; i++) presets[i] = _config.dpiPresets[i];
    const uint64_t gen = ++_mouseWriteGen;
    SetStatus("正在写入板载 S1···", 0);

    {
        std::lock_guard<std::mutex> lk(_mouseQMutex);
        _mouseQ.push([this, presets, defIdx, hz, gen]() {
            std::string err;
            bool ok = _hub.WriteMouseOnboardSlot1(presets, defIdx, hz, err);
            MouseSnapshot ms = _hub.ReadMouseSnapshot(false);
            _shm.WriteMouse(ms);
            NotifyDaemonSync();
            PostUi([this, ok, err, ms, gen]() {
                if (_mouseWriteGen.load() != gen) return;
                _snap.mouse = ms;
                SyncLiveSlidersFromState();
                _footerStatus = Utf8ToWide(ok ? "板载 S1 写入校验通过 ✓" : err);
                _footerTone = ok ? 1 : 3;
                RequestPaint();
            });
        });
    }
    SetEvent(_mouseQSignal.Get());
}

void D2dPanelApp::UpdateSliderFromMouse(float dipX, bool commit) {
    float usable = std::max(10.0f, _dragTrackW - 2.0f * kSliderInset);
    float ratio = ClampF((dipX - (_dragTrackX + kSliderInset)) / usable, 0.0f, 1.0f);
    bool changed = false;
    bool pairedTempChanged = false;
    auto update = [&](int& value, int next) {
        if (value != next) { changed = true; value = next; }
    };

    if (_draggingSlider == CID_LIGHT_BRI_SLIDER) {
        update(_liveBri, ((int)std::lround(ratio * 100.0f / 5.0f)) * 5);
        if (commit) {
            _config.mbBrightness = _liveBri;
            _config.lightsEnabled = _liveBri > 0;
            QueueConfigSave();
            DispatchLighting(false, "亮度 " + std::to_string(_liveBri) + "% ✓");
        }
    } else if (_draggingSlider == CID_LIGHT_SPD_SLIDER) {
        update(_liveSpd, 1 + (int)std::lround(ratio * 5.0f));
        if (commit) {
            _config.mbSpeed = _liveSpd;
            QueueConfigSave();
            DispatchLighting(false, "速度 L" + std::to_string(_liveSpd) + " ✓");
        }
    } else if (_draggingSlider == CID_DPI_SLIDER) {
        int raw = 400 + (int)std::lround(ratio * 6000.0f);
        update(_pendingDpi, ((raw + 25) / 50) * 50);
        if (changed) _dpiEditText = std::to_string(_pendingDpi);
        if (commit) ApplyDpi(_pendingDpi);
    } else if (_draggingSlider == CID_FAN_MANUAL_SLIDER) {
        update(_liveFanManual, 25 + ((int)std::lround(ratio * 75.0f / 5.0f)) * 5);
        if (commit) CommitSingleFanManual();
    } else if (_draggingSlider == CID_FAN_CURVE_START_PCT) {
        update(_liveCurveStartPct, 25 + ((int)std::lround(ratio * 65.0f / 5.0f)) * 5);
        if (commit) CommitSingleFanCurve();
    } else if (_draggingSlider == CID_FAN_CURVE_START_TEMP) {
        int maxFull = SuperIoFanController::IsCriticalAutonomousOnlyChannel(_selectedFanIndex) ? 80 : 85;
        int nextStart = 20 + (int)std::lround(ratio * 40.0f);
        update(_liveCurveStartTemp, nextStart);
        if (_liveCurveFullTemp < _liveCurveStartTemp + 10) {
            _liveCurveFullTemp = std::min(maxFull, _liveCurveStartTemp + 10);
            _liveCurveStartTemp = std::min(_liveCurveStartTemp, _liveCurveFullTemp - 10);
            pairedTempChanged = true;
        }
        if (commit) CommitSingleFanCurve();
    } else if (_draggingSlider == CID_FAN_CURVE_FULL_TEMP) {
        int maxFull = SuperIoFanController::IsCriticalAutonomousOnlyChannel(_selectedFanIndex) ? 80 : 85;
        int nextFull = 45 + (int)std::lround(ratio * (float)(maxFull - 45));
        update(_liveCurveFullTemp, nextFull);
        if (_liveCurveStartTemp > _liveCurveFullTemp - 10) {
            _liveCurveStartTemp = std::max(20, _liveCurveFullTemp - 10);
            pairedTempChanged = true;
        }
        if (commit) CommitSingleFanCurve();
    }
    if (changed && !commit) {
        if (pairedTempChanged) PaintBand(1);
        else PaintControlRow(_draggingSlider, _draggingSlider == CID_DPI_SLIDER ? 36.0f : 6.0f, 6.0f);
    }
}

void D2dPanelApp::HandleClick(ControlId id) {
    const auto oldHeights = ComputeUpperSectionHeights();
    const bool oldDark = _isDark;
    const ControlId oldFocused = _focusedInput;
    if (id != CID_LIGHT_HEX_INPUT && id != CID_DPI_CUSTOM_INPUT)
        _focusedInput = CID_NONE;

    if (id == CID_LIGHT_MASTER_TOGGLE) {
        _config.lightsEnabled = !_config.lightsEnabled;
        QueueConfigSave();
        DispatchLighting(false, _config.lightsEnabled ? "灯光已开启 ✓" : "已一键关灯 ✓");
    } else if (id == CID_LIGHT_SAVE_FLASH) {
        DispatchLighting(true, "已写入主板闪存 ✓");
    } else if (id >= CID_LIGHT_MODE_0 && id <= CID_LIGHT_MODE_4) {
        int idx = id - CID_LIGHT_MODE_0;
        _config.lightsEnabled = true;
        _config.mbMode = kMbModeIds[idx];
        QueueConfigSave();
        DispatchLighting(false, std::string(kMbModeLabelsU8[idx]) + " ✓");
    } else if (id >= CID_LIGHT_SWATCH_0 && id <= CID_LIGHT_SWATCH_7) {
        int idx = id - CID_LIGHT_SWATCH_0;
        _config.lightsEnabled = true;
        _config.mbColorHex = kSwatchHexes[idx];
        _hexEditText = _config.mbColorHex;
        if (_config.mbMode == "Off") _config.mbMode = "Static";
        QueueConfigSave();
        DispatchLighting(false, std::string(kSwatchNamesU8[idx]) + " ✓");
    } else if (id == CID_LIGHT_HEX_INPUT) {
        _focusedInput = CID_LIGHT_HEX_INPUT;
        _hexEditText = _config.mbColorHex;
        _caretVisible = true;
        SetTimer(_hwnd, kTimerCaret, 530, nullptr);
    } else if (id == CID_LIGHT_HEX_APPLY) {
        ApplyTypedHex();
        return;
    } else if (id == CID_RAM_SYNC_BTN) {
        _config.syncRamWithMotherboard = !_config.syncRamWithMotherboard;
        QueueConfigSave();
        DispatchLighting(false, _config.syncRamWithMotherboard ? "内存已同步主板 ✓" : "内存独立调色");
    } else if (id == CID_RAM_ENABLE_TOGGLE) {
        _config.ramEnabled = !_config.ramEnabled;
        QueueConfigSave();
        DispatchLighting(false, _config.ramEnabled ? "内存灯已开 ✓" : "内存灯已关 ✓");
    } else if (id >= CID_RAM_SWATCH_0 && id <= CID_RAM_SWATCH_7) {
        int idx = id - CID_RAM_SWATCH_0;
        _config.ramEnabled = true;
        _config.ramColorHex = kSwatchHexes[idx];
        _config.ramMode = "Static";
        QueueConfigSave();
        DispatchLighting(false, "内存: " + std::string(kSwatchNamesU8[idx]) + " ✓");
    } else if (id == CID_ADMIN_ELEVATE) {
        _closeRequestedByElevate = true;
        ClosePanel();
    } else if (id == CID_FAN_ALL_TOGGLE) {
        _showAllFans = !_showAllFans;
    } else if (id >= CID_FAN_PROFILE_0 && id <= CID_FAN_PROFILE_4) {
        int idx = id - CID_FAN_PROFILE_0;
        DispatchFanProfile(kFanProfIds[idx], kFanProfLabelsU8[idx]);
    } else if (id >= CID_FAN_TILE_0 && id <= CID_FAN_TILE_5) {
        int idx = id - CID_FAN_TILE_0;
        if (_fanDrawerOpen && _selectedFanIndex == idx) _fanDrawerOpen = false;
        else {
            _selectedFanIndex = idx;
            _fanDrawerOpen = true;
            const auto& ch = _config.customChannels[idx];
            const FanChannelSnapshot* live = idx < (int)_snap.fans.channels.size() ? &_snap.fans.channels[idx] : nullptr;
            _liveFanManual = live ? std::max(25, live->effectivePercent) : ch.manualPercent;
            _liveCurveStartPct = live ? std::max(25, std::min(90, live->startPercent)) : ch.startPercent;
            _liveCurveStartTemp = live ? std::max(20, std::min(60, live->startTempC)) : ch.startTempC;
            int maxF = SuperIoFanController::IsCriticalAutonomousOnlyChannel(idx) ? 80 : 85;
            _liveCurveFullTemp = live ? std::max(45, std::min(maxF, live->fullTempC)) : std::min(maxF, ch.fullTempC);
        }
    } else if (id == CID_FAN_DRAWER_CLOSE) {
        _fanDrawerOpen = false;
    } else if (id == CID_FAN_DRAWER_AUTO) {
        SetSelectedFanMode(false);
    } else if (id == CID_FAN_DRAWER_MANUAL) {
        SetSelectedFanMode(true);
    } else if (id >= CID_RATE_0 && id <= CID_RATE_3) {
        ApplyReportRate(kRateVals[id - CID_RATE_0]);
    } else if (id == CID_ONBOARD_MODE) {
        ApplyOnboardMode(true);
    } else if (id == CID_HOST_MODE) {
        ApplyOnboardMode(false);
    } else if (id == CID_FLASH_SLOT1) {
        _confirmFlashVisible = !_confirmFlashVisible;
    } else if (id == CID_CONFIRM_NO) {
        _confirmFlashVisible = false;
    } else if (id == CID_CONFIRM_YES) {
        _confirmFlashVisible = false;
        ExecuteFlashSlot1();
    } else if (id == CID_DPI_FINETUNE_TOGGLE) {
        _dpiFineTuneOpen = !_dpiFineTuneOpen;
    } else if (id >= CID_DPI_PRESET_0 && id <= CID_DPI_PRESET_4) {
        int slot = id - CID_DPI_PRESET_0;
        _selectedPresetSlot = slot;
        _config.defaultDpiIndex = slot;
        QueueConfigSave();
        ApplyDpi(_config.dpiPresets[slot]);
    } else if (id == CID_DPI_CUSTOM_INPUT) {
        _focusedInput = CID_DPI_CUSTOM_INPUT;
        _dpiEditText = std::to_string(_pendingDpi);
        _caretVisible = true;
        SetTimer(_hwnd, kTimerCaret, 530, nullptr);
    } else if (id == CID_DPI_CUSTOM_APPLY) {
        ApplyTypedDpi();
        return;
    } else if (id == CID_DPI_CUSTOM_SAVE) {
        int v = std::atoi(_dpiEditText.c_str());
        if (v < 100 || v > 25600) {
            _footerStatus = L"DPI 范围 100–25600";
            _footerTone = 3;
            PaintBand(4);
            return;
        } else {
            v = ((v + 25) / 50) * 50;
            _config.dpiPresets[_selectedPresetSlot] = v;
            QueueConfigSave();
            ApplyDpi(v);
            SetStatus("档位 #" + std::to_string(_selectedPresetSlot + 1) + " → " + std::to_string(v) + " DPI", 1);
            PaintBand(3);
            return;
        }
    } else if (id == CID_AUTOSTART_TOGGLE) {
        if (!_autoStartBusy) {
            bool target = !_autoStartChecked;
            _autoStartBusy = true;
            _autoStartChecked = target;
            _footerStatus = target ? L"正在配置受保护自启···" : L"正在移除自启任务···";
            _footerTone = 0;
            {
                std::lock_guard<std::mutex> lk(_mbQMutex);
                _mbQ.push([this, target]() {
                    std::string err;
                    bool ok = SetAutoStart(target, err);
                    if (ok) {
                        if (auto* raw = _shm.Raw()) raw->autoStartState = target ? 2 : 1;
                    }
                    PostUi([this, ok, target, err]() {
                        _autoStartBusy = false;
                        if (ok) {
                            _footerStatus = target ? L"已开启开机自启 ✓" : L"已关闭开机自启";
                            _footerTone = 1;
                        } else {
                            _autoStartChecked = !target;
                            _footerStatus = Utf8ToWide(err.empty() ? "需管理员权限" : err);
                            _footerTone = 3;
                        }
                        PaintBand(4);
                    });
                });
            }
            SetEvent(_mbQSignal.Get());
        }
    } else if (id == CID_REFRESH_BTN) {
        _footerStatus = L"正在重探硬件···";
        _footerTone = 0;
        _mbForceRescan = true;
        _mbRefreshPending = true;
        SetEvent(_mbQSignal.Get());
        _mouseForceRescan = true;
        _mouseRefreshPending = true;
        SetEvent(_mouseQSignal.Get());
    } else if (id == CID_THEME_BTN) {
        _isDark = !_isDark;
        _config.theme = _isDark ? "dark" : "light";
        QueueConfigSave();
        if (_useDwmAcrylic) ApplyDwmBackdrop();
    } else if (id == CID_EXIT_BTN) {
        _closeRequestedByExit = true;
        ClosePanel();
        return;
    }

    if (oldDark != _isDark || oldHeights != ComputeUpperSectionHeights() || oldFocused != _focusedInput) {
        RequestPaint();
    } else if (id >= CID_LIGHT_SWATCH_0 && id <= CID_LIGHT_SWATCH_7) {
        PaintBand(0);
    } else if (id >= CID_LIGHT_MODE_0 && id <= CID_LIGHT_MODE_4) {
        PaintBand(0);
    } else if (id == CID_LIGHT_MASTER_TOGGLE || id == CID_LIGHT_SAVE_FLASH || id == CID_LIGHT_HEX_APPLY ||
               id == CID_RAM_ENABLE_TOGGLE || (id >= CID_RAM_SWATCH_0 && id <= CID_RAM_SWATCH_7)) {
        PaintBand(0);
    } else if (id >= CID_FAN_PROFILE_0 && id <= CID_FAN_PROFILE_4) {
        PaintBand(1);
    } else if ((id >= CID_RATE_0 && id <= CID_RATE_3) || id == CID_ONBOARD_MODE || id == CID_HOST_MODE) {
        PaintBand(2);
    } else if (id >= CID_DPI_PRESET_0 && id <= CID_DPI_PRESET_4) {
        PaintBand(3);
    } else if (id == CID_AUTOSTART_TOGGLE || id == CID_REFRESH_BTN) {
        PaintBand(4);
    } else {
        RequestPaint();
    }
}

void D2dPanelApp::HandleKeyDown(WPARAM vk) {
    if (vk == VK_ESCAPE) {
        if (_focusedInput != CID_NONE) { _focusedInput = CID_NONE; RequestPaint(); }
        else if (_confirmFlashVisible) { _confirmFlashVisible = false; RequestPaint(); }
        else if (_fanDrawerOpen) { _fanDrawerOpen = false; RequestPaint(); }
        else ClosePanel();
        return;
    }
    if (vk == VK_RETURN) {
        if (_focusedInput == CID_LIGHT_HEX_INPUT) ApplyTypedHex();
        else if (_focusedInput == CID_DPI_CUSTOM_INPUT) ApplyTypedDpi();
        return;
    }
    if (vk == VK_BACK) {
        if (_focusedInput == CID_LIGHT_HEX_INPUT && !_hexEditText.empty()) {
            _hexEditText.pop_back();
            _caretVisible = true;
            SetTimer(_hwnd, kTimerCaret, 530, nullptr);
            PaintControls(_focusedInput);
        } else if (_focusedInput == CID_DPI_CUSTOM_INPUT && !_dpiEditText.empty()) {
            _dpiEditText.pop_back();
            _caretVisible = true;
            SetTimer(_hwnd, kTimerCaret, 530, nullptr);
            PaintControls(_focusedInput);
        }
        return;
    }
    // Ctrl+V paste into focused input
    if (vk == 'V' && (GetKeyState(VK_CONTROL) & 0x8000) && _focusedInput != CID_NONE) {
        if (OpenClipboard(_hwnd)) {
            HANDLE h = GetClipboardData(CF_UNICODETEXT);
            if (h) {
                if (const wchar_t* ws = (const wchar_t*)GlobalLock(h)) {
                    std::string clip = TrimAscii(WideToUtf8(ws));
                    GlobalUnlock(h);
                    if (_focusedInput == CID_LIGHT_HEX_INPUT) {
                        _hexEditText = clip.substr(0, 7);
                    } else if (_focusedInput == CID_DPI_CUSTOM_INPUT) {
                        std::string digits;
                        for (char c : clip) if (c >= '0' && c <= '9' && digits.size() < 5) digits.push_back(c);
                        _dpiEditText = digits;
                    }
                    _caretVisible = true;
                    SetTimer(_hwnd, kTimerCaret, 530, nullptr);
                    PaintControls(_focusedInput);
                }
            }
            CloseClipboard();
        }
    }
}

void D2dPanelApp::HandleChar(wchar_t ch) {
    if (_focusedInput == CID_LIGHT_HEX_INPUT) {
        bool ok = (ch == L'#' && _hexEditText.empty()) ||
                  (ch >= L'0' && ch <= L'9') ||
                  (ch >= L'a' && ch <= L'f') ||
                  (ch >= L'A' && ch <= L'F');
        if (ok && _hexEditText.size() < 7) {
            if (ch >= L'a' && ch <= L'f') ch = (wchar_t)(ch - L'a' + L'A');
            _hexEditText.push_back((char)ch);
            _caretVisible = true;
            SetTimer(_hwnd, kTimerCaret, 530, nullptr);
            PaintControls(_focusedInput);
        }
    } else if (_focusedInput == CID_DPI_CUSTOM_INPUT) {
        if (ch >= L'0' && ch <= L'9' && _dpiEditText.size() < 5) {
            _dpiEditText.push_back((char)ch);
            _caretVisible = true;
            SetTimer(_hwnd, kTimerCaret, 530, nullptr);
            PaintControls(_focusedInput);
        }
    }
}

void D2dPanelApp::ClosePanel(bool lostFocus) {
    if (_closing || !_hwnd) return;
    _closing = true;
    if (auto* raw = _shm.Raw()) raw->lastPanelClosedTick = lostFocus ? GetTickCount64() : 0;
    DestroyWindow(_hwnd);
}

LRESULT CALLBACK D2dPanelApp::WndProcThunk(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    D2dPanelApp* self = reinterpret_cast<D2dPanelApp*>(GetWindowLongPtrW(hw, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<D2dPanelApp*>(cs->lpCreateParams);
        if (self) self->_hwnd = hw;
        SetWindowLongPtrW(hw, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (self) return self->HandleMessage(hw, msg, wp, lp);
    return DefWindowProcW(hw, msg, wp, lp);
}

LRESULT D2dPanelApp::HandleMessage(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps = {};
            HDC hdc = BeginPaint(hw, &ps);
            const RECT surface{ 0, 0, _surfPxW, _surfPxH };
            RECT paint{};
            if (_useDwmAcrylic && _frameValid && IntersectRect(&paint, &ps.rcPaint, &surface)) {
                BitBlt(hdc, paint.left, paint.top, paint.right - paint.left, paint.bottom - paint.top,
                       _dibDc, paint.left, paint.top, SRCCOPY);
                GdiFlush();
            }
            EndPaint(hw, &ps);
            return 0;
        }

        case WM_APP_UI_CALLBACK:
            DrainUiCallbacks();
            return 0;

        case WM_APP_PAINT_PANEL:
            if (_paintQueued) LayoutAndPaint(true);
            return 0;

        case WM_APP_CLOSE_PANEL:
            ClosePanel();
            return 0;

        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && !_closing && (GetTickCount64() - _openedTick) > 150) {
                ClosePanel(true);
            }
            return 0;

        case WM_MOUSEMOVE: {
            float dx = GET_X_LPARAM(lp) * 96.0f / _dpi;
            float dy = GET_Y_LPARAM(lp) * 96.0f / _dpi;
            if (_draggingSlider != CID_NONE) {
                UpdateSliderFromMouse(dx, false);
                return 0;
            }
            HitRect hr;
            ControlId nid = HitTest(dx, dy, &hr);
            if (nid != _hoverId) {
                const ControlId previousHover = _hoverId;
                const bool hadTooltip = _tooltipShown;
                _hoverId = nid;
                _tooltipShown = false;
                KillTimer(_hwnd, kTimerHoverTip);
                if (nid != CID_NONE && !hr.tooltip.empty()) SetTimer(_hwnd, kTimerHoverTip, 450, nullptr);
                if (hadTooltip) RequestPaint();
                else PaintControls(previousHover, nid);
            }
            if (!_trackingMouse) {
                TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, _hwnd, 0 };
                _trackingMouse = TrackMouseEvent(&tme) != FALSE;
            }
            return 0;
        }

        case WM_MOUSELEAVE:
            _trackingMouse = false;
            if (_hoverId != CID_NONE || _tooltipShown) {
                const ControlId previousHover = _hoverId;
                const bool hadTooltip = _tooltipShown;
                _hoverId = CID_NONE;
                _tooltipShown = false;
                KillTimer(_hwnd, kTimerHoverTip);
                if (hadTooltip) RequestPaint();
                else PaintControls(previousHover);
            }
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                if (_hoverId == CID_LIGHT_HEX_INPUT || _hoverId == CID_DPI_CUSTOM_INPUT)
                    SetCursor(_curIbeam ? _curIbeam : LoadCursorW(nullptr, IDC_IBEAM));
                else if (_hoverId != CID_NONE)
                    SetCursor(_curHand ? _curHand : LoadCursorW(nullptr, IDC_HAND));
                else
                    SetCursor(_curArrow ? _curArrow : LoadCursorW(nullptr, IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN: {
            float dx = GET_X_LPARAM(lp) * 96.0f / _dpi;
            float dy = GET_Y_LPARAM(lp) * 96.0f / _dpi;
            HitRect hr;
            ControlId id = HitTest(dx, dy, &hr);
            const bool hadTooltip = _tooltipShown;
            _tooltipShown = false;
            KillTimer(_hwnd, kTimerHoverTip);
            if (id != CID_NONE && hr.enabled) {
                _pressedId = id;
                _pressX = dx;
                _pressY = dy;
                _pressLight = { id, dx, dy, std::max(_pressLight.intensity, 0.35f), true };
                SetCapture(_hwnd);
                bool isSlider = (id == CID_LIGHT_BRI_SLIDER || id == CID_LIGHT_SPD_SLIDER ||
                                 id == CID_DPI_SLIDER || id == CID_FAN_MANUAL_SLIDER ||
                                 id == CID_FAN_CURVE_START_PCT || id == CID_FAN_CURVE_START_TEMP ||
                                 id == CID_FAN_CURVE_FULL_TEMP);
                if (isSlider) {
                    _draggingSlider = id;
                    _sliderAnimId = id;
                    _dragTrackX = hr.x;
                    _dragTrackW = hr.w;
                    if (id == CID_DPI_SLIDER) _dpiBeforeDrag = _pendingDpi;
                    UpdateSliderFromMouse(dx, false);
                    PaintControlRow(id, id == CID_DPI_SLIDER ? 36.0f : 6.0f, 6.0f);
                } else if (hadTooltip) {
                    RequestPaint();
                } else {
                    PaintControls(id);
                }
            } else if (_focusedInput != CID_NONE || hadTooltip) {
                _focusedInput = CID_NONE;
                RequestPaint();
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            float dx = GET_X_LPARAM(lp) * 96.0f / _dpi;
            float dy = GET_Y_LPARAM(lp) * 96.0f / _dpi;
            const ControlId wasPressed = _pressedId;
            _pressedId = CID_NONE;
            _pressLight.held = false;
            if (_draggingSlider != CID_NONE) {
                const ControlId wasSlider = _draggingSlider;
                const auto oldHeights = ComputeUpperSectionHeights();
                UpdateSliderFromMouse(dx, true);
                _draggingSlider = CID_NONE;
                if (GetCapture() == _hwnd) ReleaseCapture();
                if (oldHeights != ComputeUpperSectionHeights()) {
                    RequestPaint();
                } else if (wasSlider == CID_LIGHT_BRI_SLIDER || wasSlider == CID_LIGHT_SPD_SLIDER) {
                    PaintBand(0);
                } else if (wasSlider == CID_DPI_SLIDER) {
                    PaintBand(3);
                } else if (wasSlider == CID_FAN_MANUAL_SLIDER || wasSlider == CID_FAN_CURVE_START_PCT ||
                           wasSlider == CID_FAN_CURVE_START_TEMP || wasSlider == CID_FAN_CURVE_FULL_TEMP) {
                    PaintBand(1);
                } else {
                    PaintControlRow(wasSlider, 6.0f, 6.0f);
                }
                return 0;
            }
            if (GetCapture() == _hwnd) ReleaseCapture();
            HitRect hr;
            ControlId upId = HitTest(dx, dy, &hr);
            if (wasPressed != CID_NONE && upId == wasPressed && hr.enabled) {
                HandleClick(upId);
            } else {
                PaintControls(wasPressed);
            }
            return 0;
        }

        case WM_CAPTURECHANGED:
            if (_pressedId != CID_NONE || _draggingSlider != CID_NONE) {
                if (_draggingSlider == CID_DPI_SLIDER) {
                    _pendingDpi = _dpiBeforeDrag;
                    _dpiEditText = std::to_string(_pendingDpi);
                }
                _pressedId = CID_NONE;
                _pressLight.held = false;
                _draggingSlider = CID_NONE;
                if (!_closing) RequestPaint();
            }
            return 0;

        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            float maxScroll = std::max(0.0f, _contentUpperHeight - _viewportUpperHeight);
            const float scroll = ClampF(_scrollOffset - (delta / 120.0f) * 34.0f, 0.0f, maxScroll);
            if (scroll != _scrollOffset) {
                if (!TryFastScroll(_scrollOffset, scroll, true)) {
                    _scrollOffset = scroll;
                    RequestPaint();
                }
            }
            return 0;
        }

        case WM_KEYDOWN:
            HandleKeyDown(wp);
            return 0;

        case WM_CHAR:
            HandleChar((wchar_t)wp);
            return 0;

        case WM_TIMER: {
            if (wp == kTimerAnim) {
                if (_selectionAnimating && !_paintQueued) {
                    const RECT area = _selectionArea;
                    if (!LayoutAndPaint(true, &area, true)) RequestPaint();
                }
                return 0;
            }
            if (wp == kTimerMbPoll) {
                _mbRefreshPending = true;
                SetEvent(_mbQSignal.Get());
                return 0;
            }
            if (wp == kTimerMousePoll) {
                _mouseRefreshPending = true;
                SetEvent(_mouseQSignal.Get());
                return 0;
            }
            if (wp == kTimerCaret) {
                if (_focusedInput != CID_NONE) {
                    _caretVisible = !_caretVisible;
                    if (!ToggleCaretDirectPixels(true)) PaintControls(_focusedInput);
                } else {
                    KillTimer(_hwnd, kTimerCaret);
                }
                return 0;
            }
            if (wp == kTimerHoverTip) {
                KillTimer(_hwnd, kTimerHoverTip);
                if (_hoverId != CID_NONE) {
                    _tooltipShown = true;
                    RequestPaint();
                }
                return 0;
            }
            if (wp == kTimerIdleTrim) {
                KillTimer(_hwnd, kTimerIdleTrim);
                if (!_selectionAnimating && _draggingSlider == CID_NONE && !_closing) {
                    ReleaseRenderTargetOnly();
                    TrimProcessMemory();
                }
                return 0;
            }
            if (wp == kTimerDeepHibernate) {
                KillTimer(_hwnd, kTimerDeepHibernate);
                if (!_selectionAnimating && _draggingSlider == CID_NONE && !_closing) {
                    HibernateGraphics();
                }
                return 0;
            }
            break;
        }

        case WM_DESTROY: {
            KillTimer(hw, kTimerAnim);
            KillTimer(hw, kTimerMbPoll);
            KillTimer(hw, kTimerMousePoll);
            KillTimer(hw, kTimerCaret);
            KillTimer(hw, kTimerHoverTip);
            KillTimer(hw, kTimerIdleTrim);
            KillTimer(hw, kTimerDeepHibernate);
            {
                std::lock_guard<std::mutex> lk(_uiSyncLock);
                _hwnd = nullptr;
            }
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

int D2dPanelApp::RunInteractive() {
    UniqueHandle panelMtx(CreateMutexW(nullptr, TRUE, L"Local\\CheCore_Panel_Mutex"));
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    _offscreenMode = false;
    BOOL animateSelection = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animateSelection, 0)) {
        _animateSelection = animateSelection != FALSE;
    }
    _shm.OpenOrCreate(false);
    _shm.ReadIntoSnapshot(_snap);
    bool autoStartCached = false;
    {
        SharedSnapshotShm cur = {};
        if (_shm.ReadCopy(cur) && cur.autoStartState != 0) {
            _autoStartChecked = (cur.autoStartState == 2);
            autoStartCached = true;
        }
    }
    SyncLiveSlidersFromState();

    // Resolve monitor working area & native DPI at anchor point
    POINT anchor = { _anchorX, _anchorY };
    if (anchor.x == 0 && anchor.y == 0) GetCursorPos(&anchor);
    HMONITOR hMon = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(hMon, &mi)) _workAreaPx = mi.rcWork;
    else SystemParametersInfoW(SPI_GETWORKAREA, 0, &_workAreaPx, 0);

    HDC sc = GetDC(nullptr);
    _dpi = (float)GetDeviceCaps(sc, LOGPIXELSX);
    ReleaseDC(nullptr, sc);
    if (_dpi < 96.0f) _dpi = 96.0f;

    if (!InitGraphics()) return 1;

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProcThunk;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"CheCore_D2D_Panel";
    RegisterClassExW(&wc);

    // Try native Windows 11 DWM Acrylic (DWMSBT_TRANSIENTWINDOW) first for real-time frosted desktop blur;
    // gracefully fall back to WS_EX_LAYERED on legacy OS builds.
    _hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        wc.lpszClassName, L"CheCore", WS_POPUP,
        _workAreaPx.right - 100, _workAreaPx.bottom - 100, 100, 100, nullptr, nullptr, wc.hInstance, this);
    if (!_hwnd) return 1;

    _useDwmAcrylic = ApplyDwmBackdrop();
    if (!_useDwmAcrylic) {
        SetWindowLongPtrW(_hwnd, GWL_EXSTYLE, WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW);
    }

    // Query exact per-monitor DPI via GetDpiForWindow if available on Win10/11
    if (HMODULE u32 = GetModuleHandleW(L"user32.dll")) {
        auto pGetDpi = reinterpret_cast<UINT(WINAPI*)(HWND)>(reinterpret_cast<void*>(GetProcAddress(u32, "GetDpiForWindow")));
        if (pGetDpi) {
            UINT d = pGetDpi(_hwnd);
            if (d >= 96) _dpi = (float)d;
        }
    }

    // Present a readable frame from the shared snapshot before starting hardware reads.
    if (!LayoutAndPaint(true)) {
        ClosePanel();
        return 1;
    }
    if (auto* raw = _shm.Raw()) raw->panelHwnd = (uint64_t)(uintptr_t)_hwnd;
    _openedTick = GetTickCount64();
    ShowWindow(_hwnd, SW_SHOW);
    UpdateWindow(_hwnd);
    SetForegroundWindow(_hwnd);

    // Start isolated Mouse + Motherboard workers for live refresh (only query schtasks if daemon hasn't cached it!)
    StartWorkers();
    _mbRefreshPending = true;
    SetEvent(_mbQSignal.Get());
    _mouseRefreshPending = true;
    SetEvent(_mouseQSignal.Get());

    if (!autoStartCached) {
        std::lock_guard<std::mutex> lk(_mbQMutex);
        _mbQ.push([this]() {
            bool en = IsAutoStartEnabled();
            if (auto* raw = _shm.Raw()) raw->autoStartState = en ? 2 : 1;
            PostUi([this, en]() {
                if (_autoStartChecked != en) {
                    _autoStartChecked = en;
                    PaintBand(4);
                }
            });
        });
        SetEvent(_mbQSignal.Get());
    }

    SetTimer(_hwnd, kTimerMbPoll, (UINT)(std::max(2, std::min(5, _config.pollIntervalSeconds)) * 1000), nullptr);
    SetTimer(_hwnd, kTimerMousePoll, 15000, nullptr);
    SetTimer(_hwnd, kTimerIdleTrim, 1500, nullptr);
    SetTimer(_hwnd, kTimerDeepHibernate, 30000, nullptr);

    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (auto* raw = _shm.Raw()) {
        raw->panelHwnd = 0;
    }

    // Free the renderer at dismissal and let queued hardware writes and saves finish.
    ShutdownGraphics();
    StopAndDrainWorkers();
    DrainUiCallbacks();
    if (_pendingConfig) {
        std::string error;
        if (!_pendingConfig->Save(error)) OutputDebugStringA(error.c_str());
        _pendingConfig.reset();
    }
    NotifyDaemonSync();

    // Forward Quit / Elevate requests cleanly to resident daemon
    SharedSnapshotShm cur = {};
    if (_shm.ReadCopy(cur)) {
        HWND dh = reinterpret_cast<HWND>((uintptr_t)cur.daemonHwnd);
        if (dh && IsWindow(dh)) {
            if (_closeRequestedByExit) PostMessageW(dh, WM_APP_EXIT_DAEMON, 0, 0);
            else if (_closeRequestedByElevate) PostMessageW(dh, WM_APP_RESTART_ELEVATED, 0, 0);
        }
    }
    return 0;
}

// =============================================================================
// Offscreen HiDPI PNG Export (for Pixel-Exact Visual Audit)
// =============================================================================

bool D2dPanelApp::RenderPreviewToPng(const std::wstring& pngPath, const std::string& forceTheme,
                                     bool expandedDrawers, double dpi) {
    D2dPanelApp app(0, 0, 0);
    app._offscreenMode = true;
    app._dpi = (float)dpi;
    if (forceTheme == "dark") app._isDark = true;
    else if (forceTheme == "light") app._isDark = false;

    // Populate live or realistic sample snapshot
    app._snap = app._hub.ReadFullSnapshot(false);
    if (!app._snap.mouse.connected) {
        app._snap.mouse.connected = true;
        app._snap.mouse.deviceName = "PRO X Wireless";
        app._snap.mouse.isWired = false;
        app._snap.mouse.protocolVersion = "4.5";
        app._snap.mouse.hasBattery = true;
        app._snap.mouse.batteryPercent = 84;
        app._snap.mouse.chargingState = ChargingState::Discharging;
        app._snap.mouse.hasDpi = true;
        app._snap.mouse.currentDpi = 4800;
        app._snap.mouse.hasReportRate = true;
        app._snap.mouse.currentReportRateHz = 1000;
        app._snap.mouse.supportedReportRatesHz = { 125, 250, 500, 1000 };
        app._snap.mouse.hasOnboardProfiles = true;
        app._snap.mouse.isOnboardMode = true;
        app._snap.mouse.onboardProfileFormat = 0x04;
        app._snap.mouse.hasSlot1Data = true;
        int d[5] = { 1200, 1800, 3000, 4000, 4800 };
        for (int i = 0; i < 5; i++) app._snap.mouse.onboardSlot1Dpis[i] = d[i];
        app._snap.mouse.onboardSlot1DefaultIndex = 4;
        app._snap.mouse.onboardSlot1ReportRateHz = 1000;
    }
    if (!app._snap.fans.connected) {
        app._snap.isAdmin = true;
        app._snap.fans.connected = true;
        app._snap.fans.hasTrustedBiosBaseline = true;
        app._snap.fans.chipName = "ITE IT8689E";
        app._snap.fans.cpuTempC = 52;
        app._snap.fans.systemTempC = 35;
        app._snap.fans.vrmTempC = 44;
        app._snap.fans.pchTempC = 40;
        const struct { int idx; const char* nm; int rpm; bool ev; bool man; int pct; bool pres; } rows[6] = {
            {0, "CPU", 1480, true, false, 50, true},
            {1, "System 1", 610, false, true, 36, true},
            {2, "System 2", 0, false, true, 25, false},
            {3, "System 3", 635, false, true, 37, true},
            {4, "CPU OPT", 1890, true, false, 54, true},
            {5, "Pump", 0, false, false, 30, false}
        };
        app._snap.fans.channels.clear();
        for (auto& r : rows) {
            FanChannelSnapshot c;
            c.index = r.idx; c.name = r.nm; c.rpm = r.rpm;
            c.isAuto = true; c.hasExtraVectors = r.ev; c.manualAllowed = r.man;
            c.effectivePercent = r.pct; c.startTempC = 25; c.fullTempC = 72; c.startPercent = 30;
            c.isPresent = r.pres;
            app._snap.fans.channels.push_back(c);
        }
    }
    if (!app._snap.ramRgb.available) {
        app._snap.ramRgb.available = true;
        app._snap.ramRgb.summary = "2×DDR5 · ENE";
        app._snap.ramRgb.dimms.resize(2);
    }

    app.SyncLiveSlidersFromState();

    if (expandedDrawers) {
        app._fanDrawerOpen = true;
        app._selectedFanIndex = 0;
        app._dpiFineTuneOpen = true;
    }

    if (!app.InitGraphics() || !app.LayoutAndPaint(false)) return false;
    if (!app._dibBits || !app.EnsureWicFactory()) return false;

    IWICBitmap* wicBmp = nullptr;
    const UINT stride = static_cast<UINT>(app._surfPxW) * 4;
    if (FAILED(app._wicFactory->CreateBitmapFromMemory(
            (UINT)app._surfPxW, (UINT)app._surfPxH, kWicFmt32bppPBGRA,
            stride, stride * (UINT)app._surfPxH, static_cast<BYTE*>(app._dibBits), &wicBmp)) || !wicBmp) {
        return false;
    }

    IWICStream* stream = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    bool ok = false;
    if (SUCCEEDED(app._wicFactory->CreateStream(&stream)) && stream &&
        SUCCEEDED(stream->InitializeFromFilename(pngPath.c_str(), GENERIC_WRITE)) &&
        SUCCEEDED(app._wicFactory->CreateEncoder(kWicContainerPng, nullptr, &enc)) && enc &&
        SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)) &&
        SUCCEEDED(enc->CreateNewFrame(&frame, nullptr)) && frame &&
        SUCCEEDED(frame->Initialize(nullptr)) &&
        SUCCEEDED(frame->SetSize((UINT)app._surfPxW, (UINT)app._surfPxH))) {
        WICPixelFormatGUID pf = kWicFmt32bppPBGRA;
        frame->SetPixelFormat(&pf);
        frame->SetResolution(dpi, dpi);
        if (SUCCEEDED(frame->WriteSource(wicBmp, nullptr)) &&
            SUCCEEDED(frame->Commit()) &&
            SUCCEEDED(enc->Commit())) {
            ok = true;
        }
    }
    if (frame) frame->Release();
    if (enc) enc->Release();
    if (stream) stream->Release();
    wicBmp->Release();
    return ok;
}

std::string D2dPanelApp::RunUiBenchmark(double dpi) {
    D2dPanelApp app(0, 0, 0);
    app._offscreenMode = true;
    app._dpi = (float)dpi;
    app._isDark = true;
    app._snap.isAdmin = true;
    app._snap.mouse.connected = true;
    app._snap.mouse.deviceName = "PRO X Wireless";
    app._snap.mouse.protocolVersion = "4.5";
    app._snap.mouse.hasBattery = true;
    app._snap.mouse.batteryPercent = 84;
    app._snap.mouse.hasDpi = true;
    app._snap.mouse.currentDpi = 4800;
    app._snap.mouse.hasReportRate = true;
    app._snap.mouse.currentReportRateHz = 1000;
    app._snap.mouse.hasOnboardProfiles = true;
    app._snap.mouse.isOnboardMode = true;
    app._snap.mouse.onboardProfileFormat = 0x04;
    app._snap.fans.connected = true;
    app._snap.fans.hasTrustedBiosBaseline = true;
    app._snap.fans.cpuTempC = 52;
    app._snap.fans.systemTempC = 35;
    app._snap.fans.vrmTempC = 44;
    app._snap.fans.pchTempC = 40;
    for (int i = 0; i < 4; i++) {
        FanChannelSnapshot c;
        c.index = i; c.name = (i == 0 ? "CPU" : (i == 1 ? "System 1" : (i == 2 ? "System 3" : "CPU OPT")));
        c.rpm = 1200 + i * 180; c.isAuto = true; c.effectivePercent = 40 + i * 5; c.isPresent = true;
        app._snap.fans.channels.push_back(c);
    }
    app._snap.ramRgb.available = true;
    app._snap.ramRgb.dimms.resize(2);
    app.SyncLiveSlidersFromState();

    LARGE_INTEGER freq = {};
    QueryPerformanceFrequency(&freq);
    auto nowUs = [&]() {
        LARGE_INTEGER t = {};
        QueryPerformanceCounter(&t);
        return (double)t.QuadPart * 1e6 / (double)freq.QuadPart;
    };

    auto getMemKb = [](double& ws, double& priv) {
        PROCESS_MEMORY_COUNTERS_EX pmc = {};
        pmc.cb = sizeof(pmc);
        GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc));
        ws = pmc.WorkingSetSize / 1024.0;
        priv = pmc.PrivateUsage / 1024.0;
    };

    double ws0, p0, ws1, p1, ws2, p2, ws3, p3, ws4, p4;
    getMemKb(ws0, p0);

    double t0 = nowUs();
    if (!app.InitGraphics()) return "BENCH_INIT_FAILED\r\n";
    double initGfxMs = (nowUs() - t0) / 1000.0;
    getMemKb(ws1, p1);

    double t1 = nowUs();
    if (!app.LayoutAndPaint(false)) return "BENCH_PAINT_FAILED\r\n";
    double firstPaintMs = (nowUs() - t1) / 1000.0;
    double coldMs = (nowUs() - t0) / 1000.0;
    getMemKb(ws2, p2);

    double wsA, pA, wsB, pB, wsC, pC, wsD, pD;
    getMemKb(wsA, pA); // right after FirstPaint

    // Verify permanently bound tile writes fresh pixels without any re-BindDC
    app._rt->BeginDraw();
    app._rt->SetTransform(D2D1::Matrix3x2F::Identity());
    app._rt->PushAxisAlignedClip(D2D1::RectF(0, 0, 16, 24), D2D1_ANTIALIAS_MODE_ALIASED);
    app._rt->Clear(D2D1::ColorF(1.0f, 0.0f, 0.0f, 1.0f));
    app._rt->PopAxisAlignedClip();
    app._rt->EndDraw();
    uint32_t pxA = static_cast<uint32_t*>(app._tileBits)[5 * app._tilePxW + 5];
    app._rt->BeginDraw();
    app._rt->SetTransform(D2D1::Matrix3x2F::Identity());
    app._rt->PushAxisAlignedClip(D2D1::RectF(0, 0, 16, 24), D2D1_ANTIALIAS_MODE_ALIASED);
    app._rt->Clear(D2D1::ColorF(0.0f, 1.0f, 0.0f, 1.0f));
    app._rt->PopAxisAlignedClip();
    app._rt->EndDraw();
    uint32_t pxB = static_cast<uint32_t*>(app._tileBits)[5 * app._tilePxW + 5];

    // 0. Measure bare zero-rebind tile floor (16x24 clip on permanently bound 224px tile)
    t0 = nowUs();
    for (int i = 0; i < 500; ++i) {
        app._rt->BeginDraw();
        app._rt->PushAxisAlignedClip(D2D1::RectF(0, 0, 16, 24), D2D1_ANTIALIAS_MODE_ALIASED);
        app._rt->Clear(D2D1::ColorF(0.04f, 0.04f, 0.05f, 1.0f));
        app._rt->PopAxisAlignedClip();
        app._rt->EndDraw();
    }
    double bareFloorUs = (nowUs() - t0) / 500.0;
    double bareBoundUs = bareFloorUs;

    // 1. Offscreen Full frame redraw (100 frames)
    app.LayoutAndPaint(false, nullptr); // warm bind
    t0 = nowUs();
    for (int i = 0; i < 100; ++i) {
        app._pendingDpi = 1200 + (i % 50) * 100;
        app.LayoutAndPaint(false, nullptr);
    }
    double fullOffUs = (nowUs() - t0) / 100.0;

    // 1b. Live Win11 DWM mode full frame + dirty rects (what runs on real desktop!)
    app._offscreenMode = false;
    app._useDwmAcrylic = true;
    app.LayoutAndPaint(false, nullptr); // allocate liveDwm surface & hits
    t0 = nowUs();
    for (int i = 0; i < 100; ++i) {
        app._pendingDpi = 1200 + (i % 50) * 100;
        app.LayoutAndPaint(false, nullptr);
    }
    double fullLiveUs = (nowUs() - t0) / 100.0;
    getMemKb(wsB, pB); // after FullFrames

    // 2a. Brightness single-row slider drag dirty-rect (500 frames)
    RECT briDirty{};
    const float sc = app._dpi / 96.0f;
    for (const auto& hr : app._hits) {
        if (hr.id == CID_LIGHT_BRI_SLIDER) {
            briDirty = { (LONG)std::floor((hr.x - 12.0f) * sc), (LONG)std::floor((hr.y - 6.0f) * sc),
                         (LONG)std::ceil((hr.x + hr.w + 60.0f) * sc), (LONG)std::ceil((hr.y + hr.h + 6.0f) * sc) };
            break;
        }
    }
    app._draggingSlider = CID_LIGHT_BRI_SLIDER;
    app._sliderAnimId = CID_LIGHT_BRI_SLIDER;
    app._sliderLensSpring.Snap(1.0f);
    t0 = nowUs();
    for (int i = 0; i < 500; ++i) {
        app._liveBri = 10 + (i % 90);
        app.LayoutAndPaint(false, &briDirty);
    }
    double briSliderUs = (nowUs() - t0) / 500.0;

    // 2b. DPI slider + header readout dirty-rect (500 frames)
    RECT sliderDirty{};
    for (const auto& hr : app._hits) {
        if (hr.id == CID_DPI_SLIDER) {
            sliderDirty = { (LONG)std::floor((hr.x - 16.0f) * sc), (LONG)std::floor((hr.y - 34.0f) * sc),
                            (LONG)std::ceil((hr.x + hr.w + 16.0f) * sc), (LONG)std::ceil((hr.y + hr.h + 8.0f) * sc) };
            break;
        }
    }
    app._draggingSlider = CID_DPI_SLIDER;
    app._sliderAnimId = CID_DPI_SLIDER;
    app._sliderLensSpring.Snap(1.0f);
    t0 = nowUs();
    for (int i = 0; i < 500; ++i) {
        app._pendingDpi = 800 + (i % 80) * 50;
        app.LayoutAndPaint(false, &sliderDirty);
    }
    double sliderDirtyUs = (nowUs() - t0) / 500.0;
    app._draggingSlider = CID_NONE;
    app._sliderAnimId = CID_NONE;

    // 3. Single segment lens dirty-rect cached BindDC (500 frames)
    RECT segDirty{};
    for (const auto& hr : app._hits) {
        if (hr.id == CID_RATE_0) {
            segDirty = { (LONG)std::floor((hr.x - 10.0f) * sc), (LONG)std::floor((hr.y - 6.0f) * sc),
                         (LONG)std::ceil((hr.x + kContentW + 10.0f) * sc), (LONG)std::ceil((hr.y + hr.h + 8.0f) * sc) };
            break;
        }
    }
    t0 = nowUs();
    for (int i = 0; i < 500; ++i) {
        app._snap.mouse.currentReportRateHz = kRateVals[i % 4];
        app.LayoutAndPaint(false, &segDirty);
    }
    double segDirtyUs = (nowUs() - t0) / 500.0;

    // 3b. Hex typing dirty-rect (500 keystrokes)
    RECT hexDirty{};
    for (const auto& hr : app._hits) {
        if (hr.id == CID_LIGHT_HEX_INPUT) {
            hexDirty = { (LONG)std::floor((hr.x - 6.0f) * sc), (LONG)std::floor((hr.y - 6.0f) * sc),
                         (LONG)std::ceil((hr.x + hr.w + 6.0f) * sc), (LONG)std::ceil((hr.y + hr.h + 6.0f) * sc) };
            break;
        }
    }
    app._focusedInput = CID_LIGHT_HEX_INPUT;
    static const char* kHexSamples[4] = { "#38BDF8", "#A855F7", "#22C55E", "#F59E0B" };
    t0 = nowUs();
    for (int i = 0; i < 500; ++i) {
        app._hexEditText = kHexSamples[i & 3];
        app.LayoutAndPaint(false, &hexDirty);
    }
    double hexTypeUs = (nowUs() - t0) / 500.0;
    getMemKb(wsC, pC); // after Sliders+Seg+Hex

    // 3c. Fast pixel-blit scroll (200 scroll ticks — constrain work area so scroll is active)
    app._workAreaPx = { 0, 0, 1920, 760 };
    app._scrollOffset = 0.0f;
    app.LayoutAndPaint(false, nullptr);
    double scrollFastUs = 0.0;
    {
        float maxScr = std::max(0.0f, app._contentUpperHeight - app._viewportUpperHeight);
        if (maxScr > 60.0f) {
            t0 = nowUs();
            for (int i = 0; i < 200; ++i) {
                float target = (i & 1) ? 34.0f : 0.0f;
                app.TryFastScroll(app._scrollOffset, target, false);
            }
            scrollFastUs = (nowUs() - t0) / 200.0;
        }
    }
    app._workAreaPx = {};
    app._scrollOffset = 0.0f;
    app.LayoutAndPaint(false, nullptr);
    getMemKb(wsD, pD); // after Scroll

    // 4. Caret direct-pixel blink (10,000 toggles — zero D2D/DWrite overhead!)
    app._focusedInput = CID_LIGHT_HEX_INPUT;
    app._caretVisible = false;
    t0 = nowUs();
    for (int i = 0; i < 10000; ++i) {
        app._caretVisible = (i & 1) == 0;
        app.ToggleCaretDirectPixels(false);
    }
    double caretDirectUs = (nowUs() - t0) / 10000.0;

    // 5. Telemetry visual diff early-out (100,000 unchanged polls!)
    const SystemSnapshot snapCopy = app._snap;
    int eqHits = 0;
    t0 = nowUs();
    for (int i = 0; i < 100000; ++i) {
        if (MbVisualEquals(app._snap, snapCopy) && MouseVisualEquals(app._snap.mouse, snapCopy.mouse)) ++eqHits;
    }
    double telemetryNoopUs = (nowUs() - t0) / 100000.0;

    auto listGfxDlls = []() {
        std::string mods;
        HMODULE hMods[256];
        DWORD cbNeeded = 0;
        if (EnumProcessModules(GetCurrentProcess(), hMods, sizeof(hMods), &cbNeeded)) {
            DWORD cnt = std::min<DWORD>(256, cbNeeded / sizeof(HMODULE));
            for (DWORD i = 0; i < cnt; ++i) {
                char mn[128] = {};
                if (GetModuleBaseNameA(GetCurrentProcess(), hMods[i], mn, sizeof(mn))) {
                    std::string s = ToLowerAscii(mn);
                    if (s.find("d2d") != std::string::npos || s.find("d3d") != std::string::npos ||
                        s.find("warp") != std::string::npos || s.find("dwrite") != std::string::npos ||
                        s.find("dxgi") != std::string::npos || s.find("wic") != std::string::npos ||
                        s.find("windowscodecs") != std::string::npos || s.find("ole") != std::string::npos ||
                        s.find("nv") == 0) {
                        if (!mods.empty()) mods += ",";
                        mods += mn;
                    }
                }
            }
        }
        return mods.empty() ? std::string("NONE") : mods;
    };

    std::string modsActive = listGfxDlls();
    getMemKb(ws2, p2);

    // Stage 2b: Stage 1 soft trim (instant ~3ms wake!)
    double wsSoft = 0, pSoft = 0;
    app.ReleaseRenderTargetOnly();
    TrimProcessMemory();
    getMemKb(wsSoft, pSoft);
    double twSoft = nowUs();
    bool softWakeOk = app.LayoutAndPaint(false, &segDirty);
    double softWakeMs = (nowUs() - twSoft) / 1000.0;

    // Stage 3: Stage 2 Deep Idle Hibernation (free D2D/DWrite/WARP DLLs while keeping DIB live!)
    app.HibernateGraphics();
    getMemKb(ws3, p3);
    std::string modsHib = listGfxDlls();

    // Stage 4: 3x Deep Hibernate -> Wake -> DirtyPaint stress test + Wake latency
    bool wakeOk = softWakeOk;
    double wakeMsTotal = 0.0;
    for (int cycle = 0; cycle < 3; ++cycle) {
        double tw = nowUs();
        if (!app.LayoutAndPaint(false, &segDirty)) { wakeOk = false; break; }
        wakeMsTotal += (nowUs() - tw) / 1000.0;
        app.HibernateGraphics();
    }
    double wakeAvgMs = wakeMsTotal / 3.0;
    getMemKb(ws4, p4);

    char buf[2048];
    std::snprintf(buf, sizeof(buf),
        "ColdInit+FirstFrame: %.2f ms (InitGfx=%.2f ms, FirstPaint=%.2f ms)\r\n"
        "CachedBindVerify:    pxA=0x%08X pxB=0x%08X (%s)\r\n"
        "BareBindDC(16x24):   %.1f us/frame (already-bound: %.1f us)\r\n"
        "FullFrame_Offscreen: %.1f us/frame (%.0f FPS)\r\n"
        "FullFrame_LiveDWM:   %.1f us/frame (%.0f FPS)\r\n"
        "BriSliderDirty(500): %.1f us/frame (%.0f FPS)\r\n"
        "DpiSliderDirty(500): %.1f us/frame (%.0f FPS)\r\n"
        "SegmentDirty(500):   %.1f us/frame (%.0f FPS)\r\n"
        "HexTypeDirty(500):   %.1f us/frame (%.0f FPS)\r\n"
        "ScrollFastBlit(200): %.1f us/frame (%.0f FPS)\r\n"
        "CaretDirect(10000):  %.3f us/frame (%.0f FPS)\r\n"
        "TelemetryNoop(100k): %.4f us/poll (hits=%d)\r\n"
        "Mem_PreGfx:          WS=%.1f KB, Private=%.1f KB\r\n"
        "Mem_TracePrivKB:     First=%.0f Full=%.0f Dirty=%.0f Scroll=%.0f\r\n"
        "Mem_ActivePainted:   WS=%.1f KB, Private=%.1f KB\r\n"
        "Mem_IdleSoftTrim:    WS=%.1f KB, Private=%.1f KB (softWake=%.2f ms)\r\n"
        "Mem_DeepHibernated:  WS=%.1f KB, Private=%.1f KB\r\n"
        "Mem_Post3xWakeCycle: WS=%.1f KB, Private=%.1f KB (wakeOk=%s, deepWake=%.2f ms)\r\n"
        "GfxDlls_Active:      %s\r\n"
        "GfxDlls_Hibernated:  %s\r\n",
        coldMs, initGfxMs, firstPaintMs,
        pxA, pxB, (pxA != pxB ? "OK_LIVE" : "STALE!"),
        bareFloorUs, bareBoundUs,
        fullOffUs, 1e6 / std::max(1.0, fullOffUs),
        fullLiveUs, 1e6 / std::max(1.0, fullLiveUs),
        briSliderUs, 1e6 / std::max(1.0, briSliderUs),
        sliderDirtyUs, 1e6 / std::max(1.0, sliderDirtyUs),
        segDirtyUs, 1e6 / std::max(1.0, segDirtyUs),
        hexTypeUs, 1e6 / std::max(1.0, hexTypeUs),
        scrollFastUs, scrollFastUs > 0.0 ? (1e6 / scrollFastUs) : 0.0,
        caretDirectUs, 1e6 / std::max(0.01, caretDirectUs),
        telemetryNoopUs, eqHits,
        ws0, p0, pA, pB, pC, pD, ws2, p2, wsSoft, pSoft, softWakeMs, ws3, p3, ws4, p4,
        wakeOk ? "YES" : "NO", wakeAvgMs,
        modsActive.c_str(), modsHib.c_str());
    return std::string(buf);
}

} // namespace checore
