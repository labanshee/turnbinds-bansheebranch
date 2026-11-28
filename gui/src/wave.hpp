#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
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

// Startup: the surge crosses in SURGE_TRAVEL seconds, and the icon has
// settled by SURGE_LENGTH.
constexpr double SURGE_TRAVEL = 1.2;
constexpr double SURGE_LENGTH = 1.5;

// Leaving Settings. A second exit soon after the last one gets the quick,
// faint version, so going in and out repeatedly never feels like waiting.
constexpr double WASH_LENGTH = 0.55;
constexpr double WASH_QUICK_LENGTH = 0.36;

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

    double radius(double a) const
    {
        return 0.48 * size * std::exp(-0.264 * (a - START) * PI / 180.0);
    }

    double width(double a) const
    {
        auto w = 0.36 * size * std::exp(-0.37 * (a - START) * PI / 180.0);
        return w * std::sqrt(std::clamp((END - a) / 45.0, 0.0, 1.0));
    }

    // `across` runs from -1 on the inner edge to 1 on the outer edge.
    Gdiplus::PointF at(double a, double across) const
    {
        auto r = radius(a) + across * width(a) / 2.0;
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
        for (auto a = START; a < END; a += step) {
            points.push_back(at(a, 1.0));
        }
        points.push_back(at(END, 0.0));
        for (auto a = END - step; a > START; a -= step) {
            points.push_back(at(a, -1.0));
        }
        points.push_back(at(START, -1.0));
        path.AddPolygon(points.data(), static_cast<INT>(points.size()));
    }

    // Light lines following the turn of the water, as cut into a woodblock.
    void lines(Gdiplus::Graphics &g, const std::vector<double> &offsets, double thickness, double alpha, double stop = END - 75.0) const
    {
        Gdiplus::Pen pen(ui::color(LINE, alpha), static_cast<Gdiplus::REAL>(thickness));
        pen.SetStartCap(Gdiplus::LineCapRound);
        pen.SetEndCap(Gdiplus::LineCapRound);
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        for (auto offset : offsets) {
            std::vector<Gdiplus::PointF> points;
            for (auto a = START + 8.0; a < stop; a += 3.0) {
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
    void claw(Gdiplus::Graphics &g, double a, double length, double base, double alpha = 1.0) const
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

        Gdiplus::GraphicsPath path;
        path.AddBezier(p(0.0, -w), p(0.5 * L, -0.9 * w), p(1.05 * L, -0.05 * L), p(0.86 * L, 0.42 * L));
        path.AddBezier(p(0.86 * L, 0.42 * L), p(0.8 * L, 0.12 * L), p(0.45 * L, w + 0.04 * L), p(0.0, w));
        path.CloseFigure();
        Gdiplus::SolidBrush brush(ui::color(FOAM, alpha));
        g.FillPath(&brush, &path);
    }

    // A hand of talons along the lip, longest in the middle of the reach.
    void claws(Gdiplus::Graphics &g, double from, double to, int count, double length, double base, int salt = 0) const
    {
        for (int i = 0; i < count; ++i) {
            auto s = count == 1 ? 0.5 : i / (count - 1.0);
            auto a = from + (to - from) * s;
            auto reach = (0.55 + 0.45 * std::sin(PI * std::pow(s, 0.8))) * (salt ? 0.8 + 0.4 * noise(i, salt) : 1.0);
            claw(g, a, length * size * reach, base * size * reach);
        }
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

// A pre-rendered wave. Drawing it is the costly part, so it's rendered once
// per window size and then only slid across and blended in each frame.
struct Sprite
{
    HBITMAP bitmap = nullptr;
    int width = 0;
    int height = 0;

    // The window size it was made for.
    int for_width = 0;
    int for_height = 0;

    // Surge only: left of this outline (in sprite coordinates) the page has
    // been revealed. It runs through solid water so its hard edge never shows.
    std::vector<POINT> cut;

    // Surge only: where the spray leaves the crest, and the sprite's x for the
    // middle of the curl.
    double lip_x = 0.0;
    double lip_y = 0.0;
    double crest_x = 0.0;
};

inline void release(Sprite &sprite)
{
    if (sprite.bitmap != nullptr) {
        DeleteObject(sprite.bitmap);
    }
    sprite = {};
}

// Creates a cleared premultiplied-alpha bitmap and hands GDI+ a Graphics for it.
template <typename F>
inline bool render(Sprite &sprite, int width, int height, F &&draw)
{
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = width;
    bi.bmiHeader.biHeight = -height;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void *bits = nullptr;
    sprite.bitmap = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (sprite.bitmap == nullptr) {
        return false;
    }
    sprite.width = width;
    sprite.height = height;
    std::fill_n(static_cast<std::uint32_t *>(bits), static_cast<size_t>(width) * height, 0u);

    {
        Gdiplus::Bitmap target(width, height, width * 4, PixelFormat32bppPARGB, static_cast<BYTE *>(bits));
        Gdiplus::Graphics g(&target);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        draw(g, static_cast<std::uint32_t *>(bits));
    }
    GdiFlush();
    return true;
}

// Scales every pixel in column x by fade(x), for water that thins away.
template <typename F>
inline void fade_columns(std::uint32_t *bits, int width, int height, F &&fade)
{
    std::vector<std::uint32_t> scale(width);
    for (int x = 0; x < width; ++x) {
        scale[x] = static_cast<std::uint32_t>(std::lround(std::clamp(fade(x), 0.0, 1.0) * 256.0));
    }
    for (int y = 0; y < height; ++y) {
        auto row = bits + static_cast<size_t>(y) * width;
        for (int x = 0; x < width; ++x) {
            auto s = scale[x];
            if (s >= 256) {
                continue;
            }
            auto p = row[x];
            auto rb = ((p & 0x00ff00ffu) * s >> 8) & 0x00ff00ffu;
            auto ag = (((p >> 8) & 0x00ff00ffu) * s) & 0xff00ff00u;
            row[x] = rb | ag;
        }
    }
}

// The startup surge for a window of w by h: one great curl at the front, the
// sea behind it thinning away to show the page it has washed in.
inline void build_surge(Sprite &sprite, int w, int h)
{
    release(sprite);
    auto H = static_cast<double>(h);
    auto G = 1.12 * H;
    auto T = 1.1 * H;
    Curl curl{T + 0.58 * G, -0.02 * H - 0.141 * G + 0.5 * G, G};

    auto width = static_cast<int>(std::ceil(T + 1.02 * G));
    auto ok = render(sprite, width, h, [&](Gdiplus::Graphics &g, std::uint32_t *bits) {
        // The sea: its surface falls away behind the crest, and in front the
        // face drops from under the curl to the bottom of the window.
        auto crest = curl.at(214.0, 1.0);
        auto surface = [&](double x) {
            auto s = std::clamp(x / crest.X, 0.0, 1.0);
            return crest.Y + (0.9 * H - crest.Y) * std::pow(1.0 - s, 1.7);
        };
        auto under = curl.at(452.0, 0.0);
        auto foot = point(under.X + 0.2 * H, H + 2.0);

        Gdiplus::GraphicsPath sea;
        {
            std::vector<Gdiplus::PointF> points;
            points.push_back(point(0.0, H + 2.0));
            for (double x = 0.0; x < crest.X; x += 4.0) {
                points.push_back(point(x, surface(x)));
            }
            for (auto a = 214.0; a >= Curl::START; a -= 2.0) {
                points.push_back(curl.at(a, 1.0));
            }
            points.push_back(curl.at(Curl::START, -1.0));
            points.push_back(curl.at(420.0, 0.0));
            points.push_back(under);
            sea.AddLines(points.data(), static_cast<INT>(points.size()));
            // The face hollows back under the lip, then leans out to its foot.
            sea.AddBezier(under, point(under.X - 0.05 * H, under.Y + 0.35 * (foot.Y - under.Y)), point(foot.X - 0.16 * H, foot.Y - 0.08 * H), foot);
            sea.CloseFigure();
        }

        Gdiplus::LinearGradientBrush water(point(0.0, -1.0), point(0.0, H + 1.0), ui::color(BODY), ui::color(DEEP));
        g.FillPath(&water, &sea);

        Gdiplus::GraphicsPath body;
        curl.body(body, 0.5);
        g.FillPath(&water, &body);

        // Lines in the sea: they follow its surface down behind the crest and
        // run on level under the curl, out to the face.
        {
            auto state = g.Save();
            g.SetClip(&sea, Gdiplus::CombineModeIntersect);
            g.SetClip(&body, Gdiplus::CombineModeExclude);
            Gdiplus::Pen pen(ui::color(LINE, 0.4), static_cast<Gdiplus::REAL>(std::max(1.0, 0.009 * H)));
            pen.SetStartCap(Gdiplus::LineCapRound);
            pen.SetEndCap(Gdiplus::LineCapRound);
            for (int i = 1; i <= 9; ++i) {
                auto depth = 0.075 * H * i;
                std::vector<Gdiplus::PointF> points;
                for (double x = 0.0; x < foot.X; x += 6.0) {
                    auto y = x < crest.X ? surface(x) : crest.Y + 0.04 * H * std::sin((x - crest.X) / H * 4.0);
                    points.push_back(point(x, y + depth));
                }
                g.DrawLines(&pen, points.data(), static_cast<INT>(points.size()));
            }
            g.Restore(state);
        }
        curl.lines(g, {0.42, -0.05, -0.5}, std::max(1.0, 0.009 * H), 0.55);

        // Foam: a lace line on the sea behind, the crest, its claws, and a
        // second, smaller rank of claws between them.
        {
            Gdiplus::Pen lace(ui::color(FOAM, 0.85), static_cast<Gdiplus::REAL>(std::max(1.0, 0.012 * H)));
            lace.SetStartCap(Gdiplus::LineCapRound);
            lace.SetEndCap(Gdiplus::LineCapRound);
            std::vector<Gdiplus::PointF> points;
            for (double x = 0.25 * crest.X; x < crest.X; x += 4.0) {
                points.push_back(point(x, surface(x) + 0.006 * H));
            }
            g.DrawLines(&lace, points.data(), static_cast<INT>(points.size()));
        }
        curl.foam(g, 0.06, 0.5, 205.0, 455.0);
        // A rank of small talons behind the big ones, then the big ones.
        curl.claws(g, 296.0, 418.0, 9, 0.06, 0.012, 21);
        curl.claws(g, 290.0, 412.0, 8, 0.13, 0.024, 17);

        // Whitewater along the foot of the face, thinning as it rises.
        for (int i = 0; i < 40; ++i) {
            auto t = std::pow(noise(i, 3), 1.8);
            auto x = foot.X - (0.02 + 0.3 * noise(i, 4)) * H + 0.08 * H * t;
            auto y = H - t * 0.2 * H - 0.01 * H;
            auto r = (0.004 + 0.008 * noise(i, 5)) * H * (1.0 - 0.5 * t);
            Gdiplus::SolidBrush brush(ui::color(FOAM, (0.45 + 0.45 * noise(i, 6)) * (1.0 - 0.6 * t)));
            g.FillEllipse(&brush, static_cast<Gdiplus::REAL>(x - r), static_cast<Gdiplus::REAL>(y - r), static_cast<Gdiplus::REAL>(2 * r), static_cast<Gdiplus::REAL>(2 * r));
        }

        // The sea behind thins away to nothing, uncovering the page.
        fade_columns(bits, width, h, [&](int x) {
            return smoothstep(x / (0.85 * T));
        });
    });
    if (!ok) {
        return;
    }

    sprite.for_width = w;
    sprite.for_height = h;

    // The revealed side: everything left of a line down the middle of the
    // curl's back and then straight down through the sea. It starts just above
    // the window, where the crest rises off the top.
    auto top = curl.at(270.0, 0.0);
    sprite.cut.push_back({-100000, -16});
    sprite.cut.push_back({static_cast<LONG>(top.X), -16});
    for (auto a = 270.0; a >= Curl::START; a -= 4.0) {
        auto p = curl.at(a, 0.0);
        sprite.cut.push_back({std::lround(p.X), std::lround(p.Y)});
    }
    auto base = curl.at(Curl::START, 0.0);
    sprite.cut.push_back({std::lround(base.X), h + 16});
    sprite.cut.push_back({-100000, h + 16});

    auto lip = curl.at(372.0, 1.0);
    sprite.lip_x = lip.X;
    sprite.lip_y = lip.Y;
    sprite.crest_x = curl.at(240.0, 0.0).X;
}

// Where the surge's sprite sits at time t, as the x of its left edge.
inline double surge_x(const Sprite &sprite, double t)
{
    auto u = std::clamp(t / SURGE_TRAVEL, 0.0, 1.0);
    // Already moving at the start, a touch quicker through the middle.
    auto m = 0.6 * u + 0.4 * (0.5 - 0.5 * std::cos(PI * u));
    auto from = -static_cast<double>(sprite.width);
    auto to = static_cast<double>(sprite.for_width);
    return from + (to - from) * m;
}

// When the middle of the curl passes x, for timing what the wave uncovers.
inline double surge_passes(const Sprite &sprite, double x)
{
    double lo = 0.0, hi = SURGE_TRAVEL;
    for (int i = 0; i < 30; ++i) {
        auto mid = (lo + hi) / 2.0;
        if (surge_x(sprite, mid) + sprite.crest_x < x) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return lo;
}

inline void blend_sprite(HDC dest, const Sprite &sprite, int x, int y, double alpha = 1.0)
{
    auto left = std::max(0, x);
    auto right = std::min(sprite.for_width, x + sprite.width);
    if (right <= left || sprite.bitmap == nullptr) {
        return;
    }
    auto source = CreateCompatibleDC(dest);
    auto prev = SelectObject(source, sprite.bitmap);
    BLENDFUNCTION fn = {AC_SRC_OVER, 0, static_cast<BYTE>(std::lround(std::clamp(alpha, 0.0, 1.0) * 255.0)), AC_SRC_ALPHA};
    GdiAlphaBlend(dest, left, y, right - left, sprite.height, source, left - x, 0, right - left, sprite.height, fn);
    SelectObject(source, prev);
    DeleteDC(source);
}

// Draws the surge at time t over `frame`, which holds the finished page.
// `cover` repaints the parts of the window the wave hasn't reached yet.
template <typename F>
inline void draw_surge(HDC frame, const Sprite &sprite, double t, F &&cover)
{
    auto x = surge_x(sprite, t);
    auto dx = std::lround(x);

    // Ahead of the wave the page isn't there yet.
    std::vector<POINT> cut = sprite.cut;
    for (auto &p : cut) {
        p.x += dx;
    }
    auto revealed = CreatePolygonRgn(cut.data(), static_cast<int>(cut.size()), WINDING);
    auto ahead = CreateRectRgn(0, 0, sprite.for_width, sprite.for_height);
    CombineRgn(ahead, ahead, revealed, RGN_DIFF);
    SelectClipRgn(frame, ahead);
    cover(frame);
    SelectClipRgn(frame, nullptr);
    DeleteObject(ahead);
    DeleteObject(revealed);

    blend_sprite(frame, sprite, dx, 0);

    // Spray thrown forward off the lip. Each droplet leaves at its own moment
    // and then flies on its own, so the spray trails the wave naturally.
    Gdiplus::Graphics g(frame);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    auto H = static_cast<double>(sprite.for_height);
    constexpr auto DROPS = 70;
    for (int i = 0; i < DROPS; ++i) {
        auto launch = SURGE_TRAVEL * (0.05 + 0.85 * (i + noise(i, 1)) / DROPS);
        auto life = 0.28 + 0.3 * noise(i, 2);
        auto age = t - launch;
        if (age <= 0.0 || age >= life) {
            continue;
        }
        auto speed = (surge_x(sprite, launch + 0.01) - surge_x(sprite, launch)) / 0.01;
        auto along = noise(i, 7);
        auto sx = surge_x(sprite, launch) + sprite.lip_x - along * 0.12 * H;
        auto sy = sprite.lip_y - (0.05 + 0.3 * along) * H;
        auto vx = speed * (1.0 + 0.25 * noise(i, 8)) + 0.3 * H;
        auto vy = -(0.3 + 0.9 * noise(i, 9)) * H;
        auto px = sx + vx * age;
        auto py = sy + vy * age + 0.5 * 3.2 * H * age * age;
        auto k = age / life;
        auto r = (0.004 + 0.011 * noise(i, 10)) * H * (1.0 - 0.4 * k);
        Gdiplus::SolidBrush brush(ui::color(FOAM, 0.9 * std::pow(1.0 - k, 1.4)));
        g.FillEllipse(&brush, static_cast<Gdiplus::REAL>(px - r), static_cast<Gdiplus::REAL>(py - r), static_cast<Gdiplus::REAL>(2 * r), static_cast<Gdiplus::REAL>(2 * r));
    }
}

// The wash: a thin sheet of water running back across the window from the
// right, foam at its edge, gone almost as soon as it arrives. It only ever
// tints what's under it, so the page can be read and used throughout.
inline void build_wash(Sprite &sprite, int w, int h)
{
    release(sprite);
    auto H = static_cast<double>(h);
    auto E = 0.2 * H;
    auto B = 0.6 * w;
    auto width = static_cast<int>(std::ceil(E + B));

    auto edge = [&](double y) {
        auto v = y / H;
        return E * (0.45 + 0.3 * std::sin(2.0 * PI * 0.8 * v + 0.6) + 0.15 * std::sin(2.0 * PI * 2.1 * v + 2.1));
    };

    auto ok = render(sprite, width, h, [&](Gdiplus::Graphics &g, std::uint32_t *bits) {
        std::vector<Gdiplus::PointF> points;
        for (double y = -2.0; y <= H + 2.0; y += 3.0) {
            points.push_back(point(edge(y), y));
        }
        auto outline = points;
        points.push_back(point(width, H + 2.0));
        points.push_back(point(width, -2.0));
        Gdiplus::SolidBrush sheet(ui::color(BODY, 0.42));
        g.FillPolygon(&sheet, points.data(), static_cast<INT>(points.size()));

        auto line = [&](double offset, double thickness, COLORREF c, double alpha) {
            std::vector<Gdiplus::PointF> shifted = outline;
            for (auto &p : shifted) {
                p.X += static_cast<Gdiplus::REAL>(offset);
            }
            Gdiplus::Pen pen(ui::color(c, alpha), static_cast<Gdiplus::REAL>(std::max(1.0, thickness)));
            pen.SetLineJoin(Gdiplus::LineJoinRound);
            g.DrawLines(&pen, shifted.data(), static_cast<INT>(shifted.size()));
        };
        line(0.10 * H, 0.008 * H, LINE, 0.35);
        line(0.22 * H, 0.008 * H, LINE, 0.25);
        line(0.36 * H, 0.008 * H, LINE, 0.15);
        line(0.035 * H, 0.008 * H, FOAM, 0.4);
        line(0.0, 0.016 * H, FOAM, 0.9);

        // Bubbles left behind the edge, thinning out away from it.
        for (int i = 0; i < 90; ++i) {
            auto y = noise(i, 11) * H;
            auto d = std::pow(noise(i, 12), 2.0) * 0.16 * H;
            auto r = (0.005 + 0.009 * noise(i, 13)) * H;
            Gdiplus::SolidBrush brush(ui::color(FOAM, 0.75 * (1.0 - d / (0.16 * H))));
            g.FillEllipse(&brush, static_cast<Gdiplus::REAL>(edge(y) + d - r), static_cast<Gdiplus::REAL>(y - r), static_cast<Gdiplus::REAL>(2 * r), static_cast<Gdiplus::REAL>(2 * r));
        }

        fade_columns(bits, width, h, [&](int x) {
            return 1.0 - smoothstep((x - (E + 0.2 * B)) / (0.8 * B));
        });
    });
    if (ok) {
        sprite.for_width = w;
        sprite.for_height = h;
    }
}

inline void draw_wash(HDC frame, const Sprite &sprite, double t, bool quick)
{
    auto length = quick ? WASH_QUICK_LENGTH : WASH_LENGTH;
    auto u = std::clamp(t / length, 0.0, 1.0);
    auto m = 1.0 - std::pow(1.0 - u, 2.2);
    auto from = static_cast<double>(sprite.for_width);
    auto to = -static_cast<double>(sprite.width);
    blend_sprite(frame, sprite, std::lround(from + (to - from) * m), 0, quick ? 0.55 : 1.0);
}

}
