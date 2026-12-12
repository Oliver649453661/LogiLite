#pragma once

#include <windows.h>
#include <algorithm>
#include <cstdint>

namespace checore::panel {

enum class Page { Mouse, Cooling, Lighting };

inline constexpr float kShadowPadL = 18, kShadowPadR = 18, kShadowPadT = 16, kShadowPadB = 20;
inline constexpr float kChassisW = 408, kPadX = 18, kContentW = kChassisW - kPadX * 2;
inline constexpr float kHeaderH = 94, kViewportH = 450, kFooterH = 48;
inline constexpr float kSliderInset = 9;
inline constexpr float kHeroTop = 16, kHeroH = 112;
inline constexpr float kFineH = 52, kConfirmH = 64, kFanStep = 90, kRamEditH = 78;
inline constexpr float kPresetY = 234, kRateY = 318, kOnboardY = 372;
inline constexpr float kFanListY = 262, kRamY = 354;

inline constexpr UINT_PTR kTimerAnim = 201, kTimerMbPoll = 202, kTimerMousePoll = 203, kTimerCaret = 204,
                          kTimerHoverTip = 205, kTimerIdleTrim = 206, kTimerDeepHibernate = 207;
inline constexpr UINT WM_APP_UI_CALLBACK = WM_APP + 50, WM_APP_PAINT_PANEL = WM_APP + 51;

inline constexpr const char* kSwatchHexes[] = {"#DCEEFF", "#FFFFFF", "#38BDF8", "#2563EB",
                                               "#22C55E", "#F59E0B", "#EF4444", "#A855F7"};
inline constexpr const char* kSwatchNamesU8[] = {"冰蓝",   "纯白", "天蓝",   "钴蓝",
                                                 "翡翠绿", "琥珀", "珊瑚红", "紫罗兰"};
inline constexpr const char* kMbModeIds[] = {"Static", "Pulse", "ColorCycle", "Wave", "Flash"};
inline constexpr const wchar_t* kMbModeLabelsW[] = {L"常亮", L"呼吸", L"循环", L"波浪", L"闪烁"};
inline constexpr const char* kFanProfIds[] = {"Bios", "Silent", "Standard", "Turbo", "Full"};
inline constexpr const wchar_t* kFanProfLabelsW[] = {L"BIOS", L"静音", L"标准", L"性能", L"满速"};
inline constexpr int kRateVals[] = {125, 250, 500, 1000};

inline constexpr float ClampF(float v, float lo, float hi) {
    return std::clamp(v, lo, hi);
}

// One coordinate system for paint, hit testing, scroll clipping and keyboard focus.
struct Layout {
    float left, top, bottom, right;
    float bodyHeight;
    float viewHeight;
    float radius;
    float ViewTop() const { return top + kHeaderH; }
    float FooterY() const { return ViewTop() + viewHeight; }
    float Width() const { return left + kChassisW + right; }
    float Height() const { return FooterY() + kFooterH + bottom; }
    float MaxScroll() const { return std::max(0.0f, bodyHeight - viewHeight); }
};

using Color = uint32_t;
struct Palette {
    Color backdrop, chassis, border, divider, tile, rail, field, hover, press;
    Color ink, secondary, muted, disabled;
    Color accent, onAccent, tint, outline, amber, error;
    Color heroStart, heroEnd, heroLine, heroGlow;
};
inline constexpr Palette kDark{0xFF0A0D11, 0xF412161C, 0x24FFFFFF, 0x19FFFFFF, 0xFF1D232B, 0xFF353E48,
                               0xFF0E1218, 0x12FFFFFF, 0x20FFFFFF, 0xFFF3F6FA, 0xFFB7C2CF, 0xFF94A1B1,
                               0xFF6A7685, 0xFF61ECC6, 0xFF092D25, 0xFF173B35, 0xFF378E79, 0xFFFFCA7A,
                               0xFFFF8290, 0xFF1B2930, 0xFF173634, 0x5057C5AD, 0xFF47F7C7};
inline constexpr Palette kLight{0xFFE2E8ED, 0xF8FAFCFD, 0x220F2437, 0x1A18344B, 0xFFEEF2F5, 0xFFD8DFE5,
                                0xFFFFFFFF, 0x0D102C45, 0x18102C45, 0xFF112032, 0xFF425467, 0xFF5C6F80,
                                0xFF8995A0, 0xFF00735E, 0xFFFFFFFF, 0xFFD6F6EB, 0xFF51B499, 0xFF935100,
                                0xFFBD2846, 0xFFE6F4F2, 0xFFC2EEE0, 0x40038375, 0xFF18C098};

} // namespace checore::panel
