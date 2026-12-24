#pragma once
// Deep Underground (UNDRGRND): the hatch across the elevator shaft is in the level twice, once
// for the zone above it and once for the zone below, 1 cm apart. From high up the shaft that is
// less than one step of the depth buffer, so the two flickered through each other in a
// 40 x 48 m rectangle under the elevator (user, Dec 23). Seen from above, the lower copy is
// hidden by the upper one: draw it a little lower and they can't meet.
#include <cmath>

namespace vr::hatch {
constexpr double kX = -12500, kUpperY = -19200, kLowerY = -19201, kZ = 0;
constexpr double kDrop = 60;            // cm; the hatch is 1 m thick
constexpr double kTopY = kUpperY + 50;  // the upper copy's top face

// `position` is the object's place in the world. Returns how far to lower it (cm).
inline double Drop(const double position[4], double cameraY)
{
    return cameraY > kTopY && std::fabs(position[1] - kLowerY) < .4 && std::fabs(position[0] - kX) < 1 &&
           std::fabs(position[2] - kZ) < 1 ? kDrop : 0;
}

// The wall behind the elevator is doubled too: Elev_Wall_24Mx16M (Y 800 to 2400) and
// Elev_Wall_24Mx16M_Hires (Y 0 to 1600) share the plane Z 2400 from Y 800 to 1600, with
// different triangles. That is where a dark, patchy slab flickered just below the elevator
// in the cutscene (user video, Dec 23). Seen from above, draw the upper panel a little
// deeper in the wall: the lower one covers it to Y 1600 and it still closes the seam at 2400.
constexpr double kWallX = -12500, kWallY = 800, kWallZ = 2400, kWallTopY = 2400;
constexpr double kWallPush = 20;        // cm

// Returns how far to push the panel away from the shaft (cm). Grows with the camera's
// height above the panel, so nothing jumps when the player's own elevator passes it.
inline double WallPush(const double position[4], double cameraY)
{
    if (cameraY <= kWallTopY || std::fabs(position[0] - kWallX) >= 1 ||
        std::fabs(position[1] - kWallY) >= .4 || std::fabs(position[2] - kWallZ) >= 1)
        return 0;
    return std::fmin(kWallPush, (cameraY - kWallTopY) / 100);
}
} // namespace vr::hatch