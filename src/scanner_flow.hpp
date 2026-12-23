#pragma once

#include <cstdint>
#include <cmath>

namespace vr::scanner {

// One X hold owns one native sample. No world pointers survive a frame.
enum class Phase { Idle, Equip, Boot, Sample, Done, Return };
struct Command
{
    bool equip = false, sample = false, restore = false, timedOut = false;
    bool sampling = false; // Native scanner has started its visible pass.
};
struct Flow
{
    Phase phase = Phase::Idle;
    unsigned since = 0, lastTry = 0, tries = 0;
    bool down = false, sawDevice = false, started = false;
    int previous = -1;
    unsigned lastPoll = 0;
    bool waitForRelease = false;

    void Interrupt(unsigned now)
    {
        if (phase == Phase::Idle) return;
        if (phase != Phase::Return) tries = 0;
        phase = Phase::Return;
        since = now;
        down = false;
        started = false;
    }

    Command Step(unsigned now, bool held, bool present, bool ready, bool sampling, int key, bool polled = true)
    {
        Command result{};
        // Ignore isolated missed samples. After tracking loss, drop primary
        // and require a real release before starting another sample.
        if (polled)
        {
            lastPoll = now;
            if (!held) waitForRelease = false;
        }
        else
        {
            if (down && now-lastPoll >= 150) waitForRelease = true;
            held = down;
        }
        held = held && !waitForRelease;
        const bool pressed = held && !down;
        down = held;
        if (pressed)
        {
            if (!present && phase != Phase::Return)
                previous = key;
            else if (phase == Phase::Idle)
                previous = -1;
            started = false;
            sawDevice = present;
            phase = present ? Phase::Boot : Phase::Equip;
            since = now;
            result.equip = !present;
        }
        if (!held && phase != Phase::Idle && phase != Phase::Return)
        {
            // Even a cancelled switch can finish after X was released.
            phase = Phase::Return;
            since = now;
            tries = 0;
        }
        if (phase == Phase::Return)
        {
            if (!present && (sawDevice || now-since >= 1800))
                phase = Phase::Idle;
            else if (present)
            {
                sawDevice = true;
                // Give the game a released primary input before switching away.
                if (now-since >= 100 && (!tries || now-lastTry >= 850))
                {
                    if (tries >= 3)
                    {
                        result.timedOut = true;
                        phase = Phase::Idle;
                    }
                    else
                    {
                        ++tries;
                        lastTry = now;
                        result.restore = true;
                    }
                }
            }
            return result;
        }
        if (phase == Phase::Equip && present)
        {
            sawDevice = true;
            phase = Phase::Boot;
            since = now;
        }
        if ((phase == Phase::Equip || phase == Phase::Boot) && now-since >= 4000)
        {
            phase = Phase::Done;
            result.timedOut = true;
        }
        if (phase == Phase::Boot && present && ready && !sampling)
        {
            phase = Phase::Sample;
            since = now;
        }
        if (phase == Phase::Sample)
        {
            started = started || sampling;
            if (!present || !ready || (started && !sampling))
                phase = Phase::Done;
            else if (!started && now-since >= 4000)
            {
                phase = Phase::Done;
                result.timedOut = true;
            }
            else
                result.sample = true;
        }
        return result;
    }
};

// Aim along the line from the current VR eye to the native target. The game
// still measures the actual range and performs its normal collision checks.
// A direct hit on a large object's bounds can be well outside its centre cone.
inline bool RayHits(const float eye[3], const float dir[3], const float lo[3], const float hi[3], float range)
{
    if (!(range>0.f) || !std::isfinite(range)) return false;
    float enter = 0.f, leave = range;
    for (int i=0; i<3; ++i)
    {
        if (!std::isfinite(lo[i]) || !std::isfinite(hi[i]) || lo[i]>hi[i] ||
            !std::isfinite(eye[i]) || !std::isfinite(dir[i])) return false;
        if (std::fabs(dir[i]) < .00001f)
        {
            if (eye[i]<lo[i] || eye[i]>hi[i]) return false;
            continue;
        }
        float a=(lo[i]-eye[i])/dir[i], b=(hi[i]-eye[i])/dir[i];
        if (a>b) { const float t=a; a=b; b=t; }
        if (a>enter) enter=a;
        if (b<leave) leave=b;
        if (enter>leave) return false;
    }
    return enter>0.f && leave>=enter;
}

inline bool SightLine(const float eye[3], const float forward[3], const float centre[3],
                      const float lo[3], const float hi[3], float range, float cone,
                      float end[3], bool& hit)
{
    if (!(range>0.f && range<100000.f && cone>0.f && cone<3.15f)) return false;
    float delta[3], d2=0, dot=0;
    for (int i=0;i<3;++i)
    {
        delta[i]=centre[i]-eye[i];
        d2+=delta[i]*delta[i];
        dot+=delta[i]*forward[i];
    }
    if (!(d2>0.01f && std::isfinite(d2) && std::isfinite(dot))) return false;
    const float dist=std::sqrt(d2);
    hit = dist<=range && dot>0.f && RayHits(eye,forward,lo,hi,range);
    // WeaponScanner.cpp::DoCollisionCheck compares centre angles across
    // lore, characters and corpses. Preserve that ordering inside the cone.
    // A direct edge hit outside it gets only a near-limit score, so a large
    // background box cannot steal a much better centred target.
    float direction[3], norm=0;
    float blend=0.f;
    const float cosine=dot/dist;
    if (hit && cosine<std::cos(cone)) {
        const float angle=std::acos(cosine);
        const float error=cone*(.985f+.01f*(1.f-cosine));
        const float pull=std::sin(angle-error);
        blend=pull/(pull+std::sin(error));
    }
    for (int i=0;i<3;++i)
    {
        direction[i]=(1.f-blend)*forward[i]+blend*delta[i]/dist;
        norm+=direction[i]*direction[i];
    }
    if (!(norm>.001f && std::isfinite(norm))) return false;
    const float scale=range/std::sqrt(norm);
    for (int i=0;i<3;++i)
        end[i]=eye[i]+direction[i]*scale;
    return true;
}

// The 1 m Scanner_Box effect has a 25 cm minimum height in the flat game.
// Keep a centimetre of light above and below thin lore, with a 6 cm floor
// for legibility. Never enlarge a box or shrink it inside the item's bounds.
inline float BoxHeightScale(float heightCm, float nativeScale)
{
    if (nativeScale!=.25f || !(heightCm>0.f && heightCm<23.f)) return nativeScale;
    return std::fmax(6.f,heightCm+2.f)*.01f;
}

inline bool DownwardPitch(float vertical, float& pitch)
{
    if (!(vertical >= -1.001f && vertical <= 1.001f)) return false;
    pitch = -std::asin(vertical < -1.f ? -1.f : vertical > 1.f ? 1.f : vertical);
    return true;
}
} // namespace vr::scanner
