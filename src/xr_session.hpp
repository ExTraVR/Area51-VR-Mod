#pragma once

struct IDirect3DDevice9;
struct IDirect3DSurface9;

namespace vr {
struct EyePose;
}

// OpenXR session (Virtual Desktop / VDXR, or any 32-bit OpenXR runtime).
//
// OpenXR has no Direct3D 9 binding, so the session runs on its own D3D11
// device. Each eye image is copied from the game's D3D9 back buffer into the
// eye's OpenXR swapchain, using GPU transfer where supported.
namespace vr::xr {

bool Initialize();     // load openxr_loader.dll, create instance/system/session
void PollEvents();     // handles session state changes (begin/end session)

bool IsRunning();      // session is running: frames may be submitted
bool FrameBegun();     // between BeginFrame and EndFrame
bool ShouldRender();   // runtime wants pixels for the current frame
long long DisplayTimeNs();

bool BeginFrame();                      // xrWaitFrame + xrBeginFrame + xrLocateViews
// Lock your eye height to the game's: on the next frame with a tracked head, the tracking
// space is moved so the headset's height right now becomes the game's eye height. Called when
// gameplay first gets control; also done by itself after each runtime recenter.
void LockEyeHeight(const char* why);
bool GetEyePoses(EyePose out[2]);       // eye poses/FOVs located for the current frame
bool CaptureEye(IDirect3DDevice9* device, int eye);   // back buffer -> eye swapchain
bool CaptureMenu(IDirect3DDevice9* device);           // back buffer -> menu screen swapchain
void EndFrame();   // xrEndFrame: menu quad in menu mode, else a projection layer if both eyes captured

// Menu mode: frames without a 3D scene are shown on a flat virtual screen
// (MenuDistance / MenuAngleBelow / MenuTextHeight in vr_mod.ini).
void SetMenuMode(bool menu);
bool IsMenuMode();
bool IsSteamVR();   // the runtime is SteamVR (Steam Link and its headsets)
void ReplaceMenu();   // place the menu screen again (its distance changed)
// HUD panel (hud_panel.cpp): true while the stereo scene is shown, so the HUD goes on its panel.
bool HudPanelActive();
// The HUD image (B,G,R,A premultiplied) for the panel quad; ClearHud hides the quad.
bool UploadHud(IDirect3DDevice9* device, IDirect3DSurface9* surface, IDirect3DSurface9* readback, int width, int height);
void ClearHud();
// Cutscene screen: the two eye images (CaptureEye) are shown on the menu's virtual
// screen, each to its own eye (a 3D film), instead of around you.
void SetCinemaMode(bool cinema);
bool IsCinemaMode();

// Motion controllers, read once per frame after BeginFrame.
struct ControllerInput
{
    bool  pointerOnScreen = false;   // a controller's laser hits the menu screen
    float u = 0.0f, v = 0.0f;        // where (0..1 from the top-left of the game image)
    bool  click   = false;           // trigger of the pointing hand
    bool  confirm = false;           // A / X
    bool  back    = false;           // B / Y
    bool  pause   = false;           // left Menu button
    float stickX  = 0.0f, stickY = 0.0f;   // strongest thumbstick deflection of both hands

    // Per hand (0 = left, 1 = right), for gameplay
    bool  trigger[2]    = {};   // with hysteresis
    bool  triggerValid[2] = {};
    bool  grip[2]       = {};
    bool  gripValid[2]  = {};
    bool  primary[2]    = {};   // X (left) / A (right)
    bool  secondary[2]  = {};   // Y (left) / B (right)
    bool  stickClick[2] = {};
    float stick[2][2]   = {};   // [hand][x, y]

    // Aim pose of each hand (OpenXR LOCAL space: metres, +X right, +Y up, -Z forward)
    bool  handValid[2]          = {};
    bool  positionValid[2]      = {}; // wheel cursor needs no orientation
    float handOrientation[2][4] = {};   // quaternion x, y, z, w
    float handPosition[2][3]    = {};
    long long poseTimeNs=0; // predicted display time shared by both eye passes
};
bool PollControllers(ControllerInput& out);
void PulseClick();   // short vibration on the pointing hand
void PulseHand(int hand, float amplitude, float seconds);   // 0 = left, 1 = right
inline void WeaponPulse(int hand,float seconds) { PulseHand(hand,1.f,seconds); }
// Size of the game image shown on the menu screen (0 x 0 before the first capture).
void GetScreenSize(unsigned& width, unsigned& height);

void OnDeviceReset();
void LogStats();

} // namespace vr::xr
