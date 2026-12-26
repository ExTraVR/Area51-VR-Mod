// The GPU eye copy against the game's own DXVK: exact pixels for drawn frames
// (render pass still open, as at Present), across a device reset, with the CPU
// cost of the old read-back beside it. No game or headset needed.
#include "../src/gpu_capture.cpp"
#include "../src/screen_overlay.cpp"
#include "../src/steam_hud.hpp"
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
        // Use the real filtered film surface then the regular back buffer in
        // the same GPU slots. Distinct eye colours expose a stale copy.
        vr::screen_overlay::FilmScreen screen{};
        screen.count=4;
        screen.points[0]={-.5f,-.5f,.5f,.5f,0,0};
        screen.points[1]={W-.5f,-.5f,.5f,.5f,1,0};
        screen.points[2]={W-.5f,H-.5f,.5f,.5f,1,1};
        screen.points[3]={-.5f,H-.5f,.5f,.5f,0,1};
        for (int frame=0;frame<4;++frame) {
            DWORD colours[2]={0xffaa4200u+frame,0xff1100bbu+frame};
            for (int i=0;i<2;++i) {
                ComPtr<IDirect3DSurface9> back;
                CHECK(SUCCEEDED(d->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&back)));
                Draw(d.Get(),colours[i],colours[i],1);
                auto src=frame<2 ? vr::screen_overlay::ProjectFilm(d.Get(),back.Get(),screen) : back.Get();
                CHECK(src && CopyOrRetry(i ? vr::gpu_capture::Right : vr::gpu_capture::Left,
                                        d.Get(),src,dev.Get(),ctx.Get(),eyes[i].Get()));
                CHECK(SUCCEEDED(d->Present(nullptr,nullptr,nullptr,nullptr)));
            }
            CHECK(vr::gpu_capture::Finish(500));
            for (int i=0;i<2;++i) pixels(eyes[i].Get(),colours[i],colours[i]);
        }
        std::puts("PASS: 4K projected films back to gameplay through DXVK and D3D11, distinct pixels in both eyes.");
        {
            D3D11_TEXTURE2D_DESC wide=desc;
            wide.Width=2*W;
            ComPtr<ID3D11Texture2D> joined,snapshot;
            CHECK(SUCCEEDED(dev->CreateTexture2D(&wide,nullptr,&snapshot)));
            wide.Usage=D3D11_USAGE_DEFAULT;
            wide.BindFlags=D3D11_BIND_RENDER_TARGET;
            wide.CPUAccessFlags=0;
            CHECK(SUCCEEDED(dev->CreateTexture2D(&wide,nullptr,&joined)));
            for (int frame=0;frame<5;++frame) {
                const DWORD colour[]={0xff123400u+frame,0xffbd7600u+frame};
                for(int i=0;i<2;++i) {
                    ComPtr<IDirect3DSurface9> back;
                    CHECK(SUCCEEDED(d->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&back)));
                    Draw(d.Get(),colour[i],colour[i],1);
                    auto src=frame<2 ? vr::screen_overlay::ProjectFilm(d.Get(),back.Get(),screen) : back.Get();
                    CHECK(src && vr::gpu_capture::Copy(i ? vr::gpu_capture::Right : vr::gpu_capture::Left,
                        d.Get(),src,dev.Get(),ctx.Get(),joined.Get(),vr::gpu_capture::Packing::SideBySide));
                    CHECK(SUCCEEDED(d->Present(nullptr,nullptr,nullptr,nullptr)));
                }
                CHECK(vr::gpu_capture::FenceHudDraw());
                CHECK(vr::gpu_capture::Finish(500));
                ctx->CopyResource(snapshot.Get(),joined.Get());
                D3D11_MAPPED_SUBRESOURCE map{};
                CHECK(SUCCEEDED(ctx->Map(snapshot.Get(),0,D3D11_MAP_READ,0,&map)));
                for (UINT y=0;y<H;++y) {
                    const auto row=reinterpret_cast<const DWORD*>(static_cast<BYTE*>(map.pData)+size_t(y)*map.RowPitch);
                    for (UINT x=0;x<2*W;++x) CHECK(row[x]==colour[x/W]);
                }
                ctx->Unmap(snapshot.Get(),0);
            }
            std::puts("PASS: every pixel of five 7680x2160 combined pairs through the film-to-game transition.");
        }
        vr::gpu_capture::Reset();
        vr::screen_overlay::OnDeviceReset();
        CHECK(SUCCEEDED(d->Reset(&pp)));
        std::printf("Pass %d: 12 drawn 4K frames, every pixel exact; device reset ok\n", pass + 1);
    }

    // Real DXVK transfers across the SteamVR 8192-pixel boundary. Check
    // independently computed coordinates, including the 2x array slice.
    for (UINT step : {5u,6u,7u,8u,5u}) {
        using namespace vr::gpu_capture;
        const UINT w=960*step, h=540*step;
        const bool array=step==8;
        const Packing mode=array?Packing::Array:Packing::OverUnder;
        ComPtr<IDirect3DSurface9> src;
        CHECK(SUCCEEDED(d->CreateRenderTarget(w,h,D3DFMT_A8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&src,nullptr)));
        D3D11_TEXTURE2D_DESC out=desc;
        out.Width=w;
        out.Height=h;
        ComPtr<ID3D11Texture2D> snapshot,joined;
        CHECK(SUCCEEDED(dev->CreateTexture2D(&out,nullptr,&snapshot)));
        out.Height=array?h:h*2;
        out.ArraySize=array?2:1;
        out.Usage=D3D11_USAGE_DEFAULT;
        out.BindFlags=D3D11_BIND_RENDER_TARGET;
        out.CPUAccessFlags=0;
        CHECK(SUCCEEDED(dev->CreateTexture2D(&out,nullptr,&joined)));
        const DWORD colour[]={0xff017c10u+step,0xffce2020u+step};
        for(UINT i=0;i<2;++i) {
            CHECK(SUCCEEDED(d->ColorFill(src.Get(),nullptr,colour[i])));
            CHECK(!Copy(i?Right:Left,d.Get(),src.Get(),dev.Get(),ctx.Get(),joined.Get(),Packing::SideBySide));
            CHECK(Copy(i?Right:Left,d.Get(),src.Get(),dev.Get(),ctx.Get(),joined.Get(),mode));
        }
        CHECK(Finish(2000));
        for(UINT i=0;i<2;++i) {
            const UINT y0=array?0:i*h;
            const D3D11_BOX box={0,y0,0,w,y0+h,1};
            ctx->CopySubresourceRegion(snapshot.Get(),0,0,0,0,joined.Get(),array?i:0,&box);
            D3D11_MAPPED_SUBRESOURCE map{};
            CHECK(SUCCEEDED(ctx->Map(snapshot.Get(),0,D3D11_MAP_READ,0,&map)));
            for(UINT y=0;y<h;++y) {
                const auto row=reinterpret_cast<const DWORD*>(static_cast<BYTE*>(map.pData)+size_t(y)*map.RowPitch);
                for(UINT x=0;x<w;++x) CHECK(row[x]==colour[i]);
            }
            ctx->Unmap(snapshot.Get(),0);
        }
        std::printf("PASS: %ux%u per eye, %s, every pixel exact.\n",w,h,array?"array":"vertical");
        if (step==5) {
            // At the player's 1.25x preset use a real D3D9 HUD surface, DXVK
            // transfer and hardware D3D11 draw before handing off the pair.
            // The asymmetric projection itself is exercised in world.cpp.
            vr::steam_hud::Panel panel;
            ComPtr<IDirect3DSurface9> hud;
            CHECK(SUCCEEDED(d->CreateRenderTarget(1920,1080,D3DFMT_A8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&hud,nullptr)));
            CHECK(panel.Prepare(dev.Get(),1920,1080,out.Format));
            const D3D11_VIEWPORT ports[2]={{0,0,float(w),float(h),0,1},{0,float(h),float(w),float(h),0,1}};
            const UINT slices[2]={0,0};
            vr::steam_hud::Panel::Strip strips[2][2]{};
            for (auto& eye : strips) for (int row=0;row<2;++row) {
                eye[row].top=.5f*row;
                for (int k=0;k<4;++k) {
                    auto& p=eye[row].clip[k];
                    p[0]=(k&1) ? .8f : -.8f;
                    p[1]=.8f*(1-row-(k>>1));
                    p[2]=.5f; p[3]=1;
                }
            }
            for (int frame=0;frame<3;++frame) {
                const DWORD health=frame==1 ? 0xff0000ff : 0xffff0000;
                const RECT left={0,540,640,1080}, right={1280,540,1920,1080};
                CHECK(SUCCEEDED(d->ColorFill(hud.Get(),nullptr,0)));
                CHECK(SUCCEEDED(d->ColorFill(hud.Get(),&left,health)));
                CHECK(SUCCEEDED(d->ColorFill(hud.Get(),&right,0xff00ff00)));
                CHECK(Copy(Hud,d.Get(),hud.Get(),dev.Get(),ctx.Get(),panel.image.Get()));
                for (UINT i=0;i<2;++i) {
                    CHECK(SUCCEEDED(d->ColorFill(src.Get(),nullptr,colour[i])));
                    CHECK(Copy(i?Right:Left,d.Get(),src.Get(),dev.Get(),ctx.Get(),joined.Get(),mode));
                }
                CHECK(panel.Draw(dev.Get(),ctx.Get(),joined.Get(),out.Format,ports,slices,strips));
                CHECK(FenceHudDraw() && Finish(2000));
                for (UINT i=0;i<2;++i) {
                    const UINT y=i*h+3*h/4;
                    const D3D11_BOX line={0,y,0,w,y+1,1};
                    ctx->CopySubresourceRegion(snapshot.Get(),0,0,0,0,joined.Get(),0,&line);
                    D3D11_MAPPED_SUBRESOURCE map{};
                    CHECK(SUCCEEDED(ctx->Map(snapshot.Get(),0,D3D11_MAP_READ,0,&map)));
                    const auto row=static_cast<const DWORD*>(map.pData);
                    CHECK(row[w/4]==health && row[3*w/4]==0xff00ff00 && row[w/2]==colour[i]);
                    ctx->Unmap(snapshot.Get(),0);
                }
            }
            std::puts("PASS: changing HUD and transparent centre in both 4800x2700 eyes through DXVK and hardware D3D11.");
        }
    }
    vr::gpu_capture::Reset();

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

    // SteamVR hand-over: is the copy still running then, and does Finish really wait it out?
    for (int layers : { 3, 60 }) {
        double waited = 0;
        int unfinished = 0;
        for (int n = 0; n < 60; ++n) {
            Draw(d.Get(), 0xFF7F901D + n, 0xFF402010, layers);
            ComPtr<IDirect3DSurface9> back;
            CHECK(SUCCEEDED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)));
            CHECK(CopyOrRetry(vr::gpu_capture::Right, d.Get(), back.Get(), dev.Get(), ctx.Get(), eyes[1].Get()));
            const auto& slot = vr::gpu_capture::bridge.slots[vr::gpu_capture::Right];
            unfinished += slot.timeline->GetCompletedValue() < slot.consumed;
            const double before = Ms();
            CHECK(vr::gpu_capture::Finish(2000));
            waited += Ms() - before;
            CHECK(slot.timeline->GetCompletedValue() >= slot.consumed);
            CHECK(SUCCEEDED(d->Present(nullptr, nullptr, nullptr, nullptr)));
        }
        std::printf("%2d layers, right eye unfinished at hand-over in %d of 60 frames, waited %.2f ms\n",
                    layers, unfinished, waited / 60);
    }

    // The real 8 ms limit: nothing that finishes inside it may be reported unfinished.
    {
        int late = 0, early = 0;
        double longest = 0;
        for (int n = 0; n < 600; ++n) {
            Draw(d.Get(), 0xFF7F901D + n, 0xFF402010, 20);
            ComPtr<IDirect3DSurface9> back;
            CHECK(SUCCEEDED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)));
            CHECK(CopyOrRetry(vr::gpu_capture::Right, d.Get(), back.Get(), dev.Get(), ctx.Get(), eyes[1].Get()));
            const double before = Ms();
            const bool ok = vr::gpu_capture::Finish(8);
            const double took = Ms() - before;
            longest = (std::max)(longest, took);
            if (!ok) { ++late; early += took < 7.9; }
            CHECK(SUCCEEDED(d->Present(nullptr, nullptr, nullptr, nullptr)));
        }
        std::printf("8 ms limit: %d of 600 unfinished, %d of them given up early, longest wait %.2f ms\n", late, early, longest);
        CHECK(!early);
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
