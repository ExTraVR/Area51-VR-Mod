#pragma once
#include "mutant_dash.hpp"

// Settings from vr_mod.ini (game folder). See config/vr_mod.ini for documentation.
namespace vr {

enum class BodyMode { Off, CapturedNpc, HazmatResponder };

// v0.1.77 (user: change each gun's pitch angle individually in the settings
// menu). Degrees each gun is tilted from the controller, + = barrel up.
constexpr int kPitchGuns = 8;
extern const char* const kPitchGunTypes[kPitchGuns];    // the game's weapon type names
extern const char* const kPitchGunLabels[kPitchGuns];   // menu text
int PitchGunIndex(const char* type);                    // -1 = not a gun with a pitch

struct Config
{
    bool  enableXR          = true;   // start OpenXR and submit frames
    bool  enableStereo      = true;   // alternate-frame stereo (false = mono to both eyes)
    bool  steamVRFinishEyes = true;   // SteamVR only: hand over finished eye pictures
    bool  steamVRHeadsetIPD = false;  // SteamVR only: opt into OpenXR lens spacing instead of IPD
    bool  eyeCheck          = false;   // SteamVR only: save both eyes' pictures after films and loads
    bool  gpuCapture        = true;   // copy full-size DXVK eyes and HUD directly on the headset GPU
    float worldScale        = 1.0f;   // head/eye movement multiplier
    float ipdMM             = 63.0f;  // eye separation in mm (0 = use the headset's measurement)
    bool  lockCamera        = true;   // right eye reuses the left eye's game camera (no false disparity)
    bool  lockWorld         = false;   // game time advances once per eye pair (moving enemies match in both eyes)
    bool  enemyStereo       = false;  // pair NPC skins, death animations and ragdolls across AER passes
    bool  pairCharacterPoses = false;  // right eye draws world characters with the left eye's bones
    bool  bodyCameraAnchor  = true;   // base the playing view on the player collision body
    int   logMatrixFrames   = 2;      // stereo frame pairs to dump full matrices for
    int   statsEveryNFrames = 600;    // periodic stats line (0 = off)

    // Menus (frames with no 3D scene) are shown on a flat virtual screen.
    bool  menuQuad          = true;
    bool  menuStyle         = true;   // sharp letters and the darker panel in the game's menus
    float menuDistance      = 3.0f;   // metres from the eyes
    float menuAngleBelow    = 8.0f;   // degrees below eye level (screen centre)
    float menuTextHeight    = 12.0f;  // text height in mm per metre of distance
    float menuScale         = 1.8f;   // extra size multiplier for fine tuning
    bool  cutsceneScreen    = true;   // in-game cutscenes on the same virtual screen, as a 3D film
    float cutsceneDepth     = 1.0f;   // their stereo strength (x your IPD; 0 = flat)
    float cutsceneConvergence = 2.5f; // metres in front of the cutscene camera that sit on the screen

    // Gameplay
    bool  headAim           = true;   // level body camera + headset look; the game's aim follows the head
    bool  aimAutoFlip       = false;  // let the head-aim learner reverse an axis it thinks is inverted
    bool  gameControls      = true;   // motion controllers play the game (move, turn, fire, ...)
    float smoothTurnSpeed   = 150.0f; // degrees per second at full right-stick deflection
    float turnDeadzone      = 0.35f;  // right-stick deflection (0..1) ignored before turning starts
    float jumpHeight        = 40.0f;  // cm a jump is shown to lift you (at least the game's own rise)
    bool  fixJumpPhysics    = true;   // let the game's jump leave the ground at VR frame rates (physics.cpp)
    float jumpBoost         = 1.8f;  // jumps are shown this many times higher (game ~25 cm -> ~46 cm / 18 in)
    float snapTurnDegrees   = 0.0f;   // > 0: snap turn by this angle instead of smooth turn
    // VR SETTINGS (user, Dec 18)
    float snapAngle         = 45.0f;  // the snap angle kept while smooth turning is chosen
    bool  seated            = false;  // seated play: eye height re-locked each time gameplay resumes
    bool  handMovement      = false;  // the left stick walks where the left controller points (not the head)
    bool  vignette          = false;  // dark ring around the view while moving or turning
    int   playerSpeed       = 3;      // 1-5, 3 = the game's own walking / running speed
    bool  vrScope           = true;   // the sniper's magnified VR scope
    bool  smgScope          = true;   // the single SMG's 1.5x VR scope with 3x hold-to-zoom
    bool  showHud           = true;   // the game's health and ammo panels
    bool  showWaypoints     = true;   // the mod's objective waypoint markers
    float gunPitch          = 0.0f;   // degrees every held gun is tilted up (+) or down (-) from the controller
    int   crosshairStyle    = 0;      // 0 the game's reticle, 1 thin +, 2 red dot laser sight
    int   hudPosition       = 0;      // HUD panel: 0 in front of the head, 1 inside of the right wrist
    float hudDistance       = 1.8288f;   // metres to the panel in front (6 ft)
    float hudSize           = 1.0f;   // HUD zoom 0.3-1: 1 = the HUD parts as large as fits the headset's view

    // Motion-controller weapon (needs HeadAim)
    bool  handAim           = true;   // the game aims where the right controller points (not the head)
    float aimConvergence    = 10.0f;  // metres: shots (fired from the eyes) cross the gun's line here
    bool  armsFollowHands   = true;   // first-person arms and gun drawn at the controllers
    float gunOffset[3]      = { -14.0f, -16.0f, 28.0f };  // where the game holds the gun, cm in view space (+X left)
    float armSplit          = 2.0f;   // cm: arm bones left of this (view space) follow the left controller
    bool  armIK             = true;   // sleeves bend at the elbow: shoulders on the body, wrists on the controllers
    float leftHandRoll      = 125.0f; // degrees the left hand / arm is turned about its forward axis
    float leftHandPitch     = 30.0f;  // degrees the left hand is tilted up (fingers up) from the controller
    float leftHandShift     = 1.5f;   // cm the drawn left glove is moved left (forearm and cuff stay)
    float riflePitch        = 40.0f;  // controller pitch for the SMP and sniper (old key; seeds their defaults)
    // v0.1.77: per gun, in kPitchGunTypes order (+ = barrel up). Defaults keep the
    // previous built-in tilts: rifles 40 down, shotguns / BBG / Meson 15 down.
    float weaponPitch[kPitchGuns] = { -20.f, -40.f, -40.f, -15.f, -15.f, -40.f, -15.f, -15.f };
    bool  mesonHandle       = true;   // Meson Cannon: mod-drawn alien grip held by the right glove
    float mesonHandleAlong  = 0.32f;  // where the grip sits along the Meson, rear (0) to front (1)
    float mesonSupportAhead = 22.0f;  // cm from the grip to the left hand's support point
    float mesonOffset[3]    = {};     // cm nudge of the Meson on its grip (+X left, +Y up, +Z forward)
    float armScale          = 1.0f;   // size of the first-person arms and hands (thickness and hands; reach unchanged)
    bool  armCaps           = false;   // solid caps over the sleeves' open ends (shoulder, wrist)
    BodyMode body           = BodyMode::HazmatResponder;
    bool  floatingHands     = true;   // only the game's hands on the controllers: its sleeves are not drawn
    bool  handsWithoutWeapon = true;  // the game draws the hands with no weapon too (patch in A51.exe)
    bool  bodyHands         = false;  // the body's own hands (0: the game's hands and gun at the wrists)
    bool  bodyShowHead      = false;  // draw the body's head (debug; you look out of it)
    float bodyBack          = 22.0f;  // cm the body stands behind the eyes
    float bodyBrightness    = 1.0f;   // responder suit lighting (textures are never recoloured)
    float bodyOlive         = 1.0f;   // olive lean of the light on the grey suit fabric and gear
    bool  solidArms         = true;   // first-person arms drawn without back-face culling (no see-through gaps)
    float zoomMagnification = 1.0f;   // right grip quick zoom (1 = off)
    float sniperScopeZoom   = 3.0f;   // sniper toggles between base and double
    bool  gunCrosshair      = true;   // stereo crosshair on the gun's line
    bool  crosshairProbe    = false;  // measure where the line hits with GPU occlusion queries (crashed the NVIDIA driver)
    bool  cullFollowsHead   = true;   // point the culling frustum along the head
    bool  focusReticle      = true;   // native focus circles at object depth and stereo scanner brackets
    float scanBracketRange  = 304.8f; // cm from head to active lore bounds (0 = no proximity brackets)
    bool  bodyArmGaps       = false;  // black joints closing the body's arm gaps (elbow, wrist)
    bool  bodyRigidArms     = false;  // body arms as 3 rigid pieces each (0: the NPC model's own skinning)
    float reticleSizeDeg    = 1.2f;   // the gun reticle (the game's own pieces), degrees across at rest
    bool  scannerOnArm      = true;   // legacy key name for hold X to use the native scanner
    // v0.1.60: 1 = forearm scanner (v0.1.59: L pose, frozen arm, boot clip on
    // the forearm, 40% larger); 0 = the game's animation on the hazmat suit,
    // held relative to the player from equip, started by holding X alone.
    bool  scannerForearm    = true;    // ScannerOptionB=1 selects the original animation
    bool  weaponWheel       = true;   // hold right grip, move the right hand, release to select
    float meleeSwingSpeed   = 2.5f;   // m/s of the right controller that is a melee hit (0 = off)
    float mutantClawPitch   = 0.0f;   // extra degrees the left mutant claw is tilted up (- = fingers down), after the automatic mirror of the right
    bool  mutantVisionClouds = false; // keep the mutant vision effect's rising cloud sprites
    int   mutantVision      = 2;      // scene processing strength (1-4, 0 disables mutant vision)
    float mutantLunge       = dash::kFallbackCm; // untargeted distance in cm, 0 disables all dashes
    float plasmaThrowScale  = 2.0f;              // Jumping Bean hand-throw speed multiplier
    float plasmaRangeScale  = 2.0f;              // Horizontal travel relative to v0.9.45
    float plasmaImpactDistance = 10.f;           // Metres from player for first-impact plasma, 0 = retail
    bool  mutantHeadAim     = true;   // mutant form: the game's aim and the mutant X follow the head, not the right claw
    // In-game cutscenes that play as the game made them, never skipped (their audio descriptor,
    // as logged by "Cutscene: name ..."; comma-separated, case-insensitive, part of a name works).
    char  noSkipCutscenes[512] = {};
    int   gloveStyle        = 2;      // 0 = the game's grey hazmat gloves, 1 = black with graphite accents, 2 = graphite and black
    int   mirrorWindow      = 2;      // desktop picture: 0 = real fullscreen, 1 = borderless window, 2 = borderless, fills the monitor
    int   mirrorWidth       = 0;      // the window's size in monitor pixels, 0 = automatic; the headset's render size is separate
    int   mirrorHeight      = 0;
    bool  hideCrosshair     = true;   // hide the game's flat crosshair (it follows the head, not the gun)
    bool  manualReload      = true;   // B ejects the magazine; reload by hand from the left hip
    float hideReloadSeconds = 0.0f;   // unused: the game's own reload no longer runs (kept for old ini files)
    bool  slideRack         = true;   // left grip pinches the pistol slide, left trigger works the SMP lever
    int   gunSound[4]       = { 1, 3, 2, 5 };   // magazine out, magazine in, dry fire, slide rack: the game's EGL_RELOAD_n (0 = the mod's own)
    float bodyHandScale     = 1.15f;  // size of the body's own hands (decon, cutscenes), 1 = the NPC's

    // Culling: widen the game's frustum to cover the headset's view
    bool  wideCulling       = true;
    float cullMarginDegrees = 15.0f;  // extra degrees around the eyes' view (head-aim lag, game camera sway)
};

void          LoadConfig();
const Config& GetConfig();
// The VR SETTINGS screen changes these live (and saves them with SaveConfigValue).
Config&       MutableConfig();
void          SaveConfigValue(const wchar_t* key, float value);
void          SaveWeaponPitch(int gun);   // v0.1.77: writes weaponPitch[gun] to its Pitch... key

} // namespace vr
