#pragma once

#include <d3d9.h>

// CPU copies of the game's skinned meshes (vertices + their indices).
//
// The game's vertex and index buffers are D3DPOOL_MANAGED + WRITEONLY
// (VertexMgr.cpp:171/202). Reading them back through DXVK in the middle of a
// frame crashed the graphics driver, so the mod never locks them itself:
// it copies the data while the game writes it (vertex_mgr::AddDList locks the
// vertices, then immediately the indices). Only data that looks like skinned
// vertices (skin_geom::vertex_pc, 48 bytes) and the indices written right
// after it are kept.
namespace vr::mesh_copy {

void InstallHooks(IDirect3DDevice9* device);   // once, after the device exists
int MonitorLayer(IDirect3DVertexBuffer9* vb,UINT offset);
bool CrayVideo(IDirect3DVertexBuffer9* vb,UINT offset);

// Pointers into the copies, or nullptr if that range wasn't captured.
const BYTE* Vertices(IDirect3DVertexBuffer9* vb, UINT byteOffset, UINT bytes);
const BYTE* Indices(IDirect3DIndexBuffer9* ib, UINT byteOffset, UINT bytes);

void LogStats();

} // namespace vr::mesh_copy
