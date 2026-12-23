// Simulate game input and its post-shot callback. Read the user's retail
// audio bank in memory without playing sounds or writing any assets.
#include "../src/shotgun.cpp"
#include "../src/reticle.hpp"
#define Play PlaybackForTest
#include "../src/sound.cpp"
#undef Play
#include <cassert>
#include <cstdio>

static D3DMATRIX At(float x,float y,float z)
{
    D3DMATRIX m{};
    m._11=m._22=m._33=m._44=1;
    m._41=x; m._42=y; m._43=z;
    return m;
}
static D3DMATRIX left, right=At(0,0,0), belt=At(20,-60,4);
static bool tracking=true, swinging=false, held=true;
alignas(16) static unsigned char item[256]{};
static int plays[32]{};
static UINT drawn=0;
namespace vr {
void LogWrite(LogLevel,const char*,...) {}
const Config& GetConfig() { static Config c; return c; }
namespace xr { void PulseHand(int,float,float) {} }
namespace sound { void Play(Effect e) { ++plays[int(e)]; } }
namespace muzzle { bool ManualReloadGuardActive() { return true; } }
namespace ammo {
bool Active() { return true; }
bool ReadAmount(const Block* b,int& n) { n=b->amount; return true; }
int FillClip(uintptr_t,int) { return -1; }
}
namespace gamestate {
uintptr_t CurrentPlayer() { return 12; }
uintptr_t CurrentWeapon() { return reinterpret_cast<uintptr_t>(item); }
bool HoldsWeaponType(const char* name) { return held && !std::strcmp(name,"Shotgun"); }
}
namespace stereo {
bool HandAimActive() { return true; }
bool MeleePoseActive() { return swinging; }
bool GetWaistFrame(bool l,D3DMATRIX& m,bool) { m=belt; return l; }
bool GetHandLocal(int h,D3DMATRIX* m) { *m=h ? right : left; return h || tracking; }
bool GetEyeFrame(D3DMATRIX*,D3DMATRIX*,D3DMATRIX* world) { *world=right; return true; }
}
namespace sight {
void DrawBoxes(IDirect3DDevice9*,const Box*,int n) { assert(n==1); }
void DrawItem(IDirect3DDevice9*,const D3DMATRIX&,IDirect3DTexture9*,const ItemVertex* v,UINT n)
{
    assert(n%3==0);
    for (UINT i=0;i<n;++i) assert(std::isfinite(v[i].x+v[i].y+v[i].z));
    drawn=n;
}
}
}

int wmain(int argc,wchar_t** argv)
{
    using namespace vr;
    using namespace vr::shotgun;
    using E=sound::Effect;
    using sight::Reticle;
    assert(sight::ChooseReticle(true,false,true)==Reticle::Diamond);
    assert(sight::ChooseReticle(true,false,false)==Reticle::Diamond);
    assert(sight::ChooseReticle(true,true,false)==Reticle::Rifle);
    assert(sight::ChooseReticle(true,true,true)==Reticle::Rifle);
    assert(sight::ChooseReticle(false,true,true)==Reticle::Live);
    assert(sight::ChooseReticle(false,true,false)==Reticle::None);
    for (float x:{620.f,711.f}) {
        sight::LaserVertex edges[16]{};
        sight::Diamond(edges,x,400,15,12,0xf2ffffff);
        for (const auto& v:edges) {
            assert(v.color==0xf2ffffff && v.rhw==1);
            assert(std::fabs(std::fabs(v.x-x)/15+std::fabs(v.y-400)/12-1)<.0001f);
        }
    }
    std::puts("PASS: rifle reticle priority, direct-load fallback and per-eye diamond placement.");
    assert(argc==2);
    sound::LoadGameSamples(argv[1]);
    for (E e:{E::PumpBack,E::PumpHome,E::ShotgunEmpty,E::ShotgunSeat,E::SniperButton,
              E::SniperPull,E::SniperInsert,E::SniperSeat,E::SniperRack,E::SniperSnap}) {
        auto& wav=sound::g_fromGame[int(e)];
        assert(wav.size()>2000 && !std::memcmp(wav.data(),"RIFF",4));
        int peak=0;
        for(size_t i=44;i+1<wav.size();i+=2)
            peak=std::max(peak,std::abs(int(short(sound::U16(wav,i)))));
        assert(peak>1000);
        std::printf("Handling audio %d: %zu bytes, peak %d\n",int(e),wav.size(),peak);
    }
    assert(sound::g_game[1].rate>0);
    auto& block=*ammo::PrimaryBlock(gamestate::CurrentWeapon());
    block={14,50,10,10};
    xr::ControllerInput in{};
    auto tick=[&](bool down,int frames=1) {
        in.grip[0]=down;
        while (frames-->0) Update(in,true,.02f);
    };
    left=At(0,0,0);
    tick(true);
    assert(Active() && !Supporting() && block.inClip==6 && block.amount==14);
    tick(false);
    const float gripPoint[]={2,4,47};
    const auto rest=At(2,.44f,-.85f);
    NoteFrame(rest);
    float drift[]={-6,4,47}, correction[3];
    PartShift(Part::Pump,drift,correction);
    assert(std::fabs(correction[0]-8)<.001f);
    float palm[3]; SupportPoint(palm);
    assert(std::fabs(palm[0]-2)<.001f && std::fabs(palm[1]+.1f)<.001f);
    // Three inches behind the middle, and the whole hand (5.1 cm behind the palm) on the
    // pump, whose rear end is 14.44 cm behind the middle.
    assert(std::fabs(palm[2]-39.38f)<.001f && palm[2]-5.1f>47.f-14.44f);
    left=At(2,4,26);                      // 21 cm behind the middle, 13 behind the new grip
    tick(true); assert(Supporting());
    tick(false); assert(!Supporting());
    left=At(2,4,20); tick(true); assert(!Supporting()); tick(false);
    left=At(2,4,47);
    in.secondary[1]=false;
    tick(true);
    assert(Supporting() && !BlocksFire() && !DoorOpen());
    auto shot=[&] {
        assert(!BlocksFire());
        NoteTrigger(true);
        --block.inClip;
        OnShot(item,0,&block);
        --block.amount;
        assert(BlocksFire());
    };
    auto pumpCycle=[&] {
        left._43=42; tick(true);
        left._43=47; tick(true);
        assert(BlocksFire());
        left._43=35; tick(true);
        float p[3],shift[3];
        SupportPoint(p);
        D3DMATRIX wrap;
        assert(SupportFrame(wrap));
        for (int i=0;i<3;++i) assert(wrap.m[3][i]==p[i]);
        PartShift(Part::Pump,gripPoint,shift);
        assert(shift[2]==-11 && std::fabs(p[2]-28.38f)<.001f && PumpTravel()==11);
        left._43=47; tick(true);
        assert(Supporting() && PumpTravel()==0);
    };
    for (int i=0;i<6;++i) {
        shot();
        if (!i) {
            left._43=35; tick(true);
            tick(false); left._43=47; tick(true);
            assert(BlocksFire() && Supporting());
        }
        if (i<5) {
            const int sounds=plays[int(E::DryFire)];
            const int before=block.inClip;
            NoteTrigger(true); // no repeat while held after a shot
            assert(plays[int(E::DryFire)]==sounds);
            NoteTrigger(false); NoteTrigger(true); NoteTrigger(true);
            assert(plays[int(E::DryFire)]==sounds+1 && BlocksFire() && block.inClip==before);
            pumpCycle();
            assert(BlocksFire()); // held trigger never repeats
            NoteTrigger(false);
            assert(!BlocksFire());
        }
    }
    assert(plays[int(E::PumpHome)]==5 && plays[int(E::PumpBack)]==6);
    auto openLatch=[&] {
        assert(!DoorOpen());
        in.secondary[1]=true;
        tick(false,5);
        assert(DoorOpen()==1.f && !Supporting() && BlocksFire());
        const auto time=casing.age;
        tick(false,4);
        assert(casing.age>time && hand.open);
        assert(!Loading()); // an empty hand keeps its normal arm
        in.secondary[1]=false;
        tick(false);
    };
    openLatch();
    assert(block.amount==8 && DoorOpen()==1);
    float shift[3]; PartShift(Part::Door,gripPoint,shift);
    assert(shift[2]>13.f);
    PartShift(Part::Latch,gripPoint,shift);
    assert(shift[0]>1.f);
    PartShift(Part::Body,gripPoint,shift);
    assert(shift[0]==0 && shift[1]==0 && shift[2]==0);
    NoteTrigger(false); NoteTrigger(true); NoteTrigger(true);
    assert(plays[int(E::DryFire)]==6);
    NoteTrigger(false);
    held=false; tick(false);
    held=true; tick(false,10);
    assert(BlocksFire() && !DoorOpen());
    NoteFrame(At(-6,-23,8));
    assert(std::fabs(Slot(right)._42+15.2f)<.001f);
    NoteFrame(rest);
    openLatch();
    auto insert=[&](int count) {
        tick(false,12);
        left=belt; tick(true);
        D3DMATRIX pack{}; float dimensions[3];
        assert(CarriedMagazine(pack,dimensions) && OwnsLeftGrip() && Loading());
        drawn=0; Draw(nullptr);
        assert(drawn==Bundle().size()/6*count);
        left=At(-6,10,18); tick(true); assert(!hand.seating);
        left=At(8,10,18); tick(true,7);
        assert(CarriedMagazine(pack,dimensions) && hand.seating);
        const auto moving=GuidedPack(right,false);
        for (int i=0;i<3;++i) {
            float length2=0;
            for (int j=0;j<3;++j) length2+=moving.m[i][j]*moving.m[i][j];
            assert(std::fabs(length2-1)<.001f);
        }
        tick(true,2);
        right=At(20,15,-8);
        const auto inserted=GuidedPack(right,false), outside=GuidedPack(right,true);
        const auto port=Slot(right);
        assert(std::fabs(inserted._42-port._42)<.001f && std::fabs(inserted._43-port._43)<.001f);
        assert(std::fabs(outside._41-3.f-port._41)<.001f && inserted._41<outside._41);
        assert(inserted._23>.999f && inserted._31>.999f);
        Draw(nullptr);
        right=At(0,0,0);
        tick(true,4); tick(false,10);
        assert(!DoorOpen() && block.inClip==count && BlocksFire());
        const int clicks=plays[int(E::DryFire)];
        NoteTrigger(true); NoteTrigger(true); NoteTrigger(false);
        assert(plays[int(E::DryFire)]==clicks+1 && block.inClip==count && BlocksFire());
        left=At(2,4,47); tick(true);
        pumpCycle();
        assert(!BlocksFire());
    };
    left=belt; tick(true);
    tracking=false; tick(true);
    assert(!OwnsLeftGrip());
    tracking=true;
    insert(6);
    assert(block.amount==8);
    // v0.9.9 play log: B pressed after a shot reopened the door. An open door
    // blocked every pump, and each reopening ejected another casing.
    auto pressB=[&] {
        in.secondary[1]=true; tick(false);
        in.secondary[1]=false; tick(false);
    };
    auto openDoorThenPump=[&] {
        tick(false);
        pressB();
        assert(hand.open && casing.age<.05f); // the fired shell comes out
        pressB();
        assert(!hand.open);
        tick(false,10);
        pressB();
        assert(hand.open && casing.age>.2f); // nothing fired since, so no casing
        const int clicks=plays[int(E::DryFire)];
        NoteTrigger(true); NoteTrigger(false);
        assert(plays[int(E::DryFire)]==clicks+1 && BlocksFire());
        left=At(2,4,47); tick(true);
        assert(!hand.open && Supporting());
        tick(true,5);
        pumpCycle();
        assert(!BlocksFire() && !DoorOpen());
    };
    for(int i=0;i<6;++i) {
        shot(); NoteTrigger(false);
        if (i==0) {
            swinging=true; tick(true);
            assert(!Supporting() && BlocksFire());
            swinging=false; tick(false); tick(true);
        }
        if (i==2) openDoorThenPump();
        else if (i<5) pumpCycle();
    }
    openLatch();
    insert(2);
    assert(block.amount==2);
    shot(); NoteTrigger(false); pumpCycle(); shot(); NoteTrigger(false);
    openLatch();
    tick(false,11); left=belt; tick(true);
    assert(!OwnsLeftGrip() && BlocksFire() && block.amount==0);
    {
        // User, Dec 21: a full gun has nothing to eject or load; one shot later it has both.
        tick(false,11);
        block={30,50,6,10}; cycle={};
        tick(false,2); NoteFrame(rest); tick(false);
        casing.age=1.f;
        assert(cycle.loaded==6 && !RefillCount());
        in.secondary[1]=true; tick(false); in.secondary[1]=false; tick(false,12);
        assert(hand.open && casing.age>=1.f);
        left=belt; tick(true); assert(!OwnsLeftGrip()); tick(false);
        in.secondary[1]=true; tick(false); in.secondary[1]=false; tick(false,12);
        assert(!hand.open && !BlocksFire());
        shot(); NoteTrigger(false);
        in.secondary[1]=true; tick(false); in.secondary[1]=false;
        assert(hand.open && casing.age<.05f && RefillCount()==1);
        tick(false,12); left=belt; tick(true);
        assert(OwnsLeftGrip() && Loading());
        std::puts("PASS: full gun: nothing to eject or load. One shot: B ejects it and one slug is on the hip.");
    }
    std::puts("PASS: 14 shots, cycles, support, trigger hold, swap, interruption, refill, low and zero reserve.");
}
