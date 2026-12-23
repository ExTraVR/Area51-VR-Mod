#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

namespace vr::dash {
constexpr float kLegacyMaxCm=609.6f; // Accept existing INI values through v0.9.33.
constexpr float kFallbackCm=304.8f;
// Each untargeted movement sweep stays within a character's
// diameter, and well below the 150 cm stereo camera cut threshold.
constexpr float kStepCm=61.f;

struct Target {
    uint64_t id=0;
    float player[3]{}, feet[3]{};
    float radius=0,height=0,playerRadius=0;

    float Distance() const {
        const float x=feet[0]-player[0],z=feet[2]-player[2];
        return std::sqrt(x*x+z*z);
    }
    float StopDistance() const {
        // Leave space between both collision bodies. The retail claw sweep
        // has a 150 cm radius at the eyes and extends 150 cm forward.
        return std::fmax(110.f,playerRadius+radius+18.f);
    }
    bool InReach() const {
        // Allow a small separation correction by Advance, never a remote hit.
        return Distance()<=StopDistance()+15.f && std::fabs(player[1]-feet[1])<=50.f;
    }
    // Angular miss distance to the body, with a small centre preference
    // for overlapping silhouettes. A lower score is closer to the X.
    float AimScore(const float* eye,const float* ray) const {
        if (!id) return 100.f;
        const float x=feet[0]-eye[0],z=feet[2]-eye[2];
        const float flat=std::sqrt(ray[0]*ray[0]+ray[2]*ray[2]);
        if (!(flat>.1f)) return 100.f;
        const float along=(x*ray[0]+z*ray[2])/flat;
        if (!(along>0)) return 100.f;
        const float side=std::fabs(x*ray[2]-z*ray[0])/flat;
        const float y=eye[1]+along*ray[1]/flat-feet[1];
        const float h=std::fmax(0.f,side-radius);
        const float v=std::fmax(0.f,std::fmax(-y,y-height));
        const float miss=std::sqrt(h*h+v*v)/along;
        if (!(miss<=.212557f)) return 100.f; // 12 degrees either side
        return miss+.01f*side/along;
    }
    bool UnderX(const float* eye,const float* ray) const { return AimScore(eye,ray)<1.f; }
};

// Retail ONEOFTHM trigger #479 (EAT_IDLE) and #455/#501 (first leapers).
// Pair each actor with its own body #602, #599 or #598. The same actors
// can later leave this room, so identity alone must never grant the bypass.
inline bool Feeding(const Target& t)
{
    float x,z;
    switch (t.id) {
    case 0x80CED39C55073C01ull: case 0x80CED39C55083401ull: x=-12900; z=11200; break;
    case 0x80CED39C5508B001ull: x=-13020; z=12220; break;
    case 0xCD58881A0CF01001ull: case 0xCD58805A10E81401ull: x=-10750; z=12100; break;
    default: return false;
    }
    const float dx=t.feet[0]-x,dz=t.feet[2]-z;
    return dx*dx+dz*dz<=300.f*300.f && std::fabs(t.feet[1]+1700.f)<=100.f &&
           std::fabs(t.player[1]+1700.f)<=240.f && t.player[0]>=-14000 && t.player[0]<=-9500 &&
           t.player[2]>=9600 && t.player[2]<=13700;
}

struct FeedingStrike {
    uint64_t id=0;
    uintptr_t player=0,weapon=0;
    uint32_t tick=0;
    bool Matches(uintptr_t who,uintptr_t item,uint32_t now) const {
        return id && who && item && who==player && item==weapon && now-tick<=700;
    }
};
// ONEOFTHM, trigger #659. The trigger tests the player's full collision
// volume. Use the floor at #660 (Y=100) as well as the trigger's height.
inline float Clearance(float x,float y,float z)
{
    if (y < -125.f || y > 780.f) return 1.e6f;
    const float dx=std::fmax(0.f,std::fabs(x+15600.f)-100.f);
    const float dz=std::fmax(0.f,std::fabs(z-11850.f)-75.f);
    return std::sqrt(dx*dx+dz*dz)-152.4f;
}

struct Burst
{
    uintptr_t player=0;
    bool chamber=false, linesStarted=false;
    float dx=0,dz=0,target=0,travel=0,lastX=0,lastZ=0,previous=0;
    uint32_t start=0,steps=0,glances=0;
    const char* reason=nullptr;
    uint64_t enemy=0;
    float remaining=0;

    // A lock is consumed on the next physics update, regardless of range.
    uint32_t TimeoutMs() const { return enemy ? 200u : uint32_t(200.f+target*.6f); }

    bool Begin(uintptr_t who,float x,float z,float cm,bool guard,uint32_t now,uint64_t lock=0)
    {
        const float len=std::sqrt(x*x+z*z);
        if (player || !who || !(cm>0 && std::isfinite(cm) && len>.1f && len<1.1f) ||
            (!lock && cm>kLegacyMaxCm)) return false;
        *this={};
        player=who; dx=x/len; dz=z/len; target=cm; chamber=guard; start=now; enemy=lock;
        return true;
    }

    void Stop(const char* why) { reason=why; player=0; }

    // An in-range enemy already at striking distance consumes the lock
    // without starting a dash. Never fall through to a ten-foot overshoot.
    bool Swing(uintptr_t who,const float* forward,float freeCm,bool guard,uint32_t now,const Target* lock)
    {
        if (player || !who || !(freeCm>0)) return false;
        if (!lock)
            return Begin(who,forward[0],forward[2],std::fmin(freeCm,kFallbackCm),guard,now);
        if (!lock->id) return false;
        const float distance=lock->Distance(), stop=lock->StopDistance();
        if (distance<=stop+.1f) return false;
        const float x=(lock->feet[0]-lock->player[0])/distance;
        const float z=(lock->feet[2]-lock->player[2])/distance;
        if (!Begin(who,x,z,distance-stop,guard,now,lock->id)) return false;
        remaining=distance;
        return true;
    }

    // Only free dashes sweep from the player's original position.
    void Step(const float* pos,float* goal,float dt,uint32_t now,bool contact=false)
    {
        if (!player || enemy) return;
        if (!(std::fabs(pos[0])<1.e6f && std::fabs(pos[1])<1.e6f && std::fabs(pos[2])<1.e6f))
            return Stop("invalid position");
        if (previous>0)
        {
            const float x=pos[0]-lastX,z=pos[2]-lastZ;
            const float progress=x*dx+z*dz;
            if (x*x+z*z>10000.f) return Stop("position changed");
            travel+=std::fmax(0.f,progress);
            if (target-travel<=.1f) return Stop("reached");
            // HandleMove reports contact before resolving a slide. Check
            // the actual endpoint. Only tolerate a brush if the native
            // sweep still reached its horizontal goal within 2 cm.
            const float side=std::fabs(x*dz-z*dx);
            if (contact) {
                if (progress<previous*.75f || previous-progress>2.f || side>2.f)
                    return Stop("blocked by geometry");
                ++glances;
            } else if (progress<previous*.75f || side>4.f) return Stop("blocked");
        }
        if (now-start>TimeoutMs() || !(dt>0.f && dt<.15f))
            return Stop("timeout");
        // An immediate burst independent of the game's movement acceleration
        // and slow-motion clock. Stop on contact instead of pushing through.
        float step=std::fmin(target-travel,kStepCm);
        if (chamber)
        {
            const float available=Clearance(pos[0],pos[1],pos[2]);
            if (available<=.1f) return Stop("chamber");
            // A step no longer than the shortest distance to the exclusion
            // zone cannot cross it, including on a diagonal or a slow frame.
            step=std::fmin(step,available);
        }
        ++steps;
        previous=step; lastX=pos[0]; lastZ=pos[2];
        goal[0]=lastX+dx*step;
        goal[2]=lastZ+dz*step;
    }
};

inline bool Retail(const unsigned char* image)
{
    // player::UpdateMovement, after the cinematic/turret checks, just
    // before character_physics::Advance. ESI=player, ECX=physics, EAX=goal.
    constexpr unsigned char site[]={0x6A,0,0x89,0x4C,0x24,0x20,0x52,0x8D,0x8E,0x80,0x25,0,0,
        0x8D,0x44,0x24,0x48,0xF3,0x0F,0x11,0x44,0x24,0x50,0xE8,0xAD,0x25,0x0D,0};
    constexpr unsigned char advance[]={0x55,0x8B,0xEC,0x83,0xE4,0xF0,0x83,0xEC,0x64,0x53,
        0x56,0x8B,0xF1,0x57,0x8D,0x7E,0x70};
    return image && !std::memcmp(image+0x47937,site,sizeof site) &&
           !std::memcmp(image+0x119F00,advance,sizeof advance);
}
} // namespace vr::dash
