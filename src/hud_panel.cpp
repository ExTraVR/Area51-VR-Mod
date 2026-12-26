#include "hud_panel.hpp"
#include <windows.h>
#include <MinHook.h>
#include <cstdint>
#include "config.hpp"
#include "gpu_capture.hpp"
#include "log.hpp"
#include "xr_session.hpp"

namespace vr::hud_panel {
namespace {
IDirect3DDevice9*   g_device = nullptr;
IDirect3DTexture9*  g_target = nullptr;     // full size, what the HUD parts draw into
IDirect3DSurface9*  g_targetSurface = nullptr;
IDirect3DSurface9*  g_small = nullptr;      // scaled down for the headset
IDirect3DSurface9*  g_system = nullptr;     // read back
UINT g_width = 0, g_height = 0, g_smallWidth = 0, g_smallHeight = 0;
bool g_drawn = false;                       // a HUD part drew into the panel this frame
int  g_emptyFrames = 0;
bool g_failed = false;
// User, Dec 18: the HUD parts draw at their native pixel size (health and ammo boxes are
// 256x64), tiny on a 3840x2160 screen. Each part is moved, keeping its distance to its own
// corner, into a small box at the top left of the image, and only that box is shown, so the
// parts fill the panel. 600 px is the narrowest box that holds the bottom row (health 256 +
// ammo 256 + the game's margins); HUD SIZE below 100% widens it (smaller parts).
constexpr float kMinBox = 600.f;
float g_boxW = 0.f, g_boxH = 0.f;
bool g_badPosLogged = false;

// Saved while one HUD part draws into the panel.
IDirect3DSurface9* g_savedTarget = nullptr;
D3DVIEWPORT9 g_savedViewport{};
DWORD g_savedSeparate = 0, g_savedSrc = 0, g_savedDest = 0, g_savedOp = 0;

void Release()
{
    if (g_small) gpu_capture::Reset();   // finish any copy still reading g_small
    for (IUnknown** p : { reinterpret_cast<IUnknown**>(&g_targetSurface), reinterpret_cast<IUnknown**>(&g_target),
                          reinterpret_cast<IUnknown**>(&g_small), reinterpret_cast<IUnknown**>(&g_system) })
        if (*p) { (*p)->Release(); *p = nullptr; }
    g_width = g_height = g_smallWidth = g_smallHeight = 0;
    g_drawn = false;
}

bool Ensure(IDirect3DDevice9* device, UINT width, UINT height)
{
    if (g_target && g_width == width && g_height == height) return true;
    Release();
    if (g_failed) return false;
    g_smallWidth = width > 1920 ? 1920 : width;
    g_smallHeight = static_cast<UINT>(static_cast<unsigned long long>(height) * g_smallWidth / width) & ~1u;
    if (FAILED(device->CreateTexture(width, height, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT,
                                     &g_target, nullptr)) ||
        FAILED(g_target->GetSurfaceLevel(0, &g_targetSurface)) ||
        FAILED(device->CreateRenderTarget(g_smallWidth, g_smallHeight, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE,
                                          &g_small, nullptr)) ||
        FAILED(device->CreateOffscreenPlainSurface(g_smallWidth, g_smallHeight, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM,
                                                   &g_system, nullptr)))
    {
        Release();
        g_failed = true;
        VR_LOG_WARN("HUD panel: could not create its %ux%u image; the HUD stays in the eye view.", width, height);
        return false;
    }
    g_width = width;
    g_height = height;
    VR_LOG_INFO("HUD panel: drawing the HUD into a %ux%u image, shown at %ux%u.", width, height, g_smallWidth, g_smallHeight);
    return true;
}

bool Begin(IDirect3DDevice9* device)
{
    IDirect3DSurface9* current = nullptr;
    if (FAILED(device->GetRenderTarget(0, &current)) || !current) return false;
    D3DSURFACE_DESC desc{};
    current->GetDesc(&desc);
    if (!Ensure(device, desc.Width, desc.Height)) { current->Release(); return false; }
    g_savedTarget = current;
    {
        const float w = static_cast<float>(g_width), h = static_cast<float>(g_height);
        const float zoom = GetConfig().hudSize < 0.3f ? 0.3f : GetConfig().hudSize > 1.f ? 1.f : GetConfig().hudSize;
        float box = kMinBox / zoom;
        if (box * h / w < 300.f) box = 300.f * w / h;   // room for the text above the bottom row
        g_boxW = box > w ? w : box;
        g_boxH = g_boxW * h / w;
    }
    device->GetViewport(&g_savedViewport);
    if (FAILED(device->SetRenderTarget(0, g_targetSurface))) { current->Release(); g_savedTarget = nullptr; return false; }
    if (!g_drawn) {
        g_drawn = true;
        device->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.f, 0);   // transparent
    }
    device->SetViewport(&g_savedViewport);
    // Colour is drawn over transparent black, so the image is premultiplied; alpha
    // collects coverage ("over") so the quad shows the parts and nothing else.
    device->GetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, &g_savedSeparate);
    device->GetRenderState(D3DRS_SRCBLENDALPHA, &g_savedSrc);
    device->GetRenderState(D3DRS_DESTBLENDALPHA, &g_savedDest);
    device->GetRenderState(D3DRS_BLENDOPALPHA, &g_savedOp);
    device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SRCBLENDALPHA, D3DBLEND_ONE);
    device->SetRenderState(D3DRS_DESTBLENDALPHA, D3DBLEND_INVSRCALPHA);
    device->SetRenderState(D3DRS_BLENDOPALPHA, D3DBLENDOP_ADD);
    return true;
}

void End(IDirect3DDevice9* device)
{
    device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, g_savedSeparate);
    device->SetRenderState(D3DRS_SRCBLENDALPHA, g_savedSrc);
    device->SetRenderState(D3DRS_DESTBLENDALPHA, g_savedDest);
    device->SetRenderState(D3DRS_BLENDOPALPHA, g_savedOp);
    device->SetRenderTarget(0, g_savedTarget);
    device->SetViewport(&g_savedViewport);
    g_savedTarget->Release();
    g_savedTarget = nullptr;
}

// The text box, info box and scanner parts, found at run time from the HUD's part list.
HudRender g_text = nullptr, g_info = nullptr, g_scanner = nullptr;
void __fastcall Text(void* self, void* edx, void* player) { Render(g_text, self, edx, player); }
void __fastcall Info(void* self, void* edx, void* player) { Render(g_info, self, edx, player); }
void __fastcall Scanner(void* self, void* edx, void* player) { Render(g_scanner, self, edx, player); }

bool Code(uintptr_t a) { return a >= 0x401000 && a < 0x700000; }
bool VTable(uintptr_t a) { return a >= 0x700000 && a < 0x780000; }
}

void Render(HudRender original, void* self, void* edx, void* player)
{
    IDirect3DDevice9* device = g_device;
    // VR is in use but the headset isn't showing the game (taken off, or VR's own menu is over
    // it): the part would be drawn flat at the bottom of the desktop picture (user, Dec 25).
    // Menus and cutscenes keep theirs, for the subtitles.
    if ((device || xr::IsRunning()) && !xr::HudPanelActive() && !xr::IsMenuMode() && !xr::IsCinemaMode())
        return;
    if (!device || !xr::HudPanelActive() || !Begin(device)) {
        original(self, edx, player);
        return;
    }
    // hud_renderable (retail): vtable +0, flags +4, m_XPos +8, m_YPos +C.
    float* pos = reinterpret_cast<float*>(static_cast<BYTE*>(self) + 8);
    const float w = static_cast<float>(g_width), h = static_cast<float>(g_height);
    float x = 0.f, y = 0.f;
    bool moved = false;
    __try {
        x = pos[0]; y = pos[1];
        if (x >= -1.f && x <= w + 1.f && y >= -1.f && y <= h + 1.f) {
            pos[0] = x < 0.5f * w ? x : x - (w - g_boxW);
            pos[1] = y < 0.5f * h ? y : y - (h - g_boxH);
            moved = true;
        } else if (!g_badPosLogged) {
            g_badPosLogged = true;
            VR_LOG_WARN("HUD panel: a HUD part reported position %.1f,%.1f, outside the %ux%u screen; it keeps its place.",
                        x, y, g_width, g_height);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { moved = false; }
    original(self, edx, player);
    if (moved) { __try { pos[0] = x; pos[1] = y; } __except (EXCEPTION_EXECUTE_HANDLER) {} }
    End(device);
}

void FindParts(void* health)
{
    static int tries = 0;
    if (tries < 0 || ++tries > 30) return;
    // player_hud: the parts are members, followed by m_HudComponents[12] (pointers to them).
    // Retail order (hud_Player.hpp): 3 ammo, 4 text, 8 info box, 9 health, 11 scanner.
    const auto self = reinterpret_cast<uintptr_t>(health);
    uintptr_t parts[12] = {};
    bool found = false;
    __try {
        for (uintptr_t at = (self & ~3u); at < self + 0x8000 && !found; at += 4) {
            const auto* p = reinterpret_cast<const uintptr_t*>(at);
            if (p[9] != self) continue;
            bool ok = true;
            for (int i = 0; i < 12 && ok; ++i)
                ok = p[i] + 0x8000 > self && p[i] < self + 0x8000 &&
                     VTable(*reinterpret_cast<const uintptr_t*>(p[i]));
            if (!ok || *reinterpret_cast<const uintptr_t*>(p[3]) != 0x007184A4) continue;
            for (int i = 0; i < 12; ++i) parts[i] = p[i];
            found = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { found = false; }
    if (!found) {
        if (tries == 30) VR_LOG_WARN("HUD panel: the HUD's part list wasn't found; only health and ammo use the panel.");
        return;
    }
    tries = -1;
    struct Hook { int index; void* detour; HudRender* original; const char* name; };
    const Hook hooks[] = { { 4, &Text, &g_text, "text" }, { 8, &Info, &g_info, "info box" },
                           { 11, &Scanner, &g_scanner, "scanner" } };
    uintptr_t done[3] = {};
    for (int k = 0; k < 3; ++k) {
        const Hook& h = hooks[k];
        const auto vtable = *reinterpret_cast<const uintptr_t*>(parts[h.index]);
        const auto target = reinterpret_cast<const uintptr_t*>(vtable)[1];
        bool shared = target == 0x005877A0 || target == 0x00590D70;
        for (int j = 0; j < k; ++j) shared |= done[j] == target;
        if (!Code(target) || shared) {
            VR_LOG_WARN("HUD panel: the %s part (vtable %08X) has no OnRender of its own; left in the eye view.",
                        h.name, static_cast<unsigned>(vtable));
            continue;
        }
        if (MH_CreateHook(reinterpret_cast<void*>(target), h.detour, reinterpret_cast<void**>(h.original)) == MH_OK &&
            MH_EnableHook(reinterpret_cast<void*>(target)) == MH_OK) {
            done[k] = target;
            VR_LOG_INFO("HUD panel: %s part (vtable %08X, OnRender %08X) draws on the panel.", h.name,
                        static_cast<unsigned>(vtable), static_cast<unsigned>(target));
        } else {
            VR_LOG_WARN("HUD panel: could not hook the %s part; left in the eye view.", h.name);
        }
    }
}

void Capture(IDirect3DDevice9* device, int eye)
{
    g_device = device;
    const bool drawn = g_drawn;
    g_drawn = false;
    if (!drawn) {
        if (++g_emptyFrames >= 3) xr::ClearHud();
        return;
    }
    g_emptyFrames = 0;
    if (eye != 0 || !g_targetSurface) return;   // the same HUD is drawn for both eyes: send it once a pair
    RECT box = { 0, 0, static_cast<LONG>(g_boxW + 0.5f), static_cast<LONG>(g_boxH + 0.5f) };
    if (box.right < 16 || box.bottom < 16 || box.right > static_cast<LONG>(g_width) || box.bottom > static_cast<LONG>(g_height))
        box = { 0, 0, static_cast<LONG>(g_width), static_cast<LONG>(g_height) };
    if (FAILED(device->StretchRect(g_targetSurface, &box, g_small, nullptr, D3DTEXF_LINEAR)) ||
        !xr::UploadHud(device,g_small,g_system,static_cast<int>(g_smallWidth),static_cast<int>(g_smallHeight)))
        return;
    static bool logged = false;
    if (!logged) { logged = true; VR_LOG_INFO("HUD panel: first HUD image sent to the headset (the parts gathered into %ldx%ld).", box.right, box.bottom); }
}

void OnReset()
{
    Release();
}
}
