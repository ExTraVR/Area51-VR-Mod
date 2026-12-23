#pragma once
#include <cmath>
#include <cstdint>

namespace vr::comms {
// SEARCH/LEVEL_DATA.BIN_LEVEL, focus object 985 (BLUE_TERMINAL).
// Its positive action targets "Scan computer" (798), which assigns
// BLUE_REPORT_BACK and arms "report to Ramirez" (1384), the spatial relay
// that starts the radio conversation (1340) and retires the reminders.
constexpr unsigned long long terminalId = 0xAE5A8C1E50416800ull;
constexpr unsigned long long actionId = 0xAE5A8F5BE8807400ull;
constexpr unsigned long long reportGateId = 0xAE5A81DD0D4F5400ull;
constexpr unsigned long long reportDialogId = 0xAE5A8F5BE88BBC00ull;
constexpr float station[3] = {-9111.f,101.f,1754.f};
struct Terminal
{
    uintptr_t object = 0;
    float centre[3]{};
    bool close = false, standing = false, visible = false, aimed = false;
    bool Ready() const { return object && close && standing && visible && aimed; }
    bool ScanReady() const { return object && visible && aimed; }

    bool Locate(const float head[3], const float forward[3], const float lo[3], const float hi[3])
    {
        aimed=false;
        for (int i=0;i<3;++i)
        {
            centre[i]=.5f*(lo[i]+hi[i]);
            if (!(std::fabs(centre[i]-station[i])<2.f)) return false;
        }
        const float dx=centre[0]-head[0], dz=centre[2]-head[2];
        const float distance=std::hypot(dx,dz);
        // The desk faces +Z (retail standing volume #915 is centred at
        // z=1830). Accept a broad glance from its accessible side and
        // ignore head pitch so a standing player can look over the desk.
        if (!(distance<=350.f && dz<=40.f && std::fabs(centre[1]-head[1])<=220.f)) return true;
        const float horizontal=std::hypot(forward[0],forward[2]);
        const float dot=dx*forward[0]+dz*forward[2];
        aimed=distance<=85.f ? dot>=0 : dot>=0.574f*horizontal*distance && horizontal>.05f;
        return true;
    }
};

// Leave enough of the native two-second air sample to stop its primary
// input before it can report a miss. The console owns this visible sweep.
constexpr unsigned sweepMs=1400;
struct Hold
{
    bool claimed=false, sent=false, nativeSample=false;
    unsigned startedAt=0;
    float fraction=0;
    bool Sweeping() const { return claimed && !sent; }
    bool Step(unsigned now, bool down, bool tracked, bool sample, bool sampling,
              const Terminal& t, bool lore=false)
    {
        if (!down) { *this={}; return false; }
        if (sent) return false;
        // Never redirect a native lore or character scan.
        nativeSample=nativeSample || lore;
        if (nativeSample || !sample || !sampling || (tracked && !t.ScanReady())) {
            claimed=false;
            fraction=0;
            return false;
        }
        if (!tracked) return false;
        if (!claimed) {
            claimed=true;
            startedAt=now;
        }
        const unsigned elapsed=now-startedAt;
        if (elapsed<sweepMs) {
            fraction=float(elapsed)/float(sweepMs);
            return false;
        }
        fraction=1.f;
        sent=true;
        return true;
    }
    bool BeamTarget(float point[3]) const
    {
        if (!Sweeping()) return false;
        point[0]=station[0]+23.f*std::sin(6.2831853f*3.f*fraction);
        point[1]=station[1]+22.f-44.f*fraction;
        point[2]=station[2]+30.f;
        return true;
    }
};
} // namespace vr::comms
