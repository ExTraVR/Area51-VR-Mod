#include "hooks.hpp"
#include "enemy_stereo.hpp"

#include "config.hpp"
#include "cull.hpp"
#include "input.hpp"
#include "log.hpp"
#include "mesh_copy.hpp"
#include "meson.hpp"
#include "ammo.hpp"
#include "muzzle.hpp"
#include "beam.hpp"
#include "movies.hpp"
#include "monitor_view.hpp"
#include "energy_door.hpp"
#include "hall_monitor.hpp"
#include "hangar_slides.hpp"
#include "version_label.hpp"
#include "vr_menu.hpp"
#include "menu_style.hpp"
#include "vr_settings.hpp"
#include "comfort.hpp"
#include "mirror_picture.hpp"
#include "mirror_window.hpp"
#include "close_game.hpp"
#include "hit_shake.hpp"
#include "spotlight.hpp"
#include "hud_panel.hpp"
#include "hangar_probe.hpp"
#include "mutant_overlay.hpp"
#include "mutant_impact.hpp"
#include "mutant_spit.hpp"
#include "mutant_vision.hpp"
#include "sound.hpp"
#include "ui_cursor.hpp"
#include "reload.hpp"
#include "rifle.hpp"
#include "smp_selector.hpp"
#include "body.hpp"
#include "hazmat.hpp"
#include "physics.hpp"
#include "pair_time.hpp"
#include "gamestate.hpp"
#include "script_skip.hpp"
#include "grenade.hpp"
#include "focus.hpp"
#include "wheel.hpp"
#include "scanner.hpp"
#include "sight.hpp"
#include "stereo.hpp"
#include "xr_session.hpp"
#include "eye_check.hpp"
#include "catwalk.hpp"

#include <windows.h>
#include <d3d9.h>
#include <wrl/client.h>
#include "sleeve_shader.hpp"
using Microsoft::WRL::ComPtr;
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <set>
#include <MinHook.h>

namespace vr::hooks {
namespace {

// vtable slots, in declaration order from <d3d9.h> (IUnknown takes 0..2).
constexpr int kD3D9_CreateDevice               = 16;
constexpr int kDevice_Reset                    = 16;
constexpr int kDevice_Present                  = 17;
constexpr int kDevice_SetRenderTarget          = 37;
constexpr int kDevice_SetTransform             = 44;
constexpr int kDevice_SetVertexShaderConstantF = 94;
constexpr int kDevice_DrawPrimitive           = 81;
constexpr int kDevice_DrawIndexedPrimitive    = 82;

using CreateDevice_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD,
                                                   D3DPRESENT_PARAMETERS*, IDirect3DDevice9**);
using Reset_t        = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using Present_t      = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using SetRenderTarget_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, DWORD, IDirect3DSurface9*);
using SetTransform_t = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DTRANSFORMSTATETYPE, const D3DMATRIX*);
using SetVSConstF_t  = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, UINT, const float*, UINT);
using DrawPrim_t     = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
using DrawIndexed_t  = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);

CreateDevice_t o_CreateDevice = nullptr;
Reset_t        o_Reset        = nullptr;
Present_t      o_Present      = nullptr;
SetRenderTarget_t o_SetRenderTarget = nullptr;
SetTransform_t o_SetTransform = nullptr;
SetVSConstF_t  o_SetVSConstF  = nullptr;
DrawPrim_t     o_DrawPrim     = nullptr;
DrawIndexed_t  o_DrawIndexed  = nullptr;

bool g_minHookReady  = false;
bool g_d3dHooked     = false;
bool g_deviceHooked  = false;
bool g_loggedPresent = false;
thread_local monitor::Pass g_monitor;
mutant_overlay::Pass g_mutantOverlay;   // hud_MutantVision's look-down camera: drawn natively, as on a flat screen
bool g_mutantVisionDrawn = false;

// The retail mutation weapon calls this audio entry with the descriptor in
// EDX. Tap only its verified living-target call, preserving the native ABI.
void* g_nativeAudio = nullptr;
volatile LONG g_mutantImpactPending = 0;
bool g_mouthReady=false;
spit::Mouth g_hitMouth{};
void __cdecl CaptureMouth(const unsigned char* actor)
{
    __try { g_hitMouth=g_mouthReady ? spit::Snapshot(actor) : spit::Mouth{}; }
    __except (EXCEPTION_EXECUTE_HANDLER) { g_hitMouth={}; }
}
// Dual shotguns (beta v0.1.42, user Dec 19): each gun fired the double-blast
// sound. While the pair is held, the game's double-blast descriptor plays the
// single shotgun's fire instead. Every descriptor played with the pair is
// logged (first 24 names) so the swap can be checked against what the game
// really plays. g_dualShotguns is refreshed once per frame on the game thread.
volatile LONG g_dualShotguns = 0;
const char g_singleShotgunFire[] = "SHT_FIRE";
const char g_noSound[] = "";
const char* __cdecl SwapDualShotgunSound(const char* descriptor)
{
    if (!g_dualShotguns || !descriptor) return descriptor;
    __try {
        static char seen[24][32]{};
        static int seenCount = 0;
        if (seenCount < 24) {
            bool known = false;
            for (int i = 0; i < seenCount && !known; ++i) known = !std::strncmp(seen[i], descriptor, 31);
            if (!known) {
                std::strncpy(seen[seenCount], descriptor, 31);
                VR_LOG_INFO("Dual shotguns: game sound \"%s\" played.", seen[seenCount++]);
            }
        }
        if (!_stricmp(descriptor, "SHT_ALT_FIRE")) {
            static bool logged = false;
            if (!logged) VR_LOG_INFO("Dual shotguns: SHT_ALT_FIRE replaced with the single shotgun's SHT_FIRE.");
            logged = true;
            return g_singleShotgunFire;
        }
        // v0.1.44: the log showed the pair plays the plain SHT_Fire; the game
        // fires both guns' clips on one pull, so two land together (the
        // "double shot"). Keep the first, silence a second within 250 ms by
        // passing the empty descriptor the game itself plays harmlessly.
        // v0.1.45: the v0.1.44 log measured the second one 156-172 ms later
        // on every pull (just past the old 150 ms window); refire was >= 470 ms.
        if (!_stricmp(descriptor, "SHT_FIRE")) {
            static ULONGLONG last = 0;
            static int logged = 0;
            const ULONGLONG now = GetTickCount64();
            const bool echo = last && now - last < 250 && !muzzle::DualSecondShot();
            if (logged < 12) {
                ++logged;
                VR_LOG_INFO("Dual shotguns: SHT_Fire %s (%llu ms after the previous one).",
                            echo ? "silenced as the second gun's echo" : "played", last ? now - last : 0ull);
            }
            if (echo) return g_noSound;
            last = now;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return descriptor;
}

void __declspec(naked) NoteMutantImpact()
{
    __asm {
        pushfd
        cmp dword ptr [g_dualShotguns], 0
        je impactCheck
        pushad
        sub esp,128
        movups [esp],xmm0
        movups [esp+16],xmm1
        movups [esp+32],xmm2
        movups [esp+48],xmm3
        movups [esp+64],xmm4
        movups [esp+80],xmm5
        movups [esp+96],xmm6
        movups [esp+112],xmm7
        push edx
        call SwapDualShotgunSound
        add esp,4
        mov dword ptr [esp+128+20], eax   // pushad's saved EDX
        movups xmm0,[esp]
        movups xmm1,[esp+16]
        movups xmm2,[esp+32]
        movups xmm3,[esp+48]
        movups xmm4,[esp+64]
        movups xmm5,[esp+80]
        movups xmm6,[esp+96]
        movups xmm7,[esp+112]
        add esp,128
        popad
    impactCheck:
        cmp dword ptr [esp+4], 0048CD3Dh
        jne forward
        cmp edx, 00716518h
        jne forward
        pushad
        sub esp,128
        movups [esp],xmm0
        movups [esp+16],xmm1
        movups [esp+32],xmm2
        movups [esp+48],xmm3
        movups [esp+64],xmm4
        movups [esp+80],xmm5
        movups [esp+96],xmm6
        movups [esp+112],xmm7
        push esi
        call CaptureMouth
        add esp,4
        movups xmm0,[esp]
        movups xmm1,[esp+16]
        movups xmm2,[esp+32]
        movups xmm3,[esp+48]
        movups xmm4,[esp+64]
        movups xmm5,[esp+80]
        movups xmm6,[esp+96]
        movups xmm7,[esp+112]
        add esp,128
        popad
        mov dword ptr [g_mutantImpactPending], 1
    forward:
        popfd
        jmp dword ptr [g_nativeAudio]
    }
}

// The game thread tests the deadline even if Present stalls. Scale only
// the current instruction's operand, never the game's persistent settings.
void* g_gameTimeStep=nullptr;
bool g_impactReady=false;
const float g_impactRate=impact::kRate;
int __cdecl ImpactActive() { return impact::window.Active(GetTickCount()); }

// LockWorldBetweenEyes (beta v0.1.39, user Dec 19: enemies and mutants looked
// wrong in stereo). Alternate-frame stereo renders the right eye one game
// frame after the left, and the world kept moving in between: a running
// mutant shifted ~4 cm, over half the IPD, so it sat at a false depth. Run
// game time once per eye pair: the right-eye frame steps only RunGame's own
// 1 ms minimum and its remaining time is added to the next left-eye frame.
// [esp+14h] at 0x402EEB is this frame's seconds, already MAX(t, 0.001).
extern int g_eye;
// v0.9.10: also on during the elevator film over SteamVR (kLockFilm), whatever the setting.
// There the right eye keeps the left eye's camera and character poses while the lift, the
// guns and the crowd moved on: the lift was about 4 cm lower under its riders in one eye.
constexpr unsigned char kLockSetting = 1, kLockFilm = 2;
extern unsigned char g_lockWorldOn;
pair_time::Clock g_pairClock;
unsigned long g_pairSteps = 0, g_filmSteps = 0;
void __cdecl PairTimeStep(float* seconds)
{
    if (!stereo::IsActive())
    {
        g_pairClock = {};
        return;
    }
    const bool film = (g_lockWorldOn & kLockFilm) != 0;
    *seconds = g_pairClock.Step(*seconds, g_eye == 1, film ? pair_time::kFilmStep : pair_time::kGameStep);
    if (g_eye != 1)
        return;
    if (film)
        ++g_filmSteps;
    else if (++g_pairSteps == 1)
        VR_LOG_INFO("Stereo: game time now advances once per eye pair (LockWorldBetweenEyes=1).");
}

// v0.1.48 (user, Dec 19: dual shotguns and gloves misaligned since v0.1.39,
// fine in v0.1.38): v0.1.39 added the PairTimeStep call here but saved only
// xmm0. Its float code clobbered xmm1-7, which the game still uses after this
// instruction. Save all eight, and call PairTimeStep only with the lock on.
unsigned char g_lockWorldOn = 0;
void __declspec(naked) ImpactTimeStep()
{
    __asm {
        pushfd
        pushad
        sub esp,128
        movups [esp],xmm0
        movups [esp+16],xmm1
        movups [esp+32],xmm2
        movups [esp+48],xmm3
        movups [esp+64],xmm4
        movups [esp+80],xmm5
        movups [esp+96],xmm6
        movups [esp+112],xmm7
        cmp byte ptr [g_lockWorldOn], 0
        je noLock
        lea eax,[esp+0B8h]     // the game's [esp+14h] before our 164 bytes of saves
        push eax
        call PairTimeStep
        add esp,4
    noLock:
        call ImpactActive
        movups xmm0,[esp]
        movups xmm1,[esp+16]
        movups xmm2,[esp+32]
        movups xmm3,[esp+48]
        movups xmm4,[esp+64]
        movups xmm5,[esp+80]
        movups xmm6,[esp+96]
        movups xmm7,[esp+112]
        add esp,128
        test eax,eax
        jz normal
        mulss xmm0,dword ptr [g_impactRate]
    normal:
        popad
        popfd
        jmp dword ptr [g_gameTimeStep]
    }
}

void InstallMutantImpact()
{
    if (g_nativeAudio) return;
    const auto* image=reinterpret_cast<const BYTE*>(GetModuleHandleW(nullptr));
    constexpr BYTE audio[]={0x55,0x8B,0xEC,0x83,0xE4,0xF0,0x81,0xEC,0x84,0x00,0x00,0x00};
    constexpr BYTE call[]={0xF7,0x46,0x04,0x00,0x00,0x01,0x00,0x6A,0x00,0x6A,0x00,0x6A,0xFF,0x74,0x0C,
                           0x8D,0x44,0x24,0x1C,0x50,0xBA,0x18,0x65,0x71,0x00,0xEB,0x0A,
                           0x8D,0x4C,0x24,0x1C,0x51,0xBA,0x04,0x65,0x71,0x00,
                           0x6A,0x01,0x68,0x00,0x0C,0x94,0x00,0xE8,0x93,0x68,0x1A,0x00};
    bool cue=false,timeStep=false;
    __try {
        cue=reinterpret_cast<uintptr_t>(image)==0x400000 &&
            !std::memcmp(image+0x2335D0,audio,sizeof audio) &&
            !std::memcmp(image+0x8CD0C,call,sizeof call) &&
            !std::memcmp(image+0x316518,"Mut_Melee_Flesh",16);
        timeStep=cue && impact::Retail(image);
        g_mouthReady=cue && spit::Retail(image);
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_mouthReady=false; }
    if (!cue)
    {
        VR_LOG_WARN("Mutant melee: living-target audio call could not be verified.");
        return;
    }
    auto* target=const_cast<BYTE*>(image+0x2335D0);
    if (MH_CreateHook(target,&NoteMutantImpact,&g_nativeAudio)==MH_OK && MH_EnableHook(target)==MH_OK)
        VR_LOG_INFO("Mutant melee: impact sound follows the native living-target hit cue.");
    else {
        VR_LOG_WARN("Mutant melee: could not install the hit cue. Slow motion disabled.");
        return;
    }
    g_lockWorldOn = GetConfig().lockWorld ? kLockSetting : 0;
    auto* step=const_cast<BYTE*>(image+impact::kStepOffset);
    g_impactReady=timeStep && MH_CreateHook(step,&ImpactTimeStep,&g_gameTimeStep)==MH_OK &&
                  MH_EnableHook(step)==MH_OK;
    if (g_impactReady) VR_LOG_INFO("Mutant melee: verified %u ms of 20%% speed on contact.",impact::kDurationMs);
    else VR_LOG_WARN("Mutant melee: game clock hook unavailable. Keeping normal speed.");
    if (g_mouthReady) VR_LOG_INFO("Mutant melee: verified animated eye position for saliva droplets.");
    else VR_LOG_WARN("Mutant melee: could not verify the mouth position. Saliva disabled.");
}

int                g_eye   = 0;   // eye being rendered this frame (0 = left, 1 = right)
unsigned long long g_frame = 0;
int                g_menuStreak  = 0;   // consecutive frames without a 3D camera
int                g_sceneStreak = 0;   // consecutive frames with one
DWORD              g_gameThread  = 0;      // thread that created the device (crash log)
float              g_turnedLeft  = 0.0f;   // degrees turned with the right stick (log)
float              g_turnedRight = 0.0f;

// Right stick left/right: smooth turn (SmoothTurnSpeed) or snap turn (SnapTurn).
// Turning changes the body yaw the scene is rendered with; head aim then
// brings the game's own yaw along.
void HandleTurning(const xr::ControllerInput& in)
{
    // One yaw increment per locked pair, before rendering its first eye.
    if (g_eye == 1 && GetConfig().lockCamera)
        return;
    static LARGE_INTEGER last = {};
    static bool snapArmed = true;
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    float dt = last.QuadPart ? static_cast<float>(now.QuadPart - last.QuadPart) / static_cast<float>(frequency.QuadPart)
                             : 0.0f;
    last = now;
    if (stereo::ViewStepSeconds() > 0.f)
        dt = stereo::ViewStepSeconds();
    else if (dt > 0.1f)
        dt = 0.f;

    if (!stereo::HeadAimActive())
        return;
    const Config& config = GetConfig();
    const float x = in.stick[1][0], y = in.stick[1][1];
    const float degToRad = 0.01745329f;

    if (config.snapTurnDegrees > 0.0f)
    {
        if (snapArmed && std::fabs(x) > 0.7f && std::fabs(x) > std::fabs(y))
        {
            stereo::TurnBody((x > 0.0f ? 1.0f : -1.0f) * config.snapTurnDegrees * degToRad);
            comfort::NoteTurn();
            snapArmed = false;
        }
        else if (!snapArmed && std::fabs(x) < 0.3f)
        {
            snapArmed = true;
        }
        return;
    }

    // Pressing the stick (crouch) or flicking it up/down (weapon change) easily
    // tips it sideways: no turning while it is pressed, for a moment after, or
    // until it has come back to the middle after a flick.
    static DWORD quietUntil = 0;
    static bool  flicked    = false;
    const DWORD  tick       = GetTickCount();
    if (in.stickClick[1] || wheel::IsOpen() || (config.weaponWheel && in.grip[1]))
        quietUntil = tick + 400;
    if (std::fabs(y) > 0.6f && std::fabs(y) > std::fabs(x))
        flicked = true;
    else if (flicked && std::fabs(x) < 0.25f && std::fabs(y) < 0.25f)
        flicked = false;
    if (in.stickClick[1] || static_cast<LONG>(tick - quietUntil) < 0 || flicked)
        return;

    const float deadzone = config.turnDeadzone;
    if (std::fabs(x) <= deadzone || std::fabs(y) > std::fabs(x))
        return;
    const float amount = (std::fabs(x) - deadzone) / (1.0f - deadzone) * (x > 0.0f ? 1.0f : -1.0f);
    const float radians = amount * config.smoothTurnSpeed * degToRad * dt;
    stereo::TurnBody(radians);
    comfort::NoteTurn();
    (radians > 0.0f ? g_turnedRight : g_turnedLeft) += std::fabs(radians) / degToRad;
}

// In-game cutscene: the game hides the player's arms whenever it takes the camera
// over (player::OnRender: cinema on, or "Hide Player Arms"), and a cutscene camera
// is a camera object away from the player's head (player::ComputeView: SetV2W of
// the cinema camera). The decontamination walk keeps the camera at the player's
// eyes: that stays around you (with no body). A few frames of hysteresis.
// With the game's own flags (gamestate), which is the normal case: EVERY camera
// takeover goes on the screen as a 3D film -- a cutscene (with or without its own
// camera, the decontamination intro included) and a scripted look -- until the
// player has control again. The camera-distance guess below is only the fallback
// for when the flags can't be read.
// Defined with the draw hooks below (also used in Present for the body).
IDirect3DDevice9* g_drawDevice = nullptr;
void UploadBones(UINT startRegister, const float* data, UINT count);
HRESULT DrawIndexedRaw(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, INT baseVertex, UINT minIndex, UINT numVertices,
                       UINT startIndex, UINT primitiveCount);

const char* g_scriptReturn=nullptr;
bool g_elevatorFilm = false;
bool g_mcripFilm = false;
catwalk::Filter g_catwalk, g_deck;
DWORD g_scriptTimeout=5000;
DWORD g_skipProbeAt = 0;

void UpdateCinema()
{
    static int  on = 0, off = 0;
    static bool loggedWhy = false;
    bool candidate = false;
    float camera[3], feet[3];
    const bool allowed = GetConfig().cutsceneScreen && !xr::IsMenuMode() && stereo::IsActive();
    if (gamestate::Valid())
    {
        candidate = allowed && !gamestate::PlayerHasControl();
        if (candidate && !stereo::CinemaActive() && !loggedWhy)
        {
            loggedWhy = true;
            VR_LOG_INFO("Cutscene: the game took the camera over (%s) -> virtual screen.",
                        gamestate::CinemaOn() ? (gamestate::CinemaCamera(camera) ? "cutscene with its own camera"
                                                                                 : "cutscene at the player's view")
                                              : "scripted look");
        }
    }
    else if (allowed && !stereo::GameArmsShown() && stereo::GetGameCameraPosition(camera) &&
             physics::GetPlayerFeet(feet))
    {
        const float dx = camera[0] - feet[0], dz = camera[2] - feet[2], up = camera[1] - feet[1];
        const float away = std::sqrt(dx * dx + dz * dz);
        candidate = away > 90.0f || up < 60.0f || up > 240.0f;
        if (candidate && !stereo::CinemaActive() && !loggedWhy)
        {
            loggedWhy = true;
            VR_LOG_INFO("Cutscene: game camera %.0f cm from the player's feet across, %.0f cm above them.", away, up);
        }
    }
    on  = candidate ? on + 1 : 0;
    off = candidate ? 0 : off + 1;
    if (g_eye != 0)
        return;   // switch only between eye pairs, so both eyes of a pair match
    bool scriptReady=false;
    if (g_scriptReturn) {
        const DWORD elapsed=GetTickCount()-g_skipProbeAt;
        if (!allowed || !gamestate::Valid() || !stereo::CinemaActive() || elapsed>g_scriptTimeout) {
            VR_LOG_WARN("Cutscene: couldn't confirm control after the %s skip within this scene.",g_scriptReturn);
            g_scriptReturn=nullptr;
        } else if (gamestate::PlayerHasControl()) {
            scriptReady=true;
            VR_LOG_INFO("Cutscene: control returned %lu ms after the %s skip. Restoring stereo now.",
                        elapsed,g_scriptReturn);
            g_scriptReturn=nullptr;
        }
    }
    if (!stereo::CinemaActive() && on >= 6)
        stereo::SetCinema(true);
    else if (stereo::CinemaActive() && (scriptReady || off >= 10 || !GetConfig().cutsceneScreen ||
             (gamestate::ReturningFromRescue() && gamestate::PlayerHasControl())))
        stereo::SetCinema(false);
    if (!stereo::CinemaActive() && !candidate)
        loggedWhy = false;
    xr::SetCinemaMode(stereo::CinemaActive());
}

// The prompt owns A (and X) through release, including the return to gameplay.
unsigned g_skipProbeSamples = 0;

void HandleMovieSkip(xr::ControllerInput& in, bool polled)
{
    constexpr DWORD kSkipHoldMs = 1200;
    static DWORD holdStart=0, lastPoll=0, sceneStart=0;
    static bool holding=false, wasDown=false, swallowX=false, swallowA=false;
    static int enterFrames=0;
    static uint64_t previousGuid=0;
    static unsigned previousMovie=0;
    static int previousKind=-1;
    const DWORD now=GetTickCount();
    uint64_t guid=0;
    // Most scenes need a separate camera and a playing cinema object.
    // The five scripted Edgar conversations use the player's own view.
    const bool takeover = stereo::CinemaActive() && gamestate::CinemaOn();
    float cinemaCam[3];
    const bool ownCamera = takeover && gamestate::CinemaCamera(cinemaCam);
    bool reliable=false;
    const int playing=takeover ? gamestate::ActiveCinemas(&guid,&reliable) : 0;
    const unsigned movie=movies::SkipSource();

    int kind = !takeover ? -1 : (ownCamera ? 2 : 0) + (playing > 0 ? 1 : 0);
    const char* edgarName=kind==0 ? gamestate::EdgarDialog(guid,false) : nullptr;
    if (edgarName) kind=4;
    static script::State shot;
    const char* shotName=nullptr;
    if ((kind==0 || kind==2) && reliable && !movie && !xr::IsMenuMode()) {
        if (gamestate::ScriptedScene(shot,now,false)) {
            kind=5;
            guid=shot.scene->trigger;
            shotName=shot.scene->steps[shot.step].name;
        }
    } else shot={};
    // NoSkipCutscenes (user, Dec 10: the glass-mutant scene after the grenades should play as
    // the original game did): a listed cinema keeps no prompt and can't be skipped, so its own
    // markers and fades run on the game's timeline.
    static char cinemaName[72] = {};
    static bool locked = false;
    static uintptr_t previousTrigger=0;
    static unsigned previousVoice=0,previousStep=0;
    const bool newScene=kind!=previousKind || guid!=previousGuid ||
        (shotName && (shot.trigger!=previousTrigger || shot.voice!=previousVoice || shot.step!=previousStep));
    previousTrigger=shot.trigger;
    previousVoice=shot.voice;
    previousStep=shot.step;
    previousGuid=guid;
    previousKind=kind;
    if (newScene) sceneStart=now;
    if (kind>=3 && newScene)
    {
        int markers = -1;
        float seconds = -1.0f;
        if (edgarName || shotName)
            strcpy_s(cinemaName,edgarName ? edgarName : shotName);
        else if (!gamestate::PlayingCinemaName(cinemaName, sizeof(cinemaName), &markers, &seconds))
            cinemaName[0] = 0;
        // User, Dec 18: the game's last in-engine cutscene, the core explosion (EXIT), always
        // plays in full, whatever the ini lists. The Theta scene (ASCEND3) stays skippable.
        static const char* const kAlwaysPlay[] = { "SEQ_GRZ_COREBLOW" };
        locked = false;
        for (const char* name : kAlwaysPlay)
            locked = locked || _stricmp(cinemaName, name) == 0;
        // Entries: part of a cinema's name, or "M@S" = M action markers and about S seconds long
        // (within 2 s), for cinemas without a name (the glass-mutant scene: 2@33).
        const char* list = GetConfig().noSkipCutscenes;
        char item[72];
        for (const char* p = list; *p && !locked;)
        {
            unsigned n = 0;
            while (*p == ' ' || *p == ',') ++p;
            while (*p && *p != ',' && n + 1 < sizeof(item)) item[n++] = *p++;
            while (n && item[n - 1] == ' ') --n;
            item[n] = 0;
            if (!n)
                continue;
            int wantMarkers = -1;
            float wantSeconds = -1.0f;
            if (std::sscanf(item, "%d@%f", &wantMarkers, &wantSeconds) == 2)
                locked = markers == wantMarkers && seconds > 0.0f && std::fabs(seconds - wantSeconds) <= 2.0f;
            else {
                auto matches=[&](const char* name) {
                    for (const char* h=name; *h; ++h)
                        if (_strnicmp(h,item,n)==0) return true;
                    return false;
                };
                locked=matches(cinemaName);
                // A single hold can finish multiple lines. Protect the
                // entire sequence if the user excluded any one of them.
                if (shotName)
                    for (const auto& step:shot.scene->steps)
                        if (step.name && matches(step.name)) locked=true;
            }
        }
        if (shotName)
            VR_LOG_INFO("Scripted scene in %s: %s. %s",shot.scene->level,shotName,
                        locked ? "Skip disabled by NoSkipCutscenes." : "Hold A to skip.");
        else if (edgarName)
            VR_LOG_INFO("Edgar dialogue: %s. %s",edgarName,locked ? "Skip disabled by NoSkipCutscenes." : "Hold A to skip.");
        else
            VR_LOG_INFO("Cutscene: name \"%s\", %d action marker(s), %.1f s long%s.", cinemaName[0] ? cinemaName : "",
                        markers, seconds, locked ? " - in NoSkipCutscenes: plays as the game made it, no skip" : "");
    }
    // After a skip or the last marker the cinema stops playing, but its scene is
    // drawn for another second. Stay on until that picture is gone.
    const bool elevator = xr::IsSteamVR() && (kind>=3 ? _stricmp(cinemaName,"SEQ_BLUSL0_ELEVATOR")==0
                                                      : g_elevatorFilm && stereo::CinemaActive());
    // Ten rejected camera pairs in 300 frames in this Steam Link shot.
    // Use the elevator's verified time step only while the named camera
    // runs. Keep the cut/teleport guard, controls and NPC handling intact.
    const bool mcrip = xr::IsSteamVR() && kind==3 && !locked && _stricmp(cinemaName,"SEQ_BLUSL1_MCRIP")==0;
    if (elevator != g_elevatorFilm || mcrip != g_mcripFilm)
    {
        if (g_mcripFilm || g_elevatorFilm)
            VR_LOG_INFO("%s: the world was held still for the right eye in %lu frames%s.",
                        g_elevatorFilm ? "Elevator" : "SEQ_BLUSL1_MCRIP",
                        g_filmSteps, g_impactReady ? "" : " (game clock hook unavailable)");
        g_lockWorldOn = static_cast<unsigned char>((g_lockWorldOn & kLockSetting) | ((elevator || mcrip) ? kLockFilm : 0));
        g_pairClock = {};
        g_filmSteps = 0;
        g_mcripFilm = mcrip;
        if (mcrip) VR_LOG_INFO("SteamVR film: pairing camera time in SEQ_BLUSL1_MCRIP.");
    }
    if (elevator != g_elevatorFilm)
    {
        if (elevator)
            VR_LOG_INFO("Elevator: all six walkways drawn, solid floors on 3-6.");
        else {
            VR_LOG_INFO("Elevator: lower floors %s (%u levels, %u left / %u right, %u needed depth writes), "
                        "chain-link panels %s (%u levels, %u left / %u right, %u needed depth writes).",
                        g_deck.Status(), g_deck.levels, g_deck.draws[0], g_deck.draws[1], g_deck.noDepthWrites,
                        g_catwalk.Status(), g_catwalk.levels, g_catwalk.draws[0], g_catwalk.draws[1], g_catwalk.noDepthWrites);
            for (unsigned i=2;i<=6;++i) {
                const auto& v=g_deck.visibility[i];
                VR_LOG_INFO("Elevator: walkway %u grating draws, %u left / %u right in %u pairs, "
                            "%u one-eye pairs, %u single-pair gaps.",
                            i,g_deck.byDeck[i][0],g_deck.byDeck[i][1],v.pairs,v.oneEye,v.gaps);
            }
            g_deck.pixels.Poll();
            for (unsigned i=3;i<=6;++i) {
                auto& l=g_deck.pixels.track[i][0]; auto& r=g_deck.pixels.track[i][1];
                g_deck.pixels.Finish(l); g_deck.pixels.Finish(r);
                VR_LOG_INFO("Elevator: walkway %u visible floor, most %lu left / %lu right pixels in %u / %u frames, "
                            "sudden changes %u / %u (first at frame %u / %u of %u), %u samples missed.",
                            i,l.most,r.most,l.frames,r.frames,l.jumps,r.jumps,l.firstJump,r.firstJump,g_deck.frame,g_deck.pixels.missed);
            }
            for (unsigned i=1;i<=7;++i) {
                const auto& p=i<7 ? g_deck.passes[i] : g_catwalk.passes[2];
                VR_LOG_INFO("Elevator: %s %u passes: %u solid, %u blended (last %lu/%lu), %u without cutout, %u depth only, "
                            "%u game shader(s) used %u/%u/%u/%u/%u/%u, %u other.",
                            i<7 ? "walkway" : "cage doors on", i<7 ? i : 2u, p.solid, p.blended, p.source, p.destination,
                            p.noTest, p.noColour, p.Shaders(), p.uses[0],p.uses[1],p.uses[2],p.uses[3],p.uses[4],p.uses[5],p.more);
            }
            g_catwalk = {}; g_deck = {};
        }
        g_elevatorFilm = elevator;
        stereo::WatchLift(elevator);
    }
    if (kind>=3 && locked)
        kind = 2;
    const bool edgar=kind==4;
    const bool scripted=kind==5;
    static bool rescueExpired=false, lastRescue=false;
    if (newScene) rescueExpired=false;
    const bool rescue=!movie && kind==3 && playing==1 && !rescueExpired && gamestate::RescueAvailable(rescueExpired);
    const bool grayScene=kind==3 && guid==gamestate::kGrayShieldCinema;
    const bool grayReady=!grayScene || gamestate::GrayShieldSkipReady();
    static bool previousGrayReady=false;
    const bool cinema=!movie && (edgar || scripted || (kind==3 && grayReady &&
        (rescue || gamestate::CrispyCamera() || now-sceneStart>=1000)));
    // The three-victim rescue stays available until the fourth shot.
    // Leave the usual hold-to-skip control independent of the rescue.
    movies::NoteCinema(cinema && !rescueExpired,rescue);
    if ((newScene || (grayScene && grayReady && !previousGrayReady)) && takeover && !edgarName && !shotName)
        VR_LOG_INFO("Cutscene: %d cinema object(s) playing. %s",playing,
                    rescue ? "Press A to rescue the scientists." : cinema ? "Hold A to skip." : "No skip available.");
    previousGrayReady=grayScene && grayReady;
    const bool changed=movie!=previousMovie || (!movie && (newScene || rescue!=lastRescue));
    previousMovie=movie;
    lastRescue=rescue;
    // A fresh right A press rescues immediately. Other prompts still require a hold.
    const bool a=polled && in.primary[1];
    const bool eligible=(movie && !movies::MovieSkipLocked()) || cinema;
    // A real zero timestamp is valid. Rounding an even tick UP caused
    // unsigned subtraction to look like a full hold on the first frame.
    if (changed || !eligible || !a || now-lastPoll>250) holding=false;
    if (eligible && a && !wasDown && !swallowA) {
        holding=true;
        holdStart=now;
    }
    if (polled) {
        wasDown=a;
        lastPoll=now;
        if (!in.primary[0]) swallowX=false;
        if (!in.primary[1]) swallowA=false;
    }
    if (movie || kind==3 || edgar || scripted) {
        swallowX|=in.primary[0];
        swallowA|=in.primary[1];
        in.confirm=false;
        if (movie) in.click=in.back=in.pause=false;
    }
    if (swallowX) in.primary[0]=false;
    if (swallowA) in.primary[1]=false;
    if (swallowX || swallowA) in.confirm=in.primary[0] || in.primary[1];

    const DWORD held=holding ? now-holdStart : 0;
    if (holding && (rescue || held>=kSkipHoldMs)) {
        holding=false;
        if (movie==1) {
            enterFrames=8;
            VR_LOG_INFO("Loading screen: A held. Sending Enter.");
        } else if (movie) {
            movies::RequestSkip();
        } else {
            VR_LOG_INFO("Cutscene: %s requested after %lu ms.",rescue ? "Rescue" : "Skip",held);
            const bool skipped=scripted ? gamestate::ScriptedScene(shot,now,true) :
                edgar ? gamestate::EdgarDialog(guid,true)!=nullptr : gamestate::SkipCinemas(rescue)>0;
            if (skipped) {
                g_skipProbeAt=now;
                g_skipProbeSamples=0;
                // Some closing sequences include a walk to a keypad.
                g_scriptTimeout=scripted ? 15000 : 5000;
                g_scriptReturn=scripted ? shotName : edgar ? edgarName :
                    (playing==1 && guid==gamestate::kBurialGate ? "turret gate" : nullptr);
            }
            movies::NoteCinema(false);
        }
        xr::PulseHand(1,.5f,.025f);
    }
    movies::SetSkipProgress(holding ? float(held)/kSkipHoldMs : 0.f);
    if (movie!=1) enterFrames=0;
    if (enterFrames>0) { --enterFrames; in.confirm=true; }
}
void ProbeFrameAfterSkip(IDirect3DDevice9* device)
{
    if (!g_skipProbeAt || g_skipProbeSamples >= 3)
        return;
    const DWORD elapsed = GetTickCount()-g_skipProbeAt;
    constexpr DWORD sampleTimes[] = {1700,4800,8000};
    if (elapsed < sampleTimes[g_skipProbeSamples])
        return;
    ++g_skipProbeSamples;
    IDirect3DSurface9 *back = nullptr, *reduced = nullptr, *readback = nullptr;
    D3DSURFACE_DESC desc{};
    constexpr UINT extent = 16;
    const bool ready = SUCCEEDED(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&back)) && back &&
        SUCCEEDED(back->GetDesc(&desc)) && (desc.Format == D3DFMT_X8R8G8B8 || desc.Format == D3DFMT_A8R8G8B8) &&
        SUCCEEDED(device->CreateRenderTarget(extent,extent,desc.Format,D3DMULTISAMPLE_NONE,0,FALSE,&reduced,nullptr)) &&
        SUCCEEDED(device->CreateOffscreenPlainSurface(extent,extent,desc.Format,D3DPOOL_SYSTEMMEM,&readback,nullptr)) &&
        SUCCEEDED(device->StretchRect(back,nullptr,reduced,nullptr,D3DTEXF_LINEAR)) &&
        SUCCEEDED(device->GetRenderTargetData(reduced,readback));
    D3DLOCKED_RECT lock{};
    if (ready && SUCCEEDED(readback->LockRect(&lock,nullptr,D3DLOCK_READONLY)))
    {
        unsigned lit = 0;
        for (UINT y=0;y<extent;++y)
        {
            const auto* row = static_cast<const BYTE*>(lock.pBits)+y*lock.Pitch;
            for (UINT x=0;x<extent;++x)
                if (row[4*x]>8 || row[4*x+1]>8 || row[4*x+2]>8)
                    ++lit;
        }
        readback->UnlockRect();
        VR_LOG_INFO("Cutscene skip: after %.1f seconds the game back buffer has %u of %u lit samples (cinema %d, menu %d).",
                    elapsed*.001f,lit,extent*extent,stereo::CinemaActive()?1:0,xr::IsMenuMode()?1:0);
        if (g_skipProbeSamples >= 2 && lit == 0 && !stereo::CinemaActive() && !xr::IsMenuMode())
        {
            if (gamestate::RecoverBlackFadeAfterSkip())
            {
                VR_LOG_INFO("Cutscene skip: released a completed opaque black fade after control returned.");
                g_skipProbeAt = 0;
            }
            else
                VR_LOG_INFO("Cutscene skip: game frame is black, but no completed black fade could be released.");
        }
        else if (g_skipProbeSamples >= 2 && lit > 0)
            g_skipProbeAt = 0;
    }
    else
        VR_LOG_INFO("Cutscene skip: back-buffer sample unavailable.");
    if (readback) readback->Release();
    if (reduced) reduced->Release();
    if (back) back->Release();
}
// D3D9 allows at most 256 float constants for vs_3_0.
constexpr UINT kMaxVSConstants = 256;
float g_vsScratch[kMaxVSConstants * 4];

const char* FormatName(D3DFORMAT format)
{
    switch (format)
    {
    case D3DFMT_A8R8G8B8:    return "A8R8G8B8";
    case D3DFMT_X8R8G8B8:    return "X8R8G8B8";
    case D3DFMT_R5G6B5:      return "R5G6B5";
    case D3DFMT_X1R5G5B5:    return "X1R5G5B5";
    case D3DFMT_A2R10G10B10: return "A2R10G10B10";
    case D3DFMT_UNKNOWN:     return "UNKNOWN";
    default:                 return "other";
    }
}

bool EnsureMinHook()
{
    if (g_minHookReady)
        return true;
    const MH_STATUS status = MH_Initialize();
    if (status != MH_OK && status != MH_ERROR_ALREADY_INITIALIZED)
    {
        VR_LOG_ERROR("MinHook: MH_Initialize failed: %s", MH_StatusToString(status));
        return false;
    }
    g_minHookReady = true;
    VR_LOG_INFO("MinHook initialized.");
    return true;
}

template <typename T>
bool HookSlot(void* object, int slot, T detour, T* original, const char* name)
{
    void** vtable = *reinterpret_cast<void***>(object);
    void*  target = vtable[slot];

    MH_STATUS status = MH_CreateHook(target, reinterpret_cast<LPVOID>(detour), reinterpret_cast<LPVOID*>(original));
    if (status != MH_OK)
    {
        VR_LOG_ERROR("MinHook: could not hook %s (vtable[%d] @ %p): %s", name, slot, target, MH_StatusToString(status));
        return false;
    }
    status = MH_EnableHook(target);
    if (status != MH_OK)
    {
        VR_LOG_ERROR("MinHook: could not enable %s hook: %s", name, MH_StatusToString(status));
        return false;
    }
    VR_LOG_INFO("Hooked %s (vtable[%d] @ %p)", name, slot, target);
    return true;
}

// ---------------------------------------------------------------------------
// Desktop mirror: the left eye on every frame, in its true shape (mirror_picture.hpp).
// ---------------------------------------------------------------------------
mirror_picture::Mirror g_mirror;
float g_mirrorCentre[2], g_mirrorSpan[2];   // the left eye's view, noted when it is captured

void SteadyMirror(IDirect3DDevice9* device, int eye, bool film)
{
    const float aspect = mirror_window::Aspect();
    if (!g_mirror.Show(device, eye, film ? nullptr : g_mirrorCentre, film ? nullptr : g_mirrorSpan, aspect) || film)
        return;
    static RECT logged{};
    const RECT& part = g_mirror.Part();
    if (eye == 0 && !EqualRect(&logged, &part))
    {
        static int lines = 0;
        logged = part;
        if (++lines <= 20)
            VR_LOG_INFO("Mirror: the desktop window shows the left eye on every frame, undistorted: %ldx%ld of its image, from %ld,%ld.",
                        part.right - part.left, part.bottom - part.top, part.left, part.top);
    }
}
// ---------------------------------------------------------------------------
// IDirect3DDevice9::Present: end of every game frame (eng_PageFlip,
// d3deng.cpp:1062). Drives the OpenXR frame loop and the alternate-frame eyes.
// ---------------------------------------------------------------------------
HRESULT STDMETHODCALLTYPE Hook_Present(IDirect3DDevice9* device, const RECT* sourceRect, const RECT* destRect,
                                       HWND destWindow, const RGNDATA* dirtyRegion)
{
    ++g_frame;
    const bool mutantVisionDrawn = g_mutantVisionDrawn;
    g_mutantVisionDrawn = false;
    g_monitor.feed=monitor::Feed::None;
    g_mutantOverlay.active=false;
    movies::NotePresentThread();   // a level-loading slideshow comes from the game's background renderer
    ProbeFrameAfterSkip(device);
    const Config& config = GetConfig();
    menu_style::OnFrame(device, !config.enableXR || xr::IsMenuMode());
    int mirrorEye = -1;   // which eye this frame rendered, for the desktop mirror
    bool mirrorFilm = false;   // a cutscene: already in the screen's shape

    if (!g_loggedPresent)
    {
        g_loggedPresent = true;
        VR_LOG_INFO("Present hook: first frame presented.");
    }

    if (config.enableXR)
    {
        xr::PollEvents();

        if (xr::IsRunning())
        {
            // Menu detection: the frame drew the UI with the state manager's
            // menu camera, or set no game camera (loading). A few frames of
            // hysteresis avoid flicker.
            const bool menuFrame = stereo::ConsumeFrameIsMenu();
            if (config.menuQuad)
            {
                g_menuStreak  = menuFrame ? g_menuStreak + 1 : 0;
                g_sceneStreak = menuFrame ? 0 : g_sceneStreak + 1;
                if (!xr::IsMenuMode() && g_menuStreak >= 3)
                    xr::SetMenuMode(true);
                else if (xr::IsMenuMode() && g_sceneStreak >= 2)
                    xr::SetMenuMode(false);
            }

            if (xr::FrameBegun())
            {
                if (xr::IsMenuMode())
                {
                    // Flat screen: one capture per frame, no alternate eyes.
                    xr::CaptureMenu(device);
                    xr::EndFrame();
                    g_eye = 0;
                }
                else if (config.enableStereo)
                {
                    // The frame just rendered used eye g_eye (if stereo was active).
                    const bool stereoFrame = stereo::CanCaptureEye();
                    if (stereoFrame && !g_eye) {
                        static hangar::ArrivalProbe probe;
                        float feet[3]; bool arrived=false;
                        if (gamestate::ReadHangarRestore(feet,arrived))
                            probe.Observe(device,feet,arrived,GetTickCount64());
                    }
                    if (stereoFrame)
                        hall_monitor::AfterFrame(device,g_eye,g_frame-1);
                    if (stereoFrame && stereo::CinemaActive())
                    {
                        // Cutscene film: the game's image only (no hands, crosshair or reticles).
                        if (g_elevatorFilm) g_deck.EndEye(g_eye);
                        xr::CaptureEye(device, g_eye);
                        mirrorEye = g_eye;
                        mirrorFilm = true;
                    }
                    else if (stereoFrame)
                    {
                        const bool mutantView=mutantVisionDrawn || gamestate::HoldsMutation();
                        if (mutantView)
                        {
                            float centre[2], span[2];
                            stereo::EyeForwardUV(centre,span);
                            mutant_vision::Apply(device,o_SetRenderTarget,stereo::FrameNumber(),config.mutantVision,
                                                 xr::DisplayTimeNs(),centre,span);
                        }
                        energy_door::Draw(device);   // scenery: the shield before the second generator
                        // Into this eye's image, before it is captured: probe where the gun
                        // points (before our own objects), the magazines, then the crosshair.
                        sight::CaptureScope(device);
                        sight::Probe(device);
                        // The body, if no character was drawn in this eye image (none
                        // gives it a camera before you hold a weapon).
                        g_drawDevice = device;
                        body::DrawIfMissing(device, &UploadBones, &DrawIndexedRaw);
                        if (config.body == BodyMode::HazmatResponder)
                            hazmat::Draw(device, o_SetTransform);
                        if (GetConfig().armCaps)
                        {
                            // Solid joints over the sleeves' open ends and the elbow / wrist seams.
                            float centres[6][3], radii[6];
                            const int n = stereo::GetArmJoints(centres, radii, 6);
                            sight::Sphere caps[6];
                            for (int i = 0; i < n; ++i)
                            {
                                std::memcpy(caps[i].centre, centres[i], sizeof(caps[i].centre));
                                caps[i].radius = radii[i] * 0.95f;
                                caps[i].color  = 0x3C3F42;
                            }
                            sight::DrawSpheres(device, caps, n);
                        }
                        {
                            // The body's rigid arm pieces: black joints over the elbow and wrist gaps.
                            float centres[4][3], radii[4];
                            const int n = body::GetArmJoints(centres, radii, 4);
                            sight::Sphere joints[4];
                            for (int i = 0; i < n; ++i)
                            {
                                std::memcpy(joints[i].centre, centres[i], sizeof(joints[i].centre));
                                joints[i].radius = radii[i];
                                joints[i].color  = 0x0C0C0D;
                            }
                            if (n > 0)
                                sight::DrawSpheres(device, joints, n);
                        }
                        grenade::Draw(device);
                        reload::Draw(device);
                        meson::Draw(device);            // alien handle under the Meson
                        if (spit::spray.active) sight::DrawSaliva(device);
                        wheel::DrawObjectives(device);
                        focus::Draw(device);            // one reticle on a usable item
                        wheel::Draw(device);            // weapon wheel (right grip held)
                        if (!sight::DrawScope(device)) {
                            sight::DrawCrosshair(device);
                            sight::DrawLens(device, stereo::GetZoom());
                        }
                        comfort::DrawVignette(device);   // VR SETTINGS: while moving or turning
                        hud_panel::Capture(device, g_eye);   // the HUD image to its panel
                        xr::CaptureEye(device, g_eye);
                        mirrorEye = g_eye;
                        if (!g_eye)
                            stereo::EyeForwardUV(g_mirrorCentre, g_mirrorSpan);
                        if (config.eyeCheck && xr::IsSteamVR())
                        {
                            if (const int pair = eye_check::AfterEye(device, g_eye, GetTickCount(), ExeDirectory()))
                            {
                                float a[3] = {}, b[3] = {};
                                const bool ok = stereo::RenderEyePosition(0, a) && stereo::RenderEyePosition(1, b);
                                VR_LOG_INFO("Eye check: pair %d saved (vr_eye_%d_left/right.bmp) | drawn from %s left (%.4f, %.4f, %.4f), "
                                            "right (%.4f, %.4f, %.4f) m.", pair, pair, ok ? "eye positions" : "headset positions",
                                            a[0], a[1], a[2], b[0], b[1], b[2]);
                            }
                        }
                    }

                    if (!stereoFrame || g_eye == 1)
                    {
                        xr::EndFrame();   // submits both eyes, or an empty frame
                        g_eye = 0;
                    }
                    else
                    {
                        g_eye = 1;        // next game frame renders the right eye
                    }
                }
                else
                {
                    // Mono test mode: same image to both eyes every frame.
                    xr::CaptureEye(device, 0);
                    xr::CaptureEye(device, 1);
                    xr::EndFrame();
                }
            }

            if (!xr::FrameBegun() && xr::BeginFrame())
            {
                EyePose poses[2];
                if (xr::GetEyePoses(poses))
                    stereo::SetEyePoses(poses, xr::IsSteamVR());
                else
                    stereo::InvalidatePoses();
                g_eye = 0;
            }

            stereo::SetActiveEye(g_eye, xr::ShouldRender() && !xr::IsMenuMode(), xr::DisplayTimeNs());

            // Motion controllers -> keyboard / mouse (menus, pause)
            xr::ControllerInput controllers;
            const bool controllersPolled = xr::PollControllers(controllers);
            stereo::SetHandPoses(controllers.handValid, controllers.handOrientation, controllers.handPosition);
            // ...and with the scanner out (user test Dec 9: two blue bracket crosshairs while scanning -
            // the game's flat aim reticle, drawn at the centre of each eye's image).
            sight::BeginFrame((stereo::HandAimActive() || (gamestate::Valid() && gamestate::HoldsScanner() == 1)) && !xr::IsMenuMode());
            gamestate::Update();
            HandleMovieSkip(controllers, controllersPolled);
            const bool impactHit=InterlockedExchange(&g_mutantImpactPending,0) && gamestate::HoldsMutation();
            if (impactHit)
            {
                sound::Play(sound::Effect::MutantImpact);
                VR_LOG_INFO("Melee: native living-target contact, playing reinforced hit.");
            }
            UpdateCinema();
            // Start the escape only in the live stereo world, after both
            // the game's camera takeover and the VR film screen are gone.
            if (!stereo::CinemaActive() && !xr::IsMenuMode() && !movies::IsLoadingScreen())
                gamestate::UpdateRescue();
            // Eye height (user, Dec 10): the first time gameplay has control this session, your
            // eye height right then becomes the game's (a recentre locks it again by itself).
            {
                static bool s_heightLocked = false;
                if (!s_heightLocked && gamestate::Valid() && gamestate::PlayerHasControl() && !stereo::CinemaActive() &&
                    !xr::IsMenuMode())
                {
                    s_heightLocked = true;
                    xr::LockEyeHeight("at the start of gameplay");
                }
                // Seated (VR SETTINGS): posture shifts between sessions of play, so the height
                // is locked again each time gameplay resumes after a menu, film or load.
                static bool s_wasPlaying = false;
                const bool playing = gamestate::Valid() && gamestate::PlayerHasControl() && !stereo::CinemaActive() &&
                                     !xr::IsMenuMode() && !movies::IsLoadingScreen();
                if (playing && !s_wasPlaying && s_heightLocked && GetConfig().seated)
                    xr::LockEyeHeight("for seated play");
                s_wasPlaying = playing;
            }
            // While the game has the camera (cutscene, scripted look) the controllers don't
            // steer it: a scripted camera turning the game's view must not teach the aim anything.
            const bool crouchScene = config.gameControls && !xr::IsMenuMode() && !stereo::CinemaActive();
            const bool gameplay = crouchScene && stereo::IsActive() && gamestate::PlayerHasControl();
            if (g_impactReady && (impactHit || impact::window.owner)) {
                const bool eligible=gameplay && !movies::IsLoadingScreen() && !wheel::Unarmed() &&
                                    gamestate::Valid() && gamestate::HoldsMutation();
                const DWORD tick=GetTickCount();
                impact::window.Update(tick,eligible ? gamestate::CurrentPlayer() : 0,
                                      eligible ? gamestate::CurrentWeapon() : 0,impactHit);
                static bool slow=false;
                if (slow!=impact::window.Active(tick)) {
                    slow=!slow;
                    VR_LOG_INFO("Mutant melee: %s.",slow ? "impact slow motion started" : "normal speed restored");
                }
            }
            if (!gameplay || movies::IsLoadingScreen() || (spit::spray.active && !gamestate::HoldsMutation()))
                spit::spray.active=false;
            else if (impactHit && g_hitMouth.valid) {
                float eye[3],axes[3][3];
                if (stereo::GetHeadWorld(eye,axes)) {
                    spit::spray.Emit(g_hitMouth,eye,stereo::ClawSwipeActive(0),
                                     impact::window.Active(GetTickCount()),GetTickCount());
                    static bool logged=false;
                    if (!logged && spit::spray.active) {
                        VR_LOG_INFO("Mutant melee: first saliva spray emitted with %d droplets.",spit::Spray::count);
                        logged=true;
                    }
                }
            }
            const bool firearmReady = gameplay && !wheel::Unarmed();
            if (gameplay)
                muzzle::FinishDualDiscard();
            // Scope zoom owns this squeeze through release, including when
            // the user lowers the scope before letting go of the right grip.
            if (sight::ConsumeScopeGrip(firearmReady,controllersPolled && controllers.gripValid[1],controllers.grip[1]))
                controllers.grip[1]=false;
            grenade::Update(controllers,gameplay);
            comfort::SetMoving(gameplay && (std::fabs(controllers.stick[0][0]) > 0.2f || std::fabs(controllers.stick[0][1]) > 0.2f));
            stereo::SetLocomotion(gameplay && (std::fabs(controllers.stick[0][0]) > 0.15f ||
                                               std::fabs(controllers.stick[0][1]) > 0.15f || controllers.primary[1]));
            // Quick zoom (right grip) is off unless ZoomMagnification > 1 in vr_mod.ini.
            stereo::SetZoom(firearmReady && !config.weaponWheel && controllers.grip[1] && GetConfig().zoomMagnification > 1.0f && !GetConfig().scannerOnArm);
            physics::Update(gameplay);   // the game's jump leaves the ground at VR frame rates
            // v0.9.91 (user, Dec 18): the death clip drops the hands far from the
            // controllers, so the glove left the suit arm (which falls back to the
            // controller past 30 cm) and the sleeve stretched between them. Hold
            // the arms in their last pose, as for the hidden reload, while dying.
            const bool dying = gamestate::DeathAnimation() && !gamestate::HoldsMutation();
            static bool loggedDeathFreeze = false;
            if (dying && !loggedDeathFreeze) {
                VR_LOG_INFO("Death hands: holding the arms and gun in their last pose through the death animation.");
                loggedDeathFreeze = true;
            } else if (!dying) loggedDeathFreeze = false;
            stereo::SetFreezeArms((firearmReady && reload::HidesGameReload()) || dying);
            g_dualShotguns = gamestate::HoldsWeaponType("Dual Shotguns") ? 1 : 0;
            reload::Update(controllers, firearmReady);
            if (stereo::ConsumeGripChanged())
                xr::WeaponPulse(0, 0.02f);   // left hand took / let go of the gun
            if (gameplay)
                HandleTurning(controllers);
            vr_settings::HandleInput(controllers, controllersPolled);   // VR SETTINGS takes the menu controls while open
            input::Update(controllers, xr::IsMenuMode(), gameplay, crouchScene, controllersPolled, stereo::GetAim());
            // Only a captured left eye may supply the next right-eye world.
            if (config.enemyStereo && stereo::IsActive() && xr::FrameBegun() && xr::ShouldRender() &&
                !xr::IsMenuMode() && !movies::IsLoadingScreen() &&
                (stereo::CinemaActive() ? g_elevatorFilm : gamestate::PlayerHasControl()) &&
                (g_eye==0 || mirrorEye==0))
                enemy_stereo::BeginEye(g_eye,stereo::FrameNumber(),xr::DisplayTimeNs(),gamestate::CurrentPlayer());
            else
                enemy_stereo::Reset();
        }
        else
        {
            // A resumed XR session cannot treat a held trigger as a fresh pull.
            rifle::SmpFireInput(false,false,false,false,false);
            enemy_stereo::Reset();
            stereo::Deactivate();
        }
    }

    if (config.statsEveryNFrames > 0 && g_frame % static_cast<unsigned long long>(config.statsEveryNFrames) == 0)
    {
        VR_LOG_INFO("---- stats at frame %llu ----", g_frame);
        stereo::LogStats();
        enemy_stereo::LogStats();
        VR_LOG_INFO("Turning: right stick turned the body %.0f deg left, %.0f deg right since the last stats",
                    g_turnedLeft, g_turnedRight);
        g_turnedLeft = g_turnedRight = 0.0f;
        cull::LogStats();
        if (config.enableXR)
        {
            xr::LogStats();
            input::LogStats();
            sight::LogStats();
            focus::LogStats();
            scanner::LogStats();
            physics::LogStats();
            body::LogStats();
            reload::LogStats();
    muzzle::LogStats();
    beam::LogStats();
            mesh_copy::LogStats();
        }
    }

    SteadyMirror(device, mirrorEye, mirrorFilm);
    mirror_window::OnPresent();
    return o_Present(device, sourceRect, destRect, destWindow, dirtyRegion);
}

// ---------------------------------------------------------------------------
// IDirect3DDevice9::SetTransform: the game's camera (eng_SetView, d3deng.cpp:1264)
// ---------------------------------------------------------------------------
HRESULT STDMETHODCALLTYPE Hook_SetRenderTarget(IDirect3DDevice9* device, DWORD index, IDirect3DSurface9* surface)
{
    const HRESULT result=o_SetRenderTarget(device,index,surface);
    if (FAILED(result) || index!=0) return result;
    g_monitor={};
    g_mutantOverlay.active=false;
    if (!surface || !GetConfig().enableStereo) return result;

    // A world PIP camera draws into a small texture. Leave the native view
    // and projection in that pass so the monitor gets one centered image.
    IDirect3DTexture9* texture=nullptr;
    if (FAILED(surface->GetContainer(__uuidof(IDirect3DTexture9),reinterpret_cast<void**>(&texture))) || !texture)
        return result;
    texture->Release();
    IDirect3DSurface9* backbuffer=nullptr;
    if (FAILED(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&backbuffer)) || !backbuffer)
        return result;
    D3DSURFACE_DESC target{}, back{};
    const bool described=SUCCEEDED(surface->GetDesc(&target)) && SUCCEEDED(backbuffer->GetDesc(&back));
    backbuffer->Release();
    g_monitor.texture=described && target.Width && target.Height &&
        target.Width<back.Width && target.Height<back.Height;
    static bool logged=false;
    if (g_monitor.texture && !logged) {
        logged=true;
        VR_LOG_INFO("Stereo: using the centered camera for texture render targets (%ux%u).",target.Width,target.Height);
    }
    return result;
}

HRESULT STDMETHODCALLTYPE Hook_SetTransform(IDirect3DDevice9* device, D3DTRANSFORMSTATETYPE state,
                                            const D3DMATRIX* matrix)
{
    if (state==D3DTS_VIEW && matrix && stereo::IsActive()) {
        g_monitor.View(*matrix);
        static bool logged[4]{};
        const unsigned feed=unsigned(g_monitor.feed);
        if (feed && !logged[feed]) {
            logged[feed]=true;
            VR_LOG_INFO("Stereo: %s monitor camera detected. Using native view and projection for both eyes.",
                        feed==3 ? "ILLUMIN security" : feed==2 ? "Dr. Cray" : "LASTSTND");
        }
    }
    if (g_monitor.Native()) return o_SetTransform(device,state,matrix);
    if (state==D3DTS_VIEW && matrix) {
        const bool was=g_mutantOverlay.active;
        g_mutantOverlay.View(*matrix);
        static bool logged=false;
        if (g_mutantOverlay.active && !was && !logged) {
            logged=true;
            VR_LOG_INFO("Mutant vision: the game's pulsing overlay is drawn with its own camera, untouched by VR (full view filter, not a ball).");
        }
    }
    // The overlay's VIEW, PROJECTION and sprite views: the game's own (flat) matrices.
    if (g_mutantOverlay.active) {
        if (state==D3DTS_WORLD && matrix) g_mutantOverlay.World(*matrix);
        D3DMATRIX framed;
        if (state==D3DTS_PROJECTION && matrix && stereo::IsActive()) {
            framed=*matrix;
            const float ratio=matrix->_11!=0.f ? std::fabs(matrix->_22/matrix->_11) : 0.f;
            const bool zoom=mutant_overlay::FlatFraming(framed);
            static bool logged=false;
            if (!logged) {
                logged=true;
                VR_LOG_INFO("Mutant vision: the eye shows %.2fx the flat 16:9 height%s. Scene effect strength %d.",
                            ratio>0.f ? (16.f/9.f)/ratio : 0.f, zoom ? ", zoomed to the flat framing" : "",
                            GetConfig().mutantVision);
            }
            if (zoom) return o_SetTransform(device,state,&framed);
        }
        return o_SetTransform(device,state,matrix);
    }
    D3DMATRIX scratch;
    const D3DMATRIX* out = stereo::FilterTransform(state, matrix, &scratch);
    const HRESULT hr = o_SetTransform(device, state, out);
    if (const D3DMATRIX* view = stereo::TakeViewFixup())
        o_SetTransform(device, D3DTS_VIEW, view);   // 3D sprites: identity VIEW -> eye offset
    cull::OnSetTransform(state, matrix);            // eng_SetView: widen the culling frustum
    return hr;
}

// ---------------------------------------------------------------------------
// IDirect3DDevice9::SetVertexShaderConstantF: skinned meshes upload their own
// world-to-clip matrix (SoftVertexMgr.cpp:213), bypassing SetTransform.
// ---------------------------------------------------------------------------
HRESULT STDMETHODCALLTYPE Hook_SetVertexShaderConstantF(IDirect3DDevice9* device, UINT startRegister,
                                                        const float* data, UINT vector4fCount)
{
    if (g_monitor.Native() || g_mutantOverlay.active) return o_SetVSConstF(device,startRegister,data,vector4fCount);
    const float* out = stereo::FilterVertexShaderConstants(startRegister, data, vector4fCount,
                                                           g_vsScratch, kMaxVSConstants);
    return o_SetVSConstF(device, startRegister, out, vector4fCount);
}

// ---------------------------------------------------------------------------
// DrawPrimitive / DrawIndexedPrimitive: the game's flat crosshair is skipped
// while the gun aims with the controller (it would mark the head's direction).
// ---------------------------------------------------------------------------
// First-person bones re-posed to the controllers are uploaded right before
// the draw that uses them (stereo::BeforeDraw).
void UploadBones(UINT startRegister, const float* data, UINT count)
{
    o_SetVSConstF(g_drawDevice, startRegister, data, count);
}

HRESULT STDMETHODCALLTYPE Hook_DrawPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, UINT startVertex,
                                             UINT primitiveCount)
{
    if (g_monitor.Native()) return o_DrawPrim(device,type,startVertex,primitiveCount);
    if (sight::IsGameCrosshair(device, type, startVertex, primitiveCount))
        return D3D_OK;
    if (g_mutantOverlay.active) {
        ++g_mutantOverlay.skipped;
        if (g_mutantOverlay.HideDraw(GetConfig().mutantVisionClouds)) {
            static bool logged=false;
            if (!logged) {
                logged=true;
                VR_LOG_INFO("Mutant vision: hiding the effect's rising cloud sprites (%u per batch; MutantVisionClouds=1 keeps them).",
                            primitiveCount/2);
            }
            return D3D_OK;
        }
        g_mutantVisionDrawn = true;
        return GetConfig().mutantVision ? o_DrawPrim(device,type,startVertex,primitiveCount) : D3D_OK;
    }
    g_drawDevice = device;
    stereo::BeforeDraw(&UploadBones, nullptr);
    return o_DrawPrim(device, type, startVertex, primitiveCount);
}

// The game's own DrawIndexedPrimitive (the body module draws through it, past our hooks).
HRESULT DrawIndexedRaw(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, INT baseVertex, UINT minIndex, UINT numVertices,
                       UINT startIndex, UINT primitiveCount)
{
    return o_DrawIndexed(device, type, baseVertex, minIndex, numVertices, startIndex, primitiveCount);
}

// The two eyes run on consecutive game frames. Keep the room in stereo
// but sample the exact same video image across each pair, including cuts.
struct PanelImage {
    IDirect3DTexture9* image=nullptr;
    unsigned long long frame=0;
    D3DSURFACE_DESC desc{};
    void Reset() {
        if (image) image->Release();
        image=nullptr; frame=0; desc={};
    }
    bool Match(const D3DSURFACE_DESC& d) const {
        return image && desc.Width==d.Width && desc.Height==d.Height && desc.Format==d.Format;
    }
    bool Copy(IDirect3DDevice9* device,IDirect3DTexture9* source,const D3DSURFACE_DESC& d) {
        if (!Match(d)) {
            Reset();
            if (FAILED(device->CreateTexture(d.Width,d.Height,1,D3DUSAGE_RENDERTARGET,d.Format,
                                             D3DPOOL_DEFAULT,&image,nullptr))) return false;
            desc=d;
        }
        IDirect3DSurface9 *src=nullptr,*dst=nullptr;
        const bool ok=SUCCEEDED(source->GetSurfaceLevel(0,&src)) && SUCCEEDED(image->GetSurfaceLevel(0,&dst)) &&
                      SUCCEEDED(device->StretchRect(src,nullptr,dst,nullptr,D3DTEXF_NONE));
        if (src) src->Release();
        if (dst) dst->Release();
        if (ok) frame=g_frame;
        return ok;
    }
} g_panels[monitor::kHallLayer];

int PanelLayer(IDirect3DDevice9* device,INT base,UINT first,bool skinned=false)
{
    IDirect3DVertexBuffer9* vb=nullptr;
    UINT offset=0,stride=0;
    if (base<0 || FAILED(device->GetStreamSource(0,&vb,&offset,&stride)) || !vb) return -1;
    int layer=-1;
    if (stride==(skinned ? monitor::kSkinStride : sizeof(monitor::Vertex))) {
        const auto start=offset+(static_cast<unsigned long long>(base)+first)*stride;
        if (start<=UINT_MAX)
            layer=skinned ? (mesh_copy::CrayVideo(vb,UINT(start)) ? monitor::kCrayVideo : -1)
                          : mesh_copy::MonitorLayer(vb,UINT(start));
    }
    vb->Release();
    return layer;
}

HRESULT STDMETHODCALLTYPE Hook_DrawIndexedPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, INT baseVertex,
                                                    UINT minIndex, UINT numVertices, UINT startIndex,
                                                    UINT primitiveCount)
{
    if (g_monitor.Native())
        return o_DrawIndexed(device,type,baseVertex,minIndex,numVertices,startIndex,primitiveCount);
    if (g_mutantOverlay.active) {
        ++g_mutantOverlay.skipped;
        if (g_mutantOverlay.HideDraw(GetConfig().mutantVisionClouds)) return D3D_OK;
        g_mutantVisionDrawn = true;
        return GetConfig().mutantVision ? o_DrawIndexed(device,type,baseVertex,minIndex,numVertices,startIndex,primitiveCount) : D3D_OK;
    }
    const bool quad=numVertices==4 && primitiveCount==2;
    if (type==D3DPT_TRIANGLELIST && (quad || (numVertices==9 && primitiveCount==8)) && stereo::IsActive()) {
        const int layer=PanelLayer(device,baseVertex,minIndex,quad);
        if (layer>=0 && layer<monitor::kHallLayer) {
            IDirect3DBaseTexture9* bound=nullptr;
            bool changed=false;
            if (SUCCEEDED(device->GetTexture(0,&bound)) && bound && bound->GetType()==D3DRTYPE_TEXTURE) {
                auto* source=static_cast<IDirect3DTexture9*>(bound);
                D3DSURFACE_DESC d{};
                auto& panel=g_panels[layer];
                if (SUCCEEDED(source->GetLevelDesc(0,&d)) && d.Pool==D3DPOOL_DEFAULT && d.Width>=32 && d.Height>=32) {
                    static bool reported[monitor::kHallLayer][2]{};
                    if (!g_eye && panel.frame!=g_frame) {
                        const bool ok=panel.Copy(device,source,d);
                        if (!reported[layer][ok]) {
                            VR_LOG_INFO("Stereo: %s screen layer %d, %ux%u, eye-pair copy %s.",
                                        quad ? "Dr. Cray" : "large",layer,d.Width,d.Height,ok?"ready":"unavailable");
                            reported[layer][ok]=true;
                        }
                    } else if (g_eye && panel.Match(d) && panel.frame+1==g_frame && panel.frame) {
                        changed=SUCCEEDED(device->SetTexture(0,panel.image));
                        static bool shared[monitor::kHallLayer]{};
                        if (changed && !shared[layer]) {
                            shared[layer]=true;
                            VR_LOG_INFO("Stereo: %s screen layer %d now shows one picture to both eyes.",
                                        quad ? "Dr. Cray" : "large",layer);
                        }
                    }
                }
            }
            const HRESULT hr=o_DrawIndexed(device,type,baseVertex,minIndex,numVertices,startIndex,primitiveCount);
            if (changed) device->SetTexture(0,bound);
            if (bound) bound->Release();
            return hr;
        }
    }
    if (type==D3DPT_TRIANGLELIST && numVertices==25 && primitiveCount==32 && stereo::IsActive())
    {
        const int layer=PanelLayer(device,baseVertex,minIndex);
        if (layer>=monitor::kHallLayer)
        {
            const HRESULT hr=o_DrawIndexed(device,type,baseVertex,minIndex,numVertices,startIndex,primitiveCount);
            if (SUCCEEDED(hr)) hall_monitor::Draw(device,layer,g_eye,g_frame);
            return hr;
        }
    }
    if (type==D3DPT_TRIANGLELIST && focus::ReplaceFocusDraw(device,baseVertex,minIndex,numVertices,primitiveCount))
        return D3D_OK;
    if (sight::IsGameCrosshairIndexed(device, type, baseVertex, minIndex, numVertices, startIndex, primitiveCount))
        return D3D_OK;
    g_drawDevice = device;
    const stereo::DrawCall call{ device, type, baseVertex, minIndex, numVertices, startIndex, primitiveCount };
    const bool firstPerson = stereo::BeforeDraw(&UploadBones, &call);
    HRESULT hr = D3D_OK;
    // The two hinged covers, base and sidewalls all share Player_arms.
    // The suit draws verified covers. Shade the recessed hardware and any
    // fallback covers, retaining the old texture check for other configurations.
    const bool scannerSleeve = stereo::TakeScannerSleeveDraw();
    const bool scannerHousing = stereo::TakeScannerHousingDraw();
    const bool scannerDevice = stereo::TakeScannerDeviceDraw();
    bool scannerDoor = false;
    if (scannerHousing)
    {
        static unsigned seen = 0;
        const unsigned part = numVertices == 117 ? 1u : numVertices == 111 ? 2u : numVertices == 27 ? 4u : 8u;
        if (!(seen & part))
        {
            seen |= part;
            VR_LOG_INFO("Scanner: identified the animated compartment %s (%u vertices).",
                        part < 4 ? "cover" : part == 4 ? "base" : "sidewalls", numVertices);
        }
    }
    else if (scannerSleeve || scannerDevice)
    {
        static IDirect3DBaseTexture9* s_armTexture = nullptr;   // identity only, not held
        IDirect3DBaseTexture9* bound = nullptr;
        if (SUCCEEDED(device->GetTexture(0, &bound)) && bound)
        {
            if (scannerSleeve) s_armTexture = bound;
            else scannerDoor = bound == s_armTexture;
            bound->Release();
        }
        static unsigned loggedDoor[4]{};
        if (scannerDoor)
        {
            bool seen = false;
            for (unsigned v : loggedDoor) seen = seen || v == numVertices;
            for (unsigned& v : loggedDoor)
                if (!seen && !v) { v = numVertices; seen = true;
                    VR_LOG_INFO("Scanner: hid a scanner piece in the arm texture (%u verts / %u tris), the compartment doors.",
                                numVertices, primitiveCount); }
        }
    }
    const bool skip = stereo::TakeSkipDraw() || (firstPerson && sight::HideScopeModel()) || scannerDoor;
    // v0.1.47 diagnostic (user, Dec 19: with the dual shotguns a glove
    // vanishes on every shot). Per glove draw: how far BeforeDraw got, while
    // a shot's kick plays vs. quiet, logged per burst of shots.
    {
        const bool gloveSized = (numVertices == 844 && (primitiveCount == 633 || primitiveCount == 425)) ||
                                (numVertices == 654 && (primitiveCount == 816 || primitiveCount == 110)) ||
                                (numVertices == 46 && primitiveCount == 60);
        const bool farBone = stereo::LastDrawFarBone();
        static unsigned long counts[2][12][3] = {};   // [firing][stage][0 drawn posed, 1 skipped, 2 game pose]
        static unsigned long farBones[2] = {};
        static ULONGLONG lastFire = 0;
        static int reports = 0;
        if (gloveSized && reports < 8 && type == D3DPT_TRIANGLELIST && gamestate::HoldsWeaponType("Dual Shotguns")) {
            const bool firing = stereo::DualFiring();
            const ULONGLONG now = GetTickCount64();
            if (firing) lastFire = now;
            const int stage = (std::min)((std::max)(stereo::LastDrawStage(), 0), 11);
            ++counts[firing][stage][skip ? 1 : firstPerson ? 0 : 2];
            if (farBone) ++farBones[firing];
            if (lastFire && now - lastFire > 1500) {
                char text[2][400];
                for (int f = 0; f < 2; ++f) {
                    int at = std::snprintf(text[f], sizeof text[f], "far-bone draws %lu |", farBones[f]);
                    for (int s = 0; s < 12; ++s)
                        if (counts[f][s][0] + counts[f][s][1] + counts[f][s][2] && at > 0 && at < 360)
                            at += std::snprintf(text[f] + at, sizeof text[f] - at, " stage %d: %lu posed / %lu hidden / %lu game pose;",
                                                s, counts[f][s][0], counts[f][s][1], counts[f][s][2]);
                }
                VR_LOG_INFO("Dual shotguns (diagnostic): glove draws while a shot plays: %s", text[1]);
                VR_LOG_INFO("Dual shotguns (diagnostic): glove draws between shots: %s", text[0]);
                std::memset(counts, 0, sizeof counts);
                farBones[0] = farBones[1] = 0;
                lastFire = 0;
                ++reports;
            }
        }
    }
    // Use the same material when the game briefly draws the gloves itself and
    // the regular first-person pose classifier hasn't taken over yet.
    const bool gloveMesh = (numVertices == 844 && (primitiveCount == 633 || primitiveCount == 425)) ||
         (numVertices == 654 && (primitiveCount == 816 || primitiveCount == 110)) ||
         (numVertices == 482 && (primitiveCount == 724 || primitiveCount == 122)) ||
         (numVertices == 46 && primitiveCount == 60);
    // The player's own glove meshes (844 / 654 verts, which only the player's arms use: see
    // stereo::IsPlayerArmMesh) get the material even when this draw wasn't recognised as first
    // person (user, Dec 10: glove textures vanish in elevators or at random - a moving elevator
    // or a camera jump can make the follow-the-camera test fail for a few frames, and the game's
    // own material showed).
    const bool ownGloveMesh = (numVertices == 844 && (primitiveCount == 633 || primitiveCount == 425)) ||
                              (numVertices == 654 && (primitiveCount == 816 || primitiveCount == 110));
    const bool glove = !skip && gamestate::ResponderGlovesSelected() &&
        ((firstPerson && gloveMesh) || ownGloveMesh || stereo::LastDrawFromTemplate() || stereo::LastDrawMatchesGlove());
    if (glove && !firstPerson && ownGloveMesh && !stereo::LastDrawFromTemplate() && !stereo::LastDrawMatchesGlove())
    {
        static std::set<unsigned long long> s_caught;
        const unsigned long long key = (static_cast<unsigned long long>(numVertices) << 32) | primitiveCount;
        if (s_caught.size() < 8 && s_caught.insert(key).second)
            VR_LOG_INFO("Gloves: a glove draw (%u verts / %u tris) not recognised as first person got the glove look%s.",
                        numVertices, primitiveCount, stereo::CinemaActive() ? " (cutscene)" : "");
    }
    // Diagnostic (user test Dec 9: gloves light grey for a few seconds after a cutscene, and with
    // the scanner in hand): every first-person draw without the glove material, once per size,
    // with what was in hand - to tell which glove pieces are missed.
    if (firstPerson && !skip && !glove && gamestate::Valid())
    {
        static std::set<unsigned long long> s_seen;
        const unsigned long long sizeKey = (static_cast<unsigned long long>(numVertices) << 32) | primitiveCount;
        if (s_seen.size() < 60 && s_seen.insert(sizeKey).second)
            VR_LOG_INFO("Gloves (diagnostic): first-person draw %u verts / %u tris without the glove material (%s in hand%s).",
                        numVertices, primitiveCount, gamestate::HoldsScanner() == 1 ? "scanner" : gamestate::HasWeapon() ? "a weapon" : "nothing",
                        stereo::CinemaActive() ? ", cutscene" : "");
    }
    IDirect3DPixelShader9* savedShader = nullptr;
    IDirect3DBaseTexture9* savedDiffuse = nullptr;
    DWORD savedTextureSRGB = 0;
    DWORD savedMagFilter = 0, savedMinFilter = 0, savedMipFilter = 0;
    float savedGloveAccent[3][4]{};
    bool changedShader = false;
    // Extra blended passes over the gloves (user test Dec 10: gloves lose their texture for a
    // moment walking from decontamination to the armory; before: elevators, cutscene ends). The
    // game redraws a mesh blended for shadows, light, additive effects or depth priming
    // (pc_Render.cpp: ADDITIVE / SUBTRACTIVE = dest ONE, Z-prime = source ZERO). Given the glove
    // material with blending forced off, such a pass painted a flat colour over the glove (its
    // texture coordinates are a projection, not the glove's). The gloves are opaque and unlit,
    // so those passes are left out.
    bool extraPass = false;
    if (glove)
    {
        DWORD blendOn = FALSE, srcBlend = 0, dstBlend = 0, blendOp = D3DBLENDOP_ADD;
        device->GetRenderState(D3DRS_ALPHABLENDENABLE, &blendOn);
        device->GetRenderState(D3DRS_SRCBLEND, &srcBlend);
        device->GetRenderState(D3DRS_DESTBLEND, &dstBlend);
        device->GetRenderState(D3DRS_BLENDOP, &blendOp);
        extraPass = blendOn && (dstBlend == D3DBLEND_ONE || srcBlend == D3DBLEND_ZERO);
        if (extraPass)
        {
            static std::set<unsigned long long> s_logged;
            const unsigned long long key = (static_cast<unsigned long long>(srcBlend) << 40) |
                (static_cast<unsigned long long>(dstBlend) << 32) | (static_cast<unsigned long long>(blendOp) << 24) | numVertices;
            if (s_logged.size() < 20 && s_logged.insert(key).second)
                VR_LOG_INFO("Gloves: an extra blended pass over a glove (%u verts, blend %lu/%lu op %lu%s) left out, "
                            "so it can't paint over the glove.", numVertices, srcBlend, dstBlend, blendOp,
                            stereo::CinemaActive() ? ", cutscene" : "");
        }
    }
    if (glove && !extraPass)
    {
        auto* shader = hazmat::GloveMaterial(device);
        auto* texture = hazmat::GloveTexture(device);
        if (shader && texture && SUCCEEDED(device->GetPixelShader(&savedShader)) &&
            SUCCEEDED(device->GetTexture(0,&savedDiffuse)) &&
            SUCCEEDED(device->GetSamplerState(0,D3DSAMP_SRGBTEXTURE,&savedTextureSRGB)) &&
            SUCCEEDED(device->GetSamplerState(0,D3DSAMP_MAGFILTER,&savedMagFilter)) &&
            SUCCEEDED(device->GetSamplerState(0,D3DSAMP_MINFILTER,&savedMinFilter)) &&
            SUCCEEDED(device->GetSamplerState(0,D3DSAMP_MIPFILTER,&savedMipFilter)) &&
            SUCCEEDED(device->GetPixelShaderConstantF(2,savedGloveAccent[0],3)) &&
            SUCCEEDED(device->SetTexture(0,texture)))
        {
            changedShader = SUCCEEDED(device->SetPixelShader(shader));
            if (changedShader)
            {
                const bool patch = numVertices == 46 && primitiveCount == 60;
                float bounds[2][4]{};
                const bool outline = patch && stereo::LastGlovePatchUv(bounds);
                const float accent[4] = {patch ? 1.f : 0.f,outline ? 1.f : 0.f,0,0};
                device->SetPixelShaderConstantF(2,accent,1);
                device->SetPixelShaderConstantF(3,bounds[0],2);
                device->SetSamplerState(0,D3DSAMP_SRGBTEXTURE,FALSE);
                device->SetSamplerState(0,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
                device->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);
                device->SetSamplerState(0,D3DSAMP_MIPFILTER,D3DTEXF_NONE);
            }
            else
                device->SetTexture(0,savedDiffuse);
        }
    }
    // v0.1.66 (user: the game's own scanner arm in the suit's colours): the
    // game's sleeve texture through the sleeve recolour shader.
    IDirect3DPixelShader9* sleeveSaved = nullptr;
    bool sleeveShader = false;
    if ((scannerSleeve || scannerHousing) && !skip && !glove)
    {
        static ComPtr<IDirect3DPixelShader9> s_sleeve;
        static bool s_failed = false;
        if (!s_sleeve && !s_failed)
        {
            s_failed = FAILED(device->CreatePixelShader(reinterpret_cast<const DWORD*>(kSleeveShader), s_sleeve.GetAddressOf()));
            VR_LOG_INFO("Scanner: sleeve recolour shader %s.", s_failed ? "unavailable (original colours)" : "ready");
        }
        if (s_sleeve && SUCCEEDED(device->GetPixelShader(&sleeveSaved)))
            sleeveShader = SUCCEEDED(device->SetPixelShader(s_sleeve.Get()));
    }
    // Diagnostic (user test Dec 8: grey gloves before the first gun, black with it): the
    // left glove draw's material, logged once without and once with a weapon.
    if (firstPerson && !skip && numVertices == 844 && primitiveCount == 633 && gamestate::Valid())
    {
        static bool logged[2] = {};
        const int armed = gamestate::HasWeapon() ? 1 : 0;
        if (!logged[armed])
        {
            logged[armed] = true;
            IDirect3DBaseTexture9* tex = nullptr;
            D3DSURFACE_DESC desc{};
            if (SUCCEEDED(device->GetTexture(0, &tex)) && tex && tex->GetType() == D3DRTYPE_TEXTURE)
                static_cast<IDirect3DTexture9*>(tex)->GetLevelDesc(0, &desc);
            DWORD colorOp = 0, fog = 0, blend = 0, src = 0, dst = 0, test = 0, srgb = 0;
            device->GetTextureStageState(0, D3DTSS_COLOROP, &colorOp);
            device->GetRenderState(D3DRS_FOGENABLE, &fog);
            device->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
            device->GetRenderState(D3DRS_SRCBLEND, &src);
            device->GetRenderState(D3DRS_DESTBLEND, &dst);
            device->GetRenderState(D3DRS_ALPHATESTENABLE, &test);
            device->GetRenderState(D3DRS_SRGBWRITEENABLE, &srgb);
            VR_LOG_INFO("Gloves: left glove drawn %s a weapon: charcoal shader %s, texture %p (%ux%u, format %u), stage-0 op %lu | "
                        "game had fog %lu, blend %lu (%lu/%lu), alpha test %lu, sRGB write %lu (forced off for the gloves).",
                        armed ? "with" : "without", changedShader ? "applied" : "NOT applied", static_cast<void*>(tex),
                        desc.Width, desc.Height, static_cast<unsigned>(desc.Format), colorOp, fog, blend, src, dst, test, srgb);
            if (tex)
                tex->Release();
        }
    }
    // The gloves: opaque, no fog, no blending (user test Dec 8: black with the gun, light grey
    // before it while the black material was already applied - a render state of that area).
    constexpr D3DRENDERSTATETYPE kGloveStates[] = { D3DRS_FOGENABLE, D3DRS_ALPHABLENDENABLE, D3DRS_ALPHATESTENABLE,
                                                    D3DRS_SRGBWRITEENABLE };
    DWORD gloveSaved[4] = {}, zSaved[3] = {};
    // ...and in the depth buffer (user test Dec 9: bright lights made them light grey - light
    // halos drawn later added over gloves that hadn't written their depth).
    constexpr D3DRENDERSTATETYPE kGloveDepth[] = { D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_ZFUNC };
    constexpr DWORD kGloveDepthValue[] = { D3DZB_TRUE, TRUE, D3DCMP_LESSEQUAL };
    if (changedShader)
    {
        if (!firstPerson && stereo::LastDrawMatchesGlove())
        {
            static bool loggedNativeGlove = false;
            if (!loggedNativeGlove)
                VR_LOG_INFO("Gloves: kept the player's native glove draw black during the pose transition.");
            loggedNativeGlove = true;
        }
        for (int i = 0; i < 4; ++i)
        {
            device->GetRenderState(kGloveStates[i], &gloveSaved[i]);
            device->SetRenderState(kGloveStates[i], FALSE);
        }
        for (int i = 0; i < 3; ++i)
        {
            device->GetRenderState(kGloveDepth[i], &zSaved[i]);
            device->SetRenderState(kGloveDepth[i], kGloveDepthValue[i]);
        }
        static bool loggedDepth = false;
        if (!loggedDepth)
        {
            loggedDepth = true;
            VR_LOG_INFO("Gloves: the game drew them with depth test %lu, depth write %lu, compare %lu (now on / on / less-equal).",
                        zSaved[0], zSaved[1], zSaved[2]);
        }
    }
    // Trim only the verified first-person claw. Keep the same range for
    // the colour, depth and mutant vision mask passes below.
    const unsigned cuff=stereo::ClawCuffTriangles();
    if (firstPerson && cuff && cuff<primitiveCount && startIndex<=UINT_MAX-3*cuff) {
        startIndex+=3*cuff;
        primitiveCount-=cuff;
    }
    // Only the verified first-person receiver's knob moves. The native
    // receiver indices may start partway through the shared vertex buffer.
    namespace selector=rifle::selector_mesh;
    ComPtr<IDirect3DVertexBuffer9> originalStream;
    UINT originalOffset=0, stride=0;
    const INT originalBase=baseVertex;
    bool selectorStream=false;
    if (firstPerson && !extraPass && numVertices==selector::vertices && primitiveCount==selector::triangles &&
        gamestate::HoldsWeaponType("SMP Rifle") &&
        SUCCEEDED(device->GetStreamSource(0,originalStream.GetAddressOf(),&originalOffset,&stride)) &&
        originalStream && stride==selector::stride) {
        UINT offset=0;
        INT privateBase=0;
        const BYTE* source=selector::Range(originalOffset,baseVertex,minIndex,offset,privateBase) ?
            mesh_copy::Vertices(originalStream.Get(),offset,selector::bytes) : nullptr;
        if (selector::Matches(source)) {
            static ComPtr<IDirect3DVertexBuffer9> posedStream;
            static IDirect3DDevice9* owner=nullptr;
            static bool reported=false;
            if (owner!=device) {
                posedStream.Reset();
                owner=device;
            }
            if (!posedStream)
                device->CreateVertexBuffer(selector::bytes,D3DUSAGE_WRITEONLY,0,D3DPOOL_MANAGED,posedStream.GetAddressOf(),nullptr);
            if (posedStream) {
                rifle::NoteSmpSelectorMesh();
                if (!reported) VR_LOG_INFO("SMG: matched the retail fire selector mesh (base %d, minimum index %u).",baseVertex,minIndex);
                reported=true;
                const float angle=rifle::SmpSelectorAngle();
                void* vertices=nullptr;
                if (!skip && angle>0.f && SUCCEEDED(posedStream->Lock(0,selector::bytes,&vertices,0))) {
                    selector::Pose(vertices,source,angle);
                    selectorStream=SUCCEEDED(posedStream->Unlock()) &&
                                   SUCCEEDED(device->SetStreamSource(0,posedStream.Get(),0,selector::stride));
                    if (selectorStream) baseVertex=privateBase;
                }
            } else {
                static bool warned=false;
                if (!warned) VR_LOG_WARN("SMG: selector matched but replacement vertex buffer creation failed.");
                warned=true;
            }
        } else {
            static bool warned=false;
            if (!warned) VR_LOG_WARN("SMG: selector receiver draw did not match (base %d, minimum index %u, source %s).",
                                    baseVertex,minIndex,source ? "available" : "unavailable");
            warned=true;
        }
    }
    if (skip || extraPass)
    {
        // The game's sleeves: the body draws its own arms. / A blended extra pass over a glove.
    }
    else if (sleeveShader)
    {
        // v0.1.67 (user: I can see inside the arm's hollow geometry): the
        // inside (back faces) first in flat dark, then the outside as usual.
        DWORD cull = D3DCULL_CCW;
        device->GetRenderState(D3DRS_CULLMODE, &cull);
        const DWORD front = cull == D3DCULL_NONE ? D3DCULL_CCW : cull;
        float saved[4]{}, on[4] = {1,0,0,0}, off[4] = {};
        device->GetPixelShaderConstantF(5, saved, 1);
        device->SetRenderState(D3DRS_CULLMODE, front == D3DCULL_CCW ? D3DCULL_CW : D3DCULL_CCW);
        device->SetPixelShaderConstantF(5, on, 1);
        o_DrawIndexed(device, type, baseVertex, minIndex, numVertices, startIndex, primitiveCount);
        device->SetRenderState(D3DRS_CULLMODE, front);
        device->SetPixelShaderConstantF(5, off, 1);
        hr = o_DrawIndexed(device, type, baseVertex, minIndex, numVertices, startIndex, primitiveCount);
        device->SetRenderState(D3DRS_CULLMODE, cull);
        device->SetPixelShaderConstantF(5, saved, 1);
    }
    else if ((firstPerson || changedShader) && GetConfig().solidArms)
    {
        // First-person arms: draw both sides of every triangle, so the sleeves'
        // open ends and missing back faces read as solid instead of see-through holes.
        DWORD cull = D3DCULL_CCW;
        device->GetRenderState(D3DRS_CULLMODE, &cull);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        hr = o_DrawIndexed(device, type, baseVertex, minIndex, numVertices, startIndex, primitiveCount);
        device->SetRenderState(D3DRS_CULLMODE, cull);
    }
    else if (g_elevatorFilm && type==D3DPT_TRIANGLELIST && stereo::CinemaActive() &&
             (catwalk::Gate(numVertices,primitiveCount) ||
              (stereo::CatwalkDeck()>=1 && catwalk::Floor(numVertices,primitiveCount))))
    {
        const bool floor=catwalk::Floor(numVertices,primitiveCount);
        hr = (floor ? g_deck : g_catwalk).DrawPanel(device,floor,[&] {
            return o_DrawIndexed(device,type,baseVertex,minIndex,numVertices,startIndex,primitiveCount);
        },g_eye,floor ? stereo::CatwalkDeck() : 2u);
    }
    else
    {
        hr = o_DrawIndexed(device, type, baseVertex, minIndex, numVertices, startIndex, primitiveCount);
    }
    if (selectorStream) {
        device->SetStreamSource(0,originalStream.Get(),originalOffset,stride);
        baseVertex=originalBase;
    }
    // Tag the exact submitted claw range with the stereo eye's own sequence
    // number. Present advances the general frame counter before compositing.
    if (firstPerson && stereo::LastDrawIsClaw() && !skip && !extraPass && SUCCEEDED(hr) && GetConfig().mutantVision)
        mutant_vision::Mask(device,o_SetRenderTarget,o_DrawIndexed,stereo::FrameNumber(),type,baseVertex,minIndex,
                            numVertices,startIndex,primitiveCount);
    // The player's body (an NPC's model), once per eye image, with this draw's skinning shader state.
    if (changedShader)
    {
        device->SetTexture(0,savedDiffuse);
        device->SetSamplerState(0,D3DSAMP_SRGBTEXTURE,savedTextureSRGB);
        device->SetSamplerState(0,D3DSAMP_MAGFILTER,savedMagFilter);
        device->SetSamplerState(0,D3DSAMP_MINFILTER,savedMinFilter);
        device->SetSamplerState(0,D3DSAMP_MIPFILTER,savedMipFilter);
        device->SetPixelShader(savedShader);
        device->SetPixelShaderConstantF(2,savedGloveAccent[0],3);
        for (int i = 0; i < 4; ++i)
            device->SetRenderState(kGloveStates[i], gloveSaved[i]);
        for (int i = 0; i < 3; ++i)
            device->SetRenderState(kGloveDepth[i], zSaved[i]);
    }
    if (savedDiffuse) savedDiffuse->Release();
    if (savedShader) savedShader->Release();
    if (sleeveShader) device->SetPixelShader(sleeveSaved);
    if (sleeveSaved) sleeveSaved->Release();
    body::AfterDraw(device, &UploadBones, &DrawIndexedRaw);

    return hr;
}

// ---------------------------------------------------------------------------
// IDirect3DDevice9::Reset: resolution change / lost device (eng_PageFlip)
// ---------------------------------------------------------------------------
HRESULT STDMETHODCALLTYPE Hook_Reset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params)
{
    g_monitor={};
    g_mutantOverlay.active=false;
    g_mutantVisionDrawn=false;
    enemy_stereo::Reset();
    mutant_vision::Reset();
    hall_monitor::Reset();
    energy_door::Reset();
    for (auto& panel:g_panels) panel.Reset();
    if (params)
        VR_LOG_INFO("Device Reset: %ux%u %s, windowed=%d",
                    params->BackBufferWidth, params->BackBufferHeight,
                    FormatName(params->BackBufferFormat), params->Windowed);
    xr::OnDeviceReset();
    g_catwalk = {}; g_deck = {};
    sight::OnDeviceReset();
    focus::OnDeviceReset();
    wheel::OnDeviceReset();
    body::OnDeviceReset();
    hazmat::OnDeviceReset();
    g_mirror.Release();
    mirror_window::Request mirror;
    if (device && params) {
        IDirect3D9* d3d = nullptr;
        if (SUCCEEDED(device->GetDirect3D(&d3d)) && d3d) {
            D3DDEVICE_CREATION_PARAMETERS creation{};
            device->GetCreationParameters(&creation);
            mirror = mirror_window::Begin(params->hDeviceWindow ? params->hDeviceWindow : creation.hFocusWindow, params);
            comfort::FitPresentParameters(d3d, creation.AdapterOrdinal, params);
            d3d->Release();
        }
    }
    hud_panel::OnReset();   // its render targets are in the default pool
    const HRESULT hr = o_Reset(device, params);
    mirror_window::End(mirror, params);
    VR_LOG_INFO("Device Reset -> 0x%08lX", static_cast<unsigned long>(hr));
    return hr;
}

// A crash: log where (module + offset) and the return addresses on the stack
// that belong to the game or the mod, so the next log says what faulted.
void DescribeAddress(const void* address, char* out, size_t size)
{
    HMODULE module = nullptr;
    char    name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(address), &module) && module)
    {
        char path[MAX_PATH];
        if (GetModuleFileNameA(module, path, MAX_PATH))
        {
            const char* slash = std::strrchr(path, '\\');
            std::snprintf(name, sizeof(name), "%s", slash ? slash + 1 : path);
        }
    }
    std::snprintf(out, size, "%p (%s+0x%lX)", address, name,
                  module ? static_cast<unsigned long>(static_cast<const BYTE*>(address) - reinterpret_cast<const BYTE*>(module)) : 0ul);
}

LONG WINAPI CrashFilter(EXCEPTION_POINTERS* info)
{
    char where[MAX_PATH + 64];
    DescribeAddress(info->ExceptionRecord->ExceptionAddress, where, sizeof(where));
    const DWORD thread = GetCurrentThreadId();
    VR_LOG_ERROR("CRASH: exception 0x%08lX at %s on thread %lu (%s)", info->ExceptionRecord->ExceptionCode, where,
                 thread, thread == g_gameThread ? "the game's render thread" : "a worker thread, e.g. DXVK/driver");
    HMODULE self = nullptr, game = GetModuleHandleA(nullptr), dxvk = GetModuleHandleA("d3d9_dxvk.dll");
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCSTR>(&CrashFilter), &self);
    const DWORD* stack = reinterpret_cast<const DWORD*>(info->ContextRecord->Esp);
    int shown = 0;
    for (int i = 0; i < 512 && shown < 12; ++i)
    {
        DWORD value = 0;
        if (IsBadReadPtr(stack + i, sizeof(DWORD)))
            break;
        value = stack[i];
        HMODULE owner = nullptr;
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCSTR>(static_cast<uintptr_t>(value)), &owner) ||
            (owner != self && owner != game && (!dxvk || owner != dxvk)))
            continue;
        DescribeAddress(reinterpret_cast<const void*>(static_cast<uintptr_t>(value)), where, sizeof(where));
        VR_LOG_ERROR("CRASH:   stack: %s", where);
        ++shown;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void InstallDeviceHooks(IDirect3DDevice9* device)
{
    if (g_deviceHooked)
        return;
    g_deviceHooked = true;   // DXVK devices share one vtable: hook once
    g_gameThread   = GetCurrentThreadId();
    SetUnhandledExceptionFilter(&CrashFilter);
    mesh_copy::InstallHooks(device);   // copies of the skinned meshes as the game writes them

    bool ok = true;
    ok &= HookSlot(device, kDevice_Present,      &Hook_Present,      &o_Present,      "IDirect3DDevice9::Present");
    ok &= HookSlot(device, kDevice_SetRenderTarget, &Hook_SetRenderTarget, &o_SetRenderTarget,
                   "IDirect3DDevice9::SetRenderTarget");
    ok &= HookSlot(device, kDevice_SetTransform, &Hook_SetTransform, &o_SetTransform, "IDirect3DDevice9::SetTransform");
    ok &= HookSlot(device, kDevice_SetVertexShaderConstantF, &Hook_SetVertexShaderConstantF, &o_SetVSConstF,
                   "IDirect3DDevice9::SetVertexShaderConstantF");
    ok &= HookSlot(device, kDevice_Reset,        &Hook_Reset,        &o_Reset,        "IDirect3DDevice9::Reset");
    ok &= HookSlot(device, kDevice_DrawPrimitive, &Hook_DrawPrimitive, &o_DrawPrim, "IDirect3DDevice9::DrawPrimitive");
    ok &= HookSlot(device, kDevice_DrawIndexedPrimitive, &Hook_DrawIndexedPrimitive, &o_DrawIndexed,
                   "IDirect3DDevice9::DrawIndexedPrimitive");

    if (ok)
        VR_LOG_INFO("All device hooks installed.");
    else
        VR_LOG_ERROR("Some device hooks failed; stereo will not work correctly.");
}

// ---------------------------------------------------------------------------
// IDirect3D9::CreateDevice (InitializeD3D, d3deng.cpp:316)
// ---------------------------------------------------------------------------
HRESULT STDMETHODCALLTYPE Hook_CreateDevice(IDirect3D9* d3d, UINT adapter, D3DDEVTYPE deviceType, HWND focusWindow,
                                            DWORD behaviorFlags, D3DPRESENT_PARAMETERS* params,
                                            IDirect3DDevice9** outDevice)
{
    if (params)
        VR_LOG_INFO("CreateDevice: adapter %u, backbuffer %ux%u %s, windowed=%d, swap effect %d, flags 0x%08lX",
                    adapter, params->BackBufferWidth, params->BackBufferHeight,
                    FormatName(params->BackBufferFormat), params->Windowed,
                    static_cast<int>(params->SwapEffect), static_cast<unsigned long>(behaviorFlags));

    const auto mirror = mirror_window::Begin((params && params->hDeviceWindow) ? params->hDeviceWindow : focusWindow, params);
    comfort::FitPresentParameters(d3d, adapter, params);   // a resolution the display lacks: windowed
    const HRESULT hr = o_CreateDevice(d3d, adapter, deviceType, focusWindow, behaviorFlags, params, outDevice);
    mirror_window::End(mirror, params);
    VR_LOG_INFO("CreateDevice -> 0x%08lX, device %p", static_cast<unsigned long>(hr),
                outDevice ? static_cast<void*>(*outDevice) : nullptr);

    if (SUCCEEDED(hr) && outDevice && *outDevice)
    {
        InstallDeviceHooks(*outDevice);
        close_game::Install((params && params->hDeviceWindow) ? params->hDeviceWindow : focusWindow);
        version_label::Install();   // the menu's "ver 1.1" shows the mod's version
        vr_menu::Install();         // VR SETTINGS on the main menu
        menu_style::Install();      // sharp letters and the darker panel
        comfort::InstallHudHooks(); // Show HUD

        if (GetConfig().enableXR)
        {
            HWND window = (params && params->hDeviceWindow) ? params->hDeviceWindow : focusWindow;
            input::SetGameWindow(window);
            input::InstallDirectInputHooks();
            ui_cursor::InstallLiveCursor();
            movies::InstallBinkHooks();
            hangar::InstallSlideSkip();
            if (GetConfig().manualReload)
                ammo::Install();   // the mod keeps the gun's magazine and chamber
        if (GetConfig().weaponWheel) wheel::InstallSelection();
        muzzle::Install(); // the SMP rifle's shots and flashes leave its barrel as drawn
        hit_shake::Install(); // no shake or blur from hits in the scope view
        energy_door::Install(); // the Ascension shield can be raised again
        spotlight::Install(); // the gate spotlight in Buried Secrets can be shot out
        beam::Install();   // native scanner animation, headset sight and beam alignment
        grenade::Install();
        focus::InstallUseHook();
        enemy_stereo::Install();
        InstallMutantImpact();
        input::InstallMutantDash();
            if (!xr::Initialize())
                VR_LOG_WARN("OpenXR is not available: the game continues in flat mode (matrix hooks stay active).");
        }
        else
        {
            VR_LOG_INFO("EnableXR=0: OpenXR not started; hooks only log matrices.");
        }
    }
    return hr;
}

} // namespace

void OnDirect3DCreated(IDirect3D9* d3d)
{
    if (g_d3dHooked || !EnsureMinHook())
        return;
    g_d3dHooked = HookSlot(d3d, kD3D9_CreateDevice, &Hook_CreateDevice, &o_CreateDevice, "IDirect3D9::CreateDevice");
}

} // namespace vr::hooks
