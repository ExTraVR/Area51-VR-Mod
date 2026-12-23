#pragma once

#include <d3d9.h>

// A full body for the player, made from one of the game's own characters.
//
// The game has no body for the player in single player (only the first-person
// arms and gun). This module borrows an NPC's model instead:
//  1. Capture: while it is looking for a model, every character drawn within a
//     few metres is reported (OnSkinDraw). The nearest human-sized one (its
//     mesh sections grouped by where they are in the world) is copied: the
//     vertices and indices (from mesh_copy) into buffers of our own, plus the
//     textures, shaders and vertex declaration it was drawn with.
//  2. Skeleton: bones shared between sections are matched by their matrices
//     in the capture frame; vertices blended between two bones mark the joint
//     between them. Each bone is classed from where it sits in the bind pose:
//     head, torso, upper arm, forearm, hand, thigh, shin, foot.
//  3. Pose, every frame: the torso stands under the headset, facing the torso
//     direction (the head is hidden: you look out of it); the legs swing in a
//     walk cycle driven by how fast the body moves; each arm is solved (two
//     bones, elbow down and out) from the model's shoulder to the wrist of the
//     game's hand on the controller (the game's hands and gun are kept; its
//     sleeves are hidden). Without a game hand, the arm reaches for the controller.
//  4. Draw: right after the first character / arms draw of each eye image (so
//     the skinning shader's camera and lighting constants are this eye's), the
//     body's sections are drawn with our bone matrices, then the device state
//     is put back.
namespace vr::body {

// A skinned draw that is not the first-person rig (stereo::BeforeDraw).
struct SkinDraw
{
    IDirect3DDevice9*       device;
    IDirect3DVertexBuffer9* vb;
    UINT                    vbOffset, stride;
    IDirect3DIndexBuffer9*  ib;
    INT                     baseVertex;
    UINT                    minIndex, numVertices, startIndex, primitiveCount;
    bool                    registers;      // vertices name bones by register (3 per bone)
    unsigned                mask;           // bone slots used
    bool                    has[21];        // slot matrix known (character close to the camera)
    float                   raw[21][12];    // bone matrices (3 rows [R | t], column-vector form)
    float                   weight[21];
    float                   centroid[21][3];   // bind-space centre of each slot's vertices
};

using UploadFn = void (*)(UINT startRegister, const float* data, UINT vector4fCount);
using DrawFn   = HRESULT (*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);

bool WantsDraws();                     // still looking for a model
void OnSkinDraw(const SkinDraw& draw);
bool ReplacesSleeves();                // the body draws its own arms: hide the game's sleeves
// After every DrawIndexedPrimitive of the game: draws the body once per eye image.
void AfterDraw(IDirect3DDevice9* device, UploadFn upload, DrawFn draw);
// In Present, before the eye image is captured: if no character was drawn in this
// eye image (no weapon yet, nobody in view), draw the body on its own with the
// character shader state kept from the last character draw.
void DrawIfMissing(IDirect3DDevice9* device, UploadFn upload, DrawFn draw);
void OnDeviceReset();   // before IDirect3DDevice9::Reset (releases the kept state)
// The body's arms are three rigid pieces each: the elbow and wrist joints of
// the pose drawn in this eye image (world cm) and the sleeve radius there, for
// black spheres closing the gaps. Returns the count (0: none this frame).
int GetArmJoints(float centres[][3], float radii[], int max);
void LogStats();

} // namespace vr::body
