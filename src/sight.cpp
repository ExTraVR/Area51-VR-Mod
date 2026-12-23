#include "sight.hpp"
#include "reticle.hpp"
#include "scope.hpp"

#include "config.hpp"
#include "focus.hpp"
#include "gamestate.hpp"
#include "hit_shake.hpp"
#include "input.hpp"
#include "mutant_spit.hpp"
#include "xr_session.hpp"
#include "muzzle.hpp"
#include "wheel.hpp"
#include "log.hpp"
#include "stereo.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace vr::sight {
namespace {


// d3deng_draw.cpp: 2D vertices are XYZRHW + colour + one texture coordinate.
constexpr DWORD kFvf2D = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

constexpr DWORD kLaserFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;

IDirect3DStateBlock9* g_state = nullptr;
bool g_hideThisFrame = false;
bool g_loggedLaserFail = false, g_loggedHide = false, g_loggedLockFail = false;
unsigned long g_hidden = 0;

// Row vector times row-major 4x4 (D3D layout)
void Transform(const float p[3], const D3DMATRIX& m, float out[4])
{
    for (int j = 0; j < 4; ++j)
        out[j] = p[0] * m.m[0][j] + p[1] * m.m[1][j] + p[2] * m.m[2][j] + m.m[3][j];
}

D3DMATRIX Multiply(const D3DMATRIX& a, const D3DMATRIX& b)
{
    D3DMATRIX r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + a.m[i][3] * b.m[3][j];
    return r;
}

DWORD Argb(float alpha, int r, int g, int b)
{
    const int a = static_cast<int>(alpha * 255.0f + 0.5f);
    return (static_cast<DWORD>(a < 0 ? 0 : a > 255 ? 255 : a) << 24) | (r << 16) | (g << 8) | b;
}

bool CheckVertices(IDirect3DDevice9* device, UINT startVertex, UINT count);
void NoteReticlePiece(IDirect3DDevice9* device, INT baseVertex, UINT minIndex, UINT numVertices, UINT startIndex,
                      UINT primitiveCount);
void NoteReticleDot(IDirect3DDevice9* device, UINT startVertex);

struct TexVertex
{
    float x, y, z, rhw;
    DWORD color;
    float u, v;
};

// The game's own reticle (hud_Reticle.cpp): the weapon's centre bitmap and the
// four edge pieces around it (the boxy frame: rotated corner brackets, pushed
// out by the aim spread), recorded from its hidden draws every frame and drawn
// again, scaled, where the gun points. The game tints it red while an enemy is
// under it (g_ReticleTargetColor).
struct Piece
{
    IDirect3DBaseTexture9* texture = nullptr;   // AddRef'd
    std::vector<TexVertex> vertices;            // x, y relative to the screen centre
    std::vector<WORD>      indices;
};
std::vector<Piece> g_building, g_shown;
// Keep a relaxed SMP frame on this device. Place it at the current
// shotgun or sniper crosshair position.
std::vector<Piece> g_rifleFrame;
float g_rifleExtent=0.f;
std::vector<Piece> g_smpArt;
bool g_triedSmpArt=false;
// ILLUMIN template #4: 32x32 transparent centre, 8 px offset, 16x32
// HUD_RETICLE_000 edge. hud_Reticle.cpp places four copies around the
// centre for INVEN_WEAPON_SMP. Reuse the live draw path and its 45° turn.
constexpr float kSmpRadius=16.f+8.f, kSmpExtent=kSmpRadius+16.f;
void LoadSmpArt(IDirect3DDevice9* device)
{
    g_triedSmpArt=true;
    auto* edge=focus::LoadGameTexture(device,"HUD_RETICLE_000.XBMP");
    if (!edge) return;
    Piece p;
    p.texture=edge;
    for (int side=0;side<4;++side) {
        const auto first=WORD(p.vertices.size());
        for (int i=0;i<4;++i) {
            const float u=float(i&1), v=float(i>>1);
            float x=16*u-8, y=32*v-16-kSmpRadius;
            for (int n=0;n<side;++n) { const float old=x; x=-y; y=old; }
            p.vertices.push_back({x,y,0,1,0xffffffff,u,v});
        }
        for (int index:{0,1,2,2,1,3}) p.indices.push_back(WORD(first+index));
    }
    g_smpArt.push_back(std::move(p));
    VR_LOG_INFO("Sniper: using the standard rifle's HUD art until its first live frame.");
}
unsigned g_buildFrame = 0, g_shownFrame = 0;
float    g_restExtent = 0.0f;    // the reticle's half-size at rest (no spread), game pixels
unsigned g_enemyFrame = 0;       // last frame the game's reticle was red
IDirect3DTexture9* g_mutantTexture = nullptr;   // HUD_RETICLE_MUTATION.XBMP (managed: survives a reset)
bool g_mutantTried = false;
unsigned long g_mutantDrawn = 0;
MutantX g_mutantX{};
bool     g_loggedReticle = false;
unsigned long g_reticleSprites = 0;

void ReleasePieces(std::vector<Piece>& pieces)
{
    for (Piece& p : pieces)
        if (p.texture)
            p.texture->Release();
    pieces.clear();
}

bool IsEnemyColor(DWORD c)
{
    const int r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    return r > 70 && g < 70 && b < 70;
}

// Saves the game's device state and sets up untextured XYZRHW drawing into the
// back buffer with the game's depth buffer. Opaque: depth-written solid
// geometry (magazines); Alpha: blended, no depth writes (crosshair); Probe:
// depth test only, nothing written (occlusion probes).
enum class Mode { Opaque, Alpha, Probe };
bool BeginOverlay(IDirect3DDevice9* device, const D3DSURFACE_DESC& desc, Mode mode, bool& haveDepth)
{
    if (!g_state && FAILED(device->CreateStateBlock(D3DSBT_ALL, &g_state)))
    {
        if (!g_loggedLaserFail)
        {
            g_loggedLaserFail = true;
            VR_LOG_WARN("Sight: could not create a state block; crosshair and magazines disabled.");
        }
        return false;
    }
    g_state->Capture();

    IDirect3DSurface9* depth = nullptr;
    haveDepth = SUCCEEDED(device->GetDepthStencilSurface(&depth)) && depth;
    if (depth)
        depth->Release();

    D3DVIEWPORT9 viewport = { 0, 0, desc.Width, desc.Height, 0.0f, 1.0f };
    device->SetViewport(&viewport);
    device->SetVertexShader(nullptr);
    device->SetPixelShader(nullptr);
    device->SetFVF(kLaserFvf);
    device->SetTexture(0, nullptr);
    device->SetRenderState(D3DRS_ZENABLE, haveDepth ? D3DZB_TRUE : D3DZB_FALSE);
    const bool opaque = mode == Mode::Opaque;
    device->SetRenderState(D3DRS_ZWRITEENABLE, opaque ? TRUE : FALSE);
    device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, opaque ? FALSE : TRUE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    device->SetRenderState(D3DRS_COLORWRITEENABLE, mode == Mode::Probe ? 0u : 0xFu);
    device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);

    if (FAILED(device->BeginScene()))
    {
        g_state->Apply();
        return false;
    }
    return true;
}

void EndOverlay(IDirect3DDevice9* device)
{
    device->EndScene();
    g_state->Apply();
}

bool BackBufferDesc(IDirect3DDevice9* device, D3DSURFACE_DESC& desc)
{
    IDirect3DSurface9* target = nullptr;
    if (FAILED(device->GetRenderTarget(0, &target)) || !target)
        return false;
    target->GetDesc(&desc);
    target->Release();
    return true;
}

} // namespace

void DrawBoxes(IDirect3DDevice9* device, const Box* boxes, int count)
{
    DrawBoxesEx(device, boxes, count, 255, true, false);
}

void DrawBoxesEx(IDirect3DDevice9* device, const Box* boxes, int count, unsigned alpha, bool depthTest, bool worldSpace)
{
    D3DMATRIX view, proj, worldFromLocal;
    if (!device || count <= 0 || alpha == 0 || !stereo::GetEyeFrame(&view, &proj, &worldFromLocal))
        return;
    if (worldSpace)
    {
        worldFromLocal = {};
        worldFromLocal._11 = worldFromLocal._22 = worldFromLocal._33 = worldFromLocal._44 = 1.0f;
    }
    if (alpha > 255)
        alpha = 255;
    D3DSURFACE_DESC desc;
    if (!BackBufferDesc(device, desc))
        return;
    const D3DMATRIX w2c = Multiply(view, proj);
    const float width = static_cast<float>(desc.Width), height = static_cast<float>(desc.Height);

    // 6 faces: axis, sign; 4 corners each (as a strip-free triangle list: 6 vertices)
    static const int kFaces[6][4] = {
        { 0, 1, 3, 2 }, { 4, 6, 7, 5 },   // -X, +X
        { 0, 4, 5, 1 }, { 2, 3, 7, 6 },   // -Y, +Y (top)
        { 0, 2, 6, 4 }, { 1, 5, 7, 3 },   // -Z, +Z
    };
    static const float kNormals[6][3] = { { -1, 0, 0 }, { 1, 0, 0 }, { 0, -1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 } };
    const float light[3] = { 0.30f, 0.90f, 0.31f };

    LaserVertex vertices[64 * 36];
    int used = 0;
    for (int b = 0; b < count && b < 64; ++b)
    {
        const Box& box = boxes[b];
        const D3DMATRIX world = Multiply(box.localFromBox, worldFromLocal);
        float clip[8][4];
        bool visible = true;
        for (int c = 0; c < 8 && visible; ++c)
        {
            const float p[3] = { (c & 4 ? 0.5f : -0.5f) * box.size[0], (c & 2 ? 0.5f : -0.5f) * box.size[1],
                                 (c & 1 ? 0.5f : -0.5f) * box.size[2] };
            float w[3];
            for (int j = 0; j < 3; ++j)
                w[j] = p[0] * world.m[0][j] + p[1] * world.m[1][j] + p[2] * world.m[2][j] + world.m[3][j];
            Transform(w, w2c, clip[c]);
            visible = clip[c][2] > 0.0f && clip[c][3] > 1.0f;   // in front of the near plane
        }
        if (!visible)
            continue;

        LaserVertex corner[8];
        for (int c = 0; c < 8; ++c)
        {
            const float rhw = 1.0f / clip[c][3];
            corner[c] = { (clip[c][0] * rhw * 0.5f + 0.5f) * width, (0.5f - clip[c][1] * rhw * 0.5f) * height,
                          clip[c][2] * rhw, rhw, 0 };
        }
        for (int f = 0; f < 6; ++f)
        {
            // Face normal in world space
            float n[3];
            for (int j = 0; j < 3; ++j)
                n[j] = kNormals[f][0] * world.m[0][j] + kNormals[f][1] * world.m[1][j] + kNormals[f][2] * world.m[2][j];
            const float len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
            const float lit = len > 0.0f ? (n[0] * light[0] + n[1] * light[1] + n[2] * light[2]) / len : 0.0f;
            const float shade = 0.35f + 0.65f * (lit > 0.0f ? lit : 0.0f);
            const DWORD base = f == 3 ? box.topColor : box.color;
            const int r = static_cast<int>(((base >> 16) & 0xFF) * shade);
            const int gr = static_cast<int>(((base >> 8) & 0xFF) * shade);
            const int bl = static_cast<int>((base & 0xFF) * shade);
            const DWORD color = (static_cast<DWORD>(alpha) << 24) | (r << 16) | (gr << 8) | bl;
            const int* q = kFaces[f];
            const int order[6] = { q[0], q[1], q[2], q[0], q[2], q[3] };
            for (int k = 0; k < 6; ++k)
            {
                vertices[used] = corner[order[k]];
                vertices[used].color = color;
                ++used;
            }
        }
    }
    if (used == 0)
        return;

    bool haveDepth = false;
    if (!BeginOverlay(device, desc, alpha >= 255 ? Mode::Opaque : Mode::Alpha, haveDepth))
        return;
    if (!depthTest)
        device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(used / 3), vertices, sizeof(LaserVertex));
    EndOverlay(device);
}

void DrawShaded(IDirect3DDevice9* device, const ShadedVertex* triangles, int count)
{
    D3DMATRIX view, proj, worldFromLocal;
    if (!device || count < 3 || !stereo::GetEyeFrame(&view, &proj, &worldFromLocal))
        return;
    D3DSURFACE_DESC desc;
    if (!BackBufferDesc(device, desc))
        return;
    const D3DMATRIX w2c = Multiply(view, proj);
    const float width = static_cast<float>(desc.Width), height = static_cast<float>(desc.Height);
    static std::vector<LaserVertex> out;
    out.clear();
    out.reserve(static_cast<size_t>(count));
    for (int t = 0; t + 2 < count; t += 3)
    {
        LaserVertex v[3];
        bool visible = true;
        for (int c = 0; c < 3 && visible; ++c)
        {
            float clip[4];
            Transform(triangles[t + c].p, w2c, clip);
            visible = clip[2] > 0.0f && clip[3] > 1.0f;   // whole triangle in front of the near plane
            if (!visible) break;
            const float rhw = 1.0f / clip[3];
            v[c] = { (clip[0] * rhw * 0.5f + 0.5f) * width, (0.5f - clip[1] * rhw * 0.5f) * height,
                     clip[2] * rhw, rhw, triangles[t + c].color };
        }
        if (visible)
            out.insert(out.end(), v, v + 3);
    }
    if (out.empty())
        return;
    bool haveDepth = false;
    if (!BeginOverlay(device, desc, Mode::Opaque, haveDepth))
        return;
    device->SetRenderState(D3DRS_SHADEMODE, D3DSHADE_GOURAUD);
    device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(out.size() / 3), out.data(), sizeof(LaserVertex));
    EndOverlay(device);
}

void DrawItem(IDirect3DDevice9* device,const D3DMATRIX& world,IDirect3DTexture9* texture,const ItemVertex* vertices,UINT count)
{
    D3DMATRIX view,projection,base;
    D3DSURFACE_DESC desc;
    bool depth=false;
    if (!device || !count || !stereo::GetEyeFrame(&view,&projection,&base) || !BackBufferDesc(device,desc)) return;
    struct Projected { float x,y,z,rhw; DWORD color; float u,v; };
    const auto transform = Multiply(Multiply(world,view),projection);
    std::vector<Projected> projected;
    projected.reserve(count);
    for (UINT i=0;i+2<count;i+=3)
    {
        Projected triangle[3];
        bool inFront = true;
        for (UINT j=0;j<3;++j)
        {
            const auto& v = vertices[i+j];
            const float p[3] = {v.x,v.y,v.z};
            float clip[4];
            Transform(p,transform,clip);
            if (clip[2]<=0.f || clip[3]<=1.f) { inFront=false; break; }
            const float inv = 1.f/clip[3];
            triangle[j] = {(clip[0]*inv*.5f+.5f)*desc.Width,(.5f-clip[1]*inv*.5f)*desc.Height,
                           clip[2]*inv,inv,v.color,v.u,v.v};
        }
        if (inFront) projected.insert(projected.end(),triangle,triangle+3);
    }
    if (projected.empty() || !BeginOverlay(device,desc,Mode::Opaque,depth)) return;
    device->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE|D3DFVF_TEX1);
    device->SetTexture(0,texture);
    device->SetTextureStageState(0,D3DTSS_COLOROP,texture ? D3DTOP_MODULATE : D3DTOP_SELECTARG2);
    device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);
    device->SetTextureStageState(0,D3DTSS_COLORARG2,D3DTA_DIFFUSE);
    device->SetTextureStageState(0,D3DTSS_TEXCOORDINDEX,0);
    device->SetTextureStageState(0,D3DTSS_TEXTURETRANSFORMFLAGS,D3DTTFF_DISABLE);
    const HRESULT draw = device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,static_cast<UINT>(projected.size()/3),
                                                  projected.data(),sizeof(Projected));
    if (FAILED(draw))
    {
        static bool logged = false;
        if (!logged) VR_LOG_WARN("Grenades: the textured item draw failed (0x%08lX).",static_cast<unsigned long>(draw));
        logged = true;
    }
    EndOverlay(device);
}

void DrawSaliva(IDirect3DDevice9* device)
{
    auto& spray=spit::spray;
    const float age=spray.Age(xr::DisplayTimeNs(),stereo::CurrentEye());
    if (age<0) return;
    D3DMATRIX view,proj,base;
    D3DSURFACE_DESC desc;
    if (!device || !stereo::GetEyeFrame(&view,&proj,&base) || !BackBufferDesc(device,desc)) return;
    const auto clipMatrix=Multiply(view,proj);
    const float w=desc.Width*.5f,h=desc.Height*.5f;
    // Two tapered triangles for the thin trail and an eight-sided,
    // translucent bead with a small off-centre specular highlight.
    static LaserVertex verts[spit::Spray::count*30];
    unsigned used=0;
    for (const auto& drop:spray.drops) {
        const float t=age-drop.delay;
        if (t<=0.f || t>=drop.life) continue;
        float point[3],tail[3],a[4],b[4];
        drop.At(spray.origin,t,point);
        drop.At(spray.origin,std::fmax(0.f,t-.012f),tail);
        Transform(point,clipMatrix,a); Transform(tail,clipMatrix,b);
        if (!(a[3]>24 && b[3]>24 && a[2]>0 && a[2]<a[3] && b[2]>0 && b[2]<b[3])) continue;
        const float inv=1.f/a[3],z=a[2]*inv;
        const float x=w*(1.f+a[0]*inv)-.5f,y=h*(1.f-a[1]*inv)-.5f;
        const float tx=w*(1.f+b[0]/b[3])-.5f,ty=h*(1.f-b[1]/b[3])-.5f;
        const float dx=x-tx,dy=y-ty,len=std::sqrt(dx*dx+dy*dy);
        const float radius=std::fmax(.55f,drop.radius*std::fabs(proj._22)*h*inv);
        const float opacity=std::fmin(1.f,(drop.life-t)*12.f)*std::fmin(1.f,(a[3]-24.f)/20.f);
        const DWORD rim=Argb(.42f*opacity,160,207,211),light=Argb(.98f*opacity,245,255,252);
        if (len>radius) {
            const float ox=dy/len*radius*.78f,oy=-dx/len*radius*.78f;
            const LaserVertex end{tx,ty,b[2]/b[3],1.f/b[3],0x00B4D7D9};
            const LaserVertex centre{x,y,z,inv,Argb(.68f*opacity,204,231,234)};
            verts[used++]=end; verts[used++]=centre; verts[used++]={x+ox,y-oy,z,inv,rim};
            verts[used++]=end; verts[used++]=centre; verts[used++]={x-ox,y+oy,z,inv,rim};
        }
        constexpr float ring[9][2]={{1,0},{.707f,.707f},{0,1},{-.707f,.707f},{-1,0},
                                    {-.707f,-.707f},{0,-1},{.707f,-.707f},{1,0}};
        for (int i=0;i<8;++i) {
            verts[used++]={x-radius*.25f,y-radius*.32f,z,inv,light};
            for (int j=i;j<=i+1;++j)
                verts[used++]={x+radius*ring[j][0],y+radius*ring[j][1],z,inv,rim};
        }
    }
    bool depth=false;
    if (!used || !BeginOverlay(device,desc,Mode::Alpha,depth)) return;
    if (depth) device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,used/3,verts,sizeof(LaserVertex));
    EndOverlay(device);
}

void DrawSpheres(IDirect3DDevice9* device, const Sphere* spheres, int count)
{
    D3DMATRIX view, proj, worldFromLocal;
    if (!device || count <= 0 || !stereo::GetEyeFrame(&view, &proj, &worldFromLocal))
        return;
    D3DSURFACE_DESC desc;
    if (!BackBufferDesc(device, desc))
        return;
    const D3DMATRIX w2c = Multiply(view, proj);
    const float width = static_cast<float>(desc.Width), height = static_cast<float>(desc.Height);

    constexpr int kStacks = 8, kSlices = 12, kMax = 8;
    static LaserVertex vertices[kMax * kStacks * kSlices * 6];
    const float light[3] = { 0.30f, 0.90f, 0.31f };
    int used = 0;
    for (int s = 0; s < count && s < kMax; ++s)
    {
        const Sphere& sphere = spheres[s];
        LaserVertex grid[kStacks + 1][kSlices + 1];
        bool visible = true;
        for (int i = 0; i <= kStacks && visible; ++i)
        {
            const float theta = 3.14159265f * i / kStacks;
            for (int j = 0; j <= kSlices && visible; ++j)
            {
                const float phi = 6.2831853f * j / kSlices;
                const float n[3] = { std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi) };
                const float p[3] = { sphere.centre[0] + n[0] * sphere.radius, sphere.centre[1] + n[1] * sphere.radius,
                                     sphere.centre[2] + n[2] * sphere.radius };
                float clip[4];
                Transform(p, w2c, clip);
                visible = clip[2] > 0.0f && clip[3] > 1.0f;
                if (!visible)
                    break;
                const float rhw = 1.0f / clip[3];
                const float lit = n[0] * light[0] + n[1] * light[1] + n[2] * light[2];
                const float shade = 0.35f + 0.65f * (lit > 0.0f ? lit : 0.0f);
                const DWORD color = 0xFF000000u | (static_cast<DWORD>(((sphere.color >> 16) & 0xFF) * shade) << 16) |
                                    (static_cast<DWORD>(((sphere.color >> 8) & 0xFF) * shade) << 8) |
                                    static_cast<DWORD>((sphere.color & 0xFF) * shade);
                grid[i][j] = { (clip[0] * rhw * 0.5f + 0.5f) * width, (0.5f - clip[1] * rhw * 0.5f) * height,
                               clip[2] * rhw, rhw, color };
            }
        }
        if (!visible)
            continue;
        for (int i = 0; i < kStacks; ++i)
            for (int j = 0; j < kSlices; ++j)
            {
                const LaserVertex quad[6] = { grid[i][j], grid[i + 1][j], grid[i + 1][j + 1],
                                              grid[i][j], grid[i + 1][j + 1], grid[i][j + 1] };
                for (const LaserVertex& v : quad)
                    vertices[used++] = v;
            }
    }
    if (used == 0)
        return;

    bool haveDepth = false;
    if (!BeginOverlay(device, desc, Mode::Opaque, haveDepth))
        return;
    device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(used / 3), vertices, sizeof(LaserVertex));
    EndOverlay(device);
}

namespace {
IDirect3DTexture9* g_lensTexture = nullptr;
UINT               g_lensSize    = 0;
D3DFORMAT          g_lensFormat  = D3DFMT_UNKNOWN;
bool               g_loggedLensFail = false;
unsigned long      g_lensDraws   = 0;

struct LensVertex
{
    float x, y, z, rhw;
    DWORD color;
    float u, v;
};
} // namespace

namespace {
struct ScopeImage {
    IDirect3DTexture9* texture=nullptr;
    unsigned attempted=0, captured=0;
    int eye=-1;
    unsigned closeFrame=0;
    uintptr_t smpGripItem=0;
    scope::Weapon closeWeapon=scope::Weapon::None, capturedWeapon=scope::Weapon::None;
    float capturedZoom=1.f;
    long long displayTime=0;
    scope::View mono{};
    bool pairBoost=false,detail=false;
    scope::ZoomGrip grip{};
    // A close-up gets one picture per OpenXR frame. Only the immediately
    // following right pass can use a successfully displayed left capture.
    bool MonoPartner() const {
        return eye==0 && stereo::CurrentEye()==1 && captured && captured==closeFrame &&
               captured+1==stereo::FrameNumber() && displayTime==xr::DisplayTimeNs();
    }
    UINT width=0,height=0;
    D3DFORMAT format=D3DFMT_UNKNOWN;
    scope::Crop crop{};
    D3DMATRIX view{},projection{};
    void Reset() {
        if (texture) texture->Release();
        *this={};
    }
} g_scope;

scope::Weapon HeldScopeWeapon()
{
    const auto& config=GetConfig();
    if (wheel::Unarmed()) return scope::Weapon::None;
    if (config.vrScope && config.sniperScopeZoom>1.f && gamestate::HoldsWeaponType("Sniper Rifle"))
        return scope::Weapon::Sniper;
    if (config.smgScope && gamestate::HoldsWeaponType("SMP Rifle"))
        return scope::Weapon::Smp;
    return scope::Weapon::None;
}

bool SmpGripHeld()
{
    return g_scope.grip.claimed && g_scope.smpGripItem && g_scope.smpGripItem==gamestate::CurrentWeapon();
}

float CloseupZoom(scope::Weapon weapon)
{
    const float base=GetConfig().sniperScopeZoom;
    if (weapon==scope::Weapon::Smp) return SmpGripHeld() ? scope::kSmpGripZoom : scope::kSmpBaseZoom;
    return base*(g_scope.grip.boosted ? 2.f : 1.f);
}

void ScopeUnavailable()
{
    static bool logged=false;
    if (!logged) VR_LOG_WARN("Scope: the eye image could not be copied or drawn. Keeping the regular view.");
    logged=true;
}

// The recording at 00:10 has a fine ring about a fifth of the picture
// height, bright T-shaped ends, an open centre and two faint side scales.
void ScopeMarks(IDirect3DDevice9* device,const scope::View& v,scope::Weapon weapon)
{
    constexpr int segments=128;
    // Three vignette bands, three ring bands, four arms and two scales.
    static LaserVertex triangles[(segments*6+4*6+2*11)*6];
    unsigned n=0;
    auto vertex=[&](float x,float y,DWORD colour) {
        auto p=v.Project(x,y);
        return LaserVertex{p.x-.5f,p.y-.5f,0,1,colour};
    };
    auto quad=[&](LaserVertex a,LaserVertex b,LaserVertex c,LaserVertex d) {
        triangles[n++]=a; triangles[n++]=b; triangles[n++]=c;
        triangles[n++]=a; triangles[n++]=c; triangles[n++]=d;
    };
    const DWORD dark=v.scoped ? Argb(v.alpha,0,0,0) : Argb(.90f*v.alpha,7,18,17);
    const bool marks=GetConfig().gunCrosshair;
    const bool smp=weapon==scope::Weapon::Smp;
    const DWORD green=Argb(.93f*v.alpha,110,250,100);
    const DWORD hair=Argb(.65f*v.alpha,122,227,127);
    const DWORD glow=Argb(.19f*v.alpha,76,244,69);
    const DWORD outline=Argb(.39f*v.alpha,1,24,11);
    const DWORD shade=Argb(0,0,0,0);
    const float pixels=v.scoped ? v.Project(0,1).y-v.centre.y :
        std::fabs(v.projection._22)*v.height*1.045f/v.centre.w;
    // Enlarge only the physical preview so the marks survive at small sizes.
    const float r=v.scoped ? .22f : .56f;
    const float line=std::clamp(1.5f/pixels,.016f*r,.105f*r);
    const float outside=v.scoped ? 1.01f*std::hypot(v.width/(v.Project(1,0).x-v.centre.x),
                                                     v.height/pixels) : 1.f;
    for (int i=0;i<segments;++i) {
        const float a=i*(6.2831853f/segments), b=(i+1)*(6.2831853f/segments);
        const float x=std::cos(a),y=std::sin(a),u=std::cos(b),w=std::sin(b);
        auto band=[&](float r,DWORD outer,float inner,DWORD innerColour) {
            quad(vertex(r*x,r*y,outer),vertex(r*u,r*w,outer),
                 vertex(inner*u,inner*w,innerColour),vertex(inner*x,inner*y,innerColour));
        };
        if (v.scoped) {
            // The solid annulus reaches all four corners. Feather the inside
            // edge in two stages so the opening has no sharp polygon seam.
            const DWORD dusk=Argb(.26f*v.alpha,0,0,0);
            band(outside,dark,.993f,dark);
            band(.993f,dark,.90f,dusk);
            band(.90f,dusk,.77f,shade);
        } else band(1.f,dark,.74f,shade);
        if (marks && !smp) {
            band(r+line*1.4f,shade,r-line*1.4f,outline);
            band(r+line*.5f,hair,r-line*.5f,hair);
            // Short green arcs on the inside of the two side brackets.
            if (std::fabs(y+w)<.68f)
                band(r,Argb(.52f*v.alpha,89,237,83),r*.84f,Argb(0,89,237,83));
        }
    }
    if (marks && !smp) for (int i=0;i<4;++i) {
        const float x=i==0 ? 1.f : i==2 ? -1.f : 0.f;
        const float y=i==1 ? 1.f : i==3 ? -1.f : 0.f;
        auto bar=[&](float a,float b,float c,float d,DWORD colour) {
            auto at=[&](float t,float s){return vertex(x*t-y*s,y*t+x*s,colour);};
            quad(at(a,c),at(b,c),at(b,d),at(a,d));
        };
        const float thick=(std::max)(.033f*r,line*.8f);
        bar(.085f*r,.97f*r,-line*1.2f,line*1.2f,outline);
        bar(.085f*r,.97f*r,-line*.5f,line*.5f,hair);
        bar(.67f*r,r,-thick*2,thick*2,glow);
        bar(r-2*thick,r+2*thick,-.23f*r,.23f*r,glow);
        bar(.72f*r,r,-thick,thick,green);
        bar(r-thick,r+thick,-.18f*r,.18f*r,green);
        if (x!=0 && r*pixels>20.f) {
            const DWORD scale=Argb(.31f*v.alpha,114,203,112);
            bar(1.34f*r,1.34f*r+line,-.56f*r,.56f*r,scale);
            for (int j=-4;j<=4;++j) {
                const float t=.135f*r*j;
                bar((j%2 ? 1.19f : 1.11f)*r,1.34f*r,t-line*.5f,t+line*.5f,scale);
            }
            bar(1.45f*r,1.51f*r,-thick,thick,hair);
        }
    }
    if (marks && smp) {
        // Keep the tip spacing and head width. An equilateral head reaches
        // sqrt(3) times its half-width, and the old .175 stem is 20% shorter.
        const DWORD white=Argb(v.alpha,255,255,255);
        constexpr float tip=.044f, stem=.006f, wing=.026f;
        constexpr float head=tip+wing*1.7320508f;
        constexpr float gap=.012f;
        constexpr float stemStart=head+gap;
        constexpr float tail=stemStart+(.29f-.115f)*.8f;
        for (int i=0;i<4;++i) {
            const float x=i==0 ? 1.f : i==2 ? -1.f : 0.f;
            const float y=i==1 ? 1.f : i==3 ? -1.f : 0.f;
            auto at=[&](float radial,float across) {
                return vertex(x*radial-y*across,y*radial+x*across,white);
            };
            quad(at(tail,-stem),at(stemStart,-stem),at(stemStart,stem),at(tail,stem));
            triangles[n++]=at(head,-wing);
            triangles[n++]=at(tip,0.f);
            triangles[n++]=at(head,wing);
        }
    }
    device->SetTexture(0,nullptr);
    device->SetFVF(kLaserFvf);
    device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE);
    device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,n/3,triangles,sizeof(LaserVertex));
}
} // namespace

bool ScopeViewActive()
{
    // The same few frames of grace as ScopeAmount's engaged state.
    const auto weapon=HeldScopeWeapon();
    return weapon!=scope::Weapon::None && g_scope.closeWeapon==weapon && g_scope.closeFrame &&
        stereo::FrameNumber()-g_scope.closeFrame<=10;
}

bool ConsumeScopeGrip(bool gameplay,bool valid,bool pressed)
{
    // Input is polled just after SetActiveEye advanced the frame counter.
    auto& grip=g_scope.grip;
    const auto weapon=HeldScopeWeapon();
    if (weapon!=scope::Weapon::Sniper) grip.boosted=false;
    const bool inputAllowed=gameplay && !wheel::IsOpen();
    const unsigned frame=stereo::FrameNumber();
    const bool continuing=g_scope.closeWeapon==weapon && g_scope.closeFrame && g_scope.closeFrame+1==frame;
    const bool scoped=inputAllowed && weapon==scope::Weapon::Sniper && continuing;
    bool smpPress=false;
    if (inputAllowed && weapon==scope::Weapon::Smp && valid && pressed && !grip.down) {
        D3DMATRIX eyes[2]{};
        const bool tracked=stereo::GetScopeEyes(eyes);
        smpPress=tracked &&
            (scope::NearEye(eyes[0],continuing,weapon)>.01f || scope::NearEye(eyes[1],continuing,weapon)>.01f);
        if (smpPress) {
            g_scope.smpGripItem=gamestate::CurrentWeapon();
            gamestate::PlaySmgZoomCue();
            VR_LOG_INFO("Scope: SMP right grip held at %.2fx.",scope::kSmpGripZoom);
        } else {
            static bool logged[2]{};
            if (!logged[tracked]) {
                if (tracked) {
                    VR_LOG_INFO("Scope: SMP squeeze outside aiming range (optic relative to left eye %.1f, %.1f, %.1f cm, forward %.2f).",
                                eyes[0]._41,eyes[0]._42,eyes[0]._43,eyes[0]._33);
                } else {
                    VR_LOG_INFO("Scope: SMP squeeze had no tracked optic pose.");
                }
                logged[tracked]=true;
            }
        }
    }
    if (weapon!=scope::Weapon::Smp || !inputAllowed || (valid && !pressed) ||
        (g_scope.smpGripItem && g_scope.smpGripItem!=gamestate::CurrentWeapon()))
        g_scope.smpGripItem=0;
    const bool previous=grip.boosted;
    const bool consumed=grip.Update(scoped || smpPress,valid,pressed,weapon==scope::Weapon::Sniper);
    if (grip.boosted!=previous) {
        gamestate::PlayCue(grip.boosted ? gamestate::Cue::ZoomIn : gamestate::Cue::ZoomOut);
        VR_LOG_INFO("Scope: right grip selected %.1fx.",GetConfig().sniperScopeZoom*(grip.boosted ? 2.f : 1.f));
    }
    if ((scoped || (inputAllowed && weapon==scope::Weapon::Smp && continuing)) &&
        g_scope.texture)
        stereo::PrepareScopePass(CloseupZoom(weapon));
    return consumed;
}

static float ScopeAmount(const D3DMATRIX (&eyes)[2],scope::Weapon weapon)
{
    // Engaged survives a few frames without a scope picture (v0.1.26), so a
    // single missed capture cannot drop the wider exit distance.
    const bool engaged=g_scope.closeWeapon==weapon && g_scope.closeFrame &&
        stereo::FrameNumber()-g_scope.closeFrame<=10;
    return (std::max)(scope::NearEye(eyes[0],engaged,weapon),scope::NearEye(eyes[1],engaged,weapon));
}

bool HideScopeModel()
{
    const auto weapon=HeldScopeWeapon();
    if (weapon==scope::Weapon::None || !stereo::HandAimActive() || wheel::IsOpen() ||
        !gamestate::PlayerHasControl()) return false;
    if (g_scope.MonoPartner() && g_scope.capturedWeapon==weapon) return true;
    if (stereo::ScopeRenderZoom()>1.f) return true;
    if (stereo::CurrentEye()!=0) return false;
    D3DMATRIX eyes[2]{};
    if (stereo::GetScopeEyes(eyes))
        return ScopeAmount(eyes,weapon)>.01f;
    // Earlier first-person draws can precede the tracked housing.
    return g_scope.closeWeapon==weapon && g_scope.closeFrame && g_scope.closeFrame+1==stereo::FrameNumber();
}

void CaptureScope(IDirect3DDevice9* device)
{
    const unsigned frame=stereo::FrameNumber();
    auto& image=g_scope;
    if (!device || image.attempted==frame) return;
    image.attempted=frame;
    if (image.MonoPartner()) return; // keep the one flat picture for this pair
    image.captured=0;
    if (stereo::CurrentEye()!=0 || stereo::CinemaActive() || !HideScopeModel()) return;
    float origin[3],dir[3];
    if (!stereo::GetLaser(&image.view,&image.projection,origin,dir)) return;
    const auto weapon=HeldScopeWeapon();
    if (weapon==scope::Weapon::Smp && stereo::ScopeRenderZoom()<=1.f && !stereo::GetSmpScopeAim(dir)) return;
    IDirect3DSurface9* target=nullptr;
    if (FAILED(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&target)) || !target) return;
    D3DSURFACE_DESC desc{};
    image.detail=stereo::ScopeRenderZoom()>1.f;
    if (FAILED(target->GetDesc(&desc)) || (!image.detail &&
        !image.crop.Set(Multiply(image.view,image.projection),dir,int(desc.Width),int(desc.Height),1.f,1.f))) {
        target->Release();
        return;
    }
    if (image.texture && (image.width!=desc.Width || image.height!=desc.Height || image.format!=desc.Format)) {
        image.texture->Release();
        image.texture=nullptr;
    }
    image.width=desc.Width; image.height=desc.Height; image.format=desc.Format;
    // One full-sized surface for both the entry fade and the narrow
    // world render. A zoom change never reallocates textures.
    if (!image.texture && FAILED(device->CreateTexture(desc.Width,desc.Height,1,D3DUSAGE_RENDERTARGET,
            desc.Format,D3DPOOL_DEFAULT,&image.texture,nullptr))) {
        target->Release();
        ScopeUnavailable();
        return;
    }
    IDirect3DSurface9* dest=nullptr;
    HRESULT hr=image.texture->GetSurfaceLevel(0,&dest);
    if (SUCCEEDED(hr)) {
        hr=device->StretchRect(target,nullptr,dest,nullptr,D3DTEXF_NONE);
        dest->Release();
    }
    target->Release();
    if (FAILED(hr)) { ScopeUnavailable(); return; }
    image.eye=stereo::CurrentEye();
    if (image.eye<0 || image.eye>1) return;
    image.displayTime=xr::DisplayTimeNs();
    image.capturedWeapon=weapon;
    image.capturedZoom=CloseupZoom(image.capturedWeapon);
    image.captured=frame;
    static bool logged[3]{};
    const int mode=image.detail ? (image.grip.boosted ? 2 : 1) : 0;
    if (!logged[mode]) VR_LOG_INFO("Scope: captured %ux%u at Present. World render %.1fx.",
        desc.Width,desc.Height,image.detail ? stereo::ScopeRenderZoom() : 1.f);
    logged[mode]=true;
}

static bool DrawOpening(IDirect3DDevice9* device,const scope::View& v,float zoom,bool marks)
{
    const auto& image=g_scope;
    constexpr int segments=128;
    LensVertex disc[segments+2];
    const DWORD tint=Argb(v.alpha,255,255,255);
    // Project into each eye's own viewport, but always sample the same
    // coordinates on the shared picture, even with unequal eye FOVs.
    const auto& source=v.scoped ? image.mono : v;
    for(int i=0;i<segments+2;++i) {
        const float a=(i-1)*(6.2831853f/segments);
        const float x=i ? std::cos(a) : 0.f, y=i ? std::sin(a) : 0.f;
        const auto p=v.Project(x,y);
        // The narrow projection maps +/-kField/zoom directly to the
        // texture edges. Only the stereo transition still needs a crop.
        float u=.5f+.5f*x,vv=.5f+.5f*y;
        if (!image.detail)
            image.crop.Sample(source.Project(x,y),source.centre,zoom,u,vv);
        disc[i]={p.x-.5f,p.y-.5f,0,1,tint,u,vv};
    }
    device->SetFVF(kFvf2D);
    if (FAILED(device->SetTexture(0,image.texture))) return false;
    device->SetRenderState(D3DRS_WRAP0,0);
    device->SetRenderState(D3DRS_FILLMODE,D3DFILL_SOLID);
    device->SetTextureStageState(0,D3DTSS_RESULTARG,D3DTA_CURRENT);
    device->SetSamplerState(0,D3DSAMP_MAXMIPLEVEL,0);
    device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);
    device->SetTextureStageState(0,D3DTSS_TEXCOORDINDEX,0);
    device->SetTextureStageState(0,D3DTSS_TEXTURETRANSFORMFLAGS,D3DTTFF_DISABLE);
    device->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);
    device->SetSamplerState(0,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
    device->SetSamplerState(0,D3DSAMP_MIPFILTER,D3DTEXF_NONE);
    device->SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_BORDER);
    device->SetSamplerState(0,D3DSAMP_ADDRESSV,D3DTADDRESS_BORDER);
    device->SetSamplerState(0,D3DSAMP_BORDERCOLOR,0xff000000);
    device->SetSamplerState(0,D3DSAMP_SRGBTEXTURE,FALSE);
    const HRESULT hr=device->DrawPrimitiveUP(D3DPT_TRIANGLEFAN,segments,disc,sizeof(LensVertex));
    if (SUCCEEDED(hr) && marks) ScopeMarks(device,v,image.capturedWeapon);
    return SUCCEEDED(hr);
}

bool DrawScope(IDirect3DDevice9* device)
{
    auto& image=g_scope;
    const unsigned frame=stereo::FrameNumber();
    const int eye=stereo::CurrentEye();
    const bool partner=image.MonoPartner();
    const auto weapon=HeldScopeWeapon();
    if (!device || !image.texture || (!partner && (image.captured!=frame || image.eye!=eye)) ||
        weapon==scope::Weapon::None || image.capturedWeapon!=weapon ||
        wheel::IsOpen() || !gamestate::PlayerHasControl()) return false;
    D3DMATRIX projection=image.projection;
    if (partner) {
        D3DMATRIX view{};
        float origin[3],direction[3];
        if (!stereo::HandAimActive() || stereo::CinemaActive() ||
            !stereo::GetLaser(&view,&projection,origin,direction)) return false;
    }
    D3DMATRIX eyes[2]{};
    const bool tracked=stereo::GetScopeEyes(eyes);
    if (!tracked && !partner && !image.detail) {
        static bool warned=false;
        if (!warned) VR_LOG_INFO("Scope: waiting for a matching first-person lens mesh.");
        warned=true;
        return false;
    }
    // The ordinary diamond remains visible all the way up to the close-up.
    scope::View full{};
    const float w=float(image.width),h=float(image.height);
    // Once the narrow scene is drawn cover it completely for this pair,
    // even if the game skipped a model draw. Re-evaluate next pair.
    const float amount=partner ? image.mono.alpha : image.detail ? 1.f : eye==0 ? ScopeAmount(eyes,weapon) : 0.f;
    if (!full.Open(projection,w,h,amount)) return false;
    if (!partner) {
        image.mono=full;
        image.pairBoost=image.grip.boosted;
    }
    D3DSURFACE_DESC desc{};
    if (!BackBufferDesc(device,desc) || desc.Width!=image.width || desc.Height!=image.height ||
        desc.Format!=image.format) return false;
    bool depth=false;
    if (!BeginOverlay(device,desc,Mode::Alpha,depth)) return false;
    device->SetRenderState(D3DRS_ZENABLE,D3DZB_FALSE);
    const float scopedZoom=image.capturedZoom;
    const bool drawn=DrawOpening(device,full,scopedZoom,true);
    EndOverlay(device);
    if (!drawn) { ScopeUnavailable(); return false; }
    {
        image.closeFrame=frame;
        image.closeWeapon=weapon;
        hit_shake::OnScopeView();
        static bool reported[2][2]{};
        const bool smp=weapon==scope::Weapon::Smp;
        const bool magnified=smp ? scopedZoom>scope::kSmpBaseZoom : image.pairBoost;
        if (!reported[smp][magnified])
            VR_LOG_INFO("Scope: %s vignette active at %.2fx%s.",
                        smp ? "SMG" : "sniper",scopedZoom,magnified ? " with right grip" : "");
        reported[smp][magnified]=true;
    }
    static bool shown[2]{};
    if (!shown[eye]) VR_LOG_INFO("Scope: %.1fx view visible to the %s eye.",
                                scopedZoom,eye ? "right" : "left");
    shown[eye]=true;
    return true;
}

void DrawLens(IDirect3DDevice9* device, float magnification)
{
    D3DMATRIX view, proj, worldFromLocal;
    if (!device || magnification <= 1.001f || !stereo::GetEyeFrame(&view, &proj, &worldFromLocal))
        return;
    IDirect3DSurface9* target = nullptr;
    if (FAILED(device->GetRenderTarget(0, &target)) || !target)
        return;
    D3DSURFACE_DESC desc;
    target->GetDesc(&desc);

    // The middle of the lens: straight ahead of the eye (a direction, so both
    // eyes' lenses meet at infinity).
    if (std::fabs(proj.m[2][3]) < 1e-6f)
    {
        target->Release();
        return;
    }
    const float width = static_cast<float>(desc.Width), height = static_cast<float>(desc.Height);
    const float cx = (proj.m[2][0] / proj.m[2][3] * 0.5f + 0.5f) * width;
    const float cy = (0.5f - proj.m[2][1] / proj.m[2][3] * 0.5f) * height;
    const float radius = 0.30f * height;

    // The lens shows the eye's own image around the middle, magnified: copy
    // that patch (radius / magnification) into a texture the lens's size.
    const UINT size = static_cast<UINT>(2.0f * radius) & ~3u;
    if (size < 16)
    {
        target->Release();
        return;
    }
    if (g_lensTexture && (g_lensSize != size || g_lensFormat != desc.Format))
    {
        g_lensTexture->Release();
        g_lensTexture = nullptr;
    }
    if (!g_lensTexture)
    {
        if (FAILED(device->CreateTexture(size, size, 1, D3DUSAGE_RENDERTARGET, desc.Format, D3DPOOL_DEFAULT,
                                         &g_lensTexture, nullptr)))
        {
            g_lensTexture = nullptr;
            target->Release();
            if (!g_loggedLensFail)
            {
                g_loggedLensFail = true;
                VR_LOG_WARN("Zoom lens: could not create its texture (format %d); quick zoom disabled.",
                            static_cast<int>(desc.Format));
            }
            return;
        }
        g_lensSize   = size;
        g_lensFormat = desc.Format;
    }
    const float half = radius / magnification;
    RECT source = { static_cast<LONG>(cx - half), static_cast<LONG>(cy - half), static_cast<LONG>(cx + half),
                    static_cast<LONG>(cy + half) };
    if (source.left < 0 || source.top < 0 || source.right > static_cast<LONG>(desc.Width) ||
        source.bottom > static_cast<LONG>(desc.Height) || source.right - source.left < 4)
    {
        target->Release();
        return;
    }
    IDirect3DSurface9* lens = nullptr;
    HRESULT hr = g_lensTexture->GetSurfaceLevel(0, &lens);
    if (SUCCEEDED(hr))
    {
        hr = device->StretchRect(target, &source, lens, nullptr, D3DTEXF_LINEAR);
        lens->Release();
    }
    target->Release();
    if (FAILED(hr))
    {
        if (!g_loggedLensFail)
        {
            g_loggedLensFail = true;
            VR_LOG_WARN("Zoom lens: copying the eye image failed (0x%08lX).", static_cast<unsigned long>(hr));
        }
        return;
    }

    bool haveDepth = false;
    if (!BeginOverlay(device, desc, Mode::Alpha, haveDepth))
        return;
    device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);

    // The magnified image: a disc (triangle list, kSegments wedges).
    constexpr int kSegments = 64;
    LensVertex disc[kSegments * 3];
    for (int i = 0; i < kSegments; ++i)
    {
        const float a0 = 6.2831853f * i / kSegments, a1 = 6.2831853f * (i + 1) / kSegments;
        const float px[3] = { 0.0f, std::cos(a0), std::cos(a1) }, py[3] = { 0.0f, std::sin(a0), std::sin(a1) };
        for (int k = 0; k < 3; ++k)
            disc[i * 3 + k] = { cx + px[k] * radius - 0.5f, cy + py[k] * radius - 0.5f, 0.0f, 1.0f, 0xFFFFFFFFu,
                                0.5f + 0.5f * px[k], 0.5f + 0.5f * py[k] };
    }
    device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    device->SetTexture(0, g_lensTexture);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, kSegments, disc, sizeof(LensVertex));

    // A thin dark rim, so the lens reads as a lens.
    device->SetTexture(0, nullptr);
    device->SetFVF(kLaserFvf);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    const float inner = radius, outer = radius + (std::max)(3.0f, 0.012f * height);
    LaserVertex rim[kSegments * 6];
    const DWORD rimColor = Argb(0.85f, 20, 20, 22);
    for (int i = 0; i < kSegments; ++i)
    {
        const float a0 = 6.2831853f * i / kSegments, a1 = 6.2831853f * (i + 1) / kSegments;
        const LaserVertex p0 = { cx + std::cos(a0) * inner, cy + std::sin(a0) * inner, 0.0f, 1.0f, rimColor };
        const LaserVertex p1 = { cx + std::cos(a1) * inner, cy + std::sin(a1) * inner, 0.0f, 1.0f, rimColor };
        const LaserVertex q0 = { cx + std::cos(a0) * outer, cy + std::sin(a0) * outer, 0.0f, 1.0f, rimColor };
        const LaserVertex q1 = { cx + std::cos(a1) * outer, cy + std::sin(a1) * outer, 0.0f, 1.0f, rimColor };
        const LaserVertex quad[6] = { p0, q0, q1, p0, q1, p1 };
        for (int k = 0; k < 6; ++k)
            rim[i * 6 + k] = quad[k];
    }
    device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, kSegments * 2, rim, sizeof(LaserVertex));
    EndOverlay(device);
    ++g_lensDraws;
}

void BeginFrame(bool hideCrosshair)
{
    g_hideThisFrame = hideCrosshair;
}

namespace {

// Probe set: kProbes points along the gun's ray, log-spaced, each in its own
// occlusion query. Several sets in flight (results arrive a frame or two late).
constexpr int   kProbes       = 28;
constexpr int   kProbeSets    = 4;
constexpr float kProbeStartCm = 45.0f;     // past the gun and the hands
constexpr float kProbeEndCm   = 6000.0f;   // 60 m
constexpr float kNoHitCm      = 3000.0f;   // nothing hit: crosshair this far
constexpr DWORD kSetTimeoutMs = 500;

struct ProbeSet
{
    IDirect3DQuery9* query[kProbes] = {};
    float  distance[kProbes] = {};
    bool   onScreen[kProbes] = {};
    bool   pending = false;
    DWORD  issued  = 0;
    uintptr_t smpItem=0;
};
ProbeSet g_sets[kProbeSets];
int   g_nextSet       = 0;
bool  g_queriesFailed = false;
bool  g_hitValid      = false;
float g_hitCm         = kNoHitCm;
DWORD g_hitTime       = 0;
uintptr_t g_smpHitItem=0;
float g_smpHitCm=0.f;
DWORD g_smpHitTime=0;
unsigned long g_probeSets = 0, g_crosshairs = 0;
bool  g_loggedProbe = false;

void ReleaseQueries()
{
    for (auto& set : g_sets)
    {
        for (auto*& q : set.query)
            if (q)
            {
                q->Release();
                q = nullptr;
            }
        set.pending = false;
    }
}

bool CreateQueries(IDirect3DDevice9* device)
{
    if (g_queriesFailed)
        return false;
    if (g_sets[0].query[0])
        return true;
    for (auto& set : g_sets)
        for (auto*& q : set.query)
            if (FAILED(device->CreateQuery(D3DQUERYTYPE_OCCLUSION, &q)))
            {
                q = nullptr;
                ReleaseQueries();
                g_queriesFailed = true;
                VR_LOG_WARN("Sight: occlusion queries not available; the crosshair stays at AimConvergence.");
                return false;
            }
    return true;
}

// Results of finished sets: the first probe hidden behind the scene is the hit.
void CollectResults()
{
    const DWORD now = GetTickCount();
    for (auto& set : g_sets)
    {
        if (!set.pending)
            continue;
        DWORD pixels[kProbes] = {};
        bool ready = true;
        for (int k = 0; k < kProbes && ready; ++k)
        {
            if (!set.onScreen[k])
                continue;
            const HRESULT hr = set.query[k]->GetData(&pixels[k], sizeof(DWORD), 0);
            if (hr == S_FALSE)
                ready = false;
            else if (FAILED(hr))
                pixels[k] = 1;   // lost: treat as visible
        }
        if (!ready)
        {
            if (now - set.issued > kSetTimeoutMs)
                set.pending = false;
            continue;
        }
        set.pending = false;

        float hit = kNoHitCm;
        bool  found = false, sawVisible = false;
        float lastVisible = kProbeStartCm;
        for (int k = 0; k < kProbes; ++k)
        {
            if (!set.onScreen[k])
                continue;
            if (pixels[k] == 0)
            {
                hit   = sawVisible ? std::sqrt(lastVisible * set.distance[k]) : set.distance[k];
                found = true;
                break;
            }
            sawVisible  = true;
            lastVisible = set.distance[k];
        }
        if (!found && !sawVisible)
            continue;   // the ray is off this eye's screen: no news

        if (set.smpItem) {
            if (set.smpItem!=gamestate::CurrentWeapon()) continue;
            g_smpHitItem=set.smpItem;
            g_smpHitCm=found ? hit : kProbeEndCm;
            g_smpHitTime=now;
            static bool logged=false;
            if (!logged) VR_LOG_INFO("Scope: the SMG now places its reticle using depth along the barrel ray.");
            logged=true;
            continue;
        }
        // Smooth (log scale): quick to come closer, a bit slower to go far.
        if (!g_hitValid)
            g_hitCm = hit;
        else
        {
            const float alpha = hit < g_hitCm ? 0.7f : 0.4f;
            g_hitCm = std::exp(std::log(g_hitCm) + alpha * (std::log(hit) - std::log(g_hitCm)));
        }
        g_hitValid = true;
        g_hitTime  = now;
        if (!g_loggedProbe)
        {
            g_loggedProbe = true;
            VR_LOG_INFO("Sight: first gun-ray depth probe: %s at %.0f cm.", found ? "hits" : "nothing hit", hit);
        }
    }
    if (g_hitValid && now - g_hitTime > 1000)
        g_hitValid = false;
    stereo::SetAimDistance(g_hitValid, g_hitCm);
}

} // namespace

void Probe(IDirect3DDevice9* device)
{
    const bool smpScope=stereo::CurrentEye()==0 && HeldScopeWeapon()==scope::Weapon::Smp && HideScopeModel();
    const bool crosshair=GetConfig().gunCrosshair && GetConfig().crosshairProbe;
    if (!crosshair) stereo::SetAimDistance(false,0.f);
    if (!device || (!crosshair && !smpScope) || !stereo::HandAimActive())
    {
        stereo::SetAimDistance(false, 0.0f);
        return;
    }
    if (!CreateQueries(device))
        return;
    CollectResults();
    if (!crosshair) stereo::SetAimDistance(false,0.f);
    if (smpScope)
        stereo::SetSmpScopeAimDistance(g_smpHitItem==gamestate::CurrentWeapon() &&
                                     GetTickCount()-g_smpHitTime<250 ? g_smpHitCm : 0.f);

    ProbeSet& set = g_sets[g_nextSet];
    if (set.pending)
        return;   // GPU is behind; skip a frame

    D3DMATRIX view, proj;
    float origin[3], dir[3];
    if (!(smpScope ? stereo::GetSmpScopeProbe(&view,&proj,origin,dir) :
                     stereo::GetLaser(&view,&proj,origin,dir)))
        return;
    D3DSURFACE_DESC desc;
    if (!BackBufferDesc(device, desc))
        return;
    const D3DMATRIX w2c = Multiply(view, proj);
    const float width = static_cast<float>(desc.Width), height = static_cast<float>(desc.Height);

    bool haveDepth = false;
    if (!BeginOverlay(device, desc, Mode::Probe, haveDepth))
        return;
    if (!haveDepth)
    {
        EndOverlay(device);
        return;
    }
    const float ratio = std::pow(kProbeEndCm / kProbeStartCm, 1.0f / static_cast<float>(kProbes - 1));
    float d = kProbeStartCm;
    bool any = false;
    for (int k = 0; k < kProbes; ++k, d *= ratio)
    {
        set.distance[k] = d;
        set.onScreen[k] = false;
        const float p[3] = { origin[0] + dir[0] * d, origin[1] + dir[1] * d, origin[2] + dir[2] * d };
        float c[4];
        Transform(p, w2c, c);
        if (c[3] <= 1.0f || c[2] < 0.0f || c[2] > c[3])
            continue;
        const float rhw = 1.0f / c[3];
        const float x = (c[0] * rhw * 0.5f + 0.5f) * width, y = (0.5f - c[1] * rhw * 0.5f) * height;
        if (x < 2.0f || y < 2.0f || x > width - 2.0f || y > height - 2.0f)
            continue;
        const float z = c[2] * rhw;
        const LaserVertex quad[4] = {
            { x - 1.0f, y - 1.0f, z, rhw, 0xFFFFFFFF }, { x + 1.0f, y - 1.0f, z, rhw, 0xFFFFFFFF },
            { x - 1.0f, y + 1.0f, z, rhw, 0xFFFFFFFF }, { x + 1.0f, y + 1.0f, z, rhw, 0xFFFFFFFF },
        };
        set.query[k]->Issue(D3DISSUE_BEGIN);
        device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(LaserVertex));
        set.query[k]->Issue(D3DISSUE_END);
        set.onScreen[k] = true;
        any = true;
    }
    EndOverlay(device);
    if (any)
    {
        set.smpItem=smpScope ? gamestate::CurrentWeapon() : 0;
        set.pending = true;
        set.issued  = GetTickCount();
        g_nextSet   = (g_nextSet + 1) % kProbeSets;
        ++g_probeSets;
    }
}

static void DrawWeaponCrosshair(IDirect3DDevice9* device, bool left)
{
    if (!device || !GetConfig().gunCrosshair || !stereo::HandAimActive())
        return;
    D3DMATRIX view, proj;
    float origin[3]{}, dir[3]{};
    const bool paired = gamestate::HoldsWeaponType("Dual SMP Rifles") || gamestate::HoldsWeaponType("Dual Shotguns");
    const int ownStyle = GetConfig().crosshairStyle;
    // Mutant form: the game attacks where the head looks (MutantHeadAim), so the
    // mutant X sits on the head's line of sight, as a direction (same in both eyes).
    const bool headX = stereo::MutantHeadAim();
    if (headX)
    {
        D3DMATRIX world;
        float rows[3][3];
        if (left || !stereo::GetEyeFrame(&view, &proj, &world) || !stereo::GetHeadWorld(origin, rows))
            return;
        for (int j = 0; j < 3; ++j)
            dir[j] = rows[2][j];
    }
    else if (paired && ownStyle > 0)
    {
        // Each held gun has its own barrel transform, even before its first shot.
        // Neither reticle depends on whether the native HUD emitted a piece.
        D3DMATRIX world;
        if (!stereo::GetEyeFrame(&view, &proj, &world) || !stereo::GunBarrel(left ? 0 : 1, origin, dir))
            return;
    }
    else if (left)
    {
        D3DMATRIX world;
        if (!stereo::GetEyeFrame(&view, &proj, &world))
            return;
        if (!stereo::GunBarrel(0, origin, dir))
        {
            D3DMATRIX hand;
            if (!stereo::GetHandLocal(0, &hand))
                return;
            for (int j = 0; j < 3; ++j)
                dir[j] = hand._31 * world.m[0][j] + hand._32 * world.m[1][j] + hand._33 * world.m[2][j];
        }
    }
    else if (!stereo::GetLaser(&view, &proj, origin, dir))
        return;
    D3DSURFACE_DESC desc;
    if (!BackBufferDesc(device, desc))
        return;

    // With a measured hit: the hit point (stereo depth). Otherwise the gun's
    // direction itself, projected as a point at infinity: the same direction
    // in both eyes, so the crosshair simply shows where the gun points.
    const D3DMATRIX w2c = Multiply(view, proj);
    float c[4];
    const bool measured = !left && !headX && !(paired && ownStyle > 0) && GetConfig().crosshairProbe && g_hitValid;
    if (measured)
    {
        const float p[3] = { origin[0] + dir[0] * g_hitCm, origin[1] + dir[1] * g_hitCm, origin[2] + dir[2] * g_hitCm };
        Transform(p, w2c, c);
        if (c[3] <= 1.0f)
            return;
    }
    else
    {
        for (int j = 0; j < 4; ++j)
            c[j] = dir[0] * w2c.m[0][j] + dir[1] * w2c.m[1][j] + dir[2] * w2c.m[2][j];   // w = 0: a direction
        if (c[3] <= 1e-4f)
            return;   // pointing behind the eye
    }
    const float width = static_cast<float>(desc.Width), height = static_cast<float>(desc.Height);
    const float rhw = 1.0f / c[3];
    const float cx = (c[0] * rhw * 0.5f + 0.5f) * width, cy = (0.5f - c[1] * rhw * 0.5f) * height;
    if (cx < -100.0f || cy < -100.0f || cx > width + 100.0f || cy > height + 100.0f)
        return;

    // Constant angular size in both eyes (the centre is projected per eye, so
    // the crosshair sits at the hit's depth). The eye image is the game's 16:9
    // back buffer stretched over the headset's (taller) eye view, so a degree is
    // fewer pixels across than up: separate scales keep the reticle square.
    const float pixelsPerTanX = std::fabs(proj.m[0][0]) * 0.5f * width;
    const float pixelsPerTanY = std::fabs(proj.m[1][1]) * 0.5f * height;
    auto px = [&](float degrees) { return std::tan(degrees * 0.0174533f) * pixelsPerTanY; };   // vertical
    auto pxX = [&](float degrees) { return std::tan(degrees * 0.0174533f) * pixelsPerTanX; };  // horizontal
    // A thin white cross: arms 0.21 deg, lines about a pixel wide, no outline.
    const float arm  = px(0.21f);
    const float half = (std::max)(px(0.012f), 0.6f);   // half the line thickness
    const float armX  = pxX(0.21f);
    const float halfX = (std::max)(pxX(0.012f), 0.6f);

    LaserVertex v[12];
    auto plus = [&](float a, float h, DWORD color) {
        // horizontal bar, vertical bar: two quads as a triangle list
        const float r[2][4] = { { cx - armX, cy - h, cx + armX, cy + h }, { cx - halfX, cy - a, cx + halfX, cy + a } };
        int n = 0;
        for (const auto& q : r)
        {
            const LaserVertex c0{ q[0], q[1], 0.0f, 1.0f, color }, c1{ q[2], q[1], 0.0f, 1.0f, color },
                              c2{ q[0], q[3], 0.0f, 1.0f, color }, c3{ q[2], q[3], 0.0f, 1.0f, color };
            v[n++] = c0; v[n++] = c1; v[n++] = c2;
            v[n++] = c2; v[n++] = c1; v[n++] = c3;
        }
    };

    bool haveDepth = false;
    if (!BeginOverlay(device, desc, Mode::Alpha, haveDepth))
        return;
    device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);   // always visible: it's the reticle

    // Always white (the game tints its own red over an enemy; not wanted here).
    const unsigned frame = stereo::FrameNumber();
    const DWORD tint = Argb(0.95f, 255, 255, 255);
    const bool rifleStyle=!wheel::Unarmed() && (gamestate::HoldsWeaponType("Sniper Rifle") ||
        gamestate::HoldsWeaponType("Shotgun") || gamestate::HoldsWeaponType("Dual Shotguns"));

    // The pieces the game drew this frame become the ones shown.
    if (!g_building.empty())
    {
        float extent = 0.0f;
        for (const Piece& p : g_building)
            for (const TexVertex& pv : p.vertices)
                extent = (std::max)(extent, (std::max)(std::fabs(pv.x), std::fabs(pv.y)));
        if (extent > 2.0f)
            g_restExtent = g_restExtent <= 0.0f ? extent : (std::min)(g_restExtent * 1.002f, extent);
        if (g_buildFrame==frame && gamestate::HoldsWeaponType("SMP Rifle") && extent>2.f &&
            (g_rifleFrame.empty() || g_building.size()>g_rifleFrame.size() ||
             (g_building.size()==g_rifleFrame.size() && extent<g_rifleExtent)))
        {
            ReleasePieces(g_rifleFrame);
            g_rifleFrame=g_building;
            for (auto& piece:g_rifleFrame) if (piece.texture) piece.texture->AddRef();
            g_rifleExtent=extent;
        }
        ReleasePieces(g_shown);
        g_shown.swap(g_building);
        g_shownFrame = frame;
    }
    // Mutated (One of Them): the game's own mutant X, red, yellow over an enemy
    // (g_ReticleMutantColor / g_ReticleMutantTargetColor), added to the image.
    if (gamestate::HoldsMutation() && !wheel::Unarmed())
    {
        if (!g_mutantTried)
        {
            g_mutantTried = true;
            g_mutantTexture = focus::LoadGameTexture(device, "HUD_RETICLE_MUTATION.XBMP");
            VR_LOG_INFO(g_mutantTexture ? "Crosshair: mutant X loaded from the game's HUD_RETICLE_MUTATION art."
                                        : "Crosshair: could not read the mutant X art; keeping the normal crosshair.");
        }
        if (g_mutantTexture)
        {
            g_mutantX.Update(xr::DisplayTimeNs(),input::MutantTargetHighlighted(frame - g_enemyFrame <= 4));
            const DWORD color = g_mutantX.locked ? Argb(1.f, 255, 255, 66) : Argb(1.f, 255, 55, 66);
            const float clawHalf = g_mutantX.HalfDegrees();
            ClawVertex claws[24];
            MutantClaws(claws, cx, cy, pxX(clawHalf), px(clawHalf), color);
            device->SetFVF(kFvf2D);
            device->SetTexture(0, g_mutantTexture);
            device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
            device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
            device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
            device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
            device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
            device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
            device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
            device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
            device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
            device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);   // DRAW_BLEND_ADD, as the game draws it
            device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 8, claws, sizeof(ClawVertex));
            EndOverlay(device);
            ++g_crosshairs;
            ++g_mutantDrawn;
            return;
        }
    }
    // Both SMGs reuse one captured frame, spread, tint and centre dot.
    const bool havePieces = !g_shown.empty() && frame - g_shownFrame <= 4 && g_restExtent > 0.0f;
    const bool useArt=rifleStyle && g_rifleFrame.empty() && gamestate::HoldsWeaponType("Sniper Rifle");
    if (useArt && !g_triedSmpArt) LoadSmpArt(device);
    const auto& riflePieces=useArt ? g_smpArt : g_rifleFrame;
    const auto style=ChooseReticle(rifleStyle,!riflePieces.empty(),havePieces);
    // CROSSHAIR STYLE (VR SETTINGS, user Dec 18): Thin + or a red dot laser sight in place of
    // the game's reticle, for every gun but the BBG and the Meson Cannon (and not in mutant
    // form, handled above). Hidden whenever the game hides its own reticle.
    // Only with a gun in hand and the game's arms drawn: no dot when unarmed (NONE), and none in
    // the opening decontamination walk, where the player has no weapon (user, Dec 18).
    if (ownStyle > 0 && !wheel::Unarmed() && gamestate::CurrentWeapon() && stereo::GameArmsShown() &&
        !gamestate::HoldsWeaponType("BBG") &&
        !gamestate::HoldsWeaponType("Meson Cannon") && (paired || style != Reticle::None || g_restExtent <= 0.0f))
    {
        device->SetTexture(0, nullptr);
        device->SetFVF(kLaserFvf);
        LaserVertex q[96];
        int n = 0;
        auto quad = [&](float x0, float y0, float x1, float y1, DWORD color) {
            const LaserVertex a{ x0, y0, 0.0f, 1.0f, color }, b{ x1, y0, 0.0f, 1.0f, color },
                              c{ x0, y1, 0.0f, 1.0f, color }, d{ x1, y1, 0.0f, 1.0f, color };
            q[n++] = a; q[n++] = b; q[n++] = c; q[n++] = c; q[n++] = b; q[n++] = d;
        };
        if (ownStyle == 1)
        {
            // Thin +: four fine arms around a small open centre, with a faint dark edge.
            const float gapY = px(0.10f), armY = px(0.42f), hY = (std::max)(px(0.014f), 0.7f);
            const float gapX = pxX(0.10f), armX2 = pxX(0.42f), hX = (std::max)(pxX(0.014f), 0.7f);
            for (int pass = 0; pass < 2; ++pass)
            {
                const float e = pass == 0 ? 1.0f : 0.0f;
                const DWORD color = pass == 0 ? Argb(0.45f, 0, 0, 0) : tint;
                quad(cx - armX2 - e, cy - hY - e, cx - gapX + e, cy + hY + e, color);
                quad(cx + gapX - e, cy - hY - e, cx + armX2 + e, cy + hY + e, color);
                quad(cx - hX - e, cy - armY - e, cx + hX + e, cy - gapY + e, color);
                quad(cx - hX - e, cy + gapY - e, cx + hX + e, cy + armY + e, color);
            }
            device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, n / 3, q, sizeof(LaserVertex));
        }
        else
        {
            // Red dot follows the drawn barrel. Dual guns use independent aim
            // directions; a right-hand-only probe must not displace either dot.
            const bool hit = measured;
            const float length = hit ? g_hitCm : 3000.0f;
            float bo[3] = { origin[0], origin[1], origin[2] }, bd[3] = { dir[0], dir[1], dir[2] };
            stereo::GunBarrel(left ? 0 : 1, bo, bd);
            const float b[3] = { bo[0] + bd[0] * length, bo[1] + bd[1] * length, bo[2] + bd[2] * length };
            float dotX = cx, dotY = cy;
            {
                float dc[4];
                if (hit) Transform(b, w2c, dc);
                else for (int j = 0; j < 4; ++j) dc[j] = bd[0] * w2c.m[0][j] + bd[1] * w2c.m[1][j] + bd[2] * w2c.m[2][j];
                if (dc[3] > 1e-4f) {
                    dotX = (dc[0] / dc[3] * 0.5f + 0.5f) * width;
                    dotY = (0.5f - dc[1] / dc[3] * 0.5f) * height;
                }
            }
            // User, Dec 18: the dot only, no beam from the gun (for now).
            // The dot: a soft red glow and a bright core.
            constexpr int kSides = 16;
            for (int pass = 0; pass < 2; ++pass)
            {
                const float r = pass == 0 ? 0.20f : 0.075f;
                const float rx = pxX(r), ry = px(r);
                const DWORD centre = pass == 0 ? Argb(0.40f, 255, 20, 10) : Argb(1.0f, 255, 120, 100);
                const DWORD edge = pass == 0 ? Argb(0.0f, 255, 0, 0) : Argb(0.95f, 255, 10, 0);
                n = 0;
                for (int i = 0; i < kSides; ++i)
                {
                    const float a0 = 6.2831853f * i / kSides, a1 = 6.2831853f * (i + 1) / kSides;
                    q[n++] = { dotX, dotY, 0.0f, 1.0f, centre };
                    q[n++] = { dotX + std::cos(a0) * rx, dotY + std::sin(a0) * ry, 0.0f, 1.0f, edge };
                    q[n++] = { dotX + std::cos(a1) * rx, dotY + std::sin(a1) * ry, 0.0f, 1.0f, edge };
                }
                device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, kSides, q, sizeof(LaserVertex));
            }
        }
        EndOverlay(device);
        ++g_crosshairs;
        return;
    }
    if (style==Reticle::Diamond)
    {
        // A save may load directly into this weapon. Draw the same white
        // diamond brackets and centre dot until the SMP has been seen.
        const float r=GetConfig().reticleSizeDeg*.70710678f;
        const float x=pxX(r), y=px(r);
        LaserVertex edges[16];
        Diamond(edges,cx,cy,x,y,tint);
        device->DrawPrimitiveUP(D3DPT_LINELIST,8,edges,sizeof(LaserVertex));
    }
    const bool useRifle=style==Reticle::Rifle;
    if (useRifle || style==Reticle::Live)
    {
        // The game's reticle, ReticleSize degrees across at rest (it opens up
        // with the aim spread, like the game's), and a centre dot.
        const float extent=useRifle ? (useArt ? kSmpExtent : g_rifleExtent) : g_restExtent;
        const float scaleY = px(0.5f * GetConfig().reticleSizeDeg) / extent;
        const float scaleX = pxX(0.5f * GetConfig().reticleSizeDeg) / extent;
        device->SetFVF(kFvf2D);
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        std::vector<TexVertex> verts;
        for (const Piece& p : (useRifle ? riflePieces : g_shown))
        {
            verts.assign(p.vertices.begin(), p.vertices.end());
            for (TexVertex& tv : verts)
            {
                // Turned 45 degrees: a diamond instead of the game's square (user request 2026-12-08).
                constexpr float kR = 0.70710678f;
                const float rx = (tv.x - tv.y) * kR, ry = (tv.x + tv.y) * kR;
                tv.x = cx + rx * scaleX - 0.5f;
                tv.y = cy + ry * scaleY - 0.5f;
                tv.z = 0.0f;
                tv.rhw = 1.0f;
                tv.color = tint;
            }
            device->SetTexture(0, p.texture);
            device->DrawIndexedPrimitiveUP(D3DPT_TRIANGLELIST, 0, static_cast<UINT>(verts.size()),
                                           static_cast<UINT>(p.indices.size() / 3), p.indices.data(), D3DFMT_INDEX16,
                                           verts.data(), sizeof(TexVertex));
        }
    }
    if (style!=Reticle::None)
    {
        device->SetTexture(0, nullptr);
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
        device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        device->SetFVF(kLaserFvf);
        // Centre dot
        const float d = (std::max)(px(0.035f), 1.0f), dx = (std::max)(pxX(0.035f), 1.0f);
        const LaserVertex dot[4] = { { cx - dx, cy - d, 0.0f, 1.0f, tint }, { cx + dx, cy - d, 0.0f, 1.0f, tint },
                                     { cx - dx, cy + d, 0.0f, 1.0f, tint }, { cx + dx, cy + d, 0.0f, 1.0f, tint } };
        device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, dot, sizeof(LaserVertex));
    }
    else if (g_restExtent > 0.0f)
    {
        // The game shows no reticle right now (scanner out, zoomed...): neither do we.
    }
    else
    {
        // Until the game has drawn its reticle once: a small cross.
        plus(arm, half, tint);
        device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 4, v, sizeof(LaserVertex));
    }
    EndOverlay(device);
    ++g_crosshairs;
}

void DrawCrosshair(IDirect3DDevice9* device)
{
    const unsigned empty=muzzle::EmptyPairHands();
    if (!(empty&2u)) DrawWeaponCrosshair(device, false);
    if (!(empty&1u) && !wheel::Unarmed() && (gamestate::HoldsWeaponType("Dual SMP Rifles") || gamestate::HoldsWeaponType("Dual Shotguns")))
        DrawWeaponCrosshair(device, true);
}

bool IsGameCrosshair(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, UINT startVertex, UINT primitiveCount)
{
    if (!g_hideThisFrame || !GetConfig().hideCrosshair || primitiveCount == 0 || primitiveCount > 64)
        return false;
    DWORD fvf = 0;
    if (FAILED(device->GetFVF(&fvf)) || fvf != kFvf2D)
        return false;

    UINT count = 0;
    switch (type)
    {
    case D3DPT_POINTLIST:     count = primitiveCount; break;
    case D3DPT_LINELIST:      count = primitiveCount * 2; break;
    case D3DPT_LINESTRIP:     count = primitiveCount + 1; break;
    case D3DPT_TRIANGLELIST:  count = primitiveCount * 3; break;
    case D3DPT_TRIANGLESTRIP:
    case D3DPT_TRIANGLEFAN:   count = primitiveCount + 2; break;
    default:                  return false;
    }
    const bool hidden = CheckVertices(device, startVertex, count);
    if (hidden && type == D3DPT_POINTLIST && count == 1)
        NoteReticleDot(device, startVertex);   // the reticle's centre dot: its colour says "enemy"
    return hidden;
}

bool IsGameCrosshairIndexed(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, INT baseVertex, UINT minIndex,
                            UINT numVertices, UINT startIndex, UINT primitiveCount)
{
    if (!g_hideThisFrame || !GetConfig().hideCrosshair || primitiveCount == 0 || primitiveCount > 64 ||
        numVertices == 0 || numVertices > 256 || baseVertex < 0)
        return false;
    DWORD fvf = 0;
    if (FAILED(device->GetFVF(&fvf)) || fvf != kFvf2D)
        return false;
    const bool hidden = CheckVertices(device, static_cast<UINT>(baseVertex) + minIndex, numVertices);
    if (hidden && type == D3DPT_TRIANGLELIST)
        NoteReticlePiece(device, baseVertex, minIndex, numVertices, startIndex, primitiveCount);
    return hidden;
}

namespace {
// Reads one 2D vertex (x, y, colour, u, v) of the current stream.
bool Read2D(IDirect3DDevice9* device, UINT startVertex, UINT count, float (*xy)[2], DWORD* colors, float (*uv)[2])
{
    IDirect3DVertexBuffer9* buffer = nullptr;
    UINT offset = 0, stride = 0;
    if (FAILED(device->GetStreamSource(0, &buffer, &offset, &stride)) || !buffer)
        return false;
    bool ok = false;
    void* data = nullptr;
    if (stride >= 28 && SUCCEEDED(buffer->Lock(offset + startVertex * stride, count * stride, &data, D3DLOCK_READONLY)) && data)
    {
        for (UINT i = 0; i < count; ++i)
        {
            const BYTE* p = static_cast<const BYTE*>(data) + i * stride;
            const float* f = reinterpret_cast<const float*>(p);
            if (xy) { xy[i][0] = f[0]; xy[i][1] = f[1]; }
            if (colors) colors[i] = *reinterpret_cast<const DWORD*>(p + 16);
            if (uv) { uv[i][0] = f[5]; uv[i][1] = f[6]; }
        }
        buffer->Unlock();
        ok = true;
    }
    buffer->Release();
    return ok;
}

void NoteReticlePiece(IDirect3DDevice9* device, INT baseVertex, UINT minIndex, UINT numVertices, UINT startIndex,
                      UINT primitiveCount)
{
    // Only the reticle's small bitmaps (a font atlas near the centre is text, not reticle).
    IDirect3DBaseTexture9* texture = nullptr;
    if (FAILED(device->GetTexture(0, &texture)) || !texture)
        return;
    bool smallTexture = false;
    if (texture->GetType() == D3DRTYPE_TEXTURE)
    {
        D3DSURFACE_DESC desc{};
        smallTexture = SUCCEEDED(static_cast<IDirect3DTexture9*>(texture)->GetLevelDesc(0, &desc)) && desc.Width <= 128 &&
                desc.Height <= 128;
    }
    if (!smallTexture)
    {
        texture->Release();
        return;
    }

    Piece piece;
    piece.vertices.resize(numVertices);
    std::vector<float> xy(numVertices * 2), uv(numVertices * 2);
    std::vector<DWORD> colors(numVertices);
    bool ok = Read2D(device, static_cast<UINT>(baseVertex) + minIndex, numVertices,
                     reinterpret_cast<float(*)[2]>(xy.data()), colors.data(), reinterpret_cast<float(*)[2]>(uv.data()));

    IDirect3DIndexBuffer9* ib = nullptr;
    if (ok && SUCCEEDED(device->GetIndices(&ib)) && ib)
    {
        D3DINDEXBUFFER_DESC ibDesc{};
        ib->GetDesc(&ibDesc);
        const UINT size = ibDesc.Format == D3DFMT_INDEX32 ? 4 : 2;
        const UINT count = primitiveCount * 3;
        void* data = nullptr;
        ok = SUCCEEDED(ib->Lock(startIndex * size, count * size, &data, D3DLOCK_READONLY)) && data;
        if (ok)
        {
            piece.indices.resize(count);
            for (UINT i = 0; i < count && ok; ++i)
            {
                const UINT v = size == 4 ? static_cast<const UINT*>(data)[i] : static_cast<const WORD*>(data)[i];
                ok = v >= minIndex && v < minIndex + numVertices;
                piece.indices[i] = static_cast<WORD>(v - minIndex);
            }
            ib->Unlock();
        }
        ib->Release();
    }
    else
    {
        ok = false;
    }
    if (!ok)
    {
        texture->Release();
        return;
    }

    D3DVIEWPORT9 vp;
    device->GetViewport(&vp);
    const float cx = vp.X + 0.5f * vp.Width, cy = vp.Y + 0.5f * vp.Height;
    for (UINT i = 0; i < numVertices; ++i)
    {
        TexVertex& v = piece.vertices[i];
        v.x = xy[i * 2] - cx;
        v.y = xy[i * 2 + 1] - cy;
        v.z = 0.0f;
        v.rhw = 1.0f;
        v.color = colors[i];
        v.u = uv[i * 2];
        v.v = uv[i * 2 + 1];
        if (IsEnemyColor(colors[i]))
            g_enemyFrame = stereo::FrameNumber();
    }

    const unsigned frame = stereo::FrameNumber();
    if (frame != g_buildFrame)
    {
        ReleasePieces(g_building);   // left over from a frame that wasn't shown
        g_buildFrame = frame;
    }
    piece.texture = texture;   // keeps the reference
    g_building.push_back(std::move(piece));
    ++g_reticleSprites;
    if (!g_loggedReticle)
    {
        g_loggedReticle = true;
        VR_LOG_INFO("Crosshair: drawing the game's own reticle pieces (centre bitmap and frame) where the gun points.");
    }
}

void NoteReticleDot(IDirect3DDevice9* device, UINT startVertex)
{
    DWORD color = 0;
    if (Read2D(device, startVertex, 1, nullptr, &color, nullptr) && IsEnemyColor(color))
        g_enemyFrame = stereo::FrameNumber();
}

bool CheckVertices(IDirect3DDevice9* device, UINT startVertex, UINT count)
{
    IDirect3DVertexBuffer9* buffer = nullptr;
    UINT offset = 0, stride = 0;
    if (FAILED(device->GetStreamSource(0, &buffer, &offset, &stride)) || !buffer)
        return false;
    bool crosshair = false;
    void* data = nullptr;
    if (stride >= 16 && SUCCEEDED(buffer->Lock(offset + startVertex * stride, count * stride, &data, D3DLOCK_READONLY)) &&
        data)
    {
        D3DVIEWPORT9 vp;
        device->GetViewport(&vp);
        const float cx = vp.X + 0.5f * vp.Width, cy = vp.Y + 0.5f * vp.Height;
        const float radius = 0.12f * static_cast<float>(vp.Height);
        crosshair = true;
        for (UINT i = 0; i < count && crosshair; ++i)
        {
            const float* p = reinterpret_cast<const float*>(static_cast<const BYTE*>(data) + i * stride);
            crosshair = std::fabs(p[0] - cx) <= radius && std::fabs(p[1] - cy) <= radius;
        }
        buffer->Unlock();
    }
    else if (!g_loggedLockFail)
    {
        g_loggedLockFail = true;
        VR_LOG_WARN("Crosshair: could not read the game's 2D vertices; the flat crosshair stays visible.");
    }
    buffer->Release();

    if (crosshair)
    {
        ++g_hidden;
        if (!g_loggedHide)
        {
            g_loggedHide = true;
            VR_LOG_INFO("Crosshair: hiding the game's flat crosshair (2D draws at the screen centre).");
        }
    }
    return crosshair;
}
} // namespace

void OnDeviceReset()
{
    g_scope.Reset();
    ReleaseQueries();
    g_hitValid = false;
    g_smpHitItem=0;
    stereo::SetSmpScopeAimDistance(0.f);
    if (g_state)
    {
        g_state->Release();
        g_state = nullptr;
    }
    if (g_lensTexture)
    {
        g_lensTexture->Release();
        g_lensTexture = nullptr;
    }
    ReleasePieces(g_building);   // taken again from the game's next reticle draw
    ReleasePieces(g_shown);
    ReleasePieces(g_rifleFrame);
    ReleasePieces(g_smpArt);
    g_triedSmpArt=false;
    g_rifleExtent=0;
}

void LogStats()
{
    if (g_crosshairs || g_hidden)
        VR_LOG_INFO("Sight: %lu crosshairs drawn, %lu depth probe sets, %lu game crosshair draws hidden | gun ray %s %.0f cm",
                    g_crosshairs, g_probeSets, g_hidden, g_hitValid ? "hits at" : "no hit,", g_hitCm);
    if (g_mutantDrawn)
        VR_LOG_INFO("Sight: %lu of those were the mutant X.", g_mutantDrawn);
}

} // namespace vr::sight
