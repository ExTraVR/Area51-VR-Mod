#pragma once
#include <cmath>

namespace vr::stereo {
// Indexed XYZ hashes of the five WPN_MUT_BINDPOSE draws in ONEOFTHM.
constexpr unsigned kClawLeft=0x5EF562EDu, kClawRight=0xCC15677Du;
inline bool IsClawMesh(unsigned vertices,unsigned triangles,unsigned hash)
{
    return (vertices==658 && ((triangles==486 && hash==kClawLeft) ||
                              (triangles==458 && hash==kClawRight))) ||
           (vertices==40 && triangles==24 && hash==0xB79F2DFFu) ||
           (vertices==84 && triangles==84 && hash==0xCA6FB880u) ||
           (vertices==42 && triangles==30 && hash==0xD25C2517u);
}

// The mutant claws (One of Them). The arm learning finds the front-most part
// of each arm in the game's view: the claw tips. The controller sits this far
// behind them, at the knuckles, so the claws reach past the real hand.
constexpr float kClawReachCm = 12.0f;

struct MutantSweep
{
    float side, rise, reach, yaw, pitch, roll, weight;
};

// FP_PLAYERARMS.ANIM: attack states 13..17 have their MeleeFrom event
// at frame 12 / 30 fps. The standard MUT_PLR_Melee uses frame 9.
inline int ClawContactMs(int state) { return state==12 ? 300 : 400; }

inline int SwipeHand(int requested,int state,int previous)
{
    if (requested==0 || requested==1) return requested;
    if (state==15 || state==16) return state-15;
    return previous==1 ? 0 : 1;
}

// Head-relative knuckle path in cm. The reference crosses the frame in
// ~4 frames at 30 fps. Wind up outside the centre, slash down and across,
// then dip below the sight line before returning to the physical hand.
inline MutantSweep ClawSweep(int hand,float fromContactMs)
{
    if (!(fromContactMs > -290.f && fromContactMs < 255.f)) return {};
    const auto ease=[](float x) {
        x=std::fmin(1.f,std::fmax(0.f,x));
        return x*x*(3.f-2.f*x);
    };
    const float weight=ease((fromContactMs+290.f)/205.f)*ease((255.f-fromContactMs)/155.f);
    const float t=ease((fromContactMs+85.f)/170.f);
    const float arc=std::sin(3.14159265f*t);
    const float drop=ease((fromContactMs-60.f)/100.f);
    const float side=hand==0 ? 1.f : -1.f;
    return {side*(45.f-85.f*t+12.f*drop), -15.f-12.f*t+18.f*arc-16.f*drop,
            31.f+28.f*arc-8.f*drop, side*(9.f-48.f*t), 17.f-37.f*t,
            side*(30.f-66.f*t),weight};
}

// View space (+Z forward): each learned tip moved back by the claw reach.
inline void MutantClawAnchors(const float left[3], const float right[3], float out[2][3])
{
    for (int k = 0; k < 3; ++k)
    {
        out[0][k] = left[k];
        out[1][k] = right[k];
    }
    out[0][2] -= kClawReachCm;
    out[1][2] -= kClawReachCm;
}
} // namespace vr::stereo
