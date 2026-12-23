// The narrated briefing is part of level_loader::InitSlideShow, before the
// player exists. Leave the loading dialog, thread and asset load in place.
#include "hangar_slides.hpp"
#include <windows.h>
#include "log.hpp"
#include <MinHook.h>
#include <cstdint>
#include <cstring>

namespace vr::hangar {
namespace {
// A51.exe 00612D22 copies the selected save to 008CD9C8 and 00612D32
// sets the index at +8. At 00403158 the restored-game flag at 008780A0
// selects a full asset load followed by Restore(008CD9C8) at 00403297.
// 00431D55..79 bounds-checks the index and selects +10h + index*1C0h.
// 00431FF0..FD uses that record's +10h/+14h GUID for the respawn trigger.
const BYTE* module=nullptr;
void* originalSlides=nullptr;
const void* setCount=nullptr;
const void* silentLoad=nullptr;
constexpr unsigned site=0x30139;

bool SlideLayout(const BYTE* base)
{
    __try {
        constexpr BYTE load[]={0x39,0x3d,0xa0,0x80,0x87,0,0xb9,0xb4,0xd9,0x8c,0,0x74,6,0x33,0xed,0x6a,1,0xeb,1,0x55,0xe8,0x6f,0xd5,2,0};
        constexpr BYTE restore[]={0xb8,0xc8,0xd9,0x8c,0,0xe8,0x7f,0xea,2,0};
        constexpr BYTE slot[]={0x8b,0x6f,8,0x85,0xed,0x0f,0x8c,0x2e,3,0,0,0x83,0xfd,6,0x0f,0x8d,0x25,3,0,0,
                               0x69,0xed,0xc0,1,0,0,0x8b,0x44,0x2f,0x10,0x85,0xc0,0x8d,0x6c,0x2f,0x10};
        constexpr BYTE guid[]={0x8b,0x45,0x14,0x8b,0x4d,0x10,0x50,0x51,0xb9,0xe0,0x68,0x8d,0,0xe8,0xee,0xf3,0xfc,0xff};
        // 004300C5 reads "descriptor" to ESP+88Ch with three pushes still
        // on the stack. At the count setup (00430139) it is at ESP+880h.
        constexpr BYTE name[]={0x8b,0,0x8d,0x8c,0x24,0x8c,8,0,0,0x51,0x50,0x8b,0xd6,0x52,0xe8,0xca,0xbf,0x21,0};
        constexpr BYTE count[]={0x8b,0x84,0x24,0xc0,1,0,0,0x8b,0xf8,0x8b,0xf3,0x89,0x7c,0x24,0x24,0xe8,0x5a,0x67,0x1a,0,0x33,0xdb,0x85,0xff};
        constexpr BYTE setter[]={0x33,0xc9,0x85,0xc0,0x89,0x86,0x44,1,0,0,0x7e,0x59};
        constexpr BYTE silent[]={0x33,0xc0,0x8b,0x4d,8,0x8b,0x5c,0x24,0x20,0x89,1,0x89,0x83,0x40,1,0,0,0x39,0x35,0xf4,0xed,0x80,0};
        constexpr BYTE finish[]={0x39,0xb3,0x44,1,0,0,0x0f,0x57,0xc0,0xc7,0x83,0x14,5,0,0,2,0,0,0,
                                 0xf3,0x0f,0x11,0x83,0x20,5,0,0,0x75,0x0a,0xc7,0x83,0x14,5,0,0,3,0,0,0};
        return base && !std::memcmp(base+0x3158,load,sizeof load) &&
            !std::memcmp(base+0x3297,restore,sizeof restore) &&
            !std::memcmp(base+0x31d55,slot,sizeof slot) && !std::memcmp(base+0x31ff0,guid,sizeof guid) &&
            !std::memcmp(base+0x300c3,name,sizeof name) && !std::memcmp(base+site-7,count,sizeof count) &&
            !std::memcmp(base+0x1d68a0,setter,sizeof setter) && base[0x1d6905]==0xc3 &&
            !std::memcmp(base+0x30535,silent,sizeof silent) && !std::memcmp(base+0x30605,finish,sizeof finish);
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

int __cdecl SkipBriefing(const char* descriptor,int count)
{
    __try {
        if (!module || !descriptor || count!=8) return 0;
        const bool hangar=!std::memcmp(descriptor,"Black2_05",10);
        // v0.9.69: CAVES Checkpoint 3 (#530 restore), now saved at the gate
        // controls. The player asked for no narrated briefing before it.
        const bool caves=!std::memcmp(descriptor,"EXCAVATION2",12);
        // beta v0.1.18 (user, Dec 18): HOTZONE's generator-room checkpoint
        // (the mod's restore F2A1958000040004, cmake/patch-hotzone.mjs) loads
        // without the "Blue1_1" slides and narration.
        const bool hotzone=!std::memcmp(descriptor,"Blue1_1",8);
        if (!hangar && !caves && !hotzone) return 0;
        const auto* manager=module+0x4cd9c8;
        const unsigned index=*reinterpret_cast<const unsigned*>(manager+8);
        if (!*reinterpret_cast<const int*>(module+0x4780a0) || index>=6) return 0;
        const auto* cp=manager+0x10+index*0x1c0;
        if (!*reinterpret_cast<const int*>(cp)) return 0;
        uint64_t id=0;
        std::memcpy(&id,cp+0x10,sizeof id);
        if (hotzone) {
            if (id!=0xf2a1958000040004ull) return 0;
            VR_LOG_INFO("HOTZONE: loading the generator-room checkpoint without the introductory slides or narration.");
            return 1;
        }
        if (caves) {
            if (id!=0xae5a81dc2503b000ull) return 0;
            VR_LOG_INFO("Caves: loading the gate checkpoint without the introductory slides or narration.");
            return 1;
        }
        if (id!=0xe0aac95ceb0bc000ull && id!=0xf2a1955600010001ull) return 0;
        VR_LOG_INFO("Hangar: loading %s with native scenery, no introductory slides or narration.",
                    id==0xf2a1955600010001ull ? "legacy TOPHAT" : "checkpoint 3");
        return 1;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        VR_LOG_WARN("Hangar: checkpoint could not be read. Leaving the briefing alone.");
        return 0;
    }
}

// EAX holds the slide count, EBX the dialog. Use the native zero-count
// setter (005D68A0, ESI/EAX), then the no-voice path (00430535, ESI=0).
// 00430605..2C selects STATE_LOADING for zero slides and closes the parser.
__declspec(naked) void SelectSlides()
{
    __asm {
        pushfd
        pushad
        lea ecx,[esp+8A4h] // 880h + flags + 8 registers
        push eax
        push ecx
        call SkipBriefing
        add esp,8
        test eax,eax
        jz normal
        popad
        popfd
        mov esi,ebx
        xor eax,eax
        call dword ptr [setCount]
        xor esi,esi
        jmp dword ptr [silentLoad]
    normal:
        popad
        popfd
        jmp dword ptr [originalSlides]
    }
}
}

void InstallSlideSkip()
{
    auto* base=reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    if (uintptr_t(base)!=0x400000 || !SlideLayout(base)) {
        VR_LOG_WARN("Hangar: loading screen code differs. Keeping the normal briefing.");
        return;
    }
    module=base;
    setCount=base+0x1d68a0;
    silentLoad=base+0x30535;
    if (MH_CreateHook(base+site,&SelectSlides,&originalSlides)==MH_OK && MH_EnableHook(base+site)==MH_OK)
        VR_LOG_INFO("Hangar: checked the loading screen and enabled the checkpoint briefing skip.");
    else VR_LOG_WARN("Hangar: could not enable the briefing skip. Keeping normal loading.");
}
}
