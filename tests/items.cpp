// Use the live input/animation implementation with simulated tracking.
#include "../src/smp_click.hpp"
#include <cstdlib>
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"line %d: %s\n",__LINE__,#x); std::exit(1); } } while(0)
static int clicks, pulses[2];
static int selectorClicks;
static MMRESULT WINAPI TestOpen(LPHWAVEOUT output,UINT,LPCWAVEFORMATEX format,DWORD_PTR,DWORD_PTR,DWORD)
{
    CHECK(format->nSamplesPerSec==22050 && format->nChannels==1);
    *output=reinterpret_cast<HWAVEOUT>(1);
    return MMSYSERR_NOERROR;
}
static MMRESULT WINAPI TestPrepare(HWAVEOUT,WAVEHDR* header,UINT)
{
    CHECK(header->lpData && header->dwBufferLength>0);
    header->dwFlags=WHDR_PREPARED;
    return MMSYSERR_NOERROR;
}
static MMRESULT WINAPI TestWrite(HWAVEOUT,WAVEHDR* header,UINT)
{
    CHECK(header->dwFlags&WHDR_PREPARED);
    ++selectorClicks;
    return MMSYSERR_NOERROR;
}
static MMRESULT WINAPI TestReset(HWAVEOUT) { return MMSYSERR_NOERROR; }
static BOOL TestClick(LPCSTR wav,HMODULE,DWORD flags)
{
    CHECK(wav && !std::memcmp(wav,"RIFF",4) && (flags&SND_MEMORY));
    ++clicks;
    return TRUE;
}
#define PlaySoundA TestClick
#define waveOutOpen TestOpen
#define waveOutPrepareHeader TestPrepare
#define waveOutWrite TestWrite
#define waveOutReset TestReset
#include "../src/rifle.cpp"
#undef PlaySoundA
#undef waveOutOpen
#undef waveOutPrepareHeader
#undef waveOutWrite
#undef waveOutReset
static D3DMATRIX hands[2]{};
static bool swinging;
namespace vr {
const Config& GetConfig() { static Config c{}; return c; }
void LogWrite(LogLevel,const char*,...) {}
std::wstring ExeDirectory() { return L"../Area 51 Game/AREA-51"; }
namespace sound { void Play(Effect) {} }
namespace xr {
void PulseHand(int h,float amplitude,float seconds)
{
    CHECK(h>=0 && h<2 && amplitude==1.f && seconds>0);
    ++pulses[h];
}
}
namespace gamestate {
bool Valid(){return true;}
uintptr_t item=0;
uintptr_t CurrentWeapon(){return item;}
uintptr_t CurrentPlayer(){return 1;}
bool HoldsWeaponType(const char* name){return !std::strcmp(name,"SMP Rifle");}
}
namespace ammo {
bool ReadAmount(const Block*,int&){return false;}
int FillClip(uintptr_t,int){return -1;}
bool Active(){return true;}
}
namespace stereo {
bool GetHandLocal(int h,D3DMATRIX* out){*out=hands[h];return true;}
bool GetHeadLocal(float*,float&){return false;}
bool GetEyeFrame(D3DMATRIX*,D3DMATRIX*,D3DMATRIX*){return false;}
bool GetWaistFrame(bool,D3DMATRIX&,bool){return false;}
bool MeleePoseActive(){return swinging;}
bool HandAimActive(){return true;}
D3DMATRIX HeldMagazineFrame(const D3DMATRIX& m,float,float,float){return m;}
}
}
static bool closeTo(float x,float y){return std::abs(x-y)<.001f;}
static void testBeltAndGloves()
{
    using namespace vr::items;
    const float head[]={9,155,-2};
    for(float yaw:{0.f,1.5707963f,-3.14f,3.14f}) {
        Belt belt;
        auto a=belt.At(head,yaw,true),b=belt.At(head,yaw,false);
        CHECK(closeTo(a._42,95) && closeTo(b._42,95));
        CHECK(closeTo(a._41-b._41,40*std::cos(yaw)));
        CHECK(closeTo(a._43-b._43,-40*std::sin(yaw)));
        auto c=belt.At(head,yaw+.5f,false);
        CHECK(closeTo(c._41,b._41) && closeTo(c._43,b._43));
        if(yaw>3) CHECK(closeTo(belt.At(head,-3.14f,false)._43,b._43));
    }
    float surface[]={0,0,0},out[]={0,0,1},fingers[]={0,1,0};
    for(int h:{0,1}) {
        float pos[3],face[3],up[3];
        PalmPose(h,surface,out,fingers,pos,face,up);
        CHECK(closeTo(pos[0],h?.8f:-.8f) && closeTo(pos[1],2) && closeTo(pos[2],3.45f));
        CHECK(closeTo(up[0],h?.6f:-.6f) && closeTo(up[1],.8f) && up[2]==0 && face[2]==1);
    }
}
static void testAssets(const wchar_t* audio)
{
    using namespace vr::rifle;
    CHECK(LoadSmpClick(L"tests/items.cpp").empty());
    g_click=LoadSmpClick(audio);
    CHECK(g_click.size()==6218 && !std::memcmp(g_click.data()+8,"WAVE",4));
    int peak=0;
    for(size_t i=44;i<g_click.size();i+=2) {
        short s; std::memcpy(&s,g_click.data()+i,2); peak=std::max(peak,std::abs(int(s)));
    }
    CHECK(peak>1000);
    FILE* f=_wfopen((vr::ExeDirectory()+L"/PRELOAD.000").c_str(),L"rb");
    CHECK(f);
    auto asset=[&](long off,size_t len,uint32_t expected) {
        std::vector<unsigned char> v(len);
        CHECK(!std::fseek(f,off,SEEK_SET) && std::fread(v.data(),1,len,f)==len);
        uint32_t hash=2166136261u;
        for(auto b:v) hash=(hash^b)*16777619u;
        CHECK(hash==expected);
        return v;
    };
    auto frag=asset(9976639,3776,0x05007001), bean=asset(10002231,24280,0x887CBB4A);
    asset(7628583,16416,0xAAE3FFB6); asset(7677831,65568,0x6AC7D519); asset(7743399,16416,0x33C3AD9F);
    std::fclose(f);
    auto list=[](const auto& bytes,int off,int count,int start,int vertices) {
        CHECK(20+start+36*vertices<=int(bytes.size()));
        for(int i=0;i<count;++i) {
            unsigned short ix; std::memcpy(&ix,bytes.data()+20+off+2*i,2);
            CHECK(ix<vertices);
        }
    };
    list(frag,1248,144,1536,55); list(bean,2912,252,3424,186);
    list(bean,10144,36,10240,18); list(bean,10912,126,11168,72);
}
static void testAnimation()
{
    using namespace vr::rifle;
    for(auto& m:hands) m._11=m._22=m._33=m._44=1;
    g_heldFrames=kClassifyAfter-1;
    const Unit lever{4259910,0,210,PartRole::Lever,{-.1f,-5.1f,41.1f},{4.2f,-3.2f,43.1f}};
    const Unit mag{4718652,0,180,PartRole::Magazine,{-5.2f,-21.3f,25.9f},{-1.5f,-5.9f,37.5f}};
    const Unit body{7,0,300,PartRole::Body,{-8.5f,-22,-15},{3.5f,16,82}};
    vr::xr::ControllerInput in{};
    in.gripValid[0]=true;
    auto step=[&](bool down,float y,float z,float x=5.f,bool game=true) {
        hands[0]._41=x; hands[0]._42=y; hands[0]._43=z;
        in.trigger[0]=down; Update(in,game,.02f);
    };
    step(false,-12,42); CHECK(!gun->classified);
    NoteUnit(lever); NoteUnit(body); NoteUnit(mag);
    for(int i=0;i<5;++i) step(false,-12,42);
    CHECK(gun->classified && gun->haveLeverMesh && !g_click.empty());
    step(false,-19,44,-3); CHECK(LeftHandUnderRifle(0));
    step(false,-12,54,-3); CHECK(LeftHandUnderRifle(0));
    // v0.1.24: the whole front of the gun, on it, inside it, or up to 6 in away.
    step(false,-12,70,-3); CHECK(LeftHandUnderRifle(0));
    step(false,3,45,-3); CHECK(LeftHandUnderRifle(0));                 // inside the body
    step(false,18,60,-3); CHECK(LeftHandUnderRifle(0));                // on top
    step(false,-36,60,-3); CHECK(LeftHandUnderRifle(0));               // 14 cm below
    step(false,-12,95,-3); CHECK(LeftHandUnderRifle(0));               // 13 cm past the muzzle
    step(false,-12,60,22); CHECK(!LeftHandUnderRifle(0));              // 18.5 cm to the side
    step(false,-40,60,-3); CHECK(!LeftHandUnderRifle(0));              // 18 cm below
    step(false,-12,100,-3); CHECK(!LeftHandUnderRifle(0));             // 18 cm past the muzzle
    step(false,-12,32,-3); CHECK(!LeftHandUnderRifle(0) && MagazineInReach());
    step(true,-12,44,-3);
    CHECK(LeftHandUnderRifle(0) && !OwnsLeftGrip() && !LeverInReach());
    CHECK(!vr::items::LeverContact(gun->leverAt,hands[0].m[3],gun->leverAt));
    in.grip[0]=true;
    step(false,-4,42); CHECK(!LeverLatched() && !OwnsLeftGrip());
    in.gripValid[0]=in.grip[0]=false;
    step(false,-14,32,-3);
    in.gripValid[0]=in.grip[0]=true;
    step(false,-14,32,-3);
    CHECK(gun->state==State::InGun && !OwnsLeftGrip());
    step(true,-4,42); CHECK(!LeverLatched());
    in.grip[0]=false;
    step(false,-4,42);
    step(true,-4,42,-12); CHECK(!LeverLatched());
    step(false,-4,42);
    step(true,-4,42); CHECK(LeverLatched() && OwnsLeftGrip() && pulses[0]==1);
    float delta[3]; CHECK(LeverHandShift(delta) && closeTo(delta[0],.2f));
    for(int i=0;i<10;++i) step(true,-4,42);
    CHECK(!g_leverMoved && !clicks);
    step(true,-4,38); CHECK(g_leverMoved && closeTo(g_leverDelta._43,-4));
    float target[3]; CHECK(LeverTarget(target) && closeTo(target[2],38.1f));
    D3DMATRIX motion{};
    CHECK(UnitTransform(lever.part,0,motion) && closeTo(motion._43,-4));
    CHECK(!UnitTransform(body.part,0,motion));
    hands[1]._43=10;
    step(true,-4,48); CHECK(closeTo(g_leverDelta._43,-4));
    hands[1]._43=0;
    step(true,-4,40); CHECK(closeTo(g_leverDelta._43,-2));
    step(false,-4,40); step(false,-4,40);
    CHECK(!g_lever.Busy() && !clicks && !g_pulls && !LeverHandShift(delta));
    step(true,-4,62,-2); CHECK(!LeverLatched());
    step(true,-4,42,-2); CHECK(LeverLatched());
    step(true,-4,36.5f,-2);
    CHECK(clicks==1 && pulses[1]==1 && closeTo(g_leverDelta._43,-7));
    step(true,-4,40); step(true,-4,34); CHECK(clicks==1);
    for(int i=0;i<6;++i) step(false,-4,34);
    CHECK(g_pulls==1 && !g_lever.Busy() && !g_leverMoved);
    swinging=true; step(true,-4,42); CHECK(!LeverLatched()); swinging=false;
    step(false,-4,42); step(true,-4,42); step(true,-4,34);
    int before=pulses[0];
    step(true,-4,34,5,false);
    CHECK(!LeverLatched() && clicks==2 && pulses[0]==before);
    step(false,-14,32,-3);
    gun->rounds.magazine=12;
    in.grip[0]=true; step(false,-14,32,-3);
    CHECK(gun->state==State::Pulling && OwnsLeftGrip() && !LeverLatched());
    D3DMATRIX carried{};
    float dimensions[3];
    CHECK(CarriedMagazine(carried,dimensions) && closeTo(dimensions[1],15.4f));
    const float seatedY=carried._42;
    step(false,-18,32,-3);
    CHECK(UnitTransform(mag.part,0,motion) && closeTo(motion._42,-4));
    CHECK(CarriedMagazine(carried,dimensions) && closeTo(carried._42,seatedY-4.f));
    in.grip[0]=false; step(false,-18,32,-3);
    CHECK(gun->state==State::InGun && !OwnsLeftGrip() && gun->rounds.magazine==12);
    CHECK(!CarriedMagazine(carried,dimensions));
    in.grip[0]=true; step(false,-14,32,-3);
    step(false,-26,32,-3);
    CHECK(gun->state==State::Out && g_held && g_removedRounds==12);
    for(int i=0;i<5;++i) step(false,-26,32,-3);
    CHECK(gun->state==State::Out && g_held);
    CHECK(CarriedMagazine(carried,dimensions) && carried._22>.999f && carried._33>.999f);
    step(false,-15,32,-3);
    CHECK(gun->state==State::Inserting);
    for(int i=0;i<7;++i) step(false,-15,32,-3);
    CHECK(gun->state==State::InGun && gun->rounds.magazine==12 && g_removedRounds==-1);
    in.grip[0]=false; step(false,-14,32,-3);
    in.grip[0]=true; step(false,-14,32,-3); step(false,-27,32,-3);
    in.grip[0]=false; step(false,-27,32,-3);
    CHECK(gun->state==State::Out && !g_held && g_removedRounds==-1 && !OwnsLeftGrip());
    D3DMATRIX mount{};
    mount._11=mount._22=mount._33=mount._44=1;
    mount._41=-2.2f; mount._42=-12; mount._43=17;
    NoteSupportFrame(mount);
    D3DMATRIX grasp;
    CHECK(SupportFrame(grasp));
    CHECK(std::fabs(grasp._41+2.2f)<.001f && std::fabs(grasp._42+7.86f)<.001f);
    CHECK(std::fabs(grasp._43-39.72f)<.001f && grasp._43>37.5f && grasp._43<52.9f);
    mount._22=mount._33=0; mount._23=1; mount._32=-1;
    NoteSupportFrame(mount);
    CHECK(SupportFrame(grasp));
    float grab[3]; SupportPoint(grab);
    CHECK(closeTo(grasp._42-grab[1],5.08f) && closeTo(grasp._43-grab[2],2.54f));
    std::puts("PASS: one support zone, trigger-only pinch, early release, extraction, reseating and drop.");
}
static void testSelector()
{
    using namespace vr;
    using namespace vr::rifle;
    gamestate::item=0x1000;
    const auto* smg=reinterpret_cast<const void*>(gamestate::item);
    SetSmpSelectorHookReady(true);
    NoteSmpSelectorMesh();
    NoteSupportFrame(Identity());
    gun->state=State::InGun;
    gun->rounds={12,true,30};
    auto fireInput=[](bool down,bool gameplay,bool nativeDown=false,bool valid=true) {
        return SmpFireInput(down && gameplay && valid,down,valid,gameplay,nativeDown);
    };
    CHECK(!fireInput(false,true)); // observe the real released trigger first
    xr::ControllerInput in{};
    auto turn=[&](bool held,float a) {
        hands[0]=Translation(5.f,kSmpSelectorY+2.4f*std::sin(a),-kSmpSelectorZ-2.4f*std::cos(a));
        in.trigger[0]=held;
        Update(in,true,.02f);
    };
    turn(true,0);
    CHECK(LeverLatched() && OwnsLeftGrip() && BlockSmpShot(smg) && selectorClicks==0);
    turn(true,1.2f); turn(true,1.2f);
    CHECK(closeTo(SmpSelectorAngle(),kSelectorStop) && selectorClicks==1);
    turn(false,1.2f);
    CHECK(!LeverLatched() && closeTo(SmpSelectorAngle(),kSelectorStop));
    CHECK(BlockSmpShot(smg) && fireInput(true,true,false));
    CHECK(!BlockSmpShot(smg) && fireInput(false,true,true)); // quick tap survives release
    CHECK(UseSmpSingleDamage(smg) && BlockSmpShot(smg) && !UseSmpSingleDamage(smg));
    ammo::Block clip{};
    clip.perClip=30; clip.amount=100; clip.inClip=12;
    gun->weapon=const_cast<void*>(smg);
    gun->synced=true;
    OnGameShot(const_cast<void*>(smg),0,&clip);
    CHECK(clip.inClip==12 && gun->rounds.magazine==11 && gun->rounds.chambered);
    CHECK(SmpFireReleaseRequired());
    CHECK(!fireInput(true,true,true) && BlockSmpShot(smg)); // queue a rapid re-pull, force native release
    CHECK(SmpFireReleaseRequired());
    CHECK(fireInput(true,true,false) && !BlockSmpShot(smg)); // fresh native press
    CHECK(UseSmpSingleDamage(smg));
    OnGameShot(const_cast<void*>(smg),0,&clip);
    CHECK(clip.inClip==11 && gun->rounds.magazine==10 && gun->rounds.chambered);
    CHECK(!fireInput(true,true,true) && BlockSmpShot(smg));
    CHECK(!fireInput(true,true,false) && BlockSmpShot(smg)); // holding cannot repeat
    for (int i=0;i<20;++i) CHECK(!fireInput(true,true,false) && BlockSmpShot(smg));
    CHECK(!fireInput(false,true,false,false));  // unavailable sample is not a release
    CHECK(!fireInput(true,true,false,true) && BlockSmpShot(smg));
    CHECK(!fireInput(true,false,false));       // menu or wheel opened while held
    CHECK(!fireInput(true,true,false) && BlockSmpShot(smg)); // no new press on return
    CHECK(!fireInput(false,true,false));       // genuine release
    CHECK(fireInput(true,true,false));         // fresh press, but tracking is then lost
    CHECK(!fireInput(false,true,true,false) && BlockSmpShot(smg));
    CHECK(!fireInput(true,true,false,true) && BlockSmpShot(smg)); // pending press was cancelled
    CHECK(!fireInput(false,true,false));       // another real release
    CHECK(!fireInput(false,true,false,false)); // tracking lost while released
    CHECK(!fireInput(true,true,false,true) && BlockSmpShot(smg)); // recovered already held
    CHECK(!fireInput(false,true,false,true));  // observed release re-arms the next press
    CHECK(fireInput(true,true,false) && UseSmpSingleDamage(smg));
    OnGameShot(const_cast<void*>(smg),0,&clip);
    CHECK(clip.inClip==10 && gun->rounds.magazine==9);
    CHECK(!fireInput(true,true,true) && BlockSmpShot(smg));
    CHECK(!fireInput(true,true,false) && !UseSmpSingleDamage(smg));
    std::puts("PASS: single fire consumes one physical press, even across held trigger polls, lost samples, or control interruptions.");
    CHECK(!fireInput(false,true,false));
    turn(true,kSelectorStop); turn(true,0); turn(true,0); turn(false,0);
    CHECK(!LeverLatched() && SmpSelectorAngle()==0.f && selectorClicks==2);
    CHECK(fireInput(true,true) && !BlockSmpShot(smg) && !UseSmpSingleDamage(smg));
    CHECK(clip.perClip==30 && gun->rounds.magazine==9);
    for (int i=0;i<4;++i) CHECK(fireInput(true,true,true) && !BlockSmpShot(smg) && !UseSmpSingleDamage(smg));
    // A real pinch may rotate the controller without moving its centre.
    fireInput(false,true);
    turn(true,0.f);
    CHECK(LeverLatched());
    auto twist=[&](float angle) {
        const float c=std::cos(angle), s=std::sin(angle);
        hands[0]._22=hands[0]._33=c;
        hands[0]._23=s; hands[0]._32=-s;
        Update(in,true,.02f);
    };
    twist(.2f);
    CHECK(SmpSelectorAngle()>.2f && SmpSelectorAngle()<.5f && selectorClicks==2);
    twist(.7f);
    CHECK(closeTo(SmpSelectorAngle(),kSelectorStop) && selectorClicks==3);
    float dialTarget[3]; D3DMATRIX gloveTurn{};
    bool knucklesUp=false;
    CHECK(LeverTarget(dialTarget,&gloveTurn,&knucklesUp) && knucklesUp);
    CHECK(closeTo(dialTarget[1],kSmpSelectorY+2.4f) && closeTo(dialTarget[2],-kSmpSelectorZ));
    CHECK(closeTo(gloveTurn._22,.81915204f) && closeTo(gloveTurn._23,.57357644f) && closeTo(gloveTurn._32,-gloveTurn._23));
    turn(false,kSelectorStop);
    turn(true,kSelectorStop);
    twist(-.2f);
    CHECK(SmpSelectorAngle()<1.4f && SmpSelectorAngle()>1.f && selectorClicks==3);
    twist(-.7f);
    CHECK(SmpSelectorAngle()==0.f && selectorClicks==4);
    turn(false,0.f);
    CHECK(!LeverLatched() && !BlockSmpShot(smg));
    std::puts("PASS: the SMG dial rotates continuously and clicks into both stops with a stationary wrist twist or a short drag.");
    std::puts("PASS: both selector stops and clicks, trigger-only pinch, one shot per pull and the same SMG ammo.");
}

int wmain(int argc,wchar_t** argv)
{
    CHECK(argc==2);
    testBeltAndGloves(); testAssets(argv[1]); testAnimation(); testSelector();
    std::puts("PASS: mirrored waist, glove poses, retail meshes/maps and click, grip arbitration, drag, release, cancellation and full haptics.");
}
