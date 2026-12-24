#pragma once
// The mod's controllers press the game's default keys and mouse buttons (InputConfig.ini). A fresh
// install also has a UserInputConfig.ini, which wins, and it puts Primary (fire) on Enter: the
// trigger's left click then did nothing (user, Dec 23). If that file rebinds anything, it is set
// aside before the game reads it, so the defaults apply.
#include <windows.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <string>

namespace vr::bindings {

constexpr const wchar_t* kUserFile = L"\\UserInputConfig.ini";
constexpr const wchar_t* kSetAside = L"\\UserInputConfig.before_vr.ini";

inline bool ReadText(const std::wstring& path, std::string& out)
{
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return false;
    out.assign(64 * 1024, '\0');
    DWORD read = 0;
    const BOOL ok = ReadFile(file, &out[0], static_cast<DWORD>(out.size()), &read, nullptr);
    CloseHandle(file);
    out.resize(ok ? read : 0);
    return ok != FALSE;
}

// Lines look like:  Primary = "MOUSE_BTN_L";
inline std::map<std::string, std::string> Parse(const std::string& text)
{
    std::map<std::string, std::string> keys;
    for (size_t at = 0; at < text.size();)
    {
        const size_t end = (std::min)(text.find('\n', at), text.size());
        const std::string line = text.substr(at, end - at);
        at = end + 1;
        const size_t eq = line.find('=');
        const size_t open = eq == std::string::npos ? eq : line.find('"', eq);
        const size_t close = open == std::string::npos ? open : line.find('"', open + 1);
        if (close == std::string::npos)
            continue;
        std::string name;
        for (char c : line.substr(0, eq))
            if (!std::isspace(static_cast<unsigned char>(c)))
                name += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        keys[name] = line.substr(open + 1, close - open - 1);
    }
    return keys;
}

inline bool Rebinds(const std::string& defaults, const std::string& user)
{
    const auto a = Parse(defaults), b = Parse(user);
    for (const auto& [name, key] : b)
    {
        const auto found = a.find(name);
        if (found != a.end() && _stricmp(found->second.c_str(), key.c_str()) != 0)
            return true;
    }
    return false;
}

// File calls only, so it is safe from DllMain. True when the file was set aside.
inline bool UseDefaults(const std::wstring& gameDir)
{
    std::string defaults, user;
    if (!ReadText(gameDir + L"\\InputConfig.ini", defaults) || !ReadText(gameDir + kUserFile, user) || !Rebinds(defaults, user))
        return false;
    return MoveFileExW((gameDir + kUserFile).c_str(), (gameDir + kSetAside).c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE;
}

} // namespace vr::bindings
