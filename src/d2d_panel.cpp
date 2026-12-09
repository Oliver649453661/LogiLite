#include "d2d_panel.hpp"
#include "d2d_icons.hpp"
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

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
        d2d1 = LoadLibraryW(L"d2d1.dll");
        dwrite = LoadLibraryW(L"dwrite.dll");
        ole32 = LoadLibraryW(L"ole32.dll");
        dwmapi = LoadLibraryW(L"dwmapi.dll");
        if (!d2d1 || !dwrite || !ole32) return false;
        pD2D1CreateFactory = reinterpret_cast<decltype(pD2D1CreateFactory)>(reinterpret_cast<void*>(GetProcAddress(d2d1, "D2D1CreateFactory")));
        pDWriteCreateFactory = reinterpret_cast<decltype(pDWriteCreateFactory)>(reinterpret_cast<void*>(GetProcAddress(dwrite, "DWriteCreateFactory")));
        pCoInitializeEx = reinterpret_cast<decltype(pCoInitializeEx)>(reinterpret_cast<void*>(GetProcAddress(ole32, "CoInitializeEx")));
        pCoUninitialize = reinterpret_cast<decltype(pCoUninitialize)>(reinterpret_cast<void*>(GetProcAddress(ole32, "CoUninitialize")));
        pCoCreateInstance = reinterpret_cast<decltype(pCoCreateInstance)>(reinterpret_cast<void*>(GetProcAddress(ole32, "CoCreateInstance")));
        if (dwmapi) {
            pDwmExtendFrameIntoClientArea = reinterpret_cast<decltype(pDwmExtendFrameIntoClientArea)>(reinterpret_cast<void*>(GetProcAddress(dwmapi, "DwmExtendFrameIntoClientArea")));
            pDwmSetWindowAttribute = reinterpret_cast<decltype(pDwmSetWindowAttribute)>(reinterpret_cast<void*>(GetProcAddress(dwmapi, "DwmSetWindowAttribute")));
        }
        loaded = pD2D1CreateFactory && pDWriteCreateFactory && pCoInitializeEx && pCoUninitialize && pCoCreateInstance;
        return loaded;
    }
};

DynGfxApi& Gfx() {
    static DynGfxApi api;
    return api;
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
static inline float EaseOutCubic(float t) { float u = 1.0f - ClampF(t, 0.0f, 1.0f); return 1.0f - u * u * u; }
static inline float EaseInCubic(float t) { float u = ClampF(t, 0.0f, 1.0f); return u * u * u; }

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

static constexpr float kShadowPadL = 16.0f;
static constexpr float kShadowPadT = 14.0f;
static constexpr float kShadowPadR = 16.0f;
static constexpr float kShadowPadB = 18.0f;
static constexpr float kChassisW = 396.0f;
static constexpr float kPadX = 16.0f;
static constexpr float kContentW = kChassisW - kPadX * 2.0f; // 364 DIP
static constexpr float kDockHeight = 104.0f;

static constexpr UINT_PTR kTimerAnim = 201;
static constexpr UINT_PTR kTimerMbPoll = 202;
static constexpr UINT_PTR kTimerMousePoll = 203;
static constexpr UINT_PTR kTimerCaret = 204;
static constexpr UINT_PTR kTimerHoverTip = 205;
static constexpr UINT WM_APP_UI_CALLBACK = WM_APP + 50;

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
    _tMasterLight = _config.lightsEnabled ? 1.0f : 0.0f;
    _tRamEnable = _config.ramEnabled ? 1.0f : 0.0f;
}

D2dPanelApp::~D2dPanelApp() {
    StopAndDrainWorkers();
    ShutdownGraphics();
    _shm.Close();
}

D2dPanelApp::Palette D2dPanelApp::GetPalette() const {
    Palette p = {};
    if (_isDark) {
        // Obsidian Liquid Glass — translucent smoked crystal over live Win11 Acrylic / Aurora
        p.chassisTop      = 0x9C101829u; // translucent deep midnight sapphire glass
        p.chassisBot      = 0xB4090E1Au; // richer smoked glass near tray dock
        p.dockSurface     = 0x58060A14u; // layered lower dock glass tint
        p.well            = 0x16FFFFFFu; // frosted translucent glass capsule
        p.wellBorder      = 0x24FFFFFFu; // delicate glass rim
        p.wellTopGleam    = 0x2CFFFFFFu; // crisp 1px top specular catch
        p.segActiveTop    = 0x36FFFFFFu; // glossy crystal pill top
        p.segActiveBot    = 0x1DFFFFFFu; // glossy crystal pill bottom
        p.segActiveBorder = 0x58FFFFFFu; // liquid glass active highlight rim
        p.outerBorder     = 0x48FFFFFFu;
        p.topHighlight    = 0x58FFFFFFu;
        p.divider         = 0x24FFFFFFu;
        p.hoverTint       = 0x1AFFFFFFu;
        p.pressTint       = 0x28FFFFFFu;
        p.textPrimary     = 0xFFF8FAFFu;
        p.textSecondary   = 0xFFCCD7ECu;
        p.textMuted       = 0xFF98A7C2u; // high-contrast legible silver over dark glass
        p.accent          = 0xFF47B5FFu;
        p.accentBright    = 0xFF7DD8FFu;
        p.accentTint      = 0x3047B5FFu;
        p.accentBorder    = 0x8A70CAFFu;
        p.trackRail       = 0x2CFFFFFFu;
        p.thumbFill       = 0xFFF8FAFFu;
        p.thumbRim        = 0x66000000u;
        p.emerald         = 0xFF34D399u;
        p.amber           = 0xFFFBBF24u;
        p.crimson         = 0xFFF87171u;
        p.shadowAlpha     = 0.44f;
    } else {
        // Porcelain Crystal Glass — Apple VisionOS luminous frosted crystal
        p.chassisTop      = 0xA8FFFFFFu; // translucent milky crystal glass
        p.chassisBot      = 0xBEEBF2FDu; // cool pearl crystal tint
        p.dockSurface     = 0x5CE0EAF8u; // soft frosted lower dock
        p.well            = 0x66FFFFFFu; // crisp translucent white glass well
        p.wellBorder      = 0x200F172Au;
        p.wellTopGleam    = 0xCCFFFFFFu;
        p.segActiveTop    = 0xF0FFFFFFu; // gleaming crystal pill
        p.segActiveBot    = 0xCCFFFFFFu;
        p.segActiveBorder = 0xFFFFFFFFu;
        p.outerBorder     = 0xE6FFFFFFu;
        p.topHighlight    = 0xF0FFFFFFu;
        p.divider         = 0x1D0F172Au;
        p.hoverTint       = 0x120F172Au;
        p.pressTint       = 0x1E0F172Au;
        p.textPrimary     = 0xFF0C1220u;
        p.textSecondary   = 0xFF334155u;
        p.textMuted       = 0xFF4E5D75u; // crisp WCAG AA ink over light crystal glass
        p.accent          = 0xFF0070F3u;
        p.accentBright    = 0xFF38BDF8u;
        p.accentTint      = 0x240070F3u;
        p.accentBorder    = 0x820070F3u;
        p.trackRail       = 0x240F172Au;
        p.thumbFill       = 0xFFFFFFFFu;
        p.thumbRim        = 0x420F172Au;
        p.emerald         = 0xFF16A34Au;
        p.amber           = 0xFFD97706u;
        p.crimson         = 0xFFDC2626u;
        p.shadowAlpha     = 0.22f;
    }
    return p;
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
    HRESULT hr = Gfx().pCoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (hr == S_OK || hr == S_FALSE) _comOwned = true;

    if (FAILED(Gfx().pD2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, kIidD2D1Factory, nullptr, (void**)&_d2dFactory)) || !_d2dFactory)
        return false;
    if (FAILED(Gfx().pDWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, kIidDWriteFactory, (IUnknown**)&_dwriteFactory)) || !_dwriteFactory)
        return false;
    if (FAILED(Gfx().pCoCreateInstance(kClsidWicFactory, nullptr, CLSCTX_INPROC_SERVER, kIidWicFactory, (void**)&_wicFactory)) || !_wicFactory)
        return false;

    D2D1_STROKE_STYLE_PROPERTIES ssp = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    _d2dFactory->CreateStrokeStyle(&ssp, nullptr, 0, &_roundStroke);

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
    makeFont(uiFam, 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, &_tfTitle);
    makeFont(uiFam, 11.5f, DWRITE_FONT_WEIGHT_MEDIUM, &_tfBody);
    makeFont(uiFam, 10.6f, DWRITE_FONT_WEIGHT_NORMAL, &_tfSmall);
    makeFont(uiFam, 9.6f,  DWRITE_FONT_WEIGHT_NORMAL, &_tfMicro);
    makeFont(monoFam, 16.8f, DWRITE_FONT_WEIGHT_BOLD, &_tfMonoLg);
    makeFont(monoFam, 11.6f, DWRITE_FONT_WEIGHT_SEMI_BOLD, &_tfMonoMd);
    makeFont(monoFam, 10.6f, DWRITE_FONT_WEIGHT_MEDIUM, &_tfMonoSm);
    makeFont(monoFam, 9.4f,  DWRITE_FONT_WEIGHT_NORMAL, &_tfMonoXs);
    return _tfTitle && _tfMonoLg;
}

void D2dPanelApp::ShutdownGraphics() {
    auto rel = [](auto*& p) { if (p) { p->Release(); p = nullptr; } };
    rel(_noiseBrush); rel(_noiseBmp);
    rel(_br); rel(_rt); rel(_surfaceBmp);
    if (_dibBmp) { DeleteObject(_dibBmp); _dibBmp = nullptr; _dibBits = nullptr; }
    rel(_tfTitle); rel(_tfBody); rel(_tfSmall); rel(_tfMicro);
    rel(_tfMonoLg); rel(_tfMonoMd); rel(_tfMonoSm); rel(_tfMonoXs);
    rel(_roundStroke); rel(_wicFactory); rel(_dwriteFactory); rel(_d2dFactory);
    if (_comOwned && Gfx().pCoUninitialize) {
        Gfx().pCoUninitialize();
        _comOwned = false;
    }
}

bool D2dPanelApp::EnsureSurface(int pxW, int pxH) {
    if (pxW < 16) pxW = 16;
    if (pxH < 16) pxH = 16;
    if (_surfaceBmp && _rt && _surfPxW == pxW && _surfPxH == pxH) return true;

    if (_noiseBrush) { _noiseBrush->Release(); _noiseBrush = nullptr; }
    if (_noiseBmp) { _noiseBmp->Release(); _noiseBmp = nullptr; }
    if (_br) { _br->Release(); _br = nullptr; }
    if (_rt) { _rt->Release(); _rt = nullptr; }
    if (_surfaceBmp) { _surfaceBmp->Release(); _surfaceBmp = nullptr; }
    if (_dibBmp) { DeleteObject(_dibBmp); _dibBmp = nullptr; _dibBits = nullptr; }

    if (FAILED(_wicFactory->CreateBitmap((UINT)pxW, (UINT)pxH, kWicFmt32bppPBGRA, WICBitmapCacheOnDemand, &_surfaceBmp)) || !_surfaceBmp)
        return false;

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_SOFTWARE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        _dpi, _dpi);

    if (FAILED(_d2dFactory->CreateWicBitmapRenderTarget(_surfaceBmp, &props, &_rt)) || !_rt)
        return false;

    _rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    _rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    _rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &_br);
    EnsureFrostNoiseBrush();

    if (!_offscreenMode) {
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = pxW;
        bi.bmiHeader.biHeight = -pxH; // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        HDC sc = GetDC(nullptr);
        _dibBmp = CreateDIBSection(sc, &bi, DIB_RGB_COLORS, &_dibBits, nullptr, 0);
        ReleaseDC(nullptr, sc);
    }

    _surfPxW = pxW;
    _surfPxH = pxH;
    return _rt && _br;
}

float D2dPanelApp::ComputeUpperContentHeight() const {
    float h = 0.0f;

    // Band 1: Lighting
    h += 13.0f + 22.0f + 9.0f; // top pad + header + gap
    h += 31.0f + 9.0f;         // mode track + gap
    h += 26.0f + 9.0f;         // swatches + hex capsule + gap
    h += 22.0f + 4.0f;         // brightness slider + gap
    bool isDyn = _config.lightsEnabled && ToLowerAscii(_config.mbMode) != "static";
    if (isDyn) h += 22.0f + 4.0f;
    h += 24.0f;                // RAM bar
    if (_config.ramEnabled && !_config.syncRamWithMotherboard) h += 7.0f + 34.0f;
    h += 11.0f + 1.0f;         // bottom pad + hairline

    // Band 2: Fans
    h += 11.0f;
    if (!_snap.isAdmin) h += 34.0f + 9.0f;
    h += 22.0f + 9.0f;         // header + temps + gap
    h += 31.0f + 9.0f;         // profile track + gap
    if (_snap.fans.connected) {
        int vis = 0;
        for (const auto& c : _snap.fans.channels) {
            if (_showAllFans || c.isPresent) vis++;
        }
        int rows = (vis + 1) / 2;
        if (rows < 1) rows = 1;
        h += rows * 44.0f + std::max(0, rows - 1) * 6.0f;
        if (_fanDrawerOpen) {
            bool isCrit = SuperIoFanController::IsCriticalAutonomousOnlyChannel(_selectedFanIndex);
            bool isMan = !isCrit && (_selectedFanIndex < (int)_snap.fans.channels.size()
                ? !_snap.fans.channels[_selectedFanIndex].isAuto
                : _config.customChannels[_selectedFanIndex].customManual);
            h += 8.0f + (isMan ? 66.0f : 114.0f);
        }
    } else {
        h += 24.0f;
    }
    h += 11.0f + 1.0f;

    // Band 3: Feedback
    h += 11.0f + 21.0f + 8.0f; // header
    h += 31.0f + 9.0f;         // polling track
    h += 28.0f;                // onboard row
    if (_confirmFlashVisible) h += 8.0f + 38.0f;
    h += 11.0f + 1.0f;

    // Band 4: DPI
    h += 11.0f + 24.0f + 5.0f; // header
    h += 22.0f + 17.0f + 7.0f; // slider + optical notches/ticks + gap
    h += 31.0f;                // 5 presets
    if (_dpiFineTuneOpen) h += 8.0f + 38.0f;
    h += 12.0f;

    return h;
}

float D2dPanelApp::ComputeDesiredWindowHeight() const {
    float upper = ComputeUpperContentHeight();
    float maxChassisH = 2000.0f;
    if (!_offscreenMode && _workAreaPx.bottom > _workAreaPx.top) {
        float workDipH = (_workAreaPx.bottom - _workAreaPx.top) * 96.0f / _dpi;
        maxChassisH = std::max(460.0f, workDipH - 28.0f);
    }
    float chassisH = std::min(maxChassisH, upper + kDockHeight);
    if (_useDwmAcrylic && !_offscreenMode) return chassisH;
    float padT = _offscreenMode ? 24.0f : kShadowPadT;
    float padB = _offscreenMode ? 28.0f : kShadowPadB;
    return chassisH + padT + padB;
}

void D2dPanelApp::LayoutAndPaint(bool pushToWindow) {
    _contentUpperHeight = ComputeUpperContentHeight();
    const bool liveDwm = (_useDwmAcrylic && !_offscreenMode);
    const float padL = liveDwm ? 0.0f : (_offscreenMode ? 26.0f : kShadowPadL);
    const float padR = liveDwm ? 0.0f : (_offscreenMode ? 26.0f : kShadowPadR);
    const float padT = liveDwm ? 0.0f : (_offscreenMode ? 24.0f : kShadowPadT);
    const float padB = liveDwm ? 0.0f : (_offscreenMode ? 28.0f : kShadowPadB);
    const float cornerR = liveDwm ? 8.0f : 18.0f;

    _winWidthDip = kChassisW + padL + padR;
    _winHeightDip = ComputeDesiredWindowHeight();

    float chassisH = _winHeightDip - padT - padB;
    _viewportUpperHeight = std::max(120.0f, chassisH - kDockHeight);
    float maxScroll = std::max(0.0f, _contentUpperHeight - _viewportUpperHeight);
    _scrollOffset = ClampF(_scrollOffset, 0.0f, maxScroll);

    int pxW = (int)std::ceil(_winWidthDip * _dpi / 96.0f);
    int pxH = (int)std::ceil(_winHeightDip * _dpi / 96.0f);
    if (!EnsureSurface(pxW, pxH)) return;

    _hits.clear();
    const Palette pal = GetPalette();

    _rt->BeginDraw();
    _rt->SetTransform(D2D1::Matrix3x2F::Identity());
    _rt->Clear(D2D1::ColorF(0, 0, 0, 0));

    float cx = padL;
    float cy = liveDwm ? 0.0f : (padT + _slideY);
    float cw = kChassisW;
    float ch = chassisH;
    float rx = cx + kPadX;

    // Helper for soft radial bokeh / liquid aurora caustics
    auto fillRadialGlow = [&](float gx, float gy, float radX, float radY, D2D1_COLOR_F centerCol, D2D1_COLOR_F midCol) {
        D2D1_GRADIENT_STOP stops[3] = {
            { 0.0f, centerCol },
            { 0.52f, midCol },
            { 1.0f, D2D1::ColorF(midCol.r, midCol.g, midCol.b, 0.0f) }
        };
        ID2D1GradientStopCollection* sc = nullptr;
        ID2D1RadialGradientBrush* rgb = nullptr;
        if (SUCCEEDED(_rt->CreateGradientStopCollection(stops, 3, &sc)) && sc) {
            D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES rgp = D2D1::RadialGradientBrushProperties(
                D2D1::Point2F(gx, gy), D2D1::Point2F(0, 0), radX, radY);
            if (SUCCEEDED(_rt->CreateRadialGradientBrush(rgp, sc, &rgb)) && rgb) {
                _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(gx, gy), radX, radY), rgb);
                rgb->Release();
            }
            sc->Release();
        }
    };

    // Active motherboard RGB color drives subtle ambient refraction inside the liquid glass!
    uint8_t actR = 56, actG = 189, actB = 248;
    if (_config.lightsEnabled) {
        AppConfig::ParseHexRgb(_config.mbColorHex, actR, actG, actB);
    }

    // --- 0. Offscreen Studio Wallpaper Backdrop (showcases true translucent liquid glass in PNG previews) ---
    if (_offscreenMode) {
        D2D1_GRADIENT_STOP bgStops[3];
        if (_isDark) {
            bgStops[0] = { 0.0f, Argb(0xFF070D1Cu) };
            bgStops[1] = { 0.5f, Argb(0xFF0C1830u) };
            bgStops[2] = { 1.0f, Argb(0xFF0A1022u) };
        } else {
            bgStops[0] = { 0.0f, Argb(0xFFDCEBFFu) };
            bgStops[1] = { 0.5f, Argb(0xFFEAE8FCu) };
            bgStops[2] = { 1.0f, Argb(0xFFD6EEF8u) };
        }
        ID2D1GradientStopCollection* bsc = nullptr;
        ID2D1LinearGradientBrush* bgGrad = nullptr;
        if (SUCCEEDED(_rt->CreateGradientStopCollection(bgStops, 3, &bsc)) && bsc) {
            if (SUCCEEDED(_rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(_winWidthDip, _winHeightDip)),
                    bsc, &bgGrad)) && bgGrad) {
                _rt->FillRectangle(D2D1::RectF(0, 0, _winWidthDip, _winHeightDip), bgGrad);
                bgGrad->Release();
            }
            bsc->Release();
        }
        // Soft out-of-focus studio bokeh spheres melting behind the translucent frosted glass!
        if (_isDark) {
            fillRadialGlow(_winWidthDip * 0.16f, _winHeightDip * 0.15f, 220.0f, 190.0f,
                           RgbColor(14, 165, 233, 0.58f), RgbColor(37, 99, 235, 0.24f));
            fillRadialGlow(_winWidthDip * 0.88f, _winHeightDip * 0.26f, 230.0f, 210.0f,
                           RgbColor(actR, actG, actB, 0.52f), RgbColor(139, 92, 246, 0.22f));
            fillRadialGlow(_winWidthDip * 0.22f, _winHeightDip * 0.72f, 210.0f, 200.0f,
                           RgbColor(56, 189, 248, 0.42f), RgbColor(79, 70, 229, 0.18f));
            fillRadialGlow(_winWidthDip * 0.84f, _winHeightDip * 0.86f, 200.0f, 170.0f,
                           RgbColor(168, 85, 247, 0.40f), RgbColor(59, 130, 246, 0.15f));
        } else {
            fillRadialGlow(_winWidthDip * 0.14f, _winHeightDip * 0.16f, 230.0f, 200.0f,
                           RgbColor(56, 189, 248, 0.48f), RgbColor(125, 211, 252, 0.22f));
            fillRadialGlow(_winWidthDip * 0.86f, _winHeightDip * 0.24f, 240.0f, 210.0f,
                           RgbColor(actR, actG, actB, 0.36f), RgbColor(196, 181, 253, 0.22f));
            fillRadialGlow(_winWidthDip * 0.22f, _winHeightDip * 0.78f, 220.0f, 190.0f,
                           RgbColor(147, 197, 253, 0.46f), RgbColor(165, 180, 252, 0.20f));
            fillRadialGlow(_winWidthDip * 0.85f, _winHeightDip * 0.88f, 210.0f, 180.0f,
                           RgbColor(244, 114, 182, 0.26f), RgbColor(251, 191, 36, 0.14f));
        }
    }

    // --- 1. Multi-Pass Soft Floating Glass Shadow (when not using native Win11 DWM shadow) ---
    if (!liveDwm) {
        const struct { float spread; float offY; float alphaMul; } layers[5] = {
            { 14.0f, 11.0f, 0.13f },
            { 10.0f,  8.0f, 0.18f },
            {  6.5f,  5.5f, 0.23f },
            {  3.5f,  3.2f, 0.28f },
            {  1.4f,  1.5f, 0.24f }
        };
        for (const auto& l : layers) {
            _br->SetColor(D2D1::ColorF(0, 0, 0, pal.shadowAlpha * l.alphaMul * _winAlpha));
            D2D1_ROUNDED_RECT sr = D2D1::RoundedRect(
                D2D1::RectF(cx - l.spread, cy - l.spread * 0.4f + l.offY, cx + cw + l.spread, cy + ch + l.spread * 0.7f + l.offY),
                cornerR + l.spread * 0.55f, cornerR + l.spread * 0.55f);
            _rt->FillRoundedRectangle(sr, _br);
        }
    }

    // --- 2. Translucent Liquid Frosted Glass Chassis + Clipped Optical Layers ---
    D2D1_ROUNDED_RECT chassisRR = D2D1::RoundedRect(D2D1::RectF(cx, cy, cx + cw, cy + ch), cornerR, cornerR);
    ID2D1RoundedRectangleGeometry* clipGeo = nullptr;
    ID2D1Layer* chassisLayer = nullptr;
    if (SUCCEEDED(_d2dFactory->CreateRoundedRectangleGeometry(chassisRR, &clipGeo)) && clipGeo) {
        if (SUCCEEDED(_rt->CreateLayer(nullptr, &chassisLayer)) && chassisLayer) {
            D2D1_LAYER_PARAMETERS lp = D2D1::LayerParameters(
                D2D1::RectF(cx, cy, cx + cw, cy + ch), clipGeo,
                D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::Matrix3x2F::Identity(), _winAlpha);
            _rt->PushLayer(lp, chassisLayer);
        }
    }

    // 2a. Base translucent diagonal frosted glass wash (allows live Win11 DWM Acrylic blur to breathe right through!)
    {
        ID2D1LinearGradientBrush* chassisGrad = nullptr;
        D2D1_GRADIENT_STOP stops[2] = {
            { 0.0f, Argb(pal.chassisTop) },
            { 1.0f, Argb(pal.chassisBot) }
        };
        ID2D1GradientStopCollection* sc = nullptr;
        if (SUCCEEDED(_rt->CreateGradientStopCollection(stops, 2, &sc)) && sc) {
            _rt->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + cw * 0.35f, cy + ch)),
                sc, &chassisGrad);
            sc->Release();
        }
        if (chassisGrad) {
            _rt->FillRoundedRectangle(chassisRR, chassisGrad);
            chassisGrad->Release();
        } else {
            _br->SetColor(Argb(pal.chassisTop));
            _rt->FillRoundedRectangle(chassisRR, _br);
        }
    }

    // 2b. Subtle RGB-reactive internal liquid aurora caustics inside the glass slab
    if (_isDark) {
        fillRadialGlow(cx + cw * 0.16f, cy + 54.0f, 200.0f, 130.0f,
                       RgbColor(71, 181, 255, 0.22f), RgbColor(56, 189, 248, 0.08f));
        fillRadialGlow(cx + cw * 0.86f, cy + 92.0f, 210.0f, 155.0f,
                       RgbColor(actR, actG, actB, 0.20f), RgbColor(actR, actG, actB, 0.07f));
        fillRadialGlow(cx + cw * 0.22f, cy + ch - 76.0f, 195.0f, 125.0f,
                       RgbColor(99, 102, 241, 0.16f), RgbColor(56, 189, 248, 0.06f));
    } else {
        fillRadialGlow(cx + cw * 0.18f, cy + 48.0f, 210.0f, 135.0f,
                       RgbColor(125, 211, 252, 0.24f), RgbColor(186, 230, 253, 0.09f));
        fillRadialGlow(cx + cw * 0.86f, cy + 88.0f, 205.0f, 150.0f,
                       RgbColor(actR, actG, actB, 0.14f), RgbColor(196, 181, 253, 0.06f));
        fillRadialGlow(cx + cw * 0.24f, cy + ch - 72.0f, 195.0f, 120.0f,
                       RgbColor(147, 197, 253, 0.18f), RgbColor(199, 210, 254, 0.06f));
    }

    // 2c. Curved top liquid-glass specular dome sheen + delicate diagonal prism gloss
    {
        D2D1_GRADIENT_STOP domeStops[3] = {
            { 0.0f, D2D1::ColorF(1, 1, 1, _isDark ? 0.17f : 0.62f) },
            { 0.32f, D2D1::ColorF(1, 1, 1, _isDark ? 0.05f : 0.20f) },
            { 1.0f, D2D1::ColorF(1, 1, 1, 0.0f) }
        };
        ID2D1GradientStopCollection* sc = nullptr;
        ID2D1LinearGradientBrush* domeBr = nullptr;
        if (SUCCEEDED(_rt->CreateGradientStopCollection(domeStops, 3, &sc)) && sc) {
            if (SUCCEEDED(_rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(cx, cy + 108.0f)),
                    sc, &domeBr)) && domeBr) {
                _rt->FillRectangle(D2D1::RectF(cx, cy, cx + cw, cy + 108.0f), domeBr);
                domeBr->Release();
            }
            sc->Release();
        }
        // Subtle diagonal optical reflection band across the slab
        D2D1_GRADIENT_STOP diagStops[4] = {
            { 0.0f,  D2D1::ColorF(1, 1, 1, 0.0f) },
            { 0.42f, D2D1::ColorF(1, 1, 1, _isDark ? 0.045f : 0.18f) },
            { 0.56f, D2D1::ColorF(1, 1, 1, _isDark ? 0.020f : 0.08f) },
            { 1.0f,  D2D1::ColorF(1, 1, 1, 0.0f) }
        };
        ID2D1GradientStopCollection* dsc = nullptr;
        ID2D1LinearGradientBrush* diagBr = nullptr;
        if (SUCCEEDED(_rt->CreateGradientStopCollection(diagStops, 4, &dsc)) && dsc) {
            if (SUCCEEDED(_rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + cw, cy + ch * 0.68f)),
                    dsc, &diagBr)) && diagBr) {
                _rt->FillRectangle(D2D1::RectF(cx, cy, cx + cw, cy + ch), diagBr);
                diagBr->Release();
            }
            dsc->Release();
        }
    }

    // 2d. Fine procedural frosted-glass micro-grain texture (authentic etched crystal feel)
    if (_noiseBrush) {
        _rt->FillRectangle(D2D1::RectF(cx, cy, cx + cw, cy + ch), _noiseBrush);
    }

    // --- Drawing Helpers ---
    auto drawText = [&](const std::wstring& txt, IDWriteTextFormat* tf, float x, float y, float w, float h,
                        unsigned int argb, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
        if (!tf || txt.empty()) return;
        tf->SetTextAlignment(align);
        _br->SetColor(Argb(argb));
        _rt->DrawTextW(txt.c_str(), (UINT32)txt.size(), tf, D2D1::RectF(x, y, x + w, y + h), _br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    };

    auto registerHit = [&](ControlId id, float x, float y, float w, float h, bool enabled, bool inScroll, const std::wstring& tip = L"") {
        _hits.push_back(HitRect{ id, x, y, w, h, enabled, inScroll, tip });
    };

    // Etched specular glass divider (fades softly at margins like carved optical glass)
    auto drawHairline = [&](float y) {
        D2D1_COLOR_F mid = Argb(pal.divider);
        D2D1_GRADIENT_STOP stops[4] = {
            { 0.0f,  D2D1::ColorF(mid.r, mid.g, mid.b, 0.0f) },
            { 0.14f, mid },
            { 0.86f, mid },
            { 1.0f,  D2D1::ColorF(mid.r, mid.g, mid.b, 0.0f) }
        };
        ID2D1GradientStopCollection* sc = nullptr;
        ID2D1LinearGradientBrush* gb = nullptr;
        if (SUCCEEDED(_rt->CreateGradientStopCollection(stops, 4, &sc)) && sc) {
            if (SUCCEEDED(_rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx, y), D2D1::Point2F(cx + cw, y)),
                    sc, &gb)) && gb) {
                _rt->FillRectangle(D2D1::RectF(cx, y, cx + cw, y + 1.0f), gb);
                gb->Release();
            }
            sc->Release();
        }
        if (!_isDark) {
            // Subtle white specular edge below light divider
            _br->SetColor(D2D1::ColorF(1, 1, 1, 0.55f));
            _rt->FillRectangle(D2D1::RectF(cx + 16.0f, y + 1.0f, cx + cw - 16.0f, y + 1.8f), _br);
        }
    };

    // Frosted glass capsule well with delicate border + top specular gleam
    auto drawGlassWell = [&](float x, float y, float w, float h, float rad, unsigned int fillArgb, unsigned int borderArgb) {
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), rad, rad);
        _br->SetColor(Argb(fillArgb));
        _rt->FillRoundedRectangle(rr, _br);
        _br->SetColor(Argb(borderArgb));
        _rt->DrawRoundedRectangle(rr, _br, 0.9f);
        _br->SetColor(Argb(pal.wellTopGleam));
        _rt->FillRectangle(D2D1::RectF(x + rad, y + 0.6f, x + w - rad, y + 1.35f), _br);
    };

    auto drawToggle = [&](ControlId id, float x, float y, float progress, bool enabled, bool inScroll, const std::wstring& tip) {
        const float tw = 32.0f, th = 18.0f;
        registerHit(id, x, y, tw, th, enabled, inScroll, tip);
        D2D1_COLOR_F offC = Argb(pal.trackRail);
        D2D1_COLOR_F onC  = Argb(pal.accent);
        float p = ClampF(progress, 0.0f, 1.0f);
        D2D1_COLOR_F bg = D2D1::ColorF(
            offC.r + (onC.r - offC.r) * p,
            offC.g + (onC.g - offC.g) * p,
            offC.b + (onC.b - offC.b) * p,
            enabled ? (offC.a + (1.0f - offC.a) * p) : 0.42f);
        D2D1_ROUNDED_RECT tRR = D2D1::RoundedRect(D2D1::RectF(x, y, x + tw, y + th), 9.0f, 9.0f);
        _br->SetColor(bg);
        _rt->FillRoundedRectangle(tRR, _br);
        _br->SetColor(D2D1::ColorF(1, 1, 1, _isDark ? 0.22f : 0.42f));
        _rt->DrawRoundedRectangle(tRR, _br, 0.7f);
        float kx = x + 2.0f + p * (tw - 18.0f);
        float ky = y + 2.0f;
        _br->SetColor(D2D1::ColorF(0, 0, 0, 0.24f));
        _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx + 7.0f, ky + 8.0f), 7.0f, 7.0f), _br);
        _br->SetColor(D2D1::ColorF(1, 1, 1, enabled ? 1.0f : 0.72f));
        _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx + 7.0f, ky + 7.0f), 7.0f, 7.0f), _br);
    };

    auto drawSegButton = [&](ControlId id, float x, float y, float w, float h, const std::wstring& label,
                             bool active, bool mono, bool enabled, const std::wstring& tip = L"") {
        registerHit(id, x, y, w, h, enabled, true, tip);
        bool hov = (_hoverId == id && enabled);
        bool prs = (_pressedId == id && enabled);
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), 6.5f, 6.5f);
        if (active) {
            // Soft drop shadow beneath active floating crystal pill
            _br->SetColor(D2D1::ColorF(0, 0, 0, _isDark ? 0.22f : 0.09f));
            _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y + 1.2f, x + w, y + h + 1.4f), 6.5f, 6.5f), _br);
            D2D1_GRADIENT_STOP sStops[2] = {
                { 0.0f, Argb(pal.segActiveTop) },
                { 1.0f, Argb(pal.segActiveBot) }
            };
            ID2D1GradientStopCollection* sc = nullptr;
            ID2D1LinearGradientBrush* sg = nullptr;
            if (SUCCEEDED(_rt->CreateGradientStopCollection(sStops, 2, &sc)) && sc) {
                if (SUCCEEDED(_rt->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(x, y), D2D1::Point2F(x, y + h)),
                        sc, &sg)) && sg) {
                    _rt->FillRoundedRectangle(rr, sg);
                    sg->Release();
                }
                sc->Release();
            }
            _br->SetColor(Argb(pal.segActiveBorder));
            _rt->DrawRoundedRectangle(rr, _br, 0.95f);
        } else if (prs) {
            _br->SetColor(Argb(pal.pressTint));
            _rt->FillRoundedRectangle(rr, _br);
        } else if (hov) {
            _br->SetColor(Argb(pal.hoverTint));
            _rt->FillRoundedRectangle(rr, _br);
        }

        unsigned int tc = !enabled ? pal.textMuted : (active ? pal.textPrimary : pal.textSecondary);
        if (!enabled) tc = (tc & 0x00FFFFFFu) | 0x60000000u;
        IDWriteTextFormat* tf = mono ? _tfMonoSm : _tfBody;
        drawText(label, tf, x, y, w, h, tc, DWRITE_TEXT_ALIGNMENT_CENTER);
    };

    auto drawSlider = [&](ControlId id, float x, float y, float w, float ratio, bool enabled) {
        const float h = 22.0f;
        const float pad = 8.0f;
        float usable = std::max(10.0f, w - pad * 2.0f);
        float t = ClampF(ratio, 0.0f, 1.0f);
        float thumbCx = x + pad + t * usable;
        float midY = y + h * 0.5f;
        registerHit(id, x, y, w, h, enabled, true);

        // Frosted background track rail
        _br->SetColor(Argb(pal.trackRail));
        _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x + 2.0f, midY - 2.25f, x + w - 2.0f, midY + 2.25f), 2.25f, 2.25f), _br);

        // Soft luminous bloom beneath active track
        if (thumbCx > x + 4.0f) {
            _br->SetColor(d2d_icons::WithAlpha(Argb(pal.accent), _isDark ? 0.24f : 0.16f));
            _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x + 1.0f, midY - 4.2f, thumbCx + 1.0f, midY + 4.2f), 4.2f, 4.2f), _br);
            // Gradient active track fill
            D2D1_GRADIENT_STOP tStops[2] = {
                { 0.0f, Argb(pal.accentBright) },
                { 1.0f, Argb(pal.accent) }
            };
            ID2D1GradientStopCollection* sc = nullptr;
            ID2D1LinearGradientBrush* tg = nullptr;
            if (SUCCEEDED(_rt->CreateGradientStopCollection(tStops, 2, &sc)) && sc) {
                if (SUCCEEDED(_rt->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(x + 2.0f, midY), D2D1::Point2F(thumbCx, midY)),
                        sc, &tg)) && tg) {
                    _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x + 2.0f, midY - 2.25f, thumbCx, midY + 2.25f), 2.25f, 2.25f), tg);
                    tg->Release();
                }
                sc->Release();
            }
        }

        bool hov = (_hoverId == id || _draggingSlider == id) && enabled;
        if (hov) {
            _br->SetColor(Argb(pal.accentTint));
            _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, midY), 12.0f, 12.0f), _br);
        }
        // Machined crystal thumb with shadow + glossy body + accent jewel core
        _br->SetColor(D2D1::ColorF(0, 0, 0, 0.28f));
        _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, midY + 1.5f), 8.2f, 8.2f), _br);
        _br->SetColor(Argb(pal.thumbFill));
        _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, midY), 8.0f, 8.0f), _br);
        _br->SetColor(Argb(pal.thumbRim));
        _rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, midY), 8.0f, 8.0f), _br, 0.85f);
        _br->SetColor(Argb(pal.accent));
        _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(thumbCx, midY), hov ? 2.9f : 2.3f, hov ? 2.9f : 2.3f), _br);
    };

    // =========================================================================
    // UPPER SCROLLABLE VIEWPORT (Bands 1 -> 4, Top to Bottom)
    // =========================================================================
    _rt->PushAxisAlignedClip(D2D1::RectF(cx, cy, cx + cw, cy + _viewportUpperHeight), D2D1_ANTIALIAS_MODE_ALIASED);
    float y = cy - _scrollOffset;

    // -------------------------------------------------------------------------
    // BAND 1 (TOP / 最上): 主板灯光 (IT5701 + DDR5 ENE 6K5830)
    // -------------------------------------------------------------------------
    y += 13.0f;
    {
        bool lit = _config.lightsEnabled;
        d2d_icons::DrawLightBulb(_rt, _d2dFactory, _br, _roundStroke, rx, y + 3.5f, 15.0f, Argb(lit ? pal.accent : pal.textMuted), lit);
        drawText(L"主板灯光", _tfTitle, rx + 21.0f, y, 76.0f, 22.0f, pal.textPrimary);
        drawText(_snap.motherboardRgb.connected ? L"IT5701" : L"RGB 离线", _tfMonoXs, rx + 82.0f, y + 1.0f, 90.0f, 22.0f, pal.textMuted);

        // Save-to-Flash icon button
        float sfX = rx + kContentW - 32.0f - 8.0f - 26.0f;
        registerHit(CID_LIGHT_SAVE_FLASH, sfX, y, 26.0f, 22.0f, true, true, L"将当前主板灯效写入硬件闪存（断电保持）");
        drawGlassWell(sfX, y, 26.0f, 22.0f, 6.0f,
                      _pressedId == CID_LIGHT_SAVE_FLASH ? pal.pressTint : (_hoverId == CID_LIGHT_SAVE_FLASH ? pal.segActiveTop : pal.well),
                      pal.wellBorder);
        d2d_icons::DrawSaveFlash(_rt, _br, _roundStroke, sfX + 6.5f, y + 4.5f, 13.0f, Argb(pal.textSecondary));

        // Master light toggle switch
        drawToggle(CID_LIGHT_MASTER_TOGGLE, rx + kContentW - 32.0f, y + 2.0f, _tMasterLight, true, true, L"总开关：一键全关灯 / 恢复灯光");
        y += 22.0f + 9.0f;

        // Mode 5-segment frosted glass track
        drawGlassWell(rx, y, kContentW, 31.0f, 9.0f, pal.well, pal.wellBorder);
        float segW = (kContentW - 5.0f) / 5.0f;
        for (int i = 0; i < 5; i++) {
            bool act = lit && (ToLowerAscii(_config.mbMode) == ToLowerAscii(kMbModeIds[i]));
            drawSegButton((ControlId)(CID_LIGHT_MODE_0 + i), rx + 2.5f + i * segW, y + 2.5f, segW, 26.0f, kMbModeLabelsW[i], act, false, true);
        }
        y += 31.0f + 9.0f;

        // Color swatches (8) + Inline #HEX Pill Capsule
        float hexW = 104.0f;
        float swAreaW = kContentW - hexW - 10.0f;
        float swPitch = (swAreaW - 22.0f) / 7.0f;
        for (int i = 0; i < 8; i++) {
            float sx = rx + i * swPitch;
            float scx = sx + 11.0f;
            float scy = y + 13.0f;
            ControlId cid = (ControlId)(CID_LIGHT_SWATCH_0 + i);
            registerHit(cid, sx - 1.0f, y, 24.0f, 26.0f, true, true, std::wstring(kSwatchNamesW[i]) + L" (" + Utf8ToWide(kSwatchHexes[i]) + L")");

            uint8_t sr, sg, sb;
            AppConfig::ParseHexRgb(kSwatchHexes[i], sr, sg, sb);
            bool sel = lit && (ToLowerAscii(_config.mbColorHex) == ToLowerAscii(kSwatchHexes[i]));
            bool hov = (_hoverId == cid);
            float rad = hov ? 10.3f : 9.6f;

            if (sel) {
                _br->SetColor(RgbColor(sr, sg, sb, _isDark ? 0.34f : 0.24f));
                _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(scx, scy), 13.0f, 13.0f), _br);
                _br->SetColor(Argb(pal.accent));
                _rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(scx, scy), 11.8f, 11.8f), _br, 1.7f);
            }
            _br->SetColor(RgbColor(sr, sg, sb));
            _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(scx, scy), rad, rad), _br);
            _br->SetColor(D2D1::ColorF(0, 0, 0, _isDark ? 0.25f : 0.16f));
            _rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(scx, scy), rad, rad), _br, 0.8f);
        }

        // Inline #HEX Input Capsule
        float hx = rx + kContentW - hexW;
        bool hexFocused = (_focusedInput == CID_LIGHT_HEX_INPUT);
        D2D1_ROUNDED_RECT hexRR = D2D1::RoundedRect(D2D1::RectF(hx, y + 0.5f, hx + hexW, y + 25.5f), 7.0f, 7.0f);
        _br->SetColor(Argb(pal.well)); _rt->FillRoundedRectangle(hexRR, _br);
        _br->SetColor(Argb(hexFocused ? pal.accent : pal.divider));
        _rt->DrawRoundedRectangle(hexRR, _br, hexFocused ? 1.25f : 1.0f);
        registerHit(CID_LIGHT_HEX_INPUT, hx, y, hexW - 24.0f, 26.0f, true, true, L"点击输入 #RRGGBB 回车应用");

        uint8_t pr, pg, pb;
        AppConfig::ParseHexRgb(hexFocused ? _hexEditText : _config.mbColorHex, pr, pg, pb);
        _br->SetColor(RgbColor(pr, pg, pb));
        _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(hx + 11.0f, y + 13.0f), 5.0f, 5.0f), _br);
        _br->SetColor(Argb(pal.outerBorder));
        _rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(hx + 11.0f, y + 13.0f), 5.0f, 5.0f), _br, 0.8f);

        std::wstring hexWstr = Utf8ToWide(hexFocused ? _hexEditText : _config.mbColorHex);
        drawText(hexWstr, _tfMonoSm, hx + 20.0f, y + 0.5f, 58.0f, 25.0f, pal.textPrimary);
        if (hexFocused && _caretVisible) {
            float caretX = hx + 20.0f + (float)hexWstr.size() * 6.45f;
            caretX = std::min(caretX, hx + 77.0f);
            _br->SetColor(Argb(pal.accent));
            _rt->FillRectangle(D2D1::RectF(caretX, y + 6.0f, caretX + 1.4f, y + 20.0f), _br);
        }

        float applyX = hx + hexW - 24.0f;
        registerHit(CID_LIGHT_HEX_APPLY, applyX, y + 3.0f, 21.0f, 20.0f, true, true, L"应用自定义色值");
        _br->SetColor(Argb(_hoverId == CID_LIGHT_HEX_APPLY ? pal.accentBorder : pal.accentTint));
        _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(applyX, y + 3.0f, applyX + 21.0f, y + 23.0f), 5.0f, 5.0f), _br);
        d2d_icons::DrawCheck(_rt, _br, _roundStroke, applyX + 4.8f, y + 7.2f, 11.5f, Argb(pal.accent));
        y += 26.0f + 9.0f;

        // Brightness slider
        drawText(L"亮度", _tfSmall, rx, y, 34.0f, 22.0f, pal.textSecondary);
        int briDisp = (_draggingSlider == CID_LIGHT_BRI_SLIDER) ? _liveBri : _config.mbBrightness;
        drawSlider(CID_LIGHT_BRI_SLIDER, rx + 36.0f, y, kContentW - 76.0f, briDisp / 100.0f, true);
        drawText(std::to_wstring(briDisp) + L"%", _tfMonoSm, rx + kContentW - 38.0f, y, 38.0f, 22.0f, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
        y += 22.0f + 4.0f;

        // Speed slider (dynamic modes only)
        bool isDyn = lit && ToLowerAscii(_config.mbMode) != "static";
        if (isDyn) {
            drawText(L"速度", _tfSmall, rx, y, 34.0f, 22.0f, pal.textSecondary);
            int spdDisp = (_draggingSlider == CID_LIGHT_SPD_SLIDER) ? _liveSpd : _config.mbSpeed;
            drawSlider(CID_LIGHT_SPD_SLIDER, rx + 36.0f, y, kContentW - 76.0f, (spdDisp - 1.0f) / 5.0f, true);
            drawText(L"L" + std::to_wstring(spdDisp), _tfMonoSm, rx + kContentW - 38.0f, y, 38.0f, 22.0f, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
            y += 22.0f + 4.0f;
        }

        // Compact DDR5 RAM Sub-row
        d2d_icons::DrawRam(_rt, _br, _roundStroke, rx, y + 5.0f, 13.5f, Argb(pal.textSecondary));
        drawText(L"内存灯", _tfBody, rx + 20.0f, y, 46.0f, 24.0f, pal.textPrimary);
        std::wstring ramTag = L"未检测到";
        if (_snap.ramRgb.available) {
            int cnt = _snap.ramRgb.dimms.empty() ? 2 : (int)_snap.ramRgb.dimms.size();
            ramTag = std::to_wstring(cnt) + L"×DDR5 · ENE";
        } else if (!_snap.isAdmin) {
            ramTag = L"需管理员";
        }
        drawText(ramTag, _tfMonoXs, rx + 66.0f, y + 0.5f, 140.0f, 24.0f, pal.textMuted);

        float syncW = 62.0f;
        float syncX = rx + kContentW - 32.0f - 8.0f - syncW;
        bool synced = _config.syncRamWithMotherboard;
        registerHit(CID_RAM_SYNC_BTN, syncX, y + 1.0f, syncW, 22.0f, true, true, L"切换内存灯与主板同步或独立调色");
        _br->SetColor(Argb(synced ? pal.accentTint : pal.well));
        _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(syncX, y + 1.0f, syncX + syncW, y + 23.0f), 6.0f, 6.0f), _br);
        drawText(synced ? L"同步主板" : L"独立调色", _tfSmall, syncX, y + 1.0f, syncW, 22.0f, synced ? pal.accent : pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);

        drawToggle(CID_RAM_ENABLE_TOGGLE, rx + kContentW - 32.0f, y + 3.0f, _tRamEnable, true, true, L"独立开关 DDR5 内存条灯光");
        y += 24.0f;

        if (_config.ramEnabled && !synced) {
            y += 7.0f;
            D2D1_ROUNDED_RECT rBox = D2D1::RoundedRect(D2D1::RectF(rx, y, rx + kContentW, y + 34.0f), 8.0f, 8.0f);
            _br->SetColor(Argb(pal.well)); _rt->FillRoundedRectangle(rBox, _br);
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
                    _br->SetColor(Argb(pal.accent));
                    _rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(scx, scy), 10.8f, 10.8f), _br, 1.6f);
                }
                _br->SetColor(RgbColor(sr, sg, sb));
                _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(scx, scy), 8.8f, 8.8f), _br);
            }
            y += 34.0f;
        }
        y += 11.0f;
        drawHairline(y);
        y += 1.0f;
    }

    // -------------------------------------------------------------------------
    // BAND 2 (次上): 主板风扇 (IT8689E Thermal & Fan Control)
    // -------------------------------------------------------------------------
    y += 11.0f;
    {
        if (!_snap.isAdmin) {
            D2D1_ROUNDED_RECT ab = D2D1::RoundedRect(D2D1::RectF(rx, y, rx + kContentW, y + 34.0f), 8.0f, 8.0f);
            _br->SetColor(Argb(pal.accentTint)); _rt->FillRoundedRectangle(ab, _br);
            _br->SetColor(Argb(pal.accentBorder)); _rt->DrawRoundedRectangle(ab, _br, 1.0f);
            d2d_icons::DrawShield(_rt, _d2dFactory, _br, _roundStroke, rx + 9.0f, y + 10.0f, 14.0f, Argb(pal.accent));
            drawText(L"风扇与内存灯需管理员权限", _tfBody, rx + 29.0f, y, 210.0f, 34.0f, pal.textPrimary);

            float bx = rx + kContentW - 68.0f;
            registerHit(CID_ADMIN_ELEVATE, bx, y + 6.0f, 61.0f, 22.0f, true, true, L"以管理员权限重启控制中心");
            _br->SetColor(Argb(pal.accent));
            _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx, y + 6.0f, bx + 61.0f, y + 28.0f), 6.0f, 6.0f), _br);
            drawText(L"授权重启", _tfSmall, bx, y + 6.0f, 61.0f, 22.0f, 0xFFFFFFFFu, DWRITE_TEXT_ALIGNMENT_CENTER);
            y += 34.0f + 9.0f;
        }

        // Header: [Fan] 主板风扇 [全部] .... CPU 52° 主板 35° VRM 44° PCH 40°
        d2d_icons::DrawFan(_rt, _d2dFactory, _br, rx, y + 3.5f, 14.5f, Argb(pal.accent));
        drawText(L"主板风扇", _tfTitle, rx + 21.0f, y, 64.0f, 22.0f, pal.textPrimary);

        if (_snap.fans.connected) {
            float allX = rx + 80.0f;
            registerHit(CID_FAN_ALL_TOGGLE, allX, y + 2.0f, 34.0f, 18.0f, true, true, L"切换在线通道 / 全部 6 路插座");
            drawGlassWell(allX, y + 2.0f, 34.0f, 18.0f, 5.0f,
                          _hoverId == CID_FAN_ALL_TOGGLE ? pal.segActiveTop : pal.well, pal.wellBorder);
            drawText(_showAllFans ? L"在线" : L"全部", _tfMicro, allX, y + 2.0f, 34.0f, 18.0f, pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        // Inline thermal telemetry strip (right-aligned)
        auto drawTempPair = [&](float& rightEdge, const wchar_t* lbl, int val, bool hasVal, bool isCpu) {
            std::wstring vStr = hasVal ? (std::to_wstring(val) + L"°") : L"--°";
            unsigned int vCol = !hasVal ? pal.textMuted : (isCpu && val >= 85 ? pal.crimson : (isCpu && val >= 75 ? pal.amber : pal.textPrimary));
            float valW = 24.0f;
            float lblW = (wcslen(lbl) <= 2) ? 24.0f : 26.0f;
            rightEdge -= valW;
            drawText(vStr, _tfMonoMd, rightEdge, y, valW, 22.0f, vCol, DWRITE_TEXT_ALIGNMENT_TRAILING);
            rightEdge -= lblW;
            drawText(lbl, _tfMicro, rightEdge, y + 0.5f, lblW, 22.0f, pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
            rightEdge -= 5.0f;
        };
        float tRight = rx + kContentW;
        bool hf = _snap.fans.connected;
        drawTempPair(tRight, L"PCH", _snap.fans.pchTempC, hf, false);
        drawTempPair(tRight, L"VRM", _snap.fans.vrmTempC, hf, false);
        drawTempPair(tRight, L"主板", _snap.fans.systemTempC, hf, false);
        drawTempPair(tRight, L"CPU", _snap.fans.cpuTempC, hf, true);
        y += 22.0f + 9.0f;

        // Profile 5-segment frosted glass track
        drawGlassWell(rx, y, kContentW, 31.0f, 9.0f, pal.well, pal.wellBorder);
        float segW = (kContentW - 5.0f) / 5.0f;
        for (int i = 0; i < 5; i++) {
            bool act = ToLowerAscii(_config.fanProfile) == ToLowerAscii(kFanProfIds[i]);
            bool en = hf && !(i == 0 && !_snap.fans.hasTrustedBiosBaseline);
            std::wstring tip = (i == 0 && hf && !_snap.fans.hasTrustedBiosBaseline)
                ? L"当前启动无原始 BIOS 基线，重启电脑后首次运行将自动捕获" : L"";
            drawSegButton((ControlId)(CID_FAN_PROFILE_0 + i), rx + 2.5f + i * segW, y + 2.5f, segW, 26.0f, kFanProfLabelsW[i], act, false, en, tip);
        }
        y += 31.0f + 9.0f;

        // 2-Column Fan Telemetry Grid with Micro Duty Progress Hairline
        if (hf) {
            std::vector<const FanChannelSnapshot*> vis;
            for (const auto& c : _snap.fans.channels) {
                if (_showAllFans || c.isPresent) vis.push_back(&c);
            }
            float colW = (kContentW - 8.0f) * 0.5f;
            float tileH = 44.0f;
            int rows = ((int)vis.size() + 1) / 2;
            for (int i = 0; i < (int)vis.size(); i++) {
                const FanChannelSnapshot& ch = *vis[i];
                int r = i / 2, col = i % 2;
                float tx = rx + col * (colW + 8.0f);
                float ty = y + r * (tileH + 6.0f);
                ControlId tid = (ControlId)(CID_FAN_TILE_0 + ch.index);
                bool sel = _fanDrawerOpen && (_selectedFanIndex == ch.index);
                bool hov = (_hoverId == tid);
                registerHit(tid, tx, ty, colW, tileH, true, true, L"点击精调 " + Utf8ToWide(ch.name));

                drawGlassWell(tx, ty, colW, tileH, 8.5f, sel ? pal.accentTint : pal.well, sel ? pal.accentBorder : pal.wellBorder);
                if (hov && !sel) {
                    _br->SetColor(Argb(pal.hoverTint));
                    _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx, ty, tx + colW, ty + tileH), 8.5f, 8.5f), _br);
                }

                // Left: Channel name + Mode label
                drawText(Utf8ToWide(ch.name), _tfBody, tx + 9.0f, ty + 5.0f, 80.0f, 16.0f, ch.isPresent ? pal.textPrimary : pal.textMuted);
                std::wstring mLbl = !ch.isAuto ? L"定速" : (ch.hasExtraVectors ? L"BIOS多段" : L"智能曲线");
                drawText(mLbl, _tfMicro, tx + 9.0f, ty + 22.0f, 70.0f, 14.0f, !ch.isAuto ? pal.accent : pal.textMuted);

                // Right: RPM + ~%
                std::wstring rpmStr = ch.rpm > 0 ? std::to_wstring(ch.rpm) : L"--";
                drawText(rpmStr, _tfMonoMd, tx + colW - 86.0f, ty + 5.0f, 52.0f, 16.0f, ch.rpm > 0 ? pal.textPrimary : pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
                drawText(L"RPM", _tfMonoXs, tx + colW - 32.0f, ty + 6.0f, 24.0f, 15.0f, pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);

                std::wstring pctStr = (ch.isAuto ? L"~" : L"") + std::to_wstring(ch.effectivePercent) + L"%";
                drawText(pctStr, _tfMonoXs, tx + colW - 56.0f, ty + 22.0f, 48.0f, 14.0f, pal.textSecondary, DWRITE_TEXT_ALIGNMENT_TRAILING);

                // Subtle 2px bottom cooling-load hairline bar inside tile
                float pctRatio = ClampF(ch.effectivePercent / 100.0f, 0.0f, 1.0f);
                float barW = (colW - 18.0f) * pctRatio;
                unsigned int barCol = ch.effectivePercent >= 85 ? pal.crimson : (ch.effectivePercent >= 70 ? pal.amber : pal.accent);
                _br->SetColor(Argb(pal.trackRail));
                _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx + 9.0f, ty + tileH - 5.0f, tx + colW - 9.0f, ty + tileH - 3.0f), 1.0f, 1.0f), _br);
                if (barW > 1.0f) {
                    _br->SetColor(d2d_icons::WithAlpha(Argb(barCol), 0.72f));
                    _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(tx + 9.0f, ty + tileH - 5.0f, tx + 9.0f + barW, ty + tileH - 3.0f), 1.0f, 1.0f), _br);
                }
            }
            y += rows * tileH + std::max(0, rows - 1) * 6.0f;

            // Collapsible Precision Single-Channel Fine-Tune Drawer
            if (_fanDrawerOpen && _selectedFanIndex >= 0 && _selectedFanIndex < 6) {
                y += 8.0f;
                const auto& chCfg = _config.customChannels[_selectedFanIndex];
                const FanChannelSnapshot* live = _selectedFanIndex < (int)_snap.fans.channels.size() ? &_snap.fans.channels[_selectedFanIndex] : nullptr;
                bool isCrit = SuperIoFanController::IsCriticalAutonomousOnlyChannel(_selectedFanIndex);
                bool isMan = !isCrit && (live ? !live->isAuto : chCfg.customManual);
                float dh = isMan ? 66.0f : 114.0f;

                drawGlassWell(rx, y, kContentW, dh, 10.0f, pal.well, pal.wellBorder);

                float closeX = rx + kContentW - 26.0f;
                float manX = closeX - 42.0f;
                float autoX = manX - 66.0f;
                std::wstring dTitle = L"精调 · " + Utf8ToWide(live ? live->name : chCfg.name) +
                                      (isCrit ? L"（自主温控）" : L"（下限 25%）");
                drawText(dTitle, _tfBody, rx + 10.0f, y + 7.0f, std::max(80.0f, autoX - (rx + 14.0f)), 20.0f, pal.textPrimary);

                registerHit(CID_FAN_DRAWER_CLOSE, closeX, y + 7.0f, 20.0f, 20.0f, true, true, L"收起精调");
                if (_hoverId == CID_FAN_DRAWER_CLOSE) {
                    _br->SetColor(Argb(pal.hoverTint));
                    _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(closeX, y + 7.0f, closeX + 20.0f, y + 27.0f), 5.0f, 5.0f), _br);
                }
                d2d_icons::DrawCross(_rt, _br, _roundStroke, closeX + 5.0f, y + 12.0f, 10.0f, Argb(pal.textMuted));

                drawSegButton(CID_FAN_DRAWER_AUTO, autoX, y + 7.0f, 62.0f, 20.0f, L"智能曲线", !isMan, false, true);
                drawSegButton(CID_FAN_DRAWER_MANUAL, manX, y + 7.0f, 38.0f, 20.0f, L"定速", isMan, false, !isCrit,
                              isCrit ? L"核心散热通道仅使用硬件智能温控曲线（防过热）" : L"机箱风扇定速模式");

                float sy = y + 34.0f;
                if (isMan) {
                    int pct = (_draggingSlider == CID_FAN_MANUAL_SLIDER) ? _liveFanManual : (live ? std::max(25, live->effectivePercent) : chCfg.manualPercent);
                    drawText(L"目标转速", _tfSmall, rx + 10.0f, sy, 52.0f, 22.0f, pal.textSecondary);
                    drawSlider(CID_FAN_MANUAL_SLIDER, rx + 64.0f, sy, kContentW - 114.0f, (pct - 25.0f) / 75.0f, true);
                    drawText(std::to_wstring(pct) + L"%", _tfMonoSm, rx + kContentW - 48.0f, sy, 38.0f, 22.0f, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
                } else {
                    int maxFull = isCrit ? 80 : 85;
                    int sPct = (_draggingSlider == CID_FAN_CURVE_START_PCT) ? _liveCurveStartPct : (live ? std::max(25, std::min(90, live->startPercent)) : chCfg.startPercent);
                    int sTmp = (_draggingSlider == CID_FAN_CURVE_START_TEMP) ? _liveCurveStartTemp : (live ? std::max(20, std::min(55, live->startTempC)) : chCfg.startTempC);
                    int fTmp = (_draggingSlider == CID_FAN_CURVE_FULL_TEMP) ? _liveCurveFullTemp : (live ? std::max(45, std::min(maxFull, live->fullTempC)) : std::min(maxFull, chCfg.fullTempC));

                    drawText(L"基础转速", _tfSmall, rx + 10.0f, sy, 52.0f, 22.0f, pal.textSecondary);
                    drawSlider(CID_FAN_CURVE_START_PCT, rx + 64.0f, sy, kContentW - 114.0f, (sPct - 25.0f) / 65.0f, true);
                    drawText(std::to_wstring(sPct) + L"%", _tfMonoSm, rx + kContentW - 48.0f, sy, 38.0f, 22.0f, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    sy += 24.0f;

                    drawText(L"起升温度", _tfSmall, rx + 10.0f, sy, 52.0f, 22.0f, pal.textSecondary);
                    drawSlider(CID_FAN_CURVE_START_TEMP, rx + 64.0f, sy, kContentW - 114.0f, (sTmp - 20.0f) / 35.0f, true);
                    drawText(std::to_wstring(sTmp) + L"°C", _tfMonoSm, rx + kContentW - 48.0f, sy, 38.0f, 22.0f, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
                    sy += 24.0f;

                    drawText(L"满速温度", _tfSmall, rx + 10.0f, sy, 52.0f, 22.0f, pal.textSecondary);
                    drawSlider(CID_FAN_CURVE_FULL_TEMP, rx + 64.0f, sy, kContentW - 114.0f, (fTmp - 45.0f) / (float)(maxFull - 45), true);
                    drawText(std::to_wstring(fTmp) + L"°C", _tfMonoSm, rx + kContentW - 48.0f, sy, 38.0f, 22.0f, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_TRAILING);
                }
                y += dh;
            }
        } else {
            std::wstring offMsg = !_snap.isAdmin ? L"点击上方「授权重启」即可实时读取与调节 IT8689E 风扇"
                : (!_snap.fans.error.empty() ? Utf8ToWide(_snap.fans.error) : L"未检测到主板风扇控制器");
            drawText(offMsg, _tfSmall, rx + 2.0f, y, kContentW - 4.0f, 24.0f, pal.textMuted);
            y += 24.0f;
        }
        y += 11.0f;
        drawHairline(y);
        y += 1.0f;
    }

    // -------------------------------------------------------------------------
    // BAND 3 (中间): 反馈 (Polling Rate & Onboard Slot 1)
    // -------------------------------------------------------------------------
    y += 11.0f;
    {
        const MouseSnapshot& m = _snap.mouse;
        d2d_icons::DrawPollingPulse(_rt, _br, _roundStroke, rx, y + 3.0f, 14.5f, Argb(pal.accent));
        drawText(L"反馈", _tfTitle, rx + 21.0f, y, 50.0f, 21.0f, pal.textPrimary);

        std::wstring obMeta = m.hasOnboardProfiles ? L"S1 就绪" : L"无板载";
        if (m.hasSlot1Data) {
            int di = std::max(0, std::min(4, m.onboardSlot1DefaultIndex));
            obMeta = L"S1 · " + std::to_wstring(m.onboardSlot1Dpis[di]) + L" · " + std::to_wstring(m.onboardSlot1ReportRateHz) + L"Hz";
        }
        drawText(obMeta, _tfMonoSm, rx + 90.0f, y, kContentW - 90.0f, 21.0f, pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
        y += 21.0f + 8.0f;

        // 4-Segment Polling Rate frosted glass track
        drawGlassWell(rx, y, kContentW, 31.0f, 9.0f, pal.well, pal.wellBorder);
        float segW = (kContentW - 5.0f) / 4.0f;
        for (int i = 0; i < 4; i++) {
            int hz = kRateVals[i];
            bool sup = !m.connected || m.supportedReportRatesHz.empty() ||
                       std::find(m.supportedReportRatesHz.begin(), m.supportedReportRatesHz.end(), hz) != m.supportedReportRatesHz.end();
            bool act = m.connected && m.hasReportRate && m.currentReportRateHz == hz;
            drawSegButton((ControlId)(CID_RATE_0 + i), rx + 2.5f + i * segW, y + 2.5f, segW, 26.0f,
                          std::to_wstring(hz) + L" Hz", act, true, m.connected && sup);
        }
        y += 31.0f + 9.0f;

        // Compact Onboard Control Row
        d2d_icons::DrawMicrochip(_rt, _br, _roundStroke, rx, y + 7.0f, 13.5f, Argb(pal.textSecondary));
        drawText(L"板载内存", _tfBody, rx + 20.0f, y, 72.0f, 28.0f, pal.textSecondary);

        bool hasOb = m.connected && m.hasOnboardProfiles;
        float flashW = 70.0f;
        float flashX = rx + kContentW - flashW;
        float modeTrackW = 105.0f;
        float modeTrackX = flashX - 7.0f - modeTrackW;

        drawGlassWell(modeTrackX, y, modeTrackW, 28.0f, 8.0f, pal.well, pal.wellBorder);
        drawSegButton(CID_ONBOARD_MODE, modeTrackX + 2.5f, y + 2.5f, 50.0f, 23.0f, L"板载", hasOb && m.isOnboardMode, false, hasOb, L"硬件板载模式（脱机生效）");
        drawSegButton(CID_HOST_MODE, modeTrackX + 52.5f, y + 2.5f, 50.0f, 23.0f, L"主机", hasOb && !m.isOnboardMode, false, hasOb, L"主机软件模式");

        bool canFlash = hasOb && (m.onboardProfileFormat == 0x04);
        registerHit(CID_FLASH_SLOT1, flashX, y + 0.5f, flashW, 27.0f, canFlash, true, L"将当前 5 档 DPI 与回报率写入板载槽位 1 并校验 CRC16");
        D2D1_ROUNDED_RECT flashRR = D2D1::RoundedRect(D2D1::RectF(flashX, y + 0.5f, flashX + flashW, y + 27.5f), 7.0f, 7.0f);
        _br->SetColor(Argb(_hoverId == CID_FLASH_SLOT1 && canFlash ? pal.accentBorder : pal.accentTint));
        _rt->FillRoundedRectangle(flashRR, _br);
        _br->SetColor(Argb(canFlash ? pal.accentBorder : pal.divider));
        _rt->DrawRoundedRectangle(flashRR, _br, 0.8f);
        unsigned int fc = canFlash ? pal.accent : ((pal.textMuted & 0x00FFFFFFu) | 0x66000000u);
        d2d_icons::DrawSaveFlash(_rt, _br, _roundStroke, flashX + 9.0f, y + 8.0f, 12.0f, Argb(fc));
        drawText(L"写入 S1", _tfSmall, flashX + 23.0f, y + 0.5f, 44.0f, 27.0f, fc);
        y += 28.0f;

        if (_confirmFlashVisible) {
            y += 8.0f;
            D2D1_ROUNDED_RECT cb = D2D1::RoundedRect(D2D1::RectF(rx, y, rx + kContentW, y + 38.0f), 8.0f, 8.0f);
            _br->SetColor(Argb(pal.well)); _rt->FillRoundedRectangle(cb, _br);
            _br->SetColor(Argb(pal.accentBorder)); _rt->DrawRoundedRectangle(cb, _br, 1.0f);

            int hz = m.hasReportRate ? m.currentReportRateHz : _config.preferredReportRateHz;
            int defIdx = std::max(0, std::min(4, _selectedPresetSlot));
            wchar_t sum[128];
            std::swprintf(sum, 128, L"→ S1 [%d/%d/%d/%d/%d] · %d · %dHz",
                          _config.dpiPresets[0], _config.dpiPresets[1], _config.dpiPresets[2],
                          _config.dpiPresets[3], _config.dpiPresets[4], _config.dpiPresets[defIdx], hz);
            drawText(sum, _tfMonoXs, rx + 9.0f, y, kContentW - 76.0f, 38.0f, pal.textPrimary);

            float yesX = rx + kContentW - 36.0f;
            float noX = yesX - 31.0f;
            registerHit(CID_CONFIRM_NO, noX, y + 7.0f, 26.0f, 24.0f, true, true, L"取消");
            _br->SetColor(Argb(pal.chassisTop));
            _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(noX, y + 7.0f, noX + 26.0f, y + 31.0f), 6.0f, 6.0f), _br);
            d2d_icons::DrawCross(_rt, _br, _roundStroke, noX + 7.2f, y + 13.2f, 11.5f, Argb(pal.textSecondary));

            registerHit(CID_CONFIRM_YES, yesX, y + 7.0f, 30.0f, 24.0f, true, true, L"确认写入板载 S1");
            _br->SetColor(Argb(pal.accent));
            _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(yesX, y + 7.0f, yesX + 30.0f, y + 31.0f), 6.0f, 6.0f), _br);
            d2d_icons::DrawCheck(_rt, _br, _roundStroke, yesX + 8.8f, y + 12.8f, 12.5f, D2D1::ColorF(1, 1, 1, 1));
            y += 38.0f;
        }
        y += 11.0f;
        drawHairline(y);
        y += 1.0f;
    }

    // -------------------------------------------------------------------------
    // BAND 4 (倒数第二): 拖动条的 DPI
    // -------------------------------------------------------------------------
    y += 11.0f;
    {
        d2d_icons::DrawDpiReticle(_rt, _br, _roundStroke, rx, y + 4.5f, 14.5f, Argb(pal.accent));
        drawText(L"DPI", _tfTitle, rx + 21.0f, y, 40.0f, 24.0f, pal.textPrimary);

        int dispDpi = _pendingDpi;
        float ftX = rx + kContentW - 26.0f;
        registerHit(CID_DPI_FINETUNE_TOGGLE, ftX, y + 1.0f, 26.0f, 22.0f, true, true, L"精确数值输入 / 存入预设档位");
        drawGlassWell(ftX, y + 1.0f, 26.0f, 22.0f, 6.0f,
                      _dpiFineTuneOpen ? pal.accentTint : (_hoverId == CID_DPI_FINETUNE_TOGGLE ? pal.segActiveTop : pal.well),
                      _dpiFineTuneOpen ? pal.accentBorder : pal.wellBorder);
        d2d_icons::DrawFineTune(_rt, _br, _roundStroke, ftX + 6.5f, y + 5.5f, 13.0f, Argb(_dpiFineTuneOpen ? pal.accent : pal.textSecondary));

        drawText(L"DPI", _tfMonoXs, ftX - 30.0f, y + 3.0f, 24.0f, 20.0f, pal.textMuted, DWRITE_TEXT_ALIGNMENT_TRAILING);
        drawText(std::to_wstring(dispDpi), _tfMonoLg, ftX - 114.0f, y, 82.0f, 24.0f, pal.accent, DWRITE_TEXT_ALIGNMENT_TRAILING);
        y += 24.0f + 5.0f;

        // Prominent Full-Width Precision DPI Slider
        float dpiRatio = ClampF((dispDpi - 400.0f) / 6000.0f, 0.0f, 1.0f);
        drawSlider(CID_DPI_SLIDER, rx, y, kContentW, dpiRatio, true);
        y += 22.0f;

        // Pixel-exact optical notches + Cascadia Mono scale ticks aligned to thumb travel [rx+8 .. rx+kContentW-8]
        const int ticks[5] = { 400, 1600, 3200, 4800, 6400 };
        float usable = kContentW - 16.0f;
        for (int i = 0; i < 5; i++) {
            float tr = (ticks[i] - 400.0f) / 6000.0f;
            float tcx = rx + 8.0f + tr * usable;
            _br->SetColor(Argb(pal.divider));
            _rt->FillRectangle(D2D1::RectF(tcx - 0.5f, y, tcx + 0.5f, y + 3.0f), _br);

            std::wstring ts = std::to_wstring(ticks[i]);
            float tw = 34.0f;
            DWRITE_TEXT_ALIGNMENT al = (i == 0) ? DWRITE_TEXT_ALIGNMENT_LEADING
                                     : (i == 4 ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_CENTER);
            float tx = (i == 0) ? (rx + 1.0f) : (i == 4 ? (rx + kContentW - tw - 1.0f) : (tcx - tw * 0.5f));
            drawText(ts, _tfMonoXs, tx, y + 3.0f, tw, 13.0f, pal.textMuted, al);
        }
        y += 17.0f + 7.0f;

        // 5-Segment DPI Preset frosted glass bar
        drawGlassWell(rx, y, kContentW, 31.0f, 9.0f, pal.well, pal.wellBorder);
        float segW = (kContentW - 5.0f) / 5.0f;
        for (int i = 0; i < 5; i++) {
            int p = _config.dpiPresets[i];
            bool act = (_snap.mouse.connected && _snap.mouse.hasDpi) ? (_snap.mouse.currentDpi == p) : (i == _selectedPresetSlot);
            drawSegButton((ControlId)(CID_DPI_PRESET_0 + i), rx + 2.5f + i * segW, y + 2.5f, segW, 26.0f,
                          std::to_wstring(p), act, true, true);
        }
        y += 31.0f;

        // Collapsible Exact DPI Fine-Tune Drawer
        if (_dpiFineTuneOpen) {
            y += 8.0f;
            drawGlassWell(rx, y, kContentW, 38.0f, 8.5f, pal.well, pal.wellBorder);

            drawText(L"自定义", _tfSmall, rx + 10.0f, y, 44.0f, 38.0f, pal.textSecondary);

            bool dpiFocused = (_focusedInput == CID_DPI_CUSTOM_INPUT);
            float ix = rx + 54.0f;
            D2D1_ROUNDED_RECT inp = D2D1::RoundedRect(D2D1::RectF(ix, y + 6.5f, ix + 84.0f, y + 31.5f), 6.0f, 6.0f);
            _br->SetColor(Argb(pal.chassisTop)); _rt->FillRoundedRectangle(inp, _br);
            _br->SetColor(Argb(dpiFocused ? pal.accent : pal.divider));
            _rt->DrawRoundedRectangle(inp, _br, dpiFocused ? 1.25f : 1.0f);
            registerHit(CID_DPI_CUSTOM_INPUT, ix, y + 6.5f, 84.0f, 25.0f, true, true, L"输入 100–25600（步进 50）回车应用");

            std::wstring dpiTxt = Utf8ToWide(dpiFocused ? _dpiEditText : std::to_string(_pendingDpi));
            drawText(dpiTxt, _tfMonoMd, ix, y + 6.5f, 84.0f, 25.0f, pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
            if (dpiFocused && _caretVisible) {
                float estW = (float)dpiTxt.size() * 6.8f;
                float caretX = ix + 42.0f + estW * 0.5f + 1.0f;
                _br->SetColor(Argb(pal.accent));
                _rt->FillRectangle(D2D1::RectF(caretX, y + 11.5f, caretX + 1.4f, y + 26.5f), _br);
            }

            float saveX = rx + kContentW - 38.0f;
            float appX = saveX - 35.0f;
            registerHit(CID_DPI_CUSTOM_APPLY, appX, y + 6.5f, 30.0f, 25.0f, true, true, L"立即应用此 DPI");
            _br->SetColor(Argb(_hoverId == CID_DPI_CUSTOM_APPLY ? pal.accentBorder : pal.accentTint));
            _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(appX, y + 6.5f, appX + 30.0f, y + 31.5f), 6.0f, 6.0f), _br);
            d2d_icons::DrawCheck(_rt, _br, _roundStroke, appX + 8.5f, y + 12.5f, 13.0f, Argb(pal.accent));

            registerHit(CID_DPI_CUSTOM_SAVE, saveX, y + 6.5f, 30.0f, 25.0f, true, true, L"存入当前选中 DPI 预设槽位");
            drawGlassWell(saveX, y + 6.5f, 30.0f, 25.0f, 6.0f,
                          _hoverId == CID_DPI_CUSTOM_SAVE ? pal.segActiveTop : pal.well, pal.wellBorder);
            d2d_icons::DrawSavePreset(_rt, _d2dFactory, _br, _roundStroke, saveX + 8.5f, y + 12.5f, 13.0f, Argb(pal.textPrimary));
            y += 38.0f;
        }
    }

    // Optional hairline scroll indicator when scrolled/scrollable
    if (_contentUpperHeight > _viewportUpperHeight + 1.0f) {
        float sbH = std::max(26.0f, (_viewportUpperHeight / _contentUpperHeight) * (_viewportUpperHeight - 16.0f));
        float sbY = cy + 8.0f + (_scrollOffset / (_contentUpperHeight - _viewportUpperHeight)) * (_viewportUpperHeight - 16.0f - sbH);
        _br->SetColor(d2d_icons::WithAlpha(Argb(pal.outerBorder), 0.7f));
        _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + cw - 6.0f, sbY, cx + cw - 2.5f, sbY + sbH), 1.75f, 1.75f), _br);
    }

    _rt->PopAxisAlignedClip();

    // =========================================================================
    // BAND 5 (BOTTOM / 最下 · 紧贴托盘): 鼠标电量与状态 + 底部工具栏
    // =========================================================================
    float dockY = cy + _viewportUpperHeight;
    _br->SetColor(Argb(pal.dockSurface));
    _rt->FillRectangle(D2D1::RectF(cx, dockY, cx + cw, cy + ch), _br);
    drawHairline(dockY);

    {
        const MouseSnapshot& m = _snap.mouse;
        float hy = dockY + 12.0f;

        // Sculpted Mouse Squircle Emblem
        D2D1_ROUNDED_RECT emb = D2D1::RoundedRect(D2D1::RectF(rx, hy, rx + 36.0f, hy + 36.0f), 11.0f, 11.0f);
        _br->SetColor(Argb(pal.accentTint)); _rt->FillRoundedRectangle(emb, _br);
        _br->SetColor(Argb(pal.accentBorder)); _rt->DrawRoundedRectangle(emb, _br, 0.8f);
        d2d_icons::DrawMouseHero(_rt, _br, _roundStroke, rx + 8.0f, hy + 8.0f, 20.0f, Argb(m.connected ? pal.accent : pal.textMuted));

        // Device Name + Connection Status
        std::wstring mName = m.connected ? Utf8ToWide(m.deviceName) : L"未检测到在线鼠标";
        drawText(mName, _tfTitle, rx + 47.0f, hy + 1.0f, 196.0f, 18.0f, pal.textPrimary);

        _br->SetColor(Argb(m.connected ? pal.emerald : pal.textMuted));
        _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(rx + 50.0f, hy + 28.0f), 3.0f, 3.0f), _br);

        if (!m.connected) {
            d2d_icons::DrawMoon(_rt, _d2dFactory, _br, _roundStroke, rx + 58.0f, hy + 22.0f, 12.0f, Argb(pal.textMuted));
            drawText(L"休眠中或未连接", _tfSmall, rx + 74.0f, hy + 20.0f, 160.0f, 16.0f, pal.textMuted);
        } else if (m.isWired) {
            d2d_icons::DrawWiredUsb(_rt, _br, _roundStroke, rx + 58.0f, hy + 22.0f, 12.0f, Argb(pal.textSecondary));
            drawText(L"USB 有线 · HID++ " + Utf8ToWide(m.protocolVersion), _tfSmall, rx + 74.0f, hy + 20.0f, 170.0f, 16.0f, pal.textSecondary);
        } else {
            d2d_icons::DrawWireless(_rt, _d2dFactory, _br, _roundStroke, rx + 58.0f, hy + 22.0f, 12.0f, Argb(pal.textSecondary));
            drawText(L"LIGHTSPEED 无线 · HID++ " + Utf8ToWide(m.protocolVersion), _tfSmall, rx + 74.0f, hy + 20.0f, 180.0f, 16.0f, pal.textSecondary);
        }

        // Right: Battery % + Vector Capsule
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
        drawText(hasBat ? (std::to_wstring(pct) + L"%") : L"--%", _tfMonoLg, bx - 64.0f, hy + 6.0f, 56.0f, 24.0f, bCol, DWRITE_TEXT_ALIGNMENT_TRAILING);

        // Battery outline + nub + proportional fill + bolt
        D2D1_ROUNDED_RECT bOut = D2D1::RoundedRect(D2D1::RectF(bx, by, bx + 32.0f, by + 16.0f), 4.5f, 4.5f);
        _br->SetColor(Argb(frameCol));
        _rt->DrawRoundedRectangle(bOut, _br, 1.35f);
        _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx + 33.2f, by + 4.9f, bx + 35.6f, by + 11.1f), 1.2f, 1.2f), _br);
        if (hasBat && pct > 0) {
            float fw = std::max(2.4f, 25.4f * (pct / 100.0f));
            _br->SetColor(Argb(bCol));
            _rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(bx + 3.2f, by + 3.2f, bx + 3.2f + fw, by + 12.8f), 2.0f, 2.0f), _br);
        }
        if (charging) {
            d2d_icons::DrawBolt(_rt, _d2dFactory, _br, bx + 11.0f, by + 2.5f, 11.0f, D2D1::ColorF(1, 1, 1, 1));
        }

        // Utility Dock Strip
        float uy = dockY + 59.0f;
        _br->SetColor(Argb(pal.divider));
        _rt->FillRectangle(D2D1::RectF(rx, uy, rx + kContentW, uy + 1.0f), _br);
        uy += 9.0f;

        drawToggle(CID_AUTOSTART_TOGGLE, rx, uy + 4.0f, _tAutoStart, !_autoStartBusy, false,
                   L"开机静默自启（部署至受管理员 ACL 保护的 runtime 目录，无 UAC 弹窗）");
        drawText(L"自启", _tfSmall, rx + 38.0f, uy, 34.0f, 26.0f, pal.textMuted);

        unsigned int stCol = _footerTone == 1 ? pal.accent : (_footerTone == 2 ? pal.amber : (_footerTone == 3 ? pal.crimson : pal.textMuted));
        drawText(_footerStatus, _tfSmall, rx + 72.0f, uy, kContentW - 166.0f, 26.0f, stCol, DWRITE_TEXT_ALIGNMENT_CENTER);

        auto drawUtilCircle = [&](ControlId id, float ix, const std::wstring& tip, auto drawIconFn) {
            registerHit(id, ix, uy, 26.0f, 26.0f, true, false, tip);
            _br->SetColor(Argb(_pressedId == id ? pal.pressTint : (_hoverId == id ? pal.segActiveTop : pal.well)));
            _rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ix + 13.0f, uy + 13.0f), 13.0f, 13.0f), _br);
            _br->SetColor(Argb(pal.wellBorder));
            _rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(ix + 13.0f, uy + 13.0f), 13.0f, 13.0f), _br, 0.85f);
            drawIconFn(ix + 6.5f, uy + 6.5f);
        };

        float qx = rx + kContentW - 26.0f;
        float tx = qx - 31.0f;
        float rfx = tx - 31.0f;
        drawUtilCircle(CID_REFRESH_BTN, rfx, L"重探全部硬件并刷新状态", [&](float ix, float iy) {
            d2d_icons::DrawRefresh(_rt, _d2dFactory, _br, _roundStroke, ix, iy, 13.0f, Argb(pal.textSecondary));
        });
        drawUtilCircle(CID_THEME_BTN, tx, _isDark ? L"切换到浅色外观" : L"切换到深色外观", [&](float ix, float iy) {
            if (_isDark) d2d_icons::DrawSun(_rt, _br, _roundStroke, ix - 0.5f, iy - 0.5f, 14.0f, Argb(pal.textSecondary));
            else d2d_icons::DrawMoon(_rt, _d2dFactory, _br, _roundStroke, ix, iy, 13.0f, Argb(pal.textSecondary));
        });
        drawUtilCircle(CID_EXIT_BTN, qx, L"退出控制中心", [&](float ix, float iy) {
            d2d_icons::DrawQuit(_rt, _br, _roundStroke, ix, iy, 13.0f, Argb(pal.textSecondary));
        });
    }

    // Crisp 1px top liquid-glass specular light bar
    {
        D2D1_GRADIENT_STOP hStops[3] = {
            { 0.0f, D2D1::ColorF(1, 1, 1, 0.0f) },
            { 0.5f, Argb(pal.topHighlight) },
            { 1.0f, D2D1::ColorF(1, 1, 1, 0.0f) }
        };
        ID2D1GradientStopCollection* hsc = nullptr;
        ID2D1LinearGradientBrush* hbr = nullptr;
        if (SUCCEEDED(_rt->CreateGradientStopCollection(hStops, 3, &hsc)) && hsc) {
            if (SUCCEEDED(_rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx + 12.0f, cy + 1.0f), D2D1::Point2F(cx + cw - 12.0f, cy + 1.0f)),
                    hsc, &hbr)) && hbr) {
                _rt->FillRectangle(D2D1::RectF(cx + 12.0f, cy + 0.8f, cx + cw - 12.0f, cy + 1.9f), hbr);
                hbr->Release();
            }
            hsc->Release();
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
                D2D1_ROUNDED_RECT ttRR = D2D1::RoundedRect(D2D1::RectF(ttx, tty, ttx + tw, tty + th), 6.0f, 6.0f);
                _br->SetColor(Argb(_isDark ? 0xEC161E2Eu : 0xEE182132u));
                _rt->FillRoundedRectangle(ttRR, _br);
                _br->SetColor(Argb(0x48FFFFFFu));
                _rt->DrawRoundedRectangle(ttRR, _br, 0.8f);
                drawText(hr.tooltip, _tfMicro, ttx + 6.0f, tty, tw - 12.0f, th, 0xFFF4F6FAu, DWRITE_TEXT_ALIGNMENT_CENTER);
                break;
            }
        }
    }

    if (chassisLayer) {
        _rt->PopLayer();
        chassisLayer->Release();
    }
    if (clipGeo) clipGeo->Release();

    // --- 3. Signature Prismatic Liquid Glass Refractive Rim (Outer Specular + Inner Thickness Bevel) ---
    {
        D2D1_ROUNDED_RECT rimOuter = D2D1::RoundedRect(
            D2D1::RectF(cx + 0.65f, cy + 0.65f, cx + cw - 0.65f, cy + ch - 0.65f),
            std::max(1.0f, cornerR - 0.5f), std::max(1.0f, cornerR - 0.5f));
        D2D1_GRADIENT_STOP rStops[5];
        if (_isDark) {
            rStops[0] = { 0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.58f * _winAlpha) };
            rStops[1] = { 0.22f, RgbColor(147, 218, 255, 0.34f * _winAlpha) };
            rStops[2] = { 0.54f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.11f * _winAlpha) };
            rStops[3] = { 0.82f, RgbColor(196, 181, 253, 0.30f * _winAlpha) };
            rStops[4] = { 1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.26f * _winAlpha) };
        } else {
            rStops[0] = { 0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f * _winAlpha) };
            rStops[1] = { 0.24f, RgbColor(186, 230, 253, 0.72f * _winAlpha) };
            rStops[2] = { 0.54f, RgbColor(148, 163, 184, 0.28f * _winAlpha) };
            rStops[3] = { 0.82f, RgbColor(199, 210, 254, 0.52f * _winAlpha) };
            rStops[4] = { 1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.82f * _winAlpha) };
        }
        ID2D1GradientStopCollection* rsc = nullptr;
        ID2D1LinearGradientBrush* rimBr = nullptr;
        if (SUCCEEDED(_rt->CreateGradientStopCollection(rStops, 5, &rsc)) && rsc) {
            if (SUCCEEDED(_rt->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + cw, cy + ch)),
                    rsc, &rimBr)) && rimBr) {
                _rt->DrawRoundedRectangle(rimOuter, rimBr, 1.3f);
                rimBr->Release();
            }
            rsc->Release();
        }
        // Subtle recessed inner refractive thickness stroke
        D2D1_ROUNDED_RECT rimInner = D2D1::RoundedRect(
            D2D1::RectF(cx + 1.9f, cy + 1.9f, cx + cw - 1.9f, cy + ch - 1.9f),
            std::max(1.0f, cornerR - 1.6f), std::max(1.0f, cornerR - 1.6f));
        _br->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, (_isDark ? 0.07f : 0.34f) * _winAlpha));
        _rt->DrawRoundedRectangle(rimInner, _br, 0.75f);
    }

    _rt->EndDraw();

    if (pushToWindow && !_offscreenMode)
        PresentWindow();
}

void D2dPanelApp::PresentWindow() {
    if (!_hwnd || !_surfaceBmp || !_dibBmp || !_dibBits) return;
    WICRect rc = { 0, 0, _surfPxW, _surfPxH };
    IWICBitmapLock* lk = nullptr;
    if (SUCCEEDED(_surfaceBmp->Lock(&rc, WICBitmapLockRead, &lk)) && lk) {
        UINT stride = 0, bufSz = 0;
        BYTE* src = nullptr;
        if (SUCCEEDED(lk->GetStride(&stride)) && SUCCEEDED(lk->GetDataPointer(&bufSz, &src)) && src) {
            UINT dstStride = (UINT)(_surfPxW * 4);
            if (stride == dstStride) {
                std::memcpy(_dibBits, src, (size_t)dstStride * (size_t)_surfPxH);
            } else {
                for (int row = 0; row < _surfPxH; row++)
                    std::memcpy((BYTE*)_dibBits + row * dstStride, src + row * stride, dstStride);
            }
        }
        lk->Release();
    }

    if (_useDwmAcrylic) {
        int marginPx = (int)std::lround(10.0f * _dpi / 96.0f);
        int slidePx = (int)std::lround(_slideY * _dpi / 96.0f);
        int left = _workAreaPx.right - _surfPxW - marginPx;
        int top  = _workAreaPx.bottom - _surfPxH - marginPx + slidePx;
        if (left < _workAreaPx.left) left = _workAreaPx.left;
        if (top < _workAreaPx.top) top = _workAreaPx.top;

        if (left != _lastWinLeft || top != _lastWinTop || _surfPxW != _lastWinW || _surfPxH != _lastWinH) {
            SetWindowPos(_hwnd, HWND_TOPMOST, left, top, _surfPxW, _surfPxH,
                         SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOREDRAW);
            _lastWinLeft = left; _lastWinTop = top;
            _lastWinW = _surfPxW; _lastWinH = _surfPxH;
        }

        HDC wdc = GetDC(_hwnd);
        HDC mem = CreateCompatibleDC(wdc);
        HGDIOBJ old = SelectObject(mem, _dibBmp);
        BitBlt(wdc, 0, 0, _surfPxW, _surfPxH, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteDC(mem);
        ReleaseDC(_hwnd, wdc);
        return;
    }

    // Legacy fallback: layered per-pixel alpha window
    HDC sc = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(sc);
    HGDIOBJ old = SelectObject(mem, _dibBmp);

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

    UpdateLayeredWindow(_hwnd, sc, &dstPt, &sz, mem, &srcPt, 0, &bf, ULW_ALPHA);

    SelectObject(mem, old);
    DeleteDC(mem);
    ReleaseDC(nullptr, sc);
}

// =============================================================================
// Interactive Workers & Message Loop
// =============================================================================

void D2dPanelApp::PostUi(std::function<void()> fn) {
    if (!_hwnd || !IsWindow(_hwnd)) return;
    if (_stopWorkersEvent.Valid() && WaitForSingleObject(_stopWorkersEvent.Get(), 0) == WAIT_OBJECT_0) return;
    {
        std::lock_guard<std::mutex> lk(_uiSyncLock);
        _uiCallbacks.push(std::move(fn));
    }
    PostMessageW(_hwnd, WM_APP_UI_CALLBACK, 0, 0);
}

void D2dPanelApp::SetStatus(const std::string& utf8Msg, int tone) {
    PostUi([this, utf8Msg, tone]() {
        _footerStatus = Utf8ToWide(utf8Msg);
        _footerTone = tone;
        LayoutAndPaint(true);
    });
}

void D2dPanelApp::NotifyDaemonSync() {
    SharedSnapshotShm cur = {};
    if (_shm.ReadCopy(cur)) {
        HWND dh = reinterpret_cast<HWND>((uintptr_t)cur.daemonHwnd);
        if (dh && IsWindow(dh)) PostMessageW(dh, WM_APP_SYNC_FROM_PANEL, 0, 0);
    }
}

void D2dPanelApp::StartWorkers() {
    _stopWorkersEvent.Reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    _mbQSignal.Reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    _mouseQSignal.Reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    _mbWorker = std::thread(&D2dPanelApp::MbWorkerLoop, this);
    _mouseWorker = std::thread(&D2dPanelApp::MouseWorkerLoop, this);
}

void D2dPanelApp::StopAndDrainWorkers() {
    if (!_stopWorkersEvent.Valid()) return;
    // Wait briefly so any queued hardware write (light/DPI/fan) finishes before exit!
    SetEvent(_stopWorkersEvent.Get());
    if (_mbQSignal.Valid()) SetEvent(_mbQSignal.Get());
    if (_mouseQSignal.Valid()) SetEvent(_mouseQSignal.Get());
    if (_mbWorker.joinable()) _mbWorker.join();
    if (_mouseWorker.joinable()) _mouseWorker.join();
}

void D2dPanelApp::MbWorkerLoop() {
    HANDLE waits[2] = { _stopWorkersEvent.Get(), _mbQSignal.Get() };
    while (true) {
        std::function<void()> action;
        bool hasLight = false;
        LightingRequest lReq;
        std::string lLabel;
        bool doRefresh = false, force = false;
        bool stopping = (WaitForSingleObject(_stopWorkersEvent.Get(), 0) == WAIT_OBJECT_0);

        {
            std::lock_guard<std::mutex> lk(_mbQMutex);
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

        if (!action && !hasLight && !doRefresh) {
            if (stopping) break;
            WaitForMultipleObjects(2, waits, FALSE, 250);
            continue;
        }

        if (action) {
            action();
        } else if (hasLight) {
            LightingApplyResult res = _hub.ApplyLighting(lReq);
            std::string sum = res.BuildStatusSummary(lLabel);
            int tone = res.AllSucceeded() ? 1 : (res.mbOk ? 2 : 3);
            if (!stopping) {
                SetStatus(sum, tone);
                SystemSnapshot mb = _hub.ReadMotherboardSnapshot(false);
                _shm.WriteMotherboard(mb, false);
                PostUi([this, mb]() {
                    _snap.isAdmin = mb.isAdmin;
                    _snap.motherboardRgb = mb.motherboardRgb;
                    _snap.fans = mb.fans;
                    _snap.ramRgb = mb.ramRgb;
                    SyncLiveSlidersFromState();
                    LayoutAndPaint(true);
                });
            }
        } else if (doRefresh) {
            SystemSnapshot mb = _hub.ReadMotherboardSnapshot(force);
            _shm.WriteMotherboard(mb, false);
            PostUi([this, mb]() {
                _snap.isAdmin = mb.isAdmin;
                _snap.motherboardRgb = mb.motherboardRgb;
                _snap.fans = mb.fans;
                _snap.ramRgb = mb.ramRgb;
                SyncLiveSlidersFromState();
                LayoutAndPaint(true);
            });
        }
    }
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
            std::string err;
            bool ok = _hub.SetMouseDpi(dpiVal, err);
            if (!stopping) {
                SetStatus(ok ? (std::to_string(dpiVal) + " DPI ✓") : err, ok ? 1 : 3);
                MouseSnapshot ms = _hub.ReadMouseSnapshot(false);
                _shm.WriteMouse(ms);
                NotifyDaemonSync();
                PostUi([this, ms]() {
                    _snap.mouse = ms;
                    SyncLiveSlidersFromState();
                    LayoutAndPaint(true);
                });
            }
        } else if (doRefresh) {
            MouseSnapshot ms = _hub.ReadMouseSnapshot(force);
            _shm.WriteMouse(ms);
            NotifyDaemonSync();
            PostUi([this, ms]() {
                _snap.mouse = ms;
                SyncLiveSlidersFromState();
                LayoutAndPaint(true);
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
            for (int i = 0; i < 5; i++) {
                if (_config.dpiPresets[i] == _snap.mouse.currentDpi) _selectedPresetSlot = i;
            }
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
            float topClip = (_useDwmAcrylic && !_offscreenMode) ? 0.0f : (kShadowPadT + _slideY);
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

void D2dPanelApp::SaveConfigQuiet() {
    std::string err;
    if (!_config.Save(err)) SetStatus(err, 2);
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
    SetStatus("切换风扇档位···", 0);
    AppConfig cfgCopy = _config;
    {
        std::lock_guard<std::mutex> lk(_mbQMutex);
        _mbQ.push([this, profId, label, cfgCopy]() {
            std::string err;
            bool ok = _hub.ApplyFanProfile(profId, cfgCopy.customChannels, err);
            SystemSnapshot mb = _hub.ReadMotherboardSnapshot(false);
            _shm.WriteMotherboard(mb, false);
            PostUi([this, ok, err, profId, label, mb]() {
                _snap.fans = mb.fans;
                if (ok) {
                    _config.fanProfile = profId;
                    SaveConfigQuiet();
                    _footerStatus = Utf8ToWide("风扇: " + label + " ✓");
                    _footerTone = 1;
                } else {
                    _footerStatus = Utf8ToWide(err.empty() ? "切换档位失败" : err);
                    _footerTone = 3;
                }
                LayoutAndPaint(true);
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
    SaveConfigQuiet();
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
    SaveConfigQuiet();
    std::string chName = _config.customChannels[idx].name;
    SetStatus("调速中···", 0);

    {
        std::lock_guard<std::mutex> lk(_mbQMutex);
        _mbQ.push([this, idx, pct, chName]() {
            std::string err;
            bool ok = _hub.SetSingleFanManual(idx, pct, err);
            SystemSnapshot mb = _hub.ReadMotherboardSnapshot(false);
            _shm.WriteMotherboard(mb, ok);
            PostUi([this, ok, err, pct, chName, mb]() {
                _snap.fans = mb.fans;
                _footerStatus = Utf8ToWide(ok ? (chName + " 定速 " + std::to_string(pct) + "% ✓") : err);
                _footerTone = ok ? 1 : 3;
                LayoutAndPaint(true);
            });
        });
    }
    SetEvent(_mbQSignal.Get());
}

void D2dPanelApp::CommitSingleFanCurve() {
    int idx = _selectedFanIndex;
    bool crit = SuperIoFanController::IsCriticalAutonomousOnlyChannel(idx);
    int sPct = std::max(25, std::min(90, _liveCurveStartPct));
    int sTmp = std::max(20, std::min(55, _liveCurveStartTemp));
    int fTmp = std::max(sTmp + 10, std::min(crit ? 80 : 85, _liveCurveFullTemp));
    _liveCurveFullTemp = fTmp;

    _config.fanProfile = "Custom";
    auto& ch = _config.customChannels[idx];
    ch.overrideEnabled = true;
    ch.customManual = false;
    ch.startPercent = sPct;
    ch.startTempC = sTmp;
    ch.fullTempC = fTmp;
    SaveConfigQuiet();
    std::string chName = ch.name;
    SetStatus("写入曲线···", 0);

    {
        std::lock_guard<std::mutex> lk(_mbQMutex);
        _mbQ.push([this, idx, sTmp, fTmp, sPct, chName]() {
            std::string err;
            bool ok = _hub.SetSingleFanCurve(idx, sTmp, fTmp, sPct, err);
            SystemSnapshot mb = _hub.ReadMotherboardSnapshot(false);
            _shm.WriteMotherboard(mb, false);
            PostUi([this, ok, err, chName, mb]() {
                _snap.fans = mb.fans;
                _footerStatus = Utf8ToWide(ok ? (chName + " 硬件曲线 ✓") : err);
                _footerTone = ok ? 1 : 3;
                LayoutAndPaint(true);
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
        LayoutAndPaint(true);
        return;
    }
    _focusedInput = CID_NONE;
    _config.lightsEnabled = true;
    _config.mbColorHex = norm;
    _hexEditText = norm;
    if (_config.mbMode == "Off") _config.mbMode = "Static";
    SaveConfigQuiet();
    LayoutAndPaint(true);
    DispatchLighting(false, norm + " ✓");
}

void D2dPanelApp::ApplyDpi(int dpi) {
    dpi = std::max(100, std::min(25600, ((dpi + 25) / 50) * 50));
    _pendingDpi = dpi;
    _dpiEditText = std::to_string(dpi);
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
        LayoutAndPaint(true);
        return;
    }
    _focusedInput = CID_NONE;
    v = ((v + 25) / 50) * 50;
    ApplyDpi(v);
    LayoutAndPaint(true);
}

void D2dPanelApp::ApplyReportRate(int hz) {
    _config.preferredReportRateHz = hz;
    SaveConfigQuiet();
    SetStatus("切换 " + std::to_string(hz) + " Hz···", 0);
    {
        std::lock_guard<std::mutex> lk(_mouseQMutex);
        _mouseQ.push([this, hz]() {
            std::string err;
            bool ok = _hub.SetMouseReportRateHz(hz, err);
            MouseSnapshot ms = _hub.ReadMouseSnapshot(false);
            _shm.WriteMouse(ms);
            NotifyDaemonSync();
            PostUi([this, ok, err, hz, ms]() {
                _snap.mouse = ms;
                _footerStatus = Utf8ToWide(ok ? (std::to_string(hz) + " Hz ✓") : err);
                _footerTone = ok ? 1 : 3;
                LayoutAndPaint(true);
            });
        });
    }
    SetEvent(_mouseQSignal.Get());
}

void D2dPanelApp::ApplyOnboardMode(bool onboard) {
    SetStatus(onboard ? "切换板载模式···" : "切换主机模式···", 0);
    {
        std::lock_guard<std::mutex> lk(_mouseQMutex);
        _mouseQ.push([this, onboard]() {
            std::string err;
            bool ok = _hub.SetMouseOnboardMode(onboard, err);
            MouseSnapshot ms = _hub.ReadMouseSnapshot(false);
            _shm.WriteMouse(ms);
            NotifyDaemonSync();
            PostUi([this, ok, err, onboard, ms]() {
                _snap.mouse = ms;
                _footerStatus = Utf8ToWide(ok ? (onboard ? "板载模式 ✓" : "主机模式 ✓") : err);
                _footerTone = ok ? 1 : 3;
                LayoutAndPaint(true);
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
    SetStatus("正在写入板载 S1···", 0);

    {
        std::lock_guard<std::mutex> lk(_mouseQMutex);
        _mouseQ.push([this, presets, defIdx, hz]() {
            std::string err;
            bool ok = _hub.WriteMouseOnboardSlot1(presets, defIdx, hz, err);
            MouseSnapshot ms = _hub.ReadMouseSnapshot(false);
            _shm.WriteMouse(ms);
            NotifyDaemonSync();
            PostUi([this, ok, err, ms]() {
                _snap.mouse = ms;
                _footerStatus = Utf8ToWide(ok ? "板载 S1 写入校验通过 ✓" : err);
                _footerTone = ok ? 1 : 3;
                LayoutAndPaint(true);
            });
        });
    }
    SetEvent(_mouseQSignal.Get());
}

void D2dPanelApp::UpdateSliderFromMouse(float dipX, bool commit) {
    float usable = std::max(10.0f, _dragTrackW - 16.0f);
    float ratio = ClampF((dipX - (_dragTrackX + 8.0f)) / usable, 0.0f, 1.0f);

    if (_draggingSlider == CID_LIGHT_BRI_SLIDER) {
        _liveBri = ((int)std::lround(ratio * 100.0f / 5.0f)) * 5;
        if (commit) {
            _config.mbBrightness = _liveBri;
            _config.lightsEnabled = _liveBri > 0;
            SaveConfigQuiet();
            DispatchLighting(false, "亮度 " + std::to_string(_liveBri) + "% ✓");
        }
    } else if (_draggingSlider == CID_LIGHT_SPD_SLIDER) {
        _liveSpd = 1 + (int)std::lround(ratio * 5.0f);
        if (commit) {
            _config.mbSpeed = _liveSpd;
            SaveConfigQuiet();
            DispatchLighting(false, "速度 L" + std::to_string(_liveSpd) + " ✓");
        }
    } else if (_draggingSlider == CID_DPI_SLIDER) {
        int raw = 400 + (int)std::lround(ratio * 6000.0f);
        _pendingDpi = ((raw + 25) / 50) * 50;
        _dpiEditText = std::to_string(_pendingDpi);
        if (commit) ApplyDpi(_pendingDpi);
    } else if (_draggingSlider == CID_FAN_MANUAL_SLIDER) {
        _liveFanManual = 25 + ((int)std::lround(ratio * 75.0f / 5.0f)) * 5;
        if (commit) CommitSingleFanManual();
    } else if (_draggingSlider == CID_FAN_CURVE_START_PCT) {
        _liveCurveStartPct = 25 + ((int)std::lround(ratio * 65.0f / 5.0f)) * 5;
        if (commit) CommitSingleFanCurve();
    } else if (_draggingSlider == CID_FAN_CURVE_START_TEMP) {
        _liveCurveStartTemp = 20 + (int)std::lround(ratio * 35.0f);
        if (commit) CommitSingleFanCurve();
    } else if (_draggingSlider == CID_FAN_CURVE_FULL_TEMP) {
        int maxFull = SuperIoFanController::IsCriticalAutonomousOnlyChannel(_selectedFanIndex) ? 80 : 85;
        _liveCurveFullTemp = 45 + (int)std::lround(ratio * (float)(maxFull - 45));
        if (commit) CommitSingleFanCurve();
    }
    LayoutAndPaint(true);
}

void D2dPanelApp::HandleClick(ControlId id) {
    if (id != CID_LIGHT_HEX_INPUT && id != CID_DPI_CUSTOM_INPUT)
        _focusedInput = CID_NONE;

    if (id == CID_LIGHT_MASTER_TOGGLE) {
        _config.lightsEnabled = !_config.lightsEnabled;
        SaveConfigQuiet();
        SetTimer(_hwnd, kTimerAnim, 16, nullptr);
        DispatchLighting(false, _config.lightsEnabled ? "灯光已开启 ✓" : "已一键关灯 ✓");
    } else if (id == CID_LIGHT_SAVE_FLASH) {
        DispatchLighting(true, "已写入主板闪存 ✓");
    } else if (id >= CID_LIGHT_MODE_0 && id <= CID_LIGHT_MODE_4) {
        int idx = id - CID_LIGHT_MODE_0;
        _config.lightsEnabled = true;
        _config.mbMode = kMbModeIds[idx];
        SaveConfigQuiet();
        SetTimer(_hwnd, kTimerAnim, 16, nullptr);
        DispatchLighting(false, std::string(kMbModeLabelsU8[idx]) + " ✓");
    } else if (id >= CID_LIGHT_SWATCH_0 && id <= CID_LIGHT_SWATCH_7) {
        int idx = id - CID_LIGHT_SWATCH_0;
        _config.lightsEnabled = true;
        _config.mbColorHex = kSwatchHexes[idx];
        _hexEditText = _config.mbColorHex;
        if (_config.mbMode == "Off") _config.mbMode = "Static";
        SaveConfigQuiet();
        SetTimer(_hwnd, kTimerAnim, 16, nullptr);
        DispatchLighting(false, std::string(kSwatchNamesU8[idx]) + " ✓");
    } else if (id == CID_LIGHT_HEX_INPUT) {
        _focusedInput = CID_LIGHT_HEX_INPUT;
        _hexEditText = _config.mbColorHex;
        _caretVisible = true;
        SetTimer(_hwnd, kTimerCaret, 530, nullptr);
    } else if (id == CID_LIGHT_HEX_APPLY) {
        ApplyTypedHex();
    } else if (id == CID_RAM_SYNC_BTN) {
        _config.syncRamWithMotherboard = !_config.syncRamWithMotherboard;
        SaveConfigQuiet();
        DispatchLighting(false, _config.syncRamWithMotherboard ? "内存已同步主板 ✓" : "内存独立调色");
    } else if (id == CID_RAM_ENABLE_TOGGLE) {
        _config.ramEnabled = !_config.ramEnabled;
        SaveConfigQuiet();
        SetTimer(_hwnd, kTimerAnim, 16, nullptr);
        DispatchLighting(false, _config.ramEnabled ? "内存灯已开 ✓" : "内存灯已关 ✓");
    } else if (id >= CID_RAM_SWATCH_0 && id <= CID_RAM_SWATCH_7) {
        int idx = id - CID_RAM_SWATCH_0;
        _config.ramEnabled = true;
        _config.ramColorHex = kSwatchHexes[idx];
        _config.ramMode = "Static";
        SaveConfigQuiet();
        DispatchLighting(false, "内存: " + std::string(kSwatchNamesU8[idx]) + " ✓");
    } else if (id == CID_ADMIN_ELEVATE) {
        _closeRequestedByElevate = true;
        BeginCloseAnimation();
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
            _liveCurveStartTemp = live ? std::max(20, std::min(55, live->startTempC)) : ch.startTempC;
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
        SaveConfigQuiet();
        ApplyDpi(_config.dpiPresets[slot]);
    } else if (id == CID_DPI_CUSTOM_INPUT) {
        _focusedInput = CID_DPI_CUSTOM_INPUT;
        _dpiEditText = std::to_string(_pendingDpi);
        _caretVisible = true;
        SetTimer(_hwnd, kTimerCaret, 530, nullptr);
    } else if (id == CID_DPI_CUSTOM_APPLY) {
        ApplyTypedDpi();
    } else if (id == CID_DPI_CUSTOM_SAVE) {
        int v = std::atoi(_dpiEditText.c_str());
        if (v < 100 || v > 25600) {
            _footerStatus = L"DPI 范围 100–25600";
            _footerTone = 3;
        } else {
            v = ((v + 25) / 50) * 50;
            _config.dpiPresets[_selectedPresetSlot] = v;
            SaveConfigQuiet();
            _footerStatus = L"档位 #" + std::to_wstring(_selectedPresetSlot + 1) + L" → " + std::to_wstring(v);
            _footerTone = 1;
            ApplyDpi(v);
        }
    } else if (id == CID_AUTOSTART_TOGGLE) {
        if (!_autoStartBusy) {
            bool target = !_autoStartChecked;
            _autoStartBusy = true;
            _autoStartChecked = target;
            SetTimer(_hwnd, kTimerAnim, 16, nullptr);
            _footerStatus = target ? L"正在配置受保护自启···" : L"正在移除自启任务···";
            _footerTone = 0;
            {
                std::lock_guard<std::mutex> lk(_mbQMutex);
                _mbQ.push([this, target]() {
                    std::string err;
                    bool ok = SetAutoStart(target, err);
                    PostUi([this, ok, target, err]() {
                        _autoStartBusy = false;
                        if (ok) {
                            _footerStatus = target ? L"已开启开机自启 ✓" : L"已关闭开机自启";
                            _footerTone = 1;
                        } else {
                            _autoStartChecked = !target;
                            SetTimer(_hwnd, kTimerAnim, 16, nullptr);
                            _footerStatus = Utf8ToWide(err.empty() ? "需管理员权限" : err);
                            _footerTone = 3;
                        }
                        LayoutAndPaint(true);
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
        SaveConfigQuiet();
        if (_useDwmAcrylic) ApplyDwmBackdrop();
    } else if (id == CID_EXIT_BTN) {
        _closeRequestedByExit = true;
        BeginCloseAnimation();
        return;
    }

    LayoutAndPaint(true);
}

void D2dPanelApp::HandleKeyDown(WPARAM vk) {
    if (vk == VK_ESCAPE) {
        if (_focusedInput != CID_NONE) { _focusedInput = CID_NONE; LayoutAndPaint(true); }
        else if (_confirmFlashVisible) { _confirmFlashVisible = false; LayoutAndPaint(true); }
        else if (_fanDrawerOpen) { _fanDrawerOpen = false; LayoutAndPaint(true); }
        else BeginCloseAnimation();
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
            LayoutAndPaint(true);
        } else if (_focusedInput == CID_DPI_CUSTOM_INPUT && !_dpiEditText.empty()) {
            _dpiEditText.pop_back();
            LayoutAndPaint(true);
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
                    LayoutAndPaint(true);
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
            LayoutAndPaint(true);
        }
    } else if (_focusedInput == CID_DPI_CUSTOM_INPUT) {
        if (ch >= L'0' && ch <= L'9' && _dpiEditText.size() < 5) {
            _dpiEditText.push_back((char)ch);
            LayoutAndPaint(true);
        }
    }
}

void D2dPanelApp::BeginCloseAnimation() {
    if (_closing) return;
    _closing = true;
    _animStartTick = GetTickCount64();
    if (auto* raw = _shm.Raw()) raw->lastPanelClosedTick = _animStartTick;
    SetTimer(_hwnd, kTimerAnim, 16, nullptr);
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
            if (_useDwmAcrylic && _dibBmp && _surfPxW > 0 && _surfPxH > 0) {
                HDC mem = CreateCompatibleDC(hdc);
                HGDIOBJ old = SelectObject(mem, _dibBmp);
                BitBlt(hdc, 0, 0, _surfPxW, _surfPxH, mem, 0, 0, SRCCOPY);
                SelectObject(mem, old);
                DeleteDC(mem);
            }
            EndPaint(hw, &ps);
            return 0;
        }

        case WM_APP_UI_CALLBACK: {
            std::queue<std::function<void()>> batch;
            {
                std::lock_guard<std::mutex> lk(_uiSyncLock);
                std::swap(batch, _uiCallbacks);
            }
            while (!batch.empty()) { batch.front()(); batch.pop(); }
            return 0;
        }

        case WM_APP_CLOSE_PANEL:
            BeginCloseAnimation();
            return 0;

        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && !_closing && (GetTickCount64() - _openedTick) > 150) {
                BeginCloseAnimation();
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
                _hoverId = nid;
                _tooltipShown = false;
                _hoverStartTick = GetTickCount64();
                KillTimer(_hwnd, kTimerHoverTip);
                if (nid != CID_NONE && !hr.tooltip.empty()) SetTimer(_hwnd, kTimerHoverTip, 450, nullptr);
                LayoutAndPaint(true);
            }
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, _hwnd, 0 };
            TrackMouseEvent(&tme);
            return 0;
        }

        case WM_MOUSELEAVE:
            if (_hoverId != CID_NONE || _tooltipShown) {
                _hoverId = CID_NONE;
                _tooltipShown = false;
                KillTimer(_hwnd, kTimerHoverTip);
                LayoutAndPaint(true);
            }
            return 0;

        case WM_SETCURSOR:
            if (LOWORD(lp) == HTCLIENT) {
                if (_hoverId == CID_LIGHT_HEX_INPUT || _hoverId == CID_DPI_CUSTOM_INPUT)
                    SetCursor(LoadCursorW(nullptr, IDC_IBEAM));
                else if (_hoverId != CID_NONE)
                    SetCursor(LoadCursorW(nullptr, IDC_HAND));
                else
                    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                return TRUE;
            }
            break;

        case WM_LBUTTONDOWN: {
            float dx = GET_X_LPARAM(lp) * 96.0f / _dpi;
            float dy = GET_Y_LPARAM(lp) * 96.0f / _dpi;
            HitRect hr;
            ControlId id = HitTest(dx, dy, &hr);
            _tooltipShown = false;
            KillTimer(_hwnd, kTimerHoverTip);
            if (id != CID_NONE && hr.enabled) {
                _pressedId = id;
                SetCapture(_hwnd);
                bool isSlider = (id == CID_LIGHT_BRI_SLIDER || id == CID_LIGHT_SPD_SLIDER ||
                                 id == CID_DPI_SLIDER || id == CID_FAN_MANUAL_SLIDER ||
                                 id == CID_FAN_CURVE_START_PCT || id == CID_FAN_CURVE_START_TEMP ||
                                 id == CID_FAN_CURVE_FULL_TEMP);
                if (isSlider) {
                    _draggingSlider = id;
                    _dragTrackX = hr.x;
                    _dragTrackW = hr.w;
                    UpdateSliderFromMouse(dx, false);
                } else {
                    LayoutAndPaint(true);
                }
            } else if (_focusedInput != CID_NONE) {
                _focusedInput = CID_NONE;
                LayoutAndPaint(true);
            }
            return 0;
        }

        case WM_LBUTTONUP: {
            float dx = GET_X_LPARAM(lp) * 96.0f / _dpi;
            float dy = GET_Y_LPARAM(lp) * 96.0f / _dpi;
            if (GetCapture() == _hwnd) ReleaseCapture();
            if (_draggingSlider != CID_NONE) {
                UpdateSliderFromMouse(dx, true);
                _draggingSlider = CID_NONE;
                _pressedId = CID_NONE;
                LayoutAndPaint(true);
                return 0;
            }
            ControlId wasPressed = _pressedId;
            _pressedId = CID_NONE;
            HitRect hr;
            ControlId upId = HitTest(dx, dy, &hr);
            if (wasPressed != CID_NONE && upId == wasPressed && hr.enabled) {
                HandleClick(upId);
            } else {
                LayoutAndPaint(true);
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            int delta = GET_WHEEL_DELTA_WPARAM(wp);
            float maxScroll = std::max(0.0f, _contentUpperHeight - _viewportUpperHeight);
            if (maxScroll > 0.5f) {
                _scrollOffset = ClampF(_scrollOffset - (delta / 120.0f) * 34.0f, 0.0f, maxScroll);
                LayoutAndPaint(true);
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
                ULONGLONG dt = GetTickCount64() - _animStartTick;
                bool keepAnimating = false;
                if (_closing) {
                    float t = ClampF((float)dt / 105.0f, 0.0f, 1.0f);
                    float e = EaseInCubic(t);
                    _winAlpha = 1.0f - e;
                    _slideY = 6.0f * e;
                    if (t >= 1.0f) {
                        KillTimer(_hwnd, kTimerAnim);
                        DestroyWindow(_hwnd);
                        return 0;
                    }
                    keepAnimating = true;
                } else {
                    float t = ClampF((float)dt / 155.0f, 0.0f, 1.0f);
                    float e = EaseOutCubic(t);
                    _winAlpha = e;
                    _slideY = 8.0f * (1.0f - e);
                    if (t < 1.0f) keepAnimating = true;
                }

                auto stepToggle = [&](float& cur, bool tgt) {
                    float goal = tgt ? 1.0f : 0.0f;
                    if (std::fabs(cur - goal) > 0.01f) {
                        cur += (goal - cur) * 0.34f;
                        if (std::fabs(cur - goal) <= 0.02f) cur = goal;
                        keepAnimating = true;
                    }
                };
                stepToggle(_tMasterLight, _config.lightsEnabled);
                stepToggle(_tRamEnable, _config.ramEnabled);
                stepToggle(_tAutoStart, _autoStartChecked);

                if (!keepAnimating) KillTimer(_hwnd, kTimerAnim);
                LayoutAndPaint(true);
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
                    LayoutAndPaint(true);
                } else {
                    KillTimer(_hwnd, kTimerCaret);
                }
                return 0;
            }
            if (wp == kTimerHoverTip) {
                KillTimer(_hwnd, kTimerHoverTip);
                if (_hoverId != CID_NONE) {
                    _tooltipShown = true;
                    LayoutAndPaint(true);
                }
                return 0;
            }
            break;
        }

        case WM_DESTROY:
            KillTimer(hw, kTimerAnim);
            KillTimer(hw, kTimerMbPoll);
            KillTimer(hw, kTimerMousePoll);
            KillTimer(hw, kTimerCaret);
            KillTimer(hw, kTimerHoverTip);
            _hwnd = nullptr;
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

int D2dPanelApp::RunInteractive() {
    UniqueHandle panelMtx(CreateMutexW(nullptr, TRUE, L"Local\\CheCore_Panel_Mutex"));
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    _offscreenMode = false;
    _shm.OpenOrCreate(false);
    _shm.ReadIntoSnapshot(_snap);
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
        0, 0, 100, 100, nullptr, nullptr, wc.hInstance, this);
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

    if (auto* raw = _shm.Raw()) raw->panelHwnd = (uint64_t)(uintptr_t)_hwnd;

    // Paint Frame 1 immediately from shared-memory cache (<20ms perceived latency!)
    _winAlpha = 0.01f;
    _slideY = 8.0f;
    _openedTick = GetTickCount64();
    _animStartTick = _openedTick;
    LayoutAndPaint(true);
    ShowWindow(_hwnd, SW_SHOW);
    SetForegroundWindow(_hwnd);
    SetTimer(_hwnd, kTimerAnim, 16, nullptr);

    // Start isolated Mouse + Motherboard workers for live refresh + async auto-start check
    StartWorkers();
    _mbRefreshPending = true;
    SetEvent(_mbQSignal.Get());
    _mouseRefreshPending = true;
    SetEvent(_mouseQSignal.Get());

    {
        std::lock_guard<std::mutex> lk(_mbQMutex);
        _mbQ.push([this]() {
            bool en = IsAutoStartEnabled();
            PostUi([this, en]() {
                _autoStartChecked = en;
                _tAutoStart = en ? 1.0f : 0.0f;
                LayoutAndPaint(true);
            });
        });
    }
    SetEvent(_mbQSignal.Get());

    SetTimer(_hwnd, kTimerMbPoll, (UINT)(std::max(2, std::min(5, _config.pollIntervalSeconds)) * 1000), nullptr);
    SetTimer(_hwnd, kTimerMousePoll, 15000, nullptr);

    MSG msg = {};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (auto* raw = _shm.Raw()) {
        raw->panelHwnd = 0;
        raw->lastPanelClosedTick = GetTickCount64();
    }

    // Drain any in-flight hardware write before exit so quick clicks are never lost!
    StopAndDrainWorkers();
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
    app._winAlpha = 1.0f;
    app._slideY = 0.0f;
    app._tMasterLight = app._config.lightsEnabled ? 1.0f : 0.0f;
    app._tRamEnable = app._config.ramEnabled ? 1.0f : 0.0f;
    app._tAutoStart = 0.0f;

    if (expandedDrawers) {
        app._fanDrawerOpen = true;
        app._selectedFanIndex = 0;
        app._dpiFineTuneOpen = true;
    }

    if (!app.InitGraphics()) return false;
    app.LayoutAndPaint(false);
    if (!app._surfaceBmp || !app._wicFactory) return false;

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
        if (SUCCEEDED(frame->WriteSource(app._surfaceBmp, nullptr)) &&
            SUCCEEDED(frame->Commit()) &&
            SUCCEEDED(enc->Commit())) {
            ok = true;
        }
    }
    if (frame) frame->Release();
    if (enc) enc->Release();
    if (stream) stream->Release();
    return ok;
}

} // namespace checore
