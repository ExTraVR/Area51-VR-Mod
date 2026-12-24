#include "input.hpp"
#include "spotlight.hpp"

#include "log.hpp"
#include "platforming.hpp"
#include "sound.hpp"
#include "config.hpp"
#include "comfort.hpp"
#include "focus.hpp"
#include "gamestate.hpp"
#include "grenade.hpp"
#include "melee_input.hpp"
#include "mission_focus.hpp"
#include "movies.hpp"
#include "muzzle.hpp"
#include "mutant_teleport.hpp"
#include "mutant_impact.hpp"
#include "mutant_vision.hpp"
#include "reload.hpp"
#include "rifle.hpp"
#include "shotgun.hpp"
#include "scanner.hpp"
#include "stereo.hpp"
#include "ui_cursor.hpp"
#include "wheel.hpp"
#include "xr_session.hpp"

#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>
#include <MinHook.h>

#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <vector>

namespace vr::input {
namespace {

// ---------------------------------------------------------------------------
// Virtual keys and mouse button
// ---------------------------------------------------------------------------
enum Key
{
    kUp, kDown, kLeft, kRight, kEnter, kEscape,
    // Gameplay (retail InputConfig.ini)
    kForward, kStrafeLeft, kBackward, kStrafeRight, kWalk, kJump, kCrouch, kReload, kUse,
    kMelee, kGrenade, kFlashlight, kMutation, kPrevWeapon, kNextWeapon, kScannerKey,
    kPistolKey, kSmpKey, kShotgunKey, kSniperKey, kBbgKey, kMesonKey,
    kKeyCount
};
constexpr BYTE kDik[kKeyCount] = {
    DIK_UP, DIK_DOWN, DIK_LEFT, DIK_RIGHT, DIK_RETURN, DIK_ESCAPE,
    DIK_W, DIK_A, DIK_S, DIK_D, DIK_LSHIFT, DIK_SPACE, DIK_LCONTROL, DIK_R, DIK_TAB,
    DIK_C, DIK_G, DIK_F, DIK_X, DIK_LBRACKET, DIK_RBRACKET, DIK_1,
    DIK_2, DIK_3, DIK_4, DIK_5, DIK_6, DIK_7,
};
const char* const kKeyName[kKeyCount] = {
    "Up", "Down", "Left", "Right", "Enter", "Escape",
    "W (forward)", "A (strafe left)", "S (back)", "D (strafe right)", "Shift (walk)", "Space (jump)",
    "Ctrl (crouch)", "R (reload)", "Tab (use)", "C (melee)", "G (grenade)", "F (flashlight)", "X (mutation)",
    "[ (previous weapon)", "] (next weapon)", "1 (scanner)",
    "2 (pistol)", "3 (SMP)", "4 (shotgun)", "5 (sniper rifle)", "6 (BBG)", "7 (meson cannon)",
};

// Private scanner return token. Both SMG choices use physical key 3.
constexpr int kReturnDualSmgs = kKeyCount, kReturnDualShotguns = kKeyCount+1;

bool HoldingPair()
{
    return gamestate::HoldsWeaponType("Dual SMP Rifles") || gamestate::HoldsWeaponType("Dual Shotguns");
}
// The game's own key for a weapon type (InputConfig.ini Switch_to_*), -1 if none.
int WeaponKey(const char* type)
{
    if (!type || !*type)
        return -1;
    if (std::strstr(type, "Eagle") || std::strstr(type, "Pistol"))
        return kPistolKey;
    if (!wheel::Unarmed() && std::strcmp(type, "Dual SMP Rifles") == 0)
        return kReturnDualSmgs;
    if (!wheel::Unarmed() && std::strcmp(type,"Dual Shotguns")==0)
        return kReturnDualShotguns;
    if (std::strstr(type, "SMP"))
        return kSmpKey;
    if (std::strstr(type, "Shotgun") || std::strstr(type, "SHT"))
        return kShotgunKey;
    if (std::strstr(type, "Sniper"))
        return kSniperKey;
    if (std::strstr(type, "BBG"))
        return kBbgKey;
    if (std::strstr(type, "Meson") || std::strstr(type, "MSN"))
        return kMesonKey;
    return -1;
}
// A manual cycle through the scanner continues in the same direction.
int g_lastCycleKey = -1;
DWORD g_lastCycleAt = 0, g_scannerIdleSince = 0;
// Movement keys are held for long stretches; don't log every press.
bool IsQuietKey(int k) { return k >= kForward && k <= kWalk; }

// The left controller is in or around the gun in the right hand (the pistol: a box
// around it in the right hand's frame, +X left, +Y up, +Z ahead).
bool LeftHandNearGun()
{
    if (!gamestate::HasWeapon() || gamestate::HoldsScanner() == 1)
        return false;
    D3DMATRIX left, right;
    if (!stereo::GetHandLocal(0, &left) || !stereo::GetHandLocal(1, &right))
        return false;
    const float d[3] = { left._41 - right._41, left._42 - right._42, left._43 - right._43 };
    float p[3];
    for (int i = 0; i < 3; ++i)
        p[i] = d[0] * right.m[i][0] + d[1] * right.m[i][1] + d[2] * right.m[i][2];
    return p[0] > -16.0f && p[0] < 22.0f && p[1] > -25.0f && p[1] < 20.0f && p[2] > -15.0f && p[2] < 35.0f;
}

constexpr DWORD kMinHoldMs     = 70;    // a press stays visible for a few game frames
constexpr DWORD kRepeatDelayMs = 450;   // thumbstick auto-repeat
constexpr DWORD kRepeatRateMs  = 160;

struct VirtualButton
{
    bool  want   = false;   // what the controller asks for this frame
    bool  down   = false;   // what the game sees
    DWORD downAt = 0;
};

std::mutex     g_mutex;
VirtualButton  g_keys[kKeyCount];
VirtualButton  g_mouseLeft;
VirtualButton  g_mouseRight;
VirtualButton  g_mouseMiddle;   // the game's second 'use' input (player::UseFocusObject)
bool           g_anyKeyDown = false;

// Mouse movement for head aim: added to the next mouse read, then cleared.
LONG g_pendingDx = 0, g_pendingDy = 0;
LONG g_deliveredDx = 0, g_deliveredDy = 0;   // since the last Update
LONG g_sentDx = 0, g_sentDy = 0;             // queued by the last Update

// Menu cursor driven by the laser pointer (where the game's cursor is, as far
// as the mouse movement we delivered tells)
constexpr LONG kCursorHome = 100000;
bool g_cursorActive = false;
bool g_wasMenu      = false;
bool g_cursorHoming = false;
bool g_wasTitle = false;   // the title screen ("press Enter") was up last frame
LONG g_cursorX = 0, g_cursorY = 0;
LONG g_cursorW = 0, g_cursorH = 0;

// Head aim. The game treats the mouse like a gamepad stick (PlayerInput.cpp):
// each frame  s = -counts / frameMs,  v = 1.3 s^3 - 0.4 s^2 + 0.1 s  (x profile
// sensitivity), and while |v| < 0.99 it turns at  v * 2.0 rad/s  (pitch is
// similar). So the mod picks a turn *rate* from the error, converts it to a
// stick value v, inverts the curve to get s, and sends s * frameMs counts.
// The rate per unit v (R) is learned from the game's actual response.
constexpr int   kAimWindow   = 30;      // frames summed for each estimate (immune to input lag)
constexpr float kDefaultRate = 2.0f;    // rad/s per unit stick value (the game's SlowYawMultiplier)
constexpr float kMinRate     = 0.3f;
constexpr float kMaxRate     = 12.0f;
constexpr float kMaxStick    = 0.9f;    // stay below the game's 0.99 "fast stick" mode (it accelerates)
constexpr float kAimTau      = 0.09f;   // seconds to close the error (still ~5x the 2-3 frames of input lag)
constexpr float kDeadband    = 0.004f;  // ~0.25 deg
struct AimAxis
{
    const char* name;
    float sign      = 0.0f;   // +1: positive v raises the angle; 0 = not initialised
    float rate      = kDefaultRate;
    bool  measured  = false;
    int   disagree  = 0;      // consecutive estimates with the opposite sign
    float remainder = 0.0f;
    bool  havePrev  = false;
    float prevAngle = 0.0f;
    float lastStick = 0.0f;   // v sent for the frame just finished
    unsigned long samples = 0, flips = 0;
    float drive[kAimWindow]  = {};   // v * dt
    float deltas[kAimWindow] = {};   // angle change
    int   cursor    = 0;
};
AimAxis g_yawAxis   = { "yaw" };
AimAxis g_pitchAxis = { "pitch" };
// Manned turrets (weapon TRA) turn slowly and lag behind their input, so
// the on-foot gains made the turret hunt back and forth around the head
// (v0.9.13 log: 31 deg error spikes, learned rate 3-4 rad/s). They get
// their own learned rate, a slower close and a wider deadband.
AimAxis g_turretYaw   = { "turret yaw" };
AimAxis g_turretPitch = { "turret pitch" };
constexpr float kTurretTau      = 0.30f;
constexpr float kTurretDeadband = 0.012f;   // ~0.7 deg
bool g_onTurret = false;
double  g_aimErrorSum = 0.0;
unsigned long g_aimErrorCount = 0;

LARGE_INTEGER g_lastUpdate = {};

// Gameplay stick state
wheel::StickCycle g_weaponStick;

// Manual-reload button layout
constexpr DWORD kHoldForMutationMs = 600;
bool  g_crouchToggled = false;
bool  g_prevRightClick = false;
bool  g_crouchClickPending = false;
DWORD g_crouchClickAt = 0;
DWORD g_lastGameplayAt = 0;
constexpr DWORD kCrouchBufferMs = 300;
bool  g_xHeld         = false;   // X: tap = use / grab, hold = scanner (quick reload with ScannerOnArm=0)
bool  g_xUsedMission  = false;   // a ready card or panel already used this press
bool  g_xReloaded     = false;   // this hold already reloaded
DWORD g_xDownAt       = 0;
constexpr DWORD kHoldForReloadMs = 500;
bool  g_useClick = false;   // also click the game's other use binding
bool  g_yHeld         = false;
DWORD g_yDownAt       = 0;
bool  g_yStartedMutant = false;
bool  g_yReturnHuman = false;
bool  g_yCommitted = false;
bool  g_yNeedsRelease = false;

bool g_scannerFrozeAim = false;
DWORD g_scanAimResumeAt = 0;
bool g_scanFire = false;

// Buffered (GetDeviceData) events waiting to be handed to the game
std::vector<DIDEVICEOBJECTDATA> g_keyboardEvents;
std::vector<DIDEVICEOBJECTDATA> g_mouseEvents;
DWORD g_sequence = 1;

HWND g_window = nullptr;

// Thumbstick navigation
int   g_stickDir      = -1;   // Key index or -1
DWORD g_stickNextTap  = 0;
bool  g_stickTap      = false;

// Statistics
unsigned long g_keyPresses = 0, g_clicks = 0, g_stateReads = 0, g_bufferedReads = 0, g_injectedEvents = 0;
bool g_loggedFirstInject = false;

void PushEvent(std::vector<DIDEVICEOBJECTDATA>& queue, DWORD offset, bool down)
{
    if (queue.size() > 64)
        queue.erase(queue.begin());   // the game isn't reading buffered data; don't grow forever
    DIDEVICEOBJECTDATA event = {};
    event.dwOfs       = offset;
    event.dwData      = down ? 0x80 : 0x00;
    event.dwTimeStamp = GetTickCount();
    event.dwSequence  = g_sequence++;
    queue.push_back(event);
}

// Queue the down event at the sampled trigger position, even for a tap
// shorter than one UI update. Only resume live motion for a drag after
// the game has received that position. The title uses the same path.
bool MenuPointer(const xr::ControllerInput& c, bool menuMode, bool polled,
                 bool title, int dir, DWORD now)
{
    static bool held=false, dragging=false, pending=false, stickOwns=false;
    static DWORD pressedAt=0;
    static float pressU=0,pressV=0,stickU=0,stickV=0;
    const bool changed=title!=g_wasTitle || menuMode!=g_wasMenu;
    if (changed || !menuMode || !polled || c.back || c.pause || c.confirm)
    {
        pending=dragging=stickOwns=false;
        g_cursorActive=false;
        ui_cursor::ClearLiveCursor();
    }
    if (!menuMode || !polled)
    {
        if (!menuMode) held=false;
        if (menuMode) g_pendingDx=g_pendingDy=0;
        return false;
    }
    const bool down=c.click && c.pointerOnScreen;
    const bool fresh=down && !held && !c.back && !c.pause && !c.confirm;
    held=down;
    if (!down) dragging=false;
    if (fresh) {
        pending=true;
        pressedAt=now;
        pressU=c.u;
        pressV=c.v;
    }
    if (pending && now-pressedAt>=250) {
        pending=false;
        VR_LOG_WARN("Menu cursor: tap expired before the pointer reached the control.");
    }
    if (title || down) stickOwns=false;
    else if (dir>=0) {
        stickOwns=true;
        stickU=c.u; stickV=c.v;
        pending=false;
    } else if (stickOwns && c.pointerOnScreen &&
               std::fabs(c.u-stickU)+std::fabs(c.v-stickV)>.025f) stickOwns=false;

    g_pendingDx=g_pendingDy=0;
    const float u=pending ? pressU : c.u, v=pending ? pressV : c.v;
    if (stickOwns || (!c.pointerOnScreen && !pending) ||
        !(u>=0.f && u<=1.f && v>=0.f && v<=1.f)) {
        pending=dragging=g_cursorActive=false;
        ui_cursor::ClearLiveCursor();
        return false;
    }
    const auto result=ui_cursor::AimLiveCursor(u,v,fresh);
    bool ready=result==ui_cursor::Result::Applied;
    if (result==ui_cursor::Result::Relative) {
        // Recover even on a menu that never calls the verified UI site.
        // CommonGetDeviceState advances our estimate only on a mouse read.
        unsigned w=0,h=0;
        xr::GetScreenSize(w,h);
        if (!w || !h || w>16384 || h>16384) {
            g_cursorActive=false;
            return false;
        }
        if (!g_cursorActive || g_cursorW!=LONG(w) || g_cursorH!=LONG(h)) {
            g_cursorW=LONG(w); g_cursorH=LONG(h);
            g_cursorActive=g_cursorHoming=true;
        }
        if (g_cursorHoming) g_pendingDx=g_pendingDy=-kCursorHome;
        else {
            g_pendingDx=LONG(u*float(w-1)+.5f)-g_cursorX;
            g_pendingDy=LONG(v*float(h-1)+.5f)-g_cursorY;
            ready=!g_pendingDx && !g_pendingDy;
        }
    } else g_cursorActive=false;

    if (!pending || !ready) return dragging;
    pending=false;
    dragging=down;
    VR_LOG_DEBUG("Menu cursor: %s tap at %.3f, %.3f via %s after %lu ms.",
                 title ? "title" : "menu",u,v,
                 result==ui_cursor::Result::Applied ? "active UI" : "relative mouse",now-pressedAt);
    return true;
}

// want -> down, keeping each press visible for at least kMinHoldMs.
// Returns true on a transition.
bool Apply(VirtualButton& button, DWORD now, bool& pressed)
{
    pressed = false;
    if (button.want && !button.down)
    {
        button.down   = true;
        button.downAt = now;
        pressed       = true;
        return true;
    }
    if (!button.want && button.down && now - button.downAt >= kMinHoldMs)
    {
        button.down = false;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// DirectInput hooks
// ---------------------------------------------------------------------------
using GetDeviceState_t = HRESULT(STDMETHODCALLTYPE*)(IUnknown*, DWORD, LPVOID);
using GetDeviceData_t  = HRESULT(STDMETHODCALLTYPE*)(IUnknown*, DWORD, LPDIDEVICEOBJECTDATA, LPDWORD, DWORD);

enum class DeviceKind { Unknown, Keyboard, Mouse, Other };

struct KnownDevice
{
    IUnknown*  device;
    DeviceKind kind;
};
KnownDevice g_devices[16] = {};
int         g_deviceCount = 0;

DeviceKind KindOf(IUnknown* device)
{
    for (int i = 0; i < g_deviceCount; ++i)
        if (g_devices[i].device == device)
            return g_devices[i].kind;

    DIDEVCAPS caps = {};
    caps.dwSize = sizeof(caps);
    DeviceKind kind = DeviceKind::Other;
    if (SUCCEEDED(reinterpret_cast<IDirectInputDevice8A*>(device)->GetCapabilities(&caps)))
    {
        const DWORD type = GET_DIDEVICE_TYPE(caps.dwDevType);
        kind = type == DI8DEVTYPE_KEYBOARD ? DeviceKind::Keyboard
             : type == DI8DEVTYPE_MOUSE    ? DeviceKind::Mouse
                                           : DeviceKind::Other;
    }
    if (g_deviceCount < static_cast<int>(ARRAYSIZE(g_devices)))
        g_devices[g_deviceCount++] = { device, kind };
    VR_LOG_INFO("DirectInput: the game reads a %s device (%p).",
                kind == DeviceKind::Keyboard ? "keyboard" : kind == DeviceKind::Mouse ? "mouse" : "other", device);
    return kind;
}

void NoteInjected()
{
    if (!g_loggedFirstInject)
    {
        g_loggedFirstInject = true;
        VR_LOG_INFO("DirectInput: first controller key/click delivered to the game.");
    }
}

HRESULT CommonGetDeviceState(GetDeviceState_t original, IUnknown* device, DWORD size, LPVOID data)
{
    HRESULT hr = original(device, size, data);
    if (!data)
        return hr;

    std::lock_guard<std::mutex> lock(g_mutex);
    ++g_stateReads;
    if (size == 256)   // keyboard: one byte per DIK code
    {
        if (!g_anyKeyDown)
            return hr;
        if (FAILED(hr))
        {
            std::memset(data, 0, size);   // not acquired (no focus): still deliver our keys
            hr = DI_OK;
        }
        for (int k = 0; k < kKeyCount; ++k)
            if (g_keys[k].down)
                static_cast<BYTE*>(data)[kDik[k]] = 0x80;
        NoteInjected();
    }
    else if (size == sizeof(DIMOUSESTATE) || size == sizeof(DIMOUSESTATE2))
    {
        if (!g_mouseLeft.down && !g_mouseRight.down && !g_mouseMiddle.down && g_pendingDx == 0 && g_pendingDy == 0)
            return hr;
        if (FAILED(hr))
        {
            std::memset(data, 0, size);
            hr = DI_OK;
        }
        DIMOUSESTATE* state = static_cast<DIMOUSESTATE*>(data);
        state->lX += g_pendingDx;
        state->lY += g_pendingDy;
        g_deliveredDx += g_pendingDx;
        g_deliveredDy += g_pendingDy;
        if (g_cursorActive)
        {
            if (g_cursorHoming && g_pendingDx <= -kCursorHome && g_pendingDy <= -kCursorHome)
            {
                g_cursorHoming = false;
                g_cursorX = g_cursorY = 0;
            }
            else if (!g_cursorHoming)
            {
                const LONG x = g_cursorX + g_pendingDx, y = g_cursorY + g_pendingDy;
                g_cursorX = x < 0 ? 0 : x >= g_cursorW ? g_cursorW - 1 : x;
                g_cursorY = y < 0 ? 0 : y >= g_cursorH ? g_cursorH - 1 : y;
            }
        }
        g_pendingDx = g_pendingDy = 0;
        if (g_mouseLeft.down)
            state->rgbButtons[0] |= 0x80;
        if (g_mouseRight.down)
            state->rgbButtons[1] |= 0x80;
        if (g_mouseMiddle.down)
            state->rgbButtons[2] |= 0x80;
        NoteInjected();
    }
    return hr;
}

HRESULT CommonGetDeviceData(GetDeviceData_t original, IUnknown* device, DWORD objectSize, LPDIDEVICEOBJECTDATA events,
                            LPDWORD inOut, DWORD flags)
{
    const DWORD capacity = inOut ? *inOut : 0;
    HRESULT hr = original(device, objectSize, events, inOut, flags);
    if (!events || !inOut || (flags & DIGDD_PEEK) || objectSize == 0)
        return hr;

    std::lock_guard<std::mutex> lock(g_mutex);
    ++g_bufferedReads;
    const DeviceKind kind = KindOf(device);
    std::vector<DIDEVICEOBJECTDATA>* queue = kind == DeviceKind::Keyboard ? &g_keyboardEvents
                                           : kind == DeviceKind::Mouse    ? &g_mouseEvents
                                                                          : nullptr;
    if (!queue || queue->empty())
        return hr;

    if (FAILED(hr))
    {
        *inOut = 0;   // not acquired: deliver only our events
        hr = DI_OK;
    }

    const size_t copySize = objectSize < sizeof(DIDEVICEOBJECTDATA) ? objectSize : sizeof(DIDEVICEOBJECTDATA);
    size_t taken = 0;
    while (*inOut < capacity && taken < queue->size())
    {
        BYTE* slot = reinterpret_cast<BYTE*>(events) + static_cast<size_t>(*inOut) * objectSize;
        std::memset(slot, 0, objectSize);
        std::memcpy(slot, &(*queue)[taken], copySize);
        ++*inOut;
        ++taken;
        ++g_injectedEvents;
    }
    queue->erase(queue->begin(), queue->begin() + static_cast<std::ptrdiff_t>(taken));
    if (taken)
        NoteInjected();
    return hr;
}

// One set of detours per distinct vtable implementation (ANSI and Unicode
// devices may use different functions).
template <int N>
struct Detours
{
    static GetDeviceState_t oState;
    static GetDeviceData_t  oData;
    static HRESULT STDMETHODCALLTYPE State(IUnknown* d, DWORD s, LPVOID p) { return CommonGetDeviceState(oState, d, s, p); }
    static HRESULT STDMETHODCALLTYPE Data(IUnknown* d, DWORD s, LPDIDEVICEOBJECTDATA e, LPDWORD n, DWORD f)
    {
        return CommonGetDeviceData(oData, d, s, e, n, f);
    }
};
template <int N> GetDeviceState_t Detours<N>::oState = nullptr;
template <int N> GetDeviceData_t  Detours<N>::oData  = nullptr;

void* g_hookedTargets[4] = {};
int   g_hookedCount      = 0;

bool AlreadyHooked(void* target)
{
    for (int i = 0; i < g_hookedCount; ++i)
        if (g_hookedTargets[i] == target)
            return true;
    return false;
}

template <typename T>
bool Hook(void* target, T detour, T* original, const char* name)
{
    if (AlreadyHooked(target))
        return true;
    MH_STATUS status = MH_CreateHook(target, reinterpret_cast<LPVOID>(detour), reinterpret_cast<LPVOID*>(original));
    if (status == MH_OK)
        status = MH_EnableHook(target);
    if (status != MH_OK)
    {
        VR_LOG_ERROR("DirectInput: could not hook %s @ %p: %s", name, target, MH_StatusToString(status));
        return false;
    }
    if (g_hookedCount < static_cast<int>(ARRAYSIZE(g_hookedTargets)))
        g_hookedTargets[g_hookedCount++] = target;
    VR_LOG_INFO("DirectInput: hooked %s @ %p", name, target);
    return true;
}

// IDirectInputDevice8 vtable: 9 = GetDeviceState, 10 = GetDeviceData
template <int N>
bool HookDevice(IUnknown* device, const char* label)
{
    void** vtable = *reinterpret_cast<void***>(device);
    char name[64];
    std::snprintf(name, sizeof(name), "%s::GetDeviceState", label);
    bool ok = Hook(vtable[9], &Detours<N>::State, &Detours<N>::oState, name);
    std::snprintf(name, sizeof(name), "%s::GetDeviceData", label);
    ok &= Hook(vtable[10], &Detours<N>::Data, &Detours<N>::oData, name);
    return ok;
}

void ClearWindow(AimAxis& axis)
{
    for (int i = 0; i < kAimWindow; ++i)
    {
        axis.drive[i]  = 0.0f;
        axis.deltas[i] = 0.0f;
    }
}

// The game's stick response curve and its inverse (monotonic: f' > 0 everywhere).
float StickCurve(float s)
{
    return ((1.3f * s - 0.4f) * s + 0.1f) * s;
}
float InverseStickCurve(float v)
{
    float lo = 0.0f, hi = 1.5f;
    for (int i = 0; i < 24; ++i)
    {
        const float mid = 0.5f * (lo + hi);
        (StickCurve(mid) < v ? lo : hi) = mid;
    }
    return 0.5f * (lo + hi);
}

// One head-aim axis, driven like a gamepad stick. Each frame:
//   1. learn: compare the game's angle change with the stick values sent
//      over the last kAimWindow frames (sums, so input lag can't fool it);
//   2. control: wanted rate = error / kAimTau  ->  stick v = rate / R
//      -> curve inverse s -> counts = -s * frameMs.
// No position memory: if the game ignores us (pitch limit, cutscene) nothing
// builds up, and the turn rate never exceeds R * kMaxStick.
LONG StepAimAxis(AimAxis& axis, float angle, float error, LONG sentCounts, LONG delivered, bool wrap,
                 float defaultSign, float dt, float frameMs, float tau = kAimTau, float deadband = kDeadband)
{
    if (axis.sign == 0.0f)
        axis.sign = defaultSign;

    if (axis.havePrev)
    {
        float delta = angle - axis.prevAngle;
        if (wrap)
        {
            const float pi = 3.14159265f;
            while (delta > pi)  delta -= 2.0f * pi;
            while (delta < -pi) delta += 2.0f * pi;
        }
        if (std::fabs(delta) > 0.26f)
        {
            ClearWindow(axis);   // > 15 deg in one frame: a cut or teleport, not us
        }
        else
        {
            // Only count stick values the game actually read.
            const bool applied = sentCounts == 0 || (delivered != 0 && (delivered > 0) == (sentCounts > 0));
            axis.drive[axis.cursor]  = applied ? axis.lastStick * dt : 0.0f;
            axis.deltas[axis.cursor] = delta;
            axis.cursor = (axis.cursor + 1) % kAimWindow;
        }

        float sumDrive = 0.0f, sumDelta = 0.0f;
        for (int i = 0; i < kAimWindow; ++i)
        {
            sumDrive += axis.drive[i];
            sumDelta += axis.deltas[i];
        }
        // Enough stick and enough movement to measure (> ~1 deg).
        if (std::fabs(sumDrive) > 0.02f && std::fabs(sumDelta) > 0.017f)
        {
            const float sample = sumDelta / sumDrive;   // signed rad/s per unit v
            const float size   = std::fabs(sample);
            if (size >= kMinRate && size <= kMaxRate)
            {
                ++axis.samples;
                if ((sample > 0.0f) == (axis.sign > 0.0f))
                {
                    axis.rate     = 0.95f * axis.rate + 0.05f * size;
                    axis.disagree = 0;
                    if (!axis.measured && axis.samples >= 30)
                    {
                        axis.measured = true;
                        VR_LOG_INFO("Head aim: game %s turns %.2f rad/s per unit stick.", axis.name, axis.rate);
                    }
                }
                else if (GetConfig().aimAutoFlip && ++axis.disagree >= 3 * kAimWindow)
                {
                    // Consistently the other way (e.g. inverted mouse Y): flip. Off by
                    // default (AimAutoFlip=0): a scripted camera turn reversed the controls.
                    axis.sign     = -axis.sign;
                    axis.disagree = 0;
                    ++axis.flips;
                    ClearWindow(axis);
                    VR_LOG_INFO("Head aim: game %s direction is reversed; flipped.", axis.name);
                }
            }
        }
    }
    axis.prevAngle = angle;
    axis.havePrev  = true;

    float stick = 0.0f;
    if (std::fabs(error) >= deadband)
    {
        stick = axis.sign * error / (tau * axis.rate);
        if (stick > kMaxStick)  stick = kMaxStick;
        if (stick < -kMaxStick) stick = -kMaxStick;
    }
    axis.lastStick = stick;
    if (stick == 0.0f)
    {
        axis.remainder = 0.0f;
        return 0;
    }

    // The game reads  s = -counts / frameMs.
    const float s      = InverseStickCurve(std::fabs(stick));
    const float wanted = (stick > 0.0f ? -s : s) * frameMs + axis.remainder;
    const LONG  counts = static_cast<LONG>(std::lround(wanted));
    axis.remainder = wanted - static_cast<float>(counts);
    if (axis.remainder > 1.0f || axis.remainder < -1.0f)
        axis.remainder = 0.0f;
    return counts;
}

void ResetAim()
{
    for (AimAxis* axis : { &g_yawAxis, &g_pitchAxis, &g_turretYaw, &g_turretPitch })
    {
        axis->havePrev  = false;
        axis->remainder = 0.0f;
        axis->lastStick = 0.0f;
        ClearWindow(*axis);
    }
    g_sentDx = g_sentDy = 0;
    g_pendingDx = g_pendingDy = 0;
    g_deliveredDx = g_deliveredDy = 0;
}

} // namespace

bool InstallDirectInputHooks()
{
    static bool installed = false;
    if (installed)
        return true;
    installed = true;

    // Make our own (temporary) DirectInput keyboard objects to find the
    // functions every DirectInput 8 device uses, then hook those functions.
    bool ok = false;
    IDirectInput8A* inputA = nullptr;
    if (SUCCEEDED(DirectInput8Create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8A,
                                     reinterpret_cast<void**>(&inputA), nullptr)))
    {
        IDirectInputDevice8A* keyboard = nullptr;
        if (SUCCEEDED(inputA->CreateDevice(GUID_SysKeyboard, &keyboard, nullptr)))
        {
            ok = HookDevice<0>(keyboard, "IDirectInputDevice8A");
            keyboard->Release();
        }
        inputA->Release();
    }

    IDirectInput8W* inputW = nullptr;
    if (SUCCEEDED(DirectInput8Create(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W,
                                     reinterpret_cast<void**>(&inputW), nullptr)))
    {
        IDirectInputDevice8W* keyboard = nullptr;
        if (SUCCEEDED(inputW->CreateDevice(GUID_SysKeyboard, &keyboard, nullptr)))
        {
            ok = HookDevice<1>(keyboard, "IDirectInputDevice8W") || ok;
            keyboard->Release();
        }
        inputW->Release();
    }

    if (!ok)
        VR_LOG_ERROR("DirectInput: hooks not installed; motion controllers cannot drive the menus.");
    return ok;
}

void SetGameWindow(HWND window)
{
    g_window = window;
}

namespace {

// Tracked gestures share the native melee key and its acceptance rules.
// Armed melee stays right-handed. None permits either controller.
melee::Gestures g_swings;

// Swing requests and the movement call both run on the game thread.
constexpr dash::NativeTeleport kTeleport{};
dash::Burst g_dash;
bool g_dashRequested=false;
void* g_advance=nullptr;
bool g_dashReady=false;
bool g_assistReady=false,g_feedingReady=false;
bool g_dashPreview=false;
dash::FeedingStrike g_feeding{};
void* g_nativeContact=nullptr;
void* g_feedingContact=reinterpret_cast<void*>(0x48D5CC);

uintptr_t __cdecl TakeFeedingStrike(uintptr_t player,uintptr_t weapon)
{
    if (!g_feeding.Matches(player,weapon,GetTickCount())) return 0;
    const auto id=g_feeding.id;
    g_feeding={};
    const auto actor=gamestate::FeedingActor(player,id);
    if (actor) VR_LOG_INFO("Mutant melee: confirmed the feeding mutant was in reach at contact.");
    else VR_LOG_INFO("Mutant melee: feeding mutant unavailable or out of reach. Using normal contact.");
    return actor;
}

// 0x48D477 is after the living sweep and before allocating its result
// cache. At 0x48D5CC the game expects EAX=item, EDI=victim and EBX=owner.
// Use its single-hit path, including the normal impact cue and reward.
void __declspec(naked) FeedingContact()
{
    __asm {
        pushfd
        pushad
        push edi
        push ebx
        call TakeFeedingStrike
        add esp,8
        test eax,eax
        jz original
        mov [esp],eax
        mov [esp+28],edi
        popad
        popfd
        mov dword ptr [esp+10h],0
        jmp dword ptr [g_feedingContact]
    original:
        popad
        popfd
        jmp dword ptr [g_nativeContact]
    }
}

// v0.9.70 platforming (platforming.hpp): jump buffer, coyote time, a slightly
// higher jump, and pipe tops that hold in the CAVES climb. Game thread.
volatile LONG g_jumpPressAt=0;
bool g_steepVerified=false;
bool g_gateZoneVerified=false;
platform::Jumper g_jumper;
struct Footing {
    uintptr_t player=0;
    bool caves=false, wasIn=false;
    DWORD since=0;
    bool gateDone=false, gateRestore=false, facedGate=false;
    int lastZone=-1, lastStop=-1;
};
Footing g_footing;
unsigned long g_jumpActs[5]={};
constexpr float kGateScriptAt[3]={6275.f,-5775.f,8975.f};
constexpr uint64_t kGateStage=0xF2A1957400010001ull;

// Called under PlatformStep's SEH. The native script consumes waypoint
// #570 on the final move. Face the controls once while the fade is black.
void UpdateGateArrival(uintptr_t player,uintptr_t physics,const float* feet,DWORD elapsed)
{
    constexpr float waypoint[3]={5880.f,-5905.f,8975.f};
    const bool atGate=std::fabs(feet[0]-5862.f)<35.f && std::fabs(feet[2]-8826.f)<35.f &&
                      std::fabs(feet[1]+6095.f)<15.f;
    if (!g_footing.facedGate && atGate && gamestate::StaticObjectAt(kGateStage,kGateScriptAt) &&
        !gamestate::StaticObjectAt(0xAE5A85DD1381A400ull,waypoint)) {
        const auto& target=mission::gateControls.position;
        const float yaw=std::atan2(target[0]-feet[0],target[2]-feet[2]);
        g_footing.facedGate=stereo::FaceCheckpoint(yaw);
        if (g_footing.facedGate)
            VR_LOG_INFO("Checkpoint: VR facing the CAVES gate controls at %.1f degrees.",yaw*57.29578f);
    }
    if (atGate) spotlight::SwitchOn();
    const int zone=g_gateZoneVerified ? dash::Field<unsigned char>(player,0x100) : -1;
    const int stop=atGate ? 2 : (feet[0]<4000.f ? 0 : 1);
    const bool settled=elapsed>=2500;
    if (!settled && zone==g_footing.lastZone && stop==g_footing.lastStop) return;
    g_footing.lastZone=zone;
    g_footing.lastStop=stop;
    const bool grounded=dash::OnGround(physics) && dash::Field<unsigned>(physics,platform::kTracking);
    VR_LOG_INFO("Checkpoint: CAVES gate +%lu ms at (%.0f, %.0f, %.0f), view zone %d, ground tracked %s%s.",
                elapsed,feet[0],feet[1],feet[2],zone,grounded ? "yes" : "no",settled ? " after fade" : "");
    if (settled) spotlight::LogState("gate loaded");
    if (settled) g_footing.gateRestore=false;
}

void PlatformStep(uintptr_t player)
{
    if (player!=gamestate::CurrentPlayer() || !gamestate::PlayerHasControl()) return;
    const DWORD now=GetTickCount();
    __try {
        const auto physics=player+0x2580;
        using dash::Field;
        if (!Field<unsigned>(physics,platform::kUseGravity) || !Field<unsigned>(physics,platform::kLocoGravity) ||
            Field<unsigned>(physics,platform::kFling)) return;   // ladder, scripted moves, flung
        if (g_footing.player!=player) {
            g_footing={player,g_steepVerified && gamestate::StaticObjectAt(platform::kChasmGuid,platform::kChasmAt),false,now};
            if (g_footing.caves) {
                // Only a gate reload consumes #530 while its one-shot is still live.
                g_footing.gateRestore=gamestate::StaticObjectAt(kGateStage,kGateScriptAt) &&
                                      !gamestate::StaticObjectAt(0xAE5A81DC2503B000ull,kGateScriptAt);
            }
            if (g_footing.caves) VR_LOG_INFO("Platforming: CAVES climb found. Pipe tops and edges up to 70 degrees hold you.");
        }
        auto* feet=reinterpret_cast<const float*>(physics+platform::kFeet);
        auto* steep=reinterpret_cast<float*>(physics+platform::kSteepest);
        const bool in=g_footing.caves && platform::InClimb(feet);
        if (in && *steep==platform::kRetailSteepest) *steep=platform::kCavesSteepest;
        else if (!in && *steep==platform::kCavesSteepest) *steep=platform::kRetailSteepest;
        if (in!=g_footing.wasIn && g_footing.caves)
            VR_LOG_INFO("Platforming: %s the CAVES climb (standable slope %s).",in ? "entered" : "left",in ? "70 deg" : "60 deg");
        g_footing.wasIn=in;
        if (g_footing.gateRestore) UpdateGateArrival(player,physics,feet,now-g_footing.since);
        if (g_footing.caves && !g_footing.gateDone) {
            if (now-g_footing.since>5000) g_footing.gateDone=true;
            else if (dash::OnGround(physics)) {
                g_footing.gateDone=true;   // decide once, on the first tick on the ground
                VR_LOG_INFO("Checkpoint: CAVES start at (%.0f, %.0f, %.0f).",feet[0],feet[1],feet[2]);
            }
        }

        auto* velocity=reinterpret_cast<float*>(physics+platform::kVelocity);
        const bool onGround=dash::OnGround(physics);
        const bool jumpFlag=Field<unsigned>(physics,platform::kJumpFlag)!=0;
        const auto act=g_jumper.Step(now,static_cast<unsigned>(g_jumpPressAt),onGround,jumpFlag,velocity[1]);
        if (act==platform::Act::None) return;
        if (act==platform::Act::Native) {
            const float raised=platform::Raised(velocity[1]);
            if (raised!=velocity[1]) g_jumper.takeoff=raised;
            velocity[1]=raised;
        } else {
            // What character_physics::Jump does, while the game would refuse.
            velocity[1]=g_jumper.takeoff;
            *reinterpret_cast<unsigned*>(physics+platform::kJumpFlag)=1;
            *reinterpret_cast<unsigned*>(physics+platform::kTracking)=0;
        }
        const int i=static_cast<int>(act);
        const float gravity=std::fabs(Field<float>(physics,platform::kGravity));
        if (act!=platform::Act::Retried && gravity>1.f && velocity[1]>1.f)
            stereo::NoteJumpLaunched(velocity[1]*velocity[1]/(2.f*gravity));
        if (g_jumpActs[i]++<12)
            VR_LOG_INFO("Platforming: %s jump, take-off %.0f cm/s.",
                        act==platform::Act::Native ? "game" : act==platform::Act::Buffered ? "early-press (on landing)" :
                        act==platform::Act::Retried ? "restarted (the game had cancelled it)" :
                        "late-press (just off an edge)",velocity[1]);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void ScaleStep(uintptr_t player,float* goal)
{
    const float scale=comfort::SpeedScale();
    if (scale==1.f || g_dash.player || player!=gamestate::CurrentPlayer() || !gamestate::PlayerHasControl()) return;
    __try {
        const auto physics=player+0x2580;
        using dash::Field;
        if (!Field<unsigned>(physics,platform::kUseGravity) || !Field<unsigned>(physics,platform::kLocoGravity) ||
            Field<unsigned>(physics,platform::kFling)) return;   // ladder, scripted moves, flung
        const auto* feet=reinterpret_cast<const float*>(physics+platform::kFeet);
        const float dx=goal[0]-feet[0], dz=goal[2]-feet[2];
        if (dx*dx+dz*dz>3000.f*3000.f) return;   // the goal is the position + velocity (cm/s): far beyond any run is a teleport
        goal[0]=feet[0]+dx*scale;
        goal[2]=feet[2]+dz*scale;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void __cdecl DashGoal(uintptr_t player,float* goal,float dt)
{
    PlatformStep(player);
    ScaleStep(player,goal);
    if (!g_dash.player || player!=g_dash.player) return;
    if (gamestate::CurrentPlayer()!=player || !gamestate::PlayerHasControl() || !gamestate::HoldsMutation())
        return g_dash.Stop("control changed");
    __try {
        const auto physics=player+0x2580;
        if (dash::Field<unsigned>(physics,0x4C)!=1 || !dash::OnGround(physics))
            return g_dash.Stop("airborne or collision unavailable");
        const DWORD now=GetTickCount();
        if (g_dash.enemy) {
            if (now-g_dash.start>g_dash.TimeoutMs() || !(dt>0.f && dt<.15f))
                return g_dash.Stop("timeout");
            dash::Target live{};
            if (!gamestate::MutantTarget(player,g_dash.enemy,live))
                return g_dash.Stop("original enemy unavailable or airborne");
            dash::Teleport(g_dash,live,goal,kTeleport);
            if (!g_dash.player && live.InReach() && g_feedingReady && dash::Feeding(live))
                g_feeding={live.id,player,gamestate::CurrentWeapon(),g_dash.start};
        } else {
            const bool contact=g_dash.steps && dash::Field<unsigned>(physics,0x30);
            const auto* feet=reinterpret_cast<const float*>(physics+0x70);
            g_dash.Step(feet,goal,dt,now,contact);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return g_dash.Stop("unreadable movement"); }
    if (g_dash.player) stereo::NoteMutantDashStep(g_dash.enemy!=0);
}

// The detour is at the CALL itself, before a return address is pushed.
// Preserve the register arguments and pass a copy of the top stack float.
void __declspec(naked) DashAdvance()
{
    __asm {
        pushfd
        pushad
        push dword ptr [esp+36]
        push eax
        push esi
        call DashGoal
        add esp,12
        popad
        popfd
        jmp dword ptr [g_advance]
    }
}

void StepLunge(bool gameplay)
{
    const DWORD now=GetTickCount();
    const bool requested=g_dashRequested;
    g_dashRequested=false;
    if (g_feeding.id && (!gameplay || !gamestate::HoldsMutation() || !gamestate::PlayerHasControl() ||
        !g_feeding.Matches(gamestate::CurrentPlayer(),gamestate::CurrentWeapon(),now))) g_feeding={};
    if (g_dash.player && (!gameplay || g_dash.player!=gamestate::CurrentPlayer() ||
        !gamestate::HoldsMutation() || now-g_dash.start>g_dash.TimeoutMs()))
        g_dash.Stop("cancelled");
    // Wait for actual movement. A swing into a wall or inside the chamber
    // must not flash the speed lines. Use the same clock as both eye passes.
    if (gameplay && !g_dash.linesStarted && g_dash.travel>5.f &&
        (g_dash.player || g_dash.reason) && xr::DisplayTimeNs()) {
        mutant_vision::NoteDash(xr::DisplayTimeNs());
        g_dash.linesStarted=true;
    }
    if (g_dash.reason)
    {
        if (g_dash.enemy)
            VR_LOG_INFO("Mutant dash: %u teleport(s), %.1f cm moved, last target gap %.1f cm, %lu ms, %s.",
                        g_dash.steps,g_dash.travel,g_dash.remaining,DWORD(now-g_dash.start),g_dash.reason);
        else
            VR_LOG_INFO("Mutant dash: %.1f of %.1f cm, %u sweeps, %u glancing contacts, %lu ms to confirmation, %s.",
                        g_dash.travel,g_dash.target,g_dash.steps,g_dash.glances,DWORD(now-g_dash.start),g_dash.reason);
        g_dash.reason=nullptr;
    }
    if (!g_dashReady || !gameplay || !gamestate::HoldsMutation() || !gamestate::PlayerHasControl() ||
        wheel::IsOpen() || wheel::Unarmed() || impact::window.Active(now)) {
        g_dashPreview=false;
        return;
    }
    if (g_dash.player) { g_dashPreview=g_dash.enemy!=0; return; }
    // Sample the preview at most 30 times per second. Always repeat the
    // check on the actual gesture, so a stale preview cannot start a dash.
    static DWORD lastPreview=0;
    if (!requested && now-lastPreview<34) return;
    lastPreview=now;
    g_dashPreview=false;
    float head[3],axes[3][3];
    if (!stereo::GetHeadWorld(head,axes)) return;
    const auto player=gamestate::CurrentPlayer();
    const float freeCm=GetConfig().mutantLunge;
    dash::Target target{};
    if (!gamestate::MutantTarget(player,0,target)) {
        if (requested) VR_LOG_INFO("Mutant dash: target unavailable or airborne. Keeping the swipe in place.");
        return;
    }
    D3DMATRIX view,projection;
    float origin[3],direction[3];
    const bool headAim=stereo::MutantHeadAim();
    const bool haveRay=headAim || stereo::GetLaser(&view,&projection,origin,direction);
    const float* eye=headAim ? head : origin;
    const float* ray=headAim ? axes[2] : direction;
    const bool direct=haveRay && target.UnderX(eye,ray);
    const bool locked=direct || (haveRay && g_assistReady &&
        gamestate::WideMutantTarget(player,eye,ray,g_feedingReady,target));
    g_dashPreview=locked;
    if (!requested) return;
    g_feeding={};
    const bool started=g_dash.Swing(player,axes[2],freeCm,gamestate::HasDemutationChamber(),now,
                                    locked ? &target : nullptr);
    if (locked && !started && target.InReach() && g_feedingReady && dash::Feeding(target))
        g_feeding={target.id,player,gamestate::CurrentWeapon(),now};
    if (locked)
        VR_LOG_INFO("Mutant dash: enemy %.1f cm away, %s, %s.",target.Distance(),direct ? "reticle" : "wide assist",
                    started ? "teleport queued" : "already close");
    else if (started)
        VR_LOG_INFO("Mutant dash: no enemy under the X, moving forward %.1f cm.",g_dash.target);
}

bool SwingMelee(const xr::ControllerInput& c,bool introGrip)
{
    const auto& cfg=GetConfig();
    const bool none=wheel::Unarmed();
    const bool blocked=introGrip || grenade::BlocksMelee() || gamestate::HoldsScanner()==1 ||
                       scanner::Busy() || wheel::IsOpen() || rifle::LeverLatched() || reload::PinchingSlide();
    LARGE_INTEGER q,f;
    QueryPerformanceCounter(&q);
    QueryPerformanceFrequency(&f);
    const double time=double(q.QuadPart)/double(f.QuadPart);
    // Mutant claws (One of Them): either claw swings, like bare hands.
    const bool mutant=gamestate::Valid() && gamestate::HoldsMutation();
    const bool bothHands=none || mutant;
    const int hand=g_swings.Step(time,bothHands,blocked || cfg.meleeSwingSpeed<=0,cfg.meleeSwingSpeed,
                                 c.handValid[0] ? c.handPosition[0] : nullptr,
                                 c.handValid[1] ? c.handPosition[1] : nullptr);
    const bool rightButton=cfg.meleeSwingSpeed<=0 && cfg.scannerOnArm && !cfg.weaponWheel && c.grip[1];
    // Not in mutant form: the left trigger is Contagion there.
    const bool leftButton=!cfg.scannerOnArm && c.trigger[0] && !mutant &&
                          (none || (!rifle::Held() && !HoldingPair()));
    static bool wasButton=false, waitForRelease=false;
    const bool button=rightButton || leftButton;
    waitForRelease=button && (waitForRelease || blocked);
    const bool pressed=button && !wasButton;
    wasButton=button;
    if (blocked) return false;
    if (hand>=0) {
        if (none) stereo::RequestPunch(hand,g_swings.hands[hand].direction);
        else if (mutant) { stereo::RequestMutantSwipe(hand); g_dashRequested=true; }
        xr::WeaponPulse(hand,.06f);
    } else if (none && pressed && !waitForRelease) {
        constexpr float forward[3]={0,0,-1};
        stereo::RequestPunch(leftButton ? 0 : 1,forward);
    } else if (mutant && pressed && !waitForRelease) {
        stereo::RequestMutantSwipe(leftButton ? 0 : 1);
        g_dashRequested=true;
    }
    return time<g_swings.holdUntil || (button && !waitForRelease);
}

} // namespace

bool MutantTargetHighlighted(bool nativeEnemy)
{
    return g_assistReady ? g_dashPreview : nativeEnemy;
}

void InstallMutantDash()
{
    // The movement hook also carries the platforming (jump timing, footing).
    if (g_advance) return;
    const bool lunge=GetConfig().mutantLunge>0.f;
    auto* image=reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    bool verified=false,assist=false,feeding=false;
    __try {
        verified=reinterpret_cast<uintptr_t>(image)==0x400000 && dash::Retail(image) &&
                 dash::TargetLayout(image) && dash::TeleportLayout(image);
        assist=verified && dash::AssistLayout(image);
        feeding=assist && dash::ContactLayout(image);
    } __except (EXCEPTION_EXECUTE_HANDLER) { verified=assist=feeding=false; }
    if (verified &&
        MH_CreateHook(image+0x4794E,&DashAdvance,&g_advance)==MH_OK &&
        MH_EnableHook(image+0x4794E)==MH_OK)
    {
        __try {
            // character_physics ctor 519A94: movss xmm3,[738A1C] (0.5); movss [esi+94h],xmm3.
            g_steepVerified=!std::memcmp(image+0x119A94,"\xF3\x0F\x10\x1D\x1C\x8A\x73\x00\xF3\x0F\x11\x9E\x94\x00\x00\x00",16) &&
                            *reinterpret_cast<const float*>(image+0x338A1C)==platform::kRetailSteepest;
            // Retail 00442886 copies object zone +76h into the player's
            // tracker (+F0h + 10h). 004F871A seeds it from the floor on teleport.
            g_gateZoneVerified=!std::memcmp(image+0x42886,"\x8A\x46\x76\x8D\x9E\xF0\x00\x00\x00\x88\x43\x10",12) &&
                               !std::memcmp(image+0xF871A,"\x8A\x4E\x76\x88\x48\x10",6);
        } __except (EXCEPTION_EXECUTE_HANDLER) { g_steepVerified=false; g_gateZoneVerified=false; }
        if (!g_gateZoneVerified) VR_LOG_WARN("Checkpoint: unknown player zone layout. Logging view zone as -1.");
        VR_LOG_INFO("Platforming: jump buffer 200 ms, late press 150 ms, take-off x%.2f%s.",platform::kJumpScale,
                    g_steepVerified ? "" : " (slope limit not verified: CAVES footing unchanged)");
        if (!lunge) return;
        g_dashReady=true;
        g_assistReady=assist;
        if (assist) VR_LOG_INFO("Mutant dash: wide enemy search is active within 12 degrees of the X.");
        else VR_LOG_WARN("Mutant dash: actor or sight checks did not match. Using the native reticle only.");
        g_feedingReady=feeding && MH_CreateHook(image+0x8D477,&FeedingContact,&g_nativeContact)==MH_OK &&
                       MH_EnableHook(image+0x8D477)==MH_OK;
        if (g_feedingReady) VR_LOG_INFO("Mutant melee: verified close-range contact for feeding mutants.");
        else VR_LOG_WARN("Mutant melee: feeding contact hook unavailable. Keeping normal collision.");
        VR_LOG_INFO("Mutant dash: native teleport to locked enemies at any distance, free dash %.1f cm, up to %.0f cm per native sweep.",
                    GetConfig().mutantLunge,dash::kStepCm);
    }
    else VR_LOG_WARN("Mutant dash disabled: could not verify or install player movement hook.");
}

void Update(const xr::ControllerInput& c, bool menuMode, bool gameplay, bool crouchScene,
            bool controllersPolled, const stereo::AimState& aim)
{
    const DWORD now = GetTickCount();
    bool contagionPress = false;
    // A checkpoint reload can reuse the previous player's storage.
    if (g_footing.player && !gamestate::CurrentPlayer()) g_footing={};
    if (menuMode)
        gameplay = false;

    // Thumbstick -> arrow taps with auto-repeat (menus only)
    int dir = -1;
    const float enter = 0.6f, stay = 0.4f;
    const float ax = std::fabs(c.stickX), ay = std::fabs(c.stickY);
    if (menuMode)
    {
        // The stick always works (some dialogs, like Quit, don't take the
        // pointer); moving the pointer takes the highlight back (ui_cursor).
        const float threshold = g_stickDir >= 0 ? stay : enter;
        if (ay >= ax && ay > threshold)
            dir = c.stickY > 0.0f ? kUp : kDown;
        else if (ax > ay && ax > threshold)
            dir = c.stickX > 0.0f ? kRight : kLeft;
    }
    g_stickTap = false;
    if (dir != g_stickDir)
    {
        g_stickDir = dir;
        if (dir >= 0)
        {
            g_stickTap     = true;
            g_stickNextTap = now + kRepeatDelayMs;
        }
    }
    else if (dir >= 0 && static_cast<LONG>(now - g_stickNextTap) >= 0)
    {
        g_stickTap     = true;
        g_stickNextTap = now + kRepeatRateMs;
    }

    std::lock_guard<std::mutex> lock(g_mutex);

    const bool rightStickDown = controllersPolled ? c.stickClick[1] : g_prevRightClick;
    const bool rightStickPressed = rightStickDown && !g_prevRightClick;
    g_prevRightClick = rightStickDown;
    // Keep one click through a brief control handoff in gameplay. Menus and
    // cutscenes clear it, and an unavailable XR sample is not a stick release.
    if (!crouchScene || (g_crouchClickPending && now-g_crouchClickAt > kCrouchBufferMs))
        g_crouchClickPending = false;
    if (crouchScene && rightStickPressed)
    {
        g_crouchClickPending = true;
        g_crouchClickAt = now;
    }
    if (gameplay)
        g_lastGameplayAt = now;
    else if (!crouchScene || now-g_lastGameplayAt > kCrouchBufferMs)
        g_crouchToggled = false;

    for (int k = 0; k < kKeyCount; ++k)
        g_keys[k].want = false;
    if (g_stickTap && !g_keys[g_stickDir].down)
        g_keys[g_stickDir].want = true;   // a tap: pressed now, released after kMinHoldMs
    if (menuMode)
    {
        g_keys[kEnter].want  = c.confirm;
        g_keys[kEscape].want = c.back;
    }
    if (c.pause)
        g_keys[kEscape].want = true;

    // The drawer owns the right grip for this squeeze once the hand reaches
    // it. Keep polling while held so a grip just before the transfer works.
    static bool introPistolGrip = false;
    if (!crouchScene || (controllersPolled && !c.grip[1]))
        introPistolGrip = false;
    if (gameplay && controllersPolled && c.grip[1] && !wheel::IsOpen() && !gamestate::HasWeapon())
    {
        float hand[3], forward[3], up[3];
        if (stereo::GetHandWorld(1, hand, forward, up, true))
        {
            const auto grab = gamestate::GrabIntroPistol(hand);
            if (grab != gamestate::IntroPistolGrab::Other)
                introPistolGrip = true;
            if (grab == gamestate::IntroPistolGrab::Taken)
            {
                wheel::SetUnarmed(false);
                xr::WeaponPulse(1, 0.07f);
            }
        }
    }

    float head[3],yaw;
    const bool wheelTracked = gameplay && controllersPolled && c.positionValid[1] && stereo::GetHeadLocal(head,yaw);
    const bool highEnough = wheelTracked && wheel::AtOpeningHeight(c.handPosition[1][1],GetConfig().worldScale,head[1]);
    static bool loggedLowGrip=false;
    if (!loggedLowGrip && wheelTracked && c.grip[1] && GetConfig().weaponWheel && !wheel::IsOpen() && !highEnough) {
        loggedLowGrip=true;
        VR_LOG_INFO("Weapon wheel: right grip below stomach height. Raise it within %.0f cm of eye height and squeeze again.",wheel::kOpeningDropCm);
    }
    // Update also sees blocked squeezes so raising a held grip cannot reopen the wheel.
    const bool wheelEnabled = gameplay && controllersPolled && c.gripValid[1] && GetConfig().weaponWheel && !introPistolGrip &&
        !grenade::RightHandCarrying();
    const int choice = wheel::Update(wheelEnabled, wheelTracked, c.grip[1], c.handPosition[1],highEnough);
    const bool wheelHeld = wheel::IsOpen();
    // Cancel a partial hold during menus, loading, lost input or wheel use.
    const int cycle = g_weaponStick.Update(now, gameplay && controllersPolled,
                                           wheelHeld || choice >= 0, c.stick[1][0], c.stick[1][1]);
    int dualKey = -1;
    // None hides the current item without taking it out of inventory. Keep a
    // stowed pair invisible during the game's switch to a different item.
    static uintptr_t drawingFromNone = 0;
    if (drawingFromNone && (!gameplay || drawingFromNone != gamestate::CurrentPlayer()))
        drawingFromNone = 0;
    if (drawingFromNone && gamestate::HoldsGun() && !HoldingPair())
    {
        wheel::SetUnarmed(false);
        drawingFromNone = 0;
    }
    if (gameplay)
    {
        // Left stick: walk/run. Directions are relative to where the game
        // faces, which head aim keeps on the head's direction.
        // With hand aim the game faces where the gun points; turn the stick
        // so "forward" is still where the head looks.
        float lx = c.stick[0][0], ly = c.stick[0][1];
        if (aim.valid && aim.moveRotation != 0.0f)
        {
            const float s = std::sin(aim.moveRotation), co = std::cos(aim.moveRotation);
            const float rx = lx * co - ly * s, ry = lx * s + ly * co;
            lx = rx;
            ly = ry;
        }
        const float magnitude = std::sqrt(lx * lx + ly * ly);
        if (magnitude > 0.2f)
        {
            const float threshold = 0.38f * magnitude;   // 8 directions
            g_keys[kForward].want     = ly > threshold;
            g_keys[kBackward].want    = ly < -threshold;
            g_keys[kStrafeRight].want = lx > threshold;
            g_keys[kStrafeLeft].want  = lx < -threshold;
            g_keys[kWalk].want        = magnitude < 0.7f;   // pushed gently: walk
        }

        if (choice == wheel::kNone)
        {
            drawingFromNone = 0;
            wheel::SetUnarmed(true);
        }
        else if (choice >= 0 && wheel::SlotOwned(choice) && choice != wheel::CurrentSlot())
        {
            reload::NoteWheelDraw();   // before None is cleared: comes out full
            const bool defer = wheel::Unarmed() && choice != wheel::kDualSmgs &&
                               choice != wheel::kDualShotguns && HoldingPair();
            drawingFromNone = defer ? gamestate::CurrentPlayer() : 0;
            if (!defer) wheel::SetUnarmed(false);
            if (choice != wheel::CurrentSlot())
            {
                const int key = kPistolKey + wheel::KeyOffset(choice);
                g_keys[key].want = true;
                if (choice == wheel::kDualSmgs || choice == wheel::kDualShotguns) dualKey = key;
                g_lastCycleKey = -1;
                reload::NoteWeaponSwitch();
            }
            VR_LOG_INFO("Weapon wheel: chose %s.",wheel::SlotName(choice));
        }
        else if (choice >= 0)
            VR_LOG_INFO("Weapon wheel: %s is unavailable or already selected.",wheel::SlotName(choice));
        if (g_crouchClickPending)
        {
            g_crouchClickPending = false;
            g_crouchToggled = !g_crouchToggled;
            VR_LOG_INFO("Crouch: right stick requested %s.", g_crouchToggled ? "crouching" : "standing");
        }
        if (cycle)
        {
            static bool logged = false;
            if (!logged) VR_LOG_INFO("Right stick: changing weapon after a %lu ms hold.", wheel::StickCycle::kHoldMs);
            logged = true;
            reload::NoteWheelDraw();
            if (wheel::Unarmed() && HoldingPair())
                drawingFromNone = gamestate::CurrentPlayer();
            else
                wheel::SetUnarmed(false);
            g_lastCycleKey = cycle > 0 ? kNextWeapon : kPrevWeapon;
            g_keys[g_lastCycleKey].want = true;
            g_lastCycleAt  = now;
            reload::NoteWeaponSwitch();   // the next shot tells which gun is out
        }

        g_keys[kJump].want       = c.primary[1];      // A
        static bool s_jumpWas = false;
        if (c.primary[1] && !s_jumpWas)
        {
            stereo::NoteJumpPressed();   // the view shows the jump boosted (JumpBoost)
            InterlockedExchange(&g_jumpPressAt, static_cast<LONG>(GetTickCount() | 1));
        }
        s_jumpWas = c.primary[1];
        // Tap X for use. Hold for the native scanner or the legacy quick reload.
        g_keys[kReload].want = reload::WantsReloadKey();
        bool useTap = false;
        if (controllersPolled && c.primary[0])
        {
            if (!g_xHeld)
            {
                g_xHeld   = true;
                g_xDownAt = now;
                bool handledLocally=false;
                g_xUsedMission = focus::BeginMissionUse(&handledLocally);
                if (g_xUsedMission && !handledLocally)
                {
                    g_keys[kUse].want = true;
                    g_useClick = true;
                }
                // X also takes ammo, weapons, health etc. within reach of either hand or the
                // head: in VR you can walk or lean to an item without the game's body touching it.
                float points[3][3], radius[3];
                int   n = 0;
                float forward[3], up[3], rows[3][3];
                for (int hand = 0; hand < 2; ++hand)
                    if (stereo::GetHandWorld(hand, points[n], forward, up))
                        radius[n++] = 90.0f;
                if (stereo::GetHeadWorld(points[n], rows))
                    radius[n++] = 140.0f;
                gamestate::TakePickupsNear(points, radius, n);   // also searches around the game's body
            }
            if (!g_xUsedMission && now - g_xDownAt >= kHoldForReloadMs && !g_xReloaded && !GetConfig().scannerOnArm)
            {
                g_xReloaded = true;
                reload::QuickReload();
            }
        }
        else if (controllersPolled && g_xHeld)
        {
            g_xHeld = false;
            g_xReloaded = false;
            useTap = !g_xUsedMission && now - g_xDownAt < kHoldForReloadMs;
            g_xUsedMission = false;
        }
        g_keys[kMelee].want = SwingMelee(c,introPistolGrip);
        StepLunge(gameplay);
        // Left grip: what it does is settled when it is pressed, and kept until it is let go.
        // The magazine (on the hip / in the gun, the slide) wins, then the gun (both hands),
        // and only otherwise the grenade: a grip held on from a magazine insert threw a
        // grenade before (once grenades were picked up, every reload threw one).
        {
            // The broad rifle bounds only prevent an accidental grenade grab.
            enum class LeftGrip { None, Reload, Gun, Rifle, Bbg, Meson, ApproachingSupport, Grenade, Blocked };
            static LeftGrip s_leftGrip = LeftGrip::None;
            const bool bbgHeld=!wheel::Unarmed() && gamestate::HoldsWeaponType("BBG");
            const bool mesonHeld=!wheel::Unarmed() && gamestate::HoldsWeaponType("Meson Cannon");
            // Losing an action sample is not a release. Keep the rifle role
            // until the next valid grip sample, even if the hands are now far apart.
            const bool keepRifle=(s_leftGrip==LeftGrip::Rifle || s_leftGrip==LeftGrip::Bbg || s_leftGrip==LeftGrip::Meson ||
                                  s_leftGrip==LeftGrip::ApproachingSupport) &&
                                 (!controllersPolled || !c.gripValid[0]);
            if (!c.grip[0] && !keepRifle)
                s_leftGrip = LeftGrip::None;
            else if (s_leftGrip == LeftGrip::None) {
                if (!wheel::Unarmed() && gamestate::HoldsWeaponType("Dual Shotguns")) s_leftGrip=LeftGrip::Blocked;
                else if (reload::OwnsLeftGrip()) s_leftGrip=LeftGrip::Reload;
                else if (bbgHeld)
                    s_leftGrip=stereo::LeftHandAtGunGrip() ? LeftGrip::Bbg :
                               LeftHandNearGun() ? LeftGrip::Blocked : LeftGrip::Grenade;
                else if (mesonHeld)
                    s_leftGrip=stereo::LeftHandAtGunGrip() ? LeftGrip::Meson :
                               LeftHandNearGun() ? LeftGrip::Blocked : LeftGrip::Grenade;
                else if (shotgun::Active())
                    s_leftGrip=shotgun::Supporting() ? LeftGrip::Gun :
                               shotgun::InReach() ? LeftGrip::Blocked : LeftGrip::Grenade;
                else if (rifle::Held()) {
                    if (rifle::LeftHandUnderRifle(0.f)) s_leftGrip=LeftGrip::Rifle;
                    else if (gamestate::HoldsWeaponType("Sniper Rifle") && rifle::LeftHandUnderRifle(6.f))
                        s_leftGrip=LeftGrip::ApproachingSupport;
                    else s_leftGrip=rifle::LeftHandNearRifle() ? LeftGrip::Blocked : LeftGrip::Grenade;
                }
                else
                    s_leftGrip=stereo::LeftHandAtGunGrip() || LeftHandNearGun() ? LeftGrip::Gun : LeftGrip::Grenade;
            }
            // A squeeze just before the hand reaches the longer forearm
            // can settle onto the grip. Never take it from a reload or throw.
            if (s_leftGrip==LeftGrip::ApproachingSupport) {
                if (wheel::Unarmed() || !gamestate::HoldsWeaponType("Sniper Rifle")) s_leftGrip=LeftGrip::Blocked;
                else if (!keepRifle && rifle::LeftHandUnderRifle(0.f)) s_leftGrip=LeftGrip::Rifle;
            }
            g_keys[kGrenade].want = grenade::Active() ? grenade::ReleaseKey() :
                s_leftGrip == LeftGrip::Grenade && !reload::OwnsLeftGrip();
            if (s_leftGrip==LeftGrip::Rifle && (!rifle::Held() || wheel::Unarmed()))
                s_leftGrip=LeftGrip::Blocked;
            if (s_leftGrip==LeftGrip::Bbg && !bbgHeld) s_leftGrip=LeftGrip::Blocked;
            if (s_leftGrip==LeftGrip::Meson && !mesonHeld) s_leftGrip=LeftGrip::Blocked;
            stereo::SetLeftGripOnGun(s_leftGrip==LeftGrip::Rifle || s_leftGrip==LeftGrip::Bbg || s_leftGrip==LeftGrip::Meson ||
                (s_leftGrip==LeftGrip::Gun && !bbgHeld && !mesonHeld && !rifle::Held() && !reload::PinchingSlide()));
        }
        g_keys[kFlashlight].want = c.stickClick[0];   // left stick click

        // Crouch: a tap of the right stick press toggles (above, with the weapon wheel; B also
        // crouches while held when manual reload doesn't use it for the magazine).
        const bool mutant = gamestate::HoldsMutation();
        g_keys[kCrouch].want = g_crouchToggled || (!reload::OwnsBButton() && c.secondary[1] &&
                                                 !(mutant && c.secondary[0]));

        // Y: tap = use; hold = mutate or launch Contagion. In mutant form a
        // tap returns to human form instead of using (X still uses), and
        // holding B together with Y still selects the original mutation toggle.
        // Latch the intent for each press so a transformation cannot also fire.
        if (controllersPolled && !c.secondary[0]) g_yNeedsRelease = false;
        if (controllersPolled && c.secondary[0] && !g_yNeedsRelease)
        {
            if (!g_yHeld)
            {
                g_yHeld   = true;
                g_yDownAt = now;
                g_yStartedMutant = mutant;
                g_yReturnHuman = false;
                g_yCommitted = false;
            }
            if (g_yStartedMutant && !g_yCommitted && c.secondary[1]) g_yReturnHuman = true;
            if (now - g_yDownAt >= kHoldForMutationMs)
            {
                contagionPress = !g_yCommitted && g_yStartedMutant && !g_yReturnHuman;
                g_yCommitted = true;
                g_keys[kMutation].want = (!g_yStartedMutant || g_yReturnHuman) && mutant == g_yStartedMutant;
            }
        }
        else if (controllersPolled && g_yHeld)
        {
            g_yHeld = false;
            const bool tap = now - g_yDownAt < kHoldForMutationMs;
            if (tap && g_yStartedMutant && mutant)
            {
                g_keys[kMutation].want = true;   // pressed again while mutated: back to human form
                VR_LOG_INFO("Mutant: Y tapped while mutated, returning to human form.");
            }
            else
                useTap = useTap || tap;
        }
        if (useTap)
        {
            g_keys[kUse].want = true;
            g_useClick = true;
            if (!focus::BeginLowUse()) focus::NoteUseTap();
        }
    }
    else
    {
        g_swings={};
        StepLunge(false);
        g_xHeld = g_xUsedMission = g_xReloaded = g_yHeld = false;
        if (controllersPolled) g_yNeedsRelease = c.secondary[0];
    }

    const bool scannerInHand = gamestate::HoldsScanner() == 1;
    // v0.1.57 (user): with the scanner on the arm, holding X scans only once
    // the left forearm is held level across the body (an L shape). Once it
    // starts, it keeps going until X is released, with the left arm frozen.
    const bool scanHeldRaw = g_xHeld && !g_xUsedMission && now-g_xDownAt >= kHoldForReloadMs;
    static bool scanPoseLatched = false;
    static DWORD poseHintAt = 0;
    if (!scanHeldRaw)
        scanPoseLatched = false;
    else if (!scanPoseLatched)
    {
        if (!GetConfig().scannerOnArm || !GetConfig().scannerForearm || stereo::ScannerArmPose())
        {
            scanPoseLatched = true;
            if (GetConfig().scannerForearm) VR_LOG_INFO("Scanner: left forearm in the L pose; scanning.");
        }
        else if (now - poseHintAt > 4000)
        {
            poseHintAt = now;
            VR_LOG_INFO("Scanner: X held, waiting for the left forearm to be level across the body.");
        }
    }
    const bool scanHeld = scanHeldRaw && scanPoseLatched;
    stereo::SetLeftHandFrozen(gameplay && GetConfig().scannerOnArm && GetConfig().scannerForearm && scanHeld);
    const auto scan = scanner::Update(gameplay, scanHeld, controllersPolled,
                                      WeaponKey(gamestate::CurrentWeaponType()));
    const bool wasScanning = g_scanFire;
    bool terminalCompleted=false;
    const bool terminalScan=focus::TerminalScan(gameplay && GetConfig().scannerOnArm && scanHeld,
                                                 controllersPolled,scannerInHand && scan.sample,
                                                 scan.sampling,terminalCompleted);
    g_scanFire = gameplay && scannerInHand && scan.sample && !terminalScan;
    if (terminalCompleted)
    {
        scanner::FinishTerminal();
        xr::PulseHand(0,.45f,.06f);
    }
    if (scan.equip) g_keys[kScannerKey].want = true;
    if (scan.restore && scannerInHand)
    {
        const int key = scanner::ReturnKey();
        if (key == kReturnDualSmgs || key == kReturnDualShotguns)
        {
            const int physical = key == kReturnDualSmgs ? kSmpKey : kShotgunKey;
            dualKey = wheel::Unarmed() ? -1 : physical;
            g_keys[physical].want = true;
        }
        else
            g_keys[key >= 0 ? key : kNextWeapon].want = true;
    }
    // Preserve manual cycle direction. Never cycle through multiple slots during
    // a real scan, a load, or a cancelled equip.
    if (!gameplay || !scannerInHand || scanHeld || scan.restore || scanner::Busy())
        g_scannerIdleSince = 0;
    else if (GetConfig().scannerOnArm && g_lastCycleKey >= 0 && now-g_lastCycleAt < 2000)
    {
        if (!g_scannerIdleSince) g_scannerIdleSince = now;
        if (now-g_scannerIdleSince >= 700)
        {
            g_keys[g_lastCycleKey].want = true;
            g_lastCycleKey = -1;
        }
    }

    // Head aim: steer the game's yaw / pitch toward the head with mouse movement.
    LARGE_INTEGER qpcNow, qpcFreq;
    QueryPerformanceCounter(&qpcNow);
    QueryPerformanceFrequency(&qpcFreq);
    float dt = g_lastUpdate.QuadPart
                   ? static_cast<float>(qpcNow.QuadPart - g_lastUpdate.QuadPart) / static_cast<float>(qpcFreq.QuadPart)
                   : 0.011f;
    g_lastUpdate = qpcNow;
    if (dt < 0.004f) dt = 0.004f;
    if (dt > 0.1f)   dt = 0.1f;   // the game clamps its frame time to 0.1 s too

    // The scanner's arm animation moves the native camera during the switch as well
    // as while scanning. Steering it during those frames caused runaway yaw after X.
    // The scanner has its own headset sight check; it does not need a camera turn.
    // Keep the VR position stabilizer active through the switch and a brief settle
    // period, and discard stale mouse/learner samples before returning to normal aim.
    const bool scannerBusy = scannerInHand || scanner::Busy();
    if (scannerBusy)
        g_scanAimResumeAt = now + 250;
    const bool scannerSettling = scannerBusy || (g_scanAimResumeAt != 0 && static_cast<LONG>(g_scanAimResumeAt - now) > 0);
    const bool wasFrozen = g_scannerFrozeAim;
    if (scannerSettling && !wasFrozen)
        VR_LOG_INFO("Head aim: scanner transition - no synthetic camera steering until the rig settles.");
    else if (!scannerSettling && wasFrozen)
        VR_LOG_INFO("Head aim: scanner transition settled; normal controller steering resumes.");
    g_scannerFrozeAim = scannerSettling;
    stereo::SetScanAim(gameplay && scannerSettling);
    const bool onTurret = gameplay && gamestate::HoldsWeaponType("TRA");
    if (onTurret != g_onTurret)
    {
        // Switching controllers: drop the other one's pending input and window.
        ResetAim();
        g_onTurret = onTurret;
        VR_LOG_INFO(onTurret ? "Head aim: manning a turret - gentler steering (%.2f s, %.1f deg deadband)."
                             : "Head aim: off the turret - normal steering (%.2f s, %.1f deg deadband).",
                    onTurret ? kTurretTau : kAimTau, (onTurret ? kTurretDeadband : kDeadband) * 57.2958f);
    }
    {
        // Turret servo sound: on while the turret's yaw turns faster than
        // 6 deg/s, off after 0.12 s below 3 deg/s.
        static float lastYaw=0.f, speed=0.f;
        static DWORD slowSince=0;
        static bool panning=false, haveYaw=false;
        if (onTurret && aim.valid) {
            float d=aim.gameYaw-lastYaw;
            while (d>3.14159265f) d-=6.2831853f;
            while (d<-3.14159265f) d+=6.2831853f;
            const float rate=haveYaw ? std::fabs(d)/dt : 0.f;
            speed+=(rate-speed)*(std::min)(1.f,dt/.05f);
            lastYaw=aim.gameYaw; haveYaw=true;
            if (speed>.105f) { panning=true; slowSince=0; }
            else if (panning && speed<.052f) {
                if (!slowSince) slowSince=now;
                else if (now-slowSince>120) panning=false;
            }
        } else { panning=false; haveYaw=false; speed=0.f; }
        static bool loggedPan=false;
        if (panning && !loggedPan) { VR_LOG_INFO("Turret: servo sound while the turret turns."); loggedPan=true; }
        sound::TurretPan(panning);
    }
    if (gameplay && aim.valid && !scannerSettling && !wasFrozen)
    {
        // A positive stick value raises the game's yaw (pitch) angle; the
        // directions were confirmed in earlier logs and are re-checked live.
        AimAxis& yawAxis   = onTurret ? g_turretYaw : g_yawAxis;
        AimAxis& pitchAxis = onTurret ? g_turretPitch : g_pitchAxis;
        if (onTurret && yawAxis.sign == 0.0f)
        {
            // Start from what the player's own axes learned.
            yawAxis.sign = g_yawAxis.sign; yawAxis.rate = g_yawAxis.rate;
            pitchAxis.sign = g_pitchAxis.sign; pitchAxis.rate = g_pitchAxis.rate;
        }
        const float tau      = onTurret ? kTurretTau : kAimTau;
        const float deadband = onTurret ? kTurretDeadband : kDeadband;
        const LONG dx = StepAimAxis(yawAxis, aim.gameYaw, aim.yawError, g_sentDx, g_deliveredDx, true, aim.hand,
                                    dt, dt * 1000.0f, tau, deadband);
        const LONG dy = StepAimAxis(pitchAxis, aim.gamePitch, aim.pitchError, g_sentDy, g_deliveredDy, false, 1.0f,
                                    dt, dt * 1000.0f, tau, deadband);
        g_deliveredDx = g_deliveredDy = 0;
        g_sentDx = dx;
        g_sentDy = dy;
        g_pendingDx   = dx;   // replaces anything the game didn't read
        g_pendingDy   = dy;
        g_aimErrorSum += std::fabs(aim.yawError) + std::fabs(aim.pitchError);
        ++g_aimErrorCount;
    }
    else
    {
        ResetAim();
    }

    const bool title=menuMode && movies::StartScreenShowing();
    const bool leftMenu=g_wasMenu && !menuMode;
    const bool leftTitle=g_wasTitle && !title;
    if (title && !g_wasTitle)
        VR_LOG_INFO("Title screen: point freely. A trigger tap sends Enter after the cursor reaches the target.");
    const bool menuClick=MenuPointer(c,menuMode,controllersPolled,title,dir,now);
    if (title && menuClick) g_keys[kEnter].want=true;
    if (leftTitle) {
        // Do not carry a title selection into the first menu.
        g_keys[kEnter].downAt=now-kMinHoldMs;
        g_mouseLeft.downAt=now-kMinHoldMs;
    }
    g_wasTitle=title;
    g_wasMenu=menuMode;
    // Require a real release of each menu trigger before it can fire.
    static bool preventMenuShot[2]{};
    if (controllersPolled)
        for (int h=0;h<2;++h)
            preventMenuShot[h]=c.trigger[h] && (menuMode || preventMenuShot[h]);

    if (grenade::BlocksMelee()) g_keys[kMelee].downAt=now-kMinHoldMs;
    g_anyKeyDown = false;
    for (int k = 0; k < kKeyCount; ++k)
    {
        bool pressed = false;
        if (Apply(g_keys[k], now, pressed))
        {
            if (k == kSmpKey) wheel::SetDualKey(pressed && dualKey == k);
            if (k == kShotgunKey) wheel::SetDualShotgunKey(pressed && dualKey == k);
            PushEvent(g_keyboardEvents, kDik[k], g_keys[k].down);
            if (pressed)
            {
                ++g_keyPresses;
                if (!IsQuietKey(k))
                    VR_LOG_DEBUG("Controller -> key %s", kKeyName[k]);
            }
        }
        g_anyKeyDown = g_anyKeyDown || g_keys[k].down;
    }

    // The menu pointer and gameplay fire use the same native mouse button.
    const bool scanOwnsPrimary = GetConfig().scannerOnArm && (scannerInHand || scanner::Busy() || scanHeld);
    const bool fire = gameplay && !scanOwnsPrimary && c.trigger[1] && !preventMenuShot[1] && !wheel::Unarmed();
    bool dualFire = false;
    const bool dual = muzzle::DualTriggers(gameplay && !scanOwnsPrimary && c.trigger[0] && !preventMenuShot[0] && !wheel::Unarmed(), fire, dualFire);
    // Feed the genuine trigger state even in menus, with a different weapon,
    // or when gameplay fire is suppressed. Only a valid release can rearm it.
    const bool singleAllowed=gameplay && !scanOwnsPrimary && !preventMenuShot[1] && !wheel::Unarmed() && !wheel::IsOpen() && !dual;
    const bool smpFire=rifle::SmpFireInput(fire,c.trigger[1],controllersPolled && c.triggerValid[1],singleAllowed,g_mouseLeft.down);
    g_mouseLeft.want  = (menuMode && menuClick) ||
                        (dual ? dualFire : smpFire && !reload::BlocksFire()) ||
                        g_scanFire;
    if (rifle::SmpFireReleaseRequired() && g_mouseLeft.down) g_mouseLeft.downAt=now-kMinHoldMs;
    // Log only (user, Dec 23: on a new install the first pistol did not fire).
    static bool prevPull=false;
    static int pullsLogged=0;
    if (controllersPolled && c.trigger[1] && !prevPull && !menuMode && pullsLogged<60) {
        ++pullsLogged;
        VR_LOG_INFO("Trigger: pulled, %s | gameplay %d, control %d, arms shown %d, unarmed %d, scanner in hand %d busy %d held %d, "
                    "menu pull %d, gun blocks %d, weapon %s", g_mouseLeft.want ? "sent to the game" : "NOT sent",
                    gameplay, gamestate::PlayerHasControl(), stereo::GameArmsShown(), wheel::Unarmed(), scannerInHand,
                    scanner::Busy(), scanHeld, preventMenuShot[1], reload::BlocksFire(), gamestate::CurrentWeaponType());
    }
    if (controllersPolled) prevPull=c.trigger[1];
    // Do not carry the normal 70 ms button minimum across the device change.
    if ((wasScanning && !g_scanFire) || (scanOwnsPrimary && !g_scanFire && !menuMode))
        g_mouseLeft.downAt = now-kMinHoldMs;
    if ((leftMenu || (wheel::Unarmed() && !menuMode && !g_scanFire)) && g_mouseLeft.down)
        g_mouseLeft.downAt = now-kMinHoldMs;
    reload::NoteTrigger(fire);   // nothing chambered: a dry click on each pull
    // Left trigger in mutant form (beta v0.1.38, user Dec 19): each new pull is
    // one Contagion press. The first launches the glob, the next sets it off
    // (weapon_mutation::FireWeaponProtected triggers a live one first).
    static bool s_prevLeftTrigger = false;
    const bool leftPull = c.trigger[0] && !s_prevLeftTrigger;
    if (controllersPolled) s_prevLeftTrigger = c.trigger[0];
    if (leftPull && gameplay && gamestate::HoldsMutation())
    {
        contagionPress = true;
        VR_LOG_INFO("Mutant: left trigger pulled, Contagion press (launch, or set off the one in flight).");
    }
    // One native click per completed Y hold or left trigger pull, even when it
    // stays held. The game's alt-fire loop could otherwise detonate immediately.
    g_mouseRight.want = gameplay && contagionPress &&
                        gamestate::HoldsMutation() && !wheel::Unarmed() && !wheel::IsOpen() && !scanOwnsPrimary;
    if (!gameplay || !gamestate::HoldsMutation()) g_mouseRight.downAt = now-kMinHoldMs;
    bool clicked = false;
    if (Apply(g_mouseLeft, now, clicked))
        PushEvent(g_mouseEvents, DIMOFS_BUTTON0, g_mouseLeft.down);
    if (clicked)
    {
        ++g_clicks;
        if (menuMode)
            xr::PulseClick();
    }
    bool rightClicked = false;
    if (Apply(g_mouseRight, now, rightClicked))
        PushEvent(g_mouseEvents, DIMOFS_BUTTON1, g_mouseRight.down);
    if (rightClicked) {
        static bool logged=false;
        if (!logged) VR_LOG_INFO("Mutant: sent the game's secondary fire input for Contagion.");
        logged=true;
    }
    g_mouseMiddle.want = gameplay && g_useClick;
    g_useClick = false;
    bool middleClicked = false;
    if (Apply(g_mouseMiddle, now, middleClicked))
        PushEvent(g_mouseEvents, DIMOFS_BUTTON2, g_mouseMiddle.down);
}

void LogStats()
{
    std::lock_guard<std::mutex> lock(g_mutex);
    VR_LOG_INFO("Controllers: %lu key presses, %lu clicks sent | game reads: %lu state, %lu buffered (%lu events injected)",
                g_keyPresses, g_clicks, g_stateReads, g_bufferedReads, g_injectedEvents);
    if (g_aimErrorCount > 0)
    {
        VR_LOG_INFO("Head aim: average error %.2f deg | yaw %+.0f x %.2f rad/s (%lu estimates, %lu flips), "
                    "pitch %+.0f x %.2f rad/s (%lu estimates, %lu flips)",
                    g_aimErrorSum / static_cast<double>(g_aimErrorCount) * 57.2958, g_yawAxis.sign, g_yawAxis.rate,
                    g_yawAxis.samples, g_yawAxis.flips, g_pitchAxis.sign, g_pitchAxis.rate, g_pitchAxis.samples,
                    g_pitchAxis.flips);
        g_aimErrorSum   = 0.0;
        g_aimErrorCount = 0;
    }
}

} // namespace vr::input
