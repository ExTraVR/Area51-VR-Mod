#include "cull.hpp"

#include "config.hpp"
#include "log.hpp"
#include "stereo.hpp"
#include "xr_session.hpp"

#include <windows.h>

#include <cmath>
#include <cstdint>
#include <cstring>

namespace vr::cull {
namespace {

constexpr int kMatrixBytes = 64;   // m_W2V -> m_V2W -> m_V2C
constexpr int kMaxSearch   = 192;  // how far before m_W2V to look for the fields
constexpr int kMaxAttempts = 120;  // searches (at most 4 a second) before giving up
constexpr DWORD kScanIntervalMs = 250;
constexpr int kMaxCandidates = 8;  // copies of the camera that may be g_View

// Retail layout of `view`, as offsets from m_W2V (negative = before it):
//   m_WorldOrient (64) | viewport X0 Y0 X1 Y1 | m_XFOV m_PixelScale m_ZNear m_ZFar | m_Dirty ...
struct Layout
{
    int orient = 0, viewport = 0, xfov = 0, pixelScale = 0, zNear = 0, zFar = 0, dirty = 0;
    int signatureBytes = 0;   // m_WorldOrient .. m_ZFar
};

const uint8_t* g_lastView     = nullptr;   // pointer of the last VIEW call
uint8_t*       g_sViewW2V     = nullptr;   // &s.View.m_W2V (engine state)
// &g_View.m_W2V (main.cpp:145). The game's data holds more than one copy of
// the camera (also the player's own view, which RenderGame copies into
// g_View); all of them are widened: each is rebuilt from the player every
// frame (SetViewport + ComputeView), so the change never accumulates.
uint8_t*       g_cands[kMaxCandidates] = {};
int            g_candMisses[kMaxCandidates] = {};
int            g_candCount    = 0;
Layout         g_layout;
bool           g_haveLayout   = false;
bool           g_gaveUp       = false;
int            g_attempts     = 0;
DWORD          g_lastScan     = 0;
DWORD          g_lastMatch    = 0;
bool           g_scannedOnce  = false;

// At most one expensive search every kScanIntervalMs.
bool MayScan()
{
    const DWORD now = GetTickCount();
    if (g_scannedOnce && now - g_lastScan < kScanIntervalMs)
        return false;
    g_scannedOnce = true;
    g_lastScan    = now;
    return true;
}
float          g_tangent      = 0.0f;

unsigned long  g_widened = 0, g_skipped = 0;
bool           g_loggedFirst = false;

// A found copy that stops matching in gameplay was the wrong one: drop it and search again.
constexpr int  kMaxMisses   = 30;
constexpr int  kMaxRejected = 8;
uint8_t*       g_rejected[kMaxRejected] = {};
int            g_rejectedCount = 0;

bool IsRejected(const uint8_t* w2v)
{
    for (int i = 0; i < g_rejectedCount; ++i)
        if (g_rejected[i] == w2v)
            return true;
    return false;
}

// The menus' camera (state_mgr::m_View, StateMgr.cpp:304-306) is also a
// global view object: never take it for the gameplay culling view.
bool IsMenuCamera(const D3DMATRIX& v)
{
    float pos[3];
    for (int j = 0; j < 3; ++j)
        pos[j] = -(v.m[3][0] * v.m[j][0] + v.m[3][1] * v.m[j][1] + v.m[3][2] * v.m[j][2]);
    const float dx = pos[0] - 1356.0f, dy = pos[1] + 1922.0f, dz = pos[2] + 285.0f;
    return dx * dx + dy * dy + dz * dz < 25.0f;
}

bool Near(float a, float b, float relative)
{
    return std::fabs(a - b) <= relative * (std::fabs(b) > 1.0f ? std::fabs(b) : 1.0f);
}

template <typename T> T& At(uint8_t* base, int offset) { return *reinterpret_cast<T*>(base + offset); }

// Find m_ZNear / m_ZFar (and from them the rest) before s.View.m_W2V.
bool FindLayout(uint8_t* w2v, const D3DMATRIX& proj)
{
    const float q = proj.m[2][2];
    if (std::fabs(proj.m[2][3] - 1.0f) > 1e-4f || q <= 1.0f)
        return false;
    const float zNear = -proj.m[3][2] / q;
    const float zFar  = q * zNear / (q - 1.0f);
    const float xfov  = 2.0f * std::atan(1.0f / std::fabs(proj.m[0][0]));

    for (int off = -8; off >= -kMaxSearch; off -= 4)
    {
        if (!Near(At<float>(w2v, off), zNear, 1e-3f) || !Near(At<float>(w2v, off + 4), zFar, 1e-2f))
            continue;

        Layout l;
        l.zNear      = off;
        l.zFar       = off + 4;
        l.pixelScale = off - 4;
        l.xfov       = off - 8;
        l.viewport   = off - 24;
        l.orient     = l.viewport - kMatrixBytes;
        l.dirty      = off + 8;
        l.signatureBytes = l.zFar + 4 - l.orient;
        if (l.orient < -kMaxSearch - 96 || l.dirty + 4 > 0)
            continue;

        const float ps = At<float>(w2v, l.pixelScale);
        const int   x0 = At<int32_t>(w2v, l.viewport), y0 = At<int32_t>(w2v, l.viewport + 4);
        const int   x1 = At<int32_t>(w2v, l.viewport + 8), y1 = At<int32_t>(w2v, l.viewport + 12);
        if (!Near(At<float>(w2v, l.xfov), xfov, 2e-3f) || !(ps > 0.2f && ps < 5.0f) ||
            x1 <= x0 || y1 <= y0 || x1 - x0 > 16384 || y1 - y0 > 16384)
            continue;

        g_layout = l;
        VR_LOG_INFO("Culling: view layout found (offsets from m_W2V: orient %d, viewport %d, XFOV %d, near %d, dirty %d); "
                    "viewport (%d,%d)-(%d,%d), XFOV %.1f deg.",
                    l.orient, l.viewport, l.xfov, l.zNear, l.dirty, x0, y0, x1, y1, xfov * 57.2958f);
        return true;
    }
    return false;
}

// Find g_View: the other copies of s.View's fixed fields in the exe's writable
// sections. Fills g_cands; returns how many were found.
int FindGlobalView(uint8_t* sView)
{
    const uint8_t* signature = sView + g_layout.orient;
    const size_t   length    = static_cast<size_t>(g_layout.signatureBytes);

    uint8_t* base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt  = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* section = IMAGE_FIRST_SECTION(nt);

    uint8_t* found[kMaxCandidates] = {};
    int matches = 0;
    for (unsigned i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++section)
    {
        if (!(section->Characteristics & IMAGE_SCN_MEM_WRITE))
            continue;
        uint8_t* start = base + section->VirtualAddress;
        const size_t size = section->Misc.VirtualSize;

        // Only scan committed, readable memory.
        for (uint8_t* p = start; p < start + size;)
        {
            MEMORY_BASIC_INFORMATION info;
            if (!VirtualQuery(p, &info, sizeof(info)))
                break;
            uint8_t* regionEnd = static_cast<uint8_t*>(info.BaseAddress) + info.RegionSize;
            if (regionEnd > start + size)
                regionEnd = start + size;
            const bool readable = info.State == MEM_COMMIT &&
                                  (info.Protect & (PAGE_READWRITE | PAGE_READONLY | PAGE_WRITECOPY |
                                                   PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_READ)) &&
                                  !(info.Protect & PAGE_GUARD);
            if (readable)
            {
                for (uint8_t* q = p; q + length <= regionEnd; q += 4)
                {
                    if (q == signature || std::memcmp(q, signature, length) != 0 || IsRejected(q - g_layout.orient))
                        continue;
                    if (matches < kMaxCandidates)
                        found[matches] = q;
                    ++matches;
                    VR_LOG_DEBUG("Culling: view copy at %p", static_cast<void*>(q));
                }
            }
            p = regionEnd;
        }
    }

    if (matches >= 1 && matches <= kMaxCandidates)
    {
        g_candCount = matches;
        for (int i = 0; i < matches; ++i)
        {
            g_cands[i]      = found[i] - g_layout.orient;
            g_candMisses[i] = 0;
            VR_LOG_INFO("Culling: culling view candidate %d of %d at %p (s.View at %p).", i + 1, matches,
                        static_cast<void*>(found[i]), static_cast<void*>(sView + g_layout.orient));
        }
        return matches;
    }
    if (g_attempts == 1 || g_attempts % 20 == 0)
        VR_LOG_INFO("Culling: %d copies of the camera in the game's data (need 1-%d); still looking.", matches,
                    kMaxCandidates);
    return 0;
}

// Enlarge g_View's field of view and viewport by the same factor.
void Widen(uint8_t* w2v, float filmNear)
{
    float&   xfov = At<float>(w2v, g_layout.xfov);
    const float ps = At<float>(w2v, g_layout.pixelScale);
    int32_t& x0 = At<int32_t>(w2v, g_layout.viewport);
    int32_t& y0 = At<int32_t>(w2v, g_layout.viewport + 4);
    int32_t& x1 = At<int32_t>(w2v, g_layout.viewport + 8);
    int32_t& y1 = At<int32_t>(w2v, g_layout.viewport + 12);

    const int   width  = x1 - x0 + 1;
    const int   height = y1 - y0 + 1;
    const float tx     = std::tan(0.5f * xfov);
    const float ty     = ps * static_cast<float>(height) / static_cast<float>(width) * tx;   // view::UpdateYFOV
    if (width <= 0 || height <= 0 || tx <= 0.0f || ty <= 0.0f)
        return;

    float wantX = g_tangent, wantY = g_tangent;
    if (filmNear > 0.f)
    {
        const float depth = GetConfig().cutsceneDepth;
        wantX = FilmTangent(tx, g_tangent, filmNear, depth, true);
        wantY = FilmTangent(ty, g_tangent, filmNear, depth, false);
        static bool logged = false;
        if (!logged)
            VR_LOG_INFO("SteamVR film: scenery follows the film lens with room for both eyes (%.1f x %.1f degrees).",
                        114.59156f * std::atan(wantX), 114.59156f * std::atan(wantY));
        logged = true;
    }
    const float kx = wantX > tx ? wantX / tx : 1.0f;
    const float ky = wantY > ty ? wantY / ty : 1.0f;
    if (kx < 1.001f && ky < 1.001f)
        return;

    const int newWidth  = static_cast<int>(std::ceil(static_cast<float>(width) * kx));
    const int newHeight = static_cast<int>(std::ceil(static_cast<float>(height) * ky));
    const int newX0 = (x0 + x1 - (newWidth - 1)) / 2;
    const int newY0 = (y0 + y1 - (newHeight - 1)) / 2;

    if (!g_loggedFirst)
    {
        g_loggedFirst = true;
        VR_LOG_INFO("Culling: frustum widened from %.1f x %.1f to %.1f x %.1f deg (viewport %dx%d -> %dx%d, "
                    "same level of detail).",
                    2.0f * std::atan(tx) * 57.2958f, 2.0f * std::atan(ty) * 57.2958f,
                    2.0f * std::atan(tx * newWidth / width) * 57.2958f,
                    2.0f * std::atan(ty * newHeight / height) * 57.2958f, width, height, newWidth, newHeight);
    }

    xfov = 2.0f * std::atan(tx * static_cast<float>(newWidth) / static_cast<float>(width));
    x0 = newX0;
    x1 = newX0 + newWidth - 1;
    y0 = newY0;
    y1 = newY0 + newHeight - 1;
    At<uint32_t>(w2v, g_layout.dirty) = 0xFFFFFFFFu;   // DIRTY_ALL: frustum, planes, matrices rebuilt lazily
    ++g_widened;
}

// Point g_View's frustum where the head looks, from the head: with HandAim the
// game's camera follows the gun, and the culling would follow your arm.
// m_WorldPos (vector3, 16 bytes) sits just before m_WorldOrient; both are
// checked against the camera just set before anything is written.
int  g_orientState = 0;   // 0 = unchecked, 1 = verified, -1 = layout not as expected
unsigned long g_reoriented = 0;
float g_headGapMax = 0.f;   // largest head-to-game-camera distance seen (cm), for the log

void AimAtHead(uint8_t* cand, const D3DMATRIX& view)
{
    if (g_orientState < 0)
        return;
    float* orient = &At<float>(cand, g_layout.orient);
    float* pos    = &At<float>(cand, g_layout.orient - 16);
    if (g_orientState == 0)
    {
        // m_WorldOrient (D3D layout) = transpose of the view rotation; m_WorldPos = camera position.
        bool ok = true;
        for (int i = 0; i < 3 && ok; ++i)
        {
            for (int j = 0; j < 3 && ok; ++j)
                ok = Near(orient[i * 4 + j], view.m[j][i], 1e-3f);
            const float p = -(view.m[3][0] * view.m[i][0] + view.m[3][1] * view.m[i][1] + view.m[3][2] * view.m[i][2]);
            ok = ok && std::fabs(pos[i] - p) < 1.0f;
        }
        g_orientState = ok ? 1 : -1;
        if (ok)
            VR_LOG_INFO("Culling: the frustum turns with the head, from the game camera (camera orientation and position found in the view).");
        else
            VR_LOG_WARN("Culling: camera orientation not where expected; the frustum follows the game camera (widened).");
        if (!ok)
            return;
    }

    float headPos[3], rows[3][3];
    if (!stereo::GetHeadWorld(headPos, rows))
        return;
    // v0.9.81: only the direction follows the head. The frustum's apex stays at
    // the game camera: that is the point the game's zone tracker follows
    // (player::UpdateZoneTrack with GetEyesPosition), and the portal walk starts
    // in that point's zone. With the apex at the head, standing in a doorway
    // could put the head past the door's portal while the zone was still the
    // room behind: the portal into the room you look at was then behind the
    // apex and culled, and the screen went black (BOARDING, the scientist's
    // door). The extra CullMargin covers the few centimetres between them.
    float gap = 0.f;
    for (int i = 0; i < 3; ++i)
    {
        for (int j = 0; j < 3; ++j)
            orient[i * 4 + j] = rows[i][j];
        gap += (headPos[i] - pos[i]) * (headPos[i] - pos[i]);
    }
    gap = std::sqrt(gap);
    if (gap > g_headGapMax) g_headGapMax = gap;
    ++g_reoriented;
}

} // namespace

void SetRequiredTangent(float tangent)
{
    g_tangent = tangent;
}

static void UpdateVisibility(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* matrix)
{
    if (!matrix || g_gaveUp)
        return;

    if (state == D3DTS_VIEW)
    {
        g_lastView = reinterpret_cast<const uint8_t*>(matrix);
        return;
    }
    if (state != D3DTS_PROJECTION)
        return;

    // eng_SetView: PROJECTION = &s.View.m_V2C, two matrices after VIEW = &s.View.m_W2V.
    const uint8_t* proj = reinterpret_cast<const uint8_t*>(matrix);
    if (!g_lastView || proj != g_lastView + 2 * kMatrixBytes)
        return;
    uint8_t* w2v = const_cast<uint8_t*>(g_lastView);
    g_lastView = nullptr;

    // Only while gameplay is shown in the headset, and never for the menu camera.
    if (!stereo::IsActive() || xr::IsMenuMode() || g_tangent <= 0.0f)
        return;
    const D3DMATRIX& view = *reinterpret_cast<const D3DMATRIX*>(w2v);
    if (IsMenuCamera(view) || (view.m[0][0] == 1.0f && view.m[1][1] == 1.0f && view.m[2][2] == 1.0f))
        return;

    if (!g_haveLayout)
    {
        if (!MayScan())
            return;
        if (++g_attempts > kMaxAttempts)
        {
            g_gaveUp = true;
            VR_LOG_WARN("Culling: could not find the game's view layout; the frustum stays at the game's 60 degrees.");
            return;
        }
        if (!FindLayout(w2v, *matrix))
            return;
        g_haveLayout = true;
        g_attempts   = 0;
        g_scannedOnce = false;   // search for g_View right away
    }

    if (g_candCount == 0)
    {
        if (!MayScan())
            return;
        g_sViewW2V = w2v;
        if (++g_attempts > kMaxAttempts)
        {
            g_gaveUp = true;
            VR_LOG_WARN("Culling: could not find the game's culling view (g_View); the frustum stays at 60 degrees.");
            return;
        }
        if (FindGlobalView(w2v) == 0)
            return;
    }

    if (w2v != g_sViewW2V)
        return;   // not eng_SetView's s.View

    // g_View holds the camera just set (RenderGame: g_View = rView0; eng_SetView(g_View)).
    // Other cameras (shadows, effects, scripted views) also go through s.View
    // and simply match no candidate. Candidates are kept for good: they are
    // static game data, and widening one that isn't g_View is harmless.
    bool any = false;
    for (int i = 0; i < g_candCount; ++i)
    {
        uint8_t* cand = g_cands[i];
        if (std::memcmp(cand + g_layout.orient, w2v + g_layout.orient, static_cast<size_t>(g_layout.signatureBytes)) == 0)
        {
            const float filmNear = stereo::CinemaActive() && xr::IsSteamVR() && matrix->m[2][2] > 0.f
                ? -matrix->m[3][2] / matrix->m[2][2] : 0.f;
            Widen(cand, filmNear);
            if (stereo::HeadAimActive() && GetConfig().cullFollowsHead)
                AimAtHead(cand, view);
            any = true;
        }
    }
    const DWORD now = GetTickCount();
    if (any)
    {
        g_lastMatch = now;
        return;
    }
    ++g_skipped;

    // Nothing has matched for a while: look for more copies (added to the list).
    if (now - g_lastMatch > 3000 && g_candCount < kMaxCandidates && MayScan())
    {
        g_lastMatch = now;
        uint8_t* keep[kMaxCandidates];
        const int kept = g_candCount;
        std::memcpy(keep, g_cands, sizeof(keep));
        const int found = FindGlobalView(w2v);   // overwrites g_cands
        int total = kept;
        uint8_t* merged[kMaxCandidates];
        std::memcpy(merged, keep, sizeof(merged));
        for (int i = 0; i < found && total < kMaxCandidates; ++i)
        {
            bool dup = false;
            for (int j = 0; j < total; ++j)
                dup = dup || merged[j] == g_cands[i];
            if (!dup)
                merged[total++] = g_cands[i];
        }
        std::memcpy(g_cands, merged, sizeof(merged));
        g_candCount = total;
    }
}

void OnSetTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* matrix)
{
    __try { UpdateVisibility(state, matrix); }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        g_gaveUp = true;
        VR_LOG_WARN("Culling: could not access the camera safely. Leaving visibility to the game.");
    }
}

void LogStats()
{
    if (g_widened || g_skipped)
        VR_LOG_INFO("Culling: frustum widened %lu times, turned with the head %lu times (from the game camera, at most "
                    "%.0f cm from the head; %lu gameplay camera sets didn't match the culling view)",
                    g_widened, g_reoriented, g_headGapMax, g_skipped);
}

} // namespace vr::cull
