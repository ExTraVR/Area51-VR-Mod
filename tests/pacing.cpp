#include "../src/pacing.hpp"
#include "../src/eye_pair.hpp"
#include <cstdio>
#include <cstdlib>
#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)
using namespace vr::pacing;

#include "../src/stick_pause.hpp"
static bool StickPauseWorks()
{
    using vr::xr::StickPause;
    // Counts separate pause and flashlight presses over a held time, at 90 Hz.
    auto run = [](StickPause& s, uint64_t from, uint64_t held, bool allowed, bool cancel, int& pauses, int& lights) {
        bool p = false, l = false; pauses = lights = 0;
        for (uint64_t t = 0; t < held + 400; t += 11) {
            const auto o = s.Update(t < held, allowed, cancel, from + t);
            pauses += o.pause && !p; lights += o.press && !l; p = o.pause; l = o.press;
        }
    };
    int p, l; StickPause s;
    run(s, 1000, 120, true, false, p, l);   if (p != 0 || l != 1) return false;   // tap: flashlight
    run(s, 3000, 1500, true, false, p, l);  if (p != 1 || l != 0) return false;   // hold: one pause only
    run(s, 6000, 1500, false, false, p, l); if (p || l) return false;             // a menu is up
    run(s, 9000, 1500, true, true, p, l);   if (p || l) return false;             // recentring a film
    s.Lost(); run(s, 12000, 1500, true, false, p, l); if (p || l) return false;   // held through the dashboard
    run(s, 15000, 1500, true, false, p, l); return p == 1 && l == 0;
}

int main()
{
    if (!StickPauseWorks()) { std::puts("FAILED: held thumbstick pause."); return 1; }
    std::puts("PASS: left stick tap is the flashlight, a hold is one pause, none in menus or after the dashboard.");
    Meter m;
    Part why;
    constexpr int64_t period = 11111111;
    int64_t t = 1000000000;
    const double quick[] = { 3, 7, .5, .2 };
    for (int i = 0; i < 300; ++i, t += period + (i % 3 - 1) * 100000)
        CHECK(!m.Frame(quick, t, period, why));
    CHECK(m.frames == 300 && !m.missed && !m.gaps);
    const double game[] = { 0, 19, .5, .2 };
    t += period;
    CHECK(m.Frame(game, t, period, why) == 1 && why == Game);
    const double pictures[] = { 0, 9, 14, .2 };
    t += 3 * period;
    CHECK(m.Frame(pictures, t, period, why) == 2 && why == Finish);
    // Everything was quick and the headset still skipped one: its own doing.
    t += 2 * period;
    CHECK(m.Frame(quick, t, period, why) == 1 && why == Wait);
    // A load is not a hitch, and clearing keeps the clock.
    t += 2000000000;
    CHECK(!m.Frame(game, t, period, why) && m.missed == 4 && m.gaps == 3);
    CHECK(m.blamed[Wait] == 1 && m.blamed[Game] == 1 && m.blamed[Finish] == 1);
    m.Clear();
    t += 2 * period;
    CHECK(m.Frame(game, t, period, why) == 1 && m.frames == 1);
    m.Clear();
    for (int i=0;i<20;++i) {
        t+=period*2;
        CHECK(!m.Frame(game,t,period*2,why));
    }
    CHECK(m.PairsPerSecond()>44.99 && m.PairsPerSecond()<45.01 && m.RequestedRate()==m.PairsPerSecond());
    m.Clear();
    CHECK(!m.PairsPerSecond() && !m.RequestedRate());
    {
        // A head that turns, nods and moves: the right eye must read 66.3 mm across, always.
        vr::eye_pair::Meter eyes;
        const auto pair = [&](float yaw, float pitch, float lift) {
            const float cy = std::cos(yaw / 2), sy = std::sin(yaw / 2), cp = std::cos(pitch / 2), sp = std::sin(pitch / 2);
            const float q[] = { cy * sp, sy * cp, -sy * sp, cy * cp };
            const float left[] = { yaw, 1.f + pitch, 2.f };
            // Yaw after pitch keeps the head's own x axis level: (cos yaw, 0, -sin yaw).
            const float right[] = { left[0] + .0663f * std::cos(yaw), left[1] + lift, left[2] - .0663f * std::sin(yaw) };
            eyes.Add(left, q, right, q);
        };
        for (int i = 0; i < 500; ++i) pair(i * .01f, .4f * std::sin(i * .07f), 0);
        CHECK(std::fabs(eyes.across.low - 66.3f) < .02f && eyes.across.Spread() < .02f);
        CHECK(eyes.up.Spread() < .02f && eyes.ahead.Spread() < .02f && eyes.turned.high < .1f);
        pair(0, 0, .004f);   // one frame with the right eye 4 mm up
        CHECK(std::fabs(eyes.up.high - 4.f) < .02f);
    }
    std::puts("PASS: missed headset frames counted and blamed on the right part.");
}
