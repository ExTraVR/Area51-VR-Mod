#pragma once

#include <d3d9.h>

namespace vr::hazmat {

// Single-item and resting glove correction in cm. Paired hands use the full reach.
constexpr float kWeaponGripPullback = 15.24f;

using SetTransform = HRESULT (STDMETHODCALLTYPE *)(IDirect3DDevice9*, D3DTRANSFORMSTATETYPE, const D3DMATRIX*);
void Draw(IDirect3DDevice9* device, SetTransform setTransform);
void OnDeviceReset();
bool RecentlyDrawn();
// Option B. Suppress the native sleeve only if the suit can take its pose this eye.
bool UseScannerSleeve(const D3DMATRIX* forearmWorld);
bool UseScannerCover(unsigned side, const D3DMATRIX& coverWorld);
void ScannerMountOffset(float world[3]);
void RestingWrist(int hand, float local[3]);
void DrawGrenade(IDirect3DDevice9* device,int slot,const float position[3],const float forward[3],const float up[3]);
IDirect3DTexture9* GloveTexture(IDirect3DDevice9* device);
IDirect3DPixelShader9* GloveMaterial(IDirect3DDevice9* device);

}
