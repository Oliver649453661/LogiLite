#pragma once

#include "hardware_hub.hpp"
#include "types.hpp"
#include "util.hpp"
#include <windows.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

struct ID2D1Factory;
struct ID2D1RenderTarget;
struct ID2D1SolidColorBrush;
struct ID2D1Bitmap;
struct ID2D1BitmapBrush;
struct ID2D1StrokeStyle;
struct IDWriteFactory;
struct IDWriteTextFormat;
struct IWICImagingFactory;
struct IWICBitmap;

namespace checore {

class D2dPanelApp {
public:
    D2dPanelApp(DWORD ownerPid, int anchorX, int anchorY);
    ~D2dPanelApp();

    // Runs interactive layered Direct2D flyout until dismissed; returns exit code
    int RunInteractive();

    // Renders offscreen HiDPI PNG preview (identical pipeline to live window!)
    static bool RenderPreviewToPng(const std::wstring& pngPath, const std::string& forceTheme,
                                   bool expandedDrawers, double dpi = 144.0);

private:
    enum ControlId : int {
        CID_NONE = 0,
        CID_LIGHT_MASTER_TOGGLE,
        CID_LIGHT_SAVE_FLASH,
        CID_LIGHT_MODE_0, CID_LIGHT_MODE_1, CID_LIGHT_MODE_2, CID_LIGHT_MODE_3, CID_LIGHT_MODE_4,
        CID_LIGHT_SWATCH_0, CID_LIGHT_SWATCH_1, CID_LIGHT_SWATCH_2, CID_LIGHT_SWATCH_3,
        CID_LIGHT_SWATCH_4, CID_LIGHT_SWATCH_5, CID_LIGHT_SWATCH_6, CID_LIGHT_SWATCH_7,
        CID_LIGHT_HEX_INPUT,
        CID_LIGHT_HEX_APPLY,
        CID_LIGHT_BRI_SLIDER,
        CID_LIGHT_SPD_SLIDER,
        CID_RAM_SYNC_BTN,
        CID_RAM_ENABLE_TOGGLE,
        CID_RAM_SWATCH_0, CID_RAM_SWATCH_1, CID_RAM_SWATCH_2, CID_RAM_SWATCH_3,
        CID_RAM_SWATCH_4, CID_RAM_SWATCH_5, CID_RAM_SWATCH_6, CID_RAM_SWATCH_7,
        CID_ADMIN_ELEVATE,
        CID_FAN_ALL_TOGGLE,
        CID_FAN_PROFILE_0, CID_FAN_PROFILE_1, CID_FAN_PROFILE_2, CID_FAN_PROFILE_3, CID_FAN_PROFILE_4,
        CID_FAN_TILE_0, CID_FAN_TILE_1, CID_FAN_TILE_2, CID_FAN_TILE_3, CID_FAN_TILE_4, CID_FAN_TILE_5,
        CID_FAN_DRAWER_AUTO,
        CID_FAN_DRAWER_MANUAL,
        CID_FAN_DRAWER_CLOSE,
        CID_FAN_MANUAL_SLIDER,
        CID_FAN_CURVE_START_PCT,
        CID_FAN_CURVE_START_TEMP,
        CID_FAN_CURVE_FULL_TEMP,
        CID_RATE_0, CID_RATE_1, CID_RATE_2, CID_RATE_3,
        CID_ONBOARD_MODE,
        CID_HOST_MODE,
        CID_FLASH_SLOT1,
        CID_CONFIRM_NO,
        CID_CONFIRM_YES,
        CID_DPI_SLIDER,
        CID_DPI_FINETUNE_TOGGLE,
        CID_DPI_PRESET_0, CID_DPI_PRESET_1, CID_DPI_PRESET_2, CID_DPI_PRESET_3, CID_DPI_PRESET_4,
        CID_DPI_CUSTOM_INPUT,
        CID_DPI_CUSTOM_APPLY,
        CID_DPI_CUSTOM_SAVE,
        CID_AUTOSTART_TOGGLE,
        CID_REFRESH_BTN,
        CID_THEME_BTN,
        CID_EXIT_BTN
    };

    struct HitRect {
        ControlId id = CID_NONE;
        float x = 0, y = 0, w = 0, h = 0;
        bool enabled = true;
        bool inScrollArea = true;
        std::wstring tooltip;
    };

    struct Palette {
        unsigned int chassisTop, chassisBot, dockSurface, well, wellBorder, wellTopGleam;
        unsigned int segActiveTop, segActiveBot, segActiveBorder;
        unsigned int outerBorder, topHighlight, divider, hoverTint, pressTint;
        unsigned int textPrimary, textSecondary, textMuted;
        unsigned int accent, accentBright, accentTint, accentBorder;
        unsigned int trackRail, thumbFill, thumbRim;
        unsigned int emerald, amber, crimson;
        float shadowAlpha;
    };

    DWORD _ownerPid = 0;
    int _anchorX = 0;
    int _anchorY = 0;
    bool _offscreenMode = false;

    AppConfig _config;
    SystemSnapshot _snap;
    SnapshotShmClient _shm;
    HardwareHub _hub;

    bool _isDark = true;
    bool _autoStartChecked = false;
    bool _autoStartBusy = false;
    bool _showAllFans = false;
    bool _fanDrawerOpen = false;
    int _selectedFanIndex = 0;
    bool _dpiFineTuneOpen = false;
    bool _confirmFlashVisible = false;
    int _selectedPresetSlot = 4;
    int _pendingDpi = 4800;

    // Live interactive slider drag state
    ControlId _draggingSlider = CID_NONE;
    float _dragTrackX = 0;
    float _dragTrackW = 0;
    int _liveBri = 85;
    int _liveSpd = 4;
    int _liveFanManual = 50;
    int _liveCurveStartPct = 30;
    int _liveCurveStartTemp = 25;
    int _liveCurveFullTemp = 72;

    // In-canvas themed text input state (#HEX and Custom DPI)
    ControlId _focusedInput = CID_NONE;
    std::string _hexEditText;
    std::string _dpiEditText;
    bool _caretVisible = true;

    // Footer status message
    std::wstring _footerStatus = L"零驱动就绪";
    int _footerTone = 0; // 0=muted, 1=accent, 2=amber, 3=crimson

    // Hover / Press / Tooltip / Scroll
    ControlId _hoverId = CID_NONE;
    ControlId _pressedId = CID_NONE;
    ULONGLONG _hoverStartTick = 0;
    bool _tooltipShown = false;
    std::vector<HitRect> _hits;
    float _scrollOffset = 0.0f;
    float _contentUpperHeight = 0.0f;
    float _viewportUpperHeight = 0.0f;

    // Animation
    ULONGLONG _openedTick = 0;
    ULONGLONG _animStartTick = 0;
    bool _closing = false;
    bool _closeRequestedByExit = false;
    bool _closeRequestedByElevate = false;
    float _winAlpha = 1.0f;
    float _slideY = 0.0f;
    float _tMasterLight = 1.0f;
    float _tRamEnable = 1.0f;
    float _tAutoStart = 0.0f;

    // Geometry & DPI
    HWND _hwnd = nullptr;
    bool _useDwmAcrylic = false;
    float _dpi = 144.0f;
    float _winWidthDip = 428.0f;
    float _winHeightDip = 756.0f;
    RECT _workAreaPx = {};
    int _lastWinLeft = -99999;
    int _lastWinTop = -99999;
    int _lastWinW = 0;
    int _lastWinH = 0;

    // Dynamic Direct2D / DirectWrite / WIC resources (loaded ONLY in panel/preview!)
    bool _comOwned = false;
    ID2D1Factory* _d2dFactory = nullptr;
    IDWriteFactory* _dwriteFactory = nullptr;
    IWICImagingFactory* _wicFactory = nullptr;
    ID2D1StrokeStyle* _roundStroke = nullptr;

    IDWriteTextFormat* _tfTitle = nullptr;
    IDWriteTextFormat* _tfBody = nullptr;
    IDWriteTextFormat* _tfSmall = nullptr;
    IDWriteTextFormat* _tfMicro = nullptr;
    IDWriteTextFormat* _tfMonoLg = nullptr;
    IDWriteTextFormat* _tfMonoMd = nullptr;
    IDWriteTextFormat* _tfMonoSm = nullptr;
    IDWriteTextFormat* _tfMonoXs = nullptr;

    IWICBitmap* _surfaceBmp = nullptr;
    ID2D1RenderTarget* _rt = nullptr;
    ID2D1SolidColorBrush* _br = nullptr;
    ID2D1Bitmap* _noiseBmp = nullptr;
    ID2D1BitmapBrush* _noiseBrush = nullptr;
    HBITMAP _dibBmp = nullptr;
    void* _dibBits = nullptr;
    int _surfPxW = 0;
    int _surfPxH = 0;

    // Dual serialized hardware workers inside --panel
    UniqueHandle _stopWorkersEvent;
    std::mutex _mbQMutex;
    std::queue<std::function<void()>> _mbQ;
    UniqueHandle _mbQSignal;
    bool _hasCoalescedLight = false;
    LightingRequest _coalescedLightReq;
    std::string _coalescedLightLabel;
    std::atomic<bool> _mbRefreshPending{ false };
    std::atomic<bool> _mbForceRescan{ false };
    std::thread _mbWorker;

    std::mutex _mouseQMutex;
    std::queue<std::function<void()>> _mouseQ;
    UniqueHandle _mouseQSignal;
    bool _hasCoalescedDpi = false;
    int _coalescedDpiVal = 0;
    std::atomic<bool> _mouseRefreshPending{ false };
    std::atomic<bool> _mouseForceRescan{ false };
    std::thread _mouseWorker;

    std::mutex _uiSyncLock;
    std::queue<std::function<void()>> _uiCallbacks;

    // Initialization & Teardown
    bool InitGraphics();
    void ShutdownGraphics();
    bool EnsureSurface(int pxW, int pxH);
    void StartWorkers();
    void StopAndDrainWorkers();
    void MbWorkerLoop();
    void MouseWorkerLoop();

    void PostUi(std::function<void()> fn);
    void SetStatus(const std::string& utf8Msg, int tone);
    void NotifyDaemonSync();

    // Layout & Rendering
    Palette GetPalette() const;
    bool ApplyDwmBackdrop();
    void EnsureFrostNoiseBrush();
    float ComputeUpperContentHeight() const;
    float ComputeDesiredWindowHeight() const;
    void LayoutAndPaint(bool pushToWindow);
    void PresentWindow();
    void BeginCloseAnimation();

    // Input handling
    static LRESULT CALLBACK WndProcThunk(HWND hw, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(HWND hw, UINT msg, WPARAM wp, LPARAM lp);
    ControlId HitTest(float dipX, float dipY, HitRect* outRect = nullptr) const;
    void HandleClick(ControlId id);
    void UpdateSliderFromMouse(float dipX, bool commit);
    void HandleKeyDown(WPARAM vk);
    void HandleChar(wchar_t ch);

    // Hardware dispatches
    void SaveConfigQuiet();
    void DispatchLighting(bool saveFlash, const std::string& okLabel);
    void DispatchFanProfile(const std::string& profId, const std::string& label);
    void CommitSingleFanManual();
    void CommitSingleFanCurve();
    void SetSelectedFanMode(bool manual);
    void ApplyTypedHex();
    void ApplyDpi(int dpi);
    void ApplyTypedDpi();
    void ApplyReportRate(int hz);
    void ApplyOnboardMode(bool onboard);
    void ExecuteFlashSlot1();
    void SyncLiveSlidersFromState();
};

} // namespace checore
