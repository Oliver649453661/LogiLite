#include "tray_icon.hpp"
#include "util.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace checore {

namespace {

struct RGBA {
    float r, g, b, a;
};

static inline float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

static inline float SdRoundBox(float px, float py, float x, float y, float w, float h, float r) {
    float cx = x + w * 0.5f;
    float cy = y + h * 0.5f;
    float bx = w * 0.5f - r;
    float by = h * 0.5f - r;
    float qx = std::fabs(px - cx) - bx;
    float qy = std::fabs(py - cy) - by;
    float ox = std::max(qx, 0.0f);
    float oy = std::max(qy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
}

static inline float SdSegment(float px, float py, float ax, float ay, float bx, float by) {
    float pax = px - ax, pay = py - ay;
    float bax = bx - ax, bay = by - ay;
    float denom = bax * bax + bay * bay;
    float h = denom > 1e-6f ? Clamp01((pax * bax + pay * bay) / denom) : 0.0f;
    float dx = pax - bax * h;
    float dy = pay - bay * h;
    return std::sqrt(dx * dx + dy * dy);
}

static inline float SdPolygon(float px, float py, const float (*pts)[2], int n) {
    float d2 = 1e9f;
    bool inside = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        float xi = pts[i][0], yi = pts[i][1];
        float xj = pts[j][0], yj = pts[j][1];
        float seg = SdSegment(px, py, xi, yi, xj, yj);
        d2 = std::min(d2, seg);
        bool cond = ((yi > py) != (yj > py)) &&
                    (px < (xj - xi) * (py - yi) / ((yj - yi) != 0.0f ? (yj - yi) : 1e-6f) + xi);
        if (cond) inside = !inside;
    }
    return inside ? -d2 : d2;
}

static inline RGBA BlendOver(RGBA dst, RGBA src) {
    float sa = src.a;
    float outA = sa + dst.a * (1.0f - sa);
    if (outA <= 1e-6f) return { 0, 0, 0, 0 };
    return {
        (src.r * sa + dst.r * dst.a * (1.0f - sa)) / outA,
        (src.g * sa + dst.g * dst.a * (1.0f - sa)) / outA,
        (src.b * sa + dst.b * dst.a * (1.0f - sa)) / outA,
        outA
    };
}

} // namespace

HICON CreateBatteryTrayIcon(const MouseSnapshot* snap, int lowThreshold) {
    bool lightTaskbar = IsWindowsLightTheme(L"SystemUsesLightTheme");
    int metric = GetSystemMetrics(SM_CXSMICON);
    int sizePx = metric >= 24 ? metric : 24;
    if (sizePx > 48) sizePx = 48;

    BITMAPV5HEADER bi = {};
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = sizePx;
    bi.bV5Height = -sizePx; // top-down DIB
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void* bits = nullptr;
    HDC hdc = GetDC(nullptr);
    HBITMAP hColor = CreateDIBSection(hdc, (BITMAPINFO*)&bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, hdc);
    if (!hColor || !bits) {
        if (hColor) DeleteObject(hColor);
        return nullptr;
    }

    bool connected = snap && snap->connected && snap->hasBattery;
    bool charging = connected && (snap->chargingState == ChargingState::Recharging ||
                                  snap->chargingState == ChargingState::SlowCharging ||
                                  snap->chargingState == ChargingState::AlmostFull);
    int pct = connected ? std::max(0, std::min(100, snap->batteryPercent)) : 0;
    bool isLow = connected && !charging && pct <= lowThreshold;

    RGBA ink = lightTaskbar ? RGBA{ 17/255.f, 19/255.f, 24/255.f, 0.96f }
                            : RGBA{ 244/255.f, 246/255.f, 250/255.f, 0.96f };
    RGBA mutedInk = lightTaskbar ? RGBA{ 17/255.f, 19/255.f, 24/255.f, 0.56f }
                                 : RGBA{ 244/255.f, 246/255.f, 250/255.f, 0.58f };
    RGBA lowRed = { 240/255.f, 68/255.f, 56/255.f, 1.0f };
    RGBA chgBlue = lightTaskbar ? RGBA{ 0/255.f, 110/255.f, 230/255.f, 1.0f }
                                : RGBA{ 56/255.f, 163/255.f, 255/255.f, 1.0f };
    RGBA cavity = lightTaskbar ? RGBA{ 0, 0, 0, 0.08f } : RGBA{ 1, 1, 1, 0.10f };

    RGBA frameCol = connected ? ink : mutedInk;
    RGBA fillCol = !connected ? RGBA{ 0, 0, 0, 0 }
                 : charging ? chgBlue
                 : isLow ? lowRed
                 : ink;

    RGBA boltFill = lightTaskbar ? RGBA{ 17/255.f, 19/255.f, 24/255.f, 0.98f } : RGBA{ 1, 1, 1, 0.98f };
    RGBA boltHalo = lightTaskbar ? RGBA{ 250/255.f, 251/255.f, 253/255.f, 0.90f } : RGBA{ 13/255.f, 15/255.f, 19/255.f, 0.90f };

    const float boltPts[6][2] = {
        { 11.6f,  6.2f },
        {  7.8f, 12.2f },
        { 10.6f, 12.2f },
        {  9.9f, 17.8f },
        { 13.8f, 11.6f },
        { 11.0f, 11.6f }
    };

    float invScale = 24.0f / (float)sizePx;
    float halfStroke = 0.85f;
    float fillW = connected && pct > 0 ? std::max(2.1f, (19.9f - 5.2f) * (pct / 100.0f)) : 0.0f;
    float fillRadius = std::min(1.5f, fillW * 0.5f);

    auto* pxOut = static_cast<uint32_t*>(bits);
    constexpr int kSS = 4;
    constexpr float kInvSS = 1.0f / (float)kSS;
    constexpr float kInvSamples = 1.0f / (float)(kSS * kSS);

    for (int py = 0; py < sizePx; py++) {
        for (int px = 0; px < sizePx; px++) {
            float accR = 0, accG = 0, accB = 0, accA = 0;
            for (int sy = 0; sy < kSS; sy++) {
                float gy = ((float)py + ((float)sy + 0.5f) * kInvSS) * invScale;
                for (int sx = 0; sx < kSS; sx++) {
                    float gx = ((float)px + ((float)sx + 0.5f) * kInvSS) * invScale;
                    RGBA c = { 0, 0, 0, 0 };

                    // Outer battery chassis & cavity
                    float dBody = SdRoundBox(gx, gy, 0.8f, 4.2f, 19.9f, 15.6f, 3.4f);
                    if (dBody <= 0.0f) c = BlendOver(c, cavity);
                    if (std::fabs(dBody) <= halfStroke) c = BlendOver(c, frameCol);

                    // Positive terminal nub
                    float dNub = SdRoundBox(gx, gy, 21.5f, 8.6f, 1.9f, 6.8f, 0.9f);
                    if (dNub <= 0.0f) c = BlendOver(c, frameCol);

                    // Charge fill bar
                    if (fillW > 0.0f) {
                        float dFill = SdRoundBox(gx, gy, 0.8f + 2.6f, 4.2f + 2.6f, fillW, 15.6f - 5.2f, fillRadius);
                        if (dFill <= 0.0f) c = BlendOver(c, fillCol);
                    }

                    if (charging) {
                        float dBolt = SdPolygon(gx, gy, boltPts, 6);
                        if (dBolt <= 0.85f && dBolt > 0.0f) c = BlendOver(c, boltHalo);
                        if (dBolt <= 0.0f) c = BlendOver(c, boltFill);
                    } else if (!connected) {
                        float dSlash = SdSegment(gx, gy, 6.2f, 16.0f, 15.4f, 8.0f);
                        if (dSlash <= 0.8f) c = BlendOver(c, mutedInk);
                    }

                    // Premultiply sample for clean filtering
                    accR += c.r * c.a;
                    accG += c.g * c.a;
                    accB += c.b * c.a;
                    accA += c.a;
                }
            }

            float a = Clamp01(accA * kInvSamples);
            uint8_t ba = (uint8_t)std::lround(a * 255.0f);
            uint8_t br = 0, bg = 0, bb = 0;
            if (a > 1e-4f) {
                br = (uint8_t)std::lround(Clamp01((accR * kInvSamples) / a) * 255.0f);
                bg = (uint8_t)std::lround(Clamp01((accG * kInvSamples) / a) * 255.0f);
                bb = (uint8_t)std::lround(Clamp01((accB * kInvSamples) / a) * 255.0f);
            }
            pxOut[py * sizePx + px] = ((uint32_t)ba << 24) | ((uint32_t)br << 16) | ((uint32_t)bg << 8) | bb;
        }
    }

    HBITMAP hMask = CreateBitmap(sizePx, sizePx, 1, 1, nullptr);
    ICONINFO ii = {};
    ii.fIcon = TRUE;
    ii.hbmColor = hColor;
    ii.hbmMask = hMask;
    HICON icon = CreateIconIndirect(&ii);

    DeleteObject(hColor);
    DeleteObject(hMask);
    return icon;
}

} // namespace checore
