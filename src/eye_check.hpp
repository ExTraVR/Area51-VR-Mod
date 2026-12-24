#pragma once
// Troubleshooting (EyeCheck, SteamVR only): saves the finished picture of each eye
// a few seconds after play resumes from a film or a load, so a 3D fault can be told
// apart from one made after the pictures leave the mod.
#include <string>

struct IDirect3DDevice9;

namespace vr::eye_check {
constexpr int kMaxPairs = 8;
// Call once per finished gameplay eye picture. Returns the number (1..kMaxPairs) of the
// pair this call completed, else 0.
int AfterEye(IDirect3DDevice9* device, int eye, unsigned nowMs, const std::wstring& directory);
}
