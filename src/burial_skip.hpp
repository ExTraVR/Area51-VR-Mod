#pragma once
#include "gamestate.hpp"
#include "rescue.hpp" // Shared retail TriggerEx readers. Only use inside SEH.

namespace vr::burial {
// Installed CAVES BIN_LEVEL. #137 starts camera #124, cinema #159
// and #520 at the two-turret gate.
constexpr uint64_t gateCamera = 0x93A4535E4BDA9000ull;
constexpr uint64_t gateCinema = gamestate::kBurialGate;
constexpr uint64_t gateOn = 0xAE5A871BFCFAB400ull;
constexpr uint64_t gateOff = 0xAE5A871BFCFF3800ull;
constexpr uint64_t leaper = 0xAE5A8D5E50904001ull; // #607

template<size_t N>
inline bool Match(const uint8_t* image, unsigned va, const char (&bytes)[N])
{
    return std::memcmp(image+(va-0x400000),bytes,N-1)==0;
}

// A51.exe, base 400000. TriggerEx vtable, object GUID +8, active +320,
// RUN_IF +330, current index +334, IF table +8C. Execute is slot +2C.
// AI actions store their owner at +8, selector vtable at +20 (5B33AF),
// block setting/running/waiting at +40/+44/+48.
inline bool TriggerLayout(const uint8_t* image)
{
    return image && Match(image,0x458A87,"\xC7\x00\x78\x07\x71\x00") &&
        Match(image,0x5A3307,"\x8B\x48\x08\x3B\x4E\x08\x8B\x50\x0C") &&
        Match(image,0x45B2D0,"\x39\xBB\x20\x03\x00\x00\x0F\x84\xF7\x00\x00\x00\x8B\x83\x30\x03\x00\x00") &&
        Match(image,0x45B2F3,"\x8B\xBB\x34\x03\x00\x00\x83\xFF\x40") &&
        Match(image,0x45B302,"\x8D\x8C\xBB\x8C\x00\x00\x00") &&
        Match(image,0x45B46D,"\xFF\x50\x2C\x85\xC0\x74\x52") &&
        Match(image,0x5B3398,"\x89\x48\x08\x33\xC9\x89\x50\x0C") &&
        Match(image,0x5B33AF,"\xC7\x40\x20\x10\xC7\x72\x00") &&
        Match(image,0x5B3407,"\x8B\x46\x44\x33\xDB\x3B\xC3\x74\x1F\x39\x5E\x48\x74\x0A") &&
        Match(image,0x5B3467,"\x39\x5E\x40\xB8\x01\x00\x00\x00\x89\x46\x44") &&
        Match(image,0x5B3479,"\x89\x46\x48");
}

inline bool Waiting(uintptr_t action)
{
    using rescue::Read;
    return action && Read<unsigned>(action,0x20)==0x72C710 &&
        Read<unsigned>(action,0x40)==1 && Read<unsigned>(action,0x44)==1 &&
        Read<unsigned>(action,0x48)==1;
}

enum class Line { Inactive, Mismatch, Ready, Stopped };
using Resolve = uintptr_t(*)(uintptr_t);
using Stop = bool(*)(unsigned);

// Retail BIN_LEVEL: EC_T_Edgar_SayLine and its exact SoundName. CAVES
// #60 activates the end trigger directly. The other four camera paths
// fire EC_T_StartEnd at key 4 and EC_T_End_Cine two seconds later at key 6.
struct EdgarScene {
    const char* level;
    const char* voice;
    uint64_t trigger;
    unsigned action;
    uint64_t tracker, path, fade, end;
    float fadeTime;
};
inline constexpr EdgarScene edgarScenes[]={
    {"CAVES","EDGAR_EXC_05",0xAE5A8FDBFC71C013ull,1,0,0,0,0,0.f},
    {"ONEOFTHM","EDGAR_BLKSL0_02",0x80CEDFDC561A5013ull,0,0x80CEDFDC561A501Full,
     0x80CED51DA79AB000ull,0x80CEDFDC561A501Dull,0x80CEDFDC561A5015ull,20.f},
    {"DR_CRAY","EDGAR_BLKSL0_01A",0xCD5880DBE2AE8812ull,0,0xCD5880DBE2AE8C07ull,
     0xCD5880DBE2AE880Eull,0xCD5880DBE2AE8C05ull,0xCD5880DBE2AE8814ull,21.f},
    {"ILLUMIN","EDGAR_BLKSL2_04",0xE0AAC3DBFCC75C13ull,0,0xE0AAC3DBFCC75C1Eull,
     0xE0AAC3DBFCC75C0Full,0xE0AAC3DBFCC75C1Cull,0xE0AAC3DBFCC75C15ull,16.f},
    {"LIESPAST","EDGAR_BLKSL2_02",0x94CA6F5BE9FCD813ull,0,0x94CA6F5BE9FCD81Eull,
     0x94CA6F5BE9FCD80Full,0x94CA6F5BE9FCD81Cull,0x94CA6F5BE9FCD815ull,20.f},
};

// Shared by the Edgar and campaign scene checks, inside the caller's SEH.
inline bool GoalLayout(const uint8_t* image)
{
    // A51.exe 55DB0A decrements goal +1028 before dispatch. Entry 11
    // at 55E598 goes to GOAL_SAY_DIALOG. +103C bits 4/8 select the
    // voice-completion test and Clear() of the lip sync track at 55E501.
    return Match(image,0x55DB0A,"\x8B\x83\x28\x10\x00\x00\x48\x83\xF8\x0B") &&
        Match(image,0x55DB1A,"\xFF\x24\x85\x6C\xE5\x55\x00") &&
        Match(image,0x55E598,"\xAD\xE4\x55\x00") &&
        Match(image,0x55DA60,"\x8B\x93\x3C\x10\x00\x00") &&
        Match(image,0x55E4AD,"\xF6\xC2\x04") &&
        Match(image,0x55E4E6,"\xF6\x83\x3C\x10\x00\x00\x08\x74\x15") &&
        Match(image,0x55E501,"\xFF\x52\x0C");
}

// Called only inside Edgar's SEH. Validate the live path, including
// every event we would pass, before releasing audio or moving the clock.
inline Line EdgarPath(const uint8_t* image, const EdgarScene& scene, rescue::Lookup find,
                      uintptr_t actor, uintptr_t& tracker)
{
    using rescue::Read;
    if (!GoalLayout(image) ||
        // Tracker ctor and Active (+4 bit 0). ONCE=0 at 4712D6..E8.
        // OnAdvanceLogic copies time +D0 to +CC, resolves path +C0,
        // then adds speed +D4 * direction +D8 * dt to time.
        !Match(image,0x470E8F,"\xC7\x06\xF0\x2D\x71\x00") ||
        !Match(image,0x471203,"\x8B\x43\x04\x8B\x8E\x58\x01\x00\x00\x83\xE0\x01") ||
        !Match(image,0x4712E8,"\x89\x83\xC8\x00\x00\x00") ||
        !Match(image,0x712EB4,"\xC0\x15\x47\x00") ||
        !Match(image,0x4715C6,"\x8B\x86\xD0\x00\x00\x00\x89\x86\xCC\x00\x00\x00\x8B\x8E\xC0\x00\x00\x00") ||
        !Match(image,0x471635,"\xF3\x0F\x10\x8E\xD4\x00\x00\x00\xF3\x0F\x59\x8E\xD8\x00\x00\x00") ||
        !Match(image,0x47165F,"\xF3\x0F\x11\x8E\xD0\x00\x00\x00") ||
        // Path ctor, enabled (+9C), key events (+80). 4EA766..79B
        // reads key[1].delta at +6C from array +88, stride 40h.
        // 4E90B2 copies flags +28 and GUID +20 on a key crossing.
        !Match(image,0x4E91D5,"\xC7\x00\xB0\x24\x72\x00") ||
        !Match(image,0x47161F,"\xF6\x87\x9C\x00\x00\x00\x01") ||
        !Match(image,0x471906,"\xF6\x83\x80\x00\x00\x00\x40") ||
        !Match(image,0x4EA6E0,"\x8B\xAF\x8C\x00\x00\x00") ||
        !Match(image,0x4EA766,"\x8B\x87\x88\x00\x00\x00\xF3\x0F\x10\x40\x6C") ||
        !Match(image,0x4EA795,"\xF3\x0F\x10\x59\x40\x46\x83\xC1\x40") ||
        !Match(image,0x4E90B2,"\x8B\x50\x28\x89\x53\x28\x8B\x50\x20\x89\x53\x20\x8B\x50\x24") ||
        !Match(image,0x471926,"\xF6\x86\x08\x01\x00\x00\x08") ||
        !Match(image,0x471938,"\xF6\x86\x08\x01\x00\x00\x10") ||
        !Match(image,0x47194A,"\xF6\x86\x08\x01\x00\x00\x04")) return Line::Mismatch;
    tracker=find(scene.tracker);
    if (!tracker || Read<unsigned>(tracker,0)!=0x712DF0 || Read<uint64_t>(tracker,8)!=scene.tracker ||
        !(Read<unsigned>(tracker,4)&1) || Read<uint64_t>(tracker,0xC0)!=scene.path ||
        Read<unsigned>(tracker,0xC8) || Read<float>(tracker,0xD4)!=1.f || Read<float>(tracker,0xD8)!=1.f)
        return Line::Mismatch;
    const float time=Read<float>(tracker,0xD0);
    if (!std::isfinite(time) || time<0.f) return Line::Mismatch;
    if (time>=scene.fadeTime) return Line::Inactive; // never rewind the ending
    const auto path=find(scene.path);
    if (Read<unsigned>(actor,0x1028)!=12 || !path || Read<unsigned>(path,0)!=0x7224B0 ||
        Read<uint64_t>(path,8)!=scene.path || !(Read<unsigned>(path,0x80)&0x40) ||
        !(Read<uint8_t>(path,0x9C)&1) || Read<unsigned>(path,0x8C)!=7) return Line::Mismatch;
    const auto keys=Read<uintptr_t>(path,0x88);
    if (!keys) return Line::Mismatch;
    for (unsigned i=0; i<7; ++i) {
        const auto key=keys+i*0x40;
        const auto id=i==4 ? scene.fade : i==6 ? scene.end : 0;
        const auto flags=Read<unsigned>(key,0x28);
        if (Read<uint64_t>(key,0x20)!=id || (flags&0x14) || (id && !(flags&8))) return Line::Mismatch;
        if (id) {
            const auto event=find(id);
            if (!event || Read<unsigned>(event,0)!=0x710778 || Read<uint64_t>(event,8)!=id ||
                Read<unsigned>(event,0x320)) return Line::Mismatch;
        }
        const float delta=i<3 ? 2.f : i<5 ? (scene.fadeTime-4.f)*.5f : 1.f;
        if (i && Read<float>(key,0x2C)!=delta) return Line::Mismatch;
    }
    return Line::Ready;
}

inline bool VoiceLayout(const uint8_t* image)
{
        // 72EA44 dispatches type 23 (dialog) and AI Execute. 5B3430 resolves
        // the selector at +20. 591E40 tests its +18 for variable (1).
        return Match(image,0x72EA64,"\xD0\x79\x5A\x00") &&
            Match(image,0x5A79D0,"\xB8\x17\x00\x00\x00") &&
            Match(image,0x72EA70,"\x00\x34\x5B\x00") &&
            Match(image,0x5B3430,"\x8D\x4E\x20\xE8\x08\xEA\xFD\xFF") &&
            Match(image,0x591E40,"\x8B\x51\x18\x33\xC0\x2B\xD0\x74\x1F\x4A\x75\x36\x8B\x49\x0C") &&
            // 55E7DC passes current dialog name +CD8 to PlayStream. 55E4AD
            // tests VoiceStarted (+E8C bit 1), validates +430, then clears
            // lip sync on end of a blocking Kill Anim line. 56ED74..89 uses
            // EAX for this same voice ID, with a zero release time on stack.
            Match(image,0x55E7DC,"\x8D\x83\xD8\x0C\x00\x00\x33\xC9\xE8\xF7\x4D\xEA\xFF") &&
            Match(image,0x55E4B0,"\x8A\x83\x8C\x0E\x00\x00\x75\x1B") &&
            Match(image,0x55E4D3,"\xA8\x02\x74\x39\x8B\x83\x30\x04\x00\x00\xE8\xCE\x59\x0D\x00") &&
            Match(image,0x56ED85,"\x6A\x00\x8B\xC7\xE8\xC2\x4E\x0C\x00") &&
            Match(image,0x633EB0,"\x8B\x0D\xF4\xED\x80\x00\x85\xC9\x75\x03\x33\xC0\xC3") &&
            Match(image,0x633C50,"\x8B\x0D\xF4\xED\x80\x00\x85\xC9\x74\x5C\x8B\x15\x70\x55\x95\x00") &&
            Match(image,0x633CA2,"\xC2\x04\x00");
}

inline Line Edgar(const uint8_t* image, const EdgarScene& scene, uintptr_t trigger,
                  rescue::Lookup find, Resolve resolve, Stop stop)
{
    using rescue::Read;
    __try {
        if (!trigger) return Line::Inactive;
        if (!TriggerLayout(image) || !VoiceLayout(image)) return Line::Mismatch;
        if (!rescue::Active(trigger,scene.trigger) || !Read<unsigned>(trigger,0x320) ||
            Read<unsigned>(trigger,0x334)!=scene.action) return Line::Inactive;
        const auto line=rescue::Action(trigger,scene.trigger,scene.action,0x72EA44);
        if (!line || Read<unsigned>(line,0x38)!=1) return Line::Mismatch;
        if (!Waiting(line)) return Line::Inactive;
        const auto actor=resolve(line+0x20);
        if (!actor || !(Read<uint8_t>(actor,0xE8C)&2)) return Line::Inactive;
        if (_strnicmp(reinterpret_cast<const char*>(actor+0xCD8),scene.voice,std::strlen(scene.voice)+1))
            return Line::Mismatch;
        const unsigned voice=Read<unsigned>(actor,0x430);
        if (!voice) return Line::Inactive;
        uintptr_t tracker=0;
        if (scene.tracker) {
            const auto state=EdgarPath(image,scene,find,actor,tracker);
            if (state!=Line::Ready) return state;
        }
        if (!stop) return Line::Ready;
        if (!stop(voice)) return Line::Mismatch;
        if (tracker) {
            // These four actions wait on animation. Give just the current
            // goal CAVES' Block on Dialog + Kill Anim behavior. The next
            // game tick finishes the goal and runs the normal FX cleanup.
            *reinterpret_cast<uint8_t*>(actor+0x103C)|=0x0C;
            // Seek just BEFORE key 4 so the native tracker crosses it.
            // Leave the entire two-second fade and control handoff intact.
            auto& time=*reinterpret_cast<float*>(tracker+0xD0);
            if (time<scene.fadeTime-.01f) time=scene.fadeTime-.01f;
        }
        return Line::Stopped;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return Line::Mismatch; }
}

enum class Gate { Mismatch, Released, AlreadyFinished };
inline Gate FinishGate(const uint8_t* image, rescue::Lookup find, uintptr_t ended)
{
    using rescue::Read;
    __try {
        // 4DE78F/4DE7C0 set done and clear active. 5A9A80 tests the
        // cinema GUID at +20 and 4DD565 reads done for "End of cinema!".
        if (!TriggerLayout(image) ||
            !Match(image,0x4DE78F,"\xC7\x86\x8C\x00\x00\x00\x01\x00\x00\x00") ||
            !Match(image,0x4DE7C0,"\x89\xBE\x88\x00\x00\x00") ||
            !Match(image,0x72F178,"\x80\x9A\x5A\x00") ||
            !Match(image,0x5A9A80,"\x56\x8B\xF1\x8B\x46\x20\x8B\x4E\x24") ||
            !Match(image,0x4DD565,"\x8B\x80\x8C\x00\x00\x00") ||
            // 72F058 type 24 (play animation), static selector GUID
            // at +20+10. 458E00 is TriggerEx::ReleaseBlocking's IF store.
            !Match(image,0x72F078,"\x70\x94\x5A\x00") ||
            !Match(image,0x5A9470,"\xB8\x18\x00\x00\x00") ||
            !Match(image,0x72F084,"\x00\x34\x5B\x00") ||
            !Match(image,0x591E68,"\x8B\x51\x10\x8B\x49\x14") ||
            !Match(image,0x458E00,"\xC7\x40\x48\x00\x00\x00\x00") ||
            // Screen fade Execute +2C passes +20 seconds, +24 BGRA and
            // +28 audio. Delay compares elapsed +24 with duration +20.
            !Match(image,0x72E668,"\xE0\x5A\x5A\x00") ||
            !Match(image,0x5A5AE0,"\x8B\x41\x28\x8B\x51\x20\x50\x52\x8A\x51\x27") ||
            !Match(image,0x72F108,"\xD0\x98\x5A\x00") ||
            !Match(image,0x5A98D0,"\xF3\x0F\x10\x44\x24\x04\xF3\x0F\x58\x41\x24\x0F\x2F\x41\x20"))
            return Gate::Mismatch;
        if (!ended || find(gateCinema)!=ended || Read<unsigned>(ended,0x88) ||
            Read<unsigned>(ended,0x8C)!=1) return Gate::Mismatch;
        const auto on=find(gateOn), off=find(gateOff);
        if (!rescue::Active(on,gateOn) || !Read<unsigned>(on,0x320) ||
            !off || Read<unsigned>(off,0)!=0x710778 || Read<uint64_t>(off,8)!=gateOff ||
            Read<unsigned>(off,0x320)) return Gate::Mismatch;
        const auto index=Read<unsigned>(on,0x334);
        const auto crawl=rescue::Action(on,gateOn,4,0x72F058);
        const auto end=rescue::Action(on,gateOn,6,0x72F14C);
        if ((index!=4 && index!=6) || !end || Read<uint64_t>(end,0x20)!=gateCinema ||
            (index==4 && (!Waiting(crawl) || Read<unsigned>(crawl,0x38)!=0 ||
                          Read<uint64_t>(crawl,0x30)!=leaper))) return Gate::Mismatch;
        const auto out=rescue::Action(off,gateOff,0,0x72E63C);
        const auto wait=rescue::Timer(off,gateOff,1,1.25f);
        const auto in=rescue::Action(off,gateOff,7,0x72E63C);
        if (!out || !wait || !in || Read<float>(out,0x20)!=1.f || Read<float>(in,0x20)!=1.f ||
            Read<unsigned>(out,0x24)!=0xFF000000 || Read<unsigned>(in,0x24)!=0 ||
            Read<unsigned>(out,0x28) || Read<unsigned>(in,0x28)) return Gate::Mismatch;

        // Only this pending, one-shot #521. Keep a brief blackout over
        // the teleport. Never jump past #520's leaper cleanup or #521's
        // camera release, player placement, soldiers, turrets or checkpoint.
        *reinterpret_cast<float*>(out+0x20)=.06f;
        *reinterpret_cast<float*>(in+0x20)=.12f;
        *reinterpret_cast<float*>(wait+0x20)=.08f;
        if (index==6) return Gate::AlreadyFinished;
        *reinterpret_cast<unsigned*>(crawl+0x48)=0;
        return Gate::Released;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return Gate::Mismatch; }
}
} // namespace vr::burial
