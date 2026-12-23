#include "grenade.hpp"
#include "config.hpp"
#include "gamestate.hpp"
#include "stereo.hpp"
#include "hazmat.hpp"
#include "rifle.hpp"
#include "shotgun.hpp"
#include "wheel.hpp"
#include "log.hpp"
#include <MinHook.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace vr::grenade {
namespace {
bool ready, visible, pressed[2], key;
int held = -1, heldType;
uintptr_t owner;
bool shown[2];
float marker[2][3], orientation[2][3], vertical[2][3];
ULONGLONG blockMeleeUntil, pendingUntil;
struct CarryMotion {
    struct Sample { long long time; float p[3]; };
    Sample samples[8]{};
    int count=0;
    float smoothed[3]{};
    void Add(long long time,const float p[3])
    {
        if (count && samples[count-1].time==time) return; // same predicted pose in both eyes
        if (count && (time<samples[count-1].time || time-samples[count-1].time>150000000))
            *this={};
        if (count) {
            const auto& last=samples[count-1];
            const float dt=float(time-last.time)*1.e-9f;
            const float weight=1.f-std::exp(-dt/.045f);
            for (int i=0;i<3;++i) smoothed[i]+=weight*((p[i]-last.p[i])/dt-smoothed[i]);
        }
        if (count==8) {
            std::memmove(samples,samples+1,7*sizeof(Sample));
            --count;
        }
        samples[count++]={time,{p[0],p[1],p[2]}};
    }
    void Velocity(float out[3]) const
    {
        std::memcpy(out,smoothed,sizeof smoothed);
        if (count<4) return;
        // The median of recent position slopes resists a single noisy
        // grip-release sample. Keep the existing smoothed speed.
        float slopes[3][28],direction[3]{},length2=0,speed2=0;
        int n=0;
        for (int a=0;a<count-1;++a) {
            if (samples[count-1].time-samples[a].time>70000000) continue;
            for (int b=a+1;b<count;++b) {
                const auto span=samples[b].time-samples[a].time;
                if (span<14000000) continue;
                for (int i=0;i<3;++i)
                    slopes[i][n]=(samples[b].p[i]-samples[a].p[i])/(float(span)*1.e-9f);
                ++n;
            }
        }
        if (n<5) return;
        for (int i=0;i<3;++i) {
            std::sort(slopes[i],slopes[i]+n);
            direction[i]=.5f*(slopes[i][n/2]+slopes[i][(n-1)/2]);
            length2+=direction[i]*direction[i];
            speed2+=smoothed[i]*smoothed[i];
        }
        if (length2>.01f) {
            const float scale=std::sqrt(speed2/length2);
            for (int i=0;i<3;++i) out[i]=direction[i]*scale;
        }
    }
} motion;
int pendingType;
volatile LONG heldOverride; // 0, 19 (frag) or 21 (Jumping Bean)
bool typePatched;
alignas(16) float releasePos[4], releaseSpeed[3];
void* original;
SRWLOCK releaseLock = SRWLOCK_INIT;
struct ReleaseGuard
{
    ReleaseGuard() { AcquireSRWLockExclusive(&releaseLock); }
    ~ReleaseGuard() { ReleaseSRWLockExclusive(&releaseLock); }
};
alignas(16) thread_local float spawnPosition[4];

// Retail creates the Jumping Bean before SetupGrenadeThrow (44A532), then
// passes that same object to the projectile initializer at 44A71D. Only tag
// accepted VR throws. Object addresses can be reused while another is flying.
struct PlasmaFlight {
    BYTE* object;
    ULONGLONG id;
    uintptr_t player;
};
PlasmaFlight flights[16]{};
unsigned nextFlight;
bool plasmaReady;
using AdvanceFn = void(__thiscall*)(BYTE*,float);
using ImpactFn = void(__thiscall*)(BYTE*,const BYTE*,void*);
AdvanceFn originalAdvance;
ImpactFn originalImpact;

void TrackPlasma(BYTE* object,uintptr_t player,DWORD base)
{
    // Called under releaseLock. A stationary drop retains all retail rules.
    if (!object || *reinterpret_cast<DWORD*>(object)!=base+0x338388) return;
    for (auto& flight:flights)
        if (flight.object==object) flight={};
    if (releaseSpeed[0]==0.f && releaseSpeed[1]==0.f && releaseSpeed[2]==0.f) return;
    flights[nextFlight++ % ARRAYSIZE(flights)]={object,*reinterpret_cast<ULONGLONG*>(object+8),player};
}

uintptr_t PlasmaPlayer(BYTE* object)
{
    ReleaseGuard guard;
    for (auto& flight:flights) {
        if (flight.object!=object) continue;
        if (flight.id!=*reinterpret_cast<ULONGLONG*>(object+8) ||
            *reinterpret_cast<DWORD*>(object+0x16c)) {
            flight={};
            return 0;
        }
        return flight.player;
    }
    return 0;
}

// Validate the live owner as well as the tagged projectile. The game stores
// the thrower's GUID during initialization at 51F195 and 51F1C0.
float PlasmaDistance(BYTE* object,uintptr_t player,const BYTE* point)
{
    __try {
        if (!player || player!=gamestate::CurrentPlayer() ||
            std::memcmp(object+0xe0,reinterpret_cast<const void*>(player+8),8)) return -1.f;
        const auto* feet=reinterpret_cast<const float*>(player+0x40);
        const auto* hit=reinterpret_cast<const float*>(point);
        const float x=hit[0]-feet[0],z=hit[2]-feet[2];
        const float metres=std::sqrt(x*x+z*z)*.01f;
        return std::isfinite(metres) ? metres : -1.f;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return -1.f; }
}

void __fastcall PlasmaAdvance(BYTE* object,void*,float dt)
{
    const auto player=PlasmaPlayer(object);
    // The alternate campaign flight branch scales horizontal speed to 20%
    // and later redirects the bean. Use the normal game arc for a VR toss.
    auto& mode=*reinterpret_cast<DWORD*>(object+0x248);
    if (player && mode==1 && PlasmaDistance(object,player,object+0x40)>=0.f)
        mode=0;
    originalAdvance(object,dt);
    if (player && *reinterpret_cast<DWORD*>(object+0x16c)) {
        const float distance=PlasmaDistance(object,player,object+0x40);
        VR_LOG_INFO("Grenades: VR plasma burst %.2f m from player.",distance);
    }
}

void __fastcall PlasmaImpact(BYTE* object,void*,const BYTE* collision,void* other)
{
    // OnImpact receives the contact point at +10h. The object's transform
    // still describes the start of the step. Let retail resolve the contact,
    // move to its collision point, check ownership and play the blast once.
    const auto player=PlasmaPlayer(object);
    if (player && collision) {
        const float distance=PlasmaDistance(object,player,collision+0x10);
        if (distance>=GetConfig().plasmaImpactDistance) {
            // 536BC5 increments the count before 64ED7B compares it to
            // this per-object limit. The normal flight path resets it each tick.
            *reinterpret_cast<DWORD*>(object+0x244)=0;
            VR_LOG_INFO("Grenades: VR plasma distant impact %.2f m from player.",distance);
        }
    }
    originalImpact(object,collision,other);
}

// At both retail calls to player::SetupGrenadeThrow, EAX points to the animation
// event position. At entry the caller's velocity (original ESP+20h) is at
// ESP+2Ch after two arguments and the return address. EDI is the player.
float* ConsumeRelease(DWORD* stack, float* event, uintptr_t player)
{
    __try {
        if (!pendingUntil || GetTickCount64() >= pendingUntil || player != owner)
            return event;
        const DWORD base = reinterpret_cast<DWORD>(GetModuleHandleW(nullptr));
        const DWORD ret = stack[0]-base;
        if (!((ret == 0x4a3f0 && pendingType == 19) || (ret == 0x4a6c3 && pendingType == 21)))
            return event;
        std::memcpy(stack+11,releaseSpeed,sizeof(releaseSpeed));
        std::memcpy(spawnPosition,releasePos,sizeof(spawnPosition));
        pendingUntil = 0;
        InterlockedExchange(&heldOverride, 0);
        // Caller ESP+18h plus two arguments and the return address = ESP+24h.
        if (pendingType==21 && plasmaReady)
            TrackPlasma(reinterpret_cast<BYTE*>(stack[9]),player,base);
        VR_LOG_INFO("Grenades: the game accepted the hand release (%s).", pendingType == 21 ? "Jumping Bean" : "frag");
        return spawnPosition;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return event; }
}
float* __cdecl ApplyRelease(DWORD* stack, float* event, uintptr_t player)
{
    ReleaseGuard guard;
    return ConsumeRelease(stack,event,player);
}
__declspec(naked) void ThrowEntry()
{
    __asm {
        pushfd
        pushad
        lea ecx,[esp+36]
        push edi
        push eax
        push ecx
        call ApplyRelease
        add esp,12
        mov [esp+28],eax
        popad
        popfd
        jmp dword ptr [original]
    }
}

// player::OnAdvanceLogic (PlayerObject.cpp:2757-2771) rechooses the grenade
// type every frame before reading input: Jumping Bean first on level 1030,
// after the Jumping Bean lore, or with no frags. That overwrote the pocket
// the hand took. Retail 44568B and 445697 store 15h or 13h to [ebx+2468h].
// Each store becomes a call that keeps the held type while a hand release is
// pending, and otherwise stores the game's own choice.
__declspec(naked) void StoreBean()
{
    __asm {
        pushfd
        push eax
        mov eax,heldOverride
        test eax,eax
        jnz keep
        mov eax,15h
    keep:
        mov [ebx+2468h],eax
        pop eax
        popfd
        ret
    }
}
__declspec(naked) void StoreFrag()
{
    __asm {
        pushfd
        push eax
        mov eax,heldOverride
        test eax,eax
        jnz keep
        mov eax,13h
    keep:
        mov [ebx+2468h],eax
        pop eax
        popfd
        ret
    }
}
void SetOverride(int type) { InterlockedExchange(&heldOverride, typePatched ? type : 0); }
bool PatchTypeChoice(BYTE* base)
{
    // 3B CF 75 04 3B C7 74 0C: bean-first / out-of-frag tests, then the two stores.
    const BYTE grenadeTypeStores[]={0x76,0x14,0x3b,0xcf,0x75,0x04,0x3b,0xc7,0x74,0x0c,
                           0xc7,0x83,0x68,0x24,0,0,0x15,0,0,0,0xeb,0x0a,
                           0xc7,0x83,0x68,0x24,0,0,0x13,0,0,0};
    BYTE* at=base+0x45681;
    __try { if (memcmp(at,grenadeTypeStores,sizeof grenadeTypeStores)) return false; }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
    BYTE patch[22];
    std::memcpy(patch,grenadeTypeStores+10,sizeof patch);
    const auto call=[&](int offset,void* target) {
        BYTE* site=at+10+offset;
        const LONG rel=LONG(reinterpret_cast<BYTE*>(target)-(site+5));
        patch[offset]=0xe8;
        std::memcpy(patch+offset+1,&rel,4);
        std::memset(patch+offset+5,0x90,5);
    };
    call(0,&StoreBean);
    call(12,&StoreFrag);
    DWORD old;
    if (!VirtualProtect(at+10,sizeof patch,PAGE_EXECUTE_READWRITE,&old)) return false;
    std::memcpy(at+10,patch,sizeof patch);
    VirtualProtect(at+10,sizeof patch,old,&old);
    FlushInstructionCache(GetCurrentProcess(),at+10,sizeof patch);
    return true;
}

bool Matches(const BYTE* base)
{
    // Verified in retail A51.exe: event type checks at 44A3A4/44A4F4;
    // event position call sites 44A3E0/44A6B2, velocity pointers 44A412/44A6E1.
    const BYTE entry[]={0x55,0x8b,0xec,0x83,0xe4,0xf0,0x83,0xec,0x44,0x0f,0x57,0xc0};
    const BYTE frag[]={0x8d,0x4c,0x24,0x50,0x51,0x8b,0xf0,0x8d,0x43,0x10,0x57,0xe8,0x90,3,0,0};
    const BYTE bean[]={0x8d,0x8c,0x24,0x20,1,0,0,0x51,0x8d,0x43,0x10,0x57,0xe8,0xbd,0,0,0};
    const BYTE fragVel[]={0x8d,0x44,0x24,0x2c,0x50}, beanVel[]={0x8d,0x54,0x24,0x2c,0x52};
    __try { return !memcmp(base+0x4a780,entry,sizeof entry) && !memcmp(base+0x4a3e0,frag,sizeof frag) &&
        !memcmp(base+0x4a6b2,bean,sizeof bean) && !memcmp(base+0x4a412,fragVel,sizeof fragVel) &&
        !memcmp(base+0x4a6e1,beanVel,sizeof beanVel); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool MatchesPlasma(const BYTE* base)
{
    const BYTE saved[]={0x89,0x44,0x24,0x18,0x0f,0x84,4,2,0,0,0x8b,0x90,0x48,2,0,0};
    const BYTE init[]={0x53,0x56,0x8b,0x74,0x24,0x38,0x8b,0xd0,0xe8,0x48,0x4a,0x0d,0};
    const BYTE advance[]={0x55,0x8b,0xec,0x83,0xe4,0xf0,0x83,0xec,0x64,0x53,0x56,0x8b,0xf1,0x8b,0x86,0x6c,1,0,0};
    const BYTE mode[]={0x83,0xbe,0x48,2,0,0,1,0x8b,0x5d,8,0x75,0x1a};
    const BYTE impact[]={0x55,0x8b,0xec,0x83,0xe4,0xf0,0x83,0xec,0x14,0x53,0x56,0x8b,0xf1,0x8b,0x86,0x48,2,0,0};
    const BYTE point[]={0x8b,0x4d,8,0x8d,0x51,0x10,0x8b,0x32,0x8d,0x87,0x80,1,0,0};
    const BYTE count[]={0xff,0x87,0x78,1,0,0};
    const BYTE limit[]={0x8b,0x8e,0x78,1,0,0,0x3b,0x8e,0x44,2,0,0,0x7f,4};
    __try {
        return !memcmp(base+0x4a532,saved,sizeof saved) && !memcmp(base+0x4a71b,init,sizeof init) &&
            !memcmp(base+0x24e180,advance,sizeof advance) && !memcmp(base+0x24e1aa,mode,sizeof mode) &&
            !memcmp(base+0x24ed30,impact,sizeof impact) && !memcmp(base+0x136b7a,point,sizeof point) &&
            !memcmp(base+0x136bc5,count,sizeof count) && !memcmp(base+0x24ed7b,limit,sizeof limit) &&
            *reinterpret_cast<const BYTE* const*>(base+0x33844c)==base+0x24e180 &&
            *reinterpret_cast<const BYTE* const*>(base+0x3384ac)==base+0x24ed30;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool InstallPlasma(BYTE* base)
{
    auto* advance=base+0x24e180;
    auto* impact=base+0x24ed30;
    if (!MatchesPlasma(base) ||
        MH_CreateHook(advance,&PlasmaAdvance,reinterpret_cast<void**>(&originalAdvance))!=MH_OK) return false;
    if (MH_CreateHook(impact,&PlasmaImpact,reinterpret_cast<void**>(&originalImpact))==MH_OK) {
        if (MH_EnableHook(advance)==MH_OK && MH_EnableHook(impact)==MH_OK) return true;
        MH_RemoveHook(impact);
    }
    MH_RemoveHook(advance);
    return false;
}

void PositionPocket(int slot,const D3DMATRIX& waist)
{
    const float along=shown[0] && shown[1] ? (slot==0 ? 7.5f : -7.5f) : 0.f;
    for (int k=0;k<3;++k) {
        marker[slot][k]=waist.m[3][k]+along*waist.m[2][k];
        orientation[slot][k]=waist.m[2][k];
        vertical[slot][k]=waist.m[1][k];
    }
}

float Distance(const float a[3],const float b[3])
{
    float sum=0;
    for(int i=0;i<3;++i) sum+=(a[i]-b[i])*(a[i]-b[i]);
    return std::sqrt(sum);
}
}
void Install()
{
    auto* base=reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    ready=Matches(base) && MH_CreateHook(base+0x4a780,&ThrowEntry,&original)==MH_OK &&
          MH_EnableHook(base+0x4a780)==MH_OK;
    VR_LOG_INFO("Grenades: %s",ready ? "right waist pickup and glove-relative carry enabled." : "retail throw path unavailable; using the original control.");
    if (ready) {
        typePatched=PatchTypeChoice(base);
        VR_LOG_INFO("Grenades: %s",typePatched ? "a hand throw uses the grenade taken from the pocket."
                                                : "retail grenade type choice not recognised; the game picks the type.");
        if (GetConfig().plasmaImpactDistance>0.f) {
            plasmaReady=InstallPlasma(base);
            VR_LOG_INFO("Grenades: %s",plasmaReady ? "VR plasma distant impacts enabled."
                                                    : "plasma flight path unavailable, keeping retail physics.");
        }
    }
}
bool Active(){return ready;}
bool ReleaseKey(){return key;}
bool BlocksMelee(){return held>=0 || GetTickCount64()<blockMeleeUntil;}
bool RightHandCarrying(){return visible && held==1;}

void Update(xr::ControllerInput& input,bool gameplay)
{
    ReleaseGuard guard;
    const ULONGLONG now=GetTickCount64();
    bool edge[2];
    for(int h=0;h<2;++h){
        edge[h]=input.gripValid[h] && input.grip[h] && !pressed[h];
        if (input.gripValid[h]) pressed[h]=input.grip[h];
    }
    const bool rightOccupied=!wheel::Unarmed() && gamestate::HoldsGun();
    const bool leftOccupied=rightOccupied && gamestate::HoldsWeaponType("Dual Shotguns");
    if (leftOccupied && held==0) held=-1;
    // A stick switch or scripted equip during a carry returns the prop to
    // inventory. Don't hand the same held grip to the weapon wheel.
    static bool waitForRelease=false;
    if (held>=0) blockMeleeUntil=now+250;
    if (held==1 && rightOccupied) {
        held=-1;
        waitForRelease=true;
    }
    waitForRelease=waitForRelease && input.grip[1];
    if (waitForRelease) input.grip[1]=false;
    key=false;
    visible=false;
    uintptr_t player=0;
    bool stock[2]{};
    D3DMATRIX waist;
    if(!ready || !gameplay || !stereo::GetWaistFrame(false,waist,true) || !gamestate::GrenadeStock(player,stock))
    {
        held=-1; pendingUntil=0; SetOverride(0); return;
    }
    if(owner!=player || (held>=0 && !stock[(heldType-19)/2])) {held=-1; pendingUntil=0; SetOverride(0);}
    owner=player;
    if(pendingUntil && now<pendingUntil) return;
    if(pendingUntil) SetOverride(0);
    pendingUntil=0;
    shown[0]=stock[0];
    shown[1]=stock[1];
    for(int slot=0;slot<2;++slot) if(shown[slot]) PositionPocket(slot,waist);
    visible=true;
    for(int h=0;h<2;++h)
    {
        if((h==0 && leftOccupied) || (h==1 && (rightOccupied || waitForRelease))) continue;
        if(held>=0 && held!=h) continue;
        float hand[3],dir[3],up[3];
        if(!input.handValid[h] || !stereo::GetHandWorld(h,hand,dir,up,true) || !std::isfinite(Distance(hand,waist.m[3])))
        {
            if(held==h){held=-1; return;}
            continue;
        }
        float tracked[3];
        std::memcpy(tracked,hand,sizeof tracked);
        float heel[3],axis[3];
        if (!stereo::GetGrenadePalm(h,hand,dir,up) && stereo::GetGloveWrist(h,heel,axis) && Distance(tracked,heel)<25.f)
            for (int i=0;i<3;++i) hand[i]=heel[i]+8.f*axis[i]-1.5f*up[i];
        if(held<0)
        {
            if(!edge[h] || (h==0 && (shotgun::InReach() || rifle::LeverInReach() || rifle::LeverLatched() ||
                                     rifle::MagazineInReach() || rifle::LeftHandUnderRifle(0.f) ||
                                     (gamestate::HoldsWeaponType("BBG") && stereo::LeftHandAtGunGrip())))) continue;
            int best=-1; float radius=13.f;
            for(int slot=0;slot<2;++slot) {
                const float distance=std::min(Distance(hand,marker[slot]),Distance(tracked,marker[slot]));
                if(stock[slot] && distance<radius){best=slot; radius=distance;}
            }
            if(best<0) continue;
            held=h; heldType=19+2*best; motion={};
            xr::WeaponPulse(h, .06f);
            VR_LOG_INFO("Grenades: right-waist pickup with the %s hand (%s pocket).",h?"right":"left",best?"Jumping Bean":"frag");
        }
        const int slot=(heldType-19)/2;
        std::memcpy(marker[slot],hand,sizeof hand);
        std::memcpy(orientation[slot],dir,sizeof dir);
        std::memcpy(vertical[slot],up,sizeof up);
        motion.Add(input.poseTimeNs,input.handPosition[h]);
        const bool released=input.gripValid[h] && !input.grip[h];
        input.grip[h]=false;
        blockMeleeUntil=now+250;
        if(h==1) input.trigger[1]=false;
        if(released)
        {
            xr::WeaponPulse(h, .035f);
            float local[3],speed[3];
            motion.Velocity(local);
            stereo::TrackingVelocityToWorld(local,speed);
            const float zero[3]={};
            const float magnitude=Distance(speed,zero);
            constexpr float throwStrength=.85f;
            const float gain=magnitude<30.f ? 0.f : throwStrength*1.5f*std::min(1.5f,900.f/magnitude);
            // Keep the Jumping Bean's vertical motion and drop threshold unchanged.
            const float typeScale=heldType==21 ? GetConfig().plasmaThrowScale : 1.f;
            const float rangeScale=heldType==21 ? GetConfig().plasmaRangeScale : 1.f;
            for(int i=0;i<3;++i) {
                releasePos[i]=hand[i];
                releaseSpeed[i]=speed[i]*gain*typeScale*(i==1 ? 1.f : 1.2f*rangeScale);
            }
            if(gamestate::SelectGrenade(player,heldType)){pendingType=heldType;pendingUntil=now+1500;key=true;SetOverride(heldType);}visible=false;held=-1;
            VR_LOG_INFO("Grenades: %s from the %s hand at %.0f cm/s.",gain?"toss":"drop",h?"right":"left",Distance(releaseSpeed,zero));
        }
        break;
    }
}
void Draw(IDirect3DDevice9* device)
{
    if(!visible) return;
    for(int slot=0;slot<2;++slot)
        if(shown[slot])
        {
            // Re-evaluate after this eye's actual glove draw, so turning or
            // walking between input and rendering does not move the prop off the palm.
            if (held>=0 && slot==(heldType-19)/2)
                stereo::GetGrenadePalm(held,marker[slot],orientation[slot],vertical[slot],true);
            else
            {
                D3DMATRIX waist;
                if (stereo::GetWaistFrame(false,waist,true)) PositionPocket(slot,waist);
            }
            hazmat::DrawGrenade(device,slot,marker[slot],orientation[slot],vertical[slot]);
        }
}
}
