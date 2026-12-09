#pragma once

#include <d2d1.h>
#include <cmath>

namespace checore {
namespace d2d_icons {

// Clean Direct2D vector icons on a 24x24 optical grid (matching our SF-Symbols-inspired language).
// Every call translates & scales cleanly into [x, y, size, size] with round caps & joins.

struct ScopedTransform {
    ID2D1RenderTarget* rt;
    D2D1_MATRIX_3X2_F prev;
    ScopedTransform(ID2D1RenderTarget* target, float x, float y, float size) : rt(target) {
        rt->GetTransform(&prev);
        float s = size / 24.0f;
        D2D1_MATRIX_3X2_F m = D2D1::Matrix3x2F::Scale(s, s) * D2D1::Matrix3x2F::Translation(x, y) * prev;
        rt->SetTransform(m);
    }
    ~ScopedTransform() { rt->SetTransform(prev); }
};

inline D2D1_COLOR_F WithAlpha(D2D1_COLOR_F c, float a) { c.a *= a; return c; }

inline void DrawLightBulb(ID2D1RenderTarget* rt, ID2D1Factory* fac, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                          float x, float y, float size, D2D1_COLOR_F col, bool lit) {
    ScopedTransform t(rt, x, y, size);
    ID2D1PathGeometry* geo = nullptr;
    if (SUCCEEDED(fac->CreatePathGeometry(&geo)) && geo) {
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(geo->Open(&sink)) && sink) {
            sink->BeginFigure(D2D1::Point2F(12.0f, 3.0f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(8.4f, 3.0f), D2D1::Point2F(5.8f, 5.7f), D2D1::Point2F(5.8f, 9.0f)));
            sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(5.8f, 11.4f), D2D1::Point2F(7.2f, 13.1f), D2D1::Point2F(8.5f, 14.5f)));
            sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(9.0f, 15.0f), D2D1::Point2F(9.3f, 15.7f), D2D1::Point2F(9.3f, 16.5f)));
            sink->AddLine(D2D1::Point2F(14.7f, 16.5f));
            sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(14.7f, 15.7f), D2D1::Point2F(15.0f, 15.0f), D2D1::Point2F(15.5f, 14.5f)));
            sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(16.8f, 13.1f), D2D1::Point2F(18.2f, 11.4f), D2D1::Point2F(18.2f, 9.0f)));
            sink->AddBezier(D2D1::BezierSegment(D2D1::Point2F(18.2f, 5.7f), D2D1::Point2F(15.6f, 3.0f), D2D1::Point2F(12.0f, 3.0f)));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            sink->Release();
        }
        if (lit) { br->SetColor(WithAlpha(col, 0.22f)); rt->FillGeometry(geo, br); }
        br->SetColor(col);
        rt->DrawGeometry(geo, br, 1.75f, ss);
        geo->Release();
    }
    br->SetColor(col);
    rt->DrawLine(D2D1::Point2F(9.6f, 19.1f), D2D1::Point2F(14.4f, 19.1f), br, 1.75f, ss);
    rt->DrawLine(D2D1::Point2F(10.4f, 21.2f), D2D1::Point2F(13.6f, 21.2f), br, 1.75f, ss);
    if (!lit) rt->DrawLine(D2D1::Point2F(4.4f, 19.6f), D2D1::Point2F(19.6f, 4.4f), br, 1.85f, ss);
}

inline void DrawFan(ID2D1RenderTarget* rt, ID2D1Factory* fac, ID2D1SolidColorBrush* br,
                    float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    const float blades[4][8] = {
        { 12.0f, 9.8f,  12.1f, 6.0f,  15.3f, 4.2f,  17.2f, 5.6f },
        { 14.2f, 12.0f, 18.0f, 12.1f, 19.8f, 15.3f, 18.4f, 17.2f },
        { 12.0f, 14.2f, 11.9f, 18.0f, 8.7f,  19.8f, 6.8f,  18.4f },
        { 9.8f,  12.0f, 6.0f,  11.9f, 4.2f,  8.7f,  5.6f,  6.8f }
    };
    const float retPts[4][6] = {
        { 18.5f, 6.6f,  16.7f, 9.8f,  14.2f, 10.8f },
        { 17.4f, 18.5f, 14.2f, 16.7f, 13.2f, 14.2f },
        { 5.5f,  17.4f, 7.3f,  14.2f, 9.8f,  13.2f },
        { 6.6f,  5.5f,  9.8f,  7.3f,  10.8f, 9.8f }
    };
    br->SetColor(WithAlpha(col, 0.92f));
    for (int i = 0; i < 4; i++) {
        ID2D1PathGeometry* g = nullptr;
        if (SUCCEEDED(fac->CreatePathGeometry(&g)) && g) {
            ID2D1GeometrySink* s = nullptr;
            if (SUCCEEDED(g->Open(&s)) && s) {
                s->BeginFigure(D2D1::Point2F(blades[i][0], blades[i][1]), D2D1_FIGURE_BEGIN_FILLED);
                s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(blades[i][2], blades[i][3]), D2D1::Point2F(blades[i][4], blades[i][5]), D2D1::Point2F(blades[i][6], blades[i][7])));
                s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(retPts[i][0], retPts[i][1]), D2D1::Point2F(retPts[i][2], retPts[i][3]), D2D1::Point2F(retPts[i][4], retPts[i][5])));
                s->EndFigure(D2D1_FIGURE_END_CLOSED);
                s->Close();
                s->Release();
            }
            rt->FillGeometry(g, br);
            g->Release();
        }
    }
    br->SetColor(col);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(12.0f, 12.0f), 2.0f, 2.0f), br);
}

inline void DrawRam(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                    float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(3.2f, 7.0f, 20.8f, 15.8f), 1.4f, 1.4f);
    br->SetColor(WithAlpha(col, 0.14f));
    rt->FillRoundedRectangle(rr, br);
    br->SetColor(col);
    rt->DrawRoundedRectangle(rr, br, 1.7f, ss);
    br->SetColor(WithAlpha(col, 0.78f));
    rt->FillRectangle(D2D1::RectF(5.6f, 9.5f, 8.6f, 13.3f), br);
    rt->FillRectangle(D2D1::RectF(10.5f, 9.5f, 13.5f, 13.3f), br);
    rt->FillRectangle(D2D1::RectF(15.4f, 9.5f, 18.4f, 13.3f), br);
    br->SetColor(col);
    const float pins[4] = { 6.0f, 9.5f, 14.5f, 18.0f };
    for (float px : pins) rt->DrawLine(D2D1::Point2F(px, 16.0f), D2D1::Point2F(px, 18.5f), br, 1.65f, ss);
}

inline void DrawSaveFlash(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                          float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    br->SetColor(WithAlpha(col, 0.16f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(4.4f, 14.5f, 19.6f, 19.6f), 1.5f, 1.5f), br);
    br->SetColor(col);
    rt->DrawLine(D2D1::Point2F(12.0f, 3.4f), D2D1::Point2F(12.0f, 14.2f), br, 1.85f, ss);
    rt->DrawLine(D2D1::Point2F(8.0f, 10.6f), D2D1::Point2F(12.0f, 14.6f), br, 1.85f, ss);
    rt->DrawLine(D2D1::Point2F(12.0f, 14.6f), D2D1::Point2F(16.0f, 10.6f), br, 1.85f, ss);
    rt->DrawLine(D2D1::Point2F(4.4f, 15.2f), D2D1::Point2F(4.4f, 18.4f), br, 1.75f, ss);
    rt->DrawLine(D2D1::Point2F(4.4f, 18.4f), D2D1::Point2F(5.8f, 19.8f), br, 1.75f, ss);
    rt->DrawLine(D2D1::Point2F(5.8f, 19.8f), D2D1::Point2F(18.2f, 19.8f), br, 1.75f, ss);
    rt->DrawLine(D2D1::Point2F(18.2f, 19.8f), D2D1::Point2F(19.6f, 18.4f), br, 1.75f, ss);
    rt->DrawLine(D2D1::Point2F(19.6f, 18.4f), D2D1::Point2F(19.6f, 15.2f), br, 1.75f, ss);
}

inline void DrawPollingPulse(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                             float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    br->SetColor(WithAlpha(col, 0.12f));
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(12.0f, 12.0f), 9.0f, 9.0f), br);
    br->SetColor(col);
    const D2D1_POINT_2F pts[7] = {
        { 3.2f, 12.5f }, { 7.0f, 12.5f }, { 9.4f, 6.4f },
        { 13.0f, 17.8f }, { 15.6f, 10.2f }, { 17.4f, 12.5f }, { 20.8f, 12.5f }
    };
    for (int i = 0; i < 6; i++) rt->DrawLine(pts[i], pts[i + 1], br, 1.85f, ss);
}

inline void DrawMicrochip(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                          float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(6.2f, 6.2f, 17.8f, 17.8f), 2.0f, 2.0f);
    br->SetColor(WithAlpha(col, 0.15f));
    rt->FillRoundedRectangle(rr, br);
    br->SetColor(col);
    rt->DrawRoundedRectangle(rr, br, 1.7f, ss);
    br->SetColor(WithAlpha(col, 0.72f));
    rt->FillRectangle(D2D1::RectF(9.8f, 9.8f, 14.2f, 14.2f), br);
    br->SetColor(col);
    rt->DrawLine(D2D1::Point2F(9.6f, 3.0f), D2D1::Point2F(9.6f, 6.0f), br, 1.65f, ss);
    rt->DrawLine(D2D1::Point2F(14.4f, 3.0f), D2D1::Point2F(14.4f, 6.0f), br, 1.65f, ss);
    rt->DrawLine(D2D1::Point2F(9.6f, 18.0f), D2D1::Point2F(9.6f, 21.0f), br, 1.65f, ss);
    rt->DrawLine(D2D1::Point2F(14.4f, 18.0f), D2D1::Point2F(14.4f, 21.0f), br, 1.65f, ss);
    rt->DrawLine(D2D1::Point2F(3.0f, 9.6f), D2D1::Point2F(6.0f, 9.6f), br, 1.65f, ss);
    rt->DrawLine(D2D1::Point2F(3.0f, 14.4f), D2D1::Point2F(6.0f, 14.4f), br, 1.65f, ss);
    rt->DrawLine(D2D1::Point2F(18.0f, 9.6f), D2D1::Point2F(21.0f, 9.6f), br, 1.65f, ss);
    rt->DrawLine(D2D1::Point2F(18.0f, 14.4f), D2D1::Point2F(21.0f, 14.4f), br, 1.65f, ss);
}

inline void DrawDpiReticle(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                           float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    D2D1_ELLIPSE e = D2D1::Ellipse(D2D1::Point2F(12.0f, 12.0f), 6.4f, 6.4f);
    br->SetColor(WithAlpha(col, 0.14f));
    rt->FillEllipse(e, br);
    br->SetColor(col);
    rt->DrawEllipse(e, br, 1.75f, ss);
    rt->DrawLine(D2D1::Point2F(12.0f, 2.6f), D2D1::Point2F(12.0f, 6.0f), br, 1.75f, ss);
    rt->DrawLine(D2D1::Point2F(12.0f, 18.0f), D2D1::Point2F(12.0f, 21.4f), br, 1.75f, ss);
    rt->DrawLine(D2D1::Point2F(2.6f, 12.0f), D2D1::Point2F(6.0f, 12.0f), br, 1.75f, ss);
    rt->DrawLine(D2D1::Point2F(18.0f, 12.0f), D2D1::Point2F(21.4f, 12.0f), br, 1.75f, ss);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(12.0f, 12.0f), 1.75f, 1.75f), br);
}

inline void DrawFineTune(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                         float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    br->SetColor(col);
    rt->DrawLine(D2D1::Point2F(3.5f, 7.5f), D2D1::Point2F(20.5f, 7.5f), br, 1.75f, ss);
    rt->DrawLine(D2D1::Point2F(3.5f, 16.5f), D2D1::Point2F(20.5f, 16.5f), br, 1.75f, ss);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(9.5f, 7.5f), 2.3f, 2.3f), br);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(15.5f, 16.5f), 2.3f, 2.3f), br);
}

inline void DrawSavePreset(ID2D1RenderTarget* rt, ID2D1Factory* fac, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                           float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    ID2D1PathGeometry* g = nullptr;
    if (SUCCEEDED(fac->CreatePathGeometry(&g)) && g) {
        ID2D1GeometrySink* s = nullptr;
        if (SUCCEEDED(g->Open(&s)) && s) {
            s->BeginFigure(D2D1::Point2F(6.5f, 4.4f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(6.5f, 3.5f), D2D1::Point2F(7.2f, 2.8f), D2D1::Point2F(8.1f, 2.8f)));
            s->AddLine(D2D1::Point2F(15.9f, 2.8f));
            s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(16.8f, 2.8f), D2D1::Point2F(17.5f, 3.5f), D2D1::Point2F(17.5f, 4.4f)));
            s->AddLine(D2D1::Point2F(17.5f, 20.4f));
            s->AddLine(D2D1::Point2F(12.0f, 16.4f));
            s->AddLine(D2D1::Point2F(6.5f, 20.4f));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            s->Close();
            s->Release();
        }
        br->SetColor(WithAlpha(col, 0.16f)); rt->FillGeometry(g, br);
        br->SetColor(col); rt->DrawGeometry(g, br, 1.75f, ss);
        g->Release();
    }
}

inline void DrawMouseHero(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                          float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(5.4f, 2.4f, 18.6f, 21.8f), 6.6f, 6.6f);
    br->SetColor(WithAlpha(col, 0.14f));
    rt->FillRoundedRectangle(rr, br);
    br->SetColor(col);
    rt->DrawRoundedRectangle(rr, br, 1.75f, ss);
    br->SetColor(WithAlpha(col, 0.45f));
    rt->DrawLine(D2D1::Point2F(12.0f, 2.6f), D2D1::Point2F(12.0f, 6.2f), br, 1.25f, ss);
    br->SetColor(WithAlpha(col, 0.95f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(10.8f, 5.8f, 13.2f, 11.2f), 1.2f, 1.2f), br);
}

inline void DrawWireless(ID2D1RenderTarget* rt, ID2D1Factory* fac, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                         float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    br->SetColor(col);
    auto arc = [&](float x0, float y0, float cx, float cy, float x1, float y1) {
        ID2D1PathGeometry* g = nullptr;
        if (SUCCEEDED(fac->CreatePathGeometry(&g)) && g) {
            ID2D1GeometrySink* s = nullptr;
            if (SUCCEEDED(g->Open(&s)) && s) {
                s->BeginFigure(D2D1::Point2F(x0, y0), D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(D2D1::Point2F(cx, cy), D2D1::Point2F(x1, y1)));
                s->EndFigure(D2D1_FIGURE_END_OPEN);
                s->Close();
                s->Release();
            }
            rt->DrawGeometry(g, br, 1.85f, ss);
            g->Release();
        }
    };
    arc(3.2f, 9.2f, 12.0f, 2.4f, 20.8f, 9.2f);
    arc(6.4f, 12.8f, 12.0f, 8.2f, 17.6f, 12.8f);
    arc(9.4f, 16.1f, 12.0f, 13.8f, 14.6f, 16.1f);
    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(12.0f, 19.2f), 1.35f, 1.35f), br);
}

inline void DrawWiredUsb(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                         float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    D2D1_ROUNDED_RECT body = D2D1::RoundedRect(D2D1::RectF(7.2f, 7.5f, 16.8f, 17.2f), 3.0f, 3.0f);
    br->SetColor(WithAlpha(col, 0.16f)); rt->FillRoundedRectangle(body, br);
    br->SetColor(col); rt->DrawRoundedRectangle(body, br, 1.75f, ss);
    rt->DrawLine(D2D1::Point2F(9.2f, 3.5f), D2D1::Point2F(9.2f, 7.5f), br, 1.8f, ss);
    rt->DrawLine(D2D1::Point2F(14.8f, 3.5f), D2D1::Point2F(14.8f, 7.5f), br, 1.8f, ss);
    rt->DrawLine(D2D1::Point2F(12.0f, 17.2f), D2D1::Point2F(12.0f, 21.2f), br, 1.8f, ss);
}

inline void DrawShield(ID2D1RenderTarget* rt, ID2D1Factory* fac, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                       float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    ID2D1PathGeometry* g = nullptr;
    if (SUCCEEDED(fac->CreatePathGeometry(&g)) && g) {
        ID2D1GeometrySink* s = nullptr;
        if (SUCCEEDED(g->Open(&s)) && s) {
            s->BeginFigure(D2D1::Point2F(12.0f, 2.8f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddLine(D2D1::Point2F(19.2f, 5.6f));
            s->AddLine(D2D1::Point2F(19.2f, 11.6f));
            s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(19.2f, 16.2f), D2D1::Point2F(16.0f, 19.8f), D2D1::Point2F(12.0f, 21.2f)));
            s->AddBezier(D2D1::BezierSegment(D2D1::Point2F(8.0f, 19.8f), D2D1::Point2F(4.8f, 16.2f), D2D1::Point2F(4.8f, 11.6f)));
            s->AddLine(D2D1::Point2F(4.8f, 5.6f));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            s->Close();
            s->Release();
        }
        br->SetColor(WithAlpha(col, 0.16f)); rt->FillGeometry(g, br);
        br->SetColor(col); rt->DrawGeometry(g, br, 1.75f, ss);
        g->Release();
    }
    br->SetColor(col);
    rt->DrawLine(D2D1::Point2F(9.0f, 12.2f), D2D1::Point2F(11.2f, 14.4f), br, 1.8f, ss);
    rt->DrawLine(D2D1::Point2F(11.2f, 14.4f), D2D1::Point2F(15.4f, 9.8f), br, 1.8f, ss);
}

inline void DrawCheck(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                      float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    br->SetColor(col);
    rt->DrawLine(D2D1::Point2F(5.0f, 12.6f), D2D1::Point2F(9.8f, 17.4f), br, 2.2f, ss);
    rt->DrawLine(D2D1::Point2F(9.8f, 17.4f), D2D1::Point2F(19.2f, 7.2f), br, 2.2f, ss);
}

inline void DrawCross(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                      float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    br->SetColor(col);
    rt->DrawLine(D2D1::Point2F(6.5f, 6.5f), D2D1::Point2F(17.5f, 17.5f), br, 2.0f, ss);
    rt->DrawLine(D2D1::Point2F(17.5f, 6.5f), D2D1::Point2F(6.5f, 17.5f), br, 2.0f, ss);
}

inline void DrawRefresh(ID2D1RenderTarget* rt, ID2D1Factory* fac, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                        float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    br->SetColor(col);
    ID2D1PathGeometry* g = nullptr;
    if (SUCCEEDED(fac->CreatePathGeometry(&g)) && g) {
        ID2D1GeometrySink* s = nullptr;
        if (SUCCEEDED(g->Open(&s)) && s) {
            s->BeginFigure(D2D1::Point2F(19.2f, 8.4f), D2D1_FIGURE_BEGIN_HOLLOW);
            s->AddArc(D2D1::ArcSegment(D2D1::Point2F(19.6f, 14.6f), D2D1::SizeF(7.8f, 7.8f),
                                       0.0f, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
            s->EndFigure(D2D1_FIGURE_END_OPEN);
            s->Close();
            s->Release();
        }
        rt->DrawGeometry(g, br, 1.85f, ss);
        g->Release();
    }
    rt->DrawLine(D2D1::Point2F(19.6f, 4.0f), D2D1::Point2F(19.6f, 8.8f), br, 1.85f, ss);
    rt->DrawLine(D2D1::Point2F(19.6f, 8.8f), D2D1::Point2F(14.8f, 8.8f), br, 1.85f, ss);
}

inline void DrawSun(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                    float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    D2D1_ELLIPSE e = D2D1::Ellipse(D2D1::Point2F(12.0f, 12.0f), 4.2f, 4.2f);
    br->SetColor(WithAlpha(col, 0.22f)); rt->FillEllipse(e, br);
    br->SetColor(col); rt->DrawEllipse(e, br, 1.75f, ss);
    const float rays[8][4] = {
        {12.0f, 2.6f, 12.0f, 4.8f}, {12.0f, 19.2f, 12.0f, 21.4f},
        {2.6f, 12.0f, 4.8f, 12.0f}, {19.2f, 12.0f, 21.4f, 12.0f},
        {5.4f, 5.4f, 6.9f, 6.9f},   {17.1f, 17.1f, 18.6f, 18.6f},
        {18.6f, 5.4f, 17.1f, 6.9f}, {6.9f, 17.1f, 5.4f, 18.6f}
    };
    for (auto& r : rays) rt->DrawLine(D2D1::Point2F(r[0], r[1]), D2D1::Point2F(r[2], r[3]), br, 1.75f, ss);
}

inline void DrawMoon(ID2D1RenderTarget* rt, ID2D1Factory* fac, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                     float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    ID2D1PathGeometry* g = nullptr;
    if (SUCCEEDED(fac->CreatePathGeometry(&g)) && g) {
        ID2D1GeometrySink* s = nullptr;
        if (SUCCEEDED(g->Open(&s)) && s) {
            s->BeginFigure(D2D1::Point2F(12.2f, 4.2f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddArc(D2D1::ArcSegment(D2D1::Point2F(19.8f, 11.8f), D2D1::SizeF(7.8f, 7.8f),
                                       0.0f, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE, D2D1_ARC_SIZE_LARGE));
            s->AddArc(D2D1::ArcSegment(D2D1::Point2F(12.2f, 4.2f), D2D1::SizeF(6.2f, 6.2f),
                                       0.0f, D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            s->Close();
            s->Release();
        }
        br->SetColor(WithAlpha(col, 0.18f)); rt->FillGeometry(g, br);
        br->SetColor(col); rt->DrawGeometry(g, br, 1.75f, ss);
        g->Release();
    }
}

inline void DrawQuit(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, ID2D1StrokeStyle* ss,
                     float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    br->SetColor(col);
    rt->DrawLine(D2D1::Point2F(10.6f, 4.2f), D2D1::Point2F(6.0f, 4.2f), br, 1.75f, ss);
    rt->DrawLine(D2D1::Point2F(6.0f, 4.2f), D2D1::Point2F(4.4f, 5.8f), br, 1.75f, ss);
    rt->DrawLine(D2D1::Point2F(4.4f, 5.8f), D2D1::Point2F(4.4f, 18.2f), br, 1.75f, ss);
    rt->DrawLine(D2D1::Point2F(4.4f, 18.2f), D2D1::Point2F(6.0f, 19.8f), br, 1.75f, ss);
    rt->DrawLine(D2D1::Point2F(6.0f, 19.8f), D2D1::Point2F(10.6f, 19.8f), br, 1.75f, ss);
    rt->DrawLine(D2D1::Point2F(10.2f, 12.0f), D2D1::Point2F(20.0f, 12.0f), br, 1.8f, ss);
    rt->DrawLine(D2D1::Point2F(16.4f, 8.2f), D2D1::Point2F(20.2f, 12.0f), br, 1.8f, ss);
    rt->DrawLine(D2D1::Point2F(20.2f, 12.0f), D2D1::Point2F(16.4f, 15.8f), br, 1.8f, ss);
}

inline void DrawBolt(ID2D1RenderTarget* rt, ID2D1Factory* fac, ID2D1SolidColorBrush* br,
                     float x, float y, float size, D2D1_COLOR_F col) {
    ScopedTransform t(rt, x, y, size);
    ID2D1PathGeometry* g = nullptr;
    if (SUCCEEDED(fac->CreatePathGeometry(&g)) && g) {
        ID2D1GeometrySink* s = nullptr;
        if (SUCCEEDED(g->Open(&s)) && s) {
            s->BeginFigure(D2D1::Point2F(13.5f, 2.0f), D2D1_FIGURE_BEGIN_FILLED);
            s->AddLine(D2D1::Point2F(6.0f, 13.0f));
            s->AddLine(D2D1::Point2F(11.5f, 13.0f));
            s->AddLine(D2D1::Point2F(10.2f, 22.0f));
            s->AddLine(D2D1::Point2F(18.0f, 10.8f));
            s->AddLine(D2D1::Point2F(12.5f, 10.8f));
            s->EndFigure(D2D1_FIGURE_END_CLOSED);
            s->Close();
            s->Release();
        }
        br->SetColor(col);
        rt->FillGeometry(g, br);
        g->Release();
    }
}

} // namespace d2d_icons
} // namespace checore
