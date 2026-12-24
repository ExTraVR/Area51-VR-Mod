// Two native submissions from one immutable NPC or ragdoll skin command.
// Pass 1 runs inside the left world render. Pass 2 replaces the matching
// submission inside the right world render. Each uses that eye's ordinary
// queue, visibility, depth, lighting and stereo c92 transform. No extra
// Present, simulation tick, deferred D3D state, or second copy on screen.
#include "enemy_stereo.hpp"
#include "config.hpp"
#include "log.hpp"
#include "mutant_target.hpp"
#include <windows.h>
#include <MinHook.h>
#include <cstddef>
#include <cstring>

namespace vr::enemy_stereo {
namespace {
constexpr uintptr_t kBase=0x400000, kPose=0x4F6A06, kSkin=0x4F6BE8, kCloak=0x4F6C85;
constexpr uintptr_t kRagdoll=0x540141, kCorpseReturn=0x452EC0;
constexpr uintptr_t kPropPose=0x4C5E29, kProp=0x4C5E4A;
constexpr uintptr_t kPip=0x7B3344;
constexpr unsigned kMaxActors=64, kMaxBones=256;

bool Retail(const unsigned char* image)
{
    if (!image) return false;
    auto same=[image](unsigned va,const char* bytes,size_t count) {
        return !std::memcmp(image+(va-kBase),bytes,count);
    };
    // Retail actor::OnRender (0x4F6800, "CLOAK" at 0x4F68B2). EBX = actor.
    // 0x4F69F1 passes &count, high/low LOD and actor to GetBonesForRender.
    // The count at esp+14h gets reused as a temporary in the glow path.
    // 0x4FBE95 stores the final count, 0x4FBEF6 sizes matrices as count << 6.
    // The second game pass must never keep a pointer into frame scratch.
    return same(0x4F6809,"\x53\x8B\xD9",3) &&
        same(0x4F69F1,"\x8D\x54\x24\x14\x52\x51\x50\x53\xC7\x44\x24\x24\x00\x00\x00\x00"
                      "\xE8\x4A\x54\x00\x00\x8B\xF8\x85\xFF\x89\x7C\x24\x10\x0F\x84\x8A\x02\x00\x00",35) &&
        same(0x4FBE95,"\x89\x13\x75\x08\x5E\x5D\x33\xC0\x5B\xC2\x10\x00",12) &&
        same(0x4FBEED,"\x8B\x0B\xA1\xFC\xAA\x7C\x00\x8B\xF1\xC1\xE6\x06",12) &&
        same(0x4F6A14,"\x8B\x43\x70\x24\x3F\xF6\xD8\x1B\xC0\x83\xE0\x40",12) &&
        // Actor glow checks g_RenderContext.m_bIsPipRender. Never record a monitor.
        same(0x4F6A2F,"\xA1\x44\x33\x7B\x00\x85\xC0\x0F\x85\xDD\x00\x00\x00",13) &&
        // SkinInst::Render: ESI skin, EAX ambient, stack matrices, flags, LOD.
        // 0x51E8CE forwards the skin handle at +4 to render::AddSkinInstance.
        same(0x4F6BCC,"\x8B\x4C\x24\x1C\x8B\x54\x24\x18\x8B\x03\x51\x52\x56\x57\x8B\xCB"
                      "\xFF\x90\x70\x02\x00\x00\x8B\xF0\x8D\x44\x24\x1C\xE8\xF3\x7B\x02\x00\xE9\x98\x00\x00\x00",38) &&
        same(0x51E8CA,"\x8B\x4D\x08\x52\x8B\x56\x04\x50\x51\x52\xE8\xC7\x79\xEF\xFF\x83\xC4\x1C\x8B\xE5\x5D\xC2\x10\x00",24) &&
        // RenderDistortion: ECX ambient, extra skin argument first and normal
        // rotation last. +C4 is the death check just before OnRenderWeapon.
        same(0x4F6C68,"\x8B\x44\x24\x20\x88\x4C\x24\x13\x8B\x4C\x24\x1C\x50\x51\x56\x57"
                      "\x8B\xCB\xFF\x92\x70\x02\x00\x00\x50\x8D\x4C\x24\x24\xE8\x66\x7C\x02\x00"
                      "\x8B\x83\xC4\x00\x00\x00\x85\xC0",42) &&
        same(0x51E920,"\x8B\x48\x04\x8B\x44\x24\x28\x52\x51\xE8\x42\x7D\xEF\xFF\x83\xC4\x18\xC2\x18\x00",20) &&
        // actor::OnDeath sets +C4 before clearing ATTR_LIVING at +4. Only
        // accept that nonliving case, never ATTR_DESTROY (0x46042C).
        same(0x4F7901,"\xC7\x87\xC4\x00\x00\x00\x01\x00\x00\x00",10) &&
        same(0x4F79F4,"\x8B\x4F\x04\x8B\xC1\x25\xFB\xFF\xFE\xFF\x33\xC8\xF6\xC1\x08\x89\x47\x04",18) &&
        same(0x46042C,"\xC7\x47\x04\x00\x02\x00\x00",7) &&
        // Same verified GUID, living attribute and player faction test as the dash.
        dash::TargetLayout(image) && dash::AssistLayout(image);
}

bool RagdollLayout(const unsigned char* image)
{
    if (!image) return false;
    auto same=[image](unsigned va,const auto& bytes) {
        return !std::memcmp(image+(va-kBase),bytes,sizeof(bytes)-1);
    };
    // Retail actor::CreateCorpseObject stores the new object's GUID at
    // actor+D0/D4 before calling corpse::Initialize (0x4F7D4C). This stays
    // usable even after OnPain clears the corpse's origin at 0x453660.
    return same(0x4F7D18,"\x8B\x08\x89\x8E\xD0\x00\x00\x00\x8B\x50\x04\x89\x96\xD4\x00\x00\x00") &&
        same(0x4F7D4B,"\x56\xE8\x0F\xA9\xF5\xFF") &&
        // Actor-created bodies request pop fix (push 1, 0x4526BB), unlike
        // placed bodies (push 0, 0x452988). Init sets physics bit 0x10,
        // GetBoneL2Ws tests it before applying the animation correction.
        same(0x4526BA,"\x51\x6A\x01\x8B\xCE") &&
        same(0x4526D1,"\x8D\xBB\xD0\x00\x00\x00\xFF\x92\x70\x02\x00\x00\x57\x8B\xF8\xE8\xDB\xD8\x0E\x00") &&
        same(0x452986,"\x6A\x00\x6A\x00\x57\xE8\xF0\xB5\x0E\x00") &&
        same(0x53E0E4,"\x8B\x3E\xC1\xE0\x04\x33\xC7\x83\xE0\x10\x8B\xCF\x33\xC8\x8A\xC1\xA8\x10") &&
        same(0x540EEC,"\x8B\x55\x08\x8A\x02\x33\xDB\xA8\x10") &&
        // corpse::OnRender passes EDI = corpse+D0 to physics_inst::Render.
        // At its SkinInst::Render call, ESI = physics+A4. The saved ESI
        // (corpse), count, LOD, return PC and ambient sit at esp+10h,
        // +14h, +18h, +20h and +28h after the four outgoing pushes.
        same(0x452E00,"\x83\xEC\x08\x53\x56\x8B\xF1") &&
        same(0x452EAC,"\x57\x8D\xBE\xD0\x00\x00\x00\x88\x59\x02\x88\x51\x01\x88\x01\xE8\x40\xD2\x0E\x00\x5F") &&
        same(0x540100,"\x8B\x87\xA4\x00\x00\x00\x83\xEC\x0C\x56\x8D\xB7\xA4\x00\x00\x00"
                      "\x8B\xCE\xFF\x50\x20\x85\xC0\x74\x3B\x8D\x4C\x24\x04\x51\x8D\x54\x24\x0C"
                      "\x52\x57\xE8\x57\x05\x00\x00\x85\xC0\x74\x27\x8B\x4C\x24\x0C\x8B\x54\x24\x08"
                      "\x51\x8B\x4C\x24\x18\x52\x51\x50\x8D\x44\x24\x28\xE8\x9A\xE6\xFD\xFF") &&
        // GetBoneL2Ws writes the active count through arg 3. The matrix
        // cache allocates that many 64-byte matrices (0x57A68B).
        same(0x5406EB,"\x8B\x75\x10\x81\xC2\xCC\x00\x00\x00\x8B\xC8\x89\x06\x89\x54\x24\x3C\xE8\x6F\x9F\x03\x00") &&
        same(0x57A688,"\x89\x4A\x08\xC1\xE1\x06");
}

// Crispy, Ramirez, Cole and McCan in the elevator film (UNDRGRND). They are
// SkinPropSurf objects, not actors, so actor::OnRender never sees them.
constexpr uint64_t kRiders[]={0x82D6079D82AAA401ull,0x82D6079D82AC8801ull,
                              0x82D60B9D82AFC401ull,0x82D60B9D82B0EC01ull};
bool PropLayout(const unsigned char* image)
{
    if (!image) return false;
    auto same=[image](unsigned va,const auto& bytes) {
        return !std::memcmp(image+(va-kBase),bytes,sizeof(bytes)-1);
    };
    // Retail skin_prop_surface::OnRender. EBX = object, skin at +80, anim
    // player at +B0. At 0x4C5E29 EDI = matrices and esp+18h = bone count,
    // which the floor colour overwrites before SkinInst::Render at 0x4C5E4A.
    return same(0x4C5DD9,"\x8D\xB3\x80\x00\x00\x00") &&
        same(0x4C5E02,"\x8B\x43\x70\x89\x44\x24\x10\x8D\xBB\xB0\x00\x00\x00\x8B\xC7"
                      "\xE8\x5A\xE3\x0A\x00\x89\x44\x24\x18\x6A\x01\x8B\xC7\xE8\x7D\xE4\x0A\x00"
                      "\x8B\xF8\x85\xFF\x74\x26\x8D\x44\x24\x18\x8B\xCB\xE8\xEC\xF9\xFF\xFF"
                      "\x8B\x4C\x24\x10\x80\xE1\x3F\xF6\xD9\x56\x8B\x74\x24\x18\x55"
                      "\x1B\xC9\x83\xE1\x40\x51\x57\xE8\x91\x89\x05\x00");
}
bool PropsVerified()
{
    const auto image=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    __try { return uintptr_t(image)==kBase && PropLayout(image); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Optional diagnostics only. A mismatch must never disable pose pairing.
bool DeathLayout(const unsigned char* image)
{
    if (!image) return false;
    auto same=[image](unsigned va,const auto& bytes) {
        return !std::memcmp(image+(va-kBase),bytes,sizeof(bytes)-1);
    };
    // Retail character_death_state::OnEnter loads actor+46C and sets
    // loco+6F0 bit 0. Both PlayDeathAnim overloads store PlayAnim's result
    // in that bit. OnSpawn clears it. The actor's +C4 can still be zero.
    return same(0x56ED5F,"\x8B\xB8\x6C\x04\x00\x00\xE8\x16\x46\xFF\xFF\x83\x8F\xF0\x06\x00\x00\x01") &&
        same(0x5247DE,"\x33\xC8\x83\xE1\x01\x33\xD1\x89\x97\xF0\x06\x00\x00") &&
        same(0x5248D3,"\x33\xD0\x8B\x86\xF0\x06\x00\x00\x83\xE2\x01\x33\xC2\x89\x86\xF0\x06\x00\x00") &&
        same(0x4F7B51,"\x8B\x83\x6C\x04\x00\x00\x3B\xC6\x74\x07\x83\xA0\xF0\x06\x00\x00\xFE") &&
        // OnAdvance checks signed frame count +D4 and current frame +D8
        // on the same loco, then switches on actor+CC. Animated deaths
        // write 0 or 3 after PlayDeathAnim. Direct ragdolls write 2.
        same(0x56EDEE,"\x8B\x4F\x6C\x8B\xB1\x6C\x04\x00\x00") &&
        same(0x56EE1D,"\x0F\xBF\x8E\xD4\x00\x00\x00\xF3\x0F\x10\x8E\xD8\x00\x00\x00") &&
        same(0x56EE58,"\x8B\x91\xCC\x00\x00\x00\x83\xEA\x00\x0F\x84\xB9\x00\x00\x00\x4A\x74\x2F\x4A") &&
        same(0x56FA3D,"\xFF\x52\x30\x8B\x4E\x6C\xC7\x81\xCC\x00\x00\x00\x00\x00\x00\x00") &&
        same(0x56F894,"\xFF\x52\x30\x8B\x46\x6C\xC7\x80\xCC\x00\x00\x00\x03\x00\x00\x00") &&
        same(0x56F0C0,"\xC7\x80\xCC\x00\x00\x00\x02\x00\x00\x00") &&
        // character::OnRender skips actors with a corpse GUID (+D0/D4).
        // IsEnemyFaction tests neutral (0x80) separately from friends.
        same(0x55A697,"\x8B\x87\xD0\x00\x00\x00\x0B\x87\xD4\x00\x00\x00\x75\x12\x8B\xCF\xE8\x54\xC1\xF9\xFF") &&
        same(0x4B6817,"\x3D\x80\x00\x00\x00\x74\xCF");
}

bool DeathVerified()
{
    const auto image=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    __try { return uintptr_t(image)==kBase && DeathLayout(image); }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool Verified(bool& ragdolls)
{
    const auto image=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    __try {
        if (uintptr_t(image)!=kBase || !Retail(image)) return false;
        ragdolls=RagdollLayout(image);
        return true;
    }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool Hostile(uintptr_t player,uintptr_t actor)
{
    // 0x4FD53A..0x4FD556, verified by AssistLayout. A mutated player can
    // have different enemies, so ask again on the right eye as well.
    unsigned faction=(dash::Field<unsigned>(actor,0x524)&0x800) ?
        0x20000u : dash::Field<unsigned>(actor,0xAC);
    int result;
    __asm {
        mov ecx,player
        mov eax,faction
        mov edx,004B67B0h
        call edx
        mov result,eax
    }
    return result!=0;
}

// PUSHFD / PUSHAD image, followed by the original outgoing stack arguments.
struct Registers { uintptr_t edi,esi,ebp,esp,ebx,edx,ecx,eax,flags; };
static_assert(sizeof(Registers)==36 && sizeof(uintptr_t)==4);
enum Stage : unsigned { Pose, Skin, Cloak, Ragdoll, PropPose, Prop };
enum Kind : unsigned { Enemy, NonHostile, Dying, Fallen, Rider, KindCount };
enum DeathSide : unsigned { NoClip, FriendlyClip, EnemyClip, OtherClip, SideCount };
struct DeathSample { DeathSide side; unsigned type; int frames; float frame; };
struct DeathCounts { unsigned left,replayed,unconfirmed; };
struct Pending { uintptr_t actor,matrices; unsigned count; };
struct Key {
    uint64_t id;
    uintptr_t actor,skin;
    unsigned handle,count,low,high;
    Stage stage;
    Kind kind;
};
struct alignas(16) Packet {
    Key key;
    DeathSample death; // Diagnostics only, never part of the match key.
    unsigned flags,ambient;
    float normal[3];
    unsigned consumed;
    alignas(16) float matrices[kMaxBones][16];
};
struct Pair {
    int eye=-1;
    unsigned frame=0,used=0;
    long long display=0;
    uintptr_t player=0;
    Pending pending{};
};
struct Counters { unsigned first,second,miss,ignored,full,fault,invalidBody,replays[KindCount]; };
Pair pair;
Packet packets[kMaxActors];
Counters stats{};
unsigned ridersPaired=0; // one bit for each of kRiders
bool watchDeaths=false;
DeathCounts deaths[SideCount]{};
unsigned deathReadFaults=0,invalidFrames=0;
DWORD renderThread=0;
void *poseNext=nullptr,*skinNext=nullptr,*cloakNext=nullptr,*ragdollNext=nullptr;
void *propPoseNext=nullptr,*propNext=nullptr;

void Begin(int eye,unsigned frame,long long display,uintptr_t player)
{
    if (!player || display<=0 || (eye!=0 && (eye!=1 || pair.eye!=0 ||
        pair.frame+1!=frame || pair.display!=display || pair.player!=player))) {
        pair={};
        return;
    }
    if (eye==0) pair={};
    pair.eye=eye;
    pair.frame=frame;
    pair.display=display;
    pair.player=player;
    pair.pending={};
}

Packet* Submit(const Key& key,const uintptr_t* args,uintptr_t ambient)
{
    for (unsigned i=0;i<pair.used;++i) {
        Packet& p=packets[i];
        const Key& a=p.key;
        if (a.id!=key.id) continue;
        // Never guess by distance, mesh size or draw order. Also decline a
        // second submission of the same actor, including another camera.
        if (pair.eye==0) return nullptr;
        if (p.consumed || a.actor!=key.actor || a.skin!=key.skin || a.kind!=key.kind ||
            a.handle!=key.handle || a.stage!=key.stage || a.count!=key.count ||
            a.low!=key.low || a.high!=key.high) break;
        p.consumed=true;
        ++stats.second;
        if (++stats.replays[key.kind]==1) {
            constexpr const char* names[]={"enemy","non-hostile NPC","NPC flagged dead","NPC ragdoll","elevator team member"};
            VR_LOG_INFO("NPC stereo: replayed the first matching %s in the right eye.",names[key.kind]);
        }
        return &p;
    }
    if (pair.eye!=0) {
        if (++stats.miss==1)
            VR_LOG_INFO("NPC stereo: no matching left-eye pose. Keeping this right-eye draw live.");
        return nullptr;
    }
    if (pair.used==kMaxActors) {
        if (++stats.full==1)
            VR_LOG_WARN("NPC stereo: pair is full. Additional NPCs keep ordinary AER.");
        return nullptr;
    }
    Packet& p=packets[pair.used];
    p.key=key;
    p.flags=args[1];
    p.ambient=dash::Field<unsigned>(ambient,0);
    p.consumed=false;
    if (key.stage==Cloak)
        std::memcpy(p.normal,reinterpret_cast<const void*>(args[4]),sizeof p.normal);
    std::memcpy(p.matrices,reinterpret_cast<const void*>(args[0]),key.count*sizeof p.matrices[0]);
    ++pair.used;
    if (++stats.first==1)
        VR_LOG_INFO("NPC stereo: recorded the first pose for both eyes (%u bones).",key.count);
    return &p;
}

// Isolate optional reads from Route's SEH so an unreadable animation
// controller cannot cancel an otherwise valid stereo pair.
DeathSample ReadDeath(const Key& key)
{
    __try {
        const uintptr_t actor=key.actor;
        const auto loco=dash::Field<uintptr_t>(actor,0x46C);
        if (!loco || !(dash::Field<unsigned>(loco,0x6F0)&1)) return {};
        const auto type=dash::Field<unsigned>(actor,0xCC);
        if ((type!=0 && type!=3) || dash::Field<uint64_t>(actor,0xD0)) return {};
        const int frames=dash::Field<int16_t>(loco,0xD4);
        const float frame=dash::Field<float>(loco,0xD8);
        if (!(frame>=0 && frame<float(frames))) {
            if (++invalidFrames==1)
                VR_LOG_WARN("NPC death animation: missing or invalid clip frame. Skipping this sample only.");
            return {};
        }
        // Use the normal player-relative decision, including mutation.
        // Only the old +C4 branch did not already ask for allegiance.
        const bool hostile=key.kind==Enemy || (key.kind==Dying && Hostile(pair.player,actor));
        const auto faction=dash::Field<unsigned>(actor,0xAC);
        const bool other=!faction || faction==0xFFFFFFFFu || faction==0x80;
        return {hostile ? EnemyClip : other ? OtherClip : FriendlyClip,type,frames,frame};
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        if (++deathReadFaults==1)
            VR_LOG_WARN("NPC death animation: could not read the clip. Stereo rendering is unchanged.");
        return {};
    }
}

void ObserveDeath(const Key& key,Packet* packet)
{
    if (!watchDeaths || key.stage>=Ragdoll || (!packet && pair.eye==0)) return;
    const auto sample=ReadDeath(key);
    if (pair.eye==0) packet->death=sample; // also clear the previous pair's tag
    if (sample.side==NoClip) return;
    auto& count=deaths[sample.side];
    constexpr const char* names[]={"","friendly NPC","enemy","neutral or unassigned NPC"};
    const char* name=names[sample.side];
    if (pair.eye==0) {
        if (++count.left==1)
            VR_LOG_INFO("NPC death animation: captured the first %s pose in the left eye (frame %.1f of %d).",
                        name,sample.frame,sample.frames);
    } else if (packet && packet->death.side==sample.side && packet->death.type==sample.type &&
               packet->death.frames==sample.frames) {
        // Submit returned the exact matched left-eye matrices. If death
        // began between eyes the left pose was still alive, so don't count it.
        if (++count.replayed==1)
            VR_LOG_INFO("NPC death animation: confirmed the first %s stereo replay. Both eyes used frame %.1f of %d.",
                        name,packet->death.frame,sample.frames);
    } else if (++count.unconfirmed==1) {
        VR_LOG_INFO("NPC death animation: %s in the right eye without a matching left death pose.",name);
    }
}

// Only outgoing render arguments are redirected. The native rig, cached
// animation, weapon attachment, AI, hit boxes and player clock stay live.
// All game data access below (including Hostile and Submit) is inside Route's SEH.
using EnemyFn=bool(*)(uintptr_t,uintptr_t);
void Select(Registers& r,uintptr_t* stack,Stage stage,bool pip,EnemyFn enemy)
{
    const Pending pose=pair.pending;
    pair.pending={};
    if (pip || pair.eye<0) return;
    const bool body=stage==Ragdoll;
    const uintptr_t actor=body ? stack[4] : r.ebx;
    if (!actor || actor==pair.player) return;
    if (stage==Pose) {
        const unsigned count=stack[5]; // esp+14h
        if (r.eax && count && count<=kMaxBones) pair.pending={r.ebx,r.eax,count};
        return;
    }
    if (stage==PropPose) {
        const unsigned count=stack[6]; // esp+18h
        if (r.edi && count && count<=kMaxBones) pair.pending={r.ebx,r.edi,count};
        return;
    }
    const bool cloak=stage==Cloak;
    uintptr_t* args=stack+(cloak ? 1 : 0);
    const uintptr_t skin=cloak ? stack[0] : r.esi;
    uintptr_t& color=cloak ? r.ecx : r.eax;
    if (!skin || !color || !args[0] || !(args[2]|args[3]) || (cloak && !args[4])) return;
    unsigned count=pose.count;
    if (body) {
        // This call has its own count and pose. Never reuse an actor's
        // pending matrices, even on the frame that creates its ragdoll.
        count=stack[5];
        if (stack[8]!=kCorpseReturn || !count || count>kMaxBones ||
            r.edi!=actor+0xD0 || skin!=r.edi+0xA4 || color!=uintptr_t(stack+10) ||
            args[2]!=stack[6] || args[3]!=stack[7]) {
            if (++stats.invalidBody==1)
                VR_LOG_WARN("NPC stereo: unexpected ragdoll call or bone count. Keeping this draw live.");
            return;
        }
    } else if (pose.actor!=actor || args[0]!=pose.matrices) return;
    const auto id=dash::Field<uint64_t>(actor,8);
    const unsigned attrs=dash::Field<unsigned>(actor,4);
    if (!id || (attrs&0x200)) { ++stats.ignored; return; }
    Kind kind;
    if (stage==Prop) {
        // Only the team. The crowds are props as well and would fill the pair.
        unsigned n=0;
        while (n<4 && kRiders[n]!=id) ++n;
        if (n==4 || skin!=actor+0x80) return;
        kind=Rider;
        if (pair.eye==1) ridersPaired|=1u<<n;
    } else if (body) {
        if (!(dash::Field<unsigned>(r.edi,0)&0x10) || id==dash::Field<uint64_t>(pair.player,0xD0)) {
            ++stats.ignored;
            return;
        }
        kind=Fallen;
    } else {
        // Classification protects against a team change between eyes.
        // A dying character still uses actor::OnRender until the handoff.
        const unsigned dead=dash::Field<unsigned>(actor,0xC4);
        if (dead==1) kind=Dying;
        else if (!dead && (attrs&0x10000)) kind=enemy(pair.player,actor) ? Enemy : NonHostile;
        else { ++stats.ignored; return; }
    }
    const Key key{id,actor,skin,dash::Field<unsigned>(skin,4),count,args[2],args[3],stage,kind};
    Packet* p=Submit(key,args,color);
    ObserveDeath(key,p);
    if (!p) return;
    // Keep this eye's native clipping bit (0x4F6A14..20, 0x452E23..35).
    args[1]=(p->flags&~0x40u)|(args[1]&0x40u);
    args[0]=uintptr_t(p->matrices);
    color=uintptr_t(&p->ambient);
    if (cloak) args[4]=uintptr_t(p->normal);
}

void __fastcall Route(Registers* regs,Stage stage)
{
    if (GetCurrentThreadId()!=renderThread || pair.eye<0) return;
    __try {
        Select(*regs,reinterpret_cast<uintptr_t*>(regs+1),stage,
               dash::Field<unsigned>(kPip,0)!=0,&Hostile);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        pair={};
        if (++stats.fault==1) VR_LOG_WARN("NPC stereo: unreadable submission. Using ordinary AER for this pair.");
    }
}

// Only actor::OnRender and the corpse path through physics_inst::Render.
// The trampoline issues the original instruction (including
// exactly one native skin call). Preserve all live x87/SSE and GP state.
__declspec(naked) void Bridge()
{
    __asm {
        mov ebx,esp
        lea ecx,[esp+4]
        and esp,0FFFFFFF0h
        sub esp,512
        fxsave [esp]
        call Route
        fxrstor [esp]
        mov esp,ebx
        ret
    }
}
__declspec(naked) void AtPose()
{
    __asm {
        pushfd
        pushad
        xor edx,edx
        call Bridge
        popad
        popfd
        jmp dword ptr [poseNext]
    }
}
__declspec(naked) void AtSkin()
{
    __asm {
        pushfd
        pushad
        mov edx,1
        call Bridge
        popad
        popfd
        jmp dword ptr [skinNext]
    }
}
__declspec(naked) void AtCloak()
{
    __asm {
        pushfd
        pushad
        mov edx,2
        call Bridge
        popad
        popfd
        jmp dword ptr [cloakNext]
    }
}
__declspec(naked) void AtRagdoll()
{
    __asm {
        pushfd
        pushad
        mov edx,3
        call Bridge
        popad
        popfd
        jmp dword ptr [ragdollNext]
    }
}

__declspec(naked) void AtPropPose()
{
    __asm {
        pushfd
        pushad
        mov edx,4
        call Bridge
        popad
        popfd
        jmp dword ptr [propPoseNext]
    }
}
__declspec(naked) void AtProp()
{
    __asm {
        pushfd
        pushad
        mov edx,5
        call Bridge
        popad
        popfd
        jmp dword ptr [propNext]
    }
}

void InstallProps(bool verified)
{
    auto* pose=reinterpret_cast<void*>(kPropPose);
    auto* skin=reinterpret_cast<void*>(kProp);
    if (!verified) {
        VR_LOG_WARN("NPC stereo: animated prop renderer did not match. The elevator team keeps ordinary AER.");
        return;
    }
    const bool first=MH_CreateHook(pose,&AtPropPose,&propPoseNext)==MH_OK;
    const bool second=first && MH_CreateHook(skin,&AtProp,&propNext)==MH_OK;
    if (second && MH_EnableHook(pose)==MH_OK && MH_EnableHook(skin)==MH_OK) {
        VR_LOG_INFO("NPC stereo: pairing the four team members in the elevator film.");
        return;
    }
    if (second) MH_RemoveHook(skin);
    if (first) MH_RemoveHook(pose);
    VR_LOG_WARN("NPC stereo: could not hook animated props. The elevator team keeps ordinary AER.");
}

// Failure here leaves the independently verified actor hooks available.
void InstallRagdoll(bool verified)
{
    auto* site=reinterpret_cast<void*>(kRagdoll);
    if (!verified) {
        VR_LOG_WARN("NPC stereo: ragdoll renderer did not match. Ragdolls keep ordinary AER.");
    } else if (MH_CreateHook(site,&AtRagdoll,&ragdollNext)!=MH_OK) {
        VR_LOG_WARN("NPC stereo: could not hook ragdoll draws. Ragdolls keep ordinary AER.");
    } else if (MH_EnableHook(site)!=MH_OK) {
        MH_RemoveHook(site);
        VR_LOG_WARN("NPC stereo: could not enable ragdoll draws. Ragdolls keep ordinary AER.");
    } else {
        VR_LOG_INFO("NPC stereo: pairing NPC ragdoll poses. Placed bodies and the player's body stay on AER.");
    }
}
} // namespace

void Install()
{
    const auto& config=GetConfig();
    if (renderThread || !config.enemyStereo || !config.enableStereo || !config.enableXR) return;
    bool ragdolls=false;
    if (!Verified(ragdolls)) {
        VR_LOG_WARN("NPC stereo: actor renderer or faction check did not match. Keeping AER.");
        return;
    }
    struct Hook { uintptr_t site; void* detour; void** original; };
    const Hook hooks[]={{kPose,&AtPose,&poseNext},{kSkin,&AtSkin,&skinNext},{kCloak,&AtCloak,&cloakNext}};
    unsigned created=0;
    for (const auto& h:hooks) {
        auto* target=reinterpret_cast<void*>(h.site);
        if (MH_CreateHook(target,h.detour,h.original)!=MH_OK) break;
        ++created;
        if (MH_EnableHook(target)!=MH_OK) break;
        if (h.site==kCloak) {
            VR_LOG_INFO("NPC stereo: verified ordinary and cloaked skins for enemies, allies and dying NPCs.");
            InstallRagdoll(ragdolls);
            InstallProps(PropsVerified());
            watchDeaths=DeathVerified();
            if (watchDeaths)
                VR_LOG_INFO("NPC death animation: tracking friendly and enemy clips separately. Instant ragdolls are excluded.");
            else
                VR_LOG_WARN("NPC death animation: game layout did not match. Clip counters are off, stereo is unchanged.");
            renderThread=GetCurrentThreadId();
            return;
        }
    }
    while (created) MH_RemoveHook(reinterpret_cast<void*>(hooks[--created].site));
    VR_LOG_WARN("NPC stereo: could not install all actor hooks. Keeping AER.");
}

void BeginEye(int eye,unsigned frame,long long display,uintptr_t player)
{
    if (renderThread && renderThread==GetCurrentThreadId()) Begin(eye,frame,display,player);
}
void Reset() { pair={}; }
void LogStats()
{
    if (renderThread)
        VR_LOG_INFO("NPC stereo totals: %u left, %u right replays (%u enemies, %u non-hostile, %u flagged dead, %u ragdolls, %u elevator team, members %X), "
                    "%u unmatched right, %u skipped, %u invalid ragdoll calls, %u over limit, %u read failures.",
                    stats.first,stats.second,stats.replays[Enemy],stats.replays[NonHostile],
                    stats.replays[Dying],stats.replays[Fallen],stats.replays[Rider],ridersPaired,stats.miss,stats.ignored,stats.invalidBody,stats.full,stats.fault);
    if (renderThread && watchDeaths)
        VR_LOG_INFO("NPC death animation totals (included above): friendly %u left, %u right replays, %u unconfirmed right | "
                    "enemy %u left, %u right replays, %u unconfirmed right | neutral/unassigned %u left, %u right replays, "
                    "%u unconfirmed right | %u invalid frames, %u read failures.",
                    deaths[FriendlyClip].left,deaths[FriendlyClip].replayed,deaths[FriendlyClip].unconfirmed,
                    deaths[EnemyClip].left,deaths[EnemyClip].replayed,deaths[EnemyClip].unconfirmed,
                    deaths[OtherClip].left,deaths[OtherClip].replayed,deaths[OtherClip].unconfirmed,
                    invalidFrames,deathReadFaults);
}
} // namespace vr::enemy_stereo
