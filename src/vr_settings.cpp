// The VR SETTINGS screen, opened from the main menu's VR SETTINGS button (vr_menu.cpp).
// User, Dec 18: comfort and display settings in one place, plus a CONTROLS tab with a
// diagram of the Quest controllers. User, Dec 21: COMFORT, DISPLAY, WEAPONS and CONTROLS
// tabs, smooth letters, a see-through panel. The mod draws it over the menu image and
// takes the menu controls while it is open, so the game sees none:
//   pointer + trigger: everything          stick up/down: move between rows
//   stick left/right: change the row's value (not sliders)
//   A: switch / step / open the list       B: close the list, then the screen
//   sliders (user, Dec 18): A or the trigger selects one; then the stick moves it
//   (up/right more, down/left less) until A, the trigger or B lets go.
//   The pointer changes the selection only when it moves onto another row.
// Each change applies at once (GetConfig() is read live) and is saved to vr_mod.ini.
#include "vr_settings.hpp"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include "comfort.hpp"
#include "config.hpp"
#include "gamestate.hpp"
#include "log.hpp"
#include "mirror_window.hpp"
#include "smooth_text.hpp"
#include "vr_menu.hpp"
#include "xr_session.hpp"

namespace vr::vr_settings {
namespace {
// ---------------------------------------------------------------------------
// The settings
// ---------------------------------------------------------------------------
enum class Kind { Toggle, Check, Segment, Radio, Choice, Slider, Dropdown };
struct Item {
    const char* label;
    Kind kind;
    int count;
    int  (*get)();
    void (*set)(int);
    const char* (*text)(int);
    bool (*off)();
};

Config& C() { return MutableConfig(); }
void Save(const wchar_t* key, float value) { SaveConfigValue(key, value); }
int Nearest(const float* values, int n, float v)
{
    int best = 0;
    for (int i = 1; i < n; ++i)
        if (std::fabs(values[i] - v) < std::fabs(values[best] - v)) best = i;
    return best;
}

constexpr float kSnap[] = { 15.f, 30.f, 45.f, 90.f };
constexpr float kTurnSpeed[] = { 90.f, 120.f, 150.f, 180.f, 240.f, 300.f };
constexpr float kDepth[] = { 0.f, 0.5f, 1.f, 1.5f };
constexpr float kRes[] = { 0.5f, 0.75f, 1.f, 1.25f, 1.5f, 1.75f, 2.f };
constexpr float kHudFeet[] = { 3.f, 4.f, 5.f, 6.f, 8.f, 10.f, 12.f, 15.f };
constexpr int kHudSizes = 8;    // 30% .. 100% in 10% steps (100% = largest that fits the view)
float HudFeet() { return C().hudDistance / 0.3048f; }
float g_resScale = 1.f;
bool  g_resChanged = false;
bool  g_viewChanged = false;    // DESKTOP VIEW waits for a restart

const char* OnOff(int i) { return i ? "ON" : "OFF"; }

// v0.1.77 (user: change each gun's pitch angle individually). One row picks the
// gun, the next sets its pitch, -60 to +30 degrees in 5 degree steps.
int g_pitchGun = 0;
constexpr int kPitchSteps = 19;   // -60 .. +30
int PitchStep(float deg) { const int i = static_cast<int>(std::lround(deg / 5.f)) + 12; return i < 0 ? 0 : i > kPitchSteps - 1 ? kPitchSteps - 1 : i; }
bool Never() { return false; }

const Item kItems[] = {
    // Left column: turning and movement
    { "TURNING", Kind::Segment, 2,
      [] { return C().snapTurnDegrees > 0.f ? 1 : 0; },
      [](int i) { C().snapTurnDegrees = i ? C().snapAngle : 0.f; Save(L"SnapTurn", C().snapTurnDegrees); },
      [](int i) { return i ? "SNAP" : "SMOOTH"; }, Never },
    { "SNAP ANGLE", Kind::Choice, 4,
      [] { return Nearest(kSnap, 4, C().snapAngle); },
      [](int i) { C().snapAngle = kSnap[i]; Save(L"SnapAngle", kSnap[i]);
                  if (C().snapTurnDegrees > 0.f) { C().snapTurnDegrees = kSnap[i]; Save(L"SnapTurn", kSnap[i]); } },
      [](int i) { static const char* t[] = { "15", "30", "45", "90" }; return t[i]; },
      [] { return C().snapTurnDegrees <= 0.f; } },
    { "SMOOTH TURN SPEED", Kind::Slider, 6,
      [] { return Nearest(kTurnSpeed, 6, C().smoothTurnSpeed); },
      [](int i) { C().smoothTurnSpeed = kTurnSpeed[i]; Save(L"SmoothTurnSpeed", kTurnSpeed[i]); },
      [](int i) { static const char* t[] = { "90", "120", "150", "180", "240", "300" }; return t[i]; },
      [] { return C().snapTurnDegrees > 0.f; } },
    { "MOVEMENT", Kind::Dropdown, 2,
      [] { return C().handMovement ? 1 : 0; },
      [](int i) { C().handMovement = i != 0; Save(L"HandMovement", float(i)); },
      [](int i) { return i ? "HAND-BASED" : "HEAD-BASED"; }, Never },
    { "PLAYER SPEED", Kind::Slider, 5,
      [] { return C().playerSpeed - 1; },
      [](int i) { C().playerSpeed = i + 1; Save(L"PlayerSpeed", float(i + 1)); },
      [](int i) { static const char* t[] = { "1", "2", "3", "4", "5" }; return t[i]; }, Never },
    { "VIGNETTE", Kind::Toggle, 2,
      [] { return C().vignette ? 1 : 0; },
      [](int i) { C().vignette = i != 0; Save(L"Vignette", float(i)); }, OnOff, Never },
    { "PLAY STYLE", Kind::Radio, 2,
      [] { return C().seated ? 0 : 1; },
      [](int i) { C().seated = i == 0; Save(L"Seated", i == 0 ? 1.f : 0.f);
                  xr::LockEyeHeight(i == 0 ? "for seated play" : "for standing play"); },
      [](int i) { return i ? "STANDING" : "SEATED"; }, Never },
    { "CUTSCENE 3D", Kind::Choice, 4,
      [] { return Nearest(kDepth, 4, C().cutsceneDepth); },
      [](int i) { C().cutsceneDepth = kDepth[i]; Save(L"CutsceneDepth", kDepth[i]); },
      [](int i) { static const char* t[] = { "OFF", "LOW", "NORMAL", "HIGH" }; return t[i]; }, Never },
    { "PITCH: WEAPON", Kind::Choice, kPitchGuns,
      [] { return g_pitchGun; },
      [](int i) { g_pitchGun = i; },
      [](int i) { return kPitchGunLabels[i]; }, Never },
    { "WEAPON PITCH", Kind::Slider, kPitchSteps,
      [] { return PitchStep(C().weaponPitch[g_pitchGun]); },
      [](int i) { C().weaponPitch[g_pitchGun] = (i - 12) * 5.f; SaveWeaponPitch(g_pitchGun); },
      [](int i) { static char t[8]; sprintf_s(t, i > 12 ? "+%d" : "%d", (i - 12) * 5); return static_cast<const char*>(t); },
      Never },
    // Right column: display and weapons
    { "RESOLUTION SCALE", Kind::Slider, 7,
      [] { return Nearest(kRes, 7, g_resScale); },
      [](int i) { if (comfort::WriteResolutionScale(kRes[i])) { g_resScale = kRes[i]; g_resChanged = true; } },
      [](int i) { static const char* t[] = { "0.50", "0.75", "1.00", "1.25", "1.50", "1.75", "2.00" }; return t[i]; },
      Never },
    { "SHOW HUD", Kind::Toggle, 2,
      [] { return C().showHud ? 1 : 0; },
      [](int i) { C().showHud = i != 0; Save(L"ShowHud", float(i)); }, OnOff, Never },
    { "HUD POSITION", Kind::Segment, 2,
      [] { return C().hudPosition; },
      [](int i) { C().hudPosition = i; Save(L"HudPosition", float(i)); },
      [](int i) { return i ? "WRIST" : "IN FRONT"; }, Never },
    { "HUD DISTANCE", Kind::Slider, 8,
      [] { return Nearest(kHudFeet, 8, HudFeet()); },
      [](int i) { C().hudDistance = kHudFeet[i] * 0.3048f; Save(L"HudDistance", C().hudDistance); },
      [](int i) { static const char* t[] = { "3 FT", "4 FT", "5 FT", "6 FT", "8 FT", "10 FT", "12 FT", "15 FT" }; return t[i]; },
      [] { return C().hudPosition == 1; } },
    { "HUD SIZE", Kind::Slider, kHudSizes,
      [] { const int i = static_cast<int>(std::lround(C().hudSize * 10.f)) - 3; return i < 0 ? 0 : i > kHudSizes - 1 ? kHudSizes - 1 : i; },
      [](int i) { C().hudSize = (i + 3) * 0.1f; Save(L"HudZoom", C().hudSize); },
      [](int i) { static char t[8]; sprintf_s(t, "%d%%", (i + 3) * 10); return static_cast<const char*>(t); }, Never },
    { "SHOW CROSSHAIRS", Kind::Toggle, 2,
      [] { return C().gunCrosshair ? 1 : 0; },
      [](int i) { C().gunCrosshair = i != 0; Save(L"GunCrosshair", float(i)); }, OnOff, Never },
    { "CROSSHAIR STYLE", Kind::Dropdown, 3,
      [] { return C().crosshairStyle; },
      [](int i) { C().crosshairStyle = i; Save(L"CrosshairStyle", float(i)); },
      [](int i) { static const char* t[] = { "DEFAULT", "THIN +", "RED DOT LASER" }; return t[i]; },
      [] { return !C().gunCrosshair; } },
    { "SNIPER SCOPE", Kind::Toggle, 2,
      [] { return C().vrScope ? 1 : 0; },
      [](int i) { C().vrScope = i != 0; Save(L"VRScope", float(i)); }, OnOff, Never },
    { "SMG SCOPE", Kind::Toggle, 2,
      [] { return C().smgScope ? 1 : 0; },
      [](int i) { C().smgScope = i != 0; Save(L"SMGScope", float(i)); }, OnOff, Never },
    { "DISABLE WAYPOINTS", Kind::Check, 2,
      [] { return C().showWaypoints ? 0 : 1; },
      [](int i) { C().showWaypoints = i == 0; Save(L"DisableWaypoints", float(i)); }, OnOff, Never },
    // User, Dec 25: the monitor's picture. Only the desktop; the headset image is the same.
    { "DESKTOP VIEW", Kind::Segment, 2,
      [] { return C().mirrorWindow == 1 ? 0 : 1; },
      [](int i) { C().mirrorWindow = i + 1; Save(L"MirrorWindow", float(i + 1)); g_viewChanged = !mirror_window::Refresh(); },
      [](int i) { return i ? "FULL SCREEN" : "WINDOW"; }, Never },
    // v0.1.77: the all-guns GUN PITCH row gave way to the per-gun rows (GunPitch in
    // vr_mod.ini still adds to every gun).
};
constexpr int kItemCount = sizeof(kItems) / sizeof(kItems[0]);   // MENU DISTANCE removed (user, Dec 18); MenuDistance in vr_mod.ini still works

// Four short tabs (user, Dec 21). Rows are kItems numbers, top to bottom.
enum Tab { kComfort, kDisplay, kWeapons, kControls, kTabCount };
constexpr const char* kTabNames[kTabCount] = { "COMFORT", "DISPLAY", "WEAPONS", "CONTROLS" };
constexpr int kMaxRows = 8;
constexpr int kTabRows[kTabCount] = { 7, 8, 6, 0 };
constexpr int kTabItems[kTabCount][kMaxRows] = {
    { 0, 1, 2, 3, 4, 5, 6, -1 },
    { 10, 20, 11, 12, 13, 14, 7, 19 },
    { 8, 9, 15, 16, 17, 18, -1, -1 },
    { -1, -1, -1, -1, -1, -1, -1, -1 },
};
int RowOf(int item)
{
    for (const auto& tab : kTabItems)
        for (int row = 0; row < kMaxRows; ++row)
            if (tab[row] == item) return row;
    return 0;
}
int TabOf(int item)
{
    for (int tab = 0; tab < kTabCount; ++tab)
        for (int row = 0; row < kTabRows[tab]; ++row)
            if (kTabItems[tab][row] == item) return tab;
    return 0;
}

// ---------------------------------------------------------------------------
// Layout (fractions of the menu image; the numbers are for 1920x1080)
// ---------------------------------------------------------------------------
struct Rect { float l, t, r, b; bool In(float u, float v) const { return u >= l && u < r && v >= t && v < b; } };
constexpr Rect At(float x, float y, float w, float h) { return { x / 1920.f, y / 1080.f, (x + w) / 1920.f, (y + h) / 1080.f }; }
constexpr Rect kPanel = At(150, 54, 1620, 972);
constexpr Rect kTabs[kTabCount] = { At(210, 172, 360, 64), At(590, 172, 360, 64), At(970, 172, 360, 64), At(1350, 172, 360, 64) };
constexpr float kContentT = 276.f / 1080.f, kContentB = 906.f / 1080.f;
constexpr Rect kDone = At(800, 922, 320, 66);   // as far from the bottom edge as the title is from the top
// Seven rows of 90 fill the content area; a tab with more has them closer together.
float RowPitch(int item) { return (std::min)(90.f, 630.f / (std::max)(1, kTabRows[TabOf(item)])); }
float RowTop(int item) { return 276.f + RowPitch(item) * RowOf(item); }
Rect RowRect(int item) { return At(210, RowTop(item), 1500, RowPitch(item)); }
Rect Widget(int item) { return At(1010, RowTop(item) + (RowPitch(item) - 58) / 2, 680, 58); }
Rect DropItem(int item, int option)
{
    const Rect w = Widget(item);
    const float h = w.b - w.t;
    return { w.l, w.b + option * h, w.r, w.b + (option + 1) * h };
}
// Slider track inside the widget: the value text sits at its right.
Rect Track(int item) { return At(1030, RowTop(item) + (RowPitch(item) - 58) / 2, 490, 58); }

// ---------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------
std::atomic<bool> g_open{ false };
std::atomic<bool> g_openRequest{ false };
int  g_tab = 0;                 // Tab
int  g_focus = 0;               // 0 tabs, 1..rows the tab's rows, rows+1 DONE
int  g_dropOpen = -1, g_dropFocus = 0;
int  g_dragItem = -1;
bool g_swallow = false;
bool g_prevClick = true, g_prevConfirm = true, g_prevBack = true;
int  g_stickDir = -1;
DWORD g_stickNext = 0;
int  g_editItem = -1;           // the slider being moved with the stick
int  g_lastHover = -2;          // what the pointer was over last frame

int DoneFocus() { return kTabRows[g_tab] + 1; }
int ItemAt(int focus) { return focus >= 1 && focus <= kTabRows[g_tab] ? kTabItems[g_tab][focus - 1] : -1; }

void Changed(int item, int value)
{
    const Item& it = kItems[item];
    if (it.off() || value < 0 || value >= it.count || value == it.get()) return;
    it.set(value);
    vr_menu::PlayMenuSound("Select_Norm");
    xr::PulseClick();
    VR_LOG_INFO("VR settings: %s = %s (saved).", it.label, it.text(value));
}

void Step(int item, int step)
{
    const Item& it = kItems[item];
    const int v = it.get() + step;
    if (it.kind == Kind::Slider || it.kind == Kind::Choice)
        Changed(item, (std::max)(0, (std::min)(it.count - 1, v)));
    else
        Changed(item, (v + it.count) % it.count);
}

void Close()
{
    g_open = false;
    g_swallow = true;
    g_dropOpen = g_dragItem = -1;
    vr_menu::PlayMenuSound("Select_Norm");
    VR_LOG_INFO("VR settings: closed.");
}

void SetTab(int tab)
{
    if (tab == g_tab) return;
    g_tab = tab;
    g_focus = 0;                 // the tabs have different numbers of rows
    g_dropOpen = -1;
    vr_menu::PlayMenuSound("Cusor_Norm");
}

void Focus(int f)
{
    if (f == g_focus) return;
    g_focus = f;
    vr_menu::PlayMenuSound("Cusor_Norm");
}

// A trigger press (or a drag) at u on an item's widget.
void PointerAct(int item, float u, bool fresh)
{
    const Item& it = kItems[item];
    if (it.off()) return;
    const Rect w = Widget(item);
    const float mid = 0.5f * (w.l + w.r);
    switch (it.kind) {
    case Kind::Slider:
        if (fresh) { g_editItem = item; vr_menu::PlayMenuSound("Cusor_Norm"); }
        break;
    case Kind::Segment: case Kind::Radio:
        if (fresh) Changed(item, u < mid ? 0 : 1);
        break;
    case Kind::Choice:
        if (fresh) Step(item, u < mid ? -1 : 1);
        break;
    case Kind::Dropdown:
        if (fresh) { g_dropOpen = item; g_dropFocus = it.get(); vr_menu::PlayMenuSound("Cusor_Norm"); }
        break;
    default:   // toggle, checkbox
        if (fresh) Changed(item, it.get() ? 0 : 1);
        break;
    }
}
}

void Open() { g_openRequest = true; }
bool IsOpen() { return g_open.load() || g_openRequest.load(); }

void HandleInput(xr::ControllerInput& c, bool polled)
{
    if (g_openRequest.exchange(false)) {
        g_open = true;
        g_tab = 0;
        g_focus = 1;
        g_dropOpen = g_dragItem = -1;
        g_prevClick = g_prevConfirm = g_prevBack = true;   // the press that opened it isn't a press here
        g_stickDir = -1;
        g_editItem = -1;
        g_lastHover = -2;
        g_resScale = comfort::ReadResolutionScale();
        // v0.1.77: the per-gun pitch rows start on the gun in hand.
        const int held = gamestate::Valid() ? PitchGunIndex(gamestate::CurrentWeaponType()) : -1;
        if (held >= 0) g_pitchGun = held;
        VR_LOG_INFO("VR settings: opened.");
    }
    if (g_open && !xr::IsMenuMode()) {
        g_open = false;
        g_swallow = true;
    }
    if (g_open && polled) {
        const DWORD now = GetTickCount();
        const bool clickEdge = c.click && !g_prevClick;
        const bool confirmEdge = c.confirm && !g_prevConfirm;
        const bool backEdge = (c.back || c.pause) && !g_prevBack;
        g_prevClick = c.click;
        g_prevConfirm = c.confirm;
        g_prevBack = c.back || c.pause;
        if (!c.click) g_dragItem = -1;

        int dir = -1;   // 0 up, 1 down, 2 left, 3 right; one tap, then repeats while held
        const float ax = std::fabs(c.stickX), ay = std::fabs(c.stickY);
        const float threshold = g_stickDir >= 0 ? 0.4f : 0.6f;
        if (ay >= ax && ay > threshold) dir = c.stickY > 0.f ? 0 : 1;
        else if (ax > ay && ax > threshold) dir = c.stickX > 0.f ? 3 : 2;
        bool tap = false;
        if (dir != g_stickDir) { g_stickDir = dir; tap = dir >= 0; g_stickNext = now + 400; }
        else if (dir >= 0 && static_cast<LONG>(now - g_stickNext) >= 0) { tap = true; g_stickNext = now + 150; }

        const bool on = c.pointerOnScreen;
        const float u = c.u, v = c.v;

        if (g_dropOpen >= 0) {
            // The open list owns the controls until something is picked or it closes.
            const Item& it = kItems[g_dropOpen];
            int hover = -1;
            for (int o = 0; on && o < it.count; ++o)
                if (DropItem(g_dropOpen, o).In(u, v)) hover = o;
            if (hover >= 0 && hover != g_dropFocus) { g_dropFocus = hover; vr_menu::PlayMenuSound("Cusor_Norm"); }
            if (tap && (dir == 0 || dir == 1)) {
                g_dropFocus = (g_dropFocus + (dir == 0 ? -1 : 1) + it.count) % it.count;
                vr_menu::PlayMenuSound("Cusor_Norm");
            }
            if (backEdge || (clickEdge && hover < 0)) g_dropOpen = -1;
            else if (confirmEdge || (clickEdge && hover >= 0)) {
                const int item = g_dropOpen;
                g_dropOpen = -1;
                Changed(item, g_dropFocus);
            }
        } else if (g_editItem >= 0) {
            // A selected slider owns the stick until A, the trigger or B lets it go.
            if (g_tab == kControls || kItems[g_editItem].off() || confirmEdge || clickEdge || backEdge) {
                g_editItem = -1;
                vr_menu::PlayMenuSound("Cusor_Norm");
            } else if (tap) {
                Step(g_editItem, dir == 0 || dir == 3 ? 1 : -1);
            }
        } else {
            // Pointer: the highlight follows it only when it moves onto another row, so it
            // doesn't fight the stick. A row is entered 20% inside its edge, so a pointer
            // resting on a border doesn't flicker between two rows.
            int hover = -2;
            if (on) {
                for (int t = 0; t < kTabCount; ++t) if (kTabs[t].In(u, v)) { hover = 0; if (clickEdge) SetTab(t); }
                if (kDone.In(u, v)) hover = DoneFocus();
                for (int i = 0; i < kTabRows[g_tab]; ++i) {
                    const Rect r = RowRect(ItemAt(i + 1));
                    if (!r.In(u, v)) continue;
                    const float edge = (r.b - r.t) * 0.2f;
                    const Rect inner{ r.l, r.t + edge, r.r, r.b - edge };
                    hover = (inner.In(u, v) || g_lastHover < 1 || g_lastHover > kTabRows[g_tab]) ? i + 1 : g_lastHover;
                }
            }
            if (hover >= 0 && hover != g_lastHover) Focus(hover);
            g_lastHover = hover;
            const int pointed = ItemAt(hover);
            const bool onItem = pointed >= 0;
            if (g_dragItem >= 0 && c.click && on)
                PointerAct(g_dragItem, u, false);
            else if (clickEdge && hover == DoneFocus())
                Close();
            else if (clickEdge && onItem && Widget(pointed).In(u, v))
                PointerAct(pointed, u, true);
            else if (clickEdge && onItem && kItems[pointed].kind == Kind::Slider)
                PointerAct(pointed, u, true);                     // on the label: selects the slider
            else if (clickEdge && onItem && kItems[pointed].kind != Kind::Segment && kItems[pointed].kind != Kind::Radio &&
                     kItems[pointed].kind != Kind::Choice)
                PointerAct(pointed, Widget(pointed).r, true);   // on the label: switches / opens the list

            if (!g_open) {}
            else if (backEdge) Close();
            else {
                if (tap && (dir == 0 || dir == 1))
                    Focus((g_focus + (dir == 0 ? -1 : 1) + DoneFocus() + 1) % (DoneFocus() + 1));
                else if (tap) {
                    const int step = dir == 3 ? 1 : -1;
                    if (g_focus == 0) SetTab((g_tab + step + kTabCount) % kTabCount);
                    else if (ItemAt(g_focus) >= 0 && kItems[ItemAt(g_focus)].kind != Kind::Slider)
                        Step(ItemAt(g_focus), step);
                }
                if (confirmEdge) {
                    if (g_focus == 0) SetTab((g_tab + 1) % kTabCount);
                    else if (g_focus == DoneFocus()) Close();
                    else if (ItemAt(g_focus) >= 0) {
                        const int item = ItemAt(g_focus);
                        if (kItems[item].kind == Kind::Dropdown && !kItems[item].off()) {
                            g_dropOpen = item; g_dropFocus = kItems[item].get();
                            vr_menu::PlayMenuSound("Cusor_Norm");
                        } else if (kItems[item].kind == Kind::Slider) {
                            if (!kItems[item].off()) { g_editItem = item; vr_menu::PlayMenuSound("Cusor_Norm"); }
                        } else Step(item, 1);
                    }
                }
            }
        }
    }

    if (g_open || g_swallow) {
        if (!g_open && !c.click && !c.confirm && !c.back && !c.pause &&
            std::fabs(c.stickX) < 0.3f && std::fabs(c.stickY) < 0.3f)
            g_swallow = false;
        c.click = c.confirm = c.back = c.pause = false;
        c.stickX = c.stickY = 0.f;
        c.pointerOnScreen = false;
    }
}

// ---------------------------------------------------------------------------
// Drawing straight into the BGRx menu image, in the colours of menu_style.cpp.
// ---------------------------------------------------------------------------
namespace {
struct Image {
    uint8_t* bits; int pitch, width, height;
    float U() const { return (std::min)(width / 1920.f, height / 1080.f); }   // one unit of the 1920x1080 layout
};
struct Rgb { int r, g, b; };
constexpr Rgb kWhite{ 255, 255, 255 }, kText{ 236, 250, 243 }, kSoft{ 190, 220, 206 }, kOff{ 122, 146, 135 },
              kAccent{ 96, 220, 160 }, kSelected{ 24, 128, 86 }, kStrip{ 150, 255, 205 }, kLow{ 10, 44, 32 };

void Blend(Image& im, int x0, int y0, int x1, int y1, Rgb c, int alpha)
{
    x0 = (std::max)(x0, 0); y0 = (std::max)(y0, 0);
    x1 = (std::min)(x1, im.width); y1 = (std::min)(y1, im.height);
    for (int y = y0; y < y1; ++y) {
        uint8_t* p = im.bits + static_cast<size_t>(y) * im.pitch + static_cast<size_t>(x0) * 4;
        for (int x = x0; x < x1; ++x, p += 4) {
            p[0] = static_cast<uint8_t>((p[0] * (255 - alpha) + c.b * alpha) / 255);
            p[1] = static_cast<uint8_t>((p[1] * (255 - alpha) + c.g * alpha) / 255);
            p[2] = static_cast<uint8_t>((p[2] * (255 - alpha) + c.r * alpha) / 255);
        }
    }
}

// One row from x0 to x1 with soft ends.
void Span(Image& im, float x0, float x1, int y, Rgb c, int alpha)
{
    if (x1 <= x0) return;
    const int a = static_cast<int>(std::floor(x0)), b = static_cast<int>(std::floor(x1));
    if (a == b) { Blend(im, a, y, a + 1, y + 1, c, static_cast<int>(alpha * (x1 - x0))); return; }
    Blend(im, a, y, a + 1, y + 1, c, static_cast<int>(alpha * (a + 1 - x0)));
    Blend(im, a + 1, y, b, y + 1, c, alpha);
    Blend(im, b, y, b + 1, y + 1, c, static_cast<int>(alpha * (x1 - b)));
}

// An ellipse, filled (inner 0) or as a ring between `inner` (fraction of the radii) and the edge.
void Ellipse(Image& im, float cx, float cy, float rx, float ry, Rgb c, int alpha, float inner = 0.f)
{
    for (int y = static_cast<int>(cy - ry); y <= static_cast<int>(cy + ry); ++y) {
        if (y < 0 || y >= im.height) continue;
        const float dy = (y + 0.5f - cy) / ry;
        if (std::fabs(dy) > 1.f) continue;
        const float half = rx * std::sqrt(1.f - dy * dy);
        if (inner <= 0.f || std::fabs(dy) >= inner) {
            Span(im, cx - half, cx + half, y, c, alpha);
            continue;
        }
        const float hole = rx * inner * std::sqrt((std::max)(0.f, 1.f - (dy / inner) * (dy / inner)));
        Span(im, cx - half, cx - hole, y, c, alpha);
        Span(im, cx + hole, cx + half, y, c, alpha);
    }
}

// A convex polygon.
void Poly(Image& im, const float (*p)[2], int n, Rgb c, int alpha)
{
    float top = p[0][1], bottom = p[0][1];
    for (int i = 1; i < n; ++i) { top = (std::min)(top, p[i][1]); bottom = (std::max)(bottom, p[i][1]); }
    for (int y = static_cast<int>(top); y <= static_cast<int>(bottom); ++y) {
        const float sy = y + 0.5f;
        float lo = 1e9f, hi = -1e9f;
        for (int i = 0; i < n; ++i) {
            const float* a = p[i]; const float* b = p[(i + 1) % n];
            if ((a[1] <= sy && b[1] > sy) || (b[1] <= sy && a[1] > sy)) {
                const float x = a[0] + (sy - a[1]) / (b[1] - a[1]) * (b[0] - a[0]);
                lo = (std::min)(lo, x); hi = (std::max)(hi, x);
            }
        }
        if (hi > lo) Span(im, lo, hi, y, c, alpha);
    }
}

void Line(Image& im, float x0, float y0, float x1, float y1, float width, Rgb c)
{
    const float dx = x1 - x0, dy = y1 - y0, len = std::sqrt(dx * dx + dy * dy);
    if (len < 1.f) return;
    const float nx = -dy / len * width * 0.5f, ny = dx / len * width * 0.5f;
    const float quad[4][2] = { { x0 + nx, y0 + ny }, { x1 + nx, y1 + ny }, { x1 - nx, y1 - ny }, { x0 - nx, y0 - ny } };
    Poly(im, quad, 4, c, 255);
}

void Frame(Image& im, int l, int t, int r, int b, int edge, Rgb c, int alpha = 255)
{
    Blend(im, l, t, r, t + edge, c, alpha);
    Blend(im, l, b - edge, r, b, c, alpha);
    Blend(im, l, t + edge, l + edge, b - edge, c, alpha);
    Blend(im, r - edge, t + edge, r, b - edge, c, alpha);
}

// ---- Text: `size` is the font size in layout units, `cy` the middle of the capitals. ----
smooth_text::Face& FaceFor(const Image& im, float size)
{
    static std::map<int, std::unique_ptr<smooth_text::Face>> faces;   // by capital height in pixels
    const int cap = (std::max)(5, static_cast<int>(std::lround(size * 0.7f * im.U())));
    auto& face = faces[cap];
    if (!face) face = std::make_unique<smooth_text::Face>(static_cast<float>(cap));
    return *face;
}
int TextWidth(const Image& im, const char* s, float size)
{
    smooth_text::Face& face = FaceFor(im, size);
    float w = 0.f;
    for (; *s; ++s) w += face.Get(static_cast<wchar_t>(static_cast<unsigned char>(*s))).advance;
    return static_cast<int>(std::ceil(w));
}
void Text(Image& im, const char* s, int x, int cy, float size, Rgb c)
{
    smooth_text::Face& face = FaceFor(im, size);
    const int base = cy + static_cast<int>(std::lround(face.Cap() * 0.5f));
    const int shadow = (std::max)(1, static_cast<int>(std::lround(2.f * im.U())));
    for (int pass = 0; pass < 2; ++pass) {
        float pen = static_cast<float>(x);
        const Rgb colour = pass ? c : Rgb{ 0, 8, 5 };
        const int off = pass ? 0 : shadow, strength = pass ? 255 : 170;
        for (const char* ch = s; *ch; ++ch) {
            const smooth_text::Glyph& g = face.Get(static_cast<wchar_t>(static_cast<unsigned char>(*ch)));
            const int gx = static_cast<int>(std::lround(pen)) + g.left + off, gy = base - g.top + off;
            pen += g.advance;
            for (int y = 0; y < g.h; ++y) {
                const int py = gy + y;
                if (py < 0 || py >= im.height) continue;
                uint8_t* row = im.bits + static_cast<size_t>(py) * im.pitch;
                for (int px = 0; px < g.w; ++px) {
                    const int a = g.a[static_cast<size_t>(y) * g.w + px] * strength / 255, tx = gx + px;
                    if (!a || tx < 0 || tx >= im.width) continue;
                    uint8_t* p = row + static_cast<size_t>(tx) * 4;
                    p[0] = static_cast<uint8_t>((p[0] * (255 - a) + colour.b * a) / 255);
                    p[1] = static_cast<uint8_t>((p[1] * (255 - a) + colour.g * a) / 255);
                    p[2] = static_cast<uint8_t>((p[2] * (255 - a) + colour.r * a) / 255);
                }
            }
        }
    }
}
void Centred(Image& im, const char* s, int cx, int cy, float size, Rgb c)
{
    Text(im, s, cx - TextWidth(im, s, size) / 2, cy, size, c);
}

struct Px {
    int l, t, r, b;
    int W() const { return r - l; } int H() const { return b - t; }
    int Cx() const { return (l + r) / 2; } int Cy() const { return (t + b) / 2; }
};
Px ToPx(const Image& im, const Rect& f)
{
    return { static_cast<int>(f.l * im.width), static_cast<int>(f.t * im.height),
             static_cast<int>(f.r * im.width), static_cast<int>(f.b * im.height) };
}

void Button(Image& im, Px p, const char* label, bool lit, bool selected, float size, int edge, bool off = false)
{
    Blend(im, p.l, p.t, p.r, p.b, selected ? kSelected : kLow, selected ? 205 : 150);
    Frame(im, p.l, p.t, p.r, p.b, lit ? edge * 2 : edge, lit ? kStrip : kAccent, lit ? 255 : selected ? 200 : 90);
    Centred(im, label, p.Cx(), p.Cy(), size, off ? kOff : selected || lit ? kWhite : kSoft);
}

void Chevron(Image& im, float cx, float cy, float h, bool right, Rgb c)
{
    const float d = (right ? 1.f : -1.f) * h * 0.28f, width = (std::max)(2.f, h * 0.17f);
    Line(im, cx - d, cy - h * 0.5f, cx + d, cy, width, c);
    Line(im, cx + d, cy, cx - d, cy + h * 0.5f, width, c);
}

void DrawWidget(Image& im, int item, int edge)
{
    const Item& it = kItems[item];
    const bool off = it.off();
    const int value = it.get();
    const Px w = ToPx(im, Widget(item));
    const float u = im.U();
    const Rgb text = off ? kOff : kText;
    switch (it.kind) {
    case Kind::Toggle: case Kind::Check: {
        // A switch: track with the knob on the right when on.
        const float th = 50.f * u, tw = 100.f * u, cy = static_cast<float>(w.Cy());
        const bool v = value != 0;
        const Rgb track = v ? kSelected : Rgb{ 38, 56, 48 };
        Ellipse(im, w.l + th / 2, cy, th / 2, th / 2, track, 255);
        Ellipse(im, w.l + tw - th / 2, cy, th / 2, th / 2, track, 255);
        Blend(im, static_cast<int>(w.l + th / 2), static_cast<int>(cy - th / 2), static_cast<int>(w.l + tw - th / 2),
              static_cast<int>(cy + th / 2), track, 255);
        Ellipse(im, v ? w.l + tw - th / 2 : w.l + th / 2, cy, th * 0.40f, th * 0.40f, v ? kWhite : Rgb{ 160, 180, 170 }, 255);
        Text(im, it.text(value), static_cast<int>(w.l + tw + 24 * u), w.Cy(), 32, text);
        break;
    }
    case Kind::Segment: case Kind::Radio: {
        const int gap = static_cast<int>(5 * u);
        for (int i = 0; i < 2; ++i) {
            const Px half{ i ? w.Cx() + gap : w.l, w.t, i ? w.r : w.Cx() - gap, w.b };
            Button(im, half, it.text(i), false, value == i, 29, edge, off);
        }
        break;
    }
    case Kind::Choice: {
        Blend(im, w.l, w.t, w.r, w.b, kLow, 150);
        Frame(im, w.l, w.t, w.r, w.b, edge, kAccent, off ? 50 : 90);
        Chevron(im, w.l + 34 * u, static_cast<float>(w.Cy()), 24 * u, false, off ? kOff : kAccent);
        Chevron(im, w.r - 34 * u, static_cast<float>(w.Cy()), 24 * u, true, off ? kOff : kAccent);
        Centred(im, off ? "-" : it.text(value), w.Cx(), w.Cy(), 30, text);
        break;
    }
    case Kind::Slider: {
        const Px t = ToPx(im, Track(item));
        const int bar = (std::max)(2, static_cast<int>(8 * u)), y = t.Cy();
        Blend(im, t.l, y - bar / 2, t.r, y + bar - bar / 2, off ? Rgb{ 38, 56, 48 } : Rgb{ 46, 84, 68 }, 255);
        const float f = it.count > 1 ? float(value) / (it.count - 1) : 0.f;
        const int kx = t.l + static_cast<int>(f * t.W());
        if (!off) Blend(im, t.l, y - bar / 2, kx, y + bar - bar / 2, kAccent, 255);
        Ellipse(im, float(kx), float(y), 17 * u, 17 * u, off ? kOff : kWhite, 255);
        if (g_editItem == item)   // selected: a bright frame; the stick moves it
            Frame(im, w.l - edge * 2, w.t, w.r, w.b, edge * 2, kStrip);
        Text(im, it.text(value), t.r + static_cast<int>(36 * u), w.Cy(), 32, text);
        break;
    }
    case Kind::Dropdown: {
        Blend(im, w.l, w.t, w.r, w.b, kLow, 150);
        Frame(im, w.l, w.t, w.r, w.b, edge, kAccent, off ? 50 : 90);
        Text(im, it.text(value), w.l + static_cast<int>(20 * u), w.Cy(), 30, text);
        const float ax = w.r - w.H() * 0.6f, ay = static_cast<float>(w.Cy()), s = static_cast<float>(w.H());
        const float tri[3][2] = { { ax - s * 0.20f, ay - s * 0.10f }, { ax + s * 0.20f, ay - s * 0.10f }, { ax, ay + s * 0.15f } };
        Poly(im, tri, 3, off ? kOff : kAccent, 255);
        break;
    }
    }
}

void DrawDropList(Image& im, int edge)
{
    if (g_dropOpen < 0) return;
    const Item& it = kItems[g_dropOpen];
    for (int o = 0; o < it.count; ++o) {
        const Px p = ToPx(im, DropItem(g_dropOpen, o));
        Blend(im, p.l, p.t, p.r, p.b, o == g_dropFocus ? kSelected : Rgb{ 6, 26, 19 }, 255);
        Frame(im, p.l, p.t, p.r, p.b, edge, o == g_dropFocus ? kStrip : kAccent, o == g_dropFocus ? 255 : 120);
        Text(im, it.text(o), p.l + static_cast<int>(20 * im.U()), p.Cy(), 30, o == it.get() ? kStrip : kText);
    }
}

// ---------------------------------------------------------------------------
// CONTROLS tab: both Quest controllers seen from the front, buttons labelled.
// ---------------------------------------------------------------------------
struct Callout { const char* name; const char* action; float px, py; };   // part position, controller units
// An action is one line, or two divided by "|".
void Lines(const char* action, char (&first)[64], const char*& second)
{
    strcpy_s(first, action);
    char* bar = std::strchr(first, '|');
    if (bar) *bar = 0;
    second = bar ? action + (bar - first) + 1 : "";
}
int ActionWidth(const Image& im, const char* action, float size)
{
    char first[64]; const char* second;
    Lines(action, first, second);
    return (std::max)(TextWidth(im, first, size), TextWidth(im, second, size));
}

void Controller(Image& im, float cx, float cy, float s, bool right, const Callout* calls, int n, float size, int edge)
{
    const float m = right ? -1.f : 1.f;   // mirror: the face buttons sit on the inner side
    const Rgb shell{ 42, 54, 49 }, face{ 62, 78, 71 };
    // Handle, then the face plate (no tracking ring: the ringless Quest 3 style, user Dec 18).
    const float handle[6][2] = { { cx - 0.42f * s, cy - 0.05f * s }, { cx + 0.42f * s, cy - 0.05f * s },
                                 { cx + 0.34f * s, cy + 1.20f * s }, { cx + 0.20f * s, cy + 1.55f * s },
                                 { cx - 0.20f * s, cy + 1.55f * s }, { cx - 0.34f * s, cy + 1.20f * s } };
    Poly(im, handle, 6, shell, 255);
    // Grip (inner side of the handle) and trigger (front, under the face).
    Ellipse(im, cx + m * 0.36f * s, cy + 0.70f * s, 0.12f * s, 0.38f * s, { 76, 96, 87 }, 255);
    Ellipse(im, cx, cy + 0.12f * s, 0.30f * s, 0.11f * s, { 84, 104, 95 }, 255);
    Ellipse(im, cx, cy - 0.45f * s, 0.78f * s, 0.55f * s, face, 255);
    Ellipse(im, cx, cy - 0.45f * s, 0.78f * s, 0.55f * s, kAccent, 120, 0.95f);
    // Callouts: a line from the part out to the side, the name above the action
    // (drawn before the buttons so the button letters stay on top).
    const float labelX = right ? cx + 1.32f * s : cx - 1.32f * s;
    const float nameSize = size * 1.2f;
    for (int i = 0; i < n; ++i) {
        const float px = cx + m * calls[i].px * s, py = cy + calls[i].py * s;
        const float ly = cy - 1.45f * s + i * (3.0f * s / (n > 1 ? n - 1 : 1));
        Line(im, px, py, labelX, ly, (std::max)(2.f, s * 0.012f), kAccent);
        Ellipse(im, labelX, ly, s * 0.03f, s * 0.03f, kStrip, 255);
        auto label = [&](const char* s, float textSize, float dy, Rgb c) {
            const int x = right ? static_cast<int>(labelX) + edge * 4 : static_cast<int>(labelX) - edge * 4 - TextWidth(im, s, textSize);
            Text(im, s, x, static_cast<int>(ly + dy * im.U()), textSize, c);
        };
        char first[64]; const char* second;
        Lines(calls[i].action, first, second);
        label(calls[i].name, nameSize, -nameSize * 0.62f, kStrip);
        label(first, size, size * 0.62f, kText);
        label(second, size, size * 1.62f, kText);
    }
    // Thumbstick (outer), two face buttons and the system button (inner).
    Ellipse(im, cx - m * 0.30f * s, cy - 0.55f * s, 0.21f * s, 0.21f * s, { 26, 36, 32 }, 255);
    Ellipse(im, cx - m * 0.30f * s, cy - 0.55f * s, 0.13f * s, 0.13f * s, { 54, 68, 62 }, 255);
    const char* upper = right ? "B" : "Y";
    const char* lower = right ? "A" : "X";
    const float bx[2] = { cx + m * 0.30f * s, cx + m * 0.16f * s }, by[2] = { cy - 0.70f * s, cy - 0.36f * s };
    for (int i = 0; i < 2; ++i) {
        Ellipse(im, bx[i], by[i], 0.12f * s, 0.12f * s, { 24, 34, 30 }, 255);
        Centred(im, i ? lower : upper, static_cast<int>(bx[i]), static_cast<int>(by[i]), 0.20f * s / im.U(), kText);
    }
    Ellipse(im, cx + m * 0.04f * s, cy - 0.10f * s, 0.06f * s, 0.06f * s, { 24, 34, 30 }, 255);
}

void DrawControls(Image& im, int edge)
{
    const Px c = ToPx(im, { kPanel.l, kContentT, kPanel.r, kContentB });
    const float s = c.H() * 0.22f;
    // SteamVR never passes the Menu button on: holding the thumbstick pauses there.
    const bool steam = xr::IsSteamVR();
    const Callout left[] = {
        { "Y", "HOLD: MUTANT ABILITY|TAP: EXIT MUTANT ABILITY", 0.30f, -0.70f },
        { "THUMBSTICK", steam ? "MOVE   HOLD IN: PAUSE|PRESS: FLASHLIGHT" : "MOVE|PRESS: FLASHLIGHT", -0.30f, -0.55f },
        { "X", "TAP: USE, PICK UP|HOLD: SCAN", 0.16f, -0.36f },
        { "MENU", steam ? "STEAMVR DASHBOARD" : "PAUSE", 0.04f, -0.10f },
        { "TRIGGER", "OFF-HAND GUN, RACK SLIDE|MUTANT: CONTAGION", 0.0f, 0.12f },
        { "GRIP", "GRENADE, SUPPORT HAND|MAGAZINE", 0.36f, 0.70f },
    };
    static const Callout right[] = {
        { "B", "EJECT MAGAZINE", 0.30f, -0.70f },
        { "THUMBSTICK", "TURN   PRESS: CROUCH|HOLD UP/DOWN: CYCLE WEAPONS", -0.30f, -0.55f },
        { "A", "JUMP", 0.16f, -0.36f },
        { "TRIGGER", "FIRE|MUTANT: PARASITES", 0.0f, 0.12f },
        { "GRIP", "HOLD: WEAPON WHEEL", 0.36f, 0.70f },
    };
    // User, Dec 20: descriptions ran past the panel's sides. Both controllers move in
    // together, just far enough for the longest one to end inside the frame, and the text
    // is the largest that leaves the face plates apart (0.84).
    float size = 22.f, room = 0.f;
    for (; ; size -= 1.f) {
        int widest = 0;
        for (const Callout& call : left) widest = (std::max)(widest, ActionWidth(im, call.action, size));
        for (const Callout& call : right) widest = (std::max)(widest, ActionWidth(im, call.action, size));
        room = c.W() * 0.5f - edge * 14 - (1.32f * s + edge * 4 + widest);
        if (room >= 0.84f * s || size <= 12.f) break;
    }
    const float apart = (std::max)(0.84f * s, (std::min)(im.width * 0.13f, room));
    const float lx = c.Cx() - apart, rx = c.Cx() + apart, cy = c.t + c.H() * 0.46f;
    const float u = im.U();
    Centred(im, "LEFT", static_cast<int>(lx), c.t + static_cast<int>(4 * u), 26, kAccent);
    Centred(im, "RIGHT", static_cast<int>(rx), c.t + static_cast<int>(4 * u), 26, kAccent);
    Controller(im, lx, cy, s, false, left, 6, size, edge);
    Controller(im, rx, cy, s, true, right, 5, size, edge);
    Centred(im, "CLICK BOTH JOYSTICKS TO CENTER SCREEN     SWING TO MELEE", c.Cx(), c.b - static_cast<int>(12 * u), 26, kText);
}
}

void Draw(uint8_t* bits, int pitch, int width, int height)
{
    if (!g_open || !bits || width < 64 || height < 64)
        return;
    Image im{ bits, pitch, width, height };
    const float u = im.U();
    const Px panel = ToPx(im, kPanel);
    const int edge = (std::max)(2, static_cast<int>(std::lround(2 * u)));

    // The same panel as the game's menus: 65% dark, faint lines drifting down, a thin edge.
    Blend(im, panel.l, panel.t, panel.r, panel.b, { 0, 8, 5 }, 166);
    const int step = (std::max)(4, static_cast<int>(18 * u)), bar = (std::max)(1, static_cast<int>(2 * u));
    const int drift = static_cast<int>(GetTickCount64() % 60000 * height / 60000);
    for (int y = panel.t + drift % step; y < panel.b; y += step)
        Blend(im, panel.l, y, panel.r, (std::min)(y + bar, panel.b), kAccent, 22);
    Frame(im, panel.l, panel.t, panel.r, panel.b, edge, kAccent, 150);

    Centred(im, "VR SETTINGS", panel.Cx(), static_cast<int>(109 / 1080.f * height), 46, kWhite);
    for (int t = 0; t < kTabCount; ++t)
        Button(im, ToPx(im, kTabs[t]), kTabNames[t], g_focus == 0 && g_tab == t, g_tab == t, 30, edge);
    const Px line = ToPx(im, At(210, 254, 1500, 0));
    Blend(im, line.l, line.t, line.r, line.t + (std::max)(1, edge / 2), kAccent, 90);

    for (int row = 0; row < kTabRows[g_tab]; ++row) {
        const int item = kTabItems[g_tab][row];
        const Item& it = kItems[item];
        const Px r = ToPx(im, RowRect(item));
        const bool focus = g_focus == row + 1;
        if (focus) {
            Blend(im, r.l, r.t + edge, r.r, r.b - edge, kSelected, 120);
            Blend(im, r.l, r.t + edge, r.l + edge * 3, r.b - edge, kStrip, 255);
        }
        Text(im, it.label, r.l + static_cast<int>(26 * u), r.Cy(), 34, it.off() ? kOff : focus ? kWhite : kText);
        DrawWidget(im, item, edge);
    }
    if (g_tab == kControls) DrawControls(im, edge);
    else if (g_resChanged || g_viewChanged) {
        const Px done = ToPx(im, kDone);
        Text(im, g_resChanged && g_viewChanged ? "RESTART THE GAME TO APPLY CHANGES" : g_resChanged ?
                 "RESOLUTION: RESTART THE GAME TO APPLY" : "DESKTOP VIEW: RESTART GAME TO APPLY", static_cast<int>(210.f / 1920.f * width), done.Cy(), 24, { 255, 220, 90 });
    }
    Button(im, ToPx(im, kDone), "DONE", g_focus == DoneFocus(), g_focus == DoneFocus(), 30, edge);
    DrawDropList(im, edge);
}

// Offline preview (tests): open on a tab with a dropdown optionally open.
void PreviewState(int tab, int focus, bool dropOpen)
{
    g_open = true;
    g_tab = tab;
    g_focus = focus;
    g_dropOpen = dropOpen ? ItemAt(focus) : -1;
    g_dropFocus = 1;
}
}
