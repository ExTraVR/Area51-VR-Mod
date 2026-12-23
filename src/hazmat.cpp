#include "hazmat.hpp"
#include "config.hpp"
#include "gamestate.hpp"
#include "log.hpp"
#include "melee_pose.hpp"
#include "physics.hpp"
#include "reload.hpp"
#include "shotgun.hpp"
#include "sight.hpp"
#include "stereo.hpp"
#include "wheel.hpp"
#include "xr_session.hpp"

#include <DirectXMath.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace vr::hazmat {
namespace {
using namespace DirectX;
using Microsoft::WRL::ComPtr;
using Bytes = std::vector<BYTE>;

struct Entry { long offset; size_t size; uint32_t hash; };
// Verified against HOTZONE/RESOURCE.DFS and its RESOURCE.000. Entries are
// fingerprinted before interpreting any offsets. All offsets here refer to
// packaged art on disk, independent of the game's address space.
constexpr Entry kModel = {14528048, 560700, 0xE626687C};
constexpr Entry kMaps[] = {
    {7123456, 262176, 0x5C1D89A4}, // MIL_Hazmat_Body_A
    {7618304, 65568,  0xE45F3837}, // MIL_Hazmat_Team_Yellow
    {7419392, 65568,  0xEFF77806}, // MIL_Hazmat_Gear_A
    {7683872, 32800,  0xE37E3E66}, // MIL_Hazmat_Text_A
    {7386496, 8224,   0x6389A437}, // MIL_Hazmat_Breather
    {7616672, 288,    0x2792CB52}, // MIL_Hazmat_Light_Green
    {7616384, 288,    0xC60B9A02}, // MIL_Hazmat_Light_Blue
};

bool ReadEntry(FILE* file, const Entry& entry, Bytes& out)
{
    out.resize(entry.size);
    if (std::fseek(file, entry.offset, SEEK_SET) || std::fread(out.data(), 1, out.size(), file) != out.size())
        return false;
    uint32_t hash = 2166136261u;
    for (BYTE b : out)
        hash = (hash ^ b) * 16777619u;
    return hash == entry.hash;
}

template<class T>
T Read(const Bytes& data, size_t offset)
{
    T value;
    std::memcpy(&value, data.data() + offset, sizeof(value));
    return value;
}

enum Joint { Pelvis, Chest, Head, LeftArm, LeftForearm, LeftHand, RightArm, RightForearm, RightHand,
             RightThigh, RightCalf, RightFoot, LeftThigh, LeftCalf, LeftFoot, JointCount };

struct SkinVertex
{
    XMFLOAT3 position, normal;
    XMFLOAT2 uv;
    float weight;
    int joint[2];
};
// env: sphere-map coordinates for the game's own reflection map (camera-space normal).
struct RenderVertex { XMFLOAT3 position; DWORD color; XMFLOAT2 uv; XMFLOAT2 env{}; };
struct Part
{
    std::vector<SkinVertex> skin;
    std::vector<RenderVertex> posed;
    std::vector<WORD> indices; // body, then glove heels, then hand triangles
    UINT armedTriangles = 0;   // body only
    UINT bodyTriangles = 0;    // body and glove heels
    ComPtr<IDirect3DTexture9> texture;
    bool reflective = false;   // the game's material has hazmat_enviro as its second texture
    bool selfLit = false;      // status lights
};
struct Suit
{
    ComPtr<IDirect3DTexture9> enviro;   // HAZMAT_ENVIRO[E0000], PRELOAD
    std::array<Part, 10> parts;
    Part gold;                          // forearm plates in the Team_Yellow gold plate art
    std::array<Part,3> compartment;      // recessed rim and two independently hinged covers
    std::array<Part,2> visibleCovers;    // just the portion inside the moving rim
    Part scannerTrim;
    std::vector<WORD> scannerGearIndices;
    XMFLOAT3 scannerElbow{}, scannerWrist{};
    bool compartmentReady = false;
    std::vector<WORD> leftPlateBodyIndices; // original sleeve UVs beneath the added plate
    float goldBottom[2] = {};           // bind height of each plating's wrist edge (left, right)
    // Armed: a sleeve per wrist from under the gold to the game's glove, rebuilt
    // every frame (a tube in model space) so it stretches with the reach.
    struct Sleeve
    {
        float start = 0, radius = 0;                  // along the forearm from the elbow (cm), average radius
        float inner = 0;                              // the forearm's narrowest radius there
        XMFLOAT3 centre{};                            // its cross-section's centre off the joint line (bind)
        std::vector<XMFLOAT2> uv;                     // per tube vertex, from the elbow fabric
    };
    std::array<Sleeve,2> sleeve;
    std::array<Part,2> sleevePart;
    std::array<XMFLOAT3, JointCount> pivot;
};
Suit g_suit;
ComPtr<IDirect3DStateBlock9> g_state;
#include "glove_shader.hpp"
#include "glove_plain_shader.hpp"
#include "glove_olive_shader.hpp"
ComPtr<IDirect3DPixelShader9> g_gloveShader;
bool g_ready = false, g_attempted = false;
unsigned g_lastDraw = 0;

// Offsets from the retail skin_geom relocation table relative to its static
// block (20-byte file header). MESH_BODY_HazMat_L0 has four display lists.
// Each draw command's range is measured in triangles. Cache slots can be
// reassigned between ranges, even within the same material.
struct DisplayList { int indices, vertices, commands, vertexCount, commandCount, triangleCount; };
constexpr DisplayList kLists[] = {
    {17952, 28896, 115200, 1798, 29, 1820},
    {115456,115680,117984, 48, 6, 34},
    {118048,120032,133760, 286, 11, 326},
    {133856,133920,134368, 9, 2, 8},
    // HOTZONE GEAR_CRISPY LOD0 mask 0x88000 includes mesh 15 (body
    // equipment) and mesh 19 (headgear). Keep headgear out of the eye view.
    {323168,324768,341280,344,6,263},
    {341344,341760,344832,64,2,67},
    {344864,345376,350272,102,2,84},
    {350304,351392,365696,298,4,178},
    {365728,365824,366880,22,2,12},
    {366912,367136,369440,48,2,36},
};
constexpr size_t kPartMap[] = {0,1,2,3,0,1,4,2,5,6};

bool DecodePart(const Bytes& model, const DisplayList& list, Part& part)
{
    constexpr int base = 20;
    std::array<int,21> palette;
    palette.fill(-1);
    std::vector<WORD> hands, heels;
    std::vector<int> remap(list.vertexCount);
    for (int c = 0; c < list.commandCount; ++c)
    {
        const int at = base + list.commands + 8*c;
        const int op = Read<int>(model, at);
        const int first = Read<short>(model, at+4), end = Read<short>(model, at+6);
        if (op == 1)
        {
            if (first < 0 || first >= 59 || end < 0 || end >= static_cast<int>(palette.size()))
                return false;
            // geom::bone::iRigidBody from the retail skeleton, stride 80.
            palette[end] = Read<short>(model, base + 160 + 80*first + 66);
            continue;
        }
        if (op != 2 || first < 0 || end <= first || end > list.triangleCount)
            return false;
        std::fill(remap.begin(), remap.end(), -1);
        for (int tri = first; tri < end; ++tri)
        {
            WORD corners[3];
            float handWeight = 0;
            bool atGloveHeel = true;
            for (int k = 0; k < 3; ++k)
            {
                const WORD index = Read<WORD>(model, base + list.indices + (3*tri+k)*2);
                if (index >= list.vertexCount)
                    return false;
                if (remap[index] < 0)
                {
                    const int v = base + list.vertices + 48*index;
                    const int a = static_cast<int>(Read<float>(model, v+12));
                    const int b = static_cast<int>(Read<float>(model, v+28));
                    if (a < 0 || a >= 21 || b < 0 || b >= 21)
                        return false;
                    SkinVertex sv{Read<XMFLOAT3>(model,v), Read<XMFLOAT3>(model,v+16),
                                  Read<XMFLOAT2>(model,v+32), Read<float>(model,v+40), {palette[a],palette[b]}};
                    if (sv.weight == 1) sv.joint[1] = sv.joint[0];
                    if (sv.joint[0] < 0 || sv.joint[0] >= JointCount || sv.joint[1] < 0 || sv.joint[1] >= JointCount)
                        return false;
                    remap[index] = static_cast<int>(part.skin.size());
                    part.skin.push_back(sv);
                }
                corners[k] = static_cast<WORD>(remap[index]);
                const SkinVertex& sv = part.skin[corners[k]];
                // The responder's bind wrists are at Y=99 cm, fingers below.
                // Keep the proximal glove skin joined to the forearm when
                // the animated weapon hand replaces the palm and fingers.
                atGloveHeel &= sv.position.y >= 95.f;
                for (int j = 0; j < 2; ++j)
                    if (sv.joint[j] == LeftHand || sv.joint[j] == RightHand)
                        handWeight += j == 0 ? sv.weight : 1.0f-sv.weight;
            }
            // The wrist ring (partly hand-weighted) goes with the heels: drawn with the
            // suit's own gloves, left out with the game's gloves, where it followed the
            // controller instead of the (rolled) game glove and twisted at the left wrist.
            // The wrist sleeve seals that span instead.
            auto& dest = handWeight >= 1.5f ? (atGloveHeel ? heels : hands) : handWeight >= .5f ? heels : part.indices;
            dest.insert(dest.end(), corners, corners+3);
        }
    }
    // Order: body, glove heels, hands. Armed, only the body is drawn (the wrist
    // sleeve covers the heel); unarmed, body and heels, then the hands as gloves.
    part.armedTriangles = static_cast<UINT>(part.indices.size()/3);
    part.indices.insert(part.indices.end(), heels.begin(), heels.end());
    part.bodyTriangles = static_cast<UINT>(part.indices.size()/3);
    part.indices.insert(part.indices.end(), hands.begin(), hands.end());
    part.posed.resize(part.skin.size());
    return part.indices.size() == 3u * list.triangleCount;
}

// An xbitmap (32-byte header, FMT_32_ARGB_8888) copied unchanged into a texture.
bool MakeTexture(IDirect3DDevice9* device, const Bytes& pixels, ComPtr<IDirect3DTexture9>& texture)
{
    if (pixels.size() < 32) return false;
    const UINT width = Read<UINT>(pixels,8), height = Read<UINT>(pixels,12);
    if (Read<UINT>(pixels,28) != 3 || pixels.size() != 32u + width*height*4u ||
        FAILED(device->CreateTexture(width, height, 1, 0, D3DFMT_A8R8G8B8,
                                     D3DPOOL_MANAGED, texture.GetAddressOf(), nullptr)))
        return false;
    D3DLOCKED_RECT lock;
    if (FAILED(texture->LockRect(0, &lock, nullptr, 0))) return false;
    for (UINT row = 0; row < height; ++row)
        std::memcpy(static_cast<BYTE*>(lock.pBits)+row*lock.Pitch, pixels.data()+32+row*width*4, width*4);
    return SUCCEEDED(texture->UnlockRect(0));
}

// Armed wrists: a sleeve from just under the gold's wrist edge to the game's
// glove, rebuilt every frame (BuildSleeve) so it stretches with the reach and
// never leaves a hole. Its radius is the forearm's own at the gold edge, easing
// in toward the glove; its texels come from one triangle of the suit's elbow
// fabric band (the dark material between the upper arm and the gold).
constexpr int   kSleeveRings = 6, kSleeveSegs = 16;
constexpr float kSleeveInto  = 3.f;   // cm into the glove past the wrist target
constexpr float kSleeveSize  = .7f;   // thickness relative to the forearm at the gold edge
// Forearms and wrist sleeves 10% thicker (user, Dec 8): the forearm is widened about
// its elbow-wrist line (not lengthened), the sleeves follow.
constexpr float kForearmThick = 1.1f;
void SetupSleeves(Suit& suit, float bare)
{
    const Part& body = suit.parts[0];
    for (int s = 0; s < 2; ++s)
    {
        const int fore = s ? RightForearm : LeftForearm, arm = fore-1;
        Suit::Sleeve& sl = suit.sleeve[s];
        const auto elbow = XMLoadFloat3(&suit.pivot[fore]), wrist = XMLoadFloat3(&suit.pivot[fore+1]);
        const float length = XMVectorGetX(XMVector3Length(wrist-elbow));
        if (length < 5.f || suit.goldBottom[s] == 0) continue;
        const auto axis = (wrist-elbow)/length;
        auto along = [&](const XMFLOAT3& p) { return XMVectorGetX(XMVector3Dot(XMLoadFloat3(&p)-elbow,axis)); };
        sl.start = (suit.pivot[fore].y-suit.goldBottom[s]) - .8f;
        // The forearm's cross-section there: its real centre (the mesh is not centred on
        // the elbow-wrist joint line, so a sleeve on that line stuck out on one side),
        // its average radius and its narrowest radius.
        std::vector<XMVECTOR> ring;
        XMVECTOR centre = XMVectorZero();
        for (const SkinVertex& v : body.skin)
        {
            const int j = v.weight >= .5f ? v.joint[0] : v.joint[1];
            const float a = along(v.position);
            if (j != fore || std::fabs(a-sl.start) > 1.5f) continue;
            const auto radial = XMLoadFloat3(&v.position)-elbow-axis*a;
            ring.push_back(radial);
            centre += radial;
        }
        if (!ring.empty())
        {
            centre /= static_cast<float>(ring.size());
            float sum = 0, least = 1e9f;
            for (const auto& r : ring)
            {
                const float d = XMVectorGetX(XMVector3Length(r-centre));
                sum += d;
                least = std::min(least,d);
            }
            sl.radius = sum/ring.size();
            sl.inner = least;
        }
        else
        {
            sl.radius = sl.inner = 4.5f;
        }
        XMStoreFloat3(&sl.centre,centre);
        // The largest triangle of the elbow fabric band (4 cm up the upper arm to the gold).
        const float bandTop = -4.f, bandBottom = bare*length;
        float best = 0;
        XMFLOAT2 tri[3] = {};
        for (UINT t = 0; t < body.armedTriangles; ++t)
        {
            const WORD* idx = &body.indices[3*t];
            bool band = true;
            for (int k = 0; k < 3 && band; ++k)
            {
                const SkinVertex& v = body.skin[idx[k]];
                const int j = v.weight >= .5f ? v.joint[0] : v.joint[1];
                const float a = along(v.position);
                band = (j == arm || j == fore) && a >= bandTop && a <= bandBottom;
            }
            if (!band) continue;
            const auto p0 = XMLoadFloat3(&body.skin[idx[0]].position);
            const float area = XMVectorGetX(XMVector3Length(XMVector3Cross(
                XMLoadFloat3(&body.skin[idx[1]].position)-p0, XMLoadFloat3(&body.skin[idx[2]].position)-p0)));
            if (area <= best) continue;
            best = area;
            for (int k = 0; k < 3; ++k) tri[k] = body.skin[idx[k]].uv;
        }
        if (best == 0) { sl.radius = 0; continue; }
        // Each tube vertex: a convex mix of that triangle's UVs (stays on its texels).
        sl.uv.clear();
        for (int r = 0; r < kSleeveRings; ++r)
            for (int k = 0; k < kSleeveSegs; ++k)
            {
                const float along01 = static_cast<float>(r)/(kSleeveRings-1);
                const float around = .5f+.5f*std::cos(XM_2PI*k/kSleeveSegs);
                const float wc = .35f*around, wb = (1.f-wc)*along01, wa = 1.f-wb-wc;
                sl.uv.push_back({wa*tri[0].x+wb*tri[1].x+wc*tri[2].x, wa*tri[0].y+wb*tri[1].y+wc*tri[2].y});
            }
        Part& part = suit.sleevePart[s];
        part.posed.resize(sl.uv.size());
        part.indices.clear();
        for (int r = 0; r+1 < kSleeveRings; ++r)
            for (int k = 0; k < kSleeveSegs; ++k)
            {
                const WORD a = static_cast<WORD>(r*kSleeveSegs+k), b = static_cast<WORD>(r*kSleeveSegs+(k+1)%kSleeveSegs);
                const WORD c = static_cast<WORD>(a+kSleeveSegs), d = static_cast<WORD>(b+kSleeveSegs);
                const WORD quad[] = {a,c,b, b,c,d};
                part.indices.insert(part.indices.end(), std::begin(quad), std::end(quad));
            }
        part.armedTriangles = part.bodyTriangles = static_cast<UINT>(part.indices.size()/3);
        part.texture = body.texture;
        part.reflective = true;
        VR_LOG_INFO("Hazmat avatar: %s wrist sleeve from %.1f cm down the forearm, radius %.1f cm (narrowest %.1f), "
                    "centred %.1f cm off the joint line, elbow fabric texels.", s ? "right" : "left", sl.start, sl.radius,
                    sl.inner, XMVectorGetX(XMVector3Length(XMLoadFloat3(&sl.centre))));
    }
}
// Crispy's mesh puts the gold plate strip of MIL_Hazmat_Team_Yellow (rows 0-12
// of 128, the same art as the game's first-person PLAYER_ARMS) on thin bands at
// the shoulders and forearms. Clad the forearm plates between the elbow and wrist
// openings in that strip: the triangles move from the body atlas to their own
// part with new UVs (along the forearm: down the strip; around it: across one
// panel, mirrored so there is no seam). The texels are drawn unchanged.
void SplitForearmPlates(Suit& suit)
{
    Part& body = suit.parts[0];
    std::vector<WORD> keep;
    std::vector<WORD> rightPlate;
    std::vector<int> remap(body.skin.size(), -1);
    auto dominant = [](const SkinVertex& v) { return v.weight >= .5f ? v.joint[0] : v.joint[1]; };
    // Plate the middle 90% of each forearm (bind: arms hang down, elbows at
    // ~123 cm, wrist openings at ~99 cm); the ends stay the suit's dark fabric.
    constexpr float kBare = .05f;   // left bare at each end, as a fraction of the forearm
    // Only the body proper (never the wrist ring / glove heels after it) can be plated.
    for (UINT t = 0; t < body.bodyTriangles; ++t)
    {
        const WORD* tri = &body.indices[3*t];
        if (t >= body.armedTriangles)
        {
            keep.insert(keep.end(), tri, tri+3);
            continue;
        }
        int side = -1, forearmVerts = 0;
        bool plate = true;
        float centre = 0;
        for (int k = 0; k < 3 && plate; ++k)
        {
            const SkinVertex& v = body.skin[tri[k]];
            const int j = dominant(v);
            const int s = j >= LeftArm && j <= LeftHand ? 0 : j >= RightArm && j <= RightHand ? 1 : -1;
            plate = s >= 0 && (side < 0 || side == s);
            side = s;
            forearmVerts += j == LeftForearm || j == RightForearm;
            centre += v.position.y/3.f;
        }
        if (plate)
        {
            const int fore = side ? RightForearm : LeftForearm;
            const float wristY = suit.pivot[fore+1].y, elbowY = suit.pivot[fore].y, length = elbowY-wristY;
            plate = forearmVerts >= 2 && length > 5.f && centre >= wristY+kBare*length && centre <= elbowY-kBare*length;
            for (int k = 0; k < 3 && plate; ++k)
            {
                const float y = body.skin[tri[k]].position.y;
                plate = y >= wristY-1.f && y <= elbowY+1.f;
            }
        }
        if (!plate)
        {
            keep.insert(keep.end(), tri, tri+3);
            continue;
        }
        if (side == 0)
            suit.leftPlateBodyIndices.insert(suit.leftPlateBodyIndices.end(), tri, tri+3);
        auto& plateIndices = side == 0 ? suit.gold.indices : rightPlate;
        for (int k = 0; k < 3; ++k)
        {
            if (remap[tri[k]] < 0)
            {
                SkinVertex v = body.skin[tri[k]];
                const int fore = side ? RightForearm : LeftForearm;
                const auto elbow = XMLoadFloat3(&suit.pivot[fore]), wrist = XMLoadFloat3(&suit.pivot[fore+1]);
                const auto axis = XMVector3Normalize(wrist-elbow);
                const float length = XMVectorGetX(XMVector3Length(wrist-elbow));
                const auto offset = XMLoadFloat3(&v.position)-elbow;
                const float along = std::clamp(XMVectorGetX(XMVector3Dot(offset,axis))/length,0.f,1.f);
                auto around = offset-axis*XMVectorGetX(XMVector3Dot(offset,axis));
                const float radius = XMVectorGetX(XMVector3Length(around));
                const float facing = radius > 1e-3f ? XMVectorGetZ(around)/radius : 1.f; // -Z = front
                v.uv = {.19f + .29f*(.5f+.5f*facing), .008f + .088f*along};
                if (suit.goldBottom[side] == 0 || v.position.y < suit.goldBottom[side])
                    suit.goldBottom[side] = v.position.y;
                remap[tri[k]] = static_cast<int>(suit.gold.skin.size());
                suit.gold.skin.push_back(v);
            }
            plateIndices.push_back(static_cast<WORD>(remap[tri[k]]));
        }
    }
    suit.gold.indices.insert(suit.gold.indices.end(), rightPlate.begin(), rightPlate.end());
    const size_t moved = suit.gold.indices.size()/3;
    keep.insert(keep.end(), body.indices.begin()+3*body.bodyTriangles, body.indices.end());
    body.indices.swap(keep);
    body.bodyTriangles -= static_cast<UINT>(moved);
    body.armedTriangles -= static_cast<UINT>(moved);   // plates are never glove heels
    suit.gold.armedTriangles = suit.gold.bodyTriangles = static_cast<UINT>(moved);
    suit.gold.posed.resize(suit.gold.skin.size());
    suit.gold.texture = suit.parts[1].texture;
    suit.gold.reflective = true;
    VR_LOG_INFO("Hazmat avatar: %zu forearm plate triangles use the gold plate art of MIL_Hazmat_Team_Yellow.", moved);
    SetupSleeves(suit, kBare);
}

// PRELOAD.DFS: FP_PLR_HUMAN_BIND.SKINGEOM at 10274643. Its relocation
// table gives 80-byte bones at 160, and display lists 0, 2 and 3 below.
// File offsets are relative to the static block after the 20-byte header.
// Keep the opening and hinges exactly where the artists put them. Only
// the small upper shell is needed from the original first-person sleeve.
bool LoadCompartment(FILE* preload, Suit& suit)
{
    Bytes mesh;
    if (!preload || !ReadEntry(preload,{10274643,189748,0x5A77E827},mesh)) return false;
    suit.scannerElbow = Read<XMFLOAT3>(mesh,20+160+3*80+16);
    suit.scannerWrist = Read<XMFLOAT3>(mesh,20+160+7*80+16);
    constexpr DisplayList lists[] = {
        {7328,9728,28128,383,5,397}, {46464,47328,52960,117,2,140}, {52992,53792,59136,111,2,130}
    };
    for (size_t i=0;i<suit.compartment.size();++i)
    {
        auto& part = suit.compartment[i];
        const auto& list = lists[i];
        for (int k=0;k<list.vertexCount;++k)
        {
            const int offset = 20+list.vertices+48*k;
            const auto p = Read<XMFLOAT3>(mesh,offset);
            // Gold rim as in SplitForearmPlates. On the leaves project the
            // suit's olive armor across BOTH closed halves. HOTZONE Gear_A
            // list 2 vertices 112..124 span U .9944 to .4804 elbow to wrist,
            // V .2158 to .5801 across the forearm. Inset a few texels.
            const float along = std::clamp((-p.z-42.68f)/19.9f,0.f,1.f);
            const float across = std::clamp((p.x+31.87f-2.62f*along)/13.f+.5f,0.f,1.f);
            XMFLOAT2 uv{.19f+.29f*across,.008f+.088f*along};
            if (i)
            {
                const float t = std::clamp((-p.z-48.9f)/14.1f,0.f,1.f);
                const float span = std::clamp((p.x+30.3f-t)/5.9f+.5f,0.f,1.f);
                uv = {.985f-.495f*t,.245f+.305f*span};
            }
            part.skin.push_back({p,Read<XMFLOAT3>(mesh,offset+16),uv,1.f,{Pelvis,Pelvis}});
        }
        for (int t=0;t<list.triangleCount;++t)
        {
            WORD tri[3];
            bool keep = true;
            for (int k=0;k<3;++k)
            {
                tri[k] = Read<WORD>(mesh,20+list.indices+2*(3*t+k));
                if (tri[k]>=part.skin.size()) return false;
                const auto& p = part.skin[tri[k]].position;
                if (!i && !(p.x<0.f && p.y>2.5f && p.z< -45.f)) keep = false;
            }
            if (keep) part.indices.insert(part.indices.end(),tri,tri+3);
        }
        if (!i)
        {
            if (part.indices.size()!=214*3) return false;
            // The outer edge loop of those 214 triangles. Turn it down into
            // the fabric to seal the sides. Leave the inner lip open over
            // WPN_SCN's original moving base, screen and camera.
            constexpr WORD edge[] = {34,29,32,188,143,141,139,137,85,83,82,79,73,74,104,103,98,99,100,49,38};
            const WORD start = static_cast<WORD>(part.skin.size());
            for (WORD index : edge)
            {
                auto v = part.skin[index];
                v.position.x = .5f*(v.position.x-30.f);
                v.position.y = 1.f;
                v.uv.y = .095f;
                part.skin.push_back(v);
            }
            constexpr WORD count = sizeof(edge)/sizeof(edge[0]);
            for (WORD j=0;j<count;++j)
            {
                const WORD k = (j+1)%count;
                const WORD a = static_cast<WORD>(start+j), b = static_cast<WORD>(start+k);
                part.indices.insert(part.indices.end(),{edge[j],edge[k],a,a,edge[k],b});
            }
        }
        part.armedTriangles = static_cast<UINT>(part.indices.size()/3);
        part.posed.resize(part.skin.size());
        part.reflective = true;
    }
    return true;
}

// The stock Gear_A top panel reaches past the cutout between the two gold
// edges. Give its twelve top faces the adjoining plate material while the
// scanner is out. Reuse the original vertex weights, without a second layer.
bool PrepareScannerTrim(Suit& suit)
{
    const auto& gear = suit.parts[2];
    auto& trim = suit.scannerTrim;
    // Verified HOTZONE list 2. The twelve top vertices are 112..124 except
    // 121, on the underside. The sides of the sleeve keep their olive finish.
    if (gear.skin.size()<=124) return false;
    for (WORD k=112;k<=124;++k)
    {
        if (k==121) continue;
        auto v = gear.skin[k];
        if (v.joint[0]!=LeftForearm || v.joint[1]!=LeftForearm) return false;
        v.uv = {.19f+.29f*std::clamp((v.uv.y-.2158f)/.3643f,0.f,1.f),
                .008f+.088f*std::clamp((.9944f-v.uv.x)/.514f,0.f,1.f)};
        trim.skin.push_back(v);
    }
    for (size_t t=0;t<3u*gear.armedTriangles;t+=3)
    {
        const WORD* tri = gear.indices.data()+t;
        auto top = [](WORD i){ return i>=112 && i<=124 && i!=121; };
        if (std::all_of(tri,tri+3,top))
            for (int k=0;k<3;++k) trim.indices.push_back(static_cast<WORD>(tri[k]-112-(tri[k]>121)));
        else
            suit.scannerGearIndices.insert(suit.scannerGearIndices.end(),tri,tri+3);
    }
    trim.posed.resize(trim.skin.size());
    trim.armedTriangles = static_cast<UINT>(trim.indices.size()/3);
    return trim.armedTriangles==12;
}

bool LoadSuit(IDirect3DDevice9* device)
{
    const auto path = ExeDirectory() + L"\\LEVELS\\CAMPAIGN\\HOTZONE\\RESOURCE.000";
    std::unique_ptr<FILE, decltype(&std::fclose)> file(_wfopen(path.c_str(), L"rb"), &std::fclose);
    Bytes model, pixels;
    if (!file || !ReadEntry(file.get(), kModel, model))
        return false;
    Suit suit;
    // The suit, team and gear materials carry hazmat_enviro[E0000] as their
    // reflection map, masked per texel by the diffuse alpha (pc_Diff_PerPixelEnv).
    {
        const auto preload = ExeDirectory() + L"\\PRELOAD.000";
        std::unique_ptr<FILE, decltype(&std::fclose)> pre(_wfopen(preload.c_str(), L"rb"), &std::fclose);
        constexpr Entry enviro{5147719,16416,0x5C7A294A};
        if (!pre || !ReadEntry(pre.get(),enviro,pixels) || !MakeTexture(device,pixels,suit.enviro))
            suit.enviro.Reset();
        suit.compartmentReady = LoadCompartment(pre.get(),suit);
        if (!suit.compartmentReady)
            VR_LOG_WARN("Scanner: the original compartment mesh did not match. Keeping the game sleeve.");
    }
    VR_LOG_INFO("Hazmat avatar: %s", suit.enviro ? "using the game's hazmat_enviro reflection map." :
                "hazmat_enviro unavailable; drawing the suit without reflections.");
    for (int i = 0; i < JointCount; ++i)
        suit.pivot[i] = Read<XMFLOAT3>(model, 20 + 7616 + i*176 + 48);
    for (size_t i = 0; i < suit.parts.size(); ++i)
    {
        Part& part = suit.parts[i];
        if (!DecodePart(model, kLists[i], part))
            return false;
        part.reflective = kPartMap[i] <= 2;          // Body_A, Team_Yellow, Gear_A
        part.selfLit = kPartMap[i] == 5 || kPartMap[i] == 6;
        if (i >= 4 && kPartMap[i] < 4)
        {
            part.texture = suit.parts[kPartMap[i]].texture;
            continue;
        }
        if (!ReadEntry(file.get(), kMaps[kPartMap[i]], pixels) || !MakeTexture(device, pixels, part.texture))
            return false;
    }
    SplitForearmPlates(suit);
    if (suit.compartmentReady && !PrepareScannerTrim(suit))
    {
        suit.compartmentReady = false;
        VR_LOG_WARN("Scanner: forearm panel did not match. Keeping the native sleeve.");
    }
    suit.compartment[0].texture = suit.gold.texture;
    suit.compartment[1].texture = suit.compartment[2].texture = suit.parts[2].texture;
    g_suit = std::move(suit);
    return true;
}

XMVECTOR V(const XMFLOAT3& v) { return XMLoadFloat3(&v); }
XMVECTOR V(const float v[3]) { return XMVectorSet(v[0],v[1],v[2],0); }
float Dot(FXMVECTOR a, FXMVECTOR b) { return XMVectorGetX(XMVector3Dot(a,b)); }
float Length(FXMVECTOR v) { return XMVectorGetX(XMVector3Length(v)); }
XMVECTOR Unit(FXMVECTOR v, FXMVECTOR fallback)
{
    return Dot(v,v) > 1e-8f ? XMVector3Normalize(v) : fallback;
}
XMMATRIX At(FXMVECTOR from, FXMMATRIX rotation, FXMVECTOR to)
{
    return XMMatrixTranslationFromVector(-from) * rotation * XMMatrixTranslationFromVector(to);
}
XMMATRIX Basis(FXMVECTOR forward, FXMVECTOR up)
{
    const auto x = XMVector3Normalize(XMVector3Cross(up,forward));
    return XMMATRIX(x, XMVector3Cross(forward,x), forward, XMVectorSet(0,0,0,1));
}
// Swing from the bind direction to the new bone direction, with length
// compensation along that axis so an unusually long reach still meets the wrist.
XMMATRIX Segment(FXMVECTOR a, FXMVECTOR b, FXMVECTOR start, FXMVECTOR end)
{
    const auto dir = XMVector3Normalize(b-a);
    const auto next = Unit(end-start,dir);
    const float cosine = std::clamp(Dot(dir,next),-1.f,1.f);
    auto axis = XMVector3Cross(dir,next);
    if (Dot(axis,axis) < 1e-8f)
        axis = XMVector3Cross(dir, std::fabs(XMVectorGetX(dir)) < .8f ? g_XMIdentityR0 : g_XMIdentityR1);
    const auto rot = XMMatrixRotationAxis(axis,std::acos(cosine));
    const float stretch = Length(end-start)/Length(b-a)-1.f;
    XMMATRIX scale = XMMatrixIdentity();
    for (int i = 0; i < 3; ++i)
        scale.r[i] += dir * (XMVectorGetByIndex(dir,i)*stretch);
    return At(a,scale*rot,start);
}

using Pose = std::array<XMMATRIX,JointCount>;
void Bend(Pose& pose, int root, FXMVECTOR target, FXMVECTOR pole, float bendAmount = 1.f,
          float minJointY = -FLT_MAX)
{
    const auto a = V(g_suit.pivot[root]), b = V(g_suit.pivot[root+1]), c = V(g_suit.pivot[root+2]);
    const float upper = Length(b-a), lower = Length(c-b);
    const auto dir = Unit(target-a,XMVectorSet(0,-1,0,0));
    const float distance = Length(target-a);
    const float reach = std::clamp(distance,std::abs(upper-lower)+.01f,upper+lower-.01f);
    const float along = (upper*upper-lower*lower+reach*reach)/(2*reach);
    const float height = std::sqrt(std::max(0.f,upper*upper-along*along));
    auto perpendicular = pole-dir*Dot(pole,dir);
    if (Dot(perpendicular,perpendicular) < .001f)
    {
        const auto axis = std::abs(XMVectorGetX(dir)) < .8f ? g_XMIdentityR0 : g_XMIdentityR2;
        perpendicular = axis-dir*Dot(axis,dir);
    }
    auto joint = a + dir*(along*distance/reach) + XMVector3Normalize(perpendicular)*(height*bendAmount);
    if (XMVectorGetY(joint) < minJointY)
        joint = XMVectorSetY(joint,minJointY);
    pose[root] = Segment(a,b,a,joint);
    pose[root+1] = Segment(b,c,joint,target);
    pose[root+2] = pose[root+1];
}

struct Gait { XMFLOAT3 last{}, direction{}; unsigned frame = 0; ULONGLONG tick = 0; float phase = 0, amount = 0; };
Gait g_gait;
void Legs(Pose& pose, FXMMATRIX inverse, FXMVECTOR origin, float floorOffset)
{
    const unsigned frame = stereo::FrameNumber();
    const ULONGLONG tick = GetTickCount64();
    const float dt = static_cast<float>(tick-g_gait.tick)*.001f;
    const auto travel = XMVectorSetY(origin-V(g_gait.last),0);
    const float distance = Length(travel);
    if (!g_gait.frame || frame-g_gait.frame > 3 || dt > .2f || distance > 50)
        g_gait = {};
    else
    {
        if (distance > .01f)
            XMStoreFloat3(&g_gait.direction, XMVector3Normalize(travel));
        // Two successive reductions of 20% leave the cadence at 64% of its original rate.
        constexpr float kStepDistanceCm = 65.f / (.8f * .8f);
        g_gait.phase = std::fmod(g_gait.phase + distance*(XM_PI/kStepDistanceCm), XM_2PI);
        const float speed = distance/std::max(dt,.002f);
        g_gait.amount += (std::min(1.f,speed/170.f)-g_gait.amount)*(1-std::exp(-dt*9));
        static bool logged = false;
        if (!logged && g_gait.amount > .15f)
        {
            VR_LOG_INFO("Hazmat avatar: the legs take 36 percent fewer steps than originally for the same walking distance.");
            logged = true;
        }
    }
    g_gait.frame = frame;
    g_gait.tick = tick;
    XMStoreFloat3(&g_gait.last,origin);
    const auto direction = Unit(XMVector3TransformNormal(V(g_gait.direction),inverse),g_XMIdentityR2);
    const float crouch = std::clamp((floorOffset-7.f)/20.f,0.f,1.f);
    static bool crouchLogged = false;
    if (!crouchLogged && crouch >= .5f)
    {
        VR_LOG_INFO("Hazmat avatar: reduced the crouched knee bend and kept the knees above the floor.");
        crouchLogged = true;
    }
    for (int j : {LeftThigh,RightThigh})
    {
        const float phase = g_gait.phase + (j == LeftThigh ? 0.f : XM_PI);
        const auto ankle = V(g_suit.pivot[j+2]);
        const float lift = std::max(0.f,std::cos(phase))*(9.f+4.f*crouch)*g_gait.amount;
        const float stride = (22.f-16.f*crouch)*g_gait.amount;
        const auto target = ankle + direction*(std::sin(phase)*stride)
                          + g_XMIdentityR1*(floorOffset+lift);
        // Ease the knees toward the hip-to-ankle line at rest and use a smaller
        // bend when crouched. Keep the knee above the floor as the hips lower.
        const float bend = .22f + .78f*std::max(g_gait.amount,crouch)*(1.f-.25f*crouch);
        const float minKneeY = floorOffset+16.f-100.f*(1.f-crouch);
        Bend(pose,j,target,XMVectorSet(0,0,-1,0),bend,minKneeY);
        pose[j+2] = XMMatrixTranslationFromVector(target-ankle);
    }
}

// Where the game's own gloved wrist sits relative to the controller while a
// one-handed pistol is held (the pose that looks natural), in the controller's
// frame: across, up, along the pointing direction. Learned during play, kept in
// vr_mod_body.ini, and used for the unarmed arms so both poses match.
struct WristLearn { float local[3] = {0.f,-4.f,-7.f}; int samples = 0; };
std::array<WristLearn,2> g_wrist;
bool g_wristLoaded = false, g_wristDirty = false, g_wristLogged = false;
ULONGLONG g_wristSaved = 0;

std::wstring WristPath() { return ExeDirectory() + L"\\vr_mod_body.ini"; }

void LoadWrists()
{
    if (g_wristLoaded) return;
    g_wristLoaded = true;
    FILE* f = nullptr;
    if (_wfopen_s(&f, WristPath().c_str(), L"r") != 0 || !f)
    {
        VR_LOG_INFO("Hazmat avatar: no vr_mod_body.ini yet; the unarmed wrists learn the armed pose once you hold the pistol.");
        return;
    }
    char line[256];
    while (std::fgets(line, sizeof(line), f))
    {
        int hand = -1, samples = 0;
        float v[3];
        if (sscanf_s(line, "Wrist%d=%f %f %f %d", &hand, &v[0], &v[1], &v[2], &samples) == 5 && (hand == 0 || hand == 1) &&
            std::fabs(v[0]) < 30 && std::fabs(v[1]) < 30 && std::fabs(v[2]) < 30)
        {
            std::memcpy(g_wrist[hand].local, v, sizeof(v));
            g_wrist[hand].samples = std::min(samples, 600);
        }
    }
    std::fclose(f);
    VR_LOG_INFO("Hazmat avatar: armed wrist pose from vr_mod_body.ini: left %.1f %.1f %.1f, right %.1f %.1f %.1f.",
                g_wrist[0].local[0], g_wrist[0].local[1], g_wrist[0].local[2],
                g_wrist[1].local[0], g_wrist[1].local[1], g_wrist[1].local[2]);
}

void SaveWrists()
{
    FILE* f = nullptr;
    if (_wfopen_s(&f, WristPath().c_str(), L"w") != 0 || !f) return;
    std::fprintf(f, "; Written by the VR mod: where the game's gloved wrists sit relative to each controller\n"
                    "; while the pistol is held (cm: across, up, along the pointing direction; samples).\n");
    for (int h = 0; h < 2; ++h)
        std::fprintf(f, "Wrist%d=%.2f %.2f %.2f %d\n", h, g_wrist[h].local[0], g_wrist[h].local[1], g_wrist[h].local[2],
                     g_wrist[h].samples);
    std::fclose(f);
    g_wristDirty = false;
    g_wristSaved = GetTickCount64();
    if (!g_wristLogged)
        VR_LOG_INFO("Hazmat avatar: learned the armed wrist pose (left %.1f %.1f %.1f, right %.1f %.1f %.1f); "
                    "the unarmed arms now use it.", g_wrist[0].local[0], g_wrist[0].local[1], g_wrist[0].local[2],
                    g_wrist[1].local[0], g_wrist[1].local[1], g_wrist[1].local[2]);
    g_wristLogged = true;
}

// The forearm reaches toward the glove (user, Dec 8: as little black cuff as possible):
// its lower part (from kExtendFrom of the way down) stretches along its line by up to
// kExtendMax cm, leaving kCuffKeep cm of sleeve before the glove's wrist. Per hand, bind cm.
// Almost to the glove's base (user, Dec 8): 0.5 cm of sleeve left, up to 16 cm of reach;
// past that the black sleeve still stretches over the gap.
// Further (user, Dec 8): the forearm's end goes 1 cm into the glove's base, up to 22 cm.
constexpr float kExtendFrom = .4f, kExtendMax = 22.f, kCuffKeep = -1.f;
float g_foreExt[2] = {};
float ExtendAt(int s, float along)
{
    const float end = g_suit.sleeve[s].start, from = kExtendFrom*end;
    if (g_foreExt[s] <= 0 || end <= from) return 0;
    return g_foreExt[s]*std::clamp((along-from)/(end-from),0.f,1.f);
}
// Armed: where each wrist sleeve ends (model space, the game glove's wrist, unclamped)
// and the glove's direction there.
struct SleeveEnd { XMFLOAT3 end{}, dir{}; bool valid = false; };
std::array<SleeveEnd,2> g_sleeveEnd;

// In suit space so a body turn carries the remembered bend direction with it.
struct ElbowBend
{
    XMFLOAT3 direction{};
    ULONGLONG tick = 0;
    unsigned frame = 0;
};
std::array<ElbowBend,2> g_elbowBend;

// The chest is set back from the eyes to clear the armor. Let the shoulder
// follow a raised wrist so reading the scanner doesn't consume the arm's reach.
float RaisedArmShoulderRoll(FXMVECTOR delta, float aheadOfEyes, float distance, float upper, float lower)
{
    const float raised = std::clamp((XMVectorGetY(delta)+24.f)/20.f,0.f,1.f);
    const float inFront = std::clamp(-XMVectorGetZ(delta)/12.f,0.f,1.f);
    const float close = std::clamp((52.f-aheadOfEyes)/22.f,0.f,1.f);
    // Shoulder-to-wrist distance at 100 degrees of flexion on this suit.
    constexpr float cos100 = -.17364818f;
    const float foldedReach = std::sqrt(upper*upper + lower*lower + 2.f*upper*lower*cos100);
    return std::clamp(distance-foldedReach,0.f,12.f)*raised*inFront*close;
}

XMVECTOR ArmBendDirection(int hand, FXMVECTOR shoulder, FXMVECTOR wrist,
                          FXMVECTOR pointing, FXMVECTOR thumbUp, float maxReach, bool relaxed = false)
{
    auto& state = g_elbowBend[hand];
    const unsigned frame = stereo::FrameNumber();
    const ULONGLONG tick = GetTickCount64();
    const auto arm = Unit(wrist-shoulder,-g_XMIdentityR1);
    const auto outward = hand ? g_XMIdentityR0 : -g_XMIdentityR0;
    // At rest the elbow hangs near the ribs, slightly behind a lowered wrist.
    const float raised = std::clamp((XMVectorGetY(arm)+.65f)/.8f,0.f,1.f);
    auto preferred = outward*(.63f-.38f*raised)
                         - g_XMIdentityR1*(.56f+.44f*raised)
                         + g_XMIdentityR2*.35f;
    // With a bent arm the same fist position can have a tucked or a high
    // elbow. Turning the fist inward, rolling the thumb inward, or pointing
    // down at chest height cues an elbow lift on that side of the body.
    const auto delta = wrist-shoulder;
    const float inward = std::max(-Dot(pointing,outward),-Dot(thumbUp,outward));
    const float cue = std::max(inward,-XMVectorGetY(pointing));
    const float chest = std::clamp((XMVectorGetY(delta)+38.f)/22.f,0.f,1.f);
    const float bent = std::clamp((maxReach-Length(delta))/(.24f*maxReach),0.f,1.f);
    const float lift = relaxed ? 0.f : chest*bent*std::clamp((cue-.2f)/.65f,0.f,1.f);
    const auto high = outward*1.1f + g_XMIdentityR1*.45f - pointing*.20f;
    // Keep part of the relaxed pose even at full inward turn or roll.
    preferred = XMVectorLerp(preferred,high,.70f*lift);
    static bool loggedLift = false;
    if (!loggedLift && lift > .65f)
    {
        VR_LOG_INFO("Hazmat avatar: the bent %s arm followed the controller into a raised side elbow.",
                    hand ? "right" : "left");
        loggedLift = true;
    }
    const auto projected = preferred-arm*Dot(preferred,arm);
    const auto previous = V(state.direction);
    const auto carried = previous-arm*Dot(previous,arm);
    const auto back = g_XMIdentityR2-arm*XMVectorGetZ(arm);
    const auto side = outward-arm*Dot(outward,arm);
    const auto fallback = Unit(back,Unit(side,g_XMIdentityR1));
    const bool continuous = state.tick && tick-state.tick < 200 && frame-state.frame <= 4;
    const auto current = Unit(carried,fallback);
    auto bend = Dot(projected,projected) >= .025f ? Unit(projected,fallback) :
                continuous ? current : fallback;
    if (continuous)
    {
        // Rotate in the current bend plane. Even when the preferred side crosses
        // the shoulder-to-wrist axis, the elbow takes a continuous path around it.
        const auto tangent = XMVector3Cross(arm,current);
        const float angle = std::atan2(Dot(bend,tangent),Dot(bend,current));
        const float dt = std::min(.04f,static_cast<float>(tick-state.tick)*.001f);
        const float step = std::clamp(angle*(1.f-std::exp(-32.f*dt)),-16.f*dt,16.f*dt);
        bend = current*std::cos(step)+tangent*std::sin(step);
    }
    XMStoreFloat3(&state.direction,bend);
    state.tick = tick;
    state.frame = frame;
    return bend;
}

bool PistolHeld()
{
    if (!gamestate::Valid()) return false;
    const char* type = gamestate::CurrentWeaponType();
    return type && (std::strstr(type, "Eagle") || std::strstr(type, "Pistol"));
}

// Use the same forearm thickness for tracked arms and the scanner animation.
void WidenForearm(XMMATRIX& bone, FXMVECTOR e, FXMVECTOR a)
{
    XMFLOAT3 ax;
    XMStoreFloat3(&ax,a);
    const float k1 = kForearmThick-1.f;
    const XMMATRIX widen(1+k1*(1-ax.x*ax.x), -k1*ax.x*ax.y, -k1*ax.x*ax.z, 0,
                         -k1*ax.y*ax.x, 1+k1*(1-ax.y*ax.y), -k1*ax.y*ax.z, 0,
                         -k1*ax.z*ax.x, -k1*ax.z*ax.y, 1+k1*(1-ax.z*ax.z), 0, 0, 0, 0, 1);
    bone = XMMatrixTranslationFromVector(-e)*widen*XMMatrixTranslationFromVector(e)*bone;
}

// Only the eye that actually saw the scanner sleeve can replace it. An old
// pose must never move a weapon hand on the way in or out of the animation.
struct ScannerSleeve
{
    unsigned frame = 0;
    bool useSuit = false;
    XMFLOAT3 elbow{}, wrist{}, outside{};
    XMMATRIX bone[3]{};
    bool cover[2]{};
};
ScannerSleeve g_scannerSleeve;
struct MountOffset { unsigned frame = 0; XMFLOAT3 world{}; };
MountOffset g_mountOffset;
bool ScannerSleeveActive()
{
    return g_scannerSleeve.useSuit && g_scannerSleeve.frame == stereo::FrameNumber();
}

void PoseScannerSleeve(Pose& pose, FXMMATRIX inv)
{
    const auto a = V(g_suit.pivot[LeftArm]), b = V(g_suit.pivot[LeftForearm]), c = V(g_suit.pivot[LeftHand]);
    const auto elbow = XMVector3TransformCoord(V(g_scannerSleeve.elbow),inv);
    const auto wrist = XMVector3TransformCoord(V(g_scannerSleeve.wrist),inv);
    const auto outside = XMVector3TransformNormal(V(g_scannerSleeve.outside),inv);
    const auto bind = XMVector3Normalize(c-b), axis = XMVector3Normalize(wrist-elbow);

    // Keep the shoulder on the actual torso. As on a long weapon reach, let
    // it come forward by up to 18 cm before stretching the upper arm.
    const auto reach = elbow-a;
    const auto shoulder = a+Unit(reach,bind)*std::clamp(Length(reach)-Length(b-a),0.f,18.f);
    pose[LeftArm] = Segment(a,b,shoulder,elbow);

    // Match the animated elbow, wrist and roll. Scale only along the bone.
    // The plate and its surrounding fabric share the same skinning weights.
    const auto toBone = XMMatrixTranspose(Basis(bind,-g_XMIdentityR0));
    const auto length = XMMatrixScaling(1.f,1.f,Length(wrist-elbow)/Length(c-b));
    pose[LeftForearm] = At(b,toBone*length*Basis(axis,outside),elbow);
    WidenForearm(pose[LeftForearm],b,bind);
    pose[LeftHand] = pose[LeftForearm];

    // Seal the wrist against the native animated glove, including during boot.
    // A missing or unrelated glove must not drag this cuff to a controller.
    auto end = wrist, dir = axis;
    float heel[3], forward[3];
    if (stereo::GetGloveWrist(0,heel,forward) && Length(V(heel)-V(g_scannerSleeve.wrist)) < 15.f &&
        std::abs(Length(V(forward))-1.f) < .05f)
    {
        end = XMVector3TransformCoord(V(heel),inv);
        dir = XMVector3Normalize(XMVector3TransformNormal(V(forward),inv));
    }
    auto& sleeve = g_sleeveEnd[0];
    XMStoreFloat3(&sleeve.end,end);
    XMStoreFloat3(&sleeve.dir,dir);
    sleeve.valid = true;
}

bool MakePose(Pose& pose, XMMATRIX& world, XMVECTOR& eye, bool weaponHands)
{
    LoadWrists();
    const bool meleePose = stereo::MeleePoseActive();
    const bool learn = weaponHands && !meleePose && !wheel::Unarmed() && PistolHeld() &&
                       !stereo::LeftReloadPose();
    float head[3], forward[3];
    if (!stereo::GetBodyFrame(head,forward)) return false;
    float feet[3], camera[3];
    const bool floorKnown = physics::GetPlayerFeet(feet) && stereo::GetGameCameraPosition(camera)
                         && camera[1]-feet[1] > 50 && camera[1]-feet[1] < 245;
    constexpr float eyeHeight = 180.f;
    // The suit's size comes from the standing eye height (user test Dec 8: crouching made
    // the suit smaller, the size followed the crouched eye height). It rises at once to a
    // taller stance and drifts down slowly only while standing near it (never to a crouch).
    static float standing = 0;
    if (floorKnown)
    {
        // Followed smoothly while near it (up or down); a crouch (more than 8 cm lower) is
        // ignored. It used to jump at once to any higher reading (user test Dec 8: the arms
        // felt 10% longer - a brief high reading had made the whole suit bigger).
        const float now = camera[1]-feet[1];
        if (standing == 0) standing = now;
        else if (now > standing-8.f) standing += .01f*(std::min(now,standing+8.f)-standing);
        static float logged = 0;
        if (std::fabs(standing-logged) >= 3.f)
        {
            logged = standing;
            VR_LOG_INFO("Hazmat avatar: standing eye height %.0f cm, suit scale %.2f.", standing,
                        std::clamp(standing/eyeHeight,.84f,1.12f));
        }
    }
    const float scale = standing > 0 ? std::clamp(standing/eyeHeight,.84f,1.12f) : 1.f;
    const auto f = V(forward);
    const auto origin = V(head)-f*GetConfig().bodyBack-g_XMIdentityR1*(eyeHeight*scale);
    // This retail mesh faces -Z, with anatomical left at -X.
    world = XMMatrixScaling(scale,scale,scale)*Basis(-f,g_XMIdentityR1)*XMMatrixTranslationFromVector(origin);
    const auto inv = XMMatrixInverse(nullptr,world);
    eye = XMVector3TransformCoord(V(head),inv);
    pose.fill(XMMatrixIdentity());
    float floorOffset = floorKnown ? (feet[1]-XMVectorGetY(origin))/scale : 0;
    // The full crouch can lower the avatar by about 70 game cm. Allow that
    // much floor correction even at the smallest suit scale.
    Legs(pose,inv,origin,std::clamp(floorOffset,-12.f,85.f));
    for (int hand = 0; hand < 2; ++hand)
    {
        g_sleeveEnd[hand].valid = false;
        g_foreExt[hand] = 0;
        if (hand == 0 && ScannerSleeveActive())
        {
            PoseScannerSleeve(pose,inv);
            continue;
        }
        const int j = hand ? RightArm : LeftArm;
        float palm[3], pointing[3], up[3], wrist[3]{};
        stereo::ControllerAxes physical{};
        const bool tracked = stereo::GetHandWorld(hand,palm,pointing,up,false,&physical);
        bool hasWrist = weaponHands && stereo::GetWristTarget(hand,wrist);
        // Armed left arm: reach for the visible left glove's heel (as the right arm
        // does for its glove), so forearm, sleeve and glove base meet at one point.
        // (The arm-IK wrist it used before sat off the glove.) The wrist learning
        // below keeps using the original target, so the unarmed pose doesn't change.
        float learnWrist[3];
        std::memcpy(learnWrist,wrist,sizeof(wrist));
        const bool learnHasWrist = hasWrist;
        // Meson handle: both gloves are mod-posed (pistol grip, rifle support)
        // away from the native wrists. Each sleeve always follows its glove's heel.
        D3DMATRIX mesonGrip;
        const bool mesonHandle = weaponHands && stereo::MesonHandleFrame(&mesonGrip);
        if (weaponHands && (hand == 0 || mesonHandle))
        {
            float heel[3], gloveAxis[3];
            const bool mesonGlove = mesonHandle && (hand == 1 || stereo::TwoHandGrip());
            if (stereo::GetGloveWrist(hand,heel,gloveAxis) &&
                (!hasWrist || mesonGlove || Length(V(heel)-V(wrist)) < 30.f))
            {
                std::memcpy(wrist,heel,sizeof(heel));
                hasWrist = true;
            }
        }
        if (!tracked && !hasWrist)
        {
            g_elbowBend[hand] = {};
            const auto relaxed = V(g_suit.pivot[j+2])+XMVectorSet(0,5,-12,0);
            Bend(pose,j,relaxed,XMVectorSet(hand ? 1.f : -1.f,-.8f,.6f,0));
            continue;
        }
        // The controller frame: across, up, pointing.
        XMVECTOR along = XMVectorZero(), above = XMVectorZero(), across = XMVectorZero();
        if (tracked)
        {
            along = Unit(V(pointing),g_XMIdentityR2);
            above = Unit(V(up)-along*Dot(V(up),along),g_XMIdentityR1);
            across = XMVector3Cross(above,along);
        }
        // Learn the armed wrist placement from the game's posed pistol hands.
        if (learn && tracked && learnHasWrist && gamestate::HoldsScanner()!=1 && Length(V(learnWrist)-V(palm)) < 30.f)
        {
            const auto d = V(learnWrist)-V(palm);
            const float sample[3] = {Dot(d,across), Dot(d,above), Dot(d,along)};
            WristLearn& w = g_wrist[hand];
            const float rate = w.samples < 60 ? 1.f/(w.samples+1) : .02f;
            for (int k = 0; k < 3; ++k)
                w.local[k] += rate*(sample[k]-w.local[k]);
            w.samples = std::min(w.samples+1, 600);
            g_wristDirty = true;
            if (g_wrist[0].samples >= 120 && g_wrist[1].samples >= 120 &&
                (!g_wristLogged || GetTickCount64()-g_wristSaved > 30000))
                SaveWrists();
        }
        // Without the animated wrist, place it where the pistol pose puts it.
        const WristLearn& w = g_wrist[hand];
        const auto gripWrist = tracked ? V(palm)+across*w.local[0]+above*w.local[1]+along*w.local[2] : XMVectorZero();
        const auto targetWorld = hasWrist ? V(wrist) : gripWrist;
        auto target = XMVector3TransformCoord(targetWorld,inv);
        const auto shoulder = V(g_suit.pivot[j]), elbow = V(g_suit.pivot[j+1]);
        const float upper = Length(elbow-shoulder), lower = Length(V(g_suit.pivot[j+2])-elbow);
        const float maxReach = upper + lower;
        // The visible wrist may intentionally be far from the physical
        // controller when it follows the rifle or the pistol slide.
        const bool rifleSupport = stereo::TwoHandGrip() &&
        (gamestate::HoldsWeaponType("SMP Rifle") || gamestate::HoldsWeaponType("Sniper Rifle") ||
         gamestate::HoldsWeaponType("BBG") || gamestate::HoldsWeaponType("Meson Cannon") ||
         shotgun::Supporting());   // v0.1.135: the pump, like the SMG
        const bool attached = (hand==0 && (rifleSupport || stereo::LeftReloadPose())) ||
                              stereo::ClawSwipeActive(hand);
        // v0.1.81 (user: racking the Desert Eagle's slide, the left arm was stiff and far
        // forward, so the wrist bent too much): while the left glove is on the slide the
        // arm stays relaxed. No raised side elbow or forward shoulder; the elbow hangs
        // behind the glove along its forearm axis and the sleeve bridges the last stretch.
        const bool relaxedRack = hand == 0 && weaponHands && !meleePose && reload::PinchingSlide();
        if (tracked && hasWrist && !attached && !meleePose && gamestate::HoldsScanner()!=1 && Length(V(wrist)-V(palm)) > 30.f)
            target = XMVector3TransformCoord(gripWrist,inv);
        if (weaponHands)
        {
            // The sleeve reaches the glove wherever it is, even past the arm's reach.
            // Prefer the visible glove's own heel and forearm axis, so the sleeve lines up with it.
            SleeveEnd& se = g_sleeveEnd[hand];
            float heel[3], gloveAxis[3];
            if (stereo::GetGloveWrist(hand,heel,gloveAxis) && Length(V(heel)-targetWorld) < 30.f)
            {
                XMStoreFloat3(&se.end,XMVector3TransformCoord(V(heel),inv));
                XMStoreFloat3(&se.dir,XMVector3Normalize(XMVector3TransformNormal(V(gloveAxis),inv)));
            }
            else
            {
                XMStoreFloat3(&se.end,target);
                XMStoreFloat3(&se.dir,tracked ? XMVector3Normalize(XMVector3TransformNormal(along,inv)) : XMVectorZero());
            }
            se.valid = true;
        }
        const auto delta = target-shoulder;
        if (XMVector3IsNaN(delta) || XMVector3IsInfinite(delta)) continue;
        const float distance = Length(delta);
        const auto direction = Unit(delta,-g_XMIdentityR1);
        // Let a paired right hand reach the same extension as the controller.
        // Fade shoulder roll and residual elbow flex only near full reach.
        const bool dualReach = hand==1 && weaponHands && tracked && !meleePose && !wheel::Unarmed() &&
            gamestate::Valid() && gamestate::HoldsGun() && std::strncmp(gamestate::CurrentWeaponType(),"Dual",4)==0;
        const float flex = dualReach ? std::clamp((maxReach-distance)/(.2f*maxReach),0.f,1.f) : 1.f;
        const float roll = flex*RaisedArmShoulderRoll(delta,XMVectorGetZ(eye-target),distance,upper,lower);
        // v0.1.85 (user: racking, the elbow locks straight and the wrist bends right,
        // off the forearm's centre): the glove on the slide sits past the arm's
        // reach, so the shoulder used to close the gap only to a straight arm. Racking,
        // it comes forward far enough to leave the arm at 88% of full reach, so the
        // elbow keeps the same outward bow it has between racks.
        // v0.1.131 (user: loading shells into the side, the left arm should be more
        // relaxed): the same margin, eased in and out, and a hanging elbow below.
        const bool loading = hand == 0 && weaponHands && !meleePose && shotgun::Loading();
        static float ease = 0;
        static ULONGLONG easeTick = 0;
        if (hand == 0)
        {
            const ULONGLONG tick = GetTickCount64();
            const float step = std::min(.1f,static_cast<float>(tick-easeTick)*.001f)*5.f;
            ease += std::clamp((loading ? 1.f : 0.f)-ease,-step,step);
            easeTick = tick;
        }
        const float slack = hand == 0 ? ease : 0.f;
        const float extension = relaxedRack ? std::clamp(distance-.88f*maxReach,0.f,24.f)
                                            : std::clamp(distance-(1.f-.12f*slack)*maxReach,0.f,18.f+6.f*slack);
        const auto shoulderTravel = direction*std::max(roll,extension);
        if (distance > maxReach)
        {
            // Bound tracking spikes on extended reaches.
            target = shoulder + direction*std::min(distance,maxReach*1.15f+18.f);
            static bool logged = false;
            if (!logged) VR_LOG_INFO("Hazmat avatar: shoulder followed an extended wrist.");
            logged = true;
        }
        const auto armTarget = target-shoulderTravel;
        // The visible glove supplies the elbow cue during the animation.
        // Physical controller roll would otherwise twist the suit against it.
        // v0.1.85 (user: between racks the elbow bows outward naturally): racking, the
        // elbow follows the controller exactly as it does between racks (the v0.1.83
        // override is gone); only the reach margin above differs.
        const auto fistForward = meleePose ? V(g_sleeveEnd[hand].dir) :
            Unit(XMVector3TransformNormal(V(physical.forward),inv),XMVectorZero());
        const auto fistUp = meleePose ? XMVectorZero() :
            Unit(XMVector3TransformNormal(V(physical.up),inv),XMVectorZero());
        // v0.1.107: pinching the slide with the trigger, the elbow just hangs. The
        // controller's angle there would otherwise cue a raised side elbow.
        auto pole = ArmBendDirection(hand,shoulder,armTarget,fistForward,fistUp,maxReach,
                                     loading || (hand == 0 && reload::TriggerPinch()));
        static bool loggedRack = false;
        if (relaxedRack && !loggedRack)
        {
            loggedRack = true;
            VR_LOG_INFO("Hazmat avatar: racking the Desert Eagle's slide, the shoulder leaves the left arm at 88%% reach (%.1f cm forward).",
                        extension*scale);
        }
        Bend(pose,j,armTarget,pole,flex);
        const auto shift = XMMatrixTranslationFromVector(shoulderTravel);
        for (int k = j; k <= j+2; ++k) pose[k] = pose[k]*shift;
        {
            // Thicker forearm: widened about its bind elbow-wrist line, then posed.
            const auto e = V(g_suit.pivot[j+1]);
            const auto a = XMVector3Normalize(V(g_suit.pivot[j+2])-e);
            WidenForearm(pose[j+1],e,a);
            // How far the forearm's wrist end may reach toward the glove along its own line.
            const Suit::Sleeve& sl = g_suit.sleeve[hand];
            const SleeveEnd& se = g_sleeveEnd[hand];
            if (se.valid && sl.radius > 0)
            {
                const auto startM = XMVector3TransformCoord(e+a*sl.start+XMLoadFloat3(&sl.centre),pose[j+1]);
                const auto axisM = XMVector3Normalize(XMVector3TransformNormal(a,pose[j+1]));
                const float reach = Dot(V(se.end)-startM,axisM);
                g_foreExt[hand] = std::clamp(reach-kCuffKeep,0.f,kExtendMax);
            }
        }
        static bool loggedReach[2][2] = {};
        if ((rifleSupport || distance >= .9f*maxReach) && !loggedReach[rifleSupport][hand])
        {
            loggedReach[rifleSupport][hand] = true;
            VR_LOG_INFO("Hazmat avatar: %s arm reach (%s): upper %.1f cm, forearm %.1f cm, wrist %.1f cm from the moved shoulder, sleeve extension %.1f cm.",
                        hand ? "right" : "left", rifleSupport ? "two-handed rifle" : "free reach",
                        upper*scale, lower*scale, Length(armTarget-shoulder)*scale, g_foreExt[hand]*scale);
        }
        if (tracked)
        {
            const auto elbowW = XMVector3TransformCoord(XMVector3TransformCoord(V(g_suit.pivot[j+1]),pose[j+1]),world);
            const auto wristW = XMVector3TransformCoord(XMVector3TransformCoord(V(g_suit.pivot[j+2]),pose[j+1]),world);
            const auto axis = Unit(wristW-elbowW,along);
            static bool loggedLeftFlex = false;
            if (!loggedLeftFlex && hand == 0 && roll > 1.f)
            {
                const auto shoulderW = XMVector3TransformCoord(shoulder+shoulderTravel,world);
                const float cosine = Dot(Unit(elbowW-shoulderW,axis),axis);
                if (cosine <= 0.f)
                {
                    VR_LOG_INFO("Hazmat avatar: raised left elbow bent %.0f degrees with the wrist at the glove.",
                                XMConvertToDegrees(std::acos(std::clamp(cosine,-1.f,1.f))));
                    loggedLeftFlex = true;
                }
            }
        }
        if (tracked)
        {
            const auto aim = XMVector3Normalize(XMVector3TransformNormal(V(pointing),inv));
            const auto palmUp = XMVector3Normalize(XMVector3TransformNormal(V(up),inv));
            const auto bind = Basis(-g_XMIdentityR1,hand ? g_XMIdentityR0 : -g_XMIdentityR0);
            const auto handBasis = Basis(aim,palmUp);
            pose[j+2] = At(V(g_suit.pivot[j+2]),XMMatrixTranspose(bind)*handBasis,target);
        }
    }
    return true;
}

// Neutral grey vertex lighting only: the texels keep their own colour. The
// game's skinned materials draw texture x vertex colour x 2 (MODULATE2X).
// olive: the grey suit fabric and gear (Body_A, Gear_A) are lit with a light
// that takes out their blue cast and leans a little olive (BodyOlive).

void Skin(Part& part, const Pose& pose, FXMMATRIX modelView, bool olive)
{
    const auto light = XMVector3Normalize(XMVectorSet(-.35f,.8f,-.5f,0));
    const float brightness = GetConfig().bodyBrightness;
    const float amount = olive ? GetConfig().bodyOlive : 0.f;
    const float tint[3] = {1.f - .03f*amount, 1.f, 1.f - .17f*amount};
    for (size_t i = 0; i < part.skin.size(); ++i)
    {
        const SkinVertex& v = part.skin[i];
        const auto& a = pose[v.joint[0]];
        const auto& b = pose[v.joint[1]];
        auto p = V(v.position);
        const auto n = V(v.normal);
        const int fs = v.joint[0] == LeftForearm || v.joint[1] == LeftForearm ? 0 :
                       v.joint[0] == RightForearm || v.joint[1] == RightForearm ? 1 : -1;
        if (fs >= 0 && g_foreExt[fs] > 0)
        {
            const int fore = fs ? RightForearm : LeftForearm;
            const auto elbowB = V(g_suit.pivot[fore]);
            const auto axisB = XMVector3Normalize(V(g_suit.pivot[fore+1])-elbowB);
            p += axisB*ExtendAt(fs,Dot(p-elbowB,axisB));
        }
        auto& out = part.posed[i];
        XMStoreFloat3(&out.position, XMVectorLerp(XMVector3TransformCoord(p,b),XMVector3TransformCoord(p,a),v.weight));
        const auto normal = Unit(XMVectorLerp(XMVector3TransformNormal(n,b),XMVector3TransformNormal(n,a),v.weight),
                                 g_XMIdentityR1);
        const float shade = brightness*(.13f + .17f*std::max(0.f,Dot(normal,light)));
        DWORD rgb[3];
        for (int c = 0; c < 3; ++c)
            rgb[c] = static_cast<DWORD>(std::clamp(shade*tint[c],0.f,1.f)*255.f);
        out.color = D3DCOLOR_XRGB(rgb[0],rgb[1],rgb[2]);
        // Sphere-map lookup from the camera-space normal, as the game's
        // D3DTSS_TCI_CAMERASPACENORMAL environment stage does.
        const auto viewNormal = Unit(XMVector3TransformNormal(normal,modelView),g_XMIdentityR2);
        out.env = {.5f+.5f*XMVectorGetX(viewNormal), .5f-.5f*XMVectorGetY(viewNormal)};
        out.uv = v.uv;
    }
}

// An armed wrist sleeve, rebuilt this frame: from inside the gold plating's wrist
// edge, rigid with the forearm (no twist), along a smooth curve to kSleeveInto cm
// inside the game's glove. It stretches as far as the glove goes, so no hole opens.
std::array<bool,2> g_sleeveDrawn{};
void BuildSleeve(int s, const Pose& pose, FXMMATRIX modelView)
{
    g_sleeveDrawn[s] = false;
    const Suit::Sleeve& sl = g_suit.sleeve[s];
    const SleeveEnd& se = g_sleeveEnd[s];
    Part& part = g_suit.sleevePart[s];
    if (!se.valid || sl.radius <= 0 || sl.uv.size() != kSleeveRings*kSleeveSegs) return;
    const int fore = s ? RightForearm : LeftForearm;
    const auto& m = pose[fore];
    const auto elbowB = V(g_suit.pivot[fore]), wristB = V(g_suit.pivot[fore+1]);
    const auto axisB = XMVector3Normalize(wristB-elbowB);
    // On the forearm's real centre there (not the joint line), rigid with the forearm.
    const auto start = XMVector3TransformCoord(elbowB+axisB*(sl.start+ExtendAt(s,sl.start))+XMLoadFloat3(&sl.centre),m);
    const auto dirStart = XMVector3Normalize(XMVector3TransformNormal(axisB,m));
    auto dirEnd = V(se.dir);
    if (Dot(dirEnd,dirEnd) < .5f) dirEnd = dirStart;
    const auto end = V(se.end)+dirEnd*kSleeveInto;
    const float span = Length(end-start);
    if (span < .5f || span > 70.f) return;
    // Radial frame from the forearm's bind frame (rigid with it).
    auto u = XMVector3Normalize(XMVector3TransformNormal(-g_XMIdentityR2-axisB*Dot(-g_XMIdentityR2,axisB),m));
    Pose flat;
    flat.fill(XMMatrixIdentity());
    part.skin.resize(sl.uv.size());
    XMVECTOR prevTangent = dirStart;
    for (int r = 0; r < kSleeveRings; ++r)
    {
        const float t = static_cast<float>(r)/(kSleeveRings-1);
        // Cubic Hermite from the forearm into the glove.
        const float h00 = 2*t*t*t-3*t*t+1, h10 = t*t*t-2*t*t+t, h01 = -2*t*t*t+3*t*t, h11 = t*t*t-t*t;
        const auto centre = start*h00 + dirStart*(span*h10) + end*h01 + dirEnd*(span*h11);
        const float d00 = 6*t*t-6*t, d10 = 3*t*t-4*t+1, d01 = -6*t*t+6*t, d11 = 3*t*t-2*t;
        const auto tangent = Unit(start*d00 + dirStart*(span*d10) + end*d01 + dirEnd*(span*d11),prevTangent);
        prevTangent = tangent;
        // Carry the radial frame along without twisting.
        u = Unit(u-tangent*Dot(u,tangent),XMVector3Cross(tangent,g_XMIdentityR0));
        const auto w = XMVector3Cross(tangent,u);
        // Starts at the forearm's own thickness (sealing its open wrist end), then
        // narrows to kSleeveSize of it (user: 30% smaller) and eases into the glove.
        // Starts at the forearm's narrowest radius there (inside the gold and the suit's
        // wrist end all round, so nothing sticks out), narrowing to kSleeveSize of its
        // average radius and easing into the glove.
        const float blend = std::clamp(t/.4f,0.f,1.f), ease = blend*blend*(3.f-2.f*blend);
        // Starts at the forearm's own (average) size, closing its open end all round (user, Dec 8:
        // seamless left cuff - starting at the narrowest radius left a step at the forearm's end).
        const float startR = kForearmThick*.95f*sl.radius, sizeR = kForearmThick*kSleeveSize*1.04f*sl.radius;
        const float radius = startR + (sizeR-startR)*ease - sizeR*.24f*t*t;
        for (int k = 0; k < kSleeveSegs; ++k)
        {
            const float a = XM_2PI*k/kSleeveSegs;
            const auto n = u*std::cos(a)+w*std::sin(a);
            SkinVertex& v = part.skin[r*kSleeveSegs+k];
            XMStoreFloat3(&v.position,centre+n*radius);
            XMStoreFloat3(&v.normal,n);
            v.uv = sl.uv[r*kSleeveSegs+k];
            v.weight = 1.f;
            v.joint[0] = v.joint[1] = Pelvis;
        }
    }
    Skin(part,flat,modelView,true);
    g_sleeveDrawn[s] = true;
}

// Project the two closed leaves from FP_PLR_HUMAN_BIND lists 2/3 onto
// the plane of the opening. Its long edges run at dx/dz = -0.086.
// In this frame the leaves span x=-2.84..2.71, z=-6.80..6.83 cm.
// WPN_SCN_BINDPOSE list 8 puts the compartment floor at y=5.2 cm.
XMFLOAT3 OpeningPoint(FXMVECTOR p)
{
    const float x = XMVectorGetX(p)+29.71f, z = XMVectorGetZ(p)+55.94f;
    return {x+.086f*z,XMVectorGetY(p),z-.086f*x};
}

// Clip each animated triangle at the rim and floor. A door can rotate
// right through the gold shell, so normal depth testing alone can't hide
// its outside edge. Keep the original UVs, light and reflection at the cut.
void ClipScannerCover(const Part& door, FXMMATRIX toBind, Part& visible)
{
    struct Point { XMFLOAT3 local; RenderVertex v; };
    constexpr XMFLOAT4 planes[] = {
        {0,1,0,-5.2f}, {1,0,0,2.86f}, {-1,0,0,2.73f}, {0,0,1,6.85f}, {0,0,-1,6.85f},
        {1,0,1,9.12f}, {1,0,-1,9.12f}, {-1,0,1,9.f}, {-1,0,-1,9.f}
    };
    auto interpolate = [](const Point& a, const Point& b, float t)
    {
        Point p;
        XMStoreFloat3(&p.local,XMVectorLerp(V(a.local),V(b.local),t));
        XMStoreFloat3(&p.v.position,XMVectorLerp(V(a.v.position),V(b.v.position),t));
        XMStoreFloat2(&p.v.uv,XMVectorLerp(XMLoadFloat2(&a.v.uv),XMLoadFloat2(&b.v.uv),t));
        XMStoreFloat2(&p.v.env,XMVectorLerp(XMLoadFloat2(&a.v.env),XMLoadFloat2(&b.v.env),t));
        p.v.color = 0xff000000u;
        for (unsigned shift : {0u,8u,16u})
        {
            const float ca = float((a.v.color>>shift)&255u), cb = float((b.v.color>>shift)&255u);
            p.v.color |= DWORD(ca+(cb-ca)*t+.5f)<<shift;
        }
        return p;
    };
    visible.posed.clear();
    visible.indices.clear();
    visible.armedTriangles = 0;
    // Both retail leaves are fingerprinted at load (117 and 111 vertices).
    std::array<XMFLOAT3,117> points;
    if (door.posed.size()>points.size()) return;
    for (size_t i=0;i<door.posed.size();++i)
        points[i] = OpeningPoint(XMVector3TransformCoord(V(door.posed[i].position),toBind));
    for (size_t i=0;i<door.indices.size();i+=3)
    {
        // Each half-plane can add at most one corner to a convex polygon.
        Point buffers[2][3+std::size(planes)];
        Point* in = buffers[0];
        Point* out = buffers[1];
        int count = 3;
        for (int j=0;j<3;++j)
        {
            const WORD index = door.indices[i+j];
            in[j] = {points[index],door.posed[index]};
        }
        for (const auto& plane : planes)
        {
            auto distance = [&](const Point& p) {
                return p.local.x*plane.x+p.local.y*plane.y+p.local.z*plane.z+plane.w;
            };
            int n = 0;
            auto prev = in[count-1];
            float from = distance(prev);
            for (int j=0;j<count;++j)
            {
                const float to = distance(in[j]);
                if ((from<0.f && to>0.f) || (to<0.f && from>0.f))
                    out[n++] = interpolate(prev,in[j],from/(from-to));
                if (to>=0.f) out[n++] = in[j];
                prev = in[j];
                from = to;
            }
            count = n;
            if (count<3) break;
            std::swap(in,out);
        }
        if (count<3) continue;
        const WORD first = static_cast<WORD>(visible.posed.size());
        for (int j=0;j<count;++j) visible.posed.push_back(in[j].v);
        for (int j=2;j<count;++j)
            visible.indices.insert(visible.indices.end(),{first,static_cast<WORD>(first+j-1),static_cast<WORD>(first+j)});
    }
    visible.armedTriangles = static_cast<UINT>(visible.indices.size()/3);
}

void FitCompartment(FXMMATRIX world, CXMMATRIX modelView)
{
    const auto inv = XMMatrixInverse(nullptr,world);
    const auto mount = g_scannerSleeve.bone[0]*inv;
    const auto toBind = XMMatrixInverse(nullptr,mount);
    // In PRELOAD arm bind space the opening spans z=-63..-49. SEARCH
    // WPN_SCN_BINDPOSE lists 8 and 12 put the floor at y=5.2 cm. Seat the
    // thicker suit beneath it. Apply the same fit to shared fabric/plate edges.
    auto seat = [&](Part& part, bool cuff)
    {
        for (size_t i=0;i<part.posed.size();++i)
        {
            const auto& bone = part.skin[i].joint;
            if (!cuff && bone[0]!=LeftForearm && bone[1]!=LeftForearm) continue;
            auto& p = part.posed[i].position;
            const auto local = XMVector3TransformCoord(V(p),toBind);
            const float z = XMVectorGetZ(local);
            // The low side of the gold rim descends to y=2.6. Tuck the
            // shoulder of the plate below that lip as well as the floor.
            const float limit = 3.8f-1.7f*std::clamp((XMVectorGetX(local)+29.f)/3.f,0.f,1.f);
            if (z>=-66.f && z<=-42.f && XMVectorGetY(local)>limit)
                XMStoreFloat3(&p,XMVector3TransformCoord(XMVectorSetY(local,limit),mount));
        }
    };
    // Body_A, Team_Yellow and Gear_A all contribute to the left forearm.
    for (int i=0;i<3;++i) seat(g_suit.parts[i],false);
    seat(g_suit.scannerTrim,false);
    seat(g_suit.gold,false);
    if (g_sleeveDrawn[0]) seat(g_suit.sleevePart[0],true);
    Pose rigid;
    for (size_t i=0;i<g_suit.compartment.size();++i)
    {
        if (i && !g_scannerSleeve.cover[i-1]) continue;
        rigid[Pelvis] = g_scannerSleeve.bone[i]*inv;
        Skin(g_suit.compartment[i],rigid,modelView,i!=0);
        if (i) ClipScannerCover(g_suit.compartment[i],toBind,g_suit.visibleCovers[i-1]);
    }
}

// The separate helmet normally closes the neck opening. Fit a dark fabric
// seal just inside its mounting ring so looking down cannot expose the legs
// through the inside of the chest plate.
bool DrawCollar(IDirect3DDevice9* device)
{
    constexpr int sides = 24;
    static const auto vertices = [] {
        std::array<RenderVertex, sides*9> mesh{};
        for (int i = 0; i < sides; ++i)
        {
            RenderVertex bottom[2], top[2];
            for (int k = 0; k < 2; ++k)
            {
                const float a = static_cast<float>(i+k)*XM_2PI/sides;
                const float x = std::cos(a), z = std::sin(a);
                bottom[k] = {{19.f*x,150.f,13.f*z},0xff292e30,{}};
                top[k] = {{11.f*x,161.f+2.f*z,9.f*z},0xff3d4141,{}};
            }
            const RenderVertex strip[] = {bottom[0],bottom[1],top[0], top[0],bottom[1],top[1],
                                          top[0],top[1],{{0,162.f,0},0xff363a3b,{}}};
            std::copy(std::begin(strip),std::end(strip),mesh.begin()+9*i);
        }
        return mesh;
    }();
    device->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
    device->SetPixelShader(nullptr);
    device->SetTexture(0,nullptr);
    device->SetTexture(1,nullptr);
    device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG2);
    device->SetTextureStageState(0,D3DTSS_COLORARG2,D3DTA_DIFFUSE);
    device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);
    device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_DIFFUSE);
    device->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_DISABLE);
    device->SetTextureStageState(1,D3DTSS_ALPHAOP,D3DTOP_DISABLE);
    return SUCCEEDED(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,sides*3,vertices.data(),sizeof(RenderVertex)));
}

// The game's material stages for a part (pc_Diff_PerPixelEnv and the plain
// diffuse path): reflective = texture + texture.alpha x hazmat_enviro, then
// x vertex light x 2; plain = texture x vertex light x 2; lights = texture.
void SetMaterial(IDirect3DDevice9* device, const Part& part)
{
    const bool env = part.reflective && g_suit.enviro;
    device->SetTexture(0,part.texture.Get());
    device->SetTexture(1,env ? g_suit.enviro.Get() : nullptr);
    device->SetTextureStageState(0,D3DTSS_COLOROP,part.selfLit ? D3DTOP_SELECTARG1 :
                                 env ? D3DTOP_SELECTARG1 : D3DTOP_MODULATE2X);
    device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);
    device->SetTextureStageState(0,D3DTSS_COLORARG2,D3DTA_DIFFUSE);
    device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);
    device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE);
    if (!env)
    {
        device->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_DISABLE);
        device->SetTextureStageState(1,D3DTSS_ALPHAOP,D3DTOP_DISABLE);
        return;
    }
    device->SetTextureStageState(1,D3DTSS_TEXCOORDINDEX,1);
    device->SetTextureStageState(1,D3DTSS_TEXTURETRANSFORMFLAGS,D3DTTFF_DISABLE);
    device->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_MODULATEALPHA_ADDCOLOR);
    device->SetTextureStageState(1,D3DTSS_COLORARG1,D3DTA_CURRENT);
    device->SetTextureStageState(1,D3DTSS_COLORARG2,D3DTA_TEXTURE);
    device->SetTextureStageState(1,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);
    device->SetTextureStageState(1,D3DTSS_ALPHAARG1,D3DTA_CURRENT);
    device->SetTextureStageState(2,D3DTSS_TEXCOORDINDEX,0);
    device->SetTextureStageState(2,D3DTSS_COLOROP,D3DTOP_MODULATE2X);
    device->SetTextureStageState(2,D3DTSS_COLORARG1,D3DTA_CURRENT);
    device->SetTextureStageState(2,D3DTSS_COLORARG2,D3DTA_DIFFUSE);
    device->SetTextureStageState(2,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);
    device->SetTextureStageState(2,D3DTSS_ALPHAARG1,D3DTA_CURRENT);
    device->SetTextureStageState(3,D3DTSS_COLOROP,D3DTOP_DISABLE);
    device->SetTextureStageState(3,D3DTSS_ALPHAOP,D3DTOP_DISABLE);
}

bool DrawPart(IDirect3DDevice9* device, const Part& part, UINT first, UINT count, const WORD* indices = nullptr)
{
    return count == 0 || SUCCEEDED(device->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST,0,
        static_cast<UINT>(part.posed.size()),count,indices ? indices : part.indices.data()+3*first,D3DFMT_INDEX16,
        part.posed.data(),sizeof(RenderVertex)));
}

bool DrawParts(IDirect3DDevice9* device, SetTransform transform, const D3DMATRIX& world,
               const D3DMATRIX& view, const D3DMATRIX& proj, const bool fallbackHands[2])
{
    // These are already this eye's matrices. Submit through the original
    // SetTransform entry point so the stereo camera is applied exactly once.
    if (FAILED(transform(device,D3DTS_WORLD,&world)) || FAILED(transform(device,D3DTS_VIEW,&view)) ||
        FAILED(transform(device,D3DTS_PROJECTION,&proj)) || FAILED(device->SetVertexShader(nullptr)) ||
        FAILED(device->SetPixelShader(nullptr)) ||
        FAILED(device->SetFVF(D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX2))) return false;
    device->SetRenderState(D3DRS_LIGHTING,FALSE);
    device->SetRenderState(D3DRS_VERTEXBLEND,D3DVBF_DISABLE);
    device->SetRenderState(D3DRS_INDEXEDVERTEXBLENDENABLE,FALSE);
    device->SetRenderState(D3DRS_CLIPPLANEENABLE,0);
    device->SetRenderState(D3DRS_CLIPPING,TRUE);
    device->SetRenderState(D3DRS_ZENABLE,D3DZB_TRUE);
    device->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
    device->SetRenderState(D3DRS_ZFUNC,D3DCMP_LESSEQUAL);
    device->SetRenderState(D3DRS_DEPTHBIAS,0);
    device->SetRenderState(D3DRS_SLOPESCALEDEPTHBIAS,0);
    device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
    device->SetRenderState(D3DRS_STENCILENABLE,FALSE);
    device->SetRenderState(D3DRS_SCISSORTESTENABLE,FALSE);
    device->SetRenderState(D3DRS_FOGENABLE,FALSE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);
    device->SetRenderState(D3DRS_COLORWRITEENABLE,0xf);
    device->SetTextureStageState(0,D3DTSS_TEXCOORDINDEX,0);
    device->SetTextureStageState(0,D3DTSS_TEXTURETRANSFORMFLAGS,D3DTTFF_DISABLE);
    device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_MODULATE);
    device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);
    device->SetTextureStageState(0,D3DTSS_COLORARG2,D3DTA_DIFFUSE);
    device->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);
    device->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE);
    device->SetTextureStageState(0,D3DTSS_RESULTARG,D3DTA_CURRENT);
    device->SetTextureStageState(1,D3DTSS_COLOROP,D3DTOP_DISABLE);
    device->SetTextureStageState(1,D3DTSS_ALPHAOP,D3DTOP_DISABLE);
    device->SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_WRAP);
    device->SetSamplerState(0,D3DSAMP_ADDRESSV,D3DTADDRESS_WRAP);
    device->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);
    device->SetSamplerState(0,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
    device->SetRenderState(D3DRS_SRCBLEND,D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND,D3DBLEND_INVSRCALPHA);
    device->SetRenderState(D3DRS_BLENDOP,D3DBLENDOP_ADD);
    device->SetSamplerState(1,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);
    device->SetSamplerState(1,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
    device->SetSamplerState(1,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);
    device->SetSamplerState(1,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
    // Parts, then the gold plates, then the two wrist sleeves.
    const size_t extra = 3;
    const bool pairedLongGuns = !wheel::Unarmed() && (gamestate::HoldsWeaponType("Dual SMP Rifles") ||
                                                   gamestate::HoldsWeaponType("Dual Shotguns"));
    const auto& leftSleeve = g_suit.leftPlateBodyIndices;
    const UINT leftTriangles = static_cast<UINT>(leftSleeve.size()/3);
    static bool logged = false;
    if (pairedLongGuns && leftTriangles && !logged)
    {
        logged = true;
        VR_LOG_INFO("Hazmat avatar: the left sleeve uses its original fabric beside the left-hand weapon.");
    }
    for (size_t i = 0; i < g_suit.parts.size()+extra; ++i)
    {
        const size_t n = g_suit.parts.size();
        const Part& part = i < n ? g_suit.parts[i] : i == n ? g_suit.gold : g_suit.sleevePart[i-n-1];
        if (i > n && (!g_sleeveDrawn[i-n-1] || fallbackHands[i-n-1])) continue;
        // Normal gameplay uses the game's gloves. Only on death, when a native
        // glove is no longer drawn, restore that side's original suit glove and heel.
        const UINT first = pairedLongGuns && i == n ? leftTriangles : 0;
        device->SetRenderState(D3DRS_ALPHABLENDENABLE,i == 3); // lettering decal only
        SetMaterial(device,part);
        if (FAILED(device->SetPixelShader(nullptr))) return false;
        if (i==2 && ScannerSleeveActive())
        {
            const auto& gear = g_suit.scannerGearIndices;
            const auto& trim = g_suit.scannerTrim;
            if (!DrawPart(device,part,0,static_cast<UINT>(gear.size()/3),gear.data())) return false;
            SetMaterial(device,g_suit.gold);
            if (!DrawPart(device,trim,0,trim.armedTriangles)) return false;
            SetMaterial(device,part);
        }
        else if (!DrawPart(device,part,first,part.armedTriangles-first)) return false;
        if (i < n && (fallbackHands[0] || fallbackHands[1])) {
            std::vector<WORD> missing;
            for (size_t t=size_t(part.armedTriangles)*3;t+2<part.indices.size();t+=3) {
                const WORD* v=part.indices.data()+t;
                const float x=part.skin[v[0]].position.x+part.skin[v[1]].position.x+part.skin[v[2]].position.x;
                if (fallbackHands[x>0.f ? 1 : 0]) missing.insert(missing.end(),v,v+3);
            }
            if (!missing.empty() && !DrawPart(device,part,0,static_cast<UINT>(missing.size()/3),missing.data())) return false;
        }
        if (pairedLongGuns && i == 0 && leftTriangles && !DrawPart(device,part,0,leftTriangles,leftSleeve.data())) return false;
    }
    if (ScannerSleeveActive())
    {
        device->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
        for (size_t i=0;i<g_suit.compartment.size();++i)
        {
            if (i && !g_scannerSleeve.cover[i-1]) continue;
            const auto& part = i ? g_suit.visibleCovers[i-1] : g_suit.compartment[0];
            SetMaterial(device,g_suit.compartment[i]);
            if (!DrawPart(device,part,0,part.armedTriangles)) return false;
        }
    }
    return DrawCollar(device);
}
} // namespace

// Same calibration as MakePose, in the raw controller frame used by the
// saved gloves. The armed right controller already includes the pullback.
void RestingWrist(int hand, float local[3])
{
    LoadWrists();
    const auto& wrist = g_wrist[hand];
    std::memcpy(local, wrist.local, sizeof(wrist.local));
    if (hand == 0) local[0] += GetConfig().leftHandShift;
    else if (wrist.samples) local[2] -= kWeaponGripPullback;
}

bool RecentlyDrawn()
{
    return g_lastDraw && stereo::FrameNumber()-g_lastDraw <= 2;
}

namespace {
bool ScannerBone(const D3DMATRIX& source, XMMATRIX& m)
{
    XMFLOAT4X4 data;
    std::memcpy(&data,&source,sizeof(data));
    m = XMLoadFloat4x4(&data);
    return !XMMatrixIsNaN(m) && !XMMatrixIsInfinite(m) &&
           std::abs(Length(m.r[0])-1.f)<.05f && std::abs(Length(m.r[1])-1.f)<.05f &&
           std::abs(Length(m.r[2])-1.f)<.05f && std::abs(Dot(XMVector3Cross(m.r[0],m.r[1]),m.r[2])-1.f)<.05f;
}
}

// The device can draw before the sleeve. Latch one displacement for the
// whole eye, using at most the previous eye's direction during that ordering.
// Never carry it across a gap in the animation or into the tracked-arm mode.
void ScannerMountOffset(float world[3])
{
    constexpr float towardElbow = 2.f; // cm from the original v0.1.143 position
    const auto frame = stereo::FrameNumber();
    if (frame!=g_mountOffset.frame)
    {
        g_mountOffset = {frame,{}};
        if (g_scannerSleeve.useSuit && frame-g_scannerSleeve.frame<=1 && !GetConfig().scannerForearm)
        {
            const auto back = Unit(V(g_scannerSleeve.elbow)-V(g_scannerSleeve.wrist),XMVectorZero());
            XMStoreFloat3(&g_mountOffset.world,back*towardElbow);
        }
    }
    std::memcpy(world,&g_mountOffset.world,3*sizeof(float));
}

bool UseScannerSleeve(const D3DMATRIX* forearmWorld)
{
    const auto frame = stereo::FrameNumber();
    // Repeated material passes for one sleeve must all make the same choice.
    if (g_scannerSleeve.frame == frame) return g_scannerSleeve.useSuit;
    g_scannerSleeve = {};
    g_scannerSleeve.frame = frame;
    float head[3], forward[3];
    D3DMATRIX view, proj, local;
    auto& m = g_scannerSleeve.bone[0];
    if (!g_ready || !g_suit.compartmentReady || !RecentlyDrawn() || !forearmWorld || !ScannerBone(*forearmWorld,m) ||
        !stereo::GetBodyFrame(head,forward) || !stereo::GetEyeFrame(&view,&proj,&local) ||
        !(Length(XMVector3TransformCoord(V(g_suit.scannerElbow),m)-V(head)) < 140.f))
    {
        static bool warned = false;
        if (!warned) VR_LOG_WARN("Scanner: suit or animated forearm unavailable this eye. Keeping the original sleeve.");
        warned = true;
        return false;
    }
    XMStoreFloat3(&g_scannerSleeve.elbow,XMVector3TransformCoord(V(g_suit.scannerElbow),m));
    XMStoreFloat3(&g_scannerSleeve.wrist,XMVector3TransformCoord(V(g_suit.scannerWrist),m));
    XMStoreFloat3(&g_scannerSleeve.outside,-m.r[0]);
    g_scannerSleeve.useSuit = true;
    // Move only the gold rim here. The covers already arrive in the shifted
    // device frame. The wrist and elbow targets above remain unchanged.
    float shift[3];
    ScannerMountOffset(shift);
    m.r[3] += V(shift);
    return true;
}

bool UseScannerCover(unsigned side, const D3DMATRIX& coverWorld)
{
    if (side>1 || !ScannerSleeveActive()) return false;
    if (g_scannerSleeve.cover[side]) return true;
    auto& m = g_scannerSleeve.bone[side+1];
    // Plate01/02 share a pivot at (-29.71,3.24,-55.94) in FP_PLR_HUMAN_BIND.
    const auto hinge = XMVectorSet(-29.71f,3.24f,-55.94f,1.f);
    if (!ScannerBone(coverWorld,m) ||
        !(Length(XMVector3TransformCoord(hinge,m)-XMVector3TransformCoord(hinge,g_scannerSleeve.bone[0]))<25.f))
    {
        static bool warned = false;
        if (!warned) VR_LOG_WARN("Scanner: unexpected hinge pose. Keeping the native cover.");
        warned = true;
        return false;
    }
    g_scannerSleeve.cover[side] = true;
    return true;
}

// Made on first use, not with the suit (user test Dec 8: the gloves were light grey for a
// moment after decontamination - the first glove draws came before the suit had loaded).
namespace { ComPtr<IDirect3DTexture9> gloveDiffuse; bool gloveAttempted; }
IDirect3DTexture9* GloveTexture(IDirect3DDevice9* device)
{
    if (!gloveAttempted && device)
    {
        gloveAttempted=true;
        const auto path=ExeDirectory()+L"\\PRELOAD.000";
        std::unique_ptr<FILE, decltype(&std::fclose)> file(_wfopen(path.c_str(),L"rb"), &std::fclose);
        Bytes pixels;
        if (file && ReadEntry(file.get(),{5385511,32800,0x41EA4F22},pixels))
            MakeTexture(device,pixels,gloveDiffuse);
        VR_LOG_INFO("Gloves: retail human hand diffuse 001 %s.",gloveDiffuse ? "loaded" : "unavailable");
    }
    return gloveDiffuse.Get();
}

namespace {
struct GrenadeArt
{
    std::vector<sight::ItemVertex> triangles;
    ComPtr<IDirect3DTexture9> texture;
    std::vector<sight::ItemVertex> core;
    ComPtr<IDirect3DTexture9> coreTexture;
    bool attempted = false;
};
GrenadeArt grenades[2];

bool LoadGrenade(IDirect3DDevice9* device, int slot, GrenadeArt& art)
{
    // Verified PRELOAD PC rigid_geom. Offsets are relative to the 20-byte header.
    constexpr Entry models[] = {{9976639,3776,0x05007001},{10002231,24280,0x887CBB4A}};
    constexpr Entry maps[] = {{7628583,16416,0xAAE3FFB6},{7677831,65568,0x6AC7D519}};
    struct List { int indices, indexCount, vertices, vertexCount; };
    constexpr List frag[] = {{1248,144,1536,55}};
    // JumpingBeanProjectile.cpp:146 selects WPN_GRAV_Missle's Shell mesh.
    // PRELOAD entry +20+352 is its box, submeshes 0..2. The second mesh
    // is the later flight animation and must not be visible on the belt.
    constexpr List bean[] = {{2912,252,3424,186},{10144,36,10240,18},{10912,126,11168,72}};
    const auto path = ExeDirectory() + L"\\PRELOAD.000";
    std::unique_ptr<FILE, decltype(&std::fclose)> file(_wfopen(path.c_str(),L"rb"), &std::fclose);
    Bytes mesh, pixels;
    if (!file || !ReadEntry(file.get(),models[slot],mesh) || !ReadEntry(file.get(),maps[slot],pixels) ||
        !MakeTexture(device,pixels,art.texture)) return false;
    const int box=slot ? 20+352 : 20;
    const float size=slot ? .445f : 1.f; // Keep the prior hand-sized footprint of the alien prop.
    float centre[3];
    for (int k=0;k<3;++k)
        centre[k]=.5f*(Read<float>(mesh,box+4*k)+Read<float>(mesh,box+16+4*k));
    if (slot && (!ReadEntry(file.get(),{7743399,16416,0x33C3AD9F},pixels) ||
                 !MakeTexture(device,pixels,art.coreTexture))) return false;
    const List* lists = slot ? bean : frag;
    for (int part=0;part<(slot?3:1);++part)
    {
        const auto& list=lists[part];
        auto& vertices=slot && part==2 ? art.core : art.triangles;
        for (int i=0;i<list.indexCount;++i)
        {
            const auto index=Read<WORD>(mesh,20+list.indices+2*i);
            if (index>=list.vertexCount) return false;
            const int at=20+list.vertices+36*index;
            const DWORD shade=static_cast<DWORD>(255.f*(.78f+.20f*Read<float>(mesh,at+16)));
            vertices.push_back({size*(Read<float>(mesh,at)-centre[0]), size*(Read<float>(mesh,at+4)-centre[1]),
                size*(Read<float>(mesh,at+8)-centre[2]), 0xff000000u|shade*0x010101u, Read<float>(mesh,at+28), Read<float>(mesh,at+32)});
        }
    }
    return true;
}
}

void DrawGrenade(IDirect3DDevice9* device,int slot,const float position[3],const float forward[3],const float up[3])
{
    auto& art=grenades[slot];
    if (!art.attempted)
    {
        art.attempted=true;
        if (!LoadGrenade(device,slot,art)) { art.triangles.clear(); art.core.clear(); }
        VR_LOG_INFO("Grenades: retail %s model %s.",slot?"Jumping Bean":"frag",art.triangles.empty()?"unavailable":"loaded");
    }
    D3DMATRIX world{};
    for (int k=0;k<3;++k)
    {
        world.m[0][k]=up[(k+1)%3]*forward[(k+2)%3]-up[(k+2)%3]*forward[(k+1)%3];
        world.m[1][k]=up[k];
        world.m[2][k]=forward[k];
        world.m[3][k]=position[k];
    }
    world._44=1.f;
    sight::DrawItem(device,world,art.texture.Get(),art.triangles.data(),static_cast<UINT>(art.triangles.size()));
    sight::DrawItem(device,world,art.coreTexture.Get(),art.core.data(),static_cast<UINT>(art.core.size()));
}

IDirect3DPixelShader9* GloveMaterial(IDirect3DDevice9* device)
{
    static bool failed = false;
    if (!g_gloveShader && device && !failed)
    {
        // GloveStyle (user, Dec 10): 2 graphite and black (default), 1 black with graphite accents,
        // 0 the game's own grey hazmat glove texture as it is. The texture is bound on every
        // glove draw (hooks.cpp), so every hand pose looks the same.
        const int style = GetConfig().gloveStyle;
        const DWORD* code = style == 1 ? kGloveShader : style == 0 ? kGlovePlainShader : kGloveOliveShader;
        failed = FAILED(device->CreatePixelShader(code,g_gloveShader.GetAddressOf()));
        if (failed) VR_LOG_INFO("Hazmat avatar: glove shader unavailable; using original materials.");
        else VR_LOG_INFO("Gloves: %s (GloveStyle=%d).", style == 1 ? "black with graphite accents" :
                         style == 0 ? "the game's own grey hazmat glove texture" : "graphite and black", style);
    }
    return g_gloveShader.Get();
}

void Draw(IDirect3DDevice9* device, SetTransform transform)
{
    if (!device || !transform || xr::IsMenuMode() || stereo::CinemaActive() ||
        !(gamestate::Valid() ? gamestate::PlayerHasControl() : stereo::GameArmsShown())) return;
    D3DMATRIX view, proj, local;
    if (!stereo::GetEyeFrame(&view,&proj,&local)) return;
    if (!g_attempted)
    {
        g_attempted = true;
        g_ready = LoadSuit(device);
        if (g_ready)
        {
            if (GloveMaterial(device)) VR_LOG_INFO("Hazmat avatar: using charcoal gloves for both hand poses.");
        }
        VR_LOG_INFO("Hazmat avatar: %s", g_ready ? "loaded Crispy's HOTZONE body equipment and seven suit textures." :
                    "could not load the verified retail responder artwork; skipping the body.");
    }
    if (!g_ready) return;
    // One suit only (user, Dec 8): the one holding the pistol. With a gun the game draws
    // its posed gloves; before the first pickup the mod draws
    // the same gloves in the recorded pistol pose. The suit's own gloves are gone.
    constexpr bool weaponHands = true;
    bool fallbackHands[2]{};
    const bool dying=gamestate::DeathAnimation() && !gamestate::HoldsMutation();
    if (dying) for (int h=0;h<2;++h) {
        float heel[3],axis[3],p[3],f[3],u[3];
        fallbackHands[h]=melee::DeathHandFallback(true,stereo::GetGloveWrist(h,heel,axis),stereo::GetHandWorld(h,p,f,u));
    }
    static bool deathLogged=false;
    if ((fallbackHands[0] || fallbackHands[1]) && !deathLogged) {
        VR_LOG_INFO("Death hands: restored the suit glove on each missing tracked hand."); deathLogged=true;
    } else if (!dying) deathLogged=false;
    Pose pose;
    XMMATRIX world;
    XMVECTOR eye;
    if (!MakePose(pose,world,eye,weaponHands)) return;
    // Only fold away the suit sleeve if the game actually drew its own this eye.
    const bool nativeSleeve = g_scannerSleeve.frame == stereo::FrameNumber() && !g_scannerSleeve.useSuit;
    if (nativeSleeve)
    {
        const auto shoulder = V(g_suit.pivot[LeftArm]);
        const auto fold = XMMatrixScaling(0.f,0.f,0.f) * XMMatrixTranslationFromVector(shoulder) * pose[Chest];
        pose[LeftArm] = pose[LeftForearm] = pose[LeftHand] = fold;
    }
    ComPtr<IDirect3DSurface9> target, back, depth;
    D3DSURFACE_DESC desc;
    if (FAILED(device->GetRenderTarget(0,target.GetAddressOf())) || FAILED(target->GetDesc(&desc)) ||
        FAILED(device->GetDepthStencilSurface(depth.GetAddressOf()))) return;
    if (FAILED(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,back.GetAddressOf())) || target.Get() != back.Get())
    {
        static bool logged = false;
        if (!logged) VR_LOG_INFO("Hazmat avatar: skipped drawing into an intermediate game image.");
        logged = true;
        return;
    }
    D3DMATRIX oldWorld, oldView, oldProjection;
    if (FAILED(device->GetTransform(D3DTS_WORLD,&oldWorld)) || FAILED(device->GetTransform(D3DTS_VIEW,&oldView)) ||
        FAILED(device->GetTransform(D3DTS_PROJECTION,&oldProjection))) return;
    if (!g_state && FAILED(device->CreateStateBlock(D3DSBT_ALL,g_state.GetAddressOf()))) return;
    if (FAILED(g_state->Capture()) || FAILED(device->BeginScene())) return;
    XMFLOAT4X4 viewMatrix;
    std::memcpy(&viewMatrix,&view,sizeof(viewMatrix));
    const XMMATRIX modelView = world*XMLoadFloat4x4(&viewMatrix);
    for (size_t i = 0; i < g_suit.parts.size(); ++i)
        Skin(g_suit.parts[i],pose,modelView,kPartMap[i] == 0 || kPartMap[i] == 2);
    Skin(g_suit.gold,pose,modelView,false);
    if (weaponHands)
        for (int s = 0; s < 2; ++s)
            if (s == 0 && nativeSleeve) g_sleeveDrawn[0] = false;
            else BuildSleeve(s,pose,modelView);
    if (ScannerSleeveActive())
    {
        Skin(g_suit.scannerTrim,pose,modelView,false);
        FitCompartment(world,modelView);
    }
    D3DVIEWPORT9 vp{0,0,desc.Width,desc.Height,0.f,1.f};
    D3DMATRIX modelMatrix;
    XMFLOAT4X4 matrix;
    XMStoreFloat4x4(&matrix,world);
    std::memcpy(&modelMatrix,&matrix,sizeof(modelMatrix));
    const bool ok = SUCCEEDED(device->SetViewport(&vp)) && DrawParts(device,transform,modelMatrix,view,proj,fallbackHands);
    device->EndScene();
    g_state->Apply();
    transform(device,D3DTS_WORLD,&oldWorld);
    transform(device,D3DTS_VIEW,&oldView);
    transform(device,D3DTS_PROJECTION,&oldProjection);
    if (ok)
    {
        g_lastDraw = stereo::FrameNumber();
        if (ScannerSleeveActive())
        {
            static bool logged = false;
            if (!logged) VR_LOG_INFO("Scanner: gold forearm panel meets the recessed rim (wrist cuff %s).",
                                     g_sleeveDrawn[0] ? "joined" : "unavailable");
            logged = true;
            static bool shifted = false;
            if (!shifted && Length(V(g_mountOffset.world))>1.9f)
            {
                shifted = true;
                VR_LOG_INFO("Scanner: shifted the compartment, scanner and emitter 2 cm toward the elbow.");
            }
            static bool covers = false;
            if (!covers && g_scannerSleeve.cover[0] && g_scannerSleeve.cover[1])
            {
                covers = true;
                VR_LOG_INFO("Scanner: both olive doors follow the animation inside the gold opening (%s).",
                            g_suit.enviro ? "hazmat reflections on" : "reflection map unavailable");
            }
            static bool retracted = false;
            if (!retracted && g_scannerSleeve.cover[0] && g_scannerSleeve.cover[1] &&
                !g_suit.visibleCovers[0].armedTriangles && !g_suit.visibleCovers[1].armedTriangles)
            {
                retracted = true;
                VR_LOG_INFO("Scanner: both doors are fully behind the gold rim. No olive door surfaces drawn.");
            }
        }
        static bool logged = false;
        if (!logged)
        {
            logged = true;
            VR_LOG_INFO("Hazmat avatar: drew the suit (the pistol suit: the game's gloves, sealed wrist sleeves).");
        }
    }
    else
    {
        static bool warned = false;
        if (!warned) VR_LOG_WARN("Hazmat avatar: Direct3D could not draw the responder.");
        warned = true;
    }
}

void OnDeviceReset()
{
    g_elbowBend = {};
    for (auto& art : grenades) art = GrenadeArt{};
    gloveDiffuse.Reset(); gloveAttempted=false;
    g_gloveShader.Reset();
    g_state.Reset();
    g_suit = {};
    g_ready = g_attempted = false;
    g_lastDraw = 0;
    g_scannerSleeve = {};
    g_mountOffset = {};
    g_gait = {};
    if (g_wristDirty && g_wristLogged) SaveWrists();
}
} // namespace vr::hazmat
