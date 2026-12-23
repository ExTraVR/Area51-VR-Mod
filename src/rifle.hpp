#pragma once

#include <d3d9.h>
#include <cstdint>

namespace vr::xr { struct ControllerInput; }
namespace vr::ammo { struct Block; }

// The single SMP and sniper share hand interactions, with separate geometry,
// sounds and loaded state. The pistol uses reload.cpp.
//   * Its magazine is the rifle's own mesh: the part of the gun's model that hangs
//     below the receiver in front of the grip, found from the mesh while it is held.
//     Left grip pulls it out, or B ejects it. A fresh one waits
//     on your left hip; take it with the left grip, bring it under the magwell, push
//     it up: it lines up, slides in and seats.
//   * After the last round the chamber is empty: pull the lever on the rifle's left
//     side back with the left trigger and let go. Pulling it with a round chambered
//     ejects that round.
//   * The pistol's slide measurement (vr_mod_gun.ini) never sees the rifle.
namespace vr::rifle {

// A single SMP or sniper is in hand. Paired weapons are handled separately.
bool Held();

// From stereo (each draw of the held rifle, per bone): the bone's vertices' box in
// the right hand's frame (SMP) or the model frame (sniper), cm, +X left,
// +Y up, +Z forward. Only verified first-person sections are passed here.
enum class PartRole { Body, Magazine, Lever };
struct Unit
{
    unsigned part;      // the draw (vertices << 16 ^ triangles)
    int      slot;      // bone slot
    unsigned refs;      // indices that use it most
    PartRole role;
    float    min[3], max[3];
};
void NoteUnit(const Unit& unit);
// The mod moves this bone: `handDelta` (row-vector, hand frame) is applied after the
// game's pose. False: drawn as the game has it.
bool UnitTransform(unsigned part, int slot, D3DMATRIX& handDelta);

void Update(const xr::ControllerInput& in, bool gameplay, float dt);
void Draw(IDirect3DDevice9* device);

bool BlocksFire();
int HudLoaded(uintptr_t weapon);
void NoteTrigger(bool pulled);
void SetSmpSelectorHookReady(bool ready);
void NoteSmpSelectorMesh();
float SmpSelectorAngle();
bool SmpFireInput(bool normalFire, bool physicalDown, bool physicalValid, bool gameplay, bool nativeDown);
bool SmpFireReleaseRequired();
bool BlockSmpShot(const void* weapon);
bool UseSmpSingleDamage(const void* weapon);
// Pivot of the rotating knob in the retail receiver's bind space, cm.
inline constexpr float kSmpSelectorY=5.291f, kSmpSelectorZ=-4.626f;
bool OwnsLeftGrip();
bool LeverInReach();
bool LeverLatched();
// Translation for the visible left glove in the XR local frame.
bool LeverHandShift(float shift[3]);
// The selector uses the same pinched fingers, with the glove turned about the knob.
bool LeverTarget(float local[3],D3DMATRIX* turn=nullptr,bool* knucklesUp=nullptr);
bool MagazineInReach();
bool CarriedMagazine(D3DMATRIX& frame,float size[3]);
// The left controller is in or around the rifle (its mesh's box, plus a margin): the
// left grip there never throws a grenade.
bool LeftHandNearRifle();
// One support point below the receiver, just forward of the magazine.
void NoteSupportFrame(const D3DMATRIX& body);
bool SupportFrame(D3DMATRIX& out);
void SupportPoint(float local[3]);
bool LeftHandUnderRifle(float margin);
// The dual rifles were discarded (the left one ran dry): the rifle left in the right hand
// has these rounds (0: empty, reload it by hand).
void AfterDualDiscard(int rounds);
// Drawn from the wheel (single SMP or sniper in hand): a full magazine and a round
// chambered, from the game's total. False if this isn't a single rifle.
bool RefillDrawn(uintptr_t weapon);
bool OwnsBButton();
void QuickReload();
void OnGameShot(void* weapon, int priority, ammo::Block* block);
void LogStats();

} // namespace vr::rifle
