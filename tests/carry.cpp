#include "../src/grenade.cpp"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>

static bool none=false, equipped=true;
alignas(16) static BYTE playerData[0x80]{};
static bool pairEquipped=false;
static bool plasma=false;
static vr::Config testConfig;
static int releases=0;
namespace vr {
void LogWrite(LogLevel,const char*,...) {}
const Config& GetConfig() { return testConfig; }
namespace wheel { bool Unarmed() { return none; } }
namespace xr { void PulseHand(int,float,float) {} }
namespace rifle {
bool LeverLatched() { return false; }
bool LeverInReach() { return false; }
bool MagazineInReach() { return false; }
bool LeftHandUnderRifle(float) { return false; }
}
namespace shotgun { bool InReach() { return false; } }
namespace gamestate {
uintptr_t CurrentPlayer() { return reinterpret_cast<uintptr_t>(playerData); }
bool HoldsWeaponType(const char* name) { return pairEquipped && !std::strcmp(name,"Dual Shotguns"); }
bool HoldsGun() { return equipped; }
bool GrenadeStock(uintptr_t& p,bool stock[2]) { p=1; stock[plasma ? 1 : 0]=true; return true; }
bool SelectGrenade(uintptr_t,int) { ++releases; return true; }
}
namespace stereo {
bool LeftHandAtGunGrip(){return false;}
void TrackingVelocityToWorld(const float v[3],float out[3]) {
    out[0]=-100*v[0];out[1]=100*v[1];out[2]=-100*v[2];
}
bool GetWaistFrame(bool,D3DMATRIX& m,bool) { m={}; m._11=m._22=m._33=m._44=1; return true; }
bool GetHandWorld(int,float* p,float* f,float* u,bool,ControllerAxes*) {
    for (int i=0;i<3;++i) { p[i]=0; f[i]=i==2; u[i]=i==1; }
    return true;
}
bool GetGloveWrist(int,float*,float*) { return false; }
bool GetGrenadePalm(int,float*,float*,float*,bool) { return false; }
}
namespace hazmat { void DrawGrenade(IDirect3DDevice9*,int,const float*,const float*,const float*) {} }
}
static void CheckPlasmaRetail()
{
    using namespace vr::grenade;
    std::ifstream file("../Area 51 Game/AREA-51/A51.exe",std::ios::binary);
    std::vector<BYTE> image((std::istreambuf_iterator<char>(file)),{});
    assert(image.size()>0x3384b0 && Matches(image.data()));
    // Verify and relocate just the two vtable entries in this data copy.
    for (auto slot:{0x33844c,0x3384ac}) {
        auto& entry=*reinterpret_cast<DWORD*>(image.data()+slot);
        assert(entry==(slot==0x33844c ? 0x64e180 : 0x64ed30));
        entry+=reinterpret_cast<DWORD>(image.data())-0x400000;
    }
    assert(MatchesPlasma(image.data()));
    for (int offset:{0x4a532,0x4a71b,0x24e180,0x24e1aa,0x24ed30,0x136b7a,0x136bc5,
                     0x24ed7b,0x33844c,0x3384ac}) {
        image[offset]^=1;
        assert(!MatchesPlasma(image.data()));
        image[offset]^=1;
    }
    std::puts("PASS: retail plasma release, flight, contact, bounce checks and mismatch fallback.");
}

// Model the two retail callbacks surrounding the mod's decision. Each step
// reloads the bounce limit. Each contact increments before testing the limit.
static int impacts=0;
static void __fastcall Step(BYTE* bean,void*,float dt)
{
    assert(dt==.01f);
    bean[0x244]=6;
}
static void __fastcall Contact(BYTE* bean,void*,const BYTE* hit,void* other)
{
    assert(other==playerData && hit);
    ++impacts;
    if (++bean[0x178]>bean[0x244]) {
        std::memcpy(bean+0x40,hit+0x10,12);
        bean[0x16c]=1;
    }
}

static void CheckPlasmaFlights()
{
    using namespace vr::grenade;
    alignas(16) BYTE bean[0x300]{},second[0x300]{},hit[0x80]{};
    const auto base=reinterpret_cast<DWORD>(GetModuleHandleW(nullptr));
    originalAdvance=reinterpret_cast<AdvanceFn>(&Step);
    originalImpact=reinterpret_cast<ImpactFn>(&Contact);
    playerData[8]=123;
    owner=vr::gamestate::CurrentPlayer();
    plasmaReady=true;
    auto launch=[&](BYTE* object,BYTE id,int type,float speed) {
        std::memset(object,0,0x300);
        *reinterpret_cast<DWORD*>(object)=base+0x338388;
        object[8]=id;
        object[0x248]=1;
        DWORD stack[16]{};
        stack[0]=base+(type==21 ? 0x4a6c3 : 0x4a3f0);
        stack[9]=reinterpret_cast<DWORD>(object);
        pendingType=type;
        pendingUntil=GetTickCount64()+1000;
        releaseSpeed[0]=releaseSpeed[1]=0;
        releaseSpeed[2]=speed;
        float event[4]{};
        assert(ApplyRelease(stack,event,owner)==spawnPosition);
        assert(!std::memcmp(stack+11,releaseSpeed,sizeof releaseSpeed));
        object[0xe0]=playerData[8];
        PlasmaAdvance(object,nullptr,.01f);
    };
    auto impact=[&](BYTE* object,float x,float z) {
        const float contact[]={x,2600.f,z};
        std::memcpy(hit+0x10,contact,sizeof contact);
        const int before=impacts;
        PlasmaImpact(object,nullptr,hit,playerData);
        assert(impacts==before+1);
        return object[0x16c]!=0;
    };
    assert(testConfig.plasmaImpactDistance==10.f);
    launch(bean,1,21,5121.f);
    launch(second,2,21,5486.f);
    assert(!bean[0x248] && !second[0x248]);
    assert(!impact(bean,0,999));
    assert(impact(second,600,800)); // exactly 10 m horizontally
    assert(PlasmaPlayer(second)==0);
    *reinterpret_cast<float*>(playerData+0x48)=350.f; // player walks forward
    assert(!impact(bean,0,1300));
    assert(impact(bean,0,1500));
    assert(*reinterpret_cast<float*>(bean+0x48)==1500.f);
    launch(bean,3,21,0); // deliberate drop
    assert(bean[0x248] && !impact(bean,0,3000));
    launch(bean,4,19,5400);
    assert(bean[0x248] && !impact(bean,0,3000));
    launch(bean,5,21,5400);
    ++bean[0xe0]; // other owner
    assert(!impact(bean,0,3000));
    --bean[0xe0];
    ++bean[8]; // object storage reused
    assert(!impact(bean,0,3000));
    plasmaReady=false;
    launch(bean,7,21,5400);
    assert(bean[0x248] && !impact(bean,0,3000));
    std::puts("PASS: plasma impact threshold, moving thrower, concurrent throws, owner, reuse, drops, frags and disabled path.");
}

int main()
{
    using namespace vr::grenade;
    CarryMotion samples;
    float velocity[3]{};
    for (int i=0;i<7;++i) {
        const float point[]={i==6 ? .025f : 0.f,.01f*i,-.04f*i};
        samples.Add(i*11000000LL,point);
        samples.Add(i*11000000LL,point);
    }
    samples.Velocity(velocity);
    assert(samples.count==7 && std::fabs(velocity[0])<.001f && velocity[2]<-2.f);
    assert(std::fabs(velocity[1]/velocity[2]+.25f)<.001f);
    const float zero[3]{};
    assert(std::fabs(Distance(velocity,zero)-Distance(samples.smoothed,zero))<.001f);
    samples.Add(250000000LL,zero); samples.Velocity(velocity);
    assert(Distance(velocity,zero)==0 && samples.count==1);
    ready=true;
    auto tick=[](int h,bool down) {
        vr::xr::ControllerInput c{};
        c.handValid[h]=true;
        c.gripValid[h]=true;
        c.grip[h]=down;
        Update(c,true);
        return c.grip[h];
    };
    assert(tick(1,true) && held==-1 && !BlocksMelee());
    tick(1,false);
    pairEquipped=true;
    tick(0,true); assert(held==-1 && !releases);
    tick(0,false); pairEquipped=false;
    none=true;
    assert(!tick(1,true) && RightHandCarrying() && BlocksMelee());
    none=false;
    assert(!tick(1,true) && held==-1 && !ReleaseKey() && !releases);
    tick(1,false);
    for(int h:{0,1}) {
        none=h==1;
        assert(!tick(h,true) && held==h && BlocksMelee());
        vr::xr::ControllerInput missing{};
        missing.handValid[h]=true;
        Update(missing,true);
        assert(held==h && !ReleaseKey());
        tick(h,false);
        assert(held==-1 && ReleaseKey() && BlocksMelee());
        assert(Distance(releaseSpeed,zero)==0);
        pendingUntil=blockMeleeUntil=0;
        assert(!BlocksMelee());
    }
    assert(releases==2);
    // Drive actual release for both hands, adding a sideways tracking
    // error to the final sample and repeating each pose for both eyes.
    for (int h:{0,1}) {
        none=h==1;
        for (int i=0;i<=7;++i) {
            for(int eye=0;eye<2;++eye) {
                vr::xr::ControllerInput c{};
                c.gripValid[h]=c.handValid[h]=true;
                c.grip[h]=i<7;
                c.handPosition[h][2]=-float(i)*.04f;
                c.handPosition[h][0]=i==7 ? .025f : 0.f;
                c.poseTimeNs=i*11000000LL;
                Update(c,true);
            }
        }
        assert(held==-1 && releaseSpeed[2]>300 && std::fabs(releaseSpeed[0])<.01f);
        pendingUntil=blockMeleeUntil=0;
    }
    assert(releases==4);
    // Replay identical diagonal controller paths at the old and new ranges.
    const float defaultRange=testConfig.plasmaRangeScale;
    assert(defaultRange==2.f && testConfig.plasmaThrowScale==2.f);
    for (int h:{0,1}) for (bool bean:{false,true}) for (float step:{0.f,.035f,.18f}) {
        none=h==1;
        plasma=bean;
        float baseline[3]{};
        for (float scale:{1.f,defaultRange}) {
            testConfig.plasmaRangeScale=scale;
            for (int i=0;i<=7;++i) {
                vr::xr::ControllerInput c{};
                c.gripValid[h]=c.handValid[h]=true;
                c.grip[h]=i<7;
                c.handPosition[h][0]=step*i*.4f;
                c.handPosition[h][1]=step*i*.3f;
                c.handPosition[h][2]=-step*i;
                c.poseTimeNs=i*11000000LL;
                Update(c,true);
            }
            assert(held==-1 && ReleaseKey() && pendingType==(bean ? 21 : 19));
            if (!step) assert(Distance(releaseSpeed,zero)==0);
            else assert(releaseSpeed[0]<0 && releaseSpeed[1]>0 && releaseSpeed[2]>0);
            if (scale==1.f) std::memcpy(baseline,releaseSpeed,sizeof baseline);
            else for (int k=0;k<3;++k)
                assert(releaseSpeed[k]==baseline[k]*(bean && k!=1 ? 2.f : 1.f));
            pendingUntil=blockMeleeUntil=0;
        }
    }
    std::puts("PASS: both hands, normal and capped motion, plasma horizontal travel doubled, height, drops and frags unchanged.");
    std::puts("PASS: carry, both grips, duplicate poses, release jitter, stale samples, drop and melee lockout.");
    CheckPlasmaRetail();
    CheckPlasmaFlights();
}
