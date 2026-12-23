#pragma once
#include <cmath>

// v0.1.149 (user): key cards on the floor and low terminals needed a crouch.
// The game measures its 2 m reach from the eyes, so an item on the floor only
// worked from about 1.1 m, and the mod wanted the head pitched down to within
// 30 degrees of it. For LOW things the reach is measured along the floor and
// the head's pitch is ignored. You still have to face them, and the game's own
// standing area and line of sight still apply.
namespace vr::low {
constexpr float kReach=200.f;    // the game's usual interaction distance
constexpr float kHighest=120.f;  // above the feet: floor items up to desk panels
constexpr float kLowest=-60.f;   // slightly sunken floors, never another storey
constexpr float kBelowEyes=35.f;
constexpr float kFlatCosine=.8660254f; // 30 degrees either side, as for any other panel
constexpr float kAtFeet=70.f;    // this close, anything not behind you
constexpr float kHand=65.f;

// feet: the game body's position. from: the point the reach is measured from.
inline bool InReach(const float at[3], const float feet[3], const float from[3], float limit)
{
    const float up=at[1]-feet[1], dx=at[0]-from[0], dz=at[2]-from[2];
    const float reach=limit<kReach ? limit : kReach;
    return up>=kLowest && up<=kHighest && reach>0.f && dx*dx+dz*dz<reach*reach;
}

// Facing a thing below eye level, whatever the head's pitch. rank: larger is better.
inline bool Facing(const float at[3], const float eye[3], const float forward[3], float& rank)
{
    if (!(eye[1]-at[1]>=kBelowEyes)) return false;
    const float dx=at[0]-eye[0], dz=at[2]-eye[2], flat=std::sqrt(dx*dx+dz*dz);
    const float heading=std::sqrt(forward[0]*forward[0]+forward[2]*forward[2]);
    // Looking straight down has no heading: only what is at the feet counts.
    float cosine=1.f;
    if (heading>.05f && flat>1.f) cosine=(dx*forward[0]+dz*forward[2])/(flat*heading);
    else if (heading<=.05f && flat>kAtFeet) return false;
    if (cosine<(flat<=kAtFeet ? 0.f : kFlatCosine)) return false;
    rank=cosine-flat/400.f;
    return true;
}
} // namespace vr::low