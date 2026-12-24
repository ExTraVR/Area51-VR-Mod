#pragma once
// The menu pointer and the cutscene prompt, drawn by the GPU into the game's own
// picture, so menus and films can use the fast copy like normal play does.
struct IDirect3DDevice9;
struct IDirect3DSurface9;

namespace vr::screen_overlay {
// Both draw into `target`, which must be the current render target. False means nothing
// was drawn and the caller must use the read-back path for this frame.
bool DrawCursor(IDirect3DDevice9* device, IDirect3DSurface9* target, float u, float v);
bool DrawPrompt(IDirect3DDevice9* device, IDirect3DSurface9* target, int x1, int y0, int y1, bool rescue, float progress);
// World-locked screen projected for one eye. A rectangle clipped to the near
// plane has at most five vertices. Points are in D3D9 pixel coordinates.
struct FilmVertex { float x, y, z, rhw, u, v; };
struct FilmScreen { FilmVertex points[5]{}; unsigned count = 0; };
// Borrowed until the next call or reset. A failure leaves the game image intact.
IDirect3DSurface9* ProjectFilm(IDirect3DDevice9* device, IDirect3DSurface9* source, const FilmScreen& screen);
void OnDeviceReset();
}
