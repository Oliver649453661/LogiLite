#pragma once

#include <d2d1.h>
#include <array>
#include <cmath>

namespace checore::d2d_icons {

// All UI symbols share a 24-unit grid. The larger device drawings use a 100-unit grid.
// Path resources belong to the factory, so a soft trim can keep the artwork.
enum class Glyph {
    Mouse,
    Fan,
    Light,
    Refresh,
    Sun,
    Moon,
    Power,
    Target,
    Tune,
    Pulse,
    Chip,
    Save,
    Close,
    Check,
    Wireless,
    Usb,
    Bolt,
    Ram,
    Shield,
    Link,
    Unlink,
    Brand,
    Core,
    Shell,
    Buttons,
    Seam,
    Wheel,
    Blade,
    Count
};

class Path {
    ID2D1GeometrySink* sink;

public:
    explicit Path(ID2D1GeometrySink* out) : sink(out) {}
    void M(float x, float y) { sink->BeginFigure({x, y}, D2D1_FIGURE_BEGIN_FILLED); }
    void L(float x, float y) { sink->AddLine({x, y}); }
    void C(float x1, float y1, float x2, float y2, float x, float y) {
        sink->AddBezier(D2D1::BezierSegment({x1, y1}, {x2, y2}, {x, y}));
    }
    void Arc(float x, float y, float r, bool large = false, bool clockwise = true) {
        sink->AddArc(D2D1::ArcSegment(
            {x, y}, {r, r}, 0, clockwise ? D2D1_SWEEP_DIRECTION_CLOCKWISE : D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE,
            large ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
    }
    void End() { sink->EndFigure(D2D1_FIGURE_END_OPEN); }
    void Z() { sink->EndFigure(D2D1_FIGURE_END_CLOSED); }
    void Line(float x, float y, float bx, float by) {
        M(x, y);
        L(bx, by);
        End();
    }
    void Ring(float x, float y, float r) {
        M(x - r, y);
        Arc(x + r, y, r);
        Arc(x - r, y, r);
        Z();
    }
    void Rect(float x, float y, float w, float h, float r) {
        M(x + r, y);
        L(x + w - r, y);
        Arc(x + w, y + r, r);
        L(x + w, y + h - r);
        Arc(x + w - r, y + h, r);
        L(x + r, y + h);
        Arc(x, y + h - r, r);
        L(x, y + r);
        Arc(x + r, y, r);
        Z();
    }
};

struct IconGeometryCache {
    std::array<ID2D1PathGeometry*, static_cast<size_t>(Glyph::Count)> paths{};

    ID2D1PathGeometry* operator[](Glyph glyph) const { return paths[static_cast<size_t>(glyph)]; }

    void Init(ID2D1Factory* factory) {
        using enum Glyph;
        for (size_t i = 0; i < paths.size(); ++i) {
            if (paths[i] || FAILED(factory->CreatePathGeometry(&paths[i]))) continue;
            ID2D1GeometrySink* sink = nullptr;
            if (FAILED(paths[i]->Open(&sink))) {
                paths[i]->Release();
                paths[i] = nullptr;
                continue;
            }
            Path p(sink);
            switch (static_cast<Glyph>(i)) {
            case Mouse:
                p.Rect(5, 2, 14, 20, 7);
                p.Line(12, 6, 12, 9.5f);
                break;
            case Fan:
                for (int blade = 0; blade < 4; ++blade) {
                    const float a = blade * 1.57079633f, co = std::cos(a), si = std::sin(a);
                    auto pt = [&](float x, float y) {
                        return D2D1::Point2F(12 + x * co - y * si, 12 + x * si + y * co);
                    };
                    sink->BeginFigure(pt(-1, -2.4f), D2D1_FIGURE_BEGIN_FILLED);
                    sink->AddBezier(D2D1::BezierSegment(pt(-3, -9), pt(3, -12), pt(5, -8)));
                    sink->AddBezier(D2D1::BezierSegment(pt(6, -5), pt(3, -5), pt(1.7f, -2)));
                    p.Z();
                }
                p.Ring(12, 12, 1.7f);
                break;
            case Light:
                p.M(9, 17);
                p.C(9, 14, 5, 13, 5, 9);
                p.Arc(19, 9, 7);
                p.C(19, 13, 15, 14, 15, 17);
                p.Z();
                p.Line(10, 21, 14, 21);
                p.Line(12, 16, 12, 12);
                break;
            case Refresh:
                p.M(20, 10);
                p.Arc(19.4f, 15.5f, 8.2f, true, false);
                p.End();
                p.M(15, 10);
                p.L(20, 10);
                p.L(20, 5);
                p.End();
                break;
            case Sun:
                p.Ring(12, 12, 4.4f);
                for (int j = 0; j < 8; ++j) {
                    const float t = j * 0.78539816f, c = std::cos(t), s = std::sin(t);
                    p.Line(12 + 7.6f * c, 12 + 7.6f * s, 12 + 10 * c, 12 + 10 * s);
                }
                break;
            case Moon:
                p.M(10, 3);
                p.Arc(21, 14, 9.1f, true, false);
                p.Arc(10, 3, 8);
                p.Z();
                break;
            case Power:
                p.M(7, 5);
                p.Arc(17, 5, 8.8f, true, false);
                p.End();
                p.Line(12, 2, 12, 12);
                break;
            case Target:
                p.Ring(12, 12, 7.4f);
                p.Ring(12, 12, 2);
                p.Line(12, 1.5f, 12, 6);
                p.Line(12, 18, 12, 22.5f);
                p.Line(1.5f, 12, 6, 12);
                p.Line(18, 12, 22.5f, 12);
                break;
            case Tune:
                p.Line(3, 7, 11, 7);
                p.Line(17, 7, 21, 7);
                p.Ring(14, 7, 2.8f);
                p.Line(3, 17, 7, 17);
                p.Line(13, 17, 21, 17);
                p.Ring(10, 17, 2.8f);
                break;
            case Pulse:
                p.M(2, 12);
                p.L(6.5f, 12);
                p.L(10, 3.5f);
                p.L(14.5f, 20.5f);
                p.L(18, 12);
                p.L(22, 12);
                p.End();
                break;
            case Chip:
                p.Rect(5, 5, 14, 14, 3);
                p.Rect(9, 9, 6, 6, 1);
                for (int j = 8; j <= 16; j += 4) {
                    p.Line(j, 2, j, 5);
                    p.Line(j, 19, j, 22);
                    p.Line(2, j, 5, j);
                    p.Line(19, j, 22, j);
                }
                break;
            case Save:
                p.Line(12, 3, 12, 15);
                p.M(7, 10);
                p.L(12, 15);
                p.L(17, 10);
                p.End();
                p.M(3, 14);
                p.L(3, 18);
                p.Arc(5, 20, 2, false, false);
                p.L(19, 20);
                p.Arc(21, 18, 2, false, false);
                p.L(21, 14);
                p.End();
                break;
            case Close:
                p.Line(6, 6, 18, 18);
                p.Line(6, 18, 18, 6);
                break;
            case Check:
                p.M(4, 12);
                p.L(10, 18);
                p.L(20, 6);
                p.End();
                break;
            case Wireless:
                p.M(2, 8);
                p.Arc(22, 8, 16);
                p.End();
                p.M(5.5f, 12);
                p.Arc(18.5f, 12, 10.5f);
                p.End();
                p.M(9, 16);
                p.Arc(15, 16, 5);
                p.End();
                p.Line(12, 19, 12, 19.3f);
                break;
            case Usb:
                p.Rect(6, 8, 12, 9, 3);
                p.Line(9, 3, 9, 8);
                p.Line(15, 3, 15, 8);
                p.Line(12, 17, 12, 22);
                break;
            case Bolt:
                p.M(14, 1);
                p.L(4, 14);
                p.L(11, 14);
                p.L(10, 23);
                p.L(20, 10);
                p.L(13, 10);
                p.Z();
                break;
            case Ram:
                p.Rect(2, 5, 20, 11, 2);
                for (int j = 5; j <= 19; j += 3) p.Line(j, 16, j, 19);
                for (int j = 7; j <= 17; j += 5) p.Line(j, 9, j, 12);
                break;
            case Shield:
                p.M(12, 2);
                p.L(20, 5);
                p.L(20, 11);
                p.C(20, 16, 17, 19, 12, 22);
                p.C(7, 19, 4, 16, 4, 11);
                p.L(4, 5);
                p.Z();
                p.M(8, 11);
                p.L(11, 14);
                p.L(16, 9);
                p.End();
                break;
            case Link:
            case Unlink:
                p.M(9, 12);
                p.C(10, 15, 13, 15, 15, 13);
                p.L(20, 8);
                p.Arc(14, 2, 4.3f, true, false);
                p.L(11, 5);
                p.End();
                p.M(15, 12);
                p.C(14, 9, 11, 9, 9, 11);
                p.L(4, 16);
                p.Arc(10, 22, 4.3f, true, false);
                p.L(13, 19);
                p.End();
                if (static_cast<Glyph>(i) == Unlink) p.Line(3, 3, 21, 21);
                break;
            case Brand:
                p.M(22, 9.5f);
                p.L(17, 9.5f);
                p.L(17, 8.3f);
                p.L(12, 5.4f);
                p.L(6.3f, 8.7f);
                p.L(6.3f, 15.3f);
                p.L(12, 18.6f);
                p.L(17, 15.7f);
                p.L(17, 14.5f);
                p.L(22, 14.5f);
                p.L(22, 17);
                p.C(22, 17.8f, 21.7f, 18.3f, 21, 18.7f);
                p.L(13, 23.3f);
                p.C(12.4f, 23.7f, 11.6f, 23.7f, 11, 23.3f);
                p.L(2.6f, 18.5f);
                p.C(1.9f, 18.1f, 1.6f, 17.6f, 1.6f, 16.8f);
                p.L(1.6f, 7.2f);
                p.C(1.6f, 6.4f, 1.9f, 5.9f, 2.6f, 5.5f);
                p.L(11, 0.7f);
                p.C(11.6f, 0.3f, 12.4f, 0.3f, 13, 0.7f);
                p.L(21, 5.3f);
                p.C(21.7f, 5.7f, 22, 6.2f, 22, 7);
                p.Z();
                break;
            case Core:
                p.M(12, 8.8f);
                p.L(14.8f, 10.4f);
                p.L(14.8f, 13.6f);
                p.L(12, 15.2f);
                p.L(9.2f, 13.6f);
                p.L(9.2f, 10.4f);
                p.Z();
                break;
            case Shell:
                p.M(50, 3);
                p.C(69, 3, 76, 11, 77, 30);
                p.C(77, 46, 82, 59, 80, 72);
                p.C(78, 89, 66, 98, 50, 98);
                p.C(34, 98, 22, 89, 20, 72);
                p.C(18, 59, 23, 46, 23, 30);
                p.C(24, 11, 31, 3, 50, 3);
                p.Z();
                break;
            case Buttons:
                p.M(50, 3);
                p.C(69, 3, 76, 11, 77, 30);
                p.L(77.4f, 38);
                p.C(62, 42, 58, 44, 50, 44);
                p.C(42, 44, 38, 42, 22.6f, 38);
                p.L(23, 30);
                p.C(24, 11, 31, 3, 50, 3);
                p.Z();
                break;
            case Seam:
                p.M(22.6f, 38);
                p.C(38, 42, 42, 44, 50, 44);
                p.C(58, 44, 62, 42, 77.4f, 38);
                p.End();
                p.Line(50, 3, 50, 44);
                break;
            case Wheel:
                p.Rect(46.7f, 15, 6.6f, 15, 3.3f);
                break;
            case Blade:
                p.M(44, 39);
                p.C(35, 32, 33, 17, 44, 8);
                p.C(54, 5, 64, 8, 72, 14);
                p.C(58, 16, 53, 29, 54, 38);
                p.C(52, 41, 48, 42, 44, 39);
                p.Z();
                break;
            case Count:
                break;
            }
            if (FAILED(sink->Close())) {
                paths[i]->Release();
                paths[i] = nullptr;
            }
            sink->Release();
        }
    }

    void Release() {
        for (auto*& g : paths)
            if (g) {
                g->Release();
                g = nullptr;
            }
    }
};

} // namespace checore::d2d_icons
