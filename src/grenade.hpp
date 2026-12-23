#pragma once
#include "xr_session.hpp"
#include <d3d9.h>
namespace vr::grenade {
void Install();
void Update(xr::ControllerInput& input, bool gameplay);
bool ReleaseKey();
bool Active();
bool BlocksMelee();
bool RightHandCarrying();
void Draw(IDirect3DDevice9* device);
}
