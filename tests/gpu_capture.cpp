// The GPU eye copy against the game's own DXVK: exact pixels for drawn frames
// (render pass still open, as at Present), across a device reset, with the CPU
// cost of the old read-back beside it. No game or headset needed.
#include "../src/gpu_capture.cpp"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace vr {
void LogWrite(LogLevel, const char* format, ...)
{
    va_list args;
    va_start(args, format);
    std::vprintf(format, args);
    va_end(args);
    std::puts("");
}
}
using Microsoft::WRL::ComPtr;
#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

namespace {
constexpr UINT W = 3840, H = 2160;
struct Vertex { float x, y, z, w; DWORD color; };

double Ms()
{
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return 1000.0 * double(t.QuadPart) / double(f.QuadPart);
}

// Left and right halves in two colours, plus overdraw so the GPU has work queued.
void Draw(IDirect3DDevice9* d, DWORD left, DWORD right, int layers)
{
    CHECK(SUCCEEDED(d->BeginScene()));
    d->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.f, 0);
    d->SetRenderState(D3DRS_LIGHTING, FALSE);
    d->SetRenderState(D3DRS_ZENABLE, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    for (int i = 0; i < layers; ++i)
        for (int half = 0; half < 2; ++half) {
            const DWORD c = i + 1 == layers ? (half ? right : left) : 0xFF102030 + i;
            const float x0 = half ? W * .5f : 0.f, x1 = x0 + W * .5f;
            const Vertex v[] = { { x0 - .5f, -.5f, 0, 1, c }, { x1 - .5f, -.5f, 0, 1, c },
                                 { x0 - .5f, H - .5f, 0, 1, c }, { x1 - .5f, H - .5f, 0, 1, c } };
            CHECK(SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(Vertex))));
        }
    CHECK(SUCCEEDED(d->EndScene()));
}
}

// The game reads this frame back and copies again later. Here: wait, then the same frame.
int g_recovered = 0;
bool CopyOrRetry(vr::gpu_capture::Target target, IDirect3DDevice9* d, IDirect3DSurface9* back, ID3D11Device* dev,
                 ID3D11DeviceContext* ctx, ID3D11Texture2D* eye)
{
    while (!vr::gpu_capture::Copy(target, d, back, dev, ctx, eye)) {
        if (!vr::gpu_capture::Waiting()) return false;
        while (vr::gpu_capture::Waiting()) Sleep(10);
        ++g_recovered;
    }
    return true;
}
VkResult VKAPI_PTR NoMemory(VkDevice, VkExternalMemoryHandleTypeFlagBits, HANDLE, VkMemoryWin32HandlePropertiesKHR*)
{
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    CHECK(argc == 2);
    HWND window = CreateWindowW(L"STATIC", L"Capture check", WS_POPUP, 0, 0, 320, 180, nullptr, nullptr, nullptr, nullptr);
    HMODULE dxvk = LoadLibraryA(argv[1]);
    CHECK(window && dxvk);
    const auto create = reinterpret_cast<decltype(&Direct3DCreate9)>(GetProcAddress(dxvk, "Direct3DCreate9"));
    CHECK(create);
    ComPtr<IDirect3D9> api;
    api.Attach(create(D3D_SDK_VERSION));
    CHECK(api);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_COPY;   // as the game
    pp.hDeviceWindow = window;
    pp.BackBufferWidth = W;
    pp.BackBufferHeight = H;
    pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    ComPtr<IDirect3DDevice9> d;
    CHECK(SUCCEEDED(api->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d)));

    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                      nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx)));
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = W;
    desc.Height = H;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;   // the headset format in the play log
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> eyes[2], read;
    for (auto& eye : eyes) CHECK(SUCCEEDED(dev->CreateTexture2D(&desc, nullptr, &eye)));
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    CHECK(SUCCEEDED(dev->CreateTexture2D(&desc, nullptr, &read)));

    const auto pixels = [&](ID3D11Texture2D* eye, DWORD left, DWORD right) {
        ctx->CopyResource(read.Get(), eye);
        D3D11_MAPPED_SUBRESOURCE map{};
        CHECK(SUCCEEDED(ctx->Map(read.Get(), 0, D3D11_MAP_READ, 0, &map)));
        for (UINT y = 0; y < H; ++y) {
            const auto* row = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(map.pData) + size_t(y) * map.RowPitch);
            for (UINT x = 0; x < W; ++x)
                if (row[x] != (x < W / 2 ? left : right)) {
                    std::printf("pixel %u,%u is %08lX\n", x, y, row[x]);
                    std::exit(1);
                }
        }
        ctx->Unmap(read.Get(), 0);
    };

    for (int pass = 0; pass < 2; ++pass) {
        for (int n = 0; n < 12; ++n) {
            const int eye = n & 1;
            const DWORD left = 0xFF7F901D + 0x030507u * n, right = 0x80402010 + 0x070301u * n;
            Draw(d.Get(), left, right, 3);
            {
                ComPtr<IDirect3DSurface9> back;
                CHECK(SUCCEEDED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)));
                CHECK(CopyOrRetry(eye ? vr::gpu_capture::Right : vr::gpu_capture::Left, d.Get(), back.Get(),
                                            dev.Get(), ctx.Get(), eyes[eye].Get()));
            }
            pixels(eyes[eye].Get(), left, right);
            CHECK(SUCCEEDED(d->Present(nullptr, nullptr, nullptr, nullptr)));
        }
        vr::gpu_capture::Reset();
        CHECK(SUCCEEDED(d->Reset(&pp)));
        std::printf("Pass %d: 12 drawn 4K frames, every pixel exact; device reset ok\n", pass + 1);
    }

    // v0.1.138: a failed setup is retried, with exact pixels afterwards, and gives up
    // for good only after the last retry. A device reset starts over.
    {
        using namespace vr::gpu_capture;
        const auto copy = [&](Target target) {
            ComPtr<IDirect3DSurface9> back;
            CHECK(SUCCEEDED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)));
            return Copy(target, d.Get(), back.Get(), dev.Get(), ctx.Get(), eyes[target].Get());
        };
        const auto settle = [&] {   // a real setup failure here is waited out too
            for (int n = 0; n < 5 && !copy(Left); ++n) { CHECK(Waiting()); retryAt = 1; }
            CHECK(bridge.owner && bridge.slots[Left].commands);
        };
        Draw(d.Get(), 0xFF7F901D, 0xFF402010, 3);
        for (int lap = 0; lap < 2; ++lap) {
            Reset();
            settle();
            retries = 0;
            for (int n = 1; n <= kRetries; ++n) {
                bridge.GetMemoryWin32HandlePropertiesKHR = NoMemory;
                CHECK(!copy(Right) && Waiting() && retries == n && !bridge.disabled);
                CHECK(!copy(Left) && retries == n);          // no attempt while waiting
                retryAt = 1;                                 // the second has passed
                CHECK(!Waiting() && copy(Left));
                pixels(eyes[Left].Get(), 0xFF7F901D, 0xFF402010);
                if (n == 1) { CHECK(copy(Right)); pixels(eyes[Right].Get(), 0xFF7F901D, 0xFF402010); Release(); CHECK(copy(Left)); }
            }
            bridge.GetMemoryWin32HandlePropertiesKHR = NoMemory;
            CHECK(!copy(Right) && !Waiting() && bridge.disabled && !copy(Left));
        }
        Reset();
        CHECK(!bridge.disabled && !Waiting() && retries == 0);
        std::puts("Setup failures: retried five times, exact pixels after recovery, then off until a reset");
    }

    // CPU time of the capture itself and of whole frames. Same drawing each time.
    ComPtr<IDirect3DSurface9> system;
    CHECK(SUCCEEDED(d->CreateOffscreenPlainSurface(W, H, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &system, nullptr)));
    for (int layers : { 3, 60 }) {
        for (int gpu = 0; gpu < 2; ++gpu) {
            double captured = 0, start = 0;
            constexpr int kWarm = 60, kFrames = 400;
            for (int n = 0; n < kWarm + kFrames; ++n) {
                if (n == kWarm) { captured = 0; start = Ms(); }
                Draw(d.Get(), 0xFF7F901D + n, 0xFF402010, layers);
                ComPtr<IDirect3DSurface9> back;
                CHECK(SUCCEEDED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)));
                const double before = Ms();
                if (gpu) {
                    CHECK(CopyOrRetry(n & 1 ? vr::gpu_capture::Right : vr::gpu_capture::Left, d.Get(), back.Get(),
                                                dev.Get(), ctx.Get(), eyes[n & 1].Get()));
                } else {
                    D3DLOCKED_RECT lock{};
                    CHECK(SUCCEEDED(d->GetRenderTargetData(back.Get(), system.Get())));
                    CHECK(SUCCEEDED(system->LockRect(&lock, nullptr, D3DLOCK_READONLY)));
                    ctx->UpdateSubresource(eyes[n & 1].Get(), 0, nullptr, lock.pBits, lock.Pitch, 0);
                    system->UnlockRect();
                    // The game hands each frame to the headset, which sends the upload off.
                    // Left queued, 33 MB apiece, they could cost this 32-bit process its
                    // D3D11 device (caught at upload 100, with no GPU copy running).
                    ctx->Flush();
                }
                captured += Ms() - before;
                CHECK(SUCCEEDED(dev->GetDeviceRemovedReason()));
                CHECK(SUCCEEDED(d->Present(nullptr, nullptr, nullptr, nullptr)));
            }
            std::printf("%2d layers, %-9s capture %.2f ms, whole frame %.2f ms\n", layers, gpu ? "GPU copy:" : "readback:",
                        captured / kFrames, (Ms() - start) / kFrames);
        }
    }
    vr::gpu_capture::Reset();
    std::printf("Real setup failures recovered from during this run: %d\n", g_recovered);
    std::puts("GPU capture test passed");
    std::fflush(stdout);
    return 0;
}
