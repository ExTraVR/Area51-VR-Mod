#pragma once
// OpenXR add-ons (implicit API layers) that this 32-bit game cannot load.
//
// Other programs register add-ons that every OpenXR game loads. Entries under HKEY_CURRENT_USER are
// shared by 32-bit and 64-bit games, so a 64-bit-only add-on reaches this game too. The OpenXR
// loader then fails xrCreateInstance with XR_ERROR_FILE_ACCESS_ERROR (-32), and there is no VR.
// (User, Dec 25 2026: OBS Mirror, installed that morning.)
//
// Each add-on names an environment variable that switches it off. Setting it here only affects
// this game's process: the add-on stays installed and keeps working in other games.

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#pragma comment(lib, "advapi32.lib")   // the registry; tests link this file too

namespace vr::xr_layers {

// The value of "key": "text" in a manifest. Empty if there is none.
inline std::string JsonText(const std::string& json, const char* key)
{
    const std::string quoted = std::string("\"") + key + "\"";
    size_t at = json.find(quoted);
    if (at == std::string::npos)
        return {};
    at = json.find_first_not_of(" \t\r\n", at + quoted.size());
    if (at == std::string::npos || json[at] != ':')
        return {};
    at = json.find_first_not_of(" \t\r\n", at + 1);
    if (at == std::string::npos || json[at] != '"')
        return {};

    std::string text;
    for (++at; at < json.size() && json[at] != '"'; ++at)
    {
        if (json[at] == '\\' && ++at >= json.size())
            return {};
        text += json[at];   // paths and variable names only need \\, \/ and \"
    }
    return at < json.size() ? text : std::string{};
}

inline std::wstring Wide(const std::string& text)
{
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), size);
    return wide;
}

// True only for a readable DLL built for something other than 32-bit x86.
inline bool WrongKindOfDll(const std::wstring& path)
{
    std::ifstream file(path.c_str(), std::ios::binary);
    IMAGE_DOS_HEADER dos = {};
    if (!file.read(reinterpret_cast<char*>(&dos), sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE)
        return false;
    DWORD signature = 0;
    IMAGE_FILE_HEADER header = {};
    if (!file.seekg(dos.e_lfanew) || !file.read(reinterpret_cast<char*>(&signature), sizeof(signature)) ||
        !file.read(reinterpret_cast<char*>(&header), sizeof(header)) || signature != IMAGE_NT_SIGNATURE)
        return false;
    return header.Machine != IMAGE_FILE_MACHINE_I386;
}

// Switches one add-on off for this process if the game cannot load it. Returns its name, or "".
inline std::string SkipIfWrongKind(const std::wstring& manifest)
{
    std::ifstream file(manifest.c_str(), std::ios::binary);
    const std::string json((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

    const std::string variable = JsonText(json, "disable_environment");
    std::wstring      library  = Wide(JsonText(json, "library_path"));
    // A bare file name is looked up by Windows, not next to the manifest: leave it to the loader.
    if (variable.empty() || library.find_first_of(L"\\/") == std::wstring::npos)
        return {};

    const bool absolute = library.size() > 1 && (library[1] == L':' || (library[0] == L'\\' && library[1] == L'\\'));
    if (!absolute)
    {
        const size_t slash = manifest.find_last_of(L"\\/");
        if (slash == std::wstring::npos)
            return {};
        library = manifest.substr(0, slash + 1) + library;
    }

    if (!WrongKindOfDll(library) || !SetEnvironmentVariableW(Wide(variable).c_str(), L"1"))
        return {};
    const std::string name = JsonText(json, "name");
    return name.empty() ? variable : name;
}

// Checks every registered add-on. Call before the OpenXR loader is used.
inline std::vector<std::string> SkipUnusable()
{
    std::vector<std::string> skipped;
    for (HKEY root : { HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER })
    {
        HKEY key = nullptr;
        if (RegOpenKeyExW(root, L"SOFTWARE\\Khronos\\OpenXR\\1\\ApiLayers\\Implicit", 0, KEY_READ, &key) != ERROR_SUCCESS)
            continue;
        for (DWORD index = 0;; ++index)
        {
            wchar_t path[2048];
            DWORD   length = ARRAYSIZE(path), type = 0, off = 1, size = sizeof(off);
            const LSTATUS status = RegEnumValueW(key, index, path, &length, nullptr, &type,
                                                 reinterpret_cast<BYTE*>(&off), &size);
            if (status == ERROR_NO_MORE_ITEMS)
                break;
            if (status != ERROR_SUCCESS || type != REG_DWORD || off != 0)
                continue;   // not an add-on entry, or already switched off
            const std::string name = SkipIfWrongKind(path);
            if (!name.empty())
                skipped.push_back(name);
        }
        RegCloseKey(key);
    }
    return skipped;
}

} // namespace vr::xr_layers
