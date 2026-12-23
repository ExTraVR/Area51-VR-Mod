#pragma once

#include <d3d9.h>

// Use the native animated focus markers and place recognized circles at the
// focus object's depth. Lore uses a separate stereo bracket pass.
//
namespace vr::focus {

// A controller use tap tests the headset's line of sight inside the game's
// ordinary focus-object interaction. The game's range and visibility still apply.
bool InstallUseHook();
void NoteUseTap();
// A tap of X with nothing under the gaze: the low item you are facing, if any.
bool BeginLowUse();
// Claim the X press when a live focus object is ready and within headset aim.
bool BeginMissionUse(bool* handledLocally=nullptr);
// Keep the native scanner running until the visible console sweep finishes.
bool TerminalScan(bool held, bool polled, bool sample, bool sampling, bool& completed);
bool TerminalBeamTarget(float point[3]);
bool HideGroomLakeConsoleLabel();
bool HideHangarLiftLabel();   // the first UFO hangar's lift shares "LIFT" with other levels

// Reposition retail focus sprites and recolor recognized keycards.
// True means the draw has been handled or is replaced by a lore overlay.
bool ReplaceFocusDraw(IDirect3DDevice9* device, INT baseVertex, UINT minIndex, UINT numVertices, UINT primitiveCount);

// Present, before the eye image is captured: scanner and interaction overlays.
void Draw(IDirect3DDevice9* device);

void OnDeviceReset();
void LogStats();

// A 32-bit HUD bitmap from PRELOAD or the campaign's standard rifle edge,
// as a managed A8R8G8B8 texture; nullptr if it can't be read.
IDirect3DTexture9* LoadGameTexture(IDirect3DDevice9* device, const char* asset);

} // namespace vr::focus
