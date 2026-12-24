#pragma once
// v0.9.70: precise jumping (every level) and sure footing in the CAVES climb
// to the turret gate. Nothing here catches a fall: the chasm still kills.
//
// Runs in the player's movement step (input.cpp DashAdvance hook at 0x4794E,
// after the game's own input for the tick, before character_physics::Advance).
// Retail character_physics at player+0x2580 (see mutant_target.hpp):
//   +34 fall  +38 jump  +3C fling  +40 tracking ground
//   +44 use gravity  +48 loco gravity  +60 velocity  +70 feet
//   +80 ground tolerance (5)  +84 fall tolerance (50)  +88 980  +8C gravity
//   +90 max distance to ground  +94 m_SteepestSlide (0.5 = 60 degrees)
// character_physics::Jump refuses while m_bFallMode is set, and UpdatePhysics
// sets it on any ground more than 60 degrees from flat. A press a moment
// before landing, a moment after stepping off, or on the rounded top of a pipe
// was silently ignored.
#include <cmath>
#include <cstdint>

namespace vr::platform {

constexpr unsigned kFall=0x34, kJumpFlag=0x38, kFling=0x3C, kTracking=0x40,
                   kUseGravity=0x44, kLocoGravity=0x48, kVelocity=0x60, kFeet=0x70,
                   kGravity=0x8C, kSteepest=0x94;
constexpr float kRetailSteepest=.5f;     // 60 degrees
constexpr float kCavesSteepest=.34f;     // 70 degrees: most of a round pipe top and box bevels hold
constexpr float kJumpScale=1.08f;        // 500 -> 540 cm/s: about 125 -> 146 cm
constexpr float kMinTakeoff=200.f, kMaxTakeoff=1500.f;

// The climb: retail CAVES kill volume #463 (Generic_Lethal) under it, x 2200..8200,
// z 3300..11300, top y -6325. Its GUID and placement prove the level.
constexpr uint64_t kChasmGuid=0xC4CD72D9DDA05400ull;
constexpr float kChasmAt[3]={5200.f,-7825.f,7300.f};
inline bool InClimb(const float feet[3])
{
    return feet[0]>2200.f && feet[0]<8200.f && feet[2]>3300.f && feet[2]<11300.f &&
           feet[1]>-6325.f && feet[1]<-4800.f;
}

enum class Act { None, Native, Buffered, Coyote, Retried };

// One step per movement tick. `pressAt` is the latest A press (ms clock, 0 = none).
struct Jumper
{
    static constexpr unsigned kBufferMs=200, kCoyoteMs=150;
    // A real jump lasts about a second. Back on the ground this soon, a bump against
    // something cancelled it (HandleMove recomputes the velocity): launch it again.
    static constexpr unsigned kDiedMs=100;
    static constexpr int kMaxRetries=2;
    unsigned seenPress=0;      // press already handled or dropped
    unsigned groundAt=0;       // last tick on the ground
    bool everGrounded=false, jumped=false;
    bool pending=false;
    unsigned launchAt=0;       // when the current jump left the ground
    int retries=0;
    float takeoff=500.f*kJumpScale;

    Act Step(unsigned now,unsigned pressAt,bool onGround,bool jumpFlag,float vy)
    {
        if (pressAt && pressAt!=seenPress) {
            seenPress=pressAt;
            // The game read this press earlier in the same tick. On the ground
            // without a jump means it refused (no-jump scene, turret, ladder).
            pending=!(onGround && !jumpFlag);
        }
        if (jumpFlag) {
            // The game's own jump this tick (velocity already raised).
            const bool fresh=!jumped;
            jumped=true;
            pending=false;
            if (fresh) { launchAt=now; retries=0; }
            return fresh ? Act::Native : Act::None;
        }
        if (onGround && jumped && !pending && retries<kMaxRetries && now-launchAt<=kDiedMs) {
            ++retries;
            launchAt=now;
            return Act::Retried;
        }
        if (onGround) { groundAt=now; everGrounded=true; jumped=false; }
        if (!pending) return Act::None;
        if (now-seenPress>kBufferMs) { pending=false; return Act::None; }
        if (onGround) { pending=false; jumped=true; launchAt=now; retries=0; return Act::Buffered; }
        if (!jumped && everGrounded && now-groundAt<=kCoyoteMs && vy<=50.f) {
            pending=false; jumped=true; launchAt=now; retries=0; return Act::Coyote;
        }
        return Act::None;
    }
};

// The game's take-off speed raised slightly, never lowered.
inline float Raised(float vy)
{
    return vy>=kMinTakeoff && vy<=kMaxTakeoff ? vy*kJumpScale : vy;
}

} // namespace vr::platform
