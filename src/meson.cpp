#include "meson.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#ifndef MESON_NO_DRAW
#include <windows.h>
#include <d3d9.h>
#include "gamestate.hpp"
#include "log.hpp"
#include "sight.hpp"
#include "stereo.hpp"
#endif

namespace vr::meson {
namespace {

// The underside of the body near (x, z): lowest point within a slab across
// the body, taken from its belly (lower 40%). Returns the slab's belly centre
// x, lowest y and half-width. false: too few points there.
bool Underside(const float* xyz, size_t count, float z, float& x, float& y, float& halfWidth)
{
    for (float half : {3.f, 6.f}) {
        float ylo = 1e9f, yhi = -1e9f;
        size_t n = 0;
        for (size_t i = 0; i < count; ++i) {
            const float* p = xyz + 3 * i;
            if (std::fabs(p[2] - z) > half) continue;
            ylo = std::min(ylo, p[1]);
            yhi = std::max(yhi, p[1]);
            ++n;
        }
        if (n < 6 || yhi - ylo < .5f) continue;
        const float belly = ylo + .4f * (yhi - ylo);
        float xlo = 1e9f, xhi = -1e9f;
        for (size_t i = 0; i < count; ++i) {
            const float* p = xyz + 3 * i;
            if (std::fabs(p[2] - z) > half || p[1] > belly) continue;
            xlo = std::min(xlo, p[0]);
            xhi = std::max(xhi, p[0]);
        }
        x = .5f * (xlo + xhi);
        halfWidth = .5f * (xhi - xlo);
        // The lowest point near the belly's centre line (not a side fin).
        y = 1e9f;
        const float reach = std::max(2.f, .5f * halfWidth);
        for (size_t i = 0; i < count; ++i) {
            const float* p = xyz + 3 * i;
            if (std::fabs(p[2] - z) > half || std::fabs(p[0] - x) > reach) continue;
            y = std::min(y, p[1]);
        }
        if (y > 1e8f) y = ylo;
        return true;
    }
    return false;
}

void BoneTimes(const float* b, const float p[3], float out[3])
{
    for (int i = 0; i < 3; ++i)
        out[i] = b[4 * i] * p[0] + b[4 * i + 1] * p[1] + b[4 * i + 2] * p[2] + b[4 * i + 3];
}

} // namespace

void GripTop(float out[3])
{
    for (int i = 0; i < 3; ++i) out[i] = kGripCentre[i] + kGripTopAlong * kGripUp[i];
}

void GripTurn(float out[16])
{
    // Lean the grip's up axis forward (+Z): rows left, up, forward, translation.
    const float a = -kExtraRakeDeg * 0.01745329f, s = std::sin(a), c = std::cos(a);
    const float r[3][3] = {{1, 0, 0}, {0, c, -s}, {0, s, c}};
    float top[3];
    GripTop(top);
    std::memset(out, 0, 16 * sizeof(float));
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) out[i * 4 + j] = r[i][j];
    // p' = (p - top) R + top
    for (int j = 0; j < 3; ++j) {
        float moved = 0;
        for (int k = 0; k < 3; ++k) moved += top[k] * r[k][j];
        out[12 + j] = top[j] - moved;
    }
    out[15] = 1;
}

bool Solve(const float* xyz, size_t count, const Settings& settings, Fit& out)
{
    out = {};
    if (!xyz || count < 24) return false;
    float zmin = 1e9f, zmax = -1e9f;
    for (size_t i = 0; i < count; ++i) {
        const float* p = xyz + 3 * i;
        if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) return false;
        zmin = std::min(zmin, p[2]);
        zmax = std::max(zmax, p[2]);
    }
    const float length = zmax - zmin;
    if (length < 20.f || length > 250.f) return false;
    const float along = std::clamp(settings.along, 0.f, 1.f);
    const float zA = zmin + along * length;
    float xA = 0, yA = 0, wA = 0;
    if (!Underside(xyz, count, zA, xA, yA, wA)) return false;
    float top[3];
    GripTop(top);
    // The body's underside under the handle lands kBury below the grip's top.
    out.attach[0] = xA; out.attach[1] = yA; out.attach[2] = zA;
    out.shift[0] = top[0] - xA;
    out.shift[1] = top[1] - kBury - yA;
    out.shift[2] = top[2] - zA;
    for (int k = 0; k < 3; ++k) out.shift[k] += settings.extraShift[k];
    // Support contact: ahead of the handle on the underside, inside the body.
    const float zS = std::min(zA + std::max(settings.supportAhead, 8.f), zmax - 4.f);
    float xS = xA, yS = yA, wS = 3.5f;
    if (!Underside(xyz, count, zS, xS, yS, wS)) { xS = xA; yS = yA; wS = 3.5f; }
    out.support[0] = xS + out.shift[0];
    out.support[1] = yS + out.shift[1];
    out.support[2] = zS + out.shift[2];
    out.supportHalfWidth = std::clamp(wS, 1.5f, 5.f);
    out.length = length;
    out.valid = true;
    return true;
}

void Learner::Reset()
{
    *this = Learner{};
}

bool Learner::Note(uintptr_t item, unsigned frameNo, bool idle, bool body, const float liveCam[12],
                   const float* bind, size_t count, const float gunOffset[3], const Settings& settings)
{
    if (item != weapon) {
        Reset();
        weapon = item;
    }
    bool lockedNow = false;
    if (frameNo != frame) {
        // The previous frame is complete: take it once the idle pose settled.
        if (!locked && sawBody && idleFrames >= 12 && !points.empty()) {
            Fit candidate;
            if (Solve(points.data(), points.size() / 3, settings, candidate)) {
                fit = candidate;
                std::memcpy(restBody, bodyCam, sizeof restBody);
                locked = lockedNow = true;
            }
        }
        idleFrames = idle && sawBody ? idleFrames + 1 : 0;
        frame = frameNo;
        sawBody = false;
        points.clear();
    }
    if (locked || !bind || !liveCam) return lockedNow;
    if (body) {
        sawBody = true;
        std::memcpy(bodyCam, liveCam, sizeof bodyCam);
    }
    for (size_t i = 0; i < count; ++i) {
        float cam[3];
        BoneTimes(liveCam, bind + 3 * i, cam);
        for (int k = 0; k < 3; ++k) points.push_back(cam[k] - gunOffset[k]);
    }
    return lockedNow;
}

// ---- Handle mesh ------------------------------------------------------------

namespace {

// User, Dec 18 (v0.9.88): the handle still read gray, so it is black now,
// with panels darker still and a barely lighter rim. Accents use the
// Meson's blue; the stem that fills the equip gap also has white glow strips.
constexpr unsigned kBlack = 0xFF050506u;
constexpr unsigned kPanel = 0xFF020203u;
constexpr unsigned kRim   = 0xFF0B0C0Eu;
constexpr unsigned kGlow  = 0xFF2E8BFFu;   // Meson blue
constexpr unsigned kWhite = 0xFFD8ECFFu;   // glowing white, faintly blue
constexpr int kSegs = 32;
constexpr float kRound = 5.f;   // superellipse exponent: a squared, machined section
constexpr float kHalfWidth = 1.65f, kHalfDepth = 3.4f;

// Finger rows of the recorded grip, as distances along the grip from kGripCentre.
constexpr float kFingers[4] = {3.7f, .9f, -1.2f, -3.7f};

struct Frame { float x[3], y[3], z[3]; };

Frame GripFrame()
{
    Frame f{};
    f.x[0] = 1.f;                                   // left
    std::memcpy(f.y, kGripUp, sizeof f.y);          // up the grip
    // forward = left x up
    f.z[0] = f.x[1] * f.y[2] - f.x[2] * f.y[1];
    f.z[1] = f.x[2] * f.y[0] - f.x[0] * f.y[2];
    f.z[2] = f.x[0] * f.y[1] - f.x[1] * f.y[0];
    return f;
}

float Sgn(float v) { return v < 0.f ? -1.f : 1.f; }

struct Ring { float s, a, b; bool grooves; };

// Profile point (local x across, z front/back) and its outward normal.
void Profile(const Ring& r, int k, float& x, float& z, float& nx, float& nz)
{
    const float t = 2.f * 3.14159265f * k / kSegs;
    const float c = std::cos(t), s = std::sin(t);
    const float e = 2.f / kRound;
    x = r.a * Sgn(c) * std::pow(std::fabs(c), e);
    z = r.b * Sgn(s) * std::pow(std::fabs(s), e);
    if (r.grooves && s > 0.f) {
        // Shallow finger grooves on the front, where the recorded fingers rest.
        float groove = 0.f;
        for (float f : kFingers) groove += std::exp(-((r.s - f) * (r.s - f)) / .55f);
        z -= .32f * groove * s * s;
    }
    nx = Sgn(c) * std::pow(std::fabs(x / r.a), kRound - 1.f) / r.a;
    nz = Sgn(s) * std::pow(std::fabs(z / r.b) + 1e-6f, kRound - 1.f) / r.b;
    const float n = std::sqrt(nx * nx + nz * nz);
    if (n > 1e-6f) { nx /= n; nz /= n; } else { nx = c; nz = s; }
}

void Point(const Frame& f, float s, float x, float z, float out[3])
{
    for (int i = 0; i < 3; ++i) out[i] = kGripCentre[i] + s * f.y[i] + x * f.x[i] + z * f.z[i];
}

void Dir(const Frame& f, float x, float y, float z, float out[3])
{
    for (int i = 0; i < 3; ++i) out[i] = x * f.x[i] + y * f.y[i] + z * f.z[i];
}

void Push(std::vector<Vertex>& v, const float p[3], const float n[3], unsigned color, bool glow)
{
    Vertex out{};
    std::memcpy(out.p, p, sizeof out.p);
    std::memcpy(out.n, n, sizeof out.n);
    out.color = color;
    out.glow = glow;
    v.push_back(out);
}

void Quad(std::vector<Vertex>& v, const float* p[4], const float* n[4], unsigned color, bool glow)
{
    const int order[6] = {0, 1, 2, 0, 2, 3};
    for (int i : order) Push(v, p[i], n[i], color, glow);
}

void Loft(std::vector<Vertex>& v, const Frame& f, const Ring* rings, int count)
{
    for (int r = 0; r + 1 < count; ++r)
        for (int k = 0; k < kSegs; ++k) {
            float p[4][3], n[4][3];
            const int at[4][2] = {{r, k}, {r, k + 1}, {r + 1, k + 1}, {r + 1, k}};
            for (int c = 0; c < 4; ++c) {
                const Ring& ring = rings[at[c][0]];
                float x, z, nx, nz;
                Profile(ring, at[c][1] % kSegs, x, z, nx, nz);
                Point(f, ring.s, x, z, p[c]);
                // Lean the normal with the ring's change in size (flares, caps).
                const Ring& other = rings[at[c][0] == r ? r + 1 : r];
                const float ds = other.s - ring.s;
                const float dr = .5f * ((other.a - ring.a) + (other.b - ring.b));
                const float lean = std::fabs(ds) > 1e-4f ? -dr / ds : 0.f;
                Dir(f, nx, lean, nz, n[c]);
                const float len = std::sqrt(n[c][0] * n[c][0] + n[c][1] * n[c][1] + n[c][2] * n[c][2]);
                for (float& value : n[c]) value /= len;
            }
            const float* pp[4] = {p[0], p[1], p[2], p[3]};
            const float* nn[4] = {n[0], n[1], n[2], n[3]};
            Quad(v, pp, nn, kBlack, false);
        }
}

void Cap(std::vector<Vertex>& v, const Frame& f, const Ring& ring, bool up)
{
    float centre[3], normal[3];
    Point(f, ring.s, 0, 0, centre);
    Dir(f, 0, up ? 1.f : -1.f, 0, normal);
    for (int k = 0; k < kSegs; ++k) {
        float a[3], b[3], x, z, nx, nz;
        Profile(ring, k, x, z, nx, nz);
        Point(f, ring.s, x, z, a);
        Profile(ring, (k + 1) % kSegs, x, z, nx, nz);
        Point(f, ring.s, x, z, b);
        Push(v, centre, normal, kBlack, false);
        Push(v, up ? b : a, normal, kBlack, false);
        Push(v, up ? a : b, normal, kBlack, false);
    }
}

// A glowing band hugging a ring, slightly proud of the surface.
void Band(std::vector<Vertex>& v, const Frame& f, Ring ring, float width, unsigned color = kGlow)
{
    ring.a += .06f; ring.b += .06f; ring.grooves = false;
    Ring next = ring;
    next.s += width;
    for (int k = 0; k < kSegs; ++k) {
        float p[4][3], n[4][3];
        for (int c = 0; c < 4; ++c) {
            const Ring& r = c < 2 ? ring : next;
            const int seg = (c == 1 || c == 2) ? (k + 1) % kSegs : k;
            float x, z, nx, nz;
            Profile(r, seg, x, z, nx, nz);
            Point(f, r.s, x, z, p[c]);
            Dir(f, nx, 0, nz, n[c]);
        }
        const float* pp[4] = {p[0], p[1], p[2], p[3]};
        const float* nn[4] = {n[0], n[1], n[2], n[3]};
        Quad(v, pp, nn, color, true);
    }
}

// BBG-style detailing in black: a dim spine down the back, recessed side
// panels with a raised rim and three ribs per side (no chevrons, user Dec 18).
void Accents(std::vector<Vertex>& v, const Frame& f)
{
    const float halfWidth = .22f, back = -kHalfDepth - .12f;
    float normal[3];
    Dir(f, 0, 0, -1.f, normal);
    for (float s = -5.4f; s < 4.2f; s += .5f) {
        const float s2 = std::min(s + .5f, 4.2f);
        float p[4][3];
        Point(f, s, -halfWidth, back, p[0]);
        Point(f, s, halfWidth, back, p[1]);
        Point(f, s2, halfWidth, back, p[2]);
        Point(f, s2, -halfWidth, back, p[3]);
        const float* pp[4] = {p[0], p[1], p[2], p[3]};
        const float* nn[4] = {normal, normal, normal, normal};
        Quad(v, pp, nn, kGlow, true);
    }
    for (float side : {1.f, -1.f}) {
        float n[3];
        Dir(f, side, 0, 0, n);
        const float* nn[4] = {n, n, n, n};
        // Rim, then the darker panel inside it (both just proud of the flat side).
        const float rim[2][4] = {{-4.9f, 3.7f, -2.5f, 2.1f}, {-4.6f, 3.4f, -2.2f, 1.8f}};
        for (int layer = 0; layer < 2; ++layer) {
            const float x = side * (kHalfWidth + .03f + .02f * layer);
            const float* r = rim[layer];
            float p[4][3];
            Point(f, r[0], x, r[2], p[0]);
            Point(f, r[1], x, r[2], p[1]);
            Point(f, r[1], x, r[3], p[2]);
            Point(f, r[0], x, r[3], p[3]);
            const float* pp[4] = {p[0], p[1], p[2], p[3]};
            Quad(v, pp, nn, layer ? kPanel : kRim, false);
        }
        // Three horizontal ribs across each panel, like the BBG's machined plates.
        for (float s : {-2.8f, -.6f, 1.6f}) {
            const float x = side * (kHalfWidth + .09f);
            float p[4][3];
            Point(f, s, x, -1.9f, p[0]);
            Point(f, s + .28f, x, -1.9f, p[1]);
            Point(f, s + .28f, x, 1.5f, p[2]);
            Point(f, s, x, 1.5f, p[3]);
            const float* pp[4] = {p[0], p[1], p[2], p[3]};
            Quad(v, pp, nn, kRim, false);
        }
    }
}

// The stem above the grip (user, Dec 18): during the equip animation the gun
// settles from above and left a small gap over the handle. The stem fills it,
// with blue bands and a white strip front and back like the top of the gun.
// Once the gun is seated the stem is inside it and the depth test hides it.
void Stem(std::vector<Vertex>& v, const Frame& f, float a, float b)
{
    for (float s : {kGripTopAlong + 1.3f, kGripTopAlong + 3.1f, kGripTopAlong + 4.9f})
        Band(v, f, {s, a, b, false}, .22f);
    for (float side : {1.f, -1.f}) {
        float n[3];
        Dir(f, 0, 0, side, n);
        const float* nn[4] = {n, n, n, n};
        const float z = side * (b + .05f);
        float p[4][3];
        Point(f, kGripTopAlong + .4f, -.25f, z, p[0]);
        Point(f, kGripTopAlong + .4f, .25f, z, p[1]);
        Point(f, kStemTopAlong - .4f, .25f, z, p[2]);
        Point(f, kStemTopAlong - .4f, -.25f, z, p[3]);
        const float* pp[4] = {p[0], p[1], p[2], p[3]};
        Quad(v, pp, nn, kWhite, true);
    }
}

std::vector<Vertex> BuildHandle()
{
    const Frame f = GripFrame();
    const float a = kHalfWidth, b = kHalfDepth;
    std::vector<Ring> rings = {
        {kGripBottomAlong, a - .2f, b - .35f, false},
        {-7.25f, a + .35f, b + .45f, false},     // pommel flare
        {-6.6f, a + .3f, b + .4f, false},
        {-6.1f, a + .02f, b + .03f, false},
    };
    for (float s = -5.5f; s <= 4.51f; s += .5f) {
        // A slight swell through the palm, wider near the middle finger.
        const float swell = .07f * std::exp(-((s - .5f) * (s - .5f)) / 8.f);
        rings.push_back({s, a + swell, b + 2.f * swell, true});
    }
    rings.push_back({4.95f, a + .08f, b + .08f, false});
    rings.push_back({5.5f, a + .33f, b + .45f, false});          // collar flare
    rings.push_back({kGripTopAlong, a + .38f, b + .55f, false}); // visible top edge
    // The stem: narrower than the grip, rising into the gun.
    const float sa = .62f * a, sb = .55f * b;
    rings.push_back({kGripTopAlong + .05f, sa, sb, false});
    rings.push_back({kStemTopAlong, sa, sb, false});
    std::vector<Vertex> v;
    v.reserve(7000);
    Loft(v, f, rings.data(), static_cast<int>(rings.size()));
    Cap(v, f, rings.front(), false);
    Cap(v, f, rings.back(), true);
    Band(v, f, {-6.95f, a + .35f, b + .43f, false}, .18f);
    Band(v, f, {5.2f, a + .2f, b + .25f, false}, .16f);
    Accents(v, f);
    Stem(v, f, sa, sb);
    return v;
}
} // namespace

const std::vector<Vertex>& HandleMesh()
{
    static const std::vector<Vertex> mesh = BuildHandle();
    return mesh;
}

#ifndef MESON_NO_DRAW
void Draw(IDirect3DDevice9* device)
{
    D3DMATRIX hand;
    if (!device || !stereo::MesonHandleFrame(&hand)) return;
    D3DMATRIX view, proj, worldFromLocal;
    float head[3], rows[3][3];
    if (!stereo::GetEyeFrame(&view, &proj, &worldFromLocal) || !stereo::GetHeadWorld(head, rows)) return;
    // grip turn -> controller -> local -> world, row-vector form
    float turn[16];
    GripTurn(turn);
    D3DMATRIX turned{}, world{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            float sum = 0;
            for (int k = 0; k < 4; ++k) sum += turn[i * 4 + k] * hand.m[k][j];
            turned.m[i][j] = sum;
        }
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            float sum = 0;
            for (int k = 0; k < 4; ++k) sum += turned.m[i][k] * worldFromLocal.m[k][j];
            world.m[i][j] = sum;
        }
    const auto& mesh = HandleMesh();
    static std::vector<sight::ShadedVertex> out;
    out.resize(mesh.size());
    float light[3] = {.30f, .90f, .31f};
    const float ll = std::sqrt(light[0] * light[0] + light[1] * light[1] + light[2] * light[2]);
    for (float& value : light) value /= ll;
    // The dim accent breathes slowly between 80% and 100%.
    const float pulse = .9f + .1f * std::sin(static_cast<float>(GetTickCount64() % 100000) * .0025f);
    for (size_t i = 0; i < mesh.size(); ++i) {
        const Vertex& m = mesh[i];
        float p[3], n[3];
        for (int j = 0; j < 3; ++j) {
            p[j] = m.p[0] * world.m[0][j] + m.p[1] * world.m[1][j] + m.p[2] * world.m[2][j] + world.m[3][j];
            n[j] = m.n[0] * world.m[0][j] + m.n[1] * world.m[1][j] + m.n[2] * world.m[2][j];
        }
        std::memcpy(out[i].p, p, sizeof p);
        auto channel = [](unsigned c, int shift) { return static_cast<float>((c >> shift) & 0xFF); };
        float rgb[3];
        if (m.glow) {
            for (int c = 0; c < 3; ++c) rgb[c] = channel(m.color, 16 - 8 * c) * pulse;
        } else {
            float toEye[3], halfway[3];
            for (int j = 0; j < 3; ++j) toEye[j] = head[j] - p[j];
            const float el = std::sqrt(toEye[0] * toEye[0] + toEye[1] * toEye[1] + toEye[2] * toEye[2]) + 1e-6f;
            for (int j = 0; j < 3; ++j) halfway[j] = light[j] + toEye[j] / el;
            const float hl = std::sqrt(halfway[0] * halfway[0] + halfway[1] * halfway[1] + halfway[2] * halfway[2]) + 1e-6f;
            const float diffuse = std::max(0.f, n[0] * light[0] + n[1] * light[1] + n[2] * light[2]);
            const float facing = std::max(0.f, (n[0] * halfway[0] + n[1] * halfway[1] + n[2] * halfway[2]) / hl);
            const float sheen = .09f * std::pow(facing, 48.f);   // black, only a faint satin glint
            const float shade = .3f + .7f * diffuse;
            const float tint[3] = {.86f, .95f, 1.f};              // cool alien metal
            for (int c = 0; c < 3; ++c)
                rgb[c] = channel(m.color, 16 - 8 * c) * shade + 255.f * sheen * tint[c];
        }
        unsigned color = 0xFF000000u;
        for (int c = 0; c < 3; ++c)
            color |= static_cast<unsigned>(std::clamp(rgb[c], 0.f, 255.f)) << (16 - 8 * c);
        out[i].color = color;
    }
    sight::DrawShaded(device, out.data(), static_cast<int>(out.size()));
    static bool logged = false;
    if (!logged) VR_LOG_INFO("Meson: drew the alien handle (%u triangles) in the right glove.",
                             static_cast<unsigned>(mesh.size() / 3));
    logged = true;
}
#endif
} // namespace vr::meson
