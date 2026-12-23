#pragma once
#include <cstdint>

namespace vr::muzzle {

// Hooks the game so the SMP (single and dual) and sniper flashes and shots leave
// the barrel as the mod draws it (the controller), along the barrel. Checks the bytes
// first; if A51.exe is not the known version, the game's own behaviour stays.
bool Install();
bool ManualReloadGuardActive();

// The native fire animation supplies the per-side events. The mod checks each
// event against that hand's trigger and rounds before passing it through.
bool DualTriggers(bool left, bool right, bool& fire);
bool DualSecondShot();
bool FinishDualDiscard();
void OnDualShot(void* weapon, void* block);
int LastDualHand();
// Bit 0 = empty left, bit 1 = empty right. Zero outside the tracked pair.
unsigned EmptyShotgunHands();
// The left dual rifle ran dry and the native discard is playing. Its clip
// swings the left hand over onto the remaining rifle. Keep that hand tracked.
bool DualRifleDiscarding();
// EmptyShotgunHands plus the left hand during a dual rifle discard.
unsigned EmptyPairHands();
struct PairPose {
    bool tracked=false,holdRest=false;
    float kick[2]{};
};
PairPose ShotgunPose(unsigned long long now);

// Level start or checkpoint: the held dual pair comes out full. False if no pair is held.
bool RefillLoaded(uintptr_t weapon);

// Log line for the stats.
void LogStats();

} // namespace vr::muzzle
