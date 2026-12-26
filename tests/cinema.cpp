// Exercise the actual skip controller and delay checks without running A51.
#include "../src/config.hpp"
#include "../src/gamestate.hpp"
#include "../src/log.hpp"
#include "../src/movies.hpp"
#include "../src/stereo.hpp"
#include "../src/physics.hpp"
#include "../src/xr_session.hpp"
#include "../src/crispy_skip.hpp"
#include "../src/burial_skip.hpp"
#include "../src/script_skip.hpp"
#include <cassert>
#include <fstream>
#include <vector>
#include "../src/rescue.hpp"
#include "../src/catwalk.hpp"
#include "../src/pair_time.hpp"
static DWORD clockMs=0;
namespace vr::hooks {
int g_eye=0;
constexpr unsigned char kLockSetting=1,kLockFilm=2;
unsigned char g_lockWorldOn=0;
pair_time::Clock g_pairClock;
unsigned long g_filmSteps=0;
bool g_impactReady=true;
#define GetTickCount() clockMs
#include "../build/skip-controller.inl"
#undef GetTickCount
}

static bool scene,boss,save,offered,rescuePrompt,control,film,grayReady;
static bool playerView,edgarLine;
static bool steam,elevator,mcrip;
static const vr::script::Scene* shot;
static bool uncertain,changedOnCommit;
static unsigned shotStops;
static unsigned currentVoice=1;
static unsigned edgarStops,edgarIndex;
static unsigned movie,skips,rescues,films;
static uint64_t guid=1;
static float progress,filmTime;
static vr::Config settings;
namespace vr {
void LogWrite(LogLevel,const char*,...) {}
const Config& GetConfig(){ return settings; }
namespace xr {
bool IsSteamVR(){return steam;}
void PulseHand(int hand,float,float){assert(hand==1);}
bool IsMenuMode(){return false;}
void SetCinemaMode(bool on){film=on;}
}
namespace physics {bool GetPlayerFeet(float*){return false;}}
namespace stereo {
bool CinemaActive(){return scene;}
bool IsActive(){return true;}
bool GameArmsShown(){return false;}
bool GetGameCameraPosition(float*){return false;}
void SetCinema(bool on){scene=on;}
void WatchLift(bool) {}
}
namespace gamestate {
bool Valid(){return true;}
bool PlayerHasControl(){return control;}
bool ReturningFromRescue(){return save;}
bool CinemaOn(){return scene;}
bool CrispyCamera(){return boss;}
bool GrayShieldSkipReady(){return grayReady;}
bool CinemaCamera(float*){return scene && !playerView;}
int ActiveCinemas(uint64_t* id,bool* reliable){
    if (reliable) *reliable=!uncertain;
    *id=(playerView || shot) ? 0 : guid;
    return scene && !playerView && !shot;
}
bool ScriptedScene(script::State& state,DWORD,bool finish){
    if (!shot) {state={};return false;}
    assert(shot->camera ? !playerView : playerView);
    if (finish) {
        assert(state.scene==shot);
        if (changedOnCommit) return false;
        ++shotStops;
    }
    state.scene=shot;
    state.voice=currentVoice;
    return true;
}
const char* EdgarDialog(uint64_t& id,bool finish){
    assert(playerView && scene);
    if (!edgarLine) return nullptr;
    const auto& line=burial::edgarScenes[edgarIndex];
    if (finish) { assert(id==line.trigger); ++edgarStops; }
    id=line.trigger;
    return line.voice;
}
bool RescueAvailable(bool& expired){
    rescue::Plan plan{};
    const bool valid=save && rescue::RescueWindow(filmTime,plan);
    expired=plan.fallen==rescue::fourthHit;
    return valid;
}
int SkipCinemas(bool rescue){++skips; if(rescue)++rescues; return 1;}
bool PlayingCinemaName(char* out,unsigned,int* markers,float* seconds){
    strcpy_s(out,72,boss ? "SEQ_BLUSL1_CRISPYMUTATE" : elevator ? "SEQ_BLUSL0_ELEVATOR" :
                    mcrip ? "SEQ_BLUSL1_MCRIP" : "other");
    *markers=0; *seconds=14; return true;
}
}
namespace movies {
void NoteCinema(bool active,bool rescue){offered=active;rescuePrompt=active && rescue;}
unsigned SkipSource(){return movie;}
bool MovieSkipLocked(){return false;}
void SetSkipProgress(float p){progress=p;}
void RequestSkip(){++films;}
}
}

namespace vr::encounter {
using namespace vr::rescue;
#include "../build/escape-state.inl"
static Lookup lookup;
static unsigned orders,starts,turns,hits,traces,cleared,opened,failures,runMask,deathMask;
static unsigned targeted,projectiles,fromRear;
static bool objective;
static uint64_t hero=0xCCAA55BBAA112233ull;
static uintptr_t FindObjectByGuid(uint64_t id) {
    if (id==sequence && !objective) return 0;
    return lookup(id);
}
static void FindExtraGuards(Escape&) {}
static void OpenRescueDoor(uintptr_t door) { ++opened; reinterpret_cast<unsigned*>(door)[0x1E8/4]=7; }
static void WakeRescueDoor(uintptr_t) {}
static void ClearRescueRunner(uint64_t id) { ++cleared; assert(id!=scientists[0]); }
static bool GuardShot(uintptr_t guard,uint64_t id,Position to) {
    assert(guard==lookup(guards[0]) && id==guards[0] && to.x>=-16100);
    ++projectiles;
    return true;
}
static bool DoorwayTracer(Position from,Position to) {
    assert((from.x==-16940 || from.x==-18050) && to.x>=-16100);
    fromRear+=from.x==-18050;
    ++traces;
    return true;
}
static bool Order(uintptr_t npc,const Route& a,bool wake) {
    const auto target=Read<uint64_t>(uintptr_t(&a),0x68);
    unsigned bit=0;
    for(unsigned i=0;i<5;++i) if (npc==lookup(scientists[i])) bit=1u<<i;
    assert(!a.words[0x40/4] && !a.words[0x4C/4]);
    switch (a.words[0]) {
        case 0x72DF1C:
            assert(!a.words[0x54/4] && npc==lookup(guards[0]));
            if (target==hero) ++orders;
            else {assert(!wake && target==scientists[0]); ++targeted;}
            break;
        case 0x72EE68:
            assert(a.words[0x54/4]==0x3e);
            if (target==passMarker) { assert(wake==!(runMask&bit)); ++starts; runMask|=bit; }
            else { assert(target==exitMarker && !wake); ++turns; }
            break;
        case 0x72DC58:
            assert(!a.words[0x54/4] && !a.words[0x58/4] && !a.words[0x88/4] && !a.words[0x78/4]);
            assert(a.words[0x68/4]==0x72C710 && a.words[0x5C/4]==~0u);
            if (failures) { --failures; return false; }
            deathMask|=bit;
            ++hits;
            break;
        default: assert(false);
    }
    return true;
}
#include "../build/escape-run.inl"
}

static void CheckRoute() {
    using namespace vr::rescue;
    static unsigned actor[5][0x600/4]{}, marker[20]{}, corner[20]{}, trigger[220]{},wait[128]{},block[16]{},action[40]{};
    static unsigned room[160]{},hall[160]{},guard[0xE90/4]{},timer[10]{},off[8]{};
    static unsigned pause[10]{},extras[220]{},card[220]{},reinforce[10]{},update[10]{},open[20]{},player[20]{};
    constexpr uint64_t parent=parents[0];
    auto identify=[](unsigned* data,unsigned vt,uint64_t id) {data[0]=vt; std::memcpy(data+2,&id,8);};
    auto place=[](unsigned* data,Position p) {std::memcpy(data+16,&p,12);};
    for(int i=0;i<5;++i) {
        identify(actor[i],0x711E58,scientists[i]);
        place(actor[i],{-17100,300,27630.f+i*160.f});
    }
    identify(marker,0,exitMarker);
    place(marker,{-14200,300,25700});
    identify(corner,0,passMarker);
    place(corner,{-14100,300,27200});
    identify(room,0x719BB0,roomDoor);
    identify(hall,0x719BB0,hallDoor);
    place(room,{-16200,300,27810}); place(hall,{-14200,300,26400});
    identify(guard,0x717320,guards[0]);
    place(guard,{-16940,320,27750});
    identify(trigger,0x710778,parent);
    identify(timer,0x72F0DC,parent);
    identify(off,0,parent);
    float seconds=10;
    std::memcpy(timer+8,&seconds,4);
    auto delay=[&](unsigned* t,unsigned* a,uint64_t id,unsigned at,float duration) {
        identify(a,0x72F0DC,id);
        t[0x8C/4+at]=uintptr_t(a);
        std::memcpy(a+8,&duration,4);
    };
    delay(trigger,pause,parent,18,1.5f);
    identify(extras,0x710778,reinforcements);
    identify(card,0x710778,sequence);
    extras[0x330/4]=card[0x330/4]=1;
    extras[0x334/4]=4; card[0x334/4]=3;
    delay(extras,reinforce,reinforcements,4,7);
    delay(card,update,sequence,3,10.5f);
    identify(open,0x72F404,reinforcements);
    std::memcpy(open+0x30/4,&roomDoor,8);
    open[0x40/4]=7; open[0x44/4]=1;
    extras[0x8C/4+8]=uintptr_t(open);
    trigger[0x330/4]=1; trigger[0x334/4]=12;
    trigger[0x8C/4+12]=uintptr_t(timer);
    trigger[0x8C/4+16]=uintptr_t(off);
    identify(wait,0x710778,cleanup);
    identify(block,0x72F14C,cleanup);
    std::memcpy(block+8,&cinema,8);
    wait[0x8C/4]=uintptr_t(block);
    trigger[0x8C/4+21]=uintptr_t(action);
    identify(action,0x72EE68,parent);
    action[0x54/4]=0x1e;
    action[0x58/4]=0x72C710;
    uint64_t cover=0x80CEDC1D3363C000ull;
    std::memcpy(action+0x68/4,&cover,8);
    float range=150.f;
    std::memcpy(action+0x78/4,&range,4);
    action[0x84/4]=2;
    auto find=[](uint64_t id)->uintptr_t{
        if(id==exitMarker) return uintptr_t(marker);
        if(id==passMarker) return uintptr_t(corner);
        if(id==roomDoor) return uintptr_t(room);
        if(id==hallDoor) return uintptr_t(hall);
        if(id==guards[0]) return uintptr_t(guard);
        if(id==cleanup) return uintptr_t(wait);
        if(id==sequence) return uintptr_t(card);
        if(id==reinforcements) return uintptr_t(extras);
        if(id==Read<uint64_t>(uintptr_t(trigger),8)) return uintptr_t(trigger);
        for(int i=0;i<5;++i) if(id==scientists[i]) return uintptr_t(actor[i]);
        return 0;
    };
    Plan plan{};
    assert(Prepare(find,plan));
    assert(!std::memcmp(plan.route.words+0x68/4,&passMarker,8));
    assert(!std::memcmp(action+0x68/4,&cover,8));
    for (auto p:{actor[1],actor[2]+2,actor[4]+0xC4/4,action,action+0x68/4,block+8,trigger,wait,
                 room,hall+2,corner+2,timer,timer+8,off+2,trigger+0x330/4,trigger+0x334/4,pause,pause+8,guard}) {
        *p^=1;assert(!Prepare(find,plan));*p^=1;
    }
    assert(Prepare(find,plan) && ReleaseCamera(find,plan));
    assert(trigger[0x334/4]==16 && !ReleaseCamera(find,plan) && Read<float>(uintptr_t(pause),0x24)>1.5f);
    for (auto p:{extras,extras+0x330/4,extras+0x334/4,reinforce+8,open,open+2,open+0x30/4,open+0x38/4,open+0x40/4,open+0x44/4}) {
        *p^=1; assert(!ReleaseExtras(uintptr_t(extras))); *p^=1;
    }
    assert(ReleaseExtras(uintptr_t(extras)) && extras[0x334/4]==7 && !ReleaseExtras(uintptr_t(extras)));
    extras[0x334/4]=6; assert(!ReleaseExtras(uintptr_t(extras)) && extras[0x334/4]==6);
    update[8]^=1; assert(!ReleaseObjective(uintptr_t(card))); update[8]^=1;
    assert(ReleaseObjective(uintptr_t(card)) && Read<float>(uintptr_t(update),0x24)>10.5f);
    identify(trigger,0x710778,parents[1]);
    identify(timer,0x72F0DC,parents[1]);
    identify(off,0,parents[1]);
    identify(action,0x72EE68,parents[1]);
    delay(trigger,pause,parents[1],20,1.5f);
    trigger[0x8C/4+23]=uintptr_t(action);
    trigger[0x8C/4+19]=uintptr_t(off);
    for(unsigned index:{12u,14u}) {
        trigger[0x334/4]=index; trigger[0x8C/4+index]=uintptr_t(timer);
        seconds=index==12 ? 1.f : 9.f;
        std::memcpy(timer+8,&seconds,4);
        pause[9]=0;
        assert(Prepare(find,plan) && ReleaseCamera(find,plan));
        assert(trigger[0x334/4]==19 && Read<float>(uintptr_t(pause),0x24)>1.5f);
    }
    const auto npc=uintptr_t(guard),door=uintptr_t(room);
    Position p{};
    assert(!Guard(npc,guards[0],p)); // neutral until the level switches factions
    guard[0xAC/4]=0x100;
    assert(Guard(npc,guards[0],p) && !Guard(npc,guards[1],p));
    guard[0xC4/4]=1; assert(!Guard(npc,guards[0],p)); guard[0xC4/4]=0;
    for(unsigned state:{1u,4u,6u}) {
        room[0x1E8/4]=state;
        assert(!Open(door) && CanWake(door)==(state==4));
        room[0x264/4]=8;
        assert(!CanWake(door)); room[0x264/4]=0;
    }
    Runner r{};
    const Position start={-17100,300,27800},approach={-16343,300,27672},outside={-16067,300,27605};
    assert(r.Next(0,start)==Step::Run);
    assert(!r.AtDoor(outside));
    r.running=true; r.previous=start;
    assert(r.Next(9000,start)==Step::Retry);
    r.retried=true;
    assert(r.Next(10000,start)==Step::Wait);
    assert(r.AtDoor(approach) && r.AtDoor(outside));
    assert(!r.AtDoor(start) && !r.AtDoor({-16067,300,26600}));
    r.previous=outside;
    assert(!r.AtDoor(outside) && !r.AtDoor(approach));
    assert(r.Next(10000,{-14400,300,27300})==Step::Turn);
    r.turned=true;
    assert(!r.AtDoor({-16000,300,27605}));
    assert(r.Next(15000,{-14200,300,26150})==Step::Wait);
    assert(r.Next(15000,{-15000,300,26000})==Step::Wait);
    assert(r.Next(15000,{-14200,300,26000})==Step::Clear);
    using namespace vr::encounter;
    lookup=find;
    identify(player,0,hero);
    assert(RescueWindow(2.19f,plan) && !plan.fallen);
    assert(RescueWindow(2.2f,plan) && plan.fallen==16);
    assert(RescueWindow(2.301f,plan) && plan.fallen==16);
    assert(RescueWindow(2.889f,plan) && plan.fallen==16);
    assert(RescueWindow(3.66f,plan) && plan.fallen==16);
    assert(RescueWindow(3.67f,plan) && plan.fallen==24);
    assert(RescueWindow(4.36f,plan) && plan.fallen==24);
    assert(RescueWindow(4.37f,plan) && plan.fallen==28);
    assert(RescueWindow(4.96f,plan) && plan.fallen==28);
    assert(!RescueWindow(4.97f,plan) && plan.fallen==fourthHit);
    assert(!RescueWindow(7.f,plan) && plan.fallen==fourthHit);
    assert(!RescueWindow(-1.f,plan) && !RescueWindow(NAN,plan));

    for (float time:{1.f,2.301f,2.889f,3.8f,4.5f,4.95f}) {
        const bool noGuards=time>4.9f;
        const unsigned down=time<2.f ? 0u : time<3.6f ? 1u : time<4.37f ? 2u : 3u;
        assert(RescueWindow(time,plan));
        trigger[0x334/4]=14; pause[9]=0;
        for(auto& scientist:actor) {place(scientist,start);scientist[0xC4/4]=0;}
        guard[0xC4/4]=0;
        assert(Prepare(find,plan));
        vr::encounter::Escape e{};
        e.player=uintptr_t(player); e.route=plan.route; e.fallen=plan.fallen;
        orders=starts=turns=hits=traces=runMask=deathMask=cleared=opened=0;
        targeted=projectiles=fromRear=0;
        // The old player proximity test could delay the shot until the
        // very last runner. Replay the log's crossing with a distant player.
        place(player,{-14500,300,27500});
        room[0x1E8/4]=1;
        auto tick=[&](DWORD t){RunEscape(e,t,door,uintptr_t(hall));};
        tick(100);
        assert(Open(door) && opened==1 && orders==1);
        assert(starts==5-down && hits==down && !traces && !e.victim && !e.finished);
        assert(deathMask==plan.fallen && runMask==(31^plan.fallen));
        tick(150);assert(hits==down && !e.finished);
        for (unsigned i=0;i<5;++i) if (deathMask&(1u<<i)) actor[i][0xC4/4]=1;
        tick(200);
        assert(e.finished==plan.fallen && !e.victim);
        place(actor[0],approach);
        tick(5500);
        assert(targeted==1 && !traces && !e.victim);
        guard[0xC4/4]=noGuards;
        place(actor[0],outside);
        place(actor[1],{-16199,300,27680});
        failures=1;
        tick(6150);
        assert(!failures && e.victim==1 && traces==1 && hits==down);
        assert(fromRear==unsigned(noGuards) && projectiles==unsigned(!noGuards));
        place(actor[1],outside);
        tick(6300);assert(hits==down && traces==1);
        tick(6900);
        assert(hits==down+1 && !((e.finished)&1) && deathMask==(plan.fallen|1));
        assert(orders==(noGuards ? 1u : 2u));
        // Accepted does not mean dead. Don't select a second victim or
        // interrupt a native death state while waiting for confirmation.
        unsigned state[20]{};
        state[0x48/4]=8;
        actor[0][0x5F4/4]=uintptr_t(state);
        tick(7700);assert(hits==down+1 && traces==1);
        actor[0][0x5F4/4]=0;
        tick(7800);assert(hits==down+2 && traces==1 && targeted==1);
        actor[0][0xC4/4]=1;
        tick(7900);assert(e.finished==deathMask && starts==2*(5-down)-1);
        for(auto& scientist:actor) place(scientist,{-14440,300,27300});
        tick(8200);assert(turns==4-down);
        for(auto& scientist:actor) place(scientist,{-14200,300,26000});
        objective=true; tick(8400);assert(!cleared);
        objective=false; tick(8500);assert(cleared==4-down && !e.player && !e.victim);
        assert(!std::memcmp(action+0x68/4,&cover,8) && !std::memcmp(plan.route.words+0x68/4,&passMarker,8));
        printf("Rescue %.3fs: %u down, %u run, 1 doorway shot, %u escape.\n",time,down,5-down,4-down);
    }
    puts("PASS: deliberate doorway target, dead guard fallback, delayed and failed death commands, no duplicate victim.");
    puts("PASS: five actors, script and exit checks, unmodified source action and doorway boundary.");
}
int main(int argc,char** argv)
{
    _set_error_mode(_OUT_TO_STDERR);
    using namespace vr;
    // First argument: right A, the hold button. Last argument: left X, which is swallowed but never holds.
    auto tick=[](bool a,DWORD dt=0,bool poll=true,bool x=false){
        clockMs+=dt;
        xr::ControllerInput in{};
        in.primary[1]=a; in.primary[0]=x; in.confirm=x||a;
        hooks::HandleMovieSkip(in,poll);
        return in;
    };
    auto hold=[&](){
        tick(true);
        for(int i=0;i<11;++i) tick(true,100);
        tick(true,99); assert(progress>.99f && progress<1.f);
        return tick(true,1);
    };
    scene=elevator=true;
    tick(false); assert(!hooks::g_elevatorFilm && !hooks::g_lockWorldOn);
    steam=true; tick(false); assert(hooks::g_elevatorFilm && hooks::g_lockWorldOn==hooks::kLockFilm);
    // Skipped: nothing plays any more, but the scene is still on screen.
    playerView=true; tick(false); assert(hooks::g_elevatorFilm);
    playerView=false; tick(false); assert(hooks::g_elevatorFilm);
    scene=false; tick(false); assert(!hooks::g_elevatorFilm && !hooks::g_lockWorldOn);
    steam=elevator=false;
    std::puts("PASS: the catwalk filter only runs in the SteamVR elevator and resets on exit.");
    scene=mcrip=true;
    tick(false); assert(!hooks::g_mcripFilm && !hooks::g_lockWorldOn);
    steam=true;
    tick(false); assert(hooks::g_mcripFilm && !hooks::g_elevatorFilm && hooks::g_lockWorldOn==hooks::kLockFilm);
    hooks::g_pairClock.carried=.01f;
    scene=mcrip=false;
    tick(false); assert(!hooks::g_mcripFilm && !hooks::g_lockWorldOn && !hooks::g_pairClock.carried);
    steam=false;
    std::puts("PASS: MCRIP camera timing only on SteamVR, no catwalk logic, no time carried into play.");
    assert(tick(true).primary[1]);
    scene=boss=true;
    assert(!tick(true).primary[1] && offered && !skips);
    tick(false);
    assert(!tick(true).confirm && !skips && !progress); // even tick 0
    tick(false,1); tick(true); tick(false,1); assert(!skips); // odd tick
    assert(!tick(false,10,true,true).confirm && !skips);
    hold(); assert(skips==1 && !offered);
    scene=false; assert(!tick(true).primary[1]); tick(false);
    scene=true; boss=false; tick(false);assert(!offered);
    tick(false,1000); assert(offered && !rescuePrompt);
    tick(true);tick(true,100);tick(false,10,false);tick(true,100);assert(progress==0);
    tick(false); tick(true); tick(true,450); assert(progress==0);tick(false);
    tick(true);tick(true,100);++guid; tick(true,100); assert(!progress);
    tick(false,1000);hold();assert(skips==2);
    save=true;++guid;tick(true);assert(rescuePrompt && !rescues);
    tick(false);assert(!tick(false,1,true,true).confirm && !rescues);
    assert(!tick(true,1).confirm && rescues==1 && skips==3 && !progress);
    tick(true,50);assert(rescues==1);
    hooks::UpdateCinema();assert(scene && film); // no control yet
    control=true; hooks::g_eye=1;
    hooks::UpdateCinema(); assert(scene && film); // finish the pair
    hooks::g_eye=0;
    hooks::UpdateCinema(); assert(!scene && !film); // first gameplay pair
    assert(!tick(true,10).confirm);scene=true;
    tick(false);save=false;boss=true;++guid;
    strcpy_s(settings.noSkipCutscenes,"CRISPYMUTATE");
    tick(true);assert(!offered && skips==3);
    scene=false;movie=2;tick(false);
    clockMs=0xffffff00;hold();assert(films==1);
    tick(false);tick(true);tick(true,100);movie=3;tick(true,100);assert(!progress);
    tick(false);movie=1;assert(!tick(true).confirm);tick(false);
    assert(hold().confirm);movie=0;assert(!tick(true).confirm);
    assert(!tick(false).confirm && films==1);
    scene=true;boss=false;save=true;++guid;filmTime=3.3f;tick(false);
    assert(offered && rescuePrompt);
    filmTime=3.8f;tick(false,1200);assert(offered && rescuePrompt);
    filmTime=4.81f;tick(false);assert(offered && rescuePrompt);
    filmTime=4.97f;tick(false);assert(!offered && !rescuePrompt);
    tick(true,1);tick(false);assert(!offered && rescues==1 && skips==3);
    filmTime=3.7f; tick(false);assert(!offered); // time jitter cannot reopen
    ++guid; tick(false);assert(rescuePrompt);
    filmTime=4.81f; tick(true);assert(!offered && rescues==2 && skips==4);
    tick(false);filmTime=5.f;++guid;tick(false);tick(true,1200);tick(false);
    assert(!offered && rescues==2 && skips==4);
    ++guid;filmTime=0.f;tick(false);assert(rescuePrompt && offered);
    puts("PASS: rescue stays available after the third death, closes at the fourth shot and resets on reload.");
    puts("PASS: A hold at 1199/1200 ms, taps, clock wrap, lost polls, one-press rescue, immediate stereo return, FMV and loading.");
    scene=false; save=false; tick(false);
    for(int attempt=0;attempt<6;++attempt) {
        const auto before=skips;
        // Alternate the menu-loaded checkpoint with an immediate death
        // reload. Both reuse the same cinematic object GUID.
        scene=false; grayReady=false;
        if(attempt%2==0) {
            movie=1; tick(false);
            movie=0; tick(false);
        } else {
            tick(true); // A still held when the previous attempt ended
        }
        scene=true; guid=gamestate::kGrayShieldCinema; grayReady=false;
        tick(false); tick(false,1000);
        assert(!offered);
        tick(true);
        for(int i=0;i<12;++i) tick(true,100);
        assert(skips==before && !offered && progress==0.f);
        grayReady=true; tick(true);
        assert(skips==before && offered && progress==0.f);
        tick(false);
        hold(); assert(skips==before+1);
        scene=false; tick(false);
    }
    puts("PASS: Gray skip readiness resets across menu loads and death reloads with the same cinema GUID.");
    const unsigned before=skips;
    scene=playerView=true; control=false;
    tick(false); tick(false,1400); assert(!offered); // other scripted views
    edgarLine=true;
    strcpy_s(settings.noSkipCutscenes,"EDGAR_EXC_05");
    tick(false); tick(false,1300); assert(!offered && !edgarStops);
    edgarLine=false; tick(false);
    strcpy_s(settings.noSkipCutscenes,"2@33");
    edgarLine=true; tick(false); assert(offered && !rescuePrompt);
    tick(false,3000); assert(!edgarStops);
    tick(true); tick(true,100); edgarLine=false; tick(true,100);
    assert(!offered && !edgarStops && !progress); // natural end during hold
    edgarLine=true; tick(false);
    assert(!hold().confirm && edgarStops==1 && skips==before);
    edgarLine=false; assert(!tick(true).primary[1]); hooks::UpdateCinema(); assert(scene);
    control=true; hooks::g_eye=1; hooks::UpdateCinema(); assert(scene);
    hooks::g_eye=0; hooks::UpdateCinema(); assert(!scene && !film);
    assert(!tick(true).confirm); tick(false);
    playerView=false; scene=true; control=false; guid=gamestate::kBurialGate;
    tick(false); tick(false,1000); assert(offered);
    hold(); assert(skips==before+1 && edgarStops==1);
    hooks::UpdateCinema(); assert(scene);
    control=true; clockMs+=130; hooks::UpdateCinema(); assert(!scene && !film);
    assert(!tick(true).primary[1]); tick(false);
    puts("PASS: The Burial hold, protected dialog, natural end, separate gate skip and first stereo pair after control.");
    scene=playerView=edgarLine=true; control=false;
    tick(false); tick(true); tick(true,100);
    ++edgarIndex; tick(true,100);
    assert(offered && progress==0.f && edgarStops==1); // hold cannot cross two Edgar scenes
    tick(false);
    for (;edgarIndex<std::size(burial::edgarScenes);++edgarIndex) {
        scene=true; control=false; tick(false);
        assert(offered && !rescuePrompt && !hold().confirm && edgarStops==edgarIndex+1);
        assert(!strcmp(hooks::g_scriptReturn,burial::edgarScenes[edgarIndex].voice));
        control=true; clockMs+=2050; hooks::UpdateCinema();
        assert(!scene && !film && !tick(true).confirm); tick(false);
    }
    puts("PASS: all five Edgar descriptors, fresh press on scene change and control after a two-second camera ending.");
    edgarLine=false; scene=true; control=false;
    shot=&script::scenes[0];
    uncertain=true; tick(false); assert(!offered);
    uncertain=false; tick(false); assert(offered);
    tick(true); tick(true,100); ++shot; tick(true,100);
    assert(!progress && !shotStops); tick(false);
    tick(true); tick(true,100); ++currentVoice; tick(true,100);
    assert(!progress && !shotStops); tick(false);
    changedOnCommit=true; hold(); assert(!shotStops && !hooks::g_scriptReturn);
    changedOnCommit=false; tick(false);
    strcpy_s(settings.noSkipCutscenes,"victor5_blksl0_10");
    playerView=false; shot=&script::scenes[7]; tick(false);
    assert(!offered); // protecting the third line protects the first too
    strcpy_s(settings.noSkipCutscenes,"2@33");
    scene=false; tick(false); const unsigned beforeShots=skips;
    for (const auto& s:script::scenes) {
        scene=true; control=false; shot=&s; playerView=!s.camera;
        tick(false); assert(offered && !rescuePrompt);
        assert(!tick(false,10,true,true).confirm);
        assert(!hold().confirm && !offered && skips==beforeShots);
        assert(hooks::g_scriptReturn==s.steps[0].name);
        clockMs+=6100; hooks::UpdateCinema(); assert(scene && hooks::g_scriptReturn);
        control=true; hooks::UpdateCinema();
        assert(!scene && !film && !tick(true).confirm); tick(false);
    }
    assert(shotStops==std::size(script::scenes));
    puts("PASS: scripted camera holds, protected ranges, lost scene, rejected commit and delayed stereo return.");
    CheckRoute();
    assert(argc==2);
    std::ifstream file(argv[1],std::ios::binary);
    std::vector<uint8_t> image(0x37E000);
    assert(file.read(reinterpret_cast<char*>(image.data()),image.size()));
    assert(rescue::Retail(image.data()));
    assert(rescue::ShotRetail(image.data()));
    for (int n:{0xF9390,0x9F825,0x31A004,0x15B082,0x6C1D0,0x6C1FB,0x6C232}) {
        image[n]^=1; assert(!rescue::ShotRetail(image.data()) && rescue::Retail(image.data())); image[n]^=1;
    }
    for (int n:{0x602F0,0x5AE00,0x162B30,0x1656F0,0x1A29AC,0x1A3325,0x5B2F3,0x9E400,0x9E7D0,0x167731,0x167755,
                0x9E590,0x9E740,0x1A98DF,0x1AA911,0x91508,0x3175E4,0x37DA30,0x191E40,0x14BE5D,0x162714,0x1A1997,0x1629D7,
                0x192259,0x1AD270,0x154174,0x63F60,0xDE247,0x1761FE,0x17620E}) {
        image[n]^=1; assert(!rescue::Retail(image.data())); image[n]^=1;
    }
    uint32_t object[0x338/4]{}, delay[10]{};
    object[0]=0x710778;
    object[0x330/4]=1;
    object[0x334/4]=16;
    object[0x8C/4+16]=reinterpret_cast<uintptr_t>(delay);
    delay[0]=0x72F0DC;
    std::memcpy(delay+2,&crispy::triggerGuid,8);
    float duration=14.f,elapsed=3.5f;
    std::memcpy(delay+8,&duration,4);
    std::memcpy(delay+9,&elapsed,4);
    auto check=[&](bool write){return crispy::CheckDelay(image.data(),reinterpret_cast<uintptr_t>(object),write);};
    assert(check(false));
    for (auto p:{object,object+0x330/4,object+0x334/4,delay,delay+2,delay+8}) {
        *p^=1; assert(!check(true)); *p^=1;
    }
    for (int offset:{0x5B2DC,0x1A98D0,0x32F108}) {
        image[offset]^=1; assert(!check(true)); image[offset]^=1;
    }
    assert(!std::memcmp(delay+9,&elapsed,4));
    assert(check(true) && !std::memcmp(delay+9,&duration,4));
    assert(object[0x334/4]==16);
    std::puts("PASS: retail rescue signatures, suppression, exclusion, retail delay, mismatch rejection, native action index retained.");
}
