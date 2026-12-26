#pragma once
// The game's HUD on its own panel (user, Dec 18): health / mutation, ammo, objective and
// message text, scan info. Those HUD parts are drawn into an offscreen image instead of
// the eye image (where they sat at the edges of the lenses), and the image is shown as an
// OpenXR quad, 6 ft ahead of the head or on the inside of the right wrist (xr_session).
#include <d3d9.h>

namespace vr::hud_panel {
using HudRender = void(__fastcall*)(void* self, void* edx, void* player);

// Runs one HUD part's OnRender, into the panel image when the panel is in use. Not at all while
// the headset isn't showing the game.
void Render(HudRender original, void* self, void* edx, void* player);
// From hud_health::OnRender: finds the HUD's part list next to it and hooks the text,
// info box and scanner parts (once).
void FindParts(void* health);
// End of a gameplay frame (before the eye capture): sends the panel image to the headset.
void Capture(IDirect3DDevice9* device, int eye);
// Device reset: the panel's render targets live in the default pool.
void OnReset();
}
