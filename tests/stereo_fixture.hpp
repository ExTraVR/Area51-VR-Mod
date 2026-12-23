#pragma once
// Stand-ins for game state and unrelated rendering systems. No D3D device,
// physical controller, OpenXR runtime or live game process is required.
static int anim=2, scanner=0;
static bool empty=false;
static const char* heldType="SMP Rifle";
static uintptr_t testWeapon=2;
static int fixtureSounds[32]{};
namespace vr {
void LogWrite(LogLevel, const char*, ...) {}
static Config testConfig{};
const Config& GetConfig() { return testConfig; }
int PitchGunIndex(const char* type) {
    constexpr const char* guns[]={"Desert Eagle","SMP Rifle","Dual SMP Rifles","Shotgun",
                                  "Dual Shotguns","Sniper Rifle","BBG","Meson Cannon"};
    for (int i=0;type && i<kPitchGuns;++i)
        if (std::strcmp(type,guns[i])==0) return i;
    return -1;
}
namespace sound { void Play(Effect e) { ++fixtureSounds[int(e)]; } }
namespace gamestate {
int HoldsScanner() { return scanner; }
int PlayerAnimationState() { return anim; }
bool Valid() { return true; }
bool PlayerHasControl() { return true; }
bool ResponderGlovesSelected() { return true; }
bool HasWeapon() { return true; }
bool HoldsGun() { return !scanner; }
bool StaticObjectAt(uint64_t,const float*) { return false; }   // not the BOARDING booth
uintptr_t CurrentPlayer() { return 1; } unsigned Respawns() { return 0; }
static bool boundsValid=false;
static float base[3]{},bodyHeight=180.f;
bool PlayerBounds(float feet[3],float& top) {
    std::copy_n(base,3,feet);
    top=feet[1]+bodyHeight;
    return boundsValid;
}
uintptr_t CurrentWeapon() { return testWeapon; }
const char* CurrentWeaponType() { return heldType; }
bool HoldsWeaponType(const char* name) { return std::strcmp(name,heldType)==0; }
bool HoldsMutation() { return std::strncmp(heldType,"Mutation",8)==0; }
bool DeathAnimation() { return false; }
}
namespace hazmat {
// Suit and compartment rendering are exercised in scanner_sleeve.cpp.
bool UseScannerSleeve(const D3DMATRIX*) { return false; }
bool UseScannerCover(unsigned,const D3DMATRIX&) { return false; }
static float mountOffset[3]{};
void ScannerMountOffset(float world[3]) { std::copy_n(mountOffset,3,world); }
void RestingWrist(int h,float p[3])
{
    const float wrists[2][3]={{-3.63f,1.22f,-12.78f},{-4.84f,-4.5f,3.64f-kWeaponGripPullback}};
    std::memcpy(p,wrists[h],sizeof wrists[h]);
}
}
namespace wheel { bool Unarmed() { return empty; } }
namespace muzzle {
PairPose pose{};
PairPose ShotgunPose(unsigned long long){return pose;}
unsigned hidden=0;
unsigned EmptyShotgunHands(){ return hidden; }
bool discarding=false;
bool DualRifleDiscarding(){ return discarding; }
unsigned EmptyPairHands(){ return hidden | (discarding ? 1u : 0u); }
}
namespace reload {
static bool racking=false;
bool PinchingSlide(){return racking && gamestate::HoldsWeaponType("Desert Eagle");}
static bool triggerPinch=false;
bool TriggerPinch(){return triggerPinch && PinchingSlide();}
static bool carrying=false;
static D3DMATRIX model{};
static float dimensions[3]{};
bool CarriedMagazine(D3DMATRIX& m,float size[3]) {
    if(!carrying) return false;
    m=model;
    std::memcpy(size,dimensions,sizeof dimensions);
    return true;
}
}
namespace grenade {
bool carrying=false;
bool BlocksMelee() { return carrying; }
bool RightHandCarrying() { return carrying; }
}
#ifndef XR_NO_PROTOTYPES
namespace xr { bool IsMenuMode() { return false; } }
#ifndef FIXTURE_OWN_PULSE
namespace xr { void PulseHand(int,float,float) {} }
#endif
#endif
namespace cull { void SetRequiredTangent(float) {} }
namespace mesh_copy {
const BYTE* Indices(IDirect3DIndexBuffer9*,UINT,UINT) { return nullptr; }
const BYTE* Vertices(IDirect3DVertexBuffer9*,UINT,UINT) { return nullptr; }
}
namespace body {
bool WantsDraws() { return false; }
bool ReplacesSleeves() { return true; }
void OnSkinDraw(const SkinDraw&) {}
}
namespace shotgun {
bool sample=false;
float sampleSurface[3]{};
static D3DMATRIX sampleBody{};
void NoteFrame(const D3DMATRIX& m) { sampleBody=m; std::copy_n(m.m[3],3,sampleSurface); }
bool attached=false;
float travel=0;
bool Supporting() { return attached; }
bool SupportFrame(D3DMATRIX& m) {
    m={}; m._11=m._22=m._33=m._44=1;
    SupportPoint(m.m[3]); return attached;
}
void SupportPoint(float* p) { p[0]=2; p[1]=1; p[2]=44-travel; }
// align: the live pump formula at rest (shotgun.cpp), on the last noted body.
static bool align=false;
void PartShift(Part part,const float* centre,float* shift) {
    std::fill_n(shift,3,0.f);
    if (!align || part!=Part::Pump) return;
    for (int i=0;i<3;++i)
        shift[i]=sampleBody.m[3][i]+3.56f*sampleBody.m[1][i]+47.85f*sampleBody.m[2][i]-centre[i];
}
bool Active() { return sample; }
bool Held() { return gamestate::HoldsWeaponType("Shotgun"); }
}
#ifndef TEST_LIVE_RIFLE
namespace rifle {
bool Held() { return gamestate::HoldsWeaponType("SMP Rifle") || gamestate::HoldsWeaponType("Sniper Rifle"); }
bool latch=false;
bool LeverLatched() { return latch; }
float pinchTarget[3]={4,-4,42};
D3DMATRIX pinchTurn=[] { D3DMATRIX m{}; m._11=m._22=m._33=m._44=1; return m; }();
bool pinchKnucklesUp=false;
bool LeverTarget(float* p,D3DMATRIX* turn,bool* knucklesUp) { std::memcpy(p,pinchTarget,sizeof pinchTarget); if (turn) *turn=pinchTurn; if (knucklesUp) *knucklesUp=pinchKnucklesUp; return latch; }
bool LeverHandShift(float* s) { s[0]=4; s[1]=3; s[2]=-2; return latch; }
bool LeftHandUnderRifle(float) { return false; }
void SupportPoint(float* p) { p[0]=-3.35f; p[1]=-11.f; p[2]=44.5f; }
void NoteUnit(const Unit&) {}
void NoteSupportFrame(const D3DMATRIX&) {}
bool SupportFrame(D3DMATRIX& m) {
    m={}; m._11=m._22=m._33=m._44=1;
    SupportPoint(m.m[3]); return Held();
}
bool UnitTransform(unsigned,int,D3DMATRIX&) { return false; }
}
#endif
}
