#include "log.hpp"
#include "version.hpp"

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <mutex>

namespace vr {
namespace {

std::mutex g_logMutex;
FILE*      g_logFile   = nullptr;
bool       g_logOpened = false;

HMODULE ThisModule()
{
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&ThisModule), &module);
    return module;
}

std::wstring ModulePath(HMODULE module)
{
    wchar_t buffer[MAX_PATH * 2] = {};
    const DWORD length = GetModuleFileNameW(module, buffer, ARRAYSIZE(buffer));
    return std::wstring(buffer, length);
}

std::wstring DirectoryOf(const std::wstring& path)
{
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring(L".") : path.substr(0, slash);
}

// Caller holds g_logMutex.
void OpenLogLocked()
{
    if (g_logOpened)
        return;
    g_logOpened = true;

    const std::wstring path = ExeDirectory() + L"\\vr_mod.log";
    // Preserve the preceding launch even if the game was restarted at the title.
    const std::wstring previous = ExeDirectory() + L"\\vr_mod.previous.log";
    const bool copied = CopyFileW(path.c_str(), previous.c_str(), FALSE) != FALSE;
    const DWORD copyError = copied ? ERROR_SUCCESS : GetLastError();
    g_logFile = _wfopen(path.c_str(), L"w");
    if (!g_logFile)
        return;

    SYSTEMTIME now;
    GetLocalTime(&now);
    std::fprintf(g_logFile,
                 "==== %s %s  |  log started %04u-%02u-%02u %02u:%02u:%02u ====\n",
                 A51VR_NAME, A51VR_VERSION,
                 now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    std::fprintf(g_logFile, "Game exe : %s\n", Narrow(ModulePath(nullptr)).c_str());
    std::fprintf(g_logFile, "Mod DLL  : %s\n", Narrow(ModulePath(ThisModule())).c_str());
    std::fprintf(g_logFile, "------------------------------------------------------------\n");
    if (!copied && copyError!=ERROR_FILE_NOT_FOUND)
        std::fprintf(g_logFile,"Previous launch log could not be preserved (Windows error %lu).\n",copyError);
    std::fflush(g_logFile);
}

} // namespace

std::wstring ModuleDirectory() { return DirectoryOf(ModulePath(ThisModule())); }
std::wstring ExeDirectory()    { return DirectoryOf(ModulePath(nullptr)); }

std::string Narrow(const std::wstring& text)
{
    if (text.empty())
        return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                         nullptr, 0, nullptr, nullptr);
    std::string result(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                        &result[0], size, nullptr, nullptr);
    return result;
}

void LogWrite(LogLevel level, const char* format, ...)
{
    char message[4096];
    va_list args;
    va_start(args, format);
    std::vsnprintf(message, sizeof(message), format, args);
    va_end(args);

    static const char* const kTags[] = { "DEBUG", "INFO ", "WARN ", "ERROR" };

    SYSTEMTIME now;
    GetLocalTime(&now);

    char line[4352];
    std::snprintf(line, sizeof(line), "[%02u:%02u:%02u.%03u] [%s] %s\n",
                  now.wHour, now.wMinute, now.wSecond, now.wMilliseconds,
                  kTags[static_cast<int>(level)], message);

    OutputDebugStringA(line);

    std::lock_guard<std::mutex> lock(g_logMutex);
    OpenLogLocked();
    if (g_logFile)
    {
        std::fputs(line, g_logFile);
        std::fflush(g_logFile);
    }
}

void LogShutdown()
{
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFile)
    {
        std::fputs("==== log closed ====\n", g_logFile);
        std::fclose(g_logFile);
        g_logFile = nullptr;
    }
}

} // namespace vr
