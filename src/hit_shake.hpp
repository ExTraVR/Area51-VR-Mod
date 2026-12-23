#pragma once

// Being hit shakes the camera and gun, kicks the view and blurs the picture.
// None of that happens while the SMG or sniper scope view is up. Damage, health,
// hit sounds and the un-scoped reaction stay the game's own.
namespace vr::hit_shake {

void Install();       // once MinHook is initialised; does nothing if A51.exe doesn't match
void OnScopeView();   // each time the scope view is drawn: ends a hit that began before it

} // namespace vr::hit_shake
