#pragma once

#include <cstdlib>
#include <optional>
#include <string>
#include <windows.h>

// Reads sensitivity and m_yaw from Counter-Strike 2's own settings file, so
// they never have to be copied over by hand.
namespace cs2 {

struct Settings
{
    std::optional<double> sensitivity;
    std::optional<double> m_yaw;
};

namespace {

inline std::wstring registry_string(HKEY root, const wchar_t *key, const wchar_t *name)
{
    wchar_t buffer[1024];
    DWORD size = sizeof(buffer);
    if (RegGetValueW(root, key, name, RRF_RT_REG_SZ, nullptr, buffer, &size) != ERROR_SUCCESS) {
        return {};
    }
    return buffer;
}

inline std::wstring steam_path()
{
    auto path = registry_string(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
    if (path.empty()) {
        path = registry_string(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath");
    }
    return path;
}

// With several Steam accounts on one PC, the most recently written file
// belongs to the account that played last.
inline std::wstring settings_path()
{
    auto steam = steam_path();
    if (steam.empty()) {
        return {};
    }

    std::wstring newest;
    FILETIME newest_time = {};

    WIN32_FIND_DATAW user;
    auto find = FindFirstFileW((steam + L"\\userdata\\*").c_str(), &user);
    if (find == INVALID_HANDLE_VALUE) {
        return {};
    }
    do {
        if (!(user.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || user.cFileName[0] == L'.') {
            continue;
        }

        auto path = steam + L"\\userdata\\" + user.cFileName + L"\\730\\local\\cfg\\cs2_user_convars_0_slot0.vcfg";
        WIN32_FILE_ATTRIBUTE_DATA data;
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
            continue;
        }

        if (newest.empty() || CompareFileTime(&data.ftLastWriteTime, &newest_time) > 0) {
            newest = path;
            newest_time = data.ftLastWriteTime;
        }
    } while (FindNextFileW(find, &user));
    FindClose(find);

    return newest;
}

inline std::string read_file(const std::wstring &path)
{
    auto file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return {};
    }

    std::string data;
    char buffer[8192];
    DWORD read;
    while (ReadFile(file, buffer, sizeof(buffer), &read, nullptr) && read > 0) {
        data.append(buffer, read);
    }
    CloseHandle(file);
    return data;
}

}

// The file is KeyValues text, one setting per line:  "sensitivity"  "0.65"
inline std::optional<double> find_value(const std::string &text, const char *key)
{
    auto needle = std::string("\"") + key + "\"";
    for (auto pos = text.find(needle); pos != std::string::npos; pos = text.find(needle, pos + 1)) {
        auto p = pos + needle.size();
        while (p < text.size() && (text[p] == ' ' || text[p] == '\t')) {
            ++p;
        }
        if (p >= text.size() || text[p] != '"') {
            continue;
        }

        auto end = text.find('"', p + 1);
        if (end == std::string::npos) {
            continue;
        }

        auto value = text.substr(p + 1, end - p - 1);
        char *parsed;
        auto d = std::strtod(value.c_str(), &parsed);
        if (parsed != value.c_str() && *parsed == '\0' && d > 0.0) {
            return d;
        }
    }
    return std::nullopt;
}

inline Settings detect()
{
    Settings settings;

    auto path = settings_path();
    if (path.empty()) {
        return settings;
    }

    auto text = read_file(path);
    settings.sensitivity = find_value(text, "sensitivity");
    settings.m_yaw = find_value(text, "m_yaw");
    return settings;
}

}
