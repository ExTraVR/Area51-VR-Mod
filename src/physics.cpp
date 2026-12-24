#include "physics.hpp"

#include "config.hpp"
#include "log.hpp"
#include "stereo.hpp"

#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>

namespace vr::physics {
namespace {

// character_physics fields (CharacterPhysics.hpp), relative to m_GroundTolerance
// (T). vector3 is 16 bytes on PC, so m_Velocity / m_Position sit just before T:
//   T-32 m_Velocity (x, y, z, w)   T-16 m_Position (x, y, z, w)
//   T+0  m_GroundTolerance   T+4 m_FallTolerance (50)   T+8 m_VelocityForFallMode (980)
//   T+12 m_GravityAcceleration (-1000)
// Before m_Velocity (with padding): ... m_bFallMode, m_bJumpMode, m_bFlingMode,
// m_bTrackingGround, m_bUseGravity, m_bLocoGravityOn, m_bLocoCollisionOn,
// m_CollisionSnuggleDistance (1.0). The snuggle distance is found at run time
// (the padding is not assumed), and the seven flags just before it.
constexpr int kMaxCandidates = 512;
constexpr DWORD kRetryMs     = 2000;
// While rising. 0 was not enough: the ground under the capsule (a stair edge, a slope, a
// prop) can measure higher than the feet, and the game then ended the jump after 1 cm.
constexpr float kRiseTolerance   = -50.0f;
constexpr float kRetailTolerance = 5.0f;

std::mutex        g_lock;
float*            g_candidates[kMaxCandidates] = {};
int               g_candidateCount = 0;
std::atomic<bool> g_searching{ false };
DWORD             g_lastSearch = 0;
unsigned long     g_searches   = 0;

float* g_player      = nullptr;   // &m_GroundTolerance of the player
int    g_flagsOffset = 0;         // in floats from T to m_bFallMode
bool   g_lowered     = false;
float  g_saved       = 5.0f;
bool   g_jumpNoted   = false;
unsigned long g_jumps = 0, g_lost = 0;
float  g_lastPeak    = 0.0f;
bool   g_loggedFound = false;

bool IsFlag(int32_t v) { return v == 0 || v == 1; }

bool SignatureMatches(const float* t)
{
    return t[1] == 50.0f && t[2] == 980.0f && t[3] < -100.0f && t[3] > -5000.0f && t[0] >= kRiseTolerance && t[0] <= 50.0f;
}

// Offset (floats from T) of m_bFallMode, or 0.
int FindFlags(const float* t)
{
    for (int snuggle = -9; snuggle >= -12; --snuggle)   // T-36 .. T-48
    {
        if (t[snuggle] != 1.0f)
            continue;
        const int32_t* flags = reinterpret_cast<const int32_t*>(t + snuggle - 7);
        bool ok = true;
        for (int i = 0; i < 7 && ok; ++i)
            ok = IsFlag(flags[i]);
        if (ok)
            return snuggle - 7;
    }
    return 0;
}

int ScanRegion(const uint8_t* start, size_t size, float** out, int found)
{
    __try
    {
        const float* p   = reinterpret_cast<const float*>(start) + 32;   // room for the fields before T
        const float* end = reinterpret_cast<const float*>(start + size) - 8;
        for (; p < end; ++p)
        {
            if (p[2] != 980.0f || p[1] != 50.0f || !SignatureMatches(p))
                continue;
            if (FindFlags(p) == 0)
                continue;
            if (found < kMaxCandidates)
                out[found] = const_cast<float*>(p);
            ++found;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    return found;
}

void SearchThread()
{
    // It reads all of the game's memory: never compete with drawing.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    const DWORD started = GetTickCount();
    static float* found[kMaxCandidates];
    int count = 0;
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    const uint8_t* address = static_cast<const uint8_t*>(info.lpMinimumApplicationAddress);
    const uint8_t* limit   = static_cast<const uint8_t*>(info.lpMaximumApplicationAddress);
    MEMORY_BASIC_INFORMATION mbi;
    while (address < limit && VirtualQuery(address, &mbi, sizeof(mbi)))
    {
        const uint8_t* base = static_cast<const uint8_t*>(mbi.BaseAddress);
        const bool usable = mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE &&
                            (mbi.Protect & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE)) && !(mbi.Protect & PAGE_GUARD);
        if (usable && mbi.RegionSize > 256)
            count = ScanRegion(base, mbi.RegionSize, found, count);
        address = base + mbi.RegionSize;
    }
    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_candidateCount = count < kMaxCandidates ? count : kMaxCandidates;
        std::memcpy(g_candidates, found, sizeof(float*) * g_candidateCount);
    }
    if (g_searches <= 40 || g_searches % 30 == 0)
        VR_LOG_INFO("Jump physics: %d character physics records in memory (search %lu ms).", count,
                    GetTickCount() - started);
    g_lastSearch = GetTickCount();
    g_searching  = false;
}

void StartSearch()
{
    if (g_searching)
        return;
    const DWORD now = GetTickCount();
    if (g_searches > 0 && now - g_lastSearch < kRetryMs)
        return;
    ++g_searches;
    g_lastSearch = now;
    g_searching  = true;
    std::thread(SearchThread).detach();
}

// The player: the record whose position is right under the game camera.
bool IsUnderCamera(const float* t, const float camera[3], float& horizontal)
{
    const float* pos = t - 4;
    const float dx = camera[0] - pos[0], dz = camera[2] - pos[2], dy = camera[1] - pos[1];
    horizontal = std::sqrt(dx * dx + dz * dz);
    return horizontal < 60.0f && dy > 30.0f && dy < 230.0f;
}

bool SafeValidate(float* t, const float camera[3], int& flagsOffset)
{
    __try
    {
        if (!SignatureMatches(t))
            return false;
        float horizontal = 0.0f;
        if (!IsUnderCamera(t, camera, horizontal))
            return false;
        flagsOffset = FindFlags(t);
        return flagsOffset != 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// Horizontal distance from the camera if t is a plausible player record, else -1.
float SafeCandidateDistance(const float* t, const float camera[3])
{
    __try
    {
        float horizontal = 0.0f;
        if (SignatureMatches(t) && IsUnderCamera(t, camera, horizontal) && FindFlags(t) != 0)
            return horizontal;
        return -1.0f;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return -1.0f;
    }
}

float* PickPlayer(const float camera[3], int& flagsOffset)
{
    float* candidates[kMaxCandidates];
    int count = 0;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        count = g_candidateCount;
        std::memcpy(candidates, g_candidates, sizeof(float*) * count);
    }
    float* best = nullptr;
    float  bestDistance = 1e9f;
    for (int i = 0; i < count; ++i)
    {
        const float d = SafeCandidateDistance(candidates[i], camera);
        if (d >= 0.0f && d < bestDistance)
        {
            best = candidates[i];
            bestDistance = d;
        }
    }
    flagsOffset = 0;
    if (best && !SafeValidate(best, camera, flagsOffset))
        return nullptr;
    return best;
}

void SafeRestore(float* t, float value)
{
    __try
    {
        if (t[1] == 50.0f && t[2] == 980.0f)
            t[0] = value;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

// One frame of the jump fix on a validated record. SEH-guarded.
bool SafeStep(float* t, int flagsOffset)
{
    __try
    {
        const int32_t* flags = reinterpret_cast<const int32_t*>(t + flagsOffset);
        const bool  fall = flags[0] == 1;
        const float vy   = t[-8 + 1];   // m_Velocity.y
        if (fall && vy > 1.0f)
        {
            if (!g_lowered)
            {
                g_saved   = t[0] >= 0.0f ? t[0] : kRetailTolerance;
                g_lowered = true;
            }
            t[0] = kRiseTolerance;
            if (!g_jumpNoted)
            {
                // The take-off speed (one frame of gravity already applied) and gravity: the peak.
                const float gravity = -t[3];
                g_lastPeak = gravity > 1.0f ? vy * vy / (2.0f * gravity) : 0.0f;
                stereo::NoteJumpPredicted(g_lastPeak);
                g_jumpNoted = true;
                ++g_jumps;
                if (g_jumps <= 20)
                    VR_LOG_INFO("Jump physics: take-off at %.0f cm/s, the body will rise about %.0f cm.", vy, g_lastPeak);
            }
        }
        else
        {
            if (g_lowered)
            {
                t[0]      = g_saved;
                g_lowered = false;
            }
            else if (t[0] < 0.0f)
                t[0] = kRetailTolerance;   // never leave a body that cannot land
            if (!fall)
                g_jumpNoted = false;
        }
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

} // namespace

void Update(bool gameplay)
{
    if (!GetConfig().fixJumpPhysics)
        return;
    float camera[3];
    if (!gameplay || !stereo::GetGameCameraPosition(camera))
    {
        // Leave the record as the game had it.
        if (g_player && g_lowered)
            SafeRestore(g_player, g_saved);
        g_lowered = false;
        return;
    }

    int flagsOffset = 0;
    if (g_player && !SafeValidate(g_player, camera, flagsOffset))
    {
        if (g_lowered)
            SafeRestore(g_player, g_saved);
        g_player  = nullptr;
        g_lowered = false;
        ++g_lost;
    }
    if (!g_player)
    {
        g_player = PickPlayer(camera, flagsOffset);
        if (!g_player)
        {
            StartSearch();
            return;
        }
        g_flagsOffset = flagsOffset;
        if (!g_loggedFound || g_lost <= 5)
        {
            g_loggedFound = true;
            VR_LOG_INFO("Jump physics: player record found at %p (ground tolerance %.1f cm, gravity %.0f, flags at %d).",
                        static_cast<void*>(g_player), g_player[0], g_player[3], g_flagsOffset * 4);
        }
    }
    else
    {
        g_flagsOffset = flagsOffset;
    }
    if (!SafeStep(g_player, g_flagsOffset))
    {
        g_player  = nullptr;
        g_lowered = false;
    }
}

namespace {
bool SafeReadFeet(const float* t, float position[3])
{
    __try
    {
        if (!SignatureMatches(t))
            return false;
        position[0] = t[-4];
        position[1] = t[-3];
        position[2] = t[-2];
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}
} // namespace

bool GetPlayerFeet(float position[3])
{
    return g_player && SafeReadFeet(g_player, position);
}

void LogStats()
{
    if (GetConfig().fixJumpPhysics && (g_jumps || g_searches))
        VR_LOG_INFO("Jump physics: %s, %lu jumps helped off the ground (last: about %.0f cm), %lu searches",
                    g_player ? "player record known" : "player record not found yet", g_jumps, g_lastPeak, g_searches);
}

} // namespace vr::physics
