#pragma once

#include <d3d9.h>

// Aiming with the motion controller (HandAim):
//  * a crosshair where the gun's ray hits the world, at that depth in both
//    eyes (stereo-correct). The hit is found with occlusion queries: small
//    probes along the ray, tested against the game's depth buffer (results
//    read a frame or two later). The game's aim converges at that distance,
//    so shots fired from the eyes land on the crosshair;
//  * the game's own flat crosshair is hidden: it marks the centre of the
//    screen, which in VR follows the head, not the gun.
namespace vr::sight {

// Called in Present, before the eye image is captured: Probe before anything
// of ours is drawn, DrawCrosshair last.
void Probe(IDirect3DDevice9* device);
void DrawCrosshair(IDirect3DDevice9* device);
void DrawSaliva(IDirect3DDevice9* device);

// Solid boxes (magazines) drawn into the eye being rendered, with the game's
// depth buffer. localFromBox: box space -> LOCAL play space (engine cm, row vectors).
struct Box
{
    D3DMATRIX localFromBox;
    float     size[3];      // cm along the box's X, Y, Z
    DWORD     color;        // 0xRRGGBB, sides
    DWORD     topColor;     // the +Y face
};
void DrawBoxes(IDirect3DDevice9* device, const Box* boxes, int count);
// Translucent when alpha < 255 (blended, no depth writes). depthTest false: drawn
// over everything. worldSpace: localFromBox is box -> game world, not LOCAL.
void DrawBoxesEx(IDirect3DDevice9* device, const Box* boxes, int count, unsigned alpha, bool depthTest, bool worldSpace);

// Solid spheres (arm joint caps) at game-world positions (cm), with the game's depth buffer.
struct Sphere
{
    float centre[3];
    float radius;
    DWORD color;   // 0xRRGGBB
};
struct ItemVertex { float x,y,z; DWORD color; float u,v; };
void DrawItem(IDirect3DDevice9* device,const D3DMATRIX& world,IDirect3DTexture9* texture,const ItemVertex* vertices,UINT count);
void DrawSpheres(IDirect3DDevice9* device, const Sphere* spheres, int count);
// A lit triangle list in game-world cm (colour already shaded), with the game's depth buffer.
struct ShadedVertex { float p[3]; DWORD color; };
void DrawShaded(IDirect3DDevice9* device, const ShadedVertex* triangles, int count);

// Quick zoom: a round lens in the middle of the eye showing the eye's own image
// magnified; the world around it stays 1:1 (it doesn't swim with the head).
void DrawLens(IDirect3DDevice9* device, float magnification);
// Keep tracking the model while clearing it from the close-up. Take the
// picture at Present, once the world is complete and before VR overlays.
bool HideScopeModel();
void CaptureScope(IDirect3DDevice9* device);
bool DrawScope(IDirect3DDevice9* device);
bool ScopeViewActive();   // the SMG or sniper close-up is on screen
bool ConsumeScopeGrip(bool gameplay,bool valid,bool pressed);

// Called for every DrawPrimitive: true = it is the game's crosshair; skip it.
bool IsGameCrosshair(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, UINT startVertex, UINT primitiveCount);
// Same for DrawIndexedPrimitive (the game's 2D sprites are indexed quads).
bool IsGameCrosshairIndexed(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, INT baseVertex, UINT minIndex,
                            UINT numVertices, UINT startIndex, UINT primitiveCount);

// Frame bookkeeping: whether the crosshair is hidden during the frame now starting.
void BeginFrame(bool hideCrosshair);

void OnDeviceReset();   // before IDirect3DDevice9::Reset
void LogStats();

} // namespace vr::sight
