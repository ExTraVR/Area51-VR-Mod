#pragma once
#include <d3d9.h>

// ASCEND3 (Ascension): the shield in the doorway before the second generator.
// Its prop blocks you, but the PC game shows next to nothing there. This draws a
// faint moving energy field in the opening until the terminal removes the prop.
namespace vr::energy_door {
//
// The game deletes the shield and its terminal once used (and at the checkpoint past
// it). Both are kept instead, the shield parked out of the way, so that the terminal
// can put the game's own shield back, and lower it again, as often as wanted.
void Install();                        // the game's "Destroy Object" trigger action
bool Toggle();                         // X at the terminal; false = its first use, the game's own
void Draw(IDirect3DDevice9* device);   // once per eye image, before our own objects
void Reset();                          // the device is about to be reset
}