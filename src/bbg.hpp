#pragma once
#include <cstdint>

namespace vr::bbg {
enum class Part { None, Body, Barrel, Cover, Detail };

// LIESPAST/RESOURCE.000 WPN_BBG_BINDPOSE.SKINGEOM at 15354224.
// Player_Weapon lists 0..27 use one matrix each. Exclude the six NPC
// lists (28..33) even at point blank range. Hash the indexed xyz bits
// in draw order as in AnalyseDraw, with vertex and triangle counts.
inline Part Identify(uint32_t hash,unsigned vertices,unsigned triangles,unsigned mask)
{
    if (mask!=1) return Part::None;
    struct Section { uint32_t signature; unsigned vertices,triangles; Part part; };
    static constexpr Section sections[]={
        {0x66311703u,21,24,Part::Detail},
        {0x9e3cc612u,6,4,Part::Detail},
        {0x29f3223fu,21,24,Part::Cover},
        {0x9fd57fcdu,21,24,Part::Cover},
        {0x4cfdd5e4u,45,62,Part::Barrel},
        {0x09cafb57u,1136,1096,Part::Body},
        {0x1e9cd4f3u,271,211,Part::Detail},
        {0x74db2611u,37,30,Part::Detail},
        {0xe592a292u,30,23,Part::Detail},
        {0xe891e013u,20,12,Part::Detail},
        {0x6ddd5868u,20,28,Part::Detail},
        {0x547a1796u,42,60,Part::Detail},
        {0x72d95761u,20,16,Part::Detail},
        {0x8847d9a0u,62,81,Part::Detail},
        {0x94fb5b0fu,10,8,Part::Detail},
        {0x98247286u,3,1,Part::Detail},
        {0x5704361au,144,142,Part::Detail},
        {0x8d7f0bacu,21,16,Part::Detail},
        {0x0c9748f3u,121,106,Part::Detail},
        {0xc1f2d683u,7,5,Part::Detail},
        {0x0e032f25u,8,6,Part::Detail},
        {0x8fc3c3bbu,10,9,Part::Detail},
        {0x80cf2328u,121,106,Part::Detail},
        {0x9293fa3du,7,5,Part::Detail},
        {0x51089749u,8,6,Part::Detail},
        {0xb7d2ee04u,10,9,Part::Detail},
        {0x0201a717u,10,8,Part::Detail},
        {0xd28c287bu,10,8,Part::Detail},
    };
    for (const auto& s:sections)
        if (s.signature==hash && s.vertices==vertices && s.triangles==triangles) return s.part;
    return Part::None;
}

// The narrow lower rail on player list 5 runs from (z=.14,y=-6.12)
// to (z=19.88,y=-5.59) in the right grip frame. The same point drives
// the grab test, palm, fingers and wrist while the barrel extends.
// v0.9.69: the player asked for the support hand about 10 cm closer to
// the firing hand (was z=11.5), near the rear end of the rail.
// The strip narrows from 1.26 cm (rear) to .76 cm (front) half-width.
inline constexpr float rail[3]={-.09f,-6.083f,1.5f};
// User, Dec 17: a secondary support grip 8 inches (20.32 cm) ahead of `rail`, just past
// the rail's front end (z=19.88); y follows the rail's slope there.
inline constexpr float frontRail[3]={-.09f,-5.54f,1.5f+20.32f};
inline constexpr float pitch=1.54f;
inline constexpr float halfWidth=1.226f;
} // namespace vr::bbg
