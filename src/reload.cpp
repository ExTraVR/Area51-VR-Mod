#include "reload.hpp"

#include "ammo.hpp"
#include "config.hpp"
#include "gamestate.hpp"
#include "grenade.hpp"
#include "hand_items.hpp"
#include "log.hpp"
#include "muzzle.hpp"
#include "rifle.hpp"
#include "shotgun.hpp"
#include "sight.hpp"
#include "sound.hpp"
#include "stereo.hpp"
#include "wheel.hpp"
#include "xr_session.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace vr::reload {
namespace {

// LOCAL engine space: +X left, +Y up, +Z forward, centimetres. Matrices are
// row-vector frames: rows X, Y, Z axes, row 3 = position.
constexpr float kMagSize[3]      = { 2.6f, 12.0f, 3.6f };   // width, height (Y = up the grip), depth
constexpr float kMagwell[3]      = { 0.0f, -10.0f, -3.0f }; // right hand frame: bottom of the grip, until it is measured
constexpr float kGripRake        = 0.26f;                   // rad (15 deg): grip leans back at the bottom (until measured)
constexpr float kSeatedOut       = 0.6f;                    // cm of the seated magazine's base below the grip

constexpr float kFloorBelowHead  = 160.0f;                  // where an ejected magazine lands
constexpr float kGrabRadius      = 28.0f;
constexpr float kEjectSeconds    = 0.20f;                   // sliding straight down out of the grip
constexpr float kSeatSeconds     = 0.09f;                   // the last push up into the grip
// Inserting by hand: once the magazine's top is under the grip it locks onto the
// grip's line and only slides along it, following the hand up into the gun.
// beta v0.1.43 (user, Dec 19: slightly easier): catch 4.5 -> 6, lose 8 -> 9.5,
// below 7 -> 8.5, seat-out 4 -> 5, upright 53 -> 60 degrees.
constexpr float kGuideCatch      = 6.0f;                    // cm off the grip's line to catch it
constexpr float kGuideLose       = 9.5f;                    // cm off the line (or far below): free again
constexpr float kGuideBelow      = 8.5f;                    // catch while the top is up to this far below the grip
constexpr float kGuideAlign      = 0.08f;                   // s to line up when caught
constexpr float kGuideSeatOut    = 5.0f;                    // pushed this far in: it seats the rest of the way
constexpr float kGuideUpright    = 0.5f;                    // cos of the most tilt from the grip's line (60 deg)
constexpr float kGravity         = 980.0f;                  // cm/s^2
constexpr float kRestSeconds     = 4.0f;                    // on the floor, then gone
constexpr DWORD kReloadPressMs   = 150;
constexpr int   kDefaultCapacity = 8;

// Slide
constexpr float kSlideTravel     = 5.0f;                    // cm it opens (locked open: the barrel shows in front)
constexpr float kSlideOvertravel = 0.6f;                    // pulled from locked open: a little further back
constexpr float kPistolOvertravel = 1.8f;                   // extra pull past the pistol's slide stop
constexpr float kSlideFromLock   = 0.3f;                    // cm pulled from locked open before letting go sends it home
constexpr float kSlideGrabRadius = 9.0f;                    // left hand this close to the rear half of the slide's top
constexpr float kSlideGrabLength = 8.0f;                    // cm of the slide (from its rear) that can be gripped
constexpr float kSlideRearAt     = 0.8f;                    // of the travel: the round is out, the next can come up
constexpr float kSlideLetGo      = 30.0f;                   // hand this far away: the slide is let go
constexpr float kSlideReturnRate = 60.0f;                   // cm/s ... closing on its spring (it's quick)
constexpr float kSlideFallback[3] = { 0.0f, 6.0f, -2.0f };  // top rear of the slide until measured

enum class State { InGun, Ejecting, Out, Inserting };
State g_state       = State::InGun;
float g_stateTime   = 0.0f;
bool  g_held        = false;
bool  g_prevB       = false, g_prevGrip = false;
DWORD g_reloadUntil = 0;
bool  g_active      = false;   // feature running this frame
bool  g_insertSound = false;
float g_insertOut   = 0.0f;    // cm the magazine was still out of the grip when it started seating
bool  g_guided      = false;   // held magazine locked onto the grip's line
float g_guideTime   = 0.0f;
float g_guideOut    = 0.0f;    // cm out of the grip (0 = seated)

// Rounds (the mod's; the game's counter follows them)
struct Rounds
{
    int  magazine  = kDefaultCapacity - 1;   // in the magazine in the gun (or the one that was ejected)
    bool chambered = true;
    bool locked    = false;                  // slide locked open (fired dry)
    int  capacity  = kDefaultCapacity;
};
Rounds g_rounds;
void*  g_weapon        = nullptr;        // the gun these rounds belong to (from its last shot)
bool   g_synced        = false;          // false: the next shot reads the game's count
int    g_reserve       = -1;             // the game's total rounds after the last shot (-1: unknown)
const ammo::Block* g_block = nullptr;    // that gun's ammo block in the game (read again at each reload)
bool   g_trigger       = false;          // right trigger held (the shot is the gun's, not the scanner's)
std::unordered_map<void*, Rounds> g_guns;
unsigned long g_shots = 0, g_dryClicks = 0, g_racks = 0;

// Slide
bool  g_racking      = false;
bool  g_pistolRack    = false;
bool  g_pistolRearClick = false;
bool  g_triggerRack  = false;          // this rack was started by the left trigger (rear pinch), not the grip
bool  g_prevLeftTrigger = false;
float g_rackStart    = 0.0f;   // hand position along the slide's opening direction at the grab
float g_rackBase     = 0.0f;   // travel at the grab (open already if locked)
float g_rackPulled   = 0.0f;   // furthest pulled since the grab (cm beyond the base)
float g_slideTravel  = 0.0f;   // drawn
bool  g_reachedRear  = false;
bool  g_nearSlide    = false;
struct PistolEjection
{
    D3DMATRIX start{};
    float age=1.f;
    uintptr_t item=0;
    bool lastShot=false;
};
constexpr float kCasingLifetime=.65f;
// B can follow the last shot before the first effect has finished.
std::array<PistolEjection,4> g_casings{};
unsigned g_nextCasing=0;

// Ejected magazine (world space): falls, tumbles, rests on the floor
bool      g_falling = false;
int       g_ejectedRounds = 0;   // rounds left in the falling magazine (shown in its witness holes)
D3DMATRIX g_fallWorld;
float     g_fallVelocity[3] = {};
float     g_fallSpin = 0.0f;
float     g_floorY   = 0.0f;
float     g_restTime = 0.0f;
bool      g_landed   = false;
LARGE_INTEGER g_last = {};

// Never call the XR runtime inside a native game callback.
volatile LONG g_shotHands = 0;
void* volatile g_pendingCasing=nullptr;

unsigned long g_ejects = 0, g_reloads = 0;
bool g_loggedGeometry = false;

D3DMATRIX Identity()
{
    D3DMATRIX m = {};
    m._11 = m._22 = m._33 = m._44 = 1.0f;
    return m;
}

D3DMATRIX Multiply(const D3DMATRIX& a, const D3DMATRIX& b)
{
    D3DMATRIX r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + a.m[i][3] * b.m[3][j];
    return r;
}

D3DMATRIX InverseRigid(const D3DMATRIX& a)
{
    D3DMATRIX r = Identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            r.m[i][j] = a.m[j][i];
    for (int j = 0; j < 3; ++j)
        r.m[3][j] = -(a.m[3][0] * a.m[j][0] + a.m[3][1] * a.m[j][1] + a.m[3][2] * a.m[j][2]);
    return r;
}

float Distance(const float a[3], const float b[3])
{
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

float Dot(const float a[3], const float b[3])
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

void Normalise(float* v)
{
    const float l = std::sqrt(Dot(v, v));
    if (l > 1e-6f)
        for (int k = 0; k < 3; ++k)
            v[k] /= l;
}

// A point given in a frame's own axes -> the frame's parent space
void FramePoint(const D3DMATRIX& frame, const float p[3], float out[3])
{
    for (int j = 0; j < 3; ++j)
        out[j] = frame.m[3][j] + p[0] * frame.m[0][j] + p[1] * frame.m[1][j] + p[2] * frame.m[2][j];
}

// A direction in a frame's own axes -> parent space
void FrameDir(const D3DMATRIX& frame, const float d[3], float out[3])
{
    for (int j = 0; j < 3; ++j)
        out[j] = d[0] * frame.m[0][j] + d[1] * frame.m[1][j] + d[2] * frame.m[2][j];
}

// A parent-space point -> the frame's own axes (rigid frame)
void LocalPoint(const D3DMATRIX& frame, const float p[3], float out[3])
{
    const float d[3] = { p[0] - frame.m[3][0], p[1] - frame.m[3][1], p[2] - frame.m[3][2] };
    for (int i = 0; i < 3; ++i)
        out[i] = d[0] * frame.m[i][0] + d[1] * frame.m[i][1] + d[2] * frame.m[i][2];
}

float Ease(float x)
{
    x = x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
    return x * x * (3.0f - 2.0f * x);
}

// The bottom of the gun's grip and the direction up it, in the right hand's frame.
void GripWell(float well[3], float up[3])
{
    stereo::GunGeometry geo;
    if (stereo::GetGunGeometry(geo))
    {
        std::memcpy(well, geo.gripBottom, sizeof(geo.gripBottom));
        std::memcpy(up, geo.gripUp, sizeof(geo.gripUp));
        if (!g_loggedGeometry)
        {
            g_loggedGeometry = true;
            VR_LOG_INFO("Gun: measured in the right hand: grip bottom (%.1f, %.1f, %.1f) cm, grip axis (%.2f, %.2f, %.2f), "
                        "slide rear (%.1f, %.1f, %.1f) cm.", well[0], well[1], well[2], up[0], up[1], up[2],
                        geo.slideRear[0], geo.slideRear[1], geo.slideRear[2]);
        }
        return;
    }
    std::memcpy(well, kMagwell, sizeof(kMagwell));
    up[0] = 0.0f;
    up[1] = std::cos(kGripRake);
    up[2] = std::sin(kGripRake);
}

// The magazine seated in the gun (`out` = 0) or slid `out` cm down out of it,
// in the right hand's parent space. Its Y axis runs up the grip.
D3DMATRIX MagInGun(const D3DMATRIX& hand, float out)
{
    float wellHand[3], upHand[3];
    GripWell(wellHand, upHand);
    D3DMATRIX m = Identity();
    float y[3], z[3], x[3];
    FrameDir(hand, upHand, y);
    Normalise(y);
    for (int j = 0; j < 3; ++j)
        z[j] = hand.m[2][j];
    const float d = Dot(z, y);
    for (int j = 0; j < 3; ++j)
        z[j] -= d * y[j];
    Normalise(z);
    x[0] = y[1] * z[2] - y[2] * z[1];
    x[1] = y[2] * z[0] - y[0] * z[2];
    x[2] = y[0] * z[1] - y[1] * z[0];
    std::memcpy(m.m[0], x, sizeof(x));
    std::memcpy(m.m[1], y, sizeof(y));
    std::memcpy(m.m[2], z, sizeof(z));
    float well[3];
    FramePoint(hand, wellHand, well);
    const float rise = 0.5f * kMagSize[1] - kSeatedOut - out;   // centre above the bottom of the grip
    for (int j = 0; j < 3; ++j)
        m.m[3][j] = well[j] + rise * y[j];
    return m;
}

items::MagazineGrip g_magGrip;
D3DMATRIX MagInHand(const D3DMATRIX& hand)
{
    // Stood straight out of the palm (hand_items.hpp); insertion still falls
    // back to the old diagonal frame when it isn't turned up into the grip.
    return Multiply(items::PistolClipInMag(),g_magGrip.Frame(hand,kMagSize));
}

// Blend two frames: positions linearly, axes linearly then re-orthonormalised.
D3DMATRIX Blend(const D3DMATRIX& a, const D3DMATRIX& b, float t)
{
    D3DMATRIX m = Identity();
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 3; ++j)
            m.m[i][j] = a.m[i][j] + (b.m[i][j] - a.m[i][j]) * t;
    float* y = m.m[1];
    float* z = m.m[2];
    float* x = m.m[0];
    Normalise(y);
    const float d = Dot(z, y);
    for (int k = 0; k < 3; ++k)
        z[k] -= d * y[k];
    Normalise(z);
    x[0] = y[1] * z[2] - y[2] * z[1];
    x[1] = y[2] * z[0] - y[0] * z[2];
    x[2] = y[0] * z[1] - y[1] * z[0];
    return m;
}

// The hip holster in LOCAL space, upright, turned with the (slow) body yaw.
bool HolsterFrame(D3DMATRIX& out)
{
    return stereo::GetWaistFrame(true,out);
}

// The magazine leaves the gun: from here on it is a world object.
void Release(const D3DMATRIX& localMag)
{
    D3DMATRIX view, proj, worldFromLocal;
    if (!stereo::GetEyeFrame(&view, &proj, &worldFromLocal))
        return;
    g_fallWorld = Multiply(localMag, worldFromLocal);
    // Out of the grip at ~1.2 m/s along its own downward axis, plus gravity.
    // (the speed it left the grip with: kMagSize[1] in kEjectSeconds, accelerating)
    for (int j = 0; j < 3; ++j)
        g_fallVelocity[j] = -(2.0f * kMagSize[1] / kEjectSeconds) * g_fallWorld.m[1][j];
    g_fallSpin = 2.5f;
    g_restTime = 0.0f;
    g_landed   = false;
    float head[3], yaw = 0.0f;
    const bool haveHead = stereo::GetHeadLocal(head, yaw);
    const float floorLocal[3] = { 0.0f, (haveHead ? head[1] : 0.0f) - kFloorBelowHead, 0.0f };
    g_floorY  = floorLocal[1] * worldFromLocal._22 + worldFromLocal._42;   // LOCAL -> world is level (yaw only)
    g_falling = true;
}

void StepFall(float dt)
{
    if (!g_falling)
        return;
    if (g_landed)
    {
        g_restTime += dt;
        if (g_restTime > kRestSeconds)
            g_falling = false;
        return;
    }
    g_fallVelocity[1] -= kGravity * dt;
    for (int j = 0; j < 3; ++j)
        g_fallWorld.m[3][j] += g_fallVelocity[j] * dt;

    // Tumble about the magazine's own X axis
    const float a = g_fallSpin * dt, c = std::cos(a), s = std::sin(a);
    float y[3], z[3];
    for (int j = 0; j < 3; ++j)
    {
        y[j] = c * g_fallWorld.m[1][j] + s * g_fallWorld.m[2][j];
        z[j] = -s * g_fallWorld.m[1][j] + c * g_fallWorld.m[2][j];
    }
    std::memcpy(g_fallWorld.m[1], y, sizeof(y));
    std::memcpy(g_fallWorld.m[2], z, sizeof(z));

    if (g_fallWorld._42 - 0.5f * kMagSize[2] <= g_floorY)
    {
        // Lie flat on the floor: long axis horizontal, keep its heading.
        float h[3] = { g_fallWorld._21, 0.0f, g_fallWorld._23 };
        float len = std::sqrt(h[0] * h[0] + h[2] * h[2]);
        if (len < 1e-3f)
        {
            h[0] = 1.0f;
            len  = 1.0f;
        }
        h[0] /= len;
        h[2] /= len;
        D3DMATRIX rest = Identity();
        rest._21 = h[0]; rest._22 = 0.0f; rest._23 = h[2];   // Y (long axis) along the floor
        rest._31 = 0.0f; rest._32 = -1.0f; rest._33 = 0.0f;  // Z (depth) down
        rest._11 = h[2]; rest._12 = 0.0f;  rest._13 = -h[0]; // X = Y x Z
        rest._41 = g_fallWorld._41;
        rest._42 = g_floorY + 0.5f * kMagSize[2];
        rest._43 = g_fallWorld._43;
        g_fallWorld = rest;
        g_landed    = true;
    }
}

bool HandOperated()
{
    return ammo::Active();
}

// Rounds a fresh magazine gets: full, or what the game says is left.
int FreshMagazine()
{
    int rounds = g_rounds.capacity;
    // The game's total now (ammo picked up since the last shot counts): the total
    // seen at the last shot went stale, and once it reached 0 every magazine
    // after that came in empty, even with ammo picked up since.
    // The held weapon's own block (from the game), else the one seen at the last shot.
    int total = 0;
    const ammo::Block* block = ammo::PrimaryBlock(gamestate::CurrentWeapon());
    if (!block)
        block = g_block;
    if (ammo::ReadAmount(block, total))
        g_reserve = total;
    if (g_reserve >= 0)
    {
        const int left = g_reserve - (g_rounds.chambered ? 1 : 0);
        rounds = left < rounds ? (left > 0 ? left : 0) : rounds;
    }
    return rounds;
}

// The game says this gun has no rounds left to load (known total, nothing for a magazine).
bool OutOfAmmo()
{
    return FreshMagazine() == 0 && g_reserve >= 0;
}

void FinishInsert()
{
    if (!g_insertSound)
        sound::Play(sound::Effect::MagazineInsert);
    g_insertSound = true;
    g_state       = State::InGun;
    g_held        = false;
    g_guided      = false;
    g_rounds.magazine = FreshMagazine();
    if ((!GetConfig().slideRack || !HandOperated()) && !g_rounds.chambered && g_rounds.magazine > 0)
    {
        --g_rounds.magazine;   // no slide racking: a new magazine chambers by itself
        g_rounds.chambered = true;
    }
    if (!HandOperated())
        g_reloadUntil = GetTickCount() + kReloadPressMs;   // no ammo hook: the game's reload fills the gun
    ++g_reloads;
    xr::WeaponPulse(1, 0.05f);
    xr::WeaponPulse(0, 0.04f);
    VR_LOG_INFO("Reload: magazine inserted (%d rounds%s; the game's total for this gun: %d).", g_rounds.magazine,
                g_rounds.chambered ? ", one chambered" : "; rack the slide to chamber one", g_reserve);
}

// The slide closes: a round comes up from the magazine if there is one.
void SlideHome()
{
    sound::Play(sound::Effect::SlideForward);
    xr::WeaponPulse(1, 0.05f);
    xr::WeaponPulse(0, 0.03f);
    g_rounds.locked = false;
    if (g_state == State::InGun && g_rounds.magazine > 0)
    {
        --g_rounds.magazine;
        g_rounds.chambered = true;
    }
    ++g_racks;
    VR_LOG_INFO("Slide: racked; %s (%d in the magazine).", g_rounds.chambered ? "round chambered" : "chamber empty",
                g_state == State::InGun ? g_rounds.magazine : 0);
}

void OpenPistolForEject()
{
    // Leave the chamber open for inspection and return any chambered round
    // to the reserve count. The flying casing is a visual reload cue.
    g_rounds.chambered=false;
    g_rounds.locked=true;
    g_slideTravel=kSlideTravel;
    stereo::SetSlideBack(g_slideTravel);
}

void EjectPistolCasing(const D3DMATRIX& right, bool lastShot)
{
    stereo::GunGeometry geo{};
    const bool measured=stereo::GetGunGeometry(geo);
    const float* rear=measured ? geo.slideRear : kSlideFallback;
    auto& effect=g_casings[g_nextCasing++ % g_casings.size()];
    effect={right,0.f,gamestate::CurrentWeapon(),lastShot};
    for (int k=0;k<3;++k)
        effect.start.m[3][k]+=rear[0]*right.m[0][k]+(rear[1]-1.3f)*right.m[1][k]+
                               (rear[2]+5.f)*right.m[2][k];
}

void UpdateSlide(const D3DMATRIX* left, const D3DMATRIX& right, bool held, bool pressed, float dt)
{
    const Config& config = GetConfig();
    g_nearSlide = false;
    if (!config.slideRack || !HandOperated())
    {
        g_racking = false;
        g_slideTravel = g_rounds.locked ? kSlideTravel : 0.0f;
        stereo::SetSlideBack(g_slideTravel);
        return;
    }
    stereo::GunGeometry geo;
    const bool pistol=gamestate::HoldsWeaponType("Desert Eagle");
    float rear[3], back[3] = { 0.0f, 0.0f, -1.0f };
    if (stereo::GetGunGeometry(geo))
    {
        // The pistol pinch starts at the measured rear edge.
        for (int k = 0; k < 3; ++k)
            rear[k] = geo.slideRear[k] - (pistol ? 0.f : 2.5f) * geo.slideBack[k];
        std::memcpy(back, geo.slideBack, sizeof(back));
    }
    else
    {
        std::memcpy(rear, kSlideFallback, sizeof(rear));
    }

    // The slide's rear where it is drawn now (open: further back).
    for (int k = 0; k < 3; ++k)
        rear[k] += g_slideTravel * back[k];

    float lh[3] = {};   // the left hand in the right hand's frame
    if (left)
    {
        LocalPoint(right, left->m[3], lh);
        // Anywhere on the rear part of the slide: from its back end forward kSlideGrabLength.
        float rel[3], along;
        for (int k = 0; k < 3; ++k)
            rel[k] = lh[k] - rear[k];
        along = -Dot(rel, back);   // forward of the rear end
        along = along < 0.0f ? 0.0f : along > kSlideGrabLength ? kSlideGrabLength : along;
        float closest[3];
        for (int k = 0; k < 3; ++k)
            closest[k] = rear[k] - along * back[k];
        g_nearSlide = !g_held && Distance(lh, closest) < kSlideGrabRadius;
    }

    if (!g_racking && left && pressed && g_nearSlide)
    {
        g_racking     = true;
        g_rackStart   = Dot(lh, back);
        g_rackBase    = pistol ? g_slideTravel : g_rounds.locked ? kSlideTravel : 0.f;
        g_rackPulled  = 0.0f;
        g_reachedRear = g_rounds.locked;
        g_pistolRearClick=false;
        xr::WeaponPulse(0, 0.02f);
    }

    if (g_racking)
    {
        const bool letGo = !held || !left || (!pistol && Distance(lh, rear) > kSlideLetGo);
        if (!letGo)
        {
            const float pulled = Dot(lh, back) - g_rackStart;
            const float most=pistol ? kSlideTravel+kPistolOvertravel :
                g_rounds.locked ? kSlideTravel+kSlideOvertravel : kSlideTravel;
            const float rest=pistol && g_rounds.locked ? kSlideTravel : 0.f;
            const float t=std::clamp(g_rackBase+pulled,rest,most);
            g_rackPulled = (std::max)(g_rackPulled, pulled);
            if (t > g_slideTravel + 0.3f)
                xr::WeaponPulse(0, 0.01f);   // a little friction in the hand
            g_slideTravel = t;
            const bool rearClick=pistol ? !g_pistolRearClick && t>=most :
                                         !g_reachedRear && t>=kSlideRearAt*kSlideTravel;
            if (rearClick)
            {
                g_pistolRearClick=pistol;
                g_reachedRear = true;
                sound::Play(sound::Effect::SlideBack);
                xr::WeaponPulse(0, 0.03f);
                xr::WeaponPulse(1, 0.03f);
                if (g_rounds.chambered)
                {
                    g_rounds.chambered = false;   // the round in the chamber flies out
                    VR_LOG_INFO("Slide: a live round ejected.");
                }
            }
        }
        else
        {
            g_racking = false;
            // Let go after reaching the rear stop to release the spring.
            if (pistol ? g_pistolRearClick :
                g_reachedRear && (g_rackBase < kSlideTravel || g_rackPulled >= kSlideFromLock))
                SlideHome();
        }
    }
    else
    {
        const float rest = g_rounds.locked ? kSlideTravel : 0.0f;
        if (g_slideTravel > rest)
            g_slideTravel = (std::max)(rest, g_slideTravel - (pistol ? 90.f : kSlideReturnRate) * dt);
        else
            g_slideTravel = rest;
    }
    stereo::SetSlideBack(g_slideTravel);
}

} // namespace

void SwitchWeapon(uintptr_t next);

namespace {
// v0.9.69: a gun picked on the wheel (or the weapon stick) comes out full.
struct DrawRequest { DWORD at=0; uintptr_t from=0; bool fromNone=false; };
DrawRequest g_draw;
unsigned long g_drawRefills=0;

const char* g_refillWhy="drawn from the wheel";
bool RefillPistol(uintptr_t weapon)
{
    if (!gamestate::HoldsWeaponType("Desert Eagle")) return false;
    const int n=ammo::FillClip(weapon);
    if (n<0) return false;
    if (g_weapon && g_weapon!=reinterpret_cast<void*>(weapon)) g_guns[g_weapon]=g_rounds;
    g_weapon=reinterpret_cast<void*>(weapon);
    g_block=ammo::PrimaryBlock(weapon);
    int total=0;
    if (ammo::ReadAmount(g_block,total)) g_reserve=total;
    __try { if (g_block->perClip>0 && g_block->perClip<500) g_rounds.capacity=g_block->perClip; }
    __except(EXCEPTION_EXECUTE_HANDLER) {}
    g_rounds.chambered=n>0;
    g_rounds.magazine=n>0 ? n-1 : 0;
    g_rounds.locked=false;
    g_synced=true;
    // The magazine is back in the gun and the slide is home.
    g_state=State::InGun;
    g_held=g_guided=false;
    g_racking=g_pistolRack=false;
    g_slideTravel=0.f;
    g_guns[g_weapon]=g_rounds;
    VR_LOG_INFO("Reload: pistol %s with %d loaded (%d total).",g_refillWhy,n,g_reserve);
    return true;
}

// v0.9.71: a new level or checkpoint (the game makes a new player object for
// both) starts the held gun full, once the player has had control for 1 s so
// the checkpoint has restored the inventory first.
// v0.1.126: or brings the same object back to life after a death.
struct LoadRequest { uintptr_t player=0; DWORD controlAt=0; bool pending=false; unsigned life=0; };
LoadRequest g_load;
unsigned long g_loadRefills=0;

void ResolveLoad()
{
    const uintptr_t player=gamestate::CurrentPlayer();
    const unsigned life=gamestate::Respawns();
    if (player && (player!=g_load.player || life!=g_load.life)) {
        g_load={player,0,true,life};
        g_draw={};
    }
    if (!g_load.pending || player!=g_load.player) return;
    if (!gamestate::PlayerHasControl()) { g_load.controlAt=0; return; }
    const DWORD now=GetTickCount();
    if (!g_load.controlAt) { g_load.controlAt=now; return; }
    if (now-g_load.controlAt<1000) return;
    const uintptr_t weapon=gamestate::CurrentWeapon();
    if (!weapon || wheel::Unarmed() || gamestate::HoldsScanner() || gamestate::HoldsMutation()) {
        if (now-g_load.controlAt>8000) g_load.pending=false;   // unarmed: the wheel draw fills it later
        return;
    }
    g_load.pending=false;
    g_refillWhy="ready at level start or checkpoint";
    bool done=muzzle::RefillLoaded(weapon) || RefillPistol(weapon) || rifle::RefillDrawn(weapon) ||
              shotgun::RefillDrawn(weapon);
    g_refillWhy="drawn from the wheel";
    if (!done) {
        const int n=ammo::FillClip(weapon);   // any other gun: the game's own clip
        done=n>=0;
        if (done) VR_LOG_INFO("Reload: level start or checkpoint, held gun's clip filled to %d.",n);
    }
    if (done) { ++g_loadRefills; VR_LOG_INFO("Reload: level start or checkpoint, the held gun starts full."); }
}

void ResolveDraw()
{
    if (!g_draw.at) return;
    if (GetTickCount()-g_draw.at>4000) { g_draw={}; return; }
    const uintptr_t weapon=gamestate::Valid() ? gamestate::CurrentWeapon() : 0;
    if (!weapon || wheel::Unarmed() || (weapon==g_draw.from && !g_draw.fromNone)) return;
    g_draw={};
    if (RefillPistol(weapon) || rifle::RefillDrawn(weapon) || shotgun::RefillDrawn(weapon)) ++g_drawRefills;
}
}

void NoteWheelDraw()
{
    g_draw={GetTickCount(),gamestate::Valid() ? gamestate::CurrentWeapon() : 0,wheel::Unarmed()};
}

void Update(const xr::ControllerInput& in, bool gameplay)
{
    const LONG shots=InterlockedExchange(&g_shotHands,0);
    if (shots && gameplay && gamestate::HoldsScanner()==0)
    {
        const bool supported=(shots&2) && stereo::NoteSupportShot();
        for (int hand=0; hand<2; ++hand)
            if (shots & (1<<hand)) {
                if (supported && hand==1) xr::PulseHand(hand,.70f,.040f);
                else xr::WeaponPulse(hand,.048f);
            }
    }
    // A real weapon change, from the game's held weapon (not the switch stick).
    {
        static uintptr_t s_lastWeapon = 0;
        const uintptr_t weapon = gamestate::Valid() ? gamestate::CurrentWeapon() : 0;
        if (weapon && weapon != s_lastWeapon)
        {
            if (s_lastWeapon)
                SwitchWeapon(weapon);
            s_lastWeapon = weapon;
        }
    }
    ResolveLoad();
    ResolveDraw();

    LARGE_INTEGER now, frequency;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&frequency);
    float dt = g_last.QuadPart ? static_cast<float>(now.QuadPart - g_last.QuadPart) / static_cast<float>(frequency.QuadPart)
                               : 0.0f;
    g_last = now;
    if (dt > 0.1f)
        dt = 0.1f;

    const Config& config = GetConfig();
    D3DMATRIX left, right;
    // With paired weapons, a gun in each hand, half the clip each (muzzle.cpp), no magazines.
    g_active = gameplay && config.manualReload && config.armsFollowHands && stereo::HandAimActive() &&
               !(gamestate::HoldsWeaponType("Dual SMP Rifles") || gamestate::HoldsWeaponType("Dual Shotguns")) && stereo::GetHandLocal(1, &right);
    const bool haveLeft = g_active && stereo::GetHandLocal(0, &left);

    const bool b    = in.secondary[1];
    const bool grip = in.grip[0];
    const bool bEdge = b && !g_prevB, gripEdge = grip && !g_prevGrip;
    g_prevB    = b;
    g_prevGrip = grip;
    const bool triggerEdge = in.trigger[0] && !g_prevLeftTrigger;
    g_prevLeftTrigger = in.trigger[0];

    StepFall(dt);
    const auto pending=reinterpret_cast<uintptr_t>(InterlockedExchangePointer(&g_pendingCasing,nullptr));
    const bool pistol=g_active && gamestate::HoldsWeaponType("Desert Eagle");
    const auto current=pistol ? gamestate::CurrentWeapon() : 0;
    for (auto& effect:g_casings)
        if (effect.age<kCasingLifetime)
            effect.age=current && effect.item==current ? effect.age+dt : kCasingLifetime;
    if (pending && pending==current)
        EjectPistolCasing(right,true);

    // The SMP and sniper share magazine and lever handling (rifle.cpp). While equipped the
    // pistol's state is left exactly as it is (no timers, no slide, nothing drawn).
    rifle::Update(in, gameplay, dt);
    shotgun::Update(in, gameplay, dt);
    if (rifle::Held() || shotgun::Held())
    {
        if (g_pistolRack) g_racking=g_pistolRack=false;
        g_active    = false;
        g_nearSlide = false;
        return;
    }

    g_stateTime += dt;

    if (!g_active)
    {
        // Paused / menu: finish any animation at once.
        if (g_state == State::Ejecting)
            g_state = State::Out;
        else if (g_state == State::Inserting)
            FinishInsert();
        if (g_racking)
        {
            g_racking = false;
            if (g_pistolRack ? g_pistolRearClick : g_reachedRear)
                SlideHome();
        }
        g_held = false;
        g_guided = false;
        g_nearSlide = false;
        stereo::SetSlideBack(g_rounds.locked && config.slideRack && HandOperated() ? kSlideTravel : 0.0f);
        return;
    }

    // A squeeze near the rear slide takes priority over the spare magazine.
    if (g_racking && pistol!=g_pistolRack) g_racking=false;
    const bool ready=!g_held && (!pistol || (!grenade::BlocksMelee() && !stereo::MeleePoseActive() &&
                                             g_state!=State::Ejecting && g_state!=State::Inserting));
    // Two ways to rack the pistol: the grip takes the slide overhand, the left
    // trigger pinches its rear end. Whichever started the pull owns it until
    // released, and the trigger does nothing while the grip is squeezed.
    const bool gripPress=ready && gripEdge;
    const bool triggerPress=ready && pistol && triggerEdge && !grip;
    if (!g_racking && (gripPress || triggerPress)) g_triggerRack=triggerPress;
    UpdateSlide(haveLeft ? &left : nullptr, right, g_triggerRack ? in.trigger[0] : grip,
                gripPress || triggerPress,dt);
    g_pistolRack=pistol && g_racking;

    switch (g_state)
    {
    case State::InGun:
        if (bEdge && (!pistol || !g_racking))
        {
            g_state     = State::Ejecting;
            g_stateTime = 0.0f;
            g_held      = false;
            ++g_ejects;
            xr::WeaponPulse(1, 0.04f);
            sound::Play(sound::Effect::MagazineEject);
            if (pistol) {
                if (config.slideRack && HandOperated()) {
                    OpenPistolForEject();
                    sound::Play(sound::Effect::SlideBack);
                }
                EjectPistolCasing(right,false);
            }
            VR_LOG_INFO("Reload: magazine ejected (%d rounds left in it; a fresh one is on your left hip).", g_rounds.magazine);
        }
        break;

    case State::Ejecting:
        if (g_stateTime >= kEjectSeconds)
        {
            g_ejectedRounds = g_rounds.magazine;
            Release(MagInGun(right, kMagSize[1]));
            g_state = State::Out;
            g_rounds.magazine = 0;
        }
        break;

    case State::Out:
    {
        if (!haveLeft) { g_held=g_guided=false; break; }
        if (g_racking)
            break;
        D3DMATRIX holster;
        if (!g_held)
        {
            if (gripEdge && HolsterFrame(holster) && Distance(left.m[3], holster.m[3]) < kGrabRadius)
            {
                if (OutOfAmmo())
                {
                    xr::WeaponPulse(0, 0.12f);   // no ammo left: the hip magazine (red cross) can't be taken
                    sound::Play(sound::Effect::Denied);
                }
                else
                {
                    g_magGrip.Grab(left,holster);
                    g_held = true;
                    xr::WeaponPulse(0, 0.03f);   // no sound (the user asked for the grab beep to go)
                }
            }
            break;
        }
        if (!grip)
        {
            g_held   = false;   // let go: back to the hip
            g_guided = false;
            break;
        }
        // Where the magazine's top is against the bottom of the grip: along the
        // grip's line (+ = up inside the grip) and how far off that line.
        D3DMATRIX mag = MagInHand(left);
        const float top[3] = { 0.0f, 0.5f * kMagSize[1], 0.0f };
        float magTop[3], well[3], wellHand[3], upHand[3], up[3], rel[3];
        GripWell(wellHand, upHand);
        FramePoint(right, wellHand, well);
        FrameDir(right, upHand, up);
        Normalise(up);
        // Preserve the existing insertion gesture when the clip turns.
        if (Dot(mag.m[1],up)<=.6f) mag=items::MagazineFrame(left,kMagSize,false);
        FramePoint(mag,top,magTop);
        for (int k = 0; k < 3; ++k)
            rel[k] = magTop[k] - well[k];
        const float along = Dot(rel, up);
        float off[3];
        for (int k = 0; k < 3; ++k)
            off[k] = rel[k] - along * up[k];
        const float offLine = std::sqrt(Dot(off, off));
        float magUp[3] = { mag._21, mag._22, mag._23 };
        const bool upright = Dot(magUp, up) > kGuideUpright;   // turned over: its top up into the grip
        if (!g_guided && upright && offLine < kGuideCatch && along > -kGuideBelow && along < 2.0f)
        {
            g_guided    = true;   // under the grip: it lines up and slides along the grip
            g_guideTime = 0.0f;
            xr::WeaponPulse(0, 0.02f);
        }
        else if (g_guided && (offLine > kGuideLose || along < -kGuideBelow - 6.0f))
        {
            g_guided = false;     // pulled away
        }
        if (g_guided)
        {
            g_guideTime += dt;
            const float full = kMagSize[1] - kSeatedOut;   // out by this much: its top just at the grip
            const float out  = full - along;
            g_guideOut = out < 0.0f ? 0.0f : out > full + kGuideBelow ? full + kGuideBelow : out;
            if (g_guideOut <= kGuideSeatOut)
            {
                g_insertOut   = g_guideOut;   // pushed in far enough: it seats the rest of the way
                g_state       = State::Inserting;
                g_stateTime   = 0.0f;
                g_held        = false;
                g_guided      = false;
                g_insertSound = false;
            }
        }
        break;
    }

    case State::Inserting:
        if (!g_insertSound && g_stateTime >= kSeatSeconds - 0.02f)
        {
            g_insertSound = true;
            sound::Play(sound::Effect::MagazineInsert);   // its clack lands as the magazine seats
        }
        if (g_stateTime >= kSeatSeconds)
            FinishInsert();
        break;
    }
}

// The magazine model, made of blocks in the magazine's own frame (X across, Y up
// the grip, Z forward; centred in kMagSize): a blued steel body with a front and
// rear rib, a wide polymer base plate with a toe, feed lips, the top round (brass
// case, copper bullet) or the follower when empty, and witness holes on both sides
// that show brass where there are rounds behind them.
namespace {
// Black / very dark grey like the gun; the rounds darker and metallic (aged
// brass case, lead-grey bullet).
constexpr DWORD kSteel     = 0x1E2024;
constexpr DWORD kSteelDark = 0x15161A;
constexpr DWORD kSteelLip  = 0x2E3136;
constexpr DWORD kBasePlate = 0x101012;
constexpr DWORD kBrass     = 0x7A6A48;
constexpr DWORD kCopper    = 0x5A5E64;
constexpr DWORD kHole      = 0x08080A;

int AddMagazine(sight::Box* boxes, int count, int max, const D3DMATRIX& frame, int rounds, int capacity)
{
    auto block = [&](float cx, float cy, float cz, float sx, float sy, float sz, DWORD color, DWORD top) {
        if (count >= max)
            return;
        sight::Box& box = boxes[count++];
        box.localFromBox = frame;
        const float centre[3] = { cx, cy, cz };
        FramePoint(frame, centre, box.localFromBox.m[3]);
        box.size[0] = sx;
        box.size[1] = sy;
        box.size[2] = sz;
        box.color    = color;
        box.topColor = top;
    };
    const float h = 0.5f * kMagSize[1];   // 6 cm: the frame's top is +h, bottom -h
    // Body (from the base plate to just under the lips), front and rear ribs
    block(0.0f, 0.35f, 0.0f, 2.3f, 10.5f, 3.3f, kSteel, kSteel);
    block(0.0f, 0.35f, 1.72f, 1.7f, 10.5f, 0.25f, kSteelDark, kSteelDark);
    block(0.0f, 0.35f, -1.72f, 1.5f, 10.5f, 0.25f, kSteelDark, kSteelDark);
    // Base plate with a toe at the front
    block(0.0f, -h + 0.45f, 0.15f, 2.9f, 0.9f, 4.1f, kBasePlate, kBasePlate);
    block(0.0f, -h + 0.75f, 2.25f, 2.5f, 0.5f, 0.5f, kBasePlate, kBasePlate);
    // Feed lips
    block(0.95f, h - 0.3f, -0.35f, 0.35f, 0.6f, 2.6f, kSteelLip, kSteelLip);
    block(-0.95f, h - 0.3f, -0.35f, 0.35f, 0.6f, 2.6f, kSteelLip, kSteelLip);
    if (rounds > 0)
    {
        // The top round, pointing forward: case, bullet, tip
        block(0.0f, h - 0.2f, -0.45f, 1.3f, 1.3f, 2.4f, kBrass, kBrass);
        block(0.0f, h - 0.2f, 1.15f, 1.05f, 1.05f, 0.8f, kCopper, kCopper);
        block(0.0f, h - 0.2f, 1.7f, 0.6f, 0.6f, 0.3f, kCopper, kCopper);
    }
    else
    {
        block(0.0f, h - 0.6f, 0.0f, 1.9f, 0.4f, 3.0f, kBasePlate, kBasePlate);   // follower
    }
    // Witness holes (through both sides): brass where the stack reaches them. The
    // spring pushes the rounds up, so the bottom holes empty first.
    const float empty = capacity > 0 ? 1.0f - static_cast<float>(rounds) / static_cast<float>(capacity) : 1.0f;
    for (int i = 0; i < 4; ++i)
    {
        const float level = (static_cast<float>(i) + 0.5f) / 4.0f;   // 0 = bottom, 1 = top
        const DWORD c = level >= empty && rounds > 0 ? kBrass : kHole;
        block(0.0f, -3.4f + 1.9f * static_cast<float>(i), -0.5f, 2.36f, 0.45f, 0.45f, c, c);
    }
    return count;
}

// Out of ammo: a red cross over the hip magazine, turned to face the head.
constexpr DWORD kNoAmmoRed = 0xD01818;
int AddNoAmmoCross(sight::Box* boxes, int count, int max, const D3DMATRIX& holster)
{
    float head[3], yaw = 0.0f;
    if (!stereo::GetHeadLocal(head, yaw))
        return count;
    const float* pos = holster.m[3];
    float facing[3] = { head[0] - pos[0], head[1] - pos[1], head[2] - pos[2] };
    Normalise(facing);
    float up[3] = { 0.0f, 1.0f, 0.0f };
    const float d = Dot(up, facing);
    for (int k = 0; k < 3; ++k)
        up[k] -= d * facing[k];
    if (Dot(up, up) < 1e-4f)
    {
        up[0] = holster._31; up[1] = holster._32; up[2] = holster._33;   // looking straight down: the body's forward
    }
    Normalise(up);
    const float right[3] = { up[1] * facing[2] - up[2] * facing[1], up[2] * facing[0] - up[0] * facing[2],
                             up[0] * facing[1] - up[1] * facing[0] };
    // In front of the magazine's top, toward the eyes
    const float centre[3] = { pos[0] + facing[0] * 3.0f + up[0] * 2.0f, pos[1] + facing[1] * 3.0f + up[1] * 2.0f,
                              pos[2] + facing[2] * 3.0f + up[2] * 2.0f };
    constexpr float kArm = 9.0f, kThick = 1.4f;
    for (int i = 0; i < 2 && count < max; ++i)
    {
        const float s = i == 0 ? 0.7071f : -0.7071f;
        float y[3], x[3];
        for (int k = 0; k < 3; ++k)
            y[k] = 0.7071f * up[k] + s * right[k];   // the bar's long axis
        x[0] = y[1] * facing[2] - y[2] * facing[1];
        x[1] = y[2] * facing[0] - y[0] * facing[2];
        x[2] = y[0] * facing[1] - y[1] * facing[0];
        sight::Box& box = boxes[count++];
        box.localFromBox = Identity();
        std::memcpy(box.localFromBox.m[0], x, sizeof(x));
        std::memcpy(box.localFromBox.m[1], y, sizeof(y));
        std::memcpy(box.localFromBox.m[2], facing, sizeof(facing));
        std::memcpy(box.localFromBox.m[3], centre, sizeof(centre));
        box.size[0]  = kThick;
        box.size[1]  = kArm;
        box.size[2]  = 0.6f;
        box.color    = kNoAmmoRed;
        box.topColor = kNoAmmoRed;
    }
    return count;
}

} // namespace

bool CarriedMagazine(D3DMATRIX& frame,float size[3])
{
    if (shotgun::Held()) return shotgun::CarriedMagazine(frame,size);
    if (rifle::Held()) return rifle::CarriedMagazine(frame,size);
    if (!g_active || !g_held || g_state!=State::Out || g_racking) return false;
    D3DMATRIX left;
    if (!stereo::GetHandLocal(0,&left)) return false;
    std::memcpy(size,kMagSize,sizeof kMagSize);
    frame=MagInHand(left);
    if (g_guided) {
        D3DMATRIX right;
        if (!stereo::GetHandLocal(1,&right)) return false;
        const auto seat=MagInGun(right,g_guideOut);
        frame=g_guideTime<kGuideAlign ? Blend(frame,seat,Ease(g_guideTime/kGuideAlign)) : seat;
    }
    return true;
}

static void DrawPistolCasing(IDirect3DDevice9* device,const D3DMATRIX& world,const PistolEjection& effect)
{
    const float t=effect.age;
    if (t>=kCasingLifetime || effect.item!=gamestate::CurrentWeapon() ||
        !gamestate::HoldsWeaponType("Desert Eagle")) return;
    static const auto mesh=[] {
        std::vector<sight::ItemVertex> vertices;
        const auto ring=[&](float radiusA,float heightA,float radiusB,float heightB,DWORD color) {
            for (int i=0;i<12;++i) {
                const auto vertex=[&](int side,float radius,float height) -> sight::ItemVertex {
                    const float angle=side*6.2831853f/12.f;
                    return {radius*std::cos(angle),height,radius*std::sin(angle),color,0,0};
                };
                const auto a=vertex(i,radiusA,heightA), b=vertex(i+1,radiusA,heightA);
                const auto c=vertex(i+1,radiusB,heightB), d=vertex(i,radiusB,heightB);
                vertices.insert(vertices.end(),{a,b,c,a,c,d});
            }
        };
        ring(.72f,-1.65f,.72f,1.65f,0xFFBB8D42);
        ring(.72f,1.65f,.51f,1.65f,0xFFFFD486);
        ring(.51f,1.65f,.48f,.95f,0xFF513A20);
        ring(.48f,.95f,0.f,.95f,0xFF221B15);
        ring(0.f,-1.65f,.72f,-1.65f,0xFF997036);
        return vertices;
    }();
    const auto& start=effect.start;
    auto casing=start;
    const float c=std::cos(t*23.f), s=std::sin(t*23.f);
    for (int i=0;i<3;++i) {
        casing.m[1][i]=c*start.m[1][i]+s*start.m[2][i];
        casing.m[2][i]=c*start.m[2][i]-s*start.m[1][i];
        // Separate the two arcs even if both events land on one frame.
        casing.m[3][i]-=(1.2f+(effect.lastShot ? 145.f : 115.f)*t)*start.m[0][i];
        casing.m[3][i]+=(1.f+110.f*t)*start.m[1][i]-30.f*t*start.m[2][i];
    }
    casing._42-=490.f*t*t;
    sight::DrawItem(device,Multiply(casing,world),nullptr,mesh.data(),static_cast<UINT>(mesh.size()));
}

void Draw(IDirect3DDevice9* device)
{
    constexpr int kMaxBoxes = 48;
    sight::Box boxes[kMaxBoxes];
    int count = 0;

    D3DMATRIX view, proj, worldFromLocal;
    if (!stereo::GetEyeFrame(&view, &proj, &worldFromLocal))
        return;

    const int capacity = g_rounds.capacity > 0 ? g_rounds.capacity : kDefaultCapacity;
    auto add = [&](const D3DMATRIX& localFrame, int rounds) {
        count = AddMagazine(boxes, count, kMaxBoxes, localFrame, rounds, capacity);
    };

    if (g_falling)
        add(Multiply(g_fallWorld, InverseRigid(worldFromLocal)), g_ejectedRounds);

    D3DMATRIX right, frame;
    if (g_active && stereo::GetHandLocal(1, &right))
    {
        const int fresh = FreshMagazine();
        switch (g_state)
        {
        case State::Ejecting:
        {
            // Straight down out of the grip, picking up speed
            const float t = g_stateTime / kEjectSeconds;
            add(MagInGun(right, kMagSize[1] * (t > 1.0f ? 1.0f : t * t)), g_rounds.magazine);
            break;
        }
        case State::Out:
            if (g_held) {
                float size[3];
                if (CarriedMagazine(frame,size)) add(frame,fresh);
            }
            else if (!g_held && HolsterFrame(frame))
            {
                add(frame, fresh);   // out of ammo: an empty magazine (no top round, empty holes)...
                if (fresh == 0 && g_reserve >= 0)
                    count = AddNoAmmoCross(boxes, count, kMaxBoxes, frame);   // ...with a red cross
            }
            break;
        case State::Inserting:
            // The last push: up into the grip
            add(MagInGun(right, g_insertOut * (1.0f - Ease(g_stateTime / kSeatSeconds))), fresh);
            break;
        default:
            break;
        }
    }

    if (count > 0)
        sight::DrawBoxes(device, boxes, count);
    for (const auto& effect:g_casings)
        DrawPistolCasing(device,worldFromLocal,effect);
    rifle::Draw(device);
    shotgun::Draw(device);
}

bool BlocksFire()
{
    if (shotgun::Held())
        return shotgun::BlocksFire();
    if (rifle::Held())
        return rifle::BlocksFire();
    if (!g_active)
        return false;
    if (!HandOperated())
        return g_state != State::InGun;   // no ammo hook: only an ejected magazine stops the gun
    return !g_rounds.chambered || g_racking ||
        (gamestate::HoldsWeaponType("Desert Eagle") && g_slideTravel>.05f);
}

int HudLoaded(uintptr_t weapon)
{
    if (!g_active || !HandOperated() || !g_synced || reinterpret_cast<void*>(weapon) != g_weapon)
        return -1;
    return (g_state == State::InGun ? g_rounds.magazine : 0) + (g_rounds.chambered ? 1 : 0);
}

void NoteTrigger(bool pulled)
{
    shotgun::NoteTrigger(pulled && shotgun::Held());
    rifle::NoteTrigger(pulled && rifle::Held());
    if (rifle::Held() || shotgun::Held())
    {
        g_trigger = false;
        return;
    }
    const bool edge = pulled && !g_trigger;
    g_trigger = pulled;
    if (edge && BlocksFire())
    {
        ++g_dryClicks;
        sound::Play(sound::Effect::DryFire);
        xr::WeaponPulse(1, 0.02f);
    }
}

// The weapon-change stick: only a guess that the gun changes. When the game's
// held weapon can be read, the real change is seen in Update instead (flicking
// the stick with one gun used to give a free chambered round each time).
void NoteWeaponSwitch()
{
    if (gamestate::Valid() && gamestate::CurrentWeapon())
        return;
    SwitchWeapon(0);
}

void SwitchWeapon(uintptr_t next)
{
    if (g_weapon)
        g_guns[g_weapon] = g_rounds;
    g_weapon = nullptr;
    g_block  = nullptr;
    g_synced = false;
    // A gun held before comes back as it was left (an empty one stays empty).
    if (next)
    {
        auto found = g_guns.find(reinterpret_cast<void*>(next));
        if (found != g_guns.end())
        {
            g_weapon = found->first;
            g_rounds = found->second;
            g_synced = true;
            return;
        }
    }
    // Until this gun fires, assume it is ready (its first shot tells the truth).
    g_rounds.chambered = true;
    g_rounds.locked    = false;
}

void OnGameShot(void* weapon, int priority, ammo::Block* block)
{
    const bool playerShot=weapon && reinterpret_cast<uintptr_t>(weapon)==gamestate::CurrentWeapon() &&
        gamestate::HoldsScanner()==0 && gamestate::PlayerHasControl();
    if (playerShot)
    {
        const int hand=(gamestate::HoldsWeaponType("Dual SMP Rifles") || gamestate::HoldsWeaponType("Dual Shotguns")) ? muzzle::LastDualHand() : 1;
        InterlockedOr(&g_shotHands,1<<hand);
    }
    if (shotgun::Held())
    {
        shotgun::OnShot(weapon, priority, block);
        return;
    }
    if (rifle::Held())
    {
        rifle::OnGameShot(weapon, priority, block);
        return;
    }
    if (gamestate::HoldsWeaponType("Dual SMP Rifles") || gamestate::HoldsWeaponType("Dual Shotguns"))
    {
        if (priority == 0)
            muzzle::OnDualShot(weapon, block);   // half the clip per gun (muzzle.cpp)
        return;
    }
    if (priority != 0 || !g_trigger)
        return;   // not the right trigger (e.g. the scanner): leave it to the game
    ++g_shots;
    if (weapon != g_weapon)
    {
        if (g_weapon)
            g_guns[g_weapon] = g_rounds;
        g_weapon = weapon;
        auto found = g_guns.find(weapon);
        if (found != g_guns.end())
        {
            g_rounds = found->second;
            g_synced = true;
        }
        else
        {
            g_synced = false;
        }
    }
    if (block->perClip > 0 && block->perClip < 500)
        g_rounds.capacity = block->perClip;
    // The game takes this shot off the total right after; never below 0 (a negative
    // total read as "unknown" and gave full magazines forever).
    g_reserve = block->amount > 1 ? block->amount - 1 : 0;
    g_block   = block;

    const bool hadRound=!g_synced || g_rounds.chambered;
    if (!g_synced)
    {
        // First shot of this gun: the game's clip (already counted down) says what's left.
        g_synced = true;
        const int left = block->inClip > 0 ? block->inClip : 0;
        if (g_state == State::InGun)
        {
            g_rounds.chambered = left > 0;
            g_rounds.magazine  = left > 0 ? left - 1 : 0;
        }
        else
        {
            g_rounds.chambered = false;
            g_rounds.magazine  = 0;
        }
        g_rounds.locked = !g_rounds.chambered && GetConfig().slideRack;
    }
    else if (g_rounds.chambered)
    {
        g_rounds.chambered = false;
        if (g_state == State::InGun && g_rounds.magazine > 0)
        {
            --g_rounds.magazine;
            g_rounds.chambered = true;            // the slide brings the next one up
        }
        else if (GetConfig().slideRack)
        {
            g_rounds.locked = true;                // fired dry: the slide stays open
        }
    }
    // Publish the transition once, including a first shot that empties the pistol.
    // The next tracked update supplies the pose for both eyes.
    if (playerShot && hadRound && !g_rounds.chambered && gamestate::HoldsWeaponType("Desert Eagle"))
        InterlockedExchangePointer(&g_pendingCasing,weapon);
    // The game's clip shows the mod's rounds and never reaches 0 (that would start its own reload).
    const int inGun = g_rounds.magazine * (g_state == State::InGun ? 1 : 0) + (g_rounds.chambered ? 1 : 0);
    block->inClip = inGun > 0 ? inGun : 1;
}

void QuickReload()
{
    if (shotgun::Held() || gamestate::HoldsWeaponType("Dual Shotguns"))
        return;
    if (rifle::Held())
    {
        rifle::QuickReload();
        return;
    }
    if (!HandOperated())
    {
        // No ammo hook: the game's own reload (X held) - put the magazine back.
        if (g_state == State::Out)
        {
            g_insertSound = false;
            FinishInsert();
        }
        g_reloadUntil = GetTickCount() + kReloadPressMs;
        return;
    }
    if (g_state == State::Ejecting || g_state == State::Inserting)
        return;
    const bool wasOut = g_state != State::InGun;
    if (wasOut || g_rounds.magazine < g_rounds.capacity)
    {
        g_insertSound = false;
        FinishInsert();
    }
    if (!g_rounds.chambered && g_rounds.magazine > 0)
        SlideHome();
}

bool PinchingSlide()
{
    return g_active && g_pistolRack && g_racking && gamestate::HoldsWeaponType("Desert Eagle");
}

bool TriggerPinch() { return g_triggerRack && PinchingSlide(); }

bool OwnsLeftGrip()
{
    if (shotgun::Held())
        return shotgun::OwnsLeftGrip();
    if (rifle::Held())
        return rifle::OwnsLeftGrip();
    return g_active && (g_state != State::InGun || g_racking || g_nearSlide);
}

bool WantsReloadKey()
{
    return static_cast<LONG>(g_reloadUntil - GetTickCount()) > 0;
}

bool HidesGameReload()
{
    return false;
}

bool OwnsBButton()
{
    if (shotgun::Held() || gamestate::HoldsWeaponType("Dual Shotguns"))
        return true;
    if (rifle::Held())
        return rifle::OwnsBButton();
    return g_active;
}

void LogStats()
{
    rifle::LogStats();
    if (g_drawRefills)
        VR_LOG_INFO("Weapon wheel: %lu guns drawn full; %lu level/checkpoint starts filled.", g_drawRefills, g_loadRefills);
    if (g_ejects || g_reloads || g_shots || g_racks || g_dryClicks)
        VR_LOG_INFO("Gun: %lu shots, %lu dry clicks, %lu magazines ejected, %lu inserted, %lu slide racks | now %d in the "
                    "magazine, %s, slide %s%s",
                    g_shots, g_dryClicks, g_ejects, g_reloads, g_racks, g_rounds.magazine,
                    g_rounds.chambered ? "one chambered" : "chamber empty", g_rounds.locked ? "locked open" : "closed",
                    stereo::SlideKnown() ? "" : " (slide part not found yet: fire once)");
}

} // namespace vr::reload
