#include "stereo.hpp"

#include "body.hpp"
#include "bbg.hpp"
#include "config.hpp"
#include "cull.hpp"
#include "gamestate.hpp"
#include "hatch.hpp"
#include "catwalk.hpp"
#include "grenade.hpp"
#include "hazmat.hpp"
#include "hand_items.hpp"
#include "log.hpp"
#include "melee_pose.hpp"
#include "mesh_copy.hpp"
#include "meson.hpp"
#include "mutant_hands.hpp"
#include "mutant_impact.hpp"
#include "muzzle.hpp"
#include "reload.hpp"
#include "rifle.hpp"
#include "scope.hpp"
#include "shotgun.hpp"
#include "booth_glass.hpp"
#include "sound.hpp"
#include "wheel.hpp"
#include "xr_session.hpp"

#include <DirectXMath.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace vr::stereo {
namespace {

constexpr float kRadToDeg       = 57.29577951f;
constexpr float kMetresToEngine = 100.0f;   // Entropy world units are centimetres

// The menus' camera: state_mgr::m_View (StateMgr.cpp:304-306) is fixed at
// (1356, -1922, -285) looking at the origin. state_mgr::Render sets it before
// drawing any UI (front end, pause menu, dialogs). Confirmed in the retail log.
constexpr float kMenuCameraPos[3] = { 1356.0f, -1922.0f, -285.0f };

// Row-vector 4x4, same memory layout as D3DMATRIX.
struct Mat4
{
    float m[4][4];
};

Mat4 Identity()
{
    Mat4 r{};
    for (int i = 0; i < 4; ++i)
        r.m[i][i] = 1.0f;
    return r;
}

Mat4 Mul(const Mat4& a, const Mat4& b)
{
    Mat4 r{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
        {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k)
                sum += a.m[i][k] * b.m[k][j];
            r.m[i][j] = sum;
        }
    return r;
}

// Inverse of a rigid transform [R ; t] (row vectors): [R^T ; -t R^T].
Mat4 InverseRigid(const Mat4& a)
{
    Mat4 r = Identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            r.m[i][j] = a.m[j][i];
    for (int j = 0; j < 3; ++j)
        r.m[3][j] = -(a.m[3][0] * a.m[j][0] + a.m[3][1] * a.m[j][1] + a.m[3][2] * a.m[j][2]);
    return r;
}

Mat4 FromD3D(const D3DMATRIX& d)
{
    Mat4 r;
    std::memcpy(r.m, d.m, sizeof(r.m));
    return r;
}

void ToD3D(const Mat4& a, D3DMATRIX* d)
{
    std::memcpy(d->m, a.m, sizeof(a.m));
}

bool IsIdentity(const Mat4& a)
{
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            if (std::fabs(a.m[i][j] - (i == j ? 1.0f : 0.0f)) > 1e-5f)
                return false;
    return true;
}

// The game's 3D projection (view::UpdateV2C) has w = z. Orthographic
// matrices are left alone.
bool IsPerspective(const Mat4& p)
{
    return std::fabs(p.m[2][3] - 1.0f) < 1e-4f && std::fabs(p.m[3][3]) < 1e-4f &&
           std::fabs(p.m[0][0]) > 1e-6f && std::fabs(p.m[2][2]) > 1e-6f;
}

bool NearlyEqual(float a, float b)
{
    const float scale = std::fmax(1.0f, std::fmax(std::fabs(a), std::fabs(b)));
    return std::fabs(a - b) <= 1e-3f * scale;
}

bool MatrixEqual(const Mat4& a, const Mat4& b)
{
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            if (!NearlyEqual(a.m[i][j], b.m[i][j]))
                return false;
    return true;
}

// v_view = v_world * R + t  ->  camera position c = -t * R^T
void CameraPosition(const Mat4& v, float pos[3])
{
    for (int j = 0; j < 3; ++j)
        pos[j] = -(v.m[3][0] * v.m[j][0] + v.m[3][1] * v.m[j][1] + v.m[3][2] * v.m[j][2]);
}

bool IsMenuCamera(const Mat4& v)
{
    float pos[3];
    CameraPosition(v, pos);
    const float dx = pos[0] - kMenuCameraPos[0], dy = pos[1] - kMenuCameraPos[1], dz = pos[2] - kMenuCameraPos[2];
    return dx * dx + dy * dy + dz * dz < 5.0f * 5.0f;
}

// In tracked gameplay a fast change in the engine's aim is independent
// of the HMD. For a film, check all axes (a roll cut can keep the same forward).
bool IsSameCamera(const Mat4& a, const Mat4& b, bool tracked, bool film)
{
    float pa[3], pb[3];
    CameraPosition(a, pa);
    CameraPosition(b, pb);
    const float dx = pa[0] - pb[0], dy = pa[1] - pb[1], dz = pa[2] - pb[2];
    const float limit = film ? 50.f : 150.f;
    if (!(dx*dx+dy*dy+dz*dz < limit*limit)) return false;
    if (tracked) return true;
    float trace = 0;
    for (int i=0; i<3; ++i)
        for (int j=0; j<3; ++j)
            trace += a.m[i][j]*b.m[i][j];
    return trace > (film ? 2.9696f : 2.88f); // trace = 1 + 2*cos(angle), 10 or 20 degrees
}

struct EyeData
{
    Mat4  eyeFromCamera;   // inverse of the eye's pose inside the game camera's space
    float tanLeft, tanRight, tanUp, tanDown;
    float offsetCm[3];     // eye position in game view space (cm, engine axes)
    float positionMetres[3]; // same position in the OpenXR layer's LOCAL space
};

constexpr int kMaxVsLayouts = 32;

struct State
{
    bool    posesValid = false;
    bool    active     = false;
    int     eye        = 0;
    EyeData eyes[2]    = {};
    long long previousDisplayNs = 0;
    float viewStep = 0;

    // Last *scene* camera the game set (identity / menu views and ortho projections skipped).
    // gameView is what the game set (used to recognise its shader constants);
    // renderView is the camera actually rendered (camera lock).
    bool haveSceneView = false;
    bool haveSceneProj = false;
    Mat4 gameView      = {};
    Mat4 renderView    = {};
    Mat4 sceneProj     = {};
    bool   w2cDirty    = true;
    Mat4   gameW2C     = {};
    Mat4   eyeW2C      = {};
    bool   haveClipBasis = false;
    double invClipBasis[4][4] = {};
    double clipRoundoff = 0;

    // Per frame: the game's main camera is the first scene VIEW of the frame.
    // The engine re-sets it for every immediate-mode batch (d3deng_draw.cpp:312).
    bool haveFrameCamera = false;
    Mat4 frameCamera     = {};
    // What is rendered in place of the frame camera: the level (head-aim)
    // camera, and in the right-eye frame the left-eye frame's camera (lock).
    bool haveLeftCamera  = false;
    Mat4 leftCamera      = {};   // the game's camera in the left-eye frame
    Mat4 leftRender      = {};   // what the left-eye frame rendered
    bool pairRejected    = false;
    unsigned long lockedPairs = 0, rejectedPairs = 0;
    bool replaceThisFrame = false;
    Mat4 frameRender     = {};
    // The last finished frame's camera (rendered one if replaced): hand / head world
    // positions asked between frames (input at Present) use it.
    Mat4 lastBase        = {};
    bool haveLastBase    = false;
    Mat4 correction      = {};   // inverse(frameCamera) * frameRender (view space -> rendered view space)

    // Head aim: the body's yaw is ours; the headset adds head yaw and pitch.
    bool  headAim       = false;
    bool  bodyYawValid  = false;
    float bodyYaw       = 0.0f;
    float hand          = 1.0f;   // handedness of the game's view axes
    float headYaw       = 0.0f;   // head yaw / pitch relative to the body (radians)
    float headPitch     = 0.0f;
    // The game camera of the frame in progress, and the aim result of the last one
    bool  frameAnglesValid = false;
    float frameYaw = 0.0f, framePitch = 0.0f;
    AimState aim;
    int   aimMismatchFrames = 0;
    float prevAbsYawError   = 0.0f;
    unsigned long aimResyncs = 0;

    // Stabilised camera position (head aim)
    bool  stableValid  = false;
    bool  dashStep = false;
    float stablePos[3] = {};
    LARGE_INTEGER stableLast = {};
    uintptr_t anchorPlayer = 0;
    float eyeBelowTop = 0.f;
    unsigned long anchoredViews = 0, fallbackViews = 0;
    float swayMax = 0.0f;   // largest game-camera offset seen since the last stats line (cm)
    bool  inJump     = false;   // a jump in progress (shown boosted)
    float jumpBase   = 0.0f;    // steadied eye height at take-off
    float jumpPeak   = 0.0f;    // highest the game camera rose this jump (cm)
    float         jumpSeconds = 0.0f;
    float         jumpSpeed   = 0.0f;    // shown rise speed (cm/s) while following the arc
    float         jumpRawLast = 0.0f;
    bool          jumpArc     = false;
    bool  jumping    = false;   // vertical camera move past the jump threshold: followed fully
    bool  scanAim    = false;   // pause controller steering through scanner animation
    Mat4 scanArmLocal{};        // Option B's starting pose in tracking space, shared by both eyes
    uintptr_t scanArmPlayer = 0;
    unsigned scanArmLife = 0;
    float zoom       = 1.0f;    // current magnification
    float zoomTarget = 1.0f;
    Mat4 lensInHand{};
    Mat4 smpLensInHand{};
    uintptr_t smpLensItem=0;
    unsigned smpLensFrame=0;
    uintptr_t lensItem=0;
    bool followLens=false;
    float scopeZoom=0.f, scopeOffsetX=0.f, scopeOffsetY=0.f;
    bool smpScopeRightView=false;
    float smpScopeAimCm=0.f;
    float riseMax = 0.0f;   // highest the game camera rose above the steadied view (jumps), cm

    // Motion controllers (aim poses), in LOCAL engine space: hand-local -> LOCAL.
    // Updated with the left-eye frame only, so both eyes see the same hands.
    bool  handValid[2]      = {};
    Mat4  localFromHand[2]  = {};
    Mat4  localFromHandRaw[2] = {};   // the same before the hazmat grip pullback (pistol template)
    Mat4  localFromController[2] = {}; // tracked orientation before weapon pitch
    float aimLocalYaw = 0.0f, aimLocalPitch = 0.0f;   // where the game should aim (LOCAL)
    bool  handAimUsed = false;

    // Body pivot: the game camera rides the arms rig, so its position swings
    // with the game's aim (which follows the gun): camera = pivot + offset * R.
    // The offset (game camera axes) is learned while standing still.
    float  rigOffset[3]   = {};
    double rigN[3][3]     = {};
    double rigR[3]        = {};
    bool   rigPrevValid   = false;
    float  rigPrevPos[3]  = {};
    float  rigPrevRot[3][3] = {};
    unsigned long rigSamples = 0;
    bool   locomotion     = false;

    // Measured gun-ray distance (sight probe)
    bool  aimDistanceValid = false;
    float aimDistanceCm    = 1000.0f;

    // First-person arms / gun follow the controllers (skinned bone constants)
    // Retail skinning: each bone is 3 vec4 (rows of its world matrix) at c0 + 3n.
    // Each draw's vertices say which register each vertex uses, so every bone
    // is known by the mesh part it moves (left arm / right arm / gun).
    struct BoneSlot
    {
        bool  close   = false;     // origin within reach of the camera (cheap pre-filter)
        int   applied = -1;        // transform currently on the GPU: -1 = game's, 0 = left hand, 1 = right hand
        float raw[12] = {};        // as the game uploaded it
    };
    static constexpr int kBoneSlots = 21;   // c0 .. c62
    BoneSlot slots[kBoneSlots];
    bool  handXformValid = false;  // handXform computed for this frame
    Mat4  handXform[2] = {};       // world -> world: the game's hand anchor -> the controller
    Mat4  armXform[2]  = {};       // the same, then scaled by ArmScale about the controller (hands, sleeves)
    float handCentre[2][3] = {};   // the controllers (world): the arms scale about them
    float clawWrist[2][3] = {}, clawAxis[2][3] = {};
    bool clawAligned[2] = {};
    struct ClawSample { unsigned frame=0; uintptr_t item=0; float view[3]{}; } clawSample[2];
    bool  twoHandGrip = false;     // left hand on the gun: left arm keeps the game's pose
    bool  pistolSupport = false;   // acquired with both controllers tracked
    float pistolAnchor[3] = {};    // view-space support point at acquisition, before recoil
    bool  dualWeapon  = false;     // two guns (Dual SMP Rifles, ...): the left one is on the left controller
    bool  gripChanged = false;
    float anchorLeft[3] = { 14.0f, -16.0f, 28.0f };   // where the game's left hand is (view space, learned)
    bool  leftFrontValid = false;  // this frame: front-most left-arm part seen (view space)
    float leftFront[3]   = {};
    // Mutant claws (One of Them): where the game holds the right claw (view space,
    // learned like anchorLeft; the gun's GunOffset does not apply to them).
    float anchorRight[3] = { -14.0f, -16.0f, 28.0f };
    bool  rightFrontValid = false;
    float rightFront[3]   = {};
    float modelSign      = 0.0f;   // > 0: the arms model's +X is the view's left
    unsigned long bonesMoved = 0, fpDraws = 0, leftBones = 0, gripDraws = 0, analysed = 0, unreadable = 0;
    int   boneLogFrames = 0;
    bool  loggedBoneFrame = false;

    // 3D sprites (particles, glows, muzzle flashes) are transformed into view
    // space on the CPU and drawn with an identity VIEW (d3deng_draw.cpp:301-307).
    bool      lastProjPerspective = false;
    bool      lastViewIdentity    = false;
    bool      identityViewPatched = false;
    bool      fixupPending        = false;
    D3DMATRIX fixup               = {};

    // Frame classification (menu screen)
    bool sawGameCamera = false;
    bool sawMenuCamera = false;

    // Cutscene screen (SetCinema): the game's camera with side-by-side eyes.
    bool  cinema = false;
    unsigned catwalkDeck = 0;
    bool watchLift = false;
    bool  haveFilmHistory = false, haveFilmLens = false;
    Mat4  filmBase = {}, filmLens = {};
    unsigned long filmPairs = 0, filmResets = 0;
    DWORD lastArmsTick = 0;   // last first-person arms draw (GetTickCount)

    // Statistics
    unsigned long viewCalls = 0, viewPatched = 0, viewLocked = 0, spritePatched = 0, menuViews = 0;
    unsigned long projCalls = 0, projPatched = 0;
    unsigned long projectedTextures = 0, headCopies = 0;
    unsigned long vsMatched = 0, vsPatched   = 0, vsObject = 0;

    // SetVertexShaderConstantF call shapes seen (diagnostics)
    unsigned vsLayouts[kMaxVsLayouts] = {};
    int      vsLayoutCount = 0;

    // One-time log flags
    bool loggedFirstView   = false;
    bool loggedFirstProj   = false;
    bool loggedFirstEyes   = false;
    bool loggedFirstSprite = false;
    bool loggedVsMatch     = false;
    double liftY[8]{}, liftWorst = 0, liftSum = 0;   // the elevator film's lift, eye against eye
    unsigned liftSeen = 0, liftPairs = 0;
    unsigned long long liftFrame = 0;
    bool loggedVsOverflow  = false;
    int  viewLogsLeft      = -1;   // initialised from config on first use
    int  projLogsLeft      = -1;
};

State g;
melee::Blend g_melee;
// These are rigid maps from the native camera to XR LOCAL. Capture the
// entry pose once so a physical gesture cannot double the animated swing.
Mat4 g_meleeEntry[2]{};
bool g_mutantSwing = false;
melee::Blend g_mutantBlend;
int g_mutantPending = -1, g_mutantSwingHand = -1;
DWORD g_mutantRequested = 0;
DWORD g_mutantStarted = 0;
int g_mutantAttackState = -1;
MutantSweep g_clawSweep{};
uintptr_t g_mutantWeapon = 0;
// Mutant claws: each game forearm's direction in the game camera (eased), and
// the turn that lays the left claw's forearm onto the mirror of the right's.
bool  g_mutantClaws = false;
bool  g_clawForeValid[2] = {};
float g_clawFore[2][3] = {};
bool  g_clawAlignValid = false;
float g_clawAlign[3][3] = {};
float g_clawAlignDeg = 0.f;
bool g_captureMeleeEntry = false;
unsigned g_meleeFrames=0, g_meleeWristFrames[2]{};
struct Punch
{
    int hand=-1;
    uintptr_t player=0, item=0;
    unsigned requested=0, started=0;
    bool accepted=false;
    float direction[3]{};
};
Punch g_punch;

void UpdateMeleePose()
{
    const bool none=wheel::Unarmed();
    const bool eligible = g.active && g.headAim && !g.cinema && g.posesValid &&
        GetConfig().handAim && GetConfig().armsFollowHands &&
        gamestate::Valid() && gamestate::HoldsScanner()==0;
    const int state = eligible ? gamestate::PlayerAnimationState() : -1;
    const auto item = eligible ? gamestate::CurrentWeapon() : 0;
    const auto player = eligible ? gamestate::CurrentPlayer() : 0;
    const unsigned now = GetTickCount();
    // The game selects the native swipe and applies its hit. The controller
    // selects which hand receives the clip's local claw motion.
    const bool mutant = eligible && !none && gamestate::HoldsMutation();
    if (mutant || g_mutantWeapon)
    {
        if (!mutant || g_mutantWeapon != item)
        {
            g_mutantWeapon = mutant ? item : 0;
            g_mutantBlend = {};
            g_mutantSwingHand = -1;
            g_mutantStarted = 0;
            g_mutantAttackState = -1;
            g_clawSweep = {};
            if (!mutant) g_mutantPending = -1;
        }
        const bool wasSwing = g_mutantBlend.swinging;
        g_mutantBlend.Update(now, mutant ? player : 0, item, state);
        g_mutantSwing = g_mutantBlend.swinging;
        if (g_mutantSwing && (!wasSwing || state!=g_mutantAttackState))
        {
            const int request=now-g_mutantRequested <= 250 ? g_mutantPending : -1;
            g_mutantSwingHand = SwipeHand(request,state,g_mutantSwingHand);
            if (!g.handValid[g_mutantSwingHand] && g.handValid[1-g_mutantSwingHand])
                g_mutantSwingHand=1-g_mutantSwingHand;
            g_mutantAttackState=state;
            g_mutantStarted = now;
            g_mutantPending = -1;
            VR_LOG_INFO("Melee: mutant arc state %d, hand %d, requested %d, contact %d ms.",
                        state,g_mutantSwingHand,request,ClawContactMs(state));
        }
        if (!g_mutantBlend.Visible()) g_clawSweep={};
        else if (g.eye==0 || !GetConfig().lockCamera)
            g_clawSweep=ClawSweep(g_mutantSwingHand,impact::window.SwipeMs(g_mutantStarted,now)-ClawContactMs(g_mutantAttackState));
        g_punch = {};
        g_melee = {};
        g_captureMeleeEntry = false;
        if (mutant) return;
    }

    // Discard the rest of an interrupted clip even if it outlasts the
    // grenade release cooldown. A stowed item must never swing into view.
    static bool interrupted=false;
    const bool blocked=grenade::BlocksMelee();
    const bool request=none && g_punch.hand>=0 && g.handValid[g_punch.hand] &&
        player && player==g_punch.player && item==g_punch.item &&
        (g_punch.accepted || now-g_punch.requested<=250);
    const bool cancelled=blocked || (none && !request) || (!none && g_punch.hand>=0);
    interrupted=melee::IsSwing(state) && (cancelled || interrupted);
    if (cancelled || interrupted) {
        g_punch={}; g_melee={}; g_captureMeleeEntry=false;
        return;
    }
    if (request && melee::IsSwing(state) && !g_punch.accepted) {
        g_punch.accepted=true;
        g_punch.started=now;
    }
    const bool same = g_melee.Visible() && g_melee.player==player && g_melee.item==item &&
                      now-g_melee.tick<=250;
    const bool wasSwing = same && g_melee.swinging;
    g_melee.Update(now,player,item,state);
    if (g_punch.accepted && !g_melee.Visible()) g_punch={};
    if (!g_melee.Visible()) g_captureMeleeEntry = false;
    if (g_melee.swinging && !wasSwing)
    {
        g_captureMeleeEntry = !none;
        g_meleeFrames=g_meleeWristFrames[0]=g_meleeWristFrames[1]=0;
        if (none) VR_LOG_INFO("Melee: %s punch accepted in state %d.",g_punch.hand ? "right" : "left",state);
        else VR_LOG_INFO("Melee: native state %d on %s. Following paired hand and model clips.",
                         state,gamestate::CurrentWeaponType());
    }
    else if (wasSwing && !g_melee.swinging)
        VR_LOG_INFO("Melee: clip ended at state %d. Fresh glove wrists in %u left and %u right of %u frames.",
                    state,g_meleeWristFrames[0],g_meleeWristFrames[1],g_meleeFrames);
}

// The solved joints of each arm this frame (game world), for the joint caps.
struct ArmCap
{
    bool  valid = false;
    float joint[3][3] = {};   // shoulder, elbow, wrist
    float radius[3]   = {};
};
ArmCap g_caps[2];
unsigned g_frameNo = 1;   // game frames (SetActiveEye)
bool g_anchorSnap = false; // see NoteHeldLeft
float g_gameCamPos[3] = {};   // the game camera's position (world), last seen
bool  g_gameCamValid  = false;
float g_jumpPeakPredicted = 0.0f;   // cm the body will rise (from the game's physics), 0 = unknown
float    g_lastWrist[2][3]   = {};   // the game hands' wrists (world), from the arm IK
unsigned g_lastWristFrame[2] = {};
float g_rightGloveHeel[3] = {};
unsigned g_rightGloveFrame = 0;
// Both visible gloves' heels and forearm axes (world), for the avatar's wrist sleeves.
float g_gloveHeel[2][3] = {}, g_gloveDir[2][3] = {};
unsigned g_gloveFrame[2] = {};
bool     g_skipDraw          = false;   // the draw being prepared is not to be drawn (TakeSkipDraw)
unsigned g_clawCuffTriangles = 0;
bool g_lastClawDraw = false;

const char* EyeName(int eye) { return eye == 0 ? "LEFT" : "RIGHT"; }

void LogMatrix(const char* label, const Mat4& a)
{
    VR_LOG_INFO("%s", label);
    for (int i = 0; i < 4; ++i)
        VR_LOG_INFO("    [ %11.5f %11.5f %11.5f %11.5f ]", a.m[i][0], a.m[i][1], a.m[i][2], a.m[i][3]);
}

void DescribeView(const Mat4& v)
{
    float pos[3];
    CameraPosition(v, pos);
    // World direction of view +Z (forward) is column 2 of R.
    VR_LOG_INFO("    camera position (cm) = (%.1f, %.1f, %.1f), forward = (%.3f, %.3f, %.3f)",
                pos[0], pos[1], pos[2], v.m[0][2], v.m[1][2], v.m[2][2]);
}

void DescribeProjection(const Mat4& p)
{
    const float q    = p.m[2][2];
    const float n    = -p.m[3][2] / q;
    const float f    = q > 1.0f ? q * n / (q - 1.0f) : 0.0f;
    const float hFov = 2.0f * std::atan(1.0f / std::fabs(p.m[0][0])) * kRadToDeg;
    const float vFov = 2.0f * std::atan(1.0f / std::fabs(p.m[1][1])) * kRadToDeg;
    VR_LOG_INFO("    hFOV %.2f deg, vFOV %.2f deg, near %.2f cm, far %.1f cm, X axis %s, off-centre (%.4f, %.4f)",
                hFov, vFov, n, f,
                p.m[0][0] < 0.0f ? "negated (engine: view +X = left)" : "NOT negated (unexpected)",
                p.m[2][0], p.m[2][1]);
}

// OpenXR eye pose (LOCAL space, metres, +X right / -Z forward) -> engine view space.
// The axis change is a 180 degree turn about Y: (x, y, z) -> (-x, y, -z).
void BuildEye(const EyePose& pose, float worldScale, EyeData& out)
{
    const float x = pose.orientation[0], y = pose.orientation[1];
    const float z = pose.orientation[2], w = pose.orientation[3];

    // Column-vector rotation matrix in OpenXR axes.
    const float r[3][3] = {
        { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w),     2 * (x * z + y * w)     },
        { 2 * (x * y + z * w),     1 - 2 * (x * x + z * z), 2 * (y * z - x * w)     },
        { 2 * (x * z - y * w),     2 * (y * z + x * w),     1 - 2 * (x * x + y * y) },
    };
    const float c[3] = { -1.0f, 1.0f, -1.0f };

    // Row-vector rotation in engine axes: M[i][j] = c_i * c_j * R[j][i]
    float m[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            m[i][j] = c[i] * c[j] * r[j][i];

    float p[3];
    for (int i = 0; i < 3; ++i)
        p[i] = c[i] * pose.position[i] * kMetresToEngine * worldScale;

    // cameraFromEye = [M ; p]  ->  eyeFromCamera = [M^T ; -p * M^T]
    Mat4 inv = Identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            inv.m[i][j] = m[j][i];
    for (int j = 0; j < 3; ++j)
        inv.m[3][j] = -(p[0] * m[j][0] + p[1] * m[j][1] + p[2] * m[j][2]);

    out.eyeFromCamera = inv;
    std::memcpy(out.positionMetres, pose.position, sizeof(pose.position));
    out.tanLeft  = std::tan(pose.angleLeft);
    out.tanRight = std::tan(pose.angleRight);
    out.tanUp    = std::tan(pose.angleUp);
    out.tanDown  = std::tan(pose.angleDown);
    for (int i = 0; i < 3; ++i)
        out.offsetCm[i] = p[i];
}

// An OpenXR pose -> [M ; p] (pose-local -> LOCAL, engine axes, cm). Same axis
// change as BuildEye: the pose's engine +Z is its forward, +X its left.
Mat4 PoseToEngine(const float q[4], const float position[3], float worldScale)
{
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float r[3][3] = {
        { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w),     2 * (x * z + y * w)     },
        { 2 * (x * y + z * w),     1 - 2 * (x * x + z * z), 2 * (y * z - x * w)     },
        { 2 * (x * z - y * w),     2 * (y * z + x * w),     1 - 2 * (x * x + y * y) },
    };
    const float c[3] = { -1.0f, 1.0f, -1.0f };
    Mat4 out = Identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            out.m[i][j] = c[i] * c[j] * r[j][i];
    for (int i = 0; i < 3; ++i)
        out.m[3][i] = c[i] * position[i] * kMetresToEngine * worldScale;
    return out;
}

Mat4 Translation(float x, float y, float z)
{
    Mat4 t = Identity();
    t.m[3][0] = x;
    t.m[3][1] = y;
    t.m[3][2] = z;
    return t;
}

// Cutscene screen: each eye half the (scaled) IPD to its side of the game
// camera, along the view's X axis (+X = left), no head pose.
float CinemaEyeOffset(int eye)
{
    float d2 = 0.0f;
    for (int k = 0; k < 3; ++k)
    {
        const float d = g.eyes[0].offsetCm[k] - g.eyes[1].offsetCm[k];
        d2 += d * d;
    }
    float ipd = std::sqrt(d2);
    if (ipd < 4.0f || ipd > 10.0f)
        ipd = 6.4f;
    const float half = 0.5f * ipd * GetConfig().cutsceneDepth;
    return eye == 0 ? half : -half;
}

Mat4 EyeFromCamera(int eye)
{
    if (g.cinema)
        return Translation(-CinemaEyeOffset(eye), 0.0f, 0.0f);
    return g.eyes[eye].eyeFromCamera;
}

Mat4 EyeView(const Mat4& gameView, int eye)
{
    return Mul(gameView, EyeFromCamera(eye));
}

int WorldEye() { return g.smpScopeRightView ? 1 : g.eye; }

// VIEW for 3D sprites: their vertices are already in the game camera's view
// space, so only the (locked) camera change and the eye offset are applied.
Mat4 SpriteView()
{
    const Mat4 eye = EyeFromCamera(WorldEye());
    return g.replaceThisFrame ? Mul(g.correction, eye) : eye;
}

// pc_Render.cpp computes the shadow projector from *native camera space*.
// Fixed-function generated vertices now arrive in eye space. Only accept
// the engine's perspective projector signature (1 cm near plane), never
// ordinary UV matrices, reflection maps or menu transforms.
bool IsWorldProjector(const Mat4& texture)
{
    const auto& m = texture.m;
    const float norm = m[0][3]*m[0][3]+m[1][3]*m[1][3]+m[2][3]*m[2][3];
    if (!(std::fabs(norm-1.f)<.001f)) return false;
    const float q = (m[0][2]*m[0][3]+m[1][2]*m[1][3]+m[2][2]*m[2][3])/norm;
    if (!(q >= .99999f && q < 1.1f)) return false;
    for (int i=0; i<3; ++i)
        if (!(std::fabs(m[i][2]-q*m[i][3])<.0001f)) return false;
    return std::fabs(m[3][2]-q*(m[3][3]-1.f)) < .05f;
}

// cull::AimAtHead updates a copy of the engine view. If a later drawing
// pass restores that copy, the headset rotation is already in it. Use the
// same base as the main pass so the rotation is only applied once.
bool IsHeadCopy(const Mat4& view)
{
    if (!g.headAim || g.cinema || !GetConfig().cullFollowsHead) return false;
    float pos[3], head[3], rows[3][3];
    if (!GetHeadWorld(head,rows)) return false;
    CameraPosition(view,pos);
    for (int i=0; i<3; ++i)
    {
        if (std::fabs(pos[i]-head[i]) > .25f) return false;
        for (int j=0; j<3; ++j)
            if (std::fabs(view.m[j][i]-rows[i][j]) > .0001f) return false;
    }
    ++g.headCopies;
    return true;
}

// Asymmetric per-eye frustum in the engine's convention (X negated, w = z).
// Depth terms (near/far) are kept exactly as the game set them.
Mat4 EyeProjection(const Mat4& gameProj, int eye)
{
    if (g.cinema)
    {
        // The game's own lens; the image shifted so that what is CutsceneConvergence
        // in front of the camera sits on the screen (nearer comes out of it, farther
        // goes behind it), like a 3D film.
        Mat4 p = gameProj;
        // Keep the left shot's zoom and optical centre for its partner.
        // Retain each pass's near/far planes for depth testing. The native
        // projection is still used to identify the right frame's shaders.
        if (eye == 1 && g.haveFilmLens && GetConfig().lockCamera)
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 2; ++j)
                    p.m[i][j] = g.filmLens.m[i][j];
        const float converge = (std::max)(50.0f, GetConfig().cutsceneConvergence * kMetresToEngine);
        const float shift = -CinemaEyeOffset(eye);   // the eye's translation in view space
        p.m[2][0] += -shift * p.m[0][0] / converge;
        return p;
    }
    const EyeData& e = g.eyes[eye];
    const float width  = e.tanRight - e.tanLeft;
    const float height = e.tanUp - e.tanDown;

    Mat4 p{};
    // (Quick zoom is a lens drawn over the middle of each eye, sight::DrawLens,
    // so the world around it stays still when the head turns.)
    p.m[0][0] = -2.0f / width;
    p.m[2][0] = -(e.tanRight + e.tanLeft) / width;
    p.m[1][1] = 2.0f / height;
    p.m[2][1] = -(e.tanUp + e.tanDown) / height;
    p.m[2][2] = gameProj.m[2][2];
    p.m[3][2] = gameProj.m[3][2];
    p.m[2][3] = 1.0f;
    return p;
}

// Only the world render uses the narrower projection. The compositor,
// crosshair and overlays still use EyeProjection in headset angles.
Mat4 WorldProjection(const Mat4& native)
{
    Mat4 p=EyeProjection(native,g.eye);
    if (g.scopeZoom>1.f && g.eye==0 && !g.cinema) {
        const float scale=g.scopeZoom/scope::kField;
        p.m[0][0]=-scale;
        p.m[1][1]=scale;
        p.m[2][0]=g.scopeOffsetX;
        p.m[2][1]=g.scopeOffsetY;
    }
    return p;
}

bool Inverse4(const Mat4& a, double out[4][4]);

void UpdateW2C()
{
    if (!g.w2cDirty)
        return;
    g.w2cDirty = false;
    g.gameW2C  = Mul(g.gameView, g.sceneProj);
    // The PC projection has clip.w = view.z and clip.z = Q*w - near*Q.
    // Inverting the full rounded W2C subtracts those nearly equal values,
    // then multiplies their error by the camera's distance from the origin.
    // Each tile gets a different error. For affine objects the homogeneous
    // column is known exactly, so solve with [clip.x, clip.y, clip.w, 1].
    Mat4 basis = g.gameW2C;
    for (int i = 0; i < 4; ++i)
    {
        basis.m[i][2] = g.gameW2C.m[i][3];
        basis.m[i][3] = i == 3 ? 1.f : 0.f;
    }
    g.haveClipBasis = g.sceneProj.m[3][2] != 0.f && Inverse4(basis, g.invClipBasis);
    // For the translation row allow float rounding in either (O*V)*P
    // or O*(V*P), including cancellation near the camera.
    const auto& t = g.gameView.m[3];
    g.clipRoundoff = .002 * std::fabs(g.sceneProj.m[3][2]) +
                     1.e-6 * (std::fabs(t[0]) + std::fabs(t[1]) + std::fabs(t[2]));
    if (g.posesValid)
        g.eyeW2C = Mul(EyeView(g.renderView, WorldEye()), WorldProjection(g.sceneProj));
}

void InitLogBudget()
{
    if (g.viewLogsLeft < 0)
    {
        g.viewLogsLeft = GetConfig().logMatrixFrames * 2;   // pairs * 2 eyes
        g.projLogsLeft = GetConfig().logMatrixFrames * 2;
    }
}

void LogFirstSprite(const Mat4& view)
{
    if (g.loggedFirstSprite)
        return;
    g.loggedFirstSprite = true;
    VR_LOG_INFO("3D sprites: identity VIEW with a perspective projection (particles/effects) now gets the eye offset.");
    LogMatrix("  sprite VIEW:", view);
}

// General 4x4 inverse (double precision). Returns false if singular.
bool Inverse4(const Mat4& a, double out[4][4])
{
    double m[4][8];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 8; ++j)
            m[i][j] = j < 4 ? a.m[i][j] : (j - 4 == i ? 1.0 : 0.0);
    for (int c = 0; c < 4; ++c)
    {
        int pivot = c;
        for (int r = c + 1; r < 4; ++r)
            if (std::fabs(m[r][c]) > std::fabs(m[pivot][c]))
                pivot = r;
        if (std::fabs(m[pivot][c]) < 1e-12)
            return false;
        if (pivot != c)
            for (int j = 0; j < 8; ++j)
            {
                const double t = m[c][j]; m[c][j] = m[pivot][j]; m[pivot][j] = t;
            }
        const double d = m[c][c];
        for (int j = 0; j < 8; ++j)
            m[c][j] /= d;
        for (int r = 0; r < 4; ++r)
            if (r != c && m[r][c] != 0.0)
            {
                const double f = m[r][c];
                for (int j = 0; j < 8; ++j)
                    m[r][j] -= f * m[c][j];
            }
    }
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            out[i][j] = m[i][j + 4];
    return true;
}

// Verify the depth signature before touching a shader constant. Depth is
// used only for recognition. The object transform comes from X, Y and W.
enum class Layout { None, Transposed, Plain };
bool MatchClip(const float* p, bool transposed, double object[4][4])
{
    const double q = g.sceneProj.m[2][2];
    const double bias = g.sceneProj.m[3][2];
    const int row = transposed ? 1 : 4, col = transposed ? 4 : 1;
    for (int i = 0; i < 4; ++i)
    {
        const double z = p[row*i + col*2], w = p[row*i + col*3];
        const double expected = q*w + (i == 3 ? bias : 0.);
        const double tolerance = (i == 3 ? g.clipRoundoff : 2.e-5) + 2.e-6 * std::fabs(w);
        if (!std::isfinite(w) || !(std::fabs(z - expected) <= tolerance))
            return false;
    }

    const auto& inv = g.invClipBasis;
    for (int i = 0; i < 4; ++i)
    {
        const double x = p[row*i], y = p[row*i + col], w = p[row*i + col*3];
        if (!std::isfinite(x) || !std::isfinite(y))
            return false;
        for (int j = 0; j < 3; ++j)
            object[i][j] = x*inv[0][j] + y*inv[1][j] + w*inv[2][j] + (i == 3 ? inv[3][j] : 0.);
        object[i][3] = i == 3 ? 1. : 0.;
        if (i < 3 && std::fabs(object[i][0]) + std::fabs(object[i][1]) + std::fabs(object[i][2]) < 1.e-3)
            return false;
    }
    return true;
}

bool IsIdentityD(const double m[4][4])
{
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
        {
            const double scale = i == 3 ? 0.05 : 1e-3;   // translation in cm
            if (std::fabs(m[i][j] - (i == j ? 1.0 : 0.0)) > scale)
                return false;
        }
    return true;
}

float WrapAngle(float a)
{
    const float pi = 3.14159265f;
    while (a > pi)  a -= 2.0f * pi;
    while (a < -pi) a += 2.0f * pi;
    return a;
}

// World yaw / pitch of a view matrix's forward (+Z) axis. Yaw = atan2(x, z).
void ViewAngles(const Mat4& v, float& yaw, float& pitch)
{
    const float fx = v.m[0][2], fy = v.m[1][2], fz = v.m[2][2];
    yaw   = std::atan2(fx, fz);
    pitch = std::asin(fy < -1.0f ? -1.0f : fy > 1.0f ? 1.0f : fy);
}

// +1 if the view's axes are right-handed (X = Y x Z), else -1.
float Handedness(const Mat4& v)
{
    const float x[3] = { v.m[0][0], v.m[1][0], v.m[2][0] };
    const float y[3] = { v.m[0][1], v.m[1][1], v.m[2][1] };
    const float z[3] = { v.m[0][2], v.m[1][2], v.m[2][2] };
    const float c[3] = { y[1] * z[2] - y[2] * z[1], y[2] * z[0] - y[0] * z[2], y[0] * z[1] - y[1] * z[0] };
    return x[0] * c[0] + x[1] * c[1] + x[2] * c[2] >= 0.0f ? 1.0f : -1.0f;
}

// The game camera's position with a level, yaw-only orientation: the
// headset supplies pitch and roll, and the game's camera bob, shake and
// lean tilt are left out.
Mat4 LevelCamera(const float pos[3], float yaw, float hand)
{
    const float s = std::sin(yaw), c = std::cos(yaw);
    Mat4 cameraToWorld = Identity();
    cameraToWorld.m[0][0] = hand * c; cameraToWorld.m[0][1] = 0.0f; cameraToWorld.m[0][2] = -hand * s;
    cameraToWorld.m[1][0] = 0.0f;     cameraToWorld.m[1][1] = 1.0f; cameraToWorld.m[1][2] = 0.0f;
    cameraToWorld.m[2][0] = s;        cameraToWorld.m[2][1] = 0.0f; cameraToWorld.m[2][2] = c;
    cameraToWorld.m[3][0] = pos[0];   cameraToWorld.m[3][1] = pos[1]; cameraToWorld.m[3][2] = pos[2];
    return InverseRigid(cameraToWorld);
}

// The game camera rides the first-person arms rig (player::GetDefaultViewPos:
// the rig's camera bone), so its position sways with the idle animation, bobs
// with walking and shifts as the aim pitch changes. In VR that shakes the whole
// world. The rendered position follows it only outside a small dead zone
// (horizontal and vertical separately), smoothly, so the body still walks,
// crouches and climbs but the view never moves unless you do.
std::atomic<bool> g_jumpPressed{ false };
std::atomic<float> g_jumpLaunched{ 0.0f };   // a jump that really left the ground: its peak (cm)
constexpr float kJumpGravity = 1000.0f;      // cm/s2, the game's (character_physics +8C)
unsigned g_jumpsLogged = 0;

// How much higher than the game's own rise a jump is shown: enough that it
// peaks at JumpHeight when the game's physics told us its peak (never lower
// than the game's), else JumpBoost.
float JumpViewScale()
{
    const Config& config = GetConfig();
    if (g_jumpPeakPredicted > 3.0f)
    {
        const float s = config.jumpHeight / g_jumpPeakPredicted;
        return s < 1.0f ? 1.0f : s > 4.0f ? 4.0f : s;
    }
    return config.jumpBoost;
}

void EndJump()
{
    g.inJump = false;
    if (g.jumpPeak > g.riseMax)
        g.riseMax = g.jumpPeak;
    if (g_jumpsLogged < 40)
    {
        ++g_jumpsLogged;
        VR_LOG_INFO("Jump: the game camera rose %.1f cm (physics predicted %.1f cm), shown %.2fx = %.1f cm.", g.jumpPeak,
                    g_jumpPeakPredicted, JumpViewScale(), g.jumpPeak * JumpViewScale());
    }
}

void StabilizePosition(const float raw[3], bool anchored)
{
    constexpr float kSnapCm         = 150.0f;   // cut / teleport: jump
    // With the scanner out or coming out, ignore more of the scanner animation's camera sway.
    // Movement beyond that range is followed, for example when standing in a lift.
    const bool  holdStill       = (gamestate::HoldsScanner() == 1 || g.scanAim || g_melee.Visible()) && !g.locomotion && !g.inJump;
    // The collision body already excludes animation. Follow even a short
    // step or a slow lift without leaving the player behind a dead zone.
    // These time constants only affect locomotion, never physical tracking.
    const float kHorizontalDead = anchored ? 0.f : holdStill ? 30.f : 5.f;
    const float kVerticalDead   = anchored ? 0.f : holdStill ? 20.f : 7.f;
    const float kHorizontalTau  = anchored ? .020f : .05f;
    const float kVerticalTau    = anchored ? .050f : .12f;

    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    float dt = g.stableLast.QuadPart
                   ? static_cast<float>(now.QuadPart - g.stableLast.QuadPart) / static_cast<float>(frequency.QuadPart)
                   : 0.0f;
    g.stableLast = now;
    if (g.viewStep > 0.f)
        dt = g.viewStep;
    if (dt > 0.1f)
        dt = 0.1f;

    // TrackedBase consumes this once per stereo pair. A step simulated
    // during the right eye is picked up by the next left eye. Use the
    // post-collision position and keep vertical jump/height filtering.
    if (g.dashStep)
    {
        g.stablePos[0]=raw[0];
        g.stablePos[2]=raw[2];
        g.dashStep=false;
    }
    const float dx = raw[0] - g.stablePos[0], dy = raw[1] - g.stablePos[1], dz = raw[2] - g.stablePos[2];
    const float horizontal = std::sqrt(dx * dx + dz * dz);
    if (!g.stableValid || horizontal > kSnapCm || std::fabs(dy) > kSnapCm)
    {
        g.inJump = g.jumping = false;
        g_jumpPressed = false;
        g_jumpLaunched = 0.0f;
        for (int i = 0; i < 3; ++i)
            g.stablePos[i] = raw[i];
        g.stableValid = true;
        return;
    }
    if (horizontal > g.swayMax)
        g.swayMax = horizontal;

    if (horizontal > kHorizontalDead)
    {
        const float move = (horizontal - kHorizontalDead) * (1.0f - std::exp(-dt / kHorizontalTau));
        g.stablePos[0] += dx / horizontal * move;
        g.stablePos[2] += dz / horizontal * move;
    }
    const float ady = std::fabs(dy);
    constexpr float kJumpCm = 12.0f, kJumpTau = 0.02f;
    const float follow = 1.0f - std::exp(-dt / kJumpTau);

    // A jump starts only on the jump button (NoteJumpPressed), never on a rise
    // by itself: standing up from a crouch is not a jump. From the press, the
    // view follows the game camera's height with no dead zone (small game jumps
    // were swallowed by it), and the height above the take-off point is shown
    // JumpBoost times higher, for the first 45 cm (a jump that also ends a crouch
    // is not stretched). Ends on landing, on dropping below the take-off height,
    // or after 1.5 s (landed on a ledge). Every jump is logged with its height.
    // A press in the air does nothing here (user, Dec 23: jumps felt hitchy): it used to
    // restart the jump view halfway up, from the wrong height. The next real launch does.
    {
        const bool  pressed  = g_jumpPressed.exchange(false);
        const float launched = g_jumpLaunched.exchange(0.0f);
        const bool  underway = g.inJump && g.jumpPeak > 4.0f;
        const bool  begin    = launched > 0.0f ? !g.inJump || underway : pressed && !underway;
        if (begin)
        {
            if (g.inJump)
                EndJump();
            g.inJump    = true;
            // Relaunched on landing, the view is still a little above the feet: start from the ground.
            g.jumpBase  = launched > 0.0f ? (std::fmin)(raw[1], g.stablePos[1]) : g.stablePos[1];
            g.jumpSeconds = 0.0f;
            g.jumpPeak  = 0.0f;
            g_jumpPeakPredicted = 0.0f;
            g.jumpArc = false;
        }
        if (launched > 0.0f)
        {
            g_jumpPeakPredicted = launched;
            // The speed left at the height already reached.
            const float left = launched - (std::fmax)(0.0f, raw[1] - g.jumpBase);
            g.jumpArc     = begin && anchored && left > 5.0f;
            g.jumpSpeed   = g.jumpArc ? std::sqrt(2.0f * kJumpGravity * left) * JumpViewScale() : 0.0f;
            g.jumpRawLast = raw[1];
        }
    }
    if (g.inJump)
    {
        const float above   = raw[1] - g.jumpBase;
        const float elapsed = g.jumpSeconds += dt;   // headset frame time, like the filter itself
        const bool  rose    = g.jumpPeak > 4.0f;
        if ((above < 2.0f && (rose ? elapsed > 0.15f : elapsed > 0.4f)) || above < -kJumpCm || elapsed > 1.5f)
        {
            EndJump();
        }
        else
        {
            g.jumpPeak = std::fmax(g.jumpPeak, above);
            const float boost   = JumpViewScale();
            const float boosted = above <= 0.0f ? above : above * boost;
            const float target = g.jumpBase + boosted;
            if (g.jumpArc && dt > 0.0f)
            {
                // The game steps on its own uneven clock: at 540 cm/s, 2 ms of jitter is a
                // 1 cm judder every frame. Fly the same arc on the headset's clock instead,
                // drawn gently to the body, and never more than 3 cm ahead of a ceiling
                // or a landing.
                constexpr float kAhead = 3.0f, kPullTau = 0.08f;
                const float rawSpeed = (raw[1] - g.jumpRawLast) / dt * boost;
                g.jumpRawLast = raw[1];
                const float fall = kJumpGravity * boost * dt;
                float y = g.stablePos[1] + (g.jumpSpeed - 0.5f * fall) * dt;
                g.jumpSpeed -= fall;
                y += (target - y) * (1.0f - std::exp(-dt / kPullTau));
                const bool pastCeiling = g.jumpSpeed > 0.0f && y > target + kAhead;
                const bool pastFloor   = g.jumpSpeed <= 0.0f && y < target - kAhead;
                if (pastCeiling || pastFloor)
                {
                    y = target + (pastCeiling ? kAhead : -kAhead);
                    g.jumpSpeed = rawSpeed;
                }
                if (std::fabs(target - y) > 15.0f)
                    g.jumpArc = false;   // thrown, lifted, a jump pad: follow the body as before
                g.stablePos[1] = y;
                return;
            }
            g.stablePos[1] += (target - g.stablePos[1]) * follow;
            return;
        }
    }

    // Drops (well past the sway range) are followed right away.
    if (dy < -(holdStill ? kVerticalDead + kJumpCm : kJumpCm))
        g.jumping = true;
    else if (ady < 2.0f)
        g.jumping = false;
    if (g.jumping)
        g.stablePos[1] += dy * follow;
    else if (ady > kVerticalDead)
        g.stablePos[1] += (dy > 0.0f ? 1.0f : -1.0f) * (ady - kVerticalDead) * (1.0f - std::exp(-dt / kVerticalTau));
}

// The game camera is the arms rig's camera bone (player::GetDefaultViewPos):
// it sits a fixed offset from the body, in the camera's own axes, so when the
// game's aim turns (and with HandAim it follows the gun), the camera swings
// around the body: camera = pivot + offset * R. Learn the offset from frames
// where the player stands still (the camera moves only because the aim
// turned), then remove it: the pivot no longer depends on the hands.
void BodyPivot(const Mat4& view, const float raw[3], float pivot[3])
{
    float R[3][3];   // rows: game camera axes in world
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            R[i][j] = view.m[j][i];

    // The scanner deploy/stow animation is not a normal camera turn; do not
    // teach its side-to-side motion to the persistent body-offset learner.
    if (g.rigPrevValid && !g.locomotion && !g.scanAim && !g_melee.Visible())
    {
        float D[3][3], norm = 0.0f;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
            {
                D[i][j] = R[i][j] - g.rigPrevRot[i][j];
                norm += D[i][j] * D[i][j];
            }
        float d[3], dist2 = 0.0f, res2 = 0.0f;
        for (int j = 0; j < 3; ++j)
        {
            d[j] = raw[j] - g.rigPrevPos[j];
            dist2 += d[j] * d[j];
            const float predicted = g.rigOffset[0] * D[0][j] + g.rigOffset[1] * D[1][j] + g.rigOffset[2] * D[2][j];
            res2 += (d[j] - predicted) * (d[j] - predicted);
        }
        // A turn (> ~0.3 deg), no jump, and (once learned) explained by the model.
        if (norm > 3e-5f && dist2 < 15.0f * 15.0f && (g.rigSamples < 300 || res2 < 3.0f * 3.0f))
        {
            constexpr double kForget = 0.997;
            for (int a = 0; a < 3; ++a)
            {
                g.rigR[a] *= kForget;
                for (int b = 0; b < 3; ++b)
                    g.rigN[a][b] *= kForget;
            }
            for (int j = 0; j < 3; ++j)
                for (int a = 0; a < 3; ++a)
                {
                    g.rigR[a] += static_cast<double>(D[a][j]) * d[j];
                    for (int b = 0; b < 3; ++b)
                        g.rigN[a][b] += static_cast<double>(D[a][j]) * D[b][j];
                }
            ++g.rigSamples;

            // Solve (N + lambda I) o = r (Cramer), lambda keeps it sane when one axis never turned.
            const double trace  = g.rigN[0][0] + g.rigN[1][1] + g.rigN[2][2];
            const double lambda = 0.02 * trace + 1e-6;
            double n[3][3];
            for (int a = 0; a < 3; ++a)
                for (int b = 0; b < 3; ++b)
                    n[a][b] = g.rigN[a][b] + (a == b ? lambda : 0.0);
            const double det = n[0][0] * (n[1][1] * n[2][2] - n[1][2] * n[2][1]) -
                               n[0][1] * (n[1][0] * n[2][2] - n[1][2] * n[2][0]) +
                               n[0][2] * (n[1][0] * n[2][1] - n[1][1] * n[2][0]);
            if (std::fabs(det) > 1e-18 && g.rigSamples > 20)
            {
                float o[3];
                for (int c = 0; c < 3; ++c)
                {
                    double m[3][3];
                    for (int a = 0; a < 3; ++a)
                        for (int b = 0; b < 3; ++b)
                            m[a][b] = b == c ? g.rigR[a] : n[a][b];
                    const double dc = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) -
                                      m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                                      m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
                    o[c] = static_cast<float>(dc / det);
                }
                const float len = std::sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]);
                if (len < 80.0f)
                    for (int c = 0; c < 3; ++c)
                        g.rigOffset[c] = o[c];
            }
        }
    }
    std::memcpy(g.rigPrevRot, R, sizeof(R));
    for (int j = 0; j < 3; ++j)
        g.rigPrevPos[j] = raw[j];
    g.rigPrevValid = !g.scanAim && !g_melee.Visible();

    for (int j = 0; j < 3; ++j)
        pivot[j] = raw[j] - (g.rigOffset[0] * R[0][j] + g.rigOffset[1] * R[1][j] + g.rigOffset[2] * R[2][j]);
}

// GetDefaultViewPos follows an animated bone. Use the player object's
// position and collision height instead, measuring the eye inset once.
// A remote camera, stale box or scripted takeover must not be tethered.
bool BodyAnchor(const float raw[3], float target[3])
{
    float feet[3], top;
    if (!GetConfig().bodyCameraAnchor || !gamestate::PlayerBounds(feet, top))
        return false;
    const float dx = raw[0]-feet[0], dz = raw[2]-feet[2];
    const float inset = top-raw[1];
    if (!(dx*dx+dz*dz < 90.f*90.f && std::fabs(inset) < 55.f))
        return false;
    const auto player = gamestate::CurrentPlayer();
    if (g.anchorPlayer != player)
    {
        g.anchorPlayer = player;
        g.eyeBelowTop = inset;
        VR_LOG_INFO("World stability: player anchor at %.1f cm eye height, %.1f cm below collision top.",
                    raw[1]-feet[1], inset);
    }
    if (std::fabs(inset-g.eyeBelowTop) > 45.f)
        return false;
    target[0] = feet[0];
    target[1] = top-g.eyeBelowTop;
    target[2] = feet[2];
    return true;
}

Mat4 TrackedBase(const Mat4& view)
{
    if (!g.bodyYawValid)
    {
        g.bodyYaw = WrapAngle(g.frameYaw - g.headYaw);
        g.bodyYawValid = true;
        g.aimMismatchFrames = 0;
    }
    float target[3];
    const bool anchored = BodyAnchor(g_gameCamPos, target);
    if (anchored)
    {
        ++g.anchoredViews;
        g.rigPrevValid = false;
    }
    else
    {
        ++g.fallbackViews;
        BodyPivot(view, g_gameCamPos, target);
        const float s = std::sin(g.bodyYaw), c = std::cos(g.bodyYaw);
        const float* o = g.rigOffset;
        // Keep changes in the learned offset inside the position filter.
        target[0] += o[0] * g.hand * c + o[2] * s;
        target[1] += o[1];
        target[2] += -o[0] * g.hand * s + o[2] * c;
    }
    StabilizePosition(target, anchored);
    return LevelCamera(g.stablePos, g.bodyYaw, g.hand);
}

// Stabilize the film camera only, never a tracked head. Filter its rigid
// pose, not matrix elements (which would introduce shear). Limit the lag
// on deliberate dollies and pans, and restart on a new shot.
Mat4 FilmBase(const Mat4& view)
{
    using namespace DirectX;
    if (!g.haveFilmHistory || g.viewStep <= 0.f || g.viewStep > .05f ||
        !IsSameCamera(view,g.filmBase,false,true) || Handedness(view) < 0.f)
    {
        g.haveFilmHistory = true;
        ++g.filmResets;
        return g.filmBase = view;
    }
    if (std::memcmp(&view,&g.filmBase,sizeof view) == 0)
        return view;

    const Mat4 camera = InverseRigid(view), last = InverseRigid(g.filmBase);
    XMFLOAT4X4 a, b;
    std::memcpy(&a,&camera,sizeof a);
    std::memcpy(&b,&last,sizeof b);
    const auto now = XMLoadFloat4x4(&a), prev = XMLoadFloat4x4(&b);
    const auto q = XMQuaternionNormalize(XMQuaternionRotationMatrix(now));
    const auto r = XMQuaternionNormalize(XMQuaternionRotationMatrix(prev));
    const float dist = XMVectorGetX(XMVector3Length(XMVectorSubtract(now.r[3],prev.r[3])));
    const float angle = 2.f*std::acos((std::min)(1.f,std::fabs(XMVectorGetX(XMQuaternionDot(q,r)))));
    const float retain = std::exp(-g.viewStep/.022f);
    const float turn = (std::min)(retain, (.12f/kRadToDeg)/(angle+1.e-6f));
    const float move = (std::min)(retain, .8f/(dist+1.e-6f));
    auto pose = XMMatrixRotationQuaternion(XMQuaternionNormalize(XMQuaternionSlerp(q,r,turn)));
    pose.r[3] = XMVectorLerp(now.r[3],prev.r[3],move);
    XMStoreFloat4x4(&a,pose);
    Mat4 filtered;
    std::memcpy(&filtered,&a,sizeof filtered);
    return g.filmBase = InverseRigid(filtered);
}

void RejectPair()
{
    if (g.pairRejected) return;
    g.pairRejected = true;
    g.stableValid = g.rigPrevValid = g.haveFilmHistory = false;
    if (++g.rejectedPairs == 1)
        VR_LOG_INFO("World stability: skipped a mismatched eye pair during a cut or teleport.");
}

void NoteVsLayout(UINT startRegister, UINT count)
{
    const unsigned key = (startRegister << 16) | (count & 0xFFFF);
    for (int i = 0; i < g.vsLayoutCount; ++i)
        if (g.vsLayouts[i] == key)
            return;
    if (g.vsLayoutCount >= kMaxVsLayouts)
        return;
    g.vsLayouts[g.vsLayoutCount++] = key;
    VR_LOG_DEBUG("SetVertexShaderConstantF: new call shape c%u, %u vec4", startRegister, count);
}

} // namespace

namespace {
bool ArmsHeld();   // the reload or death hold (defined with g_deathRig)
void ReleaseScannerArm();
}

void SetEyePoses(const EyePose eyes[2], bool steamVR)
{
    const Config& config = GetConfig();

    // Optional fixed IPD: keep the midpoint between the eyes and the direction
    // between them, set the distance.
    EyePose adjusted[2] = { eyes[0], eyes[1] };
    float d[3] = { eyes[1].position[0] - eyes[0].position[0], eyes[1].position[1] - eyes[0].position[1],
                   eyes[1].position[2] - eyes[0].position[2] };
    const float headsetIpd = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    const bool nativeSpacing = steamVR && config.steamVRHeadsetIPD && headsetIpd >= .04f && headsetIpd <= .10f;
    const bool fixedSpacing = !nativeSpacing && config.ipdMM > 0.0f && headsetIpd > 1e-4f;
    if (fixedSpacing)
    {
        const float scale = (config.ipdMM * 0.001f) / headsetIpd;
        for (int i = 0; i < 3; ++i)
        {
            const float mid  = 0.5f * (eyes[0].position[i] + eyes[1].position[i]);
            const float half = 0.5f * d[i] * scale;
            adjusted[0].position[i] = mid - half;
            adjusted[1].position[i] = mid + half;
        }
    }

    BuildEye(adjusted[0], config.worldScale, g.eyes[0]);
    BuildEye(adjusted[1], config.worldScale, g.eyes[1]);
    g.posesValid = true;
    g.w2cDirty   = true;

    // Culling frustum: must contain both eyes' frustums at any head roll
    // (the diagonal), plus a margin for the game camera trailing the head.
    {
        float h = 0.0f, v = 0.0f;
        for (int e = 0; e < 2; ++e)
        {
            h = std::fmax(h, std::fmax(std::fabs(g.eyes[e].tanLeft), std::fabs(g.eyes[e].tanRight)));
            v = std::fmax(v, std::fmax(std::fabs(g.eyes[e].tanUp), std::fabs(g.eyes[e].tanDown)));
        }
        const float maxAngle = 80.0f / kRadToDeg;
        float angle = std::atan(std::sqrt(h * h + v * v)) + config.cullMarginDegrees / kRadToDeg;
        if (angle > maxAngle)
            angle = maxAngle;
        cull::SetRequiredTangent(config.wideCulling ? std::tan(angle) : 0.0f);
    }

    // Head direction in engine axes (relative to the LOCAL space = the body):
    // the eye's forward is row 2 of cameraFromEye = column 2 of eyeFromCamera.
    float f[3];
    for (int i = 0; i < 3; ++i)
        f[i] = 0.5f * (g.eyes[0].eyeFromCamera.m[i][2] + g.eyes[1].eyeFromCamera.m[i][2]);
    g.headYaw   = std::atan2(g.hand * f[0], f[2]);
    g.headPitch = std::asin(f[1] < -1.0f ? -1.0f : f[1] > 1.0f ? 1.0f : f[1]);

    if (!g.loggedFirstEyes)
    {
        g.loggedFirstEyes = true;
        for (int e = 0; e < 2; ++e)
            VR_LOG_INFO("Eye %-5s: offset (%.2f, %.2f, %.2f) cm  FOV L %.1f R %.1f U %.1f D %.1f deg",
                        EyeName(e), g.eyes[e].offsetCm[0], g.eyes[e].offsetCm[1], g.eyes[e].offsetCm[2],
                        eyes[e].angleLeft * kRadToDeg, eyes[e].angleRight * kRadToDeg,
                        eyes[e].angleUp * kRadToDeg, eyes[e].angleDown * kRadToDeg);
        const float dx = g.eyes[1].offsetCm[0] - g.eyes[0].offsetCm[0];
        const float dy = g.eyes[1].offsetCm[1] - g.eyes[0].offsetCm[1];
        const float dz = g.eyes[1].offsetCm[2] - g.eyes[0].offsetCm[2];
        VR_LOG_INFO("IPD: headset reports %.1f mm, applied %.1f mm (%s), WorldScale %.2f",
                    headsetIpd * 1000.0f, std::sqrt(dx * dx + dy * dy + dz * dz) * 10.0f,
                    fixedSpacing ? "IPD setting" : nativeSpacing ? "SteamVR headset" : "headset", config.worldScale);
    }

    // The VR software can change the lens angles or eye distance while playing
    // (SteamVR's own settings do). Record it, or a stereo report can't be explained.
    {
        static float last[11] = {};
        static int linesLeft = 40;
        float now[11];
        for (int e = 0; e < 2; ++e)
        {
            now[e * 4]     = eyes[e].angleLeft * kRadToDeg;
            now[e * 4 + 1] = eyes[e].angleRight * kRadToDeg;
            now[e * 4 + 2] = eyes[e].angleUp * kRadToDeg;
            now[e * 4 + 3] = eyes[e].angleDown * kRadToDeg;
        }
        now[8] = headsetIpd * 1000.0f;
        // Right eye relative to the left, in the left eye's own axes: height (mm) and tilt (deg).
        const float* a = eyes[0].orientation;
        const float* b = eyes[1].orientation;
        now[9]  = 1000.0f * (2.0f * (a[0] * a[1] - a[3] * a[2]) * d[0] + (1.0f - 2.0f * (a[0] * a[0] + a[2] * a[2])) * d[1] +
                             2.0f * (a[1] * a[2] + a[3] * a[0]) * d[2]);
        now[10] = 2.0f * (a[3] * b[0] - a[0] * b[3] - a[1] * b[2] + a[2] * b[1]) * kRadToDeg;
        bool changed = false;
        for (int k = 0; k < 11; ++k)
            changed = changed || std::fabs(now[k] - last[k]) > 0.3f;
        if (changed && linesLeft > 0)
        {
            --linesLeft;
            VR_LOG_INFO("Eye geometry: LEFT L %.1f R %.1f U %.1f D %.1f | RIGHT L %.1f R %.1f U %.1f D %.1f deg | headset IPD %.1f mm | right eye %.1f mm higher, tilted %.2f deg.",
                        now[0], now[1], now[2], now[3], now[4], now[5], now[6], now[7], now[8], now[9], now[10]);
            std::memcpy(last, now, sizeof(last));
        }
    }
}

bool RenderEyePosition(int eye, float position[3], bool projectedFilm)
{
    if (!g.active || !g.posesValid || (g.cinema && !projectedFilm) || eye < 0 || eye > 1)
        return false;
    std::memcpy(position, g.eyes[eye].positionMetres, sizeof(g.eyes[eye].positionMetres));
    return true;
}

void InvalidatePoses()
{
    g.posesValid = false;
}

float ViewStepSeconds() { return g.viewStep; }

void SetActiveEye(int eye, bool canRender, long long displayTimeNs)
{
    InitLogBudget();
    if (g.haveFrameCamera && g_melee.swinging)
    {
        ++g_meleeFrames;
        for (int h=0; h<2; ++h)
            if (g_gloveFrame[h]==g_frameNo) ++g_meleeWristFrames[h];
    }
    const bool wasActive = g.active;
    g.headAim = GetConfig().headAim;

    // Head aim: how far the game's camera (the frame just finished) is from
    // where the player looks. The input code turns this into mouse movement.
    g.aim = AimState{};
    if (wasActive && g.headAim && !g.cinema && g.bodyYawValid && g.frameAnglesValid && g.posesValid)
    {
        // Aim target (LOCAL): the head, or with HandAim the point AimConvergence
        // metres along the right controller (shots leave from the eyes, so they
        // cross the gun's line there).
        float targetYaw = g.headYaw, targetPitch = g.headPitch;
        g.handAimUsed = GetConfig().handAim && g.handValid[1] && !g.scanAim;
        // Mutant form (One of Them): both claws attack where the game looks, so the
        // game's aim stays on the head instead of the right claw (MutantHeadAim).
        if (g.handAimUsed && !MutantHeadAim())
        {
            const Mat4& h = g.localFromHand[1];
            // The crosshair is the gun's direction seen from the eyes (a point at
            // infinity), and the game fires from the eyes: shots go the gun's way
            // exactly, so they land on the crosshair at every distance. With a
            // measured hit (CrosshairDepthProbe) the crosshair sits on the hit point
            // instead, and the shot converges there.
            float p[3] = { h.m[2][0], h.m[2][1], h.m[2][2] };
            if (g.aimDistanceValid)
            {
                const float d = (std::max)(50.0f, g.aimDistanceCm);
                for (int k = 0; k < 3; ++k)
                    p[k] = h.m[3][k] + h.m[2][k] * d;
            }
            const float flat = std::sqrt(p[0] * p[0] + p[2] * p[2]);
            targetPitch = std::atan2(p[1], flat);
            // Pointing nearly straight up or down: the yaw is meaningless; keep the last one.
            targetYaw = flat > 0.3f * std::fabs(p[1]) ? std::atan2(g.hand * p[0], p[2]) : g.aimLocalYaw;
        }
        g.aimLocalYaw   = targetYaw;
        g.aimLocalPitch = targetPitch;

        // The view belongs to the player: the body yaw is never changed to follow
        // the game. If the game turns the player (scripted look, respawn), the
        // aim steering simply turns it back to where the gun / head points.
        const float yawError = WrapAngle(g.bodyYaw + targetYaw - g.frameYaw);
        const float limit  = 1.31f;   // 75 deg
        const float target = targetPitch < -limit ? -limit : targetPitch > limit ? limit : targetPitch;
        g.aim.valid      = true;
        g.aim.yawError   = yawError;
        g.aim.pitchError = target - g.framePitch;
        g.aim.gameYaw    = g.frameYaw;
        g.aim.gamePitch  = g.framePitch;
        g.aim.hand       = g.hand;
        // During scans the native yaw stays fixed. Rotate locomotion against
        // that actual heading, independent of any item on screen.
        // VR SETTINGS hand-based movement: forward is where the left controller points.
        float moveYaw = g.headYaw;
        if (GetConfig().handMovement && g.handValid[0]) {
            const Mat4& l = g.localFromController[0];
            const float fx = l.m[2][0], fz = l.m[2][2];
            if (fx * fx + fz * fz > 0.04f) moveYaw = std::atan2(g.hand * fx, fz);
        }
        g.aim.moveRotation = WrapAngle(moveYaw - (g.scanAim ? g.frameYaw-g.bodyYaw : targetYaw));
    }

    g.eye             = eye;
    g.scopeZoom=0.f;
    g.smpScopeRightView=false;
    g.followLens=false;
    g.active          = canRender && g.posesValid && GetConfig().enableStereo;
    if (g.scanArmPlayer && (!g.active || g.cinema || g.scanArmPlayer!=gamestate::CurrentPlayer() ||
        g.scanArmLife!=gamestate::Respawns() || gamestate::HoldsScanner()!=1))
        ReleaseScannerArm();
    if (!g.active || g.cinema) g.dashStep=false;
    // Both game presents share one predicted display time. Drive virtual
    // locomotion and turns from that clock, independent of per-eye GPU cost.
    // With unlocked game cameras each eye still uses its own elapsed time.
    g.viewStep = 0.f;
    if (!g.active || !GetConfig().lockCamera)
        g.previousDisplayNs = 0;
    else if (eye == 0)
    {
        if (g.previousDisplayNs > 0 && displayTimeNs > g.previousDisplayNs)
        {
            const auto delta = displayTimeNs - g.previousDisplayNs;
            if (delta <= 100000000)
                g.viewStep = static_cast<float>(delta) * 1.e-9f;
        }
        g.previousDisplayNs = displayTimeNs;
    }
    if (!g.active) g_melee = {};
    if (g.haveFrameCamera)
    {
        g.lastBase     = g.replaceThisFrame ? g.frameRender : g.frameCamera;
        g.haveLastBase = true;
    }
    g.haveFrameCamera = false;
    g.haveSceneView = g.haveSceneProj = false;
    g.lastViewIdentity = g.lastProjPerspective = g.identityViewPatched = g.fixupPending = false;
    g.pairRejected = false;
    g.catwalkDeck = 0;
    g.frameAnglesValid = false;
    g.handXformValid  = false;
    g_caps[0].valid = g_caps[1].valid = false;
    ++g_frameNo;
    for (auto& slot : g.slots)
        slot = State::BoneSlot{};
    // The game's left hand (view space): eased toward the front-most left-arm
    // part seen last frame, so the left arm doesn't jitter on the controller.
    // beta v0.1.19 (user, Dec 18: left hand like a wet noodle while dying):
    // not while the arms are held. The death camera spins away from the rig
    // and the native left arm went with it (log: left hand at (-31, -44, -29)
    // cm, behind the head), so the glove left the sleeve.
    if (ArmsHeld())
        g.leftFrontValid = g.rightFrontValid = false;
    if (g.leftFrontValid)
    {
        for (int k = 0; k < 3; ++k)
            g.anchorLeft[k] += (g_anchorSnap ? 1.f : 0.15f) * (g.leftFront[k] - g.anchorLeft[k]);
        g.leftFrontValid = g_anchorSnap = false;
    }
    if (g.rightFrontValid)
    {
        for (int k = 0; k < 3; ++k)
            g.anchorRight[k] += 0.15f * (g.rightFront[k] - g.anchorRight[k]);
        g.rightFrontValid = false;
    }
    if (g.loggedBoneFrame)
    {
        g.loggedBoneFrame = false;
        ++g.boneLogFrames;
    }
    g.replaceThisFrame = false;
    g.w2cDirty        = true;
    if (eye == 0)
    {
        g.haveLeftCamera = false;   // a new pair starts: record the left frame's camera
        g.haveFilmLens = false;
        if (!g.active) g.haveFilmHistory = false;
        g.zoom += 0.3f * (g.zoomTarget - g.zoom);   // zoom in / out over ~0.1 s
        if (std::fabs(g.zoom - g.zoomTarget) < 0.002f)
            g.zoom = g.zoomTarget;
    }
    if (!g.active && xr::IsMenuMode())
    {
        g.bodyYawValid = g.stableValid = g.rigPrevValid = false;
        g.anchorPlayer = 0;
    }

    if (g.active != wasActive)
    {
        if (g.active)
        {
            VR_LOG_INFO("Stereo ACTIVE: alternate-frame rendering (frame N = left eye, frame N+1 = right eye)%s.",
                        GetConfig().lockCamera ? ", right eye reuses the left eye's camera" : "");
            VR_LOG_INFO("World stability: affine X/Y/W shader reconstruction, body anchor %s.",
                        GetConfig().bodyCameraAnchor ? "enabled" : "disabled");
        }
        else
            VR_LOG_INFO("Stereo inactive (menu, no valid head pose, or the headset is not requesting frames).");
    }
}

void Deactivate()
{
    ReleaseScannerArm();
    g.scopeZoom=0.f;
    g.smpScopeRightView=false;
    g.smpScopeAimCm=0.f;
    g.followLens=false;
    g.lensItem=0;
    g.smpLensItem=0;
    if (g.active)
        VR_LOG_INFO("Stereo inactive (OpenXR session not running).");
    g.active = false;
    g.dashStep = false;
    g.previousDisplayNs = 0;
    g.haveLeftCamera = g.bodyYawValid = g.stableValid = g.rigPrevValid = false;
    g.haveFilmHistory = g.haveFilmLens = false;
    g.anchorPlayer = 0;
    g_melee = {};
}

bool IsActive()
{
    return g.active;
}

bool CanCaptureEye()
{
    return g.active && g.haveFrameCamera && !g.pairRejected;
}

void EyeForwardUV(float centre[2],float span[2])
{
    const EyeData& e=g.eyes[g.eye == 1 ? 1 : 0];
    const float w=e.tanRight-e.tanLeft, h=e.tanUp-e.tanDown;
    centre[0]=w>.01f ? -e.tanLeft/w : .5f;
    centre[1]=h>.01f ? e.tanUp/h : .5f;
    if (span) {
        span[0]=w>.01f ? w : 2.f;
        span[1]=h>.01f ? h : 2.f;
    }
}

bool ConsumeFrameIsMenu()
{
    const bool menu = g.sawMenuCamera || !g.sawGameCamera;
    g.sawMenuCamera = false;
    g.sawGameCamera = false;
    return menu;
}

const D3DMATRIX* TakeViewFixup()
{
    if (!g.fixupPending)
        return nullptr;
    g.fixupPending = false;
    return &g.fixup;
}

const D3DMATRIX* FilterTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* in, D3DMATRIX* scratch)
{
    if (!in)
        return in;

    if (state == D3DTS_VIEW)
    {
        ++g.viewCalls;
        const Mat4 view = FromD3D(*in);

        if (IsIdentity(view))
        {
            // 3D sprites: identity VIEW, vertices already in view space. If the
            // projection is perspective, give them the eye offset. (If the
            // projection comes next, FilterTransform(PROJECTION) fixes it up.)
            g.lastViewIdentity    = true;
            g.identityViewPatched = false;
            if (g.active && g.lastProjPerspective)
            {
                const Mat4 sprite = SpriteView();
                ToD3D(sprite, scratch);
                g.identityViewPatched = true;
                ++g.spritePatched;
                LogFirstSprite(sprite);
                return scratch;
            }
            return in;
        }
        g.lastViewIdentity = false;

        if (IsMenuCamera(view))
        {
            // state_mgr::Render: the UI is on screen (front end, pause, dialogs).
            g.sawMenuCamera = true;
            ++g.menuViews;
            return in;
        }
        g.sawGameCamera = true;

        // The frame's main camera, and the camera lock: in the right-eye frame,
        // render from the camera of the left-eye frame so both eyes share one
        // camera and differ only by the eye offset.
        if (!g.haveFrameCamera)
        {
            g.haveFrameCamera = true;
            g.frameCamera     = view;
            CameraPosition(view, g_gameCamPos);
            g_gameCamValid = true;
            ViewAngles(view, g.frameYaw, g.framePitch);
            g.frameAnglesValid = true;
            g.hand = Handedness(view);
            // Once per rendered game frame, after the game has processed
            // input and before any first-person bone or camera correction.
            UpdateMeleePose();

            if (g.active)
            {
                const bool tracked = g.headAim && !g.cinema;
                const bool lock = GetConfig().lockCamera;
                const bool second = lock && g.eye == 1;
                Mat4 render = view;
                if (second && g.haveLeftCamera && IsSameCamera(view, g.leftCamera, tracked, g.cinema))
                {
                    // Sample locomotion, animation compensation and jump state
                    // exactly once per headset frame, even during fast aim.
                    render = g.leftRender;
                    ++g.lockedPairs;
                }
                else if (second)
                {
                    // Never submit two different rooms as a stereo pair.
                    RejectPair();
                }
                else
                {
                    if (tracked)
                        render = TrackedBase(view);
                    else if (lock && g.cinema)
                        render = FilmBase(view);
                    if (lock)
                    {
                        g.leftCamera = view;
                        g.leftRender = render;
                        g.haveLeftCamera = true;
                    }
                }

                // A relative comparison of the translation can swallow several
                // centimetres at level coordinates. Always use the chosen base.
                g.replaceThisFrame = tracked || second || (lock && g.cinema);
                g.frameRender      = render;
            }
        }

        Mat4 base = view;
        if (g.replaceThisFrame && (MatrixEqual(view, g.frameCamera) || IsHeadCopy(view)))
        {
            base = g.frameRender;
            ++g.viewLocked;
        }
        if (g.replaceThisFrame)
            g.correction = Mul(InverseRigid(view), base);

        g.gameView      = view;
        g.renderView    = base;
        g.haveSceneView = true;
        g.w2cDirty      = true;

        if (!g.loggedFirstView)
        {
            g.loggedFirstView = true;
            VR_LOG_INFO("SetTransform hook: first game camera VIEW matrix (call #%lu)", g.viewCalls);
            LogMatrix("  D3DTS_VIEW from game:", view);
            DescribeView(view);
        }

        if (!g.active)
            return in;

        const Mat4 eyeView = EyeView(base, WorldEye());
        ToD3D(eyeView, scratch);
        ++g.viewPatched;

        if (g.viewLogsLeft > 0)
        {
            --g.viewLogsLeft;
            char label[64];
            std::snprintf(label, sizeof(label), "  D3DTS_VIEW patched for %s eye:", EyeName(g.eye));
            LogMatrix(label, eyeView);
            DescribeView(eyeView);
        }
        return scratch;
    }

    if (state >= D3DTS_TEXTURE0 && state <= D3DTS_TEXTURE7 && g.active && g.haveFrameCamera &&
        g.haveSceneView && g.lastProjPerspective && !g.lastViewIdentity)
    {
        const auto texture = FromD3D(*in);
        if (!IsWorldProjector(texture)) return in;
        ToD3D(Mul(InverseRigid(SpriteView()),texture),scratch);
        ++g.projectedTextures;
        return scratch;
    }

    if (state == D3DTS_PROJECTION)
    {
        ++g.projCalls;
        const Mat4 proj = FromD3D(*in);
        g.lastProjPerspective = IsPerspective(proj);

        if (!g.lastProjPerspective)
        {
            // Orthographic: an identity VIEW we patched for sprites must be undone.
            if (g.lastViewIdentity && g.identityViewPatched)
            {
                ToD3D(Identity(), &g.fixup);
                g.fixupPending        = true;
                g.identityViewPatched = false;
            }
            return in;
        }

        if (g.active && g.cinema && GetConfig().lockCamera && g.haveFrameCamera && !g.haveSceneProj)
        {
            if (g.eye == 0)
            {
                g.filmLens = proj;
                g.haveFilmLens = true;
            }
            else if (!g.haveFilmLens ||
                     std::fabs(proj.m[0][0]-g.filmLens.m[0][0]) > .1f*std::fabs(g.filmLens.m[0][0]) ||
                     std::fabs(proj.m[1][1]-g.filmLens.m[1][1]) > .1f*std::fabs(g.filmLens.m[1][1]))
                RejectPair();
            else if (!g.pairRejected)
                ++g.filmPairs;
        }
        g.sceneProj     = proj;
        g.haveSceneProj = true;
        g.w2cDirty      = true;

        if (!g.loggedFirstProj)
        {
            g.loggedFirstProj = true;
            VR_LOG_INFO("SetTransform hook: first perspective PROJECTION matrix (call #%lu)", g.projCalls);
            LogMatrix("  D3DTS_PROJECTION from game:", proj);
            DescribeProjection(proj);
        }

        if (!g.active)
            return in;

        // Sprites: identity VIEW set just before this perspective projection.
        if (g.lastViewIdentity && !g.identityViewPatched)
        {
            const Mat4 sprite = SpriteView();
            ToD3D(sprite, &g.fixup);
            g.fixupPending        = true;
            g.identityViewPatched = true;
            ++g.spritePatched;
            LogFirstSprite(sprite);
        }

        const Mat4 eyeProj = WorldProjection(proj);
        ToD3D(eyeProj, scratch);
        ++g.projPatched;

        if (g.projLogsLeft > 0)
        {
            --g.projLogsLeft;
            char label[64];
            std::snprintf(label, sizeof(label), "  D3DTS_PROJECTION patched for %s eye:", EyeName(g.eye));
            LogMatrix(label, eyeProj);
            DescribeProjection(eyeProj);
        }
        return scratch;
    }

    return in;
}

// ---------------------------------------------------------------------------
// First-person arms and gun at the controllers.
//
// Retail skinning uploads each bone as 3 vec4 at c0 + 3n: the rows of its
// skinning matrix (column-vector form: row i . [v, 1] = world_i), then draws a
// mesh section whose vertices name the registers they use (skin_geom::
// vertex_pc: Position.w = bone 1, Normal.w = bone 2, UVWeights.zw = weights).
// Both arms are one mesh, so the bones are told apart by the vertices they
// move: the mesh's own (bind pose) X says left arm or right arm. Each bone is
// re-uploaded, just before the draw, moved rigidly from the game's hand to a
// controller:
//   * left-arm bones -> left controller (from where the game holds the left
//     hand), or with the right hand while the left controller is on the gun
//     (two-handed grip: the game's own pose);
//   * right arm and gun -> right controller.
// Bones of a whole arm get one transform, so an arm never stretches.
// ---------------------------------------------------------------------------
namespace {

constexpr UINT  kBoneRegisters  = 3;
constexpr UINT  kSkinStride     = 48;      // skin_geom::vertex_pc
bool g_leftGripOnGun = false;   // the left grip is squeezed in its Gun role (input.cpp): two-handing needs it
bool g_leftAtGunGrip = false;   // left controller within kGripEnterCm of the gun's left-hand spot
constexpr float kGripEnterCm    = 12.0f;   // left controller this close to the game's left hand on the gun
constexpr float kGripExitCm     = 20.0f;

struct MeshKey
{
    const void* vb;
    UINT offset, first, count;
    bool operator==(const MeshKey& o) const
    {
        return vb == o.vb && offset == o.offset && first == o.first && count == o.count;
    }
};
struct DrawKey
{
    MeshKey mesh;
    const void* ib;
    UINT startIndex, primitives;
    INT  base;
    bool operator==(const DrawKey& o) const
    {
        return mesh == o.mesh && ib == o.ib && startIndex == o.startIndex && primitives == o.primitives && base == o.base;
    }
};
template <typename T> struct BytesHash
{
    size_t operator()(const T& k) const
    {
        const unsigned char* p = reinterpret_cast<const unsigned char*>(&k);
        size_t h = 2166136261u;
        for (size_t i = 0; i < sizeof(T); ++i)
            h = (h ^ p[i]) * 16777619u;
        return h;
    }
};

struct MeshInfo
{
    bool  readable  = false;
    bool  registers = false;   // bone values are register numbers (3 per bone), not slot numbers
    bool  twoArmed  = false;   // reaches well into both sides: arms (split by X)
    float minX = 0.0f, maxX = 0.0f;
    int   bones = 0;
};
// An arm (sleeve) of a both-arms mesh with exactly two bones on its side: the
// upper arm and the forearm, with the shoulder / elbow / wrist measured from
// the vertices in bind space.
struct ArmChain
{
    bool  valid = false;
    int   upper = -1, fore = -1;
    float S[3] = {}, E[3] = {}, W[3] = {};
    float upperLength = 0.0f, foreLength = 0.0f;
    float radius[3] = {};   // the sleeve's radius at the shoulder, elbow, wrist (cm, bind pose)
};
enum class RifleDraw { Other, Single, SingleMagazine, SingleBolt, Sniper, SniperMagazine, SniperBolt, DualLeft, DualRight, DualScope };
// ASCEND1 RESOURCE.000 WPN_MSN_BINDPOSE.SKINGEOM at 16315960.
// Player lists 0..5 and 7..9 (body, bolt, side attachment), with the
// lower detail NPC lists 10..15 deliberately excluded.
bool MesonSection(uint32_t hash,unsigned vertices,unsigned triangles,unsigned mask)
{
    if(mask!=1) return false;
    struct Section {uint32_t hash; unsigned vertices, triangles;};
    constexpr Section sections[]={
        {0x0d9d5d17,299,363},{0x1b671606,77,59},{0xd10e1a5a,30,22},
        {0xd4bea87c,371,461},{0x96ccbe35,199,150},{0x1153f547,139,102},
        {0x4a1fd2f0,120,102},{0x76be06d7,22,20},{0xd6389c59,14,12}};
    for(const auto& part:sections)
        if(hash==part.hash&&vertices==part.vertices&&triangles==part.triangles) return true;
    return false;
}

bool SniperSection(RifleDraw part)
{
    return part>=RifleDraw::Sniper && part<=RifleDraw::SniperBolt;
}

RifleDraw IdentifyRifleDraw(uint32_t positions,unsigned vertices,unsigned triangles,unsigned mask)
{
    // ILLUMIN WPN_SNI_BINDPOSE, Player_Weapon mask 0x1f. Lists 0..7
    // share the receiver, 8 and 9 animate separately. The lower-detail
    // scope (228/390) is on NPC_Weapon, even at point-blank range.
    if (mask==1) {
        if (positions==0x751ba5ea && vertices==128 && triangles==132) return RifleDraw::SniperBolt;
        if (positions==0x914ecf9e && vertices==40 && triangles==28) return RifleDraw::SniperMagazine;
        if ((positions!=0xd950a3f5 && scope::IsLensRig(positions,vertices,triangles)) ||
            (positions==0x93098613 && vertices==266 && triangles==396) ||
            (positions==0x75372a44 && vertices==52 && triangles==48) ||
            (positions==0x648ba480 && vertices==61 && triangles==92)) return RifleDraw::Sniper;
    }
    // HOTZONE RESOURCE.000 WPN_SMP_BINDPOSE.SKINGEOM at 16023036 and
    // WPN_2MP_BINDPOSE.SKINGEOM at 15435824. The fingerprints cover the
    // position words in each display list's indexed triangle order. The
    // retail mesh names identify the side and the separate bolt/clip.
    switch (positions)
    {
    case 0xb3ae184b: return RifleDraw::SingleMagazine;
    case 0xdcd8992e: return RifleDraw::SingleBolt;
    case 0xbaec1f24: case 0xc5ab645d: return RifleDraw::DualScope;
    case 0xc3ee37fa: case 0x3aebad0a: case 0x7cbddeb3: case 0x8ca429a8:
    case 0x3b3140dd: case 0xdfcda9f3: case 0x5e3d9d85: case 0x7c1f4776:
    case 0xeab5dbc4: return RifleDraw::DualLeft;
    case 0xa75fb1a8: case 0x53124084: case 0x1d30489d: case 0xbfe8798e:
    case 0xd5ab7464: case 0x1913e071: case 0xd5e4a5f3: case 0x9ae404dd:
    case 0x10917eee: case 0xab1b4558: return RifleDraw::DualRight;
    case 0x1b2cb81a: case 0x4188617b: case 0x62ce9031: case 0x1512c659:
    case 0xd46870d7: case 0xf60c2be7: case 0xce89ac4d: case 0x979ba2e2:
    case 0x214de092: case 0xd2e051d8: case 0xd6f732c1: case 0x71367e0d:
    case 0xf0bae5d6: case 0x22094151: case 0xc5f430dc: case 0x23581f52:
    case 0x9f2f9f1c: case 0x24c151f: case 0x6281fe0a: return RifleDraw::Single;
    default: return RifleDraw::Other;
    }
}

shotgun::Part IdentifyShotgunDraw(uint32_t positions)
{
    // SEARCH/RESOURCE.000 WPN_SHT_BINDPOSE.SKINGEOM at 14427588.
    // These retail display lists include the chamber and pump on separate bones.
    switch (positions)
    {
    // SEARCH WPN_2SH_BINDPOSE.SKINGEOM at 13993176. The named LEFT
    // groups use bones 3/4/5 and RIGHT groups 1/2/6, including both LODs.
    case 0x102be904: case 0xd6ef1a13: case 0xe70c3a59: case 0xcea50853:
    case 0xd1c00de9: case 0x7359c7e9: case 0xe4ef9c29: case 0xc23a346c:
    case 0xd312ca11: case 0x116d05b1: case 0x7ce7ff7e: case 0x25e47b7a:
    case 0x89ffc709: case 0x534f6804: return shotgun::Part::DualLeft;
    case 0x731f2704: case 0xc29e5e84: case 0x227a6e7f: case 0xbcbca0db:
    case 0xcbbfb055: case 0xa463b23d: case 0x36503149: case 0x1fdf93de:
    case 0xc0e25ea6: case 0x5bb6cd55: case 0x2f2d446d: case 0x94c747b4:
    case 0x9e8a9ba6: case 0xd9732b75: case 0xf39c0638: return shotgun::Part::DualRight;
    case 0x396b47be: return shotgun::Part::Chamber;
    case 0xc3356dcc: return shotgun::Part::Pump;
    // L0 root and L1 root, then both shell_eject part pairs. Each
    // side has a small latch (54 references) and sliding cover (36).
    case 0x708193ba: case 0x268869ca: return shotgun::Part::Root;
    case 0x4da6a511: case 0xa78a0405: return shotgun::Part::Latch;
    case 0x8098bf16: case 0xfb604dfc: return shotgun::Part::Door;
    case 0xda24065e: case 0xba54d64c:
    case 0x7fadd6e3: case 0xaf63537a: case 0x663c3b14:
    case 0x30e6dfa5: case 0x796a7281:
    case 0x61b99fce: case 0xd84d9af4: case 0xf52bbf79:
        return shotgun::Part::Body;
    default: return shotgun::Part::Other;
    }
}

struct DrawInfo
{
    bool     lensRig  = false;
    uint32_t clawHash = 0;
    bool     valid    = false;
    bool     twoArmed = false;
    bool     registers = false;   // vertices name bones by register (3 per bone), not slot
    unsigned mask     = 0;     // slots the draw's vertices use
    mutable unsigned firstPersonFrame = 0;
    mutable uintptr_t heldModel = 0;
    mutable unsigned leftSlots = 0;
    RifleDraw rifleDraw = RifleDraw::Other;
    bbg::Part bbgPart = bbg::Part::None;
    bool mesonPart=false;
    std::vector<float> mesonXyz;   // bind positions of a Meson list (handle fit)
    shotgun::Part shotgunDraw = shotgun::Part::Other;
    float    weight[State::kBoneSlots]      = {};
    float    centroid[State::kBoneSlots][3] = {};   // bind-space centre of the vertices each slot moves
    // Bind-space box of the vertices each slot moves most (index references counted in `refs`).
    unsigned refs[State::kBoneSlots] = {};
    float    boxMin[State::kBoneSlots][3] = {}, boxMax[State::kBoneSlots][3] = {};
    ArmChain chains[2];
    bool scannerArm = false, scannerHousing = false;
    float patchUv[2][4] = {{1e9f,1e9f,-1e9f,-1e9f},{1e9f,1e9f,-1e9f,-1e9f}};

    bool StowedLongGun(bool none) const
    {
        return none && (bbgPart!=bbg::Part::None || SniperSection(rifleDraw) || mesonPart);
    }
};

std::unordered_map<MeshKey, MeshInfo, BytesHash<MeshKey>> g_meshes;
std::unordered_map<DrawKey, DrawInfo, BytesHash<DrawKey>> g_draws;
// Each first-person draw's bones relative to the game camera, from before the game's reload animation.
struct FrozenPose
{
    unsigned mask = 0;
    float    rel[State::kBoneSlots][12];
};
std::unordered_map<const DrawInfo*, FrozenPose> g_frozen;
struct MutantRest
{
    FrozenPose pose{};
    uintptr_t item = 0;
    unsigned leftSlots = 0;
    int root[2] = {-1,-1};
};
std::unordered_map<const DrawInfo*, MutantRest> g_mutantRest;
// Separate from reload poses. Shared bone registers must stay untouched
// when another display list uses them for the opposite hand.
std::unordered_map<const DrawInfo*, FrozenPose> g_pairRest;
// The single shotgun's idle pose, held through the retail equip clip.
std::unordered_map<const DrawInfo*, FrozenPose> g_shotgunRest;
// v0.1.131 (user: drawing the shotgun, the hand distorts): that pose was only known
// once the shotgun had been held in this level, so the first draw showed the hands
// playing the loading clip around a hidden gun. The same poses, by what each mesh is
// instead of where it was loaded, outlive the level and are kept in
// vr_mod_shotgun_hands.ini for the next start.
std::map<std::string, FrozenPose> g_shotgunIdle;
bool g_shotgunIdleLoaded = false, g_shotgunIdleSaved = false;
std::set<const DrawInfo*> g_shotgunNoted;
std::map<std::string, FrozenPose> g_pairIdle;    // the same for the dual shotguns
bool g_pairIdleLoaded = false, g_pairIdleSaved = false;
std::set<const DrawInfo*> g_pairNoted;
unsigned long g_equipHeld = 0;
muzzle::PairPose g_pairPose{};
// v0.1.51: the scanner is drawn 40% larger around its grip, kept in game
// camera space (see the native scanner branch of BeforeDraw).
constexpr float kScannerScale = 1.4f;
float g_scannerPivotCam[3] = {};
bool g_scannerPivotValid = false;
// v0.1.52: the native left palm in game camera space while the scanner is out.
Mat4 g_scanPalmCam{};
DWORD g_scanPalmTick = 0;
// v0.1.55: the scanner's main body bone in game camera space (last frame's
// largest device draw) and since when it has stopped moving.
Mat4 g_scanBodyCam{};
DWORD g_scanStillSince = 0;
bool g_scannerSleeveDraw = false;   // v0.1.66: this draw is the game's scanner arm sleeve
bool g_scannerHousingDraw = false;
bool g_scannerDeviceDraw = false;   // v0.1.75: this draw is a piece of the original-style scanner
// v0.1.47 diagnostic: how far the last indexed draw got through BeforeDraw.
int g_drawStage = 0;
bool g_drawFarBone = false;
bool g_freezeArms = false;
unsigned long g_frozenDraws = 0;
bool g_loggedUnreadable = false;

// Skinned draws are recognised by their vertex declaration: the one in use
// when a draw follows bone uploads (soft_vertex_mgr::DrawDList).
constexpr int kMaxSkinDecls = 4;
const void* g_skinDecls[kMaxSkinDecls] = {};
int  g_skinDeclCount   = 0;
bool g_bonesSinceDraw  = false;

bool IsSkinDraw(IDirect3DDevice9* device)
{
    IDirect3DVertexDeclaration9* decl = nullptr;
    if (FAILED(device->GetVertexDeclaration(&decl)) || !decl)
    {
        g_bonesSinceDraw = false;
        return false;
    }
    const void* key = decl;
    decl->Release();
    bool known = false;
    for (int i = 0; i < g_skinDeclCount; ++i)
        known = known || g_skinDecls[i] == key;
    if (!known && g_bonesSinceDraw && g_skinDeclCount < kMaxSkinDecls)
    {
        g_skinDecls[g_skinDeclCount++] = key;
        known = true;
    }
    g_bonesSinceDraw = false;
    return known;
}

bool ArmsActive()
{
    const Config& config = GetConfig();
    return g.active && g.headAim && !g.cinema && config.handAim && config.armsFollowHands && g.bodyYawValid &&
           g.haveFrameCamera && g.posesValid && (g.handValid[1] || g_melee.Visible());
}

// Game camera space -> world
void ViewToWorld(const float v[3], float out[3])
{
    const Mat4 cameraToWorld = InverseRigid(g.frameCamera);
    for (int j = 0; j < 3; ++j)
        out[j] = v[0] * cameraToWorld.m[0][j] + v[1] * cameraToWorld.m[1][j] + v[2] * cameraToWorld.m[2][j] +
                 cameraToWorld.m[3][j];
}

void TransformPoint(const float p[3], const Mat4& t, float out[3])
{
    for (int j = 0; j < 3; ++j)
        out[j] = p[0] * t.m[0][j] + p[1] * t.m[1][j] + p[2] * t.m[2][j] + t.m[3][j];
}

// Native world -> native world: kScannerScale around the scanner's grip.
Mat4 ScannerGrow()
{
    float pivot[3];
    TransformPoint(g_scannerPivotCam, InverseRigid(g.frameCamera), pivot);
    Mat4 grow = Identity();
    for (int k = 0; k < 3; ++k) grow.m[k][k] = kScannerScale;
    return Mul(Mul(Translation(-pivot[0], -pivot[1], -pivot[2]), grow), Translation(pivot[0], pivot[1], pivot[2]));
}

void UpdateTorso();
float Length3(const float a[3]);

// Rotation about the view's forward axis (+Z), degrees: turns the game's left
// hand / arm over (its gun-support pose has the palm and sleeve facing up).
Mat4 RollAboutForward(float degrees)
{
    const float a = degrees * 0.01745329f, s = std::sin(a), c = std::cos(a);
    Mat4 r = Identity();
    r.m[0][0] = c;  r.m[0][1] = s;
    r.m[1][0] = -s; r.m[1][1] = c;
    return r;
}

// Tilts about the controller's X axis: +degrees turns forward (+Z) up toward +Y.
Mat4 PitchUp(float degrees)
{
    const float a = degrees * 0.01745329f, s = std::sin(a), c = std::cos(a);
    Mat4 r = Identity();
    r.m[1][1] = c;  r.m[1][2] = -s;   // up leans back
    r.m[2][1] = s;  r.m[2][2] = c;    // forward leans up
    return r;
}


// The receiver, not the animated barrel, carries the supporting hand.
// Store the rail relative to the weighted right grip so a rapid turn
// between draws never leaves the glove behind in world space.
// Two support points (user, Dec 17: "add a secondary left grip to the BBG, 8 inches
// more forward"): the rear rail point (bbg::rail) and one 20.32 cm ahead of it
// (bbg::frontRail). Whichever the left hand is nearer when the grip closes is used
// until it opens again.
struct BbgRail
{
    Mat4 mount{};        // rear contact, relative to the right grip
    Mat4 front{};        // forward contact
    uintptr_t item=0;
    unsigned frame=0;
    bool useFront=false;

    bool Recent() const
    {
        return item && g.handValid[1] && g_frameNo-frame<=3 &&
               gamestate::HoldsWeaponType("BBG") && item==gamestate::CurrentWeapon();
    }
    bool Local(Mat4& out) const
    {
        if (!Recent()) return false;
        out=Mul(useFront ? front : mount,g.localFromHand[1]);
        return true;
    }
    // How far inside the grab zone around one contact the left hand is (<= 1: inside).
    float Zone(const Mat4& contact) const
    {
        const Mat4 local=Mul(contact,g.localFromHand[1]);
        float p[3];
        TransformPoint(g.localFromHand[0].m[3],InverseRigid(local),p);
        const float x=p[0]/14.f, y=(p[1]+4.4f)/12.f, z=p[2]/13.f;
        return x*x+y*y+z*z;
    }
    bool Near()
    {
        if (!g.handValid[0] || !Recent()) return false;
        const float rear=Zone(mount), fore=Zone(front);
        if (!g.twoHandGrip) {
            const bool pickFront=fore<=1.f && fore<rear;
            if (pickFront && !useFront) {
                static bool logged=false;
                if (!logged) VR_LOG_INFO("BBG: left hand at the forward grip, %.1f cm ahead of the rear one.",
                                         bbg::frontRail[2]-bbg::rail[2]);
                logged=true;
            }
            useFront=pickFront;
        }
        return std::min(rear,fore)<=1.f;
    }
};
BbgRail g_bbgRail;

void MapMeleeHands(const Mat4& worldFromLocal)
{
    // A51's SetAnimation starts matching clips for both skeletons. At full
    // weight use ONE map for the whole animated rig, including the SMP stock,
    // its moving parts, both gloves and any second held model. Do not apply
    // controller pitch, an extra swing or a separate offset to the model.
    Mat4 head = InverseRigid(g.eyes[0].eyeFromCamera);
    for (int i=0; i<3; ++i)
        head.m[3][i] = .5f*(g.eyes[0].offsetCm[i]+g.eyes[1].offsetCm[i]);
    const Mat4 cameraToWorld = InverseRigid(g.frameCamera);
    const Mat4 native = Mul(Mul(g.frameCamera,head),worldFromLocal);
    const float weight = g_melee.Weight();
    const float* grip = GetConfig().gunOffset;
    const float leftGrip[3] = {-grip[0],grip[1],grip[2]};
    for (int h=0; h<2; ++h)
    {
        const bool available = g.handValid[1] && (h==1 || g.handValid[0] || g.twoHandGrip);
        const Mat4 tracked = available ? Mul(Mul(cameraToWorld,g.handXform[h]),g.frameRender) : head;
        if (g_captureMeleeEntry) g_meleeEntry[h] = tracked;
        if (weight>=1.f || !available)
            g.handXform[h] = native;
        else
        {
            const float* pivot = h==1 && gamestate::HoldsMutation() ? g.anchorRight :
                                 h==1 || g.twoHandGrip ? grip : g.dualWeapon ? leftGrip : g.anchorLeft;
            const Mat4& from = g_melee.swinging ? g_meleeEntry[h] : tracked;
            const Mat4 local = melee::BlendAt(from,head,pivot,weight);
            g.handXform[h] = Mul(Mul(g.frameCamera,local),worldFromLocal);
        }
    }
    g_captureMeleeEntry = false;
}

// Meson Cannon handle (v0.9.86). The fit is learned from the native idle
// pose of the held Meson, then the gun rests on the mod's grip in the glove.
meson::Learner g_meson;
// Camera space (native gun pose) -> world on the seated handle, this eye pair.
Mat4 g_mesonSeat = {};
// The body list's latest native bone (bind -> camera), for pinning every list.
float g_mesonBodyLive[12] = {};
bool  g_mesonBodyKnown = false;
ULONGLONG g_mesonKick = 0;   // last Meson muzzle flash (recoil kick start)

meson::Settings MesonSettings()
{
    const Config& config=GetConfig();
    meson::Settings settings;
    settings.along=config.mesonHandleAlong;
    settings.supportAhead=config.mesonSupportAhead;
    std::memcpy(settings.extraShift,config.mesonOffset,sizeof settings.extraShift);
    return settings;
}

// The right grip frame for the Meson, gun, handle and gloves alike: the
// controller (localFromHand[1]) plus a short recoil kick about the handle top.
// The kick is sampled once per eye pair so both eyes agree.
Mat4 MesonHandLocal()
{
    static unsigned frame=0;
    static Mat4 kick=Identity();
    if (frame!=g_frameNo) {
        frame=g_frameNo;
        kick=Identity();
        const ULONGLONG since=GetTickCount64()-g_mesonKick;
        if (g_mesonKick && since<280) {
            const float t=float(since)/280.f, k=(1.f-t)*(1.f-t)*std::min(1.f,t*8.f);
            float top[3];
            meson::GripTop(top);
            kick=Mul(Mul(Translation(-top[0],-top[1],-top[2]),PitchUp(6.f*k)),
                     Translation(top[0],top[1],top[2]-2.f*k));
        }
    }
    return Mul(kick,g.localFromHand[1]);
}

bool MesonHandleActive()
{
    return GetConfig().mesonHandle && g_meson.locked && g_meson.fit.valid && g.handValid[1] &&
           !g.cinema && !g_melee.Visible() && !wheel::Unarmed() && gamestate::Valid() &&
           gamestate::HoldsWeaponType("Meson Cannon") && gamestate::CurrentWeapon()==g_meson.weapon;
}

bool ComputeHandXform()
{
    if (g.handXformValid)
        return true;
    const Config& config = GetConfig();
    const Mat4 worldFromLocal = InverseRigid(g.frameRender);
    UpdateTorso();

    // Sample once per eye pair. Apply the animation after tracking so it
    // never feeds back into the controller velocity or the opposite hand.
    const char* type = !wheel::Unarmed() && gamestate::Valid() ? gamestate::CurrentWeaponType() : "";
    const bool bbgHeld=std::strcmp(type,"BBG")==0;
    const bool mesonHeld=std::strcmp(type,"Meson Cannon")==0;
    if (!bbgHeld) g_bbgRail={};
    const bool paired=std::strcmp(type,"Dual Shotguns")==0 && !g_melee.Visible();
    static uintptr_t pairItem=0;
    static unsigned sampledFrame=0;
    const uintptr_t item=paired ? gamestate::CurrentWeapon() : 0;
    if (item!=pairItem) {
        // v0.1.137: the learned poses stay. Clearing them here hid both guns and hands
        // at every draw until the game's switch clip had ended (about 0.6 s).
        g_pairPose={};
        pairItem=item;
    }
    if (item && (g.eye==0 || sampledFrame+1!=g_frameNo || !g_pairPose.tracked)) {
        g_pairPose=muzzle::ShotgunPose(GetTickCount64());
        sampledFrame=g_frameNo;
    }
    auto displayed=[&](int h) {
        const float kick=g_pairPose.kick[h];
        Mat4 local=g.localFromHand[h];
        if (kick>0.f)
            local=Mul(Mul(PitchUp(9.f*kick),Translation(0,0,-3.5f*kick)),local);
        return Mul(local,worldFromLocal);
    };
    // Right: the game's gun hand (GunOffset) -> right controller.
    // Mutant claws (One of Them, 2026-12-14 report: hands pointed wrong): each
    // claw at its own controller, from where the game holds that claw, with
    // no gun grip offset or support-hand roll. The animation's claw direction
    // (forward in the game view) becomes the controller's forward.
    const bool mutant = !g_melee.Visible() && !wheel::Unarmed() && gamestate::Valid() && gamestate::HoldsMutation();
    if (!mutant && g_mutantClaws)
        g_clawForeValid[0] = g_clawForeValid[1] = g_clawAlignValid = false;
    g_mutantClaws = mutant;
    // The left claw turned so its forearm mirrors the right one's (the game's
    // idle pose bends the left wrist back); MutantClawPitch on top.
    Mat4 clawAlign = Identity();
    if (mutant && g_clawAlignValid)
    {
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                clawAlign.m[i][j] = g_clawAlign[i][j];
        static bool loggedAlign = false;
        if (!loggedAlign)
        {
            loggedAlign = true;
            VR_LOG_INFO("Mutant: left claw turned %.0f deg so its forearm mirrors the right claw's (left fore (%.2f, %.2f, %.2f), right (%.2f, %.2f, %.2f) game view).",
                        g_clawAlignDeg, g_clawFore[0][0], g_clawFore[0][1], g_clawFore[0][2],
                        g_clawFore[1][0], g_clawFore[1][1], g_clawFore[1][2]);
        }
    }
    float clawAnchor[2][3];
    MutantClawAnchors(g.anchorLeft, g.anchorRight, clawAnchor);
    const auto clawWorld=[&](int hand) {
        Mat4 tracked=g.localFromHand[hand];
        if (hand==g_mutantSwingHand && g.handValid[hand] && g_clawSweep.weight>0.f)
        {
            const auto& sweep=g_clawSweep;
            constexpr float origin[3]={};
            Mat4 head=InverseRigid(g.eyes[0].eyeFromCamera);
            for (int i=0;i<3;++i)
                head.m[3][i]=.5f*(g.eyes[0].offsetCm[i]+g.eyes[1].offsetCm[i]);
            const Mat4 turn=LevelCamera(origin,sweep.yaw/kRadToDeg,1.f);
            const Mat4 fingers=Mul(RollAboutForward(sweep.roll),PitchUp(sweep.pitch));
            const Mat4 arc=Mul(Mul(fingers,InverseRigid(turn)),Translation(sweep.side,sweep.rise,sweep.reach));
            tracked=melee::BlendAt(tracked,Mul(arc,head),origin,sweep.weight);
        }
        return Mul(tracked,worldFromLocal);
    };
    const float* rightAnchor = mutant ? clawAnchor[1] : config.gunOffset;
    const Mat4 rightWorld = mutant ? clawWorld(1) : displayed(1);
    g.handXform[1] = Mul(Mul(g.frameCamera, Translation(-rightAnchor[0], -rightAnchor[1], -rightAnchor[2])),
                         rightWorld);
    const bool mesonHandle=mesonHeld && !mutant && MesonHandleActive();
    if (mesonHandle) {
        // The learned shift seats the Meson's underside on the grip's top.
        const float* shift=g_meson.fit.shift;
        // Gun, handle and both gloves share MesonHandLocal (with its recoil kick).
        g_mesonSeat=Mul(Mul(Translation(-rightAnchor[0],-rightAnchor[1],-rightAnchor[2]),
                            Translation(shift[0],shift[1],shift[2])),
                        Mul(MesonHandLocal(),worldFromLocal));
        g.handXform[1]=Mul(g.frameCamera,g_mesonSeat);
        static bool logged=false;
        if (!logged) VR_LOG_INFO("Meson: gun seated on the alien handle, moved (%.1f, %.1f, %.1f) cm from the native grip.",
                                 shift[0],shift[1],shift[2]);
        logged=true;
    }
    static bool loggedClaws = false;
    if (mutant && !loggedClaws)
    {
        loggedClaws = true;
        VR_LOG_INFO("Mutant: tracking each claw independently while locating the glove heels.");
    }

    // Left: the game's left hand (learned) -> left controller, unless gripping the gun.
    // Dual weapons: the left gun (and the left hand holding it) at the left controller,
    // the mirror of the right one (GunOffset with X turned over); no two-handed grip.
    const bool dual = std::strncmp(type, "Dual", 4) == 0;
    const bool pistol = std::strcmp(type,"Desert Eagle")==0 && gamestate::HoldsGun();
    if (!pistol || !g.handValid[0] || !g.handValid[1] || !g_leftGripOnGun)
        g.pistolSupport = false;
    g.dualWeapon = dual && g.handValid[0];
    if (mutant)
    {
        g_leftAtGunGrip = false;
        g.pistolSupport = false;
        const bool wasGrip = g.twoHandGrip;
        g.twoHandGrip = !g.handValid[0];   // no left controller: keep the game's pose
        if (g.twoHandGrip != wasGrip)
            g.gripChanged = true;
        g.handXform[0] = g.handValid[0]
            ? Mul(Mul(Mul(Mul(g.frameCamera, Translation(-clawAnchor[0][0], -clawAnchor[0][1], -clawAnchor[0][2])),
                          clawAlign),
                      PitchUp(config.mutantClawPitch-16.f)),
                  clawWorld(0))
            : g.handXform[1];
    }
    else if (g.dualWeapon)
    {
        const Mat4 leftWorld = displayed(0);
        g_leftAtGunGrip = false;
        if (g.twoHandGrip)
            g.gripChanged = true;
        g.twoHandGrip   = false;
        g.handXform[0]  = Mul(Mul(g.frameCamera, Translation(config.gunOffset[0], -config.gunOffset[1], -config.gunOffset[2])),
                              leftWorld);
    }
    else if (g.handValid[0])
    {
        const Mat4 leftWorld = Mul(g.localFromHand[0], worldFromLocal);
        float gameLeft[3], gripPoint[3];
        // The front-most animated finger moves during each shot. Test release
        // against the original point on the tracked right hand instead, while
        // continuing to animate both gloves and learn the free-hand pose.
        ViewToWorld(g.pistolSupport ? g.pistolAnchor : g.anchorLeft, gameLeft);
        TransformPoint(gameLeft, g.handXform[1], gripPoint);   // where the left hand sits on the gun
        if (mesonHandle)   // the handle's support point, not the native left palm
            TransformPoint(g_meson.fit.support, rightWorld, gripPoint);
        const float dx = gripPoint[0] - leftWorld.m[3][0], dy = gripPoint[1] - leftWorld.m[3][1],
                    dz = gripPoint[2] - leftWorld.m[3][2];
        const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        const bool wasGrip = g.twoHandGrip;
        // Both rifles use a fixed support point independent of the animated hand.
        const bool  longGun = rifle::Held() || bbgHeld || mesonHeld;
        const bool manualPump=shotgun::Held() && shotgun::Active();
        const bool inZone  = bbgHeld ? g_bbgRail.Near() : manualPump ? shotgun::Supporting() :
                             rifle::Held() ? rifle::LeftHandUnderRifle(0.f) :
                             distance < (mesonHeld ? 24.f : kGripEnterCm);
        const bool inReach = manualPump ? shotgun::Supporting() : distance < kGripExitCm;
        g_leftAtGunGrip = inZone;   // the left grip there holds the gun, not a grenade (input.cpp)
        // Two hands on the gun only while the left grip holds it (every weapon): near the
        // gun without squeezing, the left hand stays your own.
        const bool attached = pistol ? g.pistolSupport : wasGrip;
        // Input grants the rifle role only on a squeeze inside the support
        // zone. Keep that contact in rifle space while the right hand turns.
        g.twoHandGrip = !wheel::Unarmed() && !rifle::LeverLatched() && g_leftGripOnGun &&
                        (longGun || (attached ? inReach : inZone));
        if (longGun && g.twoHandGrip && !wasGrip) {
            VR_LOG_INFO("%s: support glove attached until left grip release.",type);
        }
        if (pistol && g.twoHandGrip && !attached)
            std::memcpy(g.pistolAnchor,g.anchorLeft,sizeof g.pistolAnchor);
        g.pistolSupport = pistol && g.twoHandGrip && g.handValid[1];
        if (g.twoHandGrip != wasGrip)
            g.gripChanged = true;
        g.handXform[0] = g.twoHandGrip
                             ? g.handXform[1]
                             : Mul(Mul(Mul(Mul(g.frameCamera, Translation(-g.anchorLeft[0], -g.anchorLeft[1], -g.anchorLeft[2])),
                                           RollAboutForward(config.leftHandRoll)),
                                       Mul(PitchUp(config.leftHandPitch),     // LeftHandPitch: fingers up
                                           Translation(config.leftHandShift, 0.0f, 0.0f))),   // LeftHandShift: moved left (+X)
                                   leftWorld);
    }
    else
    {
        g.twoHandGrip  = true;   // no left controller: keep the game's pose
        g.handXform[0] = g.handXform[1];
    }

    float shift[3];
    if (!g_melee.Visible() && g.handValid[0] && rifle::LeverHandShift(shift))
    {
        float delta[3];
        for (int i=0;i<3;++i)
            delta[i]=shift[0]*worldFromLocal.m[0][i]+shift[1]*worldFromLocal.m[1][i]+shift[2]*worldFromLocal.m[2][i];
        for (int i=0;i<3;++i) g.handXform[0].m[3][i]+=delta[i];
    }
    if (g_melee.Visible() && !wheel::Unarmed())
        MapMeleeHands(worldFromLocal);

    // ArmScale: the hands (and the sleeves' wrist ends) shrink about each
    // controller, so a hand stays on its controller (and on the gun's grip).
    // During a swing, the tracked controller can be far from the animated
    // wrist. Never scale a glove away from the grip about that distant pivot.
    const float k = g_melee.Visible() ? 1.f : config.armScale;
    for (int h = 0; h < 2; ++h)
    {
        // Both supported gloves must scale around the same pivot as well.
        const int pivotHand=h == 0 && g.handValid[0] && !g.twoHandGrip ? 0 : 1;
        const Mat4 handWorld = mutant ? clawWorld(pivotHand) : Mul(g.localFromHand[pivotHand], worldFromLocal);
        g.clawAligned[h]=false;
        if (!mutant || !g.handValid[h]) g.clawSample[h]={};
        for (int c = 0; c < 3; ++c)
            g.handCentre[h][c] = handWorld.m[3][c];
        Mat4 scale = Identity();
        for (int c = 0; c < 3; ++c)
        {
            scale.m[c][c]  = k;
            scale.m[3][c]  = g.handCentre[h][c] * (1.0f - k);
        }
        g.armXform[h] = k == 1.0f ? g.handXform[h] : Mul(g.handXform[h], scale);
        // A glove can draw before the sleeve. Use the last bind-to-view
        // sample with THIS eye's tracked pose, once for all claw materials.
        const auto& sample=g.clawSample[h];
        if (mutant && config.armIK && config.body==BodyMode::HazmatResponder &&
            sample.frame && g_frameNo-sample.frame<=1 && sample.item==g_mutantWeapon) {
            float local[3],live[3],placed[3],delta[3];
            hazmat::RestingWrist(h,local);
            if (!h) local[0]-=config.leftHandShift;  // artwork shift only
            TransformPoint(local,handWorld,g.clawWrist[h]);
            ViewToWorld(sample.view,live);
            TransformPoint(live,g.armXform[h],placed);
            for (int i=0;i<3;++i) delta[i]=g.clawWrist[h][i]-placed[i];
            if (Length3(local)<30.f && Length3(delta)<100.f) {
                for (int i=0;i<3;++i) g.armXform[h].m[3][i]+=delta[i];
                std::memcpy(g.clawAxis[h],handWorld.m[2],sizeof g.clawAxis[h]);
                g.clawAligned[h]=true;
                static bool logged[2]{};
                if (!logged[h]) VR_LOG_INFO("Mutant: %s claw uses the calibrated weapon wrist and sleeve IK.",
                                            h ? "right" : "left");
                logged[h]=true;
            } else {
                static bool warned=false;
                if (!warned) VR_LOG_WARN("Mutant: wrist alignment out of range. Keeping the tracked hand pose.");
                warned=true;
            }
        }
    }
    g.handXformValid = true;
    return true;
}

// Bone rows [R | t] (3 x vec4, column-vector form) moved by a row-vector world transform.
void MoveBone(const float* in, float* out, const Mat4& t)
{
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
        {
            float sum = 0.0f;
            for (int k = 0; k < 3; ++k)
                sum += t.m[k][i] * in[k * 4 + j];
            if (j == 3)
                sum += t.m[3][i];
            out[i * 4 + j] = sum;
        }
}

// A rigid bone matrix (rows of the rotation have unit length)?
bool LooksRigid(const float* b)
{
    for (int i = 0; i < 3; ++i)
    {
        const float n = b[i * 4] * b[i * 4] + b[i * 4 + 1] * b[i * 4 + 1] + b[i * 4 + 2] * b[i * 4 + 2];
        if (n < 0.6f || n > 1.6f)
            return false;
    }
    return true;
}

// Called for every 3-vec4 upload at c0 + 3n. Always passes the data through:
// first-person bones are re-posed in BeforeDraw.
// PairCharacterPoses (beta v0.1.41, user Dec 19: enemies and mutants looked
// wrong in stereo; freezing game time broke ragdolls and player physics).
// Alternate-frame stereo draws the right eye one game frame after the left,
// so an enemy's animation and position differ between the eyes. Bones are
// world-space 3x4 matrices uploaded per draw, so the left-eye frame records
// each world character draw's bones and the right-eye frame uploads the same
// bones again just before that draw: both eyes see one pose. Game time,
// physics and ragdolls are untouched; only what each eye is shown changes.
struct PairPose { uint32_t mask = 0; float bones[State::kBoneSlots][12]; };
float    g_pairBones[State::kBoneSlots][12] = {};
uint32_t g_pairMask = 0;   // bones uploaded since the last skinned draw
std::unordered_map<unsigned long long, std::vector<PairPose>> g_pairRecorded;
std::unordered_map<unsigned long long, unsigned> g_pairSeen;
unsigned g_pairFrame = 0, g_pairRecordFrame = 0;
unsigned long g_pairReplayed = 0, g_pairRejected = 0;

void PairCharacterPose(const DrawCall& call, const UploadFn& upload)
{
    const uint32_t mask = g_pairMask;
    g_pairMask = 0;
    if (!GetConfig().pairCharacterPoses || !g.active || g.cinema || !g.haveFrameCamera || !mask) return;
    if (g_pairFrame != g_frameNo) {
        g_pairFrame = g_frameNo;
        g_pairSeen.clear();
        if (g.eye == 0) { g_pairRecorded.clear(); g_pairRecordFrame = g_frameNo; }
    }
    // World characters only: every bone this draw uploaded at least 120 cm
    // from the camera. v0.1.44 (user, Dec 19: shotgun grip handle glitched):
    // at 70 cm a held gun's far sections (the shotgun pump at arm's length)
    // passed and the right eye drew them with the previous frame's pose.
    for (int s = 0; s < State::kBoneSlots; ++s) {
        if (!(mask & (1u << s))) continue;
        const float world[3] = { g_pairBones[s][3], g_pairBones[s][7], g_pairBones[s][11] };
        float p[3];
        TransformPoint(world, g.frameCamera, p);
        if (p[0] * p[0] + p[1] * p[1] + p[2] * p[2] < 120.0f * 120.0f) return;
    }
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT offset = 0, stride = 0;
    if (FAILED(call.device->GetStreamSource(0, &vb, &offset, &stride)) || !vb) return;
    vb->Release();
    unsigned long long key = reinterpret_cast<uintptr_t>(vb);
    key = key * 1000003ull ^ (static_cast<unsigned long long>(offset) + static_cast<unsigned>(call.baseVertex));
    key = key * 1000003ull ^ call.startIndex;
    key = key * 1000003ull ^ (static_cast<unsigned long long>(call.numVertices) << 20 | call.primitiveCount);
    const unsigned nth = g_pairSeen[key]++;
    if (g.eye == 0) {
        auto& list = g_pairRecorded[key];
        if (list.size() != nth || list.size() >= 64) return;
        PairPose pose;
        pose.mask = mask;
        std::memcpy(pose.bones, g_pairBones, sizeof pose.bones);
        list.push_back(pose);
        return;
    }
    if (g_pairRecordFrame + 1 != g_frameNo) return;   // not the left eye's own pair
    const auto found = g_pairRecorded.find(key);
    if (found == g_pairRecorded.end() || nth >= found->second.size()) return;
    const PairPose& pose = found->second[nth];
    // The same character: same bones, none moved more than 40 cm.
    bool same = pose.mask == mask;
    for (int s = 0; s < State::kBoneSlots && same; ++s) {
        if (!(mask & (1u << s))) continue;
        float d2 = 0.0f;
        for (int k : { 3, 7, 11 }) {
            const float d = pose.bones[s][k] - g_pairBones[s][k];
            d2 += d * d;
        }
        same = d2 < 40.0f * 40.0f;
    }
    if (!same) { ++g_pairRejected; return; }
    for (int s = 0; s < State::kBoneSlots; ++s)
        if (mask & (1u << s))
            upload(static_cast<UINT>(s) * kBoneRegisters, pose.bones[s], kBoneRegisters);
    if (++g_pairReplayed == 1)
        VR_LOG_INFO("Stereo: the right eye now draws enemies with the left eye's pose (PairCharacterPoses=1).");
}

void NoteBone(UINT startRegister, const float* data)
{
    const UINT index = startRegister / kBoneRegisters;
    State::BoneSlot& slot = g.slots[index];
    g_bonesSinceDraw = true;
    std::memcpy(g_pairBones[index], data, sizeof g_pairBones[index]);
    g_pairMask |= 1u << index;
    slot.close    = false;
    slot.applied = -1;
    // (Recorded in cut scenes too, while the body module looks for a model.)
    // Keep recording live scanner bones even without controller tracking.
    if (!(ArmsActive() || (g.active && g.haveFrameCamera &&
          (body::WantsDraws() || gamestate::HoldsScanner()==1))) || !LooksRigid(data))
        return;
    // Cheap pre-filter: the mesh's origin within a few metres of the camera.
    const float world[3] = { data[3], data[7], data[11] };
    float p[3];
    TransformPoint(world, g.frameCamera, p);
    if (p[0] * p[0] + p[1] * p[1] + p[2] * p[2] > 300.0f * 300.0f)
        return;
    slot.close = true;
    std::memcpy(slot.raw, data, sizeof(slot.raw));
}

bool DecodeSlot(float value, bool registers, int& slot)
{
    const int b = static_cast<int>(std::lround(value));
    if (std::fabs(value - static_cast<float>(b)) > 0.01f)
        return false;
    slot = registers ? b / static_cast<int>(kBoneRegisters) : b;
    return slot >= 0 && slot < State::kBoneSlots;
}

float Dot3(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
float Length3(const float a[3]) { return std::sqrt(Dot3(a, a)); }
bool  Normalize3(float a[3])
{
    const float n = Length3(a);
    if (n < 1e-6f)
        return false;
    a[0] /= n; a[1] /= n; a[2] /= n;
    return true;
}
void Cross3(const float a[3], const float b[3], float o[3])
{
    o[0] = a[1] * b[2] - a[2] * b[1];
    o[1] = a[2] * b[0] - a[0] * b[2];
    o[2] = a[0] * b[1] - a[1] * b[0];
}

// The two arm chains of a sleeve mesh (two bones a side). Vertices are 48-byte
// skin vertices: position xyz, bone 1 at [3], bone 2 at [7], weights at [10], [11].
void BuildChains(DrawInfo& info, const BYTE* vertices, UINT count, bool registers)
{
    int side[2][2], n[2] = { 0, 0 };
    for (int s = 0; s < State::kBoneSlots; ++s)
        if (info.mask & (1u << s))
        {
            const int k = info.centroid[s][0] < 0.0f ? 0 : 1;
            if (n[k] < 2)
                side[k][n[k]] = s;
            ++n[k];
        }
    for (int k = 0; k < 2; ++k)
    {
        if (n[k] != 2)
            continue;
        ArmChain& chain = info.chains[k];
        const int a = side[k][0], b = side[k][1];
        // The forearm reaches further from the rig's origin (the hands are ~80 cm out).
        const bool aFore = Length3(info.centroid[a]) > Length3(info.centroid[b]);
        chain.fore  = aFore ? a : b;
        chain.upper = aFore ? b : a;
        const float* cf = info.centroid[chain.fore];
        const float* cu = info.centroid[chain.upper];

        // Elbow: where the two bones blend; else between their closest vertices.
        float blend[3] = {}, blendWeight = 0.0f;
        float bestFore = 1e9f, bestUpper = 1e9f, nearFore[3] = {}, nearUpper[3] = {};
        for (UINT v = 0; v < count; ++v)
        {
            const float* f = reinterpret_cast<const float*>(vertices + v * kSkinStride);
            int b1 = -1, b2 = -1;
            if (!DecodeSlot(f[3], registers, b1))
                continue;
            if (f[11] <= 0.0f || !DecodeSlot(f[7], registers, b2))
                b2 = -1;
            const float w1 = f[10], w2 = b2 >= 0 ? f[11] : 0.0f;
            const bool pair = (b1 == chain.fore && b2 == chain.upper) || (b1 == chain.upper && b2 == chain.fore);
            if (pair && w1 >= 0.15f && w2 >= 0.15f)
            {
                const float w = w1 < w2 ? w1 : w2;
                for (int c = 0; c < 3; ++c)
                    blend[c] += w * f[c];
                blendWeight += w;
            }
            const int main = w1 >= w2 ? b1 : b2;
            if (main == chain.fore)
            {
                const float d[3] = { f[0] - cu[0], f[1] - cu[1], f[2] - cu[2] };
                if (Dot3(d, d) < bestFore) { bestFore = Dot3(d, d); std::memcpy(nearFore, f, sizeof(nearFore)); }
            }
            else if (main == chain.upper)
            {
                const float d[3] = { f[0] - cf[0], f[1] - cf[1], f[2] - cf[2] };
                if (Dot3(d, d) < bestUpper) { bestUpper = Dot3(d, d); std::memcpy(nearUpper, f, sizeof(nearUpper)); }
            }
        }
        if (blendWeight > 0.3f)
            for (int c = 0; c < 3; ++c)
                chain.E[c] = blend[c] / blendWeight;
        else if (bestFore < 1e8f && bestUpper < 1e8f)
            for (int c = 0; c < 3; ++c)
                chain.E[c] = 0.5f * (nearFore[c] + nearUpper[c]);
        else
            continue;

        // Wrist / shoulder: the far ends of each bone's vertices, along the bone.
        float fd[3] = { cf[0] - chain.E[0], cf[1] - chain.E[1], cf[2] - chain.E[2] };
        float ud[3] = { cu[0] - chain.E[0], cu[1] - chain.E[1], cu[2] - chain.E[2] };
        if (!Normalize3(fd) || !Normalize3(ud))
            continue;
        float foreReach = 0.0f, upperReach = 0.0f;
        for (UINT v = 0; v < count; ++v)
        {
            const float* f = reinterpret_cast<const float*>(vertices + v * kSkinStride);
            int b1 = -1, b2 = -1;
            if (!DecodeSlot(f[3], registers, b1))
                continue;
            if (f[11] <= 0.0f || !DecodeSlot(f[7], registers, b2))
                b2 = -1;
            const int main = f[10] >= (b2 >= 0 ? f[11] : 0.0f) ? b1 : b2;
            const float d[3] = { f[0] - chain.E[0], f[1] - chain.E[1], f[2] - chain.E[2] };
            if (main == chain.fore)
                foreReach = std::fmax(foreReach, Dot3(d, fd));
            else if (main == chain.upper)
                upperReach = std::fmax(upperReach, Dot3(d, ud));
        }
        if (foreReach < 5.0f || upperReach < 5.0f)
            continue;
        for (int c = 0; c < 3; ++c)
        {
            chain.W[c] = chain.E[c] + fd[c] * foreReach;
            chain.S[c] = chain.E[c] + ud[c] * upperReach;
        }
        chain.foreLength  = foreReach;
        chain.upperLength = upperReach;
        chain.valid       = true;

        // The sleeve's thickness near each joint: mean distance of the vertices
        // from the bone's axis within 6 cm of the joint (for the joint caps).
        float sum[3] = {}, num[3] = {};
        for (UINT v = 0; v < count; ++v)
        {
            const float* f = reinterpret_cast<const float*>(vertices + v * kSkinStride);
            int b1 = -1, b2 = -1;
            if (!DecodeSlot(f[3], registers, b1))
                continue;
            if (f[11] <= 0.0f || !DecodeSlot(f[7], registers, b2))
                b2 = -1;
            const int main = f[10] >= (b2 >= 0 ? f[11] : 0.0f) ? b1 : b2;
            if (main != chain.fore && main != chain.upper)
                continue;
            const float* axis  = main == chain.fore ? fd : ud;
            const float  reach = main == chain.fore ? foreReach : upperReach;
            const float d[3] = { f[0] - chain.E[0], f[1] - chain.E[1], f[2] - chain.E[2] };
            const float t = Dot3(d, axis);
            const float p[3] = { d[0] - axis[0] * t, d[1] - axis[1] * t, d[2] - axis[2] * t };
            const float r = Length3(p);
            const int end = t < 6.0f ? 1 : t > reach - 6.0f ? (main == chain.fore ? 2 : 0) : -1;
            if (end >= 0)
            {
                sum[end] += r;
                num[end] += 1.0f;
            }
        }
        for (int j = 0; j < 3; ++j)
            chain.radius[j] = num[j] > 0.0f ? std::fmin(std::fmax(sum[j] / num[j], 2.0f), 9.0f) : 4.0f;
    }
}

const MeshInfo& AnalyseMesh(const MeshKey& key, IDirect3DVertexBuffer9* vb)
{
    auto found = g_meshes.find(key);
    if (found != g_meshes.end())
        return found->second;
    if (g_meshes.size() > 2048)
        g_meshes.clear();
    MeshInfo& mesh = g_meshes[key];

    const BYTE* data = mesh_copy::Vertices(vb, key.offset + key.first * kSkinStride, key.count * kSkinStride);
    if (!data)
        return mesh;
    bool allThrees = true, anyBone = false, bad = false;
    bool used[64] = {};
    mesh.minX = 1e9f;
    mesh.maxX = -1e9f;
    for (UINT v = 0; v < key.count && !bad; ++v)
    {
        const float* f = reinterpret_cast<const float*>(data + v * kSkinStride);
        mesh.minX = std::fmin(mesh.minX, f[0]);
        mesh.maxX = std::fmax(mesh.maxX, f[0]);
        const float bones[2] = { f[3], f[7] }, weights[2] = { f[10], f[11] };
        for (int k = 0; k < 2; ++k)
        {
            if (weights[k] <= 0.0f && k == 1)
                continue;
            const int b = static_cast<int>(std::lround(bones[k]));
            if (b < 0 || b >= 64 || std::fabs(bones[k] - static_cast<float>(b)) > 0.01f)
            {
                bad = true;
                break;
            }
            used[b]   = true;
            anyBone   = anyBone || b > 0;
            allThrees = allThrees && b % 3 == 0;
        }
    }
    if (bad)
        return mesh;

    mesh.registers = allThrees && anyBone;
    for (int b = 0; b < 64; ++b)
        if (used[b])
            ++mesh.bones;
    mesh.readable = true;
    mesh.twoArmed = mesh.minX < -8.0f && mesh.maxX > 8.0f && mesh.bones >= 4;
    return mesh;
}

const DrawInfo* AnalyseDraw(const DrawCall& call)
{
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT offset = 0, stride = 0;
    if (FAILED(call.device->GetStreamSource(0, &vb, &offset, &stride)) || !vb)
        return nullptr;
    IDirect3DIndexBuffer9* ib = nullptr;
    call.device->GetIndices(&ib);

    DrawKey key;
    std::memset(&key, 0, sizeof(key));
    key.mesh       = { vb, offset, static_cast<UINT>(call.baseVertex) + call.minIndex, call.numVertices };
    key.ib         = ib;
    key.startIndex = call.startIndex;
    key.primitives = call.primitiveCount;
    key.base       = call.baseVertex;

    const DrawInfo* result = nullptr;
    auto found = g_draws.find(key);
    if (found != g_draws.end())
    {
        result = &found->second;
    }
    else
    {
        if (g_draws.size() > 4096)
        {
            g_draws.clear();
            g_frozen.clear();
            g_mutantRest.clear();
            g_pairRest.clear();
            g_shotgunRest.clear();
            g_shotgunNoted.clear();
            g_pairNoted.clear();
        }
        DrawInfo& info = g_draws[key];
        result = &info;
        ++g.analysed;
        D3DINDEXBUFFER_DESC ibDesc = {};
        if (stride == kSkinStride && ib && call.baseVertex >= 0 && SUCCEEDED(ib->GetDesc(&ibDesc)))
        {
            const MeshInfo& mesh = AnalyseMesh(key.mesh, vb);
            const UINT indexSize = ibDesc.Format == D3DFMT_INDEX32 ? 4 : 2;
            const UINT indexCount = call.primitiveCount * 3;
            const BYTE* indices = mesh.readable ? mesh_copy::Indices(ib, call.startIndex * indexSize, indexCount * indexSize) : nullptr;
            if (indices)
            {
                const BYTE* vertices = mesh_copy::Vertices(vb, offset + key.mesh.first * kSkinStride, key.mesh.count * kSkinStride);
                if (vertices)
                {
                    bool ok = true;
                    uint32_t positionHash = 2166136261u;
                    for (UINT i = 0; i < indexCount && ok; ++i)
                    {
                        const UINT index = indexSize == 4 ? reinterpret_cast<const UINT*>(indices)[i]
                                                          : reinterpret_cast<const WORD*>(indices)[i];
                        if (index < call.minIndex || index >= call.minIndex + call.numVertices)
                        {
                            ok = false;
                            break;
                        }
                        const float* f = reinterpret_cast<const float*>(vertices + (index - call.minIndex) * kSkinStride);
                        for (int axis = 0; axis < 3; ++axis)
                        {
                            uint32_t word;
                            std::memcpy(&word, f + axis, sizeof(word));
                            positionHash = (positionHash ^ word) * 16777619u;
                        }
                        if (call.numVertices == 46 && call.primitiveCount == 60 &&
                            std::isfinite(f[8]) && std::isfinite(f[9]))
                        {
                            // PC skin declaration TEXCOORD0 at byte 32 (UVxy).
                            auto& uv = info.patchUv[f[0] > 0.f ? 1 : 0];
                            uv[0] = std::min(uv[0],f[8]); uv[1] = std::min(uv[1],f[9]);
                            uv[2] = std::max(uv[2],f[8]); uv[3] = std::max(uv[3],f[9]);
                        }
                        const float bones[2] = { f[3], f[7] }, weights[2] = { f[10], f[11] };
                        for (int k = 0; k < 2; ++k)
                        {
                            int slot = 0;
                            if (weights[k] <= 0.0f || !DecodeSlot(bones[k], mesh.registers, slot))
                                continue;
                            info.mask |= 1u << slot;
                            info.weight[slot] += weights[k];
                            for (int c = 0; c < 3; ++c)
                                info.centroid[slot][c] += weights[k] * f[c];
                        }
                        {
                            int top = 0;
                            const int k = weights[1] > weights[0] ? 1 : 0;
                            if (weights[k] > 0.0f && DecodeSlot(bones[k], mesh.registers, top))
                            {
                                for (int c = 0; c < 3; ++c)
                                {
                                    info.boxMin[top][c] = info.refs[top] ? std::fmin(info.boxMin[top][c], f[c]) : f[c];
                                    info.boxMax[top][c] = info.refs[top] ? std::fmax(info.boxMax[top][c], f[c]) : f[c];
                                }
                                ++info.refs[top];
                            }
                        }
                    }
                    if (ok && info.mask)
                    {
                        for (int s = 0; s < State::kBoneSlots; ++s)
                            if (info.weight[s] > 0.0f)
                                for (int c = 0; c < 3; ++c)
                                    info.centroid[s][c] /= info.weight[s];
                        info.valid    = true;
                        if (IsClawMesh(call.numVertices,call.primitiveCount,positionHash))
                            info.clawHash=positionHash;
                        // Indexed XYZ hashes from PRELOAD FP_PLR_HUMAN_BIND lists 0/1
                        // (sleeve) and 2/3 (hinges), SEARCH WPN_SCN_BINDPOSE lists
                        // 8/12 (internal base and sides). All use Player_arms.
                        info.scannerArm = positionHash == 0x34d22575 || positionHash == 0x6eb75a2d;
                        info.scannerHousing = positionHash == 0x2deeea3a || positionHash == 0x61ec2a4d ||
                                              positionHash == 0x67b8c36d || positionHash == 0x6c2b963d;
                        info.rifleDraw = IdentifyRifleDraw(positionHash,call.numVertices,call.primitiveCount,info.mask);
                        info.bbgPart = bbg::Identify(positionHash,call.numVertices,call.primitiveCount,info.mask);
                        info.mesonPart=MesonSection(positionHash,call.numVertices,call.primitiveCount,info.mask);
                        if (info.mesonPart) {
                            info.mesonXyz.reserve(call.numVertices*3);
                            for (UINT v=0;v<call.numVertices;++v) {
                                const float* f=reinterpret_cast<const float*>(vertices+v*kSkinStride);
                                info.mesonXyz.insert(info.mesonXyz.end(),f,f+3);
                            }
                        }
                        info.lensRig = info.mask==1u && scope::IsLensRig(positionHash,call.numVertices,call.primitiveCount);
                        info.shotgunDraw = IdentifyShotgunDraw(positionHash);
                        info.twoArmed = mesh.twoArmed;
                        info.registers = mesh.registers;
                        if (mesh.twoArmed && mesh.bones == 4)
                            BuildChains(info, vertices, call.numVertices, mesh.registers);
                    }
                    else
                    {
                        info.mask = 0;
                    }
                }
            }
            if (!info.valid)
            {
                ++g.unreadable;
                if (!g_loggedUnreadable)
                {
                    g_loggedUnreadable = true;
                    VR_LOG_WARN("Arms: no copy of a skinned mesh's vertices (stride %u, loaded before the hooks?); its bones keep the "
                                "game's pose.", stride);
                }
            }
        }
    }
    vb->Release();
    if (ib)
        ib->Release();
    return result;
}

// A character's skinned draw (not the first-person rig) for the body module,
// while it is still looking for a model to use as the player's body.
bool FillSkinDraw(const DrawCall& call, const DrawInfo& info, body::SkinDraw& d)
{
    if (call.baseVertex < 0)
        return false;
    d = body::SkinDraw{};
    IDirect3DVertexBuffer9* vb = nullptr;
    IDirect3DIndexBuffer9* ib = nullptr;
    if (FAILED(call.device->GetStreamSource(0, &vb, &d.vbOffset, &d.stride)) || !vb)
        return false;
    call.device->GetIndices(&ib);
    d.vb = vb;
    d.ib = ib;
    vb->Release();   // the device keeps them alive for this draw; whoever keeps them AddRefs
    if (ib)
        ib->Release();
    if (!ib || d.stride != kSkinStride)
        return false;
    d.device         = call.device;
    d.baseVertex     = call.baseVertex;
    d.minIndex       = call.minIndex;
    d.numVertices    = call.numVertices;
    d.startIndex     = call.startIndex;
    d.primitiveCount = call.primitiveCount;
    d.registers      = info.registers;
    d.mask           = info.mask;
    for (int s = 0; s < State::kBoneSlots; ++s)
    {
        if (!(info.mask & (1u << s)))
            continue;
        d.has[s] = g.slots[s].close;
        if (d.has[s])
            std::memcpy(d.raw[s], g.slots[s].raw, sizeof(d.raw[s]));
        d.weight[s] = info.weight[s];
        std::memcpy(d.centroid[s], info.centroid[s], sizeof(d.centroid[s]));
    }
    return true;
}

void ReportBodyDraw(const DrawCall& call, const DrawInfo& info)
{
    if (!body::WantsDraws())
        return;
    body::SkinDraw d;
    if (FillSkinDraw(call, info, d))
        body::OnSkinDraw(d);
}

// The arms and gun hang within ~half a metre in front of and below the eyes.
bool InFirstPersonBox(const float p[3])
{
    return p[0] > -60.0f && p[0] < 60.0f && p[1] > -90.0f && p[1] < 45.0f && p[2] > -25.0f && p[2] < 100.0f;
}

// Each skinned draw's history: does it move with the game camera (the
// first-person rig: arms, hands, gun) or stay put in the world (characters)?
// Whenever the camera moves, the draw's centre either keeps its place in the
// camera's view (rig) or its place in the world (anything else). Only draws
// with clear rig evidence are re-posed, so an NPC close in front is left alone.
struct RigTrack
{
    unsigned frame = 0;
    float    cam[3]   = {};
    float    world[3] = {};
    int      score    = 0;
};
std::unordered_map<const void*, RigTrack> g_rigTracks;
unsigned long g_notRigDraws = 0, g_outOfBoxDraws = 0;

// beta v0.1.17 (user, Dec 18: arms and gun distorted after a respawn, hands
// coming apart in the death animation). The death camera falls away from the
// arms rig, so every first-person mesh failed the camera test and lost its
// rig score (-8 a frame, down to -40). Those draws were then left in the
// game's own death pose, and after the respawn they took several seconds of
// head motion (+1 a frame) to be re-posed again. From the start of the death
// until the game makes the new player object, the scores stay as they were,
// the arms stay held, and the saved scores come back with the new player.
struct DeathRig
{
    bool      active  = false;
    uintptr_t player  = 0;
    unsigned  life    = 0;
    unsigned  frame   = 0;
    DWORD     since   = 0;
    std::unordered_map<const void*, int> saved;
} g_deathRig;

void UpdateDeathRig()
{
    if (g_deathRig.frame == g_frameNo) return;
    g_deathRig.frame = g_frameNo;
    if (!gamestate::Valid()) return;
    const uintptr_t player = gamestate::CurrentPlayer();
    if (!g_deathRig.active)
    {
        if (player && gamestate::DeathAnimation() && !gamestate::HoldsMutation())
        {
            g_deathRig.active = true;
            g_deathRig.player = player;
            g_deathRig.life   = gamestate::Respawns();
            g_deathRig.since  = GetTickCount();
            g_deathRig.saved.clear();
            for (const auto& t : g_rigTracks) g_deathRig.saved[t.first] = t.second.score;
            VR_LOG_INFO("Death hands: kept %u first-person meshes on the hands until the respawn.",
                        static_cast<unsigned>(g_deathRig.saved.size()));
        }
        return;
    }
    // A new player object (respawn, checkpoint or level load), the same object
    // alive again (v0.1.126: the game reuses the address, which left the arms held
    // for 30 s and stretched the left arm to a dual SMG), or a safety timeout.
    const bool respawned = player && (player != g_deathRig.player || gamestate::Respawns() != g_deathRig.life);
    if (!respawned && GetTickCount() - g_deathRig.since < 30000) return;
    for (const auto& s : g_deathRig.saved)
    {
        auto it = g_rigTracks.find(s.first);
        if (it == g_rigTracks.end()) continue;
        it->second.score = s.second;
        it->second.frame = 0;   // no camera jump across the respawn
    }
    VR_LOG_INFO("Death hands: %s; restored the first-person mesh scores from before the death.",
                respawned ? "new player after the respawn" : "no respawn after 30 s");
    g_deathRig = {};
}

bool DeathRigHold() { return g_deathRig.active; }
bool ArmsHeld() { return g_freezeArms || g_deathRig.active; }
unsigned long g_noWeaponLeftovers = 0;   // the player's own sleeves / gloves hidden with no weapon (not yet recognised)
// FloatingHands: each arm's bind-space shoulder and wrist (from the sleeve mesh's IK chain).
float g_bindShoulder[2][3] = {}, g_bindWrist[2][3] = {};
bool  g_bindArmValid[2] = {};
unsigned long g_foldedBones = 0;
// Before the first first-person draw: near-camera skinned draws that were not
// taken as the player's arms, and why (logged, to find the hands with no weapon).
int g_rejectLogs = 0;
void LogRejected(const DrawCall& call, const char* why, const float p[3], int score)
{
    if (g_rejectLogs >= 40 || (g.fpDraws != 0 && gamestate::HasWeapon()))
        return;
    static std::unordered_map<unsigned, int> seen;
    const unsigned key = (call.numVertices << 16) ^ call.primitiveCount;
    int& n = seen[key];
    if (n++ != 0)
        return;
    ++g_rejectLogs;
    VR_LOG_INFO("Arms: near-camera mesh %u verts / %u tris not taken as yours (%s) at (%.0f, %.0f, %.0f) cm from the "
                "game camera, follow score %d.", call.numVertices, call.primitiveCount, why, p[0], p[1], p[2], score);
}
// The player's own first-person meshes (FP_PLR_Human_BIND: hazmat sleeves, hazmat
// hands; seen in vr_mod.log). With no weapon the game's pose may put them outside
// the usual area in front of the eyes, so they skip that test.
bool IsPlayerArmMesh(const DrawCall& call)
{
    return (call.numVertices == 340 && call.primitiveCount == 310) || (call.numVertices == 383 && call.primitiveCount == 397) ||
           call.numVertices == 702 || (gamestate::ResponderGlovesSelected() &&
                                        (call.numVertices == 844 || call.numVertices == 654));
}

// ---- Hands with no weapon ----------------------------------------------------
// The game's empty-handed arms pose holds the hands down at the sides, nowhere
// near where the weapon pose holds them (which is what the controllers are
// mapped from). So with no weapon, each hand bone is given the pose (relative
// to the game camera) it had while a weapon was held: recorded ~2 s after a
// weapon comes out and kept in vr_mod_hands.ini for the next start. Bones are
// matched by their part of the mesh (vertex / triangle count and bind-space centre).
struct HandRecord
{
    unsigned vertices = 0, triangles = 0;
    float    centre[3] = {};
    float    rel[12]   = {};
};
std::vector<HandRecord> g_handRecords;
bool  g_handRecordsLoaded = false;
DWORD g_weaponSince       = 0;     // tick a weapon came out (0 = none)
bool  g_handRecordSaved   = false; // this weapon's pose has been saved
unsigned long g_noWeaponHandDraws = 0, g_noWeaponFallbackDraws = 0;
constexpr DWORD kHandRecordFrom = 2000, kHandRecordUntil = 2600;   // ms after the weapon came out

std::wstring HandCachePath()
{
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s = path;
    const size_t slash = s.find_last_of(L"\\/");
    return (slash == std::wstring::npos ? std::wstring(L".") : s.substr(0, slash)) + L"\\vr_mod_hands.ini";
}

// Off: using the recorded pose put the hands too far out, palms up, and the gun on
// the left wrist (user test 2026-12-08 11:05). Nothing is recorded or loaded.
constexpr bool kUseHandRecords = false;

void LoadHandRecords()
{
    if (g_handRecordsLoaded)
        return;
    g_handRecordsLoaded = true;
    if (!kUseHandRecords)
        return;
    FILE* f = nullptr;
    if (_wfopen_s(&f, HandCachePath().c_str(), L"r") != 0 || !f)
        return;
    char line[512];
    while (fgets(line, sizeof(line), f))
    {
        HandRecord r;
        float* m = r.rel;
        if (sscanf_s(line, "Bone=%u %u %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f", &r.vertices, &r.triangles,
                     &r.centre[0], &r.centre[1], &r.centre[2], &m[0], &m[1], &m[2], &m[3], &m[4], &m[5], &m[6], &m[7],
                     &m[8], &m[9], &m[10], &m[11]) == 17)
            g_handRecords.push_back(r);
    }
    fclose(f);
    VR_LOG_INFO("Hands: %u hand bone poses remembered from vr_mod_hands.ini (used while you hold no weapon).",
                static_cast<unsigned>(g_handRecords.size()));
}

void SaveHandRecords()
{
    FILE* f = nullptr;
    if (_wfopen_s(&f, HandCachePath().c_str(), L"w") != 0 || !f)
        return;
    fprintf(f, "; Written by the VR mod: the hands' pose while a weapon is held (relative to the game camera),\n"
               "; used for the hands while you hold no weapon. Delete it to record it again.\n");
    for (const HandRecord& r : g_handRecords)
    {
        fprintf(f, "Bone=%u %u %.2f %.2f %.2f", r.vertices, r.triangles, r.centre[0], r.centre[1], r.centre[2]);
        for (float v : r.rel)
            fprintf(f, " %.5f", v);
        fprintf(f, "\n");
    }
    fclose(f);
    VR_LOG_INFO("Hands: the hands' weapon pose recorded (%u bones) for when you hold no weapon (vr_mod_hands.ini).",
                static_cast<unsigned>(g_handRecords.size()));
}

// Once per frame (from the first first-person draw): the weapon timer, and the
// record saved once its window has passed.
void UpdateHandRecording(unsigned frame)
{
    static unsigned last = 0;
    if (frame == last)
        return;
    last = frame;
    if (!gamestate::HasWeapon() || !gamestate::Valid())
    {
        g_weaponSince     = 0;
        g_handRecordSaved = false;
        return;
    }
    if (!g_weaponSince)
        g_weaponSince = GetTickCount();
    if (!g_handRecordSaved && GetTickCount() - g_weaponSince >= kHandRecordUntil)
    {
        g_handRecordSaved = true;
        if (!g_handRecords.empty())
            SaveHandRecords();
    }
}

HandRecord* FindHandRecord(const DrawCall& call, const float centre[3])
{
    for (HandRecord& r : g_handRecords)
        if (r.vertices == call.numVertices && r.triangles == call.primitiveCount)
        {
            const float d[3] = { r.centre[0] - centre[0], r.centre[1] - centre[1], r.centre[2] - centre[2] };
            if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < 0.25f)
                return &r;
        }
    return nullptr;
}

void NoteNotFirstPerson(const void*)
{
    ++g_outOfBoxDraws;
}

// First-person meshes already proven to follow the camera (vertex and triangle
// counts), this session and earlier ones (vr_mod_meshes.ini next to A51.exe). A
// new level has new draws, and standing still (the level 2 elevator) gave the
// follow test nothing to go on for seconds: the game's own two-armed pistol pose
// showed. A known mesh in the area in front of the eyes is taken at once.
std::set<unsigned long long> g_rigMeshes;
bool g_rigMeshesLoaded = false;

unsigned long long RigMeshKey(const DrawCall& call)
{
    return (static_cast<unsigned long long>(call.numVertices) << 32) | call.primitiveCount;
}

std::wstring RigMeshPath()
{
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s = path;
    const size_t slash = s.find_last_of(L"\\/");
    return (slash == std::wstring::npos ? std::wstring(L".") : s.substr(0, slash)) + L"\\vr_mod_meshes.ini";
}

void LoadRigMeshes()
{
    if (g_rigMeshesLoaded)
        return;
    g_rigMeshesLoaded = true;
    FILE* f = nullptr;
    if (_wfopen_s(&f, RigMeshPath().c_str(), L"r") != 0 || !f)
        return;
    char line[128];
    while (fgets(line, sizeof(line), f))
    {
        unsigned v = 0, t = 0;
        if (sscanf_s(line, "Mesh=%u %u", &v, &t) == 2 && v > 0)
            g_rigMeshes.insert((static_cast<unsigned long long>(v) << 32) | t);
    }
    fclose(f);
    VR_LOG_INFO("Arms: %u first-person meshes remembered from vr_mod_meshes.ini (taken at once on a new level).",
                static_cast<unsigned>(g_rigMeshes.size()));
}

void RememberRigMesh(const DrawCall& call)
{
    if (!g_rigMeshes.insert(RigMeshKey(call)).second)
        return;
    VR_LOG_INFO("Arms: mesh %u verts / %u tris follows the camera - remembered as first person.", call.numVertices,
                call.primitiveCount);
    FILE* f = nullptr;
    if (_wfopen_s(&f, RigMeshPath().c_str(), L"w") != 0 || !f)
        return;
    fprintf(f, "; Written by the VR mod: first-person meshes (arms, hands, guns) by vertex and triangle count.\n"
               "; Delete it to learn them again.\n");
    for (unsigned long long k : g_rigMeshes)
        fprintf(f, "Mesh=%u %u\n", static_cast<unsigned>(k >> 32), static_cast<unsigned>(k & 0xFFFFFFFFu));
    fclose(f);
}

bool IsFirstPersonRig(const void* info, const DrawCall& call, const float cam[3], const float world[3])
{
    constexpr int kRigScore = 4;
    LoadRigMeshes();
    UpdateDeathRig();
    RigTrack& t = g_rigTracks[info];
    if (t.frame == 0 && (IsPlayerArmMesh(call) || g_rigMeshes.count(RigMeshKey(call))))
        t.score = (std::max)(t.score, kRigScore);   // known first-person mesh: no need to wait for camera motion
    if (t.frame != g_frameNo)
    {
        if (t.frame != 0 && !g_deathRig.active)
        {
            const float dc[3] = { cam[0] - t.cam[0], cam[1] - t.cam[1], cam[2] - t.cam[2] };
            const float dw[3] = { world[0] - t.world[0], world[1] - t.world[1], world[2] - t.world[2] };
            const float moveCam = std::sqrt(dc[0] * dc[0] + dc[1] * dc[1] + dc[2] * dc[2]);
            const float moveWorld = std::sqrt(dw[0] * dw[0] + dw[1] * dw[1] + dw[2] * dw[2]);
            if (std::fabs(moveCam - moveWorld) > 1.5f)
                t.score = moveCam < moveWorld ? (t.score < 40 ? t.score + 1 : 40) : (t.score > -40 ? t.score - 8 : -40);
        }
        t.frame = g_frameNo;
        std::memcpy(t.cam, cam, sizeof(t.cam));
        std::memcpy(t.world, world, sizeof(t.world));
    }
    if (t.score >= kRigScore)
    {
        if (t.score >= 12)
            RememberRigMesh(call);   // well proven (not just the head start above)
        return true;
    }
    ++g_notRigDraws;
    return false;
}

// ---- Arm IK --------------------------------------------------------------
// Shoulders fixed to the body (below and beside the head, turning with a torso
// that follows the head's yaw past a dead zone), wrists on the controllers, the
// elbow solved between them, pointing down and out.

constexpr float kShoulderHalfWidth = 18.0f;   // cm from the neck
constexpr float kShoulderDrop      = 24.0f;   // cm below the eyes
constexpr float kShoulderBack      = 6.0f;    // cm behind the eyes
constexpr float kTorsoDeadzone     = 0.44f;   // rad (25 deg) of head yaw before the torso turns

float g_torso[2]    = { 0.0f, 1.0f };   // torso forward (x, z) in the body's local space
bool  g_torsoValid  = false;
unsigned long g_ikSolves = 0;
bool  g_loggedChains = false;

void UpdateTorso()
{
    // The head's forward in local space: row 2 of cameraFromEye = column 2 of eyeFromCamera.
    const Mat4& e = g.eyes[0].eyeFromCamera;
    float hx = e.m[0][2], hz = e.m[2][2];
    const float n = std::sqrt(hx * hx + hz * hz);
    if (n < 0.3f)
        return;   // looking straight up or down: keep the torso
    hx /= n;
    hz /= n;
    if (!g_torsoValid)
    {
        g_torso[0] = hx;
        g_torso[1] = hz;
        g_torsoValid = true;
        return;
    }
    float at = std::atan2(g_torso[0], g_torso[1]);
    float diff = WrapAngle(std::atan2(hx, hz) - at);
    if (diff > kTorsoDeadzone)
        at += diff - kTorsoDeadzone;
    else if (diff < -kTorsoDeadzone)
        at += diff + kTorsoDeadzone;
    diff = WrapAngle(std::atan2(hx, hz) - at);
    at += 0.01f * diff;   // and settles slowly behind the head
    g_torso[0] = std::sin(at);
    g_torso[1] = std::cos(at);
}

void BonePoint(const float* raw, const float p[3], float out[3])
{
    for (int i = 0; i < 3; ++i)
        out[i] = raw[i * 4] * p[0] + raw[i * 4 + 1] * p[1] + raw[i * 4 + 2] * p[2] + raw[i * 4 + 3];
}

void RotateRow(const float d[3], const float r[3][3], float o[3])
{
    for (int j = 0; j < 3; ++j)
        o[j] = d[0] * r[0][j] + d[1] * r[1][j] + d[2] * r[2][j];
}

void MulRow(const float a[3][3], const float b[3][3], float o[3][3])
{
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            o[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
}

void RotationOf(const Mat4& m, float r[3][3])
{
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            r[i][j] = m.m[i][j];
}

// Row-vector rotation (p * R) turning unit vector a onto unit vector b by the shortest arc.
void ArcRow(const float a[3], const float b[3], float r[3][3])
{
    float rc[3][3];
    const float c = Dot3(a, b);
    if (c < -0.9999f)
    {
        const float other[3] = { std::fabs(a[0]) < 0.9f ? 1.0f : 0.0f, std::fabs(a[0]) < 0.9f ? 0.0f : 1.0f, 0.0f };
        float axis[3];
        Cross3(a, other, axis);
        Normalize3(axis);
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                rc[i][j] = 2.0f * axis[i] * axis[j] - (i == j ? 1.0f : 0.0f);
    }
    else
    {
        float v[3];
        Cross3(a, b, v);
        const float k[3][3] = { { 0.0f, -v[2], v[1] }, { v[2], 0.0f, -v[0] }, { -v[1], v[0], 0.0f } };
        const float s = 1.0f / (1.0f + c);
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
            {
                float kk = 0.0f;
                for (int m = 0; m < 3; ++m)
                    kk += k[i][m] * k[m][j];
                rc[i][j] = (i == j ? 1.0f : 0.0f) + k[i][j] + kk * s;
            }
    }
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            r[i][j] = rc[j][i];   // column-vector -> row-vector
}

// World transform: rotate by R about `from`, then move `from` to `to`.
Mat4 RigidMap(const float r[3][3], const float from[3], const float to[3])
{
    Mat4 m = Identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            m.m[i][j] = r[i][j];
    float rotated[3];
    RotateRow(from, r, rotated);
    for (int j = 0; j < 3; ++j)
        m.m[3][j] = to[j] - rotated[j];
    return m;
}

// r <- r * (scale k along unit axis), row-vector form: the bone stretches along its length.
void StretchAlong(float r[3][3], const float axis[3], float k)
{
    if (k == 1.0f)
        return;
    float s[3][3], o[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            s[i][j] = (i == j ? 1.0f : 0.0f) + (k - 1.0f) * axis[i] * axis[j];
    MulRow(r, s, o);
    std::memcpy(r, o, sizeof(o));
}

// r <- r * (scale `across` perpendicular to unit axis, `along` along it), row-vector form.
void ScaleAcross(float r[3][3], const float axis[3], float across, float along)
{
    if (across == 1.0f && along == 1.0f)
        return;
    float s[3][3], o[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            s[i][j] = (i == j ? across : 0.0f) + (along - across) * axis[i] * axis[j];
    MulRow(r, s, o);
    std::memcpy(r, o, sizeof(o));
}

// The upper arm's and forearm's world transforms for one arm chain.
bool SolveArm(const ArmChain& chain, int hand, Mat4& upperXform, Mat4& foreXform)
{
    const State::BoneSlot& upper = g.slots[chain.upper];
    const State::BoneSlot& fore  = g.slots[chain.fore];
    if (!upper.close || !fore.close)
        return false;

    // The game's pose of the joints
    float S_g[3], E_g[3], E_g2[3], W_g[3];
    BonePoint(upper.raw, chain.S, S_g);
    BonePoint(upper.raw, chain.E, E_g);
    BonePoint(fore.raw, chain.E, E_g2);
    BonePoint(fore.raw, chain.W, W_g);
    for (int c = 0; c < 3; ++c)
        E_g[c] = 0.5f * (E_g[c] + E_g2[c]);
    float u_g[3] = { E_g[0] - S_g[0], E_g[1] - S_g[1], E_g[2] - S_g[2] };
    float f_g[3] = { W_g[0] - E_g[0], W_g[1] - E_g[1], W_g[2] - E_g[2] };
    const float L1 = Length3(u_g), L2 = Length3(f_g);
    if (!Normalize3(u_g) || !Normalize3(f_g) || L1 < 5.0f || L2 < 5.0f)
        return false;
    // Mutant claws (2026-12-14: the left claw looked bent back at the wrist):
    // where the game's idle pose points each forearm, in the game camera.
    if (g_mutantClaws && !g_mutantBlend.Visible())
    {
        float toCamera[3][3], f_c[3];
        RotationOf(g.frameCamera, toCamera);
        RotateRow(f_g, toCamera, f_c);
        auto& clawFore = g_clawFore[hand];
        for (int c = 0; c < 3; ++c)
            clawFore[c] = g_clawForeValid[hand] ? clawFore[c] + 0.1f * (f_c[c] - clawFore[c]) : f_c[c];
        g_clawForeValid[hand] = true;
        if (g_clawForeValid[0] && g_clawForeValid[1])
        {
            float a[3] = { g_clawFore[0][0], g_clawFore[0][1], g_clawFore[0][2] };
            float b[3] = { -g_clawFore[1][0], g_clawFore[1][1], g_clawFore[1][2] };   // the right, mirrored (+X = left)
            if (Normalize3(a) && Normalize3(b))
            {
                ArcRow(a, b, g_clawAlign);
                g_clawAlignDeg = std::acos(std::fmax(-1.f, std::fmin(1.f, Dot3(a, b)))) * 57.29578f;
                g_clawAlignValid = true;
            }
        }
    }

    // Targets: the wrist follows the hand; the shoulder sits on the body.
    const Mat4 worldFromLocal = InverseRigid(g.frameRender);
    float W_n[3];
    TransformPoint(W_g, g.armXform[hand], W_n);   // where the (ArmScale-sized) hand's wrist is
    if (g_mutantClaws && g.clawAligned[hand]) std::memcpy(W_n,g.clawWrist[hand],sizeof W_n);
    const float side = hand == 0 ? 1.0f : -1.0f;   // local +X is the left
    const float left[3] = { g_torso[1], 0.0f, -g_torso[0] };
    const float fwd[3]  = { g_torso[0], 0.0f, g_torso[1] };
    float head[3];
    for (int c = 0; c < 3; ++c)
        head[c] = 0.5f * (g.eyes[0].offsetCm[c] + g.eyes[1].offsetCm[c]);
    float shoulderLocal[3], poleLocal[3];
    for (int c = 0; c < 3; ++c)
    {
        shoulderLocal[c] = head[c] + left[c] * side * kShoulderHalfWidth - fwd[c] * kShoulderBack;
        poleLocal[c]     = left[c] * side * 0.6f - fwd[c] * 0.3f;
    }
    shoulderLocal[1] -= kShoulderDrop;
    poleLocal[1] -= 1.0f;
    float S_n[3], pole[3], localToWorld[3][3];
    TransformPoint(shoulderLocal, worldFromLocal, S_n);
    RotationOf(worldFromLocal, localToWorld);
    RotateRow(poleLocal, localToWorld, pole);

    // Two-bone IK. Out of reach: the shoulder reaches forward with the hand.
    float D[3] = { W_n[0] - S_n[0], W_n[1] - S_n[1], W_n[2] - S_n[2] };
    float d = Length3(D);
    if (!Normalize3(D))
        return false;
    // Out of reach: the shoulder stays put and the arm stretches (up to
    // kMaxStretch); only beyond that does the shoulder follow the hand.
    constexpr float kMaxStretch = 1.4f;
    float stretch = 1.0f;
    float reach = L1 + L2 - 0.5f;
    const float shortest = std::fabs(L1 - L2) + 0.5f;
    if (d > reach)
    {
        stretch = std::fmin(d / reach, kMaxStretch);
        reach *= stretch;
        if (d > reach)
        {
            for (int c = 0; c < 3; ++c)
                S_n[c] = W_n[c] - D[c] * reach;
            d = reach;
        }
    }
    const float L1s = L1 * stretch, L2s = L2 * stretch;
    if (d < shortest)
        d = shortest;
    const float a = (L1s * L1s - L2s * L2s + d * d) / (2.0f * d);
    const float h = std::sqrt(std::fmax(0.0f, L1s * L1s - a * a));
    const float along = Dot3(pole, D);
    float bend[3] = { pole[0] - D[0] * along, pole[1] - D[1] * along, pole[2] - D[2] * along };
    if (!Normalize3(bend))
    {
        const float down[3] = { 0.0f, -1.0f, 0.0f };
        float t[3];
        Cross3(D, down, t);
        Cross3(t, D, bend);
        if (!Normalize3(bend))
            return false;
    }
    float E_n[3];
    for (int c = 0; c < 3; ++c)
        E_n[c] = S_n[c] + D[c] * a + bend[c] * h;

    // Forearm: the hand's rotation (it twists with the wrist), turned onto the new forearm.
    float handRot[3][3], f_h[3], f_n[3] = { W_n[0] - E_n[0], W_n[1] - E_n[1], W_n[2] - E_n[2] };
    RotationOf(g.handXform[hand], handRot);
    RotateRow(f_g, handRot, f_h);
    if (!Normalize3(f_n) || !Normalize3(f_h))
        return false;
    float arc[3][3], rf[3][3];
    ArcRow(f_h, f_n, arc);
    MulRow(handRot, arc, rf);
    // ArmScale: thinner (across), the length set by the IK (along).
    const float k = GetConfig().armScale;
    ScaleAcross(rf, f_n, k, stretch);
    foreXform = RigidMap(rf, E_g, E_n);

    // Upper arm: the body's turn (game camera -> rendered camera), turned onto the new upper arm.
    float bodyRot[3][3], u_b[3], u_n[3] = { E_n[0] - S_n[0], E_n[1] - S_n[1], E_n[2] - S_n[2] };
    RotationOf(Mul(g.frameCamera, worldFromLocal), bodyRot);
    RotateRow(u_g, bodyRot, u_b);
    if (!Normalize3(u_n) || !Normalize3(u_b))
        return false;
    float ru[3][3];
    ArcRow(u_b, u_n, arc);
    MulRow(bodyRot, arc, ru);
    ScaleAcross(ru, u_n, k, stretch);
    upperXform = RigidMap(ru, S_g, S_n);

    ArmCap& cap = g_caps[hand];
    cap.valid = true;
    for (int c = 0; c < 3; ++c)
    {
        cap.joint[0][c] = S_n[c];
        cap.joint[1][c] = E_n[c];
        cap.joint[2][c] = W_n[c];
    }
    for (int j = 0; j < 3; ++j)
        cap.radius[j] = chain.radius[j] * k;
    std::memcpy(g_lastWrist[hand], W_n, sizeof(W_n));
    g_lastWristFrame[hand] = g_frameNo;
    ++g_ikSolves;
    return true;
}

// ---------------------------------------------------------------------------
// The gun held in the right hand (one-part draws on the right): its shape in
// the right controller's frame (for the magazine well and the slide grab) and
// its slide (the part the game's fire animation moves back along the bore).
// ---------------------------------------------------------------------------
struct GunPart
{
    float zRest = -1e9f, zBack = 1e9f;     // the part relative to the gun's frame part, along the bore (hand Z)
    float atRest[3] = {}, atBack[3] = {};
    float dir[3] = { 0.0f, 0.0f, -1.0f };  // hand frame, unit: the way it opens
    bool  slide = false;
    bool  fromCache = false;
    float minY = 1e9f, maxY = -1e9f;       // the part's height range in the hand frame (last draw)
    unsigned seen = 0;                     // frame of that draw
    int   logged = -1;                     // last "opens with the slide" decision logged
};
std::unordered_map<unsigned, GunPart> g_gunParts;
unsigned  g_gunRefKey = 0, g_gunRefVerts = 0, g_gunRefFrame = 0, g_gunRefSince = 0;
float     g_gunRefRaw[12] = {};
std::vector<float> g_gunPoints;             // this frame's gun vertices (hand frame), xyz
unsigned  g_gunPointsFrame = 0;
GunGeometry g_gunGeo;
unsigned g_lensPoseFrame=0;
D3DMATRIX g_lensPose{};
uintptr_t g_gunGeoItem = 0;
unsigned  g_gunGeoFrame = 0;
float     g_slideBackCm = 0.0f;
float     g_slideHalfWidth = 1.8f; // visual contact only
float     g_slideTravelMax = 0.0f;
bool      g_gunCacheLoaded = false;
unsigned long g_slideDraws = 0;

std::wstring GunCachePath()
{
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s = path;
    const size_t slash = s.find_last_of(L"\\/");
    return (slash == std::wstring::npos ? std::wstring(L".") : s.substr(0, slash)) + L"\\vr_mod_gun.ini";
}

void LoadGunCache()
{
    if (g_gunCacheLoaded)
        return;
    g_gunCacheLoaded = true;
    FILE* f = nullptr;
    if (_wfopen_s(&f, GunCachePath().c_str(), L"r") != 0 || !f)
        return;
    char line[256];
    int loaded = 0;
    // Files from before version 2 could hold parts that aren't the Desert Eagle's
    // slide: start again (the slide is found again on the first shot).
    if (!fgets(line, sizeof(line), f) || !fgets(line, sizeof(line), f) || std::strncmp(line, "Version=2", 9) != 0)
    {
        fclose(f);
        VR_LOG_INFO("Gun: vr_mod_gun.ini is from an older version; the slide is found again on the first shot.");
        return;
    }
    while (fgets(line, sizeof(line), f))
    {
        unsigned key = 0;
        float d[3];
        if (sscanf_s(line, "SlidePart=%u %f %f %f", &key, &d[0], &d[1], &d[2]) == 4)
        {
            GunPart& p = g_gunParts[key];
            p.slide = p.fromCache = true;
            std::memcpy(p.dir, d, sizeof(d));
            ++loaded;
        }
    }
    fclose(f);
    if (loaded)
        VR_LOG_INFO("Gun: %d slide part(s) remembered from vr_mod_gun.ini.", loaded);
}

void SaveGunCache()
{
    FILE* f = nullptr;
    if (_wfopen_s(&f, GunCachePath().c_str(), L"w") != 0 || !f)
        return;
    fprintf(f, "; Written by the VR mod: the gun parts its slide is made of (vertices<<16 ^ triangles, direction it opens).\n");
    fprintf(f, "Version=2\n");
    for (const auto& [key, p] : g_gunParts)
        if (p.slide)
            fprintf(f, "SlidePart=%u %.3f %.3f %.3f\n", key, p.dir[0], p.dir[1], p.dir[2]);
    fclose(f);
}

// Row-vector rotation (no translation) of v by m
void RotateVec(const float v[3], const Mat4& m, float out[3])
{
    for (int j = 0; j < 3; ++j)
        out[j] = v[0] * m.m[0][j] + v[1] * m.m[1][j] + v[2] * m.m[2][j];
}

// Last frame's gun vertices -> grip bottom, grip axis, slide rear.
void FinishGunFrame()
{
    const size_t n = g_gunPoints.size() / 3;
    // Keep the contact and width fixed during the pull. Changes in visible
    // sight vertices must not move the pinch sideways or open the fingers.
    if (reload::PinchingSlide() && g_gunGeoFrame && g_gunGeoItem==gamestate::CurrentWeapon()) {
        if (n>=60) g_gunGeoFrame=g_gunPointsFrame;
        g_gunPoints.clear();
        return;
    }
    if (n >= 60)
    {
        const float* p = g_gunPoints.data();
        float minY = 1e9f, maxY = -1e9f;
        for (size_t i = 0; i < n; ++i)
        {
            minY = std::fmin(minY, p[3 * i + 1]);
            maxY = std::fmax(maxY, p[3 * i + 1]);
        }
        double bottom[3] = {}, upper[3] = {}, top[3] = {};
        int nb = 0, nu = 0, nt = 0;
        float rearZ = 1e9f;
        for (size_t i = 0; i < n; ++i)
        {
            const float* q = p + 3 * i;
            if (q[1] < minY + 1.2f)
            {
                for (int c = 0; c < 3; ++c) bottom[c] += q[c];
                ++nb;
            }
            else if (q[1] > minY + 3.0f && q[1] < minY + 6.0f)
            {
                for (int c = 0; c < 3; ++c) upper[c] += q[c];
                ++nu;
            }
            if (q[1] > maxY - 1.2f)
            {
                for (int c = 0; c < 3; ++c) top[c] += q[c];
                ++nt;
                rearZ = std::fmin(rearZ, q[2]);
            }
        }
        const float height = maxY - minY;
        if (nb > 0 && nt > 0 && height > 6.0f && height < 40.0f)
        {
            GunGeometry geo;
            for (int c = 0; c < 3; ++c)
                geo.gripBottom[c] = static_cast<float>(bottom[c] / nb);
            geo.gripBottom[1] = minY;
            float up[3] = { 0.0f, 1.0f, 0.0f };
            if (nu > 0)
            {
                for (int c = 0; c < 3; ++c)
                    up[c] = static_cast<float>(upper[c] / nu) - geo.gripBottom[c];
                up[1] = std::fmax(up[1], 0.5f);
                const float l = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
                for (int c = 0; c < 3; ++c)
                    up[c] /= l;
            }
            std::memcpy(geo.gripUp, up, sizeof(up));
            geo.slideRear[0] = static_cast<float>(top[0] / nt);
            geo.slideRear[1] = maxY;
            geo.slideRear[2] = rearZ;
            // The slide opens straight back along the barrel: the gun fires along the
            // hand's +Z, so back is -Z, square to the grip. (The direction measured
            // from the fire animation includes the recoil kick and pointed ~30 deg down.)
            float back[3] = { 0.0f, 0.0f, -1.0f };
            // Projecting against the raked grip added vertical drift to the
            // pistol. Its slide and glove both use the straight local -Z rail.
            const bool pistol=gamestate::HoldsWeaponType("Desert Eagle");
            const float along = pistol ? 0.f : back[0] * up[0] + back[1] * up[1] + back[2] * up[2];
            for (int c = 0; c < 3; ++c)
                back[c] -= along * up[c];
            const float bl = std::sqrt(back[0] * back[0] + back[1] * back[1] + back[2] * back[2]);
            for (int c = 0; c < 3; ++c)
                back[c] = bl > 1e-3f ? back[c] / bl : (c == 2 ? -1.0f : 0.0f);
            std::memcpy(geo.slideBack, back, sizeof(back));
            g_gunGeo      = geo;
            g_gunGeoItem  = gamestate::CurrentWeapon();
            g_gunGeoFrame = g_gunPointsFrame;
            // Measure both sides below the sight, before applying slide travel.
            if (pistol) {
                float lo=0,hi=0;
                for (size_t i=0;i<n;++i) {
                    const float* q=p+3*i;
                    const float down=maxY-q[1], dz=q[2]-rearZ;
                    if (down<.8f || down>3.8f || dz<0 || dz>5.f) continue;
                    const float x=q[0]-geo.slideRear[0];
                    lo=std::min(lo,x);
                    hi=std::max(hi,x);
                }
                g_slideHalfWidth=lo<-.8f && hi>.8f ? std::clamp(.5f*(hi-lo),1.4f,2.35f) : 1.8f;
            }
        }
    }
    g_gunPoints.clear();
}

// A part of the held gun opens with the slide if all of it is in the top of the
// gun: its lowest point above kSlideFloor of the gun's height (grip bottom = 0,
// top of the slide = 1). The grip, frame, trigger guard and magazine reach lower.
constexpr float kSlideFloor = 0.55f;
unsigned g_slideLogLines = 0;

bool IsSlidePart(GunPart& part, unsigned vertices, unsigned triangles)
{
    if (g_gunGeoFrame == 0 || part.seen == 0 || g_frameNo - part.seen > 10)
        return false;
    const float bottom = g_gunGeo.gripBottom[1], height = g_gunGeo.slideRear[1] - bottom;
    if (height <= 1.0f)
        return false;
    const float low = (part.minY - bottom) / height;
    const bool slide = low >= kSlideFloor;
    if (part.logged != (slide ? 1 : 0) && g_slideLogLines < 60)
    {
        ++g_slideLogLines;
        part.logged = slide ? 1 : 0;
        VR_LOG_INFO("Gun: the part with %u vertices / %u triangles (from %.0f%% to %.0f%% of the gun's height) %s.",
                    vertices, triangles, 100.0f * low, 100.0f * (part.maxY - bottom) / height,
                    slide ? "opens with the slide" : "stays (frame / grip)");
    }
    return slide;
}

// One draw of the held gun, after it is moved to the controller (`moved`).
// Records its shape; true (and `moved` shifted) when it is part of the slide
// and the slide is drawn open.
bool NoteGunPart(const DrawCall& call, const DrawInfo& info, int s, const float* raw, float* moved)
{
    LoadGunCache();
    if (!g.handValid[1])
        return false;
    if (g_gunPointsFrame != g_frameNo)
    {
        FinishGunFrame();
        g_gunPointsFrame = g_frameNo;
    }
    const Mat4 handToWorld   = Mul(g.localFromHand[1], InverseRigid(g.frameRender));
    const Mat4 handFromWorld = InverseRigid(handToWorld);

    // Shape: a sample of the part's vertices in the hand frame (the gun's outline
    // from parts of 20+ vertices; every part's own height range).
    const unsigned key = (call.numVertices << 16) ^ call.primitiveCount;
    float partMinY = 1e9f, partMaxY = -1e9f;
    if (call.numVertices >= 3)
    {
        IDirect3DVertexBuffer9* vb = nullptr;
        UINT offset = 0, stride = 0;
        if (SUCCEEDED(call.device->GetStreamSource(0, &vb, &offset, &stride)) && vb)
        {
            const UINT first = static_cast<UINT>(call.baseVertex) + call.minIndex;
            const BYTE* data = mesh_copy::Vertices(vb, offset + first * kSkinStride, call.numVertices * kSkinStride);
            vb->Release();
            if (data)
            {
                const bool outline = call.numVertices >= 20 && g_gunPoints.size() < 3 * 4000;
                const UINT step = call.numVertices > 160 ? call.numVertices / 160 : 1;
                for (UINT v = 0; v < call.numVertices; v += step)
                {
                    const float* f = reinterpret_cast<const float*>(data + v * kSkinStride);
                    float world[3], hand[3];
                    for (int i = 0; i < 3; ++i)
                        world[i] = moved[i * 4 + 0] * f[0] + moved[i * 4 + 1] * f[1] + moved[i * 4 + 2] * f[2] + moved[i * 4 + 3];
                    TransformPoint(world, handFromWorld, hand);
                    partMinY = std::fmin(partMinY, hand[1]);
                    partMaxY = std::fmax(partMaxY, hand[1]);
                    if (outline)
                        g_gunPoints.insert(g_gunPoints.end(), hand, hand + 3);
                }
            }
        }
    }
    if (partMinY <= partMaxY)
    {
        GunPart& part = g_gunParts[key];
        part.minY = partMinY;
        part.maxY = partMaxY;
        part.seen = g_frameNo;
    }

    // Slide (logged only; what is drawn open is chosen by height, see IsSlidePart):
    // how the part sits against the gun's biggest part.
    if (call.numVertices >= g_gunRefVerts || g_frameNo - g_gunRefFrame > 30 || key == g_gunRefKey)
    {
        if (key != g_gunRefKey)
            g_gunRefSince = g_frameNo;   // a new frame part: wait until it has settled
        g_gunRefKey   = key;
        g_gunRefVerts = call.numVertices;
        g_gunRefFrame = g_frameNo;
        std::memcpy(g_gunRefRaw, raw, sizeof(g_gunRefRaw));
    }
    else if (g_frameNo - g_gunRefFrame <= 1 && g_frameNo - g_gunRefSince > 10)
    {
        const float* c = info.centroid[s];
        float d[3];
        for (int i = 0; i < 3; ++i)
            d[i] = (raw[i * 4] - g_gunRefRaw[i * 4]) * c[0] + (raw[i * 4 + 1] - g_gunRefRaw[i * 4 + 1]) * c[1] +
                   (raw[i * 4 + 2] - g_gunRefRaw[i * 4 + 2]) * c[2] + (raw[i * 4 + 3] - g_gunRefRaw[i * 4 + 3]);
        // game world -> world at the controller (MoveBone's rotation) -> hand frame
        float w[3], h[3];
        RotateVec(d, g.handXform[1], w);
        RotateVec(w, handFromWorld, h);
        GunPart& part = g_gunParts[key];
        if (h[2] > part.zRest)
        {
            part.zRest = h[2];
            std::memcpy(part.atRest, h, sizeof(h));
        }
        if (h[2] < part.zBack)
        {
            part.zBack = h[2];
            std::memcpy(part.atBack, h, sizeof(h));
        }
        const float travel = part.zRest - part.zBack;
        if (travel > g_slideTravelMax)
            g_slideTravelMax = travel;
        const bool slide = travel >= 1.5f && travel >= 0.6f * g_slideTravelMax;
        if (slide && (!part.slide || part.fromCache))
        {
            float dir[3] = { part.atBack[0] - part.atRest[0], part.atBack[1] - part.atRest[1], part.atBack[2] - part.atRest[2] };
            const float l = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
            if (l > 1e-3f)
                for (int k = 0; k < 3; ++k)
                    part.dir[k] = dir[k] / l;
            part.slide     = true;
            part.fromCache = false;
            VR_LOG_INFO("Gun: slide found: the part with %u vertices / %u triangles moves %.1f cm (direction %.2f %.2f %.2f).",
                        call.numVertices, call.primitiveCount, travel, part.dir[0], part.dir[1], part.dir[2]);
            SaveGunCache();
        }
    }

    // Draw it open: only the parts in the top of the gun (the slide). The parts the
    // fire animation seemed to move were relative to the gun's biggest part, which
    // can be the slide itself -- then they were the frame and grip, and those slid
    // back instead. The grip and frame stay put now.
    auto found = g_gunParts.find(key);
    if (found == g_gunParts.end() || !IsSlidePart(found->second, call.numVertices, call.primitiveCount) ||
        g_slideBackCm < 0.05f)
        return false;
    // Every slide part moves the same way (straight back along the barrel), so the
    // slide stays in one piece.
    const float boreBack[3] = { 0.0f, 0.0f, -1.0f };
    float back[3];
    RotateVec(g_gunGeoFrame ? g_gunGeo.slideBack : boreBack, handToWorld, back);
    for (int i = 0; i < 3; ++i)
        moved[i * 4 + 3] += g_slideBackCm * back[i];
    ++g_slideDraws;
    return true;
}

// Both retail bind poses have X and Z opposite the right controller.
D3DMATRIX SupportBody(const float relative[12])
{
    D3DMATRIX frame{};
    frame._44=1;
    for(int i=0;i<3;++i) {
        frame.m[3][i]=relative[4*i+3];
        for(int j=0;j<3;++j) frame.m[j][i]=relative[4*i+j]*(j==1 ? 1.f : -1.f);
    }
    return frame;
}

void NoteBbgBody(const float moved[12])
{
    if (!g.handValid[1] || g_melee.Visible()) return;
    const Mat4 right=Mul(g.localFromHand[1],InverseRigid(g.frameRender));
    float relative[12];
    MoveBone(moved,relative,InverseRigid(right));
    for (float value:relative) if (!std::isfinite(value)) return;
    if (!LooksRigid(relative)) return;
    const auto body=FromD3D(SupportBody(relative));
    if (Length3(body.m[3])>65.f) return; // holstered or still entering the hand
    const auto contact=Mul(PitchUp(bbg::pitch),Translation(bbg::rail[0],bbg::rail[1],bbg::rail[2]));
    const auto fore=Mul(PitchUp(bbg::pitch),Translation(bbg::frontRail[0],bbg::frontRail[1],bbg::frontRail[2]));
    const uintptr_t weapon=gamestate::CurrentWeapon();
    if (g_bbgRail.item!=weapon) g_bbgRail.useFront=false;
    g_bbgRail.mount=Mul(contact,body);
    g_bbgRail.front=Mul(fore,body);
    g_bbgRail.item=weapon;
    g_bbgRail.frame=g_frameNo;
    static bool logged=false;
    if (!logged) VR_LOG_INFO("BBG: left grip follows the lower rail %.1f cm ahead of the firing grip.",bbg::rail[2]);
    logged=true;
}

// v0.1.148 (user: the shotgun's grip flashes constantly). The pump has its own
// bone and is put back on the body, but the body was wherever it was LAST drawn:
// a pump pass before it used the previous frame's body, a pass after it this
// frame's, so they disagreed whenever the rig swayed. One body per frame now,
// fixed by the first part drawn. At rest the pump's bone IS the body's.
struct ShotgunBody
{
    unsigned bodyFrame=0, pumpFrame=0, usedFrame=0;
    Mat4 body{}, pump{};
    float worst=0;      // the largest gap the old alignment would have shown (logged once)

    static float Gap(const Mat4& a,const Mat4& b)
    {
        // The bones' origins and the pump's middle, 48 cm ahead.
        const float handle[]={0.f,3.56f,47.85f};
        float p[3],q[3],d=0,e=0;
        TransformPoint(handle,a,p);
        TransformPoint(handle,b,q);
        for (int i=0;i<3;++i) {
            d=(std::max)(d,std::fabs(p[i]-q[i]));
            e=(std::max)(e,std::fabs(a.m[3][i]-b.m[3][i]));
        }
        return (std::max)(d,e);
    }
    void Use(const Mat4& frame)
    {
        if (usedFrame==g_frameNo) return;   // every pass of this frame shares one body
        usedFrame=g_frameNo;
        D3DMATRIX out;
        ToD3D(frame,&out);
        shotgun::NoteFrame(out);
    }
    void Body(const float relative[12])
    {
        body=FromD3D(SupportBody(relative));
        bodyFrame=g_frameNo;
        Use(body);
    }
    void Pump(const float relative[12])
    {
        const Mat4 now=FromD3D(SupportBody(relative));
        const bool known=bodyFrame && g_frameNo-bodyFrame<=1;
        // While the game's own pump clip slides it, only the last body is known.
        const bool sliding=known && bodyFrame==pumpFrame && Gap(pump,body)>.05f;
        if (usedFrame!=g_frameNo && !sliding) {
            if (known) {
                const float gap=Gap(now,body);
                if (gap<5.f && gap>worst) {
                    static bool logged=false;
                    worst=gap;
                    if (!logged && worst>.01f) {
                        logged=true;
                        VR_LOG_INFO("Shotgun: the pump is drawn before the body and now follows it in the same frame "
                                    "(it was %.2f cm behind).",worst);
                    }
                }
            }
            Use(now);
        }
        pump=now;
        pumpFrame=g_frameNo;
    }
} g_shotgunBody;
bool MoveShotgunPart(const DrawInfo& info, int slot, float moved[12])
{
    const auto part = info.shotgunDraw;
    using Part=shotgun::Part;
    if (!shotgun::Active() || part==Part::Other || part==Part::Body || part==Part::Chamber)
        return false;
    const Mat4 handToWorld=Mul(g.localFromHand[1],InverseRigid(g.frameRender));
    const Mat4 handFromWorld=InverseRigid(handToWorld);
    float relative[12];
    MoveBone(moved,relative,handFromWorld);
    // X and Z in WPN_SHT_BINDPOSE are opposite the right controller.
    // Work from the rigid body on every draw, including equip and recoil.
    if (part==Part::Root) {
        g_shotgunBody.Body(relative);
        return false;
    }
    if (part==Part::Pump) g_shotgunBody.Pump(relative);
    // Only the left (negative bind X) panel opens. Both halves of its
    // display list receive the same slide, with extra lift for the latch.
    if ((part==Part::Latch || part==Part::Door) && info.centroid[slot][0]>0.f) return false;
    const float pivot[]={0.f,3.56f,-47.85f};
    float hand[3],world[3],shift[3];
    BonePoint(relative,part==Part::Pump ? pivot : info.centroid[slot],hand);
    shotgun::PartShift(part,hand,shift);
    if (Length3(shift)<.001f) return false;
    RotateVec(shift,handToWorld,world);
    for (int i=0;i<3;++i) moved[4*i+3]+=world[i];
    return true;
}

bool NoteRifleBone(const DrawCall& call, const DrawInfo& info, int s, float* moved, bool sniper)
{
    if (!g.handValid[1] || info.refs[s] == 0) return false;
    const bool sniperPart=info.lensRig || info.rifleDraw==RifleDraw::SniperMagazine || info.rifleDraw==RifleDraw::SniperBolt;
    const bool smpPart=info.rifleDraw>=RifleDraw::Single && info.rifleDraw<=RifleDraw::SingleBolt;
    if (!(sniper ? sniperPart : smpPart)) return false;
    const Mat4 handToWorld   = Mul(g.localFromHand[1], InverseRigid(g.frameRender));
    const Mat4 handFromWorld = InverseRigid(handToWorld);
    rifle::Unit unit;
    unit.part = (call.numVertices << 16) ^ call.primitiveCount;
    unit.slot = s;
    unit.refs = info.refs[s];
    if (info.lensRig || (call.numVertices==1194 && call.primitiveCount==1206 && unit.refs==3618)) {
        float relative[12];
        MoveBone(moved,relative,handFromWorld);
        rifle::NoteSupportFrame(SupportBody(relative));
        if (sniper) return false; // the lens and housing never receive a part delta
        if (s==0 && info.rifleDraw==RifleDraw::Single) {
            g.smpLensInHand=FromD3D(scope::SmpFromBone(relative));
            g.smpLensItem=gamestate::CurrentWeapon();
            g.smpLensFrame=g_frameNo;
            static bool logged=false;
            if (!logged) VR_LOG_INFO("Scope: tracked the SMG optic on the held receiver.");
            logged=true;
        }
    }
    switch (info.rifleDraw) {
    case RifleDraw::SniperMagazine: case RifleDraw::SingleMagazine: unit.role=rifle::PartRole::Magazine; break;
    case RifleDraw::SniperBolt: case RifleDraw::SingleBolt: unit.role=rifle::PartRole::Lever; break;
    default: unit.role=rifle::PartRole::Body; break;
    }
    // Sniper interactions use the same live rigid frame as the glass. Keep
    // the compact clip's true dimensions even when the equip pose is tilted.
    for (int k=0;k<3;++k) {
        unit.min[k]=sniper ? (k==1 ? info.boxMin[s][k] : -info.boxMax[s][k]) : 1e9f;
        unit.max[k]=sniper ? (k==1 ? info.boxMax[s][k] : -info.boxMin[s][k]) : -1e9f;
    }
    for (int corner = 0; !sniper && corner < 8; ++corner)
    {
        const float b[3] = { (corner & 1) ? info.boxMax[s][0] : info.boxMin[s][0],
                             (corner & 2) ? info.boxMax[s][1] : info.boxMin[s][1],
                             (corner & 4) ? info.boxMax[s][2] : info.boxMin[s][2] };
        float world[3], hand[3];
        for (int i = 0; i < 3; ++i)
            world[i] = moved[i * 4 + 0] * b[0] + moved[i * 4 + 1] * b[1] + moved[i * 4 + 2] * b[2] + moved[i * 4 + 3];
        TransformPoint(world, handFromWorld, hand);
        for (int k = 0; k < 3; ++k)
        {
            unit.min[k] = std::fmin(unit.min[k], hand[k]);
            unit.max[k] = std::fmax(unit.max[k], hand[k]);
        }
    }
    rifle::NoteUnit(unit);
    D3DMATRIX delta;
    if (!rifle::UnitTransform(unit.part, s, delta))
        return false;
    const Mat4 change = Mul(Mul(handFromWorld, FromD3D(delta)), handToWorld);
    float out[12];
    MoveBone(moved, out, change);
    std::memcpy(moved, out, sizeof(out));
    return true;
}

} // namespace

bool GetGunGeometry(GunGeometry& out)
{
    if (!g_gunGeoFrame || g_gunGeoItem!=gamestate::CurrentWeapon() ||
        (g_frameNo - g_gunGeoFrame > 10 && !reload::PinchingSlide()))
        return false;
    out = g_gunGeo;
    return true;
}

void SetSlideBack(float centimetres)
{
    g_slideBackCm = centimetres > 0.0f ? centimetres : 0.0f;
}

bool SlideKnown()
{
    for (const auto& [key, part] : g_gunParts)
        if (part.logged == 1)
            return true;
    return g_gunGeoFrame != 0;   // chosen by height: known once the gun has been measured
}

// ---- Pistol avatar template ---------------------------------------------------
// The avatar's look with the pistol is the template for every state without a gun
// (before the first pickup, and with the scanner): each bone of the responder glove
// draws (844 / 654 vertices) gets the pose it had, relative to its controller, while
// the Desert Eagle was held (one hand, not reloading). Recorded once the pistol has
// been out kTemplateFrom ms, kept in vr_mod_pistol_hands.ini for the next start.
struct TemplateBone
{
    unsigned vertices = 0, triangles = 0;
    int      hand = 1;
    float    centre[3] = {};
    float    rel[12]   = {};   // the bone as uploaded (a folded sleeve bone stays folded)
    float    pose[12]  = {};   // the same bone unfolded (finds the glove wrists)
    float    carry[12] = {};   // optional right finger pose, never serialized
    bool     hasCarry = false;
};
std::vector<TemplateBone> g_template;
bool g_carryDirty=true, g_carryReady=false;
bool     g_templateLoaded = false, g_templateSaved = false;
DWORD    g_pistolSince = 0;
unsigned g_templateDrawn = 0;   // frame a glove draw last used the template
unsigned long g_templateBones = 0, g_templateDraws = 0, g_templateMisses = 0;
bool g_templateMissLogged = false;
constexpr DWORD kTemplateFrom = 1500, kTemplateUntil = 2200;

// Every draw of the responder arms (not only the two glove meshes, 844 / 654 verts: user test
// Dec 8, glove textures were missing after decontamination - their pieces are in other draws,
// which were hidden). Each draw is told apart by its vertex and triangle counts and bone.
bool IsGloveDraw(const DrawCall& call)
{
    (void)call;
    return gamestate::ResponderGlovesSelected();
}

// The draws hidden with no gun because the template doesn't know them (logged once each).
void NoteTemplateGap(const DrawCall& call, bool twoArmed)
{
    static std::set<unsigned long long> seen;
    const unsigned long long key = (static_cast<unsigned long long>(call.numVertices) << 32) | call.primitiveCount;
    if (seen.size() >= 12 || !seen.insert(key).second)
        return;
    VR_LOG_INFO("Hands: a first-person draw (%u verts, %u tris, %s) is hidden with no gun: not in the pistol template.",
                call.numVertices, call.primitiveCount, twoArmed ? "arms rig" : "not the arms rig");
}

// Right after the gun is put away (scanner, none): a first-person mesh the game has not drawn
// before is hidden until it is proven to follow the camera (user test Dec 8: the first time
// the scanner came out, the game's own bent left arm showed in its own pose for a moment).
DWORD g_gunAwaySince = 0;
bool  g_gunWasHeld   = false;
unsigned long g_unprovenHidden = 0;
bool HideUnproven()
{
    if (!gamestate::Valid() || g.cinema)
        return false;
    const bool gun = !wheel::Unarmed() && gamestate::HoldsGun();
    if (gun || g_gunWasHeld != gun)
        g_gunAwaySince = gun ? 0 : GetTickCount();
    g_gunWasHeld = gun;
    return !gun && g_gunAwaySince && GetTickCount() - g_gunAwaySince < 4000;
}

std::wstring TemplatePath()
{
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s = path;
    const size_t slash = s.find_last_of(L"\\/");
    return (slash == std::wstring::npos ? std::wstring(L".") : s.substr(0, slash)) + L"\\vr_mod_pistol_hands.ini";
}

void LoadTemplate()
{
    if (g_templateLoaded)
        return;
    g_templateLoaded = true;
    FILE* f = nullptr;
    if (_wfopen_s(&f, TemplatePath().c_str(), L"r") != 0 || !f)
        return;
    char line[512];
    while (fgets(line, sizeof(line), f))
    {
        TemplateBone b;
        float* m = b.rel;
        float* q = b.pose;
        if (sscanf_s(line, "Bone2=%u %u %d %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f",
                     &b.vertices, &b.triangles, &b.hand, &b.centre[0], &b.centre[1], &b.centre[2],
                     &m[0], &m[1], &m[2], &m[3], &m[4], &m[5], &m[6], &m[7], &m[8], &m[9], &m[10], &m[11],
                     &q[0], &q[1], &q[2], &q[3], &q[4], &q[5], &q[6], &q[7], &q[8], &q[9], &q[10], &q[11]) == 30 &&
            (b.hand == 0 || b.hand == 1))
            g_template.push_back(b);
    }
    fclose(f);
    VR_LOG_INFO("Hands: pistol avatar template loaded (%u glove bones) for the hands without a gun.",
                static_cast<unsigned>(g_template.size()));
}

// An interrupted pistol capture can leave a whole hand far from the raw
// controller. The saved 67-bone pose had heels at 47 and 38 cm. Apply ONE
// translation per hand, including folded cuff points and the patch draws.
// Never clamp individual fingers or disturb a correctly placed pose.
bool g_checkWristOffsets = true;
void CheckTemplateWrists()
{
    if (!g_checkWristOffsets) return;
    g_checkWristOffsets = false;
    for (const auto& heel : g_template)
    {
        if (heel.vertices != 844 || std::fabs(std::fabs(heel.centre[0])-29.214f) >= .5f ||
            std::fabs(heel.centre[1]-.81f) >= .5f || std::fabs(heel.centre[2]+61.339f) >= .5f)
            continue;
        float old[3], target[3];
        BonePoint(heel.pose, heel.centre, old);
        const float distance = Length3(old);
        if (!std::isfinite(distance) || distance <= 30.f) continue;
        hazmat::RestingWrist(heel.hand,target);
        for (auto& b : g_template)
            if (b.hand == heel.hand)
                for (int i=0; i<3; ++i)
                {
                    b.rel[4*i+3] += target[i]-old[i];
                    b.pose[4*i+3] += target[i]-old[i];
                }
        g_carryDirty = true;
        static bool logged[2]{};
        if (!logged[heel.hand])
            VR_LOG_INFO("Hands: restored %s glove from %.1f cm away to its calibrated wrist.",
                        heel.hand ? "right" : "left",distance);
        logged[heel.hand] = true;
    }
}

void SaveTemplate()
{
    CheckTemplateWrists();
    FILE* f = nullptr;
    if (_wfopen_s(&f, TemplatePath().c_str(), L"w") != 0 || !f)
        return;
    fprintf(f, "; Written by the VR mod: the responder gloves' pose relative to each controller while the\n"
               "; pistol is held, used for the hands without a gun. Delete it to record it again.\n");
    for (const TemplateBone& b : g_template)
    {
        fprintf(f, "Bone2=%u %u %d %.3f %.3f %.3f", b.vertices, b.triangles, b.hand, b.centre[0], b.centre[1], b.centre[2]);
        for (float v : b.rel)
            fprintf(f, " %.6f", v);
        for (float v : b.pose)
            fprintf(f, " %.6f", v);
        fprintf(f, "\n");
    }
    fclose(f);
    VR_LOG_INFO("Hands: pistol avatar template recorded (%u glove bones, vr_mod_pistol_hands.ini).",
                static_cast<unsigned>(g_template.size()));
}

TemplateBone* FindTemplate(const DrawCall& call, const float centre[3])
{
    for (TemplateBone& b : g_template)
        if (b.vertices == call.numVertices && b.triangles == call.primitiveCount &&
            std::fabs(b.centre[0] - centre[0]) < 0.5f && std::fabs(b.centre[1] - centre[1]) < 0.5f &&
            std::fabs(b.centre[2] - centre[2]) < 0.5f)
            return &b;
    return nullptr;
}

// The controller's world pose the template is relative to (before the grip pullback).
Mat4 TemplateHandWorld(int hand)
{
    const int h = hand == 0 && g.handValid[0] ? 0 : 1;
    return Mul(g.localFromHandRaw[h], InverseRigid(g.frameRender));
}

constexpr float kPalmBind[2][3]={{-28.515f,1.29f,-68.195f},{26.738f,.89f,-67.341f}};

std::wstring IdlePath(const wchar_t* name)
{
    std::wstring s = TemplatePath();
    return s.substr(0, s.find_last_of(L"\\/") + 1) + name;
}
std::wstring ShotgunIdlePath() { return IdlePath(L"vr_mod_shotgun_hands.ini"); }
std::wstring PairIdlePath() { return IdlePath(L"vr_mod_dual_shotgun_hands.ini"); }

std::string ShotgunIdleKey(const DrawCall& call, const DrawInfo& info)
{
    float sum[3] = {};
    for (int s = 0; s < State::kBoneSlots; ++s)
        if (info.mask & (1u << s))
            for (int k = 0; k < 3; ++k) sum[k] += info.centroid[s][k];
    char key[128];
    sprintf_s(key, "%u %u %u %.1f %.1f %.1f", call.numVertices, call.primitiveCount, info.mask, sum[0], sum[1], sum[2]);
    return key;
}

void LoadIdle(const std::wstring& path, std::map<std::string, FrozenPose>& idle, const char* gun)
{
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"r") != 0 || !f) return;
    char line[512];
    std::map<std::string, FrozenPose> read;
    while (fgets(line, sizeof(line), f))
    {
        char key[128];
        int s = -1;
        float b[12];
        if (sscanf_s(line, "Pose=%127[^|]|%d %f %f %f %f %f %f %f %f %f %f %f %f", key, static_cast<unsigned>(sizeof key), &s,
                     &b[0], &b[1], &b[2], &b[3], &b[4], &b[5], &b[6], &b[7], &b[8], &b[9], &b[10], &b[11]) != 14 ||
            s < 0 || s >= State::kBoneSlots) continue;
        bool sane = LooksRigid(b);
        for (int k = 3; k < 12; k += 4) sane = sane && std::fabs(b[k]) < 400.f;
        if (!sane) continue;
        auto& pose = read[key];
        std::memcpy(pose.rel[s], b, sizeof b);
        pose.mask |= 1u << s;
    }
    fclose(f);
    idle.swap(read);
    if (!idle.empty())
        VR_LOG_INFO("%s: %u resting pose(s) remembered from %ls.", gun, static_cast<unsigned>(idle.size()),
                    path.c_str() + path.find_last_of(L"\\/") + 1);
}

void SaveIdle(const std::wstring& path, const std::map<std::string, FrozenPose>& idle, const char* gun)
{
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"w") != 0 || !f) return;
    fprintf(f, "; Written by the VR mod: how the game holds the shotgun at rest, used while it is drawn.\n"
               "; Delete it to record it again.\n");
    for (const auto& [key, pose] : idle)
        for (int s = 0; s < State::kBoneSlots; ++s)
            if (pose.mask & (1u << s))
            {
                fprintf(f, "Pose=%s|%d", key.c_str(), s);
                for (float v : pose.rel[s]) fprintf(f, " %.6f", v);
                fprintf(f, "\n");
            }
    fclose(f);
    VR_LOG_INFO("%s: %u resting pose(s) saved to %ls.", gun, static_cast<unsigned>(idle.size()),
                path.c_str() + path.find_last_of(L"\\/") + 1);
}

void LoadShotgunIdle()
{
    if (g_shotgunIdleLoaded) return;
    g_shotgunIdleLoaded = true;
    LoadIdle(ShotgunIdlePath(), g_shotgunIdle, "Shotgun");
}
void SaveShotgunIdle()
{
    g_shotgunIdleSaved = true;
    SaveIdle(ShotgunIdlePath(), g_shotgunIdle, "Shotgun");
}

// v0.1.137: the same for the pair. Both use the same glove meshes, held differently,
// so the pair has its own file.
// The two guns can be the same mesh in the same bind space: the side is in the key.
std::string PairIdleKey(const DrawCall& call, const DrawInfo& info)
{
    return ShotgunIdleKey(call, info) + " " + std::to_string(static_cast<int>(info.shotgunDraw));
}
void LoadPairIdle()
{
    if (g_pairIdleLoaded) return;
    g_pairIdleLoaded = true;
    LoadIdle(PairIdlePath(), g_pairIdle, "Dual shotguns");
}
void SavePairIdle()
{
    g_pairIdleSaved = true;
    SaveIdle(PairIdlePath(), g_pairIdle, "Dual shotguns");
}

// The single shotgun coming out: the game's switch clip (animation state 0), any
// moment before it while the weapon has only just changed, and the quarter second in
// which the game still blends out of it.
struct ShotgunDrawClip
{
    ULONGLONG seen = 0, changed = 0, clip = 0, still = 0;
    bool Holding(int anim, ULONGLONG now)
    {
        if (!seen || now - seen > 200) { changed = now; clip = 0; }
        seen = now;
        if (anim == 0 || (anim == 1 && now - changed < 600)) clip = now;
        const bool holding = clip && now - clip < 250 && anim >= 0 && anim <= 3;
        if (holding || anim != 2) still = 0;
        else if (!still) still = now;
        return holding;
    }
    bool Settled(ULONGLONG now, unsigned ms) const { return still && now - still >= ms; }
};
ShotgunDrawClip g_shotgunClip, g_pairClip;

// v0.1.133 (user: equipping the shotgun, the left hand stabs forward, then returns to
// normal): the free left glove is drawn through the switch clip, but g.anchorLeft went on
// following the hidden clip (log: (6.6, -22, 53) cm instead of (-13, -20, 69)). The glove
// is placed relative to it, so once the hold ended it lunged until the anchor had eased
// back. Through the hold the anchor follows the resting pose instead. With no resting
// pose known yet, it goes straight to the first real one afterwards.
void NoteHeldLeft(const float* held, const float centroid[3])
{
    if (!held) { g_anchorSnap = true; return; }
    float at[3];
    BonePoint(held, centroid, at);
    if (!g.leftFrontValid || at[2] > g.leftFront[2])
    {
        std::memcpy(g.leftFront, at, sizeof(g.leftFront));
        g.leftFrontValid = true;
    }
}

// A 3x4 bone (as uploaded) as a row-vector Mat4.
Mat4 BoneMat(const float* bone)
{
    Mat4 m = Identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
            m.m[j][i] = bone[4 * i + j];
    return m;
}

// v0.1.52: native world -> world that puts the native left palm (as the
// scanner animation holds it) onto the tracked left glove's palm, so the
// scanner rides the left forearm. False without a recent palm or template.
bool ScannerPartTransform(const void* key, const Mat4* cam, Mat4& out);
bool ScannerArmTransform(Mat4& out)
{
    // v0.1.53: the v0.1.52 palm anchor is gone (user, Dec 19: "completely
    // broke the scanner"; the native left palm sits ~62 cm left and behind
    // the camera, it never holds the device).
    // v0.1.54: anchor to the left controller itself. Each time the scanner is
    // equipped it stays where it is now (headset frame) until it has been
    // out 1.5 s with the left controller within 35 cm of it; that moment's
    // controller pose relative to the head becomes the fixed offset, and
    // from then on the device rides the controller (the forearm).
    // v0.1.55 (user: it appeared at the hand, then slid ~25 cm left). The
    // raise clip was still moving the device at 1.5 s. Anchor only once the
    // body bone has stopped moving, and anchor the body itself: its pose is
    // fixed in the controller's frame, so the game's motion of the whole
    // device can't carry it off the arm (only its moving parts animate).
    // v0.1.57 (user: the whole scanner rotated while scanning, only the scan
    // camera should). Each device part is locked on its own: at the anchor
    // moment every part's pose is stored in the controller frame. Parts that
    // keep moving together (the body) are held exactly; a part that moves
    // relative to them (the scan camera) keeps only that relative motion.
    // Before the anchor the device is hidden; then it ejects from the
    // forearm, sliding out and growing to full size over 0.4 s.
    return ScannerPartTransform(nullptr, nullptr, out);
}

namespace {
struct ScanPart { const void* key; unsigned verts; Mat4 cam; };
std::vector<ScanPart> g_scanParts[2];          // [0] this frame, [1] last frame
unsigned g_scanPartsFrame = 0;
std::unordered_map<const void*, Mat4> g_scanSettle; // part pose in the controller frame
bool g_scanCal = false;
DWORD g_scanCalAt = 0, g_scanLastCall = 0, g_scanShownAt = 0;
float g_scanCentre[3] = {};                    // largest part's centre, controller frame
// Per-frame cache of the common (body) lock.
unsigned g_scanLockFrame = ~0u;
Mat4 g_scanBodyLock{};
std::set<const void*> g_scanInliers;
bool g_leftFrozen = false, g_leftFrozenValid = false;
Mat4 g_leftFrozenPose{};

void ReleaseScannerArm()
{
    if (!g.scanArmPlayer) return;
    g.scanArmPlayer = 0;
    // A quick redraw can beat the normal 500 ms calibration timeout. Start
    // the next boot without the previous device lock, even if the sleeve draws first.
    g_scanCal = false;
    g_scanLastCall = 0;
    g_scanParts[0].clear();
    g_scanParts[1].clear();
}
}

void NoteScannerPart(const void* key, unsigned verts, const Mat4& cam)
{
    if (g_scanPartsFrame != g_frameNo) {
        g_scanPartsFrame = g_frameNo;
        g_scanParts[1].swap(g_scanParts[0]);
        g_scanParts[0].clear();
    }
    for (auto& p : g_scanParts[0]) if (p.key == key) { p.cam = cam; return; }
    g_scanParts[0].push_back({key, verts, cam});
}

bool ScannerAnchored() { return g_scanCal; }

namespace {
Mat4 LeftControllerWorld() { return Mul(g.localFromHandRaw[0], InverseRigid(g.frameRender)); }

bool HeadToWorld(Mat4& headToWorld)
{
    float head[3], axes[3][3];
    if (!GetHeadWorld(head, axes)) return false;
    headToWorld = Identity();
    for (int j = 0; j < 3; ++j) {
        headToWorld.m[3][j] = head[j];
        for (int i = 0; i < 3; ++i) headToWorld.m[i][j] = axes[i][j];
    }
    return true;
}

// The 40% enlargement about the device centre (controller frame).
Mat4 ScanGrow()
{
    Mat4 s = Identity();
    s.m[0][0] = s.m[1][1] = s.m[2][2] = kScannerScale;
    const float* c = g_scanCentre;
    return Mul(Mul(Translation(-c[0], -c[1], -c[2]), s), Translation(c[0], c[1], c[2]));
}

// v0.1.59 (user: the eject should match the original game: hidden in the
// forearm plate, then popping out). The game's own boot-up clip does that,
// relative to the arm. So during the boot every part is placed by the
// native LEFT PALM's lock: the palm's pose on the controller, learned once
// (first equip, saved to vr_scanner_anchor.txt), so the clip plays as in the
// original, on the frozen forearm. When the clip settles, the per-part body
// lock (v0.1.57) takes over from that same pose, without a jump.
Mat4 g_palmCam{};            // native left palm, game camera space (latest)
DWORD g_palmSeen = 0;
Mat4 g_palmSettle{};         // the palm in the controller frame
bool g_palmKnown = false, g_palmLoaded = false;

std::wstring ScanAnchorPath()
{
    wchar_t exe[MAX_PATH] = {};
    const DWORD len = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring path(exe, len);
    const size_t slash = path.find_last_of(L"\\/");
    return (slash == std::wstring::npos ? std::wstring() : path.substr(0, slash + 1)) + L"vr_scanner_anchor.txt";
}

void LoadScanAnchor()
{
    if (g_palmLoaded) return;
    g_palmLoaded = true;
    FILE* f = _wfopen(ScanAnchorPath().c_str(), L"r");
    if (!f) return;
    float v[19];
    int n = 0;
    while (n < 19 && std::fscanf(f, "%f", &v[n]) == 1) ++n;
    std::fclose(f);
    if (n != 19) return;
    for (int i = 0; i < 16; ++i) g_palmSettle.m[i / 4][i % 4] = v[i];
    for (int k = 0; k < 3; ++k) g_scanCentre[k] = v[16 + k];
    g_palmKnown = true;
    VR_LOG_INFO("Scanner: forearm anchor loaded; the game's boot-up clip plays on the arm.");
}

void SaveScanAnchor()
{
    FILE* f = _wfopen(ScanAnchorPath().c_str(), L"w");
    if (!f) { VR_LOG_WARN("Scanner: could not save vr_scanner_anchor.txt."); return; }
    for (int i = 0; i < 16; ++i) std::fprintf(f, "%.6f%c", g_palmSettle.m[i / 4][i % 4], i % 4 == 3 ? '\n' : ' ');
    std::fprintf(f, "%.6f %.6f %.6f\n", g_scanCentre[0], g_scanCentre[1], g_scanCentre[2]);
    std::fclose(f);
}

// v0.1.58 (user: the frozen arm sat too far left). The anchored arm and
// scanner shift 10 cm toward the player's right (level, from the head).
constexpr float kScanShiftRight = 10.f;
void ScanRightShift(const float axes[3][3], float out[3])
{
    float r[3] = {-axes[0][0], 0.f, -axes[0][2]};   // head +X is left
    const float n = std::sqrt(r[0]*r[0] + r[2]*r[2]);
    if (n < .1f) { out[0] = out[1] = out[2] = 0.f; return; }
    for (int k = 0; k < 3; ++k) out[k] = r[k] / n * kScanShiftRight;
}

// Option B. The device, including its animated covers and laser origin,
// shares the rim's displacement. Leave the glove and wrist where they are.
void ShiftScannerMount(Mat4& transform)
{
    if (GetConfig().body!=BodyMode::HazmatResponder || !GetConfig().scannerOnArm) return;
    float shift[3];
    hazmat::ScannerMountOffset(shift);
    for (int k=0;k<3;++k) transform.m[3][k] += shift[k];
}

constexpr float kScanOutFromBody = 10.f;
// v0.1.70 (user: the left shoulder feels too high): 4 more cm down.
constexpr float kScanArmLeft = 5.f, kScanArmDown = 10.f;   // v0.1.71: 2 cm lower
Mat4 OriginalAnchor(bool device)
{
    if (!g.active || !g.posesValid || (!g.haveFrameCamera && !g.haveLastBase)) return Identity();
    // Keep the approved placement at equip. Sample the eye midpoint and
    // orientation once, before the first sleeve, device or beam draw. The
    // rendered base carries walking and stick turns without physical head
    // motion. GetScannerTransform still uses the live gaze for targeting.
    if (!g.scanArmPlayer) {
        g.scanArmLocal = InverseRigid(g.eyes[0].eyeFromCamera);
        for (int i=0; i<3; ++i)
            g.scanArmLocal.m[3][i] = .5f*(g.eyes[0].offsetCm[i]+g.eyes[1].offsetCm[i]);
        g.scanArmPlayer = gamestate::CurrentPlayer();
        g.scanArmLife = gamestate::Respawns();
        static bool logged = false;
        if (!logged) VR_LOG_INFO("Scanner: option B arm stays with the player after equip. Head movement controls scan aim.");
        logged = true;
    }
    const Mat4& base = g.haveFrameCamera ? g.frameRender : g.lastBase;
    Mat4 armToWorld = Mul(g.scanArmLocal,InverseRigid(base));
    float axes[3][3], shift[3];
    RotationOf(armToWorld,axes);
    ScanRightShift(axes, shift);
    if (device) ShiftScannerMount(armToWorld);
    // v0.1.64 (user: the arm 10 cm further out from the body): level forward.
    float ahead[3] = {axes[2][0], 0.f, axes[2][2]};
    const float n = std::sqrt(ahead[0]*ahead[0] + ahead[2]*ahead[2]);
    if (n > .1f)
        for (int k = 0; k < 3; ++k) shift[k] += ahead[k] / n * kScanOutFromBody;
    // v0.1.67 (user: the arm 5 cm to the left and a bit lower): level left, world down.
    float left[3] = {axes[0][0], 0.f, axes[0][2]};
    const float nl = std::sqrt(left[0]*left[0] + left[2]*left[2]);
    if (nl > .1f)
        for (int k = 0; k < 3; ++k) shift[k] += left[k] / nl * kScanArmLeft;
    shift[1] -= kScanArmDown;
    return Mul(armToWorld, Translation(shift[0], shift[1], shift[2]));
}

// L = inverse(native part pose) * settle: maps native world to the controller frame.
Mat4 PartLock(const Mat4& cam, const Mat4& settle)
{
    return Mul(InverseRigid(Mul(cam, InverseRigid(g.frameCamera))), settle);
}

// The boot-time lock from the native left palm (native world -> controller frame).
bool PalmLock(Mat4& out)
{
    if (!g_palmKnown || GetTickCount() - g_palmSeen > 300) return false;
    out = PartLock(g_palmCam, g_palmSettle);
    return true;
}

void UpdateBodyLock()
{
    if (g_scanLockFrame == g_frameNo) return;
    g_scanLockFrame = g_frameNo;
    g_scanInliers.clear();
    const auto& parts = g_scanParts[1].empty() ? g_scanParts[0] : g_scanParts[1];
    std::vector<const ScanPart*> known;
    std::vector<Mat4> locks;
    for (const auto& p : parts) {
        auto it = g_scanSettle.find(p.key);
        if (it == g_scanSettle.end()) continue;
        known.push_back(&p);
        locks.push_back(PartLock(p.cam, it->second));
    }
    if (known.empty()) return;
    // v0.1.59: a part seen only once its own pose is in the settle map.
    // Medoid: the lock that moves the other parts' centres the least.
    auto centre = [](const ScanPart* p, float out[3]) {
        const Mat4 n = Mul(p->cam, InverseRigid(g.frameCamera));
        out[0] = n.m[3][0]; out[1] = n.m[3][1]; out[2] = n.m[3][2];
    };
    auto gap = [&](size_t i, size_t j, size_t at) {
        float p[3], a[3], b[3];
        centre(known[at], p);
        TransformPoint(p, locks[i], a);
        TransformPoint(p, locks[j], b);
        return std::sqrt((a[0]-b[0])*(a[0]-b[0]) + (a[1]-b[1])*(a[1]-b[1]) + (a[2]-b[2])*(a[2]-b[2]));
    };
    size_t best = 0;
    float bestCost = 1e30f;
    for (size_t i = 0; i < known.size(); ++i) {
        float cost = 0.f;
        for (size_t j = 0; j < known.size(); ++j) if (i != j) cost += known[j]->verts * gap(i, j, j);
        if (cost < bestCost) { bestCost = cost; best = i; }
    }
    g_scanBodyLock = locks[best];
    for (size_t j = 0; j < known.size(); ++j)
        if (j == best || gap(best, j, j) < 1.5f) g_scanInliers.insert(known[j]->key);
}

// Anchor bookkeeping; true once the device is locked to the forearm.
bool ScannerCalibrate(DWORD now)
{
    if (!g_scanLastCall || now - g_scanLastCall > 500) {
        g_scanShownAt = now;
        g_scanCal = false;
        g_scanSettle.clear();
    }
    g_scanLastCall = now;
    if (g_scanCal) return true;
    if (!GetConfig().scannerForearm) {
        // Original style: once the boot clip settles, each part keeps the
        // pose it has in the view now; the body stays still from then on
        // and only the scan camera moves.
        if (g_scanParts[1].empty()) return false;
        const bool still = now - g_scanShownAt >= 800 && now - g_scanStillSince >= 400;
        if (!still && now - g_scanShownAt < 2500) return false;
        for (const auto& p : g_scanParts[1]) g_scanSettle[p.key] = p.cam;   // camera frame
        g_scanCal = true;
        g_scanCalAt = now;
        g_scanLockFrame = ~0u;
        VR_LOG_INFO("Scanner: boot-up clip finished (%u parts); the scanner body is held steady on the arm.",
                    static_cast<unsigned>(g_scanParts[1].size()));
        return true;
    }
    LoadScanAnchor();
    if (!g.handValid[0] || g_scanParts[1].empty()) return false;
    const bool settled = now - g_scanShownAt >= 800 && now - g_scanStillSince >= 400;
    if (!settled && now - g_scanShownAt < 2500) return false;
    Mat4 palmLock;
    if (g_palmKnown && PalmLock(palmLock)) {
        // Hand over from the palm lock: each part as it is placed right now.
        for (const auto& p : g_scanParts[1])
            g_scanSettle[p.key] = Mul(Mul(p.cam, InverseRigid(g.frameCamera)), palmLock);
        g_scanCal = true;
        g_scanCalAt = now;
        g_scanLockFrame = ~0u;
        VR_LOG_INFO("Scanner: boot-up clip finished on the forearm (%u parts); the body is held still now.",
                    static_cast<unsigned>(g_scanParts[1].size()));
        return true;
    }
    if (now - g_palmSeen > 300) return false;   // the first anchor needs the palm too
    Mat4 headToWorld;
    if (!HeadToWorld(headToWorld)) return false;
    float axes[3][3], shift[3];
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) axes[i][j] = headToWorld.m[i][j];
    ScanRightShift(axes, shift);
    const Mat4 shown = Mul(headToWorld, Translation(shift[0], shift[1], shift[2]));
    const Mat4 toController = InverseRigid(LeftControllerWorld());
    unsigned most = 0;
    for (const auto& p : g_scanParts[1]) {
        const Mat4 s = Mul(Mul(p.cam, shown), toController);   // as shown now (shifted right), controller frame
        g_scanSettle[p.key] = s;
        if (p.verts > most) { most = p.verts; for (int k = 0; k < 3; ++k) g_scanCentre[k] = s.m[3][k]; }
    }
    g_palmSettle = Mul(Mul(g_palmCam, shown), toController);
    g_palmKnown = true;
    SaveScanAnchor();
    g_scanCal = true;
    g_scanCalAt = now;
    g_scanLockFrame = ~0u;
    VR_LOG_INFO("Scanner: first forearm anchor learned and saved (%u parts%s); from the next equip the game's "
                "boot-up clip plays on the arm.",
                static_cast<unsigned>(g_scanParts[1].size()), settled ? "" : ", raise still moving after 2.5 s");
    return true;
}
}

void NoteScannerPalm(const Mat4& cam)
{
    g_palmCam = cam;
    g_palmSeen = GetTickCount();
}

// key/cam: the part being drawn now (its own pose this frame), or null for
// the device as a whole (laser nozzle, emitter effect).
bool ScannerPartTransform(const void* key, const Mat4* cam, Mat4& out)
{
    const DWORD now = GetTickCount();
    const bool forearm = GetConfig().scannerForearm;
    if (!ScannerCalibrate(now)) {
        if (!forearm) return false;                       // original: the boot clip as the game plays it
        Mat4 palmLock;                                    // the boot-up clip, on the forearm
        if (!PalmLock(palmLock)) return false;            // hidden (first anchor, or no palm yet)
        out = Mul(Mul(palmLock, ScanGrow()), LeftControllerWorld());
        return true;
    }
    UpdateBodyLock();
    const Mat4 tail = forearm ? Mul(ScanGrow(), LeftControllerWorld()) : OriginalAnchor(true);
    auto it = key ? g_scanSettle.find(key) : g_scanSettle.end();
    if (cam && it != g_scanSettle.end() && g_scanInliers.count(key))
        out = Mul(PartLock(*cam, it->second), tail);     // body part: held exactly, no lag
    else
        out = Mul(g_scanBodyLock, tail);                  // scan camera / new part: keeps its own motion
    return true;
}

// v0.1.58 (user: the locked arm swung around with the headset). The left
// arm pieces of the scanner animation follow the same lock as the device
// body, on the frozen controller, instead of the headset frame.
bool ScannerLeftArmTransform(Mat4& out)
{
    if (GetTickCount() - g_scanLastCall > 200) return false;
    if (g_scanCal) {
        UpdateBodyLock();
        out = Mul(g_scanBodyLock, GetConfig().scannerForearm ? LeftControllerWorld() : OriginalAnchor(false));
        return true;
    }
    if (!GetConfig().scannerForearm) return false;
    Mat4 palmLock;
    if (!PalmLock(palmLock)) return false;
    out = Mul(palmLock, LeftControllerWorld());
    return true;
}

// Before the anchor: the same 10 cm shift right, in the world.
Mat4 ScannerShiftWorld()
{
    float head[3], axes[3][3], shift[3];
    if (!GetHeadWorld(head, axes)) return Identity();
    ScanRightShift(axes, shift);
    return Translation(shift[0], shift[1], shift[2]);
}

// v0.1.57 (user: scan only with the left forearm level across the body, an
// L shape, at chest height or a bit below).
bool ScannerArmPose()
{
    if (!g.handValid[0]) return false;
    float head[3], axes[3][3];
    if (!GetHeadWorld(head, axes)) return false;
    const Mat4 c = Mul(g.localFromController[0], InverseRigid(g.frameRender));
    const float* f = c.m[2];                                     // where the fist points
    const float toRight = -(f[0]*axes[0][0] + f[1]*axes[0][1] + f[2]*axes[0][2]);
    float ahead[3] = {axes[2][0], 0.f, axes[2][2]};
    const float n = std::sqrt(ahead[0]*ahead[0] + ahead[2]*ahead[2]);
    if (n < .1f) return false;
    ahead[0] /= n; ahead[2] /= n;
    const float rel[3] = {c.m[3][0]-head[0], c.m[3][1]-head[1], c.m[3][2]-head[2]};
    const float drop = -rel[1];
    const float front = rel[0]*ahead[0] + rel[2]*ahead[2];
    return toRight > .55f && std::fabs(f[1]) < .5f && drop > 10.f && drop < 85.f && front > 5.f && front < 70.f;
}

void SetLeftHandFrozen(bool frozen)
{
    if (frozen && !g_leftFrozen) VR_LOG_INFO("Scanner: left arm frozen level while scanning.");
    if (!frozen) g_leftFrozenValid = false;
    g_leftFrozen = frozen;
}

namespace {
// The frozen left hand, levelled so the forearm is horizontal.
Mat4 FreezeLeft(const Mat4& pose)
{
    if (!g_leftFrozenValid) {
        Mat4 m = pose;
        float f[3] = {m.m[2][0], 0.f, m.m[2][2]};
        const float n = std::sqrt(f[0]*f[0] + f[2]*f[2]);
        if (n > .1f) {
            f[0] /= n; f[2] /= n;
            float u[3] = {m.m[1][0], m.m[1][1], m.m[1][2]};
            const float d = u[0]*f[0] + u[2]*f[2];
            for (int k = 0; k < 3; ++k) u[k] -= d * f[k];
            const float un = std::sqrt(u[0]*u[0] + u[1]*u[1] + u[2]*u[2]);
            if (un > .1f) {
                for (int k = 0; k < 3; ++k) u[k] /= un;
                const float x[3] = {u[1]*f[2]-u[2]*f[1], u[2]*f[0]-u[0]*f[2], u[0]*f[1]-u[1]*f[0]};
                for (int k = 0; k < 3; ++k) { m.m[0][k] = x[k]; m.m[1][k] = u[k]; m.m[2][k] = f[k]; }
            }
        }
        g_leftFrozenPose = m;
        g_leftFrozenValid = true;
    }
    return g_leftFrozenPose;
}
}

// A held item pose must never be baked into the saved bare glove.
bool HoldingMagazine()
{
    D3DMATRIX frame;
    float size[3];
    return g.handValid[0] && !g_melee.Visible() && !wheel::Unarmed() &&
           reload::CarriedMagazine(frame,size);
}

bool LeftReloadPose() { return reload::PinchingSlide() || HoldingMagazine(); }

// Once per frame: is the pistol's pose to be recorded now?
bool TemplateRecording()
{
    static unsigned last = 0;
    static bool recording = false;
    if (last == g_frameNo)
        return recording;
    last = g_frameNo;
    const char* type = gamestate::Valid() ? gamestate::CurrentWeaponType() : nullptr;
    const bool pistol = type && std::strstr(type, "Eagle") && gamestate::HoldsGun();
    if (!pistol || wheel::Unarmed() || g_freezeArms || g_melee.Visible() || g.twoHandGrip || LeftReloadPose() ||
        !g.handValid[0] || !g.handValid[1] || gamestate::PlayerAnimationState()!=2)
    {
        g_pistolSince = 0;
        recording = false;
        return false;
    }
    if (!g_pistolSince)
        g_pistolSince = GetTickCount();
    const DWORD held = GetTickCount() - g_pistolSince;
    recording = held >= kTemplateFrom && held < kTemplateUntil;
    if (held >= kTemplateUntil && !g_templateSaved && !g_template.empty())
    {
        g_templateSaved = true;
        SaveTemplate();
    }
    return recording;
}

void RecordTemplateBone(const DrawCall& call, const float centre[3], int hand, const float* finalBone, const float* poseBone)
{
    LoadTemplate();
    TemplateBone* b = FindTemplate(call, centre);
    if (!b)
    {
        g_template.emplace_back();
        b = &g_template.back();
        b->vertices = call.numVertices;
        b->triangles = call.primitiveCount;
        std::memcpy(b->centre, centre, sizeof(b->centre));
    }
    b->hand = hand;
    const Mat4 fromWorld = InverseRigid(TemplateHandWorld(hand));
    MoveBone(finalBone, b->rel, fromWorld);
    MoveBone(poseBone, b->pose, fromWorld);
    g_checkWristOffsets = g_carryDirty = true;
    g_templateSaved = false;
}

// The saved right index finger points forward. Transfer the curled left
// fingers through the two palm frames, keeping the right wrist and cuff.
// Reflect in bind space and again in palm space to preserve handedness.
bool BuildCarryPose()
{
    Mat4 palm[2];
    for (int h=0;h<2;++h)
    {
        DrawCall call{};
        call.numVertices=844;
        call.primitiveCount=h ? 425 : 633;
        const auto* b=FindTemplate(call,kPalmBind[h]);
        if (!b || b->hand!=h || !LooksRigid(b->rel)) return false;
        palm[h]=Identity();
        for (int i=0;i<3;++i)
            for (int j=0;j<4;++j)
                palm[h].m[j][i]=b->rel[4*i+j];
    }
    Mat4 mirror=Identity();
    mirror.m[0][0]=-1;
    const Mat4 toRight=Mul(Mul(InverseRigid(palm[0]),mirror),palm[1]);
    for (auto& b:g_template) b.hasCarry=false;
    int pairs=0;
    // The 654-vertex overlay provides one matching bind centre per finger
    // segment. The three thumb bones occur only on the 844-vertex mesh.
    for (const auto& r:g_template)
    {
        if (!r.hand || !(r.vertices==654 || (r.vertices==844 && r.centre[1]<0))) continue;
        DrawCall call{};
        call.numVertices=r.vertices;
        call.primitiveCount=r.vertices==654 ? 816 : 633;
        const float opposite[]={-r.centre[0],r.centre[1],r.centre[2]};
        const auto* l=FindTemplate(call,opposite);
        if (!l || l->hand || !LooksRigid(l->rel) || !LooksRigid(r.rel)) continue;
        float curl[12];
        MoveBone(l->rel,curl,toRight);
        for (int i=0;i<3;++i) curl[4*i]*=-1;
        for (float v:curl) if (!std::isfinite(v)) return false;
        // Skin, overlay and patch can share a joint across different draws.
        for (auto& b:g_template)
        {
            if (!b.hand) continue;
            bool same=true;
            for (int i=0;i<12;++i)
                if (std::fabs(b.rel[i]-r.rel[i])>.01f) { same=false; break; }
            if (!same) continue;
            std::memcpy(b.carry,curl,sizeof curl);
            b.hasCarry=true;
        }
        ++pairs;
    }
    return pairs==15;
}

// The glove heels and axes from a posed glove bone (as in the armed path).
void NoteGloveHeel(const DrawCall& call, const float centre[3], int hand, const float* bone)
{
    if (call.numVertices != 844 ||
        std::fabs(std::fabs(centre[0]) - 29.2f) >= .5f || std::fabs(centre[1] - .8f) >= .5f || std::fabs(centre[2] + 61.3f) >= .5f)
        return;
    const float mirror = centre[0] < 0 ? -1.0f : 1.0f;
    const float axisBind[3] = { 3.9f * mirror, 1.4f, -22.1f };
    float len = 0;
    for (int axis = 0; axis < 3; ++axis)
    {
        g_gloveHeel[hand][axis] = Dot3(bone + 4 * axis, centre) + bone[4 * axis + 3];
        g_gloveDir[hand][axis]  = Dot3(bone + 4 * axis, axisBind);
        len += g_gloveDir[hand][axis] * g_gloveDir[hand][axis];
    }
    len = std::sqrt(len);
    if (len < 1e-3f)
        return;
    for (int axis = 0; axis < 3; ++axis)
        g_gloveDir[hand][axis] /= len;
    g_gloveFrame[hand] = g_frameNo;
    static bool logged[2] = {};
    if (!logged[hand])
    {
        logged[hand] = true;
        VR_LOG_INFO("Hands: the %s glove's wrist found in the animated draw (%u verts, %u tris).",
                    hand ? "right" : "left", call.numVertices, call.primitiveCount);
    }
    if (hand == 1)
    {
        std::memcpy(g_rightGloveHeel, g_gloveHeel[1], sizeof(g_rightGloveHeel));
        g_rightGloveFrame = g_frameNo;
    }
}

// The draw being made was posed from the pistol template (a glove piece without a gun).
bool g_lastFromTemplate = false;
bool g_lastMatchesGlove = false;
float g_patchUv[2][4]{};
bool g_patchUvValid = false;

// Palm surface and axes relative to the controller, measured from the posed
// glove. Keeping this relative lets held items follow the latest hand sample.
float g_palmSurface[2][3]{}, g_palmOut[2][3]{}, g_palmForward[2][3]{};
bool g_havePalm[2]{};
// The right palm is split between two draw lists. Its 425-triangle
// section alone is 1.78 cm off centre. Use the reflected left contact
// point on the right palm bone actually uploaded for this eye.
float g_leftPalmY=0, g_rightPalmY=0, g_rightPalmBone[12]{};
bool g_haveLeftContact=false;
unsigned g_rightPalmFrame=0;

void NoteMagazinePalm(const DrawCall& call, const DrawInfo& info, int slot, int hand, const float* bone)
{
    const float* centre = info.centroid[slot];
    // The palm bones of the left and right responder glove draw lists. The
    // patch vertices sit on +Y in bind space, so the palm is on the -Y side.
    const auto& bind=kPalmBind;
    if (!g.handValid[hand] || g.twoHandGrip || (hand==0 && rifle::LeverLatched()) || call.numVertices != 844 ||
        call.primitiveCount != (hand ? 425u : 633u) ||
        std::fabs(centre[0]-bind[hand][0]) > .5f || std::fabs(centre[1]-bind[hand][1]) > .5f ||
        std::fabs(centre[2]-bind[hand][2]) > .5f)
        return;
    const float palm[3] = {centre[0], info.boxMin[slot][1], centre[2]};
    if (!std::isfinite(palm[1]) || centre[1]-palm[1] < .5f || centre[1]-palm[1] > 7.f)
        return;
    if (!hand)
    {
        g_leftPalmY=palm[1];
        g_haveLeftContact=true;
    }
    if (hand && grenade::RightHandCarrying() && LooksRigid(bone))
    {
        g_rightPalmY=palm[1];
        std::memcpy(g_rightPalmBone,bone,sizeof g_rightPalmBone);
        g_rightPalmFrame=g_frameNo;
    }
    float relative[12], surface[3], outward[3], forward[3];
    MoveBone(bone,relative,InverseRigid(TemplateHandWorld(hand)));
    for (int k=0;k<3;++k)
    {
        const float* row = relative+4*k;
        surface[k] = Dot3(row,palm)+row[3];
        outward[k] = -row[1];
        forward[k] = -row[2];
    }
    if (!std::isfinite(Length3(surface)) || Length3(surface)>30.f || !Normalize3(outward))
        return;
    const float skew = Dot3(outward,forward);
    for (int k=0;k<3;++k)
        forward[k] -= outward[k]*skew;
    if (!Normalize3(forward))
        return;
    std::memcpy(g_palmSurface[hand],surface,sizeof(surface));
    std::memcpy(g_palmOut[hand],outward,sizeof(outward));
    std::memcpy(g_palmForward[hand],forward,sizeof(forward));
    if (!g_havePalm[hand])
        VR_LOG_INFO("Hands: measured the %s glove's palm for held items.",hand ? "right" : "left");
    g_havePalm[hand] = true;
}

bool MatchesGloveTemplate(const DrawCall& call, const DrawInfo& info)
{
    if (info.mask == 0 || info.chains[0].valid || info.chains[1].valid)
        return false;
    LoadTemplate();
    for (int s = 0; s < State::kBoneSlots; ++s)
        if ((info.mask & (1u << s)) && !FindTemplate(call,info.centroid[s]))
            return false;
    return true;
}

// Build the pinch in the saved glove's frame, independently of the live
// controller used to measure drag. The 654-vertex finger overlay must move
// with the corresponding 844-vertex skin segments.
struct LeverPose
{
    Mat4 world{}, joint[2][3]{};
    bool Build(const float target[3],const D3DMATRIX* turn=nullptr,bool knucklesUp=false)
    {
        constexpr float centres[2][3][3]={
            {{-23.69f,-.455f,-68.568f},{-23.141f,-1.905f,-71.356f},{-21.9f,-2.8f,-74.6f}},
            {{-24.649f,2.145f,-75.47f},{-24.2f,1.7f,-79.5f},{-23.9f,1.3f,-81.9f}}};
        DrawCall call{};
        call.numVertices=844; call.primitiveCount=633;
        float p[2][3][3],palm[3];
        auto point=[&](const float bind[3],float out[3]) {
            const auto* b=FindTemplate(call,bind);
            if (!b || b->hand || !LooksRigid(b->rel)) return false;
            BonePoint(b->rel,b->centre,out);
            return std::isfinite(Length3(out));
        };
        if (!point(kPalmBind[0],palm)) return false;
        for (int d=0;d<2;++d) for (int n=0;n<3;++n)
        {
            if (!point(centres[d][n],p[d][n])) return false;
            joint[d][n]=Identity();
        }
        float middle[3],up[3],forward[3],side[3];
        for(int k=0;k<3;++k) {
            middle[k]=.5f*(p[0][2][k]+p[1][2][k]);
            up[k]=p[0][2][k]-p[1][2][k];
            forward[k]=middle[k]-palm[k];
        }
        Cross3(up,forward,side);
        if (!Normalize3(side) || !Normalize3(forward)) return false;
        Cross3(forward,side,up);
        // Close the pads around the handle. Rotate child bones about the
        // shared knuckles, preserving segment lengths through the pull.
        for(int d=0;d<2;++d) {
            float hinge[2][3],goal[3];
            for(int k=0;k<3;++k) {
                goal[k]=middle[k]+(d ? -.92f : .92f)*up[k];
                hinge[0][k]=1.5f*p[d][0][k]-.5f*p[d][1][k];
                hinge[1][k]=.5f*(p[d][0][k]+p[d][1][k]);
            }
            for(int pass=0;pass<4;++pass) for(int n=1;n>=0;--n) {
                float from[3],to[3],rot[3][3];
                for(int k=0;k<3;++k) {
                    from[k]=p[d][2][k]-hinge[n][k];
                    to[k]=goal[k]-hinge[n][k];
                }
                if (!Normalize3(from) || !Normalize3(to)) return false;
                ArcRow(from,to,rot);
                const Mat4 delta=RigidMap(rot,hinge[n],hinge[n]);
                for(int j=n;j<3;++j) joint[d][j]=Mul(joint[d][j],delta);
                float tmp[3];
                TransformPoint(p[d][2],delta,tmp);
                std::memcpy(p[d][2],tmp,sizeof tmp);
                if (!n) {
                    TransformPoint(hinge[1],delta,tmp);
                    std::memcpy(hinge[1],tmp,sizeof tmp);
                }
            }
        }
        Mat4 grip=Identity();
        for(int k=0;k<3;++k) {
            grip.m[0][k]=side[k]; grip.m[1][k]=up[k]; grip.m[2][k]=forward[k];
            grip.m[3][k]=.5f*(p[0][2][k]+p[1][2][k]);
        }
        // Approach from the left and behind, thumb above the index.
        Mat4 at=Identity();
        at.m[0][0]=at.m[2][2]=.8f; at.m[0][2]=.6f; at.m[2][0]=-.6f;
        // SMG mode dial (user: knuckles side on top, no upside-down wrist). Reach
        // in more from the left, then roll the hand about its fingers until the
        // measured back of this glove faces up. The finger joints are unchanged.
        if (knucklesUp) {
            const auto* base=FindTemplate(call,kPalmBind[0]);
            float n[2]{};
            for(int k=0;k<3;++k) {
                n[0]+=side[k]*base->rel[4*k+1];
                n[1]+=up[k]*base->rel[4*k+1];
            }
            const float size=std::sqrt(n[0]*n[0]+n[1]*n[1]);
            if (size<.2f) return false;
            constexpr float kReachIn=50.f*0.01745329f;
            const float ahead[3]={-std::sin(kReachIn),0,std::cos(kReachIn)}, top[3]={0,1,0};
            float across[3];
            Cross3(top,ahead,across);
            for(int k=0;k<3;++k) {
                at.m[0][k]=(n[0]*top[k]+n[1]*across[k])/size;
                at.m[1][k]=(n[1]*top[k]-n[0]*across[k])/size;
                at.m[2][k]=ahead[k];
            }
        }
        at=Mul(at,g.localFromHand[1]);
        if (turn) at=Mul(at,FromD3D(*turn));
        std::memcpy(at.m[3],target,3*sizeof(float));
        world=Mul(Mul(InverseRigid(grip),at),InverseRigid(g.frameRender));
        return true;
    }
    Mat4 Map(const TemplateBone& b) const
    {
        const auto* c=b.centre;
        if (b.vertices==844 && c[1]<0 && c[0]>-25.f)
            return Mul(joint[0][c[2]>-70 ? 0 : c[2]>-73 ? 1 : 2],world);
        if ((b.vertices==844 || b.vertices==654) && c[1]>0 && c[0]>-26 && c[2]<-74)
            return Mul(joint[1][c[2]>-77 ? 0 : c[2]>-81 ? 1 : 2],world);
        return world;
    }
};

// Pose the existing responder skin in the magazine's own frame. The back
// patch and folded cuff remain rigid with the palm. Match overlay segments
// by bind centre so the materials cannot peel away from the fingers.
struct MagazinePose
{
    Mat4 palm{},finger[5][3]{};
    static constexpr float bind[5][3][3]={
        {{-23.69f,-.46f,-68.57f},{-23.14f,-1.91f,-71.36f},{-21.93f,-2.77f,-74.62f}},
        {{-24.65f,2.15f,-75.47f},{-24.17f,1.75f,-79.53f},{-23.86f,1.26f,-81.89f}},
        {{-27.31f,2.45f,-76.21f},{-27.31f,2.12f,-80.37f},{-27.29f,1.54f,-82.89f}},
        {{-30.11f,2.22f,-75.76f},{-30.48f,1.8f,-79.88f},{-30.73f,1.29f,-82.33f}},
        {{-32.77f,1.87f,-74.68f},{-33.45f,1.57f,-78.2f},{-33.92f,1.05f,-80.42f}}};

    bool Build(const D3DMATRIX& local,const float size[3],float supportWidth=0.f,float slideHalf=0.f,
               bool lowerRail=false,bool rearPinch=false)
    {
        DrawCall call{};
        call.numVertices=844; call.primitiveCount=633;
        const auto* base=FindTemplate(call,kPalmBind[0]);
        if (!base || base->hand || !LooksRigid(base->rel)) return false;
        Mat4 source=Identity();
        BonePoint(base->rel,base->centre,source.m[3]);
        for(int k=0;k<3;++k) {
            source.m[0][k]=base->rel[k*4];
            source.m[1][k]=-base->rel[k*4+1];
        }
        Cross3(source.m[0],source.m[1],source.m[2]);
        if (!Normalize3(source.m[0]) || !Normalize3(source.m[2])) return false;
        Cross3(source.m[2],source.m[0],source.m[1]);

        if (slideHalf>0.f && rearPinch) {
            // Left trigger (the pose used before v0.1.32). Palm above and behind
            // the contact. The thumb opposes the index and the other fingers
            // curl clear of the slide on the left.
            const float pad=slideHalf+.9f;
            Mat4 hold=Mul(PitchUp(44.f),RollAboutForward(198.f));
            hold.m[3][0]=3.f; hold.m[3][1]=8.f; hold.m[3][2]=-3.85f;
            float pinch[5][3][3]={
                {{-pad+.55f,5.8f,-4.5f},{-pad,3.f,-2.35f},{-pad,0,0}},
                {{pad-.6f,3.6f,1.6f},{pad+.4f,1.35f,1.55f},{pad,0,0}},
                {{4.4f,3.55f,2.2f},{4.9f,1.25f,1.8f},{4.6f,1.55f,-.1f}},
                {{6.1f,4.15f,1.5f},{6.45f,2.f,1.05f},{6.f,2.05f,-1.3f}},
                {{7.7f,5.f,-.2f},{7.7f,3.5f,-1.8f},{7.1f,3.25f,-3.2f}}};
            // v0.1.107 (user: the arm was raised too high and the hand flipped
            // forward): swing the whole hand down and back about the line through
            // the two pads. The pinch is the same, but the palm is level behind
            // the slide instead of standing over it.
            const Mat4 level=PitchUp(40.f);
            hold=Mul(hold,level);
            for (auto& digit:pinch) for (auto& joint:digit) {
                const float from[3]={joint[0],joint[1],joint[2]};
                TransformPoint(from,level,joint);
            }
            return Solve(call,Mul(InverseRigid(source),hold),
                         Mul(FromD3D(local),InverseRigid(g.frameRender)),pinch);
        }
        if (slideHalf>0.f) {
            // Desert Eagle overhand rack: the palm comes over the top from
            // the left, the four fingers lie across the top behind each
            // other (index at the rear) and hook down the slide's right
            // side; the thumb presses on the left side opposite the index.
            // Contact frame: +X gun left, +Y up, +Z forward; the slide's top
            // is at +.8 and its rear at Z 0. Palm faces down, tipped 15 deg
            // so the fingers fall toward the right; thumb toward the rear.
            const float hw=slideHalf;
            // z0: the index knuckle sits right at the slide's rear edge.
            const float knuckleX=.5f*hw+.3f, knuckleY=1.9f, z0=3.6f;
            Mat4 hold=Identity();
            hold.m[0][0]=0;      hold.m[0][1]=0;      hold.m[0][2]=-1.f;
            hold.m[1][0]=.259f;  hold.m[1][1]=-.966f; hold.m[1][2]=0;
            hold.m[2][0]=-.966f; hold.m[2][1]=-.259f; hold.m[2][2]=0;
            hold.m[3][0]=knuckleX+5.35f; hold.m[3][1]=knuckleY+.34f; hold.m[3][2]=z0;
            const float top=1.7f, face=-hw-.9f;
            const float zf[4]={.7f,2.7f,4.7f,6.5f};    // index .. little, rear to front
            float over[5][3][3]={
                {{hw+3.2f,.4f,0.f},{hw+1.f,-.8f,.3f},{hw+.9f,-2.3f,.8f}}};
            for(int d=1;d<5;++d) {
                const float z=zf[d-1];
                const float across[3][3]={{-hw-.3f,top+.1f,z},{face,-.7f,z},{face+.5f,-2.2f,z}};
                std::memcpy(over[d],across,sizeof across);
            }
            // v0.1.84 (user: the wrist still bends awkwardly to rack the slide): the
            // grip is turned 30 degrees about the vertical through the slide top, so
            // the fingers cross the slide diagonally (tips forward on the right side)
            // and the wrist comes from the rear-left, where the forearm arrives from
            // the left shoulder. The fingers and thumb keep their contact points'
            // layout; only the angle of the whole hand on the slide changes.
            {
                constexpr float kRackYaw=30.f*0.01745329f;
                const float c=std::cos(kRackYaw), s=std::sin(kRackYaw);
                const float px=0.f, pz=z0;   // slide top, mid-grip
                auto turnDir=[&](float* v){ const float x=v[0], z=v[2]; v[0]=c*x+s*z; v[2]=-s*x+c*z; };
                auto turnPoint=[&](float* v){ float d[3]={v[0]-px,v[1],v[2]-pz}; turnDir(d); v[0]=d[0]+px; v[2]=d[2]+pz; };
                for(int r=0;r<3;++r) turnDir(hold.m[r]);
                turnPoint(hold.m[3]);
                for(int d=0;d<5;++d) for(int n=0;n<3;++n) turnPoint(over[d][n]);
                static bool logged=false;
                if (!logged) { logged=true; VR_LOG_INFO("Slide: overhand rack grip turned 30 degrees so the wrist meets the forearm from the rear-left."); }
            }
            return Solve(call,Mul(InverseRigid(source),hold),
                         Mul(FromD3D(local),InverseRigid(g.frameRender)),over);
        }
        if (supportWidth>0.f) {
            // Palm up. Index toward the front, thumb on the opposite side
            // from the other four fingers. Target the same moving frame
            // for every finger, the glove pads, and the wrist.
            Mat4 hold=Identity();
            hold.m[0][0]=hold.m[2][2]=0;
            hold.m[0][2]=1; hold.m[2][0]=-1;
            hold.m[3][1]=-2.1f;
            const float side=supportWidth+.9f;
            if (lowerRail) {
                // Palm under the BBG rail. The thumb runs forward along
                // the housing while the other fingers curl around the bar.
                const float grip[5][3][3]={
                    {{2.55f,-.9f,5.45f},{3.65f,.35f,8.05f},{side,1.65f,11.25f}},
                    {{-5.3f,-2.35f,3.7f},{-3.5f,.2f,3.8f},{-side,1.75f,3.8f}},
                    {{-5.9f,-2.4f,1.3f},{-3.7f,.05f,1.3f},{-side,1.9f,1.3f}},
                    {{-5.6f,-2.2f,-1.3f},{-3.8f,.5f,-1.3f},{-side,2.1f,-1.3f}},
                    {{-4.8f,-1.45f,-3.8f},{-3.2f,1.2f,-3.8f},{-side,2.3f,-3.8f}}};
                return Solve(call,Mul(InverseRigid(source),hold),
                             Mul(FromD3D(local),InverseRigid(g.frameRender)),grip);
            }
            float wrap[5][3][3]={
                {{side,.2f,4.8f},{side+.1f,2.8f,4.3f},{side-.75f,5.3f,3.5f}}};
            for(int d=1;d<5;++d) {
                const float z=3.9f-2.6f*(d-1);
                for(int n=0;n<3;++n) {
                    wrap[d][n][0]=-side+(n==2 ? .75f : 0.f);
                    wrap[d][n][1]=.2f+n*(d==4 ? 2.15f : 2.6f);
                    wrap[d][n][2]=z;
                }
            }
            return Solve(call,Mul(InverseRigid(source),hold),
                         Mul(FromD3D(local),InverseRigid(g.frameRender)),wrap);
        }
        // The hand follows the original grip frame through pickup and seating.
        if (!size) return false;
        const bool bundle=shotgun::Held();
        const float lift=bundle ? 0.f : 2.54f;
        const float width=.5f*size[0],bottom=-.5f*size[1]-lift,edge=-.5f*size[2];
        // The magazine crosses the palm diagonally. Its foot sits close
        // to the heel and the upper end clears the thumb and index.
        const float spread=std::clamp((size[2]-3.6f)/8.f,0.f,1.f);
        // Give the short pistol grip enough forward reach to keep the
        // unfolded wrist behind the palm even with a nearly vertical clip.
        const float s=bundle ? .5f+.26f*spread : .65f+.11f*spread;
        const float c=std::sqrt(1.f-s*s);
        Mat4 hold=Identity();
        hold.m[0][0]=0; hold.m[0][1]=s; hold.m[0][2]=c;
        hold.m[1][0]=1; hold.m[1][1]=0;
        hold.m[2][1]=c; hold.m[2][2]=-s;
        hold.m[3][0]=-width-2.2f;
        hold.m[3][1]=bottom+.7f+spread;
        hold.m[3][2]=.2f+.5f*spread;
        const Mat4 toMag=Mul(InverseRigid(source),hold);
        // The saved grasp was solved from the far side of the clip. Turn
        // the entire glove about the upright magazine (including the heel)
        // so the fingers wrap forward and the patch faces the left side.
        const bool pistol=!bundle && !rifle::Held();
        Mat4 grasp=FromD3D(local);
        // Desert Eagle: the drawn clip stands out of the palm; the glove
        // stays on the old diagonal frame it was tuned on.
        if (pistol) grasp=Mul(InverseRigid(FromD3D(items::PistolClipInMag())),grasp);
        if (!bundle) for(int k=0;k<3;++k) {
            grasp.m[0][k]=-grasp.m[0][k];
            grasp.m[2][k]=-grasp.m[2][k];
        }
        const Mat4 world=Mul(grasp,InverseRigid(g.frameRender));

        // Targets describe a thumb across the visible face, a higher index
        // and three progressively lower curled fingers. Rotate about the
        // knuckles in sequence, never translate individual fingertips.
        const float nearFace=width+.85f, farFace=-width-.95f;
        float goals[5][3][3]={
            {{.2f-1.7f*spread,bottom+4.8f+.6f*spread,1.2f-edge+.8f*spread},
             {nearFace,bottom+5.9f+.5f*spread,1.15f-edge},{nearFace+.6f*spread,bottom+6.7f,-edge-1.25f}},
            {{farFace,bottom+8.4f,edge-.35f-2.6f*spread},{-.45f,bottom+9.1f,edge-1.25f-2.4f*spread},
             {nearFace,bottom+8.7f,edge-1.f-2.3f*spread}},
            {{farFace,bottom+6.6f,edge-1.f-.75f*spread},{.1f,bottom+6.3f,edge-1.2f-.6f*spread},
             {nearFace,bottom+5.7f,edge-.8f-.6f*spread}},
            {{farFace,bottom+4.5f,edge-1.2f},{.1f,bottom+4.1f,edge-1.2f},{nearFace,bottom+3.7f,edge-.65f}},
            {{farFace,bottom+2.35f,edge-1.1f},{.1f,bottom+2.1f,edge-1.1f},{nearFace,bottom+1.8f,edge-.65f}}};
        if (pistol) {
            // Desert Eagle: fingers close up around the base of the clip that
            // stands out of the palm. Written in the palm frame (X thumb side,
            // Y out of the palm, Z along the fingers); the clip's base sits at
            // items::kPistolClipBase (X -1.0..1.6, Z .2..3.8 at the base, its
            // front/bullet face toward the fingers). The index runs straight
            // up the front corner, middle/ring/little wrap the front and the
            // far side, the thumb lies up the near (thumb-side) face.
            const float palmGoals[5][3][3]={
                {{3.2f,2.6f,.8f},{2.7f,4.6f,1.6f},{2.6f,6.4f,2.f}},
                {{2.2f,2.6f,4.9f},{1.8f,5.2f,5.4f},{1.6f,7.6f,6.f}},
                {{1.f,2.3f,5.2f},{0.f,3.6f,4.9f},{-1.9f,3.4f,3.f}},
                {{-1.4f,2.2f,5.f},{-2.f,3.f,3.8f},{-2.2f,3.f,2.f}},
                {{-3.3f,1.8f,4.2f},{-2.6f,2.4f,2.8f},{-2.2f,2.4f,1.2f}}};
            float palmHold[4][3];
            items::PistolPalmHold(palmHold);
            for(int d=0;d<5;++d) for(int n=0;n<3;++n) for(int k=0;k<3;++k) {
                const float* p=palmGoals[d][n];
                goals[d][n][k]=p[0]*palmHold[0][k]+p[1]*palmHold[1][k]+p[2]*palmHold[2][k]+palmHold[3][k];
            }
        }
        return Solve(call,toMag,world,goals);
    }

    bool Solve(const DrawCall& call,const Mat4& toMag,const Mat4& world,const float goals[5][3][3])
    {
        palm=Mul(toMag,world);
        for(int d=0;d<5;++d) {
            float p[3][3];
            for(int n=0;n<3;++n) {
                const auto* b=FindTemplate(call,bind[d][n]);
                if (!b || b->hand || !LooksRigid(b->rel)) return false;
                BonePoint(b->rel,b->centre,p[n]);
                if (!std::isfinite(Length3(p[n]))) return false;
            }
            Mat4 map=toMag;
            for(int n=0;n<3;++n) {
                float pivot[3],joint[3],tip[3],a[3],b[3],r[3][3];
                for(int k=0;k<3;++k)
                    pivot[k]=n ? .5f*(p[n-1][k]+p[n][k]) : 1.5f*p[0][k]-.5f*p[1][k];
                TransformPoint(pivot,map,joint);
                TransformPoint(p[n],map,tip);
                for(int k=0;k<3;++k) {
                    a[k]=tip[k]-joint[k];
                    b[k]=goals[d][n][k]-joint[k];
                }
                if (!Normalize3(a) || !Normalize3(b)) return false;
                ArcRow(a,b,r);
                map=Mul(map,RigidMap(r,joint,joint));
                finger[d][n]=Mul(map,world);
            }
        }
        return true;
    }
    const Mat4& Map(const TemplateBone& bone) const
    {
        if (bone.vertices==844 || bone.vertices==654)
            for(int d=0;d<5;++d) for(int n=0;n<3;++n) {
                const auto* p=bind[d][n];
                if (std::fabs(bone.centre[0]-p[0])<.75f && std::fabs(bone.centre[1]-p[1])<.9f &&
                    std::fabs(bone.centre[2]-p[2])<.75f) return finger[d][n];
            }
        return palm;
    }
};

const MagazinePose* CurrentMagazinePose()
{
    static MagazinePose pose;
    static unsigned frame=0;
    static bool ready=false;
    if (frame!=g_frameNo) {
        frame=g_frameNo;
        D3DMATRIX local;
        float size[3];
        ready=g.handValid[0] && reload::CarriedMagazine(local,size) && pose.Build(local,size);
        static bool logged=false;
        if (ready && !shotgun::Held() && !logged) {
            logged=true;
            VR_LOG_INFO("Hands: the magazine follows controller up and the left glove wraps forward.");
        }
    }
    return ready ? &pose : nullptr;
}

const MagazinePose* CurrentSlidePose()
{
    if (!reload::PinchingSlide() || !g.handValid[0] || !g.handValid[1] ||
        g.dualWeapon || g_freezeArms || g.cinema || g_melee.Visible() ||
        wheel::Unarmed() || !gamestate::HoldsGun()) return nullptr;
    static MagazinePose pose;
    static unsigned frame=0;
    static bool ready=false, logged[3]={};
    if (frame!=g_frameNo) {
        frame=g_frameNo;
        ready=false;
        const bool rearPinch=reload::TriggerPinch();
        GunGeometry geo;
        if (GetGunGeometry(geo) && std::isfinite(Length3(geo.slideRear)) &&
            std::isfinite(Length3(geo.gripUp)) && std::isfinite(Length3(geo.slideBack))) {
            // Same hand frame and displacement as NoteGunPart. Physical
            // controller motion remains independent of the visual attachment.
            Mat4 contact=Identity();
            for (int k=0;k<3;++k) contact.m[2][k]=-geo.slideBack[k];
            Cross3(geo.gripUp,contact.m[2],contact.m[0]);
            if (Normalize3(contact.m[0]) && Normalize3(contact.m[2])) {
                Cross3(contact.m[2],contact.m[0],contact.m[1]);
                for (int k=0;k<3;++k)
                    contact.m[3][k]=geo.slideRear[k]+g_slideBackCm*geo.slideBack[k]
                                    -.8f*contact.m[1][k];
                D3DMATRIX local;
                ToD3D(Mul(contact,g.localFromHand[1]),&local);
                ready=pose.Build(local,nullptr,0.f,g_slideHalfWidth,false,rearPinch);
            }
        }
        const int which=ready ? 1+rearPinch : 0;
        if (!logged[which]) {
            logged[which]=true;
            VR_LOG_INFO(which==2 ? "Pistol: left trigger pinched the rear of the slide between thumb and index, following it straight back."
                              : ready ? "Pistol: left hand over the top of the slide, fingers hooked on its right side, following it straight back."
                              : "Pistol: slide or glove data unavailable. Keeping the tracked glove.");
        }
    }
    return ready ? &pose : nullptr;
}

const MagazinePose* CurrentSupportPose()
{
    // The Meson's original first-person animation holds its offset grip.
    // Keep its original curled fingers on the weapon's shared transform,
    // unless the mod's handle is in use: then the left glove supports the
    // body ahead of the handle with the same palm-up pose as the rifles.
    if (gamestate::HoldsWeaponType("Meson Cannon")) {
        if (!g.twoHandGrip || !g_leftGripOnGun || g_freezeArms || g_melee.Visible() || !MesonHandleActive())
            return nullptr;
        static MagazinePose pose;
        static unsigned frame=0;
        static bool ready=false;
        if (frame!=g_frameNo) {
            frame=g_frameNo;
            const auto& fit=g_meson.fit;
            // The hold puts the palm bone 2.1 cm below this frame: 1 cm above the
            // measured underside leaves the glove's palm skin on the surface.
            D3DMATRIX local;
            ToD3D(Mul(Translation(fit.support[0],fit.support[1]+1.f,fit.support[2]),MesonHandLocal()),&local);
            ready=pose.Build(local,nullptr,fit.supportHalfWidth);
            static bool logged[2]{};
            if (!logged[ready]) VR_LOG_INFO(ready ? "Meson: left glove supports the gun with the rifle hold."
                                                  : "Meson: support glove data unavailable. Keeping the native left hand.");
            logged[ready]=true;
        }
        return ready ? &pose : nullptr;
    }
    if (!g.twoHandGrip || !g_leftGripOnGun || g.dualWeapon || g_freezeArms || g_melee.Visible() ||
        (!g.handValid[0] && !rifle::Held() && !gamestate::HoldsWeaponType("BBG")) ||
        !g.handValid[1] || rifle::LeverLatched()) return nullptr;
    static MagazinePose pose;
    static unsigned frame=0;
    static bool ready=false;
    if (frame!=g_frameNo) {
        frame=g_frameNo;
        D3DMATRIX support,local;
        if (gamestate::HoldsWeaponType("BBG")) {
            Mat4 rail;
            ready=g_bbgRail.Local(rail);
            if (ready) {
                ToD3D(rail,&local);
                ready=pose.Build(local,nullptr,bbg::halfWidth,0.f,true);
            }
            return ready ? &pose : nullptr;
        }
        const bool pump=shotgun::Supporting();
        ready=pump ? shotgun::SupportFrame(support) : rifle::SupportFrame(support);
        if (ready) {
            ToD3D(Mul(FromD3D(support),g.localFromHand[1]),&local);
            const float width=gamestate::HoldsWeaponType("Sniper Rifle") ? 3.04f : 3.45f;
            ready=pose.Build(local,nullptr,pump ? 5.2f : width);
        }
    }
    return ready ? &pose : nullptr;
}

// None uses the saved glove even during a native swing. Curl the joints
// in palm space, applying each rotation to the rest of its finger chain.
// Shared skin and overlay joints always receive the same rigid transform.
struct FistPose
{
    const TemplateBone* joints[5][3]{};
    Mat4 turns[5][3]{};
    bool Build(int h,float weight)
    {
        DrawCall call{};
        call.numVertices=844;
        call.primitiveCount=h ? 425 : 633;
        const auto* palm=FindTemplate(call,kPalmBind[h]);
        if (!palm || !LooksRigid(palm->rel)) return false;
        const float side=h ? 1.f : -1.f;
        const float curl[3][3]={{0,-.53f,-.85f},{0,-.95f,.31f},{0,-.06f,1.f}};
        const float thumb[3][3]={{0,-.65f,-.76f},{.54f*side,-.68f,-.5f},{.98f*side,0,-.2f}};
        for(int d=0;d<5;++d) {
            float p[3][3];
            for(int n=0;n<3;++n) {
                const float* bind=MagazinePose::bind[d][n];
                const float centre[]={-side*bind[0],bind[1],bind[2]};
                // Right-hand segments are split across both skin draws.
                const TemplateBone* joint=nullptr;
                float best=1.45f;
                for(const auto& b:g_template) {
                    if (b.hand!=h || (b.vertices!=844 && b.vertices!=654)) continue;
                    float diff[3];
                    for(int i=0;i<3;++i) diff[i]=b.centre[i]-centre[i];
                    const float error=Dot3(diff,diff);
                    if (error<best) { best=error; joint=&b; }
                }
                if (!joint || !LooksRigid(joint->rel)) return false;
                joints[d][n]=joint;
                BonePoint(joint->rel,centre,p[n]);
            }
            Mat4 map=Identity();
            for(int n=0;n<3;++n) {
                float pivot[3],axis[3],target[3],joint[3],r[3][3];
                const float* local=d ? curl[n] : thumb[n];
                for(int i=0;i<3;++i) {
                    pivot[i]=n ? .5f*(p[n-1][i]+p[n][i]) : 1.5f*p[0][i]-.5f*p[1][i];
                    axis[i]=p[n][i]-pivot[i];
                    target[i]=Dot3(palm->rel+4*i,local);
                }
                TransformPoint(pivot,map,joint);
                float from[3];
                RotateVec(axis,map,from);
                if (!Normalize3(from) || !Normalize3(target)) return false;
                ArcRow(from,target,r);
                const auto turn=RigidMap(r,joint,joint);
                map=Mul(map,melee::BlendAt(Identity(),turn,joint,weight));
                turns[d][n]=map;
            }
        }
        return true;
    }
    Mat4 Map(const TemplateBone& bone,const Mat4& world) const
    {
        for(int d=0;d<5;++d) for(int n=0;n<3;++n) {
            const auto* joint=joints[d][n];
            bool same=true;
            for(int k=0;k<12;++k) if (std::fabs(bone.rel[k]-joint->rel[k])>.01f) { same=false; break; }
            if (same) return Mul(turns[d][n],world);
        }
        return world;
    }
};

// Without a gun: pose a glove draw from the template. False: not every bone is known.
bool DrawFromTemplate(const DrawCall& call, const DrawInfo& info, const UploadFn& upload)
{
    LoadTemplate();
    if (g_template.empty() || !g.handValid[1])
        return false;
    CheckTemplateWrists();
    TemplateBone* found[State::kBoneSlots] = {};
    for (int s = 0; s < State::kBoneSlots; ++s)
        if (info.mask & (1u << s))
            if (!(found[s] = FindTemplate(call, info.centroid[s])))
            {
                ++g_templateMisses;
                if (!g_templateMissLogged)
                {
                    g_templateMissLogged = true;
                    VR_LOG_INFO("Hands: an arms draw (%u verts, %u tris) has a bone not in the pistol template (bind %.1f, %.1f, %.1f): "
                                "hidden until the pistol is held again (it is added then).", call.numVertices, call.primitiveCount,
                                info.centroid[s][0], info.centroid[s][1], info.centroid[s][2]);
                }
                return false;
            }
    const bool carrying=grenade::RightHandCarrying() && gamestate::HoldsScanner()==0 && !g_melee.Visible();
    const bool punching=g_punch.accepted && g_melee.Visible() && wheel::Unarmed() &&
                        !grenade::BlocksMelee() && gamestate::HoldsScanner()==0;
    static FistPose fist;
    static unsigned poseFrame=0;
    static int poseHand=-1;
    static bool ready=false;
    if (punching && (poseFrame!=g_frameNo || poseHand!=g_punch.hand)) {
        poseFrame=g_frameNo;
        poseHand=g_punch.hand;
        ready=fist.Build(poseHand,g_melee.Weight());
    }
    if (carrying && g_carryDirty)
    {
        g_carryReady=BuildCarryPose();
        g_carryDirty=false;
        static bool logged[2]{};
        if (!logged[g_carryReady])
        {
            VR_LOG_INFO("Grenades: right glove %s.",g_carryReady ? "mirrors the left finger pose" : "keeps its saved pose, incomplete finger pairs");
            logged[g_carryReady]=true;
        }
    }
    for (int s = 0; s < State::kBoneSlots; ++s)
    {
        if (!found[s])
            continue;
        float bone[12], unfolded[12];
        const bool strike=punching && found[s]->hand==g_punch.hand;
        Mat4 handWorld = TemplateHandWorld(found[s]->hand);
        if (strike) {
            // The player supplies the main motion. Add a short follow-through
            // in the measured direction, then recover onto the live controller.
            const float t=std::min(1.f,float(g_melee.tick-g_punch.started)/230.f);
            const float advance=6.f*g_melee.Weight()*std::sin(t*3.14159265f);
            float dir[3];
            RotateVec(g_punch.direction,InverseRigid(g.frameRender),dir);
            for (int k=0;k<3;++k) handWorld.m[3][k]+=advance*dir[k];
        }
        const bool curl=carrying && g_carryReady && found[s]->hasCarry;
        const auto map=strike && ready ? fist.Map(*found[s],handWorld) : handWorld;
        MoveBone(curl ? found[s]->carry : found[s]->rel, bone, map);
        MoveBone(found[s]->pose, unfolded, handWorld);
        upload(static_cast<UINT>(s) * kBoneRegisters, bone, kBoneRegisters);
        g.slots[s].applied = -2;
        NoteGloveHeel(call, info.centroid[s], found[s]->hand, unfolded);
        NoteMagazinePalm(call,info,s,found[s]->hand,bone);
        ++g_templateBones;
    }
    g_templateDrawn = g_frameNo;
    ++g_templateDraws;
    g_lastFromTemplate = true;
    return true;
}

bool LastDrawFromTemplate()
{
    return g_lastFromTemplate;
}

bool LastDrawMatchesGlove() { return g_lastMatchesGlove; }

bool LastGlovePatchUv(float bounds[2][4])
{
    if (!g_patchUvValid) return false;
    std::memcpy(bounds,g_patchUv,sizeof(g_patchUv));
    return true;
}

bool MeleePoseActive() { return g_melee.Visible(); }
bool ClawSwipeActive(int hand) { return g_mutantClaws && hand==g_mutantSwingHand && g_clawSweep.weight>0.f; }
unsigned ClawCuffTriangles() { return g_clawCuffTriangles; }
bool LastDrawIsClaw() { return g_lastClawDraw; }

void RequestMutantSwipe(int hand)
{
    if (hand < 0 || hand > 1 || g_mutantSwing) return;
    g_mutantPending = hand;
    g_mutantRequested = GetTickCount();
}

void RequestPunch(int hand,const float direction[3])
{
    if (hand<0 || hand>1 || !wheel::Unarmed() || grenade::BlocksMelee()) return;
    g_punch={hand,gamestate::CurrentPlayer(),gamestate::CurrentWeapon(),GetTickCount()};
    // Motion samples are in OpenXR axes. The template lives in engine LOCAL.
    g_punch.direction[0]=-direction[0];
    g_punch.direction[1]= direction[1];
    g_punch.direction[2]=-direction[2];
}

// The first responder glove draw includes the right palm. Measure its
// motion in game-camera space, before controller tracking is applied.
// Use one rigid adjustment for both gloves and the remaining model draws.
struct SupportMotion
{
    uintptr_t item=0;
    unsigned frame=0, shot=0;
    Mat4 rest{};
    float contact[3]{};
    bool aligned=false;
    bool ready=false, firing=false;
    Mat4 Adjustment(const Mat4& current,unsigned now)
    {
        if (!ready || !firing || now-shot>=180) {
            rest=current;
            ready=true; firing=false;
            return Identity();
        }
        const Mat4 back=Mul(InverseRigid(current),rest);
        float d[3];
        for(int i=0;i<3;++i) d[i]=rest.m[3][i]-current.m[3][i];
        if (!(Length3(d)<24.f) || !(back.m[0][0]+back.m[1][1]+back.m[2][2]>2.3f))
            return Identity();
        const float fade=std::min(1.f,(180.f-float(now-shot))/70.f);
        return melee::BlendAt(Identity(),back,current.m[3],.35f*fade);
    }
};
SupportMotion g_supportMotion;

void StabilizeSupport(const DrawCall& call,const DrawInfo& info)
{
    auto& motion=g_supportMotion;
    if (call.numVertices!=844 || call.primitiveCount!=633 || motion.frame==g_frameNo) return;
    const auto item=gamestate::CurrentWeapon();
    if (!item || !g.twoHandGrip || !g_leftGripOnGun || !g.handValid[0] || g.dualWeapon ||
        g_freezeArms || g_melee.Visible() || rifle::LeverLatched()) { motion={}; return; }
    if (item!=motion.item || g_frameNo-motion.frame>4) motion={};
    for (int s=0;s<State::kBoneSlots;++s) {
        const auto* c=info.centroid[s];
        if (!(info.mask & (1u<<s)) || std::fabs(c[0]-30.7f)>.5f ||
            std::fabs(c[1]-1.8f)>.5f || std::fabs(c[2]+69.3f)>.5f) continue;
        float b[12];
        MoveBone(g.slots[s].raw,b,g.frameCamera);
        if (!LooksRigid(b)) return;
        Mat4 palm=Identity();
        BonePoint(b,c,palm.m[3]);
        for (int k=0;k<3;++k) for (int j=0;j<3;++j) palm.m[k][j]=b[4*j+k];
        if (!Normalize3(palm.m[0]) || !Normalize3(palm.m[1])) return;
        Cross3(palm.m[0],palm.m[1],palm.m[2]);
        if (!Normalize3(palm.m[2])) return;
        Cross3(palm.m[2],palm.m[0],palm.m[1]);
        motion.item=item;
        motion.frame=g_frameNo;
        const Mat4 delta=motion.Adjustment(palm,GetTickCount());
        if (motion.firing) {
            const Mat4 correction=Mul(Mul(g.frameCamera,delta),InverseRigid(g.frameCamera));
            for(int h=0;h<2;++h) {
                g.handXform[h]=Mul(correction,g.handXform[h]);
                g.armXform[h]=Mul(correction,g.armXform[h]);
            }
        }
        // Use the same visual offset as the wrapped pose for the fallback
        // palm. Store it in the right palm frame so it rides the kick.
        const bool pump=shotgun::Supporting();
        if (rifle::Held() || pump) for(int j=0;j<State::kBoneSlots;++j) {
            const auto* centre=info.centroid[j];
            if (!(info.mask & (1u<<j)) || std::fabs(centre[0]-kPalmBind[0][0])>.5f ||
                std::fabs(centre[2]-kPalmBind[0][2])>.5f) continue;
            if (!motion.aligned && !pump) {
                float at[3];
                D3DMATRIX support;
                if (rifle::SupportFrame(support))
                    std::memcpy(at,support.m[3],sizeof at);
                else
                    rifle::SupportPoint(at);
                for(int i=0;i<3;++i) at[i]+=GetConfig().gunOffset[i];
                TransformPoint(at,InverseRigid(palm),motion.contact);
                motion.aligned=true;
            }
            float raw[3],actual[3],goal[3];
            // Align the inside surface of the glove, not its padded centre.
            float contact[3]={centre[0],centre[1],centre[2]};
            const float thickness=centre[1]-info.boxMin[j][1];
            if (info.refs[j] && thickness>.5f && thickness<7.f)
                contact[1]=info.boxMin[j][1];
            BonePoint(g.slots[j].raw,contact,raw);
            TransformPoint(raw,g.armXform[0],actual);
            const Mat4 toWorld=Mul(Mul(palm,InverseRigid(g.frameCamera)),g.handXform[1]);
            if (pump) {
                float at[3];
                shotgun::SupportPoint(at);
                TransformPoint(at,Mul(g.localFromHand[1],InverseRigid(g.frameRender)),goal);
            } else TransformPoint(motion.contact,toWorld,goal);
            for(int i=0;i<3;++i) {
                g.armXform[0].m[3][i]+=goal[i]-actual[i];
                g.handXform[0].m[3][i]+=goal[i]-actual[i];
            }
            break;
        }
        return;
    }
}

// Called after classifying the draw, so even a new camera angle cannot
// change which hand owns a model midway through a native swing.
static bool PoseFirstPerson(const UploadFn& upload, const DrawCall* call, const DrawInfo* info,
                            const float posed[][3], float modelX, bool nativeMelee);


bool BeforeDraw(const UploadFn& upload, const DrawCall* call)
{
    g_clawCuffTriangles=0;
    g_lastClawDraw=false;
    g_lastFromTemplate = false;
    g_lastMatchesGlove = false;
    g_patchUvValid = false;
    g_drawStage = 1;
    if (!call || !call->device || call->type != D3DPT_TRIANGLELIST)
    {
        g_bonesSinceDraw = false;
        g_pairMask = 0;
        return false;
    }
    g_drawStage = 2;
    if (!IsSkinDraw(call->device))
    {
        g_pairMask = 0;
        return false;
    }
    g_drawStage = 3;
    PairCharacterPose(*call, upload);
    const bool nativeScanner = g.active && !g.cinema && g.haveFrameCamera && g.posesValid &&
                               gamestate::HoldsScanner()==1 && gamestate::PlayerHasControl();
    const bool arms = ArmsActive() || nativeScanner;
    if (!arms && !body::WantsDraws())
        return false;
    bool anyNear = false;
    for (const auto& slot : g.slots)
        anyNear = anyNear || slot.close;
    // Discard can carry every bone outside the near box. Keep identifying
    // the paired meshes by bind geometry until the animation has finished.
    const bool playerHands=arms && !nativeScanner && !g.cinema;
    const bool none=playerHands && wheel::Unarmed();
    const unsigned emptySides=playerHands && !none ? muzzle::EmptyPairHands() : 0u;
    const bool paired=playerHands && gamestate::HoldsWeaponType("Dual Shotguns");
    // Material identity is a property of the bind mesh, even when the game's
    // camera or the controller moves its animated bones out of the hand box.
    const bool gloveSize = gamestate::ResponderGlovesSelected() &&
        (call->numVertices == 844 || call->numVertices == 654 || call->numVertices == 46);
    const bool sniperPlayer=playerHands && gamestate::HoldsWeaponType("Sniper Rifle");
    const bool mesonPlayer=playerHands && gamestate::HoldsWeaponType("Meson Cannon");
    if (!anyNear && !gloveSize && !emptySides && !paired && !sniperPlayer && !mesonPlayer &&
        !(none && (shotgun::Held() || gamestate::HoldsWeaponType("BBG"))))
        return false;
    g_drawStage = 4;
    const DrawInfo* info = AnalyseDraw(*call);
    if (!info || !info->valid)
        return false;
    g_drawStage = 5;
    // None keeps the weapon equipped in the engine. Its barrel can
    // extend outside the camera box before the generic hide path runs.
    if (info->StowedLongGun(none)) {
        static bool logged=false;
        if (!logged && info->bbgPart==bbg::Part::Barrel) {
            VR_LOG_INFO("BBG: hid the extended barrel while None is selected.");
            logged=true;
        }
        g_skipDraw=true;
        return true;
    }
    const auto part=info->shotgunDraw;
    const unsigned side=part==shotgun::Part::DualLeft ? 1u : part==shotgun::Part::DualRight ? 2u : 0u;
    // The native discard can briefly draw the single model after the pair.
    if ((emptySides & side) || (paired && side && !g.handValid[side==1 ? 0 : 1]) ||
        (none && part!=shotgun::Part::Other && (side || shotgun::Held()))) {
        g_skipDraw=true;
        return true;
    }
    if (call->numVertices == 46 && call->primitiveCount == 60)
    {
        int first = -1;
        for (int hand=0;hand<2;++hand)
        {
            const auto& bounds = info->patchUv[hand];
            const float width = bounds[2]-bounds[0], height = bounds[3]-bounds[1];
            if (width < .0001f || height < .0001f) continue;
            g_patchUv[hand][0] = bounds[0]; g_patchUv[hand][1] = bounds[1];
            g_patchUv[hand][2] = 1.f/width; g_patchUv[hand][3] = 1.f/height;
            first = hand;
        }
        if (first >= 0)
        {
            const auto& other = info->patchUv[1-first];
            if (other[2]-other[0] < .0001f || other[3]-other[1] < .0001f)
                std::memcpy(g_patchUv[1-first],g_patchUv[first],sizeof(g_patchUv[first]));
            g_patchUvValid = true;
        }
    }
    if (gamestate::ResponderGlovesSelected() && call->numVertices <= 900)
        g_lastMatchesGlove = MatchesGloveTemplate(*call,*info);
    if (none && g_lastMatchesGlove &&
        GetConfig().body==BodyMode::HazmatResponder && DrawFromTemplate(*call,*info,upload))
        return true;
    const bool bbgPlayer=playerHands && !none && gamestate::HoldsWeaponType("BBG");
    const bool trackedGlove=(paired || emptySides || bbgPlayer || sniperPlayer || mesonPlayer) && g_lastMatchesGlove;
    // The responder supplies these two sleeves. A fast animation can
    // take them outside the usual rig test and expose the stock sleeves.
    const bool replacedSleeve=(paired || sniperPlayer) && body::ReplacesSleeves() && !side &&
        ((call->numVertices==340 && call->primitiveCount==310) ||
         (call->numVertices==383 && call->primitiveCount==397));
    // Bind hashes identify player sections even when animated bones
    // cross the centre or leave the hand box.
    const bool pairedPart=paired && side;
    const bool sniperPart=sniperPlayer && SniperSection(info->rifleDraw);
    const bool ownedSection=pairedPart || replacedSleeve || sniperPart || (mesonPlayer && info->mesonPart);
    g_drawStage = 6;
    if (ownedSection && !anyNear) { g_skipDraw=true; return true; }
    g_drawStage = 7;
    if (!anyNear && !trackedGlove)
        return false;
    g_drawStage = 8;
    if (!arms)
    {
        ReportBodyDraw(*call, *info);   // cut scenes: every close character is a candidate
        return false;
    }

    const bool nativeMelee = g_melee.Visible() && !nativeScanner;
    const bool mutant = arms && !nativeScanner && gamestate::HoldsMutation();
    const auto mutantRest = mutant ? g_mutantRest.find(info) : g_mutantRest.end();
    const bool knownMutant = mutant && (info->clawHash || IsPlayerArmMesh(*call) ||
        (mutantRest != g_mutantRest.end() && mutantRest->second.item == g_mutantWeapon));

    // No weapon in hand (after the opening cutscene, through decontamination): every
    // first-person draw is hidden (below), but the player's own sleeves and gloves
    // could stay unrecognised for a long time (the follow test needs the camera to
    // move) and were drawn where the game poses them, around and behind the head:
    // "artifacts above both shoulders". Hidden at once: the player's arm meshes, and
    // any skinned mesh whose bones all sit within 1 m behind the game camera.
    if (gamestate::Valid() && !gamestate::HasWeapon() && !g.cinema)
    {
        bool own = IsPlayerArmMesh(*call);
        if (!own)
        {
            own = true;
            for (int s = 0; s < State::kBoneSlots && own; ++s)
            {
                if (!(info->mask & (1u << s)))
                    continue;
                const State::BoneSlot& slot = g.slots[s];
                const float* b = slot.raw;
                const float* c = info->centroid[s];
                const float world[3] = { b[0] * c[0] + b[1] * c[1] + b[2] * c[2] + b[3],
                                         b[4] * c[0] + b[5] * c[1] + b[6] * c[2] + b[7],
                                         b[8] * c[0] + b[9] * c[1] + b[10] * c[2] + b[11] };
                float p[3];
                TransformPoint(world, g.frameCamera, p);
                own = slot.close && p[2] < 0.0f && Length3(p) < 100.0f;
            }
        }
        // One suit (the pistol suit): the gloves are drawn in the recorded pistol pose.
        if (own && info->twoArmed && IsGloveDraw(*call) && GetConfig().body == BodyMode::HazmatResponder &&
            DrawFromTemplate(*call, *info, upload))
            return true;
        if (own)
        {
            NoteTemplateGap(*call, info->twoArmed);
            ++g_noWeaponLeftovers;
            g_skipDraw = true;
            return true;
        }
    }

    // First person: every bone the draw uses is ours and its part of the mesh
    // is right in front of the eyes (rules out characters walking past).
    g_drawStage = 9;
    float posed[State::kBoneSlots][3];
    float modelX = 0.0f;
    float camMean[3] = {}, worldMean[3] = {}, weightSum = 0.0f;
    const float* outsideFirstPersonBox = nullptr;
    for (int s = 0; s < State::kBoneSlots; ++s)
    {
        if (!(info->mask & (1u << s)))
            continue;
        const State::BoneSlot& slot = g.slots[s];
        if (!slot.close && ownedSection) {
            g_skipDraw=true; // never replay stale constants in the native pose
            return true;
        }
        if (!slot.close && !trackedGlove)
        {
            const float boneAt[3] = { slot.raw[3], slot.raw[7], slot.raw[11] };
            LogRejected(*call, "a bone is far from the camera", boneAt, 0);
            ReportBodyDraw(*call, *info);
            return false;
        }
        const float* b = slot.raw;
        const float* c = info->centroid[s];
        const float world[3] = { b[0] * c[0] + b[1] * c[1] + b[2] * c[2] + b[3],
                                 b[4] * c[0] + b[5] * c[1] + b[6] * c[2] + b[7],
                                 b[8] * c[0] + b[9] * c[1] + b[10] * c[2] + b[11] };
        TransformPoint(world, g.frameCamera, posed[s]);
        if (!outsideFirstPersonBox && !InFirstPersonBox(posed[s]) && !IsPlayerArmMesh(*call) &&
            !(info->twoArmed && !gamestate::HasWeapon() && Length3(posed[s]) < 150.0f))
            outsideFirstPersonBox = posed[s];
        const float w = info->weight[s] > 0.0f ? info->weight[s] : 1e-3f;
        for (int k = 0; k < 3; ++k)
        {
            camMean[k]   += w * posed[s][k];
            worldMean[k] += w * world[k];
        }
        weightSum += w;
        if (!slot.close) g_drawFarBone = true;
        // The model's +X axis seen in the view (+ = toward the left)
        const float axis[3] = { b[0], b[4], b[8] };
        modelX += info->weight[s] * g.hand *
                  (axis[0] * g.frameCamera.m[0][0] + axis[1] * g.frameCamera.m[1][0] + axis[2] * g.frameCamera.m[2][0]);
    }
    // Is it really the first-person rig, or a character standing close in
    // front (an NPC's arm, an NPC seen up close)? The rig moves with the game
    // camera; everything else stays where it is in the world.
    if (weightSum > 0.0f)
        for (int k = 0; k < 3; ++k)
        {
            camMean[k] /= weightSum;
            worldMean[k] /= weightSum;
        }
    // A sweep can leave the idle hand box, cross the screen centre and
    // briefly disappear. Keep ownership of confirmed draws during that
    // motion. Never train the normal camera-follow test on an attack.
    const bool knownPart = nativeMelee &&
        (IsPlayerArmMesh(*call) || g_lastMatchesGlove ||
         (gloveSize && call->numVertices==46 && call->primitiveCount==60) ||
         (info->heldModel==g_melee.item && info->firstPersonFrame && g_frameNo-info->firstPersonFrame<180) ||
         (info->rifleDraw!=RifleDraw::Other && (rifle::Held() || gamestate::HoldsWeaponType("Dual SMP Rifles"))) ||
         (info->shotgunDraw!=shotgun::Part::Other && (shotgun::Held() || gamestate::HoldsWeaponType("Dual Shotguns"))));
    // BBG firepoint is 86.81 cm forward in FP_WPN_BBG.ANIM. With the
    // game's hand offset the extended barrel crosses the 100 cm camera
    // box. Only exact first-person BBG sections get the extra reach.
    const bool bbgPart=bbgPlayer && info->bbgPart!=bbg::Part::None && Length3(camMean)<180.f;
    const bool rig = bbgPart || ownedSection || trackedGlove || knownPart || knownMutant || (!outsideFirstPersonBox &&
        (nativeMelee || (mutant && g_mutantSwing) ? g_rigMeshes.count(RigMeshKey(*call))!=0 :
         IsFirstPersonRig(info,*call,camMean,worldMean)));
    if (nativeScanner)
    {
        // Use each live animated bone, including the separate display pass. No
        // mesh capture, template hand pose, or controller IK on the scanner.
        // The existing retail scanner was measured at 19..30 cm from the eyes.
        // A new buffer can appear before the usual camera-follow test settles.
        const bool devicePart = !info->twoArmed && !outsideFirstPersonBox &&
            camMean[2] > 5.f && camMean[2] < 46.f && std::fabs(camMean[0]) < 27.f &&
            camMean[1] > -35.f && camMean[1] < 12.f && call->numVertices <= 400;
        const bool glovePatch = gloveSize && call->numVertices==46 && call->primitiveCount==60 && info->twoArmed;
        if (!rig && !IsPlayerArmMesh(*call) && !glovePatch && !devicePart)
        {
            ReportBodyDraw(*call,*info);
            return false;
        }
        D3DMATRIX nativeToHead;
        if (!GetScannerTransform(&nativeToHead)) return false;
        Mat4 t = FromD3D(nativeToHead);
        const Mat4 headT = t;
        // v0.1.51 (user, Dec 19: scanner 40% larger). The device parts (not
        // the gloves or sleeves) grow around one pivot per frame: the main
        // body bone's origin, the weapon's attach point in the hand, kept in
        // game camera space from the largest device draw of the last frame.
        static float nextPivot[3]{};
        static Mat4 nextBody{};
        static bool nextValid=false;
        static unsigned pivotFrame=0, bestVertices=0;
        float (&pivotCam)[3]=g_scannerPivotCam;
        bool& pivotValid=g_scannerPivotValid;
        if (pivotFrame!=g_frameNo) {
            pivotFrame=g_frameNo;
            if (nextValid) {
                // Settled: the body has stayed within 0.5 cm of a reference
                // point (camera space) since g_scanStillSince.
                static float still[3]{};
                const float dx=nextPivot[0]-still[0], dy=nextPivot[1]-still[1], dz=nextPivot[2]-still[2];
                if (!pivotValid || dx*dx+dy*dy+dz*dz>.25f) {
                    std::memcpy(still,nextPivot,sizeof still);
                    g_scanStillSince=GetTickCount();
                }
                std::memcpy(pivotCam,nextPivot,sizeof pivotCam);
                g_scanBodyCam=nextBody;
                pivotValid=true;
            }
            nextValid=false;
            bestVertices=0;
        }
        // Option B plays the original animation at its own size from the equip pose.
        const bool forearm = GetConfig().scannerForearm;
        const bool scaledPart = !info->twoArmed && !IsPlayerArmMesh(*call) && !gloveSize &&
                                call->numVertices!=482 && !g_lastMatchesGlove;
        g_scannerDeviceDraw = scaledPart && !forearm;   // v0.1.75 (hooks.cpp: arm-textured doors)
        if (scaledPart) {
            int body=-1;
            for (int s=0;s<State::kBoneSlots;++s)
                if ((info->mask & (1u<<s)) && (body<0 || info->weight[s]>info->weight[body])) body=s;
            if (body>=0 && call->numVertices>bestVertices) {
                // v0.1.56: the pivot is the mesh's own centre in the game view
                // (camMean: weighted bone centres), not the body bone's origin,
                // which lies ~60 cm away (51, -35, -31 cm in the v0.1.55 log):
                // growing about it pushed the scanner ~25 cm sideways.
                const float* r=g.slots[body].raw;
                std::memcpy(nextPivot,camMean,sizeof nextPivot);
                nextBody=Mul(BoneMat(r),g.frameCamera);
                for (int k=0;k<3;++k) nextBody.m[3][k]=camMean[k];   // the body's turn, placed at the mesh centre
                nextValid=true;
                bestVertices=call->numVertices;
            }
            // v0.1.57: each part is locked to the left forearm (size and
            // eject included); hidden until the anchor, unless the left
            // controller isn't tracked (then the old headset placement).
            Mat4 partCam=Identity(), lock;
            if (body>=0) {
                partCam=Mul(BoneMat(g.slots[body].raw),g.frameCamera);
                for (int k=0;k<3;++k) partCam.m[3][k]=camMean[k];
                NoteScannerPart(info,call->numVertices,partCam);
            }
            if (body>=0 && ScannerPartTransform(info,&partCam,lock))
                t=lock;
            else if (!forearm)
                t=Mul(g.frameCamera,OriginalAnchor(true));   // boot clip at the same anchor as the sleeve
            else if (g.handValid[0]) {
                g_skipDraw=true;
                return true;
            }
            else if (pivotValid) {
                t=Mul(ScannerGrow(),t);
                static bool logged=false;
                if (!logged) VR_LOG_INFO("Scanner: drawn %.0f%% larger around its grip (pivot %.1f, %.1f, %.1f cm in the game view).",
                                         (kScannerScale-1.f)*100.f,pivotCam[0],pivotCam[1],pivotCam[2]);
                logged=true;
            }
        }
        // v0.1.59: the native left palm, the reference for the boot-up clip.
        if (forearm && !scaledPart && call->numVertices==844 && call->primitiveCount==633)
            for (int s=0;s<State::kBoneSlots;++s) {
                if (!(info->mask & (1u<<s))) continue;
                const float* c=info->centroid[s];
                if (std::fabs(c[0]-kPalmBind[0][0])<.5f && std::fabs(c[1]-kPalmBind[0][1])<.5f &&
                    std::fabs(c[2]-kPalmBind[0][2])<.5f) {
                    NoteScannerPalm(Mul(BoneMat(g.slots[s].raw),g.frameCamera));
                    break;
                }
            }
        g.lastArmsTick = GetTickCount();
        info->firstPersonFrame = g_frameNo;
        // Keep identifying the native sleeve texture for the fallback path.
        const bool sleeveDraw = info->chains[0].valid || info->chains[1].valid;
        const bool hazmatScanner = GetConfig().scannerOnArm && GetConfig().body == BodyMode::HazmatResponder;
        const bool gameLeftSleeve = !forearm && info->chains[0].valid && (hazmatScanner || body::ReplacesSleeves());
        g_scannerSleeveDraw = gameLeftSleeve;
        g_scannerHousingDraw = !forearm && hazmatScanner && info->scannerHousing;
        if (gameLeftSleeve && hazmatScanner) {
            // Use the very same boot/hold transform as the animated glove. The
            // forearm's -X axis carries roll even when the elbow is straight.
            const ArmChain& ch = info->chains[0];
            Mat4 leftNow = headT;
            if (!ScannerLeftArmTransform(leftNow)) leftNow = Mul(g.frameCamera, OriginalAnchor(false));
            D3DMATRIX forearmWorld{};
            ToD3D(Mul(BoneMat(g.slots[ch.fore].raw),leftNow),&forearmWorld);
            if (hazmat::UseScannerSleeve(info->scannerArm ? &forearmWorld : nullptr)) {
                g_skipDraw = true;
                return true;
            }
        }
        if (body::ReplacesSleeves() && sleeveDraw && !gameLeftSleeve)
        {
            g_skipDraw = true;
            return true;
        }
        // v0.1.74 (user: remove the compartment doors that animate and extend
        // outward; their colour doesn't match the suit arm). They are a
        // separate left-side draw of the game's arm rig (not the recoloured
        // sleeve, not the scanner device, not a glove).
        if (!forearm && !scaledPart && !sleeveDraw && !g_scannerHousingDraw && !gloveSize && !g_lastMatchesGlove &&
            call->numVertices!=844 && body::ReplacesSleeves()) {
            bool allLeft=true;
            for (int s=0;s<State::kBoneSlots;++s)
                if ((info->mask & (1u<<s)) && info->centroid[s][0]>=0.f) { allLeft=false; break; }
            if (allLeft) {
                static unsigned loggedDoors[4]{};
                bool seen=false;
                for (unsigned v:loggedDoors) seen=seen || v==call->numVertices;
                for (unsigned& v:loggedDoors) if (!seen && !v) { v=call->numVertices; seen=true;
                    VR_LOG_INFO("Scanner: hid a left arm-rig piece (%u verts / %u tris), the forearm compartment doors.",
                                call->numVertices,call->primitiveCount); }
                g_skipDraw=true;
                return true;
            }
        }
        Mat4 leftArm = headT;
        if (!scaledPart && !ScannerLeftArmTransform(leftArm))
            leftArm = forearm ? Mul(headT, ScannerShiftWorld()) : Mul(g.frameCamera, OriginalAnchor(false));
        if (!scaledPart && g_scannerHousingDraw) ShiftScannerMount(leftArm);
        for (int s=0; s<State::kBoneSlots; ++s)
        {
            if (!(info->mask & (1u<<s))) continue;
            auto& slot = g.slots[s];
            float moved[12];
            // The left arm and device share the equip or controller anchor.
            // The right hand keeps its original headset transform.
            const bool leftHand = info->centroid[s][0]<0.f;
            const Mat4& bone = scaledPart ? t : (leftHand ? leftArm : headT);
            MoveBone(slot.raw,moved,bone);
            // PRELOAD lists 2 and 3 have one rigid bone each. Reuse its
            // final transform, including the existing boot/hold adjustment.
            if (g_scannerHousingDraw && (call->numVertices==117 || call->numVertices==111) &&
                info->mask == (1u<<s))
            {
                D3DMATRIX coverWorld{};
                ToD3D(BoneMat(moved),&coverWorld);
                if (hazmat::UseScannerCover(call->numVertices==117 ? 0u : 1u,coverWorld))
                {
                    g_skipDraw = true;
                    return true;
                }
            }
            if (gameLeftSleeve && !leftHand) std::fill_n(moved,12,0.f);   // under the suit's right arm
            upload(static_cast<UINT>(s)*kBoneRegisters,moved,kBoneRegisters);
            slot.applied = -2;
            NoteGloveHeel(*call,info->centroid[s],leftHand ? 0 : 1,moved);
        }
        static bool logged=false;
        if (!logged) VR_LOG_INFO("Scanner: drawing the live first-person animation.");
        logged=true;
        return true;
    }
    g_drawStage = 10;
    const bool hideUnproven = !outsideFirstPersonBox && HideUnproven();
    if (!rig)
    {
        if (outsideFirstPersonBox)
        {
            LogRejected(*call, "outside the area in front of the eyes", outsideFirstPersonBox, 0);
            NoteNotFirstPerson(info);
            ReportBodyDraw(*call, *info);
            return false;
        }
        if (hideUnproven && g_rigTracks[info].score > -8 && Length3(camMean) < 100.0f)
        {
            ++g_unprovenHidden;   // not proven either way yet: not shown in the game's own pose
            g_skipDraw = true;
            return true;
        }
        LogRejected(*call, "doesn't follow the camera (yet)", camMean, g_rigTracks[info].score);
        ReportBodyDraw(*call, *info);
        return false;
    }
    g_drawStage = 11;
    return PoseFirstPerson(upload,call,info,posed,modelX,nativeMelee);
}

Mat4 MutantBoneMatrix(const float* bone)
{
    Mat4 matrix = Identity();
    for (int row=0; row<4; ++row)
        for (int col=0; col<3; ++col)
            matrix.m[row][col] = bone[col*4+row];
    return matrix;
}

// Cancel the authored wrist sweep while keeping the native digit motion.
Mat4 MutantDigitPose(const Mat4& live,const Mat4& liveRoot,const Mat4& rest,
                    const Mat4& restRoot,const float centre[3],float weight)
{
    const Mat4 posed = Mul(Mul(live,InverseRigid(liveRoot)),restRoot);
    float from[3], to[3];
    TransformPoint(centre,rest,from);
    TransformPoint(centre,posed,to);
    const float delta[3] = {to[0]-from[0],to[1]-from[1],to[2]-from[2]};
    const float distance = Length3(delta);
    return melee::BlendAt(rest,posed,centre,weight*(distance > 4.f ? 4.f/distance : 1.f));
}

// Bones may be shared by multiple display lists. Restore the native uploads
// after drawing so a separate claw or cuff sees the same source pose.
// WPN_MUT_BINDPOSE.SKINGEOM, ONEOFTHM. The 486-triangle list uses
// forearm slot 0 and palm 1. Its remaining wrist ring blends them 23/77.
// The 458-triangle list uses slot 7 for the intact right cuff.
void NoteClawHeel(const DrawInfo& info)
{
    if (info.clawHash!=kClawLeft && info.clawHash!=kClawRight) return;
    const int h=info.clawHash==kClawRight;
    const int fore=h ? 7 : 0;
    if (!g.handValid[h] || !(info.mask&(1u<<fore)) || (!h && !(info.mask&2u))) return;
    const float seam[]={h ? 29.26f : -29.22f,.83f,h ? -61.34f : -63.70f};
    const auto& bone=g.slots[fore].raw;
    float heel[3],view[3];
    BonePoint(bone,seam,heel);
    if (!h) {
        float palm[3];
        BonePoint(g.slots[1].raw,seam,palm);
        for (int i=0;i<3;++i) heel[i]+=.77f*(palm[i]-heel[i]);
    }
    TransformPoint(heel,g.frameCamera,view);
    if (!(Length3(view)<150.f)) return;
    auto& sample=g.clawSample[h];
    sample.frame=g_frameNo;
    sample.item=g_mutantWeapon;
    std::memcpy(sample.view,view,sizeof view);
    if (!g.clawAligned[h]) return;
    // The same live heel and axis the armed suit uses for its wrist seal.
    TransformPoint(heel,g.armXform[h],g.clawWrist[h]);
    const float axis[]={h ? 3.9f : -3.9f,1.4f,-22.1f};
    float moved[12],dir[3];
    MoveBone(bone,moved,g.armXform[h]);
    for (int i=0;i<3;++i) dir[i]=Dot3(moved+4*i,axis);
    if (Normalize3(dir)) std::memcpy(g.clawAxis[h],dir,sizeof dir);
}

struct MutantPoseScope
{
    unsigned leftSlots = 0;
    FrozenPose live{};

    void Prepare(const DrawInfo& info,float sign,float split)
    {
        auto& rest = g_mutantRest[&info];
        if (rest.item != g_mutantWeapon)
        {
            rest = {};
            rest.item = g_mutantWeapon;
        }
        const bool sleeve = info.chains[0].valid || info.chains[1].valid;
        const bool attacking = g_mutantBlend.Visible();
        for (int slot=0; slot<State::kBoneSlots; ++slot)
        {
            const unsigned bit = 1u<<slot;
            if (!(info.mask & bit)) continue;
            const bool fresh = !(rest.pose.mask & bit);
            if (fresh && sign*info.centroid[slot][0] > (info.twoArmed ? split : 10.f))
                rest.leftSlots |= bit;
            const int hand = rest.leftSlots & bit ? 0 : 1;
            int& root = rest.root[hand];
            if (root < 0 || (fresh && info.weight[slot] > info.weight[root]))
                root = slot;
            if (!attacking || fresh)
                MoveBone(g.slots[slot].raw,rest.pose.rel[slot],g.frameCamera);
            rest.pose.mask |= bit;
        }
        leftSlots = rest.leftSlots;
        if (!attacking) return;

        live.mask = info.mask;
        for (int slot=0; slot<State::kBoneSlots; ++slot)
            if (live.mask & (1u<<slot))
                std::memcpy(live.rel[slot],g.slots[slot].raw,sizeof(live.rel[slot]));
        const Mat4 inverseView = InverseRigid(g.frameCamera);
        for (int slot=0; slot<State::kBoneSlots; ++slot)
        {
            if (!(live.mask & (1u<<slot))) continue;
            const int hand = leftSlots & (1u<<slot) ? 0 : 1;
            const int root = rest.root[hand];
            auto& raw = g.slots[slot].raw;
            const bool wrist=(info.clawHash==kClawLeft && (slot==0 || slot==1 || slot==18)) ||
                             (info.clawHash==kClawRight && (slot==7 || slot==18));
            if (sleeve || wrist || hand != g_mutantSwingHand || slot == root)
            {
                MoveBone(rest.pose.rel[slot],raw,inverseView);
                continue;
            }
            const Mat4 posed = MutantDigitPose(MutantBoneMatrix(live.rel[slot]),MutantBoneMatrix(live.rel[root]),
                MutantBoneMatrix(rest.pose.rel[slot]),MutantBoneMatrix(rest.pose.rel[root]),
                info.centroid[slot],g_mutantBlend.Weight());
            const Mat4 world = Mul(posed,inverseView);
            for (int row=0; row<3; ++row)
                for (int col=0; col<4; ++col)
                    raw[4*row+col] = world.m[col][row];
        }
    }

    // Each material has its own palette. Only the 486-triangle list uses
    // slot 0 for this wrist. The small lists use it for digits. Pin the
    // retained seam to the palm before sampling the sleeve end and axis.
    bool foreHeld=false;
    float foreSaved[12]={};
    void HoldLeftForearm(const DrawInfo& info)
    {
        if (info.clawHash!=kClawLeft || (info.mask&3u)!=3u) return;
        std::memcpy(foreSaved,g.slots[0].raw,sizeof foreSaved);
        std::memcpy(g.slots[0].raw,g.slots[1].raw,sizeof foreSaved);
        foreHeld=true;
    }

    ~MutantPoseScope()
    {
        if (foreHeld)
            std::memcpy(g.slots[0].raw,foreSaved,sizeof foreSaved);
        for (int slot=0; slot<State::kBoneSlots; ++slot)
            if (live.mask & (1u<<slot))
                std::memcpy(g.slots[slot].raw,live.rel[slot],sizeof(live.rel[slot]));
    }
};

static bool PoseFirstPerson(const UploadFn& upload, const DrawCall* call, const DrawInfo* info,
                            const float posed[][3], float modelX, bool nativeMelee)
{
    g.lastArmsTick = GetTickCount();   // the game draws its arms: not a camera takeover
    info->firstPersonFrame = g_frameNo;
    if (!ComputeHandXform())
        return false;
    ++g.fpDraws;
    const unsigned emptyHands=muzzle::EmptyPairHands();
    if (emptyHands) {
        const auto part=info->shotgunDraw;
        const unsigned side=part==shotgun::Part::DualLeft ? 1u : part==shotgun::Part::DualRight ? 2u : 0u;
        if (emptyHands & side) {
            g_skipDraw=true;
            return true;
        }
        if (g_lastMatchesGlove) CheckTemplateWrists();
        // v0.1.46 (user, Dec 19: left dual shotgun empty, right loaded: the
        // left glove rendered wrong). A draw made only of left-glove bones is
        // drawn whole from the empty-hand template, exactly as with None, so
        // no bone is left in the game's gun-gripping rest pose.
        if ((emptyHands & 1u) && !(emptyHands & 2u) && g_lastMatchesGlove &&
            GetConfig().body == BodyMode::HazmatResponder && g.handValid[0]) {
            LoadTemplate();
            int known = 0, unknown = 0, rightBones = 0;
            for (int s = 0; s < State::kBoneSlots; ++s) {
                if (!(info->mask & (1u << s))) continue;
                const TemplateBone* b = FindTemplate(*call, info->centroid[s]);
                if (!b) ++unknown;
                else if (b->hand) ++rightBones;
                else ++known;
            }
            static bool loggedDraw[4]{};
            const int kind = unknown ? 1 : rightBones ? (known ? 2 : 3) : 0;
            if (!loggedDraw[kind]) {
                loggedDraw[kind] = true;
                VR_LOG_INFO("Dual shotguns: left gun empty, glove draw %u verts / %u tris: %d left template bones, "
                            "%d right, %d unknown%s.", call->numVertices, call->primitiveCount, known, rightBones, unknown,
                            kind == 0 ? " (drawn as the empty-hand glove)" : "");
            }
            if (known && !unknown && !rightBones && DrawFromTemplate(*call, *info, upload))
                return true;
        }
    }
    // Without an equipped item, use the normal empty-hand pose.
    if (wheel::Unarmed() || (gamestate::Valid() && !gamestate::HoldsGun()))
    {
        // The pistol avatar's gloves, when recorded; otherwise the suit's own gloves.
        if (info->twoArmed && IsGloveDraw(*call) && GetConfig().body == BodyMode::HazmatResponder &&
            DrawFromTemplate(*call, *info, upload))
            return true;
        if (info->twoArmed)
            NoteTemplateGap(*call, true);
        g_skipDraw = true;
        return true;
    }
    const bool mutantRig = g_mutantClaws;
    g_lastClawDraw = mutantRig && info->clawHash!=0;
    if (mutantRig && info->clawHash==kClawLeft && (body::ReplacesSleeves() || GetConfig().floatingHands))
    {
        // The first 17 triangles join the rear ring at Z -60 to the
        // palm seam at -63.7. No remaining triangle touches the rear ring.
        g_clawCuffTriangles=17;
        static bool logged=false;
        if (!logged) VR_LOG_INFO("Mutant: trimmed the left strip and locked the remaining cuff and sleeve axis to the palm.");
        logged=true;
    }
    const bool bbgHeld=gamestate::HoldsWeaponType("BBG");
    const bool mesonHeld=gamestate::HoldsWeaponType("Meson Cannon");
    if (!mutantRig && !bbgHeld && !mesonHeld && info->twoArmed && gamestate::ResponderGlovesSelected()) StabilizeSupport(*call,*info);
    if (info->twoArmed)
    {
        if (!nativeMelee && (!mutantRig || !g_mutantBlend.Visible()) &&
            (!gamestate::ResponderGlovesSelected() || info->chains[0].valid || info->chains[1].valid))
            g.modelSign += 0.1f * ((modelX >= 0.0f ? 1.0f : -1.0f) - g.modelSign);
        if (g.twoHandGrip)
            ++g.gripDraws;
    }
    float sign = g.modelSign >= 0.0f ? 1.0f : -1.0f;
    if (mutantRig && (info->clawHash || IsPlayerArmMesh(*call)))
        sign = -1.f; // the retail first-person sleeve's left wrist has negative bind X
    if (nativeMelee && gamestate::ResponderGlovesSelected() && info->twoArmed)
        sign = -1.f; // bind-space side stays fixed when the hands cross
    // In the pickup log the left sleeve wrist has bind X -36 cm and the
    // right +36 cm. Match glove bones to those sides even on the first draw,
    // before a sleeve has contributed to modelSign.
    if (gamestate::ResponderGlovesSelected() && info->twoArmed &&
        !info->chains[0].valid && !info->chains[1].valid &&
        (call->numVertices == 844 || call->numVertices == 654))
    {
        sign = -1.0f;
        static bool logged = false;
        if (!logged)
        {
            VR_LOG_INFO("Hazmat avatar: weapon gloves follow their matching sleeve wrists.");
            logged = true;
        }
    }
    const float split = GetConfig().armSplit;

    // The game's reload animation after a hand-inserted magazine: keep the
    // arms and gun in the pose they had just before it (relative to the camera).
    if (!nativeMelee && !mutantRig)
    {
        FrozenPose& frozen = g_frozen[info];
        if (g_freezeArms || g_deathRig.active)
        {
            const Mat4 worldFromCamera = InverseRigid(g.frameCamera);
            for (int s = 0; s < State::kBoneSlots; ++s)
                if ((info->mask & frozen.mask) & (1u << s))
                {
                    MoveBone(frozen.rel[s], g.slots[s].raw, worldFromCamera);
                    g.slots[s].applied = -1;
                }
            ++g_frozenDraws;
        }
        else
        {
            for (int s = 0; s < State::kBoneSlots; ++s)
                if (info->mask & (1u << s))
                {
                    MoveBone(g.slots[s].raw, frozen.rel[s], g.frameCamera);
                    frozen.mask |= 1u << s;
                }
        }
    }
    if ((bbgHeld && info->bbgPart!=bbg::Part::None) || (mesonHeld && info->mesonPart)) {
        // Preserve each original bone's movement. Apply the same right-hand
        // transform to every list, even the small covers and outboard vents.
        if (mesonHeld && g.eye==0 && !info->mesonXyz.empty()) {
            // Learn the handle fit from the native idle pose (game camera space).
            float live[12];
            MoveBone(g.slots[0].raw,live,g.frameCamera);
            const bool idle=gamestate::PlayerAnimationState()==2;   // ANIM_STATE_IDLE
            if (g_meson.Note(gamestate::CurrentWeapon(),g_frameNo,idle,call->numVertices==371,live,
                             info->mesonXyz.data(),info->mesonXyz.size()/3,GetConfig().gunOffset,MesonSettings())) {
                const auto& fit=g_meson.fit;
                VR_LOG_INFO("Meson: handle fitted on a %.0f cm body; underside (%.1f, %.1f, %.1f) cm from the grip anchor, "
                            "support %.1f cm ahead (half width %.1f cm).",fit.length,fit.attach[0],fit.attach[1],fit.attach[2],
                            fit.support[2]-(fit.attach[2]+fit.shift[2]),fit.supportHalfWidth);
            }
        }
        float moved[12];
        MoveBone(g.slots[0].raw,moved,g.handXform[1]);
        if (mesonHeld && info->mesonPart && MesonHandleActive()) {
            // One solid piece with the handle: remove the native gun motion
            // (rig lag, sway, fire clip) by returning the body to its fitted
            // rest pose. Every list keeps its motion relative to the body.
            float live[12];
            MoveBone(g.slots[0].raw,live,g.frameCamera);
            if (call->numVertices==371 && LooksRigid(live)) {
                std::memcpy(g_mesonBodyLive,live,sizeof live);
                g_mesonBodyKnown=true;
            }
            if (g_mesonBodyKnown && LooksRigid(g_meson.restBody)) {
                auto rows=[](const float* b) {
                    Mat4 m=Identity();
                    for (int i=0;i<3;++i) {
                        for (int j=0;j<3;++j) m.m[j][i]=b[i*4+j];
                        m.m[3][i]=b[i*4+3];
                    }
                    return m;
                };
                const Mat4 pin=Mul(Mul(Mul(g.frameCamera,InverseRigid(rows(g_mesonBodyLive))),rows(g_meson.restBody)),
                                   g_mesonSeat);
                MoveBone(g.slots[0].raw,moved,pin);
                static bool logged=false;
                if (!logged) VR_LOG_INFO("Meson: gun pinned to the handle as one piece (native sway and rig lag removed).");
                logged=true;
            }
        }
        if (info->bbgPart==bbg::Part::Body) NoteBbgBody(moved);
        if (info->bbgPart==bbg::Part::Barrel) {
            static bool logged=false;
            if (!logged) VR_LOG_INFO("BBG: barrel and covers follow the same right grip as the receiver.");
            logged=true;
        }
        upload(0,moved,kBoneRegisters);
        g.slots[0].applied=-2;
        info->heldModel=gamestate::CurrentWeapon();
        info->leftSlots=0;
        ++g.bonesMoved;
        return true;
    }
    MutantPoseScope mutantPose;
    if (mutantRig)
    {
        mutantPose.Prepare(*info,sign,split);
        if (g_clawCuffTriangles) mutantPose.HoldLeftForearm(*info);
        NoteClawHeel(*info);
    }

    // Arm IK for the sleeves: their upper-arm / forearm bones get their own transforms.
    Mat4     ikXform[State::kBoneSlots];
    unsigned ikMask = 0;
    if (GetConfig().armIK && info->twoArmed)
    {
        for (int k = 0; k < 2; ++k)
        {
            const ArmChain& chain = info->chains[k];
            if (!chain.valid)
                continue;
            const int hand = mutantRig ? ((mutantPose.leftSlots & (1u<<chain.fore)) ? 0 : 1) :
                (sign * info->centroid[chain.fore][0] > split ? 0 : 1);
            Mat4 upperX, foreX;
            // The arm's bind-space shoulder and wrist (FloatingHands folds sleeve pieces at the wrist).
            std::memcpy(g_bindShoulder[hand], chain.S, sizeof(chain.S));
            std::memcpy(g_bindWrist[hand], chain.W, sizeof(chain.W));
            g_bindArmValid[hand] = true;
            if (SolveArm(chain, hand, upperX, foreX))
            {
                ikXform[chain.upper] = upperX;
                ikXform[chain.fore]  = foreX;
                ikMask |= (1u << chain.upper) | (1u << chain.fore);
            }
            if (!g_loggedChains)
                VR_LOG_INFO("Arm IK: %s arm: upper arm bone %d (%.1f cm), forearm bone %d (%.1f cm) | bind shoulder (%.1f, %.1f, %.1f) "
                            "elbow (%.1f, %.1f, %.1f) wrist (%.1f, %.1f, %.1f) | sleeve radius %.1f / %.1f / %.1f cm",
                            hand == 0 ? "left" : "right", chain.upper, chain.upperLength, chain.fore, chain.foreLength,
                            chain.S[0], chain.S[1], chain.S[2], chain.E[0], chain.E[1], chain.E[2], chain.W[0], chain.W[1], chain.W[2],
                            chain.radius[0], chain.radius[1], chain.radius[2]);
        }
        if (info->chains[0].valid || info->chains[1].valid)
            g_loggedChains = true;
    }
    // The body (an NPC's model) draws its own arms to these wrists: the game's
    // sleeves are not drawn (the hands and the gun still are).
    // FloatingHands=1: no sleeves at all, only the game's hands on the controllers.
    // Small native arm sections may lack a complete IK chain. The suit
    // supplies the sleeve, so keep only the five verified claw lists on this rig.
    if (mutantRig && !info->clawHash && (body::ReplacesSleeves() || GetConfig().floatingHands))
    {
        g_skipDraw=true;
        return true;
    }
    if ((ikMask || (nativeMelee && (info->chains[0].valid || info->chains[1].valid))) &&
        (body::ReplacesSleeves() || GetConfig().floatingHands))
        g_skipDraw = true;

    // The hands (a both-arms mesh with many bones, not a sleeve): with a weapon,
    // their pose is recorded; with none, that recorded pose replaces the game's
    // (see HandRecord). Without a record yet, each hand is moved (not turned) to
    // where the weapon pose holds it.
    float handPose[State::kBoneSlots][12];
    unsigned handMask = 0;
    if (!nativeMelee)
    {
        int bones = 0;
        for (int s = 0; s < State::kBoneSlots; ++s)
            bones += (info->mask >> s) & 1u;
        const bool handDraw = info->twoArmed && !ikMask && bones >= 8;
        const bool weapon   = gamestate::HasWeapon();
        LoadHandRecords();
        UpdateHandRecording(g_frameNo);
        if (kUseHandRecords && handDraw && weapon && GetConfig().handsWithoutWeapon && !g_freezeArms && g_weaponSince)
        {
            const DWORD heldFor = GetTickCount() - g_weaponSince;
            if (heldFor >= kHandRecordFrom && heldFor < kHandRecordUntil)
                for (int s = 0; s < State::kBoneSlots; ++s)
                    if (info->mask & (1u << s))
                    {
                        HandRecord* r = FindHandRecord(*call, info->centroid[s]);
                        if (!r)
                        {
                            g_handRecords.emplace_back();
                            r = &g_handRecords.back();
                            r->vertices  = call->numVertices;
                            r->triangles = call->primitiveCount;
                            std::memcpy(r->centre, info->centroid[s], sizeof(r->centre));
                        }
                        MoveBone(g.slots[s].raw, r->rel, g.frameCamera);
                    }
        }
        if (handDraw && !weapon)
        {
            const Mat4 worldFromCamera = InverseRigid(g.frameCamera);
            int root[2] = { -1, -1 };
            for (int s = 0; s < State::kBoneSlots; ++s)
            {
                if (!(info->mask & (1u << s)))
                    continue;
                if (const HandRecord* r = FindHandRecord(*call, info->centroid[s]))
                {
                    MoveBone(r->rel, handPose[s], worldFromCamera);
                    handMask |= 1u << s;
                    continue;
                }
                const int k = sign * info->centroid[s][0] > split ? 0 : 1;
                if (root[k] < 0 || info->weight[s] > info->weight[root[k]])
                    root[k] = s;
            }
            // No record for these bones: move each hand to the weapon pose's place.
            for (int s = 0; s < State::kBoneSlots; ++s)
            {
                if (!(info->mask & (1u << s)) || (handMask & (1u << s)))
                    continue;
                const int k = sign * info->centroid[s][0] > split ? 0 : 1;
                const float* anchor = k == 0 ? g.anchorLeft : GetConfig().gunOffset;
                const float shiftCam[3] = { anchor[0] - posed[root[k]][0], anchor[1] - posed[root[k]][1],
                                            anchor[2] - posed[root[k]][2] };
                float shift[3];
                RotateVec(shiftCam, worldFromCamera, shift);
                std::memcpy(handPose[s], g.slots[s].raw, sizeof(handPose[s]));
                handPose[s][3] += shift[0];
                handPose[s][7] += shift[1];
                handPose[s][11] += shift[2];
                handMask |= 1u << s;
                ++g_noWeaponFallbackDraws;
            }
            ++g_noWeaponHandDraws;
        }
    }

    // Dual weapons: where this draw's gun bones divide between the two guns (view +X = left).
    const bool sniper = gamestate::HoldsWeaponType("Sniper Rifle");
    const bool singleRifle = rifle::Held() && !sniper;
    const bool dualRifles = gamestate::HoldsWeaponType("Dual SMP Rifles");
    // v0.9.9 report: the left rifle's discard clip pulled the left arm over
    // to the right rifle's lever. Hide that rifle and keep the left glove on
    // its controller, as for an empty shotgun hand.
    const bool rifleDiscard = dualRifles && (emptyHands & 1u) && muzzle::DualRifleDiscarding();
    const bool dualShotguns = gamestate::HoldsWeaponType("Dual Shotguns");
    const bool pairedShotgunPart=dualShotguns && info->shotgunDraw>=shotgun::Part::DualLeft;
    const bool stockDualPart = pairedShotgunPart || (dualRifles && info->rifleDraw >= RifleDraw::DualLeft);
    const bool stockSinglePart = singleRifle && info->rifleDraw >= RifleDraw::Single && info->rifleDraw <= RifleDraw::SingleBolt;
    const bool stockSniperPart = sniper && SniperSection(info->rifleDraw);
    // ResponderGlovesSelected describes a material shared by sleeve pieces.
    // The avatar already supplies the forearm. Keep the five glove lists,
    // verified gun sections and the saved glove template for the long guns.
    const bool gloveList=(call->numVertices==844 && (call->primitiveCount==633 || call->primitiveCount==425)) ||
                         (call->numVertices==654 && (call->primitiveCount==816 || call->primitiveCount==110)) ||
                         (call->numVertices==46 && call->primitiveCount==60);
    if ((dualRifles || dualShotguns || sniper) && body::ReplacesSleeves() &&
        !stockDualPart && !stockSniperPart && !gloveList && !g_lastMatchesGlove) {
        g_skipDraw=true;
        static bool logged[2]={};
        if (!logged[sniper]) VR_LOG_INFO("%s: suppressed extra first-person geometry (%u vertices, %u triangles).",
                                        sniper ? "Sniper" : "Dual long guns",call->numVertices,call->primitiveCount);
        logged[sniper]=true;
        return true;
    }
    if (!nativeMelee && (singleRifle || dualRifles) && !stockSinglePart && !stockDualPart && !info->twoArmed &&
        !g_lastMatchesGlove && !IsPlayerArmMesh(*call) && !IsGloveDraw(*call) &&
        !(call->numVertices == 46 && call->primitiveCount == 60))
    {
        g_skipDraw = true;
        static bool logged = false;
        if (!logged)
            VR_LOG_INFO("Rifle: hid an unrelated first-person mesh while an SMP rifle was held.");
        logged = true;
        return true;
    }
    static bool loggedRifleMeshes[2] = {};
    if (!pairedShotgunPart && (stockDualPart || stockSinglePart) && !loggedRifleMeshes[stockDualPart])
    {
        loggedRifleMeshes[stockDualPart] = true;
        VR_LOG_INFO("Rifle: the %s first-person model matches the installed weapon geometry.", stockDualPart ? "dual SMP" : "single SMP");
    }
    float dualSplit = 0.0f;
    // v0.1.48 (user, Dec 19: with the dual shotguns the gloves vanish on
    // every shot; the single shotgun is fine). The pair's fire clip swings the
    // whole rig, so live bones cross the middle and a glove bone was sent to
    // the other controller. While the pair holds its rest pose, keep each
    // bone's hand from the last steady frame, as for a melee swing.
    const int pairAnim = dualShotguns ? gamestate::PlayerAnimationState() : -1;
    // v0.1.137: on the way out of the switch clip the game blends for a moment while it
    // already reports IDLE. Held (and not learned) too, as for the single shotgun.
    const ULONGLONG pairNow=GetTickCount64();
    const bool pairDrawing = dualShotguns && !nativeMelee && g_pairClip.Holding(pairAnim,pairNow);
    const bool pairHold = pairDrawing || (dualShotguns && !nativeMelee && g_pairPose.tracked &&
                          (g_pairPose.holdRest || (pairAnim>=0 && pairAnim!=2 && pairAnim!=3)));
    const bool pairSides = pairHold && info->heldModel==gamestate::CurrentWeapon() && info->heldModel!=0;
    if (pairSides) {
        static bool logged=false;
        if (!logged) VR_LOG_INFO("Dual shotguns: gloves keep their hand through the fire clip (sides from the last steady frame).");
        logged=true;
    }
    const bool keepSides = (nativeMelee && info->heldModel==g_melee.item) || pairSides;
    if (g.dualWeapon && !info->twoArmed && !stockDualPart && !keepSides)
    {
        float lo = 1e9f, hi = -1e9f, sum = 0.0f;
        int count = 0;
        for (int s = 0; s < State::kBoneSlots; ++s)
            if (info->mask & (1u << s))
            {
                lo = (std::min)(lo, posed[s][0]);
                hi = (std::max)(hi, posed[s][0]);
                sum += posed[s][0];
                ++count;
            }
        if (count > 0)
            dualSplit = hi - lo > 15.0f ? 0.5f * (lo + hi)          // both guns in one draw
                                        : (sum / count > 0.0f ? -1e9f : 1e9f);   // one gun: all to its side
    }

    if (dualShotguns && !nativeMelee && (g_pairPose.tracked || pairDrawing) &&
        (pairedShotgunPart || gloveList || g_lastMatchesGlove)) {
        // v0.1.49 (user, Dec 19: "behave exactly as the single shotgun").
        // Like the single shotgun's equip hold: learn the pose only while the
        // game plays IDLE (2) or RUN (3), and hold it through every other clip
        // (fire, switch). The 800 ms window after a shot was shorter than the
        // pair's fire clip, so its tail was drawn and even learned as the rest.
        auto& rest=g_pairRest[info];
        const auto worldFromCamera=InverseRigid(g.frameCamera);
        // v0.1.139 (user: walking with the pair, the arms shift out of alignment randomly).
        // The live pose carries the game's run clip, strafe roll and rig offset, and it was
        // learned as the rest pose in mid-stride, so a shot or a switch froze a random step.
        // The pose noted while standing still is final: held in every state, walking too.
        bool steady=g_pairNoted.count(info)!=0;
        if (!steady) {
            LoadPairIdle();
            const auto known=g_pairIdle.find(PairIdleKey(*call,*info));
            if (known!=g_pairIdle.end() && (known->second.mask & info->mask)==info->mask) {
                rest=known->second;
                g_pairNoted.insert(info);
                steady=true;
            }
        }
        const bool hold=pairHold || steady;
        if (steady && pairAnim==3) {
            static bool logged=false;
            if (!logged) VR_LOG_INFO("Dual shotguns: the standing pose is kept while walking.");
            logged=true;
        }
        if (pairHold && (rest.mask & info->mask)!=info->mask) {
            // Nothing known yet for this part (the very first draw): hide the guns
            // rather than show the native clip. The gloves stay, on their controllers.
            if (!pairedShotgunPart && g_lastMatchesGlove && DrawFromTemplate(*call,*info,upload)) return true;
            g_skipDraw=true;
            return true;
        }
        for (int s=0;s<State::kBoneSlots;++s) {
            const unsigned bit=1u<<s;
            if (!(info->mask & bit)) continue;
            if (hold) {
                MoveBone(rest.rel[s],handPose[s],worldFromCamera);
                handMask|=bit;
            } else if (g.slots[s].close && (pairAnim!=3 || !(rest.mask & bit))) {
                MoveBone(g.slots[s].raw,rest.rel[s],g.frameCamera);
                rest.mask|=bit;
            }
        }
        // Standing still with them for a second: note the pose for the next level.
        if (!hold && pairAnim==2 && g_pairClip.Settled(pairNow,1000) && (rest.mask & info->mask)==info->mask) {
            g_pairNoted.insert(info);
            g_pairIdle[PairIdleKey(*call,*info)]=rest;
        }
        if (!g_pairIdleSaved && !pairHold && g_pairClip.Settled(pairNow,2000) && !g_pairIdle.empty())
            SavePairIdle();
        static unsigned seenStates=0;
        if (pairAnim>=0 && pairAnim<32 && !(seenStates & (1u<<pairAnim))) {
            seenStates|=1u<<pairAnim;
            VR_LOG_INFO("Dual shotguns: game animation state %d seen (%s).",pairAnim,hold ? "pose held" : "pose learned");
        }
        static bool logged=false;
        if (!logged && pairHold) {
            VR_LOG_INFO("Dual shotguns: holding the idle pose through the game's clip (animation state %d), like the single shotgun.",
                        gamestate::PlayerAnimationState());
            logged=true;
        }
    }
    // v0.9.9 report: choosing the single shotgun played the retail equip
    // clip, which loads one shell. Learn its idle pose (animation state
    // IDLE 2 / RUN 3) and hold it through SWITCH_TO 0. Before any idle has
    // been seen, hide the gun parts instead of showing the clip.
    const ULONGLONG shotgunNow=GetTickCount64();
    const bool shotgunEquip=shotgun::Held() && !dualShotguns &&
                            g_shotgunClip.Holding(gamestate::PlayerAnimationState(),shotgunNow);
    bool shotgunUnknown=false; // no resting pose known: both gloves use the free pose
    const auto heldBone=[&](int s) -> const float* {
        return (handMask & (1u<<s)) ? g_shotgunRest[info].rel[s] : nullptr;
    };
    if (shotgun::Held() && !dualShotguns && !nativeMelee &&
        (info->shotgunDraw!=shotgun::Part::Other || gloveList || g_lastMatchesGlove)) {
        const int anim=gamestate::PlayerAnimationState();
        auto& rest=g_shotgunRest[info];
        if (shotgunEquip) {
            if ((rest.mask & info->mask)!=info->mask) {
                LoadShotgunIdle();
                const auto known=g_shotgunIdle.find(ShotgunIdleKey(*call,*info));
                if (known!=g_shotgunIdle.end()) rest=known->second;
            }
            if ((rest.mask & info->mask)!=info->mask) {
                if (info->shotgunDraw!=shotgun::Part::Other) { g_skipDraw=true; return true; }
                shotgunUnknown=true;
            } else {
                const auto worldFromCamera=InverseRigid(g.frameCamera);
                for (int s=0;s<State::kBoneSlots;++s)
                    if (info->mask & (1u<<s)) {
                        MoveBone(rest.rel[s],handPose[s],worldFromCamera);
                        handMask|=1u<<s;
                    }
                if (!g_equipHeld++)
                    VR_LOG_INFO("Shotgun: held the idle pose through the game's equip clip (no shell loading).");
            }
        } else if (anim==2 || anim==3) {
            for (int s=0;s<State::kBoneSlots;++s)
                if ((info->mask & (1u<<s)) && g.slots[s].close) {
                    MoveBone(g.slots[s].raw,rest.rel[s],g.frameCamera);
                    rest.mask|=1u<<s;
                }
            // Standing still with it for a second: note the pose for the next level.
            if (g_shotgunClip.Settled(shotgunNow,1000) && (rest.mask & info->mask)==info->mask &&
                g_shotgunNoted.insert(info).second) {
                LoadShotgunIdle();
                g_shotgunIdle[ShotgunIdleKey(*call,*info)]=rest;
            }
            if (!g_shotgunIdleSaved && g_shotgunClip.Settled(shotgunNow,2000) && !g_shotgunIdle.empty())
                SaveShotgunIdle();
        }
    }
    const bool mesonHandle=mesonHeld && !nativeMelee && g_lastMatchesGlove && MesonHandleActive();
    // The right glove turns with the handle's extra rake (same pivot, the grip top).
    Mat4 gripTurn;
    meson::GripTurn(&gripTurn.m[0][0]);
    const Mat4 mesonRight=Mul(gripTurn,Mul(MesonHandLocal(),InverseRigid(g.frameRender)));
    LeverPose pinch;
    float handle[3];
    D3DMATRIX pinchTurn{};
    bool knucklesUp=false;
    const bool pinching=!nativeMelee && g_lastMatchesGlove && rifle::LeverTarget(handle,&pinchTurn,&knucklesUp) &&
                        pinch.Build(handle,&pinchTurn,knucklesUp);
    const MagazinePose* grasp=nullptr;
    if (!nativeMelee && g_lastMatchesGlove && !pinching) {
        if (reload::PinchingSlide()) grasp=CurrentSlidePose();
        else {
            grasp=CurrentMagazinePose();
            if (!grasp) grasp=CurrentSupportPose();
        }
    }
    // Store per-draw ownership in the rest pose. Screen X is ambiguous
    // during a swing, especially as the two animated hands cross.
    if (!keepSides)
    {
        info->heldModel = gamestate::CurrentWeapon();
        info->leftSlots = 0;
    }
    int left = 0, right = 0;
    for (int s = 0; s < State::kBoneSlots; ++s)
    {
        if (!(info->mask & (1u << s)))
            continue;
        if (ikMask & (1u << s))
        {
            State::BoneSlot& slot = g.slots[s];
            float moved[12];
            MoveBone(slot.raw, moved, ikXform[s]);
            upload(static_cast<UINT>(s) * kBoneRegisters, moved, kBoneRegisters);
            slot.applied = -2;   // a custom pose: re-upload for the next draw that uses the slot
            ++g.bonesMoved;
            continue;
        }
        // A cuff or patch may have only one bone. Its hand is fixed by
        // the glove template even when the animated hands cross.
        const auto* glove=(dualShotguns || rifleDiscard || sniper || mesonHeld) && g_lastMatchesGlove && !stockDualPart && !stockSniperPart ?
                          FindTemplate(*call,info->centroid[s]) : nullptr;
        if (emptyHands && glove) {
            // Both hands can share one draw. Override only the empty side's
            // bones with the same calibrated, unfolded wrist used by None.
            const auto* b=glove;
            if ((emptyHands & (1u<<b->hand)) && g.handValid[b->hand]) {
                // An empty hand uses the physical pose immediately, even if
                // this frame's controller sample predates the final shot.
                const Mat4 hand=Mul(g.localFromController[b->hand],InverseRigid(g.frameRender));
                float drawn[12],heel[12];
                MoveBone(b->rel,drawn,hand);
                MoveBone(b->pose,heel,hand);
                NoteGloveHeel(*call,b->centre,b->hand,heel);
                upload(static_cast<UINT>(s)*kBoneRegisters,drawn,kBoneRegisters);
                g.slots[s].applied=-2;
                if (b->hand) ++right;
                else { ++left; info->leftSlots |= 1u<<s; }
                continue;
            }
        }
        if (mesonHandle && glove && glove->hand==1) {
            // The recorded pistol grip closes around the mod's handle. Same
            // hand frame as the handle and the seated gun.
            float drawn[12],heel[12];
            MoveBone(glove->rel,drawn,mesonRight);
            MoveBone(glove->pose,heel,mesonRight);
            NoteGloveHeel(*call,glove->centre,1,heel);
            upload(static_cast<UINT>(s)*kBoneRegisters,drawn,kBoneRegisters);
            g.slots[s].applied=-2;
            ++right;
            static bool logged=false;
            if (!logged) VR_LOG_INFO("Meson: right glove holds the alien handle with the pistol grip.");
            logged=true;
            continue;
        }
        // The BBG switch clip rolls the original supporting palm over.
        // Replay the calibrated free left glove (including patch and cuff)
        // until the grip pose takes over. Leave the right glove on the gun.
        // v0.9.77: the single shotgun's equip clip (animation state 0) also
        // swings the free left hand. Use the same tracked free glove there.
        // v0.1.131: the right one too, while the shotgun's resting pose is unknown.
        // v0.1.135 (user: the same steady left glove and arm as the SMG and Desert
        // Eagle): the free hand keeps the recorded Desert Eagle glove for as long as the
        // shotgun is out, not only while it is drawn, so no clip or blend can move it.
        const bool shotgunFree=shotgun::Held() && !dualShotguns && (shotgunEquip || !g.twoHandGrip);
        const auto* freed=(bbgHeld || shotgunFree || (mesonHeld && !g.twoHandGrip)) && !nativeMelee && !grasp && g_lastMatchesGlove ?
                          FindTemplate(*call,info->centroid[s]) : nullptr;
        if (freed && freed->hand==1 && shotgunUnknown && g.handValid[1]) {
            const auto hand=TemplateHandWorld(1);
            float drawn[12],heel[12];
            MoveBone(freed->rel,drawn,hand);
            MoveBone(freed->pose,heel,hand);
            NoteGloveHeel(*call,freed->centre,1,heel);
            upload(static_cast<UINT>(s)*kBoneRegisters,drawn,kBoneRegisters);
            g.slots[s].applied=-2;
            ++right;
            continue;
        }
        if (freed && g.handValid[0]) {
            const auto* b=freed;
            if (!b->hand) {
                // Keep learning the native Meson grip even when the free
                // glove is drawn from the controller template.
                if (mesonHeld && call->numVertices==844 &&
                    std::fabs(b->centre[0]-kPalmBind[0][0])<.2f &&
                    std::fabs(b->centre[2]-kPalmBind[0][2])<.2f) {
                    std::memcpy(g.anchorLeft,posed[s],sizeof g.anchorLeft);
                }
                if (shotgunEquip) {
                    NoteHeldLeft(heldBone(s),info->centroid[s]);
                    static bool loggedShotgun=false;
                    if (!loggedShotgun) VR_LOG_INFO("Shotgun: free left glove follows the controller through the equip clip.");
                    loggedShotgun=true;
                } else if (shotgunFree && (!g.leftFrontValid || posed[s][2]>g.leftFront[2])) {
                    // The rest of the arm and a melee swing still start from the game's hand.
                    std::memcpy(g.leftFront,posed[s],sizeof g.leftFront);
                    g.leftFrontValid=true;
                    static bool loggedFree=false;
                    if (!loggedFree) VR_LOG_INFO("Shotgun: free left glove keeps the recorded Desert Eagle pose on the controller.");
                    loggedFree=true;
                }
                const auto hand=TemplateHandWorld(0);
                float drawn[12],heel[12];
                MoveBone(b->rel,drawn,hand);
                MoveBone(b->pose,heel,hand);
                if (shotgunFree) NoteMagazinePalm(*call,*info,s,0,drawn);
                NoteGloveHeel(*call,b->centre,0,heel);
                upload(static_cast<UINT>(s)*kBoneRegisters,drawn,kBoneRegisters);
                g.slots[s].applied=-2;
                info->leftSlots |= 1u<<s;
                ++left;
                static bool logged=false;
                if (!logged && bbgHeld) {
                    VR_LOG_INFO("BBG: free left glove uses the tracked responder pose.");
                    logged=true;
                }
                continue;
            }
        }
        if (pinching || grasp)
        {
            const auto* b=FindTemplate(*call,info->centroid[s]);
            if (b && !b->hand)
            {
                const Mat4 map=grasp ? grasp->Map(*b) : pinch.Map(*b);
                float drawn[12],heel[12];
                MoveBone(b->rel,drawn,map);
                MoveBone(b->pose,heel,map);
                NoteGloveHeel(*call,b->centre,0,heel);
                upload(static_cast<UINT>(s)*kBoneRegisters,drawn,kBoneRegisters);
                g.slots[s].applied=-2;
                info->leftSlots |= 1u<<s;
                ++left;
                continue;
            }
        }
        // Both-arms meshes split per bone at the middle; a one-part mesh (a cuff,
        // a watch, the gun) goes left only when it lies wholly on the left side
        // of the model (the gun's parts sit within a few cm of its middle).
        constexpr float kOnePartSide = 10.0f;
        const float side   = sign * info->centroid[s][0];
        // Dual weapons: each gun is a mesh in its own bind space (both centred), so
        // the side comes from where the game poses it (view +X = left).
        // (Split at the middle between the draw's leftmost and rightmost bones when the
        // draw spans both guns; a draw of one gun goes whole to its side, so parts of the
        // right rifle near the middle are never sent to the left hand.)
        // The verified dual scope lists upload the left rifle in slot 0
        // and the right in slot 1. No triangle blends the two slots.
        const bool dualLeftGun = pairedShotgunPart ? info->shotgunDraw==shotgun::Part::DualLeft :
                                 stockDualPart ? info->rifleDraw == RifleDraw::DualLeft ||
                                                   (info->rifleDraw == RifleDraw::DualScope && s == 0)
                                             : keepSides ? g.dualWeapon && (info->leftSlots & (1u<<s))
                                             : g.dualWeapon && !info->twoArmed && posed[s][0] > dualSplit;
        if (rifleDiscard && stockDualPart && dualLeftGun) {
            // Collapse the discarded rifle, including its half of the shared scope list.
            const float gone[12]={};
            upload(static_cast<UINT>(s)*kBoneRegisters,gone,kBoneRegisters);
            g.slots[s].applied=-2;
            continue;
        }
        const bool isLeft = mutantRig ? (mutantPose.leftSlots & (1u<<s)) != 0 :
                            stockSniperPart || (info->shotgunDraw!=shotgun::Part::Other && shotgun::Held()) ? false :
                            stockDualPart ? dualLeftGun :
                            glove ? glove->hand==0 :
                            nativeMelee && (stockSinglePart || info->shotgunDraw!=shotgun::Part::Other) ? false :
                            nativeMelee && info->twoArmed && gamestate::ResponderGlovesSelected() ? side>split :
                            keepSides ? (info->leftSlots & (1u<<s))!=0 :
                            info->twoArmed ? side > split : (side > kOnePartSide || dualLeftGun);
        if (!keepSides && isLeft) info->leftSlots |= 1u<<s;
        const int  wanted = isLeft ? 0 : 1;
        if (isLeft)
        {
            ++left;
            ++g.leftBones;
            if (shotgunEquip && !nativeMelee) NoteHeldLeft(heldBone(s),info->centroid[s]);
            else if (!nativeMelee && (!mutantRig || !g_mutantBlend.Visible()) && !rifle::LeverLatched() && (!g.leftFrontValid || posed[s][2] > g.leftFront[2]))
            {
                std::memcpy(g.leftFront, posed[s], sizeof(g.leftFront));
                g.leftFrontValid = true;
            }
        }
        else
        {
            ++right;
            // Mutant claws: learn where the game holds the right claw too.
            if (mutantRig && !g_mutantBlend.Visible() && (!g.rightFrontValid || posed[s][2] > g.rightFront[2]))
            {
                std::memcpy(g.rightFront, posed[s], sizeof(g.rightFront));
                g.rightFrontValid = true;
            }
        }
        // Arms and hands (and anything worn on the left arm) take ArmScale; the
        // gun (a one-part mesh on the right) keeps its size.
        const bool scaled = !pairedShotgunPart && (glove || info->twoArmed || (isLeft && !dualLeftGun));
        const int  code   = wanted + (scaled ? 10 : 0);
        State::BoneSlot& slot = g.slots[s];
        const bool  posedByMod = (handMask & (1u << s)) != 0;
        const float* raw = posedByMod ? handPose[s] : slot.raw;
        // Sample the heel BEFORE folding the cuff into the wrist. The
        // responder IK needs its orientation even when the cuff is hidden.
        if (call->numVertices==844)
        {
            float bone[12];
            MoveBone(raw,bone,g.armXform[wanted]);
            NoteGloveHeel(*call,info->centroid[s],wanted,bone);
        }
        // FloatingHands: what is left of the sleeves in the other arm meshes (the
        // glove's cuff, a sleeve piece at the left wrist: vertices on the forearm
        // side of the wrist) is folded into the wrist, moved with the hand. It
        // didn't turn with the hand and made the wrist look twisted.
        const bool leftCuff=(dualRifles || dualShotguns || sniper) && wanted==0 && body::ReplacesSleeves() &&
            call->numVertices==844 && call->primitiveCount==633 &&
            std::fabs(info->centroid[s][0]+29.214f)<.5f && std::fabs(info->centroid[s][2]+61.339f)<.5f;
        if (!mutantRig && (GetConfig().floatingHands || leftCuff) && scaled && g_bindArmValid[wanted])
        {
            const float* S = g_bindShoulder[wanted];
            const float* W = g_bindWrist[wanted];
            const float* c = info->centroid[s];
            const float a[3] = { W[0] - S[0], W[1] - S[1], W[2] - S[2] };
            const float d[3] = { c[0] - S[0], c[1] - S[1], c[2] - S[2] };
            const float len2 = a[0] * a[0] + a[1] * a[1] + a[2] * a[2];
            const float t = len2 > 1.0f ? (a[0] * d[0] + a[1] * d[1] + a[2] * d[2]) / len2 : 2.0f;
            float off2 = 0.0f;
            for (int k = 0; k < 3; ++k)
            {
                const float e = d[k] - t * a[k];
                off2 += e * e;
            }
            if (leftCuff || (t < 0.97f && off2 < 15.0f * 15.0f))
            {
                const float* b = raw;
                const float wristGame[3] = { b[0] * W[0] + b[1] * W[1] + b[2] * W[2] + b[3],
                                             b[4] * W[0] + b[5] * W[1] + b[6] * W[2] + b[7],
                                             b[8] * W[0] + b[9] * W[1] + b[10] * W[2] + b[11] };
                float p[3];
                TransformPoint(wristGame, g.armXform[wanted], p);
                const float folded[12] = { 0.0f, 0.0f, 0.0f, p[0], 0.0f, 0.0f, 0.0f, p[1], 0.0f, 0.0f, 0.0f, p[2] };
                if (info->twoArmed && IsGloveDraw(*call) && TemplateRecording())
                {
                    float unfoldedBone[12];
                    MoveBone(raw, unfoldedBone, g.armXform[wanted]);
                    RecordTemplateBone(*call, info->centroid[s], wanted, folded, unfoldedBone);
                }
                upload(static_cast<UINT>(s) * kBoneRegisters, folded, kBoneRegisters);
                slot.applied = -2;
                ++g_foldedBones;
                continue;
            }
        }
        if (mutantRig)
        {
            float moved[12];
            MoveBone(raw,moved,g.armXform[wanted]);
            upload(static_cast<UINT>(s)*kBoneRegisters,moved,kBoneRegisters);
            slot.applied = -2;
            ++g.bonesMoved;
            continue;
        }
        if (nativeMelee)
        {
            // Preserve animated sub-parts and glove articulation. No idle
            // calibration, manual part offsets or cached controller uploads.
            float moved[12];
            MoveBone(raw,moved,g.handXform[wanted]);
            upload(static_cast<UINT>(s)*kBoneRegisters,moved,kBoneRegisters);
            slot.applied = -2;
            ++g.bonesMoved;
            continue;
        }
        if (!info->twoArmed && !isLeft && !pairedShotgunPart && !glove)
        {
            // The held gun: measured every draw; its slide may be drawn open.
            // raw is the held idle pose while the shotgun's equip clip plays.
            float moved[12];
            MoveBone(raw, moved, g.handXform[1]);
            const bool open = shotgun::Held() ? MoveShotgunPart(*info, s, moved)
                            : singleRifle || sniper ? NoteRifleBone(*call, *info, s, moved, sniper)
                                         : !dualRifles && !dualShotguns && !mutantRig &&   // claws are no pistol slide
                                           NoteGunPart(*call, *info, s, slot.raw, moved);
            if (info->lensRig && s==0 && sniper) {
                g_lensPose=scope::FromBone(moved);
                g_lensPoseFrame=g_frameNo;
                if (scope::RedDisc(info->lensRig,call->numVertices,call->primitiveCount)) {
                    static bool logged=false;
                    if (!logged) VR_LOG_INFO("Sniper: hiding the red inner disc, keeping the scope glass.");
                    logged=true;
                    g_skipDraw=true;
                }
            }
            if (!open && !posedByMod && slot.applied == code)
                continue;
            upload(static_cast<UINT>(s) * kBoneRegisters, moved, kBoneRegisters);
            slot.applied = open || posedByMod ? -2 : code;
            ++g.bonesMoved;
            continue;
        }
        if (info->twoArmed && IsGloveDraw(*call) && TemplateRecording())
        {
            float finalBone[12];
            MoveBone(raw, finalBone, scaled ? g.armXform[wanted] : g.handXform[wanted]);
            RecordTemplateBone(*call, info->centroid[s], wanted, finalBone, finalBone);
        }
        if (call->numVertices == 844 && call->primitiveCount == (wanted ? 425u : 633u))
        {
            float palmBone[12];
            MoveBone(raw,palmBone,scaled ? g.armXform[wanted] : g.handXform[wanted]);
            NoteMagazinePalm(*call,*info,s,wanted,palmBone);
        }
        if (slot.applied == code && !posedByMod)
            continue;
        float moved[12];
        MoveBone(raw, moved, scaled ? g.armXform[wanted] : g.handXform[wanted]);
        upload(static_cast<UINT>(s) * kBoneRegisters, moved, kBoneRegisters);
        slot.applied = posedByMod ? -2 : code;
        ++g.bonesMoved;
    }

    if (g.boneLogFrames < 2)
    {
        if (!g.loggedBoneFrame)
            VR_LOG_INFO("Arms: first-person draws this frame (bind-space X range of the mesh, bones left / right):");
        g.loggedBoneFrame = true;
        const MeshInfo* mesh = nullptr;
        IDirect3DVertexBuffer9* vb = nullptr;
        UINT offset = 0, stride = 0;
        if (SUCCEEDED(call->device->GetStreamSource(0, &vb, &offset, &stride)) && vb)
        {
            const MeshKey key{ vb, offset, static_cast<UINT>(call->baseVertex) + call->minIndex, call->numVertices };
            auto found = g_meshes.find(key);
            if (found != g_meshes.end())
                mesh = &found->second;
            vb->Release();
        }
        VR_LOG_INFO("  %u verts, %u tris, X %.1f .. %.1f cm, %d bones (%s), %s: %d left / %d right | model X %s view left",
                    call->numVertices, call->primitiveCount, mesh ? mesh->minX : 0.0f, mesh ? mesh->maxX : 0.0f,
                    mesh ? mesh->bones : 0, mesh && mesh->registers ? "register numbers" : "slot numbers",
                    info->twoArmed ? "both arms" : "one part", left, right, sign > 0.0f ? "=" : "= -");
        // For arm IK: where each bone's part of the mesh sits (bind space, and
        // posed in the game's view), to tell shoulder / upper arm / forearm / hand.
        if (info->twoArmed && mesh && mesh->bones >= 8)
            for (int s = 0; s < State::kBoneSlots; ++s)
                if (info->mask & (1u << s))
                {
                    const float* c = info->centroid[s];
                    VR_LOG_INFO("    bone %2d: bind (%6.1f, %6.1f, %6.1f) posed (%6.1f, %6.1f, %6.1f) cm, weight %.2f, %s",
                                s, c[0], c[1], c[2], posed[s][0], posed[s][1], posed[s][2], info->weight[s],
                                g.slots[s].applied % 10 == 0 ? "left" : "right");
                }
    }
    return true;
}

bool TwoHandGrip()
{
    return g.twoHandGrip;
}

bool NoteSupportShot()
{
    if (!g.twoHandGrip || !g_leftGripOnGun || !g.handValid[0] || g.dualWeapon ||
        g_melee.Visible() || rifle::LeverLatched() || wheel::Unarmed()) return false;
    if (g_supportMotion.ready && g_supportMotion.item==gamestate::CurrentWeapon()) {
        g_supportMotion.shot=GetTickCount();
        g_supportMotion.firing=true;
    }
    return true;
}

void SetLeftGripOnGun(bool held)
{
    g_leftGripOnGun = held;
    if (!held) { g.pistolSupport = false; g_supportMotion={}; }
}

bool LeftHandAtGunGrip()
{
    if (!wheel::Unarmed() && gamestate::HoldsWeaponType("BBG")) return g_bbgRail.Near();
    return g_leftAtGunGrip;
}

bool GetEyeFrame(D3DMATRIX* view, D3DMATRIX* proj, D3DMATRIX* worldFromLocal)
{
    if (!g.active || !g.headAim || !g.haveFrameCamera || !g.haveSceneProj || !g.posesValid)
        return false;
    ToD3D(EyeView(g.frameRender, g.eye), view);
    ToD3D(EyeProjection(g.sceneProj, g.eye), proj);
    ToD3D(InverseRigid(g.frameRender), worldFromLocal);
    return true;
}

bool GetWorldEye(D3DMATRIX* view, D3DMATRIX* proj)
{
    if (!CanCaptureEye() || !g.haveSceneProj || !g.posesValid || g.cinema)
        return false;
    ToD3D(EyeView(g.frameRender,g.eye), view);
    ToD3D(WorldProjection(g.sceneProj), proj);
    return true;
}

bool GetSkinCamera(D3DMATRIX* w2c)
{
    if (!g.active || !g.posesValid || !g.haveSceneView || !g.haveSceneProj)
        return false;
    UpdateW2C();
    if (!g.haveClipBasis)
        return false;
    ToD3D(g.eyeW2C, w2c);
    return true;
}

bool GetHandLocal(int hand, D3DMATRIX* localFromHand)
{
    if (hand < 0 || hand > 1 || !g.handValid[hand])
        return false;
    ToD3D(g.localFromHand[hand], localFromHand);
    return true;
}

bool MesonHandleFrame(D3DMATRIX* localFromHand)
{
    // Only while the first-person Meson itself was drawn this frame or the last.
    if (!g.active || !MesonHandleActive() || g_frameNo-g_meson.frame>1)
        return false;
    ToD3D(MesonHandLocal(), localFromHand);
    return true;
}

D3DMATRIX HeldMagazineFrame(const D3DMATRIX& hand, float height, float towardFingers, float clearance)
{
    const float fallbackPalm[3] = {GetConfig().leftHandShift,-4.f,-4.f};
    const float fallbackOut[3] = {0.f,-1.f,0.f};
    const float fallbackForward[3] = {0.f,0.f,1.f};
    const float* palm = g_havePalm[0] ? g_palmSurface[0] : fallbackPalm;
    const float* outward = g_havePalm[0] ? g_palmOut[0] : fallbackOut;
    const float* forward = g_havePalm[0] ? g_palmForward[0] : fallbackForward;
    D3DMATRIX result{};
    for (int k=0;k<3;++k)
    {
        for (int j=0;j<3;++j)
        {
            result.m[1][k] += outward[j]*hand.m[j][k];
            result.m[2][k] += forward[j]*hand.m[j][k];
            result.m[3][k] += palm[j]*hand.m[j][k];
        }
        result.m[3][k] += hand.m[3][k]+(.5f*height+clearance)*result.m[1][k]+towardFingers*result.m[2][k];
    }
    Cross3(result.m[1],result.m[2],result.m[0]);
    result._44=1.f;
    return result;
}

// ---- Muzzle (muzzle.cpp) ------------------------------------------------------------
// The game's muzzle for each fire point, in its camera space (+X left, +Y up, +Z ahead):
// it stays where the game holds the gun, so one sight of it (a flash) is enough.
namespace {
float g_muzzleCam[3][3] = {};
bool  g_muzzleKnown[3]  = {};
struct RifleMuzzle
{
    float position[3] = {};
    float axes[3][3] = {};   // dual shotguns: the flash's camera-space rotation at its first shot
    bool known = false;
};
RifleMuzzle g_rifleMuzzle[3][3];  // single SMP, dual SMP, dual shotguns
RifleMuzzle g_sniperMuzzle[3];    // never inherit the shorter SMP's flash position
// The pistol's barrel direction in the game's view (from its firing bone, the flash's
// L2W): the game holds its gun angled toward its crosshair, so it is not exactly ahead.
float g_boreCam[3][3]   = {};
bool  g_boreKnown[3]    = {};

bool PistolBore()
{
    return gamestate::Valid() && gamestate::HoldsGun() && !rifle::Held() && std::strstr(gamestate::CurrentWeaponType(), "Eagle");
}

bool SmpShotLocal(int firePoint,float origin[3],float direction[3])
{
    if (!g.handValid[1] || g_melee.Visible()) return false;
    const auto& hand=g.localFromHand[1];
    const auto& known=g_rifleMuzzle[0][firePoint];
    if (known.known) {
        const float* anchor=GetConfig().gunOffset;
        const float at[3]={known.position[0]-anchor[0],known.position[1]-anchor[1],known.position[2]-anchor[2]};
        TransformPoint(at,hand,origin);
    } else {
        if (!g.smpLensItem || g.smpLensItem!=gamestate::CurrentWeapon()) return false;
        // Before the first flash, use the muzzle opening on the retail L0
        // SMP receiver list 3. Bind Y=11.79, Z=-63.02. SmpFromBone flips Y/Z
        // and places the lens at bind Y=18.96498, Z=-0.319953.
        constexpr float muzzleFromLens[3]={0.f,18.96498f-11.79f,63.02f-.319953f};
        TransformPoint(muzzleFromLens,Mul(g.smpLensInHand,hand),origin);
    }
    std::memcpy(direction,hand.m[2],3*sizeof(float));
    return true;
}

// Which hand holds the gun that fire point belongs to (dual: by the side the game has it).
int MuzzleHand(const float cam[3])
{
    return g.dualWeapon && cam[0] > 0.0f ? 0 : 1;
}
} // namespace

bool MoveMuzzleFx(int firePoint, float l2w[16])
{
    if (firePoint < 0 || firePoint > 2 || !g.active)
        return false;
    const float at[3] = { l2w[12], l2w[13], l2w[14] };
    float cam[3];
    TransformPoint(at, g.frameCamera, cam);
    if (cam[2] < -20.0f || cam[2] > 150.0f || std::fabs(cam[0]) > 80.0f || std::fabs(cam[1]) > 80.0f)
        return false;   // not in front of the eyes: not the first-person gun
    if (gamestate::HoldsWeaponType("Meson Cannon") && MesonHandleActive()) {
        // A new flash (not the same one advancing) starts the recoil kick.
        static ULONGLONG lastSeen=0;
        const ULONGLONG now=GetTickCount64();
        if (now-lastSeen>200) g_mesonKick=now;
        lastSeen=now;
    }
    if (gamestate::HoldsWeaponType("BBG")) {
        // The barrel telescopes. Use this frame's firepoint directly,
        // without borrowing the SMP's smoothed muzzle position.
        // AdvanceMuzzleFX can run after the next eye clears handXformValid
        // but before it draws. Accept the last map only for this same BBG.
        if (!g.handValid[1] || (!g.handXformValid && !g_bbgRail.Recent()) ||
            wheel::Unarmed() || g.cinema) return false;
        Mat4 native;
        std::memcpy(native.m,l2w,sizeof native.m);
        const auto attached=Mul(native,g.handXform[1]);
        std::memcpy(l2w,attached.m,sizeof attached.m);
        static bool logged=false;
        if (!logged) VR_LOG_INFO("BBG: flash follows the live barrel firepoint.");
        logged=true;
        return true;
    }
    const int dual = gamestate::HoldsWeaponType("Dual Shotguns") ? 2 : int(gamestate::HoldsWeaponType("Dual SMP Rifles"));
    RifleMuzzle& muzzle = gamestate::HoldsWeaponType("Sniper Rifle") ?
        g_sniperMuzzle[firePoint] : g_rifleMuzzle[dual][firePoint];
    Mat4 m;
    std::memcpy(m.m, l2w, sizeof(m.m));
    m = Mul(m, g.frameCamera);
    if (!muzzle.known)
    {
        VR_LOG_INFO("Muzzle: fire point %d is at (%.1f, %.1f, %.1f) cm in the game's view; flashes and shots now leave the "
                    "barrel as drawn.", firePoint, cam[0], cam[1], cam[2]);
        std::memcpy(muzzle.position, cam, sizeof(cam));
        for (int r = 0; r < 3; ++r)
            for (int k = 0; k < 3; ++k)
                muzzle.axes[r][k] = m.m[r][k];
        muzzle.known = true;
    }
    float* known = muzzle.position;
    if (dual == 2)
    {
        // v0.9.12 log: every paired flash was moved, yet they looked inconsistent.
        // The mod draws each shotgun at rest plus its own kick, while the game's
        // barrel keeps swinging through the retail recoil clip. Pin each side's
        // flash to the barrel pose of its first shot. handXform carries the kick.
        for (int r = 0; r < 3; ++r)
            for (int k = 0; k < 3; ++k)
                m.m[r][k] = muzzle.axes[r][k];
    }
    else
    {
        // The game posed its gun with this frame's camera, frameCamera is the last one: while
        // turning the measure is off by a cm or two, so it is smoothed (the game's muzzle
        // hardly moves in its view: only the recoil).
        for (int k = 0; k < 3; ++k)
            known[k] += 0.15f * (cam[k] - known[k]);
    }
    const int h = dual && firePoint == 1 ? 0 : 1;
    if (!g.handValid[h])
        return false;
    // camera-space flash (smoothed position) -> the gun as drawn: InverseRigid(frameCamera) *
    // handXform = Translation(-GunOffset) * handWorld, so the camera itself drops out.
    m.m[3][0] = known[0];
    m.m[3][1] = known[1];
    m.m[3][2] = known[2];
    m = Mul(m, Mul(InverseRigid(g.frameCamera), g.handXform[h]));
    std::memcpy(l2w, m.m, sizeof(m.m));
    return true;
}

// The pistol's flash (not moved): where its muzzle is and which way its barrel points.
void NoteMuzzle(int firePoint, const float l2w[16])
{
    if (firePoint < 0 || firePoint > 2 || !g.active)
        return;
    const float at[3] = { l2w[12], l2w[13], l2w[14] };
    float cam[3];
    TransformPoint(at, g.frameCamera, cam);
    if (cam[2] < -20.0f || cam[2] > 150.0f || std::fabs(cam[0]) > 80.0f || std::fabs(cam[1]) > 80.0f)
        return;
    Mat4 m;
    std::memcpy(m.m, l2w, sizeof(m.m));
    m = Mul(m, g.frameCamera);
    // The bone axis that points most nearly ahead is the barrel.
    int best = -1;
    float bestZ = 0.0f;
    for (int r = 0; r < 3; ++r)
    {
        const float len = std::sqrt(m.m[r][0] * m.m[r][0] + m.m[r][1] * m.m[r][1] + m.m[r][2] * m.m[r][2]);
        if (len < 1e-4f)
            continue;
        const float z = m.m[r][2] / len;
        if (std::fabs(z) > std::fabs(bestZ))
        {
            bestZ = z;
            best  = r;
        }
    }
    if (best < 0 || std::fabs(bestZ) < 0.94f)   // more than ~20 deg off ahead: not trusted
        return;
    const float sign = bestZ > 0.0f ? 1.0f : -1.0f;
    const float len = std::sqrt(m.m[best][0] * m.m[best][0] + m.m[best][1] * m.m[best][1] + m.m[best][2] * m.m[best][2]);
    float bore[3];
    for (int k = 0; k < 3; ++k)
        bore[k] = sign * m.m[best][k] / len;
    if (!g_muzzleKnown[firePoint] || !g_boreKnown[firePoint])
    {
        std::memcpy(g_muzzleCam[firePoint], cam, sizeof(cam));
        std::memcpy(g_boreCam[firePoint], bore, sizeof(bore));
        g_muzzleKnown[firePoint] = g_boreKnown[firePoint] = true;
        VR_LOG_INFO("Muzzle: pistol fire point %d at (%.1f, %.1f, %.1f) cm in the game's view, barrel %.1f deg off straight "
                    "ahead; its shots and the crosshair now follow the drawn barrel.", firePoint, cam[0], cam[1], cam[2],
                    std::acos((std::min)(1.0f, bore[2])) * 57.2958f);
        return;
    }
    float* known = g_muzzleCam[firePoint];
    float* kb = g_boreCam[firePoint];
    float n2 = 0.0f;
    for (int k = 0; k < 3; ++k)
    {
        known[k] += 0.15f * (cam[k] - known[k]);
        kb[k]    += 0.15f * (bore[k] - kb[k]);
        n2 += kb[k] * kb[k];
    }
    const float nl = std::sqrt(n2);
    for (int k = 0; k < 3; ++k)
        kb[k] /= nl;
}

// The pistol's drawn barrel in the world (right hand), when its flash has been seen.
bool PistolBarrel(float position[3], float direction[3])
{
    if (!PistolBore() || !g.handValid[1])
        return false;
    for (int fp = 0; fp < 3; ++fp)
        if (g_muzzleKnown[fp] && g_boreKnown[fp] && MuzzleHand(g_muzzleCam[fp]) == 1)
        {
            const Mat4 worldFromCamera = InverseRigid(g.frameCamera);
            float world[3], boreWorld[3];
            TransformPoint(g_muzzleCam[fp], worldFromCamera, world);
            TransformPoint(world, g.handXform[1], position);
            RotateVec(g_boreCam[fp], worldFromCamera, boreWorld);
            RotateVec(boreWorld, g.handXform[1], direction);
            const float len = std::sqrt(direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2]);
            if (len < 1e-4f)
                return false;
            for (int k = 0; k < 3; ++k)
                direction[k] /= len;
            return true;
        }
    return false;
}

bool GunMuzzle(int firePoint, float position[3], float direction[3])
{
    if (firePoint < 0 || firePoint > 2 || !g.active)
        return false;
    if (gamestate::HoldsWeaponType("SMP Rifle")) {
        float from[3], aim[3];
        if (SmpShotLocal(firePoint,from,aim)) {
            const auto world=InverseRigid(g.frameRender);
            TransformPoint(from,world,position);
            RotateVec(aim,world,direction);
            return true;
        }
    }
    const bool pistol = PistolBore();
    const int dual = pistol ? 0 : gamestate::HoldsWeaponType("Dual Shotguns") ? 2 : int(gamestate::HoldsWeaponType("Dual SMP Rifles"));
    const RifleMuzzle& rifleMuzzle = gamestate::HoldsWeaponType("Sniper Rifle") ?
        g_sniperMuzzle[firePoint] : g_rifleMuzzle[dual][firePoint];
    if (dual==2 && !rifleMuzzle.known) {
        // Before this side's first flash, match its controller reticle.
        const int side=firePoint==1 ? 0 : 1;
        if (!g.handValid[side]) return false;
        const Mat4 hand=Mul(g.localFromHand[side],InverseRigid(g.frameRender));
        for (int i=0;i<3;++i) { position[i]=hand.m[3][i]; direction[i]=hand.m[2][i]; }
        return true;
    }
    if (!(pistol ? g_muzzleKnown[firePoint] : rifleMuzzle.known))
        return false;
    const float* cam = pistol ? g_muzzleCam[firePoint] : rifleMuzzle.position;
    const int h = dual && firePoint == 1 ? 0 : 1;
    if (!g.handValid[h])
        return false;
    const Mat4 worldFromCamera = InverseRigid(g.frameCamera);
    float world[3];
    TransformPoint(cam, worldFromCamera, world);
    TransformPoint(world, g.handXform[h], position);
    float ahead[3] = { worldFromCamera.m[2][0], worldFromCamera.m[2][1], worldFromCamera.m[2][2] };
    if (pistol && g_boreKnown[firePoint])
        RotateVec(g_boreCam[firePoint], worldFromCamera, ahead);   // the pistol: its drawn barrel
    RotateVec(ahead, g.handXform[h], direction);
    const float len = std::sqrt(direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2]);
    if (len < 1e-4f)
        return false;
    for (int k = 0; k < 3; ++k)
        direction[k] /= len;
    return true;
}

// The red dot laser (user, Dec 18): out of the drawn barrel and fixed to the gun, not the
// controller ray (the gun follows the hand with smoothing and the gun pitch offset, so the
// controller ray sways against it). The pistol's drawn barrel, else the fire point seen at
// the gun's first flash, else the drawn gun's forward from the controller's position.
bool GunBarrel(int hand, float position[3], float direction[3])
{
    if (hand < 0 || hand > 1 || !g.active || !g.handValid[hand])
        return false;
    if (hand == 1 && PistolBarrel(position, direction))
        return true;
    const bool dual = gamestate::HoldsWeaponType("Dual Shotguns") || gamestate::HoldsWeaponType("Dual SMP Rifles");
    if (!PistolBore())
        for (int fp = 0; fp < 3; ++fp) {
            const int h = dual && fp == 1 ? 0 : 1;
            if (h == hand && GunMuzzle(fp, position, direction))
                return true;
        }
    const Mat4 worldFromCamera = InverseRigid(g.frameCamera);
    float ahead[3] = { worldFromCamera.m[2][0], worldFromCamera.m[2][1], worldFromCamera.m[2][2] };
    RotateVec(ahead, g.handXform[hand], direction);
    const float len = std::sqrt(direction[0] * direction[0] + direction[1] * direction[1] + direction[2] * direction[2]);
    if (len < 1e-4f)
        return false;
    for (int k = 0; k < 3; ++k)
        direction[k] /= len;
    const Mat4 handWorld = Mul(g.localFromHand[hand], InverseRigid(g.frameRender));
    for (int k = 0; k < 3; ++k)
        position[k] = handWorld.m[3][k];
    return true;
}

// Match the wheel's left-eye plane in OpenXR LOCAL metres. Engine X and Z
// are reversed, and screen right is negative camera X.
bool GetWheelAxes(float right[3], float up[3])
{
    if (!g.posesValid) return false;
    const Mat4& eye = g.eyes[0].eyeFromCamera;
    for (int i=0; i<3; ++i)
    {
        const float sign = i == 1 ? 1.f : -1.f;
        right[i] = -sign * eye.m[i][0];
        up[i] = sign * eye.m[i][1];
    }
    return true;
}

bool GetHeadLocal(float position[3], float& yaw)
{
    if (!g.posesValid)
        return false;
    for (int i = 0; i < 3; ++i)
        position[i] = 0.5f * (g.eyes[0].offsetCm[i] + g.eyes[1].offsetCm[i]);
    yaw = g.headYaw;
    return true;
}

void SetAimDistance(bool valid, float centimetres)
{
    g.aimDistanceValid = valid;
    if (valid)
        g.aimDistanceCm = centimetres;
}

int CurrentEye()
{
    return g.eye;
}

bool GetScannerDeviceTransform(D3DMATRIX* transform)
{
    if (!GetScannerTransform(transform)) return false;
    Mat4 t = FromD3D(*transform), arm;
    if (ScannerArmTransform(arm)) t = arm;               // size and eject included
    else if (!GetConfig().scannerForearm) t = Mul(g.frameCamera, OriginalAnchor(true));
    else if (g_scannerPivotValid) t = Mul(ScannerGrow(), t);
    ToD3D(t, transform);
    return true;
}

bool GetScannerTransform(D3DMATRIX* transform)
{
    if (!transform || g.cinema || !g_gameCamValid || gamestate::HoldsScanner()!=1)
        return false;
    float head[3], axes[3][3];
    if (!GetHeadWorld(head,axes)) return false;
    Mat4 headToWorld = Identity();
    for (int j=0;j<3;++j)
    {
        headToWorld.m[3][j]=head[j];
        for (int i=0;i<3;++i) headToWorld.m[i][j]=axes[i][j];
    }
    ToD3D(Mul(g.frameCamera,headToWorld),transform);
    return true;
}

void SetScanAim(bool look)
{
    g.scanAim = look;
}

void NoteMutantDashStep(bool teleport)
{
    g.dashStep=true;
    // On a lock, restart the height filter on the next full eye pair too.
    // The destination floor can be higher or lower than the takeoff point.
    if (teleport) g.stableValid=false;
}

void NoteJumpPressed()
{
    g_jumpPressed = true;
}

void NoteJumpLaunched(float peakCm)
{
    g_jumpLaunched = peakCm;
}

bool GetGameCameraPosition(float position[3])
{
    if (!g_gameCamValid)
        return false;
    std::memcpy(position, g_gameCamPos, sizeof(g_gameCamPos));
    return true;
}

void NoteJumpPredicted(float peakCm)
{
    g_jumpPeakPredicted = peakCm;
}

int GetArmJoints(float centres[][3], float radii[], int max)
{
    int n = 0;
    if (!g.active)
        return 0;
    for (const ArmCap& cap : g_caps)
        for (int j = 0; j < 3 && cap.valid && n < max; ++j, ++n)
        {
            std::memcpy(centres[n], cap.joint[j], sizeof(cap.joint[j]));
            radii[n] = cap.radius[j];
        }
    return n;
}

void SetFreezeArms(bool freeze)
{
    g_freezeArms = freeze;
}

void SetZoom(bool held)
{
    const float m = GetConfig().zoomMagnification;
    g.zoomTarget = held && m > 1.0f ? m : 1.0f;
}

float GetZoom()
{
    return g.active ? g.zoom : 1.0f;
}

void SetLocomotion(bool moving)
{
    g.locomotion = moving;
}

bool GetHeadWorld(float position[3], float rows[3][3])
{
    if (!g.active || !(g.haveFrameCamera || g.haveLastBase) || !g.posesValid)
        return false;
    const Mat4 base = !g.haveFrameCamera ? g.lastBase : g.replaceThisFrame ? g.frameRender : g.frameCamera;
    const Mat4 left  = InverseRigid(EyeView(base, 0));
    const Mat4 right = InverseRigid(EyeView(base, 1));
    for (int j = 0; j < 3; ++j)
    {
        position[j] = 0.5f * (left.m[3][j] + right.m[3][j]);
        for (int i = 0; i < 3; ++i)
            rows[i][j] = left.m[i][j];
    }
    return true;
}

bool GetGameCamera(D3DMATRIX* view, D3DMATRIX* proj)
{
    if (!g.haveFrameCamera || !g.haveSceneProj)
        return false;
    std::memcpy(view, &g.frameCamera, sizeof(D3DMATRIX));
    std::memcpy(proj, &g.sceneProj, sizeof(D3DMATRIX));
    return true;
}

bool GameArmsShown()
{
    return g.lastArmsTick != 0 && GetTickCount() - g.lastArmsTick < 300;
}

void SetCinema(bool on)
{
    if (on == g.cinema)
        return;
    g.cinema = on;
    if (on) ReleaseScannerArm();
    g.haveFilmHistory = g.haveFilmLens = false;
    g.stableValid = g.rigPrevValid = false;
    g.anchorPlayer = 0;
    if (!on)
        g.bodyYawValid = false;   // back in the game: the view starts where the game's camera looks
    if (on && GetConfig().lockCamera)
        VR_LOG_INFO("World stability: 3D film camera and lens paired, depth %.2f, convergence %.2f m.",
                    GetConfig().cutsceneDepth, GetConfig().cutsceneConvergence);
    VR_LOG_INFO(on ? "Cutscene: the game's camera took over; shown as a 3D film on the virtual screen."
                   : "Cutscene over: back to the game around you.");
}

bool CinemaActive()
{
    return g.cinema;
}

unsigned CatwalkDeck() { return g.cinema ? g.catwalkDeck : 0; }
void WatchLift(bool on)
{
    if (!on && g.watchLift)
        VR_LOG_INFO("Elevator: the lift was up to %.2f cm apart between the eyes, %.2f on average, over %u pairs.",
                    g.liftWorst, g.liftPairs ? g.liftSum / g.liftPairs : 0., g.liftPairs);
    if (on != g.watchLift) { g.liftSeen = 0; g.liftWorst = g.liftSum = 0; g.liftPairs = 0; }
    g.watchLift = on;
}
// Elev_Elev_01 rides at (-13200, y, 2400). The fixed wall pieces on that line all stand on
// whole metres. How far did the lift move between the left and the right picture?
static void NoteLift(const double position[4])
{
    if (std::fabs(position[0] + 13200) > .5 || std::fabs(position[2] - 2400) > .5 ||
        std::fabs(position[1] - 100 * std::round(position[1] / 100)) < 1)
        return;
    if (g.eye == 0) {
        if (g.liftFrame != g_frameNo) { g.liftFrame = g_frameNo; g.liftSeen = 0; }
        if (g.liftSeen < 8) g.liftY[g.liftSeen++] = position[1];
    } else if (g.liftSeen && g.liftFrame + 1 == g_frameNo) {
        double apart = 1e9;
        for (unsigned i = 0; i < g.liftSeen; ++i) apart = std::fmin(apart, std::fabs(position[1] - g.liftY[i]));
        g.liftSeen = 0;   // one sample a pair
        g.liftWorst = std::fmax(g.liftWorst, apart);
        g.liftSum += apart;
        ++g.liftPairs;
    }
}
int LastDrawStage() { return g_drawStage; }
bool LastDrawFarBone() { const bool wasFar = g_drawFarBone; g_drawFarBone = false; return wasFar; }
bool DualFiring() { return g_pairPose.tracked && (g_pairPose.kick[0] > 0.f || g_pairPose.kick[1] > 0.f); }

bool TakeScannerDeviceDraw()
{
    const bool device = g_scannerDeviceDraw;
    g_scannerDeviceDraw = false;
    return device;
}

bool TakeScannerHousingDraw()
{
    const bool housing = g_scannerHousingDraw;
    g_scannerHousingDraw = false;
    return housing;
}

bool TakeScannerSleeveDraw()
{
    const bool sleeve = g_scannerSleeveDraw;
    g_scannerSleeveDraw = false;
    return sleeve;
}

bool TakeSkipDraw()
{
    const bool skip = g_skipDraw;
    g_skipDraw = false;
    return skip;
}

unsigned FrameNumber()
{
    return g_frameNo;
}

bool GetBodyFrame(float head[3], float forward[3])
{
    float rows[3][3];
    if (!GetHeadWorld(head, rows))
        return false;
    float f[3] = { rows[2][0], 0.0f, rows[2][2] };
    if (g_torsoValid && g.headAim && g.replaceThisFrame)
    {
        // The torso (follows the head past a dead zone), local -> world.
        const Mat4 worldFromLocal = InverseRigid(g.frameRender);
        const float local[3] = { g_torso[0], 0.0f, g_torso[1] };
        float rot[3][3];
        RotationOf(worldFromLocal, rot);
        RotateRow(local, rot, f);
        f[1] = 0.0f;
    }
    const float n = std::sqrt(f[0] * f[0] + f[2] * f[2]);
    if (n < 0.2f)
        return false;
    forward[0] = f[0] / n;
    forward[1] = 0.0f;
    forward[2] = f[2] / n;
    return true;
}

bool TemplateHandsShown()
{
    // Both game gloves drawn from the template (their wrists seen) this or the last frames;
    // otherwise the suit draws its own gloves, so the hands never vanish.
    return g_templateDrawn && g_frameNo - g_templateDrawn <= 2 &&
           g_gloveFrame[0] && g_frameNo - g_gloveFrame[0] <= 2 && g_gloveFrame[1] && g_frameNo - g_gloveFrame[1] <= 2;
}

// LeftHandShift moves only the drawn left glove: the wrist the suit's forearm and cuff aim
// for is where the glove was before the shift (user, Dec 9: centre the glove over the cuff).
void UnshiftLeft(float p[3])
{
    if (g_mutantClaws || g.dualWeapon || g.twoHandGrip) return;
    const float d = GetConfig().leftHandShift;
    if (d == 0.0f || !g.handValid[0])
        return;
    const Mat4 hand = TemplateHandWorld(0);
    for (int k = 0; k < 3; ++k)
        p[k] -= hand.m[0][k] * d;
}

bool GetGloveWrist(int hand, float heel[3], float axis[3])
{
    if (g_mutantClaws) {
        if (hand<0 || hand>1 || !g.handXformValid || !g.clawAligned[hand]) return false;
        std::memcpy(heel,g.clawWrist[hand],sizeof(g.clawWrist[hand]));
        std::memcpy(axis,g.clawAxis[hand],sizeof(g.clawAxis[hand]));
        return true;
    }
    if (hand < 0 || hand > 1 || !g_gloveFrame[hand] || g_frameNo-g_gloveFrame[hand] > 1)
        return false;
    std::memcpy(heel,g_gloveHeel[hand],sizeof(g_gloveHeel[hand]));
    std::memcpy(axis,g_gloveDir[hand],sizeof(g_gloveDir[hand]));
    if (hand == 0 && gamestate::HoldsScanner()!=1 && !g_melee.Visible() && !rifle::LeverLatched() && !LeftReloadPose())
        UnshiftLeft(heel);
    return true;
}

bool GetWristTarget(int hand, float position[3])
{
    if (g_mutantClaws)
    {
        float axis[3];
        if (GetGloveWrist(hand,position,axis)) return true;
        if (hand < 0 || hand > 1 || g_lastWristFrame[hand] != g_frameNo) return false;
        std::memcpy(position,g_lastWrist[hand],sizeof(g_lastWrist[hand]));
        return true;
    }
    if (g_melee.Visible())
    {
        float axis[3];
        if (GetGloveWrist(hand,position,axis)) return true;
        // Use the IK wrist when a pass omitted the visible glove.
        if (hand<0 || hand>1 || !g_lastWristFrame[hand] || g_frameNo-g_lastWristFrame[hand]>1)
            return false;
        std::memcpy(position,g_lastWrist[hand],sizeof(g_lastWrist[hand]));
        return true;
    }
    if (wheel::Unarmed() || gamestate::HoldsScanner()==1 ||
        (hand==0 && !g_mutantClaws && gamestate::HoldsWeaponType("BBG")) ||
        // v0.1.136 (user: the forearm shifts back and forth when equipping the shotgun):
        // the mod poses its left glove, so the wrist is that glove's heel. The animated
        // wrist belongs to the hidden switch clip; the arm jumped between the two each
        // time they were more than 30 cm apart.
        (hand==0 && shotgun::Held()) ||
        gamestate::HoldsWeaponType("Dual Shotguns") ||   // v0.1.137: the same for both arms of the pair
        (hand>=0 && hand<2 && (muzzle::EmptyPairHands() & (1u<<hand))) ||
        (hand==0 && (rifle::LeverLatched() || LeftReloadPose() ||
                     (g.twoHandGrip && g_leftGripOnGun && rifle::Held()))))
    {
        float axis[3];
        return GetGloveWrist(hand,position,axis);
    }
    if (hand == 1 && g_rightGloveFrame && g_frameNo-g_rightGloveFrame <= 1)
    {
        std::memcpy(position,g_rightGloveHeel,sizeof(g_rightGloveHeel));
        return true;
    }
    if (hand < 0 || hand > 1 || g_lastWristFrame[hand] == 0 || g_frameNo - g_lastWristFrame[hand] > 3)
        return false;
    std::memcpy(position, g_lastWrist[hand], sizeof(g_lastWrist[hand]));
    if (hand == 0)
        UnshiftLeft(position);
    return true;
}

void TrackingVelocityToWorld(const float metresPerSecond[3],float world[3])
{
    // Same XR basis and scale as PoseToEngine. Use only the rotation
    // at release so stick movement and snap turns add no hand motion.
    const Mat4 base=!g.haveFrameCamera ? g.lastBase : g.replaceThisFrame ? g.frameRender : g.frameCamera;
    const auto fromLocal=InverseRigid(base);
    for (int i=0;i<3;++i)
        world[i]=(-metresPerSecond[0]*fromLocal.m[0][i]+metresPerSecond[1]*fromLocal.m[1][i]
                  -metresPerSecond[2]*fromLocal.m[2][i])*kMetresToEngine*GetConfig().worldScale;
}

bool GetHandWorld(int hand, float position[3], float forward[3], float up[3], bool rawController,
                  ControllerAxes* physicalAxes)
{
    if (hand < 0 || hand > 1 || !g.handValid[hand] || !g.active || !(g.haveFrameCamera || g.haveLastBase))
        return false;
    // Same base as GetHeadWorld: the rendered camera, or in cutscenes the game's own.
    // Between frames (input runs at Present): the last frame's.
    const Mat4 base = !g.haveFrameCamera ? g.lastBase : g.replaceThisFrame ? g.frameRender : g.frameCamera;
    const Mat4 worldFromLocal = InverseRigid(base);
    const Mat4 h = Mul(rawController ? g.localFromHandRaw[hand] : g.localFromHand[hand], worldFromLocal);
    if (physicalAxes)
    {
        const Mat4 tracked = Mul(g.localFromController[hand],worldFromLocal);
        std::memcpy(physicalAxes->forward,tracked.m[2],sizeof(physicalAxes->forward));
        std::memcpy(physicalAxes->up,tracked.m[1],sizeof(physicalAxes->up));
    }
    for (int j = 0; j < 3; ++j)
    {
        position[j] = h.m[3][j];
        forward[j]  = h.m[2][j];
        up[j]       = h.m[1][j];
    }
    return true;
}

bool GetWaistFrame(bool left, D3DMATRIX& frame, bool world)
{
    static items::Belt belt;
    float head[3], yaw;
    if (!GetHeadLocal(head,yaw)) return false;
    frame=belt.At(head,yaw,left);
    if (!world) return true;
    if (!g.haveFrameCamera && !g.haveLastBase) return false;
    const Mat4 base=!g.haveFrameCamera ? g.lastBase : g.replaceThisFrame ? g.frameRender : g.frameCamera;
    ToD3D(Mul(FromD3D(frame),InverseRigid(base)),&frame);
    return true;
}

bool GetGrenadePalm(int hand, float position[3], float forward[3], float up[3], bool drawing)
{
    // Visual correction only. Input and release continue to use tracked poses.
    if (drawing && hand==1 && g.handValid[1] && g_rightPalmFrame==g_frameNo &&
        grenade::RightHandCarrying() && gamestate::HoldsScanner()==0 && !g_melee.Visible())
    {
        const float contact[]={-kPalmBind[0][0],g_haveLeftContact ? g_leftPalmY : g_rightPalmY,kPalmBind[0][2]};
        float surface[3],out[3],fingers[3];
        for (int i=0;i<3;++i)
        {
            const float* row=g_rightPalmBone+4*i;
            surface[i]=Dot3(row,contact)+row[3];
            out[i]=-row[1];
            fingers[i]=-row[2];
        }
        if (std::isfinite(Length3(surface)) && Normalize3(out) && Normalize3(fingers))
        {
            items::PalmPose(1,surface,out,fingers,position,forward,up);
            return true;
        }
    }
    if (hand<0 || hand>1 || !g_havePalm[hand] || !g.handValid[hand] ||
        !(g.haveFrameCamera || g.haveLastBase)) return false;
    const Mat4 base=!g.haveFrameCamera ? g.lastBase : g.replaceThisFrame ? g.frameRender : g.frameCamera;
    const Mat4 fromHand=Mul(g.localFromHandRaw[hand],InverseRigid(base));
    float centre[3], face[3], top[3];
    items::PalmPose(hand,g_palmSurface[hand],g_palmOut[hand],g_palmForward[hand],centre,face,top);
    TransformPoint(centre,fromHand,position);
    RotateVec(face,fromHand,forward);
    RotateVec(top,fromHand,up);
    return true;
}

bool ConsumeGripChanged()
{
    const bool changed = g.gripChanged;
    g.gripChanged = false;
    return changed;
}

// A small frame-rate independent follow delay, bounded even on sudden
// tracking jumps. Never feed the filtered pose back into raw hand tracking.
struct ItemWeight
{
    Mat4 last{};
    uintptr_t item=0;
    ULONGLONG tick=0;
    static constexpr float previousScale=1.15f*1.15f;
    static float ScaleFor(const char* type)
    {
        const bool unchanged=!*type || std::strstr(type,"Eagle") || std::strstr(type,"Pistol") ||
            std::strstr(type,"Grenade") || std::strstr(type,"Bean") ||
            !std::strcmp(type,"Scanner") || !std::strncmp(type,"Mutation",8);
        return unchanged ? previousScale : previousScale*1.30f;
    }
    Mat4 Follow(const Mat4& pose,uintptr_t held,ULONGLONG now,float weightScale,bool heavy,
                bool steadyBbg=false,float displayStep=0.f)
    {
        const float ms=float(now-tick);
        float d[3],cosine=-1.f;
        for(int k=0;k<3;++k) {
            d[k]=last.m[3][k]-pose.m[3][k];
            cosine+=Dot3(last.m[k],pose.m[k]);
        }
        const float distance=Length3(d);
        if (held && held==item && ms<60 && distance<18.f && cosine>1.4f) {
            const float angle=std::acos(std::clamp(.5f*cosine,-1.f,1.f));
            float tau=weightScale*(heavy ? 11.f : 8.f);
            float elapsed=ms;
            if (steadyBbg) {
                // A small rotation is conspicuous at the end of the long barrel.
                // Use the headset pair interval to avoid coarse Windows tick
                // steps. Fade back to ordinary weight for deliberate movement.
                if (displayStep>0.f && displayStep<.06f) elapsed=displayStep*1000.f;
                // v0.9.69: still jittery at 27 ms. Hold small motions
                // (under ~3 cm / 4 deg) for up to 60 ms.
                const float motion=std::max(distance/3.f,angle/.07f);
                tau+=(60.f-tau)*std::clamp((1.f-motion)/.75f,0.f,1.f);
            }
            const float lag=std::min({std::exp(-elapsed/tau),
                                      weightScale*(heavy ? .8f : .6f)/std::max(.001f,distance),
                                      weightScale*(heavy ? .016f : .012f)/std::max(.001f,angle)});
            constexpr float origin[3]={};
            last=melee::BlendAt(pose,last,origin,lag);
        } else last=pose;
        item=held; tick=now;
        return last;
    }
};

// BOARDING: the scientist's booth glass stops the hands and the gun (booth_glass.hpp).
// Only near the booth, and only in that level (the booth's door object is
// where the level puts it). A fast arrival knocks: the game's HITGLASS and a
// short pulse on that hand.
void KeepHandsOutOfBoothGlass()
{
    static DWORD checkedAt = 0;
    static bool  inLevel = false, logged = false;
    static float lastGap[2] = { 1e9f, 1e9f };
    static LARGE_INTEGER lastTime{}, lastKnock[2]{};
    if (!g.active || g.cinema || !(g.haveFrameCamera || g.haveLastBase))
        return;
    float head[3], rows[3][3];
    if (!GetHeadWorld(head, rows) || !glass::NearBooth(head))
    {
        lastGap[0] = lastGap[1] = 1e9f;
        return;
    }
    const DWORD tick = GetTickCount();
    if (!checkedAt || tick - checkedAt > 2000)
    {
        checkedAt = tick;
        static const float door[3] = { 4719.f, -6105.f, 21219.f };   // Ex_SecCheckPoint_door #77
        inLevel = gamestate::Valid() && gamestate::StaticObjectAt(0x2A1C7FDE31469800ull, door);
    }
    if (!inLevel)
        return;
    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    float dt = lastTime.QuadPart ? float(now.QuadPart - lastTime.QuadPart) / float(frequency.QuadPart) : 0.f;
    lastTime = now;
    if (dt <= 0.f || dt > 0.1f) dt = 0.f;

    const Mat4 base = !g.haveFrameCamera ? g.lastBase : g.replaceThisFrame ? g.frameRender : g.frameCamera;
    const Mat4 worldFromLocal = InverseRigid(base);
    const bool armed = !wheel::Unarmed() && gamestate::Valid() && gamestate::HoldsGun();
    for (int h = 0; h < 2; ++h)
    {
        if (!g.handValid[h])
        {
            lastGap[h] = 1e9f;
            continue;
        }
        const Mat4 w = Mul(g.localFromHand[h], worldFromLocal);
        const bool gunHand = armed && h == 1;
        // Gun barrel or fingertips ahead of the grip. An empty hand also tests its
        // knuckles' width (4 cm either side), so the glove's edge can't slip through
        // (user, Dec 17: "my hand clips through the reinforced glass").
        const float reach = gunHand ? 32.f : 16.f;
        float points[5][3];
        const int count = gunHand ? 3 : 5;
        for (int j = 0; j < 3; ++j)
        {
            points[0][j] = w.m[3][j];
            points[1][j] = w.m[3][j] + w.m[2][j] * reach * 0.5f;
            points[2][j] = w.m[3][j] + w.m[2][j] * reach;
            points[3][j] = points[1][j] + w.m[0][j] * 4.f;
            points[4][j] = points[1][j] - w.m[0][j] * 4.f;
        }
        float push[2], gap = 1e9f;
        const float depth = glass::Push(head, points, count, push, &gap);
        // Knock: reaching the glass this frame, moving toward it fast enough.
        if (depth > 0.f && lastGap[h] < 1e8f && lastGap[h] >= glass::kSkinCm && dt > 0.f)
        {
            const float speed = (lastGap[h] - gap) / dt;
            const float since = lastKnock[h].QuadPart ? float(now.QuadPart - lastKnock[h].QuadPart) / float(frequency.QuadPart) : 1e9f;
            if (speed > glass::kKnockCmPerS && since > glass::kKnockGapS)
            {
                lastKnock[h] = now;
                sound::Play(sound::Effect::GlassKnock);
                xr::PulseHand(h, speed > 150.f ? 1.f : 0.6f, 0.04f);
                VR_LOG_INFO("Glass: %s knocked on the scientist's booth glass at %.0f cm/s.",
                            gunHand ? "the gun" : h ? "the right hand" : "the left hand", speed);
            }
        }
        lastGap[h] = depth > 0.f ? glass::kSkinCm - depth : gap;
        if (depth <= 0.f)
            continue;
        // World push (x, z) -> the hand's camera-local frame (local = world * base).
        // All three copies of the hand pose move: the glove is drawn from the raw pose
        // (TemplateHandWorld) and an empty hand from the controller pose; pushing only
        // localFromHand stopped the gun but let the glove pass through the glass.
        for (int j = 0; j < 3; ++j)
        {
            const float d = push[0] * base.m[0][j] + push[1] * base.m[2][j];
            g.localFromHand[h].m[3][j] += d;
            g.localFromHandRaw[h].m[3][j] += d;
            g.localFromController[h].m[3][j] += d;
        }
        if (!logged)
        {
            logged = true;
            VR_LOG_INFO("Glass: the scientist's booth glass stops the hands and gun (pushed %.1f cm back).", depth);
        }
    }
}

void SetHandPoses(const bool valid[2], const float orientation[2][4], const float position[2][3])
{
    // Hold the hands for the right-eye frame so both eyes agree.
    if (g.active && g.eye == 1)
        return;
    // RiflePitch: both rifles tilt down from the controller. The hand
    // pose itself is turned, so the rifle, its aim (hand aim), the crosshair and its
    // magazine / lever all agree. Dual rifles: both hands.
    const char* type = gamestate::Valid() ? gamestate::CurrentWeaponType() : "";
    const bool single = std::strcmp(type, "SMP Rifle") == 0 || std::strcmp(type,"Sniper Rifle")==0;
    const bool pairedShotguns = std::strcmp(type, "Dual Shotguns") == 0;
    const unsigned emptyHands=pairedShotguns ? muzzle::EmptyShotgunHands() : 0u;
    const bool dual = pairedShotguns || std::strcmp(type,"Dual SMP Rifles")==0;
    const bool shotgun = pairedShotguns || std::strcmp(type, "Shotgun") == 0;
    // User, Dec 17: "when holding the BBG make arms more relaxed, similar to the shotgun".
    // The BBG had no tilt, so the controller had to be held level (wrist cocked, arms
    // raised). It now gets the shotgun's 15 degree tilt and its heavier follow; the rail
    // grip, aim and flash all follow the tilted hand pose.
    // User, Dec 18: Meson arms should relax like the shotgun's so they never have to
    // stretch. With its handle, the Meson gets the same 15 degree tilt and heavier follow.
    const bool mesonRelaxed = std::strcmp(type,"Meson Cannon")==0 && GetConfig().mesonHandle;
    const bool bbgHeld = std::strcmp(type, "BBG") == 0 || mesonRelaxed;
    static ItemWeight weight[2];
    const auto now=GetTickCount64();
    const uintptr_t item=*type && g.active && !g.cinema && !g_melee.Visible() &&
        !wheel::Unarmed() && !xr::IsMenuMode() && gamestate::PlayerHasControl() &&
        gamestate::HoldsGun() && std::strncmp(type,"Mutation",8)!=0 ? gamestate::CurrentWeapon() : 0;
    const float scale=ItemWeight::ScaleFor(type);
    const bool steadyBbg=item && (!std::strcmp(type,"BBG") || mesonRelaxed);
    static bool loggedBbg=false;
    if (steadyBbg && !loggedBbg) {
        loggedBbg=true;
        VR_LOG_INFO("BBG: steadying small grip movements before aiming and drawing both eyes.");
    }
    static bool loggedWeight=false;
    if (item && !loggedWeight && scale>ItemWeight::previousScale) {
        loggedWeight=true;
        VR_LOG_INFO("Hands: 30 percent more weapon weight. Pistols and grenades keep their previous feel.");
    }
    // v0.1.77: each gun's own pitch from the VR settings menu (+ = barrel up), on the
    // hand(s) holding it. The defaults are the old built-in tilts.
    const int pitchGun = PitchGunIndex(type);
    const float pitch = wheel::Unarmed() || pitchGun < 0 ? 0.0f : -GetConfig().weaponPitch[pitchGun] * 0.01745329f;
    (void)single;
    static bool loggedBbgTilt=false;
    if (bbgHeld && !mesonRelaxed && !wheel::Unarmed() && !loggedBbgTilt) {
        loggedBbgTilt=true;
        VR_LOG_INFO("BBG: tilted 15 degrees down from the controller like the shotgun, so the arms can relax.");
    }
    static bool loggedMesonTilt=false;
    if (mesonRelaxed && !wheel::Unarmed() && !loggedMesonTilt) {
        loggedMesonTilt=true;
        VR_LOG_INFO("Meson: tilted 15 degrees down with the shotgun's heavier follow, so the arms can relax.");
    }
    for (int h = 0; h < 2; ++h)
    {
        g.handValid[h] = valid[h] || (h == 0 && g_leftFrozen && g_leftFrozenValid);
        if (!g.handValid[h]) {
            weight[h]={};
            continue;
        }
        if (h == 0 && g_leftFrozen)
            g.localFromHand[h] = g_leftFrozenValid || !valid[h] ? g_leftFrozenPose
                                 : FreezeLeft(PoseToEngine(orientation[h], position[h], GetConfig().worldScale));
        else
            g.localFromHand[h] = PoseToEngine(orientation[h], position[h], GetConfig().worldScale);
        g.localFromController[h] = g.localFromHand[h];
        const bool emptySide=(emptyHands & (1u<<h))!=0;
        // VR SETTINGS Gun Pitch: every held gun, on the hand(s) holding it (+ tilts the barrel up).
        const bool gunHand = !emptySide && item && (h == 1 || std::strncmp(type,"Dual",4)==0);
        const float handPitch = (!emptySide && (h == 1 || dual) ? pitch : 0.0f) -
                                (gunHand ? GetConfig().gunPitch * 0.01745329f : 0.0f);
        if (handPitch != 0.0f)
        {
            Mat4 r = Identity();
            const float s = std::sin(handPitch), c = std::cos(handPitch);
            r.m[1][1] = c;  r.m[1][2] = s;    // up leans forward
            r.m[2][1] = -s; r.m[2][2] = c;    // forward leans down
            g.localFromHand[h] = Mul(r, g.localFromHand[h]);
        }
        g.localFromHandRaw[h] = g.localFromHand[h];
        const bool holding=!emptySide && (h==1 || std::strncmp(type,"Dual",4)==0);
        g.localFromHand[h]=weight[h].Follow(g.localFromHand[h],holding ? item : 0,now,scale,shotgun || bbgHeld,
                                           steadyBbg && h==1,g.viewStep);
        // The single-item grip offset otherwise shortens only the right arm of a pair.
        if (h == 1 && std::strncmp(type,"Dual",4)!=0 && !gamestate::HoldsMutation() && !wheel::Unarmed() &&
            GetConfig().body == BodyMode::HazmatResponder &&
            gamestate::Valid() && gamestate::PlayerHasControl() && gamestate::HoldsGun() && !xr::IsMenuMode())
        {
            g.localFromHand[h] = Mul(Translation(0,0,-hazmat::kWeaponGripPullback),g.localFromHand[h]);
            static bool logged = false;
            if (!logged) VR_LOG_INFO("Hazmat avatar: brought the weapon grip back six inches.");
            logged = true;
        }
    }
    KeepHandsOutOfBoothGlass();
}

bool HandAimActive()
{
    return g.active && g.headAim && g.handAimUsed;
}

bool MutantHeadAim()
{
    return GetConfig().mutantHeadAim && !wheel::Unarmed() && gamestate::Valid() && gamestate::HoldsMutation();
}

bool GetScopeLens(D3DMATRIX& lens)
{
    if (g_lensPoseFrame!=g_frameNo || !g.handValid[1] || !g.posesValid || g.cinema ||
        !HandAimActive() || wheel::Unarmed() || !gamestate::HoldsWeaponType("Sniper Rifle")) return false;
    lens=g_lensPose;
    return true;
}

bool GetScopeEyes(D3DMATRIX (&eyes)[2])
{
    D3DMATRIX lens{};
    if (!g.handValid[1] || !g.posesValid || g.cinema ||
        !HandAimActive() || wheel::Unarmed()) return false;
    if (gamestate::HoldsWeaponType("SMP Rifle")) {
        // Grip is sampled before the first VIEW of this eye. The SMG's
        // optic-to-hand offset and current OpenXR poses already suffice.
        if (!g.smpLensItem || g.smpLensItem!=gamestate::CurrentWeapon() || g_frameNo-g.smpLensFrame>10)
            return false;
        const Mat4 local=Mul(g.smpLensInHand,g.localFromHand[1]);
        for (int i=0;i<2;++i) ToD3D(Mul(local,g.eyes[i].eyeFromCamera),&eyes[i]);
        return true;
    }
    if (!g.haveFrameCamera || !gamestate::HoldsWeaponType("Sniper Rifle")) return false;
    Mat4 local{};
    if (GetScopeLens(lens)) {
        local=Mul(FromD3D(lens),g.frameRender);
        // Retain the offset only, never a frozen world pose. At eye contact
        // the engine can cull the entire lens on its own near plane.
        g.lensInHand=Mul(local,InverseRigid(g.localFromHand[1]));
        g.lensItem=gamestate::CurrentWeapon();
    } else {
        if (!g.followLens || !g.lensItem || g.lensItem!=gamestate::CurrentWeapon()) return false;
        local=Mul(g.lensInHand,g.localFromHand[1]);
    }
    for (int i=0;i<2;++i) ToD3D(Mul(local,g.eyes[i].eyeFromCamera),&eyes[i]);
    return true;
}

// Both eyes sample this point on the shot ray. The close-up is photographed
// from the right eye, even though it is captured during the first Present.
static bool SmpScopeRay(int eye,float ray[3])
{
    int fp=0;
    while (fp<2 && !g_rifleMuzzle[0][fp].known) ++fp;
    float origin[3], direction[3], point[3];
    if (!SmpShotLocal(fp,origin,direction)) return false;
    const float d=g.smpScopeAimCm>0.f ? g.smpScopeAimCm : (std::max)(45.f,GetConfig().aimConvergence*100.f);
    for (int i=0;i<3;++i) point[i]=origin[i]+direction[i]*d;
    TransformPoint(point,g.eyes[eye].eyeFromCamera,ray);
    return ray[2]>0.f && std::isfinite(ray[0]) && std::isfinite(ray[1]);
}

void PrepareScopePass(float zoom)
{
    // Called only for a continuing close-up. The hands and both eyes
    // have already been sampled for this pair, before the first VIEW.
    if (!g.handValid[1] || !g.posesValid || g.cinema || !HandAimActive() || wheel::Unarmed()) return;
    const bool smp=gamestate::HoldsWeaponType("SMP Rifle");
    if (smp) {
        if (!g.smpLensItem || g.smpLensItem!=gamestate::CurrentWeapon() || g_frameNo-g.smpLensFrame>10) return;
    } else if (!g.lensItem || g.lensItem!=gamestate::CurrentWeapon() ||
               !gamestate::HoldsWeaponType("Sniper Rifle")) return;
    const Mat4 local=Mul(smp ? g.smpLensInHand : g.lensInHand,g.localFromHand[1]);
    float amount=0;
    for (int i=0;i<2;++i) {
        D3DMATRIX pose{};
        ToD3D(Mul(local,g.eyes[i].eyeFromCamera),&pose);
        amount=(std::max)(amount,scope::NearEye(pose,true,smp ? scope::Weapon::Smp : scope::Weapon::Sniper));
    }
    g.followLens=amount>.01f;
    if (g.eye!=0 || amount<1.f || !(zoom>1.f && zoom<=12.f)) return;
    // GetLaser's forward ray in the first eye. Recenter the projection
    // on that ray without changing the view, depth or gameplay camera.
    const Mat4 hand=Mul(g.localFromHand[1],g.eyes[0].eyeFromCamera);
    float smpRay[3];
    if (smp && !SmpScopeRay(1,smpRay)) return;
    const float* ray=smp ? smpRay : hand.m[2];
    if (!(ray[2]>(smp ? 1.f : .75f) && std::isfinite(ray[0]) && std::isfinite(ray[1]))) return;
    const float scale=zoom/scope::kField;
    g.scopeOffsetX= scale*ray[0]/ray[2];
    g.scopeOffsetY=-scale*ray[1]/ray[2];
    g.scopeZoom=zoom;
    g.smpScopeRightView=smp;
    g.w2cDirty=true;
}

float ScopeRenderZoom() { return g.scopeZoom; }

bool GetSmpScopeAim(float direction[3])
{
    float eyeRay[3];
    if (!SmpScopeRay(g.eye,eyeRay)) return false;
    RotateVec(eyeRay,InverseRigid(EyeView(g.frameRender,g.eye)),direction);
    return true;
}

bool GetSmpScopeProbe(D3DMATRIX* view,D3DMATRIX* proj,float origin[3],float direction[3])
{
    float from[3],aim[3];
    int fp=0;
    while (fp<2 && !g_rifleMuzzle[0][fp].known) ++fp;
    if (!g.haveFrameCamera || !g.haveSceneProj || !SmpShotLocal(fp,from,aim)) return false;
    const auto world=InverseRigid(g.frameRender);
    TransformPoint(from,world,origin);
    RotateVec(aim,world,direction);
    ToD3D(EyeView(g.frameRender,WorldEye()),view);
    ToD3D(WorldProjection(g.sceneProj),proj);
    return true;
}

void SetSmpScopeAimDistance(float cm) { g.smpScopeAimCm=cm; }

bool GetLaser(D3DMATRIX* view, D3DMATRIX* proj, float origin[3], float direction[3])
{
    if (wheel::Unarmed() || !g.active || !g.headAim || !g.haveFrameCamera || !g.haveSceneProj || !g.posesValid || !g.handValid[1])
        return false;
    ToD3D(EyeView(g.frameRender, g.eye), view);
    ToD3D(EyeProjection(g.sceneProj, g.eye), proj);
    // The pistol: the crosshair is on its drawn barrel's line (where its shots go).
    if (PistolBarrel(origin, direction))
        return true;
    const Mat4 hand = Mul(g.localFromHand[1], InverseRigid(g.frameRender));
    for (int i = 0; i < 3; ++i)
    {
        origin[i]    = hand.m[3][i];
        direction[i] = hand.m[2][i];
    }
    return true;
}

const float* FilterVertexShaderConstants(UINT startRegister, const float* data, UINT vector4fCount,
                                         float* scratch, UINT scratchVector4fCapacity)
{
    if (!data)
        return data;
    NoteVsLayout(startRegister, vector4fCount);

    // Skinning bones (3 vec4 at c0 + 3n): noted here, re-posed in BeforeDraw.
    if (vector4fCount == kBoneRegisters && startRegister % kBoneRegisters == 0 &&
        startRegister / kBoneRegisters < static_cast<UINT>(State::kBoneSlots))
    {
        NoteBone(startRegister, data);
        return data;
    }
    if (vector4fCount < 4 || !g.haveSceneView || !g.haveSceneProj)
        return data;

    // Shaders upload the camera's world-to-clip matrix (skinned meshes) or a
    // per-object local-to-clip matrix (Object * W2C, the rest of the world).
    // Look for either in any register of the call.
    UpdateW2C();
    if (!g.haveClipBasis)
        return data;
    float* out = nullptr;
    for (UINT k = 0; k + 4 <= vector4fCount; ++k)
    {
        const float* block = data + k * 4;
        double object[4][4];
        Layout layout = Layout::None;
        if (MatchClip(block, false, object))
            layout = Layout::Plain;
        else if (MatchClip(block, true, object))
            layout = Layout::Transposed;
        if (layout == Layout::None)
            continue;

        const bool isObject = !IsIdentityD(object);

        ++g.vsMatched;
        if (isObject)
            ++g.vsObject;
        if (!g.loggedVsMatch || (isObject && g.vsObject == 1))
        {
            g.loggedVsMatch = true;
            VR_LOG_INFO("SetVertexShaderConstantF hook: found a %s matrix at c%u (%s) in a c%u, %u-vec4 upload.",
                        isObject ? "per-object local-to-clip" : "camera world-to-clip", startRegister + k,
                        layout == Layout::Transposed ? "transposed" : "not transposed", startRegister, vector4fCount);
        }

        if (!g.active || !g.posesValid)
        {
            k += 3;
            continue;
        }

        if (g.watchLift && g.cinema && isObject) NoteLift(object[3]);
        g.catwalkDeck = g.cinema && isObject ? catwalk::Deck(object[3]) : 0;
        if (isObject)
        {
            if (const double drop = hatch::Drop(object[3], InverseRigid(g.renderView).m[3][1]))
            {
                object[3][1] -= drop;
                static bool logged = false;
                if (!logged)
                    VR_LOG_INFO("Elevator shaft: the hidden second hatch is drawn %.0f cm lower, so the two no longer flicker.", drop);
                logged = true;
            }
            if (const double push = hatch::WallPush(object[3], InverseRigid(g.renderView).m[3][1]))
            {
                object[3][2] += push;
                static bool logged = false;
                if (!logged)
                    VR_LOG_INFO("Elevator shaft: the doubled wall behind the elevator is drawn up to %.0f cm deeper, so its two copies no longer flicker.",
                                hatch::kWallPush);
                logged = true;
            }
        }

        // Object * eye W2C
        Mat4 patched;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
            {
                double sum = 0.0;
                for (int t = 0; t < 4; ++t)
                    sum += object[i][t] * g.eyeW2C.m[t][j];
                patched.m[i][j] = static_cast<float>(sum);
            }

        if (!out)
        {
            if (vector4fCount > scratchVector4fCapacity)
            {
                if (!g.loggedVsOverflow)
                {
                    g.loggedVsOverflow = true;
                    VR_LOG_WARN("SetVertexShaderConstantF: %u vec4 is more than the %u-vec4 buffer; not patched.",
                                vector4fCount, scratchVector4fCapacity);
                }
                return data;
            }
            std::memcpy(scratch, data, vector4fCount * 4 * sizeof(float));
            out = scratch;
        }

        float* target = out + k * 4;
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j)
                target[i * 4 + j] = layout == Layout::Transposed ? patched.m[j][i] : patched.m[i][j];
        ++g.vsPatched;
        k += 3;   // skip the rest of this matrix
    }
    return out ? out : data;
}

AimState GetAim()
{
    return g.aim;
}

void TurnBody(float radiansRight)
{
    if (g.bodyYawValid)
        g.bodyYaw = WrapAngle(g.bodyYaw - g.hand * radiansRight);
}

// Match the initial tracked-camera alignment at the last hidden move.
// Use the marker heading even if hand aim has already turned the game view.
bool FaceCheckpoint(float worldYaw)
{
    if (!g.active || !g.posesValid || !g.headAim || g.cinema) return false;
    g.bodyYaw = WrapAngle(worldYaw - g.headYaw);
    g.bodyYawValid = true;
    g.aimMismatchFrames = 0;
    g.aim = AimState{};
    g.stableValid = false;
    return true;
}

bool HeadAimActive()
{
    return g.active && g.headAim && g.bodyYawValid;
}

void LogStats()
{
    VR_LOG_INFO("World stability: %lu body anchors, %lu filtered camera views, %lu locked pairs, %lu rejected pairs.",
                g.anchoredViews, g.fallbackViews, g.lockedPairs, g.rejectedPairs);
    if (g.filmPairs)
        VR_LOG_INFO("World stability: %lu paired film views, %lu film camera starts or cuts.",g.filmPairs,g.filmResets);
    if (g.projectedTextures || g.headCopies)
        VR_LOG_INFO("World stability: %lu camera-space projectors corrected, %lu restored head views.",
                    g.projectedTextures,g.headCopies);
    VR_LOG_INFO("Matrices: VIEW %lu calls (%lu patched, %lu camera-locked, %lu sprite, %lu menu) | "
                "PROJECTION %lu calls (%lu patched) | stereo %s",
                g.viewCalls, g.viewPatched, g.viewLocked, g.spritePatched, g.menuViews, g.projCalls, g.projPatched,
                g.active ? (g.eye == 0 ? "ACTIVE (left)" : "ACTIVE (right)") : "inactive");
    if (g.vsLayoutCount > 0)
        VR_LOG_INFO("Matrices: shader clip matrices %lu found (%lu per-object), %lu patched", g.vsMatched, g.vsObject,
                    g.vsPatched);
    if (g.bonesMoved || g.fpDraws || g.unreadable)
        VR_LOG_INFO("Arms: %lu bone uploads re-posed in %lu first-person draws (%lu left-arm bones, %lu two-handed draws) "
                    "| %lu draws analysed, %lu unreadable | left hand at (%.1f, %.1f, %.1f) cm (game view) | %lu arm IK solves, %lu draws held still through the game's reload",
                    g.bonesMoved, g.fpDraws, g.leftBones, g.gripDraws, g.analysed, g.unreadable, g.anchorLeft[0],
                    g.anchorLeft[1], g.anchorLeft[2], g_ikSolves, g_frozenDraws);
    if (g.bonesMoved || g.fpDraws)
    {
        int rig = 0, world = 0;
        for (const auto& t : g_rigTracks)
            (t.second.score >= 4 ? rig : world) += 1;
        VR_LOG_INFO("Arms: near-camera skinned meshes: %d follow the camera (first person), %d stay in the world "
                    "(characters, left alone); %lu draws left alone", rig, world, g_notRigDraws);
        if (GetConfig().pairCharacterPoses)
            VR_LOG_INFO("Stereo: %lu character draws shown to the right eye with the left eye's pose, %lu not matched.",
                        g_pairReplayed, g_pairRejected);
        VR_LOG_INFO("Hands: %lu hand draws with no weapon (%lu bones without a recorded pose), %lu sleeve bones folded "
                    "into the wrists, %u recorded hand bones, %lu own sleeve / glove draws hidden with no weapon",
                    g_noWeaponHandDraws, g_noWeaponFallbackDraws, g_foldedBones,
                    static_cast<unsigned>(g_handRecords.size()), g_noWeaponLeftovers);
        VR_LOG_INFO("Hands: pistol template %u bones | %lu glove draws posed from it (%lu bones), %lu not (unknown bone) | "
                    "shown now %d (gloves seen: left %d, right %d frames ago) | %lu unproven draws hidden after putting the gun away",
                    static_cast<unsigned>(g_template.size()), g_templateDraws, g_templateBones, g_templateMisses,
                    TemplateHandsShown() ? 1 : 0, g_gloveFrame[0] ? static_cast<int>(g_frameNo - g_gloveFrame[0]) : -1,
                    g_gloveFrame[1] ? static_cast<int>(g_frameNo - g_gloveFrame[1]) : -1, g_unprovenHidden);
    }
    if (g.headAim)
    {
        VR_LOG_INFO("Head aim: body yaw %.1f deg, head yaw %.1f pitch %.1f deg, game yaw %.1f pitch %.1f deg | "
                    "body sway up to %.1f cm (ignored) | game camera offset from the body (%.1f, %.1f, %.1f) cm, "
                    "%lu samples | gun ray %s %.0f cm",
                    g.bodyYaw * kRadToDeg, g.headYaw * kRadToDeg, g.headPitch * kRadToDeg, g.frameYaw * kRadToDeg,
                    g.framePitch * kRadToDeg, g.swayMax, g.rigOffset[0], g.rigOffset[1], g.rigOffset[2], g.rigSamples,
                    g.aimDistanceValid ? "hits at" : "(no hit measured)", g.aimDistanceCm);
        g.swayMax = 0.0f;
        VR_LOG_INFO("Jumps: highest jump since the last stats %.1f cm in the game, shown as %.1f cm (JumpBoost %.2f)", g.riseMax, g.riseMax * GetConfig().jumpBoost, GetConfig().jumpBoost);
        g.riseMax = 0.0f;
    }
}

} // namespace vr::stereo
