#include "config.hpp"
#include "wheel.hpp"

#include "gamestate.hpp"
#include "log.hpp"
#include "stereo.hpp"
#include "waypoint.hpp"

#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace vr::wheel {
namespace {

constexpr float kPi = 3.14159265f;

// Inventory items per slot (Inventory2.hpp): single, dual (0 = none).
constexpr int kItems[kSlots][2] = { {2,3}, {4,0}, {5,0}, {6,0}, {7,0}, {8,0}, {9,0}, {10,0} };
const char* const kNames[kSlots] = { "DESERT EAGLE", "SMG", "DUAL SMGS", "SHOTGUN", "DUAL SHOTGUNS", "SNIPER RIFLE", "BBG", "MESON CANNON" };
const char* const kDualNames[kSlots] = { "DUAL EAGLES", nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr };

// Layout, centimetres, in the wheel's plane.
constexpr float kDistance   = 42.0f;   // in front of the eyes, where it opened
constexpr float kRing       = 15.0f;   // slot centres from the middle
constexpr float kSlotRadius = 5.45f;
constexpr float kTextHeight = 1.3f;
constexpr float kTextWidth  = 10.5f;
constexpr int   kSegments   = 28;

// ---- State ------------------------------------------------------------------
bool  g_open = false;
bool  g_unarmed = false;
DWORD g_lastUpdate = 0;
int   g_hover = -1;
float g_cursor[2] = {};
float g_start[3] = {}, g_rightLocal[3] = {}, g_upLocal[3] = {};
bool g_cancelled = false;
float g_offset[3] = {};          // wheel centre from the head (world, fixed while open)
float g_left[3] = {}, g_up[3] = {};
bool  g_owned[13] = {};
bool  g_ownedKnown = false;
int   g_current = 0;
unsigned long g_opens = 0, g_draws = 0;

// ---- The game's large UI font (ui_font.cpp): UI_A51FONTLARGE.font + .xbmp from PRELOAD ----
IDirect3DTexture9*    g_fontTex = nullptr;
bool                  g_fontTried = false;
struct Glyph { uint16_t x, y, w; };
std::vector<Glyph>    g_glyphs;
uint16_t              g_cmap[256] = {};
bool                  g_cmapUsed[256] = {};
int                   g_fontHeight = 0, g_fontW = 0, g_fontH = 0;
IDirect3DStateBlock9* g_state = nullptr;

bool ReadPreload(const char* want, std::vector<BYTE>& out)
{
    wchar_t exe[MAX_PATH];
    const DWORD len = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (len == 0 || len >= MAX_PATH)
        return false;
    std::wstring dir(exe, len);
    dir.resize(dir.find_last_of(L"\\/") + 1);
    std::vector<BYTE> dfs;
    {
        FILE* file = nullptr;
        if (_wfopen_s(&file, (dir + L"PRELOAD.DFS").c_str(), L"rb") != 0 || !file)
            return false;
        BYTE chunk[4096];
        size_t got;
        while ((got = std::fread(chunk, 1, sizeof(chunk), file)) > 0 && dfs.size() < (1u << 20))
            dfs.insert(dfs.end(), chunk, chunk + got);
        std::fclose(file);
    }
    auto u32 = [&](size_t at) -> uint32_t {
        uint32_t v = 0;
        if (at + 4 <= dfs.size())
            std::memcpy(&v, &dfs[at], 4);
        return v;
    };
    auto str = [&](size_t at) -> std::string {
        std::string s;
        while (at < dfs.size() && dfs[at] && s.size() < 260)
            s += static_cast<char>(dfs[at++]);
        return s;
    };
    // dfs_header (io_dfs.hpp): 'XDFS', version 3, files +36, strings +44, count +20.
    if (dfs.size() < 48 || u32(0) != 0x58444653u || u32(4) != 3 || u32(24) != 1)
        return false;
    const uint32_t files = u32(36), strings = u32(44), count = u32(20);
    uint32_t offset = 0, length = 0;
    for (uint32_t i = 0; i < count && i < 4096; ++i)
    {
        const size_t e = files + 24u * i;
        if (e + 24 > dfs.size())
            return false;
        std::string name = str(strings + u32(e)) + str(strings + u32(e + 4)) + str(strings + u32(e + 12));
        for (char& c : name)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (name == want)
        {
            offset = u32(e + 16);
            length = u32(e + 20);
            break;
        }
    }
    if (length < 6 || length > (4u << 20))
        return false;
    out.resize(length);
    FILE* data = nullptr;
    if (_wfopen_s(&data, (dir + L"PRELOAD.000").c_str(), L"rb") != 0 || !data)
        return false;
    const bool ok = _fseeki64(data, offset, SEEK_SET) == 0 && std::fread(out.data(), 1, length, data) == length;
    std::fclose(data);
    return ok;
}

// hud_Icon.cpp uses cell 3 of HUD_ICON.XBMP for ICON_WAYPOINT.
IDirect3DTexture9* g_icons=nullptr;
bool g_iconsTried=false;
IDirect3DTexture9* WaypointAtlas(IDirect3DDevice9* device)
{
    if (g_iconsTried) return g_icons;
    g_iconsTried=true;
    std::vector<BYTE> image;
    constexpr int header[]={16384,0,64,64,64,3,0,3};
    if (!ReadPreload("HUD_ICON.XBMP",image) || image.size()!=sizeof(header)+16384 ||
        std::memcmp(image.data(),header,sizeof header)!=0) {
        VR_LOG_WARN("Objectives: HUD_ICON unavailable, using a plain green triangle.");
        return nullptr;
    }
    IDirect3DTexture9* tex=nullptr;
    if (FAILED(device->CreateTexture(64,64,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&tex,nullptr)) || !tex)
        return nullptr;
    D3DLOCKED_RECT lock{};
    if (FAILED(tex->LockRect(0,&lock,nullptr,0))) { tex->Release(); return nullptr; }
    for (int y=0;y<64;++y)
        std::memcpy(static_cast<BYTE*>(lock.pBits)+y*lock.Pitch,image.data()+sizeof(header)+y*256,256);
    tex->UnlockRect(0);
    VR_LOG_INFO("Objectives: using the game's green waypoint triangle.");
    return g_icons=tex;
}

IDirect3DTexture9* FontTexture(IDirect3DDevice9* device)
{
    if (g_fontTex || g_fontTried)
        return g_fontTex;
    g_fontTried = true;
    std::vector<BYTE> font, image;
    if (!ReadPreload("UI_A51FONTLARGE.FONT", font) || !ReadPreload("UI_A51FONTLARGE.XBMP", image))
    {
        VR_LOG_WARN("Weapon wheel: the game's large font could not be read from PRELOAD; the wheel has no names.");
        return nullptr;
    }
    // .font: u16 CMapSize, u16 NumChars, u16 Height, charmap[CMapSize] {u16 character, u16 bitmap},
    // Character[NumChars] {u16 X, Y, W} (ui_font.cpp:130, packed).
    uint16_t head[3];
    std::memcpy(head, font.data(), sizeof(head));
    const size_t need = 6 + head[0] * 4u + head[1] * 6u;
    if (head[0] < 256 || head[1] == 0 || head[2] == 0 || head[2] > 64 || font.size() < need)
    {
        VR_LOG_WARN("Weapon wheel: the game's font file is not as expected; the wheel has no names.");
        return nullptr;
    }
    for (int c = 0; c < 256; ++c)
    {
        uint16_t entry[2];
        std::memcpy(entry, &font[6 + 4 * c], 4);
        g_cmapUsed[c] = entry[0] != 0 && entry[1] < head[1];
        g_cmap[c]     = entry[1];
    }
    g_glyphs.resize(head[1]);
    std::memcpy(g_glyphs.data(), &font[6 + head[0] * 4u], head[1] * 6u);
    g_fontHeight = head[2];
    // xbitmap: 32-byte header (DataSize, ClutSize, Width, Height, PW, Flags, NMips, Format 3 = ARGB 8888).
    int32_t h[8];
    if (image.size() < 32)
        return nullptr;
    std::memcpy(h, image.data(), sizeof(h));
    g_fontW = h[2];
    g_fontH = h[3];
    if (h[1] != 0 || h[7] != 3 || g_fontW < 16 || g_fontH < 16 || g_fontW > 1024 || g_fontH > 1024 || h[4] != g_fontW ||
        32u + static_cast<size_t>(g_fontW) * g_fontH * 4 > image.size())
    {
        VR_LOG_WARN("Weapon wheel: the game's font image is not as expected; the wheel has no names.");
        return nullptr;
    }
    // Glyphs as alpha: if the art has no alpha, its brightness is the alpha.
    const BYTE* px = image.data() + 32;
    bool hasAlpha = false;
    for (size_t i = 0; i < static_cast<size_t>(g_fontW) * g_fontH && !hasAlpha; ++i)
        hasAlpha = px[i * 4 + 3] != 0xFF;
    IDirect3DTexture9* tex = nullptr;
    if (FAILED(device->CreateTexture(g_fontW, g_fontH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)) || !tex)
        return nullptr;
    D3DLOCKED_RECT locked;
    if (FAILED(tex->LockRect(0, &locked, nullptr, 0)))
    {
        tex->Release();
        return nullptr;
    }
    for (int y = 0; y < g_fontH; ++y)
    {
        BYTE* row = static_cast<BYTE*>(locked.pBits) + static_cast<size_t>(y) * locked.Pitch;
        for (int x = 0; x < g_fontW; ++x)
        {
            const BYTE* s = px + (static_cast<size_t>(y) * g_fontW + x) * 4;   // B G R A
            const BYTE a  = hasAlpha ? s[3] : static_cast<BYTE>((s[0] + s[1] * 2 + s[2]) / 4);
            row[x * 4 + 0] = row[x * 4 + 1] = row[x * 4 + 2] = 0xFF;
            row[x * 4 + 3] = a;
        }
    }
    tex->UnlockRect(0);
    g_fontTex = tex;
    VR_LOG_INFO("Weapon wheel: using the game's large UI font (%d glyphs, %dx%d, line %d px, %s).", head[1], g_fontW,
                g_fontH, g_fontHeight, hasAlpha ? "its alpha" : "brightness as alpha");
    return g_fontTex;
}

// ---- Geometry ---------------------------------------------------------------
struct Vtx
{
    float x, y, z, rhw;
    DWORD color;
    float u, v;
};
constexpr DWORD kFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;
constexpr int   kCap = 6144;

struct Eye
{
    D3DMATRIX view, proj;
    float width, height;
    float centre[3];
    const float* left = g_left;
    const float* up = g_up;
};

// A point of the wheel's plane (right, up from the middle, cm) on this eye's image.
bool Project(const Eye& e, float right, float up, float u, float v, DWORD color, Vtx& out)
{
    float p[3];
    for (int c = 0; c < 3; ++c)
        p[c] = e.centre[c] - e.left[c] * right + e.up[c] * up;
    float eye[4], clip[4];
    for (int j = 0; j < 4; ++j)
        eye[j] = p[0] * e.view.m[0][j] + p[1] * e.view.m[1][j] + p[2] * e.view.m[2][j] + e.view.m[3][j];
    for (int j = 0; j < 4; ++j)
        clip[j] = eye[0] * e.proj.m[0][j] + eye[1] * e.proj.m[1][j] + eye[2] * e.proj.m[2][j] + eye[3] * e.proj.m[3][j];
    if (clip[3] < 5.0f)
        return false;
    out.x     = (clip[0] / clip[3] * 0.5f + 0.5f) * e.width;
    out.y     = (0.5f - clip[1] / clip[3] * 0.5f) * e.height;
    out.z     = 0.0f;
    out.rhw   = 1.0f / clip[3];
    out.color = color;
    out.u     = u;
    out.v     = v;
    return true;
}

// Battery and counter use one stereo billboard. A dark backing keeps the
// thin edges visible against both the lunar floor and the black sky. The
// seven-segment digits work even when the game font has not loaded yet.
constexpr DWORD kChargeColours[]={0xFFFF5555,0xFFFFBD43,0xFF4FF889};
struct BatteryBadge
{
    static constexpr float width=8.2f; // of the backing, in the units below
    Vtx vertices[144]{};
    int count=0;
    bool Build(const Eye& e,float x,int charge) {
        count=0;
        if (charge<0 || charge>2) return false;
        const DWORD colour=kChargeColours[charge],dark=0xFF08121B;
        bool valid=true;
        auto quad=[&](float l,float b,float r,float t,DWORD ink,float shear=0.f) {
            Vtx q[4];
            if (count+6>144 || !Project(e,x+l,b,0,0,ink,q[0]) || !Project(e,x+r,b,0,0,ink,q[1]) ||
                !Project(e,x+l+shear,t,0,0,ink,q[2]) || !Project(e,x+r+shear,t,0,0,ink,q[3])) {
                valid=false;
                return;
            }
            for (int k:{0,1,2,2,1,3}) vertices[count++]=q[k];
        };
        quad(-4.1f,-1.47f,4.1f,1.47f,0xDA060E17);
        quad(-3.62f,-.84f,-.76f,.84f,colour);
        quad(-.76f,-.40f,-.47f,.40f,colour);
        quad(-3.41f,-.63f,-.97f,.63f,dark);
        if (!charge) {
            quad(-3.58f,-1.14f,-2.99f,1.14f,dark,2.16f);
            quad(-3.46f,-1.14f,-3.11f,1.14f,colour,2.16f);
        }
        for (int j=0;j<charge;++j) {
            const float l=-3.26f+1.14f*j;
            quad(l,-.48f,l+1.f,.48f,colour);
        }
        auto digit=[&](float l,int d,DWORD ink) {
            const float r=l+.94f;
            if (d!=1) {
                quad(l,.63f,r,.82f,ink);
                quad(l,-.82f,r,-.63f,ink);
                quad(l,-.66f,l+.19f,.01f,ink);
            }
            if (d==0) quad(l,-.01f,l+.19f,.66f,ink);
            if (d==2) quad(l,-.095f,r,.095f,ink);
            quad(r-.19f,0,r,.82f,ink);
            if (d!=2) quad(r-.19f,-.82f,r,0,ink);
        };
        digit(.14f,charge,colour);
        quad(1.38f,-.91f,1.57f,.91f,0xFFCAD7DC,.71f);
        digit(2.62f,2,0xFFF4FAFF);
        return valid;
    }
};

int Disc(const Eye& e, Vtx* v, float cx, float cy, float r, DWORD color)
{
    int n = 0;
    for (int i = 0; i < kSegments; ++i)
    {
        const float a0 = 2.0f * kPi * i / kSegments, a1 = 2.0f * kPi * (i + 1) / kSegments;
        if (!Project(e, cx, cy, 0, 0, color, v[n]) ||
            !Project(e, cx + r * std::sin(a0), cy + r * std::cos(a0), 0, 0, color, v[n + 1]) ||
            !Project(e, cx + r * std::sin(a1), cy + r * std::cos(a1), 0, 0, color, v[n + 2]))
            return 0;
        n += 3;
    }
    return n;
}

int Ring(const Eye& e, Vtx* v, float cx, float cy, float r0, float r1, DWORD color)
{
    int n = 0;
    for (int i = 0; i < kSegments; ++i)
    {
        const float a0 = 2.0f * kPi * i / kSegments, a1 = 2.0f * kPi * (i + 1) / kSegments;
        Vtx q[4];
        if (!Project(e, cx + r0 * std::sin(a0), cy + r0 * std::cos(a0), 0, 0, color, q[0]) ||
            !Project(e, cx + r1 * std::sin(a0), cy + r1 * std::cos(a0), 0, 0, color, q[1]) ||
            !Project(e, cx + r0 * std::sin(a1), cy + r0 * std::cos(a1), 0, 0, color, q[2]) ||
            !Project(e, cx + r1 * std::sin(a1), cy + r1 * std::cos(a1), 0, 0, color, q[3]))
            return 0;
        v[n++] = q[0]; v[n++] = q[1]; v[n++] = q[2];
        v[n++] = q[2]; v[n++] = q[1]; v[n++] = q[3];
    }
    return n;
}

// The menus' greens (menu_style.cpp): the selection bar, its bright edge, the panel.
constexpr DWORD kSelected = 0xE0188056u, kSelectedOff = 0xB0124030u, kBright = 0xFF96FFCDu;
constexpr DWORD kPlate = 0xC00C2A20u, kPlateOff = 0x70081410u, kInk = 0xFFECFAF3u, kInkOff = 0x807A9287u;

// One line of the game's font, centred on (cx, cy), at most kTextWidth wide.
int Text(const Eye& e, Vtx* v, int room, const char* text, float cx, float cy, DWORD color)
{
    if (!g_fontTex || !text)
        return 0;
    float widthPx = 0.0f;
    for (const char* c = text; *c; ++c)
    {
        const unsigned char ch = static_cast<unsigned char>(*c);
        if (g_cmapUsed[ch])
            widthPx += g_glyphs[g_cmap[ch]].w;
        else if (ch == ' ')
            widthPx += g_fontHeight * 0.3f;
    }
    if (widthPx <= 0.0f)
        return 0;
    float scale = kTextHeight / g_fontHeight;             // cm per font pixel
    scale = (std::min)(scale, kTextWidth / widthPx);
    float x = cx - widthPx * scale * 0.5f;
    const float top = cy + g_fontHeight * scale * 0.5f, bottom = cy - g_fontHeight * scale * 0.5f;
    int n = 0;
    for (const char* c = text; *c && n + 6 <= room; ++c)
    {
        const unsigned char ch = static_cast<unsigned char>(*c);
        if (!g_cmapUsed[ch])
        {
            if (ch == ' ')
                x += g_fontHeight * 0.3f * scale;
            continue;
        }
        const Glyph& g = g_glyphs[g_cmap[ch]];
        const float u0 = static_cast<float>(g.x) / g_fontW, u1 = static_cast<float>(g.x + g.w) / g_fontW;
        const float v0 = static_cast<float>(g.y) / g_fontH, v1 = static_cast<float>(g.y + g_fontHeight) / g_fontH;
        const float x1 = x + g.w * scale;
        Vtx q[4];
        if (!Project(e, x, top, u0, v0, color, q[0]) || !Project(e, x1, top, u1, v0, color, q[1]) ||
            !Project(e, x, bottom, u0, v1, color, q[2]) || !Project(e, x1, bottom, u1, v1, color, q[3]))
            return n;
        v[n++] = q[0]; v[n++] = q[1]; v[n++] = q[2];
        v[n++] = q[2]; v[n++] = q[1]; v[n++] = q[3];
        x = x1;
    }
    return n;
}

void SlotCentre(int slot, float& x, float& y)
{
    const float a = slot * 2.0f * kPi / kSlots;   // 0 = top, clockwise
    x = kRing * std::sin(a);
    y = kRing * std::cos(a);
}

bool BeginOverlay(IDirect3DDevice9* device, UINT width, UINT height)
{
    if (!g_state && FAILED(device->CreateStateBlock(D3DSBT_ALL, &g_state)))
        return false;
    g_state->Capture();
    D3DVIEWPORT9 viewport = { 0, 0, width, height, 0.0f, 1.0f };
    device->SetViewport(&viewport);
    device->SetVertexShader(nullptr);
    device->SetPixelShader(nullptr);
    device->SetFVF(kFvf);
    device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xFu);
    device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    if (FAILED(device->BeginScene()))
    {
        g_state->Apply();
        return false;
    }
    return true;
}

void UseTexture(IDirect3DDevice9* device, IDirect3DTexture9* tex)
{
    device->SetTexture(0, tex);
    device->SetTextureStageState(0, D3DTSS_COLOROP, tex ? D3DTOP_MODULATE : D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, tex ? D3DTA_TEXTURE : D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, tex ? D3DTOP_MODULATE : D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, tex ? D3DTA_TEXTURE : D3DTA_DIFFUSE);
}

} // namespace

int Update(bool enabled, bool tracked, bool held, const float hand[3], bool highEnough)
{
    const DWORD now = GetTickCount();
    const bool stale = g_open && now - g_lastUpdate > 250;
    g_lastUpdate = now;
    // Height only gates opening. The bottom slot and release can both be low.
    // A downward reach can obscure the controller. Freeze the highlight
    // while the squeeze is confirmed, never commit an untracked release.
    if (g_open && enabled && held && !stale && !tracked) return -1;
    if (!enabled || !tracked || stale || (!g_open && !highEnough))
    {
        g_cancelled = !tracked || held;
        g_open = false;
        return -1;
    }
    if (!held)
    {
        g_cancelled = false;
        if (!g_open) return -1;
        g_open = false;
        // Commit only the last position seen while squeezed. Recheck the
        // inventory in case a pickup or discard happened with the wheel up.
        g_ownedKnown = gamestate::OwnedWeapons(g_owned, g_current);
        return g_hover;
    }
    if (g_cancelled) return -1;
    float head[3], rows[3][3];
    if (!stereo::GetHeadWorld(head, rows))
    {
        g_cancelled = true;
        g_open = false;
        return -1;
    }
    if (!g_open)
    {
        if (!stereo::GetWheelAxes(g_rightLocal, g_upLocal)) return -1;
        for (int i=0; i<3; ++i)
        {
            g_start[i] = hand[i];
            g_offset[i] = rows[2][i] * kDistance - rows[1][i] * 4.f;
            g_left[i] = rows[0][i];
            g_up[i] = rows[1][i];
        }
        g_hover = kNone;
        g_open = true;
        if (!g_opens) VR_LOG_INFO("Weapon wheel: opened at stomach height or higher. Moving down keeps it open until release.");
        ++g_opens;
    }
    g_ownedKnown = gamestate::OwnedWeapons(g_owned, g_current);
    // Project position only. Wrist rotation, walking in game and turning
    // the head do not move the cursor. Eight cm reaches the ring.
    float x = 0, y = 0;
    for (int i=0; i<3; ++i)
    {
        const float d = hand[i] - g_start[i];
        x += d * g_rightLocal[i];
        y += d * g_upLocal[i];
    }
    const float r = std::hypot(x,y);
    if (!std::isfinite(r))
    {
        g_cancelled = true;
        g_open = false;
        return -1;
    }
    const float scale = kRing / (std::max)(.08f, r);
    g_cursor[0] = x * scale;
    g_cursor[1] = y * scale;
    if (r >= .04f)
    {
        const float a = std::atan2(x,y);
        g_hover = (static_cast<int>(std::floor(a * kSlots / (2.f*kPi) + .5f)) + kSlots) % kSlots;
    }
    else if (r <= .025f)
        g_hover = kNone;
    return -1;
}

bool IsOpen()
{
    return g_open && GetTickCount() - g_lastUpdate <= 250;
}

bool SlotOwned(int slot)
{
    if (slot == kNone)
        return true;
    if (slot < 0 || slot >= kSlots)
        return false;
    if (slot == kDualShotguns)
        return SeparatePairs() && g_ownedKnown && g_owned[6] && g_owned[7];
    if (slot == kShotgun)
        return g_ownedKnown && g_owned[6] && (SeparatePairs() || !g_owned[7]);
    if (slot == kDualSmgs)
        return SeparatePairs() && g_ownedKnown && g_owned[4] && g_owned[5];
    if (slot == kSmg)
        return g_ownedKnown && g_owned[4] && (SeparatePairs() || !g_owned[5]);
    if (!g_ownedKnown)
        return true;
    return g_owned[kItems[slot][0]] || (kItems[slot][1] && g_owned[kItems[slot][1]]);
}

int CurrentSlot()
{
    if (g_unarmed || (g_ownedKnown && g_current == 0))
        return kNone;
    if (!g_ownedKnown) return -1;
    for (int s = 0; s < kSlots; ++s)
        if (g_current != 0 && (kItems[s][0] == g_current || kItems[s][1] == g_current))
            return s;
    return -1;
}

const char* SlotName(int slot)
{
    if (slot == kNone)
        return "NONE";
    if (slot < 0 || slot >= kSlots)
        return "none";
    const bool dual = g_ownedKnown && kItems[slot][1] && g_owned[kItems[slot][1]];
    return dual && kDualNames[slot] ? kDualNames[slot] : kNames[slot];
}

void SetUnarmed(bool unarmed)
{
    if (g_unarmed != unarmed)
        VR_LOG_INFO("Weapon wheel: %s.", unarmed ? "None selected; firearm put away" : "firearm brought back out");
    g_unarmed = unarmed;
}

bool Unarmed() { return g_unarmed; }

void DrawObjectives(IDirect3DDevice9* device)
{
    if (!device || IsOpen() || !GetConfig().showWaypoints) return;
    waypoint::Point points[24];
    const int count=gamestate::GetWaypoints(points,24);
    if (!count) return;
    Eye e{};
    D3DMATRIX base;
    float head[3],axes[3][3];
    if (!stereo::GetEyeFrame(&e.view,&e.proj,&base) || !stereo::GetHeadWorld(head,axes)) return;
    IDirect3DSurface9* target=nullptr;
    if (FAILED(device->GetRenderTarget(0,&target)) || !target) return;
    D3DSURFACE_DESC desc{};
    const HRESULT status=target->GetDesc(&desc);
    target->Release();
    if (FAILED(status) || !desc.Width || !desc.Height) return;
    e.width=float(desc.Width);
    e.height=float(desc.Height);
    auto* font=FontTexture(device);
    auto* icon=WaypointAtlas(device);
    if (!BeginOverlay(device,desc.Width,desc.Height)) return;
    for (int j=0;j<count;++j) {
        if (waypoint::ShowBatteries(points[j],head)) {
            Eye at=e;
            float left[3],up[3];
            for (int i=0;i<3;++i) {
                left[i]=axes[0][i]*waypoint::batteryWidth/BatteryBadge::width;
                up[i]=axes[1][i]*waypoint::batteryWidth/BatteryBadge::width;
                at.centre[i]=points[j].world[i]+(i==1 ? waypoint::batteryLift : 0.f);
            }
            at.left=left; at.up=up;
            BatteryBadge badge;
            if (badge.Build(at,0.f,points[j].batteries)) {
                UseTexture(device,nullptr);
                device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,badge.count/3,badge.vertices,sizeof(Vtx));
            }
        }
        waypoint::Marker m;
        if (!m.Locate(points[j],head,axes)) continue;
        float left[3],up[3];
        for (int i=0;i<3;++i) {
            left[i]=axes[0][i]*m.depth/56.f;
            up[i]=axes[1][i]*m.depth/56.f;
            e.centre[i]=head[i]+m.depth*(axes[2][i]-m.x*axes[0][i]+m.y*axes[1][i]);
            if (!m.edge) e.centre[i]+=up[i]*2.5f;
        }
        e.left=left; e.up=up;
        // Point down over visible objectives and turn toward off-screen ones.
        Vtx vertices[4];
        auto vertex=[&](int i,float x,float y,float u,float v) {
            return Project(e,-m.dy*x+m.dx*y,m.dx*x+m.dy*y,u,v,0xff38ff59,vertices[i]);
        };
        if (!vertex(0,-1.55f,-1.55f,.76f,.01f) || !vertex(1,1.55f,-1.55f,.99f,.01f) ||
            !vertex(2,icon ? -1.55f : 0.f,1.55f,.76f,.24f) || !vertex(3,1.55f,1.55f,.99f,.24f))
            continue;
        UseTexture(device,icon);
        device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,icon ? 2 : 1,vertices,sizeof(Vtx));
        if (!font) continue;
        const float x=m.x>.36f ? -4.5f : 4.5f;
        Vtx text[288];
        int letters=Text(e,text,144,m.label,x+.075f,-.09f,0xff031006);
        letters+=Text(e,text+letters,144,m.label,x,0,0xffffffff);
        UseTexture(device,font);
        if (letters) device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,letters/3,text,sizeof(Vtx));
    }
    device->EndScene();
    g_state->Apply();
}

void Draw(IDirect3DDevice9* device)
{
    // Shown only while the input side keeps it open (a menu or a lost frame closes it).
    if (!device || !IsOpen())
        return;
    Eye e{};
    D3DMATRIX local;
    float head[3], rows[3][3];
    if (!stereo::GetEyeFrame(&e.view, &e.proj, &local) || !stereo::GetHeadWorld(head, rows))
        return;
    for (int c = 0; c < 3; ++c)
        e.centre[c] = head[c] + g_offset[c];
    IDirect3DSurface9* target = nullptr;
    if (FAILED(device->GetRenderTarget(0, &target)) || !target)
        return;
    D3DSURFACE_DESC desc;
    target->GetDesc(&desc);
    target->Release();
    e.width  = static_cast<float>(desc.Width);
    e.height = static_cast<float>(desc.Height);
    IDirect3DTexture9* font = FontTexture(device);

    static Vtx shapes[kCap], glyphs[kCap];
    int ns = 0, ng = 0;
    const int current = CurrentSlot();
    // The middle: a faint plate and a tracked cursor.
    ns += Disc(e, shapes + ns, 0.0f, 0.0f, kRing + kSlotRadius + 1.5f, 0x50000000);
    const bool centreHover = g_hover == kNone;
    ns += Disc(e, shapes + ns, 0.0f, 0.0f, kSlotRadius, centreHover ? kSelected : kPlate);
    if (current == kNone)
        ns += Ring(e, shapes + ns, 0.0f, 0.0f, kSlotRadius, kSlotRadius + 0.5f, kBright);
    ng += Text(e, glyphs + ng, kCap - ng, SlotName(kNone), 0.0f, 0.0f, centreHover ? 0xFFFFFFFFu : kInk);
    for (int s = 0; s < kSlots && ns + 3 * kSegments * 3 <= kCap; ++s)
    {
        float x, y;
        SlotCentre(s, x, y);
        const bool owned = SlotOwned(s), hover = s == g_hover;
        // The menus' selection green under the cursor (user, Dec 21); dark green plates otherwise,
        // darker for guns you don't carry.
        const DWORD plate = hover ? (owned ? kSelected : kSelectedOff) : owned ? kPlate : kPlateOff;
        ns += Disc(e, shapes + ns, x, y, kSlotRadius, plate);
        if (s == current)
            ns += Ring(e, shapes + ns, x, y, kSlotRadius, kSlotRadius + 0.5f, kBright);
        const DWORD ink = hover && owned ? 0xFFFFFFFFu : owned ? kInk : kInkOff;
        ng += Text(e, glyphs + ng, kCap - ng, SlotName(s), x, y, ink);
    }
    if (ns + kSegments * 6 <= kCap && std::hypot(g_cursor[0],g_cursor[1]) > .6f)
        ns += Ring(e, shapes + ns, g_cursor[0], g_cursor[1], .65f, .9f, 0xF0FFFFFFu);
    if (ns == 0 || !BeginOverlay(device, desc.Width, desc.Height))
        return;
    UseTexture(device, nullptr);
    device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(ns / 3), shapes, sizeof(Vtx));
    if (ng > 0 && font)
    {
        UseTexture(device, font);
        device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(ng / 3), glyphs, sizeof(Vtx));
    }
    device->EndScene();
    g_state->Apply();
    if (++g_draws == 1)
        VR_LOG_INFO("Weapon wheel: first drawn (%d shape and %d text vertices, inventory %s).", ns, ng,
                    g_ownedKnown ? "read" : "unreadable - paired slots locked");
}

void DrawTerminalLabel(IDirect3DDevice9* device, const float centre[3], const char* hint, bool ready, float progress, const char* title)
{
    Eye e{};
    D3DMATRIX local{};
    float head[3], axes[3][3];
    if (!device || !stereo::GetEyeFrame(&e.view,&e.proj,&local) || !stereo::GetHeadWorld(head,axes)) return;
    float depth=0;
    for (int i=0;i<3;++i) depth+=(centre[i]-head[i])*axes[2][i];
    if (depth<15.f) return;
    IDirect3DSurface9* target=nullptr;
    if (FAILED(device->GetRenderTarget(0,&target)) || !target) return;
    D3DSURFACE_DESC desc{};
    const HRESULT hr=target->GetDesc(&desc);
    target->Release();
    if (FAILED(hr) || !desc.Width || !desc.Height) return;
    e.width=float(desc.Width);
    e.height=float(desc.Height);
    // Keep type legible at the far side of the room and at arm's length.
    // Both eyes project the same billboard, just above the terminal.
    float left[3], up[3];
    for (int i=0;i<3;++i)
    {
        left[i]=axes[0][i]*depth/46.f;
        up[i]=axes[1][i]*depth/46.f;
        e.centre[i]=centre[i]+axes[1][i]*(std::min)(21.f,depth*.13f)+up[i]*2.5f;
    }
    e.left=left;
    e.up=up;
    const DWORD accent=ready ? 0xFF56FF8Cu : 0xFF3FE8FFu;
    Vtx panel[18], glyphs[192];
    int n=0;
    auto bar=[&](float top,float bottom,float right,DWORD colour)
    {
        Vtx a,b,c,d;
        if (!Project(e,-6.f,top,0,0,colour,a) || !Project(e,right,top,0,0,colour,b) ||
            !Project(e,-6.f,bottom,0,0,colour,c) || !Project(e,right,bottom,0,0,colour,d)) return;
        panel[n++]=a; panel[n++]=b; panel[n++]=c;
        panel[n++]=c; panel[n++]=b; panel[n++]=d;
    };
    bar(1.95f,-1.95f,6.f,0xE0081419u);
    bar(2.f,1.83f,6.f,accent);
    if (progress>0.f) bar(-1.7f,-1.95f,-6.f+12.f*progress,accent);
    auto* font=FontTexture(device);
    if (!font || !n) return;
    int letters=Text(e,glyphs,192,title,0,.75f,accent);
    letters+=Text(e,glyphs+letters,192-letters,hint,0,-.72f,0xFFFFFFFFu);
    if (!letters || !BeginOverlay(device,desc.Width,desc.Height)) return;
    UseTexture(device,nullptr);
    device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,n/3,panel,sizeof(Vtx));
    UseTexture(device,font);
    device->DrawPrimitiveUP(D3DPT_TRIANGLELIST,letters/3,glyphs,sizeof(Vtx));
    device->EndScene();
    g_state->Apply();
}

void OnDeviceReset()
{
    if (g_icons) { g_icons->Release(); g_icons=nullptr; }
    g_iconsTried=false;
    if (g_state)
    {
        g_state->Release();
        g_state = nullptr;
    }
}

} // namespace vr::wheel
