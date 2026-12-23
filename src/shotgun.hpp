#pragma once

#include <d3d9.h>
#include <cstdint>

namespace vr::xr { struct ControllerInput; }
namespace vr::ammo { struct Block; }

namespace vr::shotgun {

enum class Part { Other, Body, Chamber, Pump, Root, Latch, Door, DualLeft, DualRight };
bool Held();
bool Active();
void AfterDualDiscard(int remaining);
bool RefillDrawn(uintptr_t weapon);   // drawn from the wheel: six shells, pump ready
bool BlocksFire();
int HudLoaded(uintptr_t weapon);
bool OwnsLeftGrip();
bool Loading();   // shells are in the left hand or going in
bool Supporting();
bool InReach();
void NoteTrigger(bool pulled);
bool CarriedMagazine(D3DMATRIX& frame, float size[3]);
void Update(const xr::ControllerInput& input, bool gameplay, float dt);
void OnShot(void* weapon, int priority, ammo::Block* block);
void Draw(IDirect3DDevice9* device);
void NoteFrame(const D3DMATRIX& frame);
float DoorOpen();
float PumpTravel();
bool SupportFrame(D3DMATRIX& out);
void SupportPoint(float point[3]);
void PartShift(Part part,const float centre[3],float shift[3]);

} // namespace vr::shotgun
