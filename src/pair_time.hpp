#pragma once
// Game time once per eye pair. The right eye is drawn one game step after the left, so
// it gets a tiny step and what is left of its time goes to the next left-eye step.
#include <algorithm>

namespace vr::pair_time {
constexpr float kGameStep = 0.001f;    // the shortest step RunGame makes by itself
// The elevator film. Its lift falls about 7 m/s: 1 ms would still be 7 mm between the
// eyes, this is 1.5 mm. The game takes steps this short in its own slow motion. Never 0:
// RunGame turns that into 33 ms (0x402EF4).
constexpr float kFilmStep = 0.0002f;
constexpr float kMaxCarry = 0.1f;

struct Clock {
    float carried = 0.f;
    float Step(float seconds, bool rightEye, float shortest)
    {
        if (!(seconds > 0.f) || seconds > 1.f) { carried = 0.f; return seconds; }
        if (!rightEye) { seconds += carried; carried = 0.f; return seconds; }
        const float step = (std::min)(seconds, shortest);
        carried = (std::min)(kMaxCarry, carried + seconds - step);
        return step;
    }
};
} // namespace vr::pair_time
