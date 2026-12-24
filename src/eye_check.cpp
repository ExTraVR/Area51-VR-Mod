#include "eye_check.hpp"

#include <windows.h>
#include <d3d9.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace vr::eye_check {
namespace {
constexpr unsigned kGapMs = 2000;                       // no gameplay picture this long: a film or a load
constexpr unsigned kDelaysMs[] = { 3000, 12000 };       // after play resumes
constexpr UINT kWidth = 1920, kHeight = 1080;

bool     g_started = false, g_leftSaved = false;
unsigned g_last = 0, g_resumed = 0;
int      g_next = 2;      // index into kDelaysMs, 2 = nothing due
int      g_pairs = 0;

bool WriteBmp(const std::wstring& path, const D3DLOCKED_RECT& lock)
{
    std::vector<uint8_t> pixels(size_t(kWidth) * 3 * kHeight);
    for (UINT y = 0; y < kHeight; ++y)
    {
        const uint8_t* from = static_cast<const uint8_t*>(lock.pBits) + size_t(kHeight - 1 - y) * lock.Pitch;
        uint8_t* to = &pixels[size_t(y) * kWidth * 3];
        for (UINT x = 0; x < kWidth; ++x, from += 4, to += 3)
        {
            to[0] = from[0];
            to[1] = from[1];
            to[2] = from[2];
        }
    }
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + static_cast<DWORD>(pixels.size());
    info.biSize = sizeof(info);
    info.biWidth = kWidth;
    info.biHeight = kHeight;
    info.biPlanes = 1;
    info.biBitCount = 24;
    FILE* f = _wfopen(path.c_str(), L"wb");
    if (!f)
        return false;
    const bool ok = std::fwrite(&file, sizeof(file), 1, f) == 1 && std::fwrite(&info, sizeof(info), 1, f) == 1 &&
                    std::fwrite(pixels.data(), pixels.size(), 1, f) == 1;
    return std::fclose(f) == 0 && ok;
}

bool Save(IDirect3DDevice9* device, const std::wstring& path)
{
    IDirect3DSurface9 *back = nullptr, *reduced = nullptr, *read = nullptr;
    D3DSURFACE_DESC desc{};
    bool ok = SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && SUCCEEDED(back->GetDesc(&desc)) &&
              (desc.Format == D3DFMT_X8R8G8B8 || desc.Format == D3DFMT_A8R8G8B8) &&
              SUCCEEDED(device->CreateRenderTarget(kWidth, kHeight, desc.Format, D3DMULTISAMPLE_NONE, 0, FALSE, &reduced, nullptr)) &&
              SUCCEEDED(device->CreateOffscreenPlainSurface(kWidth, kHeight, desc.Format, D3DPOOL_SYSTEMMEM, &read, nullptr)) &&
              SUCCEEDED(device->StretchRect(back, nullptr, reduced, nullptr, D3DTEXF_LINEAR)) &&
              SUCCEEDED(device->GetRenderTargetData(reduced, read));
    D3DLOCKED_RECT lock{};
    if (ok && SUCCEEDED(read->LockRect(&lock, nullptr, D3DLOCK_READONLY)))
    {
        ok = WriteBmp(path, lock);
        read->UnlockRect();
    }
    else
        ok = false;
    if (read) read->Release();
    if (reduced) reduced->Release();
    if (back) back->Release();
    return ok;
}
} // namespace

int AfterEye(IDirect3DDevice9* device, int eye, unsigned now, const std::wstring& directory)
{
    if (!g_started || now - g_last > kGapMs)
    {
        g_started = true;
        g_resumed = now;
        g_next = 0;
        g_leftSaved = false;
    }
    g_last = now;
    if (g_pairs >= kMaxPairs || g_next >= 2 || now - g_resumed < kDelaysMs[g_next])
        return 0;
    const std::wstring name = directory + L"\\vr_eye_" + std::to_wstring(g_pairs + 1);
    if (eye == 0)
    {
        g_leftSaved = Save(device, name + L"_left.bmp");
        if (!g_leftSaved)
            g_next = 2;   // never try every frame
        return 0;
    }
    if (!g_leftSaved)
        return 0;
    g_leftSaved = false;
    ++g_next;
    if (!Save(device, name + L"_right.bmp"))
    {
        g_next = 2;
        return 0;
    }
    return ++g_pairs;
}
} // namespace vr::eye_check
