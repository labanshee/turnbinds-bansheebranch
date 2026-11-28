#pragma once

#include <cwchar>
#include <string>
#include <vector>
#include <windows.h>
#include <dwmapi.h>

namespace game {

// Lower-case file name of the process that owns a window, e.g. "cs2.exe".
inline std::wstring window_process(HWND hwnd)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) {
        return {};
    }

    auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid);
    if (process == nullptr) {
        return {};
    }

    wchar_t path[1024];
    DWORD count = std::size(path);
    auto ok = QueryFullProcessImageNameW(process, 0, path, &count);
    CloseHandle(process);
    if (!ok) {
        return {};
    }

    std::wstring name(path, count);
    auto slash = name.find_last_of(L"\\/");
    if (slash != std::wstring::npos) {
        name.erase(0, slash + 1);
    }
    CharLowerBuffW(name.data(), name.size());
    return name;
}

inline const wchar_t *display_name(const std::wstring &process)
{
    if (process == L"cs2.exe") {
        return L"Counter-Strike 2";
    }
    if (process == L"csgo.exe") {
        return L"CS:GO";
    }
    return process.c_str();
}

// Process name of the foreground window. The lookup only runs when the
// foreground window changes, so this is cheap enough to poll.
struct ForegroundProcess
{
    const std::wstring &poll()
    {
        auto hwnd = GetForegroundWindow();
        if (hwnd != hwnd_ || name_.empty()) {
            hwnd_ = hwnd;
            name_ = (hwnd != nullptr ? window_process(hwnd) : std::wstring());
        }
        return name_;
    }

private:
    HWND hwnd_ = nullptr;
    std::wstring name_;
};

struct OpenWindow
{
    std::wstring title;
    std::wstring process;
};

// Programs with a window on screen right now, one entry per program.
inline std::vector<OpenWindow> open_windows()
{
    std::vector<OpenWindow> result;

    EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL {
        auto &result = *reinterpret_cast<std::vector<OpenWindow> *>(lParam);

        if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER) != nullptr) {
            return true;
        }
        if (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) {
            return true;
        }

        BOOL cloaked = false;
        DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
        if (cloaked) {
            return true;
        }

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == GetCurrentProcessId()) {
            return true;
        }

        // Nor any other copy of Turnbinds, GUI or console. Neither is a game.
        wchar_t cls[64];
        if (GetClassNameW(hwnd, cls, std::size(cls)) && std::wcsncmp(cls, L"turnbinds", 9) == 0) {
            return true;
        }

        wchar_t title[256];
        if (GetWindowTextW(hwnd, title, std::size(title)) == 0) {
            return true;
        }

        auto process = window_process(hwnd);
        if (process.empty() || process == L"explorer.exe") {
            return true;
        }
        for (auto &window : result) {
            if (window.process == process) {
                return true;
            }
        }

        result.push_back({title, process});
        return true;
    }, reinterpret_cast<LPARAM>(&result));

    return result;
}

}
