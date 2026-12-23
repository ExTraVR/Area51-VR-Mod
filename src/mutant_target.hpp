#pragma once
#include "mutant_dash.hpp"

namespace vr::dash {
// Win32 ONEOFTHM. Callers guard the live object reads with SEH. These
// checks also run against the retail executable in tests/mutant_dash.cpp.
inline bool TargetLayout(const unsigned char* image)
{
    if (!image) return false;
    auto same=[image](unsigned va,const char* pattern,size_t n) {
        return !std::memcmp(image+va-0x400000,pattern,n);
    };
    return
        // hud_reticle mutation branch calls player::GetEnemyOnReticle.
        same(0x58D106,"\x8D\x44\x24\x60\x8B\xCF\xE8\x4F\xFC\xF6\xFF",11) &&
        same(0x4FCD60,"\x8B\x91\x40\x0B\x00\x00\x85\xD2\x74\x12\x8B\x91\x50\x0B\x00\x00"
                      "\x89\x10\x8B\x89\x54\x0B\x00\x00\x89\x48\x04\xC3",28) &&
        // UpdateCurrentAimTarget excludes dead actors and stores the GUID
        // only after a clear sight check. Its velocity read is loco+220.
        same(0x4FD528,"\x8B\x86\xC4\x00\x00\x00\x85\xC0\x0F\x85",10) &&
        same(0x4FDFA2,"\xE8\x19\x7A\x00\x00\xA1\x30\x9B\x91\x00\x85\xC0\x74\x0F",14) &&
        same(0x4FDFD8,"\x8B\x51\x08\x89\x93\x50\x0B\x00\x00\x8B\x41\x0C\x89\x83\x54\x0B\x00\x00",18) &&
        same(0x4FD6A8,"\x8B\x81\x6C\x04\x00\x00\x85\xC0\x0F\x57\xC0\x0F\x28\xD0\x0F\x28\xC8\x74\x47\x05\x20\x02\x00\x00",24) &&
        // 0x4FD6BB reads velocity at loco+220. Advance (0x519F3C) uses
        // physics+60, hence physics at loco+1C0. Player +2580 is the LEA
        // at 0x44793E in Retail(). Current height +1C precedes radius +14
        // in the constructor's stores. Feet +70, radius +14,
        // fall/jump/fling +34/+38/+3C. Also verify ATTR_LIVING.
        same(0x519F3C,"\x8D\x5E\x60",3) &&
        same(0x519F0E,"\x8D\x7E\x70",3) &&
        same(0x5199F4,"\xF3\x0F\x11\x46\x1C\xF3\x0F\x10\x05\x24\x90\x70\x00\xF3\x0F\x11\x46\x14",18) &&
        same(0x519A4A,"\x89\x7E\x34\x89\x7E\x38\x89\x7E\x3C\x89\x46\x40",12) &&
        // HandleMove bypasses collision when +4C is zero. It resets
        // +30 on entry and sets it when the cylinder sweep hits geometry.
        same(0x51A9C3,"\x8B\x47\x4C\x85\xC0",5) &&
        same(0x51A9FA,"\xC7\x47\x30\x00\x00\x00\x00\x75\x29",9) &&
        same(0x51AC97,"\xC7\x47\x30\x01\x00\x00\x00",7) &&
        same(0x48D59B,"\xF7\x47\x04\x00\x00\x01\x00",7);
}

template<typename T> inline T Field(uintptr_t object,unsigned offset)
{
    T value;
    std::memcpy(&value,reinterpret_cast<const void*>(object+offset),sizeof value);
    return value;
}

inline uint64_t ReticleId(uintptr_t player)
{
    return player && Field<unsigned>(player,0xB40) ? Field<uint64_t>(player,0xB50) : 0;
}

inline bool OnGround(uintptr_t physics)
{
    return !Field<unsigned>(physics,0x34) && !Field<unsigned>(physics,0x38) && !Field<unsigned>(physics,0x3C);
}

inline bool Grounded(uintptr_t physics,float* feet,float& radius)
{
    if (!OnGround(physics)) return false;
    radius=Field<float>(physics,0x14);
    std::memcpy(feet,reinterpret_cast<const void*>(physics+0x70),3*sizeof(float));
    return radius>=5 && radius<=150 && std::fabs(feet[0])<1.e6f &&
           std::fabs(feet[1])<1.e6f && std::fabs(feet[2])<1.e6f;
}

inline bool ReadTarget(uintptr_t player,uintptr_t actor,uint64_t id,Target& out)
{
    if (!player || !id || !actor || actor==player || Field<uint64_t>(actor,8)!=id ||
        (Field<unsigned>(actor,4)&0x10200)!=0x10000 || Field<unsigned>(actor,0xC4)) return false;
    const auto loco=Field<uintptr_t>(actor,0x46C);
    if (!loco) return false;
    const auto physics=loco+0x1C0;
    Target t{};
    t.id=id;
    t.height=Field<float>(physics,0x1C);
    if (!(t.height>=20 && t.height<=500) || !Grounded(physics,t.feet,t.radius) ||
        !Grounded(player+0x2580,t.player,t.playerRadius)) return false;
    out=t;
    return true;
}

// Sample between updates, outside the engine's own collision traversal.
// The native reticle wins if it already picked an eligible actor.
template<class Enemy,class Clear>
inline Target Pick(uintptr_t player,uintptr_t first,const float* eye,const float* ray,
                   Enemy enemy,Clear clear,bool allowFeeding)
{
    Target best{};
    float score=1.f;
    auto actor=first;
    for (unsigned n=0;actor && n<256;++n) {
        const auto next=Field<uintptr_t>(actor,0xA0);
        if (next==actor) return {};
        Target t{};
        if (actor!=player && ReadTarget(player,actor,Field<uint64_t>(actor,8),t)) {
            const float value=t.AimScore(eye,ray);
            if ((value<score || (value==score && best.id && t.Distance()<best.Distance())) &&
                enemy(actor) && ((allowFeeding && Feeding(t)) || clear(t))) {
                score=value;
                best=t;
            }
        }
        actor=next;
    }
    return actor ? Target{} : best;
}

inline bool AssistLayout(const unsigned char* image)
{
    if (!image) return false;
    auto same=[image](unsigned va,const char* pattern,size_t n) {
        return !std::memcmp(image+va-0x400000,pattern,n);
    };
    return
        // 0x4FD494 and 0x4FD4B4 walk actor::m_pFirstActive and +A0.
        same(0x4FD494,"\xA1\x68\xE3\x80\x00\x85\xC0",7) &&
        same(0x4FD4B4,"\x8B\x8E\xA0\x00\x00\x00\x8B\x46\x08\x8B\x56\x0C",12) &&
        // +524 bit 0x800 overrides faction +AC. ECX player, EAX faction.
        same(0x4FD53A,"\x8B\x86\x24\x05\x00\x00\xF6\xC4\x08\xB8\x00\x00\x02\x00\x75\x06"
                      "\x8B\x86\xAC\x00\x00\x00\x8B\xCB\xE8\x59\x92\xFB\xFF",29) &&
        same(0x4B67B0,"\x83\xF8\xFF\x75\x03\x33\xC0\xC3\x3D\x00\x80\x00\x00",13) &&
        // 0x4FDF43..8F passes eye, GUID high/low and ESI endpoint to
        // LineOfSightSetup. 0x506FC0 forwards the eye in ECX to RaySetup.
        same(0x4FDF43,"\x8D\x44\x24\x60\x50\x51",6) &&
        same(0x4FDF67,"\x52\x8D\xB4\x24\xAC\x02\x00\x00\xB8\x30\x8B\x91\x00",13) &&
        same(0x4FDF8F,"\xE8\x2C\x90\x00\x00\x68\x00\x08\x01\x00\x68\x00\x00\x00\x20\x6A\xFF\x8B\xC8",19) &&
        same(0x506FC0,"\x8B\x4C\x24\x08\x8B\x54\x24\x04\x51\x8B\x4C\x24\x10\x52\xE8\x8D\xFE\xFF\xFF",19) &&
        same(0x506FEE,"\xC2\x0C\x00",3) &&
        same(0x506E60,"\x53\x55\x57\x8B\xF9\xE8\xD6\xEA\xFF\xFF",10) &&
        same(0x5059C0,"\xA1\x8C\x89\x75\x00\x83\xEC\x14\x85\xC0\x53\x8B\x5C\x24\x24",15) &&
        same(0x505D61,"\xC2\x0C\x00",3);
}

inline bool ContactLayout(const unsigned char* image)
{
    if (!image) return false;
    auto same=[image](unsigned va,const char* pattern,size_t n) {
        return !std::memcmp(image+va-0x400000,pattern,n);
    };
    return
        // 0x48D351 loads the mutation item into EDI and its owner into EBX.
        same(0x48D351,"\x8B\x7D\x08\x8B\x87\x74\x06\x00\x00\x8B\x8F\x70\x06\x00\x00"
                      "\x50\x51\xB9\xE0\x68\x8D\x00\xE8\x84\x40\xF7\xFF\x8B\xD8",29) &&
        // The mutation's living sphere check and result count at 0x48D477.
        same(0x48D45B,"\x68\x00\x08\x00\x00\x68\x00\x00\x01\x00\x40\x6A\xFF\xB9\x30\x8B\x91\x00"
                      "\xA3\x08\xA1\x91\x00\xE8\x49\x85\x07\x00\x8B\x35\x30\x9B\x91\x00",34) &&
        // Single living contact path, EAX item, EDI actor, EBX player.
        same(0x48D5CC,"\x50\x8B\xF7\x8B\xCB\xE8\xCA\xF6\xFF\xFF",10) &&
        same(0x48CCA0,"\x55\x8B\xEC\x83\xE4\xF0\x6A\xFF\x68\xD6\x1A\x6E\x00",13) &&
        // Cleanup frees [esp+10h]. No cache allocated on this path.
        // 0x62A489 forwards to free, whose null branch exits at 0x686698.
        same(0x48D709,"\x8B\x7D\x08\x8B\x54\x24\x10\x52\xE8\x3A\xCD\x19\x00\x83\xC4\x04",16) &&
        same(0x62A484,"\x8B\x44\x24\x04\x50\xE8\x9F\xC1\x05\x00",10) &&
        same(0x686639,"\x8B\x75\x08\x85\xF6\x74\x58",7) &&
        same(0x686698,"\xE8\x8E\x23\x00\x00\xC3",6);
}
}
