#pragma once

#include <d3d9.h>

namespace vr::xr { struct ControllerInput; }
namespace vr::ammo { struct Block; }

// Hand-operated gun (HandAim + ArmsFollowControllers + ManualReload):
//   * The mod keeps the gun's magazine and chamber. Each shot takes the round
//     in the chamber and the next one comes up from the magazine; after the
//     last one the slide locks open. The game's clip counter follows the mod's
//     rounds and never runs out, so the game never reloads by itself (no reload
//     animation). Trigger with nothing chambered: a dry click.
//   * B (right controller) ejects the magazine out of the bottom of the grip;
//     it slides straight down out of the grip and drops. A fresh one appears on
//     your left hip. Squeeze the left grip there to take it, bring its top under
//     the bottom of the grip (measured from the gun's mesh): it lines up and
//     slides along the grip's line as you push it up, then seats with the game's
//     own magazine sound.
//   * After the last round the slide locks open (5 cm back; the barrel shows).
//     Hold the left trigger at the rear of the pistol slide, pull back and release.
//     The slide moves with your hand straight along the barrel and slams home,
//     chambering a round. Locked open, a small tug back and letting go sends it home.
//   * X held (ScannerOnArm=0 only; otherwise X held scans): quick reload (a fresh magazine in and a round chambered at once).
// The magazines are models built from blocks by the mod (the game has no separate
// magazine model: the gun's magazine is part of the gun mesh).
namespace vr::reload {

void Update(const xr::ControllerInput& in, bool gameplay);   // once per frame, after the hand poses
void Draw(IDirect3DDevice9* device);                         // into the eye image, before capture

bool BlocksFire();        // nothing in the chamber (or no magazine): the trigger doesn't reach the game
int HudLoaded(uintptr_t weapon); // actual loaded pistol rounds, -1 if the mod has no current count
bool OwnsLeftGrip();      // reserve the hand during a reload
bool PinchingSlide();     // visual attachment only, independent of the tracked hand
bool TriggerPinch();      // the same, when the left trigger pinches the rear (the grip racks overhand)
bool CarriedMagazine(D3DMATRIX& frame,float size[3]);
bool WantsReloadKey();    // press the game's reload key now (only if the ammo hook is unavailable)
bool HidesGameReload();   // keep the arms still through the game's reload animation (old behaviour, unused)
bool OwnsBButton();       // B is the eject button (not passed to the game)
void QuickReload();       // X held: magazine in, round chambered
void NoteTrigger(bool pulled);   // every frame: the right trigger (dry click on a new pull with nothing chambered)
void NoteWeaponSwitch();  // the weapon-change buttons: the next shot tells which gun is out
// v0.9.69: a gun was picked on the wheel or the weapon stick. When it is in hand,
// the pistol, SMP, sniper or shotgun comes out full (from the game's total).
// Call before the wheel's None state is cleared.
void NoteWheelDraw();

// From the ammo hook (game thread): a shot of the player's gun. The weapon's
// ammo block is written back to match the mod's rounds.
void OnGameShot(void* weapon, int priority, ammo::Block* block);

void LogStats();

} // namespace vr::reload
