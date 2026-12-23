#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <cmath>

namespace vr::rescue {
// Retail ONEOFTHM BIN_LEVEL, cinema #935, camera #930, participants 0..4.
constexpr uint64_t cinema=0x80CEDCDD2D2E2800ull, camera=0x80CED51CC968A800ull;
constexpr uint64_t scientists[]={0xCD588A96B68DC801ull,0xCD588A96B68DD001ull,
    0xCD588A96B68DD004ull,0xCD588A96B68DD401ull,0xCD588A96B68DD801ull};
constexpr uint64_t cleanup=0x80CED5DE844F1000ull; // #955 waits for cinema end
constexpr uint64_t roomDoor=0x80CED81B48B49400ull; // #987 facing player
constexpr uint64_t hallDoor=0xCD588B5802DECC00ull; // #3 back to zone 25
constexpr uint64_t passMarker=0x80CED19D7C959C00ull; // #944 just past player reset #912
constexpr uint64_t exitMarker=0x80CEDF1B73108400ull; // #104 beyond #3
constexpr uint64_t guards[]={0xCD588AD6B6A81001ull,0x80CEDC1D335FF001ull};
constexpr uint64_t parents[]={0x80CEDC1D337B1400ull,0x4F0C6B1F0E68C400ull};
constexpr uint64_t sequence=0xCD588C96F4D9B400ull; // #888 updates the objective
constexpr uint64_t reinforcements=0x80CEDFDC7BA3AC00ull; // #917 owns #987 and the two extra guards
constexpr unsigned guardVtable=0x717320; // NPC - BlackOpps, soldier
using Lookup=uintptr_t(*)(uint64_t);
struct Position { float x,y,z; };
struct alignas(8) Route { unsigned words[0x98/4]; };
struct Plan {
    Route route;
    uintptr_t wait;
    unsigned branch, delay, fallen;
    float seconds;
};
// ONEOFTHM RESOURCE.000, NPC_ACT_CIV_03_ILLUMINATI_LOAD0-0.ANIM.
// The five SEQ_Exc_sci tracks have paired nSE_Blood and nSE_PainSkin events
// at 197,150,131,114,96. Guard tracks in NPC_ACT_MIL have nSE_fire at
// 92,110,133,149,195. Allow rescue through the third death. The first
// visible shot was reported before the first effect in v0.9.39 (press
// times 2.30/2.89 s). Use a 2.20 s first cutoff for this scene only.
constexpr unsigned fourthHit=(1u<<4)|(1u<<3)|(1u<<2)|(1u<<1);
inline bool RescueWindow(float seconds,Plan& plan) {
    plan.fallen=0;
    plan.seconds=seconds;
    if (!(seconds>=0.f && seconds<60.f)) return false;
    const float frame=seconds*30.f;
    if (frame>=66.f)  plan.fallen|=1u<<4; // #979
    if (frame>=110.f) plan.fallen|=1u<<3; // #982
    if (frame>=131.f) plan.fallen|=1u<<2; // #981
    if (frame>=149.f) plan.fallen|=1u<<1; // #978, end of rescue window
    return plan.fallen!=fourthHit;
}

// Standalone check for the optional native NPC shot. A mismatch must
// never affect a normal cutscene, the player's equipment or the rescue.
inline bool ShotRetail(const unsigned char* image) {
    __try {
        if (!image) return false;
        const auto same=[image](unsigned va,const char* bytes,size_t n) {
            return std::memcmp(image+(va-0x400000),bytes,n)==0;
        };
        return
            // Actor's current item and GUID lookup. #970 and #985 use
            // item 4. Descriptor -> factory -> constructor and NPC method.
            same(0x4F9390,"\x8B\x81\x44\x02\x00\x00\x8B\x94\xC1\xDC\x01\x00\x00",13) &&
            same(0x4F939D,"\x8B\x84\xC1\xD8\x01\x00\x00\x52\x50\xB9\xE0\x68\x8D\x00\xE8\x40\x80\xF0\xFF\xC3",20) &&
            same(0x55B61B,"\x8B\xCE\xE8\x6E\xDD\xF9\xFF",7) &&
            same(0x758398,"\x04\x00\x00\x00\x90\x43\x72\x00",8) &&
            same(0x724390,"Weapon SMP",11) && same(0x71A01C,"SMP Rifle",10) &&
            same(0x49F69D,"\xC7\x40\x08\x1C\xA0\x71\x00",7) &&
            same(0x49F6E6,"\xC7\x00\xFC\x9D\x71\x00",6) &&
            same(0x719E24,"\xF0\xF6\x49\x00",4) &&
            same(0x49F723,"\xE8\x38\x00\x00\x00",5) &&
            same(0x49F825,"\xC7\x06\x38\x9E\x71\x00",6) &&
            same(0x71A004,"\xC0\xFA\x49\x00",4) &&
            same(0x49FAC0,"\x55\x8B\xEC\x83\xE4\xF0\x6A\xFF\x68\xB0\x19\x6E\x00",13) &&
            // Cinema and AI fire share NPCFireWeapon. EAX=object, ECX=hit,
            // stack=velocity*, destination*, owner*, float. Returns success.
            same(0x55B082,"\xB9\x01\x00\x00\x00\x8B\xC7",7) &&
            same(0x55B0AD,"\xE8\x1E\x11\xF1\xFF",5) &&
            same(0x55B33C,"\x8D\x54\x24\x14\x52\x8D\x44\x24\x28\x50\x8D\x54\x24\x5C\x52\x8B\xC7\xE8\x7E\x0E\xF1\xFF",22) &&
            same(0x46C1D0,"\x57\x8B\xF8\x8B\x87\xC4\x00\x00\x00\x85\xC0\x7F\x06\x33\xC0\x5F\xC2\x10\x00",19) &&
            same(0x46C1FB,"\x8B\xCF\xFF\x90\xCC\x01\x00\x00\x8B\xF0\x83\xFE\x01",13) &&
            same(0x46C232,"\x8B\xC6\x5E\x5F\xC2\x10\x00",7);
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Byte checks for the original Win32 image, also exercised against A51.exe
// on disk. No new hooks or changes to game code or level assets.
inline bool Retail(const unsigned char* image)
{
    __try {
        if (!image) return false;
        const auto same=[image](unsigned va,const char* bytes,size_t n) {
            return std::memcmp(image+(va-0x400000),bytes,n)==0;
        };
        return
            // UpdateAnims passes cinema+10C to the actor lip sync controller
            // at loco+600. SetTime multiplies by the clip's FPS at +86.
            same(0x4DE247,"\x8B\x88\x0C\x01\x00\x00\x51\x81\xC6\x00\x06\x00\x00\xE8\x87\x7F\x09\x00",18) &&
            same(0x5761FE,"\x0F\xB7\x84\x11\x86\x00\x00\x00\xF3\x0F\x2A\xC0",12) &&
            same(0x57620E,"\xF3\x0F\x59\x44\x24\x0C",6) &&
            // TriggerEx RUN_IF, current index, timed action. See crispy_skip.hpp.
            same(0x45B2DC,"\x8B\x83\x30\x03\x00\x00",6) &&
            same(0x45B2F3,"\x8B\xBB\x34\x03\x00\x00\x83\xFF\x40",9) &&
            same(0x5A98D0,"\xF3\x0F\x10\x44\x24\x04\xF3\x0F\x58\x41\x24\x0F\x2F\x41\x20",15) &&
            // door ctor, current/target state, WakeUp (EAX=this). Native
            // WakeUp respects the script override bit and locked doors.
            same(0x49DE4E,"\xC7\x06\xB0\x9B\x71\x00",6) &&
            same(0x49E7D0,"\x8B\x86\xE8\x01\x00\x00\x3B\x86\xEC\x01\x00\x00",12) &&
            same(0x49E400,"\x55\x8B\xEC\x83\xE4\xF0\x83\xEC\x18\x56\x57\x8B\xF8\x8B\x87\x64\x02\x00\x00\xA8\x08",21) &&
            // character::CanSeeObject(target,TRUE) success sets both
            // CanSeeTarget (8) and TargetSeen (2000h) for GUID at +E10.
            same(0x56770D,"\xE8\x8E\x50\x00\x00\x85\xC0\x0F\x84\x37\x01\x00\x00",13) &&
            same(0x567731,"\x81\xCB\x08\x20\x00\x00\xB9\xE0\x68\x8D\x00\x89\x9E\x8C\x0E\x00\x00",17) &&
            same(0x567755,"\x8B\x96\x14\x0E\x00\x00\x8B\x86\x10\x0E\x00\x00",12) &&
            // Timers advance through actions in order. Delay Execute +2C consumes +24 elapsed.
            same(0x45B33C,"\x47\x83\xC1\x04\x83\xFF\x40\x89\x4C\x24\x0C\x7C\xC7",13) &&
            same(0x72F108,"\xD0\x98\x5A\x00",4) &&
            same(0x5A98DF,"\xF3\x0F\x11\x41\x24\x76\x10\x0F\x57\xC0\xF3\x0F\x11\x41\x24\xB8\x01\x00\x00\x00\xC2\x04\x00",23) &&
            // Door action Execute. Static selector +38, GUID +30, state +40 and logic +44.
            same(0x72F430,"\xA0\xA8\x5A\x00",4) &&
            same(0x5AA8A0,"\x53\x56\x8B\xF1\x8B\x46\x38\x83\xE8\x00",10) &&
            same(0x5AA8D4,"\x8B\x46\x30\x8B\x4E\x34",6) &&
            same(0x5AA911,"\x8B\x4E\x40\x8B\xC7\xE8\x75\x3C\xEF\xFF\x8B\x46\x44\x85\xC0\x8B\x87\x64\x02\x00\x00",21) &&
            same(0x5AA926,"\x74\x14\x83\xE0\xF7\x89\x87\x64\x02\x00\x00",11) &&
            same(0x5AA93C,"\x83\xC8\x08\x89\x87\x64\x02\x00\x00",9) &&
            // door::SetTargetState uses EAX=this, ECX=7. LOCKED transitions to UNLOCKING.
            same(0x49E590,"\x51\x56\x57\x8B\xF8\x8B\x87\xE8\x01\x00\x00\x83\xF8\x01\x89\x8F\xEC\x01\x00\x00\x75\x39\x83\xF9\x07",25) &&
            same(0x49E5B4,"\xC7\x87\xE8\x01\x00\x00\x02\x00\x00\x00",10) &&
            same(0x49E738,"\x5F\x5E\x59\xC3",4) &&
            // OnAdvanceLogic +C4, override bit 8, UpdateState and animated surface, OPEN=7.
            same(0x719C74,"\x40\xE7\x49\x00",4) &&
            same(0x49E740,"\x56\x8B\xF1\x8B\x86\x64\x02\x00\x00\xA8\x10\x57\x74\x7E",14) &&
            same(0x49E7CC,"\xA8\x08\x74\x1E",4) &&
            same(0x49E81D,"\x8B\x7C\x24\x0C\x57\xE8\x69\x00\x00\x00\x57\x8B\xCE\xE8\x41\x99\x02\x00\x5F\x5E\xC2\x04\x00",23) &&
            same(0x49E890,"\x55\x8B\xEC\x83\xE4\xF0\x83\xEC\x2C\x8B\x86\xE8\x01\x00\x00",15) &&
            same(0x49E9E1,"\x8B\x86\xEC\x01\x00\x00\x83\xF8\x07\x75\x07\xB9\x06\x00\x00\x00",16) &&
            same(0x49EAC6,"\xB9\x07\x00\x00\x00\x8B\xC6\xE8\x0E\x01\x00\x00",12) &&
            // NPC - BlackOpps descriptor -> factory +28 -> soldier ctor at 4914C0.
            same(0x717A30,"NPC - BlackOpps",16) &&
            same(0x4912DD,"\xC7\x40\x08\x30\x7A\x71\x00",7) &&
            same(0x491326,"\xC7\x00\x58\x76\x71\x00",6) &&
            same(0x717680,"\x30\x13\x49\x00",4) &&
            same(0x491362,"\x50\xE8\x58\x01\x00\x00",6) &&
            same(0x491508,"\xC7\x07\x20\x73\x71\x00",6) &&
            // OnActivate/TriggerState. Faction +AC and BlackOps entry.
            same(guardVtable+0x3C,"\xF0\x56\x56\x00",4) &&
            same(guardVtable+0x2C4,"\x30\x2B\x56\x00",4) &&
            same(0x4FD54A,"\x8B\x86\xAC\x00\x00\x00",6) &&
            same(0x77DA30,"\x00\x01\x00\x00\xFC\x79\x71\x00",8) &&
            same(0x7179FC,"BlackOps",9) &&
            // AI Execute resolves the character at +20, including the variable selector at +38.
            same(0x5B3430,"\x8D\x4E\x20\xE8\x08\xEA\xFD\xFF",8) &&
            same(0x591E40,"\x8B\x51\x18\x33\xC0\x2B\xD0\x74\x1F\x4A\x75\x36\x8B\x49\x0C",15) &&
            same(0x591E76,"\x51\x52\xB9\xE0\x68\x8D\x00\xE8\x6E\xF5\xE6\xFF\xC3",13) &&
            // AI_ATTACK_GUID ctor and type 2. SetupState copies flags, target GUID and ATTACK=6.
            same(0x54BE5D,"\xC7\x00\x1C\xDF\x72\x00\x83\xC9\xFF\xC7\x40\x58\x10\xC7\x72\x00",16) &&
            same(0x54BE73,"\xC7\x40\x68\x00\x00\x00\x00\xC7\x40\x6C\x00\x00\x00\x00\xC7\x40\x70\x00\x00\x00\x00",21) &&
            same(0x72DF50,"\xF0\x27\x5A\x00",4) &&
            same(0x5A27F0,"\xB8\x02\x00\x00\x00\xC3",6) &&
            same(0x5626A1,"\x8B\x4F\x4C\x89\x8D\xB0\x09\x00\x00\x8B\x57\x54\x89\x95\xAC\x09\x00\x00",18) &&
            // ResponseList bit 5 is invincibility while this particular AI
            // action is running. The trigger state's IgnorePain checks it.
            same(0x72C78C,"ResponseList\\Invincible",24) &&
            same(0x592217,"\xBA\x8C\xC7\x72\x00\xE8\x1F\x0A\xF7\xFF",10) &&
            same(0x592259,"\x83\xC8\x20\x5E\x89\x45\x04",7) &&
            same(0x5AD270,"\x8B\x81\x7C\x01\x00\x00\x24\x20\x2C\x20",10) &&
            same(0x562A58,"\x25\x27\x56\x00\xE0\x26\x56\x00",8) &&
            same(0x5626FC,"\xE8\x7F\x02\x04\x00",5) &&
            same(0x562714,"\xC7\x85\x90\x09\x00\x00\x06\x00\x00\x00",10) &&
            same(0x562D6E,"\x8B\x55\x00\x6A\x00\x57\x8B\xCD\xFF\x92\xEC\x02\x00\x00",14) &&
            same(0x5A2980,"\x8B\x42\x70\x56\x57\x33\xFF\x33\xF6\x2B\xC7\x74\x1F",13) &&
            // AI_DEATH ctor, type/state 8, ragdoll kind, force, radius and marker selector.
            same(0x5A1997,"\xC7\x00\x58\xDC\x72\x00\x33\xD2\x89\x50\x58\x83\xC9\xFF\x89\x48\x5C\x89\x48\x60\xC7\x40\x68\x10\xC7\x72\x00",27) &&
            same(0x5A19B2,"\x89\x48\x70\x89\x48\x74\x89\x50\x78\x89\x50\x7C",12) &&
            same(0x5A19BE,"\x89\x90\x80\x00\x00\x00\xF3\x0F\x11\x80\x88\x00\x00\x00",14) &&
            same(0x5A19D4,"\xF3\x0F\x11\x80\x8C\x00\x00\x00\xC2\x08\x00",11) &&
            same(0x72DC8C,"\x70\x19\x5A\x00\x70\x19\x5A\x00",8) &&
            same(0x5A1970,"\xB8\x08\x00\x00\x00\xC3",6) &&
            same(0x562A74,"\xC5\x29\x56\x00",4) &&
            same(0x5629D7,"\x8B\x07\x8B\xCF\xFF\x50\x38\x89\x85\x90\x09\x00\x00\x8B\x4F\x58\x8B\xC7\x89\x8D\x30\x09\x00\x00",24) &&
            same(0x555FB0,"\x8B\x40\x60\x83\xF8\xFF\x74\x10",8) &&
            same(0x555FD0,"\x8B\x40\x5C\x83\xF8\xFF\x74\x10",8) &&
            same(0x562A18,"\x8B\x8F\x88\x00\x00\x00\x89\x8D\x34\x09\x00\x00\x8B\x97\x8C\x00\x00\x00\x89\x95\x38\x09\x00\x00",24) &&
            same(0x555FF0,"\x8B\x8A\x80\x00\x00\x00\x83\xE9\x00\x74\x32",11) &&
            same(0x55602D,"\x8B\x4A\x78\x89\x08\x8B\x52\x7C\x89\x50\x04\xC3",12) &&
            // Bullet tracer uses ESI=manager, ECX=0, fade/start/end/color, callee pops 16.
            same(0x554138,"\xBE\xD0\x65\x91\x00",5) &&
            same(0x554174,"\x33\xC9\xE8\xE5\xFD\xF0\xFF",7) &&
            same(0x463F60,"\x0F\x57\xD2\x53\x8B\x1C\x8E\x55\x8B\x6C\x24\x18\x57",13) &&
            same(0x463FD8,"\x8B\x14\x8E\xF3\x0F\x10\x44\x24\x10\x8B\x5C\x24\x14\x8B\xC7\xC1\xE0\x06\x03",19) &&
            same(0x464080,"\x66\x89\x56\x10\x8B\xC1\x5B\xC2\x10\x00",10) &&
            // Friendly Scientist ctor 46A05E writes vtable 711E58.
            same(0x46A05E,"\xC7\x06\x58\x1E\x71\x00",6) &&
            same(0x711E58+0x3C,"\xF0\x56\x56\x00",4) &&
            same(0x711E58+0x2C4,"\x30\x2B\x56\x00",4) &&
            // OnActivate(TRUE) exits HOLD. TriggerState checks dead +C4,
            // enters state 3 and copies the action into the actor at 562D7F.
            same(0x5656F0,"\x56\x57\x8B\xF9\x83\xA7\xC4\x10\x00\x00\xFD",11) &&
            same(0x562B30,"\x83\xEC\x0C\x55\x8B\xE9\x8B\x85\xC4\x00\x00\x00",12) &&
            same(0x562B44,"\x8B\x85\xF4\x05\x00\x00\x85\xC0\x74\x0A\x83\x78\x48\x08",14) &&
            same(0x562B73,"\x8B\x55\x00\x6A\x01\x8B\xCD\xFF\x52\x3C",10) &&
            same(0x562D7C,"\x55\x8B\xFE\xE8\xDC\xF8\xFF\xFF",8) &&
            same(0x5B3453,"\x8B\x45\x00\x56\x8B\xCD\xFF\x90\xC4\x02\x00\x00",12) &&
            // TriggerEx action table +8C and OnActivate(FALSE), also see crispy_skip.hpp.
            same(0x45B302,"\x8D\x8C\xBB\x8C\x00\x00\x00",7) &&
            same(0x710778+0x3C,"\x00\xAE\x45\x00",4) &&
            same(0x45AE00,"\x53\x55\x56\x57\x8B\x7C\x24\x14\x8B\xD9\x89\xBB\x20\x03\x00\x00",16) &&
            // Block-on-cinema vtable 72F14C, Execute reads +20/+24.
            same(0x72F178,"\x80\x9A\x5A\x00",4) &&
            same(0x5A9A80,"\x56\x8B\xF1\x8B\x46\x20\x8B\x4E\x24",9) &&
            // Path action #21. Constructor initializes through +90. Static
            // destination at +68/+6C, selector +70. Distance +78, style +80.
            same(0x5A8B77,"\xC7\x00\x68\xEE\x72\x00\xC7\x40\x58\x10\xC7\x72\x00",13) &&
            same(0x5A8BC6,"\x89\x88\x90\x00\x00\x00\xC2\x08\x00",9) &&
            same(0x5A29AC,"\x8B\x4A\x68\x8B\x42\x6C",6) &&
            same(0x56277F,"\x8B\x4F\x78\x89\x8D\xB0\x08\x00\x00\x8B\x97\x80\x00\x00\x00",15) &&
            // Object Destroy action 5A3325 passes GUID at +8 and immediate=0
            // to obj_mgr::DestroyObject, ECX=8D68E0, ret 0C at 4604A5.
            same(0x5A3325,"\x8B\x48\x0C\x8B\x50\x08\x6A\x00\x51\x52\xB9\xE0\x68\x8D\x00\xE8\xB7\xCF\xEB\xFF",20) &&
            same(0x4602F0,"\x51\x8B\x44\x24\x0C\x55\x56\x8B\xE9\x8B\x4C\x24\x10",13);
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Only call inside the SEH scopes below. Object GUID +8, L2W translation
// +40 (same fields used for pickup positions in gamestate.cpp).
template<class T> inline T Read(uintptr_t base,unsigned offset) {
    T value;
    std::memcpy(&value,reinterpret_cast<const void*>(base+offset),sizeof value);
    return value;
}
inline bool Actor(uintptr_t p,unsigned i,Position& pos,bool allowDead=false)
{
    __try {
        if (!p || i>=5 || Read<unsigned>(p,0)!=0x711E58 || Read<uint64_t>(p,8)!=scientists[i] ||
            (!allowDead && Read<unsigned>(p,0xC4))) return false;
        pos=Read<Position>(p,0x40);
        return std::fabs(pos.y-300)<250 && pos.x>-18100 && pos.x<-13200 && pos.z>24700 && pos.z<29100;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
inline bool At(uintptr_t obj,uint64_t id,float x,float z) {
    if (!obj || Read<uint64_t>(obj,8)!=id) return false;
    const auto p=Read<Position>(obj,0x40);
    return std::fabs(p.x-x)<2 && std::fabs(p.y-300)<2 && std::fabs(p.z-z)<2;
}
inline bool Door(uintptr_t obj,uint64_t id) {
    return (id==roomDoor ? At(obj,id,-16200,27810) : id==hallDoor && At(obj,id,-14200,26400)) &&
           Read<unsigned>(obj,0)==0x719BB0 && Read<unsigned>(obj,0x1E8)<=9;
}
inline bool Guard(uintptr_t npc,uint64_t id,Position& p) {
    if (!npc || !id || Read<unsigned>(npc,0)!=guardVtable || Read<uint64_t>(npc,8)!=id ||
        Read<unsigned>(npc,0xC4) || Read<unsigned>(npc,0xAC)!=0x100) return false;
    p=Read<Position>(npc,0x40);
    return std::fabs(p.y-300)<250 && p.x>-19400 && p.x<-13200 && p.z>25500 && p.z<29200;
}
inline bool Open(uintptr_t door) {
    const unsigned state=Read<unsigned>(door,0x1E8);
    return state==7 || state==8;
}
inline bool CanWake(uintptr_t door) {
    const unsigned state=Read<unsigned>(door,0x1E8);
    return (state==3 || state==4 || state==5) && Read<unsigned>(door,0x1EC)!=7 &&
           !(Read<unsigned>(door,0x264)&8);
}
// These nonblocking actions are copied synchronously by character::TriggerState.
// Keep the original level action and its parent untouched.
inline Route Attack(const Route& run,uint64_t player) {
    Route a=run;
    a.words[0]=0x72DF1C; // AI_ATTACK_GUID. Same static object_affecter as RUN.
    a.words[0x54/4]=0;   // listen to combat, sight, sound and alerts
    std::memcpy(a.words+0x68/4,&player,8);
    return a;
}
inline Route FatalHit(const Route& run) {
    Route a{};
    std::memcpy(a.words,run.words,0x58); // common actions_ex_ai_base
    a.words[0]=0x72DC58;
    a.words[0x54/4]=0;
    // AI_DEATH constructor 5A1997. Moving ragdoll (0), empty anim names,
    // no force marker and no blast. #955 would freeze all five bodies.
    a.words[0x5C/4]=a.words[0x60/4]=~0u;
    a.words[0x68/4]=0x72C710;
    a.words[0x70/4]=a.words[0x74/4]=~0u;
    const float radius=500.f;
    std::memcpy(a.words+0x8C/4,&radius,4);
    return a;
}
enum class Step { Wait, Run, Turn, Retry, Clear };
struct Runner {
    bool running=false, turned=false, retried=false;
    DWORD started=0;
    Position previous{};
    bool AtDoor(const Position& p) const {
        // #987 faces +X. Acquire on approach. A long frame may skip
        // right across the threshold, so accept a crossing as well.
        return running && !turned && p.x>previous.x && p.x>=-16500 &&
               previous.x<-15800 && std::fabs(p.z-27810)<550;
    }
    Step Next(DWORD age,const Position& p) const {
        if (!running) return Step::Run;
        // Reach the player side of the room first. A direct route to #104
        // can cut the corner before passing the player at (-14500,27500).
        if (!turned && p.x>=-14450 && p.z>26600) return Step::Turn;
        if (turned && p.z<26150 && std::fabs(p.x+14200)<360) return Step::Clear;
        if (!retried && age-started>=6500) return Step::Retry;
        return Step::Wait;
    }
};
inline bool Active(uintptr_t t,uint64_t id) {
    return t && Read<unsigned>(t,0)==0x710778 && Read<uint64_t>(t,8)==id && Read<unsigned>(t,0x330)==1;
}
inline uintptr_t Action(uintptr_t t,uint64_t id,unsigned index,unsigned type) {
    const auto a=Read<uintptr_t>(t,0x8C+4*index);
    return a && Read<unsigned>(a,0)==type && Read<uint64_t>(a,8)==id ? a : 0;
}
inline uintptr_t Timer(uintptr_t t,uint64_t id,unsigned index,float duration) {
    const auto a=Action(t,id,index,0x72F0DC);
    return a && Read<float>(a,0x20)==duration ? a : 0;
}
inline bool Delay(uintptr_t t,unsigned branch,unsigned index)
{
    if (branch>1 || !Active(t,parents[branch]) || Read<unsigned>(t,0x334)!=index ||
        (index!=12 && !(branch && index==14))) return false;
    const float duration=branch ? (index==12 ? 1.f : 9.f) : 10.f;
    return Timer(t,parents[branch],index,duration)!=0;
}
// Only advance active, known waits. Never rewind a later part of either
// script, particularly #917's blocking AI commands or the rear door cleanup.
inline bool ReleaseExtras(uintptr_t t) {
    if (!Active(t,reinforcements) || Read<unsigned>(t,0x334)!=4 || !Timer(t,reinforcements,4,7.f)) return false;
    const auto door=Action(t,reinforcements,8,0x72F404);
    if (!door || Read<unsigned>(door,0x38) || Read<uint64_t>(door,0x30)!=roomDoor ||
        Read<unsigned>(door,0x40)!=7 || Read<unsigned>(door,0x44)!=1) return false;
    // Resume at the level's move to #943, OPEN #987, activate both extras.
    *reinterpret_cast<unsigned*>(t+0x334)=7;
    return true;
}
inline bool ReleaseObjective(uintptr_t t) {
    if (!Active(t,sequence) || Read<unsigned>(t,0x334)!=3) return false;
    const auto a=Timer(t,sequence,3,10.5f);
    if (!a) return false;
    *reinterpret_cast<float*>(a+0x24)=10.51f;
    return true;
}
// Jump over the remaining camera waits and the second film (#950). Leave
// CinemaOn=FALSE, the player reset and guard faction changes to the level.
inline bool ReleaseCamera(Lookup find,const Plan& plan) {
    __try {
        if (plan.branch>1) return false;
        const auto t=find(parents[plan.branch]);
        if (!Delay(t,plan.branch,plan.delay)) return false;
        const auto pause=Timer(t,parents[plan.branch],plan.branch ? 20 : 18,1.5f);
        if (!pause) return false;
        // 5A98D0 consumes elapsed > duration and resets elapsed to zero.
        // Keep the level's reset and both BlackOps faction assignments.
        *reinterpret_cast<float*>(pause+0x24)=1.51f;
        *reinterpret_cast<unsigned*>(t+0x334)=plan.branch ? 19u : 16u;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
inline bool Prepare(Lookup find,Plan& plan)
{
    __try {
        if (!At(find(passMarker),passMarker,-14100,27200) || !At(find(exitMarker),exitMarker,-14200,25700) ||
            !Door(find(roomDoor),roomDoor) || !Door(find(hallDoor),hallDoor)) return false;
        const auto guard=find(guards[0]);
        if (!guard || Read<uint64_t>(guard,8)!=guards[0] || Read<unsigned>(guard,0)!=guardVtable) return false;
        for (unsigned i=0;i<5;++i) {
            Position p;
            if (!Actor(find(scientists[i]),i,p,(plan.fallen&(1u<<i))!=0) ||
                std::fabs(p.x+17100)>450 || std::fabs(p.z-27950)>750) return false;
        }
        plan.wait=find(cleanup);
        if (plan.wait) {
            if (Read<unsigned>(plan.wait,0)!=0x710778 || Read<uint64_t>(plan.wait,8)!=cleanup) return false;
            const auto block=Read<uintptr_t>(plan.wait,0x8C);
            if (!block || Read<unsigned>(block,0)!=0x72F14C || Read<uint64_t>(block,8)!=cleanup ||
                Read<uint64_t>(block,0x20)!=cinema) return false;
        }
        // Both branches of the room script have the same nonblocking RUN
        // action to #938. Copy its settings locally. Never edit the original.
        for (unsigned branch=0;branch<2;++branch) {
            const auto trigger=find(parents[branch]);
            if (!trigger) continue;
            const auto index=Read<unsigned>(trigger,0x334);
            if (!Delay(trigger,branch,index) || !Timer(trigger,parents[branch],branch ? 20 : 18,1.5f)) continue;
            const auto off=Read<uintptr_t>(trigger,0x8C+4*(branch ? 19 : 16));
            if (!off || Read<uint64_t>(off,8)!=parents[branch]) continue;
            const auto a=Read<uintptr_t>(trigger,0x8C+4*(branch ? 23 : 21));
            // 5B3398 parent +8, 5B3467 blocking +40, 5626A1 must-succeed +4C.
            if (!a || Read<unsigned>(a,0)!=0x72EE68 || Read<uint64_t>(a,8)!=parents[branch] ||
                Read<unsigned>(a,0x40) || Read<unsigned>(a,0x4C) || Read<unsigned>(a,0x58)!=0x72C710 ||
                Read<unsigned>(a,0x70) || Read<uint64_t>(a,0x68)!=0x80CEDC1D3363C000ull ||
                Read<float>(a,0x78)!=150.f || Read<unsigned>(a,0x84)!=2) continue;
            std::memcpy(plan.route.words,reinterpret_cast<const void*>(a),0x94);
            std::memcpy(plan.route.words+0x68/4,&passMarker,8);
            plan.branch=branch;
            plan.delay=index;
            return true;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
    return false;
}
}
