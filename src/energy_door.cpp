#include "energy_door.hpp"
#include "energy_door_shader.hpp"
#include "gamestate.hpp"
#include "stereo.hpp"
#include "log.hpp"
#include "xr_session.hpp"
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace vr::energy_door {
namespace {
using Microsoft::WRL::ComPtr;

// ASCEND3 prop #255, model A_cw_st_frcf_000: a 4 x 4 m field in a frame, turned to
// face along X. The terminal "DoorShield Control" (#256) runs #263, which destroys it.
constexpr unsigned long long kDoor = 0xA91CA89D82F97001ull;
constexpr float kPlace[3] = { 10275.f, -11900.f, -31250.f };
constexpr float kHalf = 200.f;
constexpr float kFull = 2500.f, kGone = 4000.f;   // fades out between these distances

// Retail action_object_destroy::Execute: 005A3334 calls obj_mgr::DestroyObject
// (004602F0: ecx = manager, guid, remove now). Only this call is redirected, so
// unloading the level still deletes both objects.
constexpr uintptr_t kCallSite = 0x5A3325, kCall = 0x5A3334;
constexpr unsigned char kCallBytes[] = { 0x8B, 0x48, 0x0C, 0x8B, 0x50, 0x08, 0x6A, 0x00, 0x51, 0x52, 0xB9, 0xE0, 0x68, 0x8D, 0x00,
                                         0xE8, 0xB7, 0xCF, 0xEB, 0xFF, 0x5E, 0xB8, 0x01, 0x00, 0x00, 0x00, 0x5B, 0xC2, 0x04, 0x00 };
constexpr unsigned long long kTerminal = 0xA91CA95D83128800ull;
constexpr unsigned long long kLower    = 0xA91CA95D83206000ull;   // #263, runs once and deletes itself
constexpr unsigned long long kSound    = 0x25AE555DC8454000ull;   // #735, FORCE_FIELD_DEACTIVATE at the door
constexpr float kParked[3] = { 10275.f, -32000.f, -31250.f };     // 200 m below, outside the level
constexpr size_t kMoveSlot = 0x20, kActivateSlot = 0x3C;          // object::OnMove(position*), OnActivate(flag)
constexpr uintptr_t kFocusActive = 0x168;
constexpr ULONGLONG kFade = 500, kSettle = 600;

using DestroyFn = void(__fastcall*)(uintptr_t, void*, unsigned long long, int);
DestroyFn destroy = reinterpret_cast<DestroyFn>(0x4602F0);        // the test replaces it
bool kept = false;                                                // the redirect is in place
ULONGLONG raisedAt = 0, usedUp = 0;

uintptr_t Object(unsigned long long guid)
{
    gamestate::LoreBox box{};
    return gamestate::GetScanObjectBounds(guid, box) ? box.object : 0;
}

bool Move(uintptr_t object, const float to[3])
{
    alignas(16) const float at[4] = { to[0], to[1], to[2], 0.f };
    using Fn = void(__fastcall*)(uintptr_t, void*, const float*);
    __try
    {
        // prop_surface::OnMove also refreshes the collision kept for that spot.
        (*reinterpret_cast<Fn*>(*reinterpret_cast<uintptr_t*>(object) + kMoveSlot))(object, nullptr, at);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void PlaySwitch()
{
    const uintptr_t sound = Object(kSound);
    if (!sound) return;
    using Fn = void(__fastcall*)(uintptr_t, void*, int);
    __try { (*reinterpret_cast<Fn*>(*reinterpret_cast<uintptr_t*>(sound) + kActivateSlot))(sound, nullptr, 1); }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void __fastcall DestroyFromTrigger(uintptr_t manager, void* edx, unsigned long long guid, int now)
{
    if (guid == kTerminal && Object(kTerminal)) return;
    if (guid == kDoor)
    {
        const uintptr_t door = Object(kDoor);
        if (door && Move(door, kParked))
        {
            VR_LOG_INFO("Energy door: the shield is down; its terminal can raise it again.");
            return;
        }
    }
    destroy(manager, edx, guid, now);
}

// The terminal switches itself off on its first use. Once the game's own action is
// gone, keep it live: that lets X reach it.
void KeepTerminalLive()
{
    const uintptr_t terminal = kept ? Object(kTerminal) : 0;
    if (!terminal || Object(kLower)) { usedUp = 0; return; }
    __try
    {
        int& active = *reinterpret_cast<int*>(terminal + kFocusActive);
        if (active) { usedUp = 0; return; }
        const ULONGLONG now = GetTickCount64();
        if (!usedUp) usedUp = now;
        if (now - usedUp < kSettle) return;
        active = 1;
        usedUp = 0;
        VR_LOG_INFO("Energy door: the terminal is live again.");
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { usedUp = 0; }
}

ComPtr<IDirect3DPixelShader9> shader;
ComPtr<IDirect3DStateBlock9> state;
bool failed = false;

struct Corner { float clip[4], u, v; };
struct Vertex { float x, y, z, rhw, u, v, d; };

void ToClip(const float p[3], const D3DMATRIX& view, const D3DMATRIX& proj, float out[4])
{
    float eye[4];
    for (int i = 0; i < 4; ++i)
        eye[i] = p[0] * view.m[0][i] + p[1] * view.m[1][i] + p[2] * view.m[2][i] + view.m[3][i];
    for (int i = 0; i < 4; ++i)
        out[i] = eye[0] * proj.m[0][i] + eye[1] * proj.m[1][i] + eye[2] * proj.m[2][i] + eye[3] * proj.m[3][i];
}

// Cut at the near plane, so the field stays whole when you stand right against it.
int CutNear(const Corner in[4], Corner out[5])
{
    int n = 0;
    for (int i = 0; i < 4; ++i)
    {
        const Corner &a = in[i], &b = in[(i + 1) & 3];
        const float da = a.clip[2], db = b.clip[2];
        if (da >= 0.f) out[n++] = a;
        if ((da >= 0.f) != (db >= 0.f))
        {
            const float t = da / (da - db);
            Corner c;
            for (int k = 0; k < 4; ++k) c.clip[k] = a.clip[k] + (b.clip[k] - a.clip[k]) * t;
            c.u = a.u + (b.u - a.u) * t;
            c.v = a.v + (b.v - a.v) * t;
            out[n++] = c;
        }
    }
    return n;
}

void Fail(const char* what)
{
    failed = true;
    VR_LOG_WARN("Energy door: %s failed; the field is not drawn.", what);
}
} // namespace

void Install()
{
    auto* at = reinterpret_cast<unsigned char*>(kCallSite);
    __try
    {
        if (std::memcmp(at, kCallBytes, sizeof kCallBytes))
        {
            VR_LOG_WARN("Energy door: the game's code was not recognised; the shield can only be lowered once.");
            return;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    auto* target = reinterpret_cast<unsigned char*>(kCall + 1);
    const auto rel = static_cast<int32_t>(reinterpret_cast<uintptr_t>(&DestroyFromTrigger) - (kCall + 5));
    DWORD old = 0;
    if (!VirtualProtect(target, sizeof rel, PAGE_EXECUTE_READWRITE, &old)) return;
    std::memcpy(target, &rel, sizeof rel);
    VirtualProtect(target, sizeof rel, old, &old);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(kCall), 5);
    kept = true;
    VR_LOG_INFO("Energy door: the shield terminal in Ascension can be used again and again.");
}

bool Toggle()
{
    if (!kept || Object(kLower)) return false;
    const uintptr_t door = Object(kDoor);
    if (!door) return false;
    const bool lower = gamestate::StaticObjectAt(kDoor, kPlace);
    if (!lower && !gamestate::StaticObjectAt(kDoor, kParked)) return false;
    if (!Move(door, lower ? kParked : kPlace)) return false;
    raisedAt = lower ? 0 : GetTickCount64();
    PlaySwitch();
    VR_LOG_INFO("Energy door: the terminal %s the shield.", lower ? "lowered" : "raised");
    return true;
}

void Draw(IDirect3DDevice9* device)
{
    KeepTerminalLive();
    if (!device || failed || !gamestate::StaticObjectAt(kDoor, kPlace)) return;
    gamestate::LoreBox box{};
    D3DMATRIX view, proj;
    float head[3], rows[3][3];
    if (!gamestate::GetScanObjectBounds(kDoor, box) || !stereo::GetWorldEye(&view, &proj) ||
        !stereo::GetHeadWorld(head, rows)) return;
    const float away = std::sqrt((head[0] - kPlace[0]) * (head[0] - kPlace[0]) +
                                 (head[1] - kPlace[1]) * (head[1] - kPlace[1]) +
                                 (head[2] - kPlace[2]) * (head[2] - kPlace[2]));
    if (!(away < kGone)) return;

    // The frame is a flat box: the field stands in the middle of its thin side.
    const float x = .5f * (box.min[0] + box.max[0]);
    static constexpr float side[4][2] = { {-1, 1}, {1, 1}, {1, -1}, {-1, -1} };
    Corner in[4], cut[5];
    for (int i = 0; i < 4; ++i)
    {
        const float p[3] = { x, kPlace[1] + side[i][1] * kHalf, kPlace[2] + side[i][0] * kHalf };
        ToClip(p, view, proj, in[i].clip);
        in[i].u = side[i][0] * kHalf * .01f;
        in[i].v = side[i][1] * kHalf * .01f;
    }
    const int n = CutNear(in, cut);
    ComPtr<IDirect3DSurface9> target, depth;
    D3DSURFACE_DESC desc{};
    if (n < 3 || FAILED(device->GetRenderTarget(0, target.GetAddressOf())) || FAILED(target->GetDesc(&desc)) ||
        FAILED(device->GetDepthStencilSurface(depth.GetAddressOf())) || !depth) return;   // never through walls
    Vertex fan[5];
    for (int i = 0; i < n; ++i)
    {
        const float* c = cut[i].clip;
        if (!(c[3] > .01f)) return;
        const float inv = 1.f / c[3];
        fan[i] = { desc.Width * (.5f + .5f * c[0] * inv) - .5f, desc.Height * (.5f - .5f * c[1] * inv) - .5f,
                   c[2] * inv, inv, cut[i].u, cut[i].v, c[3] * .01f };
    }
    if (!shader && FAILED(device->CreatePixelShader(kEnergyDoor_main, shader.GetAddressOf()))) return Fail("shader");
    if (!state && FAILED(device->CreateStateBlock(D3DSBT_ALL, state.GetAddressOf()))) return Fail("state block");
    if (FAILED(state->Capture())) return;

    // Both eyes of a frame share one display time, so they see the same arcs.
    const float seconds = static_cast<float>((xr::DisplayTimeNs() / 1000000) % 1800000) * .001f;
    const float raised = raisedAt ? std::clamp((GetTickCount64() - raisedAt) / float(kFade), 0.f, 1.f) : 1.f;
    const float strength = raised * std::clamp((kGone - away) / (kGone - kFull), 0.f, 1.f);
    const float params[4] = { seconds, kHalf * .01f, strength, 0.f };
    const D3DVIEWPORT9 viewport = { 0, 0, desc.Width, desc.Height, 0.f, 1.f };
    device->SetViewport(&viewport);
    device->SetVertexShader(nullptr);
    device->SetPixelShader(shader.Get());
    device->SetPixelShaderConstantF(0, params, 1);
    device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1 | D3DFVF_TEXCOORDSIZE3(0));
    device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    device->SetRenderState(D3DRS_ZENABLE, D3DZB_TRUE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESSEQUAL);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    device->SetRenderState(D3DRS_COLORWRITEENABLE, 7);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
    for (auto r : { D3DRS_ALPHATESTENABLE, D3DRS_FOGENABLE, D3DRS_STENCILENABLE, D3DRS_SCISSORTESTENABLE,
                    D3DRS_SRGBWRITEENABLE, D3DRS_CLIPPLANEENABLE, D3DRS_DEPTHBIAS, D3DRS_SLOPESCALEDEPTHBIAS })
        device->SetRenderState(r, 0);
    HRESULT hr = device->BeginScene();
    if (SUCCEEDED(hr))
    {
        hr = device->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, n - 2, fan, sizeof(Vertex));
        device->EndScene();
    }
    state->Apply();
    if (FAILED(hr)) return Fail("draw");
    static bool logged = false;
    if (!logged)
        VR_LOG_INFO("Energy door: drawing the shield's field at %.0f, %.0f, %.0f (frame %.0f..%.0f).", x, kPlace[1],
                    kPlace[2], box.min[0], box.max[0]);
    logged = true;
}

void Reset()
{
    shader.Reset();
    state.Reset();
    failed = false;
}
} // namespace vr::energy_door