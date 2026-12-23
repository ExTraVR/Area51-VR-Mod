#pragma once
#include <cstdint>

namespace vr::xr { struct ControllerInput; }

// The VR SETTINGS screen: main comfort settings, drawn by the mod over the main menu.
namespace vr::vr_settings {
void Open();     // from the main menu's VR SETTINGS button
bool IsOpen();
// Once per frame before input::Update: while open (and until the buttons are released
// after closing) it takes the menu controls, so the game sees none.
void HandleInput(xr::ControllerInput& controllers, bool polled);
// Into the read-back menu image (B,G,R,x), before it goes to the headset.
void Draw(uint8_t* bits, int pitch, int width, int height);
void PreviewState(int tab, int focus, bool dropOpen);   // offline preview only
}
