#include "panel_painter.hpp"

namespace checore {
using namespace panel;
using D2D1::Matrix3x2F;

// Illustration transforms are local to the hero. Keep scene coordinates (and
// gradients) independent of the slice currently bound to the render target.
namespace {
// Matrix3x2F::Rotation imports d2d1.dll into the tray process. Construct
// the affine transform here so only the temporary panel loads Direct2D.
Matrix3x2F Rotate(float degrees, D2D1_POINT_2F center = {0, 0}) {
    const float rad = degrees * 0.01745329252f;
    const float c = std::cos(rad), s = std::sin(rad);
    return {c, s, -s, c, center.x * (1 - c) + center.y * s, center.y * (1 - c) - center.x * s};
}
struct Transform {
    ID2D1RenderTarget* rt;
    D2D1_MATRIX_3X2_F old{};
    Transform(ID2D1RenderTarget* target, const Matrix3x2F& transform) : rt(target) {
        rt->GetTransform(&old);
        rt->SetTransform(transform * old);
    }
    ~Transform() { rt->SetTransform(old); }
};
} // namespace

void D2dPanelApp::Painter::MouseArt(float cx, float cy) {
    using enum Glyph;
    const auto& g = *app._iconCache;
    if (!g[Shell] || !g[Buttons] || !g[Wheel] || !g[Seam]) return;
    Transform pose(rt, Matrix3x2F::Translation(-50, -50) * Matrix3x2F::Scale(0.95f, 0.95f) * Rotate(23) *
                           Matrix3x2F::Translation(cx, cy));
    auto fill = [&](Glyph id, ID2D1LinearGradientBrush* gradient, Color fallback) {
        if (gradient) {
            gradient->SetStartPoint({20, 55});
            gradient->SetEndPoint({80, 51});
            rt->FillGeometry(g[id], gradient);
        } else
            rt->FillGeometry(g[id], Ink(fallback));
    };
    // Offset the lower housing and side buttons, then lay the two keys over it.
    for (int i = 4; i >= 1; --i) {
        Transform shadow(rt, Matrix3x2F::Scale(1 + i * 0.027f, 1 + i * 0.02f, {50, 50}) *
                                 Matrix3x2F::Translation(1 + i, 3 + i));
        rt->FillGeometry(g[Shell], Ink(0x18010D14));
    }
    {
        Transform rim(rt, Matrix3x2F::Translation(-1.4f, 2.6f));
        fill(Shell, app._brushes.metal, 0xFF293F45);
        rt->DrawGeometry(g[Shell], Ink(0xBC101D27), 1);
    }
    fill(Shell, app._brushes.ceramic, 0xFFEAF3F7);
    rt->DrawGeometry(g[Shell], Ink(0xB8F6FFFF), 0.75f);
    fill(Buttons, app._brushes.ceramic, 0xFFF7FFFF);
    rt->DrawGeometry(g[Seam], Ink(0xDD263841), 1.25f);
    rt->FillRoundedRectangle(D2D1::RoundedRect({44.7f, 12, 55.3f, 34}, 5.2f, 5.2f), Ink(0xFF18272F));
    rt->FillGeometry(g[Wheel], Ink(0xFF4A6069));
    rt->DrawGeometry(g[Wheel], Ink(0xFF85E7D2), 0.85f);
    for (float yy = 17; yy < 29; yy += 2.15f) Line(48, yy, 52, yy, 0xFF1B353E, 1.1f);
    for (float yy : {39.0f, 51.0f}) {
        Transform side(rt, Rotate(6, {22, yy}));
        rt->FillRoundedRectangle(
            D2D1::RoundedRect({yy < 50 ? 21.4f : 20.1f, yy, yy < 50 ? 24.7f : 23.4f, yy + 9}, 1.4f, 1.4f),
            Ink(0xFF20373F));
    }
    Dot(50, 38, 1.3f, 0xFF12BD95);
    if (g[Brand] && g[Core]) {
        Transform stamp(rt, Matrix3x2F::Scale(0.58f, 0.58f) * Matrix3x2F::Translation(43, 65));
        rt->FillGeometry(g[Brand], Ink(0xFF8BA2AC));
        rt->FillGeometry(g[Core], Ink(0xFF20B595));
    }
}

void D2dPanelApp::Painter::FanArt(float cx, float cy, Color color) {
    using enum Glyph;
    auto* blade = (*app._iconCache)[Blade];
    Dot(cx + 1, cy + 3, 45, 0x38101A25);
    Dot(cx, cy, 45, 0xFF0D1A23);
    Dot(cx, cy, 44, color, 1.4f);
    Dot(cx, cy, 41, 0xFF36555B, 1);
    Dot(cx, cy, 38, 0xFF152630);
    if (blade) {
        auto* metal = app._brushes.metal;
        if (metal) {
            metal->SetStartPoint({36, 29});
            metal->SetEndPoint({64, 14});
        }
        for (int i = 0; i < 7; ++i) {
            Transform bladePose(rt, Matrix3x2F::Translation(-50, -50) * Matrix3x2F::Scale(0.88f, 0.88f) *
                                        Rotate(i * 360.0f / 7) * Matrix3x2F::Translation(cx, cy));
            if (metal)
                rt->FillGeometry(blade, metal);
            else
                rt->FillGeometry(blade, Ink(0xFF304750));
            rt->DrawGeometry(blade, Ink(Alpha(color, 145)), 0.9f);
        }
    }
    Dot(cx, cy, 14, 0xFF12222C);
    Dot(cx, cy, 13, 0xFF547780, 1);
    Icon(Brand, cx - 7, cy - 7, 14, color);
    Icon(Core, cx - 7, cy - 7, 14, 0xFFE0F1F3);
}

void D2dPanelApp::Painter::LightArt(float cx, float cy, Color color) {
    // Isometric pair of light bars. Dynamic spectrum effects ignore the base hue.
    const auto& c = app._config;
    const bool rainbow = c.lightsEnabled &&
                         (_stricmp(c.mbMode.c_str(), "ColorCycle") == 0 || _stricmp(c.mbMode.c_str(), "Wave") == 0);
    Transform tilt(rt, Matrix3x2F(0.86f, -0.36f, 0.0f, 1.0f, cx, cy));
    for (int i = 0; i < 2; ++i) {
        const float l = -52.0f + i * 13, t = -29.0f + i * 21;
        const float w = 93;
        auto slab = [&](float top, float height, Color col, float r) {
            rt->FillRoundedRectangle(D2D1::RoundedRect({l, top, l + w, top + height}, r, r), Ink(col));
        };
        slab(t + 6, 36, 0x59071018, 3);
        slab(t + 2, 37, 0xFF152532, 3);
        slab(t + 34, 3, 0xFF987A46, 0.4f);
        for (float j = 2; j < 92; j += 3) Line(l + j, t + 35, l + j, t + 37, 0xFF192A32, 1.1f);
        slab(t + 1, 32, 0xFF304351, 3);
        slab(t + 3, 28, 0xFF15222E, 2);
        for (int j = 0; j < 7; ++j) {
            const float a = l + 6 + j * 4;
            Line(a, t + 27, a + 7, t + 14, 0xFF3B5260, 1.6f);
            Line(l + w - 6 - j * 4, t + 27, l + w - 13 - j * 4, t + 14, 0xFF3B5260, 1.6f);
        }
        Line(l + 4, t + 32, l + w - 5, t + 32, 0xFF50616D, 0.8f);
        slab(t + 1, 10, Alpha(color, 65), 3);
        if (rainbow && app._brushes.spectrum) {
            auto* b = app._brushes.spectrum;
            b->SetStartPoint({l, t});
            b->SetEndPoint({l + w, t});
            rt->FillRoundedRectangle(D2D1::RoundedRect({l, t, l + w, t + 7}, 3, 3), b);
        } else
            slab(t, 7, color, 3);
        Line(l + 3, t + 1, l + w - 4, t + 1, 0x9DFFFFFF, 1);
        Transform logo(rt, Matrix3x2F::Scale(0.56f, 0.56f) * Matrix3x2F::Translation(l + 40, t + 13));
        if (auto* mark = (*app._iconCache)[Glyph::Brand]) rt->FillGeometry(mark, Ink(0xFFE6F2F7));
        if (auto* core = (*app._iconCache)[Glyph::Core]) rt->FillGeometry(core, Ink(color));
    }
}

void D2dPanelApp::Painter::Hero() {
    const float t = y + kHeroTop, l = x + 17;
    const float cx = x + kContentW - 75, cy = t + kHeroH / 2;
    const auto& c = app._config;
    const bool cooling = app._page == Page::Cooling, lighting = app._page == Page::Lighting;
    const auto& f = app._snap.fans;
    const bool thermal = app._snap.isAdmin && f.connected;
    const bool lit = c.lightsEnabled && c.mbBrightness > 0;
    Color lamp = 0xFF526370;
    if (lighting) {
        Track(CID_LIGHT_MASTER_TOGGLE, l - 3, t + 70, 42, 28, true, L"同时关闭或恢复主板和内存灯光");
        if (lit) {
            uint8_t r, g, b;
            AppConfig::ParseHexRgb(c.mbColorHex, r, g, b);
            lamp = 0xff000000u | (unsigned(r) << 16) | (unsigned(g) << 8) | unsigned(b);
        }
    }
    if (!Row(t, kHeroH)) return;
    auto panel = D2D1::RoundedRect({x, t, x + kContentW, t + kHeroH}, 14, 14);
    if (auto* b = app._brushes.hero) {
        b->SetStartPoint({x, t});
        b->SetEndPoint({x + kContentW, t + kHeroH * 0.4f});
        rt->FillRoundedRectangle(panel, b);
    } else
        rt->FillRoundedRectangle(panel, Ink(p.heroStart));
    if (auto* b = app._brushes.glow) {
        b->SetCenter({cx, cy});
        b->SetRadiusX(104);
        b->SetRadiusY(88);
        b->SetOpacity(app._isDark ? 0.31f : 0.21f);
        rt->FillRoundedRectangle(panel, b);
    }
    rt->DrawRoundedRectangle(panel, Ink(p.heroLine), 0.85f);
    if (Visible(cx - 106, t, 178, kHeroH)) {
        // Fiducials and fine concentric guides, clipped to the inset artwork.
        rt->PushAxisAlignedClip({cx - 106, t + 1, x + kContentW - 2, t + kHeroH - 1}, D2D1_ANTIALIAS_MODE_ALIASED);
        Color guide = Alpha(p.accent, app._isDark ? 53 : 46);
        for (int i = -7; i <= 5; ++i)
            for (int j = -4; j <= 4; ++j) {
                if (i * i + j * j < 17 || (i == 5 && std::abs(j) == 4)) continue;
                const float a = cx + i * 12, b = cy + j * 12;
                rt->FillRectangle({a - 0.65f, b - 0.65f, a + 0.65f, b + 0.65f}, Ink(guide));
            }
        Dot(cx, cy, 49, guide, 0.8f);
        Dot(cx, cy, 62, guide, 0.6f);
        for (int dir : {-1, 1}) {
            const float a = cx + dir * 55;
            Line(a - 3, cy, a + 3, cy, guide);
            Line(a, cy - 3, a, cy + 3, guide);
        }
        if (cooling)
            FanArt(cx, cy, thermal ? 0xFF5EEBC7 : 0xFF9BAEB4);
        else if (lighting)
            LightArt(cx, cy, lamp);
        else
            MouseArt(cx, cy - 1);
        rt->PopAxisAlignedClip();
    }

    if (lighting) {
        Text(L"灯光总控", app._tfHeading, l, t + 12, 186, 30, p.ink);
        bool online = app._snap.motherboardRgb.connected;
        Dot(l + 3, t + 56, 3, online ? p.accent : p.muted);
        Text(online ? L"IT5701   ·   USB HID" : L"未检测到主板灯控", app._tfSmall, l + 13, t + 44, 198, 23,
             p.secondary);
        const bool wasRecording = record;
        record = false;
        Switch(CID_LIGHT_MASTER_TOGGLE, app._lightToggleAnim, l, t + 74, c.lightsEnabled, true, {});
        record = wasRecording;
        Text(c.lightsEnabled ? L"灯光已开启" : L"灯光已关闭", app._tfSmall, l + 46, t + 72, 135, 24, p.ink);
    } else if (cooling) {
        Color temperature = !thermal ? p.muted : f.cpuTempC >= 85 ? p.error : f.cpuTempC >= 75 ? p.amber : p.ink;
        Text(L"CPU", app._tfTitle, l, t + 13, 38, 29, p.secondary);
        Text(thermal ? std::to_wstring(f.cpuTempC) + L"°C" : L"--°C", app._tfMonoLg, l + 41, t + 8, 110, 36,
             temperature);
        const int temps[] = {f.systemTempC, f.vrmTempC, f.pchTempC};
        const wchar_t* labels[] = {L"主板", L"VRM", L"PCH"};
        for (int i = 0; i < 3; ++i) {
            float a = l + i * 68;
            Text(labels[i], app._tfSmall, a, t + 53, 52, 18, p.secondary);
            Text(thermal ? std::to_wstring(temps[i]) + L"°C" : L"--°C", app._tfMonoMd, a, t + 73, 60, 24,
                 thermal ? p.ink : p.muted);
            if (i) Line(a - 13, t + 59, a - 13, t + 91, p.divider);
        }
    } else {
        const auto& m = app._snap.mouse;
        auto name = m.connected ? Utf8ToWide(m.deviceName) : L"鼠标未连接";
        if (name.size() > 22) name = name.substr(0, 21) + L"…";
        Text(name, name.size() > 18 ? app._tfTitle : app._tfHeading, l, t + 12, 210, 31, p.ink);
        if (m.connected) {
            Icon(m.isWired ? Glyph::Usb : Glyph::Wireless, l, t + 47, 16, p.accent);
            auto link = m.isWired ? L"USB 有线" : L"LIGHTSPEED 无线";
            Text(link + (m.protocolVersion.empty() ? std::wstring{}
                                                   : L"   ·   HID++ " + Utf8ToWide(m.protocolVersion)),
                 app._tfSmall, l + 21, t + 43, 187, 24, p.secondary);
        } else
            Text(L"移动鼠标后重新检测", app._tfSmall, l, t + 43, 196, 24, p.secondary);
        if (m.connected && m.hasBattery) {
            int percent = std::clamp(m.batteryPercent, 0, 100);
            bool charging = m.IsCharging();
            Color battery = percent <= c.lowBatteryThreshold && !charging ? p.error : p.accent;
            Box(l, t + 78, 26, 13, 3, 0, battery, 1.25f);
            Box(l + 27.6f, t + 82, 2, 5, 1, battery);
            if (percent) Box(l + 2.6f, t + 80.6f, std::max(2.0f, 20.8f * percent / 100), 7.8f, 1.6f, battery);
            Text(std::to_wstring(percent) + L"%", app._tfMonoMd, l + 37, t + 72, 42, 24, battery);
            if (charging) {
                Icon(Glyph::Bolt, l + 80, t + 77, 14, battery);
                Text(L"充电中", app._tfSmall, l + 97, t + 72, 66, 24, p.secondary);
            } else if (percent <= c.lowBatteryThreshold)
                Text(L"电量低", app._tfSmall, l + 79, t + 72, 66, 24, battery);
        } else
            Text(m.connected ? L"电量不可用" : L"休眠或接收器离线", app._tfSmall, l, t + 72, 195, 24, p.muted);
    }
}

} // namespace checore
