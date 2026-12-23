#include "wheel.hpp"
#include "gamestate.hpp"
#include "log.hpp"
#include <MinHook.h>
#include <cstring>

namespace vr::wheel {
namespace {
// Retail PC, image base 00400000. The game normally promotes item 4 to
// item 5 and item 6 to 7 in three different places. Leave inventory and ammo handling native.
bool ready = false;
uintptr_t dualPlayer = 0, dualShotgunPlayer = 0;
void *shotgunOriginal, *shotgunSingle;
void *pickupOriginal, *pickupContinue, *grantOriginal, *keyOriginal, *keySingle, *cycleOriginal;

// PlayerObject.cpp: the pickup stores inventory[EBX] at 0044CCF2 before
// calling ShouldSwitchToWeapon2 at 0044CD06. Resume at the weapon lookup
// at 0044CDE1, past both ANIM_STATE_PICKUP and the pre-mutation override.
constexpr BYTE pickupCode[] = {0x6A,0x01,0xE8,0xD5,0x27,0x0B,0x00,0x85,0xC0,0x0F,0x84,0xBB,0,0,0};
constexpr BYTE pickupAmmo[] = {0x8B,0x84,0xDE,0xDC,0x01,0,0,0x8B,0x8C,0xDE,0xD8,0x01,0,0};
__declspec(naked) void Pickup()
{
    __asm {
        cmp ebx,5
        je pairItem
        cmp ebx,7
        jne normal
    pairItem:
        jmp [pickupContinue]
    normal:
        jmp [pickupOriginal]
    }
}

// The first and repeat pickup paths meet at the checked weapon lookup
// 0044CDE1 (ESI=player, EBX=inventory item). Only a successful item 7
// pickup can authorize a later increase of the two hand counts.
void *lookupOriginal;
volatile LONG shotgunPickups=0;
__declspec(naked) void PickupLookup()
{
    __asm {
        pushfd
        cmp ebx,7
        jne resumeLookup
        lock inc dword ptr [shotgunPickups]
    resumeLookup:
        popfd
        jmp [lookupOriginal]
    }
}

// Scripted grants call the same decision at 0044C811 (EBX = item,
// callee pops firstPickup). Return false for items 5 and 7 even with empty hands.
constexpr BYTE grantCode[] = {0x51,0x8B,0x86,0xC4,0,0,0,0x85,0xC0,0x74,0x06};
__declspec(naked) void Grant()
{
    __asm {
        cmp ebx,5
        je pairItem
        cmp ebx,7
        jne normal
    pairItem:
        xor eax,eax
        ret 4
    normal:
        jmp [grantOriginal]
    }
}

// Key 3 checks player+144h (item 5) before +140h (item 4). Only a
// requested dual keypress may try the first branch. Both still check
// ownership in the game and use its normal switch at 004FF091.
constexpr BYTE keyCode[] = {0xF3,0x0F,0x10,0x8B,0x44,0x01,0,0,0x0F,0x57,0xC0,0x0F,0x2F,0xC8,0x76,0x0A,0xBE,5,0,0,0};
constexpr BYTE singleCode[] = {0xF3,0x0F,0x10,0x8B,0x40,0x01,0,0,0x0F,0x2F,0xC8,0x0F,0x86,0x30,0x01,0,0,0xBE,4,0,0,0};
__declspec(naked) void SmgKey()
{
    __asm {
        cmp ebx,[dualPlayer]
        jne singleItem
        jmp [keyOriginal]
    singleItem:
        xorps xmm0,xmm0
        jmp [keySingle]
    }
}

// Retail key 4, 004FF010: movss from inventory +14Ch and mov esi,7.
// Its jbe +07 reaches 004FF027, checking +148h before mov esi,6.
// Both branches jump to the same native switch as key 3 at 004FF091.
constexpr BYTE shotgunCode[] = {0xF3,0x0F,0x10,0x8B,0x4C,1,0,0,0x0F,0x57,0xC0,0x0F,0x2F,0xC8,0x76,7,0xBE,7,0,0,0,0xEB,0x6A};
constexpr BYTE shotgunSingleCode[] = {0xF3,0x0F,0x10,0x8B,0x48,1,0,0,0x0F,0x2F,0xC8,0x0F,0x86,0xFE,0,0,0,0xBE,6,0,0,0,0xEB,0x52};
__declspec(naked) void ShotgunKey()
{
    __asm {
        cmp ebx,[dualShotgunPlayer]
        jne singleItem
        jmp [shotgunOriginal]
    singleItem:
        xorps xmm0,xmm0
        jmp [shotgunSingle]
    }
}

// GetNextAvailableWeapon2, 004FF220: direction in EAX, player in EBX,
// no stack arguments. 004FF2B7 returns 5 for a promoted single. Reverse
// cycling can also find 5 directly. Normalize the result in both cases.
constexpr BYTE cycleCode[] = {0x83,0x38,0,0x8B,0x8B,0x44,0x02,0,0,0x56,0x57,0xBE,1,0,0,0};
__declspec(naked) void Cycle()
{
    __asm {
        call [cycleOriginal]
        cmp eax,5
        je pairItem
        cmp eax,7
        jne done
    pairItem:
        dec eax
    done:
        ret
    }
}

bool MatchesSelection(const BYTE* base)
{
    __try
    {
        return !std::memcmp(base+0x4CD04,pickupCode,sizeof pickupCode) &&
               !std::memcmp(base+0x4CDE1,pickupAmmo,sizeof pickupAmmo) &&
               !std::memcmp(base+0xFF4E0,grantCode,sizeof grantCode) &&
               !std::memcmp(base+0xFEFDB,keyCode,sizeof keyCode) &&
               !std::memcmp(base+0xFEFF5,singleCode,sizeof singleCode) &&
               !std::memcmp(base+0xFF010,shotgunCode,sizeof shotgunCode) &&
               !std::memcmp(base+0xFF027,shotgunSingleCode,sizeof shotgunSingleCode) &&
               !std::memcmp(base+0xFF220,cycleCode,sizeof cycleCode);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool InstallAt(BYTE* base)
{
    if (!base || !MatchesSelection(base)) return false;
    pickupContinue = base+0x4CDE1;
    keySingle = base+0xFEFF5;
    shotgunSingle = base+0xFF027;
    struct Hook { BYTE* at; void (*entry)(); void** original; };
    const Hook hooks[] = {
        {base+0x4CDE1, PickupLookup, &lookupOriginal},
        {base+0x4CD04, Pickup, &pickupOriginal}, {base+0xFF4E0, Grant, &grantOriginal},
        {base+0xFEFDB, SmgKey, &keyOriginal}, {base+0xFF010, ShotgunKey, &shotgunOriginal},
        {base+0xFF220, Cycle, &cycleOriginal}
    };
    int created=0;
    for (const auto& h:hooks)
    {
        if (MH_CreateHook(h.at,reinterpret_cast<void*>(h.entry),h.original)!=MH_OK) break;
        ++created;
        if (MH_QueueEnableHook(h.at)!=MH_OK) break;
        if (created==_countof(hooks) && MH_ApplyQueued()==MH_OK) return true;
    }
    while (created) MH_RemoveHook(hooks[--created].at);
    return false;
}
} // namespace

void InstallSelection()
{
    static bool tried=false;
    if (tried) return;
    tried=true;
    ready=InstallAt(reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr)));
    if (ready)
        VR_LOG_INFO("Weapon wheel: second SMG or shotgun unlocks the corresponding dual slot without switching. Hold right grip and move the hand.");
    else
        VR_LOG_WARN("Weapon wheel: retail paired item selection checks failed. Native switching retained, separate pair selection disabled.");
}

LONG ShotgunPickupCount() { return InterlockedCompareExchange(&shotgunPickups,0,0); }
bool SeparatePairs() { return ready; }
void SetDualShotgunKey(bool dual)
{
    dualShotgunPlayer = ready && dual ? gamestate::CurrentPlayer() : 0;
}
void SetDualKey(bool dual)
{
    dualPlayer = ready && dual ? gamestate::CurrentPlayer() : 0;
}
} // namespace vr::wheel
