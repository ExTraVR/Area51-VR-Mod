#include "../src/mutant_teleport.hpp"
#include "../src/mutant_impact.hpp"
#include "../src/pair_time.hpp"
#include "../src/mutant_spit.hpp"
#include "../src/platforming.hpp"
#include "../src/mission_focus.hpp"
#include "../src/log.hpp"
#include <windows.h>
#include <cassert>
#include <cstdio>
#include <fstream>
#include <vector>

namespace vr {
alignas(16) float record[0x2600/4]{};
struct D3DMATRIX {};
void LogWrite(LogLevel,const char*,...) {}
int g_eye=0;
struct TestConfig { float mutantLunge=304.8f; bool lockWorld=false; };
TestConfig GetConfig(){ return {}; }
namespace spotlight { void SwitchOn() {} void LogState(const char*) {} }
namespace xr { int DisplayTimeNs() {return 1;} }
namespace mutant_vision { int flashes=0; void NoteDash(int) { ++flashes; } }
namespace wheel { bool IsOpen(){return false;} bool Unarmed(){return false;} }
namespace stereo {
bool IsActive(){return true;}
int dashSteps=0;
bool snapped=false;
void NoteMutantDashStep(bool teleport) { ++dashSteps; snapped=teleport; } void NoteJumpLaunched(float) {}
int gateTurns=0;
bool FaceCheckpoint(float yaw) {
    assert(std::fabs(yaw-std::atan2(20.f,159.f))<.0001f);
    ++gateTurns;
    return true;
}
bool MutantHeadAim(){return true;}
bool GetLaser(D3DMATRIX*,D3DMATRIX*,float*,float*){return false;}
bool GetHeadWorld(float* head,float axes[3][3]) {
    head[0]=head[2]=axes[2][0]=axes[2][1]=0;
    head[1]=165; axes[2][2]=1;
    return true;
}
}
namespace gamestate {
uintptr_t CurrentPlayer() { return reinterpret_cast<uintptr_t>(record); }
bool PlayerHasControl() { return true; }
bool gateStage=false,gateWaypoint=false;
bool StaticObjectAt(uint64_t guid,const float*) {
    if (guid==0xF2A1957400010001ull) return gateStage;
    if (guid==0xAE5A85DD1381A400ull) return gateWaypoint;
    return false;
}
bool HoldsMutation() { return true; }
uintptr_t CurrentWeapon(){return 22;}
bool HasDemutationChamber(){return false;}
uintptr_t actorAddress=0;
uint64_t actorId=0;
bool clearSight=true;
bool WideMutantTarget(uintptr_t player,const float* eye,const float* ray,bool allow,dash::Target& t) {
    t=dash::Pick(player,actorAddress,eye,ray,[](uintptr_t){return true;},
        [](const dash::Target&){return clearSight;},allow);
    return t.id!=0;
}
uintptr_t FindObjectByGuid(uint64_t id) { return id==actorId ? actorAddress : 0; }
bool DashHostile(uintptr_t,uintptr_t) { return true; }
#define VR_LOG_WARN(...) assert(false)
#include "../build/dash-target.inl"
#undef VR_LOG_WARN
}
#include "../build/impact-bridge.inl"
// The film lock holds the world for the right eye and gives its time to the next left eye.
struct FilmLockCheck { FilmLockCheck() {
    g_lockWorldOn=kLockFilm;
    float left=.005f,right=.005f,next=.005f;
    g_eye=0; PairTimeStep(&left);
    g_eye=1; PairTimeStep(&right);
    g_eye=0; PairTimeStep(&next);
    assert(left==.005f && right==pair_time::kFilmStep && std::fabs(next-.0098f)<1e-6f && g_filmSteps==1);
    g_lockWorldOn=0; g_pairClock={}; g_filmSteps=0;
} } filmLockCheck;
void __declspec(naked) FinishTimeStep() { __asm ret }
float TickGame(float nativeScale) {
    float scaled;
    __asm {
        movss xmm0,nativeScale
        call ImpactTimeStep
        movss scaled,xmm0
    }
    return scaled;
}
// Keep the real x86 calling conventions. Replace only the game's collision
// manager and teleport routine. The movement bridge must also rebase the
// goal that would otherwise sweep the player back to the old position.
namespace fixture {
alignas(16) unsigned char manager[0x1010]{};
uintptr_t table[0x1C0/4+1]{};
const dash::Position* finish;
uintptr_t receiver;
int calls=0,casts=0,blocked=0;
bool noFloor=false,ignoreMove=false;
float normal=1;
void __stdcall Setup(uint64_t guid,const dash::Position* start,float radius,float height)
{
    assert(receiver==reinterpret_cast<uintptr_t>(manager));
    assert(guid==0x1122334455667788ull && radius==30.f);
    assert(!(reinterpret_cast<uintptr_t>(start)%16) && !(reinterpret_cast<uintptr_t>(finish)%16));
    assert(start->w==1 && finish->w==1);
    ++casts;
    int count=0;
    if (height==180.f) {
        assert(start->x==finish->x && start->z==finish->z && start->y-finish->y==90.f);
        const float floor=start->y-41.f;
        std::memcpy(manager+0x14,&floor,4);
        std::memcpy(manager+0x44,&normal,4);
        count=noFloor ? 0 : 1;
    } else {
        assert(height==155.f);
        const float x=start->x-finish->x,z=start->z-finish->z;
        assert(std::fabs(std::sqrt(x*x+z*z)-110.f)<.01f);
        if (blocked>0) { --blocked; count=1; }
    }
    std::memcpy(manager+0x1000,&count,4);
}
void __declspec(naked) Cylinder() {
    __asm {
        mov receiver,esi
        mov finish,eax
        jmp Setup
    }
}
void __fastcall Check(void* mgr,uintptr_t,int type,int mask,int exclude) {
    assert(mgr==manager && type==-1 && mask==0x800000 && exclude==0x10800);
}
void __fastcall Move(uintptr_t who,uintptr_t,const dash::Position* dest,int blend,int effect) {
    assert(who==gamestate::CurrentPlayer() && !blend && !effect && dest->w==1.f);
    ++calls;
    if (ignoreMove) return;
    std::memcpy(record+0x25F0/4,dest,16);
    std::memcpy(record+0x40/4,dest,16);
}
}
const dash::NativeTeleport kTeleport{
    reinterpret_cast<uintptr_t>(fixture::table),reinterpret_cast<uintptr_t>(&fixture::Move),
    reinterpret_cast<uintptr_t>(fixture::manager),reinterpret_cast<uintptr_t>(&fixture::Cylinder),
    reinterpret_cast<uintptr_t>(&fixture::Check)};
#define VR_LOG_INFO(...) ((void)0)
namespace comfort { inline float SpeedScale() { return 1.f; } }   // PlayerSpeed 3: the game's own step
#include "../build/dash-bridge.inl"
#undef VR_LOG_INFO
void __declspec(naked) NativePath() { __asm ret }
void __declspec(naked) AssistedPath() { __asm ret }
void CheckContact(bool expectAssist)
{
    uintptr_t result,actor,owner,cache;
    __asm {
        push ebx
        push edi
        sub esp,32
        mov dword ptr [esp+12],77
        lea ebx,record
        mov edi,22
        mov eax,33
        call FeedingContact
        mov result,eax
        mov actor,edi
        mov owner,ebx
        mov eax,[esp+12]
        mov cache,eax
        add esp,32
        pop edi
        pop ebx
    }
    assert(owner==gamestate::CurrentPlayer());
    if (expectAssist) assert(result==22 && actor==gamestate::actorAddress && cache==0);
    else assert(result==33 && actor==22 && cache==77);
}
void __declspec(naked) ReturnToTest()
{
    // Simulate the trampoline's call followed by Advance's ret 8.
    __asm {
        add esp,8
        ret
    }
}
void Invoke(float* goal,float dt)
{
    __asm {
        push esi
        lea esi,record
        mov eax,goal
        lea ecx,[esi+2580h]
        push offset done
        push 0
        push dt
        jmp DashAdvance
    done:
        pop esi
    }
}
}

int main()
{
    SetErrorMode(SEM_NOGPFAULTERRORBOX);
    _set_error_mode(_OUT_TO_STDERR);
    setvbuf(stdout,nullptr,_IONBF,0);
    using namespace vr;
    std::ifstream file("../Area 51 Game/AREA-51/A51.exe",std::ios::binary);
    std::vector<unsigned char> image(0x37E000);
    assert(file.read(reinterpret_cast<char*>(image.data()),image.size()));
    assert(dash::Retail(image.data()));
    assert(dash::TeleportLayout(image.data()));
    for (unsigned i:{0x410FD,0x30DAC0,0x30DC60,0x4E5C0,0x4E5E4,0x4E60A,0xF84C0,
                     0x4E774,0x11B762,0x1066C0,0x11B7AF,0x1059C0,0x11B804,0x11AD84}) {
        image[i]^=1; assert(!dash::TeleportLayout(image.data())); image[i]^=1;
    }
    assert(dash::TargetLayout(image.data()) && impact::Retail(image.data()));
    assert(dash::AssistLayout(image.data()) && dash::ContactLayout(image.data()));
    assert(spit::Retail(image.data()));
    for (unsigned i:{0x8CD0C,0x37DA40,0xF583A,0xF58FE,0xF5917,0xF5931,0x1356DF,0x1357A2}) {
        image[i]^=1; assert(!spit::Retail(image.data())); image[i]^=1;
    }
    for (unsigned i:{0xFD494,0xFD4B4,0xFD53A,0xB67B0,0xFDF8F,0x106FC0,0x1059C0}) {
        image[i]^=1; assert(!dash::AssistLayout(image.data())); image[i]^=1;
    }
    for (unsigned i:{0x8D351,0x8D477,0x8D5CC,0x8CCA0,0x8D709,0x22A484,0x286639}) {
        image[i]^=1; assert(!dash::ContactLayout(image.data())); image[i]^=1;
    }
    for (unsigned i:{0x18D106,0xFCD60,0xFDFA2,0xFDFD8,0x1199F4,0x11A9C3,0x11AC97}) {
        image[i]^=1; assert(!dash::TargetLayout(image.data())); image[i]^=1;
    }
    image[impact::kStepOffset]^=1; assert(!impact::Retail(image.data()));
    image[impact::kStepOffset]^=1;
    for (unsigned i:{0x4794E,0x119F10}) {
        image[i]^=1; assert(!dash::Retail(image.data())); image[i]^=1;
    }
    puts("Retail bytes matched.");
    {
        const auto player=gamestate::CurrentPlayer();
        const float gate[]={5862,-6094,8826};
        const float walkway[]={5855,-6095,8715};
        auto tick=[&](const float* feet,DWORD ms) {
            UpdateGateArrival(player,player+0x2580,feet,ms);
        };
        tick(gate,0);
        gamestate::gateStage=gamestate::gateWaypoint=true;
        tick(walkway,750);
        tick(gate,1300);
        assert(stereo::gateTurns==0);
        gamestate::gateWaypoint=false;
        tick(gate,1400);
        tick(gate,1450);
        assert(stereo::gateTurns==1);
        gamestate::gateStage=false;
        g_footing={};
        puts("CAVES facing applied once on the final move only.");
    }
    g_gameTimeStep=reinterpret_cast<void*>(&FinishTimeStep);
    auto& timer=impact::window;
    assert(TickGame(.65f)==.65f);
    timer.Update(1000,1,2,false);
    assert(!timer.Active(1000));
    timer.Update(1000,1,2,true);
    assert(timer.Active(1000) && timer.Active(1249) && !timer.Active(1250));
    assert(timer.SwipeMs(600,1000)==400 && timer.SwipeMs(600,1250)==450);
    assert(timer.SwipeMs(600,1251)==451 && timer.SwipeMs(600,2000)==1200);
    assert(timer.SwipeMs(1150,1350)==120 && timer.SwipeMs(1600,1700)==100);
    timer.Update(1100,0,0,false); assert(!timer.Active(1100));
    timer.Update(1200,1,2,true); timer.Update(1250,1,3,false); assert(!timer.Active(1250));
    timer.Update(0xFFFFFF80u,1,2,true); assert(timer.Active(121) && !timer.Active(122));
    timer.Update(GetTickCount(),1,2,true);
    assert(std::fabs(TickGame(.65f)-.13f)<1.e-5f);
    timer.start-=250;
    assert(TickGame(.65f)==.65f);
    puts("Real-time impact clock, native multiplier, menu, item switch, rollover and claw timing passed.");
    g_advance=reinterpret_cast<void*>(&ReturnToTest);
    float goal[]={2,15,3,1};
    unsigned enabled=1;
    auto* physics=reinterpret_cast<unsigned char*>(record)+0x2580;
    std::memcpy(physics+0x4C,&enabled,4);
    Invoke(goal,.01f);
    assert(goal[0]==2 && goal[2]==3 && stereo::dashSteps==0);
    assert(g_dash.Begin(gamestate::CurrentPlayer(),0,1,304.8f,false,GetTickCount()));
    Invoke(goal,.01f);
    assert(goal[0]==0 && goal[1]==15 && goal[2]==61 && goal[3]==1 && stereo::dashSteps==1 && !stereo::snapped);
    puts("Retail call and x86 movement bridge verified.");
    std::memcpy(physics+0x30,&enabled,4);
    goal[2]=7;
    Invoke(goal,.01f);
    assert(!g_dash.player && !std::strcmp(g_dash.reason,"blocked by geometry") && goal[2]==7);
    std::memset(physics+0x30,0,4);
    std::memset(physics+0x4C,0,4);
    assert(g_dash.Begin(gamestate::CurrentPlayer(),0,1,304.8f,false,GetTickCount()));
    Invoke(goal,.01f);
    assert(!g_dash.player && goal[2]==7);
    std::memcpy(physics+0x4C,&enabled,4);
    unsigned char actor[0x480]{},loco[0x250]{};
    auto write=[](void* ptr,unsigned offset,auto value) {
        std::memcpy(static_cast<unsigned char*>(ptr)+offset,&value,sizeof value);
    };
    constexpr uint64_t id=0x12345678ABCDEF01ull;
    const auto player=gamestate::CurrentPlayer(),other=reinterpret_cast<uintptr_t>(actor);
    fixture::table[0x1C0/4]=kTeleport.teleport;
    write(record,0,kTeleport.table);
    write(physics,8,0x1122334455667788ull);
    write(physics,0x1C,180.f);
    write(record,0xB40,1); write(record,0xB50,id);
    write(actor,8,id); write(actor,4,0x10000); write(actor,0x46C,reinterpret_cast<uintptr_t>(loco));
    {
        write(loco,0x90,3.f); write(loco,0x94,160.f); write(loco,0x98,-2.f);
        write(loco,0xB0,-12975.f); write(loco,0xB4,-1680.f); write(loco,0xB8,11375.f);
        write(loco,0x54,1.f); write(loco,0x68,1.f);
        for (unsigned f:{0x400u,0x800u}) {
            write(actor,0xAC,f);
            auto mouth=spit::Snapshot(actor);
            assert(mouth.valid && mouth.p[0]==-12972 && mouth.p[1]==-1528 && mouth.p[2]==11369);
            spit::Spray left{},right{};
            float eye[]={-12972,-1528,11259};
            left.Emit(mouth,eye,true,true,127); right.Emit(mouth,eye,false,true,127);
            assert(left.active && right.active);
            static_assert(spit::Spray::count==84);
            int large=0,wide=0;
            for(int j=0;j<spit::Spray::count;++j) {
                auto& d=left.drops[j];
                large+=d.radius>=.38f;
                wide+=std::fabs(d.velocity[0])>285.f;
                assert(d.velocity[0]==-right.drops[j].velocity[0]);
                float a[3],b[3];
                d.At(left.origin,.1f,a); d.At(left.origin,.2f,b);
                assert(std::fabs(b[1]-2*a[1]+left.origin[1]+9.8f)<.001f);
            }
            assert(large==18 && wide>0);
        }
        write(loco,0x54,0.f); write(loco,0x58,-1.f);
        write(loco,0x68,0.f); write(loco,0x64,1.f);
        auto bent=spit::Snapshot(actor);
        assert(bent.valid && bent.p[1]==-1524 && bent.p[2]==11381);
        write(actor,0xAC,0x200u); assert(!spit::Snapshot(actor).valid);
        puts("Retail mutant eye sample, faction filter, mirrored saliva fan and gravity passed.");
    }
    write(physics,0x14,30.f); write(loco,0x1D4,30.f); write(loco,0x1DC,180.f); write(loco,0x238,3200.f);
    dash::Target t{};
    assert(dash::ReticleId(player)==id && dash::ReadTarget(player,other,id,t));
    for (unsigned flag:{0x34u,0x38u,0x3Cu}) {
        write(loco,0x1C0+flag,1); assert(!dash::ReadTarget(player,other,id,t)); write(loco,0x1C0+flag,0);
        write(physics,flag,1); assert(!dash::ReadTarget(player,other,id,t)); write(physics,flag,0);
    }
    write(actor,0xC4,1); assert(!dash::ReadTarget(player,other,id,t));
    write(actor,0xC4,0);
    gamestate::actorAddress=other;
    gamestate::actorId=id;
    write(record,0xB40,0); assert(!dash::ReticleId(player));
    const float eye[]={0,165,0},ray[]={0,0,1},side[]={1,0,0};
    assert(t.UnderX(eye,ray) && !t.UnderX(eye,side));
    {
        auto hostile=[](uintptr_t){return true;};
        auto friendly=[](uintptr_t){return false;};
        auto clear=[](const dash::Target&){return true;};
        auto blocked=[](const dash::Target&){return false;};
        write(loco,0x230,650.f);
        assert(dash::Pick(player,other,eye,ray,hostile,clear,false).id==id);
        g_dashReady=g_assistReady=true;
        impact::window={};
        StepLunge(true);
        assert(MutantTargetHighlighted(false) && !g_dash.player);
        gamestate::clearSight=false;
        g_dashRequested=true; StepLunge(true);
        assert(!MutantTargetHighlighted(true) && !g_dash.enemy && g_dash.target==304.8f);
        StepLunge(false);
        gamestate::clearSight=true;
        g_dashRequested=true; StepLunge(true);
        assert(MutantTargetHighlighted(false) && g_dash.enemy==id);
        StepLunge(false);
        assert(!MutantTargetHighlighted(true) && !g_dash.player);
        g_assistReady=false;
        assert(MutantTargetHighlighted(true));
        puts("Yellow X preview, live gesture recheck, cancellation and native fallback passed.");
        assert(!dash::Pick(player,other,eye,ray,friendly,clear,true).id);
        assert(!dash::Pick(player,other,eye,ray,hostile,blocked,true).id);
        write(loco,0x230,740.f);
        assert(!dash::Pick(player,other,eye,ray,hostile,clear,false).id);
        write(loco,0x230,0.f);
        write(loco,0x238,-500.f);
        assert(!dash::Pick(player,other,eye,ray,hostile,clear,false).id);
        const uint64_t feeder=0x80CED39C55073C01ull;
        write(actor,8,feeder);
        write(loco,0x230,-12975.f); write(loco,0x234,-1680.f); write(loco,0x238,11375.f);
        write(physics,0x70,-12800.f); write(physics,0x74,-1700.f); write(physics,0x78,10100.f);
        const float roomEye[]={-12800,-1535,10100};
        assert(!dash::Pick(player,other,roomEye,ray,hostile,blocked,false).id);
        auto picked=dash::Pick(player,other,roomEye,ray,hostile,blocked,true);
        assert(picked.id==feeder && dash::Feeding(picked));
        picked.feet[2]+=500.f; assert(!dash::Feeding(picked));
        picked.feet[2]-=500.f; picked.player[1]+=500.f; assert(!dash::Feeding(picked));
        write(actor,8,id);
        assert(!dash::Pick(player,other,roomEye,ray,hostile,blocked,true).id);
        g_nativeContact=reinterpret_cast<void*>(&NativePath);
        g_feedingContact=reinterpret_cast<void*>(&AssistedPath);
        g_feedingReady=true;
        for (float gap:{1371.9f,1169.2f}) {
            const uint64_t enemy=gap>1300 ? feeder : 0x80CED39C55083401ull;
            gamestate::actorId=enemy;
            write(actor,8,enemy);
            write(physics,0x70,-12975.f); write(physics,0x74,-1700.f); write(physics,0x78,11375.f-gap);
            write(physics,0x30,1); // previous sweep reported geometry
            assert(gamestate::MutantTarget(player,enemy,t) && dash::Feeding(t));
            // Even a stale token cannot deal damage from the old location.
            g_feeding={enemy,player,22,GetTickCount()}; CheckContact(false);
            const int calls=fixture::calls,steps=stereo::dashSteps,flashes=mutant_vision::flashes;
            assert(g_dash.Swing(player,ray,304.8f,true,GetTickCount(),&t));
            goal[2]=11375.f-gap;
            Invoke(goal,.006f);
            assert(g_dash.player && fixture::calls==calls+1 && stereo::dashSteps==steps+1 && stereo::snapped);
            assert(goal[0]==-12975 && goal[1]==-1680 && goal[2]==11265 && goal[3]==1);
            assert(record[0x25F8/4]==goal[2] && record[0x48/4]==goal[2]);
            CheckContact(false); // no assist until confirmed
            goal[2]+=2; Invoke(goal,.006f);
            assert(!g_dash.player && g_dash.steps==1 && g_dash.remaining==110 && goal[2]==11267);
            assert(std::fabs(g_dash.travel-gap+110)<.01f);
            assert(fixture::calls==calls+1 && stereo::dashSteps==steps+1);
            StepLunge(true);
            assert(mutant_vision::flashes==flashes+1);
            CheckContact(true); CheckContact(false);
            g_feeding={enemy,player,22,GetTickCount()-701}; CheckContact(false);
            g_feeding={enemy,player,23,GetTickCount()}; CheckContact(false);
            g_feeding={enemy,player,22,GetTickCount()};
            write(physics,0x78,10100.f); CheckContact(false);
            printf("Feeder %.1f cm away: one teleport, %.1f cm travelled, %.1f cm gap, no remote hit.\n",
                   gap,g_dash.travel,g_dash.remaining);
        }
        gamestate::actorId=id;
        write(actor,8,id);
        write(loco,0x230,0.f); write(loco,0x234,0.f); write(loco,0x238,3200.f);
        write(physics,0x70,0.f); write(physics,0x74,0.f); write(physics,0x78,0.f);
        puts("Wide aim, sight, faction, feeding area and one-shot x86 contact routes passed.");
    }
    assert(gamestate::MutantTarget(player,0,t) && !t.id);
    g_assistReady=true;
    for (float distance:{152.4f,609.6f,914.4f,2047.f,3200.f,15000.f}) {
        const int before=fixture::calls;
        write(physics,0x70,0.f); write(physics,0x78,0.f);
        write(record,0xB40,1); write(record,0xB50,id);
        write(loco,0x238,distance);
        g_dashRequested=true; StepLunge(true);
        assert(g_dash.enemy==id && g_dash.player==player);
        write(record,0xB50,id+1); // unrelated reticle change
        if (distance==2047.f) write(loco,0x238,distance+8.f);
        const float live=distance+(distance==2047.f ? 8.f : 0.f);
        goal[1]=15; Invoke(goal,.006f);
        assert(goal[0]==0 && goal[1]==0 && goal[2]==live-110 && goal[3]==1);
        assert(g_dash.player && g_dash.enemy==id && g_dash.steps==1);
        Invoke(goal,.006f);
        assert(!g_dash.player && g_dash.remaining==110 && fixture::calls==before+1);
        assert(g_dash.travel==live-110 && !std::strcmp(g_dash.reason,"landed in reach"));
        printf("Locked %.1f cm, stopped %.1f cm short in one teleport.\n",distance,g_dash.remaining);
    }
    write(record,0xB50,id);
    write(physics,0x78,0.f);
    write(loco,0x238,914.4f);
    assert(gamestate::MutantTarget(player,0,t));
    for (int mode=0;mode<10;++mode) {
        const int before=fixture::calls;
        assert(g_dash.Swing(player,ray,304.8f,false,GetTickCount(),&t));
        if (mode==0) write(actor,8,id+1);
        if (mode==1) write(loco,0x1F4,1);
        if (mode==2) write(actor,0xC4,1);
        if (mode==3) gamestate::actorAddress=0;
        if (mode==4) fixture::noFloor=true;
        if (mode==5) fixture::normal=.2f;
        if (mode==6) fixture::blocked=5;
        if (mode==7) write(record,0,0u);
        if (mode==8) g_dash.start-=201;
        if (mode==9) write(physics,0x34,1);
        goal[2]=11; Invoke(goal,.01f);
        assert(!g_dash.player && goal[2]==11 && fixture::calls==before && !g_feeding.id);
        write(actor,8,id); write(loco,0x1F4,0); write(actor,0xC4,0); gamestate::actorAddress=other;
        write(physics,0x34,0); write(record,0,kTeleport.table);
        fixture::noFloor=false; fixture::normal=1; fixture::blocked=0;
    }
    fixture::ignoreMove=true;
    assert(g_dash.Swing(player,ray,304.8f,false,GetTickCount(),&t));
    Invoke(goal,.01f);
    assert(!g_dash.player && !g_dash.travel && !g_feeding.id && !std::strcmp(g_dash.reason,"native teleport unconfirmed"));
    fixture::ignoreMove=false;
    fixture::blocked=1;
    assert(g_dash.Swing(player,ray,304.8f,false,GetTickCount(),&t));
    Invoke(goal,.01f);
    assert(std::fabs(goal[0])>40 && goal[2]<914.4f);
    Invoke(goal,.01f);
    assert(!g_dash.player && std::fabs(g_dash.remaining-110.f)<.01f);
    puts("Reticle switch, moving target, invalid actor, lost floor, side landing, rejected teleport and timeout passed.");
    const float entrance[]={-15600,100,12600};
    assert(dash::CrossesChamber(entrance,{-15600,100,11000}));
    assert(dash::CrossesChamber(entrance,{-15600,100,12070}));
    assert(!dash::CrossesChamber(entrance,{-15600,100,12080}));
    write(physics,0x70,-15600.f); write(physics,0x74,100.f); write(physics,0x78,12600.f);
    write(loco,0x230,-15600.f); write(loco,0x234,100.f); write(loco,0x238,11000.f);
    assert(gamestate::MutantTarget(player,0,t));
    assert(g_dash.Swing(player,ray,304.8f,true,GetTickCount(),&t));
    goal[2]=19; Invoke(goal,.01f);
    assert(!g_dash.player && !std::strcmp(g_dash.reason,"chamber") && goal[2]==19);
    dash::Burst freeDash{};
    assert(freeDash.Swing(player,ray,609.6f,false,1,nullptr) && freeDash.target==304.8f);
    t.feet[2]=t.player[2]+100;
    assert(!g_dash.Swing(player,ray,304.8f,false,1,&t));
    goal[1]=15;
    for (float distance:{304.8f,609.6f}) for (int fps:{45,60,72,90,120,144,180,240}) {
        dash::Burst b;
        float pos[]={-15200,100,18000};
        assert(!b.Begin(1,0,1,0,true,0));
        assert(!b.Begin(1,0,1,610.f,true,0));
        assert(b.Begin(1,.6f,.8f,distance,true,0));
        assert(!b.Begin(1,0,1,304.8f,true,0));
        int frames=0;
        while (b.player && frames<100) {
            b.Step(pos,goal,1.f/fps,frames*1000/fps);
            if (!b.player) break;
            assert(goal[1]==15 && goal[3]==1);
            pos[0]=goal[0]; pos[2]=goal[2]; ++frames;
        }
        assert(!b.player && !std::strcmp(b.reason,"reached") && std::fabs(b.travel-distance)<.1f);
        assert(frames==(distance>305 ? 10 : 5) && b.steps==unsigned(frames));
        printf("%d Hz: %.2f cm in %.1f ms\n",fps,b.travel,frames*1000.f/fps);
    }
    float p[]={-15600,100,12600};
    dash::Burst b;
    assert(b.Begin(1,0,-1,609.6f,true,0));
    for (int n=0;n<12 && b.player;++n) {
        b.Step(p,goal,.03f,n*30);
        assert(goal[2]>=11925.f+152.39f);
        p[2]=goal[2];
    }
    assert(!b.player && !std::strcmp(b.reason,"chamber"));
    assert(std::fabs(p[2]-12077.4f)<.01f);
    for (float z:{11850.f,11925.f,12077.39f,11622.61f}) {
        p[2]=z;
        goal[2]=z+1;
        assert(b.Begin(1,0,1,304.8f,true,0));
        b.Step(p,goal,.01f,1);
        assert(!b.player && goal[2]==z+1);
    }
    assert(b.Begin(1,0,1,304.8f,false,0));
    b.Step(p,goal,.01f,1);
    assert(b.player && goal[2]>p[2]+19);
    b.Step(p,goal,.01f,11);
    assert(!b.player && !std::strcmp(b.reason,"blocked"));
    puts("Five-foot chamber cutoff, cancellation, unaffected walking, other levels and blocked travel passed.");
    return 0;
}
