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
bool Copy(Target target, IDirect3DDevice9* device, IDirect3DSurface9* source,
          ID3D11Device* xrDevice, ID3D11DeviceContext* context, ID3D11Texture2D* destination,
          bool sideBySide = false);
// A setup failure is being waited out: use the readback now, Copy works again later.
bool Waiting();
// Waits until the graphics card has finished every picture handed over so far, at most
// ms. SteamVR reads them from another process. False = still not finished.
bool Finish(unsigned ms);
void Reset();
}
