#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cwchar>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>
#include <dwmapi.h>
#include <pathcch.h>
#include "common.hpp"
#include "resources.hpp"
#include "config.hpp"
#include "cs2.hpp"
#include "game.hpp"
#include "engine.hpp"
#include "ui.hpp"

using namespace common;

constexpr auto MAX_SPEEDS = 6;
constexpr auto MAX_GAMES = 6;

// Everything that can be dragged, scrolled or typed is a slot. The first
// MAX_SPEEDS slots are the turn speeds.
enum
{
    SLOT_SENSITIVITY = MAX_SPEEDS,
    SLOT_DPI,
    SLOT_ANGLESPEEDKEY,
    SLOT_YAW,
    SLOT_COUNT
};

struct Range
{
    double slider_min;
    double slider_max;
    double step;
    double min;
    double max;
    double display_scale;
    int decimals;
    const wchar_t *suffix;
};

static constexpr Range slot_range(int slot)
{
    switch (slot) {
    case SLOT_SENSITIVITY:
        return {0.1, 6.0, 0.01, 0.001, 100.0, 1.0, 4, L""};
    case SLOT_DPI:
        return {100.0, 6400.0, 50.0, 50.0, 64000.0, 1.0, 0, L""};
    case SLOT_ANGLESPEEDKEY:
        return {0.1, 1.0, 0.01, 0.01, 10.0, 100.0, 1, L"%"};
    case SLOT_YAW:
        return {0.001, 0.1, 0.001, 0.0001, 1.0, 1.0, 5, L""};
    default:
        return {10.0, 400.0, 1.0, 1.0, 5000.0, 1.0, 2, L""};
    }
}

static constexpr const wchar_t *BIND_NAMES[] = {
    L"Turn left",
    L"Turn right",
    L"Slow turn (hold)",
    L"Next speed"
};

static std::wstring format(const wchar_t *fmt, ...)
{
    wchar_t buffer[512];
    va_list args;
    va_start(args, fmt);
    std::vswprintf(buffer, std::size(buffer), fmt, args);
    va_end(args);
    buffer[std::size(buffer) - 1] = L'\0';
    return buffer;
}

// Fixed notation without trailing zeros: 0.6500 -> 0.65, 120.00 -> 120.
static std::wstring number(double value, int decimals)
{
    auto text = format(L"%.*f", decimals, value);
    if (text.find(L'.') != std::wstring::npos) {
        while (text.back() == L'0') {
            text.pop_back();
        }
        if (text.back() == L'.') {
            text.pop_back();
        }
    }
    return text;
}

static std::vector<double> parse_doubles(const wchar_t *text)
{
    std::vector<double> values;
    while (*text != L'\0') {
        double d;
        auto end = parse_double(text, d);
        if (std::isnan(d)) {
            break;
        }
        values.push_back(d);
        text = end;
    }
    return values;
}

static double sanitize(double value, int slot)
{
    auto range = slot_range(slot);
    if (!std::isfinite(value)) {
        return range.min;
    }
    return std::clamp(value, range.min, range.max);
}

struct State
{
    int binds[std::to_underlying(Bind::COUNT)];
    std::vector<double> yawspeeds;
    double sensitivity;
    double anglespeedkey;
    double yaw;
    double mouse_dpi;
    double rate;
    double sleep;
    bool enabled;
    bool auto_sync;
    bool game_only;
    bool warning_seen;
    std::vector<std::wstring> games;
    std::optional<WINDOWPLACEMENT> placement;

    cs2::Settings detected;
    bool old_instance;

    double &value(int slot)
    {
        switch (slot) {
        case SLOT_SENSITIVITY:
            return sensitivity;
        case SLOT_DPI:
            return mouse_dpi;
        case SLOT_ANGLESPEEDKEY:
            return anglespeedkey;
        case SLOT_YAW:
            return yaw;
        default:
            return yawspeeds[slot];
        }
    }

    // Sensitivity and m_yaw follow the game while auto sync has found them.
    bool editable(int slot)
    {
        switch (slot) {
        case SLOT_SENSITIVITY:
            return !auto_sync || !detected.sensitivity;
        case SLOT_YAW:
            return !auto_sync || !detected.m_yaw;
        default:
            return true;
        }
    }

    // How far the view turns for every centimetre the mouse travels.
    double degrees_per_cm()
    {
        return (mouse_dpi / 2.54) * sensitivity * yaw;
    }

    std::wstring text(int slot)
    {
        auto range = slot_range(slot);
        return number(value(slot) * range.display_scale, range.decimals) + range.suffix;
    }

    void on_config_loaded(Config &config);
    void on_config_save(Config &config);
    void on_changed();
    void on_environment_changed();

    void detect();
} g_state;

static Engine g_engine;

// The layout is written for a 96 DPI window of this size and scaled from there.
constexpr auto WIDTH = 980;
constexpr auto HEIGHT = 540;
constexpr auto HOME_WIDTH = 664;
constexpr auto HOME_HEIGHT = 206;
constexpr auto MARGIN = 20;
constexpr auto COLUMN = 458;
constexpr auto RIGHT = WIDTH - MARGIN - COLUMN;

constexpr auto WINDOW_CLASS = L"turnbinds_window";
constexpr auto WINDOW_STYLE = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;

enum
{
    ID_NONE,
    ID_WARNING,
    ID_SPEED_CHIP,
    ID_SPEED_ADD,
    ID_SPEED_REMOVE,
    ID_SLIDER,
    ID_VALUE,
    ID_BIND,
    ID_AUTO_SYNC,
    ID_GAME_ONLY,
    ID_GAME_REMOVE,
    ID_GAME_ADD,
    ID_ENABLE,
    ID_SETTINGS,
    ID_OVERLAY,
    ID_OVERLAY_PANEL,
    ID_OVERLAY_CLOSE,
    ID_PICK_GAME,
    ID_PICK_REFRESH,
    ID_COUNT
};

constexpr auto MAX_INDEX = 16;

enum class Overlay
{
    NONE,
    WARNING,
    GAMES
};

struct Hit
{
    int id;
    int index;
    RECT rect;
};

struct BindCapturer
{
    std::array<bool, win32::VIRTUAL_KEYS> down;

    void start()
    {
        for (int vk = 0; vk < std::size(down); ++vk) {
            down[vk] = win32::is_key_down(vk);
        }
    }

    std::optional<int> run()
    {
        for (int vk = 0; vk < std::size(down); ++vk) {
            if (vk == VK_RETURN) {
                continue;
            }

            auto prev_down = down[vk];
            down[vk] = win32::is_key_down(vk);
            if (!prev_down && down[vk]) {
                auto scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX);
                if (scan != 0 && vk != MapVirtualKeyW(scan, MAPVK_VSC_TO_VK_EX)) {
                    continue;
                }
                return vk;
            }
        }

        return std::nullopt;
    }
};

struct Ui
{
    HWND hwnd;
    HWND edit;
    WNDPROC edit_proc;
    HINSTANCE instance;
    HICON icon;
    HBRUSH edit_brush;
    HBITMAP buffer;
    SIZE buffer_size;
    const VersionInfo *version_info;
    const wchar_t *ini_path;
    std::wstring title;

    double scale = 1.0;
    HFONT font_logo;
    HFONT font_heading;
    HFONT font_button;
    HFONT font_caps;
    HFONT font_body;
    HFONT font_small;
    HFONT font_value;

    // Rebuilt on every paint: whatever was drawn last is what can be clicked.
    std::vector<Hit> hits;
    bool interactive;
    int hot_id;
    int hot_index;
    int down_id;
    int down_index;
    bool tracking;
    int wheel;
    RECT slider_rect[SLOT_COUNT];
    RECT value_rect[SLOT_COUNT];

    double hover[ID_COUNT][MAX_INDEX];
    double press[ID_COUNT][MAX_INDEX];
    double enable_anim;
    double auto_sync_anim;
    double game_only_anim;
    double overlay_anim;
    double chip_anim = -1.0;
    double time;

    // A value glows briefly when it changes by scroll or typing, to confirm it took.
    double flash[SLOT_COUNT];

    // The status line fades out and back in when it changes instead of snapping.
    std::wstring status_text;
    COLORREF status_color;
    std::wstring status_next;
    COLORREF status_next_color;
    double status_fade = 1.0;

    // A number box that was just opened: the first key typed replaces its contents.
    bool edit_fresh;

    // Keyboard focus. The ring only shows once the keyboard has been used,
    // and glides from one control to the next.
    int focus_id = ID_NONE;
    int focus_index;
    int return_id = ID_NONE;
    int return_index;
    bool keyboard;
    double ring[4];
    double ring_target[4];
    double ring_alpha;
    bool ring_shown;

    // Tooltips: shown once the pointer (or keyboard focus) has rested on a control a moment.
    int tip_source_id = ID_NONE;
    int tip_source_index;
    double tip_rest;
    int tip_id = ID_NONE;
    int tip_index;
    double tip_anim;
    bool draw_tip = true;
    RECT tip_rect;

    // New rows fade in where they appear. Rects are in layout coordinates.
    struct Fade
    {
        RECT rect;
        long long start;
    };
    std::vector<Fade> fades;

    // Off when Windows is set to show fewer animations.
    bool motion = true;

    // Content fades and rises into place on startup and when the view changes.
    long long reveal_start;
    double reveal_length;
    bool reveal_pending = true;
    bool intro;

    // Extra buffers for blending the reveal and the overlay panel.
    HBITMAP layer[2];
    SIZE layer_size;
    bool draw_panel = true;
    RECT panel_rect;

    // The header icon as straight pixels, so it can be rotated during the intro.
    std::vector<UINT32> icon_pixels;
    int icon_size;

    bool settings_open;
    Overlay overlay;
    Overlay overlay_drawn;
    std::vector<game::OpenWindow> open_windows;

    int editing = -1;
    int capturing = -1;
    BindCapturer bind_capturer;

    bool dirty;
    long long tick_time;

    // Debug readout of frame rate and draw time; any build shows it with --stats.
    bool stats;

    // The background gradient, drawn once per window size and copied in each frame.
    HBITMAP background;
    SIZE background_size;
} g_ui;

// Frames are paced by the compositor rather than a WM_TIMER, whose 16 ms
// requests Windows rounds and coalesces into an uneven 30-40 fps. A thread
// waits for each display refresh and posts a frame message, never more than
// one at a time, so the window updates once per refresh at any refresh rate.
constexpr UINT WM_APP_FRAME = WM_APP + 1;
static std::atomic<bool> g_frame_pending;
static std::atomic<bool> g_frame_running;
static std::thread g_frame_thread;

static void start_frame_clock(HWND hwnd)
{
    g_frame_running = true;
    g_frame_thread = std::thread([hwnd] {
        while (g_frame_running) {
            if (FAILED(DwmFlush())) {
                Sleep(16);
            }
            if (!g_frame_pending.exchange(true)) {
                PostMessageW(hwnd, WM_APP_FRAME, 0, 0);
            }
        }
    });
}

static void stop_frame_clock()
{
    g_frame_running = false;
    if (g_frame_thread.joinable()) {
        g_frame_thread.join();
    }
}

static int S(double value)
{
    return std::lround(value * g_ui.scale);
}

static RECT rc(int x, int y, int w, int h)
{
    return {S(x), S(y), S(x + w), S(y + h)};
}

static void create_scaled_resources()
{
    auto create = [](HFONT &font, int size, int weight) {
        if (font != nullptr) {
            DeleteObject(font);
        }
        font = CreateFontW(-S(size), 0, 0, 0, weight, false, false, false, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    };
    create(g_ui.font_logo, 26, FW_BLACK);
    create(g_ui.font_heading, 18, FW_SEMIBOLD);
    create(g_ui.font_button, 14, FW_SEMIBOLD);
    create(g_ui.font_caps, 11, FW_SEMIBOLD);
    create(g_ui.font_body, 14, FW_NORMAL);
    create(g_ui.font_small, 12, FW_NORMAL);
    create(g_ui.font_value, 13, FW_SEMIBOLD);

    if (g_ui.edit != nullptr) {
        SendMessageW(g_ui.edit, WM_SETFONT, reinterpret_cast<WPARAM>(g_ui.font_value), true);
    }

    // The header icon is scaled along with the text.
    if (g_ui.icon != nullptr) {
        DestroyIcon(g_ui.icon);
    }
    g_ui.icon = static_cast<HICON>(LoadImageW(g_ui.instance, MAKEINTRESOURCEW(1), IMAGE_ICON, S(32), S(32), LR_DEFAULTCOLOR));

    // GDI+ can't be trusted to keep an icon's alpha (Bitmap::FromHICON drops
    // it), so read the colour bitmap ourselves. Icons without alpha just
    // aren't rotated.
    g_ui.icon_pixels.clear();
    ICONINFO info = {};
    if (g_ui.icon != nullptr && GetIconInfo(g_ui.icon, &info)) {
        BITMAP bm = {};
        if (info.hbmColor != nullptr && GetObjectW(info.hbmColor, sizeof(bm), &bm) && bm.bmBitsPixel == 32 && bm.bmWidth == bm.bmHeight) {
            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = bm.bmWidth;
            bi.bmiHeader.biHeight = -bm.bmHeight;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;

            std::vector<UINT32> pixels(bm.bmWidth * bm.bmHeight);
            auto dc = GetDC(nullptr);
            auto rows = GetDIBits(dc, info.hbmColor, 0, bm.bmHeight, pixels.data(), &bi, DIB_RGB_COLORS);
            ReleaseDC(nullptr, dc);

            auto has_alpha = std::any_of(pixels.begin(), pixels.end(), [](UINT32 p) { return (p >> 24) != 0; });
            if (rows == bm.bmHeight && has_alpha) {
                g_ui.icon_pixels = std::move(pixels);
                g_ui.icon_size = bm.bmWidth;
            }
        }
        if (info.hbmColor != nullptr) {
            DeleteObject(info.hbmColor);
        }
        if (info.hbmMask != nullptr) {
            DeleteObject(info.hbmMask);
        }
    }
}

static void text(HDC dc, const RECT &r, const wchar_t *s, COLORREF color, HFONT font, UINT flags = DT_LEFT, int spacing = 0)
{
    auto rect = r;
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    SetTextCharacterExtra(dc, spacing);
    auto prev = SelectObject(dc, font);

    // DrawText centres and right-aligns letter-spaced text as if it had no
    // extra spacing, then draws it wider, so it lands off to the right. Work
    // out the real width (less the gap after the last letter) and place it
    // ourselves.
    SIZE size = {};
    GetTextExtentPoint32W(dc, s, std::wcslen(s), &size);
    auto visible = size.cx - (spacing > 0 && *s != L'\0' ? spacing : 0);
    if (spacing > 0 && (flags & (DT_CENTER | DT_RIGHT))) {
        auto left = (flags & DT_CENTER) ? r.left + (ui::width(r) - visible) / 2 : r.right - visible;
        rect.left = std::max(r.left, left);
        flags &= ~(DT_CENTER | DT_RIGHT);
    }
    DrawTextW(dc, s, -1, &rect, flags | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);

#ifndef NDEBUG
    // Debug builds outline any label that doesn't fit, so a wording change
    // can't quietly turn into an ellipsis.
    if (visible > ui::width(r)) {
        auto brush = CreateSolidBrush(ui::RED);
        FrameRect(dc, &r, brush);
        DeleteObject(brush);
    }
#endif

    SelectObject(dc, prev);
    SetTextCharacterExtra(dc, 0);
}

static int text_width(HDC dc, const wchar_t *s, HFONT font)
{
    SIZE size = {};
    auto prev = SelectObject(dc, font);
    GetTextExtentPoint32W(dc, s, std::wcslen(s), &size);
    SelectObject(dc, prev);
    return size.cx;
}

// Wrapped text. Returns the height it takes, drawn or not.
static int paragraph(HDC dc, const RECT &r, const wchar_t *s, COLORREF color, HFONT font, bool draw)
{
    auto prev = SelectObject(dc, font);

    RECT rect = {r.left, r.top, r.right, r.top};
    DrawTextW(dc, s, -1, &rect, DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
    if (draw) {
        rect.right = r.right;
        SetTextColor(dc, color);
        SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, s, -1, &rect, DT_WORDBREAK | DT_NOPREFIX);
    }

    SelectObject(dc, prev);
    return rect.bottom - rect.top;
}

static void hit(int id, int index, const RECT &r)
{
    if (g_ui.interactive) {
        g_ui.hits.push_back({id, index, r});
    }
}

static const Hit *hit_test(POINT point)
{
    for (auto it = g_ui.hits.rbegin(); it != g_ui.hits.rend(); ++it) {
        if (PtInRect(&it->rect, point)) {
            return &(*it);
        }
    }
    return nullptr;
}

static double hover(int id, int index = 0)
{
    return g_ui.hover[id][index];
}

static double press(int id, int index = 0)
{
    return g_ui.press[id][index];
}

static bool focusable(int id)
{
    return id != ID_NONE && id != ID_OVERLAY && id != ID_OVERLAY_PANEL;
}

// Tab order is paint order, except that controls sharing a row go left to
// right (the header buttons, for one, are laid out from the right edge).
static std::vector<Hit> focus_order()
{
    std::vector<Hit> list;
    for (auto &h : g_ui.hits) {
        if (focusable(h.id)) {
            list.push_back(h);
        }
    }
    for (auto swapped = true; swapped; ) {
        swapped = false;
        for (size_t i = 0; i + 1 < list.size(); ++i) {
            auto &a = list[i];
            auto &b = list[i + 1];
            if (std::abs(a.rect.top - b.rect.top) < S(8) && a.rect.left > b.rect.left) {
                std::swap(a, b);
                swapped = true;
            }
        }
    }
    return list;
}

static const Hit *focused_hit()
{
    for (auto &h : g_ui.hits) {
        if (h.id == g_ui.focus_id && h.index == g_ui.focus_index) {
            return &h;
        }
    }
    return nullptr;
}

static void set_focus(int id, int index)
{
    g_ui.focus_id = id;
    g_ui.focus_index = index;
}

static void move_focus(int direction)
{
    auto list = focus_order();
    if (list.empty()) {
        return;
    }
    int count = list.size();
    int at = -1;
    for (int i = 0; i < count; ++i) {
        if (list[i].id == g_ui.focus_id && list[i].index == g_ui.focus_index) {
            at = i;
        }
    }
    // Nothing focused yet: Tab starts at the first control, Shift+Tab at the last.
    auto next = (at < 0) ? (direction > 0 ? 0 : count - 1) : (at + direction + count) % count;
    set_focus(list[next].id, list[next].index);
    g_ui.keyboard = true;
}

// Painting only decides where the ring should be; animate() moves it there,
// so it travels at the same speed however often the window repaints.
static void paint_focus(Gdiplus::Graphics &g)
{
    auto h = focused_hit();
    g_ui.ring_shown = g_ui.keyboard && h != nullptr && g_ui.editing == -1 && g_ui.capturing == -1;

    if (g_ui.ring_shown) {
        // A slider's click area is padded for easy grabbing; the ring hugs the track instead.
        auto target = (h->id == ID_SLIDER)
            ? ui::inset(g_ui.slider_rect[h->index], -S(7), -S(2))
            : ui::inset(h->rect, -S(3), -S(3));
        g_ui.ring_target[0] = target.left;
        g_ui.ring_target[1] = target.top;
        g_ui.ring_target[2] = target.right;
        g_ui.ring_target[3] = target.bottom;

        // Appearing from nothing, the ring starts where it's going rather than flying in.
        if (g_ui.ring_alpha < 0.05 || !g_ui.motion) {
            std::copy(std::begin(g_ui.ring_target), std::end(g_ui.ring_target), std::begin(g_ui.ring));
        }
    }
    if (g_ui.ring_alpha < 0.01) {
        return;
    }

    RECT r = {
        static_cast<LONG>(std::lround(g_ui.ring[0])), static_cast<LONG>(std::lround(g_ui.ring[1])),
        static_cast<LONG>(std::lround(g_ui.ring[2])), static_cast<LONG>(std::lround(g_ui.ring[3]))
    };
    ui::chamfer_outline(g, r, S(6), ui::AMBER, g_ui.ring_alpha, std::max(1.5, 1.5 * g_ui.scale));
}

static bool expanded_view();

// Seconds since the reveal started, or a large number when there isn't one.
static double reveal_time()
{
    if (g_ui.reveal_start == 0) {
        return 1e9;
    }
    return static_cast<double>(win32::performance_counter() - g_ui.reveal_start) / win32::performance_counter_frequency();
}

static bool revealing()
{
    return reveal_time() < g_ui.reveal_length;
}

static bool intro_running()
{
    return g_ui.intro && (g_ui.reveal_pending || revealing());
}

// A part of the window that fades and rises in as one piece. Coordinates are
// in the unscaled layout, like everything else.
struct Band
{
    int left;
    int top;
    int right;
    int bottom;
    double delay;
};

constexpr auto REVEAL_INTRO = 0.52;
constexpr auto REVEAL_SWITCH = 0.30;

static std::vector<Band> reveal_bands();

static void start_reveal(bool intro)
{
    if (!g_ui.motion) {
        g_ui.reveal_start = 0;
        g_ui.reveal_pending = false;
        return;
    }
    g_ui.intro = intro;
    g_ui.reveal_start = win32::performance_counter();
    auto bands = reveal_bands();
    g_ui.reveal_length = bands.back().delay + (intro ? REVEAL_INTRO : REVEAL_SWITCH);
}

static void section(Gdiplus::Graphics &g, HDC dc, int x, int y, const wchar_t *title, int width = COLUMN)
{
    ui::fill(g, rc(x, y + 3, 3, 13), ui::AMBER);
    text(dc, rc(x + 12, y, width - 12, 18), title, ui::DIM, g_ui.font_caps, DT_LEFT, S(1));
    ui::fill(g, rc(x, y + 21, width, 1), ui::BORDER, 0.55);
}

static void slider(Gdiplus::Graphics &g, int slot, const RECT &r)
{
    auto enabled = g_state.editable(slot);
    auto range = slot_range(slot);
    auto t = std::clamp((g_state.value(slot) - range.slider_min) / (range.slider_max - range.slider_min), 0.0, 1.0);

    auto y = (r.top + r.bottom) / 2;
    auto thickness = S(5);
    RECT track = {r.left, y - thickness / 2, r.right, y - thickness / 2 + thickness};
    ui::pill(g, track, ui::TRACK, enabled ? 1.0 : 0.6);

    int x = r.left + std::lround(ui::width(r) * t);
    ui::pill(g, {track.left, track.top, x, track.bottom}, enabled ? ui::AMBER : ui::FAINT, enabled ? 1.0 : 0.6);

    auto hot = enabled ? std::min(1.0, hover(ID_SLIDER, slot) + press(ID_SLIDER, slot)) : 0.0;
    int radius = S(7) + std::lround(S(3) * hot);
    if (hot > 0.01) {
        ui::disc(g, x, y, radius + S(6), ui::AMBER, 0.22 * hot);
    }
    ui::disc(g, x, y, radius, enabled ? ui::mix(ui::AMBER, ui::WHITE, hot * 0.5) : ui::FAINT);
    ui::ring(g, x, y, radius, S(2), ui::BG, 0.85);

    g_ui.slider_rect[slot] = r;
    if (enabled) {
        hit(ID_SLIDER, slot, {r.left - S(8), r.top - S(6), r.right + S(8), r.bottom + S(6)});
    }
}

static void value_box(Gdiplus::Graphics &g, HDC dc, int slot, const RECT &r)
{
    auto enabled = g_state.editable(slot);
    auto editing = (g_ui.editing == slot);
    auto hot = enabled ? hover(ID_VALUE, slot) : 0.0;

    auto flash = g_ui.flash[slot];
    ui::chamfer(g, r, S(4), ui::mix(ui::FIELD, ui::AMBER_DARK, flash * 0.25), editing ? ui::AMBER : ui::mix(ui::mix(ui::BORDER, ui::AMBER, hot), ui::AMBER, flash), enabled ? 1.0 : 0.6);
    if (!editing) {
        text(dc, r, g_state.text(slot).c_str(), enabled ? ui::mix(ui::AMBER, ui::WHITE, flash * 0.6) : ui::FAINT, g_ui.font_value, DT_CENTER);
    }

    g_ui.value_rect[slot] = r;
    if (enabled) {
        hit(ID_VALUE, slot, r);
    }
}

static void toggle(Gdiplus::Graphics &g, int id, const RECT &r, double on)
{
    ui::pill(g, r, ui::mix(ui::mix(ui::TRACK, ui::BORDER, hover(id)), ui::AMBER, on));

    // While held, the knob stretches towards the side it is about to travel to.
    auto radius = ui::height(r) / 2 - S(3);
    auto stretch = g_ui.motion ? S(6) * press(id) : 0.0;
    auto x = r.left + ui::height(r) / 2.0 + (ui::width(r) - ui::height(r)) * on;
    auto cy = (r.top + r.bottom) / 2;
    RECT knob = {
        static_cast<LONG>(std::lround(x - radius - stretch * on)), cy - radius,
        static_cast<LONG>(std::lround(x + radius + stretch * (1.0 - on))), cy + radius
    };
    ui::pill(g, knob, ui::mix(ui::DIM, ui::WHITE, on));
}

// How far a pressed control sinks, in pixels.
static int sink(double down)
{
    return g_ui.motion ? static_cast<int>(std::lround(down * 1.5 * g_ui.scale)) : 0;
}

// Width a button needs to show its label in full, including letter spacing and padding.
static int button_width(HDC dc, const wchar_t *label)
{
    return text_width(dc, label, g_ui.font_caps) + S(1) * std::wcslen(label) + S(24);
}

static void button(Gdiplus::Graphics &g, HDC dc, int id, int index, const RECT &r, const wchar_t *label, bool enabled = true)
{
    auto hot = enabled ? hover(id, index) : 0.0;
    auto down = enabled ? press(id, index) : 0.0;

    // Pressing sinks the face slightly and darkens it, and the label goes with it.
    auto d = sink(down);
    auto face = ui::inset(r, d, d);
    auto fill = ui::mix(ui::mix(ui::PANEL, ui::PANEL_HOT, hot), ui::FIELD, down * 0.7);
    ui::chamfer(g, face, S(5), fill, ui::mix(ui::BORDER, ui::AMBER, std::max(hot * 0.75, down)), enabled ? 1.0 : 0.5);

    // An amber rule opens out from the middle of the bottom edge on hover.
    if (hot > 0.01) {
        auto half = (ui::width(face) / 2.0 - S(8)) * ui::ease_out_cubic(hot);
        auto mid = (face.left + face.right) / 2.0;
        auto y = face.bottom - S(3);
        ui::line(g, mid - half, y, mid + half, y, std::max(1, S(1)), ui::AMBER, 0.85 * hot);
    }

    auto label_rect = face;
    OffsetRect(&label_rect, 0, d > 0 ? 1 : 0);
    text(dc, label_rect, label, enabled ? ui::mix(ui::DIM, ui::TEXT, std::max(hot, down)) : ui::FAINT, g_ui.font_caps, DT_CENTER, S(1));

    if (enabled) {
        hit(id, index, r);
    }
}

static const wchar_t *status_label(COLORREF &color)
{
    if (!g_state.enabled) {
        // The switch already says Off. Nothing to add.
        color = ui::FAINT;
        return L"";
    }
    if (!g_state.warning_seen) {
        color = ui::AMBER;
        return L"Read the anti-cheat note first";
    }
    if (g_state.old_instance) {
        color = ui::RED;
        return L"Close the old console version first";
    }
    if (g_ui.capturing != -1) {
        color = ui::BLUE;
        return L"Waiting for a key";
    }

    switch (g_engine.status()) {
    case EngineStatus::WAITING_FOR_GAME:
        color = ui::BLUE;
        return L"Waiting for your game";
    case EngineStatus::ACTIVE:
        color = ui::AMBER;
        return g_engine.turning() ? L"Turning" : L"Ready";
    case EngineStatus::CURSOR_VISIBLE:
        color = ui::BLUE;
        return L"Paused while your cursor is showing";
    default:
        color = ui::FAINT;
        return L"Paused";
    }
}

static bool expanded_view()
{
    return g_ui.settings_open || g_ui.overlay != Overlay::NONE;
}

static void paint_header(Gdiplus::Graphics &g, HDC dc)
{
    const auto width = expanded_view() ? WIDTH : HOME_WIDTH;

    // On startup the arrow winds round into place, the one flourish the app
    // allows itself. The rest of the time it is an ordinary icon.
    auto spin = intro_running() ? ui::progress(reveal_time(), 0.05, 0.75) : 1.0;
    if (spin < 1.0 && !g_ui.icon_pixels.empty()) {
        auto size = g_ui.icon_size;
        Gdiplus::Bitmap image(size, size, size * 4, PixelFormat32bppARGB, reinterpret_cast<BYTE *>(g_ui.icon_pixels.data()));
        auto turn = ui::ease_out_back(spin);
        auto scale = 0.72 + 0.28 * ui::ease_out_cubic(spin);

        auto state = g.Save();
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        g.TranslateTransform(static_cast<Gdiplus::REAL>(S(MARGIN) + S(32) / 2.0), static_cast<Gdiplus::REAL>(S(16) + S(32) / 2.0));
        g.RotateTransform(static_cast<Gdiplus::REAL>(-200.0 * (1.0 - turn)));
        g.ScaleTransform(static_cast<Gdiplus::REAL>(scale), static_cast<Gdiplus::REAL>(scale));

        Gdiplus::ColorMatrix fade = {{
            {1, 0, 0, 0, 0}, {0, 1, 0, 0, 0}, {0, 0, 1, 0, 0},
            {0, 0, 0, static_cast<Gdiplus::REAL>(ui::ease_out_cubic(std::min(1.0, spin * 2.5))), 0},
            {0, 0, 0, 0, 1}
        }};
        Gdiplus::ImageAttributes attributes;
        attributes.SetColorMatrix(&fade);
        auto half = S(32) / 2;
        g.DrawImage(&image, Gdiplus::Rect(-half, -half, S(32), S(32)), 0, 0, size, size, Gdiplus::UnitPixel, &attributes);
        g.Restore(state);
    } else {
        DrawIconEx(dc, S(MARGIN), S(16), g_ui.icon, S(32), S(32), 0, nullptr, DI_NORMAL);
    }
    text(dc, rc(MARGIN + 42, 13, 230, 36), g_ui.settings_open ? L"SETTINGS" : g_ui.title.c_str(), ui::AMBER, g_ui.font_logo);

    // Size each button to the longer of its two labels so it doesn't jump when the label changes.
    auto right = S(width - MARGIN);
    auto settings_w = std::max({S(88), button_width(dc, L"SETTINGS"), button_width(dc, L"DONE")});
    button(g, dc, ID_SETTINGS, 0, {right - settings_w, S(18), right, S(48)}, g_ui.settings_open ? L"DONE" : L"SETTINGS");
    right -= settings_w + S(8);
    auto warning_w = std::max(button_width(dc, L"ANTI-CHEAT"), button_width(dc, L"READ FIRST"));
    button(g, dc, ID_WARNING, 0, {right - warning_w, S(18), right, S(48)},
           g_state.warning_seen ? L"ANTI-CHEAT" : L"READ FIRST");
}

static void paint_status(Gdiplus::Graphics &g, HDC dc, int x, int y, bool show_filter)
{
    auto r = rc(x, y + 2, 46, 24);
    toggle(g, ID_ENABLE, r, g_ui.enable_anim);
    hit(ID_ENABLE, 0, rc(x, y, 106, 28));
    text(dc, rc(x + 55, y, 49, 28), g_state.enabled ? L"On" : L"Off", ui::TEXT, g_ui.font_button);

    // The status is chosen in animate(), which fades the old one out before the new one comes in.
    if (!g_ui.status_text.empty() && g_ui.status_fade > 0.0) {
        auto color = g_ui.status_color;
        auto shown = g_ui.status_fade;

        // Live states breathe. A paused or blocked state sits still, so
        // the difference reads at a glance.
        auto live = (color == ui::AMBER || color == ui::BLUE);
        if (live && g_ui.motion) {
            auto period = g_engine.turning() ? 0.9 : 1.8;
            auto phase = std::fmod(g_ui.time, period) / period;
            auto spread = ui::ease_out_cubic(phase);
            ui::disc(g, S(x + 113), S(y + 14), S(3) + std::lround(S(6) * spread), color, 0.35 * (1.0 - spread) * shown);
        }
        ui::disc(g, S(x + 113), S(y + 14), S(3), color, shown);
        text(dc, rc(x + 125, y, 285, 28), g_ui.status_text.c_str(), ui::mix(ui::BG_TOP, color, shown), g_ui.font_body);
    }

    if (show_filter && g_state.enabled && !g_state.game_only) {
        text(dc, rc(x + 414, y, 210, 28), L"Turns in any window", ui::DIM, g_ui.font_small, DT_RIGHT);
    }
}

static void paint_presets(Gdiplus::Graphics &g, HDC dc)
{
    const int count = g_state.yawspeeds.size();
    const auto current = std::clamp(g_engine.current(), 0, count - 1);
    const auto gap = 6;
    const auto chip = (HOME_WIDTH - 2 * MARGIN - gap * (count - 1)) / count;
    section(g, dc, MARGIN, 103, L"TURN SPEED", HOME_WIDTH - 2 * MARGIN);

    // The selection is one amber block that slides between the chips rather
    // than jumping, and each label takes on the block's colour as it passes.
    auto at = std::clamp(g_ui.chip_anim < 0.0 ? current : g_ui.chip_anim, 0.0, count - 1.0);
    auto chip_rect = [&](double i) {
        auto left = MARGIN + i * (chip + gap);
        return RECT{S(left), S(131), S(left + chip), S(163)};
    };

    for (int i = 0; i < count; ++i) {
        auto r = chip_rect(i);
        auto hot = (i == current) ? 0.0 : hover(ID_SPEED_CHIP, i);
        auto d = sink(press(ID_SPEED_CHIP, i));
        ui::chamfer(g, ui::inset(r, d, d), S(5), ui::mix(ui::mix(ui::PANEL, ui::PANEL_HOT, hot), ui::FIELD, press(ID_SPEED_CHIP, i) * 0.7), ui::mix(ui::BORDER, ui::AMBER, hot * 0.75));
        hit(ID_SPEED_CHIP, i, r);
    }

    // With the binds off the selection is still shown, but muted, so the
    // window doesn't look armed when it isn't.
    auto off = 1.0 - g_ui.enable_anim;
    auto d = sink(press(ID_SPEED_CHIP, current));
    ui::chamfer(g, ui::inset(chip_rect(at), d, d), S(5), ui::mix(ui::AMBER_DARK, ui::PANEL_HOT, off * 0.7), ui::mix(ui::AMBER, ui::BORDER, off * 0.6));

    auto plain = ui::mix(ui::TEXT, ui::DIM, off * 0.6);
    auto selected = ui::mix(ui::BG, ui::TEXT, off * 0.8);
    for (int i = 0; i < count; ++i) {
        auto covered = std::clamp(1.0 - std::abs(at - i), 0.0, 1.0);
        auto label = number(g_state.yawspeeds[i], 2) + L"°/s";
        text(dc, chip_rect(i), label.c_str(), ui::mix(plain, selected, covered), g_ui.font_button, DT_CENTER);
    }

    wchar_t cycle[64] = L"Not set";
    wchar_t slow[64] = L"Not set";
    if (!win32::get_vk_string(g_state.binds[std::to_underlying(Bind::CYCLE)], cycle, std::size(cycle))) {
        std::wcscpy(cycle, L"Not set");
    }
    if (!win32::get_vk_string(g_state.binds[std::to_underlying(Bind::SPEED)], slow, std::size(slow))) {
        std::wcscpy(slow, L"Not set");
    }
    text(dc, rc(MARGIN, 169, 280, 24), format(L"%ls cycles speeds", cycle).c_str(), ui::DIM, g_ui.font_small);
    text(dc, rc(MARGIN + 284, 169, 340, 24), format(L"Hold %ls to turn at %ls%%", slow, number(g_state.anglespeedkey * 100.0, 1).c_str()).c_str(), ui::DIM, g_ui.font_small, DT_RIGHT);
}

static void paint_speeds(Gdiplus::Graphics &g, HDC dc)
{
    int count = g_state.yawspeeds.size();
    auto current = std::clamp(g_engine.current(), 0, count - 1);

    section(g, dc, MARGIN, 80, L"TURN SPEEDS");
    auto right = S(MARGIN + COLUMN);
    auto add_w = button_width(dc, L"ADD");
    button(g, dc, ID_SPEED_ADD, 0, {right - add_w, S(76), right, S(101)}, L"ADD", count < MAX_SPEEDS);
    right -= add_w + S(6);
    auto remove_w = button_width(dc, L"REMOVE");
    button(g, dc, ID_SPEED_REMOVE, 0, {right - remove_w, S(76), right, S(101)}, L"REMOVE", count > 1);

    for (int i = 0; i < count; ++i) {
        auto y = 113 + i * 36;
        auto selected = (i == current);
        text(dc, rc(MARGIN, y, 64, 28), format(L"SPEED %d", i + 1).c_str(), selected ? ui::AMBER : ui::DIM, g_ui.font_caps, DT_LEFT, S(1));
        slider(g, i, rc(MARGIN + 70, y + 5, 196, 18));
        value_box(g, dc, i, rc(MARGIN + 278, y + 2, 64, 24));
        text(dc, rc(MARGIN + 347, y, 24, 28), L"°/s", ui::FAINT, g_ui.font_small);
        text(dc, rc(MARGIN + 366, y, COLUMN - 366, 28), format(L"360° in %.1f s", 360.0 / g_state.yawspeeds[i]).c_str(), selected ? ui::TEXT : ui::FAINT, g_ui.font_small, DT_RIGHT);
    }

    // The column is mostly empty with a few speeds, so the tips sit right under them.
    auto y = S(113 + count * 36 + 14);
    ui::fill(g, {S(MARGIN), y, S(MARGIN + COLUMN), y + 1}, ui::BORDER, 0.35);
    y += S(14);
    paragraph(dc, {S(MARGIN), y, S(MARGIN + COLUMN), y},
              L"Scroll over a slider or a number to nudge it, or click a number to type one in.\n"
              L"Speeds are in degrees per second, the same unit as cl_yawspeed.",
              ui::FAINT, g_ui.font_small, true);
}

static void paint_controls(Gdiplus::Graphics &g, HDC dc)
{
    section(g, dc, RIGHT, 80, L"CONTROLS");

    for (int i = 0; i < std::to_underlying(Bind::COUNT); ++i) {
        auto x = RIGHT + (i % 2) * 237;
        auto y = 106 + (i / 2) * 52;
        text(dc, rc(x, y, 221, 14), BIND_NAMES[i], ui::DIM, g_ui.font_small);

        auto r = rc(x, y + 16, 221, 30);
        auto capturing = (g_ui.capturing == i);
        auto hot = hover(ID_BIND, i);
        // A field that is listening for a key pulses gently, so it is obvious where the next press will go.
        auto listening = g_ui.motion ? ui::mix(ui::AMBER_DARK, ui::AMBER, 0.5 + 0.5 * std::sin(g_ui.time * 6.0)) : ui::AMBER;
        ui::chamfer(g, r, S(6), capturing ? ui::FIELD : ui::mix(ui::PANEL, ui::PANEL_HOT, hot), capturing ? listening : ui::mix(ui::BORDER, ui::AMBER, hot * 0.8));

        if (capturing) {
            // The field is too narrow for both, so the way out sits on the label line above.
            text(dc, ui::inset(r, S(12), 0), L"Press a key or mouse button", ui::AMBER, g_ui.font_small);
            text(dc, rc(x, y, 221, 14), L"Esc to cancel", ui::FAINT, g_ui.font_small, DT_RIGHT);
        } else {
            wchar_t name[64];
            if (!win32::get_vk_string(g_state.binds[i], name, std::size(name))) {
                std::swprintf(name, std::size(name), L"Not set");
            }
            text(dc, ui::inset(r, S(12), 0), name, ui::TEXT, g_ui.font_body);
        }
        hit(ID_BIND, i, r);
    }
}

static void paint_mouse(Gdiplus::Graphics &g, HDC dc)
{
    section(g, dc, RIGHT, 216, L"MOUSE");

    toggle(g, ID_AUTO_SYNC, rc(RIGHT, 243, 42, 22), g_ui.auto_sync_anim);
    text(dc, rc(RIGHT + 54, 242, 252, 24), L"Use my CS2 sensitivity", ui::TEXT, g_ui.font_body);
    hit(ID_AUTO_SYNC, 0, rc(RIGHT, 242, 306, 24));
    if (g_state.detected.sensitivity) {
        text(dc, rc(RIGHT + 310, 242, COLUMN - 310, 24), format(L"Found %ls in CS2", number(*g_state.detected.sensitivity, 4).c_str()).c_str(), ui::GREEN, g_ui.font_small, DT_RIGHT);
    } else {
        text(dc, rc(RIGHT + 310, 242, COLUMN - 310, 24), L"Couldn't find CS2", g_state.auto_sync ? ui::AMBER : ui::FAINT, g_ui.font_small, DT_RIGHT);
    }

    struct
    {
        int slot;
        const wchar_t *label;
    } rows[] = {
        {SLOT_SENSITIVITY, L"Sensitivity"},
        {SLOT_DPI, L"Mouse DPI"},
        {SLOT_ANGLESPEEDKEY, L"Slow turn speed"}
    };
    for (int i = 0; i < std::size(rows); ++i) {
        auto y = 272 + i * 32;
        text(dc, rc(RIGHT, y, 140, 28), rows[i].label, g_state.editable(rows[i].slot) ? ui::DIM : ui::FAINT, g_ui.font_small);
        slider(g, rows[i].slot, rc(RIGHT + 146, y + 5, 226, 18));
        value_box(g, dc, rows[i].slot, rc(RIGHT + 384, y + 2, 74, 24));
    }

    text(dc, rc(RIGHT, 368, 236, 20), format(L"%.0f cm of mousepad per 360°", 360.0 / g_state.degrees_per_cm()).c_str(), ui::TEXT, g_ui.font_small);
    text(dc, rc(RIGHT + 240, 368, 136, 20), L"m_yaw", ui::FAINT, g_ui.font_small, DT_RIGHT);
    value_box(g, dc, SLOT_YAW, rc(RIGHT + 384, 366, 74, 24));
}

static void paint_games(Gdiplus::Graphics &g, HDC dc)
{
    section(g, dc, RIGHT, 402, L"GAMES");

    toggle(g, ID_GAME_ONLY, rc(RIGHT, 429, 42, 22), g_ui.game_only_anim);
    text(dc, rc(RIGHT + 54, 428, COLUMN - 54, 24), L"Only turn in these games", ui::TEXT, g_ui.font_body);
    hit(ID_GAME_ONLY, 0, rc(RIGHT, 428, COLUMN, 24));

    // Chips flow left to right and wrap onto a second line when needed.
    auto left = S(RIGHT);
    auto right = S(RIGHT + COLUMN);
    auto x = left;
    auto y = S(458);
    auto place = [&](int w) {
        if (x + w > right) {
            x = left;
            y += S(30);
        }
        RECT r = {x, y, x + w, y + S(26)};
        x += w + S(6);
        return r;
    };

    auto used = g_ui.game_only_anim;
    for (int i = 0; i < g_state.games.size(); ++i) {
        auto name = game::display_name(g_state.games[i]);
        auto r = place(std::min(text_width(dc, name, g_ui.font_small) + S(40), S(COLUMN / 2 - 4)));
        auto hot = hover(ID_GAME_REMOVE, i);
        ui::chamfer(g, r, S(5), ui::PANEL, ui::mix(ui::BORDER, ui::RED, hot), 0.5 + 0.5 * used);
        text(dc, {r.left + S(10), r.top, r.right - S(26), r.bottom}, name, ui::mix(ui::FAINT, ui::TEXT, used), g_ui.font_small);

        auto cx = r.right - S(14);
        auto cy = (r.top + r.bottom) / 2;
        auto d = S(4);
        auto color = ui::mix(ui::FAINT, ui::RED, hot);
        ui::line(g, cx - d, cy - d, cx + d, cy + d, S(2), color);
        ui::line(g, cx - d, cy + d, cx + d, cy - d, S(2), color);
        hit(ID_GAME_REMOVE, i, {r.right - S(26), r.top, r.right, r.bottom});
    }

    if (g_state.games.size() < MAX_GAMES) {
        auto label = L"ADD GAME";
        button(g, dc, ID_GAME_ADD, 0, place(button_width(dc, label)), label);
    }
}

struct WarningBlock
{
    const wchar_t *heading;
    const wchar_t *body;
};

static constexpr WarningBlock WARNING_BLOCKS[] = {
    {
        L"HOW IT WORKS",
        L"While you hold a turn key, Turnbinds moves your mouse for you. It never reads or changes the game, but anti-cheat can still tell the movement isn't coming from your hand."
    },
    {
        L"FACEIT AND OTHER THIRD-PARTY ANTI-CHEAT",
        L"Quit Turnbinds before you play there. Those platforms ban scripts and macros that give an edge, they can detect simulated mouse input, and they can ban your account for it."
    },
    {
        L"VALVE MATCHMAKING",
        L"Valve doesn't publish what VAC checks for, and automated input can get you kicked from official matches. No one can tell you it's safe there."
    },
    {
        L"WHERE TO USE IT",
        L"Offline practice, and community surf, bhop and movement servers that allow turn binds. Rules differ from server to server, so check first. Using it is at your own risk."
    }
};

static void primary_button(Gdiplus::Graphics &g, HDC dc, int id, const RECT &r, const wchar_t *label)
{
    auto d = sink(press(id));
    auto face = ui::inset(r, d, d);

    // A soft amber glow grows underneath on hover.
    auto hot = hover(id);
    if (hot > 0.01) {
        ui::chamfer(g, ui::inset(r, -S(3), -S(3)), S(8), ui::AMBER, ui::AMBER, 0.16 * hot);
    }
    ui::chamfer(g, face, S(6), ui::mix(ui::mix(ui::AMBER, ui::WHITE, hot * 0.2), ui::AMBER_DARK, press(id) * 0.6), ui::AMBER);

    auto label_rect = face;
    OffsetRect(&label_rect, 0, d > 0 ? 1 : 0);
    text(dc, label_rect, label, ui::BG, g_ui.font_button, DT_CENTER, S(2));
    hit(id, 0, r);
}

// Overlay panels are as tall as their content, centred, and slide up as they appear.
static RECT overlay_panel(Gdiplus::Graphics &g, int width, int height, double shown)
{
    auto x = (S(WIDTH) - width) / 2;
    int y = (S(HEIGHT) - height) / 2 + std::lround((1.0 - shown) * S(18));
    RECT panel = {x, y, x + width, y + height};
    ui::chamfer(g, panel, S(12), ui::BG_TOP, ui::AMBER);
    hit(ID_OVERLAY_PANEL, 0, panel);
    g_ui.panel_rect = ui::inset(panel, -1, -1);
    return panel;
}

static void paint_warning(Gdiplus::Graphics &g, HDC dc, double shown)
{
    auto width = S(640);
    auto pad = S(28);
    auto inner = width - 2 * pad;

    auto height = pad + S(30) + S(14);
    for (auto &block : WARNING_BLOCKS) {
        height += S(14) + S(4) + paragraph(dc, {0, 0, inner, 0}, block.body, 0, g_ui.font_body, false) + S(14);
    }
    height += S(4) + S(38) + pad;

    auto panel = overlay_panel(g, width, height, shown);
    auto left = panel.left + pad;
    auto right = left + inner;
    auto y = panel.top + pad;

    ui::warning_sign(g, left, y + S(2), S(26), ui::AMBER, ui::BG_TOP);
    text(dc, {left + S(38), y, right, y + S(30)}, L"BEFORE YOU PLAY", ui::AMBER, g_ui.font_heading, DT_LEFT, S(2));
    y += S(30) + S(14);

    for (auto &block : WARNING_BLOCKS) {
        text(dc, {left, y, right, y + S(14)}, block.heading, ui::DIM, g_ui.font_caps, DT_LEFT, S(1));
        y += S(14) + S(4);
        y += paragraph(dc, {left, y, right, y}, block.body, ui::TEXT, g_ui.font_body, true) + S(14);
    }

    y += S(4);
    auto center = (panel.left + panel.right) / 2;
    primary_button(g, dc, ID_OVERLAY_CLOSE, {center - S(120), y, center + S(120), y + S(38)}, g_state.warning_seen ? L"CLOSE" : L"GOT IT");
}

static void paint_game_picker(Gdiplus::Graphics &g, HDC dc, double shown)
{
    static constexpr auto EMPTY = L"Nothing to pick from yet. Start your game, then come back here and press Refresh.";

    auto width = S(560);
    auto pad = S(28);
    auto inner = width - 2 * pad;

    int count = g_ui.open_windows.size();
    auto list = (count > 0 ? count * S(38) : paragraph(dc, {0, 0, inner, 0}, EMPTY, 0, g_ui.font_body, false) + S(10));
    auto height = pad + S(30) + S(8) + S(20) + S(14) + list + S(8) + S(34) + pad;

    auto panel = overlay_panel(g, width, height, shown);
    auto left = panel.left + pad;
    auto right = left + inner;
    auto y = panel.top + pad;

    text(dc, {left, y, right, y + S(30)}, L"ADD A GAME", ui::AMBER, g_ui.font_heading, DT_LEFT, S(2));
    y += S(30) + S(8);
    text(dc, {left, y, right, y + S(20)}, L"Pick it from the windows that are open. Not listed? Start it first.", ui::TEXT, g_ui.font_body);
    y += S(20) + S(14);

    if (count == 0) {
        y += paragraph(dc, {left, y, right, y}, EMPTY, ui::DIM, g_ui.font_body, true) + S(10);
    }
    for (int i = 0; i < count; ++i) {
        RECT r = {left, y, right, y + S(32)};
        auto hot = hover(ID_PICK_GAME, i);
        ui::chamfer(g, r, S(5), ui::mix(ui::PANEL, ui::PANEL_HOT, hot), ui::mix(ui::BORDER, ui::AMBER, hot));
        text(dc, {r.left + S(12), r.top, r.right - S(170), r.bottom}, g_ui.open_windows[i].title.c_str(), ui::TEXT, g_ui.font_body);
        text(dc, {r.right - S(164), r.top, r.right - S(12), r.bottom}, g_ui.open_windows[i].process.c_str(), ui::FAINT, g_ui.font_small, DT_RIGHT);
        hit(ID_PICK_GAME, i, r);
        y += S(38);
    }

    y += S(8);
    button(g, dc, ID_PICK_REFRESH, 0, {left, y, left + S(150), y + S(34)}, L"REFRESH");
    button(g, dc, ID_OVERLAY_CLOSE, 0, {right - S(150), y, right, y + S(34)}, L"CANCEL");
}

// Only the controls whose purpose isn't obvious from their label get a tip.
static const wchar_t *tip_text(int id, int index)
{
    switch (id) {
    case ID_ENABLE:
        return L"The master switch. While it's off, Turnbinds never touches your mouse.";
    case ID_AUTO_SYNC:
        return L"Takes your sensitivity and m_yaw from CS2's saved settings, so you don't have to type them in.";
    case ID_GAME_ONLY:
        return L"Turns only while one of these games is the active window. Off, the binds work everywhere.";
    case ID_BIND:
        return L"Click, then press the key or mouse button you want. Esc leaves it as it was.";
    case ID_SPEED_REMOVE:
        return L"Removes the bottom speed.";
    case ID_GAME_REMOVE:
        return L"Take this game off the list.";
    case ID_SLIDER:
    case ID_VALUE:
        switch (index) {
        case SLOT_SENSITIVITY:
            return L"Your in-game sensitivity. Turnbinds needs it to turn at the speeds you set.";
        case SLOT_DPI:
            return L"Your mouse's DPI, from its own software. Only used for the cm per 360° figure.";
        case SLOT_ANGLESPEEDKEY:
            return L"How fast you turn while holding the slow-turn key, as a share of the current speed.";
        case SLOT_YAW:
            return L"Leave this at 0.022 unless you've changed m_yaw in the game.";
        }
        return nullptr;
    }
    return nullptr;
}

static void paint_tip(Gdiplus::Graphics &g, HDC dc, const RECT &client)
{
    auto body = (g_ui.tip_anim > 0.0) ? tip_text(g_ui.tip_id, g_ui.tip_index) : nullptr;
    const Hit *anchor = nullptr;
    for (auto &h : g_ui.hits) {
        if (h.id == g_ui.tip_id && h.index == g_ui.tip_index) {
            anchor = &h;
        }
    }
    if (body == nullptr || anchor == nullptr) {
        SetRectEmpty(&g_ui.tip_rect);
        return;
    }

    // As narrow as the text allows, up to a comfortable reading width.
    auto pad_x = S(11);
    auto pad_y = S(7);
    RECT measure = {0, 0, S(250), 0};
    auto prev = SelectObject(dc, g_ui.font_small);
    DrawTextW(dc, body, -1, &measure, DT_WORDBREAK | DT_NOPREFIX | DT_CALCRECT);
    SelectObject(dc, prev);
    auto w = ui::width(measure) + 2 * pad_x;
    auto h = ui::height(measure) + 2 * pad_y;

    // Below the control, centred on it, or above it if there's no room below.
    auto &a = anchor->rect;
    auto x = std::clamp(static_cast<int>(a.left + a.right - w) / 2, S(8), static_cast<int>(client.right) - w - S(8));
    auto below = (a.bottom + S(8) + h <= client.bottom - S(8));
    auto y = below ? a.bottom + S(8) : a.top - S(8) - h;
    y += std::lround((below ? -1 : 1) * S(4) * (1.0 - ui::ease_out_cubic(g_ui.tip_anim)));

    RECT r = {x, y, x + w, y + h};
    ui::chamfer(g, r, S(5), ui::PANEL, ui::BORDER);
    paragraph(dc, {r.left + pad_x, r.top + pad_y, r.right - pad_x, r.top + pad_y}, body, ui::TEXT, g_ui.font_small, true);
    g_ui.tip_rect = ui::inset(r, -1, -1);
}

// Copies the background gradient into `area`. A full-window GDI+ gradient
// was the single most expensive thing drawn each frame, so it is rendered
// once per window size and blitted after that.
static void paint_background(HDC dc, const RECT &client, const RECT &area)
{
    if (g_ui.background == nullptr || g_ui.background_size.cx != client.right || g_ui.background_size.cy != client.bottom) {
        if (g_ui.background != nullptr) {
            DeleteObject(g_ui.background);
        }
        auto screen = GetDC(nullptr);
        g_ui.background = CreateCompatibleBitmap(screen, client.right, client.bottom);
        ReleaseDC(nullptr, screen);
        g_ui.background_size = {client.right, client.bottom};

        auto memory = CreateCompatibleDC(dc);
        auto prev = SelectObject(memory, g_ui.background);
        {
            // The brush is a little taller than the window: GDI+ gradients wrap
            // around at their edges and would leave a stray line otherwise.
            Gdiplus::Graphics g(memory);
            Gdiplus::LinearGradientBrush brush(Gdiplus::Rect(0, -1, client.right, client.bottom + 2), ui::color(ui::BG_TOP), ui::color(ui::BG), Gdiplus::LinearGradientModeVertical);
            g.FillRectangle(&brush, 0, 0, static_cast<INT>(client.right), static_cast<INT>(client.bottom));
        }
        SelectObject(memory, prev);
        DeleteDC(memory);
    }

    auto memory = CreateCompatibleDC(dc);
    auto prev = SelectObject(memory, g_ui.background);
    BitBlt(dc, area.left, area.top, ui::width(area), ui::height(area), memory, area.left, area.top, SRCCOPY);
    SelectObject(memory, prev);
    DeleteDC(memory);
}

static void paint(HDC dc, const RECT &client)
{
    // The background goes down before GDI+ takes hold of the DC.
    paint_background(dc, client, client);

    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

    g_ui.hits.clear();
    g_ui.interactive = (g_ui.overlay == Overlay::NONE);

    paint_header(g, dc);
    if (g_ui.settings_open) {
        paint_status(g, dc, 298, 19, false);
        paint_speeds(g, dc);
        paint_controls(g, dc);
        paint_mouse(g, dc);
        paint_games(g, dc);
    } else {
        paint_status(g, dc, MARGIN, 60, true);
        paint_presets(g, dc);
    }

    if (g_ui.overlay_anim > 0.0) {
        g_ui.interactive = (g_ui.overlay != Overlay::NONE);
        ui::fill(g, client, RGB(3, 6, 11), 0.74 * g_ui.overlay_anim);
        hit(ID_OVERLAY, 0, client);

        if (!g_ui.draw_panel) {
            return;
        }
        if (g_ui.overlay_drawn == Overlay::WARNING) {
            paint_warning(g, dc, g_ui.overlay_anim);
        } else {
            paint_game_picker(g, dc, g_ui.overlay_anim);
        }
    }

    paint_focus(g);
    if (g_ui.draw_tip) {
        paint_tip(g, dc, client);
    }
}

static std::vector<Band> reveal_bands()
{
    if (g_ui.settings_open) {
        // Header, then the left column, then the right column top to bottom.
        constexpr auto SPLIT = RIGHT - 12;
        return {
            {0, 0, WIDTH, 64, 0.00},
            {0, 64, SPLIT, HEIGHT, 0.05},
            {SPLIT, 64, WIDTH, 210, 0.09},
            {SPLIT, 210, WIDTH, 397, 0.13},
            {SPLIT, 397, WIDTH, HEIGHT, 0.17},
        };
    }
    // Full width and open at the bottom: on first launch the home page is shown
    // in the larger window behind the warning. Bands are clipped to the window.
    return {
        {0, 0, WIDTH, 56, 0.00},
        {0, 56, WIDTH, 98, 0.10},
        {0, 98, WIDTH, 166, 0.17},
        {0, 166, WIDTH, HEIGHT, 0.24},
    };
}

static HBITMAP layer(HDC dc, int i, const RECT &client)
{
    if (g_ui.layer_size.cx != client.right || g_ui.layer_size.cy != client.bottom) {
        for (auto &bitmap : g_ui.layer) {
            if (bitmap != nullptr) {
                DeleteObject(bitmap);
                bitmap = nullptr;
            }
        }
        g_ui.layer_size = {client.right, client.bottom};
    }
    if (g_ui.layer[i] == nullptr) {
        g_ui.layer[i] = CreateCompatibleBitmap(dc, client.right, client.bottom);
    }
    return g_ui.layer[i];
}

static void blend(HDC dest, const RECT &to, HDC source, const RECT &from, double alpha)
{
    BLENDFUNCTION fn = {AC_SRC_OVER, 0, static_cast<BYTE>(std::lround(std::clamp(alpha, 0.0, 1.0) * 255.0)), 0};
    if (fn.SourceConstantAlpha == 0) {
        return;
    }
    GdiAlphaBlend(dest, to.left, to.top, ui::width(to), ui::height(to), source, from.left, from.top, ui::width(from), ui::height(from), fn);
}

// A memory DC with one of the scratch layers selected, put back on scope exit.
struct LayerDC
{
    HDC dc;
    HGDIOBJ prev;

    LayerDC(HDC screen, int i, const RECT &client)
    {
        dc = CreateCompatibleDC(screen);
        prev = SelectObject(dc, layer(screen, i, client));
    }

    ~LayerDC()
    {
        SelectObject(dc, prev);
        DeleteDC(dc);
    }
};

// Paints a full frame into `frame`, then layers on whatever is mid-animation:
// the overlay panel fading in over the page, and the reveal, where each band
// of the page fades and rises into place a moment after the one before it.
// The finished picture is left in `frame`.
static void compose(HDC screen, HDC frame, const RECT &client)
{
    if (g_ui.motion && g_ui.overlay_anim > 0.0 && g_ui.overlay_anim < 1.0) {
        // The page without the panel is painted first, because the full
        // paint has to come last: it leaves the hit areas behind for the mouse.
        LayerDC page(screen, 0, client);
        g_ui.draw_panel = false;
        paint(page.dc, client);
        g_ui.draw_panel = true;
        paint(frame, client);
        blend(page.dc, g_ui.panel_rect, frame, g_ui.panel_rect, ui::ease_out_cubic(g_ui.overlay_anim));
        BitBlt(frame, 0, 0, client.right, client.bottom, page.dc, 0, 0, SRCCOPY);
    } else if (g_ui.motion && g_ui.tip_anim > 0.0 && g_ui.tip_anim < 1.0) {
        // Same trick for a tooltip fading in or out.
        LayerDC page(screen, 0, client);
        g_ui.draw_tip = false;
        paint(page.dc, client);
        g_ui.draw_tip = true;
        paint(frame, client);
        if (!IsRectEmpty(&g_ui.tip_rect)) {
            blend(page.dc, g_ui.tip_rect, frame, g_ui.tip_rect, ui::ease_out_cubic(g_ui.tip_anim));
        }
        BitBlt(frame, 0, 0, client.right, client.bottom, page.dc, 0, 0, SRCCOPY);
    } else {
        paint(frame, client);
    }

    // Newly added rows: background first, then the row on top, faded and rising.
    if (!g_ui.fades.empty()) {
        LayerDC out(screen, 1, client);
        BitBlt(out.dc, 0, 0, client.right, client.bottom, frame, 0, 0, SRCCOPY);
        for (auto &fade : g_ui.fades) {
            auto t = static_cast<double>(win32::performance_counter() - fade.start) / win32::performance_counter_frequency();
            auto p = ui::progress(t, 0.0, REVEAL_SWITCH);
            auto from = rc(fade.rect.left, fade.rect.top, ui::width(fade.rect), ui::height(fade.rect));
            paint_background(out.dc, client, from);
            auto to = from;
            OffsetRect(&to, 0, std::lround(S(6) * (1.0 - ui::ease_out_quint(p))));
            blend(out.dc, to, frame, from, ui::ease_out_cubic(p));
        }
        BitBlt(frame, 0, 0, client.right, client.bottom, out.dc, 0, 0, SRCCOPY);
    }

    if (!revealing()) {
        return;
    }

    LayerDC out(screen, 1, client);
    paint_background(out.dc, client, client);

    auto time = reveal_time();
    auto length = g_ui.intro ? REVEAL_INTRO : REVEAL_SWITCH;
    auto rise = g_ui.intro ? 12.0 : 6.0;
    for (auto &band : reveal_bands()) {
        auto p = ui::progress(time, band.delay, length);
        if (p <= 0.0) {
            continue;
        }
        auto from = rc(band.left, band.top, band.right - band.left, band.bottom - band.top);
        from.right = std::min(from.right, client.right);
        from.bottom = std::min(from.bottom, client.bottom);
        auto to = from;
        OffsetRect(&to, 0, std::lround(S(rise) * (1.0 - ui::ease_out_quint(p))));
        to.bottom = std::min(to.bottom, client.bottom);
        from.bottom = from.top + ui::height(to);
        if (ui::height(to) > 0) {
            blend(out.dc, to, frame, from, ui::ease_out_cubic(p));
        }
    }
    BitBlt(frame, 0, 0, client.right, client.bottom, out.dc, 0, 0, SRCCOPY);
}

static void push_settings()
{
    EngineSettings settings;
    for (int i = 0; i < std::size(settings.binds); ++i) {
        settings.binds[i] = g_state.binds[i];
    }
    settings.yawspeeds = g_state.yawspeeds;
    settings.sensitivity = g_state.sensitivity;
    settings.anglespeedkey = g_state.anglespeedkey;
    settings.yaw = g_state.yaw;
    settings.rate = g_state.rate;
    settings.sleep = g_state.sleep;
    settings.enabled = g_state.enabled && g_state.warning_seen && !g_state.old_instance && g_ui.capturing == -1;
    settings.game_only = g_state.game_only;
    settings.games = g_state.games;
    g_engine.update(std::move(settings));
}

template <size_t N>
static void copy(wchar_t (&dest)[N], const std::wstring &text)
{
    std::swprintf(dest, N, L"%ls", text.c_str());
    dest[N - 1] = L'\0';
}

void State::on_config_loaded(Config &config)
{
    binds[std::to_underlying(Bind::LEFT)] = config.bind_left;
    binds[std::to_underlying(Bind::RIGHT)] = config.bind_right;
    binds[std::to_underlying(Bind::SPEED)] = config.bind_speed;
    binds[std::to_underlying(Bind::CYCLE)] = config.bind_cycle;

    yawspeeds = parse_doubles(config.cl_yawspeed);
    if (yawspeeds.size() > MAX_SPEEDS) {
        yawspeeds.resize(MAX_SPEEDS);
    }
    if (yawspeeds.empty()) {
        yawspeeds = {75.0, 120.0, 210.0};
    }
    for (auto &yawspeed : yawspeeds) {
        yawspeed = sanitize(yawspeed, 0);
    }

    int current = config.current;
    if (current < 0 || current >= yawspeeds.size()) {
        current = 0;
    }
    g_engine.set_current(current);

    // Earlier versions could cycle these as well. Keep the value that was in use.
    auto pick = [current](const wchar_t *text, int slot, double fallback) {
        auto values = parse_doubles(text);
        if (values.empty()) {
            return fallback;
        }
        return sanitize(values[current < values.size() ? current : 0], slot);
    };
    sensitivity = pick(config.sensitivity, SLOT_SENSITIVITY, 1.0);
    anglespeedkey = pick(config.cl_anglespeedkey, SLOT_ANGLESPEEDKEY, 0.67);
    yaw = pick(config.m_yaw, SLOT_YAW, 0.022);
    mouse_dpi = pick(config.mouse_dpi, SLOT_DPI, 800.0);

    auto rates = parse_doubles(config.rate);
    rate = (rates.size() == 1 && rates[0] > 0.0 ? rates[0] : 1000.0);
    auto sleeps = parse_doubles(config.sleep);
    sleep = (sleeps.size() == 1 && sleeps[0] >= 0.0 && sleeps[0] < 1000000.0 ? sleeps[0] : 3500.0);

    enabled = config.enabled;
    auto_sync = config.auto_sync;
    game_only = config.game_only;
    warning_seen = config.warning_seen;

    games.clear();
    std::wstring game;
    for (auto p = config.games; ; ++p) {
        if (*p != L'|' && *p != L'\0') {
            game += *p;
            continue;
        }
        if (!game.empty() && games.size() < MAX_GAMES) {
            CharLowerBuffW(game.data(), game.size());
            games.push_back(game);
        }
        game.clear();
        if (*p == L'\0') {
            break;
        }
    }

    placement = config.placement;
}

void State::on_config_save(Config &config)
{
    config.bind_left = binds[std::to_underlying(Bind::LEFT)];
    config.bind_right = binds[std::to_underlying(Bind::RIGHT)];
    config.bind_speed = binds[std::to_underlying(Bind::SPEED)];
    config.bind_cycle = binds[std::to_underlying(Bind::CYCLE)];

    std::wstring list;
    for (auto yawspeed : yawspeeds) {
        list += (list.empty() ? L"" : L" ") + number(yawspeed, 4);
    }
    copy(config.cl_yawspeed, list);
    copy(config.sensitivity, number(sensitivity, 6));
    copy(config.cl_anglespeedkey, number(anglespeedkey, 6));
    copy(config.m_yaw, number(yaw, 6));
    copy(config.mouse_dpi, number(mouse_dpi, 2));
    copy(config.rate, number(rate, 4));
    copy(config.sleep, number(sleep, 4));

    list.clear();
    for (auto &game : games) {
        list += (list.empty() ? L"" : L"|") + game;
    }
    copy(config.games, list);

    config.enabled = enabled;
    config.auto_sync = auto_sync;
    config.game_only = game_only;
    config.warning_seen = warning_seen;
    config.current = g_engine.current();
    config.placement = placement;
}

void State::on_changed()
{
    push_settings();
    g_ui.dirty = true;
}

// Picks up what can change behind our back: the game's own settings, and an
// old console copy of the program being started next to this one.
void State::detect()
{
    detected = cs2::detect();
    // The console versions keep a hidden window of this class around.
    old_instance = (FindWindowW(L"turnbinds", nullptr) != nullptr);

    auto prev_sensitivity = sensitivity;
    auto prev_yaw = yaw;
    if (auto_sync && detected.sensitivity) {
        sensitivity = sanitize(*detected.sensitivity, SLOT_SENSITIVITY);
    }
    if (auto_sync && detected.m_yaw) {
        yaw = sanitize(*detected.m_yaw, SLOT_YAW);
    }

    if (sensitivity != prev_sensitivity || yaw != prev_yaw) {
        g_ui.dirty = true;
    }
    push_settings();
}

static Config *g_config;

static void save()
{
    g_state.on_config_save(*g_config);
    g_config->save(g_ui.ini_path, g_ui.version_info->name);
    g_ui.dirty = false;
}

static void finish_edit(bool commit)
{
    if (g_ui.editing == -1) {
        return;
    }
    auto slot = std::exchange(g_ui.editing, -1);

    wchar_t buffer[64];
    GetWindowTextW(g_ui.edit, buffer, std::size(buffer));
    auto focused = (GetFocus() == g_ui.edit);
    ShowWindow(g_ui.edit, SW_HIDE);
    if (focused) {
        SetFocus(g_ui.hwnd);
    }

    if (!commit) {
        return;
    }

    // Accept "0,65" and "67 %" the way people type them.
    for (auto p = buffer; *p != L'\0'; ++p) {
        if (*p == L',') {
            *p = L'.';
        } else if (*p == L'%') {
            *p = L' ';
        }
    }
    double d;
    auto end = parse_double(wcsstrip(buffer), d);
    if (std::isnan(d) || *end != L'\0') {
        return;
    }

    g_state.value(slot) = sanitize(d / slot_range(slot).display_scale, slot);
    g_ui.flash[slot] = 1.0;
    g_state.on_changed();
}

static void begin_edit(int slot)
{
    auto range = slot_range(slot);
    auto &r = g_ui.value_rect[slot];
    auto height = S(18);

    SetWindowTextW(g_ui.edit, number(g_state.value(slot) * range.display_scale, range.decimals).c_str());
    MoveWindow(g_ui.edit, r.left + S(5), (r.top + r.bottom - height) / 2, ui::width(r) - S(10), height, false);
    g_ui.editing = slot;
    ShowWindow(g_ui.edit, SW_SHOW);
    SetFocus(g_ui.edit);
    // Rather than the system's blue selection, a fresh box shows its value in
    // amber with the caret at the end, and the first key typed replaces it.
    g_ui.edit_fresh = true;
    auto end = GetWindowTextLengthW(g_ui.edit);
    SendMessageW(g_ui.edit, EM_SETSEL, end, end);
}

static void set_edit_fresh(bool fresh)
{
    if (g_ui.edit_fresh != fresh) {
        g_ui.edit_fresh = fresh;
        InvalidateRect(g_ui.edit, nullptr, true);
    }
}

static LRESULT CALLBACK edit_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg) {
    case WM_GETDLGCODE:
        return DLGC_WANTALLKEYS | DLGC_HASSETSEL;
    case WM_KEYDOWN:
        if (wParam == VK_RETURN || wParam == VK_ESCAPE) {
            finish_edit(wParam == VK_RETURN);
            return 0;
        }
        // Tab keeps the value and moves on, as it would in any form.
        if (wParam == VK_TAB) {
            finish_edit(true);
            move_focus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1);
            return 0;
        }
        // Moving the caret means the user wants to edit, not replace.
        if (wParam == VK_LEFT || wParam == VK_RIGHT || wParam == VK_HOME || wParam == VK_END) {
            set_edit_fresh(false);
        }
        break;
    case WM_LBUTTONDOWN:
        set_edit_fresh(false);
        break;
    case WM_CHAR:
        // The edit control would beep on these.
        if (wParam == VK_RETURN || wParam == VK_ESCAPE || wParam == VK_TAB) {
            return 0;
        }
        // The first key typed into a fresh box replaces what was there.
        if (g_ui.edit_fresh && (wParam == VK_BACK || wParam >= L' ')) {
            set_edit_fresh(false);
            SetWindowTextW(hwnd, L"");
            if (wParam == VK_BACK) {
                return 0;
            }
        }
        break;
    case WM_KILLFOCUS:
        finish_edit(true);
        break;
    }
    return CallWindowProcW(g_ui.edit_proc, hwnd, uMsg, wParam, lParam);
}

static void drag_slider(int slot, int x)
{
    auto range = slot_range(slot);
    auto &r = g_ui.slider_rect[slot];
    auto t = std::clamp(static_cast<double>(x - r.left) / ui::width(r), 0.0, 1.0);
    auto value = range.slider_min + t * (range.slider_max - range.slider_min);
    g_state.value(slot) = std::round(value / range.step) * range.step;
    g_state.on_changed();
}

static void nudge(int slot, int steps)
{
    if (!g_state.editable(slot)) {
        return;
    }
    auto value = g_state.value(slot) + steps * slot_range(slot).step;
    g_state.value(slot) = sanitize(std::round(value * 1e6) / 1e6, slot);
    g_ui.flash[slot] = 1.0;
    g_state.on_changed();
}

static void fit_window(HWND hwnd, UINT dpi, const POINT *position);

static void resize_view()
{
    RECT window;
    GetWindowRect(g_ui.hwnd, &window);
    POINT position = {window.left, window.top};
    g_ui.hits.clear();
    g_ui.hot_id = ID_NONE;
    fit_window(g_ui.hwnd, GetDpiForWindow(g_ui.hwnd), &position);
    InvalidateRect(g_ui.hwnd, nullptr, false);
}

static void open_overlay(Overlay overlay)
{
    auto was_expanded = expanded_view();
    g_ui.overlay = overlay;
    g_ui.overlay_drawn = overlay;
    if (!was_expanded) {
        resize_view();
    }

    // Focus moves into the panel, onto its way out, and comes back on close.
    g_ui.return_id = g_ui.focus_id;
    g_ui.return_index = g_ui.focus_index;
    set_focus(ID_OVERLAY_CLOSE, 0);
}

static void close_overlay()
{
    set_focus(g_ui.return_id, g_ui.return_index);
    g_ui.return_id = ID_NONE;
    g_ui.overlay = Overlay::NONE;
    if (!expanded_view()) {
        g_ui.overlay_anim = 0.0;
        resize_view();
    }
}

static void refresh_open_windows()
{
    g_ui.open_windows.clear();
    for (auto &window : game::open_windows()) {
        auto listed = (std::find(g_state.games.begin(), g_state.games.end(), window.process) != g_state.games.end());
        if (!listed && g_ui.open_windows.size() < 8) {
            g_ui.open_windows.push_back(std::move(window));
        }
    }
}

static void click(int id, int index)
{
    switch (id) {
    case ID_WARNING:
        open_overlay(Overlay::WARNING);
        break;
    case ID_SETTINGS:
        finish_edit(true);
        g_ui.settings_open = !g_ui.settings_open;
        resize_view();
        start_reveal(false);
        break;
    case ID_SPEED_CHIP:
        g_engine.set_current(index);
        g_ui.dirty = true;
        break;
    case ID_SPEED_ADD:
        g_state.yawspeeds.push_back(std::min(g_state.yawspeeds.back() + 45.0, slot_range(0).slider_max));
        g_state.on_changed();
        if (g_ui.motion) {
            // Must match the row layout in paint_speeds().
            auto y = 113 + (static_cast<int>(g_state.yawspeeds.size()) - 1) * 36;
            g_ui.fades.push_back({{MARGIN, y - 2, MARGIN + COLUMN, y + 30}, win32::performance_counter()});
        }
        break;
    case ID_SPEED_REMOVE:
        g_state.yawspeeds.pop_back();
        if (g_engine.current() >= g_state.yawspeeds.size()) {
            g_engine.set_current(0);
        }
        g_state.on_changed();
        break;
    case ID_VALUE:
        begin_edit(index);
        break;
    case ID_BIND:
        g_ui.capturing = index;
        g_ui.bind_capturer.start();
        push_settings();
        break;
    case ID_AUTO_SYNC:
        g_state.auto_sync = !g_state.auto_sync;
        g_state.detect();
        g_state.on_changed();
        break;
    case ID_GAME_ONLY:
        g_state.game_only = !g_state.game_only;
        g_state.on_changed();
        break;
    case ID_GAME_REMOVE:
        g_state.games.erase(g_state.games.begin() + index);
        g_state.on_changed();
        break;
    case ID_GAME_ADD:
        refresh_open_windows();
        open_overlay(Overlay::GAMES);
        break;
    case ID_ENABLE:
        g_state.enabled = !g_state.enabled;
        g_state.on_changed();
        break;
    case ID_OVERLAY:
        // The warning has to be acknowledged once before it can be dismissed.
        if (g_ui.overlay == Overlay::GAMES || g_state.warning_seen) {
            close_overlay();
        }
        break;
    case ID_OVERLAY_CLOSE:
        if (g_ui.overlay == Overlay::WARNING && !g_state.warning_seen) {
            g_state.warning_seen = true;
            g_state.on_changed();
        }
        close_overlay();
        break;
    case ID_PICK_GAME:
        g_state.games.push_back(g_ui.open_windows[index].process);
        g_state.on_changed();
        close_overlay();
        break;
    case ID_PICK_REFRESH:
        refresh_open_windows();
        break;
    }
}

// Keyboard control: Tab moves focus, Enter or Space presses, arrows adjust.
// Returns whether the key was used.
static bool focus_key(WPARAM vk, bool repeat)
{
    // A panel that is still fading in can't be read yet, so it can't be answered either.
    if (g_ui.overlay != Overlay::NONE && (intro_running() || g_ui.overlay_anim < 0.5)) {
        return false;
    }

    auto shift = GetKeyState(VK_SHIFT) < 0;
    if (vk == VK_TAB) {
        move_focus(shift ? -1 : 1);
        return true;
    }

    // The number keys pick a speed directly, from anywhere outside a panel.
    int count = g_state.yawspeeds.size();
    if (g_ui.overlay == Overlay::NONE && vk >= '1' && vk < '1' + count) {
        click(ID_SPEED_CHIP, vk - '1');
        return true;
    }

    auto h = focused_hit();
    if (h == nullptr) {
        return false;
    }
    auto id = h->id;
    auto index = h->index;

    if (vk == VK_RETURN || vk == VK_SPACE) {
        // One press per keypress: holding Space mustn't flick a switch back and forth.
        if (id == ID_SLIDER || repeat) {
            return true;
        }
        g_ui.keyboard = true;
        g_ui.press[id][index] = 1.0;
        click(id, index);
        return true;
    }

    auto up = (vk == VK_RIGHT || vk == VK_UP);
    auto down = (vk == VK_LEFT || vk == VK_DOWN);
    if (!up && !down) {
        return false;
    }
    g_ui.keyboard = true;

    if (id == ID_SLIDER || id == ID_VALUE) {
        nudge(index, (up ? 1 : -1) * (shift ? 10 : 1));
        return true;
    }
    if (id == ID_SPEED_CHIP) {
        // The chips behave like a radio group: arrows move the selection with the focus.
        auto next = std::clamp(index + (up ? 1 : -1), 0, count - 1);
        click(ID_SPEED_CHIP, next);
        set_focus(ID_SPEED_CHIP, next);
        return true;
    }
    return false;
}

// Shift, Ctrl and Alt arrive without a side. Binds are stored per side.
static int sided_vk(WPARAM vk, LPARAM lParam)
{
    auto scan = (lParam >> 16) & 0xFF;
    auto extended = ((lParam >> 24) & 1) != 0;

    switch (vk) {
    case VK_SHIFT:
        return (scan == MapVirtualKeyW(VK_RSHIFT, MAPVK_VK_TO_VSC) || GetKeyState(VK_RSHIFT) < 0) ? VK_RSHIFT : VK_LSHIFT;
    case VK_CONTROL:
        return (extended || GetKeyState(VK_RCONTROL) < 0) ? VK_RCONTROL : VK_LCONTROL;
    case VK_MENU:
        return (extended || GetKeyState(VK_RMENU) < 0) ? VK_RMENU : VK_LMENU;
    default:
        return vk;
    }
}

static void finish_capture(int vk)
{
    if (vk != VK_ESCAPE) {
        g_state.binds[g_ui.capturing] = vk;
    }
    g_ui.capturing = -1;
    g_state.on_changed();
}

static void set_hot(const Hit *hit)
{
    g_ui.hot_id = (hit != nullptr ? hit->id : ID_NONE);
    g_ui.hot_index = (hit != nullptr ? hit->index : 0);
}

static void animate(double dt)
{
    for (int id = 0; id < ID_COUNT; ++id) {
        for (int index = 0; index < MAX_INDEX; ++index) {
            ui::ease(g_ui.hover[id][index], (id == g_ui.hot_id && index == g_ui.hot_index) ? 1.0 : 0.0, dt, 16.0);
            ui::ease(g_ui.press[id][index], (id == g_ui.down_id && index == g_ui.down_index) ? 1.0 : 0.0, dt, 24.0);
        }
    }

    g_ui.time += dt;

    for (int i = 0; i < 4; ++i) {
        ui::ease(g_ui.ring[i], g_ui.ring_target[i], dt, g_ui.motion ? 26.0 : 1e6);
    }
    ui::ease(g_ui.ring_alpha, g_ui.ring_shown ? 1.0 : 0.0, dt, g_ui.motion ? 20.0 : 1e6);

    // With animations turned off in Windows, things change state instantly.
    auto rate = [](double r) { return g_ui.motion ? r : 1e6; };
    ui::ease(g_ui.enable_anim, g_state.enabled ? 1.0 : 0.0, dt, rate(12.0));
    ui::ease(g_ui.auto_sync_anim, g_state.auto_sync ? 1.0 : 0.0, dt, rate(16.0));
    ui::ease(g_ui.game_only_anim, g_state.game_only ? 1.0 : 0.0, dt, rate(16.0));

    // On first launch the warning waits for the intro to finish rather than fighting it.
    auto overlay_shown = (g_ui.overlay != Overlay::NONE && !intro_running());
    ui::ease(g_ui.overlay_anim, overlay_shown ? 1.0 : 0.0, dt, rate(11.0));

    int count = g_state.yawspeeds.size();
    double current = std::clamp(g_engine.current(), 0, count - 1);
    if (g_ui.chip_anim < 0.0 || g_ui.chip_anim > count - 1) {
        g_ui.chip_anim = current;
    }
    ui::ease(g_ui.chip_anim, current, dt, rate(18.0));

    // Tooltips follow the pointer, or keyboard focus when the keyboard is in use.
    int source_id = ID_NONE;
    auto source_index = 0;
    if (g_ui.keyboard) {
        source_id = g_ui.focus_id;
        source_index = g_ui.focus_index;
    } else if (g_ui.tracking && g_ui.down_id == ID_NONE) {
        source_id = g_ui.hot_id;
        source_index = g_ui.hot_index;
    }
    if (source_id != g_ui.tip_source_id || source_index != g_ui.tip_source_index) {
        g_ui.tip_source_id = source_id;
        g_ui.tip_source_index = source_index;
        g_ui.tip_rest = 0.0;
    } else {
        g_ui.tip_rest += dt;
    }
    auto tip_wanted = g_ui.tip_rest > 0.6 && g_ui.overlay == Overlay::NONE && g_ui.editing == -1 && g_ui.capturing == -1
        && tip_text(source_id, source_index) != nullptr;
    if (tip_wanted && (source_id != g_ui.tip_id || source_index != g_ui.tip_index)) {
        // A different control: the old tip goes at once, the new one fades in.
        g_ui.tip_id = source_id;
        g_ui.tip_index = source_index;
        g_ui.tip_anim = 0.0;
    }
    ui::ease(g_ui.tip_anim, tip_wanted ? 1.0 : 0.0, dt, rate(tip_wanted ? 16.0 : 24.0));

    for (auto &flash : g_ui.flash) {
        ui::ease(flash, 0.0, dt, rate(5.0));
    }

    // Status: fade the old one out, swap, fade the new one in. About 120 ms each way.
    COLORREF color;
    std::wstring label = status_label(color);
    if (label != g_ui.status_next || color != g_ui.status_next_color) {
        g_ui.status_next = label;
        g_ui.status_next_color = color;
    }
    auto changing = (g_ui.status_text != g_ui.status_next || g_ui.status_color != g_ui.status_next_color);
    auto step = g_ui.motion ? dt * 8.0 : 1.0;
    if (changing) {
        g_ui.status_fade = std::max(0.0, g_ui.status_fade - step);
        if (g_ui.status_fade == 0.0 || g_ui.status_text.empty()) {
            g_ui.status_text = g_ui.status_next;
            g_ui.status_color = g_ui.status_next_color;
            g_ui.status_fade = 0.0;
        }
    } else {
        g_ui.status_fade = std::min(1.0, g_ui.status_fade + step);
    }

    std::erase_if(g_ui.fades, [](const Ui::Fade &fade) {
        return static_cast<double>(win32::performance_counter() - fade.start) / win32::performance_counter_frequency() > REVEAL_SWITCH;
    });
}

static bool animating()
{
    int count = g_state.yawspeeds.size();
    double current = std::clamp(g_engine.current(), 0, count - 1);
    return intro_running() || revealing() || (g_ui.overlay_anim > 0.0 && g_ui.overlay_anim < 1.0) || g_ui.chip_anim != current
        || g_ui.status_fade < 1.0 || !g_ui.fades.empty()
        || (g_ui.tip_anim > 0.0 && g_ui.tip_anim < 1.0)
        || (g_ui.ring_alpha > 0.0 && g_ui.ring_alpha < 1.0)
        || (g_ui.ring_alpha > 0.0 && !std::equal(std::begin(g_ui.ring), std::end(g_ui.ring), std::begin(g_ui.ring_target)));
}

static void read_motion_setting()
{
    BOOL enabled = true;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) {
        g_ui.motion = enabled;
    }
}

// Sizes the window for the monitor it is on, and shrinks the whole interface
// when that monitor is too small to show it at full size.
static void fit_window(HWND hwnd, UINT dpi, const POINT *position)
{
    MONITORINFO monitor = {};
    monitor.cbSize = sizeof(monitor);
    GetMonitorInfoW(position != nullptr ? MonitorFromPoint(*position, MONITOR_DEFAULTTONEAREST) : MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor);
    auto &work = monitor.rcWork;

    RECT frame = {};
    AdjustWindowRectExForDpi(&frame, WINDOW_STYLE, false, 0, dpi);

    const auto width = expanded_view() ? WIDTH : HOME_WIDTH;
    const auto height = expanded_view() ? HEIGHT : HOME_HEIGHT;
    auto scale = dpi / 96.0;
    auto fit = std::min({
        1.0,
        (ui::width(work) - ui::width(frame)) / (width * scale),
        (ui::height(work) - ui::height(frame)) / (height * scale)
    });
    g_ui.scale = scale * std::max(fit, 0.5);
    create_scaled_resources();

    RECT window = {0, 0, S(width), S(height)};
    AdjustWindowRectExForDpi(&window, WINDOW_STYLE, false, 0, dpi);
    auto w = ui::width(window);
    auto h = ui::height(window);
    auto x = (position != nullptr ? position->x : work.left + (ui::width(work) - w) / 2);
    auto y = (position != nullptr ? position->y : work.top + (ui::height(work) - h) / 2);
    x = std::clamp(x, work.left, std::max(work.left, work.right - w));
    y = std::clamp(y, work.top, std::max(work.top, work.bottom - h));
    SetWindowPos(hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    switch (uMsg) {
    case WM_CREATE:
        g_ui.hwnd = hwnd;
        g_ui.edit_brush = CreateSolidBrush(ui::FIELD);
        g_ui.edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | ES_CENTER | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
        g_ui.edit_proc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(g_ui.edit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(edit_proc)));
        SendMessageW(g_ui.edit, EM_SETLIMITTEXT, 12, 0);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        {
            PAINTSTRUCT ps;
            auto dc = BeginPaint(hwnd, &ps);

            RECT client;
            GetClientRect(hwnd, &client);
            if (client.right > 0 && client.bottom > 0) {
                if (g_ui.buffer == nullptr || g_ui.buffer_size.cx != client.right || g_ui.buffer_size.cy != client.bottom) {
                    if (g_ui.buffer != nullptr) {
                        DeleteObject(g_ui.buffer);
                    }
                    g_ui.buffer = CreateCompatibleBitmap(dc, client.right, client.bottom);
                    g_ui.buffer_size = {client.right, client.bottom};
                }

                // The intro's clock starts on the first frame actually drawn,
                // not at launch, so start-up time doesn't eat into it.
                if (g_ui.reveal_pending) {
                    g_ui.reveal_pending = false;
                    start_reveal(true);
                }

                auto memory = CreateCompatibleDC(dc);
                auto prev = SelectObject(memory, g_ui.buffer);
                auto paint_start = win32::performance_counter();
                compose(dc, memory, client);
                if (g_ui.stats) {
                    // Frame rate and draw time over the last second, for performance work.
                    static long long window_start = paint_start;
                    static int frames = 0;
                    static double total_ms = 0.0, worst_ms = 0.0;
                    static wchar_t stats[96] = L"";
                    auto ms = 1000.0 * (win32::performance_counter() - paint_start) / win32::performance_counter_frequency();
                    ++frames;
                    total_ms += ms;
                    worst_ms = std::max(worst_ms, ms);
                    auto elapsed = static_cast<double>(paint_start - window_start) / win32::performance_counter_frequency();
                    if (elapsed >= 1.0) {
                        std::swprintf(stats, std::size(stats), L"%.0f fps  draw %.1f ms avg / %.1f max", frames / elapsed, total_ms / frames, worst_ms);
                        window_start = paint_start;
                        frames = 0;
                        total_ms = worst_ms = 0.0;
                    }
                    text(memory, {S(6), client.bottom - S(18), client.right, client.bottom}, stats, ui::GREEN, g_ui.font_small);
                }
                BitBlt(dc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
                SelectObject(memory, prev);
                DeleteDC(memory);
            }

            EndPaint(hwnd, &ps);
        }
        return 0;
    case WM_CTLCOLOREDIT:
        SetTextColor(reinterpret_cast<HDC>(wParam), g_ui.edit_fresh ? ui::AMBER : ui::TEXT);
        SetBkColor(reinterpret_cast<HDC>(wParam), ui::FIELD);
        return reinterpret_cast<LRESULT>(g_ui.edit_brush);
    case WM_MOUSEMOVE:
        {
            POINT point = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (!g_ui.tracking) {
                TRACKMOUSEEVENT track = {};
                track.cbSize = sizeof(track);
                track.dwFlags = TME_LEAVE;
                track.hwndTrack = hwnd;
                TrackMouseEvent(&track);
                g_ui.tracking = true;
            }

            if (g_ui.down_id == ID_SLIDER) {
                drag_slider(g_ui.down_index, point.x);
            } else {
                set_hot(hit_test(point));
            }
        }
        return 0;
    case WM_MOUSELEAVE:
        g_ui.tracking = false;
        if (g_ui.down_id == ID_NONE) {
            set_hot(nullptr);
        }
        return 0;
    case WM_SETCURSOR:
        if (reinterpret_cast<HWND>(wParam) == hwnd && LOWORD(lParam) == HTCLIENT && g_ui.hot_id != ID_NONE && g_ui.hot_id != ID_OVERLAY && g_ui.hot_id != ID_OVERLAY_PANEL) {
            // Number boxes take typing, so they get the text cursor.
            SetCursor(LoadCursor(nullptr, g_ui.hot_id == ID_VALUE ? IDC_IBEAM : IDC_HAND));
            return true;
        }
        break;
    case WM_LBUTTONDOWN:
        {
            // While a key is being captured, this click is the answer.
            if (g_ui.capturing != -1) {
                finish_capture(VK_LBUTTON);
                return 0;
            }

            finish_edit(true);
            SetFocus(hwnd);

            POINT point = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            auto hit = hit_test(point);
            set_hot(hit);

            // A click hides the focus ring but moves focus, so Tab carries on from here.
            g_ui.keyboard = false;

            // Clicking means the user knows what they're doing: no tip until the pointer moves on.
            g_ui.tip_rest = -1e9;
            g_ui.tip_anim = 0.0;
            if (hit != nullptr && focusable(hit->id)) {
                set_focus(hit->id, hit->index);
            }
            if (hit != nullptr) {
                g_ui.down_id = hit->id;
                g_ui.down_index = hit->index;
                SetCapture(hwnd);
                if (hit->id == ID_SLIDER) {
                    drag_slider(hit->index, point.x);
                }
            }
        }
        return 0;
    case WM_LBUTTONUP:
        {
            auto id = std::exchange(g_ui.down_id, ID_NONE);
            auto index = g_ui.down_index;
            ReleaseCapture();

            POINT point = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            auto hit = hit_test(point);
            set_hot(hit);
            if (id != ID_NONE && id != ID_SLIDER && hit != nullptr && hit->id == id && hit->index == index) {
                click(id, index);
            }
        }
        return 0;
    case WM_CAPTURECHANGED:
        g_ui.down_id = ID_NONE;
        return 0;
    case WM_MOUSEWHEEL:
        {
            POINT point = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd, &point);
            auto hit = hit_test(point);
            if (g_ui.editing != -1 || hit == nullptr || (hit->id != ID_SLIDER && hit->id != ID_VALUE)) {
                g_ui.wheel = 0;
                return 0;
            }

            // Touchpads send many small deltas, wheels send whole notches.
            g_ui.wheel += GET_WHEEL_DELTA_WPARAM(wParam);
            auto steps = g_ui.wheel / WHEEL_DELTA;
            g_ui.wheel -= steps * WHEEL_DELTA;
            if (steps != 0) {
                nudge(hit->index, steps);
            }
        }
        return 0;
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN:
        if (g_ui.capturing != -1) {
            finish_capture(uMsg == WM_RBUTTONDOWN ? VK_RBUTTON : uMsg == WM_MBUTTONDOWN ? VK_MBUTTON : GET_XBUTTON_WPARAM(wParam) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2);
            return (uMsg == WM_XBUTTONDOWN);
        }
        break;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (g_ui.capturing != -1) {
            if (wParam != VK_RETURN) {
                finish_capture(sided_vk(wParam, lParam));
            }
            return 0;
        }
        if (uMsg == WM_SYSKEYDOWN) {
            break;
        }
        if (focus_key(wParam, (lParam & (1 << 30)) != 0)) {
            InvalidateRect(hwnd, nullptr, false);
            return 0;
        }
        if (g_ui.overlay == Overlay::NONE) {
            if (wParam == VK_ESCAPE && g_ui.settings_open) {
                click(ID_SETTINGS, 0);
            }
            return 0;
        }
        // Until the panel has mostly faded in, nobody can have read it, so
        // Enter mustn't accept the warning sight unseen.
        if (intro_running() || g_ui.overlay_anim < 0.5) {
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            click(ID_OVERLAY, 0);
        } else if (wParam == VK_RETURN && g_ui.overlay == Overlay::WARNING) {
            click(ID_OVERLAY_CLOSE, 0);
        }
        return 0;
    case WM_APP_FRAME:
        {
            g_frame_pending = false;
            auto time = win32::performance_counter();
            auto dt = std::min(0.25, static_cast<double>(time - g_ui.tick_time) / win32::performance_counter_frequency());
            g_ui.tick_time = time;

            // Also poll, for buttons pressed while the cursor is outside the window.
            if (g_ui.capturing != -1) {
                auto captured = g_ui.bind_capturer.run();
                if (captured) {
                    finish_capture(*captured);
                }
            }

            // Housekeeping runs on the clock, not per frame: the frame rate
            // follows the display, which may be anything from 60 to 240 Hz.
            auto every = [dt](double &timer, double interval) {
                timer += dt;
                if (timer < interval) {
                    return false;
                }
                timer = std::fmod(timer, interval);
                return true;
            };
            static double cursor_timer, detect_timer, save_timer, idle_timer;
            if (every(cursor_timer, 0.25)) {
                win32::CursorVisibilityObserver::refresh();
            }
            if (every(detect_timer, 3.0)) {
                g_state.detect();
            }
            if (every(save_timer, 1.0) && g_ui.dirty) {
                save();
            }

            // Things can move under a resting cursor, so hover is not left to mouse messages alone.
            if (g_ui.tracking && g_ui.down_id == ID_NONE) {
                POINT point;
                GetCursorPos(&point);
                ScreenToClient(hwnd, &point);
                set_hot(hit_test(point));
            }
            animate(dt);

            // Full frame rate only while someone can be looking at it; a
            // background window just keeps its status current.
            auto idle_redraw = every(idle_timer, 0.125);
            if (!IsIconic(hwnd) && (GetForegroundWindow() == hwnd || animating() || idle_redraw || g_ui.stats)) {
                InvalidateRect(hwnd, nullptr, false);
            }
        }
        return 0;
    case WM_DPICHANGED:
        {
            auto suggested = reinterpret_cast<const RECT *>(lParam);
            POINT position = {suggested->left, suggested->top};
            finish_edit(false);
            fit_window(hwnd, HIWORD(wParam), &position);
        }
        return 0;
    case WM_SETTINGCHANGE:
        read_motion_setting();
        break;
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        {
            WINDOWPLACEMENT placement = {};
            placement.length = sizeof(placement);
            if (GetWindowPlacement(hwnd, &placement)) {
                g_state.placement = placement;
            }
            PostQuitMessage(0);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE, LPSTR, int)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // Two copies would both move the mouse. Bring the first one forward instead.
#ifdef NDEBUG
    CreateMutexW(nullptr, true, L"turnbinds_instance");
#else
    // A debug build can run next to the real one while working on the window.
    CreateMutexW(nullptr, true, L"turnbinds_instance_debug");
#endif
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        auto existing = FindWindowW(WINDOW_CLASS, nullptr);
        if (existing != nullptr) {
            if (IsIconic(existing)) {
                ShowWindow(existing, SW_RESTORE);
            }
            SetForegroundWindow(existing);
        }
        return 0;
    }

    static wchar_t image_path[PATHCCH_MAX_CCH];
    GetModuleFileNameW(nullptr, image_path, std::size(image_path));

    VersionInfo version_info(image_path);

    static wchar_t ini_path[PATHCCH_MAX_CCH];
    std::wcscpy(ini_path, image_path);
    PathCchRenameExtension(ini_path, std::size(ini_path), L"ini");

    ULONG_PTR gdiplus;
    Gdiplus::GdiplusStartupInput gdiplus_input;
    Gdiplus::GdiplusStartup(&gdiplus, &gdiplus_input, nullptr);

    g_ui.version_info = &version_info;
    g_ui.ini_path = ini_path;
    g_ui.title = version_info.title;
    CharUpperBuffW(g_ui.title.data(), g_ui.title.size());
    g_ui.instance = instance;

    Config config(ini_path, version_info.name);
    g_config = &config;
    g_state.on_config_loaded(config);
    g_state.detect();

    WNDCLASSEXW cls = {};
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = window_proc;
    cls.hInstance = instance;
    cls.hIcon = load_icon_resource(instance);
    cls.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    cls.hCursor = LoadCursor(nullptr, IDC_ARROW);
    cls.lpszClassName = WINDOW_CLASS;
    RegisterClassExW(&cls);

    // Reopen where the window was left, as long as that spot still exists.
    std::optional<POINT> position;
    if (g_state.placement) {
        POINT point = {g_state.placement->rcNormalPosition.left, g_state.placement->rcNormalPosition.top};
        if (MonitorFromPoint(point, MONITOR_DEFAULTTONULL) != nullptr) {
            position = point;
        }
    }

    auto hwnd = CreateWindowExW(0, WINDOW_CLASS, version_info.title, WINDOW_STYLE, position ? position->x : CW_USEDEFAULT, position ? position->y : CW_USEDEFAULT, 0, 0, nullptr, nullptr, instance, nullptr);

    BOOL dark = true;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    COLORREF caption = ui::BG_TOP;
    DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));

    if (!g_state.warning_seen) {
        g_ui.overlay = Overlay::WARNING;
        g_ui.overlay_drawn = Overlay::WARNING;
    }
    fit_window(hwnd, GetDpiForWindow(hwnd), position ? &(*position) : nullptr);

    win32::disable_power_throttling();
    win32::CursorVisibilityObserver cursor_visibility_observer;
    g_engine.start();

    read_motion_setting();
    g_ui.stats = (std::wcsstr(GetCommandLineW(), L"--stats") != nullptr);
    g_ui.reveal_pending = g_ui.motion;
    g_ui.intro = g_ui.motion;
    g_ui.enable_anim = g_state.enabled;
    g_ui.auto_sync_anim = g_state.auto_sync;
    g_ui.game_only_anim = g_state.game_only;
    g_ui.tick_time = win32::performance_counter();
    start_frame_clock(hwnd);
    ShowWindow(hwnd, SW_SHOWNORMAL);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    stop_frame_clock();
    g_engine.stop();
    save();

    Gdiplus::GdiplusShutdown(gdiplus);
    return 0;
}
