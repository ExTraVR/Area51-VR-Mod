#include "body.hpp"
#include "hazmat.hpp"

#include "config.hpp"
#include "gamestate.hpp"
#include "log.hpp"
#include "mesh_copy.hpp"
#include "physics.hpp"
#include "stereo.hpp"
#include "xr_session.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <utility>
#include <vector>

namespace vr::body {
namespace {

constexpr int   kSlots      = 21;
constexpr UINT  kStride     = 48;      // skin_geom::vertex_pc: pos, bone, normal, bone, uv, weights
constexpr int   kMaxPending = 96;
constexpr float kPi         = 3.14159265f;
constexpr float kDeg        = 0.01745329f;

// ---- small math (column-vector form: p' = a p + t) --------------------------
struct Xf
{
    float a[3][3];
    float t[3];
};

Xf Identity()
{
    Xf x{};
    for (int i = 0; i < 3; ++i)
        x.a[i][i] = 1.0f;
    return x;
}

void Apply(const Xf& x, const float p[3], float o[3])
{
    for (int i = 0; i < 3; ++i)
        o[i] = x.a[i][0] * p[0] + x.a[i][1] * p[1] + x.a[i][2] * p[2] + x.t[i];
}

void ApplyDir(const float a[3][3], const float p[3], float o[3])
{
    for (int i = 0; i < 3; ++i)
        o[i] = a[i][0] * p[0] + a[i][1] * p[1] + a[i][2] * p[2];
}

void MulA(const float x[3][3], const float y[3][3], float o[3][3])
{
    float r[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            r[i][j] = x[i][0] * y[0][j] + x[i][1] * y[1][j] + x[i][2] * y[2][j];
    std::memcpy(o, r, sizeof(r));
}

Xf Compose(const Xf& x, const Xf& y)   // x after y
{
    Xf r;
    MulA(x.a, y.a, r.a);
    ApplyDir(x.a, y.t, r.t);
    for (int i = 0; i < 3; ++i)
        r.t[i] += x.t[i];
    return r;
}

float Dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
float Len(const float a[3]) { return std::sqrt(Dot(a, a)); }
bool  Norm(float a[3])
{
    const float n = Len(a);
    if (n < 1e-6f)
        return false;
    a[0] /= n; a[1] /= n; a[2] /= n;
    return true;
}
void Cross(const float a[3], const float b[3], float o[3])
{
    const float r[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
    std::memcpy(o, r, sizeof(r));
}

// Rotation by `angle` about unit `axis` (Rodrigues).
void AxisAngle(const float axis[3], float angle, float r[3][3])
{
    const float c = std::cos(angle), s = std::sin(angle), k = 1.0f - c;
    const float x = axis[0], y = axis[1], z = axis[2];
    r[0][0] = c + x * x * k;     r[0][1] = x * y * k - z * s; r[0][2] = x * z * k + y * s;
    r[1][0] = y * x * k + z * s; r[1][1] = c + y * y * k;     r[1][2] = y * z * k - x * s;
    r[2][0] = z * x * k - y * s; r[2][1] = z * y * k + x * s; r[2][2] = c + z * z * k;
}

// Shortest rotation taking unit a onto unit b.
void Arc(const float a[3], const float b[3], float r[3][3])
{
    const float c = Dot(a, b);
    if (c < -0.9999f)
    {
        float axis[3];
        const float other[3] = { std::fabs(a[0]) < 0.9f ? 1.0f : 0.0f, std::fabs(a[0]) < 0.9f ? 0.0f : 1.0f, 0.0f };
        Cross(a, other, axis);
        Norm(axis);
        AxisAngle(axis, kPi, r);
        return;
    }
    float v[3];
    Cross(a, b, v);
    const float k[3][3] = { { 0.0f, -v[2], v[1] }, { v[2], 0.0f, -v[0] }, { -v[1], v[0], 0.0f } };
    const float s = 1.0f / (1.0f + c);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
        {
            float kk = 0.0f;
            for (int m = 0; m < 3; ++m)
                kk += k[i][m] * k[m][j];
            r[i][j] = (i == j ? 1.0f : 0.0f) + k[i][j] + kk * s;
        }
}

// Rotation about a pivot.
Xf RotateAbout(const float pivot[3], const float r[3][3])
{
    Xf x;
    std::memcpy(x.a, r, sizeof(x.a));
    float rp[3];
    ApplyDir(r, pivot, rp);
    for (int i = 0; i < 3; ++i)
        x.t[i] = pivot[i] - rp[i];
    return x;
}

// ---- captured model ------------------------------------------------------
enum Role { kTorso, kHead, kUpper, kFore, kHand, kThigh, kShin, kFoot, kRoles };
const char* const kRoleNames[kRoles] = { "torso", "head", "upper arm", "forearm", "hand", "thigh", "shin", "foot" };

struct Bone
{
    float  m[12];        // matrix in the capture frame (identifies the bone across sections)
    double c[3] = {};    // bind-space centroid (weighted sum, then mean)
    double w    = 0.0;
    Role   role = kTorso;
    int    side = 0;     // 0: bind +X, 1: bind -X
};

struct Section
{
    IDirect3DVertexBuffer9*      vb   = nullptr;
    IDirect3DIndexBuffer9*       ib   = nullptr;
    UINT                         vertices = 0, primitives = 0;
    IDirect3DBaseTexture9*       tex[4] = {};
    IDirect3DVertexDeclaration9* decl = nullptr;
    IDirect3DVertexShader9*      vs   = nullptr;
    IDirect3DPixelShader9*       ps   = nullptr;
    int                          bone[kSlots];   // global bone per slot (-1: unused)
    std::vector<BYTE>            cpu;            // vertices while the model is built (rewritten, then uploaded)
    bool                         registers = false;
};

struct Model
{
    bool   ready = false;
    std::vector<Section> sections;
    std::vector<Bone>    bones;
    float  minY = 0.0f, height = 0.0f, fs = 1.0f;   // fs: bind forward is +Z (1) or -Z (-1)
    // Joints (bind space) per side
    bool   arm[2] = {}, leg[2] = {};
    float  shoulder[2][3] = {}, elbow[2][3] = {}, wrist[2][3] = {};
    float  hip[2][3] = {}, knee[2][3] = {}, ankle[2][3] = {};
    float  neck[3] = {};
    int    roleCount[kRoles] = {};
    float  elbowRadius[2] = {}, wristRadius[2] = {};   // sleeve thickness there (bind cm)
    int    canonical[2][3] = { { -1, -1, -1 }, { -1, -1, -1 } };   // per side: upper, forearm, hand bone
    unsigned rigidVertices = 0, headVertices = 0;
};
Model g_model;

// ---- capture -------------------------------------------------------------
struct Pending
{
    SkinDraw d;
    IDirect3DBaseTexture9*       tex[4];
    IDirect3DVertexDeclaration9* decl;
    IDirect3DVertexShader9*      vs;
    IDirect3DPixelShader9*       ps;
    float anchor[3];
    bool  anchorValid;
};
std::vector<Pending> g_pending;
unsigned g_pendingFrame = 0;
unsigned long g_attempts = 0, g_rejected = 0;
unsigned g_lastDrawFrame = 0, g_drawnFrame = 0;
unsigned long g_bodyDraws = 0, g_drawFailures = 0;
bool g_loggedReject = false;
unsigned g_nextAttemptFrame = 0;

bool MatrixSame(const float* a, const float* b)
{
    for (int i = 0; i < 12; ++i)
        if (std::fabs(a[i] - b[i]) > 0.01f)
            return false;
    return true;
}

int DecodeSlot(float value, bool registers)
{
    const int b = static_cast<int>(std::lround(value));
    if (std::fabs(value - static_cast<float>(b)) > 0.01f)
        return -1;
    const int s = registers ? b / 3 : b;
    return s >= 0 && s < kSlots ? s : -1;
}

void ReleaseModel()
{
    for (Section& s : g_model.sections)
    {
        if (s.vb) s.vb->Release();
        if (s.ib) s.ib->Release();
        for (auto* t : s.tex)
            if (t) t->Release();
        if (s.decl) s.decl->Release();
        if (s.vs) s.vs->Release();
        if (s.ps) s.ps->Release();
    }
    g_model = Model{};
}

struct EdgeSum
{
    double p[3] = {};
    double n    = 0.0;
};

void Reject(const char* why, float a = 0.0f, float b = 0.0f)
{
    ++g_rejected;
    if (g_rejected <= 12 || !g_loggedReject)
    {
        g_loggedReject = true;
        VR_LOG_INFO("Body: nearest character not used: %s (%.1f, %.1f).", why, a, b);
    }
}

// Joint between two bone groups: mean of the vertices blended between them.
bool JointBetween(const std::map<std::pair<int, int>, EdgeSum>& edges, const std::vector<int>& a,
                  const std::vector<int>& b, float out[3])
{
    double p[3] = {}, n = 0.0;
    for (const auto& e : edges)
    {
        const int x = e.first.first, y = e.first.second;
        const bool ab = (std::find(a.begin(), a.end(), x) != a.end() && std::find(b.begin(), b.end(), y) != b.end()) ||
                        (std::find(a.begin(), a.end(), y) != a.end() && std::find(b.begin(), b.end(), x) != b.end());
        if (!ab)
            continue;
        for (int c = 0; c < 3; ++c)
            p[c] += e.second.p[c];
        n += e.second.n;
    }
    if (n < 1.0)
        return false;
    for (int c = 0; c < 3; ++c)
        out[c] = static_cast<float>(p[c] / n);
    return true;
}

void GroupCentroid(const Model& m, const std::vector<int>& group, float out[3])
{
    double p[3] = {}, w = 0.0;
    for (int b : group)
    {
        for (int c = 0; c < 3; ++c)
            p[c] += m.bones[b].c[c] * m.bones[b].w;
        w += m.bones[b].w;
    }
    for (int c = 0; c < 3; ++c)
        out[c] = w > 0.0 ? static_cast<float>(p[c] / w) : 0.0f;
}

// Each arm becomes three solid pieces: every arm vertex follows one bone only
// (upper arm, forearm or hand, split at the elbow and wrist), so nothing
// stretches or slides between them; the joints are covered by black spheres.
// Everything above the shoulders (the head) is folded into the neck.
void MakeArmsRigid(Model& m)
{
    const bool keepHead = GetConfig().bodyShowHead;
    float neckCut = m.minY + 0.86f * m.height;
    if (m.arm[0] || m.arm[1])
        neckCut = (std::max)(m.arm[0] ? m.shoulder[0][1] : -1e9f, m.arm[1] ? m.shoulder[1][1] : -1e9f) + 0.03f * m.height;

    float upperDir[2][3] = {}, foreDir[2][3] = {}, elbowN[2][3] = {};
    bool rigid[2] = {};
    for (int side = 0; side < 2; ++side)
    {
        if (!m.arm[side])
            continue;
        for (int b = 0; b < static_cast<int>(m.bones.size()); ++b)
            if (m.bones[b].side == side)
            {
                const int k = m.bones[b].role == kUpper ? 0 : m.bones[b].role == kFore ? 1 : m.bones[b].role == kHand ? 2 : -1;
                if (k >= 0 && m.canonical[side][k] < 0)
                    m.canonical[side][k] = b;
            }
        for (int c = 0; c < 3; ++c)
        {
            upperDir[side][c] = m.elbow[side][c] - m.shoulder[side][c];
            foreDir[side][c]  = m.wrist[side][c] - m.elbow[side][c];
        }
        if (!Norm(upperDir[side]) || !Norm(foreDir[side]))
            continue;
        for (int c = 0; c < 3; ++c)
            elbowN[side][c] = upperDir[side][c] + foreDir[side][c];
        rigid[side] = Norm(elbowN[side]) && m.canonical[side][0] >= 0 && m.canonical[side][1] >= 0;
    }

    double elbowSum[2] = {}, wristSum[2] = {};
    int    elbowN_[2] = {}, wristN_[2] = {};
    for (Section& sec : m.sections)
    {
        const UINT count = static_cast<UINT>(sec.cpu.size() / kStride);
        for (UINT v = 0; v < count; ++v)
        {
            float* f = reinterpret_cast<float*>(sec.cpu.data() + v * kStride);
            const int s1 = DecodeSlot(f[3], sec.registers);
            const int s2 = f[11] > 0.01f ? DecodeSlot(f[7], sec.registers) : -1;
            const int b1 = s1 >= 0 ? sec.bone[s1] : -1, b2 = s2 >= 0 ? sec.bone[s2] : -1;
            if (b1 < 0)
                continue;

            // Head: folded into the neck.
            if (!keepHead && f[1] > neckCut)
            {
                const bool armBone = m.bones[b1].role == kUpper || m.bones[b1].role == kFore || m.bones[b1].role == kHand;
                if (!armBone)
                {
                    f[0] = m.neck[0];
                    f[1] = neckCut;
                    f[2] = m.neck[2];
                    ++m.headVertices;
                    continue;
                }
            }

            // Arms: every bone weighted on the vertex must be an arm bone of one side.
            auto isArm = [&](int b) {
                return b >= 0 && (m.bones[b].role == kUpper || m.bones[b].role == kFore || m.bones[b].role == kHand);
            };
            if (!isArm(b1) || (b2 >= 0 && f[11] > 0.01f && (!isArm(b2) || m.bones[b2].side != m.bones[b1].side)))
                continue;
            const int side = m.bones[b1].side;
            if (!rigid[side] || !GetConfig().bodyRigidArms)
                continue;   // BodyRigidArms=0: the model's own skinning (the NPC suit's arms as the game made them)
            const float p[3] = { f[0], f[1], f[2] };
            const float pe[3] = { p[0] - m.elbow[side][0], p[1] - m.elbow[side][1], p[2] - m.elbow[side][2] };
            const float pw[3] = { p[0] - m.wrist[side][0], p[1] - m.wrist[side][1], p[2] - m.wrist[side][2] };
            const float de = Dot(pe, elbowN[side]), dw = Dot(pw, foreDir[side]);
            int piece = de < 0.0f ? 0 : dw > 0.0f ? 2 : 1;
            if (piece == 2 && m.canonical[side][2] < 0)
                piece = 1;
            // Sleeve thickness at the joints (for the black joint spheres).
            if (std::fabs(de) < 4.0f)
            {
                elbowSum[side] += Len(pe);
                ++elbowN_[side];
            }
            if (std::fabs(dw) < 3.0f && piece == 1)
            {
                wristSum[side] += Len(pw);
                ++wristN_[side];
            }

            const int target = m.canonical[side][piece];
            int slot = -1;
            for (int k = 0; k < kSlots && slot < 0; ++k)
                if (sec.bone[k] == target)
                    slot = k;
            for (int k = 0; k < kSlots && slot < 0; ++k)
                if (sec.bone[k] < 0)
                {
                    sec.bone[k] = target;   // the section had no slot for this bone: give it one
                    slot = k;
                }
            if (slot < 0)
                continue;
            const float code = static_cast<float>(sec.registers ? slot * 3 : slot);
            f[3] = code;
            f[7] = code;
            f[10] = 1.0f;
            f[11] = 0.0f;
            ++m.rigidVertices;
        }
    }
    for (int side = 0; side < 2; ++side)
    {
        auto clampR = [](double r) { return static_cast<float>(r < 2.5 ? 2.5 : r > 9.0 ? 9.0 : r); };
        m.elbowRadius[side] = clampR(elbowN_[side] ? 0.95 * elbowSum[side] / elbowN_[side] : 5.0);
        m.wristRadius[side] = clampR(wristN_[side] ? 0.95 * wristSum[side] / wristN_[side] : 4.0);
    }
}

bool BuildModel(IDirect3DDevice9* device, std::vector<Pending*>& parts)
{
    Model m;
    std::map<std::pair<int, int>, EdgeSum> edges;
    double minY = 1e9, maxY = -1e9;
    UINT totalVertices = 0;

    for (Pending* p : parts)
    {
        const SkinDraw& d = p->d;
        const BYTE* verts = mesh_copy::Vertices(d.vb, d.vbOffset + (d.baseVertex + d.minIndex) * kStride,
                                                d.numVertices * kStride);
        D3DINDEXBUFFER_DESC ibDesc{};
        if (!verts || FAILED(d.ib->GetDesc(&ibDesc)))
            continue;
        const UINT indexSize = ibDesc.Format == D3DFMT_INDEX32 ? 4 : 2;
        const UINT indexCount = d.primitiveCount * 3;
        const BYTE* idx = mesh_copy::Indices(d.ib, d.startIndex * indexSize, indexCount * indexSize);
        if (!idx || d.numVertices > 65535)
            continue;

        Section s;
        for (int k = 0; k < kSlots; ++k)
            s.bone[k] = -1;
        // Global bones: the same matrix in two sections is the same bone.
        for (int k = 0; k < kSlots; ++k)
        {
            if (!(d.mask & (1u << k)) || !d.has[k])
                continue;
            int found = -1;
            for (size_t b = 0; b < m.bones.size() && found < 0; ++b)
                if (MatrixSame(m.bones[b].m, d.raw[k]))
                    found = static_cast<int>(b);
            if (found < 0)
            {
                Bone bone;
                std::memcpy(bone.m, d.raw[k], sizeof(bone.m));
                m.bones.push_back(bone);
                found = static_cast<int>(m.bones.size()) - 1;
            }
            s.bone[k] = found;
            for (int c = 0; c < 3; ++c)
                m.bones[found].c[c] += static_cast<double>(d.centroid[k][c]) * d.weight[k];
            m.bones[found].w += d.weight[k];
        }

        // Rebased 16-bit indices
        std::vector<WORD> indices(indexCount);
        bool ok = true;
        for (UINT i = 0; i < indexCount && ok; ++i)
        {
            const UINT v = indexSize == 4 ? reinterpret_cast<const UINT*>(idx)[i] : reinterpret_cast<const WORD*>(idx)[i];
            ok = v >= d.minIndex && v < d.minIndex + d.numVertices;
            if (ok)
                indices[i] = static_cast<WORD>(v - d.minIndex);
        }
        if (!ok)
            continue;

        // Height, joints
        for (UINT v = 0; v < d.numVertices; ++v)
        {
            const float* f = reinterpret_cast<const float*>(verts + v * kStride);
            minY = (std::min)(minY, static_cast<double>(f[1]));
            maxY = (std::max)(maxY, static_cast<double>(f[1]));
            const int s1 = DecodeSlot(f[3], d.registers), s2 = f[11] > 0.0f ? DecodeSlot(f[7], d.registers) : -1;
            if (s1 < 0 || s2 < 0 || f[10] < 0.2f || f[11] < 0.2f)
                continue;
            const int b1 = s.bone[s1], b2 = s.bone[s2];
            if (b1 < 0 || b2 < 0 || b1 == b2)
                continue;
            EdgeSum& e = edges[{ (std::min)(b1, b2), (std::max)(b1, b2) }];
            for (int c = 0; c < 3; ++c)
                e.p[c] += f[c];
            e.n += 1.0;
        }

        if (FAILED(device->CreateVertexBuffer(d.numVertices * kStride, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &s.vb, nullptr)) ||
            FAILED(device->CreateIndexBuffer(indexCount * 2, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &s.ib, nullptr)))
        {
            if (s.vb) s.vb->Release();
            continue;
        }
        s.cpu.assign(verts, verts + d.numVertices * kStride);   // uploaded once the arms are made rigid
        s.registers = d.registers;
        void* dst = nullptr;
        if (SUCCEEDED(s.ib->Lock(0, 0, &dst, 0)))
        {
            std::memcpy(dst, indices.data(), indexCount * 2);
            s.ib->Unlock();
        }
        s.vertices   = d.numVertices;
        s.primitives = d.primitiveCount;
        for (int t = 0; t < 4; ++t)
            if ((s.tex[t] = p->tex[t]) != nullptr)
                s.tex[t]->AddRef();
        if ((s.decl = p->decl) != nullptr) s.decl->AddRef();
        if ((s.vs = p->vs) != nullptr) s.vs->AddRef();
        if ((s.ps = p->ps) != nullptr) s.ps->AddRef();
        m.sections.push_back(s);
        totalVertices += d.numVertices;
    }

    auto fail = [&](const char* why, float a, float b) {
        Reject(why, a, b);
        g_model = std::move(m);
        ReleaseModel();
        return false;
    };
    const float H = static_cast<float>(maxY - minY);
    if (m.sections.empty() || m.bones.size() < 8)
        return fail("too few parts / bones", static_cast<float>(m.sections.size()), static_cast<float>(m.bones.size()));
    if (H < 140.0f || H > 240.0f || totalVertices < 500)
        return fail("not human-sized (height cm, vertices)", H, static_cast<float>(totalVertices));
    m.minY   = static_cast<float>(minY);
    m.height = H;

    // Classify the bones from where they sit in the bind pose.
    for (Bone& b : m.bones)
    {
        if (b.w > 0.0)
            for (int c = 0; c < 3; ++c)
                b.c[c] /= b.w;
        const float y  = (static_cast<float>(b.c[1]) - m.minY) / H;
        const float ax = std::fabs(static_cast<float>(b.c[0])) / H;
        b.side = b.c[0] >= 0.0 ? 0 : 1;
        if (y > 0.86f && ax < 0.10f)
            b.role = kHead;
        else if (y < 0.47f && ax < 0.12f)
            b.role = y > 0.27f ? kThigh : y > 0.06f ? kShin : kFoot;
        else if (ax > 0.12f)
            b.role = kUpper;   // an arm bone: refined below
        else
            b.role = kTorso;
    }
    std::vector<int> torso, head;
    for (int i = 0; i < static_cast<int>(m.bones.size()); ++i)
        if (m.bones[i].role == kTorso)
            torso.push_back(i);
        else if (m.bones[i].role == kHead)
            head.push_back(i);
    float torsoC[3] = {};
    GroupCentroid(m, torso, torsoC);

    for (int side = 0; side < 2; ++side)
    {
        // Arm: the bone nearest the shoulder is the upper arm, the one it blends
        // with is the forearm, everything further out is the hand.
        std::vector<int> arm;
        for (int i = 0; i < static_cast<int>(m.bones.size()); ++i)
            if (m.bones[i].role == kUpper && m.bones[i].side == side)
                arm.push_back(i);
        const float sx = side == 0 ? 1.0f : -1.0f;
        const float shoulderGuess[3] = { sx * 0.10f * H, m.minY + 0.82f * H, torsoC[2] };
        auto dist = [&](int b) {
            const float d[3] = { static_cast<float>(m.bones[b].c[0]) - shoulderGuess[0],
                                 static_cast<float>(m.bones[b].c[1]) - shoulderGuess[1],
                                 static_cast<float>(m.bones[b].c[2]) - shoulderGuess[2] };
            return Len(d);
        };
        std::sort(arm.begin(), arm.end(), [&](int a, int b) { return dist(a) < dist(b); });
        if (arm.size() >= 2)
        {
            const int upper = arm[0];
            int fore = -1;
            for (size_t k = 1; k < arm.size() && fore < 0; ++k)
                if (edges.count({ (std::min)(upper, arm[k]), (std::max)(upper, arm[k]) }))
                    fore = arm[k];
            if (fore < 0)
                fore = arm[1];
            for (int b : arm)
                m.bones[b].role = b == upper ? kUpper : b == fore ? kFore : kHand;

            std::vector<int> u{ upper }, f{ fore }, h;
            for (int b : arm)
                if (b != upper && b != fore)
                    h.push_back(b);
            float uc[3], fc[3], hc[3] = {};
            GroupCentroid(m, u, uc);
            GroupCentroid(m, f, fc);
            if (!JointBetween(edges, u, torso, m.shoulder[side]))
                std::memcpy(m.shoulder[side], shoulderGuess, sizeof(shoulderGuess));
            if (!JointBetween(edges, u, f, m.elbow[side]))
                for (int c = 0; c < 3; ++c)
                    m.elbow[side][c] = 0.5f * (uc[c] + fc[c]);
            if (h.empty() || !JointBetween(edges, f, h, m.wrist[side]))
            {
                if (!h.empty())
                    GroupCentroid(m, h, hc);
                for (int c = 0; c < 3; ++c)
                    m.wrist[side][c] = h.empty() ? fc[c] + (fc[c] - m.elbow[side][c]) : 0.5f * (fc[c] + hc[c]);
            }
            m.arm[side] = true;
        }
        else
        {
            for (int b : arm)
                m.bones[b].role = kTorso;
        }

        // Leg
        std::vector<int> thigh, shin, foot;
        for (int i = 0; i < static_cast<int>(m.bones.size()); ++i)
            if (m.bones[i].side == side)
            {
                if (m.bones[i].role == kThigh) thigh.push_back(i);
                if (m.bones[i].role == kShin) shin.push_back(i);
                if (m.bones[i].role == kFoot) foot.push_back(i);
            }
        if (!thigh.empty() && !shin.empty())
        {
            float tc[3], sc[3];
            GroupCentroid(m, thigh, tc);
            GroupCentroid(m, shin, sc);
            if (!JointBetween(edges, thigh, torso, m.hip[side]))
            {
                m.hip[side][0] = tc[0]; m.hip[side][1] = m.minY + 0.50f * H; m.hip[side][2] = tc[2];
            }
            if (!JointBetween(edges, thigh, shin, m.knee[side]))
            {
                m.knee[side][0] = tc[0]; m.knee[side][1] = m.minY + 0.27f * H; m.knee[side][2] = tc[2];
            }
            if (foot.empty() || !JointBetween(edges, shin, foot, m.ankle[side]))
            {
                m.ankle[side][0] = sc[0]; m.ankle[side][1] = m.minY + 0.05f * H; m.ankle[side][2] = sc[2];
            }
            if (!foot.empty())
            {
                float fc[3];
                GroupCentroid(m, foot, fc);
                if (std::fabs(fc[2] - m.ankle[side][2]) > 1.0f)
                    m.fs = fc[2] > m.ankle[side][2] ? 1.0f : -1.0f;   // the feet point forward
            }
            m.leg[side] = true;
        }
    }
    if (!JointBetween(edges, head, torso, m.neck))
    {
        m.neck[0] = 0.0f; m.neck[1] = m.minY + 0.86f * H; m.neck[2] = torsoC[2];
    }
    for (const Bone& b : m.bones)
        ++m.roleCount[b.role];

    MakeArmsRigid(m);
    for (Section& s : m.sections)
    {
        void* dst = nullptr;
        if (!s.cpu.empty() && SUCCEEDED(s.vb->Lock(0, 0, &dst, 0)))
        {
            std::memcpy(dst, s.cpu.data(), s.cpu.size());
            s.vb->Unlock();
        }
        s.cpu.clear();
        s.cpu.shrink_to_fit();
    }

    m.ready = true;
    g_model = std::move(m);
    const Model& r = g_model;
    VR_LOG_INFO("Body: using a character %.0f cm tall: %zu sections, %u vertices, %zu bones (%d torso, %d head, "
                "%d+%d+%d arm, %d+%d+%d leg), facing %sZ in its model; arms %d/%d, legs %d/%d.",
                r.height, r.sections.size(), totalVertices, r.bones.size(), r.roleCount[kTorso], r.roleCount[kHead],
                r.roleCount[kUpper], r.roleCount[kFore], r.roleCount[kHand], r.roleCount[kThigh], r.roleCount[kShin],
                r.roleCount[kFoot], r.fs > 0 ? "+" : "-", r.arm[0], r.arm[1], r.leg[0], r.leg[1]);
    VR_LOG_INFO("Body: arms %s (%u vertices re-tied), %u head vertices folded into the neck; "
                "sleeve radius elbow %.1f / %.1f, wrist %.1f / %.1f cm.",
                GetConfig().bodyRigidArms ? "made of 3 solid pieces each" : "skinned as the game made them",
                r.rigidVertices, r.headVertices, r.elbowRadius[0], r.elbowRadius[1], r.wristRadius[0], r.wristRadius[1]);
    for (int s = 0; s < 2; ++s)
        VR_LOG_INFO("Body:   side %c: shoulder (%.1f, %.1f, %.1f) elbow (%.1f, %.1f, %.1f) wrist (%.1f, %.1f, %.1f) | "
                    "hip (%.1f, %.1f, %.1f) knee (%.1f, %.1f, %.1f) ankle (%.1f, %.1f, %.1f)",
                    s == 0 ? '+' : '-', r.shoulder[s][0], r.shoulder[s][1], r.shoulder[s][2], r.elbow[s][0], r.elbow[s][1],
                    r.elbow[s][2], r.wrist[s][0], r.wrist[s][1], r.wrist[s][2], r.hip[s][0], r.hip[s][1], r.hip[s][2],
                    r.knee[s][0], r.knee[s][1], r.knee[s][2], r.ankle[s][0], r.ankle[s][1], r.ankle[s][2]);
    return true;
}

// One frame's character draws: group them by where they are, take the
// nearest human-sized group.
void TryCapture(IDirect3DDevice9* device)
{
    if (g_pending.empty() || g_model.ready)
        return;
    float camera[3];
    if (!stereo::GetGameCameraPosition(camera))
    {
        g_pending.clear();
        return;
    }
    for (Pending& p : g_pending)
    {
        double a[3] = {}, w = 0.0;
        for (int s = 0; s < kSlots; ++s)
        {
            if (!(p.d.mask & (1u << s)) || !p.d.has[s])
                continue;
            const float* b = p.d.raw[s];
            const float* c = p.d.centroid[s];
            const double ws = p.d.weight[s];
            a[0] += ws * (b[0] * c[0] + b[1] * c[1] + b[2] * c[2] + b[3]);
            a[1] += ws * (b[4] * c[0] + b[5] * c[1] + b[6] * c[2] + b[7]);
            a[2] += ws * (b[8] * c[0] + b[9] * c[1] + b[10] * c[2] + b[11]);
            w += ws;
        }
        p.anchorValid = w > 0.0;
        for (int c = 0; c < 3; ++c)
            p.anchor[c] = p.anchorValid ? static_cast<float>(a[c] / w) : 0.0f;
    }
    auto horizontal = [](const float a[3], const float b[3]) {
        const float dx = a[0] - b[0], dz = a[2] - b[2];
        return std::sqrt(dx * dx + dz * dz);
    };
    const Pending* seed = nullptr;
    float best = 1e9f;
    for (const Pending& p : g_pending)
    {
        if (!p.anchorValid)
            continue;
        const float d = horizontal(p.anchor, camera);
        if (d > 50.0f && d < 400.0f && d < best)
        {
            best = d;
            seed = &p;
        }
    }
    if (!seed)
    {
        g_pending.clear();
        return;
    }
    std::vector<Pending*> parts;
    for (Pending& p : g_pending)
    {
        if (!p.anchorValid || horizontal(p.anchor, seed->anchor) > 110.0f || std::fabs(p.anchor[1] - seed->anchor[1]) > 150.0f)
            continue;
        bool duplicate = false;
        for (const Pending* q : parts)
            duplicate = duplicate || (q->d.vb == p.d.vb && q->d.baseVertex == p.d.baseVertex && q->d.minIndex == p.d.minIndex &&
                                      q->d.ib == p.d.ib && q->d.startIndex == p.d.startIndex);
        bool complete = true;
        for (int s = 0; s < kSlots; ++s)
            if ((p.d.mask & (1u << s)) && !p.d.has[s])
                complete = false;
        if (!duplicate && complete)
            parts.push_back(&p);
    }
    // Keep the largest set of parts that share bones (drops a carried weapon).
    const size_t n = parts.size();
    std::vector<int> group(n);
    for (size_t i = 0; i < n; ++i)
        group[i] = static_cast<int>(i);
    std::function<int(int)> root = [&](int i) { return group[i] == i ? i : (group[i] = root(group[i])); };
    for (size_t i = 0; i < n; ++i)
        for (size_t j = i + 1; j < n; ++j)
        {
            bool shared = false;
            for (int a = 0; a < kSlots && !shared; ++a)
                for (int b = 0; b < kSlots && !shared; ++b)
                    shared = (parts[i]->d.mask & (1u << a)) && (parts[j]->d.mask & (1u << b)) &&
                             MatrixSame(parts[i]->d.raw[a], parts[j]->d.raw[b]);
            if (shared)
                group[root(static_cast<int>(i))] = root(static_cast<int>(j));
        }
    std::map<int, UINT> size;
    for (size_t i = 0; i < n; ++i)
        size[root(static_cast<int>(i))] += parts[i]->d.numVertices;
    int biggest = -1;
    UINT biggestSize = 0;
    for (const auto& s : size)
        if (s.second > biggestSize)
        {
            biggestSize = s.second;
            biggest = s.first;
        }
    std::vector<Pending*> body;
    for (size_t i = 0; i < n; ++i)
        if (root(static_cast<int>(i)) == biggest)
            body.push_back(parts[i]);
    ++g_attempts;
    if (!body.empty() && !BuildModel(device, body))
        g_nextAttemptFrame = stereo::FrameNumber() + 45;   // not usable: look again in a little while
    g_pending.clear();
}

// ---- pose ----------------------------------------------------------------
struct Walk
{
    LARGE_INTEGER last{};
    float lastFeet[3] = {};
    bool  valid = false;
    float phase = 0.0f, amount = 0.0f, scale = 1.0f;
} g_walk;

// The arm joints of the pose last drawn (world cm): elbow and wrist per side.
struct Joint
{
    float pos[3];
    float radius;
};
Joint    g_joints[4];
int      g_jointCount = 0;
unsigned g_jointFrame = 0;
unsigned long g_skipTarget = 0, g_skipPose = 0;

bool ComputePose(std::vector<Xf>& out)
{
    const Model& m = g_model;
    const Config& config = GetConfig();
    float head[3], fwd[3];
    if (!stereo::GetBodyFrame(head, fwd))
        return false;
    const float up[3] = { 0.0f, 1.0f, 0.0f };
    const float left[3] = { fwd[2], 0.0f, -fwd[0] };   // up x forward

    // Feet: under the headset, a little behind the eyes; the floor from the game's physics.
    float camera[3], feetPhys[3];
    const bool haveCamera = stereo::GetGameCameraPosition(camera);
    const bool havePhys = physics::GetPlayerFeet(feetPhys) && haveCamera && camera[1] - feetPhys[1] > 80.0f &&
                          camera[1] - feetPhys[1] < 240.0f;
    float targetScale = 1.0f;
    if (havePhys)
        targetScale = (std::min)(1.15f, (std::max)(0.85f, (camera[1] - feetPhys[1]) / (0.93f * m.height)));
    g_walk.scale += 0.05f * (targetScale - g_walk.scale);
    const float s = g_walk.scale;
    float feet[3] = { head[0] - fwd[0] * config.bodyBack, havePhys ? feetPhys[1] : head[1] - 0.93f * m.height * s,
                      head[2] - fwd[2] * config.bodyBack };

    // Walk cycle from how fast the feet move.
    LARGE_INTEGER now, freq;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    float dt = g_walk.valid ? static_cast<float>(now.QuadPart - g_walk.last.QuadPart) / static_cast<float>(freq.QuadPart) : 0.0f;
    if (dt > 0.1f) dt = 0.1f;
    float moved = 0.0f;
    if (g_walk.valid)
    {
        const float dx = feet[0] - g_walk.lastFeet[0], dz = feet[2] - g_walk.lastFeet[2];
        moved = std::sqrt(dx * dx + dz * dz);
        if (moved > 60.0f)
            moved = 0.0f;   // teleport / cut
    }
    g_walk.last = now;
    std::memcpy(g_walk.lastFeet, feet, sizeof(feet));
    g_walk.valid = true;
    const float speed = dt > 0.0f ? moved / dt : 0.0f;
    const float want = (std::min)(1.0f, speed / 220.0f);
    g_walk.amount += (want - g_walk.amount) * (1.0f - std::exp(-dt / 0.15f));
    const float stride = 0.38f * m.height * s;
    g_walk.phase = std::fmod(g_walk.phase + moved / stride * kPi, 2.0f * kPi);

    // Bind -> world for the torso.
    Xf M0;
    const float fs = m.fs;
    for (int i = 0; i < 3; ++i)
    {
        M0.a[i][0] = s * fs * left[i];
        M0.a[i][1] = s * up[i];
        M0.a[i][2] = s * fs * fwd[i];
    }
    for (int i = 0; i < 3; ++i)
        M0.t[i] = feet[i] - M0.a[i][1] * m.minY;

    // Legs (bind space): swing about the hip, bend at the knee, keep the foot flat.
    Xf thighX[2], shinX[2], footX[2];
    const float swingAxis[3] = { -fs, 0.0f, 0.0f };   // turns "down" toward "forward"
    for (int side = 0; side < 2; ++side)
    {
        thighX[side] = shinX[side] = footX[side] = Identity();
        if (!m.leg[side])
            continue;
        // Side 0 and side 1 step in opposite phase.
        const float ph = g_walk.phase + (side == 0 ? 0.0f : kPi);
        const float a = g_walk.amount;
        const float swing = 28.0f * kDeg * a * std::sin(ph);
        const float bend  = 50.0f * kDeg * a * (std::max)(0.0f, std::cos(ph));
        float r[3][3];
        AxisAngle(swingAxis, swing, r);
        thighX[side] = RotateAbout(m.hip[side], r);
        AxisAngle(swingAxis, -bend, r);
        shinX[side] = Compose(thighX[side], RotateAbout(m.knee[side], r));
        AxisAngle(swingAxis, 0.7f * (bend - swing), r);
        footX[side] = Compose(shinX[side], RotateAbout(m.ankle[side], r));
    }

    // Arms (world): two-bone IK from the model's shoulder to the game hand's wrist.
    Xf upperX[2], foreX[2], handX[2];
    g_jointCount = 0;
    for (int side = 0; side < 2; ++side)
    {
        upperX[side] = foreX[side] = handX[side] = M0;
        if (!m.arm[side])
            continue;
        const bool isLeft = (side == 0) == (fs > 0.0f);
        const int hand = isLeft ? 0 : 1;
        float target[3], cpos[3], cf[3], cu[3];
        const bool haveHand = stereo::GetHandWorld(hand, cpos, cf, cu);
        // The game's own hand is drawn on this controller only while its arms are
        // re-posed (gameplay); otherwise (cutscenes) the body shows its own hand.
        const bool gameHand = stereo::GetWristTarget(hand, target);
        // With no game hand drawn (the decontamination walk, cutscenes) the body
        // shows its own hand; BodyHands=1 always does.
        const bool ownHand = config.bodyHands || !gameHand;
        // Its own hand follows the controller (bends at the wrist) whenever the
        // controller's pose is known -- with no weapon in hand too, not just BodyHands=1.
        const bool turnToController = ownHand && haveHand;
        if (!gameHand)
        {
            if (!haveHand)
                continue;
            for (int c = 0; c < 3; ++c)
                target[c] = cpos[c] - cf[c] * 8.0f;
        }
        float S[3];
        Apply(M0, m.shoulder[side], S);
        float ub[3], fb[3];
        for (int c = 0; c < 3; ++c)
        {
            ub[c] = m.elbow[side][c] - m.shoulder[side][c];
            fb[c] = m.wrist[side][c] - m.elbow[side][c];
        }
        const float L1 = Len(ub) * s, L2 = Len(fb) * s;
        if (L1 < 3.0f || L2 < 3.0f || !Norm(ub) || !Norm(fb))
            continue;
        float D[3] = { target[0] - S[0], target[1] - S[1], target[2] - S[2] };
        float d = Len(D);
        if (!Norm(D))
            continue;
        const float stretch = (std::min)(1.35f, (std::max)(1.0f, d / (L1 + L2 - 0.5f)));
        const float l1 = L1 * stretch, l2 = L2 * stretch;
        d = (std::min)(d, l1 + l2 - 0.5f);
        d = (std::max)(d, std::fabs(l1 - l2) + 0.5f);
        const float aLen = (l1 * l1 - l2 * l2 + d * d) / (2.0f * d);
        const float hLen = std::sqrt((std::max)(0.0f, l1 * l1 - aLen * aLen));
        const float sideSign = isLeft ? 1.0f : -1.0f;
        float pole[3];
        for (int c = 0; c < 3; ++c)
            pole[c] = -up[c] + left[c] * sideSign * 0.6f - fwd[c] * 0.3f;
        const float along = Dot(pole, D);
        float bend[3] = { pole[0] - D[0] * along, pole[1] - D[1] * along, pole[2] - D[2] * along };
        if (!Norm(bend))
            continue;
        float E[3], W[3];
        for (int c = 0; c < 3; ++c)
        {
            E[c] = S[c] + D[c] * aLen + bend[c] * hLen;
            W[c] = S[c] + D[c] * d;
        }

        // Each segment: the torso's rotation, turned onto its new direction, stretched along it.
        auto segment = [&](const float bindDir[3], const float from[3], const float to[3], const float bindStart[3], Xf& x) {
            float now0[3], want[3] = { to[0] - from[0], to[1] - from[1], to[2] - from[2] };
            ApplyDir(M0.a, bindDir, now0);
            if (!Norm(now0) || !Norm(want))
                return;
            float arc[3][3], st[3][3], tmp[3][3];
            Arc(now0, want, arc);
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    st[i][j] = (i == j ? 1.0f : 0.0f) + (stretch - 1.0f) * bindDir[i] * bindDir[j];
            MulA(M0.a, st, tmp);
            MulA(arc, tmp, x.a);
            float sp[3];
            ApplyDir(x.a, bindStart, sp);
            for (int c = 0; c < 3; ++c)
                x.t[c] = from[c] - sp[c];
        };
        segment(ub, S, E, m.shoulder[side], upperX[side]);
        segment(fb, E, W, m.elbow[side], foreX[side]);

        // The model's hand: hidden at the wrist (the game's own hand holds the
        // gun there). Shown when the game draws no hand: carried straight on from
        // the forearm (lit like the sleeve), at BodyHandScale. BodyHands=1 turns
        // it to the controller.
        const float hs = config.bodyHandScale;
        if (ownHand && !turnToController)
        {
            float now0[3], foreDir[3] = { W[0] - E[0], W[1] - E[1], W[2] - E[2] }, arc[3][3];
            ApplyDir(M0.a, fb, now0);
            if (Norm(now0) && Norm(foreDir))
            {
                Arc(now0, foreDir, arc);
                MulA(arc, M0.a, handX[side].a);
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j)
                        handX[side].a[i][j] *= hs;
            }
        }
        else if (ownHand && haveHand)
        {
            float hb[3] = { 0.0f, 0.0f, 0.0f }, tb[3] = { 0.0f, 0.0f, fs };
            std::vector<int> hands;
            for (int b = 0; b < static_cast<int>(m.bones.size()); ++b)
                if (m.bones[b].role == kHand && m.bones[b].side == side)
                    hands.push_back(b);
            float hcen[3];
            GroupCentroid(m, hands, hcen);
            for (int c = 0; c < 3; ++c)
                hb[c] = hcen[c] - m.wrist[side][c];
            if (Norm(hb))
            {
                const float k = Dot(tb, hb);
                for (int c = 0; c < 3; ++c)
                    tb[c] -= hb[c] * k;
                float nb[3], fc[3] = { cf[0], cf[1], cf[2] }, uc[3] = { cu[0], cu[1], cu[2] }, nc[3];
                Norm(tb);
                Cross(hb, tb, nb);
                Norm(fc);
                const float k2 = Dot(uc, fc);
                for (int c = 0; c < 3; ++c)
                    uc[c] -= fc[c] * k2;
                Norm(uc);
                Cross(fc, uc, nc);
                // R = [fc uc nc] [hb tb nb]^T
                for (int i = 0; i < 3; ++i)
                    for (int j = 0; j < 3; ++j)
                        handX[side].a[i][j] = s * hs * (fc[i] * hb[j] + uc[i] * tb[j] + nc[i] * nb[j]);
            }
        }
        else
        {
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 3; ++j)
                    handX[side].a[i][j] = 0.02f * M0.a[i][j];
        }
        float wp[3];
        ApplyDir(handX[side].a, m.wrist[side], wp);
        for (int c = 0; c < 3; ++c)
            handX[side].t[c] = W[c] - wp[c];

        // Black joints over the elbow and the wrist (the pieces are rigid).
        if (g_jointCount + 2 <= 4)
        {
            Joint& e = g_joints[g_jointCount++];
            std::memcpy(e.pos, E, sizeof(E));
            e.radius = m.elbowRadius[side] * s;
            Joint& w = g_joints[g_jointCount++];
            std::memcpy(w.pos, W, sizeof(W));
            w.radius = m.wristRadius[side] * s;
        }
    }

    // Head: hidden (you look out of it), shrunk into the neck.
    Xf headX;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            headX.a[i][j] = 0.02f * M0.a[i][j];
    {
        float n[3], np[3];
        Apply(M0, m.neck, n);
        ApplyDir(headX.a, m.neck, np);
        for (int c = 0; c < 3; ++c)
            headX.t[c] = n[c] - np[c];
    }

    out.resize(m.bones.size());
    for (size_t b = 0; b < m.bones.size(); ++b)
    {
        const Bone& bone = m.bones[b];
        const int side = bone.side;
        switch (bone.role)
        {
        case kHead:  out[b] = config.bodyShowHead ? M0 : headX; break;
        case kUpper: out[b] = upperX[side]; break;
        case kFore:  out[b] = foreX[side]; break;
        case kHand:  out[b] = handX[side]; break;
        case kThigh: out[b] = Compose(M0, thighX[side]); break;
        case kShin:  out[b] = Compose(M0, shinX[side]); break;
        case kFoot:  out[b] = Compose(M0, footX[side]); break;
        default:     out[b] = M0; break;
        }
    }
    return true;
}

// Drawing the scene (not a shadow map or other small target): the render
// target is at least as large as the back buffer. (The surface pointers
// themselves differ through the wrappers, so they aren't compared.)
bool IsSceneTarget(IDirect3DDevice9* device)
{
    IDirect3DSurface9* target = nullptr;
    IDirect3DSurface9* back = nullptr;
    bool scene = false;
    if (SUCCEEDED(device->GetRenderTarget(0, &target)) && target &&
        SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && back)
    {
        D3DSURFACE_DESC t{}, b{};
        target->GetDesc(&t);
        back->GetDesc(&b);
        scene = target == back || (t.Width >= b.Width && t.Height >= b.Height);
    }
    if (target) target->Release();
    if (back) back->Release();
    return scene;
}

} // namespace

bool WantsDraws()
{
    return GetConfig().body == BodyMode::CapturedNpc && !g_model.ready && static_cast<int>(stereo::FrameNumber() - g_nextAttemptFrame) >= 0;
}

void OnSkinDraw(const SkinDraw& draw)
{
    if (!WantsDraws())
        return;
    const unsigned frame = stereo::FrameNumber();
    if (frame != g_pendingFrame)
    {
        TryCapture(draw.device);
        g_pendingFrame = frame;
        g_pending.clear();
        if (g_model.ready)
            return;
    }
    if (static_cast<int>(g_pending.size()) >= kMaxPending)
        return;
    Pending p{};
    p.d = draw;
    for (int t = 0; t < 4; ++t)
    {
        p.tex[t] = nullptr;
        if (SUCCEEDED(draw.device->GetTexture(t, &p.tex[t])) && p.tex[t])
            p.tex[t]->Release();   // the game keeps it; AddRef'd only if captured
    }
    p.decl = nullptr;
    p.vs = nullptr;
    p.ps = nullptr;
    if (SUCCEEDED(draw.device->GetVertexDeclaration(&p.decl)) && p.decl) p.decl->Release();
    if (SUCCEEDED(draw.device->GetVertexShader(&p.vs)) && p.vs) p.vs->Release();
    if (SUCCEEDED(draw.device->GetPixelShader(&p.ps)) && p.ps) p.ps->Release();
    g_pending.push_back(p);
}

int GetArmJoints(float centres[][3], float radii[], int max)
{
    if (GetConfig().body != BodyMode::CapturedNpc || !GetConfig().bodyArmGaps || !g_model.ready || g_jointFrame != stereo::FrameNumber())
        return 0;
    int n = 0;
    for (int i = 0; i < g_jointCount && n < max; ++i, ++n)
    {
        std::memcpy(centres[n], g_joints[i].pos, sizeof(g_joints[i].pos));
        radii[n] = g_joints[i].radius;
    }
    return n;
}

bool ReplacesSleeves()
{
    if (GetConfig().body == BodyMode::HazmatResponder)
        return hazmat::RecentlyDrawn();
    return GetConfig().body == BodyMode::CapturedNpc && g_model.ready && (g_model.arm[0] || g_model.arm[1]) &&
           stereo::FrameNumber() - g_lastDrawFrame <= 2;
}

namespace {

// The body is shown while the player has control: as soon as a camera takeover
// (the decontamination walk, cutscenes) ends -- even before the game draws any
// arms of its own (it draws none until you hold a weapon). Without the game's
// flags: while the game's first-person arms are drawn. Never in menus.
bool BodyShown()
{
    if (stereo::CinemaActive() || xr::IsMenuMode())
        return false;
    return gamestate::Valid() ? gamestate::PlayerHasControl() : stereo::GameArmsShown();
}

// The body is drawn right after one of the game's character draws (with its
// skinning shader's camera and lighting). For frames without any (no weapon yet
// and nobody in view), a copy of that shader state is kept from the last
// character draw, and the camera in it is replaced with this eye's.
IDirect3DStateBlock9* g_snapVertex  = nullptr;   // vertex shader constants, vertex render states
IDirect3DStateBlock9* g_snapPixel   = nullptr;   // pixel render states, samplers, texture stages
IDirect3DStateBlock9* g_restore     = nullptr;
unsigned g_snapFrame    = 0;
int      g_snapCamera   = -1;      // register of the camera world-to-clip matrix (-1: not found)
bool     g_snapTransposed = false;
bool     g_loggedSnap   = false;
unsigned long g_fallbackDraws = 0;

void ReleaseSnapshot()
{
    if (g_snapVertex) g_snapVertex->Release();
    if (g_snapPixel)  g_snapPixel->Release();
    if (g_restore)    g_restore->Release();
    g_snapVertex = g_snapPixel = g_restore = nullptr;
    g_snapCamera = -1;
    g_snapFrame  = 0;
}

// Which register block holds this eye's world-to-clip matrix (as the stereo
// module patched it in): -1 if none.
int FindCamera(const float* consts, int count, const D3DMATRIX& w2c, bool& transposed)
{
    float scale = 0.0f;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            scale = (std::max)(scale, std::fabs(w2c.m[i][j]));
    if (scale <= 0.0f)
        return -1;
    const float tolerance = 1e-3f * scale;
    for (int r = 0; r + 4 <= count; ++r)
        for (int layout = 0; layout < 2; ++layout)
        {
            bool same = true;
            for (int i = 0; i < 4 && same; ++i)
                for (int j = 0; j < 4 && same; ++j)
                {
                    const float want = layout == 0 ? w2c.m[i][j] : w2c.m[j][i];
                    same = std::fabs(consts[(r + i) * 4 + j] - want) <= tolerance;
                }
            if (same)
            {
                transposed = layout == 1;
                return r;
            }
        }
    return -1;
}

void TakeSnapshot(IDirect3DDevice9* device, unsigned frame)
{
    if (g_snapFrame != 0 && frame - g_snapFrame < 30)
        return;
    D3DMATRIX w2c;
    if (!stereo::GetSkinCamera(&w2c))
        return;
    float consts[256 * 4];
    if (FAILED(device->GetVertexShaderConstantF(0, consts, 256)))
        return;
    bool transposed = false;
    const int reg = FindCamera(consts, 256, w2c, transposed);
    if (reg < 0)
    {
        if (!g_loggedSnap)
        {
            g_loggedSnap = true;
            VR_LOG_INFO("Body: the character shader's camera wasn't found; the body is drawn only with other characters.");
        }
        return;
    }
    if (!g_snapVertex && FAILED(device->CreateStateBlock(D3DSBT_VERTEXSTATE, &g_snapVertex)))
        return;
    if (!g_snapPixel && FAILED(device->CreateStateBlock(D3DSBT_PIXELSTATE, &g_snapPixel)))
        return;
    g_snapVertex->Capture();
    g_snapPixel->Capture();
    if (g_snapCamera != reg)
        VR_LOG_INFO("Body: character shader state kept (camera at c%d, %s): the body is drawn even with no one else in view.",
                    reg, transposed ? "transposed" : "not transposed");
    g_snapCamera     = reg;
    g_snapTransposed = transposed;
    g_snapFrame      = frame;
}

// The body's sections with this frame's pose. State to restore is the caller's.
bool DrawSections(IDirect3DDevice9* device, UploadFn upload, DrawFn draw, const std::vector<Xf>& pose)
{
    bool ok = true;
    for (const Section& sec : g_model.sections)
    {
        device->SetVertexDeclaration(sec.decl);
        device->SetVertexShader(sec.vs);
        device->SetPixelShader(sec.ps);
        for (int t = 0; t < 4; ++t)
            device->SetTexture(t, sec.tex[t]);
        device->SetStreamSource(0, sec.vb, 0, kStride);
        device->SetIndices(sec.ib);
        for (int slot = 0; slot < kSlots; ++slot)
        {
            if (sec.bone[slot] < 0)
                continue;
            const Xf& x = pose[sec.bone[slot]];
            const float rows[12] = { x.a[0][0], x.a[0][1], x.a[0][2], x.t[0], x.a[1][0], x.a[1][1], x.a[1][2], x.t[1],
                                     x.a[2][0], x.a[2][1], x.a[2][2], x.t[2] };
            upload(static_cast<UINT>(slot) * 3, rows, 3);
        }
        ok = SUCCEEDED(draw(device, D3DPT_TRIANGLELIST, 0, 0, sec.vertices, 0, sec.primitives)) && ok;
    }
    return ok;
}

} // namespace

void AfterDraw(IDirect3DDevice9* device, UploadFn upload, DrawFn draw)
{
    if (GetConfig().body != BodyMode::CapturedNpc || !device)
        return;
    const unsigned frame = stereo::FrameNumber();
    if (!g_model.ready)
    {
        // A frame ended with candidates but no further character draw: try now.
        if (frame != g_pendingFrame && !g_pending.empty())
        {
            TryCapture(device);
            g_pending.clear();
        }
        if (!g_model.ready)
            return;
    }
    if (g_drawnFrame == frame)
        return;
    // The skinning shader with this eye's camera is set: only after a skinned
    // draw into the eye image.
    IDirect3DVertexBuffer9* vb = nullptr;
    UINT offset = 0, stride = 0;
    if (FAILED(device->GetStreamSource(0, &vb, &offset, &stride)) || !vb)
        return;
    if (stride != kStride)
    {
        vb->Release();
        return;
    }
    if (!IsSceneTarget(device))
    {
        ++g_skipTarget;
        vb->Release();
        return;
    }
    TakeSnapshot(device, frame);   // for frames with no character draw at all
    if (!BodyShown())
    {
        vb->Release();
        return;
    }
    g_drawnFrame = frame;

    std::vector<Xf> pose;
    if (!ComputePose(pose))
    {
        ++g_skipPose;
        vb->Release();
        return;
    }
    g_jointFrame = frame;

    // Save what we change.
    IDirect3DIndexBuffer9* ib = nullptr;
    IDirect3DBaseTexture9* tex[4] = {};
    IDirect3DVertexDeclaration9* decl = nullptr;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DPixelShader9* ps = nullptr;
    device->GetIndices(&ib);
    for (int t = 0; t < 4; ++t)
        device->GetTexture(t, &tex[t]);
    device->GetVertexDeclaration(&decl);
    device->GetVertexShader(&vs);
    device->GetPixelShader(&ps);
    float bones[kSlots * 3 * 4];
    const bool savedBones = SUCCEEDED(device->GetVertexShaderConstantF(0, bones, kSlots * 3));

    const bool ok = DrawSections(device, upload, draw, pose);
    ok ? ++g_bodyDraws : ++g_drawFailures;
    g_lastDrawFrame = frame;

    // Put the game's state back.
    device->SetStreamSource(0, vb, offset, stride);
    device->SetIndices(ib);
    for (int t = 0; t < 4; ++t)
        device->SetTexture(t, tex[t]);
    device->SetVertexDeclaration(decl);
    device->SetVertexShader(vs);
    device->SetPixelShader(ps);
    if (savedBones)
        upload(0, bones, kSlots * 3);
    vb->Release();
    if (ib) ib->Release();
    for (auto* t : tex)
        if (t) t->Release();
    if (decl) decl->Release();
    if (vs) vs->Release();
    if (ps) ps->Release();
}

void DrawIfMissing(IDirect3DDevice9* device, UploadFn upload, DrawFn draw)
{
    if (GetConfig().body != BodyMode::CapturedNpc || !device || !g_model.ready || !g_snapVertex || !g_snapPixel || g_snapCamera < 0)
        return;
    const unsigned frame = stereo::FrameNumber();
    if (g_drawnFrame == frame || !BodyShown())
        return;
    D3DMATRIX view, proj, worldFromLocal;
    if (!stereo::GetEyeFrame(&view, &proj, &worldFromLocal))
        return;
    IDirect3DSurface9* target = nullptr;
    if (FAILED(device->GetRenderTarget(0, &target)) || !target)
        return;
    D3DSURFACE_DESC desc;
    target->GetDesc(&desc);
    target->Release();
    std::vector<Xf> pose;
    if (!ComputePose(pose))
    {
        ++g_skipPose;
        return;
    }
    if (!g_restore && FAILED(device->CreateStateBlock(D3DSBT_ALL, &g_restore)))
        return;
    g_drawnFrame = frame;
    g_jointFrame = frame;
    g_restore->Capture();

    g_snapVertex->Apply();
    g_snapPixel->Apply();
    // This eye's camera in the character shader's register.
    D3DMATRIX w2c;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            w2c.m[i][j] = view.m[i][0] * proj.m[0][j] + view.m[i][1] * proj.m[1][j] + view.m[i][2] * proj.m[2][j] +
                          view.m[i][3] * proj.m[3][j];
    float camera[16];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            camera[i * 4 + j] = g_snapTransposed ? w2c.m[j][i] : w2c.m[i][j];
    upload(static_cast<UINT>(g_snapCamera), camera, 4);
    const D3DVIEWPORT9 viewport = { 0, 0, desc.Width, desc.Height, 0.0f, 1.0f };
    device->SetViewport(&viewport);

    bool ok = false;
    if (SUCCEEDED(device->BeginScene()))
    {
        ok = DrawSections(device, upload, draw, pose);
        device->EndScene();
    }
    g_restore->Apply();
    if (ok)
    {
        ++g_bodyDraws;
        ++g_fallbackDraws;
        g_lastDrawFrame = frame;
    }
    else
    {
        ++g_drawFailures;
    }
}

void OnDeviceReset()
{
    ReleaseSnapshot();
}

void LogStats()
{
    if (GetConfig().body != BodyMode::CapturedNpc)
        return;
    if (g_model.ready)
        VR_LOG_INFO("Body: drawn in %lu eye images (%lu failed draws) | walk %.2f, scale %.2f | not drawn: %lu other "
                    "render target, %lu no head pose",
                    g_bodyDraws, g_drawFailures, g_walk.amount, g_walk.scale, g_skipTarget, g_skipPose);
    if (g_model.ready && g_fallbackDraws)
        VR_LOG_INFO("Body: %lu of those drawn on its own (no other character drawn in that eye image).", g_fallbackDraws);
    else
        VR_LOG_INFO("Body: still looking for a character to use (%lu tries, %lu not used).", g_attempts, g_rejected);
}

} // namespace vr::body
