#pragma once

#include <algorithm>
#include <cmath>
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>

// Colours and drawing primitives for the window.
namespace ui {

constexpr COLORREF BG = RGB(13, 18, 28);
constexpr COLORREF BG_TOP = RGB(17, 24, 37);
constexpr COLORREF PANEL = RGB(21, 30, 46);
constexpr COLORREF PANEL_HOT = RGB(29, 41, 62);
constexpr COLORREF FIELD = RGB(16, 23, 36);
constexpr COLORREF BORDER = RGB(45, 63, 92);
constexpr COLORREF TRACK = RGB(31, 43, 64);
constexpr COLORREF TEXT = RGB(228, 234, 243);
constexpr COLORREF DIM = RGB(140, 160, 188);
constexpr COLORREF FAINT = RGB(98, 118, 146);
constexpr COLORREF AMBER = RGB(242, 188, 74);
constexpr COLORREF AMBER_DARK = RGB(190, 142, 40);
constexpr COLORREF BLUE = RGB(88, 162, 232);
constexpr COLORREF GREEN = RGB(118, 198, 124);
constexpr COLORREF RED = RGB(226, 96, 86);
constexpr COLORREF WHITE = RGB(255, 255, 255);

inline Gdiplus::Color color(COLORREF c, double alpha = 1.0)
{
    return Gdiplus::Color(static_cast<BYTE>(std::clamp(alpha, 0.0, 1.0) * 255.0), GetRValue(c), GetGValue(c), GetBValue(c));
}

inline COLORREF mix(COLORREF a, COLORREF b, double t)
{
    t = std::clamp(t, 0.0, 1.0);
    auto channel = [t](int from, int to) {
        return static_cast<int>(from + (to - from) * t);
    };
    return RGB(
        channel(GetRValue(a), GetRValue(b)),
        channel(GetGValue(a), GetGValue(b)),
        channel(GetBValue(a), GetBValue(b)));
}

// Moves a value towards its target at a rate that doesn't depend on the frame
// rate. Every animation in the window is one of these.
inline void ease(double &value, double target, double dt, double rate)
{
    value += (target - value) * (1.0 - std::exp(-dt * rate));
    if (std::abs(target - value) < 0.001) {
        value = target;
    }
}

// Timed curves, for motion that has to start and finish on a schedule.
inline double progress(double time, double delay, double duration)
{
    return std::clamp((time - delay) / duration, 0.0, 1.0);
}

inline double ease_out_cubic(double t)
{
    auto u = 1.0 - t;
    return 1.0 - u * u * u;
}

inline double ease_out_quint(double t)
{
    auto u = 1.0 - t;
    return 1.0 - u * u * u * u * u;
}

// Overshoots a touch before settling, like something with a little weight to it.
inline double ease_out_back(double t)
{
    constexpr auto c = 1.4;
    auto u = t - 1.0;
    return 1.0 + (c + 1.0) * u * u * u + c * u * u;
}

inline int width(const RECT &r)
{
    return r.right - r.left;
}

inline int height(const RECT &r)
{
    return r.bottom - r.top;
}

inline RECT inset(const RECT &r, int x, int y)
{
    return {r.left + x, r.top + y, r.right - x, r.bottom - y};
}

inline void fill(Gdiplus::Graphics &g, const RECT &r, COLORREF c, double alpha = 1.0)
{
    Gdiplus::SolidBrush brush(color(c, alpha));
    g.FillRectangle(&brush, static_cast<INT>(r.left), static_cast<INT>(r.top), width(r), height(r));
}

// A box with its corners cut off instead of rounded.
inline void chamfer(Gdiplus::Graphics &g, const RECT &r, int cut, COLORREF fill, COLORREF edge, double alpha = 1.0)
{
    auto left = static_cast<Gdiplus::REAL>(r.left);
    auto top = static_cast<Gdiplus::REAL>(r.top);
    auto right = static_cast<Gdiplus::REAL>(r.right);
    auto bottom = static_cast<Gdiplus::REAL>(r.bottom);
    auto c = static_cast<Gdiplus::REAL>(cut);

    Gdiplus::PointF points[] = {
        {left + c, top}, {right - c, top}, {right, top + c}, {right, bottom - c},
        {right - c, bottom}, {left + c, bottom}, {left, bottom - c}, {left, top + c}
    };

    Gdiplus::SolidBrush brush(color(fill, alpha));
    g.FillPolygon(&brush, points, static_cast<INT>(std::size(points)));
    if (edge != fill) {
        Gdiplus::Pen pen(color(edge, alpha));
        g.DrawPolygon(&pen, points, static_cast<INT>(std::size(points)));
    }
}

// Just the outline of a chamfered box, for the keyboard focus ring.
inline void chamfer_outline(Gdiplus::Graphics &g, const RECT &r, int cut, COLORREF c, double alpha, double thickness)
{
    auto left = static_cast<Gdiplus::REAL>(r.left);
    auto top = static_cast<Gdiplus::REAL>(r.top);
    auto right = static_cast<Gdiplus::REAL>(r.right);
    auto bottom = static_cast<Gdiplus::REAL>(r.bottom);
    auto k = static_cast<Gdiplus::REAL>(cut);

    Gdiplus::PointF points[] = {
        {left + k, top}, {right - k, top}, {right, top + k}, {right, bottom - k},
        {right - k, bottom}, {left + k, bottom}, {left, bottom - k}, {left, top + k}
    };
    Gdiplus::Pen pen(color(c, alpha), static_cast<Gdiplus::REAL>(thickness));
    pen.SetLineJoin(Gdiplus::LineJoinMiter);
    g.DrawPolygon(&pen, points, static_cast<INT>(std::size(points)));
}

// A bar with fully rounded ends.
inline void pill(Gdiplus::Graphics &g, const RECT &r, COLORREF c, double alpha = 1.0)
{
    INT d = height(r);
    if (width(r) < d) {
        return;
    }

    Gdiplus::GraphicsPath path;
    path.AddArc(static_cast<INT>(r.left), static_cast<INT>(r.top), d, d, 90.0f, 180.0f);
    path.AddArc(static_cast<INT>(r.right) - d, static_cast<INT>(r.top), d, d, 270.0f, 180.0f);
    path.CloseFigure();

    Gdiplus::SolidBrush brush(color(c, alpha));
    g.FillPath(&brush, &path);
}

inline void disc(Gdiplus::Graphics &g, int x, int y, int radius, COLORREF c, double alpha = 1.0)
{
    Gdiplus::SolidBrush brush(color(c, alpha));
    g.FillEllipse(&brush, x - radius, y - radius, radius * 2, radius * 2);
}

inline void ring(Gdiplus::Graphics &g, int x, int y, int radius, int thickness, COLORREF c, double alpha = 1.0)
{
    Gdiplus::Pen pen(color(c, alpha), static_cast<Gdiplus::REAL>(thickness));
    g.DrawEllipse(&pen, x - radius, y - radius, radius * 2, radius * 2);
}

inline void arc(Gdiplus::Graphics &g, int x, int y, int radius, int thickness, double start, double sweep, COLORREF c, double alpha = 1.0)
{
    Gdiplus::Pen pen(color(c, alpha), static_cast<Gdiplus::REAL>(thickness));
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    g.DrawArc(&pen, x - radius, y - radius, radius * 2, radius * 2, static_cast<Gdiplus::REAL>(start), static_cast<Gdiplus::REAL>(sweep));
}

inline void line(Gdiplus::Graphics &g, double x1, double y1, double x2, double y2, int thickness, COLORREF c, double alpha = 1.0)
{
    Gdiplus::Pen pen(color(c, alpha), static_cast<Gdiplus::REAL>(thickness));
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    g.DrawLine(&pen, static_cast<Gdiplus::REAL>(x1), static_cast<Gdiplus::REAL>(y1), static_cast<Gdiplus::REAL>(x2), static_cast<Gdiplus::REAL>(y2));
}

// Warning triangle with an exclamation mark, fitted into a square.
inline void warning_sign(Gdiplus::Graphics &g, int x, int y, int size, COLORREF c, COLORREF mark)
{
    auto left = static_cast<Gdiplus::REAL>(x);
    auto top = static_cast<Gdiplus::REAL>(y);
    auto s = static_cast<Gdiplus::REAL>(size);

    Gdiplus::PointF points[] = {
        {left + s / 2, top + s * 0.06f}, {left + s, top + s * 0.94f}, {left, top + s * 0.94f}
    };
    Gdiplus::SolidBrush brush(color(c));
    g.FillPolygon(&brush, points, static_cast<INT>(std::size(points)));

    auto thickness = std::max(1, size / 9);
    line(g, left + s / 2, top + s * 0.38, left + s / 2, top + s * 0.62, thickness, mark);
    line(g, left + s / 2, top + s * 0.78, left + s / 2, top + s * 0.79, thickness, mark);
}

}
