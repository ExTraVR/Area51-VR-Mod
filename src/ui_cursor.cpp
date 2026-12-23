#include "ui_cursor.hpp"

#include "log.hpp"

#include <windows.h>
#include <MinHook.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cstdint>

namespace vr::ui_cursor {
namespace {

// Retail ui_manager::ProcessInput at 5C2D56, after the mouse delta and
// before the bounds clamp and GetWindowAtXY (5C2D96). ESI is its active
// UI user, ECX/EBX are the game's cursor width/height. The cursor fields
// at +58/+5C are also written by retail SetCursorPos at 5C2B76.
constexpr uintptr_t kLiveCursorSite = 0x5C2D56;
constexpr uint32_t kPointerActive = 0x80000000u;
constexpr uint32_t kPointerAxisMax = 0x7fffu;
std::atomic<uint32_t> g_livePointer{0};
std::atomic<DWORD> g_liveUntil{0};
std::atomic<uint32_t> g_applied{0};
std::atomic<bool> g_refreshHover{false};
DWORD g_lastResponse=0;
void* g_liveOriginal = nullptr;
bool g_liveCursor = false;

void __cdecl ApplyLiveCursor(int32_t* user, int width, int height)
{
    const uint32_t pointer = g_livePointer.load(std::memory_order_acquire);
    if (!(pointer & kPointerActive) || static_cast<LONG>(g_liveUntil.load()-GetTickCount()) <= 0 ||
        width <= 0 || height <= 0 || width > 16384 || height > 16384)
        return;
    __try
    {
        if (!user || user[0] != 1)
            return;
        const uint32_t u = pointer & kPointerAxisMax;
        const uint32_t v = (pointer>>15) & kPointerAxisMax;
        user[0x58/4] = static_cast<int32_t>((u*(width-1)+kPointerAxisMax/2)/kPointerAxisMax);
        user[0x5C/4] = static_cast<int32_t>((v*(height-1)+kPointerAxisMax/2)/kPointerAxisMax);
        // Retail 005C3AC6 compares the current cursor to +60/+64 before
        // OnCursorMove. 005C3F0B stores the previous X. On a new press
        // re-hover once even if the controller was stationary on menu entry.
        if (g_refreshHover.exchange(false) && width>1 && user[0x60/4]==user[0x58/4])
            user[0x60/4]=user[0x58/4] ? user[0x58/4]-1 : 1;
        g_applied.store(pointer,std::memory_order_release);
        static bool reported = false;
        if (!reported)
        {
            reported = true;
            VR_LOG_INFO("Menu cursor: snapped the active game cursor to (%d, %d) in a %d x %d menu.",
                        user[0x58/4],user[0x5C/4],width,height);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
}

__declspec(naked) void LiveCursorDetour()
{
    __asm
    {
        pushad
        pushfd
        mov ebp,esp
        sub esp,512
        and esp,-16
        fxsave [esp]
        push ebx
        push ecx
        push esi
        call ApplyLiveCursor
        add esp,12
        fxrstor [esp]
        mov esp,ebp
        popfd
        popad
        jmp dword ptr [g_liveOriginal]
    }
}

bool CheckLiveCursorSite(const unsigned char* image)
{
    constexpr unsigned char site[] = {0x8B,0x46,0x58,0x33,0xD2,0x3B,0xC7,0x0F,0x9E,0xC2,0x4A,0x23,0xC2,0x49,0x3B,0xC1};
    constexpr unsigned char lookup[] = {0x75,0x56,0x52,0x56,0x8B,0xD8,0xE8,0x75,0xFE,0xFF,0xFF};
    constexpr unsigned char hover[]={0x8B,0x46,0x58,0x39,0x46,0x60,0x75,0x08,0x8B,0x4E,0x64,0x3B,0x4E,0x5C,0x74,0x15};
    constexpr unsigned char remember[]={0x8B,0x4E,0x58,0x8B,0x56,0x5C,0x0F,0x57,0xC0,0x89,0x4E,0x60,0x89,0x56,0x64};
    __try
    {
        return image && std::memcmp(image+0x1C3AC6,hover,sizeof hover)==0 &&
               std::memcmp(image+0x1C3F02,remember,sizeof remember)==0 &&
               std::memcmp(image+(kLiveCursorSite-0x400000),site,sizeof site)==0 &&
               std::memcmp(image+0x1C2D90,lookup,sizeof lookup)==0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

} // namespace

bool InstallLiveCursor()
{
    if (g_liveCursor) return true;
    auto* target = reinterpret_cast<void*>(kLiveCursorSite);
    const auto image=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    g_liveCursor = uintptr_t(image)==0x400000 && CheckLiveCursorSite(image) &&
        MH_CreateHook(target,&LiveCursorDetour,&g_liveOriginal) == MH_OK &&
        MH_EnableHook(target) == MH_OK;
    VR_LOG_INFO("Menu cursor: %s",g_liveCursor ? "controller aim is applied before the game's menu hit-test." :
                "native cursor site unavailable; using the existing pointer.");
    return g_liveCursor;
}

void ClearLiveCursor()
{
    g_livePointer.store(0,std::memory_order_release);
    g_applied.store(0);
    g_refreshHover.store(false);
}

Result AimLiveCursor(float u, float v, bool freshPress)
{
    if (!g_liveCursor) return Result::Relative;
    if (!std::isfinite(u) || !std::isfinite(v)) {
        ClearLiveCursor();
        return Result::Waiting;
    }
    const auto x=static_cast<uint32_t>(std::clamp(u,0.f,1.f)*kPointerAxisMax+.5f);
    const auto y=static_cast<uint32_t>(std::clamp(v,0.f,1.f)*kPointerAxisMax+.5f);
    const uint32_t aim=kPointerActive | (y<<15) | x;
    const DWORD now=GetTickCount();
    const auto previous=g_livePointer.load();
    const auto applied=g_applied.exchange(0);
    if (!previous || applied) g_lastResponse=now;
    g_liveUntil.store(now+250);
    g_livePointer.store(aim,std::memory_order_release);
    if (freshPress || !previous) g_refreshHover.store(true);
    if (!freshPress && previous==aim && applied==aim) return Result::Applied;
    // A registered callback alone doesn't prove that this menu ran it.
    // Keep trying while relative motion is active, and recover on receipt.
    if (now-g_lastResponse>=120) {
        static bool reported=false;
        if (!reported) VR_LOG_WARN("Menu cursor: no active UI response for 120 ms. Using relative mouse movement.");
        reported=true;
        return Result::Relative;
    }
    return Result::Waiting;
}
} // namespace vr::ui_cursor
