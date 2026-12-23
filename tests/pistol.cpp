// Simulated tracking, ammo and audio sink for the existing pistol path.
#include "../src/reload.cpp"
#include <cassert>
#include <vector>

static D3DMATRIX left;
static uintptr_t currentWeapon;
static std::vector<D3DMATRIX> drawn;
static std::vector<vr::sound::Effect> sounds;
namespace vr {
namespace sight {
void DrawItem(IDirect3DDevice9*,const D3DMATRIX& world,IDirect3DTexture9*,const ItemVertex* vertices,UINT count)
{
    assert(vertices && count>0);
    drawn.push_back(world);
}
}
void LogWrite(LogLevel,const char*,...) {}
const Config& GetConfig(){static Config c;return c;}
namespace sound { void Play(Effect e){sounds.push_back(e);} }
namespace xr { void PulseHand(int,float,float){} }
namespace gamestate {
bool Valid(){return true;}
bool HoldsWeaponType(const char* type){return !std::strcmp(type,"Desert Eagle");}
int HoldsScanner(){return 0;}
uintptr_t CurrentPlayer(){return 0;} unsigned Respawns() { return 0; }
bool HoldsMutation(){return false;}
bool PlayerHasControl(){return true;}
uintptr_t CurrentWeapon(){return currentWeapon;}
}
namespace ammo {
bool Active(){return true;}
bool ReadAmount(const Block*,int& n){n=24;return true;}
int FillClip(uintptr_t,int){return -1;}
}
namespace shotgun {
void Update(const xr::ControllerInput&,bool,float){}
bool Held(){return false;}
void NoteTrigger(bool){}
bool BlocksFire(){return false;}
void OnShot(void*,int,ammo::Block*){}
bool CarriedMagazine(D3DMATRIX&,float*){return false;}
bool RefillDrawn(uintptr_t){return false;}
}
namespace wheel { bool Unarmed(){return false;} }
namespace rifle {
bool RefillDrawn(uintptr_t){return false;}
void LogStats(){}
void Update(const xr::ControllerInput&,bool,float){}
bool Held(){return false;}
void NoteTrigger(bool){}
bool BlocksFire(){return false;}
void OnGameShot(void*,int,ammo::Block*){}
bool CarriedMagazine(D3DMATRIX&,float*){return false;}
}
namespace muzzle {
bool RefillLoaded(uintptr_t){return false;}
void OnDualShot(void*,void*){}
int LastDualHand(){return 1;}
}
namespace grenade { bool BlocksMelee(){return false;} }
namespace stereo {
bool MeleePoseActive(){return false;}
bool SlideKnown(){return false;}
bool HandAimActive(){return true;}
bool GetHandLocal(int h,D3DMATRIX* m){*m=h ? reload::Identity() : left;return true;}
bool GetHeadLocal(float*,float&){return false;}
bool GetWaistFrame(bool,D3DMATRIX& m,bool){m=reload::Identity();m._42=-60;return true;}
bool GetGunGeometry(GunGeometry&){return false;}
bool GetEyeFrame(D3DMATRIX*,D3DMATRIX*,D3DMATRIX*){return false;}
void SetSlideBack(float){}
bool NoteSupportShot(){return false;}
}
}
int main()
{
    using namespace vr;
    using namespace vr::reload;
    using E=sound::Effect;
    xr::ControllerInput in{};
    ammo::Block block{24,50,8,7};
    currentWeapon=reinterpret_cast<uintptr_t>(&block);
    auto tick=[&]{g_last.QuadPart=0;Update(in,true);};
    left=Identity();left._42=-60;
    g_rounds.chambered=false;
    g_rounds.capacity=8;
    in.secondary[1]=true;tick();tick();
    assert(g_state==State::Ejecting && sounds.size()==2 && sounds[0]==E::MagazineEject && sounds[1]==E::SlideBack);
    assert(g_rounds.locked && g_slideTravel==kSlideTravel && g_nextCasing==1 && g_casings[0].age==0.f);
    in.secondary[1]=false;g_stateTime=kEjectSeconds;tick();
    left._22=left._33=-1; // inverted and facing back at the belt
    in.grip[0]=true;tick();
    assert(g_held && sounds.size()==2);
    D3DMATRIX model;
    float size[3];
    assert(CarriedMagazine(model,size));
    // The Desert Eagle clip now stands out of the palm. Undo its fixed pose
    // to verify that the inverted belt grab still corrects the grip axes.
    const auto grip=Multiply(InverseRigid(items::PistolClipInMag()),model);
    assert(grip._11>.999f && grip._22>.999f && grip._33>.999f);
    const auto offset=InverseRigid(MagInHand(Identity()));
    left=Multiply(offset,MagInGun(Identity(),kMagSize[1]+1));tick();
    assert(g_guided);
    left=Multiply(offset,MagInGun(Identity(),2));tick();
    assert(g_state==State::Inserting);
    in.grip[0]=false;g_stateTime=kSeatSeconds-.03f;tick();assert(sounds.size()==2);
    g_stateTime=kSeatSeconds-.01f;tick();assert(sounds.size()==3 && sounds.back()==E::MagazineInsert);
    g_stateTime=kSeatSeconds;tick();
    assert(g_rounds.magazine==8 && !g_rounds.chambered && sounds.size()==3);
    NoteTrigger(true);NoteTrigger(true);NoteTrigger(false);
    assert(sounds.size()==4 && sounds.back()==E::DryFire);
    left=Identity();left._42=6;left._43=-7;in.trigger[0]=true;tick();
    // The trigger pinches the rear and owns the pull; the grip can't take over.
    assert(TriggerPinch() && PinchingSlide() && g_racking && sounds.size()==4);
    left._43-=1.f;tick();assert(std::fabs(g_slideTravel-kSlideTravel-1.f)<.01f); // locked open: one more cm back
    in.grip[0]=true;tick();assert(TriggerPinch());
    in.trigger[0]=false;tick();
    assert(!PinchingSlide() && !g_rounds.chambered && sounds.size()==4);
    UpdateSlide(&left,Identity(),false,false,.1f);assert(g_slideTravel==kSlideTravel); // eases back to the stop
    // With the grip already squeezed the trigger does nothing.
    left._43=-7;in.trigger[0]=true;tick();assert(!PinchingSlide());
    in.trigger[0]=in.grip[0]=false;tick();
    in.grip[0]=true;tick();
    assert(PinchingSlide() && !TriggerPinch() && g_racking && sounds.size()==4);
    in.trigger[0]=true;tick();in.trigger[0]=false;tick();assert(PinchingSlide() && !TriggerPinch());
    left._41=35;tick();assert(PinchingSlide() && g_slideTravel==kSlideTravel);
    left._43-=1.5f;tick();assert(PinchingSlide() && g_slideTravel>kSlideTravel && sounds.size()==4);
    left._43-=.4f;tick();assert(PinchingSlide() && g_slideTravel==kSlideTravel+kPistolOvertravel &&
                              sounds.size()==5 && sounds.back()==E::SlideBack);
    left._41=0;
    in.grip[0]=false;tick();
    assert(!PinchingSlide() && sounds.size()==6 && sounds.back()==E::SlideForward);
    assert(BlocksFire());
    D3DMATRIX right=Identity();
    UpdateSlide(&left,right,false,false,.02f);
    assert(g_slideTravel>0.f && g_slideTravel<kSlideTravel+kPistolOvertravel);
    UpdateSlide(&left,right,false,false,.1f);
    assert(g_rounds.chambered && g_rounds.magazine==7 && !BlocksFire());
    NoteTrigger(true);OnGameShot(&block,0,&block);
    assert(g_rounds.chambered && g_rounds.magazine==6 && block.inClip==7 && g_reserve==23);
    NoteTrigger(false);
    left._42=-60;in.grip[0]=true;tick();
    left._42=6;left._43=-2;tick();
    assert(!PinchingSlide()); // must squeeze in reach
    in.grip[0]=false;tick();in.grip[0]=true;tick();
    assert(PinchingSlide());
    left._43-=1;tick();in.grip[0]=false;tick();
    assert(!PinchingSlide() && sounds.size()==6 && g_rounds.chambered);
    g_rounds.locked=true;g_rounds.chambered=false;
    g_slideTravel=kSlideTravel;left._43=-7;in.grip[0]=true;tick();
    assert(PinchingSlide());left._43-=.5f;tick();
    in.grip[0]=false;tick();
    assert(!PinchingSlide() && sounds.size()==6 && !g_rounds.chambered && g_rounds.locked);
    // A full trigger rack chambers a round with the same sounds as the grip.
    left._43=-7;in.trigger[0]=true;tick();assert(TriggerPinch());
    left._43-=3.f;tick();assert(sounds.size()==7 && sounds.back()==E::SlideBack);
    in.trigger[0]=false;tick();
    assert(!PinchingSlide() && sounds.size()==8 && sounds.back()==E::SlideForward);
    UpdateSlide(&left,right,false,false,.2f);
    assert(g_rounds.chambered && g_rounds.magazine==5 && !BlocksFire());
    left._42=-60;in.trigger[0]=true;tick();assert(!PinchingSlide());   // out of reach
    in.trigger[0]=false;tick();
    assert(g_nextCasing==1); // regular shot and grip motion spawn nothing
    g_casings={};
    g_nextCasing=0;
    g_rounds.locked=false;g_rounds.chambered=true;g_rounds.magazine=0;
    g_slideTravel=0;left._42=-60;
    NoteTrigger(true);block.inClip=0;OnGameShot(&block,0,&block);
    assert(g_rounds.locked && !g_rounds.chambered && g_nextCasing==0);
    in.secondary[1]=true;tick();tick();
    assert(g_nextCasing==2 && g_casings[0].lastShot && !g_casings[1].lastShot);
    assert(g_slideTravel==kSlideTravel && g_state==State::Ejecting);
    for (auto& effect:g_casings) {
        effect.age+=.1f;
        DrawPistolCasing(nullptr,Identity(),effect);
    }
    assert(drawn.size()==2 && drawn[0]._41<drawn[1]._41);
    for (auto& effect:g_casings) {
        effect.age+=kCasingLifetime;
        DrawPistolCasing(nullptr,Identity(),effect);
    }
    assert(drawn.size()==2);
    in.secondary[1]=false;g_state=State::InGun;g_synced=false;
    g_rounds.locked=false;g_slideTravel=0;block.inClip=0;
    OnGameShot(&block,0,&block);tick();
    assert(g_nextCasing==3 && g_casings[2].lastShot && g_slideTravel==kSlideTravel);
    OnGameShot(&block,0,&block);tick();tick();
    assert(g_nextCasing==3); // empty callback or locked slide cannot repeat the event
    in.secondary[1]=true;tick();tick();
    assert(g_nextCasing==4 && !g_casings[3].lastShot);
    g_state=State::InGun;g_synced=false;block.inClip=0;
    OnGameShot(&block,0,&block);
    currentWeapon=0;tick();
    currentWeapon=reinterpret_cast<uintptr_t>(&block);tick();
    assert(g_nextCasing==4);
    std::puts("PASS: pistol pickup, final shot and B casings, overlapping effects, grip pinch, slide return and ammo.");
}
