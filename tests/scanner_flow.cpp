#include "../src/scanner_flow.hpp"
#include "../src/comms.hpp"
#include "../src/mission_focus.hpp"
#include <cassert>
#include <cstdio>
#include <limits>

using namespace vr::scanner;

static void CheckInput()
{
    Flow f;
    // A tap never passes the long-press threshold in input.cpp.
    assert(!f.Step(0,false,false,false,false,5).equip && f.phase==Phase::Idle);
    assert(f.Step(500,true,false,false,false,5).equip);
    assert(!f.Step(700,true,false,false,false,6).equip);
    assert(!f.Step(800,true,true,false,false,-1).sample && f.phase==Phase::Boot);
    assert(f.Step(1100,true,true,true,false,-1).sample);
    assert(f.Step(1120,true,true,true,true,-1).sample);
    assert(f.Step(1180,false,true,true,true,-1,false).sample);
    // A confirmed end or a lost target must not start a second air sample.
    assert(!f.Step(1800,true,true,true,false,-1).sample && f.phase==Phase::Done);
    assert(!f.Step(1900,true,true,true,false,-1).sample);
    assert(!f.Step(2000,false,true,true,false,-1).restore);
    assert(f.Step(2100,false,true,true,false,-1).restore && f.previous==5);
    assert(!f.Step(2110,false,true,true,false,-1).restore);
    assert(!f.Step(2500,false,false,false,false,5).restore && f.phase==Phase::Idle);

    // Release while the device is still switching, then a delayed equip.
    assert(f.Step(3000,true,false,false,false,6).equip);
    assert(!f.Step(3010,false,false,false,false,6).sample);
    assert(f.Step(3200,false,true,false,false,-1).restore && f.previous==6);
    assert(!f.Step(3210,false,false,false,false,6).restore);
    assert(f.Step(3300,true,true,true,false,-1).sample);
    assert(!f.Step(3400,false,true,true,true,-1).sample);
    assert(!f.Step(3410,true,true,true,true,-1).sample);
    assert(f.Step(3430,true,true,true,false,-1).sample);
    assert(!f.Step(3440,true,false,false,false,4).sample);
    assert(!f.Step(3500,true,true,true,false,-1).sample);

    f = {};
    assert(f.Step(10,true,true,true,false,-1).sample);
    assert(f.Step(20,true,true,true,true,-1).sample);
    assert(!f.Step(180,false,true,true,true,-1,false).sample);
    assert(!f.Step(190,true,true,true,false,-1).sample);
    assert(!f.Step(220,false,true,true,false,-1).sample);
    assert(f.Step(240,true,true,true,false,-1).sample);
    assert(!f.Step(260,true,true,false,false,-1).sample);
    assert(!f.Step(280,true,true,true,false,-1).sample);

    f = {};
    assert(f.Step(10,true,false,false,false,6).equip);
    assert(f.Step(60,true,true,true,false,-1).sample);
    f.Interrupt(100);
    assert(!f.Step(120,false,true,true,false,-1).sample);
    assert(f.Step(210,false,true,true,false,-1).restore && f.previous==6);
    f = {};
    assert(f.Step(0xfffffff0u,true,false,false,false,5).equip);
    assert(f.Step(4000,true,false,false,false,5).timedOut);
    assert(!f.Step(4100,true,true,true,false,-1).sample);
    f = {};
    assert(!f.Step(5,true,true,false,false,-1).sample);
    assert(f.Step(4005,true,true,false,false,-1).timedOut);
    f = {};
    assert(f.Step(0,true,true,true,false,-1).sample);
    assert(f.Step(4000,true,true,true,false,-1).timedOut);
    assert(!f.Step(4100,false,true,true,false,-1).restore);
    for (unsigned i=0; i<3; ++i)
        assert(f.Step(4200+i*850,false,true,true,false,-1).restore);
    assert(f.Step(6750,false,true,true,false,-1).timedOut && f.phase==Phase::Idle);
}

static void CheckTargets()
{
    const float eye[]={10,4,0}, forward[]={0,0,1}, back[]={0,0,-1};
    const float lo[]={10,-10,100}, hi[]={110,18,120}, centre[]={60,4,110};
    assert(RayHits(eye,forward,lo,hi,100));
    assert(!RayHits(eye,forward,lo,hi,99));
    assert(!RayHits(eye,back,lo,hi,300));
    assert(!RayHits(eye,forward,hi,lo,300));
    const float invalid=std::numeric_limits<float>::quiet_NaN();
    const float bad[]={0,invalid,100};
    assert(!RayHits(eye,forward,bad,hi,300));
    assert(!RayHits(eye,forward,lo,hi,invalid));
    const float cone=.07f;
    float end[3];
    bool direct=false;
    assert(SightLine(eye,forward,centre,lo,hi,300,cone,end,direct) && direct);
    const float error=std::atan2(50.f,110.f)-std::atan2(end[0]-eye[0],end[2]);
    assert(error>0 && error<cone);
    assert(std::fabs(std::hypot(end[0]-eye[0],end[2])-300.f)<.001f);
    // A box edge within range cannot pull a distant centre into range.
    assert(SightLine(eye,forward,centre,lo,hi,105,cone,end,direct) && !direct);
    assert(end[0]==eye[0] && end[2]==105);
    const float left[]={9,4,0};
    assert(SightLine(left,forward,centre,lo,hi,300,cone,end,direct) && !direct);
    assert(end[0]==left[0] && end[2]==300);
    assert(!SightLine(eye,forward,bad,lo,hi,300,cone,end,direct));
    assert(!SightLine(eye,forward,centre,lo,hi,300,0,end,direct));
    // A large box behind a small collectible must not beat the smaller
    // native centre angle just because the ray grazes the larger box.
    const auto score=[](float x,float z,float halfWidth,float cone) {
        const float from[]={0,0,0}, gaze[]={0,0,1}, c[]={x,0,z};
        const float a[]={x-halfWidth,-10,z-10}, b[]={x+halfWidth,10,z+10};
        bool hit=false;
        float ray[3];
        assert(SightLine(from,gaze,c,a,b,500,cone,ray,hit));
        return std::fabs(std::atan2(x,z)-std::atan2(ray[0],ray[2]));
    };
    constexpr float loreCone=.26179939f;
    const float small=score(14,190,12,loreCone);
    assert(small<score(50,210,65,loreCone));
    assert(small<score(75,210,90,loreCone));
    assert(small<score(32,150,35,.72f)); // character or corpse
    assert(score(75,210,90,loreCone)<loreCone); // direct edge assistance remains
    float pitch;
    assert(DownwardPitch(-.9f,pitch) && pitch>1.047f);
    assert(DownwardPitch(.9f,pitch) && pitch<0);
    assert(!DownwardPitch(invalid,pitch));
}

static void CheckTerminal()
{
    using namespace vr::comms;
    Terminal target{};
    const float eye[]={-9111,161,1874},forward[]={0,-.4472136f,-.8944272f},away[]={0,0,1};
    float lo[]={-9261,-49,1604},hi[]={-8961,251,1904};
    assert(target.Locate(eye,away,lo,hi) && !target.aimed);
    lo[0]+=50;
    assert(!target.Locate(eye,forward,lo,hi));
    lo[0]-=50;
    assert(target.Locate(eye,forward,lo,hi) && target.aimed);
    target.object=42;
    Hold hold{};
    assert(!hold.Step(10,true,true,false,false,target) && !hold.claimed);
    assert(!hold.Step(100,true,true,true,true,target)); // blocked by a wall
    target.visible=true;
    target.aimed=false;
    assert(!hold.Step(200,true,true,true,true,target) && hold.fraction==0);
    target.aimed=true;
    assert(!hold.Step(250,true,true,true,false,target) && !hold.claimed); // primary requested, laser still off
    assert(!hold.Step(300,true,false,true,true,target) && !hold.claimed);
    // No flat-screen standing box or interaction-range gate. The player
    // must see a full native beam pass before the mission can advance.
    assert(!hold.Step(310,true,true,true,true,target) && hold.Sweeping());
    float beam[3]{};
    assert(hold.BeamTarget(beam) && beam[1]>station[1]);
    assert(!hold.Step(310+sweepMs/2,true,true,true,true,target));
    assert(hold.BeamTarget(beam) && std::fabs(beam[1]-station[1])<.01f);
    assert(!hold.Step(309+sweepMs,true,true,true,true,target) && !hold.sent);
    assert(hold.Step(310+sweepMs,true,true,true,true,target) && hold.fraction==1.f);
    assert(!hold.BeamTarget(beam) && !hold.Step(311+sweepMs,true,true,true,true,target));
    assert(!hold.Step(312+sweepMs,false,true,false,false,target) && !hold.claimed);
    // Leaving the target, releasing X, or losing the native pass cancels it.
    assert(!hold.Step(2000,true,true,true,true,target) && hold.Sweeping());
    assert(!hold.Step(2600,true,true,true,true,Terminal{}) && !hold.Sweeping());
    assert(!hold.Step(2700,true,true,true,true,target) && hold.fraction==0);
    assert(!hold.Step(2750,true,true,false,false,target) && !hold.Sweeping());
    hold.Step(2800,false,true,false,false,target);
    // A lore scan in progress is never redirected.
    assert(!hold.Step(2900,true,true,true,true,Terminal{},true) && hold.nativeSample);
    assert(!hold.Step(2950,true,true,true,true,target) && !hold.claimed);
    const float room[]={-9111,190,2054}, wide[]={.766f,0,-.643f};
    const float beyond[]={-9111,190,2110}, behind[]={-9111,190,1670};
    assert(target.Locate(room,wide,lo,hi) && target.aimed); // 3 m away, 50 degrees off centre
    assert(target.Locate(room,away,lo,hi) && !target.aimed);
    assert(target.Locate(beyond,wide,lo,hi) && !target.aimed);
    assert(target.Locate(behind,away,lo,hi) && !target.aimed);
    std::puts("Comm Center: room-side aim, LOS, full laser sweep, cancellation, one scan per hold and lore priority passed.");
}

static void CheckMissionUse()
{
    using namespace vr::mission;
    const float head[]={0,0,0}, forward[]={0,0,1};
    const float hands[][3]={{300,0,0},{0,-110,90}};
    const Item& crane=items[0];
    const Item& card=items[10];
    assert(!crane.card && card.card);
    vr::comms::Terminal live{1,{0,-160,100},true,true,true,false};
    auto test=[&](const float (*tracked)[3],int count) {
        Target best;
        best.Consider(card,live,head,forward,tracked,count);
        return best.state.Ready();
    };
    // A floor card is well below the old centre ray. A near hand on
    // either side works without needing to bend the headset that far.
    assert(!test(nullptr,0) && !test(hands,1));
    assert(test(hands,2) && test(hands+1,1));
    live.close=false;
    assert(!test(hands,2));
    live.close=true;
    live.visible=false;
    assert(!test(hands,2));
    live.visible=true;
    live.standing=false;
    assert(!test(hands,2));
    live.standing=true;
    live.centre[2]=-1;
    assert(!test(hands,2));
    live.centre[1]=-58;
    live.centre[2]=100;
    assert(!test(nullptr,0));
    live.centre[1]=-57;
    assert(test(nullptr,0));
    Target panel;
    panel.Consider(crane,live,head,forward,nullptr,0);
    assert(panel.state.Ready() && panel.item==&crane);
    // A blocked centre target must not take precedence over a usable panel.
    live.centre[1]=0;
    live.visible=false;
    panel.Consider(card,live,head,forward,nullptr,0);
    assert(panel.item==&crane);
    std::puts("Mission Use: floor reach, gaze boundary, native gates and selection passed.");
}

int main()
{
    CheckMissionUse();
    CheckTerminal();
    CheckInput();
    CheckTargets();
    std::puts("Scanner input, timing, targeting and pitch tests passed.");
}
