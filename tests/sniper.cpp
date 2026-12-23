// Run actual game display lists through the stereo and rifle implementations.
#include "../src/stereo.cpp"
#define MESON_NO_DRAW
#include "../src/meson.cpp"
#include "../src/rifle.cpp"
#define TEST_LIVE_RIFLE
#define FIXTURE_OWN_PULSE
#include "stereo_fixture.hpp"
#include <fstream>
#include <cstdlib>
#include <array>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"Sniper check at %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)
using namespace vr;
using namespace vr::stereo;
using E=vr::sound::Effect;
alignas(16) static unsigned char object[256]{};
static int pulses[2]{};
namespace vr {
std::wstring ExeDirectory(){return L"";}
namespace xr { void PulseHand(int h,float,float){++pulses[h];} }
namespace sight { void DrawBoxes(IDirect3DDevice9*,const Box*,int){} }
namespace ammo {
bool Active(){return true;}
bool ReadAmount(const Block* b,int& total){ if(!b) return false; total=b->amount; return true; }
int FillClip(uintptr_t,int){return -1;}
}
}

static bool Near(float a,float b){return std::fabs(a-b)<.002f;}
static Mat4 world;
static std::vector<unsigned char> data(218244);
static uint32_t Word(unsigned offset)
{
    uint32_t v;
    CHECK(offset+4<=data.size());
    std::memcpy(&v,data.data()+offset,4);
    return v;
}
struct Section {
    DrawCall call{};
    DrawInfo info{};
    explicit Section(unsigned list)
    {
        // Each entry in the relocation table gives count and data offset.
        const unsigned entry=217428+list*48;
        const unsigned refs=Word(entry+4), indices=20+Word(entry+8), vertices=20+Word(entry+24);
        call.numVertices=Word(entry+20);
        call.primitiveCount=refs/3;
        info.mask=1;
        info.refs[0]=refs;
        uint32_t hash=2166136261u;
        for(unsigned i=0;i<refs;++i) {
            const unsigned index=Word(indices+2*i)&65535;
            CHECK(index<call.numVertices);
            const unsigned v=vertices+48*index;
            CHECK(Word(v+12)==0);
            for(int k=0;k<3;++k) {
                const auto bits=Word(v+4*k);
                hash=(hash^bits)*16777619u;
                float x;
                std::memcpy(&x,&bits,4);
                auto& lo=info.boxMin[0][k];
                auto& hi=info.boxMax[0][k];
                lo=i ? std::min(lo,x) : x;
                hi=i ? std::max(hi,x) : x;
            }
        }
        info.lensRig=scope::IsLensRig(hash,call.numVertices,call.primitiveCount);
        info.rifleDraw=IdentifyRifleDraw(hash,call.numVertices,call.primitiveCount,1);
        CHECK(IdentifyRifleDraw(hash^1,call.numVertices,call.primitiveCount,1)==RifleDraw::Other);
        CHECK(IdentifyRifleDraw(hash,call.numVertices+1,call.primitiveCount,1)==RifleDraw::Other);
        CHECK(IdentifyRifleDraw(hash,call.numVertices,call.primitiveCount,3)==RifleDraw::Other);
    }
    Mat4 Draw(bool expected) const
    {
        float base[]={-1,0,0,0,0,1,0,0,0,0,-1,0}, moved[12];
        MoveBone(base,moved,world);
        CHECK(NoteRifleBone(call,info,0,moved,true)==expected);
        return FromD3D(SupportBody(moved));
    }
};
int main()
{
    heldType="Sniper Rifle";
    testWeapon=reinterpret_cast<uintptr_t>(object);
    std::ifstream f("../Area 51 Game/AREA-51/LEVELS/CAMPAIGN/ILLUMIN/RESOURCE.000",std::ios::binary);
    CHECK(f.seekg(16485936) && f.read(reinterpret_cast<char*>(data.data()),data.size()));
    for (unsigned list=0;list<17;list++) {
        const Section mesh(list);
        CHECK(SniperSection(mesh.info.rifleDraw)==(list<10));
        CHECK(mesh.info.StowedLongGun(true)==(list<10));
        CHECK(!mesh.info.StowedLongGun(false));
    }
    std::puts("PASS: all ten first-person sniper sections identified, seven NPC sections excluded.");
    const Section housing(2),rack(8),mag(9);
    CHECK(housing.info.lensRig && rack.info.rifleDraw==RifleDraw::SniperBolt &&
          mag.info.rifleDraw==RifleDraw::SniperMagazine && !mag.info.lensRig && !rack.info.lensRig);
    const auto mount=Mul(PitchUp(18.f),Translation(-3,-9,17));
    g.localFromHand[1]=Mul(RollAboutForward(-28.f),Translation(10,4,32));
    world=Mul(mount,g.localFromHand[1]);
    g.frameRender=Identity();
    g.posesValid=g.active=g.headAim=g.handAimUsed=g.handValid[0]=g.handValid[1]=true;
    xr::ControllerInput in{};
    in.gripValid[0]=true;
    auto& block=*ammo::PrimaryBlock(gamestate::CurrentWeapon());
    block={13,40,5,3}; // deliberately different from the SMP and partially full
    auto tick=[&](int n=1){while(n-->0) rifle::Update(in,true,.02f);};
    auto at=[&](float x,float y,float z){g.localFromHand[0]=Mul(Translation(x,y,z),world);tick();};
    auto relative=[&](const Mat4& m){return Mul(m,InverseRigid(world));};
    auto cue=[](E e){return fixtureSounds[int(e)];};
    tick();
    CHECK(rifle::Held() && !rifle::OwnsBButton());
    housing.Draw(false); rack.Draw(false); tick();
    CHECK(!rifle::OwnsBButton());
    mag.Draw(false); tick();
    CHECK(rifle::OwnsBButton() && rifle::sniper.rounds.capacity==5 && rifle::sniper.rounds.magazine==2);
    g.frameCamera=g.handXform[1]=Identity();
    g_rifleMuzzle[0][0].known=true;
    g_rifleMuzzle[0][0].position[2]=70;
    float pos[3],dir[3];
    CHECK(!GunMuzzle(0,pos,dir)); // no fallback to another model's last flash
    auto flash=Translation(2,3,120);
    CHECK(MoveMuzzleFx(0,&flash.m[0][0]));
    CHECK(GunMuzzle(0,pos,dir) && Near(pos[2],120) && Near(g_rifleMuzzle[0][0].position[2],70));
    D3DMATRIX support;
    CHECK(rifle::SupportFrame(support));
    auto contact=relative(Mul(FromD3D(support),g.localFromHand[1]));
    CHECK(Near(contact.m[3][1],5.03f) && Near(contact.m[3][2],34.5f));
    for(float z:{26.f,34.f,43.f}) {
        at(0,1,z);
        CHECK(rifle::LeftHandUnderRifle(0) && rifle::LeftHandNearRifle());
    }
    // v0.1.25: the whole front, on, inside or within 6 in of the gun.
    for (const auto& p:{std::array<float,3>{0,1,50},{0,24,70},{0,-22,60},{17,1,60},{0,1,112}}) {
        at(p[0],p[1],p[2]);
        CHECK(rifle::LeftHandUnderRifle(0));
    }
    for (const auto& p:{std::array<float,3>{21,1,60},{0,-27,60},{0,1,118}}) {
        at(p[0],p[1],p[2]);
        CHECK(!rifle::LeftHandUnderRifle(0));
    }
    in.grip[0]=true;at(0,0,35);
    in.grip[0]=in.gripValid[0]=false;at(0,0,19);
    in.grip[0]=in.gripValid[0]=true;at(0,0,19);
    CHECK(!rifle::OwnsLeftGrip() && rifle::MagazineInReach() && !rifle::LeftHandUnderRifle(0));
    in.trigger[0]=true;at(4,12,22);
    CHECK(!rifle::LeverLatched());
    in.trigger[0]=in.grip[0]=false;at(0,0,19);
    std::puts("PASS: verified lists, angled support, no grab stealing or false release.");

    in.grip[0]=true;tick();at(0,-4,19);
    auto pulled=relative(mag.Draw(true));
    CHECK(Near(pulled.m[3][1],-4.f) && Near(pulled.m[3][2],0.f));
    rack.Draw(false);housing.Draw(false);
    in.grip[0]=false;tick();mag.Draw(false);
    CHECK(!cue(E::SniperPull) && rifle::sniper.rounds.magazine==2);
    in.grip[0]=true;at(0,0,19);at(0,-9,19);tick(5);
    D3DMATRIX carried;float size[3];
    CHECK(rifle::CarriedMagazine(carried,size) && cue(E::SniperPull)==1);
    CHECK(size[1]>11 && size[1]<11.2f && size[2]>9.2f && size[2]<9.5f);
    const auto shown=Mul(FromD3D(rifle::SeatedFrame(0)),mag.Draw(true));
    for(int k=0;k<3;++k) CHECK(Near(shown.m[3][k],carried.m[3][k]));
    at(0,0,22);tick(6);
    CHECK(cue(E::SniperInsert)==1 && cue(E::SniperSeat)==1 && !rifle::OwnsLeftGrip());
    CHECK(rifle::sniper.rounds.magazine==2 && block.amount==13);
    in.grip[0]=false;tick();
    for(int i=0;i<3;++i) {
        CHECK(!rifle::BlocksFire());
        rifle::NoteTrigger(true);
        if (i==1) rifle::NoteTrigger(false); // delayed game event after a short tap
        --block.inClip;rifle::OnGameShot(object,0,&block);--block.amount;
        rifle::NoteTrigger(false);
    }
    CHECK(rifle::BlocksFire() && block.amount==10 && block.inClip==1);
    in.secondary[1]=true;tick(15);in.secondary[1]=false;tick();
    CHECK(cue(E::SniperButton)==1 && cue(E::SniperPull)==2);
    D3DMATRIX waist;
    CHECK(GetWaistFrame(true,waist));
    g.localFromHand[0]=FromD3D(waist);
    in.grip[0]=true;tick();
    CHECK(rifle::CarriedMagazine(carried,size));
    at(0,-9,22);tick(5);at(0,0,22);tick(6);
    CHECK(rifle::BlocksFire() && cue(E::SniperSeat)==2 && rifle::sniper.rounds.magazine==5);
    std::puts("PASS: partial pull, original clip, B, hip pickup, guided insertion and empty state.");

    in.grip[0]=false;at(4,12,22);
    in.trigger[0]=true;tick();CHECK(rifle::LeverLatched());
    at(4,12,19);
    CHECK(Near(relative(rack.Draw(true)).m[3][2],-3.f));
    in.trigger[0]=false;tick(5);
    CHECK(!cue(E::SniperRack) && !cue(E::SniperSnap) && rifle::BlocksFire());
    in.trigger[0]=true;at(4,12,22);at(4,12,16);tick(5);
    CHECK(cue(E::SniperRack)==1 && Near(relative(rack.Draw(true)).m[3][2],-7.f));
    housing.Draw(false);mag.Draw(false);
    in.trigger[0]=false;tick(6);
    CHECK(cue(E::SniperSnap)==1 && !rifle::BlocksFire() && rifle::sniper.rounds.magazine==4);
    CHECK(!cue(E::MagazineEject) && !cue(E::MagazineInsert) && pulses[0] && pulses[1]);
    in.secondary[1]=true;tick(15);
    heldType="SMP Rifle";tick();
    CHECK(rifle::gun==&rifle::smp && rifle::gun->state==rifle::State::InGun && !rifle::gun->haveMagMesh);
    rifle::AfterDualDiscard(12);
    heldType="Sniper Rifle";tick();housing.Draw(false);tick();
    CHECK(rifle::gun==&rifle::sniper && rifle::gun->state==rifle::State::Out && rifle::gun->rounds.chambered);
    CHECK(rifle::smp.rounds.magazine==11 && rifle::smp.keepAfterDual && !rifle::sniper.keepAfterDual);
    CHECK(cue(E::SniperButton)==2 && block.amount==10);
    in.secondary[1]=false;tick();
    g.localFromHand[0]=FromD3D(waist);
    block.amount=1; // only the retained round, no spare
    in.grip[0]=true;tick();
    CHECK(!rifle::CarriedMagazine(carried,size) && cue(E::Denied)==1);
    in.grip[0]=false;tick();
    block.amount=3; // pickup, only two available to load
    in.grip[0]=true;tick();
    CHECK(rifle::CarriedMagazine(carried,size));
    at(0,-9,22);tick(5);at(0,0,22);tick(6);
    CHECK(rifle::sniper.rounds.magazine==2 && rifle::sniper.rounds.chambered);
    CHECK(block.amount==3 && !rifle::BlocksFire());
    // v0.1.128: the SMG clip catches farther off and seats earlier. The sniper does not.
    const float wasSize=size[1];
    for (const char* type:{"SMP Rifle","Sniper Rifle"}) {
        const bool smg=type[1]=='M';
        // off the line, top below the magwell, caught?
        struct Try { float off,below; bool caught; };
        for (const Try& t:{Try{4.f,6.f,true},Try{7.f,6.f,smg},Try{4.f,11.f,smg},Try{9.f,6.f,false},Try{4.f,13.f,false}}) {
            in={}; in.gripValid[0]=true; heldType=type; tick(); if (!smg) housing.Draw(false); tick(30);
            block={100,300,smg ? 30 : 5,3}; tick(2);
            if (rifle::gun->state==rifle::State::InGun) { in.secondary[1]=true; tick(20); in.secondary[1]=false; tick(); }
            CHECK(rifle::gun->state==rifle::State::Out);
            g.localFromHand[0]=FromD3D(waist); in.grip[0]=true; tick();
            CHECK(rifle::g_held);
            float centre[3],clip[3]; rifle::MagSeated(centre,clip);
            D3DMATRIX l,r;
            const auto held=[&]{ CHECK(stereo::GetHandLocal(0,&l) && rifle::InteractionFrame(r)); return rifle::ToHand(rifle::MagInHand(l),r); };
            // Works out the hand position before the rifle sees it: the clip turns slightly on the way.
            const auto put=[&](float off,float out){
                {
                float p[3]{centre[0]+off,centre[1]-out,centre[2]};
                const float want[3]{p[0],p[1],p[2]};
                for (int n=0;n<12;++n) {
                    g.localFromHand[0]=Mul(Translation(p[0],p[1],p[2]),world);
                    const auto h=held();
                    for (int k=0;k<3;++k) p[k]+=want[k]-h.m[3][k];
                }
                at(p[0],p[1],p[2]);
                }
            };
            put(t.off,clip[1]+t.below);
            CHECK(rifle::g_guided==t.caught);
            if (!t.caught) { in.grip[0]=false; tick(); CHECK(rifle::gun->state==rifle::State::Out); continue; }
            put(0,7.5f); CHECK(rifle::gun->state==rifle::State::Out && rifle::g_guided);
            put(0,6.8f); CHECK((rifle::gun->state==rifle::State::Inserting)==smg);
            put(0,4.8f); tick(8); CHECK(rifle::gun->state==rifle::State::InGun);
            // Let go halfway in: the SMG clip still seats, the sniper's falls.
            in.grip[0]=false; tick(); in.secondary[1]=true; tick(20); in.secondary[1]=false; tick();
            g.localFromHand[0]=FromD3D(waist); in.grip[0]=true; tick(); CHECK(rifle::g_held);
            put(0,clip[1]+4.f); put(0,clip[1]-1.f); CHECK(rifle::g_guided);
            in.grip[0]=false; tick(8);
            CHECK((rifle::gun->state==rifle::State::InGun)==smg);
        }
    }
    CHECK(wasSize>0);
    std::puts("PASS: forgiving SMG clip, unchanged sniper clip.");
    std::puts("PASS: independent side rack, return snap, haptics, scoped body, rifle and dual swap isolation.");
    std::puts("PASS: separate flash position, delayed event, depleted belt, pickup and limited refill.");
}
