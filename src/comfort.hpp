#pragma once
#include <d3d9.h>

// VR SETTINGS comfort options that need their own code (user, Dec 18):
//   * Vignette: a soft dark ring around the view while you move or turn.
//   * Show HUD: off hides the game's health and ammo panels (retail OnRender hooks).
//   * Player speed 1-5: scales the walking/running step (3 = the game's own speed).
//   * Resolution scale: the game's render size (UserVConfig.ini, next launch).
namespace vr::comfort {
void InstallHudHooks();                  // once, after the device exists
void NoteTurn();                         // smooth turning this frame
void SetMoving(bool moving);             // the left stick walks this frame
void DrawVignette(IDirect3DDevice9* device);   // into the eye image, before capture
float SpeedScale();                      // from PlayerSpeed
// Resolution scale (0.5-2: 1 = 3840x2160) read from / written to UserVConfig.ini.
float ReadResolutionScale();
bool  WriteResolutionScale(float scale);
// CreateDevice / Reset: a fullscreen size the display can't show falls back to a window.
void  FitPresentParameters(IDirect3D9* d3d, UINT adapter, D3DPRESENT_PARAMETERS* params);
}
