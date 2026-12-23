// Synthetic input and x86 calls. A51.exe is read as data only.
#include <windows.h>
// Exercise the release PRELOAD reader with the retail folder instead of build/.
static DWORD TestModulePath(HMODULE,LPWSTR out,DWORD capacity) {
    return GetFullPathNameW(L"..\\Area 51 Game\\AREA-51\\A51.exe",capacity,out,nullptr);
}
#define GetModuleFileNameW TestModulePath
#include "../src/wheel.cpp"
#undef GetModuleFileNameW
#include "../src/wheel_selection.cpp"
#include <cassert>
#include <fstream>
#include <iterator>

static bool known=true, rotated=false, inventory[13]{};
static int equipped=4;
namespace vr {
void LogWrite(LogLevel,const char*,...) {}
const Config& GetConfig() { static Config config; return config; }
namespace stereo {
bool GetEyeFrame(D3DMATRIX*,D3DMATRIX*,D3DMATRIX*) { return false; }
bool GetHeadWorld(float p[3],float rows[3][3])
{
    for (int j=0;j<3;++j) {
        p[j]=0;
        for (int i=0;i<3;++i) rows[i][j]=float(i==j);
    }
    return true;
}
bool GetWheelAxes(float right[3],float up[3])
{
    right[0]=rotated ? 0.f : 1.f; right[1]=0; right[2]=rotated ? 1.f : 0.f;
    up[0]=0; up[1]=1; up[2]=0;
    return true;
}
}
namespace gamestate {
int GetWaypoints(waypoint::Point*,int) { return 0; }
bool OwnedWeapons(bool owned[13],int& current)
{
    std::memcpy(owned,inventory,sizeof inventory);
    current=equipped;
    return known;
}
uintptr_t CurrentPlayer() { return 99; }
}
}
namespace vr::wheel {
static void CheckStickCycle()
{
    StickCycle stick;
    for (int direction : {1,-1}) {
        const float y = static_cast<float>(direction);
        const DWORD t = direction > 0 ? 0 : 5000;
        // A short flick cannot contribute to the next hold.
        assert(!stick.Update(t,true,false,0,y));
        assert(!stick.Update(t+499,true,false,0,y));
        assert(!stick.Update(t+500,true,false,0,0));
        assert(!stick.Update(t+510,true,false,.1f,y));
        assert(!stick.Update(t+1009,true,false,.1f,y));
        assert(stick.Update(t+1010,true,false,.1f,y)==direction);
        assert(!stick.Update(t+2100,true,false,0,y));
        // A missed sample or a reversal cannot rearm an already used hold.
        assert(!stick.Update(t+2200,false,false,0,0));
        assert(!stick.Update(t+2300,true,false,0,-y));
        assert(!stick.Update(t+3000,true,false,0,-y));
        assert(!stick.Update(t+3100,true,false,0,.2f));
    }
    // Reversal, horizontal turning, easing off and leaving gameplay
    // each require another full 500 ms in the new direction.
    assert(!stick.Update(10000,true,false,0,1));
    assert(!stick.Update(10499,true,false,0,-1));
    assert(!stick.Update(10998,true,false,0,-1));
    assert(!stick.Update(10999,true,false,.8f,-.8f));
    assert(!stick.Update(11000,true,false,0,-1));
    assert(!stick.Update(11499,true,false,0,-.75f));
    assert(!stick.Update(11500,true,false,0,-1));
    assert(!stick.Update(11999,false,false,0,-1));
    assert(!stick.Update(12000,true,false,0,-1));
    assert(!stick.Update(12499,true,false,0,-1));
    // Opening or confirming the wheel blocks cycling until recentered.
    assert(!stick.Update(12500,true,true,0,-1));
    assert(!stick.Update(13000,true,false,0,-1));
    assert(!stick.Update(14000,true,false,0,-1));
    assert(!stick.Update(14100,true,false,0,0));
    const DWORD start=0xffffff00u;
    assert(!stick.Update(start,true,false,0,-1));
    assert(!stick.Update(start+499,true,false,0,-1));
    assert(stick.Update(start+500,true,false,0,-1)==-1);
    std::puts("PASS: one weapon change at 500 ms, flicks, interruptions, reversal, wheel, recenter and timer wrap.");
}

static void CheckMotion()
{
    constexpr int keys[]={2,3,3,4,4,5,6,7};
    const float start[]={.17f,1.4f,-.45f};
    inventory[4]=true;
    const float low[]={.17f,.96f,-.45f};
    assert(!AtOpeningHeight(1.09f,1.f,160.f) && AtOpeningHeight(1.10f,1.f,160.f) && AtOpeningHeight(1.4f,1.f,160.f));
    assert(!AtOpeningHeight(1.09f,.75f,120.f) && AtOpeningHeight(1.10f,.75f,120.f));
    assert(!AtOpeningHeight(.69f,1.f,120.f) && AtOpeningHeight(.70f,1.f,120.f));
    const float stomach[]={.17f,1.10f,-.45f};
    assert(Update(true,true,true,stomach,AtOpeningHeight(stomach[1],1.f,160.f))==-1 && IsOpen());
    assert(Update(true,true,true,low,AtOpeningHeight(low[1],1.f,160.f))==-1 && IsOpen());
    Update(true,true,false,low,false);
    assert(Update(true,true,true,low,false)==-1 && !IsOpen());
    assert(Update(true,true,true,start)==-1 && !IsOpen());
    assert(Update(true,true,false,start)==-1);
    assert(Update(true,true,true,start)==-1 && IsOpen());
    for (int i=0;i<10;++i)
        assert(Update(true,true,true,low,false)==-1 && IsOpen() && g_hover==4);
    assert(Update(true,false,true,nullptr,false)==-1 && IsOpen() && g_hover==4);
    assert(Update(true,true,true,low,false)==-1 && IsOpen() && g_hover==4);
    assert(Update(true,true,false,low,false)==4 && !IsOpen());
    assert(Update(true,true,true,start)==-1 && IsOpen());
    assert(Update(false,true,false,low,false)==-1 && !IsOpen());
    for (int s=0;s<kSlots;++s) {
        assert(KeyOffset(s)+2==keys[s]);
        assert(Update(true,true,true,start)==-1 && IsOpen() && g_hover==kNone);
        float x,y;
        SlotCentre(s,x,y);
        const float move[]={start[0]+x*.005f,start[1]+y*.005f,start[2]+.1f};
        for(int i=0;i<16;++i) {
            assert(Update(true,true,true,move)==-1 && g_hover==s);
            assert(!Unarmed() && CurrentSlot()==kSmg);
        }
        // A different pose on the release frame must not change the choice.
        assert(Update(true,true,false,start)==s && !IsOpen());
        assert(Update(true,true,false,start)==-1);
    }
    assert(SlotOwned(kSmg) && !SlotOwned(kDualSmgs));
    assert(!std::strcmp(SlotName(kSmg),"SMG") && !std::strcmp(SlotName(kDualSmgs),"DUAL SMGS"));
    assert(Update(true,true,true,start)==-1);
    inventory[5]=true;
    const float pair[]={.25f,1.38f,-.45f};
    assert(Update(true,true,true,pair)==-1 && g_hover==kDualSmgs);
    assert(SlotOwned(kSmg) && SlotOwned(kDualSmgs) && CurrentSlot()==kSmg);
    inventory[5]=false;
    assert(Update(true,true,false,pair)==kDualSmgs && !SlotOwned(kDualSmgs));
    inventory[5]=true; equipped=5;
    assert(Update(true,true,true,start)==-1 && CurrentSlot()==kDualSmgs);
    assert(Update(true,true,true,pair)==-1 && g_hover==kDualSmgs);
    assert(Update(true,true,true,start)==-1 && g_hover==kNone);
    assert(Update(true,true,false,pair)==kNone);
    inventory[6]=true; equipped=6;
    Update(true,true,true,start);
    assert(SlotOwned(kShotgun) && !SlotOwned(kDualShotguns) && CurrentSlot()==kShotgun);
    inventory[7]=true;
    Update(true,true,true,pair);
    assert(SlotOwned(kShotgun) && SlotOwned(kDualShotguns) && CurrentSlot()==kShotgun);
    equipped=7;
    Update(true,true,false,start);
    assert(CurrentSlot()==kDualShotguns && !std::strcmp(SlotName(kDualShotguns),"DUAL SHOTGUNS"));
    known=false;
    assert(Update(true,true,true,start)==-1 && !SlotOwned(kDualSmgs));
    assert(Update(true,false,false,start)==-1 && !IsOpen());
    assert(Update(true,true,true,pair)==-1 && !IsOpen());
    assert(Update(true,true,false,start)==-1);
    known=true; rotated=true;
    assert(Update(true,true,true,start)==-1);
    rotated=false;
    const float side[]={.17f,1.38f,-.37f};
    assert(Update(true,true,true,side)==-1 && g_hover==kDualSmgs);
    assert(Update(false,true,false,side)==-1 && !IsOpen());
    assert(Update(true,true,true,start)==-1);
    g_lastUpdate-=300;
    assert(Update(true,true,false,start)==-1 && !IsOpen());
    std::puts("PASS: all eight directions, key mapping, release only, None, rotated pose, ownership, discard and cancellation.");
}
__declspec(naked) static void Normal() { __asm mov eax,1
    __asm ret }
__declspec(naked) static void Other() { __asm mov eax,2
    __asm ret }
__declspec(naked) static void GrantNormal() { __asm mov eax,1
    __asm ret 4 }
__declspec(naked) static void ReturnItem() { __asm ret }
static int callResult;
static int Invoke(void (*entry)(),int item,bool grant=false)
{
    __asm {
        push ebx
        mov ebx,item
        mov eax,ebx
        cmp grant,0
        je invokeNow
        push 1
    invokeNow:
        call entry
        mov callResult,eax
        pop ebx
    }
    return callResult;
}
static void CheckRetail(const char* path)
{
    std::ifstream input(path,std::ios::binary);
    std::vector<BYTE> data((std::istreambuf_iterator<char>(input)),{});
    assert(data.size()>0xFF500 && MatchesSelection(data.data()));
    const BYTE pickupFields[]={0xf3,0x0f,0x2c,0x87,0x14,2,0,0,0x53,0x8b,0x9f,0x10,2,0,0};
    assert(!std::memcmp(data.data()+0x4cc59,pickupFields,sizeof pickupFields));
    assert(waypoint::Matches(data.data()));
    for (int offset:{0x8fead,0x8fefd,0x8ff15,0x8ff87,0x90034}) {
        data[offset]^=1;
        assert(!waypoint::Matches(data.data()));
        data[offset]^=1;
    }
    const float head[]={0,160,0}, axes[][3]={{1,0,0},{0,1,0},{0,0,1}};
    waypoint::Marker marker;
    auto locate=[&](float x,float y,float z) {
        return marker.Locate({{x,y,z}},head,axes);
    };
    assert(locate(0,160,1250) && !marker.edge && marker.dy==-1 && marker.depth==1250);
    assert(!std::strcmp(marker.label,"12.50m"));
    assert(locate(0,160,75) && marker.depth==100 && !std::strcmp(marker.label,"0.75m"));
    assert(locate(300,160,400) && marker.edge && marker.dx<0 && !std::strcmp(marker.label,"5.00m"));
    assert(locate(-400,160,-300) && marker.edge && marker.dx>0);
    assert(locate(0,160,-100) && marker.edge && std::isfinite(marker.dx));
    assert(locate(0,460,100) && marker.edge && marker.dy>0);
    assert(locate(0,-140,100) && marker.edge && marker.dy<0);
    assert(!locate(0,160,0) && !locate(NAN,0,0));
    assert(locate(0,160,1234) && !marker.edge && marker.dy==-1 && !std::strcmp(marker.label,"12.34m"));
    std::puts("PASS: retail navigation layout, meter counter, moving target, edge directions and behind-head fallback.");
    // TOPHAT guidance follows the upper control, live platform and exit.
    const float upper[]={-6365,1800,-11835}, lower[]={-7500,400,-10100}, raised[]={-7900,1180,-11735};
    const float outside[]={0,1800,0};
    waypoint::Point objective;
    assert(waypoint::HangarRoute(upper,false,objective) && !std::strcmp(objective.name,"LIFT") && objective.world[2]==-9914);
    assert(!waypoint::HangarRoute(lower,true,objective));
    assert(!waypoint::HangarRoute(lower,false,objective));
    assert(waypoint::HangarRoute(raised,true,objective) && !std::strcmp(objective.name,"EXIT") && objective.world[2]==-15100);
    assert(!waypoint::HangarRoute(outside,true,objective));
    const float walkIn[]={-1000,0,-3500}, checkpoint[]={-108,40,-5250};
    const float catwalk[]={-2965,485,-5185}, hallway[]={-1000,0,-3100};
    assert(waypoint::InGeneratorRoom(walkIn) && waypoint::InGeneratorRoom(checkpoint));
    assert(waypoint::InGeneratorRoom(catwalk) && !waypoint::InGeneratorRoom(hallway));
    assert(marker.Locate({{0,160,1250},"LIFT"},head,axes) && !std::strcmp(marker.label,"LIFT 12.5m"));
    std::puts("PASS: TOPHAT first lift, hidden return lift, exit, named distance and area gate.");
    for (int offset:{0x4CD04,0x4CDE1,0xFF4E0,0xFEFDB,0xFEFF5,0xFF010,0xFF027,0xFF220}) {
        data[offset]^=1;
        assert(!MatchesSelection(data.data()));
        data[offset]^=1;
    }
    pickupOriginal=&Normal; pickupContinue=&Other; grantOriginal=&GrantNormal;
    cycleOriginal=&ReturnItem; keySingle=&Normal; keyOriginal=&Other;
    for(int i=1;i<=12;++i) {
        assert(Invoke(Pickup,i)==(i==5 || i==7 ? 2:1));
        assert(Invoke(Grant,i,true)==(i==5 || i==7 ? 0:1));
        assert(Invoke(Cycle,i)==(i==5 || i==7 ? i-1:i));
    }
    assert(Invoke(SmgKey,99)==1);
    SetDualKey(true);
    assert(Invoke(SmgKey,99)==2 && Invoke(SmgKey,101)==1);
    SetDualKey(false);
    assert(Invoke(SmgKey,99)==1);
    lookupOriginal=&Normal;
    const auto stamp=ShotgunPickupCount();
    assert(Invoke(PickupLookup,6)==1 && ShotgunPickupCount()==stamp);
    assert(Invoke(PickupLookup,7)==1 && ShotgunPickupCount()==stamp+1);
    shotgunSingle=&Normal; shotgunOriginal=&Other;
    assert(Invoke(ShotgunKey,99)==1);
    SetDualShotgunKey(true);
    assert(Invoke(ShotgunKey,99)==2 && Invoke(ShotgunKey,101)==1 && Invoke(SmgKey,99)==1);
    SetDualShotgunKey(false);
    assert(Invoke(ShotgunKey,99)==1);
    std::puts("PASS: eight retail signatures and mismatch rejection, pickup, grant, cycling and player-specific keys 3 and 4.");
}
}
int main(int argc,char** argv)
{
    using namespace vr::wheel;
    {
        Eye eye{};
        eye.width=2000; eye.height=2000;
        eye.view._11=eye.view._22=eye.view._33=eye.view._44=1;
        eye.proj._11=-1; eye.proj._22=eye.proj._34=1;
        eye.centre[2]=56;
        const float left[]={1,0,0},up[]={0,1,0};
        eye.left=left; eye.up=up;
        BatteryBadge badge;
        assert(!badge.Build(eye,0,-1) && !badge.Build(eye,0,3));
        for (int charge:{0,1,2}) for (float x:{-6.2f,6.2f}) {
            float prev=0;
            for (float offset:{-1.f,1.f}) {
                eye.view._41=offset;
                assert(badge.Build(eye,x,charge) && badge.count<=144 && badge.count%6==0);
                assert(badge.vertices[6].color==kChargeColours[charge]);
                int slashes=0;
                for (int i=0;i<badge.count;i+=6) {
                    const auto* q=badge.vertices+i;
                    assert(q[0].x<q[1].x && q[0].y>q[2].y);
                    if (q[2].x-q[0].x>25) ++slashes;
                    for (int k=0;k<6;++k) assert(q[k].x>750 && q[k].x<1250 && q[k].y>960 && q[k].y<1040);
                }
                assert(slashes==(charge==0 ? 2 : 0));
                if (prev) assert(badge.vertices[0].x<prev);
                prev=badge.vertices[0].x;
            }
        }
        // Socket on the ground, eyes at 170 cm: shown beside the ladder only.
        vr::waypoint::Point socket{{-7700,-605,-24660}};
        const float near2m[]={-7700,-480,-24504},far4m[]={-7700,-480,-24280},battery[]={-8342,-459,-22883};
        assert(!vr::waypoint::ShowBatteries(socket,near2m));   // any other waypoint
        socket.batteries=0;
        assert(vr::waypoint::ShowBatteries(socket,near2m) && !vr::waypoint::ShowBatteries(socket,far4m) &&
               !vr::waypoint::ShowBatteries(socket,battery));
        // Its backing matches the width the drawing code scales by, and stays
        // smaller than the old one, which was 8.2 units wide at 56 units.
        eye.view._41=0;
        assert(badge.Build(eye,0,0));
        const float backing=badge.vertices[1].x-badge.vertices[0].x;
        assert(std::fabs(backing-BatteryBadge::width/56.f*1000.f)<.1f);
        assert(vr::waypoint::batteryWidth/200.f<.55f*BatteryBadge::width/56.f);
        std::puts("PASS: lunar counter only within 3 m of the socket, about half its old size there.");
        std::puts("PASS: lunar battery counter in both eyes and on both sides, crossing only at zero.");
    }
    assert(argc==2);
    ready=true;
    std::vector<BYTE> atlas;
    assert(ReadPreload("HUD_ICON.XBMP",atlas) && atlas.size()==16416);
    int top=0,bottom=0;
    for (int y=0;y<16;++y) for (int x=48;x<64;++x)
        (y<8 ? top : bottom)+=atlas[35+4*(y*64+x)];
    assert(top>bottom && bottom>0);
    std::puts("PASS: retail HUD waypoint UV cell and downward orientation.");
    CheckStickCycle();
    CheckMotion();
    CheckRetail(argv[1]);
}



