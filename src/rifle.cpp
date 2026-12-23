#include "rifle.hpp"

#include "ammo.hpp"
#include "config.hpp"
#include "gamestate.hpp"
#include "log.hpp"
#include "hand_items.hpp"
#include "smp_click.hpp"
#include "sight.hpp"
#include "sound.hpp"
#include "stereo.hpp"
#include "xr_session.hpp"

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace vr::rifle {
namespace {

// LOCAL engine space and the right hand's frame: +X left, +Y up, +Z forward, cm.
// Matrices are row-vector frames: rows X, Y, Z axes, row 3 = position.
constexpr const char* kTypeName = "SMP Rifle";
constexpr const char* kSniperName = "Sniper Rifle";
// WPN_SNI_BINDPOSE in model axes (+Z forward). The grip's bottom is at
// Y=5.03, between the clip (ends at 23.8) and the heat shield (42.4).
constexpr float kSniperSupport[3]={0.f,5.03f,34.5f};

constexpr float kMagFallback[3]  = { 2.8f, 18.0f, 7.0f };   // width, height, depth when its mesh isn't found
constexpr float kMagFallbackAt[3] = { 0.0f, -9.0f, 9.0f };  // its centre in the hand frame (in front of the grip)

constexpr float kFloorBelowHead  = 160.0f;
constexpr float kGrabRadius      = 28.0f;
constexpr float kEjectSeconds    = 0.24f;
constexpr float kSeatSeconds     = 0.10f;
constexpr float kGuideCatch      = 5.0f;    // cm off the magwell's line to catch the magazine
constexpr float kGuideLose       = 9.0f;
constexpr float kGuideBelow      = 8.0f;    // its top up to this far below the magwell
constexpr float kGuideAlign      = 0.08f;
constexpr float kGuideUpright    = 0.6f;    // the held magazine's top within ~53 deg of the magwell's line to be caught
constexpr float kGuideSeatOut    = 5.0f;    // pushed this far in: it seats the rest of the way
// The SMG's clip goes in more easily (user, Dec 21). The sniper keeps the numbers above.
// Seat stays under the 10 cm where a clip pulled out comes free, less the 2 cm it must rise again.
struct Guide { float take, lose, below, upright, seat; };
constexpr Guide kSniperGuide = { kGuideCatch, kGuideLose, kGuideBelow, kGuideUpright, kGuideSeatOut };
constexpr Guide kSmpGuide    = { 8.0f, 13.0f, 12.0f, 0.42f, 7.0f };   // 0.42: within ~65 deg
constexpr float kNearRifleMargin = 15.0f;   // cm around the rifle where the left grip never throws a grenade
constexpr float kGravity         = 980.0f;
constexpr float kRestSeconds     = 4.0f;
constexpr int   kDefaultCapacity = 30;

// Classifying the rifle's mesh: after it has been drawn this many frames.
constexpr unsigned kClassifyAfter = 45;

struct UnitRec
{
    Unit     u;
    unsigned seen = 0;
};
unsigned g_frame       = 0;
unsigned g_heldFrames  = 0;
D3DMATRIX g_support{};
D3DMATRIX g_body{}; // rifle model axes relative to the tracked right hand

enum class State { InGun, Pulling, Ejecting, Out, Inserting };
float g_pullStart=0, g_pullOut=0;
int g_removedRounds=-1; // >=0 while holding or reseating the original magazine
bool g_prevLeverTrigger=false;
float g_leverWindow=0;
float g_stateTime = 0.0f;
bool  g_held      = false;
bool  g_prevB     = false, g_prevGrip = false;
bool  g_active    = false;
bool  g_insertSound = false;
float g_insertOut = 0.0f;
bool  g_guided    = false;
float g_guideTime = 0.0f;
float g_guideOut  = 0.0f;

struct Rounds
{
    int  magazine  = kDefaultCapacity - 1;
    bool chambered = true;
    int  capacity  = kDefaultCapacity;
};
// Only the hands and button edges are shared. A switch must never transfer
// a missing clip, a round count, or a cached display list to the other model.
struct RifleData
{
    State state=State::InGun;
    Rounds rounds{};
    void* weapon=nullptr;
    bool synced=false,keepAfterDual=false;
    int reserve=-1;
    const ammo::Block* block=nullptr;
    std::vector<UnitRec> units;
    bool classified=false,haveMagMesh=false,haveLeverMesh=false;
    float magMin[3]{},magMax[3]{},leverAt[3]{};
    float gunMin[3]{},gunMax[3]{};
};
RifleData smp,sniper;
RifleData* gun=&smp;
bool IsSniper() { return gun==&sniper; }
const Guide& ClipGuide() { return IsSniper() ? kSniperGuide : kSmpGuide; }
bool   g_trigger = false;
unsigned long g_shots = 0, g_dryClicks = 0, g_ejects = 0, g_reloads = 0, g_pulls = 0;

// Lever
items::Lever g_lever;
float g_leverShift[3]{};
float g_leverTarget[3]{};
std::vector<unsigned char> g_click;

constexpr float kSelectorStop=1.57079633f;
struct SmpSelector
{
    uintptr_t player=0, weapon=0;
    bool single=false, latched=false, fired=false;
    bool releaseRequired=false, reportedShot=false;
    float angle=0.f, startAngle=0.f;
    D3DMATRIX startHand{}, pinchTurn{};
    ULONGLONG until=0;
};
SmpSelector g_selector;
bool g_selectorHook=false;
// Keep the physical right-trigger latch across mode, item and player changes.
bool g_smpPhysicalDown=true; // require a valid released sample before the first press
uintptr_t g_selectorMesh=0;

// Ejected magazine (world space, a box the size of the rifle's magazine)
bool      g_falling = false;
D3DMATRIX g_fallWorld;
float     g_fallVelocity[3] = {};
float     g_fallSize[3] = {};
float     g_floorY = 0.0f, g_restTime = 0.0f;
bool      g_landed = false;

// This frame's bone deltas (hand frame)
D3DMATRIX g_magDelta, g_leverDelta;
bool      g_magMoved = false, g_leverMoved = false;

// ---- small maths ------------------------------------------------------------
D3DMATRIX Identity()
{
    D3DMATRIX m = {};
    m._11 = m._22 = m._33 = m._44 = 1.0f;
    return m;
}

D3DMATRIX Translation(float x, float y, float z)
{
    D3DMATRIX m = Identity();
    m._41 = x;
    m._42 = y;
    m._43 = z;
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

// The SMP is measured directly in controller coordinates. For the sniper
// do the same gestures in its rigid model frame, including while it tilts.
bool InteractionFrame(D3DMATRIX& out)
{
    if (!stereo::GetHandLocal(1,&out)) return false;
    if (IsSniper()) {
        if (!g_body._44) return false;
        out=Multiply(g_body,out);
    }
    return true;
}

float Dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

float Distance(const float a[3], const float b[3])
{
    const float d[3] = { a[0] - b[0], a[1] - b[1], a[2] - b[2] };
    return std::sqrt(Dot(d, d));
}

void Normalise(float* v)
{
    const float l = std::sqrt(Dot(v, v));
    if (l > 1e-6f)
        for (int k = 0; k < 3; ++k)
            v[k] /= l;
}

void FramePoint(const D3DMATRIX& f, const float p[3], float out[3])
{
    for (int j = 0; j < 3; ++j)
        out[j] = f.m[3][j] + p[0] * f.m[0][j] + p[1] * f.m[1][j] + p[2] * f.m[2][j];
}

void LocalPoint(const D3DMATRIX& f, const float p[3], float out[3])
{
    const float d[3] = { p[0] - f.m[3][0], p[1] - f.m[3][1], p[2] - f.m[3][2] };
    for (int i = 0; i < 3; ++i)
        out[i] = d[0] * f.m[i][0] + d[1] * f.m[i][1] + d[2] * f.m[i][2];
}

float Ease(float x)
{
    x = x < 0.0f ? 0.0f : x > 1.0f ? 1.0f : x;
    return x * x * (3.0f - 2.0f * x);
}

D3DMATRIX Blend(const D3DMATRIX& a, const D3DMATRIX& b, float t)
{
    D3DMATRIX m = Identity();
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 3; ++j)
            m.m[i][j] = a.m[i][j] + (b.m[i][j] - a.m[i][j]) * t;
    float* x = m.m[0];
    float* y = m.m[1];
    float* z = m.m[2];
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

// ---- the rifle's mesh ----------------------------------------------------------
UnitRec* FindUnit(unsigned part, int slot)
{
    for (UnitRec& r : gun->units)
        if (r.u.part == part && r.u.slot == slot)
            return &r;
    return nullptr;
}

float Centre(const Unit& u, int k) { return 0.5f * (u.min[k] + u.max[k]); }

void LogUnit(const UnitRec& r, const char* role)
{
    VR_LOG_INFO("Rifle: part %u bone %d (%u refs): x %.1f..%.1f  y %.1f..%.1f  z %.1f..%.1f cm -> %s", r.u.part, r.u.slot,
                r.u.refs, r.u.min[0], r.u.max[0], r.u.min[1], r.u.max[1], r.u.min[2], r.u.max[2], role);
}

// Measure the verified retail SMP sections in controller space. Bolt and
// magazine roles come from their display lists, independent of the pose.
void Classify()
{
    std::vector<UnitRec*> live;
    for (UnitRec& record : gun->units)
        if (g_frame - record.seen <= 5)
            live.push_back(&record);
    if (live.empty())
        return;

    gun->haveMagMesh = false;
    gun->haveLeverMesh = false;
    for (int axis = 0; axis < 3; ++axis)
    {
        gun->gunMin[axis] = 1e9f;
        gun->gunMax[axis] = -1e9f;
    }
    for (const UnitRec* record : live)
    {
        const Unit& unit = record->u;
        for (int axis = 0; axis < 3; ++axis)
        {
            gun->gunMin[axis] = std::fmin(gun->gunMin[axis], unit.min[axis]);
            gun->gunMax[axis] = std::fmax(gun->gunMax[axis], unit.max[axis]);
        }
        if (unit.role == PartRole::Magazine)
        {
            gun->haveMagMesh = true;
            std::memcpy(gun->magMin, unit.min, sizeof(gun->magMin));
            std::memcpy(gun->magMax, unit.max, sizeof(gun->magMax));
        }
        if (unit.role == PartRole::Lever)
        {
            gun->haveLeverMesh = true;
            for (int axis = 0; axis < 3; ++axis)
                gun->leverAt[axis] = Centre(unit, axis);
            gun->leverAt[0]=unit.max[0]; // the exposed left face of the display mesh
        }
    }
    // Only latch onto an independently movable display list.
    if (!gun->classified)
    {
        g_click=LoadSmpClick(ExeDirectory()+L"\\AUDIO\\HOT.000");
        VR_LOG_INFO("Rifle: SMP_RELOAD_05 rear click %s.",g_click.empty() ? "unavailable" : "verified");
        VR_LOG_INFO("Rifle: %u verified mesh sections, %s, %s.", static_cast<unsigned>(live.size()),
                    gun->haveMagMesh ? "separate magazine" : "magazine part of the body",
                    gun->haveLeverMesh ? "separate bolt" : "bolt part of the body");
        for (const UnitRec* record : live)
            LogUnit(*record, record->u.role == PartRole::Magazine ? "MAGAZINE" :
                             record->u.role == PartRole::Lever ? "LEVER" : "body");
    }
    gun->classified = true;
}
// The magazine seated in the rifle, in the hand frame: its centre and size.
void MagSeated(float centre[3], float size[3])
{
    if (gun->haveMagMesh)
    {
        for (int k = 0; k < 3; ++k)
        {
            centre[k] = 0.5f * (gun->magMin[k] + gun->magMax[k]);
            size[k]   = gun->magMax[k] - gun->magMin[k];
        }
        return;
    }
    std::memcpy(centre, kMagFallbackAt, sizeof(kMagFallbackAt));
    std::memcpy(size, kMagFallback, sizeof(kMagFallback));
    if (gun->classified && gun->gunMax[1] > gun->gunMin[1])
    {
        // Over the rifle's own (one-piece) magazine: its bottom is the gun's lowest point.
        centre[0] = 0.5f * (gun->gunMin[0] + gun->gunMax[0]);
        centre[1] = gun->gunMin[1] + 0.5f * size[1];
    }
}

// ---- poses ---------------------------------------------------------------------
bool HolsterFrame(D3DMATRIX& out)
{
    return stereo::GetWaistFrame(true,out);
}

items::MagazineGrip g_magGrip;
D3DMATRIX MagInHand(const D3DMATRIX& hand)
{
    float centre[3], size[3];
    MagSeated(centre,size);
    return g_magGrip.Frame(hand,size);
}

// Magazine frames, all in the hand frame: centre at the magazine's centre, axes the
// hand's (the rifle's own magazine is drawn with those axes when seated).
D3DMATRIX SeatedFrame(float out)
{
    float centre[3], size[3];
    MagSeated(centre, size);
    return Translation(centre[0], centre[1] - out, centre[2]);
}

// A LOCAL frame -> the same frame in the right hand's frame.
D3DMATRIX ToHand(const D3DMATRIX& local, const D3DMATRIX& right)
{
    return Multiply(local, InverseRigid(right));
}

// Where the magazine is now (hand frame), or false when it is in the gun / not drawn.
bool MagFrameNow(const D3DMATRIX& right, D3DMATRIX& frame, bool& holstered)
{
    holstered = false;
    float centre[3], size[3];
    MagSeated(centre, size);
    D3DMATRIX left;
    switch (gun->state)
    {
    case State::Pulling:
        frame = SeatedFrame(g_pullOut);
        return true;
    case State::Ejecting:
    {
        const float t = g_stateTime / kEjectSeconds;
        frame = SeatedFrame(size[1] * (t > 1.0f ? 1.0f : t * t));
        return true;
    }
    case State::Out:
        if (g_held && g_guided)
        {
            const D3DMATRIX onLine = SeatedFrame(g_guideOut);
            if (g_guideTime < kGuideAlign && stereo::GetHandLocal(0, &left))
                frame = Blend(ToHand(MagInHand(left), right), onLine, Ease(g_guideTime / kGuideAlign));
            else
                frame = onLine;
            return true;
        }
        if (g_held && stereo::GetHandLocal(0, &left))
        {
            frame = ToHand(MagInHand(left), right);
            if (g_removedRounds>=0 && g_stateTime<kGuideAlign)
                frame=Blend(SeatedFrame(g_pullOut),frame,Ease(g_stateTime/kGuideAlign));
            return true;
        }
        if (!g_held && HolsterFrame(left))
        {
            frame     = ToHand(left, right);
            holstered = true;
            return true;
        }
        return false;
    case State::Inserting:
        frame = SeatedFrame(g_insertOut * (1.0f - Ease(g_stateTime / kSeatSeconds)));
        return true;
    default:
        return false;
    }
}

// ---- rounds --------------------------------------------------------------------
// Read the actual inventory before the first interaction. A player can
// remove a partial sniper clip before ever firing a shot in this session.
bool SyncSniper()
{
    const auto item=gamestate::CurrentWeapon();
    const auto* block=ammo::PrimaryBlock(item);
    int total=0;
    if (!block || !ammo::ReadAmount(block,total)) return false;
    __try {
        const int capacity=block->perClip;
        if (capacity<1 || capacity>500) return false;
        if (!sniper.synced || sniper.block!=block || sniper.rounds.capacity!=capacity) {
            const int loaded=std::clamp(block->inClip,0,std::min(capacity,total));
            sniper.weapon=reinterpret_cast<void*>(item);
            sniper.block=block;
            sniper.rounds={std::max(0,loaded-1),loaded>0,capacity};
            sniper.state=State::InGun;
            sniper.synced=true;
            VR_LOG_INFO("Sniper: tracked magazine and rack, %d loaded, %d capacity, %d total.",loaded,capacity,total);
        }
        sniper.reserve=total;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

int FreshMagazine()
{
    int rounds = gun->rounds.capacity;
    if (IsSniper() && gun->rounds.chambered) --rounds;
    int total  = 0;
    const ammo::Block* block = Held() && IsSniper()==gamestate::HoldsWeaponType(kSniperName) ?
        ammo::PrimaryBlock(gamestate::CurrentWeapon()) : nullptr;
    if (!block)
        block = gun->block;
    if (ammo::ReadAmount(block, total))
        gun->reserve = total;
    if (gun->reserve >= 0)
    {
        const int left = gun->reserve - (gun->rounds.chambered ? 1 : 0);
        rounds = left < rounds ? (left > 0 ? left : 0) : rounds;
    }
    return rounds;
}

bool OutOfAmmo() { return FreshMagazine() == 0 && gun->reserve >= 0; }

void FinishInsert(bool silent=false)
{
    if (!silent && !g_insertSound)
        sound::Play(IsSniper() ? sound::Effect::SniperSeat : sound::Effect::MagazineInsert);
    g_insertSound = true;
    gun->state  = State::InGun;
    g_held   = false;
    g_guided = false;
    gun->rounds.magazine = g_removedRounds>=0 ? g_removedRounds : FreshMagazine();
    g_removedRounds=-1;
    if (!GetConfig().slideRack && !gun->rounds.chambered && gun->rounds.magazine > 0)
    {
        --gun->rounds.magazine;   // no lever pulling (SlideRack=0): a new magazine chambers by itself
        gun->rounds.chambered = true;
    }
    ++g_reloads;
    if (silent) return;
    xr::WeaponPulse(1, 0.05f);
    xr::WeaponPulse(0, 0.04f);
    VR_LOG_INFO("Rifle: magazine inserted (%d rounds%s; the game's total: %d).", gun->rounds.magazine,
                gun->rounds.chambered ? ", one chambered" : "; pull the lever to chamber one", gun->reserve);
}

void LeverHome(bool manual=false,bool silent=false)
{
    if (!silent)
    {
        if (IsSniper()) sound::Play(sound::Effect::SniperSnap);
        else if (!manual) sound::Play(sound::Effect::SlideForward);
        xr::WeaponPulse(1, 0.05f);
        xr::WeaponPulse(0, 0.03f);
    }
    if (gun->state == State::InGun && gun->rounds.magazine > 0 && !gun->rounds.chambered)
    {
        --gun->rounds.magazine;
        gun->rounds.chambered = true;
    }
    ++g_pulls;
    VR_LOG_INFO("Rifle: lever pulled; %s (%d in the magazine).", gun->rounds.chambered ? "round chambered" : "chamber empty",
                gun->state == State::InGun ? gun->rounds.magazine : 0);
}

// ---- ejected magazine ----------------------------------------------------------
void Release(const D3DMATRIX& handFrame, const D3DMATRIX& right,bool ejected=true)
{
    D3DMATRIX view, proj, worldFromLocal;
    if (!stereo::GetEyeFrame(&view, &proj, &worldFromLocal))
        return;
    g_fallWorld = Multiply(Multiply(handFrame, right), worldFromLocal);
    float centre[3], size[3];
    MagSeated(centre, size);
    std::memcpy(g_fallSize,size,sizeof size);
    for (int j = 0; j < 3; ++j)
        g_fallVelocity[j] = ejected ? -(2.0f * size[1] / kEjectSeconds) * g_fallWorld.m[1][j] : 0.f;
    g_restTime = 0.0f;
    g_landed   = false;
    float head[3], yaw = 0.0f;
    const bool haveHead = stereo::GetHeadLocal(head, yaw);
    g_floorY  = ((haveHead ? head[1] : 0.0f) - kFloorBelowHead) * worldFromLocal._22 + worldFromLocal._42;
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
    const float a = 2.0f * dt, c = std::cos(a), s = std::sin(a);
    float y[3], z[3];
    for (int j = 0; j < 3; ++j)
    {
        y[j] = c * g_fallWorld.m[1][j] + s * g_fallWorld.m[2][j];
        z[j] = -s * g_fallWorld.m[1][j] + c * g_fallWorld.m[2][j];
    }
    std::memcpy(g_fallWorld.m[1], y, sizeof(y));
    std::memcpy(g_fallWorld.m[2], z, sizeof(z));
    const float* size=g_fallSize;
    if (g_fallWorld._42 - 0.5f * size[0] <= g_floorY)
    {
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
        rest._21 = h[0]; rest._22 = 0.0f;  rest._23 = h[2];    // long axis along the floor
        rest._11 = 0.0f; rest._12 = -1.0f; rest._13 = 0.0f;    // on its side (X down)
        rest._31 = -h[2]; rest._32 = 0.0f; rest._33 = h[0];    // Z = X x Y
        rest._41 = g_fallWorld._41;
        rest._42 = g_floorY + 0.5f * size[0];
        rest._43 = g_fallWorld._43;
        g_fallWorld = rest;
        g_landed    = true;
    }
}

// ---- lever ---------------------------------------------------------------------
bool LeverContact(const D3DMATRIX& left,const D3DMATRIX& right,float palm[3])
{
    const auto contact=stereo::HeldMagazineFrame(left,0.f,2.f,1.f);
    LocalPoint(right,contact.m[3],palm);
    float controller[3];
    LocalPoint(right,left.m[3],controller);
    // Keep the low support approach distinct from the side control.
    return items::LeverContact(palm,controller,gun->leverAt);
}

void PlaySelectorClick()
{
    // The verified SMP click isolates the closing transient. A separate
    // output lets it finish without cutting off another handling sound.
    static auto wave=LoadSmpClick(ExeDirectory()+L"\\AUDIO\\HOT.000");
    static HWAVEOUT output=nullptr;
    static WAVEHDR header{};
    static bool warned=false;
    if (wave.size()<=44) {
        if (!warned) VR_LOG_WARN("SMG: selector click sample unavailable.");
        warned=true;
        return;
    }
    if (!output) {
        WAVEFORMATEX format{WAVE_FORMAT_PCM,1,22050,44100,2,16,0};
        if (waveOutOpen(&output,WAVE_MAPPER,&format,0,0,CALLBACK_NULL)!=MMSYSERR_NOERROR) output=nullptr;
    }
    if (output) {
        if ((header.dwFlags&WHDR_INQUEUE)!=0) waveOutReset(output);
        if (!(header.dwFlags&WHDR_PREPARED)) {
            header.lpData=reinterpret_cast<LPSTR>(wave.data()+44);
            header.dwBufferLength=static_cast<DWORD>(wave.size()-44);
            waveOutPrepareHeader(output,&header,sizeof header);
        }
        if (waveOutWrite(output,&header,sizeof header)==MMSYSERR_NOERROR) return;
    }
    if (!warned) VR_LOG_WARN("SMG: selector click audio could not start.");
    warned=true;
}

bool UpdateSelector(const xr::ControllerInput& in, bool gameplay, bool grip, bool edge)
{
    auto& selector=g_selector;
    const bool equipped=g_selectorHook && !IsSniper() && Held();
    const auto player=gamestate::CurrentPlayer();
    const auto weapon=equipped ? gamestate::CurrentWeapon() : 0;
    if (player!=selector.player || (weapon && weapon!=selector.weapon)) {
        selector={};
        selector.player=player;
        selector.weapon=weapon;
    }
    D3DMATRIX left{}, right{};
    if (!gameplay || !weapon || !in.trigger[0] || grip || g_lever.Busy() ||
        g_held || g_guided || gun->state!=State::InGun || g_trigger ||
        stereo::MeleePoseActive() || !GetConfig().armsFollowHands ||
        !stereo::HandAimActive() || g_selectorMesh!=weapon || !g_body._44 ||
        !stereo::GetHandLocal(0,&left) || !stereo::GetHandLocal(1,&right)) {
        if (selector.latched) VR_LOG_INFO("SMG: selector released at %.0f degrees (%s).",selector.angle*57.29578f,selector.single ? "sniper-style single shot" : "standard fire");
        selector.latched=false;
    } else {
        const auto frame=Multiply(g_body,right);
        const auto contact=stereo::HeldMagazineFrame(left,0.f,2.f,1.f);
        float palm[3], controller[3];
        LocalPoint(frame,contact.m[3],palm);
        LocalPoint(frame,left.m[3],controller);
        constexpr float radius=2.4f;
        const auto targetAt=[&](float angle,float (&p)[3]) {
            p[0]=4.4f;
            p[1]=kSmpSelectorY+radius*std::sin(angle);
            p[2]=-kSmpSelectorZ-radius*std::cos(angle);
        };
        float target[3];
        targetAt(selector.angle,target);
        const float palmDistance=Distance(palm,target);
        const float controllerDistance=Distance(controller,target);
        const auto handInReceiver=Multiply(left,InverseRigid(frame));
        if (selector.latched && palmDistance>18.f && controllerDistance>18.f) {
            VR_LOG_INFO("SMG: selector released outside reach at %.0f degrees.",selector.angle*57.29578f);
            selector.latched=false;
        }
        if (!selector.latched && (edge || g_leverWindow>0.f) &&
            (palmDistance<7.5f || controllerDistance<8.f) && (controller[0]>1.f || palm[0]>1.f)) {
            selector.latched=true;
            selector.startAngle=selector.angle;
            selector.startHand=handInReceiver;
            g_leverWindow=0.f;
            xr::WeaponPulse(0,.035f);
            VR_LOG_INFO("SMG: left trigger pinched the fire selector (%s, palm %.1f cm, controller %.1f cm).",
                        selector.single ? "sniper-style single shot" : "standard fire",palmDistance,controllerDistance);
        }
        if (selector.latched) {
            // Measure the controller's motion in the moving receiver's frame.
            // A twist around the left-facing dial axis works even when the
            // wrist stays still, while a short tangential drag also turns it.
            float sine=0.f, cosine=0.f;
            for (int axis=0;axis<3;++axis) {
                const float y=selector.startHand.m[axis][1], z=selector.startHand.m[axis][2];
                sine+=y*handInReceiver.m[axis][2]-z*handInReceiver.m[axis][1];
                cosine+=y*handInReceiver.m[axis][1]+z*handInReceiver.m[axis][2];
            }
            const float twist=std::atan2(sine,cosine);
            const float dy=handInReceiver._42-selector.startHand._42;
            const float dz=handInReceiver._43-selector.startHand._43;
            const float drag=(dy*std::cos(selector.startAngle)+dz*std::sin(selector.startAngle))/radius;
            const float travel=selector.single ? std::min({0.f,twist,drag}) : std::max({0.f,twist,drag});
            selector.angle=std::clamp(selector.startAngle+1.5f*travel,0.f,kSelectorStop);
            const bool single=selector.single ? selector.angle>0.72f : selector.angle>=0.85f;
            if (single!=selector.single) {
                selector.single=single;
                selector.until=0;
                selector.releaseRequired=selector.reportedShot=false;
                selector.angle=selector.startAngle=single ? kSelectorStop : 0.f;
                selector.startHand=handInReceiver;
                xr::WeaponPulse(0,.055f);
                PlaySelectorClick();
                VR_LOG_INFO("SMG: fire selector clicked into %s (wrist %.0f degrees, drag %.1f cm).",
                            single ? "sniper-style single shot" : "standard fire",twist*57.29578f,drag*radius);
            }
            // Keep the existing thumb/index lever grasp, turning its whole
            // frame about the receiver's left-facing axis as the dial rotates.
            auto axes=frame;
            axes._41=axes._42=axes._43=0.f;
            auto spin=Identity();
            // The knuckles go from up toward forward and never roll under: 5
            // degrees of forward tip at the rear dot, 35 at the upper one.
            const float gloveAngle=(5.f+30.f*selector.angle/kSelectorStop)*0.01745329f;
            spin._22=spin._33=std::cos(gloveAngle);
            spin._23=std::sin(gloveAngle);
            spin._32=-spin._23;
            selector.pinchTurn=Multiply(Multiply(InverseRigid(axes),spin),axes);
            targetAt(selector.angle,target);
            FramePoint(frame,target,g_leverTarget);
            for (int i=0;i<3;++i) g_leverShift[i]=g_leverTarget[i]-contact.m[3][i];
            return true;
        }
    }
    selector.angle=selector.single ? kSelectorStop : 0.f;
    return false;
}

void UpdateLever(const D3DMATRIX* left,const D3DMATRIX& right,bool trigger,bool edge,float dt)
{
    if (!GetConfig().slideRack || !gun->haveLeverMesh || stereo::MeleePoseActive())
    {
        if (g_lever.full) LeverHome(true,true);
        g_lever={};
        return;
    }
    float palm[3]{};
    const bool inReach=left && LeverContact(*left,right,palm);
    if (!g_lever.Busy() && (edge || g_leverWindow>0) && trigger && inReach && !g_held && !g_guided &&
        (gun->state==State::InGun || gun->state==State::Out))
    {
        g_leverWindow=0;
        g_lever.Grab(palm[2]);
        xr::WeaponPulse(0, .035f);
        VR_LOG_INFO("Rifle: left trigger pinched the animated lever.");
    }
    if (!g_lever.Busy()) return;
    if (g_lever.latched && left && trigger &&
        std::isfinite(Distance(palm,gun->leverAt)) && Distance(palm,gun->leverAt)<32.f)
    {
        if (g_lever.Drag(palm[2]))
        {
            gun->rounds.chambered=false;
            if (IsSniper()) sound::Play(sound::Effect::SniperRack);
            else if (!g_click.empty())
                PlaySoundA(reinterpret_cast<LPCSTR>(g_click.data()),nullptr,SND_MEMORY|SND_ASYNC|SND_NODEFAULT);
            xr::WeaponPulse(0, .070f);
            xr::WeaponPulse(1, .045f);
            VR_LOG_INFO("Rifle: hand reached full travel, rear stop fired once.");
        }
        // The held glove follows the mesh. Tracking remains unmodified,
        // so the next frame measures physical motion, never the snapped pose.
        float target[3]={gun->leverAt[0]+1.f,gun->leverAt[1],gun->leverAt[2]-g_lever.offset};
        FramePoint(right,target,g_leverTarget);
        for(int i=0;i<3;++i)
            g_leverShift[i]=(target[0]-palm[0])*right.m[0][i]+
                            (target[1]-palm[1])*right.m[1][i]+
                            (target[2]-palm[2])*right.m[2][i];
        return;
    }
    if (g_lever.Release(dt)) LeverHome(true);
}

// ---- drawing -------------------------------------------------------------------
constexpr DWORD kMagColor   = 0x1A1C20;
constexpr DWORD kMagDark    = 0x121316;
constexpr DWORD kNoAmmoRed  = 0xD01818;

int AddBlock(sight::Box* boxes, int count, int max, const D3DMATRIX& localFrame, const float size[3], DWORD color,
             DWORD top)
{
    if (count >= max)
        return count;
    sight::Box& b = boxes[count++];
    b.localFromBox = localFrame;
    std::memcpy(b.size, size, sizeof(b.size));
    b.color    = color;
    b.topColor = top;
    return count;
}

// A magazine of the mod's own (when the rifle's mesh has none to move): a long box
// with a base plate.
int AddMagazine(sight::Box* boxes, int count, int max, const D3DMATRIX& localFrame,const float* dropped=nullptr)
{
    float centre[3], measured[3];
    if (!dropped) MagSeated(centre,measured);
    const float* size=dropped ? dropped : measured;
    count = AddBlock(boxes, count, max, localFrame, size, kMagColor, kMagColor);
    const float plate[3] = { size[0] + 0.4f, 0.8f, size[2] + 0.6f };
    D3DMATRIX p = localFrame;
    const float at[3] = { 0.0f, -0.5f * size[1] + 0.4f, 0.0f };
    FramePoint(localFrame, at, p.m[3]);
    return AddBlock(boxes, count, max, p, plate, kMagDark, kMagDark);
}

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
        up[0] = holster._31; up[1] = holster._32; up[2] = holster._33;
    }
    Normalise(up);
    const float right[3] = { up[1] * facing[2] - up[2] * facing[1], up[2] * facing[0] - up[0] * facing[2],
                             up[0] * facing[1] - up[1] * facing[0] };
    const float centre[3] = { pos[0] + facing[0] * 4.0f, pos[1] + facing[1] * 4.0f, pos[2] + facing[2] * 4.0f };
    for (int i = 0; i < 2 && count < max; ++i)
    {
        const float s = i == 0 ? 0.7071f : -0.7071f;
        float y[3], x[3];
        for (int k = 0; k < 3; ++k)
            y[k] = 0.7071f * up[k] + s * right[k];
        x[0] = y[1] * facing[2] - y[2] * facing[1];
        x[1] = y[2] * facing[0] - y[0] * facing[2];
        x[2] = y[0] * facing[1] - y[1] * facing[0];
        D3DMATRIX f = Identity();
        std::memcpy(f.m[0], x, sizeof(x));
        std::memcpy(f.m[1], y, sizeof(y));
        std::memcpy(f.m[2], facing, sizeof(facing));
        std::memcpy(f.m[3], centre, sizeof(centre));
        const float size[3] = { 1.4f, 10.0f, 0.6f };
        count = AddBlock(boxes, count, max, f, size, kNoAmmoRed, kNoAmmoRed);
    }
    return count;
}

} // namespace

bool Held()
{
    return gamestate::Valid() && (gamestate::HoldsWeaponType(kTypeName) || gamestate::HoldsWeaponType(kSniperName));
}

void NoteUnit(const Unit& unit)
{
    UnitRec* r = FindUnit(unit.part, unit.slot);
    if (!r)
    {
        if (gun->units.size() >= 64)
            return;
        gun->units.push_back(UnitRec{});
        r = &gun->units.back();
    }
    r->u    = unit;
    r->seen = g_frame;
    if (IsSniper() && !gun->classified) {
        if (unit.role==PartRole::Magazine) {
            std::memcpy(gun->magMin,unit.min,sizeof unit.min);
            std::memcpy(gun->magMax,unit.max,sizeof unit.max);
            gun->haveMagMesh=true;
        } else if (unit.role==PartRole::Lever) {
            // The exposed tab is at the forward end of the long sliding
            // section. Its centre differs from the whole list's centre.
            gun->leverAt[0]=unit.max[0];
            gun->leverAt[1]=11.95f;
            gun->leverAt[2]=22.10f;
            gun->haveLeverMesh=true;
        }
        gun->classified=gun->haveMagMesh && gun->haveLeverMesh;
        if (gun->classified) VR_LOG_INFO("Sniper: matched the retail clip and side rack.");
    }
}

bool UnitTransform(unsigned part, int slot, D3DMATRIX& handDelta)
{
    if (!g_active || !gun->classified)
        return false;
    const UnitRec* r = FindUnit(part, slot);
    if (!r)
        return false;
    if (r->u.role == PartRole::Magazine && g_magMoved) handDelta=g_magDelta;
    else if (r->u.role == PartRole::Lever && g_leverMoved) handDelta=g_leverDelta;
    else return false;
    if (IsSniper()) handDelta=Multiply(Multiply(InverseRigid(g_body),handDelta),g_body);
    return true;
}

static void EndInteraction(bool silent)
{
    if (gun->state==State::Pulling) gun->state=State::InGun;
    if (gun->state==State::Ejecting) {
        gun->state=State::Out;
        gun->rounds.magazine=0;
    } else if (gun->state==State::Inserting) FinishInsert(silent);
    if (g_lever.full) LeverHome(true,true);
    g_lever={};
    g_leverWindow=0;
    g_held=g_guided=false;
    g_removedRounds=-1;
}

void Update(const xr::ControllerInput& in, bool gameplay, float dt)
{
    ++g_frame;
    const bool held = Held();
    RifleData* next=held && gamestate::HoldsWeaponType(kSniperName) ? &sniper : &smp;
    if (next!=gun) {
        EndInteraction(true);
        gun=next;
        g_trigger=false;
        g_stateTime=0.f;
        g_heldFrames=0;
        g_body=g_support={};
    }
    if (!held) { g_heldFrames = 0; g_body=g_support={}; }
    const Config& config = GetConfig();
    D3DMATRIX left, right;
    g_active = held && gameplay && config.manualReload && config.armsFollowHands && ammo::Active() &&
               stereo::HandAimActive() && InteractionFrame(right) &&
               (!IsSniper() || (gun->classified && SyncSniper()));
    const bool haveLeft = g_active && stereo::GetHandLocal(0, &left);

    // A missed action sample must not start a second interaction when
    // tracking returns with the same squeeze over another part of the model.
    const bool b = in.secondary[1], grip = in.gripValid[0] ? in.grip[0] : g_prevGrip;
    const bool bEdge = b && !g_prevB, gripEdge = grip && !g_prevGrip;
    const bool leverEdge=in.trigger[0] && !g_prevLeverTrigger;
    g_prevLeverTrigger=in.trigger[0];
    // Allow a slightly early squeeze, once per trigger press.
    const bool selectorMayReach=held && !IsSniper() && g_selectorHook && config.armsFollowHands && g_body._44;
    g_leverWindow = (!haveLeft && !selectorMayReach) || !gameplay || !in.trigger[0] || stereo::MeleePoseActive() || g_lever.Busy() ?
                    0.f : leverEdge ? .22f : std::max(0.f,g_leverWindow-dt);
    g_prevB    = b;
    g_prevGrip = grip;

    StepFall(dt);
    g_stateTime += dt;
    g_magMoved = g_leverMoved = false;
    const bool selecting=UpdateSelector(in,gameplay,grip,leverEdge);

    if (held && !IsSniper() && !g_lever.Busy() && !stereo::MeleePoseActive() && gun->state==State::InGun && !g_trigger)
    {
        // If the first draw was obscured, retry as the model comes into view.
        // Never move the reference point during a drag or a melee pose.
        ++g_heldFrames;
        const unsigned interval=gun->haveLeverMesh ? 600u : 5u;
        if (g_heldFrames==kClassifyAfter || (g_heldFrames>kClassifyAfter && g_heldFrames%interval==0))
            Classify();
    }

    if (!g_active)
    {
        EndInteraction(!held);
        return;
    }
    if (selecting) return;
    // A held support grip owns the hand until release, even across the lever.
    if (grip && !g_lever.Busy()) g_leverWindow=0;
    UpdateLever(haveLeft ? &left : nullptr,right,in.trigger[0] && (!grip || g_lever.Busy()),leverEdge,dt);

    switch (gun->state)
    {
    case State::InGun:
        if (gripEdge && haveLeft && !g_lever.Busy() && MagazineInReach() && !LeftHandUnderRifle(0.f))
        {
            g_pullStart=ToHand(left,right)._42;
            g_pullOut=0;
            gun->state=State::Pulling;
            xr::WeaponPulse(0,.025f);
        }
        else if (bEdge && !g_lever.Busy())
        {
            gun->state     = State::Ejecting;
            g_stateTime = 0.0f;
            g_held      = false;
            ++g_ejects;
            xr::WeaponPulse(1, 0.04f);
            sound::Play(IsSniper() ? sound::Effect::SniperButton : sound::Effect::MagazineEject);
            VR_LOG_INFO("Rifle: magazine ejected (%d rounds left in it; a fresh one is on your left hip).", gun->rounds.magazine);
        }
        break;

    case State::Pulling:
    {
        // Relative travel keeps the magazine on its original line even
        // when both controllers move together. Letting go early reseats it.
        if (!grip || !haveLeft || stereo::MeleePoseActive())
        {
            gun->state=State::InGun;
            break;
        }
        float centre[3],size[3];
        MagSeated(centre,size);
        g_pullOut=std::clamp(g_pullStart-ToHand(left,right)._42,0.f,size[1]);
        if (g_pullOut>=.65f*size[1])
        {
            g_removedRounds=gun->rounds.magazine;
            gun->rounds.magazine=0;
            gun->state=State::Out;
            g_stateTime=0.f;
            g_magGrip.Grab(left,right);
            g_held=true;
            g_guided=false;
            ++g_ejects;
            sound::Play(IsSniper() ? sound::Effect::SniperPull : sound::Effect::MagazineEject);
            xr::WeaponPulse(0,.04f);
        }
        break;
    }

    case State::Ejecting:
        if (IsSniper() && g_stateTime>=.10f && g_stateTime-dt<.10f)
            sound::Play(sound::Effect::SniperPull);
        if (g_stateTime >= kEjectSeconds)
        {
            float centre[3], size[3];
            MagSeated(centre, size);
            Release(SeatedFrame(size[1]), right);
            gun->state = State::Out;
            gun->rounds.magazine = 0;
        }
        break;

    case State::Out:
    {
        if (!haveLeft) { g_held=g_guided=false; g_removedRounds=-1; break; }
        if (g_lever.Busy())
            break;
        D3DMATRIX holster;
        if (!g_held)
        {
            if (gripEdge && HolsterFrame(holster) && Distance(left.m[3], holster.m[3]) < kGrabRadius)
            {
                if (OutOfAmmo())
                {
                    xr::WeaponPulse(0, 0.12f);
                    sound::Play(sound::Effect::Denied);
                }
                else
                {
                    g_magGrip.Grab(left,holster);
                    g_held = true;
                    xr::WeaponPulse(0, 0.03f);
                }
            }
            break;
        }
        // Also from a guided SMG clip let go with its top already in the magwell.
        const auto startInsert=[&] {
            g_insertOut=g_guideOut;
            gun->state=State::Inserting;
            g_stateTime=0.f;
            g_held=g_guided=g_insertSound=false;
        };
        if (!grip)
        {
            float centre[3], size[3];
            MagSeated(centre,size);
            if (!IsSniper() && g_guided && g_guideOut<size[1]) { startInsert(); break; }
            if (g_removedRounds>=0) {
                D3DMATRIX shown;
                bool holstered=false;
                if (MagFrameNow(right,shown,holstered)) Release(shown,right,false);
            }
            g_removedRounds=-1;
            g_held = g_guided = false;
            break;
        }
        // Finish the handoff to the glove before the guide can catch it again.
        if (!g_guided && g_removedRounds>=0 && (g_stateTime<kGuideAlign ||
            ToHand(left,right)._42 < g_pullStart-g_pullOut+2.f)) break;
        // The held magazine against its seat: along the magwell's line (hand +Y) and off it.
        float centre[3], size[3], heldAt[3];
        MagSeated(centre, size);
        const D3DMATRIX inHand = ToHand(MagInHand(left), right);
        std::memcpy(heldAt, inHand.m[3], sizeof(heldAt));
        const float out = centre[1] - heldAt[1];   // cm below the seated position
        const float off = std::sqrt((heldAt[0] - centre[0]) * (heldAt[0] - centre[0]) + (heldAt[2] - centre[2]) * (heldAt[2] - centre[2]));
        const float topGap = out - size[1];      // > 0: its top is still below the magwell
        const Guide& guide = ClipGuide();
        // Accept both the rotated clip and the established controller gesture.
        const bool upright = inHand._22 > guide.upright ||
            ToHand(items::MagazineFrame(left,size,false),right)._22 > guide.upright;
        if (!g_guided && upright && off < guide.take && topGap < guide.below && out > -2.0f)
        {
            g_guided    = true;
            g_guideTime = 0.0f;
            if (IsSniper()) sound::Play(sound::Effect::SniperInsert);
            xr::WeaponPulse(0, 0.02f);
        }
        else if (g_guided && (off > guide.lose || topGap > guide.below + 6.0f))
        {
            g_guided = false;
        }
        if (g_guided)
        {
            g_guideTime += dt;
            g_guideOut = out < 0.0f ? 0.0f : out > size[1] + guide.below ? size[1] + guide.below : out;
            if (g_guideOut <= guide.seat) startInsert();
        }
        break;
    }

    case State::Inserting:
        if (!g_insertSound && g_stateTime >= kSeatSeconds - 0.02f)
        {
            g_insertSound = true;
            sound::Play(IsSniper() ? sound::Effect::SniperSeat : sound::Effect::MagazineInsert);
        }
        if (g_stateTime >= kSeatSeconds)
            FinishInsert();
        break;
    }

    // This frame's moves of the rifle's own magazine and lever (hand frame).
    if (gun->haveMagMesh)
    {
        D3DMATRIX frame;
        bool holstered = false;
        if (MagFrameNow(right, frame, holstered))
        {
            g_magDelta = Multiply(InverseRigid(SeatedFrame(0.0f)), frame);
            g_magMoved = true;
        }
    }
    if (gun->haveLeverMesh && g_lever.offset > 0.01f)
    {
        g_leverDelta = Translation(0.0f, 0.0f, -g_lever.offset);
        g_leverMoved = true;
    }
}

void Draw(IDirect3DDevice9* device)
{
    if (!Held() && !g_falling)
        return;
    constexpr int kMaxBoxes = 12;
    sight::Box boxes[kMaxBoxes];
    int count = 0;
    D3DMATRIX view, proj, worldFromLocal;
    if (!stereo::GetEyeFrame(&view, &proj, &worldFromLocal))
        return;

    if (g_falling)
        count = AddMagazine(boxes, count, kMaxBoxes, Multiply(g_fallWorld, InverseRigid(worldFromLocal)),g_fallSize);

    D3DMATRIX right;
    if (g_active && Held() && InteractionFrame(right))
    {
        D3DMATRIX frame;
        bool holstered = false;
        const bool shown = MagFrameNow(right, frame, holstered);
        if (shown && !gun->haveMagMesh)
            count = AddMagazine(boxes, count, kMaxBoxes, Multiply(frame, right));
        if (shown && holstered && FreshMagazine() == 0 && gun->reserve >= 0)
            count = AddNoAmmoCross(boxes, count, kMaxBoxes, Multiply(frame, right));
    }
    if (count > 0)
        sight::DrawBoxes(device, boxes, count);
}

bool BlocksFire()
{
    return g_selector.latched ||
           (g_active && (!gun->rounds.chambered || g_lever.Busy() || gun->state==State::Pulling));
}

void SetSmpSelectorHookReady(bool ready) { g_selectorHook=ready; }

void NoteSmpSelectorMesh() { g_selectorMesh=gamestate::CurrentWeapon(); }

float SmpSelectorAngle()
{
    return g_selector.weapon && g_selector.weapon==gamestate::CurrentWeapon() ? g_selector.angle : 0.f;
}

bool SelectorControls(const void* weapon)
{
    return g_selector.single && weapon && reinterpret_cast<uintptr_t>(weapon)==g_selector.weapon &&
           g_selector.player==gamestate::CurrentPlayer() && g_selector.weapon==gamestate::CurrentWeapon() &&
           gamestate::HoldsWeaponType(kTypeName);
}

bool SmpFireInput(bool normalFire, bool physicalDown, bool physicalValid, bool gameplay, bool nativeDown)
{
    auto& selector=g_selector;
    const bool edge=physicalValid && physicalDown && !g_smpPhysicalDown;
    g_smpPhysicalDown=!physicalValid || physicalDown; // require a fresh observed release after tracking loss
    if (!SelectorControls(reinterpret_cast<const void*>(selector.weapon))) {
        selector.until=0;
        selector.releaseRequired=false;
        return normalFire;
    }
    // Losing an action sample or gameplay cancels a pending press but never
    // counts as a physical release. A trigger held across the interruption
    // must be genuinely released and pressed again before another shot.
    if (!gameplay || !physicalValid) {
        selector.until=0;
        selector.releaseRequired=nativeDown;
        return false;
    }
    const auto now=GetTickCount64();
    if (selector.latched || BlocksFire()) selector.until=0;
    else if (edge) {
        selector.until=now+450;
        selector.fired=false;
    }
    // The retail weapon has seen the shot, so release the native button
    // immediately. A rapid second pull must still produce a fresh press.
    if (selector.releaseRequired) {
        if (nativeDown) return false;
        selector.releaseRequired=false;
    }
    return selector.until>now && !selector.fired;
}

bool SmpFireReleaseRequired()
{
    return g_selector.releaseRequired && SelectorControls(reinterpret_cast<const void*>(g_selector.weapon));
}

bool BlockSmpShot(const void* weapon)
{
    if (g_selector.latched && reinterpret_cast<uintptr_t>(weapon)==g_selector.weapon) return true;
    return SelectorControls(weapon) &&
           (g_selector.until<=GetTickCount64() || g_selector.fired || g_selector.releaseRequired || BlocksFire());
}

bool UseSmpSingleDamage(const void* weapon)
{
    if (!SelectorControls(weapon) || BlockSmpShot(weapon)) return false;
    g_selector.until=0; // the physical press is spent at the actual bullet event
    g_selector.fired=true;
    g_selector.releaseRequired=true;
    return true;
}

int HudLoaded(uintptr_t weapon)
{
    if (!g_active || !gun->synced || (gun->weapon != reinterpret_cast<void*>(weapon) && !gun->keepAfterDual))
        return -1;
    return (gun->state == State::InGun ? gun->rounds.magazine : 0) + (gun->rounds.chambered ? 1 : 0);
}

void NoteTrigger(bool pulled)
{
    const bool edge = pulled && !g_trigger;
    g_trigger = pulled;
    if (edge && BlocksFire())
    {
        ++g_dryClicks;
        sound::Play(sound::Effect::DryFire);
        xr::WeaponPulse(1, 0.02f);
    }
}

bool LeftHandNearRifle()
{
    if (!Held())
        return false;
    D3DMATRIX left, right;
    if (!stereo::GetHandLocal(0, &left) || !InteractionFrame(right))
        return false;
    float p[3];
    LocalPoint(right,left.m[3],p);
    if (IsSniper()) {
        // Full L0 body bounds, including the stock and glass.
        return std::abs(p[0])<=4.2f+kNearRifleMargin &&
               p[1]>=-9.f-kNearRifleMargin && p[1]<=23.f+kNearRifleMargin &&
               p[2]>=-37.f-kNearRifleMargin && p[2]<=99.f+kNearRifleMargin;
    }
    static const float kMin[3] = { -8.5f, -22.0f, -15.0f }, kMax[3] = { 3.5f, 16.0f, 82.0f };   // its mesh (log)
    const bool known = gun->classified && gun->gunMax[2] > gun->gunMin[2];
    for (int k = 0; k < 3; ++k)
    {
        const float lo = (known ? gun->gunMin[k] : kMin[k]) - kNearRifleMargin;
        const float hi = (known ? gun->gunMax[k] : kMax[k]) + kNearRifleMargin;
        if (p[k] < lo || p[k] > hi)
            return false;
    }
    return true;
}

bool MagazineInReach()
{
    if (!Held() || !g_active || gun->state!=State::InGun || !gun->haveMagMesh || stereo::MeleePoseActive())
        return false;
    D3DMATRIX left, right;
    if (!stereo::GetHandLocal(0, &left) || !InteractionFrame(right))
        return false;
    auto inside=[&](const float position[3]) {
        float p[3];
        LocalPoint(right,position,p);
        return p[0]>=gun->magMin[0]-4.f && p[0]<=gun->magMax[0]+4.f &&
               p[1]>=gun->magMin[1]-2.f && p[1]<=gun->magMax[1]-2.f &&
               p[2]>=gun->magMin[2]-2.f && p[2]<=gun->magMax[2];
    };
    const auto palm=stereo::HeldMagazineFrame(left,0,0,0);
    return inside(palm.m[3]) || inside(left.m[3]);
}

void NoteSupportFrame(const D3DMATRIX& body)
{
    for (int i=0;i<4;++i) {
        float length=0;
        for (int j=0;j<3;++j) {
            if (!std::isfinite(body.m[i][j])) return;
            length+=body.m[i][j]*body.m[i][j];
        }
        if (i<3 && (length<.8f || length>1.2f)) return;
    }
    g_body=body;
    if (IsSniper()) {
        g_support=body;
        FramePoint(body,kSniperSupport,g_support.m[3]);
        return;
    }
    // SMP bind space. The magazine ends at 20.3 and the light begins at
    // 35.3. Use the underside on the centreline in that gap.
    g_support=body;
    for(int i=0;i<3;++i) g_support.m[3][i]+=1.6f*body.m[1][i]+27.8f*body.m[2][i];
}

bool SupportFrame(D3DMATRIX& out)
{
    if (!Held() || !g_support._44) return false;
    out=g_support;
    if (IsSniper()) return true;
    // Visual fit only. Keep the grab zone clear of magazine removal.
    for (int i=0;i<3;++i) out.m[3][i]+=2.54f*out.m[1][i]-5.08f*out.m[2][i];
    static bool logged=false;
    if (!logged) {
        logged=true;
        VR_LOG_INFO("Rifle: left glove moved 5.08 cm back and 2.54 cm up in the rifle frame.");
    }
    return true;
}

void SupportPoint(float local[3])
{
    if (g_support._44) {
        for(int i=0;i<3;++i) local[i]=g_support.m[3][i];
        return;
    }
    if (IsSniper()) {
        std::memcpy(local,kSniperSupport,sizeof kSniperSupport);
        return;
    }
    // Use the last measured retail dimensions until the first classification.
    local[0]=gun->haveMagMesh ? .5f*(gun->magMin[0]+gun->magMax[0]) : -3.35f;
    local[1]=gun->haveMagMesh ? gun->magMax[1]-.6f : -6.5f;
    local[2]=(gun->haveMagMesh ? gun->magMax[2] : 37.5f)+7.f;
}

bool LeftHandUnderRifle(float margin)
{
    D3DMATRIX left,right;
    if (!Held() || !stereo::GetHandLocal(0,&left) || !InteractionFrame(right))
        return false;
    float at[3];
    if (IsSniper()) std::memcpy(at,kSniperSupport,sizeof at);
    else SupportPoint(at);
    at[1]-=4.4f; // controller centre sits below the palm's contact surface
    auto inside=[&](const float position[3]) {
        float p[3];
        LocalPoint(right,position,p);
        const float dx=(p[0]-at[0])/(13.f+margin), dy=(p[1]-at[1])/(10.f+margin),
                    dz=(p[2]-at[2])/(10.5f+margin);
        return dz>-1.f && dx*dx+dy*dy+dz*dz<=1.f;
    };
    const auto palm=stereo::HeldMagazineFrame(left,0,0,0);
    if (inside(palm.m[3]) || inside(left.m[3])) return true;
    // beta v0.1.24 (user, Dec 18): squeezes on or inside the SMP's front, or
    // up to 6 in (15.24 cm) from it, failed outside the small oval above. Take
    // the whole front of the gun ahead of the magazine (which keeps its own
    // pull zone), grown by 6 in, plus 3 cm above the top (in contact).
    // v0.1.25: the sniper rifle too, with its L0 body bounds (as LeftHandNearRifle).
    static const float kMin[3]={-8.5f,-22.0f,-15.0f}, kMax[3]={3.5f,16.0f,82.0f};   // its mesh (log)
    static const float kSniperMin[3]={-4.2f,-9.f,-37.f}, kSniperMax[3]={4.2f,23.f,99.f};
    constexpr float kReach=15.24f;
    const bool sniper=IsSniper();
    const bool known=!sniper && gun->classified && gun->gunMax[2]>gun->gunMin[2];
    const float* lo=sniper ? kSniperMin : known ? gun->gunMin : kMin;
    const float* hi=sniper ? kSniperMax : known ? gun->gunMax : kMax;
    const float magFront=gun->haveMagMesh ? gun->magMax[2]+2.f : sniper ? 24.f : 39.5f;
    float p[3];
    LocalPoint(right,left.m[3],p);
    return p[2]>=magFront && p[2]<=hi[2]+kReach &&
           p[0]>=lo[0]-kReach-margin && p[0]<=hi[0]+kReach+margin &&
           p[1]>=lo[1]-kReach-margin && p[1]<=hi[1]+3.f+margin;
}

bool CarriedMagazine(D3DMATRIX& frame,float size[3])
{
    if (!g_active || !(gun->state==State::Pulling || (gun->state==State::Out && g_held))) return false;
    D3DMATRIX right,relative;
    bool holstered=false;
    if (!InteractionFrame(right) || !MagFrameNow(right,relative,holstered) || holstered)
        return false;
    float centre[3];
    MagSeated(centre,size);
    frame=Multiply(relative,right);
    return true;
}

bool OwnsLeftGrip()
{
    return g_selector.latched || (g_active && (gun->state==State::Pulling || g_held || g_guided || g_lever.latched));
}

bool LeverLatched() { return g_selector.latched || (g_active && g_lever.latched); }

bool LeverTarget(float local[3],D3DMATRIX* turn,bool* knucklesUp)
{
    if (!LeverLatched()) return false;
    std::memcpy(local,g_leverTarget,sizeof g_leverTarget);
    if (turn) *turn=g_selector.latched ? g_selector.pinchTurn : Identity();
    if (knucklesUp) *knucklesUp=g_selector.latched;
    return true;
}

bool LeverInReach()
{
    D3DMATRIX left,right;
    float palm[3];
    return Held() && g_active && gun->haveLeverMesh && GetConfig().slideRack &&
        stereo::GetHandLocal(0,&left) && InteractionFrame(right) && LeverContact(left,right,palm);
}

bool LeverHandShift(float shift[3])
{
    if (!LeverLatched()) return false;
    std::memcpy(shift,g_leverShift,sizeof(g_leverShift));
    return true;
}

bool OwnsBButton()
{
    return g_active;
}

void QuickReload()
{
    if (!g_active || gun->state == State::Ejecting || gun->state == State::Inserting || gun->state==State::Pulling)
        return;
    if (gun->state != State::InGun || gun->rounds.magazine < gun->rounds.capacity)
    {
        g_insertSound = false;
        FinishInsert();
    }
    if (!gun->rounds.chambered && gun->rounds.magazine > 0)
        LeverHome();
}

bool RefillDrawn(uintptr_t weapon)
{
    const bool sniperHeld=gamestate::HoldsWeaponType(kSniperName);
    if (!(sniperHeld || gamestate::HoldsWeaponType(kTypeName)) || weapon!=gamestate::CurrentWeapon()) return false;
    const int n=ammo::FillClip(weapon);
    if (n<0) return false;
    RifleData& r=sniperHeld ? sniper : smp;
    if (gun==&r) EndInteraction(true);   // a magazine half in or out is replaced by the full one
    const auto* block=ammo::PrimaryBlock(weapon);
    int total=0;
    ammo::ReadAmount(block,total);
    r.weapon=reinterpret_cast<void*>(weapon);
    r.block=block;
    r.reserve=total;
    r.synced=true;
    r.keepAfterDual=false;
    r.state=State::InGun;
    __try { if (block->perClip>0 && block->perClip<500) r.rounds.capacity=block->perClip; }
    __except(EXCEPTION_EXECUTE_HANDLER) {}
    r.rounds.chambered=n>0;
    r.rounds.magazine=n>0 ? n-1 : 0;
    VR_LOG_INFO("%s: drawn from the wheel with %d loaded (%d total).",sniperHeld ? "Sniper" : "Rifle",n,total);
    return true;
}

void AfterDualDiscard(int rounds)
{
    smp.rounds.chambered = rounds > 0;
    smp.rounds.magazine  = rounds > 1 ? rounds - 1 : 0;
    smp.state            = State::InGun;
    smp.synced           = true;
    smp.keepAfterDual    = true;   // the next shot may come from another rifle object: keep these
    VR_LOG_INFO("Rifle: the dual rifles were put down to one; the right one has %d round(s).", rounds);
}

void OnGameShot(void* weapon, int priority, ammo::Block* block)
{
    if (priority!=0 || IsSniper()!=gamestate::HoldsWeaponType(kSniperName)) return;
    // A short tap can be released before the game's sniper event arrives.
    // Accept only the current player's verified item and primary inventory.
    if (IsSniper() ? (!g_active || weapon!=sniper.weapon || block!=sniper.block) :
        SelectorControls(weapon) ? (!g_selector.fired || !g_active) : !g_trigger) return;
    ++g_shots;
    if (!IsSniper() && g_selector.weapon==reinterpret_cast<uintptr_t>(weapon) && !g_selector.reportedShot) {
        VR_LOG_INFO("SMG: confirmed %s round from the selected firing mode.",
                    g_selector.single ? "pistol-strength single-shot" : "standard-fire");
        g_selector.reportedShot=true;
    }
    if (weapon != gun->weapon)
    {
        gun->weapon = weapon;   // a different rifle object: start from the game's count
        gun->synced = gun->keepAfterDual;   // ...unless the dual rifles just left their rounds to it
    }
    gun->keepAfterDual = false;
    if (block->perClip > 0 && block->perClip < 500)
        gun->rounds.capacity = block->perClip;
    gun->reserve = block->amount > 1 ? block->amount - 1 : 0;
    gun->block   = block;
    if (!gun->synced)
    {
        gun->synced = true;
        const int left = block->inClip > 0 ? block->inClip : 0;
        if (gun->state == State::InGun)
        {
            gun->rounds.chambered = left > 0;
            gun->rounds.magazine  = left > 0 ? left - 1 : 0;
        }
        else
        {
            gun->rounds.chambered = false;
            gun->rounds.magazine  = 0;
        }
    }
    else if (gun->rounds.chambered)
    {
        gun->rounds.chambered = false;
        if (gun->state == State::InGun && gun->rounds.magazine > 0)
        {
            --gun->rounds.magazine;
            gun->rounds.chambered = true;
        }
    }
    const int inGun = gun->rounds.magazine * (gun->state == State::InGun ? 1 : 0) + (gun->rounds.chambered ? 1 : 0);
    block->inClip = inGun > 0 ? inGun : 1;
}

void LogStats()
{
    if (g_shots || g_ejects || g_reloads || g_pulls || g_dryClicks)
        VR_LOG_INFO("Rifle: %lu shots, %lu dry clicks, %lu magazines ejected, %lu inserted, %lu lever pulls | now %d in the "
                    "magazine, %s | magazine %s, lever %s",
                    g_shots, g_dryClicks, g_ejects, g_reloads, g_pulls, gun->rounds.magazine,
                    gun->rounds.chambered ? "one chambered" : "chamber empty",
                    gun->haveMagMesh ? "from its mesh" : "detached only", gun->haveLeverMesh ? "from its mesh" : "part of its mesh");
}

} // namespace vr::rifle
