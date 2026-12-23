#pragma once
#include "burial_skip.hpp"

// Player camera takeovers with no cinema_object. Only shorten an actual
// blocking line or an elapsed camera wait. Never set the action index,
// CinemaOn, the player's position, a checkpoint or an AI order.
namespace vr::script {
using burial::Line;
using burial::Match;
using rescue::Read;
enum class Kind { Voice, Goal, Delay };
struct Step {
    unsigned index;
    const char* name;
    Kind kind;
    uint64_t actor=0; // zero selects the script's variable character
    float duration=0, fade=0;
};
struct Scene {
    const char* level;
    uint64_t trigger, camera;
    Step steps[3];
    uint64_t prerequisite=0; // ONCE/DESTROY script that must have finished
};
// Installed BIN_LEVEL IF actions, in execution order. Camera zero means
// the player's view. The first seven entries are Dr. Cray's monitor calls.
inline constexpr Scene scenes[]={
    {"MUTATION",0xCD588DD8ABD9FC00ull,0,{{13,"CRAY_BLKSL0_83",Kind::Voice}}},
    {"MUTATION",0xCD58825BFC92D800ull,0,{{13,"CRAY_BLKSL0_84",Kind::Voice}}},
    {"MUTATION",0xCD588C98B512E800ull,0,{{13,"CRAY_BLKSL0_85",Kind::Voice}}},
    {"ONEOFTHM",0x80CED95C01061C00ull,0,{{14,"SEQ_BLKSL0_ATRIUM",Kind::Goal}}},
    {"ONEOFTHM",0x80CED95C010ED000ull,0,{{15,"SEQ_BLKSL0_COMFORT",Kind::Goal}}},
    {"SIDETRCK",0xCD588518BF61D800ull,0,{{10,"CRAY_BLKSL0_30A",Kind::Goal}}},
    {"SIDETRCK",0xEC33C5DC56F6D806ull,0,{{10,"CRAY_BLKSL0_86",Kind::Goal}}},
    // Victor's last nonblocking line, walk and button press still run.
    {"DR_CRAY",0xCD588F9999419000ull,0xCD588DDBE6AEFC00ull,
        {{5,"VICTOR5_BLKSL0_08",Kind::Voice},{6,"VICTOR5_BLKSL0_09",Kind::Voice},
         {7,"VICTOR5_BLKSL0_10",Kind::Voice}}},
    // Wait for #1083's separate entrance line before the teleport speech.
    {"LIESPAST",0x94CA65992A9B9400ull,0,
        {{4,"MRWHITE_BLKSL2_19",Kind::Voice,0x94CA6BDA75E68C01ull},
         {5,"MRWHITE_BLKSL2_20B",Kind::Voice,0x94CA6BDA75E68C01ull}},0x94CA655BE6C73C00ull},
    // #803 must finish hacking the door. Leave #606 and both moves alone.
    {"SEARCH",0xAE5A8F9BE9630C00ull,0x93A4581CC97ECC00ull,
        {{2,"RAMIREZ_BLUSL1_106",Kind::Voice},{3,"BRIDGES_BLUSL1_12",Kind::Voice},
         {4,"BRIDGES_BLUSL1_13",Kind::Voice}},0xAE5A85DBE9ACC400ull},
    // #27 gets Crispy into cover. #330 still runs its faction and wave actions.
    {"GETBIG",0xAE5A8E9AFE730400ull,0,
        {{3,"RAMIREZ_BLUSL1_76",Kind::Goal},{5,"SPEC42_BLUSL1_04A",Kind::Goal,0xA91CA6D794732001ull}},
        0xA91CA8578F2EB000ull},
    // Bridges' second line and Ramirez, after the camera pullback below.
    {"DREAMLND",0x4F0C6B5A6B9B4C00ull,0,
        {{4,"BRIDGES_BLUSL0_13",Kind::Goal},{5,"RAMIREZ_BLUSL0_48",Kind::Voice}}},
    // Respect the mite spawn, room destruction, laser path events and
    // scientist encounter. Only the indicated wait may end early.
    {"SEARCH",0xAE5A8E9B91DAE000ull,0,
        {{13,"Mite camera",Kind::Delay,0,7.f,1.5f}},0xAE5A8B9BBCE60800ull},
    {"GETBIG",0xAE5A819BCCFABC00ull,0xAE5A895BDCFC7800ull,
        {{9,"Engine camera",Kind::Delay,0,3.f,1.f}},0xA91CAAD7CD2FF000ull},
    {"ILLUMIN",0xE0AAC55C2709E400ull,0xE0AAC51C26C9E000ull,
        {{0,"Laser camera",Kind::Delay,0,3.f,.5f}}},
    {"ONEOFTHM",0xCD58899A06B19C00ull,0x80CED51CC9905000ull,
        {{8,"Scared scientist camera",Kind::Delay,0,3.f,0.f}},0xCD58805A1118D800ull},
};

// All helpers that read game state run inside Update's SEH.
inline bool PullbackDone(const uint8_t* image,rescue::Lookup find)
{
    // A51.exe 4716E3..F1 branches to 471747 when a forward ONCE
    // tracker reaches total time. Both paths are three seconds long.
    if (!Match(image,0x470E8F,"\xC7\x06\xF0\x2D\x71\x00") ||
        !Match(image,0x4715C6,"\x8B\x86\xD0\x00\x00\x00\x89\x86\xCC\x00\x00\x00\x8B\x8E\xC0\x00\x00\x00") ||
        !Match(image,0x4716E8,"\x8B\x86\xC8\x00\x00\x00\x83\xE8\x00\x74\x54") ||
        !Match(image,0x471747,"\xF3\x0F\x11\x86\xD0\x00\x00\x00")) return false;
    constexpr uint64_t trackers[]={0x4F0C665C27F49000ull,0x4F0C665C27FC9400ull};
    constexpr uint64_t paths[]={0x4F0C665C27F2D800ull,0x4F0C665C27FA6C00ull};
    for (int i=0;i<2;++i) {
        const auto t=find(trackers[i]);
        if (!t || Read<unsigned>(t,0)!=0x712DF0 || Read<uint64_t>(t,8)!=trackers[i] ||
            Read<uint64_t>(t,0xC0)!=paths[i] || Read<unsigned>(t,0xC8) ||
            Read<float>(t,0xD0)!=3.f) return false;
    }
    return true;
}

inline bool ClosingAction(const uint8_t* image,const Scene& s,const Step& step,
                          uintptr_t trigger,rescue::Lookup find)
{
    if (step.fade) {
        // Screen fade Execute, same layout as CAVES #521.
        const auto fade=rescue::Action(trigger,s.trigger,step.index+1,0x72E63C);
        return fade && Match(image,0x72E668,"\xE0\x5A\x5A\x00") &&
            Match(image,0x5A5AE0,"\x8B\x41\x28\x8B\x51\x20\x50\x52\x8A\x51\x27") &&
            Read<float>(fade,0x20)==step.fade && Read<unsigned>(fade,0x24)==0xFF000000 &&
            !Read<unsigned>(fade,0x28);
    }
    // ONEOFTHM #554 action 9 activates #574. Retail type 2: Execute
    // selects static (+40 == 0) GUID +38 and tests operation +20.
    constexpr uint64_t end=0x80CED7DC7F87BC00ull;
    const auto next=rescue::Action(trigger,s.trigger,step.index+1,0x72E02C);
    const auto target=find(end);
    return next && target && Match(image,0x72E058,"\xF0\x2D\x5A\x00") &&
        Match(image,0x5A2DF3,"\x8B\x47\x40\x83\xE8\x00\x74\x27") &&
        Match(image,0x5A2E22,"\x8B\x4F\x38\x8B\x47\x3C") &&
        Match(image,0x5A2E45,"\x8B\x7F\x20\x83\xEF\x00\x74\x3F") &&
        !Read<unsigned>(next,0x20) && !Read<unsigned>(next,0x40) && Read<uint64_t>(next,0x38)==end &&
        Read<unsigned>(target,0)==0x710778 && Read<uint64_t>(target,8)==end && !Read<unsigned>(target,0x320);
}

inline Line Delay(const uint8_t* image,const Scene& s,const Step& step,
                  uintptr_t trigger,rescue::Lookup find,bool finish)
{
    // A51.exe 5A98D0 adds dt to elapsed (+24), compares to duration
    // (+20) and resets elapsed. Let the next tick consume the wait.
    const auto wait=rescue::Timer(trigger,s.trigger,step.index,step.duration);
    if (!wait || !Match(image,0x72F108,"\xD0\x98\x5A\x00") ||
        !Match(image,0x5A98D0,"\xF3\x0F\x10\x44\x24\x04\xF3\x0F\x58\x41\x24\x0F\x2F\x41\x20") ||
        !Match(image,0x5A98DF,"\xF3\x0F\x11\x41\x24\x76\x10\x0F\x57\xC0\xF3\x0F\x11\x41\x24") ||
        !ClosingAction(image,s,step,trigger,find)) return Line::Mismatch;
    const float elapsed=Read<float>(wait,0x24);
    if (!(elapsed>0.f && elapsed<step.duration)) return Line::Inactive;
    if (!finish) return Line::Ready;
    *reinterpret_cast<float*>(wait+0x24)=step.duration+.01f;
    return Line::Stopped;
}

inline Line Dialogue(const uint8_t* image,const Scene& s,const Step& step,uintptr_t trigger,
                     burial::Resolve resolve,burial::Stop stop,unsigned& voice)
{
    const auto line=rescue::Action(trigger,s.trigger,step.index,0x72EA44);
    if (!line || !burial::VoiceLayout(image) ||
        !Match(image,0x591E68,"\x8B\x51\x10\x8B\x49\x14") ||
        !Match(image,0x562B9C,"\x8B\x46\x6C\x85\xC0\x75\x7F\x8B\x46\x40") ||
        Read<unsigned>(line,0x38)!=(step.actor ? 0u : 1u) ||
        (step.actor && Read<uint64_t>(line,0x30)!=step.actor) ||
        Read<unsigned>(line,0x6C)!=(step.kind==Kind::Goal ? 1u : 0u)) return Line::Mismatch;
    if (!burial::Waiting(line)) return Line::Inactive;
    const auto actor=resolve(line+0x20);
    if (!actor || !(Read<uint8_t>(actor,0xE8C)&2)) return Line::Inactive;
    if ((step.actor && Read<uint64_t>(actor,8)!=step.actor) ||
        _strnicmp(reinterpret_cast<const char*>(actor+0xCD8),step.name,std::strlen(step.name)+1))
        return Line::Mismatch;
    if (step.kind==Kind::Voice) {
        // Interrupt AI off: 562BB2 copies the owning trigger to +1150.
        // On voice completion 55E83B resolves it and 55E878 calls
        // ReleaseBlocking. Never clear the trigger or touch an AI goal.
        if (!Match(image,0x562BB2,"\x8B\x4E\x08\x89\x8D\x50\x11\x00\x00\x8B\x56\x0C\x89\x95\x54\x11\x00\x00") ||
            !Match(image,0x55E7F8,"\x8B\xB3\x30\x04\x00\x00\x8B\xC6\xE8\xAB\x56\x0D\x00") ||
            !Match(image,0x55E83B,"\x8B\x8B\x50\x11\x00\x00\x8B\x83\x54\x11\x00\x00") ||
            !Match(image,0x55E878,"\xE8\x33\xA5\xEF\xFF") ||
            Read<uint64_t>(actor,0x1150)!=s.trigger) return Line::Mismatch;
    } else if (!burial::GoalLayout(image) || Read<unsigned>(actor,0x1028)!=12)
        return Line::Mismatch;
    const unsigned live=Read<unsigned>(actor,0x430);
    if (!live) return Line::Inactive;
    if (!stop) { voice=live; return Line::Ready; }
    if (voice!=live || !stop(live)) return Line::Mismatch;
    if (step.kind==Kind::Goal)
        *reinterpret_cast<uint8_t*>(actor+0x103C)|=0x0C; // same voice-end cleanup as Edgar
    return Line::Stopped;
}

struct State {
    const Scene* scene=nullptr;
    uintptr_t trigger=0;
    unsigned step=0, voice=0;
    DWORD stoppedAt=0;
    bool continuing=false;
};

// A single hold may finish subsequent blocking lines on this very same
// one-shot trigger. Never follow a different object, a rewind or a load.
inline Line Update(State& state,const uint8_t* image,uint64_t camera,rescue::Lookup find,
                   burial::Resolve resolve,burial::Stop stop,DWORD now,bool finish)
{
    __try {
        // GUID lookup entry and call site, including ECX=8D68E0.
        if (!image || !Match(image,0x4013F0,"\x8B\x44\x24\x04\x56\x8B\xF1\x33\xC9") ||
            !Match(image,0x55E855,"\xB9\xE0\x68\x8D\x00\xE8\x91\x2B\xEA\xFF"))
            return Line::Mismatch;
        const bool follow=state.continuing;
        if (follow && (finish || now-state.stoppedAt>2500)) {
            state={};
            return Line::Inactive;
        }
        for (const Scene& s:scenes) {
            if (camera!=s.camera || ((finish || follow) && state.scene!=&s)) continue;
            const auto t=find(s.trigger);
            if (!t || ((finish || follow) && t!=state.trigger)) continue;
            if (!burial::TriggerLayout(image)) return Line::Mismatch;
            if (!rescue::Active(t,s.trigger) || Read<unsigned>(t,0x320)!=1) continue;
            const unsigned index=Read<unsigned>(t,0x334);
            if ((s.prerequisite && find(s.prerequisite)) ||
                (s.trigger==0x4F0C6B5A6B9B4C00ull && !PullbackDone(image,find))) continue;
            unsigned i=0;
            if (follow) {
                i=state.step+1;
                if (index<s.steps[state.step].index || i>=3 || !s.steps[i].name ||
                    index>s.steps[i].index) break;
                if (index<s.steps[i].index) return Line::Inactive;
            } else {
                while (i<3 && s.steps[i].name && s.steps[i].index!=index) ++i;
                if (i>=3 || !s.steps[i].name || (finish && i!=state.step)) continue;
            }
            const Step& step=s.steps[i];
            unsigned voice=finish ? state.voice : 0;
            Line result=step.kind==Kind::Delay ? Delay(image,s,step,t,find,finish) :
                Dialogue(image,s,step,t,resolve,finish ? stop : nullptr,voice);
            if (result==Line::Inactive && follow) return result; // next voice warming up
            if (result==Line::Ready && follow) {
                if (voice==state.voice) return Line::Mismatch;
                result=Dialogue(image,s,step,t,resolve,stop,voice);
            }
            state={&s,t,i,voice,now,result==Line::Stopped && i+1<3 && s.steps[i+1].name};
            return result;
        }
        state={};
        return Line::Inactive;
    } __except(EXCEPTION_EXECUTE_HANDLER) { state={}; return Line::Mismatch; }
}
} // namespace vr::script
