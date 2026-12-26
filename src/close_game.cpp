#include "close_game.hpp"

#include "import_table.hpp"
#include "log.hpp"

#include <cstring>

namespace vr::close_game {
namespace {

constexpr DWORD kWindowGrace = 2000;    // after the window is gone: time for a file being written
constexpr DWORD kQuitGrace   = 10000;   // after QUIT: the game's own shutdown normally ends well before this
constexpr int   kStateQuit   = 0x12;    // the front end's "leave the game" state (402BCC, 40314B)

HWND g_window = nullptr;
const volatile int* g_state = nullptr;  // state_mgr's current state, retail only

[[noreturn]] void EndNow(UINT code)
{
    LogShutdown();
    TerminateProcess(GetCurrentProcess(), code);   // no DLL unloading: that is where it hung or crashed
    for (;;) Sleep(1000);
}

// The game calls this last, after its own shutdown and exit handlers.
void WINAPI Game_ExitProcess(UINT code)
{
    VR_LOG_INFO("Close: the game has shut down; ending A51.exe.");
    EndNow(code);
}

bool WindowGone()
{
    DWORD process = 0;
    return !IsWindow(g_window) || !GetWindowThreadProcessId(g_window, &process) || process != GetCurrentProcessId();
}

DWORD WINAPI Watch(void*)
{
    DWORD quitSince = 0;
    for (;;)
    {
        Sleep(250);
        if (WindowGone())
        {
            VR_LOG_INFO("Close: the game window was closed; ending A51.exe in %lu s.", kWindowGrace / 1000);
            Sleep(kWindowGrace);
            EndNow(0);
        }
        if (!g_state || *g_state != kStateQuit) { quitSince = 0; continue; }
        if (!quitSince) quitSince = GetTickCount() | 1;
        else if (GetTickCount() - quitSince > kQuitGrace)
        {
            VR_LOG_WARN("Close: the game did not finish quitting in %lu s; ending A51.exe.", kQuitGrace / 1000);
            EndNow(0);
        }
    }
}

const volatile int* RetailState()
{
    auto* image = reinterpret_cast<const BYTE*>(GetModuleHandleW(nullptr));
    __try
    {
        // cmp dword ptr [008780AC],12h ; je (quit)
        if (reinterpret_cast<uintptr_t>(image) == 0x400000 &&
            !std::memcmp(image + 0x314B, "\x83\x3D\xAC\x80\x87\x00\x12\x0F\x84", 9))
            return reinterpret_cast<const volatile int*>(0x008780AC);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    return nullptr;
}

} // namespace

void Install(HWND gameWindow)
{
    if (g_window || !IsWindow(gameWindow)) return;
    g_window = gameWindow;
    g_state = RetailState();
    const bool quit = imports::Set(imports::Find("kernel32.dll", "ExitProcess"), reinterpret_cast<void*>(&Game_ExitProcess));
    HANDLE thread = CreateThread(nullptr, 0, &Watch, nullptr, 0, nullptr);
    if (thread) CloseHandle(thread);
    VR_LOG_INFO("Close: watching the game window (%s), menu QUIT (%s, %s).", thread ? "on" : "FAILED",
                quit ? "clean end" : "exit call not found", g_state ? "with time limit" : "no time limit");
}

} // namespace vr::close_game
