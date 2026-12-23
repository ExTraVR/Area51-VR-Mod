#include <windows.h>
static ULONGLONG testClock=10000;
static ULONGLONG TestTickCount64() { return testClock; }
#define GetTickCount64 TestTickCount64
#include "../src/muzzle.cpp"
#undef GetTickCount64
#include <cassert>
#include <cstdio>
#include <fstream>
#include <vector>

namespace {
alignas(16) int player[160]{};
alignas(16) unsigned char inventory[10][0x690]{};
int& held=player[0x244/4];
LONG pickups=0;
int restored=-1;
}
namespace vr {
void LogWrite(LogLevel,const char*,...) {}
const Config& GetConfig() { static Config c; return c; }
namespace gamestate {
bool Valid() { return true; }
uintptr_t CurrentPlayer() { return reinterpret_cast<uintptr_t>(player); }
uintptr_t CurrentWeapon() { return reinterpret_cast<uintptr_t>(inventory[held]); }
const char* CurrentWeaponType() {
    if (held==9) return "BBG";
    return held==8 ? "Sniper Rifle" : held==5 ? "Dual SMP Rifles" : held==4 ? "SMP Rifle" : ShotgunSlotName(held);
}
bool HoldsWeaponType(const char* name) { return !std::strcmp(name,CurrentWeaponType()); }
bool OwnedWeapons(bool owned[13],int& current) {
    std::fill_n(owned,13,false);
    owned[current=held]=true;
    return true;
}
int HoldsScanner() { return 0; }
}
namespace ammo {
bool Active() { return true; }
bool ReadAmount(const Block* b,int& n) { n=b->amount; return true; }
int FillClip(uintptr_t,int) { return -1; }
}
int clicks=0;
namespace sound { void Play(Effect effect) { assert(effect==Effect::DryFire); ++clicks; } }
namespace wheel {
bool stowed=false;
void SetUnarmed(bool v) { stowed=v; }
bool Unarmed() { return stowed; }
bool SeparatePairs() { return true; }
LONG ShotgunPickupCount() { return pickups; }
}
namespace rifle {
bool Held() { return held==4 || held==8; }
bool manual=false,blocked=false;
bool OwnsBButton() {return manual;}
bool BlocksFire() {return blocked;}
void SetSmpSelectorHookReady(bool) {}
bool BlockSmpShot(const void*) {return false;}
bool singleDamage=false;
bool UseSmpSingleDamage(const void* weapon) {return singleDamage && held==4 && weapon==inventory[4];}
void AfterDualDiscard(int) { assert(false); }
}
namespace shotgun {
bool Active() { return false; }
bool Held() { return held==6; }
bool BlocksFire() { return false; }
void AfterDualDiscard(int n) { restored=n; }
}
namespace stereo {
bool MoveMuzzleFx(int,float*) { return false; }
void NoteMuzzle(int,const float*) {}
bool GunMuzzle(int point,float p[3],float d[3]) {
    p[0]=float(point); p[1]=p[2]=0;
    d[0]=d[1]=0; d[2]=1;
    return true;
}
}
}
// A synthetic loader frame. Exercise the actual detour with the same
// register inputs and displaced load/store as the retail float branch.
__declspec(naked) static void StoreDamage()
{
    __asm {
        movss xmm0,dword ptr [esp+18h]
        movss dword ptr [eax+edx],xmm0
        ret
    }
}
__declspec(naked) static void TestDamageFrame(const char* path,float* out)
{
    __asm {
        mov ecx,[esp+4]
        mov eax,[esp+8]
        sub esp,600h
        mov [esp+5CCh],ecx
        mov dword ptr [esp+5D0h],4
        mov dword ptr [esp+5D4h],1
        mov dword ptr [esp+10h],046DF533Ah
        mov dword ptr [esp+14h],042960000h
        mov edx,4
        call Detour_CampaignDamage
        add esp,600h
        ret
    }
}
// Run the actual SMP pain-profile detour with the native EBX weapon and EAX
// profile registers. A returning trampoline stands in for the retail store.
__declspec(naked) static void ReturnSmpPain()
{
    __asm { ret }
}
__declspec(naked) static DWORD TestSmpPainFrame(const void*,DWORD)
{
    __asm {
        push ebx
        mov ebx,[esp+8]
        mov eax,[esp+12]
        call Detour_SmpPain
        pop ebx
        ret
    }
}
static void SmpDamageBridge()
{
    std::ifstream file("../Area 51 Game/AREA-51/A51.exe",std::ios::binary);
    std::vector<unsigned char> code(kSmpPainRva+sizeof kSmpPainBytes);
    assert(file.read(reinterpret_cast<char*>(code.data()),code.size()));
    assert(Matches(code.data()+kSmpPainRva-10,kSmpPainBytes,sizeof kSmpPainBytes));
    code[kSmpPainRva]^=1;
    assert(!Matches(code.data()+kSmpPainRva-10,kSmpPainBytes,sizeof kSmpPainBytes));
    DWORD original=5381;
    for (const char* c="PLAYER_SMP";*c;++c) original=original*33^*c;
    original=(original&0x0fffffff)|0x40000000;
    held=4;
    s_smpPainTrampoline=reinterpret_cast<void*>(&ReturnSmpPain);
    assert(TestSmpPainFrame(inventory[4],original)==original);
    vr::rifle::singleDamage=true;
    DWORD pistol=5381;
    for (const char* c="PLAYER_DEAGLE";*c;++c) pistol=pistol*33^*c;
    pistol=(pistol&0x0fffffff)|0x40000000;
    assert(TestSmpPainFrame(inventory[4],original)==pistol);
    assert(TestSmpPainFrame(inventory[3],original)==original);
    held=5;
    assert(TestSmpPainFrame(inventory[4],original)==original);
    vr::rifle::singleDamage=false;
    s_smpPainTrampoline=nullptr;
    std::puts("PASS: actual SMG x86 damage detour preserves default/NPC/dual profiles and selects PLAYER_DEAGLE for the single-shot player SMG.");
}
static void CampaignDamage()
{
    std::ifstream file("../Area 51 Game/AREA-51/A51.exe",std::ios::binary);
    std::vector<unsigned char> code(0x112700);
    assert(file.read(reinterpret_cast<char*>(code.data()),code.size()));
    assert(DamageLayout(code.data()));
    code[0x112507]^=1;
    assert(!DamageLayout(code.data()));
    alignas(16) unsigned char stack[0x600]{};
    auto test=[&](const char* key,const char* path,int offset,float amount,float expected){
        DWORD hash=5381;
        for (const char* c=key;*c;c++) hash=hash*33^*c;
        *reinterpret_cast<DWORD*>(stack+0x14)=0x40000000|(hash&0x0fffffff);
        *reinterpret_cast<const char**>(stack+0x5D0)=path;
        *reinterpret_cast<int*>(stack+0x5D4)=offset;
        *reinterpret_cast<int*>(stack+0x5D8)=1;
        auto& value=*reinterpret_cast<float*>(stack+0x18);
        value=amount;
        ScaleCampaignDamage(stack);
        assert(value==expected);
    };
    const char* table="ILLUMIN\\Tweak_DamageTable.txt";
    s_damageTrampoline=reinterpret_cast<void*>(&StoreDamage);
    float out[3]={1,0,2};
    TestDamageFrame(table,out);
    assert(out[0]==1 && out[1]==150 && out[2]==2);
    TestDamageFrame("Tweak_MP_DamageTable.txt",out);
    assert(out[0]==1 && out[1]==75 && out[2]==2);
    s_damageTrampoline=nullptr;
    test("PLAYER_SNIPER",table,4,75,150);
    test("PLAYER_SNIPER_NOZOOM",table,4,50,100);
    test("PLAYER_SNIPER_NOZOOM",table,4,1.5f,3);
    test("BLACKOPS_SNIPER",table,4,10,10);
    test("PLAYER_SMP",table,4,20,20);
    test("PLAYER_DEAGLE",table,4,34,34); // pistol damage is never doubled
    test("PLAYER_SNIPER","Tweak_MP_DamageTable.txt",4,75,75);
    test("PLAYER_SNIPER","Tweak_ForceTable.txt",8,75,75);
    test("PLAYER_SNIPER",table,8,75,75);
    test("PLAYER_SNIPER",nullptr,4,75,75);
    test("PLAYER_SNIPER",table,4,0,0);
    std::puts("PASS: retail damage loader, both player profiles at 2x, NPC, multiplayer and force exclusions.");
}
int main() {
    CampaignDamage();
    SmpDamageBridge();
    using namespace vr;
    using namespace vr::muzzle;
    held=9;
    for (bool none:{true,false,true,false}) {
        wheel::SetUnarmed(none);
        float flash[16]={1},glow[16]={1},npc[16]={1};
        OnSetMuzzleFx(flash,inventory[9]+kMuzzleFxOff);
        OnSetReloadFx(glow,inventory[9]+kReloadFxOff);
        OnSetReloadFx(npc,inventory[9]+kReloadFxOff+4);
        assert((flash[13]==-100000.f)==none && (glow[13]==-100000.f)==none);
        assert(npc[0]==1 && npc[13]==0);
    }
    std::puts("PASS: stowed BBG flash and recharge glow, redraw and NPC exclusion.");
    held=7;
    auto* b=ammo::PrimaryBlock(gamestate::CurrentWeapon());
    *b={22,40,12,12};
    s_active=s_reloadGuard=true;
    bool fire=false;
    auto tick=[&](bool left,bool right) {
        testClock+=100;
        assert(DualTriggers(left,right,fire));
        testClock+=50; // allow the native button re-tap delay
    };
    auto event=[&](int point,bool accepted) {
        const float *p=nullptr,*d=nullptr;
        assert((OnFire(inventory[held],&p,&d,&point)==0)==accepted);
        if (!accepted) return;
        assert(p && p[0]==point && LastDualHand()==(point==1 ? 0 : 1));
        --b->inClip;
        OnDualShot(inventory[held],b);
        --b->amount;
    };
    assert(BlocksNativeReload(gamestate::CurrentPlayer()));
    tick(false,true); assert(fire);
    event(1,true); // native left fire point redirects to the pulled right hand
    auto pose=ShotgunPose(s_shotAt[1]+45);
    assert(pose.tracked && pose.holdRest && pose.kick[0]==0 && pose.kick[1]==1);
    tick(false,false); assert(!fire && b->inClip==11);
    assert(ShotgunPose(s_shotAt[1]+260).kick[1]==0);
    assert(!ShotgunPose(s_shotAt[1]+900).holdRest);
    held=5;
    *ammo::PrimaryBlock(gamestate::CurrentWeapon())={80,100,60,60};
    tick(true,true); assert(fire && pairLoad==&rifles);
    assert(!ShotgunPose(testClock).tracked);
    tick(false,false);
    testClock+=kPullWindowMs; // queued pulls expire while the player changes weapons
    held=7;
    b->inClip=12;
    tick(true,false);
    assert(b->inClip==11 && shotguns.rounds[0]==6 && shotguns.rounds[1]==5);
    event(2,true); // native right fire point redirects to the pulled left hand
    pose=ShotgunPose(s_shotAt[0]+45);
    assert(pose.tracked && pose.kick[0]==1 && pose.kick[1]==0);
    assert(!gamestate::ShotgunSlotName(5) && !std::strcmp(gamestate::ShotgunSlotName(7),"Dual Shotguns"));
    ++pickups;
    tick(false,true);
    assert(shotguns.rounds[0]==6 && shotguns.rounds[1]==6);
    assert(!s_shotAt[0] && !s_shotAt[1]);
    event(2,true);
    for(int i=0;i<5;++i) { tick(false,true); event(2,true); }
    tick(false,false); tick(false,true); tick(false,true);
    assert(!fire && clicks==1);
    assert(EmptyShotgunHands()==2 && !wheel::Unarmed());
    assert(ShotgunPose(s_shotAt[1]+45).kick[1]==0);
    b->inClip=13; // one inconsistent game sample must not resurrect the mesh
    assert(!DualTriggers(false,false,fire) && EmptyShotgunHands()==2);
    b->inClip=6;
    tick(true,false); assert(fire); event(1,true);
    ++pickups; b->amount=20; tick(false,true); event(2,true);
    assert(!EmptyShotgunHands());
    for(int i=0;i<6;++i) { tick(true,false); event(1,true); }
    assert(EmptyShotgunHands()==1 && !s_dualDiscardPending && !wheel::Unarmed() && b->inClip==5);
    assert(ShotgunPose(s_shotAt[0]+45).kick[0]==0);
    tick(true,false); assert(!fire);
    for(int i=0;i<5;++i) { tick(false,true); assert(fire); event(2,true); }
    assert(EmptyShotgunHands()==3 && wheel::Unarmed());
    tick(true,true); assert(!fire && !b->inClip && s_dualDiscardPending);
    held=6;
    auto* single=ammo::PrimaryBlock(gamestate::CurrentWeapon());
    *single={20,40,10,0};
    assert(BlocksNativeReload(gamestate::CurrentPlayer()));
    assert(FinishDualDiscard() && restored==0 && single->inClip==1 && single->amount==b->amount);
    assert(!EmptyShotgunHands() && wheel::Unarmed());
    assert(!FinishDualDiscard());
    {
    // A flash starting on a side that fired within 250 ms plays through,
    // smoke included; one starting on a side that did not fire stays hidden
    // until it ends, even if that side fires mid-effect.
    s_fireAt[0]=10000; s_fireAt[1]=0; s_flashSeen[0]=s_flashSeen[1]=0;
    assert(PairFlashAllowed(0,10050));
    for (ULONGLONG t=10061;t<12000;t+=11) assert(PairFlashAllowed(0,t));
    assert(!PairFlashAllowed(1,10050));
    s_fireAt[1]=10100;
    assert(!PairFlashAllowed(1,10110));
    assert(PairFlashAllowed(1,10300));          // after a gap: a new flash for the new shot
    assert(!PairFlashAllowed(0,20000));         // left has not fired since 10000
}
    held=8;
    wheel::SetUnarmed(false); // leave the empty pair's stowed state
    assert(!BlocksNativeReload(gamestate::CurrentPlayer()));
    rifle::manual=true;
    assert(BlocksNativeReload(gamestate::CurrentPlayer()) && !FinishDualDiscard());
    const float* origin=nullptr;
    const float* direction=nullptr;
    int sniperFirePoint=0;
    rifle::blocked=true;
    assert(OnFire(inventory[8],&origin,&direction,&sniperFirePoint) && !origin);
    rifle::blocked=false;
    assert(!OnFire(inventory[8],&origin,&direction,&sniperFirePoint) && origin && direction);
    std::puts("PASS: independent shotgun recoil, rejected shots, empty sides, pickup, weapon swaps, discard and flash ownership.");
    std::puts("PASS: sniper manual reload and fire guards stay isolated from dual state.");
}
