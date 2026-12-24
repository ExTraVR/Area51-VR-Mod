// key_bindings.hpp: a file that moves fire off the left mouse button is set aside; a harmless one stays.
#include "key_bindings.hpp"
#include <cstdio>

static int failures = 0;
static void Check(bool ok, const char* what) { if (!ok) { ++failures; std::printf("FAILED: %s\n", what); } }
static void Write(const std::wstring& path, const char* text)
{
    FILE* f = nullptr;
    _wfopen_s(&f, path.c_str(), L"wb");
    if (f) { std::fputs(text, f); std::fclose(f); }
}
static bool Exists(const std::wstring& path) { return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

int main()
{
    using namespace vr::bindings;
    const char* defaults = "Jump = \"SPACE\";\r\nPrimary = \"MOUSE_BTN_L\";\r\nFly_Mode = \"F10\";\r\n";
    const char* fresh = "Jump = \"SPACE\";\r\nPrimary = \"RETURN\";\r\n";     // as the free 2008 release installs it
    Check(Rebinds(defaults, fresh), "Primary on RETURN is a rebind");
    Check(!Rebinds(defaults, "jump=\"space\";\nPrimary = \"MOUSE_BTN_L\";"), "same keys, other spelling");
    Check(!Rebinds(defaults, "Unknown = \"Z\";\n"), "an unknown action is ignored");
    Check(!Rebinds(defaults, ""), "empty file");

    const std::wstring dir = L"build\\key_bindings_test";
    CreateDirectoryW(dir.c_str(), nullptr);
    DeleteFileW((dir + kUserFile).c_str());
    DeleteFileW((dir + kSetAside).c_str());
    Write(dir + L"\\InputConfig.ini", defaults);
    Check(!UseDefaults(dir), "no user file");
    Write(dir + kUserFile, defaults);
    Check(!UseDefaults(dir) && Exists(dir + kUserFile), "a matching file stays");
    Write(dir + kUserFile, fresh);
    Check(UseDefaults(dir) && !Exists(dir + kUserFile) && Exists(dir + kSetAside), "the fresh file is set aside");
    Write(dir + kUserFile, fresh);
    Check(UseDefaults(dir), "again, over an older copy");
    std::printf(failures ? "Key bindings: %d failed\n" : "Key bindings: OK\n", failures);
    return failures;
}
