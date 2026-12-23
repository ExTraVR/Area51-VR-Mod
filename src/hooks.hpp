#pragma once

struct IDirect3D9;

namespace vr::hooks {

// Called once DXVK has created the IDirect3D9 object. Hooks
// IDirect3D9::CreateDevice, which in turn hooks the device methods
// (Present, SetTransform, SetVertexShaderConstantF, Reset).
void OnDirect3DCreated(IDirect3D9* d3d);

} // namespace vr::hooks
