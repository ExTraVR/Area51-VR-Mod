#include "shotgun.hpp"
#include "ammo.hpp"
#include "config.hpp"
#include "gamestate.hpp"
#include "hand_items.hpp"
#include "log.hpp"
#include "melee_pose.hpp"
#include "muzzle.hpp"
#include "sight.hpp"
#include "sound.hpp"
#include "stereo.hpp"
#include "xr_session.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace vr::shotgun {
namespace {
constexpr int capacity=6;
constexpr float stroke=11.f, seatTime=.22f;
// v0.1.135 (user: hold the pump about 3 inches closer). The retail pump runs from 33.4
// to 62.3 cm ahead of the grip. The hand sat at its middle, 47.9; at 40.2 the little
// finger still has pump behind it.
constexpr float kGripBack=7.62f;
constexpr float packSize[3]={4.f,9.6f,6.f};

// Only the game consumes inventory. A single press, confirmed by the
// game's shot callback, starts a cycle. Keep it across equipment swaps.
struct Cycle
{
    uintptr_t weapon=0, player=0;
    int loaded=0;
    bool pending=false, release=false;
    bool spent=false; // a fired shell waits in the gun for the door to eject it
};
Cycle cycle;
struct Interaction
{
    bool support=false, back=false, carrying=false, seating=false, open=false;
    float grab=0, travel=0, door=0, elapsed=0;
    D3DMATRIX start{};
};
Interaction hand;
bool active=false, grip=false, trigger=false, button=false;
struct Ejection { D3DMATRIX start{}; float age=1.f; } casing;
D3DMATRIX body{};
int reserve=0;
float pump[3]{},hatch[3]{};
bool measured=false;

D3DMATRIX Compose(const D3DMATRIX& local,const D3DMATRIX& parent)
{
    D3DMATRIX world{};
    for (int i=0;i<4;++i) for(int j=0;j<4;++j) for(int k=0;k<4;++k)
        world.m[i][j]+=local.m[i][k]*parent.m[k][j];
    return world;
}

int RefillCount() { return std::max(0,std::min(capacity,reserve)-cycle.loaded); }

void Point(const D3DMATRIX& frame,const float p[3],float out[3])
{
    for(int i=0;i<3;++i)
        out[i]=frame.m[3][i]+p[0]*frame.m[0][i]+p[1]*frame.m[1][i]+p[2]*frame.m[2][i];
}

bool Near(const float a[3],const float b[3],float radius)
{
    float d2=0;
    for(int i=0;i<3;++i) d2+=(a[i]-b[i])*(a[i]-b[i]);
    return d2<=radius*radius;
}

float Along(const D3DMATRIX& left,const D3DMATRIX& right)
{
    float z=0;
    for(int i=0;i<3;++i) z+=(left.m[3][i]-right.m[3][i])*right.m[2][i];
    return z;
}

bool ReadClip(uintptr_t weapon,int& count,int& total)
{
    __try {
        const auto* b=ammo::PrimaryBlock(weapon);
        if (!ammo::ReadAmount(b,total) || b->perClip<capacity || b->perClip>64) return false;
        count=std::clamp(b->inClip,0,std::min(capacity,total));
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool SetClip(int count)
{
    __try {
        auto* b=ammo::PrimaryBlock(cycle.weapon);
        if (!b || cycle.weapon!=gamestate::CurrentWeapon() || count<0 ||
            count>capacity || count>b->perClip || count>b->amount) return false;
        b->inClip=count;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool Pocket(const D3DMATRIX& left)
{
    D3DMATRIX belt;
    return hand.open && RefillCount()>0 && stereo::GetWaistFrame(true,belt) &&
           Near(left.m[3],belt.m[3],21.f);
}

bool AtPump(const D3DMATRIX& left,const D3DMATRIX& right,float radius)
{
    float centre[3];
    if (!measured) return false;
    Point(right,pump,centre);
    if (Near(left.m[3],centre,radius)) return true;
    float grip[3],at[3];                 // where the hand is drawn, nearer the player
    for (int i=0;i<3;++i) grip[i]=pump[i]-kGripBack*body.m[2][i];
    Point(right,grip,at);
    return Near(left.m[3],at,radius);
}

D3DMATRIX Slot(const D3DMATRIX& right)
{
    D3DMATRIX slot=Compose(body,right);
    Point(right,hatch,slot.m[3]);
    return slot;
}

// Store the approach relative to the tracked item. Turning or moving the
// right controller during seating must carry both the pose and the bundle.
D3DMATRIX RelativePack(const D3DMATRIX& pack,const D3DMATRIX& right)
{
    D3DMATRIX result{};
    result._44=1;
    for(int i=0;i<4;++i) for(int j=0;j<3;++j) for(int k=0;k<3;++k)
        result.m[i][j]+=(pack.m[i][k]-(i==3 ? right.m[3][k] : 0.f))*right.m[j][k];
    return result;
}

float Insertion()
{
    return std::clamp((hand.elapsed/seatTime-.55f)/.45f,0.f,1.f);
}

D3DMATRIX GuidedPack(const D3DMATRIX& right,bool glove)
{
    const auto slot=Slot(right);
    auto goal=slot;
    // Lay the slugs along the opening and feed the three rows inward
    // through its left face. The glove stops at the rim.
    const float outside=packSize[2]*(.5f-(glove ? 0.f : Insertion()));
    for (int k=0;k<3;++k) {
        goal.m[0][k]=slot.m[1][k];
        goal.m[1][k]=slot.m[2][k];
        goal.m[2][k]=slot.m[0][k];
        goal.m[3][k]+=outside*slot.m[0][k];
    }
    D3DMATRIX start{};
    for (int i=0;i<4;++i) for (int j=0;j<4;++j) for (int k=0;k<4;++k)
        start.m[i][j]+=hand.start.m[i][k]*right.m[k][j];
    constexpr float origin[3]={};
    const float u=std::min(1.f,hand.elapsed/(seatTime*.55f));
    return melee::BlendAt(start,goal,origin,u*u*(3.f-2.f*u));
}

void ReleaseSupport()
{
    hand.support=hand.back=false;
    hand.travel=0;
}

void CyclePump(const D3DMATRIX& left,const D3DMATRIX& right)
{
    const float z=Along(left,right);
    if (!cycle.pending || !cycle.loaded) { hand.grab=z; return; }
    hand.travel=std::clamp(hand.grab-z,0.f,stroke);
    if (!hand.back && hand.travel>=stroke-.75f) {
        hand.back=true;
        sound::Play(sound::Effect::PumpBack);
        xr::WeaponPulse(0,.035f);
    }
    if (hand.back && hand.travel<=1.8f) {
        hand.travel=0;
        hand.back=cycle.pending=false;
        sound::Play(sound::Effect::PumpHome);
        xr::WeaponPulse(0,.04f);
        VR_LOG_INFO("Shotgun: cycle complete, %d loaded.",cycle.loaded);
    }
}

void Load(const D3DMATRIX& left,const D3DMATRIX& right,bool edge,float dt)
{
    if (hand.seating) {
        hand.elapsed+=dt;
        if (hand.elapsed<seatTime) return;
        hand.seating=false;
        const int n=std::min(capacity,reserve);
        if (n>cycle.loaded && SetClip(n)) {
            hand.open=false;
            cycle.loaded=n;
            cycle.pending=true;
            sound::Play(sound::Effect::ShotgunSeat);
            xr::WeaponPulse(0,.045f);
            VR_LOG_INFO("Shotgun: seated %d, awaiting pump.",n);
        }
        return;
    }
    if (!grip || !RefillCount()) hand.carrying=false;
    if (edge && Pocket(left)) {
        hand.carrying=true;
        xr::WeaponPulse(0,.025f);
        VR_LOG_INFO("Shotgun: left hand took %d shell(s) from the hip (%d spare).",RefillCount(),reserve);
    } else if (edge && !hand.carrying) {
        D3DMATRIX belt;
        float d=-1.f;
        if (stereo::GetWaistFrame(true,belt)) {
            d=0;
            for (int i=0;i<3;++i) d+=(left.m[3][i]-belt.m[3][i])*(left.m[3][i]-belt.m[3][i]);
            d=std::sqrt(d);
        }
        VR_LOG_INFO("Shotgun: left grip with the door open took nothing (%.0f cm from the left hip, reach 21; "
                    "%d loaded, %d in reserve, %d to refill).",d,cycle.loaded,reserve,RefillCount());
    }
    if (!hand.carrying || !measured || hand.door<.95f) return;
    const auto pack=items::ShellFrame(left,packSize);
    const auto slot=Slot(right);
    const auto pos=RelativePack(pack,slot);
    if (pos._41< -2.f || pos._41>11.f || std::fabs(pos._42)>5.f ||
        std::fabs(pos._43)>8.f) return;
    hand.start=RelativePack(pack,right);
    hand.carrying=false;
    hand.seating=true;
    hand.elapsed=0;
}

} // namespace

bool Held() { return gamestate::HoldsWeaponType("Shotgun"); }
bool Active() { return active; }
void AfterDualDiscard(int remaining)
{
    cycle={gamestate::CurrentWeapon(),gamestate::CurrentPlayer(),remaining,!remaining,true};
    hand={};
    measured=false;
    casing={};
    VR_LOG_INFO("Shotgun: returned to single with %d loaded.",remaining);
}
bool RefillDrawn(uintptr_t weapon)
{
    if (!Held() || weapon!=gamestate::CurrentWeapon()) return false;
    const int n=ammo::FillClip(weapon,capacity);
    if (n<0) return false;
    // Same layout as a fresh pickup: the door shut, nothing waiting on the pump.
    cycle={weapon,gamestate::CurrentPlayer(),n,!n,false};
    hand={};
    measured=false;
    casing={};
    VR_LOG_INFO("Shotgun: drawn from the wheel with %d loaded.",n);
    return true;
}
bool Supporting() { return active && hand.support; }
bool OwnsLeftGrip() { return active && (hand.carrying || hand.seating); }
// v0.1.132 (user: the left hand does strange things): only with shells in the hand.
// An open door alone no longer changes the arm.
bool Loading() { return OwnsLeftGrip(); }
bool BlocksFire() { return active && (!cycle.loaded || cycle.pending || cycle.release || hand.open || hand.door>0); }
int HudLoaded(uintptr_t weapon)
{
    return active && weapon==cycle.weapon && cycle.player==gamestate::CurrentPlayer() ? cycle.loaded : -1;
}
float DoorOpen() { return active ? hand.door : 0; }
float PumpTravel() { return active ? hand.travel : 0; }

bool InReach()
{
    D3DMATRIX left,right;
    return active && Held() && stereo::GetHandLocal(0,&left) && stereo::GetHandLocal(1,&right) &&
           (Supporting() || OwnsLeftGrip() || Pocket(left) || (!hand.open && AtPump(left,right,17.f)));
}

void SupportPoint(float p[3])
{
    // Underside of the retail pump, kGripBack behind the middle of its bounds.
    for (int i=0;i<3;++i)
        p[i]=pump[i]-4.1f*body.m[1][i]-(PumpTravel()+kGripBack)*body.m[2][i];
}

bool SupportFrame(D3DMATRIX& out)
{
    if (!Supporting() || !measured) return false;
    out=body;
    SupportPoint(out.m[3]);
    return true;
}

void NoteFrame(const D3DMATRIX& frame)
{
    if (!active) return;
    for (int i=0;i<4;++i) for (int j=0;j<3;++j)
        if (!std::isfinite(frame.m[i][j])) return;
    for (int i=0;i<3;++i) {
        float length=0;
        for (int j=0;j<3;++j) length+=frame.m[i][j]*frame.m[i][j];
        if (length<.8f || length>1.2f) return;
    }
    // Retail WPN_SHT_BINDPOSE, pump bone 2 and shell_eject bone 3.
    // The root, pump, palm contact and loading opening share this transform.
    constexpr float handle[]={0,3.56f,47.85f}, opening[]={2.75f,7.8f,15.5f};
    body=frame;
    Point(body,handle,pump);
    Point(body,opening,hatch);
    if (!measured) VR_LOG_INFO("Shotgun: tracking the pump centre and left side door from the body.");
    measured=true;
}

void PartShift(Part part,const float centre[3],float shift[3])
{
    std::fill_n(shift,3,0.f);
    if (!measured) return;
    for(int i=0;i<3;++i) {
        if (part==Part::Pump)
            shift[i]=pump[i]-centre[i]-PumpTravel()*body.m[2][i];
        else if (part==Part::Door || part==Part::Latch) {
            const float lift=part==Part::Latch ? 1.55f : .32f;
            shift[i]=lift*std::min(1.f,DoorOpen()*3.f)*body.m[0][i]+
                     14.f*DoorOpen()*body.m[2][i];
        }
    }
}

void Update(const xr::ControllerInput& in,bool gameplay,float dt)
{
    const bool edge=in.grip[0] && !grip;
    grip=in.grip[0];
    const bool press=in.secondary[1] && !button;
    button=in.secondary[1];
    D3DMATRIX right{},left{};
    const auto weapon=gamestate::CurrentWeapon();
    int clipped=0;
    active=gameplay && Held() && GetConfig().manualReload && GetConfig().armsFollowHands &&
           stereo::HandAimActive() && ammo::Active() && muzzle::ManualReloadGuardActive() &&
           stereo::GetHandLocal(1,&right) && ReadClip(weapon,clipped,reserve);
    if (!active) { hand={}; trigger=false; measured=false; casing={}; return; }
    const auto player=gamestate::CurrentPlayer();
    if (cycle.weapon!=weapon || cycle.player!=player) {
        cycle={weapon,player,clipped,!clipped,false};
        hand={};
        measured=false;
        casing={};
        SetClip(clipped);
        VR_LOG_INFO("Shotgun: six-round manual mode, %d loaded, %d total.",clipped,reserve);
    }
    cycle.loaded=std::min(cycle.loaded,reserve);
    dt=std::clamp(dt,0.f,.1f);
    casing.age+=dt;
    if (press && measured && !hand.seating && !stereo::MeleePoseActive()) {
        ReleaseSupport();
        hand.carrying=false;
        hand.open=!hand.open;
        if (hand.open) {
            // Only a fired shell comes out. Opening a full or unfired gun ejects nothing.
            const bool eject=cycle.spent;
            if (eject) casing={Slot(right),0.f};
            cycle.spent=false;
            sound::Play(sound::Effect::PumpBack);
            xr::WeaponPulse(1,.04f);
            VR_LOG_INFO("Shotgun: B opened the left door%s, %d loaded, %d in reserve.",
                        eject ? " and ejected a casing" : "",cycle.loaded,reserve);
        } else VR_LOG_INFO("Shotgun: B closed the left door, %d loaded.",cycle.loaded);
    }
    const float target=hand.open ? 1.f : 0.f;
    hand.door+=std::clamp(target-hand.door,-10.f*dt,16.f*dt);
    if (stereo::MeleePoseActive() || !stereo::GetHandLocal(0,&left)) {
        ReleaseSupport();
        hand.carrying=hand.seating=false;
        return;
    }
    if (!grip || !AtPump(left,right,34.f)) ReleaseSupport();
    // Seating closes the door by itself, so a following B press reopens it.
    // A fresh grip on the pump closes an open door when no shells are in the
    // hand. Otherwise an open door silently blocked every pump.
    if (hand.open && !hand.seating && !hand.carrying && edge && AtPump(left,right,17.f)) {
        hand.open=false;
        VR_LOG_INFO("Shotgun: gripping the pump closed the left door, %d loaded.",cycle.loaded);
    }
    if (hand.open) {
        Load(left,right,edge,dt);
        return;
    }
    if (cycle.loaded && edge && AtPump(left,right,17.f)) {
        hand.support=true;
        hand.grab=Along(left,right);
    }
    if (hand.support) CyclePump(left,right);
}

void NoteTrigger(bool pulled)
{
    if (active && pulled && !trigger && (!cycle.loaded || cycle.pending)) {
        sound::Play(sound::Effect::DryFire);
        cycle.release=true; // Finishing a pump while still squeezed must not fire.
        VR_LOG_INFO("Shotgun: dry click (%s).",
                    !cycle.loaded ? "empty" : hand.open ? "door open, waiting for pump" : "waiting for pump");
        xr::WeaponPulse(1,.018f);
    }
    trigger=active && pulled;
    if (active && !pulled) cycle.release=false;
}

void OnShot(void* weapon,int priority,ammo::Block* block)
{
    if (!active || priority!=0 || reinterpret_cast<uintptr_t>(weapon)!=cycle.weapon ||
        !block || !cycle.loaded || cycle.pending) return;
    --cycle.loaded;
    cycle.pending=cycle.release=cycle.spent=true;
    // Native decrement of the total follows this callback. Its reload guard
    // expects a nonzero clip on the last shot. The VR count remains zero.
    block->inClip=std::max(1,cycle.loaded);
    VR_LOG_INFO("Shotgun: shot confirmed, %d remaining.",cycle.loaded);
}

bool CarriedMagazine(D3DMATRIX& frame,float size[3])
{
    D3DMATRIX left;
    if (!active || (!hand.carrying && !hand.seating) || !stereo::GetHandLocal(0,&left)) return false;
    std::copy_n(packSize,3,size);
    if (hand.seating) {
        D3DMATRIX right;
        if (!grip || !stereo::GetHandLocal(1,&right)) return false;
        frame=GuidedPack(right,true);
        return true;
    }
    frame=items::ShellFrame(left,size);
    return true;
}

namespace {
using Vertex=sight::ItemVertex;
// Six individually shaded game tokens in a compact two-by-three bundle.
const std::vector<Vertex>& Bundle()
{
    static const auto mesh=[] {
        std::vector<Vertex> v;
        for (int n=0;n<capacity;++n) {
            const float x=(n%2 ? 1.f : -1.f), z=(n/2-1)*2.f;
            auto band=[&](float y0,float y1,float radius,DWORD shade,DWORD cap) {
                constexpr int sides=12;
                for (int i=0;i<sides;++i) {
                    const float a=i*6.2831853f/sides, b=(i+1)*6.2831853f/sides;
                    const float light=.72f+.27f*std::cos(a-.6f);
                    const DWORD color=0xff000000u|(DWORD(((shade>>16)&255)*light)<<16)|
                        (DWORD(((shade>>8)&255)*light)<<8)|DWORD((shade&255)*light);
                    auto rim=[&](float angle,float y,DWORD c) -> Vertex {
                        return {x+radius*std::cos(angle),y,z+radius*std::sin(angle),c,0,0};
                    };
                    const auto p=rim(a,y0,color), q=rim(b,y0,color), r=rim(a,y1,color), s=rim(b,y1,color);
                    v.insert(v.end(),{p,q,r,q,s,r});
                    if (cap) {
                        const float y=y0< -4.f ? y0 : y1;
                        v.insert(v.end(),{{x,y,z,cap,0,0},rim(a,y,cap),rim(b,y,cap)});
                    }
                }
            };
            band(-4.8f,-3.6f,.99f,0xffe8b565,0xffa97840);
            band(-3.6f,4.45f,.93f,0xffbb3828,0);
            band(4.45f,4.8f,.91f,0xff882018,0xffa92d21);
        }
        return v;
    }();
    return mesh;
}
}

void Draw(IDirect3DDevice9* device)
{
    if (!active || !measured || stereo::MeleePoseActive()) return;
    D3DMATRIX right{},view,projection,world;
    if (!stereo::GetHandLocal(1,&right) || !stereo::GetEyeFrame(&view,&projection,&world)) return;
    const auto& mesh=Bundle();
    if (hand.door>0) {
        auto slot=Slot(right);
        // Recess in the vacated portion of the original sliding panel.
        for(int i=0;i<3;++i) slot.m[3][i]-=6.8f*(1.f-hand.door)*slot.m[2][i]+.12f*slot.m[0][i];
        const sight::Box hole{slot,{.2f,3.6f,13.6f*hand.door},0x08090a,0x171819};
        sight::DrawBoxes(device,&hole,1);
    }
    if (casing.age>=.035f && casing.age<.8f) {
        // One empty shell. Keep its initial LOCAL transform after release.
        static const auto empty=[] {
            const auto& full=Bundle();
            std::vector<Vertex> v(full.begin(),full.begin()+full.size()/capacity);
            for (auto& p:v) {
                p.x+=1.f; p.z+=2.f;
                if (p.y>4.4f) p.color=0xff201c17;
            }
            return v;
        }();
        const float t=casing.age-.035f, c=std::cos(t*16.f),s=std::sin(t*16.f);
        const auto& a=casing.start;
        auto out=a;
        for(int i=0;i<3;++i) {
            out.m[0][i]=a.m[1][i];
            out.m[1][i]=c*a.m[2][i]+s*a.m[0][i];
            out.m[2][i]=c*a.m[0][i]-s*a.m[2][i];
            out.m[3][i]+=(2.f+135.f*t)*a.m[0][i]+60.f*t*a.m[1][i];
        }
        out._42-=490.f*t*t;
        sight::DrawItem(device,Compose(out,world),nullptr,empty.data(),static_cast<UINT>(empty.size()));
    }
    if (!hand.open || !RefillCount()) return;
    D3DMATRIX pack{};
    float size[3];
    if (hand.seating) pack=GuidedPack(right,false);
    else if (!CarriedMagazine(pack,size) && !stereo::GetWaistFrame(true,pack)) return;
    const auto model=Compose(pack,world);
    const auto count=mesh.size()/capacity*RefillCount();
    if (hand.seating && Insertion()>0.f) {
        // The outer side of the port is the clipping plane in pack space.
        static std::vector<Vertex> visible;
        visible.assign(mesh.begin(),mesh.begin()+count);
        const float plane=packSize[2]*(Insertion()-.5f);
        for (auto& v:visible) v.z=std::max(v.z,plane);
        sight::DrawItem(device,model,nullptr,visible.data(),static_cast<UINT>(count));
    } else sight::DrawItem(device,model,nullptr,mesh.data(),static_cast<UINT>(count));
}
} // namespace vr::shotgun

