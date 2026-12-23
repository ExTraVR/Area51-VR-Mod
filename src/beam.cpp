#include "beam.hpp"
#include "focus.hpp"
#include "gamestate.hpp"
#include "stereo.hpp"
#include "scanner.hpp"
#include "log.hpp"
#include <MinHook.h>
#include <cmath>
#include <cstring>

namespace {
// Retail GetObjectPositionalInfo (WeaponScanner.cpp:478). 004AB756 loads EBX
// from [EBP+14] (start), 004AB7DE loads the endpoint from [EBP+18].
// At 004AB8F2 ESI still holds the candidate (004AB855), bounds +50/+60
// produced its centre at ESP+20. ESP+18/+1C are the original range and cone
// used at 004AB948/997. Intervene BEFORE either vector is calculated.
// The native eligibility, obstruction, best angle, timers and awards remain intact.
constexpr unsigned char aimCode[]={0xD9,0x44,0x24,0x20,0xF3,0x0F,0x10,0x44,0x24,0x24,0xD8,0x23,0xF3,0x0F,0x5C,0x43,4};
// Retail FireWeaponProtected: 004AB3DA..3F6 maps IsTrueLoreObject to
// scanner+738 = 1 (ordinary scannable props = 5). 004AB59D sets EDI to
// scanner+750. 004AB632..64B takes the size from the hit object's world
// bounds in ESI. 004AB674..68E clamps Y to [0.25,5] in metres.
constexpr unsigned char boxType[]={0xFF,0x90,0xF0,0,0,0,0xF7,0xD8,0x1B,0xC0,0x8D,0x4C,0x24,0x20,0x83,0xE0,0xFC,0x51,0x83,0xC0,5,0x56,0x89,0x83,0x38,7,0,0};
constexpr unsigned char boxHandle[]={0x8D,0xBB,0x50,7,0,0};
constexpr unsigned char boxSize[]={0xF3,0x0F,0x10,0x46,0x60,0xF3,0x0F,0x10,0x4E,0x64,0xF3,0x0F,0x10,0x56,0x68,0xF3,0x0F,0x5C,0x46,0x50,0xF3,0x0F,0x5C,0x4E,0x54,0xF3,0x0F,0x5C,0x56,0x58};
constexpr unsigned char boxArgs[]={0x8D,0x4C,0x24,0x44,0x8B,0xD7,0xF3,0x0F,0x11,0x44,0x24,0x44,0xF3,0x0F,0x11,0x4C,0x24,0x48};
constexpr unsigned char boxCode[]={0xF3,0x0F,0x11,0x54,0x24,0x4C,0xE8,0x0D,0xDB,0x10,0};
void* boxOriginal=nullptr;
// DrawScanningLaser at 004AD225 stores the firing bone at ESP+30. Both
// GetLaserHitLocation (004AD268) and GetSamplingLaserHitLocation (004AD306)
// return with ret 0Ch and EndPos at ESP+40. ESP+18 is bHitLoreObject
// (004AD247..259). The two world-space target sweeps must stay untouched.
constexpr unsigned char firstCode[]={0xA1,0x44,0x9A,0x77,0,0x8A,0x15,0x46,0x9A,0x77,0};
constexpr unsigned char secondCode[]={0xA1,0x6C,0x80,0x75,0,0xF3,0x0F,0x10,5,0xBC,0x89,0x73,0};
// UpdateScanEffect: EBX = scanner, 004AD6DD and 004AD6E9 pass the
// matrix at ESP+30 and the emitter position at ESP+10 to the game.
constexpr unsigned char glowCode[]={0x8B,0x74,0x24,0x2C,0x8B,6,0x8D,0x4C,0x24,0x30,0x51,0x8B,0xCE,0xFF,0x50,0x28};
// DoCollisionCheck: only after no object wins, 004ABF2E calls GetPitch.
// At 004ABF34 ST(0) contains pitch. The original comparison against the
// game's self-scan threshold at 007580B0 and the fallback stay intact.
constexpr unsigned char pitchCode[]={0xD9,5,0xB0,0x80,0x75,0,0xD9,0xC9,0xDF,0xF1,0xDD,0xD8,0x72,0x1F};
void *pitchOriginal=nullptr;
void *aimOriginal=nullptr, *firstOriginal=nullptr, *secondOriginal=nullptr, *glowOriginal=nullptr;
unsigned long rays=0, direct=0, faults=0, beams=0;
bool running=false;

bool Matches(const unsigned char* p,const unsigned char* expected,size_t count)
{
    __try { return !std::memcmp(p,expected,count); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Just before the Z store at 004AB6A8, ECX points to the temporary scale
// vector at ESP+44. 005B91C0 copies it into this FX instance. Change only
// the padded height. Neither the object's bounds nor the laser vertices
// nor any other particle instance are written here.
void __cdecl FitScanBox(float* scale,uintptr_t handle,const unsigned char* object)
{
    if (!running || !object || !scale || !vr::stereo::IsActive() ||
        !vr::gamestate::PlayerHasControl() || vr::gamestate::HoldsScanner()!=1) return;
    const uintptr_t weapon=vr::gamestate::CurrentWeapon();
    if (!weapon || handle!=weapon+0x750) return;
    __try {
        if (*reinterpret_cast<const int*>(weapon+0x738)!=1 || scale[1]!=.25f) return;
        // 004AB36C/375 saves the chosen GUID, read at object+8 by 004ABABB/ABE.
        const auto target=*reinterpret_cast<const unsigned long long*>(weapon+0x670);
        if (!target || target!=*reinterpret_cast<const unsigned long long*>(object+8)) return;
        const float height=*reinterpret_cast<const float*>(object+0x64)-*reinterpret_cast<const float*>(object+0x54);
        const float fit=vr::scanner::BoxHeightScale(height,scale[1]);
        if (fit<scale[1]) {
            scale[1]=fit;
            static bool logged=false;
            if (!logged) VR_LOG_INFO("Scanner: fitted the blue box to thin lore (%.1f cm tall, box %.1f cm).",height,fit*100.f);
            logged=true;
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER) { ++faults; }
}

void __cdecl Aim(unsigned char* stack, unsigned char* frame, float* start, unsigned char* candidate)
{
    if (!running || !vr::gamestate::PlayerHasControl() || vr::gamestate::HoldsScanner()!=1) return;
    __try
    {
        float eye[3], axes[3][3];
        if (!vr::stereo::GetHeadWorld(eye,axes)) return;
        float* end=*reinterpret_cast<float**>(frame+0x18);
        const float range=*reinterpret_cast<float*>(stack+0x18);
        const float cone=*reinterpret_cast<float*>(stack+0x1C);
        const auto* centre=reinterpret_cast<const float*>(stack+0x20);
        if (!start || !end || !candidate) return;
        float endpoint[3];
        bool hit = false;
        if (!vr::scanner::SightLine(eye,axes[2],centre,
                reinterpret_cast<const float*>(candidate+0x50),
                reinterpret_cast<const float*>(candidate+0x60),range,cone,endpoint,hit)) return;
        std::memcpy(start,eye,sizeof(eye));
        std::memcpy(end,endpoint,sizeof(endpoint));
        if (!rays++) VR_LOG_INFO("Scanner: native target checks use the headset position and direction.");
        if (hit) ++direct;
    }
    __except(EXCEPTION_EXECUTE_HANDLER) { ++faults; }
}

void Transform(float* point,const D3DMATRIX& t,bool position)
{
    float p[3];
    for (int j=0;j<3;++j)
        p[j]=point[0]*t.m[0][j]+point[1]*t.m[1][j]+point[2]*t.m[2][j]+(position?t.m[3][j]:0.f);
    if (std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]))
        std::memcpy(point,p,sizeof(p));
}

// v0.1.50 (user, Dec 19: a stray beam sometimes shoots off to the right from
// the scanner's animated piece). In the retail code both the lasers
// (DrawScanningLaser) and the emitter effect (UpdateScanEffect) come from the
// eye ray. The effect, though, is aimed at GetProjectileHitLocation, which in
// VR follows the right hand (HandAim). Re-aim the effect along the main laser,
// the last end point DrawScanningLaser used, as the original does.
float g_laserEnd[3]{};
DWORD g_laserEndTick=0;
unsigned long realigned=0, bigTurns=0;

float Length(const float v[3]) { return std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]); }

void AimEffectAlongLaser(float* m,const float pos[3])
{
    float target[3];
    if (!vr::focus::TerminalBeamTarget(target)) {
        if (g_laserEndTick && GetTickCount()-g_laserEndTick<250)
            std::memcpy(target,g_laserEnd,sizeof target);
        else {
            float eye[3], axes[3][3];
            if (!vr::stereo::GetHeadWorld(eye,axes)) return;
            for (int j=0;j<3;++j) target[j]=eye[j]+1000.f*axes[2][j];
        }
    }
    float want[3]={pos[0]-target[0],pos[1]-target[1],pos[2]-target[2]};   // rotation(-pitch, yaw-180): Z points back along the ray
    float have[3]={m[8],m[9],m[10]};
    const float lw=Length(want), lh=Length(have);
    if (!(lw>1.f) || !(lh>1e-4f)) return;
    for (int j=0;j<3;++j) { want[j]/=lw; have[j]/=lh; }
    float axis[3]={have[1]*want[2]-have[2]*want[1],have[2]*want[0]-have[0]*want[2],have[0]*want[1]-have[1]*want[0]};
    const float s=Length(axis), c=have[0]*want[0]+have[1]*want[1]+have[2]*want[2];
    if (s<1e-5f) return;
    for (int j=0;j<3;++j) axis[j]/=s;
    if (c<0.985f) ++bigTurns;   // more than ~10 degrees off the laser
    for (int i=0;i<3;++i) {
        float* r=m+4*i;
        const float d=axis[0]*r[0]+axis[1]*r[1]+axis[2]*r[2];
        const float k[3]={axis[1]*r[2]-axis[2]*r[1],axis[2]*r[0]-axis[0]*r[2],axis[0]*r[1]-axis[1]*r[0]};
        float out[3];
        for (int j=0;j<3;++j) out[j]=r[j]*c+k[j]*s+axis[j]*d*(1.f-c);
        if (std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]))
            std::memcpy(r,out,sizeof out);
    }
    if (!realigned++) VR_LOG_INFO("Scanner: emitter effect aimed along the laser (it followed the right hand's aim).");
}

// v0.1.65 (user: the yellow dots land off to the right instead of where the
// blue light ends, and the scan works the object's right edge, not its centre).
// The dots are DrawLaserFixupBitmap at g_CollisionMgr.m_Collisions[0].Point
// (push 00918B30 at 004AD3A5), the game's own eye-ray hit, never moved to the
// VR laser end. On a lore object both lasers trace the world bbox corners,
// which from the side lands them on its edges; pull them toward its centre.
constexpr uintptr_t kCollision0=0x00918B30;
constexpr float kLorePull=.55f;            // share of the way from a corner to the centre
float g_loreCentre[3]{};
DWORD g_loreTick=0;
unsigned g_loreSamples=0;
unsigned long dotsMoved=0, lorePulled=0;

void PullTowardCentre(float* end,bool sampling)
{
    const DWORD now=GetTickCount();
    if (!g_loreTick || now-g_loreTick>500) g_loreSamples=0;
    g_loreTick=now;
    if (sampling)   // random points on bbox edges: their mean is the centre
    {
        const float rate=g_loreSamples<20 ? 1.f/(g_loreSamples+1) : .05f;
        for (int j=0;j<3;++j) g_loreCentre[j]+=rate*(end[j]-g_loreCentre[j]);
        ++g_loreSamples;
    }
    if (g_loreSamples<4) return;
    for (int j=0;j<3;++j) end[j]+=kLorePull*(g_loreCentre[j]-end[j]);
    if (!lorePulled++) VR_LOG_INFO("Scanner: lore scan lasers pulled toward the object's centre.");
}

// v0.1.134 (user: a stray laser to the right while scanning). On a locked object
// GetLaserHitLocation walks 24 corner steps, each face twice: 48 draws, about half
// a second at 90 Hz. Once m_ScanIndex (scanner+720) reaches 24 it leaves the end
// point on the game's own forward ray (004ACAE1..004ACAEA), which in VR follows the
// right hand. Replay the sweep's own hits until the scan ends. The index stays
// untouched, so the sweep sound does not repeat.
constexpr unsigned char sweepCode[]={0x8B,0x87,0x20,7,0,0,0x83,0xF8,0x18,0x0F,0x83};
constexpr int kSweepSteps=24;
bool sweepKnown=false;
float g_sweep[kSweepSteps][3]{};
unsigned g_sweepSeen=0, g_sweepNext=0;
int g_sweepLast=0;
unsigned long sweepsKept=0;

void KeepSweepOnObject(float* end,uintptr_t scanner)
{
    if (!sweepKnown) return;
    const int index=*reinterpret_cast<const int*>(scanner+0x720);
    const bool finished=index>=kSweepSteps && g_sweepLast>=kSweepSteps;   // the draw that reaches 24 is still a corner
    g_sweepLast=index;
    if (!finished) {
        std::memcpy(g_sweep[g_sweepSeen++%kSweepSteps],end,sizeof g_sweep[0]);
        return;
    }
    if (g_sweepSeen<kSweepSteps) return;
    std::memcpy(end,g_sweep[g_sweepNext++%kSweepSteps],sizeof g_sweep[0]);
    if (!sweepsKept++) VR_LOG_INFO("Scanner: the corner sweep ran out during the scan; the laser keeps sweeping the object (it went to the game's own aim).");
}

void MoveDot(const float before[3],const float after[3])
{
    auto* c=reinterpret_cast<float*>(reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr))+(kCollision0-0x400000));
    for (int k=1;k<=12;++k)
    {
        float* p=c+k;
        if (std::fabs(p[0]-before[0])<.05f && std::fabs(p[1]-before[1])<.05f && std::fabs(p[2]-before[2])<.05f)
        {
            std::memcpy(p,after,12);
            if (!dotsMoved++) VR_LOG_INFO("Scanner: sampling hit dots moved to the drawn laser end (offset %d).",k*4);
            return;
        }
    }
}

void __cdecl AlignScannerEffect(unsigned char* stack,uintptr_t scanner,int pass)
{
    if (!running || !scanner || scanner!=vr::gamestate::CurrentWeapon()) return;
    __try
    {
        D3DMATRIX t, device;
        if (!vr::stereo::GetScannerTransform(&t)) return;
        if (!vr::stereo::GetScannerDeviceTransform(&device)) device=t;
        if (pass==2)
        {
            float* m=reinterpret_cast<float*>(stack+0x30);
            for (int i=0;i<3;++i) Transform(m+4*i,t,false);
            Transform(m+12,device,true);
            Transform(reinterpret_cast<float*>(stack+0x10),device,true);
            AimEffectAlongLaser(m,reinterpret_cast<float*>(stack+0x10));
        }
        else
        {
            if (!pass)
            {
                Transform(reinterpret_cast<float*>(stack+0x30),device,true);   // the nozzle, on the enlarged device
                ++beams;
            }
            float* end=reinterpret_cast<float*>(stack+0x40);
            float before[3];
            std::memcpy(before,end,sizeof before);
            if (!vr::focus::TerminalBeamTarget(end)) {
                if (!*reinterpret_cast<int*>(stack+0x18))
                    Transform(end,t,true);
                else {
                    if (!pass) KeepSweepOnObject(end,scanner);
                    PullTowardCentre(end,pass==1);
                }
            }
            if (pass==1) MoveDot(before,end);
            if (!pass) {
                std::memcpy(g_laserEnd,stack+0x40,sizeof g_laserEnd);
                g_laserEndTick=GetTickCount();
            }
        }
    }
    __except(EXCEPTION_EXECUTE_HANDLER) { ++faults; }
}

// Mid-function callbacks preserve EFLAGS, all GPRs and live x87/SSE state.
// After pushad + pushfd, original ESP is +36, saved ESI +8, EBP +12,
// EBX +20. EBX is callee-saved and holds the stack restore point.
__declspec(naked) void boxHook()
{
    __asm
    {
        pushad
        pushfd
        mov ebx,esp
        sub esp,512
        and esp,-16
        fxsave [esp]
        fninit
        push dword ptr [ebx+8]
        push dword ptr [ebx+24]
        push dword ptr [ebx+28]
        call FitScanBox
        add esp,12
        fxrstor [esp]
        mov esp,ebx
        popfd
        popad
        jmp dword ptr [boxOriginal]
    }
}

__declspec(naked) void aimHook()
{
    __asm
    {
        pushad
        pushfd
        mov ebx,esp
        sub esp,512
        and esp,-16
        fxsave [esp]
        fninit
        push dword ptr [ebx+8]
        push dword ptr [ebx+20]
        push dword ptr [ebx+12]
        lea eax,[ebx+36]
        push eax
        call Aim
        add esp,16
        fxrstor [esp]
        mov esp,ebx
        popfd
        popad
        jmp dword ptr [aimOriginal]
    }
}
bool __cdecl HeadPitch(float* pitch)
{
    float pos[3], axes[3][3];
    return running && vr::gamestate::PlayerHasControl() && vr::gamestate::HoldsScanner()==1 &&
           vr::stereo::GetHeadWorld(pos,axes) && vr::scanner::DownwardPitch(axes[2][1],*pitch);
}

__declspec(naked) void pitchHook()
{
    __asm
    {
        pushad
        pushfd
        mov ebx,esp
        sub esp,516
        and esp,-16
        fxsave [esp]
        fninit
        lea eax,[esp+512]
        push eax
        call HeadPitch
        add esp,4
        fxrstor [esp]
        test al,al
        jz keepOriginal
        fstp st(0)
        fld dword ptr [esp+512]
    keepOriginal:
        mov esp,ebx
        popfd
        popad
        jmp dword ptr [pitchOriginal]
    }
}

__declspec(naked) void firstHook()
{
    __asm
    {
        pushad
        pushfd
        mov ebx,esp
        sub esp,512
        and esp,-16
        fxsave [esp]
        fninit
        push 0
        push dword ptr [ebx+20]
        lea eax,[ebx+36]
        push eax
        call AlignScannerEffect
        add esp,12
        fxrstor [esp]
        mov esp,ebx
        popfd
        popad
        jmp dword ptr [firstOriginal]
    }
}
__declspec(naked) void secondHook()
{
    __asm
    {
        pushad
        pushfd
        mov ebx,esp
        sub esp,512
        and esp,-16
        fxsave [esp]
        fninit
        push 1
        push dword ptr [ebx+20]
        lea eax,[ebx+36]
        push eax
        call AlignScannerEffect
        add esp,12
        fxrstor [esp]
        mov esp,ebx
        popfd
        popad
        jmp dword ptr [secondOriginal]
    }
}
__declspec(naked) void glowHook()
{
    __asm
    {
        pushad
        pushfd
        mov ebx,esp
        sub esp,512
        and esp,-16
        fxsave [esp]
        fninit
        push 2
        push dword ptr [ebx+20]
        lea eax,[ebx+36]
        push eax
        call AlignScannerEffect
        add esp,12
        fxrstor [esp]
        mov esp,ebx
        popfd
        popad
        jmp dword ptr [glowOriginal]
    }
}

struct Site { DWORD rva; const unsigned char* code; size_t size; void (*detour)(); void** original; };
} // namespace

namespace vr::beam {
bool Install()
{
    if (running) return true;
    auto* base=reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    Site sites[]={
        {0xAB8F2,aimCode,sizeof(aimCode),aimHook,&aimOriginal},
        {0xABF34,pitchCode,sizeof(pitchCode),pitchHook,&pitchOriginal},
        {0xAD26D,firstCode,sizeof(firstCode),firstHook,&firstOriginal},
        {0xAD30B,secondCode,sizeof(secondCode),secondHook,&secondOriginal},
        {0xAD6D7,glowCode,sizeof(glowCode),glowHook,&glowOriginal}
    };
    for (const auto& site:sites)
        if (!base || !Matches(base+site.rva,site.code,site.size))
        {
            VR_LOG_WARN("Scanner: retail instructions differ at RVA %lX. Leaving native checks and effects alone.",site.rva);
            return false;
        }
    unsigned created=0;
    for (const auto& site:sites)
    {
        auto* at=base+site.rva;
        MH_STATUS status=MH_CreateHook(at,reinterpret_cast<void*>(site.detour),site.original);
        if (status==MH_OK)
        {
            ++created;
            status=MH_EnableHook(at);
        }
        if (status!=MH_OK)
        {
            VR_LOG_WARN("Scanner: hook installation failed (%s). Restoring native code.",MH_StatusToString(status));
            while (created) MH_RemoveHook(base+sites[--created].rva);
            return false;
        }
    }
    running=true;
    // A different FX build must never disable headset targeting.
    const bool knownBox=Matches(base+0xAB3DA,boxType,sizeof boxType) &&
        Matches(base+0xAB59D,boxHandle,sizeof boxHandle) && Matches(base+0xAB632,boxSize,sizeof boxSize) &&
        Matches(base+0xAB696,boxArgs,sizeof boxArgs) && Matches(base+0xAB6A8,boxCode,sizeof boxCode);
    auto* boxSite=base+0xAB6A8;
    bool fitted=false;
    if (knownBox && MH_CreateHook(boxSite,reinterpret_cast<void*>(boxHook),&boxOriginal)==MH_OK) {
        fitted=MH_EnableHook(boxSite)==MH_OK;
        if (!fitted) MH_RemoveHook(boxSite);
    }
    if (fitted) VR_LOG_INFO("Scanner: verified the original blue box effect. Thin collectibles use a closer fit.");
    else VR_LOG_WARN("Scanner: blue box scale site unavailable. Keeping the original sizes.");
    sweepKnown=Matches(base+0xACAE1,sweepCode,sizeof sweepCode);
    if (!sweepKnown) VR_LOG_WARN("Scanner: corner sweep code differs; a long scan may show a stray laser.");
    VR_LOG_INFO("Scanner: retail targeting and animated emitter verified. Original range, collision and completion checks retained.");
    return true;
}

void LogStats()
{
    if (rays || beams || faults) VR_LOG_INFO("Scanner: %lu native sight checks, %lu direct bounds hits, %lu animated laser frames, %lu faults | "
                                             "emitter effect re-aimed %lu times, %lu of them more than 10 deg off the laser | %lu stray sweep frames kept on the object.",
                                             rays,direct,beams,faults,realigned,bigTurns,sweepsKept);
}
} // namespace vr::beam
