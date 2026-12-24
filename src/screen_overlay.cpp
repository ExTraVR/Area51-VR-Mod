#include "screen_overlay.hpp"
#include "skip_prompt.hpp"

#include <windows.h>
#include <d3d9.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace vr::screen_overlay {
namespace {
using Vertex = FilmVertex;

struct Picture {
    IDirect3DTexture9* texture = nullptr;   // managed: survives a device reset
    int width = 0, height = 0;
    int key[4] = { -1, -1, -1, -1 };        // what it shows
};
Picture g_cursor, g_prompt;
Picture g_film;
IDirect3DSurface9* g_projection = nullptr;

void ReleaseFilm()
{
    if (g_projection) g_projection->Release();
    g_projection = nullptr;
    if (g_film.texture) g_film.texture->Release();
    g_film = Picture{};
}

void Release(Picture& p)
{
    if (p.texture) p.texture->Release();
    p = Picture{};
}

// `pixels`: B,G,R,A, colours already multiplied by alpha.
bool Upload(IDirect3DDevice9* device, Picture& p, int width, int height, const std::vector<uint8_t>& pixels)
{
    if (!p.texture || p.width != width || p.height != height)
    {
        Release(p);
        if (FAILED(device->CreateTexture(width, height, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &p.texture, nullptr)))
        {
            p.texture = nullptr;
            return false;
        }
        p.width = width;
        p.height = height;
    }
    D3DLOCKED_RECT locked{};
    if (FAILED(p.texture->LockRect(0, &locked, nullptr, 0)))
        return false;
    for (int y = 0; y < height; ++y)
        std::memcpy(static_cast<uint8_t*>(locked.pBits) + static_cast<size_t>(y) * locked.Pitch,
                    pixels.data() + static_cast<size_t>(y) * width * 4, static_cast<size_t>(width) * 4);
    p.texture->UnlockRect(0);
    return true;
}

// Restore the render target explicitly. D3DSBT_ALL saves the viewport but
// does not save the target itself.
bool Put(IDirect3DDevice9* device, IDirect3DSurface9* target, const Picture& p, int x, int y,
         const FilmScreen* film = nullptr)
{
    IDirect3DSurface9* current = nullptr;
    const bool same = SUCCEEDED(device->GetRenderTarget(0, &current)) && current == target;
    if (current) current->Release();
    D3DSURFACE_DESC desc{};
    if (!same || FAILED(target->GetDesc(&desc)))
        return false;

    IDirect3DStateBlock9* saved = nullptr;
    if (FAILED(device->CreateStateBlock(D3DSBT_ALL, &saved)) || !saved)
        return false;
    if (film && FAILED(device->SetRenderTarget(0, g_projection)))
    {
        saved->Release();
        return false;
    }
    bool ok = false;
    if (SUCCEEDED(device->BeginScene()))
    {
        const D3DVIEWPORT9 viewport = { 0, 0, desc.Width, desc.Height, 0.f, 1.f };
        device->SetViewport(&viewport);
        device->SetVertexShader(nullptr);
        device->SetPixelShader(nullptr);
        device->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
        device->SetTexture(0, p.texture);
        device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
        device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        device->SetRenderState(D3DRS_FILLMODE, D3DFILL_SOLID);
        device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        device->SetRenderState(D3DRS_LIGHTING, FALSE);
        device->SetRenderState(D3DRS_FOGENABLE, FALSE);
        device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        device->SetRenderState(D3DRS_CLIPPLANEENABLE, 0);
        device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        device->SetRenderState(D3DRS_ALPHABLENDENABLE, film ? FALSE : TRUE);
        device->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
        device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);
        device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        device->SetRenderState(D3DRS_COLORWRITEENABLE, film ? 0xf : 0x7);
        device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
        device->SetSamplerState(0, D3DSAMP_MINFILTER, film ? D3DTEXF_LINEAR : D3DTEXF_POINT);
        device->SetSamplerState(0, D3DSAMP_MAGFILTER, film ? D3DTEXF_LINEAR : D3DTEXF_POINT);
        device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        device->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
        device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
        device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
        const float l = x - 0.5f, t = y - 0.5f, r = l + p.width, b = t + p.height;
        const Vertex quad[4] = { { l, t, 0.f, 1.f, 0.f, 0.f }, { r, t, 0.f, 1.f, 1.f, 0.f },
                                 { l, b, 0.f, 1.f, 0.f, 1.f }, { r, b, 0.f, 1.f, 1.f, 1.f } };
        if (film)
        {
            ok = SUCCEEDED(device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff000000, 1.f, 0));
            if (ok && film->count >= 3)
                ok = SUCCEEDED(device->DrawPrimitiveUP(D3DPT_TRIANGLEFAN, film->count - 2, film->points, sizeof(Vertex)));
        }
        else
            ok = SUCCEEDED(device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, quad, sizeof(Vertex)));
        device->EndScene();
    }
    if (film && FAILED(device->SetRenderTarget(0, target))) ok = false;
    saved->Apply();
    saved->Release();
    return ok;
}
}

bool DrawCursor(IDirect3DDevice9* device, IDirect3DSurface9* target, float u, float v)
{
    D3DSURFACE_DESC desc{};
    if (!device || !target || FAILED(target->GetDesc(&desc)))
        return false;
    const int height = static_cast<int>(desc.Height);
    const int radius = height / 90 > 8 ? height / 90 : 8, extent = radius + 3, size = 2 * extent;
    if (!g_cursor.texture || g_cursor.key[0] != radius)
    {
        // The same dot and ring as the read-back path's pointer.
        std::vector<uint8_t> pixels(static_cast<size_t>(size) * size * 4, 0);
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x)
            {
                const float dx = static_cast<float>(x - extent), dy = static_cast<float>(y - extent);
                const float d = std::sqrt(dx * dx + dy * dy);
                uint8_t* px = &pixels[(static_cast<size_t>(y) * size + x) * 4];
                if (d <= 3.0f || (d >= radius - 3.0f && d <= radius))
                {
                    px[0] = 120; px[1] = 255; px[2] = 120; px[3] = 255;
                }
                else if ((d > radius && d <= radius + 2.0f) || (d >= radius - 5.0f && d < radius - 3.0f) ||
                         (d > 3.0f && d <= 4.5f))
                    px[3] = 255;
            }
        if (!Upload(device, g_cursor, size, size, pixels))
            return false;
        g_cursor.key[0] = radius;
    }
    return Put(device, target, g_cursor, static_cast<int>(u * static_cast<float>(desc.Width)) - extent,
               static_cast<int>(v * static_cast<float>(desc.Height)) - extent);
}

bool DrawPrompt(IDirect3DDevice9* device, IDirect3DSurface9* target, int x1, int y0, int y1, bool rescue, float progress)
{
    const int boxH = y1 - y0;
    if (!device || !target || boxH <= 0 || x1 <= 0)
        return false;
    constexpr int kPad = 8;
    const int width = boxH * 16 + kPad, height = boxH + 2 * kPad;   // wider than the longest prompt
    const int step = rescue ? 0 : static_cast<int>(std::lround(progress * 1000.f));
    if (!g_prompt.texture || g_prompt.key[0] != boxH || g_prompt.key[1] != (rescue ? 1 : 0) || g_prompt.key[2] != step)
    {
        // Drawn over black and over white: the difference is how much of the picture shows through.
        std::vector<uint8_t> black(static_cast<size_t>(width) * height * 4, 0), white(black.size(), 255);
        for (auto* image : { &black, &white })
            skip_prompt::Draw(image->data(), width * 4, width, height, width - kPad, kPad, kPad + boxH, rescue, progress);
        for (size_t i = 0; i < black.size(); i += 4)
            black[i + 3] = static_cast<uint8_t>(255 - (white[i] - black[i]));
        if (!Upload(device, g_prompt, width, height, black))
            return false;
        g_prompt.key[0] = boxH;
        g_prompt.key[1] = rescue ? 1 : 0;
        g_prompt.key[2] = step;
    }
    return Put(device, target, g_prompt, x1 - (width - kPad), y0 - kPad);
}

IDirect3DSurface9* ProjectFilm(IDirect3DDevice9* device, IDirect3DSurface9* source, const FilmScreen& screen)
{
    D3DSURFACE_DESC d{}, old{};
    if (!device || !source || screen.count > 5 || FAILED(source->GetDesc(&d))) return nullptr;
    if (!g_projection || FAILED(g_projection->GetDesc(&old)) ||
        d.Width != old.Width || d.Height != old.Height || d.Format != old.Format)
    {
        ReleaseFilm();
        // The 4K back buffer covers only the central part of the headset.
        // Average 2x2 samples before the perspective lookup so thin rails
        // don't disappear between samples as the lift descends.
        const UINT divisor = d.Width >= 3200 && d.Height >= 1800 ? 2 : 1;
        if (FAILED(device->CreateTexture(d.Width / divisor, d.Height / divisor, 1, D3DUSAGE_RENDERTARGET,
                                         d.Format, D3DPOOL_DEFAULT, &g_film.texture, nullptr)) ||
            FAILED(device->CreateRenderTarget(d.Width, d.Height, d.Format, D3DMULTISAMPLE_NONE, 0,
                                              FALSE, &g_projection, nullptr)))
        {
            ReleaseFilm();
            return nullptr;
        }
    }
    IDirect3DSurface9* picture = nullptr;
    if (FAILED(g_film.texture->GetSurfaceLevel(0, &picture))) return nullptr;
    const HRESULT copy = device->StretchRect(source, nullptr, picture, nullptr, D3DTEXF_LINEAR);
    picture->Release();
    if (FAILED(copy) || !Put(device, source, g_film, 0, 0, &screen)) return nullptr;
    return g_projection;
}

void OnDeviceReset()
{
    ReleaseFilm();
    Release(g_cursor);
    Release(g_prompt);
}
}
