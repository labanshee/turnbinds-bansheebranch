#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>
#include <windows.h>
#include <objidl.h>
#include <gdiplus.h>
#include "ui.hpp"

// The wave: the app icon, the surge that washes the window in on startup, and
// the lighter wash that plays when leaving Settings. Drawn in the manner of a
// woodblock print: flat bands of blue, fine light lines that follow the water,
// and cream foam breaking into claws at the crest.

namespace wave {

constexpr COLORREF DEEP = RGB(20, 46, 90);
constexpr COLORREF BODY = RGB(34, 74, 132);
constexpr COLORREF LINE = RGB(108, 158, 214);
constexpr COLORREF FOAM = RGB(244, 236, 218);
constexpr COLORREF SUN = ui::AMBER;

constexpr double PI = 3.14159265358979323846;

// Startup: the crest crosses in SURGE_TRAVEL seconds; the water it leaves
// has drained and the icon settled by SURGE_LENGTH.
constexpr double SURGE_TRAVEL = 1.2;
constexpr double SURGE_LENGTH = 1.75;

// Leaving Settings: the sheet crosses in WASH_TRAVEL, and its last bubbles
// are gone by WASH_LENGTH. A second exit soon after the last one gets the
// quick, faint version, so going in and out never feels like waiting.
constexpr double WASH_TRAVEL = 0.5;
constexpr double WASH_LENGTH = 0.72;
constexpr double WASH_QUICK_TRAVEL = 0.33;
constexpr double WASH_QUICK_LENGTH = 0.5;

inline Gdiplus::PointF point(double x, double y)
{
    return {static_cast<Gdiplus::REAL>(x), static_cast<Gdiplus::REAL>(y)};
}

inline double smoothstep(double t)
{
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

// A cheap, stable pseudo-random number in [0, 1) for each index, so the foam
// looks scattered but is the same on every frame.
inline double noise(int i, int salt = 0)
{
    auto x = static_cast<std::uint32_t>(i * 374761393 + salt * 668265263);
    x = (x ^ (x >> 13)) * 1274126177u;
    x ^= x >> 16;
    return (x & 0xffffff) / static_cast<double>(0x1000000);
}

// The curl: a band wound into a spiral that thins as it turns inward. Angles
// are in degrees, clockwise on screen from the right, so it starts at the
// base on the lower left, rises over the crest and curls down into the middle.
struct Curl
{
    static constexpr double START = 150.0;
    static constexpr double END = 490.0;

    double cx;
    double cy;
    double size;

    // How far round the lip has curled; the icon's is fully curled.
    double end = END;

    // Ripples running along the outer surface, as a fraction of the size.
    double ripple = 0.0;
    double phase = 0.0;

    double radius(double a) const
    {
        return 0.48 * size * std::exp(-0.264 * (a - START) * PI / 180.0);
    }

    double width(double a) const
    {
        auto w = 0.36 * size * std::exp(-0.37 * (a - START) * PI / 180.0);
        return w * std::sqrt(std::clamp((end - a) / 45.0, 0.0, 1.0));
    }

    // `across` runs from -1 on the inner edge to 1 on the outer edge.
    Gdiplus::PointF at(double a, double across) const
    {
        auto r = radius(a) + across * width(a) / 2.0;
        if (ripple > 0.0 && across > 0.0) {
            // Strongest over the back and crest, gone by the lip.
            auto fade = std::clamp((end - 40.0 - a) / 120.0, 0.0, 1.0);
            r += across * ripple * size * fade * (std::sin(a * PI / 180.0 * 9.0 - phase) + 0.5 * std::sin(a * PI / 180.0 * 17.0 - 1.7 * phase));
        }
        auto t = a * PI / 180.0;
        return point(cx + r * std::cos(t), cy + r * std::sin(t));
    }

    Gdiplus::PointF out(double a) const
    {
        auto t = a * PI / 180.0;
        return point(std::cos(t), std::sin(t));
    }

    // The direction the water travels along the curl.
    Gdiplus::PointF ahead(double a) const
    {
        auto t = a * PI / 180.0;
        return point(-std::sin(t), std::cos(t));
    }

    void body(Gdiplus::GraphicsPath &path, double step) const
    {
        std::vector<Gdiplus::PointF> points;
        for (auto a = START; a < end; a += step) {
            points.push_back(at(a, 1.0));
        }
        points.push_back(at(end, 0.0));
        for (auto a = end - step; a > START; a -= step) {
            points.push_back(at(a, -1.0));
        }
        points.push_back(at(START, -1.0));
        path.AddPolygon(points.data(), static_cast<INT>(points.size()));
    }

    // Light lines following the turn of the water, as cut into a woodblock.
    void lines(Gdiplus::Graphics &g, const std::vector<double> &offsets, double thickness, double alpha, double stop = -1.0) const
    {
        Gdiplus::Pen pen(ui::color(LINE, alpha), static_cast<Gdiplus::REAL>(thickness));
        pen.SetStartCap(Gdiplus::LineCapRound);
        pen.SetEndCap(Gdiplus::LineCapRound);
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        for (auto offset : offsets) {
            std::vector<Gdiplus::PointF> points;
            for (auto a = START + 8.0; a < (stop < 0.0 ? end - 75.0 : stop); a += 3.0) {
                points.push_back(at(a, offset));
            }
            g.DrawLines(&pen, points.data(), static_cast<INT>(points.size()));
        }
    }

    // Foam riding the crest: thickest over the top, tapering at both ends.
    void foam(Gdiplus::Graphics &g, double depth, double step, double from = 222.0, double to = 452.0) const
    {
        std::vector<Gdiplus::PointF> points;
        auto thickness = [&](double a) {
            auto rise = smoothstep((a - from) / 60.0);
            auto fall = smoothstep((to - a) / 90.0);
            return std::min(depth * size * rise * fall, 0.8 * width(a));
        };
        for (auto a = from; a <= to; a += step) {
            points.push_back(at(a, 1.0));
        }
        for (auto a = to; a >= from; a -= step) {
            auto r = radius(a) + width(a) / 2.0 - thickness(a);
            auto t = a * PI / 180.0;
            points.push_back(point(cx + r * std::cos(t), cy + r * std::sin(t)));
        }
        Gdiplus::SolidBrush brush(ui::color(FOAM));
        g.FillPolygon(&brush, points.data(), static_cast<INT>(points.size()));
    }

    // One claw of foam: a talon reaching forward off the lip and hooking
    // down at the tip, the way the spray is drawn in the Great Wave.
    void claw(Gdiplus::GraphicsPath &path, double a, double length, double base) const
    {
        auto b = at(a, 0.7);
        auto n = out(a);
        auto f = ahead(a);
        // Reach mostly forward, a little outward; the hook turns clockwise.
        auto dx = 0.55 * n.X + 0.85 * f.X;
        auto dy = 0.55 * n.Y + 0.85 * f.Y;
        auto k = std::hypot(dx, dy);
        dx /= k;
        dy /= k;
        auto p = [&](double u, double v) {
            return point(b.X + dx * u - dy * v, b.Y + dy * u + dx * v);
        };
        auto L = length;
        auto w = base;

        path.StartFigure();
        path.AddBezier(p(0.0, -w), p(0.5 * L, -0.9 * w), p(1.05 * L, -0.05 * L), p(0.86 * L, 0.42 * L));
        path.AddBezier(p(0.86 * L, 0.42 * L), p(0.8 * L, 0.12 * L), p(0.45 * L, w + 0.04 * L), p(0.0, w));
        path.CloseFigure();
    }

    // A hand of talons along the lip, longest in the middle of the reach,
    // filled together in one go.
    void claws(Gdiplus::Graphics &g, double from, double to, int count, double length, double base, int salt = 0, double flex = -1.0) const
    {
        Gdiplus::GraphicsPath path(Gdiplus::FillModeWinding);
        for (int i = 0; i < count; ++i) {
            auto s = count == 1 ? 0.5 : i / (count - 1.0);
            auto a = from + (to - from) * s;
            auto reach = (0.55 + 0.45 * std::sin(PI * std::pow(s, 0.8))) * (salt ? 0.8 + 0.4 * noise(i, salt) : 1.0);
            // In motion each talon reaches and sways on its own beat.
            if (flex >= 0.0) {
                reach *= 1.0 + 0.14 * std::sin(flex * 7.0 + i * 1.9 + salt);
                a += 3.0 * std::sin(flex * 5.0 + i * 2.3 + salt);
            }
            claw(path, a, length * size * reach, base * size * reach);
        }
        Gdiplus::SolidBrush brush(ui::color(FOAM));
        g.FillPath(&brush, &path);
    }
};

// The icon: the curl breaking in front of an amber sun. Small sizes drop the
// detail that would only turn to mush, rather than shrinking it.
inline void draw_icon(Gdiplus::Graphics &g, double x, double y, double size)
{
    auto state = g.Save();
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

    auto level = size < 26.0 ? 1 : size < 44.0 ? 2 : 3;
    auto r = size * 0.48;
    auto cx = x + size / 2.0;
    auto cy = y + size / 2.0;

    Gdiplus::GraphicsPath disc;
    disc.AddEllipse(static_cast<Gdiplus::REAL>(cx - r), static_cast<Gdiplus::REAL>(cy - r), static_cast<Gdiplus::REAL>(2 * r), static_cast<Gdiplus::REAL>(2 * r));
    Gdiplus::SolidBrush sun(ui::color(SUN));
    g.FillPath(&sun, &disc);
    g.SetClip(&disc, Gdiplus::CombineModeIntersect);

    Curl curl{x + 0.54 * size, y + 0.47 * size, size * 0.98};
    Gdiplus::SolidBrush deep(ui::color(DEEP));

    // The sea the wave rises out of: high on the left, where the curl grows
    // from it, then settling to a swell on the right.
    Gdiplus::GraphicsPath sea;
    sea.AddBezier(point(x - 0.02 * size, y + 0.6 * size), point(x + 0.2 * size, y + 0.58 * size), point(x + 0.36 * size, y + 0.68 * size), point(x + 0.56 * size, y + 0.77 * size));
    sea.AddBezier(point(x + 0.56 * size, y + 0.77 * size), point(x + 0.72 * size, y + 0.84 * size), point(x + 0.86 * size, y + 0.8 * size), point(x + size, y + 0.75 * size));
    sea.AddLine(point(x + size, y + size), point(x - 0.02 * size, y + size));
    sea.CloseFigure();
    g.FillPath(&deep, &sea);

    Gdiplus::GraphicsPath body;
    curl.body(body, level == 1 ? 6.0 : 2.0);
    g.FillPath(&deep, &body);

    if (level >= 3) {
        curl.lines(g, {0.3, -0.35}, std::max(1.0, size * 0.018), 0.75);
    }
    if (level >= 2) {
        curl.foam(g, 0.075, 2.0);
        if (level >= 3) {
            curl.claws(g, 300.0, 400.0, 5, 0.15, 0.03);
        } else {
            curl.claws(g, 305.0, 385.0, 3, 0.15, 0.035);
        }
    } else {
        curl.foam(g, 0.09, 6.0, 230.0, 400.0);
    }

    g.Restore(state);
}

// Fills a shape whose colour fades across x as `alpha(x)` says, sampled at
// a handful of stops.
template <typename F>
inline Gdiplus::LinearGradientBrush *fading(COLORREF c, double left, double right, F &&alpha)
{
    constexpr int STOPS = 12;
    Gdiplus::Color colors[STOPS];
    Gdiplus::REAL positions[STOPS];
    for (int i = 0; i < STOPS; ++i) {
        auto s = i / (STOPS - 1.0);
        colors[i] = ui::color(c, alpha(left + (right - left) * s));
        positions[i] = static_cast<Gdiplus::REAL>(s);
    }
    auto brush = new Gdiplus::LinearGradientBrush(point(left - 1.0, 0.0), point(std::max(right, left + 2.0) + 1.0, 0.0), colors[0], colors[STOPS - 1]);
    brush->SetInterpolationColors(colors, positions, STOPS);
    // Past either end it holds its end colours rather than starting over.
    brush->SetWrapMode(Gdiplus::WrapModeTileFlipX);
    return brush;
}

// Foam bubbles, gathered up and filled a few at a time: one fill per step of
// transparency instead of one per bubble, which is what makes them cheap.
struct Dots
{
    static constexpr int LEVELS = 10;
    Gdiplus::GraphicsPath paths[LEVELS] = {
        Gdiplus::GraphicsPath(Gdiplus::FillModeWinding), Gdiplus::GraphicsPath(Gdiplus::FillModeWinding),
        Gdiplus::GraphicsPath(Gdiplus::FillModeWinding), Gdiplus::GraphicsPath(Gdiplus::FillModeWinding),
        Gdiplus::GraphicsPath(Gdiplus::FillModeWinding), Gdiplus::GraphicsPath(Gdiplus::FillModeWinding),
        Gdiplus::GraphicsPath(Gdiplus::FillModeWinding), Gdiplus::GraphicsPath(Gdiplus::FillModeWinding),
        Gdiplus::GraphicsPath(Gdiplus::FillModeWinding), Gdiplus::GraphicsPath(Gdiplus::FillModeWinding),
    };
    bool used[LEVELS] = {};

    void add(double x, double y, double r, double alpha)
    {
        if (r <= 0.1 || alpha <= 0.02) {
            return;
        }
        auto level = std::clamp(static_cast<int>(alpha * LEVELS), 0, LEVELS - 1);
        paths[level].AddEllipse(static_cast<Gdiplus::REAL>(x - r), static_cast<Gdiplus::REAL>(y - r), static_cast<Gdiplus::REAL>(2 * r), static_cast<Gdiplus::REAL>(2 * r));
        used[level] = true;
    }

    void fill(Gdiplus::Graphics &g, COLORREF c)
    {
        for (int i = 0; i < LEVELS; ++i) {
            if (used[i]) {
                Gdiplus::SolidBrush brush(ui::color(c, (i + 0.5) / LEVELS));
                g.FillPath(&brush, &paths[i]);
            }
        }
    }
};

// The startup surge, drawn afresh every frame so that it lives: the lip
// curls over as it comes, ripples run along it, its talons reach and flex,
// and behind it the sea drains away column by column, leaving foam to
// dissolve on the page it has uncovered.
struct Surge
{
    int width = 0;
    int height = 0;

    double size() const
    {
        return 1.12 * height;
    }

    // The middle of the curl at time t.
    double crest(double t) const
    {
        auto u = std::clamp(t / SURGE_TRAVEL, 0.0, 1.0);
        // Already moving at the start, a touch quicker through the middle.
        auto m = 0.6 * u + 0.4 * (0.5 - 0.5 * std::cos(PI * u));
        auto from = -0.45 * size();
        auto to = width + 0.65 * size();
        return from + (to - from) * m;
    }

    Curl curl(double t) const
    {
        Curl c{crest(t), 0.0, size() * (1.0 + 0.012 * std::sin(t * 5.0))};
        // It comes in pitching forward and curls right over as it crosses,
        // then throws its lip out further as it goes.
        auto build = smoothstep(t / (0.6 * SURGE_TRAVEL));
        auto pitch = smoothstep((t - 0.55 * SURGE_TRAVEL) / (0.45 * SURGE_TRAVEL));
        c.end = 365.0 + 125.0 * build + 25.0 * pitch;
        c.ripple = 0.012;
        c.phase = t * 16.0;
        // Keep the crest just over the top of the window throughout: the line
        // where the page is uncovered runs down inside it.
        c.cy = -0.035 * height + c.radius(270.0) + c.width(270.0) / 2.0;
        return c;
    }

    // When the point `offset` along from the crest passes x.
    double passes(double x, double offset) const
    {
        if (crest(SURGE_TRAVEL) + offset < x) {
            return 1e9;
        }
        double lo = -1.0, hi = SURGE_TRAVEL;
        for (int i = 0; i < 28; ++i) {
            auto mid = (lo + hi) / 2.0;
            (crest(std::max(mid, 0.0)) + offset < x ? lo : hi) = mid;
        }
        return hi;
    }

    // The back of the crest, where the sea behind starts to fall away.
    double back() const
    {
        return -0.4 * size();
    }

    // Left of this outline the page has been uncovered. It runs down the
    // middle of the curl's back and then straight down through the sea, so
    // there's always solid water over it.
    std::vector<POINT> cut(double t) const
    {
        auto c = curl(t);
        std::vector<POINT> points;
        auto top = c.at(270.0, 0.0);
        points.push_back({-100000, -16});
        points.push_back({std::lround(top.X), -16});
        for (auto a = 270.0; a >= Curl::START; a -= 4.0) {
            auto p = c.at(a, 0.0);
            points.push_back({std::lround(p.X), std::lround(p.Y)});
        }
        auto base = c.at(Curl::START, 0.0);
        points.push_back({std::lround(base.X), height + 16});
        points.push_back({-100000, height + 16});
        return points;
    }

    // The sea behind the crest at x, by how long ago the crest passed it:
    // high water at first, falling away to nothing, with ripples on top.
    double surface(double x, double t, double crest_y, double *alpha = nullptr) const
    {
        auto H = static_cast<double>(height);
        auto since = std::max(0.0, t - passes(x, back()));
        auto drain = 1.0 - std::exp(-since / 0.13);
        auto y = crest_y + (1.04 * H - crest_y) * std::pow(drain, 0.85);
        auto calm = 1.0 - 0.7 * drain;
        y += calm * H * (0.022 * std::sin(x / H * 7.0 - t * 9.0) + 0.011 * std::sin(x / H * 15.0 + t * 13.0));
        if (alpha != nullptr) {
            *alpha = 1.0 - smoothstep((since - 0.12) / 0.4);
        }
        return y;
    }
};

template <typename F>
inline void draw_surge(HDC frame, const Surge &surge, double t, F &&cover)
{
    auto W = static_cast<double>(surge.width);
    auto H = static_cast<double>(surge.height);
    auto curl = surge.curl(t);
    auto G = curl.size;

    // Ahead of the wave the page isn't there yet.
    {
        auto cut = surge.cut(t);
        auto revealed = CreatePolygonRgn(cut.data(), static_cast<int>(cut.size()), WINDING);
        auto ahead = CreateRectRgn(0, 0, surge.width, surge.height);
        CombineRgn(ahead, ahead, revealed, RGN_DIFF);
        SelectClipRgn(frame, ahead);
        cover(frame);
        SelectClipRgn(frame, nullptr);
        DeleteObject(ahead);
        DeleteObject(revealed);
    }

    Gdiplus::Graphics g(frame);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

    // The sea behind the crest, sampled across the window.
    auto crest = curl.at(214.0, 1.0);
    auto left = std::min(static_cast<double>(crest.X) - 1.0, -8.0);
    auto step = std::max(4.0, H / 60.0);
    std::vector<Gdiplus::PointF> surface;
    std::vector<double> alphas;
    for (double x = left; x < crest.X; x += step) {
        double alpha;
        surface.push_back(point(x, surge.surface(x, t, crest.Y, &alpha)));
        alphas.push_back(alpha);
    }
    surface.push_back(crest);
    alphas.push_back(1.0);
    auto water_alpha = [&](double x) {
        if (x >= crest.X) {
            return 1.0;
        }
        auto i = std::clamp(static_cast<int>((x - left) / step), 0, static_cast<int>(alphas.size()) - 1);
        return alphas[i];
    };

    // Where the face drops from under the lip. Until the lip has come right
    // round it's high under the crest; once curled, the barrel opens below.
    auto a_face = std::min(452.0, curl.end - 28.0);
    auto lip = curl.at(a_face, a_face > 440.0 ? 0.0 : -0.6);
    auto foot = point(curl.cx + 0.24 * H, H + 2.0);
    auto inner = curl.at(Curl::START, -1.0);

    Gdiplus::GraphicsPath sea;
    {
        std::vector<Gdiplus::PointF> points;
        points.push_back(point(left, H + 2.0));
        points.insert(points.end(), surface.begin(), surface.end());
        for (auto a = 214.0; a >= Curl::START; a -= 3.0) {
            points.push_back(curl.at(a, 1.0));
        }
        points.push_back(inner);
        sea.AddLines(points.data(), static_cast<INT>(points.size()));
        // The back of the hollow, then the face, leaning out to its foot.
        sea.AddBezier(inner, point(inner.X + 0.2 * G, inner.Y + 0.1 * G), point(lip.X - 0.12 * G, lip.Y + 0.18 * G), lip);
        sea.AddBezier(lip, point(lip.X - 0.04 * H, lip.Y + 0.35 * (foot.Y - lip.Y)), point(foot.X - 0.16 * H, foot.Y - 0.08 * H), foot);
        sea.CloseFigure();
    }
    // Fades span the whole sea, out past the face, so no colour stop falls short.
    auto right = static_cast<double>(foot.X) + H;
    {
        std::unique_ptr<Gdiplus::LinearGradientBrush> brush(fading(DEEP, left, right, water_alpha));
        g.FillPath(brush.get(), &sea);
    }

    // A lighter band along the surface, and the light lines, all drifting at
    // their own pace. The deep water underneath was filled above, so each
    // pixel is only painted twice at most.
    {
        auto state = g.Save();
        g.SetClip(&sea, Gdiplus::CombineModeIntersect);

        auto band_y = [&](double x, double y) {
            return y + H * (0.2 + 0.035 * std::sin(x / H * 4.0 - t * 3.0));
        };
        // Along the surface and back under it, then on under the curl to the face.
        std::vector<Gdiplus::PointF> band = surface;
        for (double x = crest.X; x < foot.X + step; x += step) {
            band.push_back(point(x, crest.Y - 0.05 * H));
        }
        for (double x = foot.X + step; x > crest.X; x -= step) {
            band.push_back(point(x, band_y(x, crest.Y)));
        }
        for (auto p = surface.rbegin(); p != surface.rend(); ++p) {
            band.push_back(point(p->X, band_y(p->X, p->Y)));
        }
        {
            std::unique_ptr<Gdiplus::LinearGradientBrush> top(fading(BODY, left, right, water_alpha));
            g.FillPolygon(top.get(), band.data(), static_cast<INT>(band.size()));
        }

        std::unique_ptr<Gdiplus::LinearGradientBrush> lines(fading(LINE, left, right, [&](double x) { return 0.42 * water_alpha(x); }));
        Gdiplus::Pen pen(lines.get(), static_cast<Gdiplus::REAL>(std::max(1.0, 0.009 * H)));
        pen.SetStartCap(Gdiplus::LineCapRound);
        pen.SetEndCap(Gdiplus::LineCapRound);
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        for (int i = 1; i <= 8; ++i) {
            std::vector<Gdiplus::PointF> line;
            auto depth = 0.072 * H * i;
            auto drift = t * (2.0 + 0.6 * i) + i * 1.3;
            for (auto &p : surface) {
                line.push_back(point(p.X, p.Y + depth + 0.012 * H * std::sin(p.X / H * 6.0 - drift)));
            }
            for (double x = crest.X + step; x < foot.X; x += step) {
                line.push_back(point(x, crest.Y + depth + 0.012 * H * std::sin(x / H * 6.0 - drift)));
            }
            g.DrawLines(&pen, line.data(), static_cast<INT>(line.size()));
        }
        g.Restore(state);
    }

    // Lace on the falling surface.
    if (surface.size() > 2) {
        std::unique_ptr<Gdiplus::LinearGradientBrush> lace(fading(FOAM, left, right, [&](double x) { return 0.85 * water_alpha(x); }));
        Gdiplus::Pen pen(lace.get(), static_cast<Gdiplus::REAL>(std::max(1.0, 0.011 * H)));
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        std::vector<Gdiplus::PointF> line;
        for (auto &p : surface) {
            line.push_back(point(p.X, p.Y + 0.004 * H));
        }
        g.DrawLines(&pen, line.data(), static_cast<INT>(line.size()));
    }

    // The calm sea in front, rising into the trough before the face.
    {
        std::vector<Gdiplus::PointF> points;
        auto start = foot.X - 0.1 * H;
        for (double x = start; x < W + step; x += step) {
            auto rise = std::min(1.0, std::exp(-(x - foot.X) / (0.3 * H)));
            points.push_back(point(x, H - H * (0.055 + 0.03 * rise) + 0.01 * H * std::sin(x / H * 10.0 - t * 8.0)));
        }
        if (points.size() > 1) {
            auto top = points;
            points.push_back(point(W + step, H + 2.0));
            points.push_back(point(start, H + 2.0));
            Gdiplus::SolidBrush brush(ui::color(DEEP));
            g.FillPolygon(&brush, points.data(), static_cast<INT>(points.size()));
            Gdiplus::Pen pen(ui::color(FOAM, 0.5), static_cast<Gdiplus::REAL>(std::max(1.0, 0.007 * H)));
            g.DrawLines(&pen, top.data(), static_cast<INT>(top.size()));
        }
    }

    // The curl itself.
    {
        Gdiplus::GraphicsPath body;
        curl.body(body, 0.75);
        Gdiplus::LinearGradientBrush water(point(0.0, -1.0), point(0.0, H + 1.0), ui::color(BODY), ui::color(DEEP));
        g.FillPath(&water, &body);
        curl.lines(g, {0.45 + 0.06 * std::sin(t * 3.1), -0.05 + 0.08 * std::sin(t * 2.3 + 1.0), -0.5 + 0.06 * std::sin(t * 2.7 + 2.0)}, std::max(1.0, 0.009 * H), 0.55);
        curl.foam(g, 0.06, 0.75, 205.0, curl.end - 35.0);
        auto from = std::max(282.0, curl.end - 205.0);
        auto to = curl.end - 68.0;
        auto span = to - from;
        if (span > 4.0) {
            curl.claws(g, from + 6.0, to + 4.0, std::max(2, static_cast<int>(span / 14.0)), 0.06, 0.012, 21, t);
            curl.claws(g, from, to, std::max(2, static_cast<int>(span / 16.0)), 0.13, 0.024, 17, t + 0.4);
        }
    }

    Dots dots;

    // Whitewater churning at the foot of the face.
    for (int i = 0; i < 40; ++i) {
        auto cycle = std::fmod(t * (1.4 + noise(i, 40)) + noise(i, 41), 1.0);
        auto x = foot.X - (0.04 + 0.3 * noise(i, 42)) * H + 0.06 * H * cycle;
        auto y = H - 0.02 * H - cycle * (0.12 + 0.12 * noise(i, 43)) * H;
        auto r = (0.005 + 0.009 * noise(i, 44)) * H * (1.0 - 0.6 * cycle);
        dots.add(x, y, r, 0.85 * std::sin(PI * cycle));
    }

    // Foam left behind: it rides the falling water where the crest dropped
    // it and dissolves there, rather than following the wave.
    for (int i = 0; i < 120; ++i) {
        auto x = -0.05 * H + noise(i, 50) * (W + 0.1 * H);
        auto born = surge.passes(x, surge.back()) + 0.03 + 0.12 * noise(i, 51);
        auto life = 0.35 + 0.45 * noise(i, 52);
        auto age = t - born;
        if (age <= 0.0 || age >= life) {
            continue;
        }
        auto k = age / life;
        auto y = surge.surface(x, t, crest.Y) + (0.01 + 0.08 * noise(i, 53)) * H;
        auto r = (0.003 + 0.008 * noise(i, 54)) * H * (1.0 - 0.5 * k);
        dots.add(x, y, r, 0.85 * (1.0 - k) * (1.0 - k));
    }

    // Spray thrown forward off the lip, harder as it pitches over. Each
    // droplet leaves at its own moment and flies on alone.
    constexpr auto DROPS = 90;
    for (int i = 0; i < DROPS; ++i) {
        auto launch = SURGE_TRAVEL * (0.02 + 0.95 * std::pow((i + noise(i, 1)) / DROPS, 0.85));
        auto life = 0.3 + 0.35 * noise(i, 2);
        auto age = t - launch;
        if (age <= 0.0 || age >= life) {
            continue;
        }
        auto from = surge.curl(launch);
        auto tip = from.at(from.end - 40.0 - 50.0 * noise(i, 7), 1.0);
        auto speed = (surge.crest(launch + 0.01) - surge.crest(launch)) / 0.01;
        auto vx = speed * (0.95 + 0.3 * noise(i, 8)) + 0.35 * H;
        auto vy = -(0.3 + 1.0 * noise(i, 9)) * H;
        auto x = tip.X + vx * age;
        auto y = tip.Y + vy * age + 0.5 * 3.4 * H * age * age;
        auto k = age / life;
        dots.add(x, y, (0.004 + 0.011 * noise(i, 10)) * H * (1.0 - 0.4 * k), 0.9 * std::pow(1.0 - k, 1.4));
    }
    dots.fill(g, FOAM);
}

// The wash: a thin sheet of water running back across the window from the
// right, its foam edge shifting as it goes and leaving bubbles to pop where
// it passed. It only ever tints what's under it, so the page can be read and
// used throughout.
inline void draw_wash(HDC frame, int w, int h, double t, bool quick)
{
    auto W = static_cast<double>(w);
    auto H = static_cast<double>(h);
    auto travel = quick ? WASH_QUICK_TRAVEL : WASH_TRAVEL;
    auto strength = quick ? 0.6 : 1.0;
    auto E = 0.2 * H;
    auto B = 0.6 * W;

    // Where the sheet's left edge is at a given time.
    auto place = [&](double time) {
        auto u = std::clamp(time / travel, 0.0, 1.0);
        auto m = 1.0 - std::pow(1.0 - u, 2.2);
        return W + (-(E + B) - W) * m;
    };
    auto X = place(t);
    auto edge = [&](double y) {
        auto v = y / H;
        return X + E * (0.45 + 0.3 * std::sin(2.0 * PI * 0.8 * v + 0.6 + t * 6.0) + 0.15 * std::sin(2.0 * PI * 2.1 * v + 2.1 - t * 9.0));
    };

    Gdiplus::Graphics g(frame);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);

    if (t < travel) {
        std::vector<Gdiplus::PointF> outline;
        for (double y = -2.0; y <= H + 2.0; y += std::max(3.0, H / 80.0)) {
            outline.push_back(point(edge(y), y));
        }
        auto right = X + E + B;
        auto fade = [&](double x) {
            return strength * (1.0 - smoothstep((x - (X + E + 0.2 * B)) / (0.8 * B)));
        };

        auto points = outline;
        points.push_back(point(right, H + 2.0));
        points.push_back(point(right, -2.0));
        {
            std::unique_ptr<Gdiplus::LinearGradientBrush> sheet(fading(BODY, X, right, [&](double x) { return 0.42 * fade(x); }));
            g.FillPolygon(sheet.get(), points.data(), static_cast<INT>(points.size()));
        }

        auto line = [&](double offset, double thickness, COLORREF c, double alpha) {
            std::vector<Gdiplus::PointF> shifted = outline;
            for (auto &p : shifted) {
                p.X += static_cast<Gdiplus::REAL>(offset);
            }
            std::unique_ptr<Gdiplus::LinearGradientBrush> brush(fading(c, X, right, [&](double x) { return alpha * fade(x); }));
            Gdiplus::Pen pen(brush.get(), static_cast<Gdiplus::REAL>(std::max(1.0, thickness)));
            pen.SetLineJoin(Gdiplus::LineJoinRound);
            g.DrawLines(&pen, shifted.data(), static_cast<INT>(shifted.size()));
        };
        line((0.10 + 0.02 * std::sin(t * 7.0)) * H, 0.008 * H, LINE, 0.35);
        line((0.22 + 0.03 * std::sin(t * 5.0 + 1.0)) * H, 0.008 * H, LINE, 0.25);
        line((0.36 + 0.03 * std::sin(t * 4.0 + 2.0)) * H, 0.008 * H, LINE, 0.15);
        line((0.035 + 0.01 * std::sin(t * 11.0)) * H, 0.008 * H, FOAM, 0.4);
        line(0.0, 0.016 * H, FOAM, 0.9);
    }

    // Bubbles dropped where the edge has passed, popping in place.
    Dots dots;
    for (int i = 0; i < 80; ++i) {
        auto y = noise(i, 60) * H;
        auto x = noise(i, 61) * W;
        double lo = 0.0, hi = travel;
        for (int k = 0; k < 20; ++k) {
            auto mid = (lo + hi) / 2.0;
            (place(mid) + 0.45 * E > x ? lo : hi) = mid;
        }
        if (hi >= travel) {
            continue;
        }
        auto born = hi + 0.02 * noise(i, 62);
        auto life = (0.18 + 0.22 * noise(i, 63)) * (quick ? 0.7 : 1.0);
        auto age = t - born;
        if (age <= 0.0 || age >= life) {
            continue;
        }
        auto k = age / life;
        dots.add(x, y, (0.004 + 0.008 * noise(i, 64)) * H * (1.0 - 0.5 * k), strength * 0.8 * (1.0 - k));
    }
    dots.fill(g, FOAM);
}

}
