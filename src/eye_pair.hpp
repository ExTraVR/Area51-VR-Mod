#pragma once
// How the right eye handed to the headset sits beside the left one, over many frames.
// A steady headset gives the same numbers every time: a spread means one eye moved alone.
#include <algorithm>
#include <cmath>

namespace vr::eye_pair {

struct Range
{
    float low = 1e9f, high = -1e9f;
    void Add(float v) { low = (std::min)(low, v); high = (std::max)(high, v); }
    float Spread() const { return high < low ? 0.0f : high - low; }
};

struct Meter
{
    unsigned frames = 0;
    Range across, up, ahead, turned;   // mm in the left eye's own axes, and degrees between the eyes

    // Positions in metres, orientations as x, y, z, w.
    void Add(const float leftPos[3], const float leftRot[4], const float rightPos[3], const float rightRot[4])
    {
        ++frames;
        const float x = -leftRot[0], y = -leftRot[1], z = -leftRot[2], w = leftRot[3];   // inverse of the left eye
        const float v[3] = { rightPos[0] - leftPos[0], rightPos[1] - leftPos[1], rightPos[2] - leftPos[2] };
        const float t[3] = { 2 * (y * v[2] - z * v[1]), 2 * (z * v[0] - x * v[2]), 2 * (x * v[1] - y * v[0]) };
        across.Add(1000.0f * (v[0] + w * t[0] + y * t[2] - z * t[1]));
        up.Add(1000.0f * (v[1] + w * t[1] + z * t[0] - x * t[2]));
        ahead.Add(1000.0f * (v[2] + w * t[2] + x * t[1] - y * t[0]));
        const float dot = std::fabs(leftRot[0] * rightRot[0] + leftRot[1] * rightRot[1] +
                                    leftRot[2] * rightRot[2] + leftRot[3] * rightRot[3]);
        turned.Add(2.0f * std::acos((std::min)(1.0f, dot)) * 57.29578f);
    }
};

} // namespace vr::eye_pair
