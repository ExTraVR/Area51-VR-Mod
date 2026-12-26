// Runs copies of itself that fail to close the way the game did.
#include "../src/close_game.cpp"
#include <cstdio>
#include <string>

namespace vr { void LogWrite(LogLevel, const char*, ...) {} void LogShutdown() {} }

// Stands in for the VR library that crashed while being unloaded.
static bool g_crashOnUnload = false;
static void NTAPI Unload(void*, DWORD reason, void*) { if (reason == DLL_PROCESS_DETACH && g_crashOnUnload) __fastfail(7); }
#pragma comment(linker, "/INCLUDE:__tls_used")
#pragma comment(linker, "/INCLUDE:_unload_callback")
#pragma section(".CRT$XLB", read)
extern "C" __declspec(allocate(".CRT$XLB")) const PIMAGE_TLS_CALLBACK unload_callback = &Unload;

static HWND MakeWindow() { return CreateWindowExA(0, "STATIC", "Close test", WS_OVERLAPPEDWINDOW, 0, 0, 200, 100, nullptr, nullptr, nullptr, nullptr); }

static int Child(const std::wstring& mode)
{
    SetErrorMode(SEM_NOGPFAULTERRORBOX | SEM_FAILCRITICALERRORS);
    HWND w = MakeWindow();
    if (!w) return 90;
    static int state = 0;
    const bool mod = mode.find(L"old-") != 0;
    if (mod) { vr::close_game::Install(w); vr::close_game::g_state = &state; }
    const std::wstring what = mod ? mode : mode.substr(4);
    if (what == L"window") DestroyWindow(w);            // then loops for ever, like RunFrontEnd
    if (what == L"stuck-quit") state = vr::close_game::kStateQuit;
    if (what == L"quit") { g_crashOnUnload = true; ExitProcess(0); }
    for (;;) { MSG m; while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m); Sleep(5); }
}

struct Run { PROCESS_INFORMATION pi{}; DWORD start = 0; };
static Run Start(const wchar_t* exe, const wchar_t* mode)
{
    Run r; STARTUPINFOW si{ sizeof(si) };
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" " + mode;
    r.start = GetTickCount();
    CreateProcessW(exe, &cmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &r.pi);
    return r;
}

int wmain(int argc, wchar_t** argv)
{
    if (argc > 1) return Child(argv[1]);
    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    struct Case { const wchar_t* mode; bool ends; DWORD minMs, maxMs; bool clean; } cases[] = {
        { L"old-window", false, 0, 0, false },         // the bug: runs on without a window
        { L"old-quit", true, 0, 14000, false },        // the bug: crashes while unloading
        { L"window", true, 2000, 6000, true },
        { L"quit", true, 0, 3000, true },
        { L"stuck-quit", true, 10000, 14000, true },
        { L"playing", false, 0, 0, false } };          // open and playing: never touched
    constexpr int n = sizeof(cases) / sizeof(cases[0]);
    Run runs[n];
    for (int i = 0; i < n; ++i) runs[i] = Start(exe, cases[i].mode);
    DWORD ended[n] = {};
    while (GetTickCount() - runs[0].start < 15000)
    {
        for (int i = 0; i < n; ++i)
            if (!ended[i] && WaitForSingleObject(runs[i].pi.hProcess, 0) == WAIT_OBJECT_0) ended[i] = (GetTickCount() - runs[i].start) | 1;
        Sleep(20);
    }
    int failures = 0;
    for (int i = 0; i < n; ++i)
    {
        DWORD code = 0; GetExitCodeProcess(runs[i].pi.hProcess, &code);
        const bool ok = cases[i].ends ? ended[i] && ended[i] >= cases[i].minMs && ended[i] <= cases[i].maxMs && (code == 0) == cases[i].clean : !ended[i];
        std::printf("%s %ls: %s, %lu ms, code %08lX\n", ok ? "ok  " : "FAIL", cases[i].mode, ended[i] ? "ended" : "still running", ended[i], code);
        if (!ok) ++failures;
        if (!ended[i]) TerminateProcess(runs[i].pi.hProcess, 0);   // our own test copies
    }
    std::printf(failures ? "Close test failed\n" : "Close test passed\n");
    return failures != 0;
}
