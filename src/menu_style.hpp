#pragma once
struct IDirect3DDevice9;

// The game's menus, easier to read (user, Dec 21): sharp letters, a darker see-through
// panel with its moving lines kept faint, thin square edges and a solid selection bar.
namespace vr::menu_style {
void Install();
// Once a frame, before Present: sharp letters while a menu is up, the game's own otherwise.
void OnFrame(IDirect3DDevice9* device, bool menu);
}
