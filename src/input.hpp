#pragma once

#include <windows.h>

namespace vr::xr { struct ControllerInput; }
namespace vr::stereo { struct AimState; }

// Turns motion-controller input into the keyboard and mouse input the game
// already understands. The game reads both through DirectInput 8
// (d3deng_input.cpp), so the keys, clicks and mouse movement are added inside
// its IDirectInputDevice8::GetDeviceState / GetDeviceData calls: no focus
// needed, nothing reaches other programs.
//
// Menus:
//   thumbstick   -> arrow keys (auto-repeat)     A / X -> Enter
//   B / Y        -> Escape                       left Menu -> Escape (pause)
//   trigger      -> left mouse button, with the Windows cursor moved to where
//                   the controller points on the menu screen
// Gameplay (InputConfig.ini bindings):
//   left stick -> W/A/S/D (+ Shift = walk when pushed gently)
//   hold right stick up/down for 0.5 s -> next / previous weapon (] / [)
//   right trigger -> fire (mouse L)      left trigger -> off-hand fire / slide; mutant: Contagion (each pull: launch, then detonate)
//   A -> jump      B -> eject magazine / crouch     X -> use / hold to scan
//   Y -> use / hold to mutate or fire Contagion (mouse R); tap Y while mutated (or hold Y+B) to demutate
//   right grip -> weapon wheel    left grip -> support / reload / grenade
//   right stick press -> crouch         left stick press -> flashlight (F)
//   head aim -> mouse movement steering the game's yaw/pitch to the head
namespace vr::input {

bool InstallDirectInputHooks();   // call once MinHook is initialised
void SetGameWindow(HWND window);
void InstallMutantDash();
bool MutantTargetHighlighted(bool nativeEnemy);

// Once per frame (Present). menuMode: the menu screen is showing.
// gameplay: a 3D scene is shown in stereo and game controls are enabled.
void Update(const xr::ControllerInput& controllers, bool menuMode, bool gameplay, bool crouchScene,
            bool controllersPolled, const stereo::AimState& aim);

void LogStats();

} // namespace vr::input
