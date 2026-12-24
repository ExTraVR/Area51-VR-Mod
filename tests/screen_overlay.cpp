// The GPU-drawn pointer and cutscene prompts against the read-back path's own pixels,
// on the game's DXVK. No game or headset needed.
#include "../src/screen_overlay.cpp"
#include "../src/catwalk.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

namespace {
constexpr int W = 3840, H = 2160;
// The shaft wall and catwalk are both in the opaque queue. Moving the
// background behind a panel from first to last must not erase the panel.
static void CheckDrawOrder(IDirect3DDevice9* d, vr::catwalk::Filter& filter, bool floor)
{
    ComPtr<IDirect3DSurface9> prior, target, read, oldDepth, depth;
    ComPtr<IDirect3DStateBlock9> saved;
    CHECK(SUCCEEDED(d->GetRenderTarget(0,&prior)));
    d->GetDepthStencilSurface(&oldDepth);
    CHECK(SUCCEEDED(d->CreateStateBlock(D3DSBT_ALL,&saved)));
    CHECK(SUCCEEDED(d->CreateRenderTarget(64,64,D3DFMT_A8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&target,nullptr)));
    CHECK(SUCCEEDED(d->CreateDepthStencilSurface(64,64,D3DFMT_D24S8,D3DMULTISAMPLE_NONE,0,TRUE,&depth,nullptr)));
    CHECK(SUCCEEDED(d->CreateOffscreenPlainSurface(64,64,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&read,nullptr)));
    CHECK(SUCCEEDED(d->SetRenderTarget(0,target.Get())));
    CHECK(SUCCEEDED(d->SetDepthStencilSurface(depth.Get())));
    d->SetRenderState(D3DRS_ZENABLE,D3DZB_TRUE);
    d->SetRenderState(D3DRS_ZFUNC,D3DCMP_LESSEQUAL);
    d->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
    d->SetRenderState(D3DRS_LIGHTING,FALSE);
    d->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE|D3DFVF_TEX1);
    struct Pt { float x,y,z,w; DWORD color; float u,v; };
    auto render=[&](bool wallFirst,bool writes,float wallZ,float scale,unsigned deck) {
        CHECK(SUCCEEDED(d->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xff000000,1,0)));
        CHECK(SUCCEEDED(d->BeginScene()));
        auto quad=[&](float z,DWORD color) {
            const Pt p[]={{-.5f,-.5f,z,1,color,0,0},{63.5f,-.5f,z,1,color,scale,0},
                          {-.5f,63.5f,z,1,color,0,scale},{63.5f,63.5f,z,1,color,scale,scale}};
            return d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,p,sizeof(Pt));
        };
        auto wall=[&] {
            d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
            d->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);
            d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE);
            d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
            CHECK(SUCCEEDED(quad(wallZ,0xffff00ff)));
        };
        if (wallFirst) wall();
        d->SetRenderState(D3DRS_ZWRITEENABLE,writes);
        d->SetRenderState(D3DRS_ALPHATESTENABLE,TRUE);
        d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TEXTURE);
        d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
        d->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE);
        d->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);
        CHECK(SUCCEEDED(filter.DrawPanel(d,floor,[&]{return quad(.5f,0xffffffff);},wallFirst?0:1,deck)));
        DWORD z=0;
        CHECK(SUCCEEDED(d->GetRenderState(D3DRS_ZWRITEENABLE,&z)) && z==DWORD(writes));
        if (!wallFirst) wall();
        CHECK(SUCCEEDED(d->EndScene()));
        CHECK(SUCCEEDED(d->GetRenderTargetData(target.Get(),read.Get())));
        D3DLOCKED_RECT rect{};
        CHECK(SUCCEEDED(read->LockRect(&rect,nullptr,D3DLOCK_READONLY)));
        std::vector<DWORD> rgb;
        for (int y=0;y<64;++y) for (int x=0;x<64;++x)
            rgb.push_back(reinterpret_cast<DWORD*>(static_cast<BYTE*>(rect.pBits)+y*rect.Pitch)[x]&0xffffff);
        read->UnlockRect();
        return rgb;
    };
    for (unsigned deck=floor?3u:2u;deck<=(floor?6u:2u);++deck)
    for (bool writes:{true,false}) for (float scale:{16.f,4.25f,1.f}) {
        const auto a=render(true,writes,.8f,scale,deck),b=render(false,writes,.8f,scale,deck);
        unsigned diff=0,visible=0;
        for(size_t i=0;i<a.size();++i) {diff+=a[i]!=b[i]; visible+=a[i]!=0xff00ff;}
        std::printf("Deck %u %s at %.2f, incoming writes %d: %u visible, %u changed with reversed order.\n",
                    deck,floor?"floor":"wire",scale,int(writes),visible,diff);
        if (floor) CHECK(visible==4096 && diff==0);   // no holes, in any order
        else CHECK(visible>300 && visible<2000 && diff==0);
        const auto front=render(true,writes,.3f,scale,deck);
        CHECK(std::count(front.begin(),front.end(),0xff00ffu)==4096);
    }
    // A floor that is submitted every frame but covered in one of them must
    // show up as a sudden change, and a steady one must not.
    if (floor) {
        filter.pixels=vr::catwalk::Filter::Pixels{};
        const auto run=[&](std::initializer_list<float> walls) {
            for (float z:walls) { render(true,false,z,1.f,4); filter.EndEye(0); filter.EndEye(1); }
            filter.pixels.Poll(true);
            filter.pixels.Finish(filter.pixels.track[4][0]);
        };
        auto& t=filter.pixels.track[4][0];
        run({.8f,.8f,.8f,.8f});
        CHECK(t.frames==4 && t.most==4096 && !t.jumps && !filter.pixels.missed);
        run({.8f,.3f,.8f});
        CHECK(t.frames==7 && t.jumps==2);
        std::puts("Floor pixel count: steady floor 0 sudden changes, one covered frame 2.");
    }
    // Deck 2's floor keeps the game's shader. Without the added depth a wall
    // drawn later erases it, with it the order makes no difference.
    if (floor) for (float scale:{4.25f,1.f}) {
        const auto lost=render(false,false,.8f,scale,1);
        const auto native=render(true,false,.8f,scale,1);
        const auto a=render(true,false,.8f,scale,2),b=render(false,false,.8f,scale,2);
        CHECK(std::count(lost.begin(),lost.end(),0xff00ffu)==4096);
        CHECK(std::count(native.begin(),native.end(),0xff00ffu)<4096);
        CHECK(a==native && b==native);
        const auto front=render(true,false,.3f,scale,2);
        CHECK(std::count(front.begin(),front.end(),0xff00ffu)==4096);
        std::printf("Deck 2 floor at %.2f: later wall erased it before, now identical to the game's own drawing.\n",scale);
    }
    CHECK(SUCCEEDED(d->SetDepthStencilSurface(oldDepth.Get())));
    CHECK(SUCCEEDED(d->SetRenderTarget(0,prior.Get())));
    CHECK(SUCCEEDED(saved->Apply()));
}
// Exercise the actual cutout on a small target. Use white for the wire
// and black for the background, so intensity measures coverage directly.
static void CheckDistantGrid(IDirect3DDevice9* d, vr::catwalk::Filter& f, bool floor)
{
    // After the real-colour depth test, isolate coverage by whitening only
    // the private texture's RGB. Keep the exact retail alpha at each level.
    for (unsigned level=0;level<7;++level) {
        D3DLOCKED_RECT lock{};
        CHECK(SUCCEEDED(f.filtered->LockRect(level,&lock,nullptr,0)));
        for (int y=0;y<(64>>level);++y) for (int x=0;x<(64>>level);++x)
            reinterpret_cast<DWORD*>(static_cast<BYTE*>(lock.pBits)+y*lock.Pitch)[x]|=0xffffff;
        CHECK(SUCCEEDED(f.filtered->UnlockRect(level)));
    }
    ComPtr<IDirect3DSurface9> prior, target, read;
    ComPtr<IDirect3DStateBlock9> saved;
    CHECK(SUCCEEDED(d->GetRenderTarget(0,&prior)));
    CHECK(SUCCEEDED(d->CreateStateBlock(D3DSBT_ALL,&saved)));
    CHECK(SUCCEEDED(d->CreateRenderTarget(64,64,D3DFMT_A8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&target,nullptr)));
    CHECK(SUCCEEDED(d->CreateOffscreenPlainSurface(64,64,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&read,nullptr)));
    CHECK(SUCCEEDED(d->SetRenderTarget(0,target.Get())));
    d->SetRenderState(D3DRS_ZENABLE,D3DZB_FALSE);
    d->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
    d->SetRenderState(D3DRS_LIGHTING,FALSE);
    d->SetRenderState(D3DRS_TEXTUREFACTOR,0xffffffff);
    d->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
    d->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_TFACTOR);
    d->SetTextureStageState(0,D3DTSS_ALPHAOP,D3DTOP_SELECTARG1);
    d->SetTextureStageState(0,D3DTSS_ALPHAARG1,D3DTA_TEXTURE);
    d->SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_WRAP);
    d->SetSamplerState(0,D3DSAMP_ADDRESSV,D3DTADDRESS_WRAP);
    d->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);
    d->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE|D3DFVF_TEX1);
    struct Pt { float x,y,z,w; DWORD color; float u,v; };
    d->SetSamplerState(0,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
    d->SetSamplerState(0,D3DSAMP_MIPFILTER,D3DTEXF_LINEAR);
    auto sample=[&](bool filtered,float scale,float shift,unsigned eye=0) {
        const Pt points[]={{-.5f,-.5f,.5f,1,0xffffffff,shift,0},{63.5f,-.5f,.5f,1,0xffffffff,shift+scale,0},
                           {-.5f,63.5f,.5f,1,0xffffffff,shift,scale},{63.5f,63.5f,.5f,1,0xffffffff,shift+scale,scale}};
        CHECK(SUCCEEDED(d->Clear(0,nullptr,D3DCLEAR_TARGET,0xff000000,1,0)));
        CHECK(SUCCEEDED(d->BeginScene()));
        const auto draw=[&] { return d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,points,sizeof(Pt)); };
        CHECK(SUCCEEDED(filtered?f.DrawPanel(d,floor,draw,eye,floor?3u:2u):draw()));
        CHECK(SUCCEEDED(d->EndScene()));
        CHECK(SUCCEEDED(d->GetRenderTargetData(target.Get(),read.Get())));
        D3DLOCKED_RECT rect{};
        CHECK(SUCCEEDED(read->LockRect(&rect,nullptr,D3DLOCK_READONLY)));
        std::vector<int> values;
        for(int y=0;y<64;++y) for(int x=0;x<64;++x)
            values.push_back(static_cast<BYTE*>(rect.pBits)[y*rect.Pitch+4*x]);
        read->UnlockRect();
        return values;
    };
    const UINT left=f.draws[0], right=f.draws[1];
    for(float scale:{1.f,1.25f,2.25f,4.25f,8.25f,16.25f}) {
        const auto native=sample(false,scale,0), moved=sample(false,scale,1.f/64);
        const auto smooth=sample(true,scale,0), next=sample(true,scale,1.f/64,1);
        double before=0,after=0,level=0,priorLevel=0;
        for(size_t i=0;i<native.size();++i) {
            before+=std::abs(native[i]-moved[i]);
            after+=std::abs(smooth[i]-next[i]);
            priorLevel+=native[i];
            level+=smooth[i];
        }
        std::printf("%s at %.2f: mean intensity change %.2f -> %.2f, coverage %.2f -> %.2f/255.\n",
                    floor?"floor":"chain link",scale,before/4096,after/4096,priorLevel/4096,level/4096);
        // A fully resolved wire stays sharp. In the distance the mesh must
        // approach the area of the actual wire, never turn into a solid sheet.
        if (!floor && scale==1.f) CHECK(native==smooth && moved==next);
        if (scale>=4.f) {
            CHECK(std::abs(level/4096-(floor?255.:38.))<5.);
            CHECK(after/4096<8.);
        }
    }
    CHECK(f.draws[0]==left+6 && f.draws[1]==right+6 && f.levels==7);
    // Both incoming depth policies must yield the same mask.
    const auto single=sample(true,2.25f,0);
    const UINT noWrites=f.noDepthWrites;
    CHECK(SUCCEEDED(d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE)));
    CHECK(sample(true,2.25f,0,1)==single && f.noDepthWrites==noWrites);
    CHECK(SUCCEEDED(d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE)));
    if (!floor) {
        // Approach the panel across mip boundaries. A small lateral
        // shift at a single distance misses the whole mesh flashing solid.
        double nativeChange=0,filteredChange=0;
        std::vector<int> lastNative,lastFiltered;
        constexpr int steps=48;
        for (int i=0;i<=steps;++i) {
            const float scale=9.f-7.5f*i/steps;
            const float shift=.5f*(1.f-scale)+i/128.f;
            auto native=sample(false,scale,shift), smooth=sample(true,scale,shift);
            if (i) for (size_t j=0;j<native.size();++j) {
                nativeChange+=std::abs(native[j]-lastNative[j]);
                filteredChange+=std::abs(smooth[j]-lastFiltered[j]);
            }
            lastNative.swap(native);
            lastFiltered.swap(smooth);
        }
        std::printf("Chain-link approach: mean frame-to-frame change %.2f -> %.2f/255.\n",
                    nativeChange/(4096*steps),filteredChange/(4096*steps));
        CHECK(filteredChange<nativeChange);
    }
    CHECK(SUCCEEDED(d->SetRenderTarget(0,prior.Get())));
    CHECK(SUCCEEDED(saved->Apply()));
}
void CheckCatwalk(IDirect3DDevice9* d)
{
    using namespace vr::catwalk;
    const double first[]={-13100,4800,1400},second[]={-13100,-50,1400},other[]={-13100,-8000,1400};
    CHECK(Deck(first)==1 && Deck(second)==2 && Deck(other)==3);
    Filter trace;
    for (unsigned mask:{3u,0u,3u,2u,0u,0u,3u}) for (unsigned eye:{0u,1u}) {
        if (mask&(1u<<eye)) ++trace.byDeck[6][eye];
        trace.EndEye(eye);
    }
    CHECK(trace.visibility[6].pairs==4 && trace.visibility[6].oneEye==1 && trace.visibility[6].gaps==1);
    CHECK(!trace.visibility[2].pairs && !trace.visibility[2].gaps);
    CHECK(Gate(64,32) && !Gate(387,278) && Floor(9,8) && Floor(6,4) && Floor(5,3) && !Floor(64,32));
    FILE* file=nullptr;
    CHECK(!fopen_s(&file,"../Area 51 Game/AREA-51/LEVELS/CAMPAIGN/UNDRGRND/RESOURCE.000","rb"));
    // Like vram_Register in A51, allocate all levels, upload level zero
    // and filter before the first draw. D3DX is only used by this test.
    HMODULE library=LoadLibraryExW(L"d3dx9_43.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    using FilterTexture=HRESULT(WINAPI*)(IDirect3DBaseTexture9*,const PALETTEENTRY*,UINT,DWORD);
    const auto fill=library?reinterpret_cast<FilterTexture>(GetProcAddress(library,"D3DXFilterTexture")):nullptr;
    CHECK(fill);
    for (UINT levels : {0u,1u}) for (bool floor : {false,true}) {
        CHECK(!std::fseek(file,(floor?7200096:189184)+32,SEEK_SET));
        ComPtr<IDirect3DTexture9> texture;
        CHECK(SUCCEEDED(d->CreateTexture(64,64,levels,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&texture,nullptr)));
        D3DLOCKED_RECT lock{};
        CHECK(SUCCEEDED(texture->LockRect(0,&lock,nullptr,0)));
        for (int y=0;y<64;++y) CHECK(std::fread(static_cast<BYTE*>(lock.pBits)+lock.Pitch*y,1,256,file)==256);
        texture->UnlockRect(0);
        if (!levels) {
            CHECK(texture->GetLevelCount()==7);
            CHECK(SUCCEEDED(fill(texture.Get(),nullptr,0xffffffff,0xffffffff)));
        }
        d->SetTexture(0,texture.Get());
        d->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
        d->SetRenderState(D3DRS_ALPHATESTENABLE,TRUE);
        d->SetRenderState(D3DRS_ALPHAREF,0);
        d->SetRenderState(D3DRS_ALPHAFUNC,D3DCMP_NOTEQUAL);
        d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE);
        d->SetSamplerState(0,D3DSAMP_MIPFILTER,D3DTEXF_NONE);
        Filter f, wrong;
        int calls=0;
        CHECK(SUCCEEDED(wrong.DrawPanel(d,!floor,[&] {++calls;return D3D_OK;},0,2)));
        CHECK(calls==1 && !wrong.used);
        for(unsigned deck:{0u,1u,7u}) {
            calls=0;
            CHECK(SUCCEEDED(f.DrawPanel(d,floor,[&] {++calls;return D3D_OK;},0,deck)));
            CHECK(calls==1 && !f.seen && !f.shader);
        }
        calls=0;
        auto state=[&](D3DRENDERSTATETYPE key){DWORD val=0; CHECK(SUCCEEDED(d->GetRenderState(key,&val)));return val;};
        CHECK(SUCCEEDED(f.DrawPanel(d,floor,[&] {
            CHECK(!state(D3DRS_ALPHABLENDENABLE) && !state(D3DRS_ALPHAREF));
            CHECK(state(D3DRS_ZWRITEENABLE) && state(D3DRS_ALPHAFUNC)==D3DCMP_NOTEQUAL);
            ComPtr<IDirect3DPixelShader9> current;
            CHECK(SUCCEEDED(d->GetPixelShader(&current)));
            CHECK(floor ? !current && !f.shader : current && current.Get()==f.shader.Get());
            ++calls;
            return D3D_OK;
        },0,floor?3u:2u)));
        CHECK(calls==1 && f.used && f.filtered->GetLevelCount()==7);
        CHECK(SUCCEEDED(f.filtered->LockRect(6,&lock,nullptr,D3DLOCK_READONLY)));
        const unsigned alpha=static_cast<BYTE*>(lock.pBits)[3];
        f.filtered->UnlockRect(6);
        CHECK(std::abs(int(alpha)-(floor?255:38))<=1);
        CHECK(!state(D3DRS_ALPHABLENDENABLE) && state(D3DRS_ALPHAREF)==0 && state(D3DRS_ZWRITEENABLE));
        ComPtr<IDirect3DBaseTexture9> restored;
        CHECK(SUCCEEDED(d->GetTexture(0,&restored)) && restored.Get()==texture.Get());
        CHECK(state(D3DRS_ALPHAFUNC)==D3DCMP_NOTEQUAL);
        // Retail colour pass uses alpha > 0 and can suppress depth writes.
        // Surviving wire samples get depth, then restore the game's state.
        d->SetRenderState(D3DRS_ALPHAFUNC,D3DCMP_GREATER);
        d->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
        calls=0;
        CHECK(SUCCEEDED(f.DrawPanel(d,floor,[&] {
            CHECK(!state(D3DRS_ALPHABLENDENABLE) && state(D3DRS_ZWRITEENABLE));
            CHECK(state(D3DRS_ALPHAFUNC)==D3DCMP_GREATER && !state(D3DRS_ALPHAREF));
            ++calls;
            return D3D_OK;
        },1,floor?3u:2u)));
        CHECK(calls==1 && f.draws[0]==1 && f.draws[1]==1 && f.noDepthWrites==1);
        DWORD mip=0;
        CHECK(SUCCEEDED(d->GetSamplerState(0,D3DSAMP_MIPFILTER,&mip)) && mip==D3DTEXF_NONE);
        CHECK(!state(D3DRS_ALPHABLENDENABLE) && !state(D3DRS_ZWRITEENABLE));
        restored.Reset();
        CHECK(SUCCEEDED(d->GetTexture(0,&restored)) && restored.Get()==texture.Get());
        if (!levels) {
            CheckDrawOrder(d,f,floor);
            CheckDistantGrid(d,f,floor);
        }
        // Leave additive, depth-only and unrelated alpha passes alone,
        // even after a successful draw with the same cached texture.
        auto bypass=[&](D3DRENDERSTATETYPE key,DWORD value) {
            const DWORD prior=state(key);
            const UINT before=f.draws[0];
            CHECK(SUCCEEDED(d->SetRenderState(key,value)));
            calls=0;
            CHECK(SUCCEEDED(f.DrawPanel(d,floor,[&] {
                ComPtr<IDirect3DBaseTexture9> bound;
                CHECK(SUCCEEDED(d->GetTexture(0,&bound)) && bound.Get()==texture.Get());
                CHECK(state(key)==value);
                ++calls;
                return D3D_OK;
            },0,floor?3u:2u)));
            CHECK(calls==1 && f.draws[0]==before);
            CHECK(SUCCEEDED(d->SetRenderState(key,prior)));
        };
        bypass(D3DRS_ALPHABLENDENABLE,TRUE);
        bypass(D3DRS_COLORWRITEENABLE,0);
        bypass(D3DRS_ALPHATESTENABLE,FALSE);
        bypass(D3DRS_ALPHAFUNC,D3DCMP_LESS);
        bypass(D3DRS_ALPHAREF,128);
        d->SetTexture(0,nullptr);
        std::printf("PASS: second deck %s averages to %u/255, original state restored.\n",floor?"floor":"chain link",alpha);
    }
    std::fclose(file);
    FreeLibrary(library);
}
// What the read-back path draws (xr_session.cpp, DrawCursor).
void OldCursor(std::vector<uint8_t>& image, float u, float v)
{
    const int radius = H / 90, extent = radius + 3, cx = int(u * W), cy = int(v * H);
    for (int y = (std::max)(0, cy - extent); y < (std::min)(H, cy + extent); ++y)
        for (int x = (std::max)(0, cx - extent); x < (std::min)(W, cx + extent); ++x) {
            const float dx = float(x - cx), dy = float(y - cy), d = std::sqrt(dx * dx + dy * dy);
            uint8_t* p = &image[(size_t(y) * W + x) * 4];
            if (d <= 3.f || (d >= radius - 3.f && d <= radius)) { p[0] = 120; p[1] = 255; p[2] = 120; }
            else if ((d > radius && d <= radius + 2.f) || (d >= radius - 5.f && d < radius - 3.f) || (d > 3.f && d <= 4.5f))
                p[0] = p[1] = p[2] = 0;
        }
}
}

int main(int argc, char** argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    CHECK(argc == 2);
    HWND window = CreateWindowW(L"STATIC", L"Overlay check", WS_POPUP, 0, 0, 320, 180, nullptr, nullptr, nullptr, nullptr);
    HMODULE dxvk = LoadLibraryA(argv[1]);
    CHECK(window && dxvk);
    const auto create = reinterpret_cast<decltype(&Direct3DCreate9)>(GetProcAddress(dxvk, "Direct3DCreate9"));
    CHECK(create);
    ComPtr<IDirect3D9> api;
    api.Attach(create(D3D_SDK_VERSION));
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_COPY; pp.hDeviceWindow = window;
    pp.BackBufferWidth = W; pp.BackBufferHeight = H; pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    ComPtr<IDirect3DDevice9> d;
    CHECK(SUCCEEDED(api->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d)));

    CheckCatwalk(d.Get());
    const int x1 = int(.965f * W), y0 = int(.905f * H), y1 = int(.945f * H);
    int cases = 0, worst = 0;
    for (int lap = 0; lap < 2; ++lap) {
        ComPtr<IDirect3DSurface9> back, read;
        CHECK(SUCCEEDED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)));
        CHECK(SUCCEEDED(d->CreateOffscreenPlainSurface(W, H, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &read, nullptr)));
        // kind 0-2: pointer inside, at a corner, at the opposite edge; 3-5: skip; 6: rescue.
        for (int kind = 0; kind < 7; ++kind) {
            const DWORD ground = kind & 1 ? 0xFFB07030 : 0xFF183C5A;
            CHECK(SUCCEEDED(d->Clear(0, nullptr, D3DCLEAR_TARGET, ground, 1.f, 0)));
            // States the game could leave behind; they must come back.
            d->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            d->SetRenderState(D3DRS_FOGENABLE, TRUE);
            d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
            std::vector<uint8_t> expected(size_t(W) * H * 4);
            for (size_t i = 0; i < expected.size(); i += 4) std::memcpy(&expected[i], &ground, 4);
            const float us[] = { .413f, .001f, .9995f }, vs[] = { .377f, .002f, .9993f }, held[] = { 0.f, .4f, 1.f };
            if (kind < 3) {
                CHECK(vr::screen_overlay::DrawCursor(d.Get(), back.Get(), us[kind], vs[kind]));
                OldCursor(expected, us[kind], vs[kind]);
            } else {
                const bool rescue = kind == 6;
                const float progress = rescue ? 0.f : held[kind - 3];
                CHECK(vr::screen_overlay::DrawPrompt(d.Get(), back.Get(), x1, y0, y1, rescue, progress));
                vr::skip_prompt::Draw(expected.data(), W * 4, W, H, x1, y0, y1, rescue, progress);
            }
            DWORD blend = 9, source = 0, fog = 0, filter = 0;
            d->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
            d->GetRenderState(D3DRS_SRCBLEND, &source);
            d->GetRenderState(D3DRS_FOGENABLE, &fog);
            d->GetSamplerState(0, D3DSAMP_MAGFILTER, &filter);
            CHECK(blend == FALSE && source == D3DBLEND_SRCALPHA && fog == TRUE && filter == D3DTEXF_LINEAR);

            CHECK(SUCCEEDED(d->GetRenderTargetData(back.Get(), read.Get())));
            D3DLOCKED_RECT lock{};
            CHECK(SUCCEEDED(read->LockRect(&lock, nullptr, D3DLOCK_READONLY)));
            int changed = 0;
            for (int y = 0; y < H; ++y) {
                const uint8_t* row = static_cast<const uint8_t*>(lock.pBits) + size_t(y) * lock.Pitch;
                for (int x = 0; x < W; ++x) {
                    const uint8_t* want = &expected[(size_t(y) * W + x) * 4];
                    changed += std::memcmp(row + x * 4, &ground, 3) != 0;
                    for (int c = 0; c < 3; ++c) {
                        const int off = std::abs(int(row[x * 4 + c]) - want[c]);
                        worst = (std::max)(worst, off);
                        if (off > (kind < 3 ? 0 : 3)) {
                            std::printf("kind %d pixel %d,%d channel %d is %d, wanted %d\n", kind, x, y, c, row[x * 4 + c], want[c]);
                            return 1;
                        }
                    }
                }
            }
            read->UnlockRect();
            CHECK(changed > 50);
            ++cases;
        }
        // Alternating black and white single-pixel bars, shifted one pixel
        // between frames. Both phases should resolve to the same grey.
        vr::screen_overlay::FilmScreen panel{};
        panel.count=4;
        panel.points[0]={959.5f,539.5f,.5f,.5f,0,0};
        panel.points[1]={2879.5f,539.5f,.5f,.5f,1,0};
        panel.points[2]={2879.5f,1619.5f,.5f,.5f,1,1};
        panel.points[3]={959.5f,1619.5f,.5f,.5f,0,1};
        for (int phase=0;phase<2;++phase) {
            D3DLOCKED_RECT rect{};
            CHECK(SUCCEEDED(read->LockRect(&rect,nullptr,0)));
            for(int y=0;y<H;++y) {
                auto row=reinterpret_cast<DWORD*>(static_cast<BYTE*>(rect.pBits)+y*rect.Pitch);
                for(int x=0;x<W;++x) row[x]=((x+phase)&1)?0xffffffff:0xff000000;
            }
            read->UnlockRect();
            CHECK(SUCCEEDED(d->UpdateSurface(read.Get(),nullptr,back.Get(),nullptr)));
            auto projected=vr::screen_overlay::ProjectFilm(d.Get(),back.Get(),panel);
            CHECK(projected && projected!=back.Get());
            ComPtr<IDirect3DSurface9> current;
            CHECK(SUCCEEDED(d->GetRenderTarget(0,&current)) && current.Get()==back.Get());
            CHECK(SUCCEEDED(d->GetRenderTargetData(projected,read.Get())));
            CHECK(SUCCEEDED(read->LockRect(&rect,nullptr,D3DLOCK_READONLY)));
            for(int y=0;y<H;y+=13) {
                auto row=static_cast<BYTE*>(rect.pBits)+y*rect.Pitch;
                for(int x=0;x<W;x+=11) {
                    const int want=x>=960 && x<2880 && y>=540 && y<1620 ? 128 : 0;
                    CHECK(std::abs(int(row[4*x])-want)<=1);
                }
            }
            read->UnlockRect();
        }
        std::puts("PASS: 4K rail pattern filtered in both phases, black border and game target restored.");
        // Not the current target: nothing drawn, the caller reads back instead.
        CHECK(!vr::screen_overlay::DrawCursor(d.Get(), read.Get(), .5f, .5f));
        back.Reset(); read.Reset();
        vr::screen_overlay::OnDeviceReset();
        CHECK(SUCCEEDED(d->Reset(&pp)));
    }
    std::printf("PASS: %d pictures match the old pointer and prompts (largest difference %d of 255), states restored, reset ok.\n", cases, worst);
    std::fflush(stdout);
    return 0;
}
