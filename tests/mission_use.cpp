// Run the real focus selection and Use callback against an in-memory scene.
#include "../src/focus.cpp"
#include "../src/monitor_view.hpp"
#include <cassert>
#include <fstream>

static void CheckHallScreens()
{
    using namespace vr::monitor;
    struct Asset { const char* map; int offset; int layer; };
    constexpr Asset assets[]={
        {"ONEOFTHM",12620484,kHallLayer}, {"SIDETRCK",11865212,kHallLayer},
        {"MUTATION",12363680,kHallLayer}, {"ILLUMIN",13077888,kHallLayer+1},
        {"DR_CRAY",13693884,kHallLayer}
    };
    for (const auto& asset:assets)
    {
        std::ifstream file(std::string("../Area 51 Game/AREA-51/LEVELS/CAMPAIGN/")+asset.map+"/RESOURCE.000",
                           std::ios::binary);
        assert(file.seekg(asset.offset+1236));
        BYTE data[25*sizeof(Vertex)];
        assert(file.read(reinterpret_cast<char*>(data),sizeof data));
        assert(HallScreen(data,sizeof data)==asset.layer);
        assert(HallScreen(data,sizeof data-1)==-1);
        std::memcpy(data+sizeof(Vertex),data,sizeof(Vertex));
        assert(HallScreen(data,sizeof data)==-1);
    }
    std::puts("PASS: verified both hallway monitor meshes in five retail maps.");
}

static void CheckCrayScreens()
{
    using namespace vr::monitor;
    std::vector<BYTE> smp;
    int width=0,height=0;
    assert(vr::focus::ReadFocusXbmp("HUD_RETICLE_000.XBMP",smp,width,height,L"../Area 51 Game/AREA-51/"));
    assert(width==16 && height==32 && smp.size()==2048);
    const std::string path="../Area 51 Game/AREA-51/LEVELS/CAMPAIGN/";
    std::ifstream security(path+"ILLUMIN/RESOURCE.000",std::ios::binary);
    int n=0;
    for (int offset:{4404,4820,5236,5652}) {
        Vertex grid[9];
        assert(security.seekg(12746628+offset));
        assert(security.read(reinterpret_cast<char*>(grid),sizeof grid));
        assert(Flatten(reinterpret_cast<BYTE*>(grid),sizeof grid)==kSecurity+n);
        for (const auto& v:grid) assert(v.z==grid[0].z && v.nz==-1.f);
        ++n;
    }
    std::puts("PASS: all four ILLUMIN security screen layers have flat depth.");
    struct Mesh { const char* map; int offset; };
    constexpr Mesh screens[]={{"ONEOFTHM",15022672},{"SIDETRCK",14408780},
        {"MUTATION",14643976},{"MUTATION",14693780},{"DR_CRAY",16035912}};
    for (const auto& screen:screens) {
        std::ifstream f(path+screen.map+"/RESOURCE.000",std::ios::binary);
        for (int layer=0;layer<4;++layer) {
            float vertices[4][12];
            assert(f.seekg(screen.offset+47412+layer*288));
            assert(f.read(reinterpret_cast<char*>(vertices),sizeof vertices));
            for (auto& v:vertices) { v[3]*=3; v[7]*=3; }
            auto* data=reinterpret_cast<BYTE*>(vertices);
            assert(CrayVideo(data,sizeof vertices)==(layer==0));
            assert(!CrayVideo(data,sizeof vertices-1));
            vertices[1][8]=.5f;
            assert(!CrayVideo(data,sizeof vertices));
        }
    }
    constexpr Mesh grids[]={{"LASTSTND",10402412+7220},{"DR_CRAY",13468084+1780},
                           {"DR_CRAY",13468084+5876}};
    for (const auto& grid:grids) {
        std::ifstream f(path+grid.map+"/RESOURCE.000",std::ios::binary);
        Vertex vertices[9];
        assert(f.seekg(grid.offset));
        assert(f.read(reinterpret_cast<char*>(vertices),sizeof vertices));
        const int layer=Flatten(reinterpret_cast<BYTE*>(vertices),sizeof vertices);
        assert(layer==(&grid==&grids[2] ? kCrayNoise : 0));
        for (auto& v:vertices) assert(v.z==vertices[0].z && v.nz==-1.f);
    }
    std::puts("PASS: five animated Cray screens, including reversed UVs, and both large displays.");
}

static const vr::mission::Item* current;
static bool control=true, wheelOpen=false, looking=true, mirrorTrigger=true;
static float platformOffset=0, floorShift=0, headUp=50;
static bool panelExists=true;
static bool roomPresent=false,barrierPresent=false,corePrepsPresent=true;
alignas(16) static unsigned char object[0x1F0]{}, overlap[0x1F0]{};
static std::wstring testDirectory;
static unsigned long long action;
static bool green;
static const char* label;

namespace vr {
void LogWrite(LogLevel, const char*, ...) {}
const Config& GetConfig() { static Config cfg; return cfg; }
std::wstring ModuleDirectory() { return testDirectory; }
namespace sight {
void DrawBoxesEx(IDirect3DDevice9*,const Box*,int,unsigned,bool,bool) {}
}
namespace wheel {
bool IsOpen() { return wheelOpen; }
void DrawTerminalLabel(IDirect3DDevice9*,const float*,const char*,bool ready,float,const char* title)
{
    green=ready;
    label=title;
}
}
static int doorPresses=0; static bool doorUsed=false;
namespace energy_door { bool Toggle() { if (doorUsed) ++doorPresses; return doorUsed; } }
namespace scanner {
bool GetLockedScanBox(gamestate::LoreBox&) { return false; }
}
namespace gamestate {
int confirmations=0, returnRequests=0;
int lunarErrors=0;
static bool lunarKnown=false;
static mission::LunarProgress lunar{};
bool ReadLunarProgress(mission::LunarProgress& out) {
    if (!lunarKnown) return false;
    out=lunar;
    return true;
}
bool lastRecall=false;
bool StartHangarReturn(bool call) { ++returnRequests; lastRecall=call; return true; }
static bool commAccepted=false;
static int commScans=0, commReports=0;
static CommReport commReportResult=CommReport::Waiting;
uintptr_t CurrentPlayer() { return 1; }
bool StaticObjectAt(uint64_t guid, const float at[3]) {
    return current && current->guid==guid && mission::Distance2(at,current->position)==0;
}
bool StartCommScan(uintptr_t terminal) {
    assert(terminal==reinterpret_cast<uintptr_t>(object));
    ++commScans;
    return commAccepted;
}
CommReport StartCommReport() { ++commReports; return commReportResult; }
void PlayCue(Cue cue) {
    if (cue==Cue::EmptySocket) { ++lunarErrors; return; }
    assert(cue==Cue::Terminal); ++confirmations;
}
bool PlayerBounds(float feet[3],float& top)
{
    std::memcpy(feet,current->position,sizeof current->position);
    feet[1]+=floorShift-125;
    top=feet[1]+170;
    return true;
}
int HoldsScanner() { return 0; }
int GetLoreObjects(LoreBox*,int) { return 0; }
bool CanReadLoreObjects() { return false; }
bool PlayerHasControl() { return control; }
static bool genericFocus=false;
int GetFocusObjects(LoreBox* out,int max)
{
    if (!genericFocus || max<=0) return 0;
    out->object=reinterpret_cast<uintptr_t>(object);
    for (int i=0;i<3;++i) out->min[i]=out->max[i]=current->position[i];
    if (max>=2 && overlap[0x168]) {
        out[1]=*out;
        out[1].object=reinterpret_cast<uintptr_t>(overlap);
        return 2;
    }
    return 1;
}
bool GetScanObjectBounds(unsigned long long guid, LoreBox& box)
{
    if (guid==mission::gravityRoom) return roomPresent;
    if (guid==mission::gravityWalls[1]) return barrierPresent;
    if (guid==mission::exitCorePreps) return corePrepsPresent;
    for (const auto& p:mission::controls)
        if (current==&p.button && guid==p.trigger && panelExists) {
            box.object=reinterpret_cast<uintptr_t>(overlap);
            return true;
        }
    if (current->spatialSwitch && guid==current->action && mirrorTrigger) {
        box.object=reinterpret_cast<uintptr_t>(overlap);
        return true;
    }
    if (current->guid!=guid) return false;
    box.object=reinterpret_cast<uintptr_t>(object);
    for (int i=0;i<3;++i)
    {
        box.min[i]=current->position[i]-150;
        box.max[i]=current->position[i]+150;
    }
    box.min[1]+=platformOffset;box.max[1]+=platformOffset;
    return true;
}
}
namespace stereo {
bool IsActive() { return true; }
bool GetGameCamera(D3DMATRIX*,D3DMATRIX*) { return false; }
unsigned FrameNumber() { return 12; }
bool GetEyeFrame(D3DMATRIX*,D3DMATRIX*,D3DMATRIX*) { return false; }
bool GetHeadWorld(float p[3], float axes[3][3])
{
    std::memcpy(p,current->position,sizeof current->position);
    p[1]+=headUp;
    const bool terminal=current->guid==comms::terminalId;
    p[2]+=terminal ? 300.f : -120.f;
    axes[2][0]=axes[2][1]=0;
    axes[2][2]=(looking!=terminal) ? 1.f : -1.f;
    return true;
}
bool GetHandWorld(int,float*,float*,float*,bool,ControllerAxes*) { return false; }
}
}

static void CheckCommFeedback()
{
    using namespace vr;
    using namespace vr::focus;
    for (const auto& item:mission::items)
        if (item.guid==comms::terminalId) current=&item;
    assert(current->guid==comms::terminalId);
    action=current->action;
    g_terminalVerified=true;
    object[0x168]=object[0x17C]=1;
    object[0x188]=object[0x18C]=0;
    const int confirmations=gamestate::confirmations;
    bool completed=false;
    assert(!TerminalScan(true,true,true,false,completed) && !completed);
    assert(!TerminalScan(true,true,true,true,completed) && !completed);
    float beam[3]{};
    assert(TerminalBeamTarget(beam) && gamestate::commScans==0 && gamestate::commReports==0);
    g_commHold.startedAt=GetTickCount()-comms::sweepMs;
    assert(!TerminalScan(true,true,true,true,completed) && !completed);
    assert(gamestate::commScans==1 && !g_scanFlashUntil && !g_commReportDeadline);
    TerminalScan(false,true,false,false,completed);
    gamestate::commAccepted=true;
    assert(!TerminalScan(true,true,true,true,completed) && !completed);
    g_commHold.startedAt=GetTickCount()-comms::sweepMs;
    assert(TerminalScan(true,true,true,true,completed) && completed);
    assert(!TerminalBeamTarget(beam));
    assert(gamestate::commScans==2 && g_scanFlashUntil && g_commReportDeadline);
    assert(gamestate::confirmations==confirmations+1);
    assert(TerminalScan(true,true,true,true,completed) && !completed && gamestate::commReports==1);
    gamestate::commReportResult=gamestate::CommReport::Started;
    TerminalScan(false,true,false,false,completed);
    assert(!g_commReportDeadline && gamestate::commReports==2);
    assert(gamestate::commScans==2 && gamestate::confirmations==confirmations+1);
    std::puts("PASS: Comm Center sweeps before native activation and then schedules one report.");
}

static void CheckResearchDesk()
{
    using namespace vr;
    using namespace vr::focus;
    current=&mission::researchDesk;
    action=current->action;
    g_terminalVerified=true;
    const mission::Item* rings[2]{};
    float centres[2][3]{};
    assert(current->circle && !current->label && !current->ringColor && current->viewRange==800.f);
    assert(!current->areaUse && !mission::ScriptedPanel(current));
    object[0x188]=object[0x18C]=0;
    assert(LiveCircles(rings,centres,2)==1 && rings[0]->guid==current->guid);
    assert(centres[0][0]==-15050 && centres[0][1]==2400 && centres[0][2]==-9425);
    auto noText=[] {
        label=nullptr;
        Draw(reinterpret_cast<IDirect3DDevice9*>(object));
        assert(!label);
    };
    noText();
    assert(!BeginMissionUse());
    object[0x188]=1;
    noText();
    assert(!BeginMissionUse()); // close, but on the visitor's side of #517
    object[0x18C]=1;
    noText();
    const auto t=MissionTarget();
    assert(t.item && t.state.Ready());
    // Sweep a full turn at five pitches from the operator's side, no hands.
    const float eye[]={-15210,2370,-9425};
    for (int yaw=0;yaw<360;yaw+=5) for (int pitch=-90;pitch<=90;pitch+=45) {
        const float a=yaw*.017453293f,b=pitch*.017453293f;
        const float dir[]={std::cos(a)*std::cos(b),std::sin(b),std::sin(a)*std::cos(b)};
        mission::Target offAxis{};
        offAxis.Consider(*current,t.state,eye,dir,nullptr,0);
        assert(offAxis.state.Ready());
    }
    looking=false;
    assert(BeginMissionUse() && g_pressedAction==0x94CA6C5AE5B9DC00ull);
    object[0x18C]=0;
    assert(UseHeadLook(object)==2); // stepped away before the game consumed X
    object[0x18C]=1;
    assert(BeginMissionUse() && UseHeadLook(object)==1 && UseHeadLook(object)==0);
    looking=true;
    object[0x168]=0; // TestPress turns #519 off
    assert(!LiveCircles(rings,centres,2) && !BeginMissionUse());
    object[0x168]=1;
    object[0x17C]=0;
    assert(!LiveCircles(rings,centres,2) && !BeginMissionUse());
    object[0x17C]=1;
    NoteUseTap();
    std::puts("PASS: Echelon 4 ring without text, 360 head poses without hand aim, native gates, single X facing away and auto-off.");
}

static void CheckLadder()
{
    using namespace vr;
    using namespace vr::focus;
    current=&mission::ladderControl;
    assert(current->circle && !current->label && !current->ringColor && current->viewRange==1200.f);
    const mission::Item* rings[2]{};
    float at[2][3]{};
    action=0;
    assert(!LiveCircles(rings,at,2) && !BeginMissionUse()); // MAINTENANCE_FALSE
    action=current->action;
    object[0x188]=object[0x18C]=0;
    assert(LiveCircles(rings,at,2)==1 && rings[0]->guid==current->guid);
    assert(at[0][0]==-11733 && at[0][1]==2325 && at[0][2]==-16225);
    assert(!BeginMissionUse());
    object[0x188]=1;
    assert(!BeginMissionUse());
    object[0x18C]=1;
    object[0x17C]=0;
    assert(!LiveCircles(rings,at,2) && !BeginMissionUse());
    object[0x17C]=1;
    looking=false;
    assert(BeginMissionUse() && g_pressedAction==0x94CA625B0E3FA800ull);
    assert(g_pressed.state.centre[0]==-11725 && UseHeadLook(object)==1 && UseHeadLook(object)==0);
    object[0x168]=0;
    assert(!LiveCircles(rings,at,2) && !BeginMissionUse());
    object[0x168]=1;
    looking=true;
    NoteUseTap();
    std::puts("PASS: stairwell ladder one yellow ring, no text, no aim, locked, position, visibility and removal.");
}

static int StoreThroughStub(unsigned char* p,unsigned char* s,int close)
{
        unsigned char* o=object;
        int keptA=0,keptC=0; unsigned char flag=0;
        __asm {
            push ebx
            push edi
            push esi
            mov ebx,o
            mov edi,p
            mov eax,s
            mov ecx,close
            mov edx,1
            xor esi,esi
            cmp edx,esi
            call vr::focus::StoreClose
            setne flag
            mov keptA,eax
            mov keptC,ecx
            pop esi
            pop edi
            pop ebx
        }
        assert(flag==1 && keptA==int(reinterpret_cast<uintptr_t>(s)) && keptC==close); // flags and registers kept
        return *reinterpret_cast<int*>(object+0x188);
}

// v0.1.149: low items and terminals are used standing, without crouching.
static void CheckLowReach()
{
    using namespace vr;
    using namespace vr::focus;
    // The rule itself, standing with the eyes 165 cm above the floor.
    const float feet[3]={0,0,0}, eye[3]={0,165,0};
    int gained=0;
    for (int height=0;height<=120;height+=10) for (int away=20;away<200;away+=10) {
        const float at[3]={0,float(height),float(away)};
        assert(low::InReach(at,feet,feet,200.f));
        gained+=std::sqrt((165.f-height)*(165.f-height)+float(away*away))>=200.f;
        for (int pitch=-85;pitch<=60;pitch+=5) {   // looking anywhere up or down
            const float a=pitch*.017453293f, dir[3]={0,std::sin(a),std::cos(a)};
            float rank=0;
            assert(low::Facing(at,eye,dir,rank));
        }
        const float back[3]={0,0,-1}, side[3]={1,0,.2f};
        float rank=0;
        assert(!low::Facing(at,eye,back,rank));
        if (away>low::kAtFeet) assert(!low::Facing(at,eye,side,rank));
    }
    assert(gained>0);
    const float far_[3]={0,0,201}, below[3]={0,-250,50}, above[3]={0,150,50}, near_[3]={0,10,50};
    assert(!low::InReach(far_,feet,feet,400.f) && !low::InReach(below,feet,feet,200.f));
    assert(!low::InReach(above,feet,feet,200.f) && !low::InReach(near_,feet,feet,0.f));  // scan-only points

    // The game's store, through the same naked stub the game calls.
    alignas(16) static unsigned char player[0x60]{}, state[0x70]{};
    const mission::Item* card=nullptr;
    for (const auto& item:mission::items) if (item.guid==0xAE5A8B1ABF671800ull) card=&item;
    assert(card);
    current=card; action=card->action;
    static unsigned char saved[sizeof object];
    std::memcpy(saved,object,sizeof object);
    const float limit=200.f;
    std::memcpy(state+0x58,&limit,4);
    auto put=[&](unsigned long long guid,float height,float away) {
        const float at[3]={card->position[0],card->position[1],card->position[2]};
        const float stand[3]={at[0],at[1]-height,at[2]-away};
        std::memcpy(object+8,&guid,8);
        std::memcpy(object+0x40,at,12);
        std::memcpy(player+0x40,stand,12);
    };
    auto store=[&](int close) { return StoreThroughStub(player,state,close); };
    headUp=165; // the head mock stands 120 cm away along the floor
    put(card->guid,0,190);
    assert(store(0)==1 && store(1)==1);
    put(card->guid,0,390); assert(store(0)==1);  // leaned in: the head is close, the body is not
    put(card->guid,-150,100); assert(store(0)==0 && store(1)==1);
    put(card->guid,300,100); assert(store(0)==0);
    control=false; put(card->guid,0,100); assert(store(0)==0); control=true;
    // Lifts and scripted panels keep the game's own reach.
    int kept=0;
    auto native=[&](unsigned long long guid) {
        put(guid,0,100);
        assert(mission::OwnRules(guid) && store(0)==0 && store(1)==1);
        ++kept;
    };
    for (const auto& s:mission::liftStops) native(s.guid);
    for (const auto& p:mission::controls) native(p.button.guid);
    for (const auto& i:mission::items) if (i.spatialSwitch) native(i.guid);
    assert(kept==12);

    // Look straight over the key card: no gaze press, but a tap takes it.
    put(card->guid,0,120);
    object[0x168]=object[0x17C]=object[0x188]=object[0x18C]=1;
    gamestate::genericFocus=true;
    looking=true;
    assert(!BeginMissionUse());
    assert(BeginLowUse() && g_pressed.item==card && g_pressedAction==card->action);
    assert(FocusOverride(reinterpret_cast<uintptr_t>(object))==1);
    assert(UseHeadLook(object)==1 && UseHeadLook(object)==0); // one press only
    looking=false; assert(!BeginLowUse()); looking=true;      // facing away
    for (int gate:{0x168,0x17C,0x188,0x18C}) {                // the game's own gates
        object[gate]=0; assert(!BeginLowUse()); object[gate]=1;
    }
    wheelOpen=true; assert(!BeginLowUse()); wheelOpen=false;
    control=false; assert(!BeginLowUse()); control=true;
    headUp=20; assert(!BeginLowUse());                        // at eye level: normal aim
    headUp=165;
    put(mission::liftStops[0].guid,0,120); assert(!BeginLowUse());
    // Any other low point works too, without being listed in the mod.
    put(0x1234ull,0,120); assert(BeginLowUse() && !g_pressed.item && UseHeadLook(object)==1);

    // Retail bytes at the patch site.
    std::ifstream exe("../Area 51 Game/AREA-51/A51.exe",std::ios::binary);
    std::vector<unsigned char> image((std::istreambuf_iterator<char>(exe)),{});
    int hits=0;
    for (size_t k=0;k+sizeof closeStore<=image.size();++k)
        if (image[k]==0x3B && !std::memcmp(&image[k],closeStore,sizeof closeStore)) ++hits;
    assert(hits==1);

    std::memcpy(object,saved,sizeof object);
    gamestate::genericFocus=false;
    headUp=50;
    g_holdFocusObject=0;
    NoteUseTap();
    std::puts("PASS: low items and terminals: reach along the floor, any head pitch, single press, lifts and native gates kept.");
}

// SIDETRCK "Life or Death" arm room: console in both states, then the door.
static void CheckArmRoom()
{
    using namespace vr;
    using namespace vr::focus;
    const mission::Item* rings[4]{};
    float at[4][3]{};
    object[0x168]=object[0x17C]=object[0x188]=object[0x18C]=1;
    for (const auto* item:{&mission::armConsoleLocked,&mission::armConsole,&mission::maintenanceDoor}) {
        current=item; action=item->action;
        assert(item->circle && !item->label && !item->ringColor && !mission::Lift(*item));
        assert(mission::RingSize(*item)==.5f && item->ringScale==1.f);
        object[0x17C]=object[0x188]=object[0x18C]=0;             // seen before you reach it
        assert(LiveCircles(rings,at,4)==1 && rings[0]->guid==item->guid && rings[0]->action==item->action); // one ring, never two
        for (int k=0;k<3;++k) assert(at[0][k]==item->position[k]);
        object[0x17C]=object[0x188]=object[0x18C]=1;
        assert(BeginMissionUse() && g_pressed.item && g_pressed.item->guid==item->guid && g_pressedAction==item->action && UseHeadLook(object)==1);
        object[0x168]=0; assert(!LiveCircles(rings,at,4)); object[0x168]=1; // off, or not on yet
    }
    g_holdFocusObject=0;
    NoteUseTap();
    std::puts("PASS: Life or Death console (both uses) and maintenance door, one yellow ring each, no text.");
}

static void CheckGate()
{
    using namespace vr;
    using namespace vr::focus;
    current=&mission::gateControls;
    assert(current->circle && !current->label && !current->ringColor && current->viewRange==1200.f);
    assert(!current->areaUse && !mission::ScriptedPanel(current));
    const mission::Item* rings[2]{};
    float at[2][3]{};
    action=0;
    assert(!LiveCircles(rings,at,2) && !BeginMissionUse()); // not this panel's positive state
    action=current->action;
    object[0x188]=object[0x18C]=0;
    assert(LiveCircles(rings,at,2)==1 && rings[0]->guid==current->guid);
    assert(at[0][0]==5882 && at[0][1]==-6010 && at[0][2]==8985);
    assert(!BeginMissionUse()); // beyond the native 2 m
    object[0x188]=1;
    assert(!BeginMissionUse());
    object[0x18C]=1;
    object[0x17C]=0;
    assert(!LiveCircles(rings,at,2) && !BeginMissionUse()); // no line of sight
    object[0x17C]=1;
    looking=false; // facing away, no hand aim
    assert(BeginMissionUse() && g_pressedAction==0xC4CD78989214B800ull);
    assert(UseHeadLook(object)==1 && UseHeadLook(object)==0);
    object[0x168]=0; // Pos TurnOff: #427 turns itself off after the press
    assert(!LiveCircles(rings,at,2) && !BeginMissionUse());
    object[0x168]=1;
    looking=true;
    NoteUseTap();
    std::puts("PASS: CAVES gate controls one yellow ring, no text, no aim, range, sight line and removal.");
}

static void CheckDoorShield()
{
    using namespace vr;
    using namespace vr::focus;
    current=&mission::doorShield; action=current->action;
    object[0x168]=object[0x17C]=object[0x188]=object[0x18C]=1;
    bool local=true;
    NoteUseTap();
    // First use: the game runs its own action.
    assert(BeginMissionUse(&local) && !local && g_pressedAction==action && !doorPresses);
    doorUsed=true;
    const int cues=gamestate::confirmations;
    NoteUseTap();
    for (int i=1;i<4;++i) assert(BeginMissionUse(&local) && local && doorPresses==i && gamestate::confirmations==cues+i);
    const mission::Item* rings[2]; float at[2][3];
    assert(!LiveCircles(rings,at,2)); // no rings in the alien base
    object[0x17C]=0;
    assert(!BeginMissionUse(&local) && doorPresses==3); // not through a wall
    object[0x17C]=1; doorUsed=false;
    NoteUseTap();
    std::puts("PASS: the shield terminal is native once, then ours, without a ring.");
}

static void CheckLunar()
{
    using namespace vr;
    using namespace vr::focus;
    using namespace vr::mission;
    const float below[]={-7725,-800,-24675}, first[]={-7724,-650,-24666};
    assert(LunarProgress::Placed(below)==0 && LunarProgress::Placed(first)==1);
    assert(LunarProgress::Placed(lunarSocket.position)==-1);
    current=&lunarSocket; action=current->action;
    gamestate::lunarKnown=true;
    auto& status=gamestate::lunar;
    bool local=false;
    for (bool aFirst:{false,true}) {
        const int errors=gamestate::lunarErrors;
        status={true,true,0};
        assert(status.Collected()==0 && status.Empty());
        NoteUseTap();
        assert(BeginMissionUse(&local) && local && !g_pressed.item);
        assert(gamestate::lunarErrors==errors+1);
        object[0x17C]=0;
        assert(!BeginMissionUse(&local) && !local && gamestate::lunarErrors==errors+1);
        object[0x17C]=1;
        status.a=!aFirst; status.b=aFirst;
        assert(status.Collected()==1 && !status.Empty());
        assert(BeginMissionUse(&local) && !local && UseHeadLook(object)==1);
        status.installed=1;
        assert(status.Collected()==1 && status.Empty());
        assert(BeginMissionUse(&local) && local && gamestate::lunarErrors==errors+2);
        status.a=status.b=false;
        assert(status.Collected()==2 && !status.Empty());
        assert(BeginMissionUse(&local) && !local && UseHeadLook(object)==1);
        status={true,true,-1}; // no reliable evidence for intercepting Use
        assert(BeginMissionUse(&local) && !local && UseHeadLook(object)==1);
        assert(gamestate::lunarErrors==errors+2);
    }
    gamestate::lunarKnown=false;
    std::puts("PASS: lunar 0/2, 1/2 and 2/2, empty error once per tap, early install, unknown state fallback.");
    const Item* rings[4]{};
    float at[4][3]{};
    looking=false;
    auto& state=*reinterpret_cast<int*>(object+0x164);
    g_saucerStateVerified=true;
    for(const auto* panel:{&lunarBatteryA,&lunarBatteryB,&lunarSocket,&lunarLaunch}) {
        current=panel; action=panel->action;
        assert(!current->label && !ScriptedPanel(current) && !current->ringColor);
        if (panel==&lunarLaunch) {
            state=-1;
            gamestate::genericFocus=true;
            assert(!LiveCircles(rings,at,4) && !BeginMissionUse());
            gamestate::genericFocus=false;
        }
        state=1;
        for(int n=0;n<(panel==&lunarSocket ? 2 : 1);++n) {
            assert(LiveCircles(rings,at,4)==1 && rings[0]->guid==panel->guid);
            assert(BeginMissionUse() && g_pressedAction==action);
            assert(UseHeadLook(object)==1 && UseHeadLook(object)==0);
            object[0x168]=0;
            assert(!LiveCircles(rings,at,4) && !BeginMissionUse());
            object[0x168]=1;
        }
        object[0x17C]=0;
        assert(!LiveCircles(rings,at,4) && !BeginMissionUse());
        object[0x17C]=1;
    }
    looking=true;
    NoteUseTap();
    std::puts("PASS: lunar battery route either order, two socket presses, no aim or text, locked and ready launch states.");
}

static void CheckHangar()
{
    using namespace vr;
    using namespace vr::focus;
    std::ifstream exe("../Area 51 Game/AREA-51/A51.exe",std::ios::binary);
    std::vector<unsigned char> bytes(0xB1324);
    assert(exe.read(reinterpret_cast<char*>(bytes.data()),bytes.size()));
    assert(SaucerStateLayout(bytes.data()));
    bytes[0xB12E8]^=1;
    assert(!SaucerStateLayout(bytes.data()));
    const auto& lift=mission::hangarLift;
    comms::Terminal live{};
    live.object=1;
    live.close=live.standing=live.visible=true;
    std::memcpy(live.centre,lift.position,sizeof live.centre);
    float head[]={-16700,2190,-12965};
    float slanted[]={.8f,.6f,0};
    const float away[]={0,0,-1},hand[1][3]={{-16700,2180,-12870}};
    auto ready=[&](const float* forward,bool reach) {
        mission::Target t{};
        t.Consider(lift,live,head,forward,hand,reach ? 1 : 0);
        return t.item && t.state.Ready();
    };
    slanted[0]=.64f; slanted[2]=.48f; // 53 degrees sideways and 37 up
    assert(ready(slanted,false));
    assert(ready(away,false) && ready(away,true));
    live.close=false; assert(!ready(slanted,true)); live.close=true;
    live.visible=false; assert(!ready(slanted,true)); live.visible=true;
    live.standing=false; assert(!ready(slanted,true));
    std::puts("PASS: hangar lift requires no gaze or hand aim; retains range, standing and visibility checks.");

    const mission::Item* rings[4]{};
    float centres[4][3]{};
    g_terminalVerified=true;
    gamestate::genericFocus=true;
    current=&mission::ufoFire;
    action=current->action;
    auto& state=*reinterpret_cast<int*>(object+0x164);
    state=-1; // same action even before #180 changes the state
    assert(!LiveCircles(rings,centres,4) && !BeginMissionUse());
    state=1;
    g_saucerStateVerified=false;
    assert(!LiveCircles(rings,centres,4) && !BeginMissionUse());
    g_saucerStateVerified=true;
    assert(LiveCircles(rings,centres,4)==1 && rings[0]->guid==current->guid);
    assert(BeginMissionUse());
    state=-1; assert(UseHeadLook(object)==2);
    state=1; assert(UseHeadLook(object)==1 && UseHeadLook(object)==0);
    gamestate::genericFocus=false;
    for (const auto* panel:{&lift,&mission::ufoAccess,&mission::ufoCharge,&mission::ufoFire,&mission::topHat,&mission::saucerLift}) {
        current=panel;
        action=current->action;
        assert(!panel->label);   // rings only, no text
        assert(HideHangarLiftLabel()==(panel==&lift));
        const bool ringed=!mission::Lift(*panel);   // lifts have no ring
        assert(LiveCircles(rings,centres,4)==(ringed ? 1 : 0));
        if (ringed) assert(rings[0]->guid==current->guid);
        if (ringed) for (int k=0;k<3;k++) assert(centres[0][k]==current->position[k]);
        object[0x17C]=0;
        assert(!LiveCircles(rings,centres,4));
        assert(!BeginMissionUse());
        object[0x17C]=1;
        object[0x168]=0; assert(!LiveCircles(rings,centres,4) && !BeginMissionUse());
        object[0x168]=1;
        if (panel==&lift) { looking=false; assert(!panel->label && !panel->circle); }
        assert(BeginMissionUse() && g_pressed.item && g_pressed.item->guid==panel->guid);
        assert(UseHeadLook(object)==1 && UseHeadLook(object)==0);
        looking=true;
        if (panel==&mission::ufoAccess) {
            action=0; // hatch lowered
            assert(!LiveCircles(rings,centres,4) && !BeginMissionUse());
        }
    }
    NoteUseTap();
    std::puts("PASS: original Hangar A controls, TOPHAT terminal and animated Hangar B first lift circle independent of the native reticle.");
    for (const auto* panel:{&mission::hangarRide,&mission::hangarCall}) {
        current=panel; action=current->action; looking=false;
        assert(panel->spatialSwitch && !panel->label && !panel->circle);
        float nearFeet[]={panel->position[0]+245.f,panel->position[1]-125.f,panel->position[2]};
        assert(mission::ReturnReach(*panel,panel->position,nearFeet));
        nearFeet[0]+=20.f;
        assert(!mission::ReturnReach(*panel,panel->position,nearFeet));
        state=1;
        if (panel==&mission::hangarCall) {
            state=-1; assert(!LiveCircles(rings,centres,4) && !BeginMissionUse()); state=1;
        } else platformOffset=700;
        assert(LiveCircles(rings,centres,4)==0);
        const int requests=gamestate::returnRequests;
        object[0x18C]=0; floorShift=platformOffset+400;
        assert(!BeginMissionUse()); // different floor
        floorShift=platformOffset;
        assert(BeginMissionUse() && g_pressed.item->guid==panel->guid);
        assert(gamestate::returnRequests==requests+1 && gamestate::lastRecall==(panel==&mission::hangarCall));
        assert(UseHeadLook(object)==2); // guard against double start via native TestPress
        object[0x18C]=1; floorShift=0;
        NoteUseTap(); platformOffset=0; looking=true;
    }
    std::puts("PASS: Hangar B marker-free controls, live-height reach without gaze, recall positive-state gate, native tracker request once.");
}

static void CheckLift()
{
    using namespace vr;
    using namespace vr::focus;
    const auto* state=&action;
    std::memcpy(object+0x160,&state,sizeof state);
    action=0;
    g_terminalVerified=true;
    looking=false;
    for (int i:{0,1}) {
        current=&mission::liftStops[i];
        object[0x168]=object[0x18C]=1;
        object[0x17C]=object[0x188]=0; // no line of sight or close-range flag
        for (int field:{0x168,0x18C}) {
            object[field]=0;
            assert(!BeginMissionUse());
            object[field]=1;
        }
        wheelOpen=true; assert(!BeginMissionUse()); wheelOpen=false;
        control=false; assert(!BeginMissionUse()); control=true;
        action=1; assert(!BeginMissionUse()); action=0;
        const mission::Item* rings[2]{};
        float centres[2][3]{};
        assert(!MissionTarget().item && !LiveCircles(rings,centres,2));
        object[0x174]=0;
        const int prior=gamestate::confirmations;
        assert(BeginMissionUse() && g_pressed.item==current);
        assert(gamestate::confirmations==prior+1);
        assert(object[0x174]==1 && g_liftDestination==&mission::liftStops[1-i]);
        // TestPress must not consume the auto-off control. The spatial
        // condition sees focus even if the engine clears its flat reticle.
        object[0x17C]=object[0x188]=1;
        assert(UseHeadLook(object)==2 && object[0x174]==1);
        assert(FocusOverride(reinterpret_cast<uintptr_t>(object))==1);
        assert(!FocusOverride(reinterpret_cast<uintptr_t>(overlap)));
        g_holdFocusUntil=0;
        HoldMissionFocus();
        assert(!g_holdFocusObject && !FocusOverride(reinterpret_cast<uintptr_t>(object)));
        CheckLiftArrival(g_liftCheckAt);
        assert(g_liftDestination);
        current=&mission::liftStops[1-i];
        CheckLiftArrival(g_liftCheckAt);
        assert(!g_liftDestination);
    }
    assert(BeginMissionUse());
    CheckLiftArrival(g_liftDeadline);
    assert(!g_liftDestination);
    g_holdFocusUntil=0;
    HoldMissionFocus();
    NoteUseTap();
    looking=true;
    std::puts("PASS: both ILLUMIN lift stops, facing away, inactive/outside rejection, held focus, arrival and timeout.");
    for (const auto& panel:mission::controls) {
        current=&panel.button;
        action=current->action;
        looking=false;
        object[0x168]=object[0x18C]=1;
        object[0x17C]=object[0x188]=panel.moving;
        if (panel.hall) {
            floorShift=370; assert(!BeginMissionUse()); floorShift=0;
        }
        panelExists=false; assert(!BeginMissionUse()); panelExists=true;
        object[0x168]=0; assert(!BeginMissionUse()); object[0x168]=1;
        object[0x18C]=0; assert(!BeginMissionUse()); object[0x18C]=1;
        for (int stop=0;stop<=(panel.moving ? 1 : 0);++stop) {
            platformOffset=315.f*stop;
            object[0x174]=0;
            const int prior=gamestate::confirmations;
            assert(BeginMissionUse() && g_pressed.item==current && object[0x174]);
            assert(gamestate::confirmations==prior+int(!panel.moving));
            assert(UseHeadLook(overlap)==2);
            assert(UseHeadLook(object)==(panel.moving ? 1 : 2));
            if (panel.hall || panel.moving || !panel.button.action) {
                assert(g_liftDestination && g_liftDestination!=current);
                const bool goingUp=panel.moving ? stop==0 : panel.button.position[1]==2380 ||
                    panel.button.position[1]==2710;
                assert((g_liftDestination->position[1]<2500)==(panel.hall ? !goingUp : goingUp));
                CheckLiftArrival(g_liftCheckAt);
                assert(g_liftDestination);
                current=g_liftDestination;
                platformOffset=0;
                action=current->action;
                CheckLiftArrival(g_liftCheckAt);
                assert(!g_liftDestination);
                current=&panel.button;
                action=current->action;
            } else assert(!g_liftDestination);
            NoteUseTap();
        }
        platformOffset=0;
    }
    looking=true;
    std::puts("PASS: hall lift both floors, moving platform, both calls and camera cycle.");
}

static void CheckCircleLog()
{
    using namespace vr;
    using namespace vr::focus;
    testDirectory=L"build\\focus-test-"+std::to_wstring(GetCurrentProcessId());
    assert(CreateDirectoryW(testDirectory.c_str(),nullptr));
    const auto path=testDirectory+L"\\vr_focus_points.txt";
    for (const auto& item:mission::items)
        if (!std::strcmp(item.title,"SEVERED HEAD")) current=&item;
    assert(current);
    gamestate::genericFocus=true;
    const float xy[]={1732.25f,807.5f};
    std::memcpy(object+0x1A0,xy,sizeof xy);
    std::memcpy(object+0x1E0,xy,sizeof xy);
    object[0x168]=1;
    std::memcpy(overlap,object,sizeof object);
    auto draw=[] { NoteNativeCircle(1732.26f,807.49f,0xFFFFFF00); };
    draw(); // unverified layout
    g_circleVerified=true;
    draw(); // two objects at the same pixel
    overlap[0x168]=0;
    object[0x168]=0;
    draw(); // inactive
    object[0x168]=1;
    NoteNativeCircle(1734.f,807.5f,0xFFFFFF00);
    std::memset(object+0x1E0,0,sizeof xy);
    draw(); // inconsistent sprite positions
    assert(!g_pointCount && GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES);
    std::memcpy(object+0x1E0,xy,sizeof xy);
    draw();
    draw();
    assert(g_pointCount==1 && g_points[0].x==-17619 && g_points[0].y==2225 && g_points[0].z==-25330);
    std::ifstream file(path.c_str());
    std::string line;
    assert(std::getline(file,line) && line.find("yellow")!=std::string::npos &&
           line.find("SEVERED HEAD")!=std::string::npos && !std::getline(file,line));
    file.close();
    assert(DeleteFileW(path.c_str()) && RemoveDirectoryW(testDirectory.c_str()));
    gamestate::genericFocus=false;
    std::puts("PASS: direct circle matching, ambiguous and stale sprites rejected, one saved point for repeated draws.");
}

int main()
{
    CheckCircleLog();
    CheckHallScreens();
    CheckCrayScreens();
    using namespace vr;
    using namespace vr::focus;
    for(const auto* name:{"HUD_CAMPAIGN_LORERETICLE_1.XBMP","HUD_CAMPAIGN_LORERETICLE_2.XBMP",
                          "HUD_CAMPAIGN_LORERETICLE_3.XBMP","BRACKET.XBMP"}) {
        std::vector<BYTE> pixels;
        int w=0,h=0;
        assert(ReadFocusXbmp(name,pixels,w,h,L"../Area 51 Game/AREA-51/"));
        assert(w==64 && h==64 && pixels.size()==64*64*4);
        int visible=0;
        for(size_t k=3;k<pixels.size();k+=4) visible+=pixels[k]>20;
        assert(visible>0 && visible<64*64);
    }
    D3DMATRIX identity{};
    identity._11=identity._22=identity._33=identity._44=1.f;
    monitor::Pass pass{};
    int cray=0,security=0;
    for (const auto& pos:monitor::origins) {
        D3DMATRIX view=identity;
        view._11=view._33=0;view._13=1;view._31=-1;
        view._41=pos[2];view._42=-pos[1];view._43=-pos[0];
        pass.View(view);assert(pass.Native());
        if (pass.feed==monitor::Feed::Cray) ++cray;
        if (pass.feed==monitor::Feed::Security) ++security;
        pass.View(identity);assert(pass.Native());
        view._43-=10;pass.View(view);assert(!pass.Native());
    }
    assert(cray==14 && security==3);
    std::puts("PASS: all three ILLUMIN camera feeds, with stereo restored outside the feed.");
    D3DMATRIX room=identity;
    room._41=-6000;room._42=3700;room._43=-43600;
    pass.View(room);assert(!pass.Native()); // DR_CRAY cinematic camera
    std::puts("PASS: 14 Cray feeds and 10 Groom Lake feeds return to stereo after the pass.");
    room._41=2815;room._42=-510;room._43=1610;
    pass.View(room);assert(!pass.Native());
    pass.texture=true;pass.View(room);assert(pass.Native());
    D3DMATRIX projection=identity;
    projection._34=1;projection._44=0;
    RingVertex a[4],b[4];
    const auto& panel=mission::lastStandPanel;
    current=&panel;
    assert(panel.circle && !panel.label && HideGroomLakeConsoleLabel());
    current=&mission::researchDesk;
    assert(!HideGroomLakeConsoleLabel());
    assert(PanelQuad(a,panel.position,room,projection,1600,900,0,0xC8FFFF00));
    room._41+=6;
    assert(PanelQuad(b,panel.position,room,projection,1600,900,1,0xC8FFFF00));
    assert(a[0].y!=b[0].y && b[0].color==0xC8FFFF00);
    assert(std::fabs((b[0].x+b[3].x-a[0].x-a[3].x)*.5f-40.f)<.01f);
    room._43=1400;assert(!PanelQuad(b,panel.position,room,projection,1600,900,0,0));
    mission::Target distant{};
    const float head[]={-2815,510,-2200},forward[]={0,0,1};
    comms::Terminal live{};live.object=1;
    std::memcpy(live.centre,panel.position,sizeof live.centre);
    distant.Consider(panel,live,head,forward,nullptr,0);
    assert(distant.item && !distant.state.Ready());
    auto* state=&action;
    std::memcpy(object+0x160,&state,sizeof state);
    object[0x168]=object[0x188]=object[0x18C]=object[0x17C]=1;
    CheckResearchDesk();
    CheckLadder();
    CheckGate();
    CheckLowReach();
    CheckArmRoom();
    CheckLunar();
    CheckHangar();
    bool checkedMirror=false,checkedGravity=false;
    // No control may carry the mod's own floating prompt.
    for (const auto& item:mission::items) assert(!item.label);
    for (const auto& item:mission::liftStops) assert(!item.label);
    for (const auto& panel:mission::controls) assert(!panel.button.label);
    std::puts("PASS: no added text prompt on any control.");
    int lifts=0,alien=0;
    for (const auto& item:mission::items) {
        const bool lift=mission::Lift(item);
        if (std::strstr(item.title,"LIFT")) assert(lift);
        if (lift) { ++lifts; assert(!item.circle && !item.ringColor && !item.label); }
            // No rings in the alien base, from The Grays to The Last Exit.
            if (mission::AlienBasePanel(item)) { ++alien; assert(!item.circle && !item.ringColor && !item.label); }
    }
    assert(lifts==10 && alien==14);
    std::puts("PASS: none of the 14 alien base controls has a ring.");
    std::puts("PASS: none of the 10 listed lift controls has a ring or text.");
    for (const auto& item:mission::items)
    {
        current=&item;
        action=item.action;
        if (item.spatialSwitch) {
            if (item.guid==mission::hangarRide.guid || item.guid==mission::hangarCall.guid) continue;
            const bool gravity=item.guid==0xE0AAC31C357E0800ull;
            if (gravity) {
                assert(action==0xE0AAC31C35828C00ull && item.viewRange==800.f);
                assert(item.circle && !item.ringColor && item.ringScale==1.f && !item.label);
            } else {
                assert(item.guid==0xE0AACD9BE1467000ull && action==0xE0AACD9BE1476400ull);
                assert(item.ringColor==0x389BFF && item.ringScale==.5f && !item.label);
            }
            const mission::Item* rings[2]{};
            float at[2][3]{};
            g_terminalVerified=true;
            object[0x188]=object[0x18C]=0; // visible before reaching the button
            assert(LiveCircles(rings,at,2)==1 && rings[0]==&item);
            if (gravity) assert(at[0][0]==-13700 && at[0][1]==2320 && at[0][2]==-11490);
            else assert(at[0][0]==-16385 && at[0][1]==1455 && at[0][2]==-24770);
            assert(!BeginMissionUse());
            object[0x188]=object[0x18C]=1;
            assert(!MissionTarget().item); // controlled by its spatial script
            for (int field:{0x168,0x17C}) {
                object[field]=0;
                assert(!LiveCircles(rings,at,2));
                if (field==0x168) assert(!BeginMissionUse());
                object[field]=1;
            }
            action=0; // negative state
            assert(!LiveCircles(rings,at,2) && !BeginMissionUse());
            action=item.action;
            wheelOpen=true; assert(!BeginMissionUse()); wheelOpen=false;
            control=false; assert(!BeginMissionUse()); control=true;
            gamestate::genericFocus=true;
            mirrorTrigger=false;
            assert(!LiveCircles(rings,at,2) && !BeginMissionUse());
            mirrorTrigger=true;
            object[0x18C]=0;
            assert(!BeginMissionUse());
            object[0x18C]=1;
            object[0x174]=object[0x188]=object[0x17C]=0;
            looking=false;
            const int prior=gamestate::confirmations;
            assert(BeginMissionUse() && g_pressed.item==&item && g_pressedAction==action);
            assert(gamestate::confirmations==prior+1);
            assert(object[0x174]==1); // focus is set before the first Use tick
            assert(FocusOverride(reinterpret_cast<uintptr_t>(object))==1);
            assert(!FocusOverride(reinterpret_cast<uintptr_t>(overlap)));
            assert(UseHeadLook(overlap)==2);
            object[0x188]=object[0x17C]=1;
            assert(UseHeadLook(object)==2 && object[0x174]==1); // skip TurnOff
            if (gravity) {
                assert(g_gravityCheckAt);
                assert(BeginMissionUse() && gamestate::confirmations==prior+1);
                roomPresent=true;
                CheckGravityRoom(g_gravityCheckAt);
                assert(g_gravityCheckAt);
                mirrorTrigger=false;
                barrierPresent=true;
                CheckGravityRoom(g_gravityCheckAt);
                assert(g_gravityCheckAt);
                barrierPresent=false;
                CheckGravityRoom(g_gravityCheckAt);
                assert(!g_gravityCheckAt && !LiveCircles(rings,at,2));
                mirrorTrigger=true;
                roomPresent=false;
            }
            g_holdFocusUntil=0;
            HoldMissionFocus();
            assert(!g_holdFocusObject && !FocusOverride(reinterpret_cast<uintptr_t>(object)));
            NoteUseTap();
            looking=true;
            gamestate::genericFocus=false;
            std::printf("PASS: %s ring, standing area, instant exclusive focus, one-shot script and expiry.\n",item.title);
            if (gravity) checkedGravity=true;
            else checkedMirror=true;
            continue;
        }
        if (item.guid==comms::terminalId) {
            // SEARCH comm terminal: ring only; X never selects it (a scan does).
            assert(!BeginMissionUse());
            const mission::Item* rings[4]{};
            float at[4][3]{};
            assert(LiveCircles(rings,at,4)==1);
            std::printf("PASS: %s ring, not usable with X.\n",item.title);
            continue;
        }
        if (mission::WeaponTerminal(item)) {
            // ILLUMIN giant weapon: a standard yellow ring that X never selects.
            assert(item.circle && !item.ringColor && item.ringScale==1.f && !item.label && !action);
            assert(mission::RingSize(item)==.5f && !MissionTarget().item);
            const mission::Item* rings[2]{};
            float at[2][3]{};
            const bool wasVerified=g_saucerStateVerified;
            const auto wasState=object[0x164];
            g_saucerStateVerified=true;
            object[0x164]=1;
            object[0x188]=object[0x18C]=0; // guides you there before you are in reach
            assert(LiveCircles(rings,at,2)==1 && rings[0]==&item);
            for (int k=0;k<3;++k) assert(at[0][k]==item.position[k]);
            object[0x188]=object[0x18C]=1;
            object[0x164]=0; assert(!LiveCircles(rings,at,2)); object[0x164]=1; // firing
            for (int field:{0x168,0x17C}) {                                     // removed, blocked
                object[field]=0; assert(!LiveCircles(rings,at,2)); object[field]=1;
            }
            // The game's own press still works through the ordinary gaze path.
            gamestate::genericFocus=true;
            assert(BeginMissionUse() && !g_pressed.item && g_pressedAction==0 &&
                   FocusOverride(reinterpret_cast<uintptr_t>(object))==1);
            g_holdFocusUntil=0;g_useUntil=0;
            gamestate::genericFocus=false;
            object[0x164]=wasState;
            g_saucerStateVerified=wasVerified;
            std::printf("PASS: %s ring, hidden while firing, blocked or gone; X path unchanged.\n",item.title);
            continue;
        }
        g_terminalVerified=false;
        assert(!BeginMissionUse());
        g_terminalVerified=true;
        wheelOpen=true;
        assert(!BeginMissionUse());
        wheelOpen=false;
        control=false;
        assert(!BeginMissionUse());
        control=true;
        for (int field:{0x168,0x188,0x18C,0x17C})
        {
            object[field]=0;
            // A trigger-run item (head, retinal scanner) needs only an active
            // focus object and its standing area, not range or LOS.
            const bool blocks=!item.areaUse || field==0x168 || field==0x18C;
            assert(BeginMissionUse()!=blocks);
            if (!blocks) {
                // X keeps the game's focus on the pressed object only, briefly.
                assert(FocusOverride(reinterpret_cast<uintptr_t>(object))==1);
                assert(FocusOverride(reinterpret_cast<uintptr_t>(object)+4)==0);
            }
            object[field]=1;
        }
        // Every mission press holds focus for the trigger, then expires.
        assert(BeginMissionUse() && FocusOverride(reinterpret_cast<uintptr_t>(object))==1);
        g_holdFocusUntil=0;
        assert(FocusOverride(reinterpret_cast<uintptr_t>(object))==0);
        // Panels, the head and cards all get the mod's stereo rings.
        {
            const mission::Item* rings[4]{};
            float at[4][3]{};
            assert(LiveCircles(rings,at,4)==((item.circle || item.ringColor) ? 1 : 0));
            // EXIT bridge control: no ring once #537 has run (bridge out).
            if (item.guid==mission::exitBridge.guid) {
                corePrepsPresent=false;
                assert(LiveCircles(rings,at,4)==0);
                corePrepsPresent=true;
            }
        }
        ++action;
        assert(!BeginMissionUse());
        --action;
        // Stop before any graphics calls via GetEyeFrame above.
        auto device=reinterpret_cast<IDirect3DDevice9*>(object);
        label=nullptr;
        Draw(device);
        assert(item.label ? (green && label==item.title) : !label);
        assert(BeginMissionUse());
        looking=false;
        assert(UseHeadLook(object+4)==2);
        ++action;
        assert(UseHeadLook(object)==2);
        --action;
        object[0x17C]=0;
        assert(UseHeadLook(object)==2);
        looking=true;
        object[0x17C]=1;
        assert(UseHeadLook(object)==1);
        assert(UseHeadLook(object)==0);
        object[0x17C]=0;
        Draw(device);
        assert(item.label ? (!green && label==item.title) : !label);
        looking=false;
        object[0x17C]=1;
        g_useUntil=0;
        assert(UseHeadLook(object)==0);
        NoteUseTap();
        assert(!g_pressed.item && BeginMissionUse()==(item.guid==mission::hangarLift.guid ||
               item.guid==mission::researchDesk.guid || item.guid==mission::ladderControl.guid ||
               item.guid==mission::gateControls.guid || item.guid==mission::dynamiteCase.guid ||
               item.guid==mission::dynamiteWall.guid || item.guid==mission::turretOne.guid ||
               item.guid==mission::turretTwo.guid || mission::AlienBasePanel(item) || mission::LunarPanel(item)));
        looking=true;
    }
    {
        // Turret load point on the floor beside the turret: a level gaze
        // toward it counts, looking away or past 2.5 m does not.
        const auto& load=mission::items[2];
        assert(load.floorAim && load.circle && !std::strcmp(load.title,"LOAD TURRET"));
        comms::Terminal at{};at.object=1;at.close=at.standing=at.visible=true;
        std::memcpy(at.centre,load.position,sizeof at.centre);
        const float nearHead[]={load.position[0],load.position[1]+170,load.position[2]-120};
        const float level[]={0,0,1},away[]={.866f,0,.5f},down[]={0,-.7071f,.7071f};
        mission::Target t{};t.Consider(load,at,nearHead,level,nullptr,0);
        assert(t.item && t.state.Ready() && !std::strcmp(t.Hint(),"TAP X TO USE"));
        mission::Target side{};side.Consider(load,at,nearHead,away,nullptr,0);
        assert(side.item && !side.state.Ready() && !std::strcmp(side.Hint(),"FACE THE CIRCLE"));
        mission::Target tilted{};tilted.Consider(load,at,nearHead,down,nullptr,0);
        assert(tilted.state.Ready());
        at.close=false;
        mission::Target distant2{};distant2.Consider(load,at,nearHead,level,nullptr,0);
        assert(!distant2.state.Ready() && !std::strcmp(distant2.Hint(),"MOVE CLOSER"));
        at.close=true;
        const float hand[1][3]={{load.position[0]+60,load.position[1]+50,load.position[2]}};
        mission::Target reached{};reached.Consider(load,at,nearHead,away,hand,1);
        assert(reached.state.Ready());
    }
    assert(checkedMirror && checkedGravity);
    std::puts("PASS: ILLUMIN mirror button has a small blue ring, hidden when blocked, inactive or completed.");
    gamestate::genericFocus=true;
    ++action;
    assert(BeginMissionUse() && !g_pressed.item && g_pressedAction==action);
    assert(UseHeadLook(object)==1 && UseHeadLook(object)==0);
    CheckDoorShield();
    CheckLift();
    CheckCommFeedback();
    std::puts("PASS: Last Stand camera switches, room stereo, circle projection, X press, focus gates and expiry.");
}

