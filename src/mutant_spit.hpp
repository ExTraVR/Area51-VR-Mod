#pragma once
#include "mutant_impact.hpp"
#include <cmath>

namespace vr::spit {
// The same confirmed living-target cue used for slow motion reaches
// 0x48CD0C with ESI=victim. Only copy the pose while that actor is live.
inline bool Retail(const unsigned char* image)
{
    if (!image) return false;
    auto same=[image](unsigned va,const char* bytes,size_t n) {
        return !std::memcmp(image+va-0x400000,bytes,n);
    };
    return same(0x48D5CC,"\x50\x8B\xF7\x8B\xCB\xE8\xCA\xF6\xFF\xFF",10) &&
        same(0x48CD0C,"\xF7\x46\x04\x00\x00\x01\x00",7) &&
        // 0x4FD54A gets actor faction. Retail pairs at 0x77DA40.
        same(0x4FD54A,"\x8B\x86\xAC\x00\x00\x00",6) &&
        same(0x77DA40,"\x00\x04\x00\x00\x4C\x73\x72\x00\x00\x08\x00\x00\x5C\x73\x72\x00",16) &&
        same(0x72734C,"MutantsLesser",14) && same(0x72735C,"MutantsGreater",15) &&
        // actor::GetHeadAndRootPosition at 0x4F5830 reads actor+46C.
        // Its eye position is loco[90,94,98] plus loco[B0,B4,B8].
        same(0x4F583A,"\x8B\xB1\x6C\x04\x00\x00",6) &&
        // loco+10 is the animation player. 0x5356DF copies the head
        // matrix to player+30, then transforms the eye by its Y/Z axes.
        // 0x5357A2 subtracts player+0xA0 (world position) for the offset.
        same(0x4F58DD,"\x8D\x46\x10\xE8\xBB\xEF\x03\x00",8) &&
        same(0x5356DF,"\x8D\x7B\x30\x8B\xF0\xB9\x10\0\0\0\xF3\xA5\xF3\x0F\x10\x40\x20",17) &&
        same(0x5356F5,"\xF3\x0F\x10\x48\x10",5) &&
        same(0x5357A2,"\xF3\x0F\x5C\x83\xA0\0\0\0",8) &&
        same(0x4F58FE,"\xF3\x0F\x10\x86\xB0\0\0\0\xF3\x0F\x58\x86\x90\0\0\0",16) &&
        same(0x4F5917,"\xF3\x0F\x10\x86\x94\0\0\0\xF3\x0F\x58\x86\xB4\0\0\0",16) &&
        same(0x4F5931,"\xF3\x0F\x10\x86\x98\0\0\0\xF3\x0F\x58\x86\xB8\0\0\0",16);
}

struct Mouth { float p[3]{}; bool valid=false; };
// Caller wraps the complete snapshot in SEH. Do not retain game pointers.
inline Mouth Snapshot(const unsigned char* actor)
{
    if (!actor) return {};
    unsigned faction;
    std::memcpy(&faction,actor+0xAC,4);
    if (faction!=0x400 && faction!=0x800) return {};
    const unsigned char* loco;
    std::memcpy(&loco,actor+0x46C,sizeof loco);
    if (!loco) return {};
    Mouth mouth{};
    float up[3],back[3];
    std::memcpy(up,loco+0x50,sizeof up);
    std::memcpy(back,loco+0x60,sizeof back);
    float u=0,b=0;
    for (int i=0;i<3;++i) {
        float base,offset;
        std::memcpy(&base,loco+0xB0+4*i,4);
        std::memcpy(&offset,loco+0x90+4*i,4);
        u+=up[i]*up[i]; b+=back[i]*back[i];
        // Estimate the lip 8 cm below and 4 cm ahead of the eyes in head
        // space. The character faces local -Z, including while leaning.
        mouth.p[i]=base+offset-8.f*up[i]-4.f*back[i];
        if (!(std::fabs(mouth.p[i])<1.e6f && std::fabs(offset)<500.f)) return {};
    }
    if (!(u>.25f && u<4.f && b>.25f && b<4.f)) return {};
    mouth.valid=true;
    return mouth;
}

struct Drop {
    float velocity[3],radius,delay,life;
    void At(const float* start,float t,float* p) const {
        for (int j=0;j<3;++j) p[j]=start[j]+velocity[j]*t;
        p[1]-=490.f*t*t; // centimetres, Y up
    }
};

struct Spray {
    static constexpr int count=84;
    Drop drops[count]{};
    float origin[3]{};
    long long start=0;
    bool active=false,slow=false;

    void Emit(const Mouth& mouth,const float* viewer,bool left,bool slowed,unsigned seed) {
        active=false;
        if (!mouth.valid) return;
        const float x=viewer[0]-mouth.p[0],z=viewer[2]-mouth.p[2];
        const float d=std::sqrt(x*x+z*z);
        if (!(d>1.f && d<6000.f && std::fabs(viewer[1]-mouth.p[1])<500.f)) return;
        const float nx=x/d,nz=z/d;
        std::memcpy(origin,mouth.p,sizeof origin);
        auto random=[&seed]() {
            seed=seed*1664525u+1013904223u;
            return float(seed>>8)*(1.f/16777216.f);
        };
        for (int i=0;i<count;++i) {
            auto& drop=drops[i];
            // Keep the original core, with a wider fan of beads and fine
            // droplets around it. All originate at the same jaw pose.
            const bool outer=i>=28;
            const float side=(left ? 1.f : -1.f)*(outer ? 45.f+random()*300.f : 65.f+random()*220.f);
            const float out=35.f+random()*125.f;
            drop.velocity[0]=nx*out+nz*side;
            drop.velocity[1]=outer ? -85.f+random()*345.f : -40.f+random()*245.f;
            drop.velocity[2]=nz*out-nx*side;
            drop.radius=(i%28<6 ? .38f : .12f)+random()*.24f;
            drop.delay=random()*.026f;
            drop.life=.23f+random()*.22f;
        }
        slow=slowed; start=0; active=true;
    }
    // Wait for a complete pair, then use one predicted display timestamp
    // for both eyes. Only the first quarter second follows impact slow motion.
    float Age(long long now,int eye) {
        if (!active || !now || (!start && eye!=0)) return -1.f;
        if (!start) start=now;
        const float real=float(now-start)*1.e-9f;
        const float age=slow ? real-std::fmin(real,impact::kDurationMs*.001f)*(1.f-impact::kRate) : real;
        if (age<0.f || age>.48f) { active=false; return -1.f; }
        return age;
    }
};
inline Spray spray{};
}
