#pragma once
#include <windows.h>

// Makes A51.exe really end when it is closed (user, Dec 25: it stayed in Task Manager).
//  - Closing the window: retail RunFrontEnd (402BC0) skips its frame once the exit
//    flag is set but never leaves its loop, so the game ran on without a window.
//  - QUIT in the menu: the game shuts down, then Virtual Desktop's VR library
//    crashed while Windows unloaded it.
namespace vr::close_game {

void Install(HWND gameWindow);

} // namespace vr::close_game
