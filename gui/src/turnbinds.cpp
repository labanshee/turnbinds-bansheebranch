#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cwchar>
#include <optional>
#include <string>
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
    L"Slow-down key (hold)",
    L"Switch speed"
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
constexpr auto HEIGHT = 596;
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
    HFONT font_big;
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
    double speed_anim[MAX_SPEEDS];
    double enable_anim;
    double auto_sync_anim;
    double game_only_anim;
    double overlay_anim;
    double pulse;
    double time;
    double dial_angle;
    double shown_speed;

    Overlay overlay;
    Overlay overlay_drawn;
    std::vector<game::OpenWindow> open_windows;

    int editing = -1;
    int capturing = -1;
    BindCapturer bind_capturer;

    bool dirty;
    int tick;
    long long tick_time;
} g_ui;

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
    create(g_ui.font_big, 28, FW_SEMIBOLD);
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
}

static void text(HDC dc, const RECT &r, const wchar_t *s, COLORREF color, HFONT font, UINT flags = DT_LEFT, int spacing = 0)
{
    auto rect = r;
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    SetTextCharacterExtra(dc, spacing);
    auto prev = SelectObject(dc, font);
    DrawTextW(dc, s, -1, &rect, flags | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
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

static void section(Gdiplus::Graphics &g, HDC dc, int x, int y, const wchar_t *title)
{
    ui::fill(g, rc(x, y + 3, 3, 13), ui::AMBER);
    text(dc, rc(x + 12, y, COLUMN - 12, 18), title, ui::DIM, g_ui.font_caps, DT_LEFT, S(1));
    ui::fill(g, rc(x, y + 21, COLUMN, 1), ui::BORDER, 0.55);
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

    ui::chamfer(g, r, S(4), ui::FIELD, editing ? ui::AMBER : ui::mix(ui::BORDER, ui::AMBER, hot), enabled ? 1.0 : 0.6);
    if (!editing) {
        text(dc, r, g_state.text(slot).c_str(), enabled ? ui::AMBER : ui::FAINT, g_ui.font_value, DT_CENTER);
    }

    g_ui.value_rect[slot] = r;
    if (enabled) {
        hit(ID_VALUE, slot, r);
    }
}

static void toggle(Gdiplus::Graphics &g, int id, const RECT &r, double on)
{
    ui::pill(g, r, ui::mix(ui::mix(ui::TRACK, ui::BORDER, hover(id)), ui::AMBER, on));

    auto radius = ui::height(r) / 2 - S(3);
    int x = r.left + ui::height(r) / 2 + std::lround((ui::width(r) - ui::height(r)) * on);
    ui::disc(g, x, (r.top + r.bottom) / 2, radius, ui::mix(ui::DIM, ui::WHITE, on));
}

static void button(Gdiplus::Graphics &g, HDC dc, int id, int index, const RECT &r, const wchar_t *label, bool enabled = true)
{
    auto hot = enabled ? hover(id, index) : 0.0;
    auto down = enabled ? press(id, index) : 0.0;

    ui::chamfer(g, r, S(5), ui::mix(ui::PANEL, ui::PANEL_HOT, std::max(hot, down)), ui::mix(ui::BORDER, ui::AMBER, hot * 0.8), enabled ? 1.0 : 0.5);
    text(dc, r, label, enabled ? ui::mix(ui::DIM, ui::TEXT, hot) : ui::FAINT, g_ui.font_caps, DT_CENTER, S(1));

    if (enabled) {
        hit(id, index, r);
    }
}

static const wchar_t *status_label(COLORREF &color)
{
    if (!g_state.enabled) {
        color = ui::FAINT;
        return L"OFF";
    }
    if (!g_state.warning_seen) {
        color = ui::AMBER;
        return L"READ THE WARNING";
    }
    if (g_state.old_instance) {
        color = ui::RED;
        return L"OLD VERSION OPEN";
    }
    if (g_ui.capturing != -1) {
        color = ui::BLUE;
        return L"WAITING FOR A KEY";
    }

    switch (g_engine.status()) {
    case EngineStatus::WAITING_FOR_GAME:
        color = ui::BLUE;
        return L"WAITING FOR GAME";
    case EngineStatus::ACTIVE:
        color = ui::AMBER;
        return L"ACTIVE";
    default:
        color = ui::BLUE;
        return L"READY";
    }
}

static void paint_header(Gdiplus::Graphics &g, HDC dc)
{
    DrawIconEx(dc, S(MARGIN), S(18), g_ui.icon, S(32), S(32), 0, nullptr, DI_NORMAL);
    text(dc, rc(MARGIN + 44, 10, 320, 36), g_ui.title.c_str(), ui::AMBER, g_ui.font_logo, DT_LEFT, S(2));
    text(dc, rc(MARGIN + 45, 44, 420, 14), L"EXTERNAL TURN BINDS FOR SOURCE GAMES", ui::FAINT, g_ui.font_caps, DT_LEFT, S(2));

    COLORREF color;
    auto label = status_label(color);
    auto chip = rc(548, 18, 192, 32);
    ui::chamfer(g, chip, S(6), ui::PANEL, ui::BORDER);
    ui::disc(g, chip.left + S(16), (chip.top + chip.bottom) / 2, S(4), color, 0.55 + 0.45 * g_ui.pulse);
    text(dc, {chip.left + S(30), chip.top, chip.right - S(8), chip.bottom}, label, color, g_ui.font_caps, DT_LEFT, S(1));

    // Pulses until the warning has been read once.
    auto warning = rc(752, 18, 208, 32);
    auto hot = hover(ID_WARNING);
    auto unread = g_state.warning_seen ? 0.0 : g_ui.pulse;
    ui::chamfer(g, warning, S(6), ui::mix(ui::mix(ui::PANEL, ui::RED, 0.16 + 0.24 * unread), ui::PANEL_HOT, hot * 0.5), ui::mix(ui::RED, ui::AMBER, hot));
    ui::warning_sign(g, warning.left + S(12), warning.top + S(8), S(16), ui::AMBER, ui::BG);
    text(dc, {warning.left + S(36), warning.top, warning.right - S(8), warning.bottom}, L"ANTI-CHEAT WARNING", ui::AMBER, g_ui.font_caps, DT_LEFT, S(1));
    hit(ID_WARNING, 0, warning);
}

// Spins at the turn speed that is currently selected.
static void dial(Gdiplus::Graphics &g, HDC dc, int x, int y, int radius, double speed, bool live)
{
    ui::ring(g, x, y, radius, S(2), ui::BORDER);

    for (int i = 0; i < 24; ++i) {
        auto angle = i * 15.0 * 3.14159265358979 / 180.0;
        auto major = (i % 6 == 0);
        auto from = radius - S(9);
        auto to = radius - S(4);
        ui::line(g, x + std::cos(angle) * from, y + std::sin(angle) * from, x + std::cos(angle) * to, y + std::sin(angle) * to, major ? S(2) : S(1), major ? ui::DIM : ui::FAINT, major ? 0.9 : 0.5);
    }

    auto color = live ? ui::AMBER : ui::BLUE;
    ui::arc(g, x, y, radius - S(6), S(4), g_ui.dial_angle - 50.0, 50.0, color, 0.25);
    ui::arc(g, x, y, radius - S(6), S(4), g_ui.dial_angle, 55.0, color, live ? 1.0 : 0.6);

    ui::disc(g, x, y, radius - S(14), ui::BG_TOP);
    text(dc, {x - radius, y - S(23), x + radius, y + S(9)}, number(g_ui.shown_speed, std::abs(g_ui.shown_speed - speed) < 0.05 ? 1 : 0).c_str(), live ? ui::AMBER : ui::TEXT, g_ui.font_big, DT_CENTER);
    text(dc, {x - radius, y + S(9), x + radius, y + S(23)}, L"DEG / SEC", ui::FAINT, g_ui.font_caps, DT_CENTER, S(1));
}

static void paint_live(Gdiplus::Graphics &g, HDC dc)
{
    ui::chamfer(g, rc(MARGIN, 80, COLUMN, 124), S(10), ui::PANEL, ui::BORDER);

    int count = g_state.yawspeeds.size();
    auto current = std::clamp(g_engine.current(), 0, count - 1);
    auto speed = g_state.yawspeeds[current];

    dial(g, dc, S(MARGIN + 66), S(142), S(48), speed, g_engine.status() == EngineStatus::ACTIVE);

    auto x = MARGIN + 134;
    auto w = COLUMN - 144;
    text(dc, rc(x, 90, w, 14), L"CURRENT TURN SPEED", ui::FAINT, g_ui.font_caps, DT_LEFT, S(1));
    text(dc, rc(x, 106, w, 22), format(L"SPEED %d OF %d", current + 1, count).c_str(), ui::AMBER, g_ui.font_button, DT_LEFT, S(1));
    text(dc, rc(x, 129, w, 18), format(L"%.2f seconds for a full 360°", 360.0 / speed).c_str(), ui::TEXT, g_ui.font_body);
    text(dc, rc(x, 147, w, 16), format(L"about the same as a %.0f cm/s mouse swipe", speed / g_state.degrees_per_cm()).c_str(), ui::FAINT, g_ui.font_small);

    // One chip per speed, click to select.
    auto gap = 4;
    auto chip = std::min(76, (w - gap * (count - 1)) / count);
    for (int i = 0; i < count; ++i) {
        auto r = rc(x + i * (chip + gap), 172, chip, 24);
        auto selected = g_ui.speed_anim[i];
        auto hot = hover(ID_SPEED_CHIP, i);
        ui::chamfer(g, r, S(5), ui::mix(ui::mix(ui::PANEL_HOT, ui::BORDER, hot * 0.6), ui::AMBER_DARK, selected), ui::mix(ui::BORDER, ui::AMBER, std::max(selected, hot)));
        text(dc, r, number(g_state.yawspeeds[i], 2).c_str(), ui::mix(ui::DIM, ui::BG, selected), g_ui.font_value, DT_CENTER);
        hit(ID_SPEED_CHIP, i, r);
    }
}

static void step_button(Gdiplus::Graphics &g, int id, const RECT &r, bool plus, bool enabled)
{
    auto hot = enabled ? hover(id) : 0.0;
    ui::chamfer(g, r, S(4), ui::mix(ui::PANEL, ui::PANEL_HOT, hot), ui::mix(ui::BORDER, ui::AMBER, hot * 0.8), enabled ? 1.0 : 0.5);

    auto x = (r.left + r.right) / 2.0;
    auto y = (r.top + r.bottom) / 2.0;
    auto d = S(4);
    auto color = enabled ? ui::mix(ui::DIM, ui::TEXT, hot) : ui::FAINT;
    ui::line(g, x - d, y, x + d, y, S(2), color, enabled ? 1.0 : 0.5);
    if (plus) {
        ui::line(g, x, y - d, x, y + d, S(2), color, enabled ? 1.0 : 0.5);
    }

    if (enabled) {
        hit(id, 0, r);
    }
}

static void paint_speeds(Gdiplus::Graphics &g, HDC dc)
{
    int count = g_state.yawspeeds.size();
    auto current = std::clamp(g_engine.current(), 0, count - 1);

    section(g, dc, MARGIN, 216, L"TURN SPEEDS");
    text(dc, rc(MARGIN + 150, 216, COLUMN - 150 - 62, 18), L"ADD OR REMOVE A SPEED", ui::FAINT, g_ui.font_caps, DT_RIGHT, S(1));
    step_button(g, ID_SPEED_REMOVE, rc(MARGIN + COLUMN - 54, 213, 24, 22), false, count > 1);
    step_button(g, ID_SPEED_ADD, rc(MARGIN + COLUMN - 24, 213, 24, 22), true, count < MAX_SPEEDS);
    text(dc, rc(MARGIN, 242, COLUMN, 16), L"How fast you spin while a turn key is held. Switch between them in game.", ui::FAINT, g_ui.font_small);

    for (int i = 0; i < count; ++i) {
        auto y = 264 + i * 36;
        auto selected = (i == current);
        text(dc, rc(MARGIN, y, 64, 28), format(L"SPEED %d", i + 1).c_str(), selected ? ui::AMBER : ui::DIM, g_ui.font_caps, DT_LEFT, S(1));
        slider(g, i, rc(MARGIN + 70, y + 5, 196, 18));
        value_box(g, dc, i, rc(MARGIN + 278, y + 2, 64, 24));
        text(dc, rc(MARGIN + 347, y, 24, 28), L"°/s", ui::FAINT, g_ui.font_small);
        text(dc, rc(MARGIN + 366, y, COLUMN - 366, 28), format(L"%.2f s / 360°", 360.0 / g_state.yawspeeds[i]).c_str(), selected ? ui::TEXT : ui::FAINT, g_ui.font_small, DT_RIGHT);
    }

    text(dc, rc(MARGIN, 268 + count * 36, COLUMN, 16), L"For an exact value, click a number and type it, or scroll over a slider.", ui::FAINT, g_ui.font_small);
}

static void paint_controls(Gdiplus::Graphics &g, HDC dc)
{
    section(g, dc, RIGHT, 80, L"CONTROLS");
    text(dc, rc(RIGHT + 96, 80, COLUMN - 96, 18), L"Click a button, then press a key or mouse button", ui::FAINT, g_ui.font_small, DT_RIGHT);

    for (int i = 0; i < std::to_underlying(Bind::COUNT); ++i) {
        auto x = RIGHT + (i % 2) * 237;
        auto y = 106 + (i / 2) * 52;
        text(dc, rc(x, y, 221, 14), BIND_NAMES[i], ui::DIM, g_ui.font_small);

        auto r = rc(x, y + 16, 221, 30);
        auto capturing = (g_ui.capturing == i);
        auto hot = hover(ID_BIND, i);
        ui::chamfer(g, r, S(6), capturing ? ui::FIELD : ui::mix(ui::PANEL, ui::PANEL_HOT, hot), capturing ? ui::AMBER : ui::mix(ui::BORDER, ui::AMBER, hot * 0.8));

        if (capturing) {
            text(dc, ui::inset(r, S(12), 0), L"press a key…", ui::AMBER, g_ui.font_body);
            text(dc, ui::inset(r, S(12), 0), L"Esc cancels", ui::FAINT, g_ui.font_small, DT_RIGHT);
        } else {
            wchar_t name[64];
            if (!win32::get_vk_string(g_state.binds[i], name, std::size(name))) {
                std::swprintf(name, std::size(name), L"not set");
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
    text(dc, rc(RIGHT + 54, 242, 252, 24), L"Match my CS2 settings automatically", ui::TEXT, g_ui.font_body);
    hit(ID_AUTO_SYNC, 0, rc(RIGHT, 242, 306, 24));
    if (g_state.detected.sensitivity) {
        text(dc, rc(RIGHT + 310, 242, COLUMN - 310, 24), format(L"CS2 sensitivity: %ls", number(*g_state.detected.sensitivity, 4).c_str()).c_str(), ui::GREEN, g_ui.font_small, DT_RIGHT);
    } else {
        text(dc, rc(RIGHT + 310, 242, COLUMN - 310, 24), L"CS2 settings not found", ui::FAINT, g_ui.font_small, DT_RIGHT);
    }

    struct
    {
        int slot;
        const wchar_t *label;
    } rows[] = {
        {SLOT_SENSITIVITY, L"In-game sensitivity"},
        {SLOT_DPI, L"Mouse DPI"},
        {SLOT_ANGLESPEEDKEY, L"Slow-down key speed"}
    };
    for (int i = 0; i < std::size(rows); ++i) {
        auto y = 272 + i * 32;
        text(dc, rc(RIGHT, y, 140, 28), rows[i].label, g_state.editable(rows[i].slot) ? ui::DIM : ui::FAINT, g_ui.font_small);
        slider(g, rows[i].slot, rc(RIGHT + 146, y + 5, 226, 18));
        value_box(g, dc, rows[i].slot, rc(RIGHT + 384, y + 2, 74, 24));
    }

    text(dc, rc(RIGHT, 368, 236, 20), format(L"%.0f cm of mouse for a full 360°", 360.0 / g_state.degrees_per_cm()).c_str(), ui::TEXT, g_ui.font_small);
    text(dc, rc(RIGHT + 240, 368, 136, 20), L"m_yaw (advanced)", ui::FAINT, g_ui.font_small, DT_RIGHT);
    value_box(g, dc, SLOT_YAW, rc(RIGHT + 384, 366, 74, 24));
}

static void paint_games(Gdiplus::Graphics &g, HDC dc)
{
    section(g, dc, RIGHT, 402, L"GAMES");

    toggle(g, ID_GAME_ONLY, rc(RIGHT, 429, 42, 22), g_ui.game_only_anim);
    text(dc, rc(RIGHT + 54, 428, COLUMN - 54, 24), L"Only turn while one of these games is in front", ui::TEXT, g_ui.font_body);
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
        auto r = place(text_width(dc, name, g_ui.font_small) + S(40));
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
        auto label = L"+  ADD A GAME";
        int w = text_width(dc, label, g_ui.font_caps) + S(1) * std::wcslen(label) + S(24);
        button(g, dc, ID_GAME_ADD, 0, place(w), label);
    }
}

static void paint_enable(Gdiplus::Graphics &g, HDC dc)
{
    auto r = rc(MARGIN, 526, WIDTH - 2 * MARGIN, 42);
    auto on = g_ui.enable_anim;
    auto hot = hover(ID_ENABLE);

    ui::chamfer(g, r, S(8), ui::mix(ui::mix(ui::PANEL, ui::PANEL_HOT, hot), ui::AMBER, on * (0.92 - 0.1 * press(ID_ENABLE))), ui::mix(ui::BORDER, ui::AMBER, std::max(on, hot)));
    text(dc, r, g_state.enabled ? L"TURN BINDS ARE ON  —  CLICK TO SWITCH OFF" : L"TURN BINDS ARE OFF  —  CLICK TO SWITCH ON", ui::mix(ui::DIM, ui::BG, on), g_ui.font_button, DT_CENTER, S(2));
    hit(ID_ENABLE, 0, r);

    auto footer = rc(MARGIN, 574, WIDTH - 2 * MARGIN, 16);
    if (g_state.old_instance) {
        text(dc, footer, L"Close the old turnbinds window first. Two copies running at once would double your turn speed.", ui::RED, g_ui.font_small, DT_CENTER);
    } else {
        text(dc, footer, format(L"Settings save by themselves  ·  %ls %ls  ·  %ls", g_ui.version_info->title, g_ui.version_info->version, g_ui.version_info->copyright).c_str(), ui::FAINT, g_ui.font_small, DT_CENTER);
    }
}

struct WarningBlock
{
    const wchar_t *heading;
    const wchar_t *body;
};

static constexpr WarningBlock WARNING_BLOCKS[] = {
    {
        L"WHAT THIS PROGRAM DOES",
        L"It moves your mouse for you while you hold a turn key. It never reads or changes the game itself, but anti-cheat software can still tell that the movement is not coming from your hand."
    },
    {
        L"FACEIT AND OTHER THIRD-PARTY ANTI-CHEATS",
        L"Close this program before you play there. These platforms ban outside scripts and macros that give an advantage, can detect simulated mouse movement, and can ban your account for it."
    },
    {
        L"VALVE'S OWN SERVERS",
        L"Valve does not say what VAC looks for, and it can kick players from official matches for automated input. Nobody can promise this is safe in matchmaking."
    },
    {
        L"WHERE IT BELONGS",
        L"Offline practice, and community surf, bhop and movement servers that allow turn binds. Check the rules of the server you join. You use this program at your own risk."
    }
};

static void primary_button(Gdiplus::Graphics &g, HDC dc, int id, const RECT &r, const wchar_t *label)
{
    ui::chamfer(g, r, S(6), ui::mix(ui::mix(ui::AMBER, ui::WHITE, hover(id) * 0.25), ui::AMBER_DARK, press(id) * 0.6), ui::AMBER);
    text(dc, r, label, ui::BG, g_ui.font_button, DT_CENTER, S(2));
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
    return panel;
}

static void paint_warning(Gdiplus::Graphics &g, HDC dc, double shown)
{
    auto width = S(640);
    auto pad = S(28);
    auto inner = width - 2 * pad;

    auto height = pad + S(30) + S(10) + S(20) + S(16);
    for (auto &block : WARNING_BLOCKS) {
        height += S(14) + S(4) + paragraph(dc, {0, 0, inner, 0}, block.body, 0, g_ui.font_body, false) + S(14);
    }
    height += S(4) + S(38) + pad;

    auto panel = overlay_panel(g, width, height, shown);
    auto left = panel.left + pad;
    auto right = left + inner;
    auto y = panel.top + pad;

    ui::warning_sign(g, left, y + S(2), S(26), ui::AMBER, ui::BG_TOP);
    text(dc, {left + S(38), y, right, y + S(30)}, L"ANTI-CHEAT WARNING", ui::AMBER, g_ui.font_heading, DT_LEFT, S(2));
    y += S(30) + S(10);
    text(dc, {left, y, right, y + S(20)}, L"Read this before you play. It takes half a minute.", ui::TEXT, g_ui.font_body);
    y += S(20) + S(16);

    for (auto &block : WARNING_BLOCKS) {
        text(dc, {left, y, right, y + S(14)}, block.heading, ui::DIM, g_ui.font_caps, DT_LEFT, S(1));
        y += S(14) + S(4);
        y += paragraph(dc, {left, y, right, y}, block.body, ui::TEXT, g_ui.font_body, true) + S(14);
    }

    y += S(4);
    auto center = (panel.left + panel.right) / 2;
    primary_button(g, dc, ID_OVERLAY_CLOSE, {center - S(120), y, center + S(120), y + S(38)}, g_state.warning_seen ? L"CLOSE" : L"I UNDERSTAND");
}

static void paint_game_picker(Gdiplus::Graphics &g, HDC dc, double shown)
{
    static constexpr auto EMPTY = L"No other programs are open right now. Start your game, come back to this window and press Refresh.";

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
    text(dc, {left, y, right, y + S(20)}, L"Pick your game from the programs that are open right now.", ui::TEXT, g_ui.font_body);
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

static void paint(HDC dc, const RECT &client)
{
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);

    g_ui.hits.clear();
    g_ui.interactive = (g_ui.overlay == Overlay::NONE);

    // The brush is a little taller than the window: GDI+ gradients wrap
    // around at their edges and would leave a stray line otherwise.
    Gdiplus::LinearGradientBrush background(Gdiplus::Rect(0, -1, client.right, client.bottom + 2), ui::color(ui::BG_TOP), ui::color(ui::BG), Gdiplus::LinearGradientModeVertical);
    g.FillRectangle(&background, 0, 0, static_cast<INT>(client.right), static_cast<INT>(client.bottom));

    paint_header(g, dc);
    paint_live(g, dc);
    paint_speeds(g, dc);
    paint_controls(g, dc);
    paint_mouse(g, dc);
    paint_games(g, dc);
    paint_enable(g, dc);

    if (g_ui.overlay_anim > 0.0) {
        g_ui.interactive = (g_ui.overlay != Overlay::NONE);
        ui::fill(g, client, RGB(3, 6, 11), 0.74 * g_ui.overlay_anim);
        hit(ID_OVERLAY, 0, client);

        if (g_ui.overlay_drawn == Overlay::WARNING) {
            paint_warning(g, dc, g_ui.overlay_anim);
        } else {
            paint_game_picker(g, dc, g_ui.overlay_anim);
        }
    }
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
    SendMessageW(g_ui.edit, EM_SETSEL, 0, -1);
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
        break;
    case WM_CHAR:
        // The edit control would beep on these.
        if (wParam == VK_RETURN || wParam == VK_ESCAPE) {
            return 0;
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
    g_state.on_changed();
}

static void open_overlay(Overlay overlay)
{
    g_ui.overlay = overlay;
    g_ui.overlay_drawn = overlay;
}

static void close_overlay()
{
    g_ui.overlay = Overlay::NONE;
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
    case ID_SPEED_CHIP:
        g_engine.set_current(index);
        g_ui.dirty = true;
        break;
    case ID_SPEED_ADD:
        g_state.yawspeeds.push_back(std::min(g_state.yawspeeds.back() + 45.0, slot_range(0).slider_max));
        g_state.on_changed();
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

    int count = g_state.yawspeeds.size();
    auto current = std::clamp(g_engine.current(), 0, count - 1);
    for (int i = 0; i < MAX_SPEEDS; ++i) {
        ui::ease(g_ui.speed_anim[i], (i == current) ? 1.0 : 0.0, dt, 12.0);
    }
    ui::ease(g_ui.enable_anim, g_state.enabled ? 1.0 : 0.0, dt, 12.0);
    ui::ease(g_ui.auto_sync_anim, g_state.auto_sync ? 1.0 : 0.0, dt, 16.0);
    ui::ease(g_ui.game_only_anim, g_state.game_only ? 1.0 : 0.0, dt, 16.0);
    ui::ease(g_ui.overlay_anim, g_ui.overlay != Overlay::NONE ? 1.0 : 0.0, dt, 14.0);
    ui::ease(g_ui.shown_speed, g_state.yawspeeds[current], dt, 10.0);

    auto live = (g_engine.status() == EngineStatus::ACTIVE);
    g_ui.dial_angle = std::fmod(g_ui.dial_angle + (live ? g_ui.shown_speed : 30.0) * dt, 360.0);
    g_ui.time += dt;
    g_ui.pulse = (live || !g_state.warning_seen) ? 0.5 + 0.5 * std::sin(g_ui.time * 3.2) : 0.4;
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

    auto scale = dpi / 96.0;
    auto fit = std::min({
        1.0,
        (ui::width(work) - ui::width(frame)) / (WIDTH * scale),
        (ui::height(work) - ui::height(frame)) / (HEIGHT * scale)
    });
    g_ui.scale = scale * std::max(fit, 0.5);
    create_scaled_resources();

    RECT window = {0, 0, S(WIDTH), S(HEIGHT)};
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

                auto memory = CreateCompatibleDC(dc);
                auto prev = SelectObject(memory, g_ui.buffer);
                paint(memory, client);
                BitBlt(dc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
                SelectObject(memory, prev);
                DeleteDC(memory);
            }

            EndPaint(hwnd, &ps);
        }
        return 0;
    case WM_CTLCOLOREDIT:
        SetTextColor(reinterpret_cast<HDC>(wParam), ui::TEXT);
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
            SetCursor(LoadCursor(nullptr, IDC_HAND));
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
        if (g_ui.overlay == Overlay::NONE) {
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            click(ID_OVERLAY, 0);
        } else if (wParam == VK_RETURN && g_ui.overlay == Overlay::WARNING) {
            click(ID_OVERLAY_CLOSE, 0);
        }
        return 0;
    case WM_TIMER:
        {
            auto time = win32::performance_counter();
            auto dt = std::min(0.25, static_cast<double>(time - g_ui.tick_time) / win32::performance_counter_frequency());
            g_ui.tick_time = time;
            ++g_ui.tick;

            // Also poll, for buttons pressed while the cursor is outside the window.
            if (g_ui.capturing != -1) {
                auto captured = g_ui.bind_capturer.run();
                if (captured) {
                    finish_capture(*captured);
                }
            }

            if (g_ui.tick % 15 == 0) {
                win32::CursorVisibilityObserver::refresh();
            }
            if (g_ui.tick % 180 == 0) {
                g_state.detect();
            }
            if (g_ui.dirty && g_ui.tick % 60 == 0) {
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

            // Full frame rate only while someone can be looking at it.
            if (!IsIconic(hwnd) && (GetForegroundWindow() == hwnd || g_ui.tick % 8 == 0)) {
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
    CreateMutexW(nullptr, true, L"turnbinds_instance");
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

    fit_window(hwnd, GetDpiForWindow(hwnd), position ? &(*position) : nullptr);

    win32::disable_power_throttling();
    win32::CursorVisibilityObserver cursor_visibility_observer;
    g_engine.start();

    g_ui.enable_anim = g_state.enabled;
    g_ui.auto_sync_anim = g_state.auto_sync;
    g_ui.game_only_anim = g_state.game_only;
    g_ui.shown_speed = g_state.yawspeeds[g_engine.current()];
    if (!g_state.warning_seen) {
        open_overlay(Overlay::WARNING);
    }

    g_ui.tick_time = win32::performance_counter();
    SetTimer(hwnd, 1, 16, nullptr);
    ShowWindow(hwnd, SW_SHOWNORMAL);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_engine.stop();
    save();

    Gdiplus::GdiplusShutdown(gdiplus);
    return 0;
}
