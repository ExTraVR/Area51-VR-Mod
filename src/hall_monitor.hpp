#pragma once
#include <d3d9.h>

namespace vr::hall_monitor {
void Draw(IDirect3DDevice9* device, int layer, int eye, unsigned long long frame);
void AfterFrame(IDirect3DDevice9* device, int eye, unsigned long long frame);
void Reset();
}
