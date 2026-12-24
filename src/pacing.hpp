#pragma once
// Which headset frames were missed, and what held them up. Averages hide this:
// one missed frame a second is still 89 fps.
#include <algorithm>
#include <cstdint>

namespace vr::pacing {

enum Part { Wait, Game, Finish, Submit, PartCount };   // xrWaitFrame, both eyes, picture wait, xrEndFrame
constexpr const char* kPartNames[] = { "waiting for the headset", "the game drawing both eyes",
                                       "unfinished eye pictures", "handing over" };

struct Meter
{
    int64_t  lastDisplay = 0;
    int64_t  displaySpan = 0, requestedSpan = 0;
    unsigned intervals = 0;
    unsigned frames = 0, missed = 0, gaps = 0;
    unsigned blamed[PartCount] = {};
    double   worst[PartCount] = {}, total[PartCount] = {};

    // Parts in ms, for the frame shown at `display` (ns). Returns how many headset
    // frames were skipped just before it, with the slowest part in `slowest`.
    unsigned Frame(const double (&ms)[PartCount], int64_t display, int64_t period, Part& slowest)
    {
        ++frames;
        slowest = Wait;
        for (int i = 0; i < PartCount; ++i)
        {
            total[i] += ms[i];
            worst[i] = (std::max)(worst[i], ms[i]);
            // The wait is long whenever everything else was quick: blame it last.
            if (i != Wait && (slowest == Wait || ms[i] > ms[slowest]))
                slowest = static_cast<Part>(i);
        }
        const int64_t gap = lastDisplay && period > 0 ? display - lastDisplay : 0;
        lastDisplay = display;
        // SteamVR can give the game a longer period. Even zero missed
        // deadlines at that period can still mean only 45 pairs per second.
        if (gap > 0 && gap <= 250000000)
        {
            displaySpan += gap;
            requestedSpan += period;
            ++intervals;
        }
        if (gap <= period + period / 2 || gap > 250000000)   // over 0.25 s: a load, not a hitch
            return 0;
        const double periodMs = static_cast<double>(period) * 1.e-6;
        if (ms[Game] + ms[Finish] + ms[Submit] < periodMs * 0.9)
            slowest = Wait;
        const unsigned skipped = static_cast<unsigned>((gap + period / 2) / period) - 1;
        ++gaps;
        missed += skipped;
        ++blamed[slowest];
        return skipped;
    }

    double PairsPerSecond() const { return displaySpan ? intervals * 1.e9 / displaySpan : 0.; }
    double RequestedRate() const { return requestedSpan ? intervals * 1.e9 / requestedSpan : 0.; }

    void Clear()
    {
        const int64_t keep = lastDisplay;
        *this = Meter{};
        lastDisplay = keep;
    }
};

} // namespace vr::pacing
