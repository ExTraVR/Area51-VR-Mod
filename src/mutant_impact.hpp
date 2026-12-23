#pragma once
#include <cstdint>
#include <cstring>

namespace vr::impact {
constexpr uint32_t kDurationMs=250;
constexpr float kRate=.20f;

// Both the game loop and the VR pose pass use the same real-time interval.
// Keep the elapsed portion after expiry so the claw finishes without a jump.
struct Window {
    uintptr_t owner=0, item=0;
    uint32_t start=0;
    bool Active(uint32_t now) const { return owner && now-start<kDurationMs; }
    void Update(uint32_t now,uintptr_t player,uintptr_t weapon,bool contact) {
        if (!player || !weapon || owner!=player || item!=weapon || now-start>kDurationMs+1000)
            *this={};
        if (contact && player && weapon) *this={player,weapon,now};
    }
    float SwipeMs(uint32_t since,uint32_t now) const {
        const uint32_t elapsed=now-since, age=now-start;
        if (!owner) return float(elapsed);
        const uint32_t from=elapsed>=age ? 0 : age-elapsed;
        const uint32_t to=age<kDurationMs ? age : kDurationMs;
        return float(elapsed)-(to>from ? float(to-from)*(1.f-kRate) : 0.f);
    }
};
inline Window window{};

// Retail RunGame at 0x402ED9 calls perception_mgr::Update(DeltaTime),
// loads the global multiplier from 0x7797E4 into XMM0 and multiplies it
// by this frame's seconds [esp+14h] at 0x402EEB before the sign check.
constexpr unsigned kStepOffset=0x2EEB;
inline bool Retail(const unsigned char* image) {
    constexpr unsigned char step[]={
        0xBE,0xE0,0x97,0x77,0,0xE8,0xDD,0xE8,4,0,0xF3,0x0F,0x10,5,0xE4,0x97,0x77,0,
        0xF3,0x0F,0x59,0x44,0x24,0x14,0x0F,0x57,0xC9,0x0F,0x2F,0xC8,0xF3,0x0F,0x11,0x44,0x24,0x14};
    return image && !std::memcmp(image+0x2ED9,step,sizeof step);
}
}
