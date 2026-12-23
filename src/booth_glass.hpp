#pragma once

#include <cmath>

// BOARDING: the scared scientist's booth (static geometry Ex_SecCheckPoint at
// (4727, -6100, 21219), turned 180 degrees). Its bulletproof glass is collision
// cluster 1 of EX_SECCHECKPOINT.RIGIDGEOM (material flags double sided +
// transparent, 16 triangles): four panes, read from the level's
// RESOURCE.000 and placed in world space here (centimetres, mid-thickness).
// The game's collision stops the body there, but the VR hands and gun follow
// the controllers and went straight through. Each frame the hand and the gun
// tip are tested against the panes: anything past the glass, seen from the
// head's side, moves the whole hand back to the surface, and a fast arrival
// knocks.
namespace vr::glass {

struct Pane { float a[2], b[2]; };   // x, z ends at floor level

constexpr float kBottom = -5991.8f, kTop = -5883.6f;   // glass height (world y)
constexpr Pane  kPanes[] = {
    { { 4936.05f, 21083.8f }, { 4936.05f, 21210.5f } },   // A: facing x, south window
    { { 4935.35f, 21391.5f }, { 4935.35f, 21460.6f } },   // B: facing x, north window
    { { 4935.4f,  21461.8f }, { 4866.15f, 21542.7f } },   // C: the corner, diagonal
    { { 4866.7f,  21542.65f },{ 4761.95f, 21542.6f } },   // D: facing z, by the talk spot
};
constexpr float kCentre[3] = { 4850.f, -5940.f, 21310.f };
constexpr float kNearCm    = 600.f;    // only within 6 m of the booth
constexpr float kSkinCm    = 2.5f;     // the hand stops this far in front of the glass
constexpr float kReachCm   = 70.f;     // deeper than this behind the glass: reached round, ignored
constexpr float kEdgeCm    = 3.f;      // tolerance past the pane ends and top/bottom

inline bool NearBooth(const float head[3])
{
    const float dx = head[0] - kCentre[0], dz = head[2] - kCentre[2];
    return dx * dx + dz * dz < kNearCm * kNearCm && std::fabs(head[1] - kCentre[1]) < 400.f;
}

// How far `p` is past pane `pane`, seen from `head` (0 if not touching), and
// the push direction (horizontal unit normal toward the head) in `normal`.
// `signedDistance` is the head-side distance to the glass plane, for speed.
inline float Penetration(const Pane& pane, const float head[3], const float p[3], float normal[2],
                         float* signedDistance = nullptr)
{
    const float tx = pane.b[0] - pane.a[0], tz = pane.b[1] - pane.a[1];
    const float length = std::sqrt(tx * tx + tz * tz);
    if (length < 1.f)
        return 0.f;
    float nx = -tz / length, nz = tx / length;
    const float headSide = (head[0] - pane.a[0]) * nx + (head[2] - pane.a[1]) * nz;
    if (std::fabs(headSide) < 5.f)
        return 0.f;   // the head in the glass plane: no side to keep
    if (headSide < 0.f) { nx = -nx; nz = -nz; }
    normal[0] = nx; normal[1] = nz;
    const float rx = p[0] - pane.a[0], rz = p[2] - pane.a[1];
    const float along = (rx * tx + rz * tz) / length;
    const float s = rx * nx + rz * nz;
    if (signedDistance) *signedDistance = s;
    if (along < -kEdgeCm || along > length + kEdgeCm || p[1] < kBottom - kEdgeCm || p[1] > kTop + kEdgeCm)
        return 0.f;
    if (s >= kSkinCm || s < -kReachCm)
        return 0.f;
    return kSkinCm - s;
}

// The horizontal push (x, z) that keeps every point of one hand in front of the
// glass. Returns the deepest penetration (0: none). `closest` gets the nearest
// head-side distance to any pane the points are over (for knock speed).
inline float Push(const float head[3], const float (*points)[3], int count, float push[2], float* closest = nullptr)
{
    push[0] = push[1] = 0.f;
    float deepest = 0.f, nearest = 1e9f;
    for (const Pane& pane : kPanes)
    {
        for (int i = 0; i < count; ++i)
        {
            float n[2] = {}, s = 1e9f;
            const float depth = Penetration(pane, head, points[i], n, &s);
            if (depth > 0.f || (s < nearest && s > -kReachCm))
            {
                // Over the pane (within its width and height) counts for the closest distance.
                const float tx = pane.b[0] - pane.a[0], tz = pane.b[1] - pane.a[1];
                const float length = std::sqrt(tx * tx + tz * tz);
                const float along = ((points[i][0] - pane.a[0]) * tx + (points[i][2] - pane.a[1]) * tz) / length;
                if (along >= -kEdgeCm && along <= length + kEdgeCm && points[i][1] >= kBottom - kEdgeCm &&
                    points[i][1] <= kTop + kEdgeCm && s < nearest)
                    nearest = s;
            }
            if (depth > deepest)
            {
                deepest = depth;
                push[0] = n[0] * depth;
                push[1] = n[1] * depth;
            }
        }
    }
    if (closest) *closest = nearest;
    return deepest;
}

// A knock: the hand arrives at the glass this frame moving toward it at least this fast.
constexpr float kKnockCmPerS = 45.f;
constexpr float kKnockGapS   = 0.18f;

} // namespace vr::glass
