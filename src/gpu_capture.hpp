#pragma once

struct IDirect3DDevice9;
struct IDirect3DSurface9;
struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11Texture2D;

namespace vr::gpu_capture {
// Render thread only. False means the caller must transfer this very
// image via the normal readback path. No previous eye is substituted.
enum Target { Left, Right, Hud, Count };
// The GPU copy and OpenXR must agree on where the right eye begins.
enum class Packing { Single, SideBySide, OverUnder, Array };
struct ImageLayout {
    unsigned width, height, layers;
    unsigned rightX, rightY, rightLayer;
};
inline ImageLayout Layout(Packing mode, unsigned w, unsigned h)
{
    switch (mode) {
    case Packing::SideBySide: return {2*w,h,1,w,0,0};
    case Packing::OverUnder:  return {w,2*h,1,0,h,0};
    case Packing::Array:      return {w,h,2,0,0,1};
    default:                  return {w,h,1,0,0,0};
    }
}
bool Copy(Target target, IDirect3DDevice9* device, IDirect3DSurface9* source,
          ID3D11Device* xrDevice, ID3D11DeviceContext* context, ID3D11Texture2D* destination,
          Packing mode = Packing::Single);
// A setup failure is being waited out: use the readback now, Copy works again later.
bool Waiting();
// Include the SteamVR front HUD in the same completion check as the eyes.
bool FenceHudDraw();
// Waits until the graphics card has finished every picture handed over so far, at most
// ms. SteamVR reads them from another process. False = still not finished.
bool Finish(unsigned ms);
void Reset();
}
