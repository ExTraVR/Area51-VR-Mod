// VR SETTINGS on the game's main menu (user, Dec 18): a real game button just above QUIT,
// with all eight buttons spaced evenly over the space the original seven used.
//
// Retail A51.exe (fixed base 00400000), checked byte for byte before anything changes:
//   0075F828  dialog_tem MainMenuDialog { "IDS_MAIN_MENU", 1, 9, count 9, controls 0075F5E8, 0 }
//   0075F5E8  9 control_tem of 64 bytes: CAMPAIGN 0, ONLINE 1, VIDEO 2, AUDIO 3, PROFILES 4,
//             CREDITS 5, QUIT 6 (buttons, y 60..300 step 40, h 40), texts 7 and 8.
//   005FDF80  dlg_main_menu::OnPadSelect(ui_win*)   thiscall, m_State +F4, m_CurrentControl +F8
//   005FE120  dlg_main_menu::OnUpdate(ui_win*, f32) thiscall; m_CurrHL +178; buttons +144..+164
//   005B7F60  string_mgr::operator()(table, id, log) thiscall on 0093D358
//   006335A0  audio_mgr::Play(descriptor, start)     thiscall on 00940C00
//   0080ED2C  g_UiMgr; its screen highlight is +298..+2C4 (written inline by OnUpdate)
//   ui_win: flags +24 (visible 1, highlight 0x400), vtable slot 5 = GetPosition -> irect*.
// Pause menu (dlg_pause_main, user Dec 18): dialog_tem 00761CB0 { "IDS_PAUSE_MENU", 1, 11, 6,
//   controls 00761B30 } = RESUME, QUIT, OPTIONS, AUDIO, VIDEO (y 60..220 step 40), nav text;
//   vtable 00736068: OnUpdate (slot 13) 006106C0, OnPadSelect (slot 27) 00610400 (m_State +F4,
//   RESUME +144). VR SETTINGS goes under VIDEO at y 260, same spacing.
// Button labels: ui_dialog::Create looks strings up inline (no call to 005B7F60), so the
// new button is labelled through its own ui_win::SetLabel(const xwchar*) (vtable slot 7).
// The mod gives the dialog its own control table (the retail one plus VR SETTINGS, id 9),
// shows the new button when the game shows the others, moves the highlight bar onto it,
// and handles its selection. Anything unexpected leaves the menu as the game made it.
#include "vr_menu.hpp"
#include "focus.hpp"
#include <windows.h>
#include <MinHook.h>
#include <cstdint>
#include <cstring>
#include "log.hpp"
#include "config.hpp"
#include "tutorial_text.hpp"
#include "vr_settings.hpp"

namespace vr::vr_menu {
namespace {
constexpr uintptr_t kDialog = 0x75F828;
constexpr uintptr_t kControls = 0x75F5E8;
constexpr uintptr_t kOnPadSelect = 0x5FDF80;
constexpr uintptr_t kOnUpdate = 0x5FE120;
constexpr uintptr_t kLookup = 0x5B7F60;
constexpr uintptr_t kPlay = 0x6335A0;
constexpr uintptr_t kAudioMgr = 0x940C00;
constexpr uintptr_t kUiMgrPtr = 0x80ED2C;
constexpr int kVrId = 9;
constexpr int kButtons = 7;          // retail buttons, ids 0..6
constexpr int kFirstY = 60, kLastBottom = 340;   // the retail column: 60 .. 300+40
constexpr uint32_t kVisible = 1, kHighlight = 0x400;
constexpr char kVrString[] = "IDS_MAIN_MENU_VR_SETTINGS";
constexpr wchar_t kVrLabel[] = L"VR SETTINGS";

struct ControlTem {            // retail ui_manager::control_tem (64 bytes)
    int32_t id; const char* string; const char* cls;
    int32_t x, y, w, h;
    int32_t navX, navY, navW, navH;
    uint32_t flags;
    int32_t extra[4];
};
static_assert(sizeof(ControlTem) == 64, "control_tem size");
struct DialogTem { const char* string; int32_t navW, navH, count; ControlTem* controls; int32_t focus; };

ControlTem g_controls[10] = {};
ControlTem g_pauseControls[7] = {};
constexpr uintptr_t kPauseDialog = 0x761CB0, kPauseControls = 0x761B30;
constexpr uintptr_t kPauseUpdate = 0x6106C0, kPauseSelect = 0x610400;
void* g_origPauseUpdate = nullptr;
void* g_origPauseSelect = nullptr;
bool g_pauseWasHighlighted = false;
bool Same(uintptr_t at, const BYTE* bytes, size_t n);
void* g_origUpdate = nullptr;
void* g_origSelect = nullptr;
void* g_origLookup = nullptr;
bool g_wasHighlighted = false;
bool g_installed = false;

uint32_t& Flags(void* win) { return *reinterpret_cast<uint32_t*>(static_cast<BYTE*>(win) + 0x24); }

void* FindChild(void* dialog, int id)
{
    auto* base = static_cast<BYTE*>(dialog);
    void** children = *reinterpret_cast<void***>(base + 0x10);
    const int count = *reinterpret_cast<int*>(base + 0x14);
    if (!children || count <= 0 || count > 64)
        return nullptr;
    for (int i = 0; i < count; ++i)
        if (children[i] && *reinterpret_cast<int*>(static_cast<BYTE*>(children[i]) + 0x28) == id)
            return children[i];
    return nullptr;
}

void Play(const char* sound)
{
    using PlayFn = int(__thiscall*)(void*, const char*, int);
    reinterpret_cast<PlayFn>(kPlay)(reinterpret_cast<void*>(kAudioMgr), sound, 1);
}

// What retail OnUpdate does inline for a highlighted button (g_UiMgr->SetScreenHighlight).
void HighlightBar(void* button)
{
    using GetPosFn = const int32_t*(__thiscall*)(void*);
    void** vtable = *reinterpret_cast<void***>(button);
    const int32_t* rect = reinterpret_cast<GetPosFn>(vtable[5])(button);   // l, t, r, b
    auto* ui = *reinterpret_cast<BYTE**>(kUiMgrPtr);
    if (!rect || !ui)
        return;
    auto field = [ui](int off) -> int32_t& { return *reinterpret_cast<int32_t*>(ui + off); };
    field(0x2B4) = field(0x298) + 0x16;
    field(0x2B8) = field(0x29C) + rect[1] - 0xC;
    field(0x2BC) = field(0x2A0) - 0x16;
    field(0x2C0) = field(0x29C) + rect[3] + 0xC;
    field(0x2C4) = 1;
}

// ui_win::SetLabel(const xwchar*) (slot 7; slot 8 is the xwstring& overload, as the main
// menu's nav text call at 005FDC2F shows). Set every update: a reopened menu can reuse the
// same address, so remembering the button isn't safe, and the copy is 11 characters.
void Label(void* button, int)
{
    using SetLabelFn = void(__thiscall*)(void*, const wchar_t*);
    reinterpret_cast<SetLabelFn>((*reinterpret_cast<void***>(button))[7])(button, kVrLabel);
}

// User, Dec 18 (constant beeping, cursor "stuck on CAMPAIGN"): pointing at VR SETTINGS left a
// game button (CAMPAIGN) highlighted too. Each frame retail OnUpdate saw CAMPAIGN lit, moved the
// glow there and played Cusor_Norm (m_CurrHL 7 -> 0), then this hook moved it back (0 -> 7).
// Before the game's update, only the button lit most recently keeps its highlight.
struct LitState { bool vr = false; uint32_t retail = 0; };
LitState g_mainLit, g_pauseLit;
void ResolveHighlight(void* dialog, int retailButtons, LitState& last)
{
    __try {
        void* vr = FindChild(dialog, kVrId);
        if (!vr) return;
        uint32_t mask = 0;
        void* buttons[8] = {};
        for (int i = 0; i < retailButtons && i < 8; ++i) {
            buttons[i] = FindChild(dialog, i);
            if (buttons[i] && (Flags(buttons[i]) & kHighlight)) mask |= 1u << i;
        }
        bool vrLit = (Flags(vr) & kHighlight) != 0;
        if (vrLit && mask) {
            if (last.vr && (mask & ~last.retail)) {   // a game button was just pointed at
                Flags(vr) &= ~kHighlight;
                vrLit = false;
            } else {                                   // VR SETTINGS was just pointed at
                for (int i = 0; i < retailButtons && i < 8; ++i)
                    if (mask & (1u << i)) Flags(buttons[i]) &= ~kHighlight;
                mask = 0;
            }
        }
        last.vr = vrLit;
        last.retail = mask;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void __fastcall OnUpdate(void* self, void*, void* win, float dt)
{
    ResolveHighlight(self, kButtons, g_mainLit);
    reinterpret_cast<void(__thiscall*)(void*, void*, float)>(g_origUpdate)(self, win, dt);
    __try {
        void* vr = FindChild(self, kVrId);
        void* campaign = *reinterpret_cast<void**>(static_cast<BYTE*>(self) + 0x144);
        if (!vr || !campaign)
            return;
        Label(vr, 0);
        // Shown and hidden with the game's own buttons (they appear once the screen has opened).
        Flags(vr) = (Flags(vr) & ~kVisible) | (Flags(campaign) & kVisible);
        const bool lit = (Flags(vr) & kHighlight) && (Flags(vr) & kVisible);
        if (lit) {
            HighlightBar(vr);
            *reinterpret_cast<int32_t*>(static_cast<BYTE*>(self) + 0x178) = kButtons;   // m_CurrHL
            if (!g_wasHighlighted)
                Play("Cusor_Norm");
        }
        g_wasHighlighted = lit;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void __fastcall OnPadSelect(void* self, void*, void* win)
{
    __try {
        auto* base = static_cast<BYTE*>(self);
        if (win && win == FindChild(self, kVrId) && *reinterpret_cast<int32_t*>(base + 0xF4) == 1) {
            Play("Select_Norm");
            vr_settings::Open();
            return;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    reinterpret_cast<void(__thiscall*)(void*, void*)>(g_origSelect)(self, win);
}

// Pause menu: the same, with RESUME (+144) as the button to follow.
void __fastcall PauseUpdate(void* self, void*, void* win, float dt)
{
    ResolveHighlight(self, 5, g_pauseLit);
    reinterpret_cast<void(__thiscall*)(void*, void*, float)>(g_origPauseUpdate)(self, win, dt);
    __try {
        void* vr = FindChild(self, kVrId);
        void* resume = *reinterpret_cast<void**>(static_cast<BYTE*>(self) + 0x144);
        if (!vr || !resume)
            return;
        Label(vr, 1);
        Flags(vr) = (Flags(vr) & ~kVisible) | (Flags(resume) & kVisible);
        const bool lit = (Flags(vr) & kHighlight) && (Flags(vr) & kVisible);
        if (lit) {
            HighlightBar(vr);
            if (!g_pauseWasHighlighted)
                Play("Cusor_Norm");
        }
        g_pauseWasHighlighted = lit;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void __fastcall PauseSelect(void* self, void*, void* win)
{
    __try {
        auto* base = static_cast<BYTE*>(self);
        if (win && win == FindChild(self, kVrId) && *reinterpret_cast<int32_t*>(base + 0xF4) == 1) {
            Play("Select_Norm");
            vr_settings::Open();
            return;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    reinterpret_cast<void(__thiscall*)(void*, void*)>(g_origPauseSelect)(self, win);
}

bool PauseLayout()
{
    __try {
        auto* dialog = reinterpret_cast<const DialogTem*>(kPauseDialog);
        if (dialog->navW != 1 || dialog->navH != 11 || dialog->count != 6 ||
            dialog->controls != reinterpret_cast<ControlTem*>(kPauseControls) ||
            std::strcmp(dialog->string, "IDS_PAUSE_MENU") != 0)
            return false;
        static const char* const names[] = { "IDS_PAUSE_MENU_RESUME", "IDS_PAUSE_MENU_QUIT", "IDS_PAUSE_MENU_OPTIONS",
                                             "IDS_MAIN_MENU_AUDIOSETTINGS", "IDS_MAIN_MENU_VIDEOSETTINGS" };
        auto* c = reinterpret_cast<const ControlTem*>(kPauseControls);
        for (int i = 0; i < 5; ++i)
            if (c[i].id != i || std::strcmp(c[i].string, names[i]) != 0 || std::strcmp(c[i].cls, "button") != 0 ||
                c[i].y != 60 + 40 * i || c[i].h != 40 || c[i].navY != i)
                return false;
        if (c[5].id != 5 || std::strcmp(c[5].cls, "text") != 0)
            return false;
        static const BYTE update[] = { 0x55,0x8B,0xEC,0x83,0xE4,0xF0,0x83,0xEC,0x14,0x53,0x56,0x8B,0x35,0x2C,0xED,0x80,0x00 };
        static const BYTE select[] = { 0x55,0x8B,0xEC,0x83,0xE4,0xF0,0x6A,0xFF,0x68,0xB3,0x13,0x6E,0x00 };
        static const BYTE state[]  = { 0x8B,0xF1,0x83,0xBE,0xF4,0x00,0x00,0x00,0x01 };   // 00610423
        return Same(kPauseUpdate, update, sizeof(update)) && Same(kPauseSelect, select, sizeof(select)) &&
               Same(0x610423, state, sizeof(state)) &&
               *reinterpret_cast<const uintptr_t*>(0x736068 + 13 * 4) == kPauseUpdate &&
               *reinterpret_cast<const uintptr_t*>(0x736068 + 27 * 4) == kPauseSelect;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void InstallPause()
{
    if (!PauseLayout()) {
        VR_LOG_WARN("VR menu: the pause menu isn't the retail A51.exe one. Leaving it as the game made it.");
        return;
    }
    std::memcpy(g_pauseControls, reinterpret_cast<const void*>(kPauseControls), 6 * sizeof(ControlTem));
    ControlTem vr = g_pauseControls[4];   // a copy of VIDEO SETTINGS, one row lower
    vr.id = kVrId;
    vr.string = kVrString;
    vr.y = 60 + 40 * 5;
    vr.navY = 5;
    g_pauseControls[6] = vr;
    if (MH_CreateHook(reinterpret_cast<void*>(kPauseUpdate), reinterpret_cast<void*>(&PauseUpdate), &g_origPauseUpdate) != MH_OK ||
        MH_CreateHook(reinterpret_cast<void*>(kPauseSelect), reinterpret_cast<void*>(&PauseSelect), &g_origPauseSelect) != MH_OK ||
        MH_EnableHook(reinterpret_cast<void*>(kPauseUpdate)) != MH_OK ||
        MH_EnableHook(reinterpret_cast<void*>(kPauseSelect)) != MH_OK) {
        MH_DisableHook(reinterpret_cast<void*>(kPauseUpdate));
        MH_DisableHook(reinterpret_cast<void*>(kPauseSelect));
        VR_LOG_WARN("VR menu: could not hook the pause menu. Leaving it as the game made it.");
        return;
    }
    auto* dialog = reinterpret_cast<DialogTem*>(kPauseDialog);
    DWORD old = 0;
    if (!VirtualProtect(dialog, sizeof(*dialog), PAGE_READWRITE, &old)) {
        MH_DisableHook(reinterpret_cast<void*>(kPauseUpdate));
        MH_DisableHook(reinterpret_cast<void*>(kPauseSelect));
        VR_LOG_WARN("VR menu: could not change the pause menu. Leaving it as the game made it.");
        return;
    }
    dialog->controls = g_pauseControls;
    dialog->count = 7;
    DWORD unused = 0;
    VirtualProtect(dialog, sizeof(*dialog), old, &unused);
    VR_LOG_INFO("VR menu: added VR SETTINGS to the pause menu, under VIDEO SETTINGS.");
}

const wchar_t* __fastcall Lookup(void* self, void*, const char* table, const char* id, int log)
{
    __try {
        if (id && std::strcmp(id, kVrString) == 0)
            return kVrLabel;
        // LASTSTND #48 shares this caption with the remote comm panel #680.
        if (table && id && _stricmp(table,"ENG_ALAMO")==0 && _stricmp(id,"ALAMO_FOCUS_COMM")==0 &&
            focus::HideGroomLakeConsoleLabel()) {
            static bool logged=false;
            if (!logged) VR_LOG_INFO("Focus: Groom Lake research console uses its ring without a text prompt.");
            logged=true;
            return L"";
        }
        // FLYNOBJS #162, the lift down to the first UFO. SIDETRCK and MUTATION
        // use the same "LIFT" caption, so blank it only beside this one.
        if (table && id && _stricmp(table,"ENG_02_Black_Datapad")==0 && _stricmp(id,"LIFT")==0 &&
            focus::HideHangarLiftLabel()) {
            static bool logged=false;
            if (!logged) VR_LOG_INFO("Focus: the first UFO hangar's lift shows no text prompt.");
            logged=true;
            return L"";
        }
        const auto& config=GetConfig();
        const auto* text=tutorial::Lookup(table,id,config.scannerOnArm,
                                          config.manualReload,config.slideRack,config.weaponWheel);
        if (text) {
            static bool logged=false;
            if (!logged) VR_LOG_INFO("Tutorial: using the VR controller instructions in campaign prompts.");
            logged=true;
            return text;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // Invalid or unexpected game string pointers use the original path.
    }
    return reinterpret_cast<const wchar_t*(__thiscall*)(void*, const char*, const char*, int)>(g_origLookup)(
        self, table, id, log);
}

bool Same(uintptr_t at, const BYTE* bytes, size_t n) { return std::memcmp(reinterpret_cast<const void*>(at), bytes, n) == 0; }

bool RetailLayout()
{
    __try {
        auto* dialog = reinterpret_cast<const DialogTem*>(kDialog);
        if (dialog->navW != 1 || dialog->navH != 9 || dialog->count != 9 ||
            dialog->controls != reinterpret_cast<ControlTem*>(kControls) ||
            std::strcmp(dialog->string, "IDS_MAIN_MENU") != 0)
            return false;
        static const char* const names[] = { "IDS_MAIN_MENU_CAMPAIGN", "IDS_MAIN_MENU_ONLINE",
            "IDS_MAIN_MENU_VIDEOSETTINGS", "IDS_MAIN_MENU_AUDIOSETTINGS", "IDS_MAIN_MENU_PROFILES",
            "IDS_EXTRAS_ITEM_CREDITS", "IDS_MAIN_MENU_QUIT" };
        auto* c = reinterpret_cast<const ControlTem*>(kControls);
        for (int i = 0; i < kButtons; ++i)
            if (c[i].id != i || std::strcmp(c[i].string, names[i]) != 0 || std::strcmp(c[i].cls, "button") != 0 ||
                c[i].y != 60 + 40 * i || c[i].h != 40 || c[i].navY != i)
                return false;
        if (c[7].id != 7 || c[8].id != 8 || std::strcmp(c[7].cls, "text") != 0 || std::strcmp(c[8].cls, "text") != 0)
            return false;
        // Starts of the hooked functions, and the calls the menu itself makes to the others.
        static const BYTE update[] = { 0x55,0x8B,0xEC,0x83,0xE4,0xF0,0x83,0xEC,0x24,0x53,0x56,0x8B,0x35,0x2C,0xED,0x80,0x00 };
        static const BYTE select[] = { 0x55,0x8B,0xEC,0x83,0xE4,0xF0,0x83,0xEC,0x1C,0x56,0x8B,0xF1,0x83,0xBE,0xF4,0x00,0x00,0x00,0x01 };
        static const BYTE lookup[] = { 0x53,0x55,0x56,0x57,0x8B,0x7C,0x24,0x14,0x68,0x94,0xC0,0x70,0x00 };
        static const BYTE lookupCall[] = { 0x68,0xC8,0x15,0x73,0x00,0x89,0x51,0x24,0x68,0x94,0xC0,0x70,0x00,
                                           0xB9,0x58,0xD3,0x93,0x00,0xE8,0x45,0xA3,0xFB,0xFF };   // 005FDC04
        static const BYTE playCall[] = { 0x6A,0x01,0x68,0x24,0xC6,0x70,0x00,0xB9,0x00,0x0C,0x94,0x00,0xE8,0x6D,0x55,0x03,0x00 }; // 005FE022
        static const BYTE highlight[] = { 0x8B,0x50,0x04,0x8B,0x8E,0x9C,0x02,0x00,0x00,0x8D,0x54,0x0A,0xF4,0x89,0x96,0xB8,0x02,0x00,0x00 }; // 005FE22C
        return Same(kOnUpdate, update, sizeof(update)) && Same(kOnPadSelect, select, sizeof(select)) &&
               Same(kLookup, lookup, sizeof(lookup)) && Same(0x5FDC04, lookupCall, sizeof(lookupCall)) &&
               Same(0x5FE022, playCall, sizeof(playCall)) && Same(0x5FE22C, highlight, sizeof(highlight)) &&
               std::strcmp(reinterpret_cast<const char*>(0x731554), "Cusor_Norm") == 0 &&
               std::strcmp(reinterpret_cast<const char*>(0x70C624), "Select_Norm") == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
}

void Install()
{
    static bool done = false;
    if (done)
        return;
    done = true;
    if (reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) != 0x400000 || !RetailLayout()) {
        VR_LOG_WARN("VR menu: the main menu isn't the retail A51.exe one. Leaving it as the game made it.");
        return;
    }
    // The retail table, then VR SETTINGS (a copy of QUIT's entry), all eight evenly spaced.
    std::memcpy(g_controls, reinterpret_cast<const void*>(kControls), 9 * sizeof(ControlTem));
    ControlTem vr = g_controls[6];
    vr.id = kVrId;
    vr.string = kVrString;
    vr.flags &= ~kVisible;           // appears with the others once the screen has opened
    g_controls[9] = vr;
    // User, Dec 18: VR SETTINGS sits just above QUIT. Rows: retail 0..5, VR 6, QUIT 7.
    constexpr int step = (kLastBottom - kFirstY) / (kButtons + 1);   // 35
    auto place = [](ControlTem& c, int row) { c.y = kFirstY + step * row; c.h = step; c.navY = row; };
    for (int i = 0; i < kButtons - 1; ++i)
        place(g_controls[i], i);
    place(g_controls[9], kButtons - 1);
    place(g_controls[6], kButtons);

    if (MH_CreateHook(reinterpret_cast<void*>(kLookup), reinterpret_cast<void*>(&Lookup), &g_origLookup) != MH_OK ||
        MH_CreateHook(reinterpret_cast<void*>(kOnUpdate), reinterpret_cast<void*>(&OnUpdate), &g_origUpdate) != MH_OK ||
        MH_CreateHook(reinterpret_cast<void*>(kOnPadSelect), reinterpret_cast<void*>(&OnPadSelect), &g_origSelect) != MH_OK) {
        VR_LOG_WARN("VR menu: could not hook the main menu. Leaving it as the game made it.");
        MH_RemoveHook(reinterpret_cast<void*>(kLookup));
        MH_RemoveHook(reinterpret_cast<void*>(kOnUpdate));
        MH_RemoveHook(reinterpret_cast<void*>(kOnPadSelect));
        return;
    }
    if (MH_EnableHook(reinterpret_cast<void*>(kLookup)) != MH_OK ||
        MH_EnableHook(reinterpret_cast<void*>(kOnUpdate)) != MH_OK ||
        MH_EnableHook(reinterpret_cast<void*>(kOnPadSelect)) != MH_OK) {
        VR_LOG_WARN("VR menu: could not enable the main menu hooks. Leaving it as the game made it.");
        MH_DisableHook(reinterpret_cast<void*>(kLookup));
        MH_DisableHook(reinterpret_cast<void*>(kOnUpdate));
        MH_DisableHook(reinterpret_cast<void*>(kOnPadSelect));
        return;
    }
    auto* dialog = reinterpret_cast<DialogTem*>(kDialog);
    DWORD old = 0;
    if (!VirtualProtect(dialog, sizeof(*dialog), PAGE_READWRITE, &old)) {
        VR_LOG_WARN("VR menu: could not give the main menu its new layout. Leaving it as the game made it.");
        MH_DisableHook(reinterpret_cast<void*>(kLookup));
        MH_DisableHook(reinterpret_cast<void*>(kOnUpdate));
        MH_DisableHook(reinterpret_cast<void*>(kOnPadSelect));
        return;
    }
    dialog->controls = g_controls;
    dialog->count = 10;
    DWORD unused = 0;
    VirtualProtect(dialog, sizeof(*dialog), old, &unused);
    g_installed = true;
    VR_LOG_INFO("VR menu: added VR SETTINGS above QUIT; the 8 main menu buttons are %d px apart (were 40).", step);
    InstallPause();
}

void PlayMenuSound(const char* descriptor)
{
    if (!g_installed || !descriptor)
        return;
    __try { Play(descriptor); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
}
