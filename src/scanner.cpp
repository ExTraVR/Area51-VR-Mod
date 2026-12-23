#include "scanner.hpp"
#include "gamestate.hpp"
#include "log.hpp"
#include "config.hpp"
#include <windows.h>
#include <cstring>

namespace vr::scanner {
namespace {
Flow flow;
uintptr_t owner = 0;
unsigned long long lockId = 0;
unsigned long starts = 0, objects = 0, completed = 0, missed = 0;
bool sawSample = false;

struct Native
{
    int allowed, boot, initial;
    unsigned long long target, acquired;
};

// Retail WeaponScanner.cpp: FireWeaponProtected (004AB320..344) checks
// initial (+688), allowed (+680) and boot (+684). OnAdvanceLogic at 004AC1E9
// reads the current GUID (+670). CheckForScanComplete at 004AC690 writes
// the accepted GUID (+740); ClearScan at 004AD40B clears +670, not +740.
bool Verified()
{
    const auto* base = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    constexpr unsigned char gates[] = {
        0x8B,0x83,0x88,6,0,0,0x85,0xC0,0x0F,0x84,0x85,3,0,0,
        0x8B,0x83,0x80,6,0,0,0x85,0xC0,0x0F,0x84,0x77,3,0,0,
        0x8B,0x83,0x84,6,0,0,0x85,0xC0,0x0F,0x84,0x69,3,0,0 };
    constexpr unsigned char current[] = {0x8B,0x96,0x70,6,0,0,0x0B,0x96,0x74,6,0,0};
    constexpr unsigned char result[] = {0x89,0x93,0x40,7,0,0,0x89,0x83,0x44,7,0,0};
    __try
    {
        return base && !std::memcmp(base+0xAB320,gates,sizeof(gates)) &&
               !std::memcmp(base+0xAC1E9,current,sizeof(current)) &&
               !std::memcmp(base+0xAC690,result,sizeof(result));
    }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool VerifiedOnce()
{
    static const bool verified = Verified();
    return verified;
}

bool Read(Native& n)
{
    const uintptr_t p = gamestate::CurrentWeapon();
    if (!VerifiedOnce() || !p || gamestate::HoldsScanner()!=1) return false;
    __try
    {
        n.allowed = *reinterpret_cast<const int*>(p+0x680);
        n.boot = *reinterpret_cast<const int*>(p+0x684);
        n.initial = *reinterpret_cast<const int*>(p+0x688);
        std::memcpy(&n.target,reinterpret_cast<const void*>(p+0x670),8);
        std::memcpy(&n.acquired,reinterpret_cast<const void*>(p+0x740),8);
        return (n.allowed==0 || n.allowed==1) && (n.boot==0 || n.boot==1) &&
               (n.initial==0 || n.initial==1);
    }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
}

Command Update(bool gameplay, bool held, bool polled, int previousKey)
{
    const DWORD now = GetTickCount();
    const auto player = gamestate::CurrentPlayer();
    if (!player || owner!=player || !GetConfig().scannerOnArm)
    {
        owner = player;
        flow = {};
        lockId = 0;
        sawSample = false;
        if (!player || !GetConfig().scannerOnArm) return {};
    }
    if (!gameplay)
    {
        // No key presses in menus or cinematics. Resume only the pending
        // switch back if this player still has the scanner afterwards.
        flow.Interrupt(now);
        lockId = 0;
        sawSample = false;
        return {};
    }
    const bool present = gamestate::HoldsScanner()==1;
    Native n{};
    const bool valid = present && Read(n);
    if (present && !valid)
    {
        static bool warned = false;
        if (!warned) VR_LOG_WARN("Scanner: retail state unavailable. Leaving scan input to the game.");
        warned = true;
    }
    const bool sampling = valid && !n.initial;
    const Phase before = flow.phase;
    Command cmd = flow.Step(now,held,present,valid && n.boot && n.allowed,sampling,previousKey,polled);
    const auto previousLock = lockId;
    lockId = sampling ? n.target : 0;
    if (sampling && !sawSample)
    {
        ++starts;
        if (lockId) ++objects; else ++missed;
        if (lockId) VR_LOG_INFO("Scanner: native sample started (object locked). Target %016llX.",lockId);
        else VR_LOG_INFO("Scanner: native sample started (air).");
    }
    if (sawSample && !sampling)
    {
        if (valid && previousLock && n.acquired==previousLock)
        {
            ++completed;
            VR_LOG_INFO("Scanner: game confirmed object scan completion. Target %016llX.",previousLock);
        }
        else VR_LOG_INFO("Scanner: sample ended without an object award (air, interrupted or target lost).");
    }
    sawSample = sampling;
    if (cmd.timedOut) VR_LOG_WARN("Scanner: native scanner did not respond in time. Release X to retry.");
    if (flow.phase!=before)
    {
        static constexpr const char* names[]={"idle","equipping","waiting for boot","holding primary","sample ended","returning"};
        VR_LOG_INFO("Scanner: %s.", names[static_cast<unsigned>(flow.phase)]);
    }
    cmd.sample = cmd.sample && valid && flow.down && n.boot && n.allowed;
    cmd.sampling = sampling;
    return cmd;
}

void FinishTerminal()
{
    // The console can be acquired after a native air sample begins.
    // Its mission action has accepted the scan, so end the hold now.
    if (flow.phase==Phase::Sample) flow.phase=Phase::Done;
}

int ReturnKey() { return flow.previous; }
bool Busy() { return flow.phase==Phase::Equip || flow.phase==Phase::Boot || flow.phase==Phase::Sample; }
bool GetLockedScanBox(gamestate::LoreBox& box)
{
    return lockId && gamestate::HoldsScanner()==1 && gamestate::GetScanObjectBounds(lockId,box);
}
void LogStats()
{
    if (starts) VR_LOG_INFO("Scanner: %lu native samples, %lu object locks, %lu confirmed completions, %lu air samples.",
                            starts,objects,completed,missed);
}
} // namespace vr::scanner
