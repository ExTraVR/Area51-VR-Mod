#pragma once

namespace vr::vr_menu {
// Adds VR SETTINGS just above QUIT on the game's main menu and spaces the buttons evenly.
void Install();
// The game's own menu sounds (Cusor_Norm, Select_Norm); nothing if the menu wasn't verified.
void PlayMenuSound(const char* descriptor);
}
