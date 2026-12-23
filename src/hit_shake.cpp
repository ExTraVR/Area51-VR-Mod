#include "hit_shake.hpp"

#include "gamestate.hpp"
#include "log.hpp"
#include "sight.hpp"

#include <windows.h>
#include <MinHook.h>

#include <cstdint>
#include <cstring>

// ---------------------------------------------------------------------------
// player::RespondToPain in the retail A51.exe (image base 0x400000):
//
//   00442CE0  eax = the pain, edi = the player (compiler's own convention),
//             no stack arguments, no result.
//   00442D0A  call 00442BC0, player::DoBasicPainFeedback(force): sets the shake
//             (+670 time, +674 angle, +678 amount, +67C speed), then the pain
//             blur of g_PostEffectMgr (0084DD30, on/off flag first).
//   00442F07  the rest only kicks the view: +96C yaw, +970 pitch, +974 roll.
//
// Its one caller is player::OnPain (0044315A), after the damage was applied, so
// skipping the whole function changes no health. Explosions that hurt the player
// come this way too. Melee, scripted and weapon shakes do not.
//
// The mod seats the gun relative to the game camera, and the shake turns camera
// and arms rig by different amounts. The optic then leaves the eye although the
// controller is still, which closes the scope view.
// ---------------------------------------------------------------------------
namespace {

constexpr DWORD kRespondRva = 0x00042CE0;
constexpr DWORD kCallRva    = 0x0004315A;
constexpr DWORD kShakeRva   = 0x00042BE1;
constexpr DWORD kKickRva    = 0x00042F07;
constexpr DWORD kBlurRva    = 0x00042CA5;
const unsigned char kRespondBytes[] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC, 0x4C, 0x56, 0x8B, 0xF0 };
const unsigned char kCallBytes[]    = { 0xE8, 0x81, 0xFB, 0xFF, 0xFF };
const unsigned char kShakeBytes[]   = { 0xF3, 0x0F, 0x11, 0x8E, 0x70, 0x06, 0x00, 0x00 };
const unsigned char kKickBytes[]    = { 0xF3, 0x0F, 0x10, 0x87, 0x6C, 0x09, 0x00, 0x00 };
const unsigned char kBlurBytes[]    = { 0xC7, 0x04, 0x8D, 0x30, 0xDD, 0x84, 0x00, 0x01, 0x00, 0x00, 0x00 };

constexpr uintptr_t kShakeTime = 0x670;
constexpr uintptr_t kViewKick  = 0x96C;   // yaw, pitch, roll
constexpr DWORD     kBlurFlag  = 0x0044DD30;
constexpr DWORD     kHitMs     = 3000;    // longer than any hit's shake

void* s_trampoline = nullptr;
bool  s_active     = false;
uintptr_t s_hitPlayer = 0;   // a hit whose reaction was let through
DWORD     s_hitAt     = 0;

bool Matches(const unsigned char* at, const unsigned char* bytes, size_t count)
{
    __try
    {
        return std::memcmp(at, bytes, count) == 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Nonzero: leave the game's reaction out.
int __cdecl SkipReaction(uintptr_t player)
{
    if (!player || player != vr::gamestate::CurrentPlayer())
        return 0;
    if (!vr::sight::ScopeViewActive())
    {
        s_hitPlayer = player;
        s_hitAt     = GetTickCount();
        return 0;
    }
    static bool logged = false;
    if (!logged)
        VR_LOG_INFO("Hit shake: hit while scoped; the shake, blur and view kick were left out.");
    logged = true;
    return 1;
}

__declspec(naked) void Detour_RespondToPain()
{
    __asm
    {
        pushad
        pushfd
        push edi                     // the player
        call SkipReaction
        add  esp, 4
        test eax, eax
        jnz  skip
        popfd
        popad
        jmp  dword ptr [s_trampoline]
    skip:
        popfd
        popad
        ret
    }
}

void EndReaction(uintptr_t player, int* blur)
{
    __try
    {
        *reinterpret_cast<float*>(player + kShakeTime) = 0.0f;
        for (int i = 0; i < 3; ++i)
            reinterpret_cast<float*>(player + kViewKick)[i] = 0.0f;
        *blur = 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

} // namespace

namespace vr::hit_shake {

void Install()
{
    static bool tried = false;
    if (tried)
        return;
    tried = true;

    auto* base = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    if (reinterpret_cast<uintptr_t>(base) != 0x400000 ||
        !Matches(base + kRespondRva, kRespondBytes, sizeof(kRespondBytes)) ||
        !Matches(base + kCallRva, kCallBytes, sizeof(kCallBytes)) ||
        !Matches(base + kShakeRva, kShakeBytes, sizeof(kShakeBytes)) ||
        !Matches(base + kKickRva, kKickBytes, sizeof(kKickBytes)) ||
        !Matches(base + kBlurRva, kBlurBytes, sizeof(kBlurBytes)))
    {
        VR_LOG_WARN("Hit shake: the game's code was not recognised; being hit still shakes the scope view.");
        return;
    }
    unsigned char* target = base + kRespondRva;
    MH_STATUS status = MH_CreateHook(target, reinterpret_cast<LPVOID>(&Detour_RespondToPain), &s_trampoline);
    if (status == MH_OK)
        status = MH_EnableHook(target);
    if (status != MH_OK)
    {
        VR_LOG_ERROR("Hit shake: could not hook the hit reaction: %s", MH_StatusToString(status));
        return;
    }
    s_active = true;
    VR_LOG_INFO("Hit shake: off while the SMG or sniper scope view is up.");
}

void OnScopeView()
{
    if (!s_active || !s_hitPlayer)
        return;
    const uintptr_t player = s_hitPlayer;
    s_hitPlayer = 0;
    if (GetTickCount() - s_hitAt < kHitMs && player == gamestate::CurrentPlayer())
        EndReaction(player, reinterpret_cast<int*>(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + kBlurFlag));
}

} // namespace vr::hit_shake
