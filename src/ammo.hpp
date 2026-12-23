#pragma once

#include <cstdint>

// The game's ammo counter, for hand reloading.
//
// new_weapon::DecrementAmmo (NewWeapon.cpp:2728) takes the shot out of the
// clip, then, for an owner that is not an NPC (the player), out of the total
// as well. The mod hooks that player-only branch in A51.exe (bytes checked
// first): every shot of the player's gun reaches reload::OnGameShot with the
// weapon's ammo block, which the mod then keeps in step with its own
// magazine and chamber (and never lets the clip reach 0, so the game never
// starts its own reload).
namespace vr::ammo {

// The weapon's ammo block (new_weapon::ammo, NewWeapon.hpp:436).
struct Block
{
    int amount;        // m_AmmoAmount: every round the player has for it (clip included)
    int max;           // m_AmmoMax
    int perClip;       // m_AmmoPerClip
    int inClip;        // m_AmmoInCurrentClip
};

bool Install();        // once MinHook is initialised; false if A51.exe doesn't match
bool Active();
// The block's current total (m_AmmoAmount), read safely; false if unreadable or not sane.
// A total below 0 (the game's count overshot) reads as 0.
bool ReadAmount(const Block* block, int& amount);
// A weapon object's primary ammo block (weapon + 0xB8, as in DecrementAmmo).
inline Block* PrimaryBlock(uintptr_t weapon) { return weapon ? reinterpret_cast<Block*>(weapon + 0xB8) : nullptr; }
// v0.9.69: a gun drawn from the wheel comes out full. Sets the game's clip to
// min(per clip, limit if > 0, total) and returns that count, or -1 if unreadable.
int FillClip(uintptr_t weapon, int limit = 0);

} // namespace vr::ammo
