#include "ammo.hpp"

#include "log.hpp"
#include "reload.hpp"

#include <windows.h>
#include <MinHook.h>

#include <cstring>

// ---------------------------------------------------------------------------
// new_weapon::DecrementAmmo in the retail A51.exe (image base 0x400000):
//
//   0046FA70  mov eax,[esp+4] / mov ecx,[eax] / add ecx,7 / imul ecx,ecx,1Ch
//             ...  clip (this + 0xB8 + priority * 0x1C + 0x0C) -= amount
//             owner = GetObjectByGuid(m_ParentGuid); walk its RTTI chain:
//             an NPC (character) returns, anything else goes on to
//   0046FAD3  mov eax,[esp+10h]   ; &priority
//             mov ecx,[eax]
//             mov edx,[ebp]       ; amount
//             imul ecx,ecx,1Ch
//             lea eax,[ecx+edi+0B8h]
//             sub [eax],edx       ; m_AmmoAmount -= amount
//
// `this` is in EDI. The hook sits on 0046FAD3: only the player's shots get
// there, after the clip was decremented and before the total is.
// ---------------------------------------------------------------------------
namespace {

constexpr DWORD kFunctionRva = 0x0006FA70;
constexpr DWORD kBranchRva   = 0x0006FAD3;
const unsigned char kFunctionBytes[] = { 0x8B, 0x44, 0x24, 0x04, 0x8B, 0x08, 0x83, 0xC1, 0x07, 0x6B, 0xC9, 0x1C, 0x53, 0x8B, 0x1C, 0x39 };
const unsigned char kBranchBytes[]   = { 0x8B, 0x44, 0x24, 0x10, 0x8B, 0x08, 0x8B, 0x55, 0x00, 0x6B, 0xC9, 0x1C,
                                         0x8D, 0x84, 0x39, 0xB8, 0x00, 0x00, 0x00, 0x29, 0x10 };
constexpr DWORD kAmmoOffset = 0xB8;
constexpr DWORD kAmmoStride = 0x1C;

void* s_trampoline = nullptr;
bool  s_active     = false;
unsigned long s_faults = 0;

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

void __cdecl OnPlayerShot(unsigned char* weapon, int priority)
{
    if (priority < 0 || priority > 1)
        return;
    __try
    {
        auto* block = reinterpret_cast<vr::ammo::Block*>(weapon + kAmmoOffset + kAmmoStride * priority);
        vr::reload::OnGameShot(weapon, priority, block);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        ++s_faults;
    }
}

__declspec(naked) void Detour_PlayerBranch()
{
    __asm
    {
        pushad
        pushfd
        mov  eax, [esp + 36 + 10h]   // &priority (the caller's [esp+10h])
        mov  eax, [eax]
        push eax
        push edi                     // this
        call OnPlayerShot
        add  esp, 8
        popfd
        popad
        jmp  dword ptr [s_trampoline]
    }
}

} // namespace

namespace vr::ammo {

bool Install()
{
    static bool tried = false;
    if (tried)
        return s_active;
    tried = true;

    const auto base = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    if (!base)
        return false;
    unsigned char* function = base + kFunctionRva;
    unsigned char* branch   = base + kBranchRva;
    if (!Matches(function, kFunctionBytes, sizeof(kFunctionBytes)) || !Matches(branch, kBranchBytes, sizeof(kBranchBytes)))
    {
        VR_LOG_WARN("Ammo: A51.exe is not the version the mod knows (DecrementAmmo not found); the game's own reload stays.");
        return false;
    }
    MH_STATUS status = MH_CreateHook(branch, reinterpret_cast<LPVOID>(&Detour_PlayerBranch), &s_trampoline);
    if (status == MH_OK)
        status = MH_EnableHook(branch);
    if (status != MH_OK)
    {
        VR_LOG_ERROR("Ammo: could not hook DecrementAmmo: %s", MH_StatusToString(status));
        return false;
    }
    s_active = true;
    VR_LOG_INFO("Ammo: hooked the player's shots (new_weapon::DecrementAmmo at %p): the mod keeps the magazine and chamber.",
                static_cast<void*>(function));
    return true;
}

bool Active()
{
    return s_active;
}

bool ReadAmount(const Block* block, int& amount)
{
    if (!block)
        return false;
    Block copy{};
    __try
    {
        copy = *block;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
    if (copy.amount < -10000 || copy.amount > 10000 || copy.max <= 0 || copy.max > 10000 || copy.perClip <= 0 || copy.perClip > 500)
        return false;   // not an ammo block any more (the weapon is gone)
    amount = copy.amount > 0 ? copy.amount : 0;
    return true;
}

int FillClip(uintptr_t weapon, int limit)
{
    Block* block = PrimaryBlock(weapon);
    int total = 0;
    if (!ReadAmount(block, total))
        return -1;
    __try
    {
        int full = block->perClip;
        if (limit > 0 && limit < full) full = limit;
        if (total < full) full = total;
        if (full > 0) block->inClip = full;   // nothing left: leave the clip as it is
        return full;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return -1;
    }
}

} // namespace vr::ammo
