#pragma once

#include <atomic>
#include <vector>
#include <windows.h>

namespace common {

inline wchar_t *wcsstrip(wchar_t *s)
{
    auto count = std::wcslen(s);
    if (count == 0) {
        return s;
    }

    auto end = s + count - 1;
    while (end >= s && std::isspace(*end)) {
        end--;
    }
    *(end + 1) = L'\0';

    while ((*s != L'\0') && std::isspace(*s)) {
        s++;
    }

    return s;
}

inline const wchar_t *parse_double(const wchar_t *s, double &value)
{
    wchar_t *end;
    value = std::wcstod(s, &end);
    if (end == s) {
        value = NAN;
    }

    while (*end != L'\0') {
        if (!std::isspace(*end)) {
            break;
        }
        ++end;
    }

    return end;
}

namespace win32 {

namespace {

using ZwSetTimerResolution_t = NTSTATUS (WINAPI *)(IN ULONG RequestedResolution, IN BOOLEAN Set, OUT PULONG ActualResolution);
auto ZwSetTimerResolution = reinterpret_cast<ZwSetTimerResolution_t>(GetProcAddress(LoadLibraryW(L"ntdll.dll"), "ZwSetTimerResolution"));

using NtDelayExecution_t = NTSTATUS (WINAPI *)(IN BOOL Alertable, IN PLARGE_INTEGER DelayInterval);
auto NtDelayExecution = reinterpret_cast<NtDelayExecution_t>(GetProcAddress(LoadLibraryW(L"ntdll.dll"), "NtDelayExecution"));

inline long long performance_counter_frequency_()
{
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return f.QuadPart;
}

}

constexpr auto VIRTUAL_KEYS = 256;

inline void WritePrivateProfileIntW(LPCWSTR lpAppName, LPCWSTR lpKeyName, int nInt, LPCWSTR lpFileName)
{
    wchar_t buffer[128];
    std::swprintf(buffer, std::size(buffer), L"%d", nInt);
    WritePrivateProfileStringW(lpAppName, lpKeyName, buffer, lpFileName);
}

inline long long performance_counter_frequency()
{
    static auto value = performance_counter_frequency_();
    return value;
}

inline long long performance_counter()
{
    LARGE_INTEGER i;
    QueryPerformanceCounter(&i);
    return i.QuadPart;
}

inline void set_timer_resolution(unsigned long hns)
{
    ULONG actual;
    ZwSetTimerResolution(hns, true, &actual);
}

// Windows 11 may ignore the timer resolution request of a process whose windows
// are all covered or minimized, which is our situation whenever the game is on
// screen. Opt out, so the loop keeps sleeping in sub-millisecond steps.
inline void disable_power_throttling()
{
    PROCESS_POWER_THROTTLING_STATE state = {};
    state.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    state.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    state.StateMask = 0;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));

    state.ControlMask = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state));
}

inline void delay_execution_by(long long hns)
{
    LARGE_INTEGER interval;
    interval.QuadPart = -1 * hns;
    NtDelayExecution(false, &interval);
}

inline void move_mouse_by(int x, int y)
{
    INPUT input;
    input.type = INPUT_MOUSE;
    input.mi.dx = x;
    input.mi.dy = y;
    input.mi.mouseData = 0;
    input.mi.dwFlags = MOUSEEVENTF_MOVE;
    input.mi.time = 0;
    input.mi.dwExtraInfo = 0;
    SendInput(1, &input, sizeof(input));
}

inline bool is_key_down(int vk)
{
    return (GetAsyncKeyState(vk) & 0x8000);
}

inline bool get_vk_string(int vk, wchar_t *result, size_t count)
{
    UINT scan_code;
    switch (vk) {
    case VK_LBUTTON:
        std::swprintf(result, count, L"Left Mouse Button");
        return true;
    case VK_RBUTTON:
        std::swprintf(result, count, L"Right Mouse Button");
        return true;
    case VK_MBUTTON:
        std::swprintf(result, count, L"Middle Mouse Button");
        return true;
    case VK_XBUTTON1:
        std::swprintf(result, count, L"Mouse 4");
        return true;
    case VK_XBUTTON2:
        std::swprintf(result, count, L"Mouse 5");
        return true;
    case VK_LEFT: case VK_UP: case VK_RIGHT: case VK_DOWN: case VK_PRIOR: case VK_NEXT: case VK_END: case VK_HOME: case VK_INSERT: case VK_DELETE: case VK_DIVIDE: case VK_NUMLOCK:
        scan_code = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC) | 0x100;
        break;
    default:
        scan_code = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
        break;
    }
    return GetKeyNameTextW(scan_code << 16, result, count);
}

struct CursorVisibilityObserver
{
    CursorVisibilityObserver()
    {
        SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_HIDE, nullptr, proc, 0, 0, WINEVENT_OUTOFCONTEXT);
        SetWinEventHook(EVENT_OBJECT_NAMECHANGE, EVENT_OBJECT_NAMECHANGE, nullptr, proc, 0, 0, WINEVENT_OUTOFCONTEXT);

        visible_ = check_visible();
    }

    static bool visible()
    {
        return visible_;
    }

    // An event can get lost while the system is busy. Checking again now and
    // then keeps the flag from getting stuck.
    static void refresh()
    {
        visible_ = check_visible();
    }

private:
    static void proc(HWINEVENTHOOK hWinEventHook, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD idEventThread, DWORD dwmsEventTime)
    {
        if (idObject != OBJID_CURSOR) {
            return;
        }
        visible_ = check_visible();
    }

    static bool check_visible()
    {
        CURSORINFO info = {};
        info.cbSize = sizeof(info);
        GetCursorInfo(&info);
        if (!(info.flags & CURSOR_SHOWING)) {
            return false;
        }

        ICONINFOEXW icon_info = {};
        icon_info.cbSize = sizeof(ICONINFOEXW);
        GetIconInfoExW(info.hCursor, &icon_info);
        auto visible = icon_info.hbmColor != nullptr || *icon_info.szModName != L'\0';
        if (icon_info.hbmColor != nullptr) {
            DeleteObject(icon_info.hbmColor);
        }
        if (icon_info.hbmMask != nullptr) {
            DeleteObject(icon_info.hbmMask);
        }
        return visible;
    }

    static inline std::atomic<bool> visible_;
};

}

}
