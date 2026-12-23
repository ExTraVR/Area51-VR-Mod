#include "comfort.hpp"
#include <windows.h>
#include <MinHook.h>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>
#include "config.hpp"
#include "log.hpp"
#include "hud_panel.hpp"
#include "gamestate.hpp"
#include "ammo.hpp"
#include "reload.hpp"
#include "rifle.hpp"
#include "shotgun.hpp"

namespace vr::comfort {
namespace {
// ---------------------------------------------------------------------------
// Show HUD: hud_health::OnRender (005877A0) and hud_ammo::OnRender (00590D70),
// thiscall (player*), slot 1 of their vtables 0072BE1C / 007184A4.
// ---------------------------------------------------------------------------
using HudRender = void(__fastcall*)(void* self, void* edx, void* player);
HudRender g_health = nullptr, g_ammo = nullptr;

void __fastcall Health(void* self, void* edx, void* player)
{
    hud_panel::FindParts(self);   // text, info box and scanner parts sit next to it
    if (GetConfig().showHud) hud_panel::Render(g_health, self, edx, player);
}
void RestoreClip(ammo::Block* block, int saved)
{
    __try { block->inClip=saved; } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void __fastcall Ammo(void* self, void* edx, void* player)
{
    if (!GetConfig().showHud) return;
    const uintptr_t weapon=gamestate::CurrentWeapon();
    int loaded=-1;
    if (weapon && reinterpret_cast<uintptr_t>(player)==gamestate::CurrentPlayer()) {
        if (rifle::Held()) loaded=rifle::HudLoaded(weapon);
        else if (shotgun::Held()) loaded=shotgun::HudLoaded(weapon);
        else if (gamestate::HoldsWeaponType("Desert Eagle")) loaded=reload::HudLoaded(weapon);
    }
    // hud_ammo::RenderAmmoString gets its count from new_weapon::GetAmmoState.
    // The gameplay clip deliberately retains one dummy round when empty to
    // suppress native auto-reload. Publish the real count only to this draw.
    auto* block=ammo::PrimaryBlock(weapon);
    int saved=0;
    bool substituted=false;
    __try {
        if (block && loaded>=0 && block->perClip>0 && block->perClip<500 &&
            loaded<=block->perClip+1 && block->amount>=0) {
            saved=block->inClip;
            // User, Dec 18: 0 when empty, and a fresh magazine reads the clip's full
            // size (a round already in the chamber doesn't push it to size + 1).
            block->inClip=(std::min)({loaded, block->amount, block->perClip});
            substituted=true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    hud_panel::Render(g_ammo, self, edx, player);
    if (substituted)
        RestoreClip(block, saved);
}

// ---------------------------------------------------------------------------
// Vignette
// ---------------------------------------------------------------------------
std::atomic<DWORD> g_lastTurn{ 0 };
std::atomic<bool>  g_moving{ false };
float g_amount = 0.f;
DWORD g_lastDraw = 0;

struct Vertex { float x, y, z, rhw; D3DCOLOR color; };

std::wstring UserVConfig()
{
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring p(path);
    return p.substr(0, p.find_last_of(L"\\/")) + L"\\UserVConfig.ini";
}
}

void InstallHudHooks()
{
    static bool done = false;
    if (done) return;
    done = true;
    auto* image = reinterpret_cast<BYTE*>(GetModuleHandleW(nullptr));
    bool ok = false;
    __try {
        ok = reinterpret_cast<uintptr_t>(image) == 0x400000 &&
             *reinterpret_cast<const uint32_t*>(image + 0x32BE20) == 0x005877A0 &&   // vtable slot 1
             *reinterpret_cast<const uint32_t*>(image + 0x3184A8) == 0x00590D70 &&
             !std::memcmp(image + 0x1877A0, "\x57\x8B\xF9\x6A\x01\x57\xE8", 7) &&
             !std::memcmp(image + 0x190D70, "\x53\x56\x8B\x74\x24\x0C\x8B\x86\x44\x02\x00\x00", 12);
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (ok &&
        MH_CreateHook(image + 0x1877A0, &Health, reinterpret_cast<void**>(&g_health)) == MH_OK &&
        MH_CreateHook(image + 0x190D70, &Ammo, reinterpret_cast<void**>(&g_ammo)) == MH_OK &&
        MH_EnableHook(image + 0x1877A0) == MH_OK && MH_EnableHook(image + 0x190D70) == MH_OK)
        VR_LOG_INFO("HUD: health and ammo panels follow Show HUD (now %s).", GetConfig().showHud ? "on" : "off");
    else
        VR_LOG_WARN("HUD: health / ammo code didn't match the retail game; Show HUD has no effect.");
}

void NoteTurn() { g_lastTurn = GetTickCount() | 1; }
void SetMoving(bool moving) { g_moving = moving; }

void DrawVignette(IDirect3DDevice9* device)
{
    const DWORD now = GetTickCount();
    const float dt = g_lastDraw ? (std::min)(0.1f, (now - g_lastDraw) * 0.001f) : 0.f;
    g_lastDraw = now;
    const DWORD turn = g_lastTurn;
    const bool motion = GetConfig().vignette && (g_moving || (turn && now - turn < 120));
    // Eases in over 0.15 s, out over 0.3 s.
    g_amount = motion ? (std::min)(1.f, g_amount + dt / 0.15f) : (std::max)(0.f, g_amount - dt / 0.3f);
    if (!device || g_amount <= 0.f) return;

    D3DVIEWPORT9 vp{};
    if (FAILED(device->GetViewport(&vp)) || vp.Width < 16 || vp.Height < 16) return;
    IDirect3DStateBlock9* saved = nullptr;
    if (FAILED(device->CreateStateBlock(D3DSBT_ALL, &saved)) || !saved) return;

    // A ring from the clear centre (inner) to the image edge and past it (outer).
    constexpr int kSegments = 48;
    Vertex strip[2 * (kSegments + 1)];
    const float cx = vp.X + vp.Width * 0.5f, cy = vp.Y + vp.Height * 0.5f;
    const float r = (std::max)(vp.Width, vp.Height) * 0.5f;   // eye images are wider than they look: use the larger half
    const float inner = r * (0.62f - 0.12f * g_amount), outer = r * 1.45f;
    const D3DCOLOR edge = D3DCOLOR_ARGB(static_cast<int>(235 * g_amount), 0, 0, 0);
    for (int i = 0; i <= kSegments; ++i) {
        const float a = 6.2831853f * i / kSegments, s = std::sin(a), c = std::cos(a);
        strip[2 * i]     = { cx + c * inner, cy + s * inner, 0.f, 1.f, D3DCOLOR_ARGB(0, 0, 0, 0) };
        strip[2 * i + 1] = { cx + c * outer, cy + s * outer, 0.f, 1.f, edge };
    }
    device->SetVertexShader(nullptr);
    device->SetPixelShader(nullptr);
    device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    device->SetTexture(0, nullptr);
    device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetRenderState(D3DRS_COLORWRITEENABLE, 0x7);
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2 * kSegments, strip, sizeof(Vertex));
    saved->Apply();
    saved->Release();
    static bool logged = false;
    if (!logged) { logged = true; VR_LOG_INFO("Vignette: shown while moving or turning."); }
}

float SpeedScale()
{
    static const float kScale[] = { 0.6f, 0.8f, 1.0f, 1.25f, 1.5f };
    const int s = GetConfig().playerSpeed;
    return kScale[(s < 1 ? 1 : s > 5 ? 5 : s) - 1];
}

float ReadResolutionScale()
{
    const std::wstring ini = UserVConfig();
    wchar_t text[32] = {};
    GetPrivateProfileStringW(L"Video", L"ScreenHeight", L"", text, 32, ini.c_str());
    int h = _wtoi(text);
    if (h <= 0) {   // UserVConfig.ini has no section header: read the line itself
        FILE* f = nullptr;
        if (!_wfopen_s(&f, ini.c_str(), L"rt") && f) {
            char line[256];
            while (fgets(line, sizeof(line), f))
                if (!_strnicmp(line, "ScreenHeight", 12)) {
                    const char* eq = std::strchr(line, '=');
                    if (eq) h = std::atoi(eq + 1);
                }
            fclose(f);
        }
    }
    return h > 0 ? h / 2160.f : 1.f;   // user, Dec 18: 1.0 = 3840x2160, the resolution they play at
}

bool WriteResolutionScale(float scale)
{
    const std::wstring ini = UserVConfig();
    std::string out;
    FILE* f = nullptr;
    if (_wfopen_s(&f, ini.c_str(), L"rt") || !f) return false;
    char line[256];
    bool w = false, h = false;
    const int width = static_cast<int>(3840 * scale + 0.5f) & ~1, height = static_cast<int>(2160 * scale + 0.5f) & ~1;
    while (fgets(line, sizeof(line), f)) {
        char buf[64];
        if (!_strnicmp(line, "ScreenWidth", 11)) { sprintf_s(buf, "ScreenWidth = %d\n", width); out += buf; w = true; }
        else if (!_strnicmp(line, "ScreenHeight", 12)) { sprintf_s(buf, "ScreenHeight = %d\n", height); out += buf; h = true; }
        else out += line;
    }
    fclose(f);
    if (!w || !h) return false;
    if (_wfopen_s(&f, ini.c_str(), L"wt") || !f) return false;
    fputs(out.c_str(), f);
    fclose(f);
    VR_LOG_INFO("Resolution scale %.2f: the game renders at %dx%d from its next launch.", scale, width, height);
    return true;
}

void FitPresentParameters(IDirect3D9* d3d, UINT adapter, D3DPRESENT_PARAMETERS* params)
{
    if (!d3d || !params || params->Windowed) return;
    const D3DFORMAT formats[] = { D3DFMT_X8R8G8B8, D3DFMT_A8R8G8B8, D3DFMT_R5G6B5 };
    for (D3DFORMAT format : formats) {
        const UINT n = d3d->GetAdapterModeCount(adapter, format);
        for (UINT i = 0; i < n; ++i) {
            D3DDISPLAYMODE mode{};
            if (SUCCEEDED(d3d->EnumAdapterModes(adapter, format, i, &mode)) &&
                mode.Width == params->BackBufferWidth && mode.Height == params->BackBufferHeight)
                return;   // the display shows this size: fullscreen as the game asked
        }
    }
    params->Windowed = TRUE;
    params->FullScreen_RefreshRateInHz = 0;
    VR_LOG_INFO("Resolution: the display has no %ux%u mode, so the game renders that size in a window "
                "(the headset image is the same).", params->BackBufferWidth, params->BackBufferHeight);
}
}
