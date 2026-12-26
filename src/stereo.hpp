#pragma once

#include <d3d9.h>

// Per-eye camera matrices for Area 51 (Entropy engine).
//
// Engine conventions (see CLAUDE.md, "Coordinate and math conventions"):
//   * units are centimetres
//   * view space is +X = left, +Y = up, +Z = forward (right-handed)
//   * the projection negates X: P[0][0] = -1/tan(hFOV/2)
//   * matrices are stored like D3DMATRIX (row-vector, m[row][col])
//
// The game sets its camera in two ways, and both are intercepted:
//   1. SetTransform(D3DTS_VIEW / D3DTS_PROJECTION)  (eng_SetView, fixed-function meshes)
//   2. SetVertexShaderConstantF: View * Projection (retail: c92) or a
//      per-object Object * View * Projection (most of the world in gameplay)
namespace vr {

// One eye, as reported by OpenXR in the LOCAL reference space.
struct EyePose
{
    float orientation[4];   // quaternion x, y, z, w
    float position[3];      // metres, OpenXR axes (+X right, +Y up, -Z forward)
    float angleLeft;        // radians (negative)
    float angleRight;       // radians (positive)
    float angleUp;          // radians (positive)
    float angleDown;        // radians (negative)
};

namespace stereo {

void SetEyePoses(const EyePose eyes[2], bool steamVR = false);
// OpenXR LOCAL metres, including the configured IPD, before world scaling.
bool RenderEyePosition(int eye, float position[3], bool projectedFilm = false);
void InvalidatePoses();

// Called once per presented frame (frame boundary).
// eye: 0 = left, 1 = right. canRender: OpenXR wants a frame this cycle.
void SetActiveEye(int eye, bool canRender, long long displayTimeNs = 0);
float ViewStepSeconds();
void Deactivate();
bool IsActive();
// False for an incomplete scene or a cut between the two eye images.
bool CanCaptureEye();
void EyeForwardUV(float centre[2],float span[2]=nullptr);

// True if the frame since the last call showed a menu: it set the state
// manager's menu camera (front end, pause, dialogs) or no game camera at all
// (loading screens).
bool ConsumeFrameIsMenu();

// After a PROJECTION call: a VIEW matrix the hook must also set (3D sprites
// use an identity VIEW that needs the eye offset), or nullptr.
const D3DMATRIX* TakeViewFixup();

// Returns the matrix to pass on: either `in` unchanged or `scratch` (patched).
const D3DMATRIX* FilterTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* in, D3DMATRIX* scratch);

// Returns the constants to pass on: either `data` unchanged or `scratch` (patched).
const float* FilterVertexShaderConstants(UINT startRegister, const float* data, UINT vector4fCount,
                                         float* scratch, UINT scratchVector4fCapacity);

void LogStats();

// Head aim (HeadAim=1): the scene is rendered from the game camera's
// position with a level body yaw that belongs to the mod; the headset adds
// head yaw, pitch and position. The game's own yaw/pitch (aim, movement
// direction, gun) are steered toward the head with mouse input.
struct AimState
{
    bool  valid      = false;
    float yawError   = 0.0f;   // radians the game camera must still turn (target - game)
    float pitchError = 0.0f;
    float gameYaw    = 0.0f;   // the game camera's yaw / pitch in the frame just finished
    float gamePitch  = 0.0f;
    float hand       = 1.0f;   // +1 if the game's view axes are right-handed
    float moveRotation = 0.0f; // head yaw minus aim yaw (radians, + = head left of the aim):
                               // turns the walking stick so walking stays head-relative
};
AimState GetAim();              // valid after SetActiveEye, for the frame just finished
void     TurnBody(float radiansRight);
bool     FaceCheckpoint(float worldYaw);
bool     HeadAimActive();

// Motion controllers (HandAim / ArmsFollowControllers): aim poses in OpenXR
// LOCAL space, once per frame after SetActiveEye.
void SetHandPoses(const bool valid[2], const float orientation[2][4], const float position[2][3]);
bool HandAimActive();
// Mutant form with MutantHeadAim: the game aims along the head, not the right claw.
bool MutantHeadAim();
// The draw BeforeDraw just handled is a glove piece posed from the pistol template (no gun).
bool LastDrawFromTemplate();   // the game aims with the right controller this frame
bool LastDrawMatchesGlove();   // indexed geometry and bind pose match the player's glove template
bool LastGlovePatchUv(float bounds[2][4]);
// True during native playback and the transition back to tracked hands.
bool MeleePoseActive();
void RequestPunch(int hand,const float direction[3]);
void RequestMutantSwipe(int hand);
// The eye matrices of the frame being rendered and the right controller's
// ray in world space (for the laser sight). False if not available.
bool GetLaser(D3DMATRIX* view, D3DMATRIX* proj, float origin[3], float direction[3]);
// World pose of the in-game scope glass, only for the current eye draw.
bool GetScopeLens(D3DMATRIX& lens);
// The same tracked glass in both headset eye spaces, in game centimetres.
bool GetScopeEyes(D3DMATRIX (&eyes)[2]);
// Before the next scene, use the tracked glass to decide whether the
// entire first eye can be devoted to the magnified image.
void PrepareScopePass(float zoom);
bool GetSmpScopeAim(float direction[3]);
bool GetSmpScopeProbe(D3DMATRIX* view,D3DMATRIX* proj,float origin[3],float direction[3]);
void SetSmpScopeAimDistance(float cm);
float ScopeRenderZoom();

// Measured distance (world cm) from the right controller to whatever its ray
// hits (sight probe). The game's aim converges there, so shots land on the
// crosshair. valid = false: fall back to AimConvergence.
void SetAimDistance(bool valid, float centimetres);
int  CurrentEye();   // 0 = left, 1 = right (frame being rendered)

// The player is walking / jumping (left stick, A): the camera-offset learner
// only learns while the body stands still.
void SetLocomotion(bool moving);
// Quick zoom (right grip): magnify both eyes by ZoomMagnification while held.
void SetZoom(bool held);
// Current quick-zoom magnification (eased; 1 = none): drawn as a lens (sight::DrawLens).
float GetZoom();
// Hold the first-person arms / gun in their last pose (hides the game's reload animation).
void SetFreezeArms(bool freeze);
// Live headset aim for scan targets and the far end of the laser.
bool GetScannerTransform(D3DMATRIX* transform);
// The laser nozzle follows the device on the tracked forearm (A) or the
// arm pose established at equip (B), including the compartment offset.
bool GetScannerDeviceTransform(D3DMATRIX* transform);
// v0.1.57: left forearm held level across the body (L shape), and the
// frozen left arm while scanning.
bool ScannerArmPose();
// v0.1.66: the last BeforeDraw was the game's scanner arm sleeve (read and cleared).
bool TakeScannerSleeveDraw();
bool TakeScannerHousingDraw(); // original moving covers, base and sidewalls
// v0.1.75: the last BeforeDraw was a piece of the original-style scanner (read and cleared).
bool TakeScannerDeviceDraw();
void SetLeftHandFrozen(bool frozen);
// Suppress hand aim while the native scanner boots, runs and settles.
void SetScanAim(bool look);
// The game's own camera of the frame being drawn (VIEW, PROJECTION as the game set them).
bool GetGameCamera(D3DMATRIX* view, D3DMATRIX* proj);
// The jump button went down: the next rise of the game camera is a jump (shown
// JumpBoost times higher). Other rises (standing up from a crouch) are not boosted.
void NoteJumpPressed();
// The body left the ground now (also a press held over until landing), and will rise this far.
void NoteJumpLaunched(float peakCm);
void NoteMutantDashStep(bool teleport=false);
// The game camera's world position (last frame seen).
bool GetGameCameraPosition(float position[3]);
// After BeforeDraw: true = don't draw it (the game's sleeves, replaced by the body).
bool TakeSkipDraw();
unsigned ClawCuffTriangles();
bool LastDrawIsClaw();
bool ClawSwipeActive(int hand);
// Game frames since start (one per eye image).
unsigned FrameNumber();
// For the body: the eyes' centre (world, cm) and the torso's horizontal forward (world).
bool GetBodyFrame(float head[3], float forward[3]);
// The game hand's wrist (world) as placed on the controller by the arm IK, recent frames only.
bool GetWristTarget(int hand, float position[3]);
// A visible game glove's heel and forearm axis (world) this frame, if it was drawn.
bool GetGloveWrist(int hand, float heel[3], float axis[3]);
bool GetGrenadePalm(int hand, float position[3], float forward[3], float up[3], bool drawing=false);
bool GetWaistFrame(bool left, D3DMATRIX& frame, bool world=false);
// Without a gun, the game's gloves are drawn in the recorded pistol pose (this or last frames).
bool TemplateHandsShown();
// A controller's pose in the world: position, forward (pointing) and up axes.
struct ControllerAxes { float forward[3], up[3]; };
void TrackingVelocityToWorld(const float metresPerSecond[3],float world[3]);
bool GetHandWorld(int hand, float position[3], float forward[3], float up[3], bool rawController = false,
                  ControllerAxes* physicalAxes = nullptr);
// The game's physics says the jump in progress will lift the body this many cm
// (from its take-off speed and gravity); the view scales it to JumpHeight.
void NoteJumpPredicted(float peakCm);
// The arm joints solved by the arm IK this frame (game world, cm), and the
// sleeve's radius there: shoulder, elbow and wrist of each arm. Returns the count.
int GetArmJoints(float centres[][3], float radii[], int max);

// The head (eye midpoint) in world space for the frame being rendered:
// position (cm) and camera-to-world rotation rows (X = left, Y = up, Z = forward).
bool GetHeadWorld(float position[3], float rows[3][3]);

// Before each draw: re-uploads first-person bones moved to the controllers,
// through `upload` (the original SetVertexShaderConstantF). The draw call is
// needed to read the mesh's vertices (which bone holds which arm).
using UploadFn = void (*)(UINT startRegister, const float* data, UINT vector4fCount);
struct DrawCall
{
    IDirect3DDevice9* device;
    D3DPRIMITIVETYPE  type;
    INT               baseVertex;
    UINT              minIndex, numVertices, startIndex, primitiveCount;
};
// true: a first-person arms / gun draw (re-posed)
bool BeforeDraw(const UploadFn& upload, const DrawCall* call);   // call = nullptr: not indexed
// Diagnostics (v0.1.47): the stage the last BeforeDraw reached, whether it
// used a bone outside the near box, and whether a dual shotgun kick is playing.
int  LastDrawStage();
bool LastDrawFarBone();
bool DualFiring();
bool ConsumeGripChanged();   // the left hand took or let go of the gun since the last call
bool TwoHandGrip();
bool LeftReloadPose();
bool NoteSupportShot(); // called from the frame update on a confirmed shot
// The left controller is where the game's left hand sits on the gun (within grip reach).
bool LeftHandAtGunGrip();
// The left grip is squeezed to hold the gun (input.cpp): two hands on the gun only then.
void SetLeftGripOnGun(bool held);

// For drawing objects of our own (magazines) in the eye being rendered:
// eye VIEW and PROJECTION, and the LOCAL (play space, engine cm) -> world transform.
bool GetEyeFrame(D3DMATRIX* view, D3DMATRIX* proj, D3DMATRIX* worldFromLocal);
// Scenery uses the current world lens, including a magnified eye pass.
bool GetWorldEye(D3DMATRIX* view, D3DMATRIX* proj);
// The world-to-clip matrix the game's shaders get for the eye being rendered (as
// patched into their constants), row-vector form.
bool GetSkinCamera(D3DMATRIX* w2c);
// Hand pose in LOCAL engine space (row-vector: rows = left, up, forward axes; row 3 = position, cm).
bool GetHandLocal(int hand, D3DMATRIX* localFromHand);
// Meson Cannon handle: the right grip's frame (controller -> LOCAL, as GetHandLocal)
// while the handle is fitted and in use; false otherwise (nothing to draw).
bool MesonHandleFrame(D3DMATRIX* localFromHand);
D3DMATRIX HeldMagazineFrame(const D3DMATRIX& hand, float height, float towardFingers, float clearance);
// Head position (LOCAL engine space, cm) and yaw (radians, + = to the left).
bool GetHeadLocal(float position[3], float& yaw);
bool GetWheelAxes(float right[3], float up[3]);

// Muzzle (muzzle.cpp). The game's muzzle-flash transform for fire point i (game world,
// row-vector, as matrix4 / D3DMATRIX): learns where the game's muzzle is in its camera
// space, then moves the matrix onto the gun as the mod draws it (the controller).
// false: left alone (not active, no hand).
bool MoveMuzzleFx(int firePoint, float l2w[16]);
// The pistol's flash (left where it is): measures its muzzle and barrel direction, so
// its shots and the crosshair follow the drawn barrel.
void NoteMuzzle(int firePoint, const float l2w[16]);
// Where a shot from fire point i leaves the gun as the mod draws it, and the barrel's
// direction (game world). false until the game's muzzle was seen once (its first flash).
bool GunMuzzle(int firePoint, float position[3], float direction[3]);
// The drawn barrel of the gun in a hand (0 left, 1 right), game world: the laser sight.
bool GunBarrel(int hand, float position[3], float direction[3]);

// The gun in the right hand, measured from its own mesh every frame, in the
// right controller's frame (as GetHandLocal(1): cm, +X left, +Y up, +Z forward).
struct GunGeometry
{
    float gripBottom[3];   // middle of the bottom of the pistol grip (the magazine well)
    float gripUp[3];       // unit vector up the grip
    float slideRear[3];    // top rear of the slide (where the left hand grabs it)
    float slideBack[3];    // unit vector the slide moves when it opens (toward the shooter)
};
bool GetGunGeometry(GunGeometry& out);

// The game drew its first-person arms recently (0.3 s). Not drawn: the camera is
// taken over (decontamination walk, cutscenes); the body is hidden then.
bool GameArmsShown();
// Cutscene screen: the game's own camera is rendered as a 3D movie (two eyes side by
// side, CutsceneDepth x your IPD apart, converging CutsceneConvergence metres in
// front) and shown on the virtual screen instead of around you. No head tracking,
// no hands, no aim steering.
void SetCinema(bool on);
bool CinemaActive();
unsigned CatwalkDeck();
// While on (the elevator film), logs how far the lift is apart between the eyes.
void WatchLift(bool on);
// The gun's slide drawn this many cm back (0 = closed). The slide is found by
// watching the game's own fire animation move it (remembered in vr_mod_gun.ini).
void SetSlideBack(float centimetres);
bool SlideKnown();

} // namespace stereo
} // namespace vr
