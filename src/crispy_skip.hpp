#pragma once

#include <windows.h>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace vr::crispy {
// Retail GETBIG, TriggerEx #350 "069 Mutant Crispy (cinema)" assigns
// camera #476, activates cinema #361, then waits 14 s in action 16.
// Action 17 posts the objective. The fade, spawn and control follow it.
constexpr uint64_t cameraGuid  = 0x4158935D794D9800ull;
constexpr uint64_t cinemaGuid  = 0xAE5A811BC1D1E000ull;
constexpr uint64_t triggerGuid = 0xAE5A8F9B5292E000ull;

// Check once before ending the cinema, then recheck the live action before
// changing its elapsed time. Never retain an object pointer across frames.
inline bool CheckDelay(const uint8_t* image, uintptr_t trigger, bool finish)
{
    // Retail A51.exe (base 400000). Constructor 458A87 sets vtable 710778.
    // 45B2DC checks RUN_IF (+330), reads index (+334), selects [8C+4*i].
    // 45B46D calls slot +2C. Delay constructor 54C09C..54C0BD stores the
    // parent GUID at +8/+C and vtable 72F0DC. Execute at 5A98D0 adds dt
    // to +24, compares with +20 and resets elapsed on completion.
    constexpr uint8_t dispatch[] = {
        0x8B,0x83,0x30,3,0,0,0x3B,0xC7,0x0F,0x84,0x5D,1,0,0,0x83,0xF8,1,
        0x0F,0x85,0x8A,0,0,0,0x8B,0xBB,0x34,3,0,0,0x83,0xFF,0x40,
        0x0F,0x8D,0xCF,0,0,0,0x8D,0x8C,0xBB,0x8C,0,0,0};
    constexpr uint8_t execute[] = {
        0xF3,0x0F,0x10,0x44,0x24,4,0xF3,0x0F,0x58,0x41,0x24,0x0F,0x2F,0x41,0x20,
        0xF3,0x0F,0x11,0x41,0x24,0x76,0x10};
    __try {
        if (!image || !trigger ||
            std::memcmp(image+0x5B2DC,dispatch,sizeof dispatch) ||
            std::memcmp(image+0x1A98D0,execute,sizeof execute) ||
            *reinterpret_cast<const uint32_t*>(image+0x32F108)!=0x5A98D0 ||
            *reinterpret_cast<const uintptr_t*>(trigger)!=0x710778 ||
            *reinterpret_cast<const int*>(trigger+0x330)!=1 ||
            *reinterpret_cast<const int*>(trigger+0x334)!=16) return false;
        const auto action=*reinterpret_cast<const uintptr_t*>(trigger+0x8C+4*16);
        if (!action || *reinterpret_cast<const uintptr_t*>(action)!=0x72F0DC ||
            *reinterpret_cast<const uint64_t*>(action+8)!=triggerGuid ||
            *reinterpret_cast<const float*>(action+0x20)!=14.f) return false;
        auto& elapsed=*reinterpret_cast<float*>(action+0x24);
        if (!std::isfinite(elapsed) || elapsed<0 || elapsed>14.f) return false;
        if (finish) elapsed=14.f; // The next positive game tick completes this delay.
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
} // namespace vr::crispy
