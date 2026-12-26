#pragma once
#include <windows.h>
#include <d3d9.h>

// MirrorWindow=1: the desktop picture is a borderless window instead of fullscreen, two
// thirds of the monitor or MirrorWidth x MirrorHeight. 2: borderless, fills the monitor. The game keeps rendering at the size in
// UserVConfig.ini, so the headset image is unchanged; DXVK scales the finished
// picture down to the window.
namespace vr::mirror_window {

// DllMain, before the game makes its window: the size is in real monitor pixels.
void UseMonitorPixels();

// The window rectangle: centred on the monitor. If it doesn't fit, two thirds of the largest
// size that would (same shape), so it still looks like a window.
RECT Fit(const RECT& monitor, int width, int height);

// The automatic window: two thirds of the largest size with the picture's shape, centred.
RECT Automatic(const RECT& monitor, int pictureWidth, int pictureHeight);

// DESKTOP VIEW was changed in VR SETTINGS: the next Present moves the window. False if the
// game started in real fullscreen (or its own windowed mode), so it needs a restart.
bool Refresh();

// Around CreateDevice / Reset. Begin turns a fullscreen request into the window;
// End gives the game back the parameters it asked for. Requests that are already
// windowed are left alone.
struct Request { bool changed = false; UINT refreshRate = 0; };
Request Begin(HWND window, D3DPRESENT_PARAMETERS* params);
void    End(const Request& request, D3DPRESENT_PARAMETERS* params);

// The window's width / height, 0 if the desktop picture is not our window.
float Aspect();

// Present: the first frame puts the window back if start-up moved it. After that the window
// follows the desktop: Virtual Desktop changes its resolution on connecting and disconnecting.
void OnPresent();

} // namespace vr::mirror_window
