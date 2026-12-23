// Exercise the production passes on a hidden D3D9 backbuffer.
#include "../src/mutant_vision.cpp"
#include "../src/mutant_spit.hpp"
#include "../src/reticle.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstdarg>
#include <fstream>
#include <vector>
namespace vr {
namespace xr {
long long timeNs=1000000000;
long long DisplayTimeNs(){return timeNs;}
}
namespace stereo {
int testEye=0;
int CurrentEye(){return testEye;}
bool GetEyeFrame(D3DMATRIX* view,D3DMATRIX* proj,D3DMATRIX* base) {
    *view={}; *proj={}; *base={};
    view->_11=view->_22=view->_33=view->_44=1.f;
    view->_41=testEye ? 3.15f : -3.15f;
    proj->_11=-1.f; proj->_22=640.f/360.f; proj->_33=proj->_34=1.f; proj->_43=-10.f;
    return true;
}
}
void LogWrite(LogLevel,const char* fmt,...) {
    va_list args; va_start(args,fmt); vprintf(fmt,args); va_end(args); puts("");
}
}
#define CHECK(e) do {if(!(e)){printf("Failed at %d: %s\n",__LINE__,#e);exit(1);}}while(0)
namespace vr::sight {
#include "../build/saliva-render.inl"
}
#define OK(e) CHECK(SUCCEEDED(e))
using Microsoft::WRL::ComPtr;
static HRESULT STDMETHODCALLTYPE Target(IDirect3DDevice9* d,DWORD index,IDirect3DSurface9* s)
{ return d->SetRenderTarget(index,s); }
static HRESULT STDMETHODCALLTYPE Geometry(IDirect3DDevice9* d,D3DPRIMITIVETYPE,INT,UINT,UINT,UINT,UINT)
{
    // Unaligned cuff edges in clip space, as for the skinned hands. Never
    // pre-scale the geometry to match the mask texture in a renderer test.
    struct V {float x,y,z;};
    auto corner=[](float x,float y) { return V{(x-.5f)/320.f-1.f,1.f-(y-.5f)/180.f,.5f}; };
    const V rect[]={corner(153,129),corner(231,129),corner(153,231),corner(231,231)};
    return d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,rect,sizeof(V));
}

// Project the retained ONEOFTHM left wrist from several directions.
// Compare its actual rasterized coverage to the composited image.
struct Vertex { float x,y,z; DWORD color; };
static Vertex ring[658];
static unsigned short indices[486*3];
static HRESULT STDMETHODCALLTYPE Wrist(IDirect3DDevice9* d,D3DPRIMITIVETYPE type,INT,UINT first,
                                       UINT count,UINT start,UINT tris)
{
    return d->DrawIndexedPrimitiveUP(type,first,count,tris,indices+start,D3DFMT_INDEX16,ring,sizeof(Vertex));
}
static void CheckWrist(IDirect3DDevice9* d,IDirect3DSurface9* back,IDirect3DSurface9* read)
{
    std::ifstream bank("../Area 51 Game/AREA-51/LEVELS/CAMPAIGN/ONEOFTHM/RESOURCE.000",std::ios::binary);
    float vertex[658][12];
    CHECK(bank.seekg(15785616+4020) && bank.read(reinterpret_cast<char*>(indices),sizeof indices));
    CHECK(bank.seekg(15785616+9684) && bank.read(reinterpret_cast<char*>(vertex),sizeof vertex));
    auto reds=[&]() {
        OK(d->GetRenderTargetData(back,read));
        D3DLOCKED_RECT lock;
        OK(read->LockRect(&lock,nullptr,D3DLOCK_READONLY));
        std::vector<int> pixels;
        for (int y=0;y<360;++y) for(int x=0;x<640;++x)
            pixels.push_back(((BYTE*)lock.pBits)[y*lock.Pitch+4*x+2]);
        OK(read->UnlockRect());
        return pixels;
    };
    OK(d->SetFVF(D3DFVF_XYZ|D3DFVF_DIFFUSE));
    OK(d->SetRenderState(D3DRS_LIGHTING,FALSE));
    OK(d->SetRenderState(D3DRS_ZENABLE,FALSE));
    OK(d->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE));
    ComPtr<IDirect3DSurface9> alternate;
    OK(d->CreateRenderTarget(640,360,D3DFMT_A8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&alternate,nullptr));
    for (int n=0;n<12;++n) {
        if(n==6) vr::mutant_vision::NoteDash(1160000000);
        const float a=n*.52f;
        for (int i=0;i<658;++i) {
            const float x=vertex[i][0]+29.22f,z=vertex[i][2]+63.7f;
            ring[i]={-.45f+.04f*(x*std::cos(a)+z*std::sin(a)),.077f*(vertex[i][1]-.83f),.5f,0xffdddddd};
        }
        auto* surface=n%2 ? alternate.Get() : back;
        OK(d->SetRenderTarget(0,surface));
        OK(d->Clear(0,nullptr,D3DCLEAR_TARGET,0xff303030,1,0));
        OK(d->BeginScene());
        const D3DVIEWPORT9 vp{11,7,610,340,0.f,1.f};
        OK(d->SetViewport(&vp));
        OK(Wrist(d,D3DPT_TRIANGLELIST,0,0,658,17*3,24));
        vr::mutant_vision::Mask(d,Target,Wrist,n+10,D3DPT_TRIANGLELIST,0,0,658,17*3,24);
        D3DVIEWPORT9 restored{};
        OK(d->GetViewport(&restored));
        CHECK(restored.X==11 && restored.Y==7 && restored.Width==610 && restored.Height==340);
        ComPtr<IDirect3DSurface9> current;
        OK(d->GetRenderTarget(0,&current)); CHECK(current.Get()==surface);
        OK(d->EndScene());
        OK(d->SetRenderTarget(0,back));
        if (surface!=back) OK(d->StretchRect(surface,nullptr,back,nullptr,D3DTEXF_NONE));
        const auto before=reds();
        const float centre[]={n%2 ? .379f : .621f,.395f};
        vr::mutant_vision::Apply(d,Target,n+10,4,1200000000,centre);
        const auto after=reds();
        int count=0,changed=0,lines=0;
        for(size_t i=0;i<before.size();++i) {
            if (before[i]==221) { ++count; changed+=after[i]!=before[i]; }
            else if(n<6) CHECK(after[i]<60); // no cuff trail at rest
            else lines+=after[i]>100;
        }
        printf("Retail wrist view %d: %d of %d covered pixels changed.\n",n,changed,count);
        CHECK(count>100 && changed==0 && (n<6 ? after[0]!=before[0] : lines>250));
    }
}
static void CheckSaliva(IDirect3DDevice9* d,IDirect3DSurface9* back,IDirect3DSurface9* read)
{
    using namespace vr;
    const float eye[3]{};
    spit::spray.Emit({{0,0,110},true},eye,true,true,51);
    CHECK(spit::spray.Age(xr::timeNs,1)<0);
    CHECK(spit::spray.Age(xr::timeNs,0)==0);
    xr::timeNs+=250000000;
    CHECK(std::fabs(spit::spray.Age(xr::timeNs,0)-.05f)<.0001f);
    int visible=0;
    auto sample=[&](int eyeIndex,float depth) {
        stereo::testEye=eyeIndex;
        OK(d->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xff000000,depth,0));
        OK(d->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE));
        OK(d->SetRenderState(D3DRS_ZWRITEENABLE,TRUE));
        sight::DrawSaliva(d);
        DWORD state;
        OK(d->GetRenderState(D3DRS_ALPHABLENDENABLE,&state)); CHECK(!state);
        OK(d->GetRenderState(D3DRS_ZWRITEENABLE,&state)); CHECK(state);
        OK(d->GetRenderTargetData(back,read));
        D3DLOCKED_RECT lock;
        OK(read->LockRect(&lock,nullptr,D3DLOCK_READONLY));
        int n=0,total=0;
        for(int y=0;y<360;++y) for(int x=0;x<640;++x)
            if (((BYTE*)lock.pBits)[y*lock.Pitch+4*x]>15) { ++n; total+=x; }
        OK(read->UnlockRect());
        if (depth<1) { CHECK(n==0); return 0.f; }
        CHECK(n>30);
        visible=n;
        return float(total)/n;
    };
    const auto full=spit::spray;
    for (int i=28;i<spit::Spray::count;++i) spit::spray.drops[i].life=0;
    sample(0,1);
    const int baseline=visible;
    spit::spray=full;
    const float left=sample(0,1);
    printf("Saliva: 28 vs 84 droplets, %d vs %d visible pixels.\n",baseline,visible);
    CHECK(visible>baseline*3/2);
    const float right=sample(1,1);
    CHECK(left-right>12.f && left-right<28.f);
    sample(1,.5f);
    xr::timeNs+=500000000;
    CHECK(spit::spray.Age(xr::timeNs,0)<0 && !spit::spray.active);
    if (sight::g_state) { sight::g_state->Release(); sight::g_state=nullptr; }
    printf("Saliva: stereo separation %.1f pixels, occlusion, fade and device state passed.\n",left-right);
}

int main()
{
    HWND hwnd=CreateWindowW(L"STATIC",L"VR shader test",WS_POPUP,0,0,640,360,nullptr,nullptr,nullptr,nullptr);
    CHECK(hwnd);
    ComPtr<IDirect3D9> api;
    WCHAR path[MAX_PATH];
    CHECK(GetFullPathNameW(L"..\\Area 51 Game\\AREA-51\\d3d9_dxvk.dll",MAX_PATH,path,nullptr));
    const auto dxvk=LoadLibraryW(path);
    if (!dxvk) printf("LoadLibrary error %lu\n",GetLastError());
    CHECK(dxvk);
    const auto make=reinterpret_cast<decltype(&Direct3DCreate9)>(GetProcAddress(dxvk,"Direct3DCreate9"));
    CHECK(make);
    api.Attach(make(D3D_SDK_VERSION)); CHECK(api);
    D3DPRESENT_PARAMETERS p{};
    p.Windowed=TRUE; p.SwapEffect=D3DSWAPEFFECT_DISCARD; p.hDeviceWindow=hwnd;
    p.BackBufferWidth=640; p.BackBufferHeight=360; p.BackBufferFormat=D3DFMT_A8R8G8B8;
    p.EnableAutoDepthStencil=TRUE; p.AutoDepthStencilFormat=D3DFMT_D16;
    ComPtr<IDirect3DDevice9> d;
    D3DADAPTER_IDENTIFIER9 adapter{};
    printf("Adapters %u\n",api->GetAdapterCount());
    OK(api->GetAdapterIdentifier(0,0,&adapter));
    puts(adapter.Description);
    for (DWORD flags:{D3DCREATE_HARDWARE_VERTEXPROCESSING,D3DCREATE_SOFTWARE_VERTEXPROCESSING}) {
        HRESULT hr=api->CreateDevice(0,D3DDEVTYPE_HAL,hwnd,flags,&p,&d);
        printf("CreateDevice: %08lx\n",hr);
        if(SUCCEEDED(hr)) break;
    }
    CHECK(d);
    ComPtr<IDirect3DSurface9> back,read,z;
    OK(d->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&back));
    OK(d->GetDepthStencilSurface(&z));
    OK(d->CreateOffscreenPlainSurface(640,360,p.BackBufferFormat,D3DPOOL_SYSTEMMEM,&read,nullptr));
    CheckSaliva(d.Get(),back.Get(),read.Get());
    std::vector<int> baseline(640*360);
    auto sample=[&](int frame,bool mask,long long ns,int lines=0){
        OK(d->Clear(0,nullptr,D3DCLEAR_TARGET,0xff303030,1,0));
        D3DRECT light{448,16,480,344},claw{153,129,231,231},floor{256,260,390,350};
        OK(d->Clear(1,&light,D3DCLEAR_TARGET,0xffeeeeee,1,0));
        OK(d->Clear(1,&claw,D3DCLEAR_TARGET,0xff777777,1,0));
        OK(d->Clear(1,&floor,D3DCLEAR_TARGET,0xff777777,1,0));
        OK(d->BeginScene()); OK(d->SetFVF(D3DFVF_XYZ));
        if(mask) vr::mutant_vision::Mask(d.Get(),Target,Geometry,frame,D3DPT_TRIANGLELIST,0,0,0,0,0);
        OK(d->EndScene());
        const float centre[]={.50f,.50f};
        vr::mutant_vision::Apply(d.Get(),Target,frame,2,ns,centre);
        ComPtr<IDirect3DSurface9> target,depth;
        OK(d->GetRenderTarget(0,&target)); OK(d->GetDepthStencilSurface(&depth));
        CHECK(target.Get()==back.Get() && depth.Get()==z.Get());
        D3DVIEWPORT9 vp{}; OK(d->GetViewport(&vp)); CHECK(vp.Width==640 && vp.Height==360);
        OK(d->GetRenderTargetData(back.Get(),read.Get()));
        D3DLOCKED_RECT lock; OK(read->LockRect(&lock,nullptr,D3DLOCK_READONLY));
        auto red=[&](int x,int y){return int(((BYTE*)lock.pBits)[lock.Pitch*y+4*x+2]);};
        int streak=red(489,180),side=red(425,180),middle=red(192,180),lit=red(320,310);
        printf("Red channel: inward %d, outward %d, hand %d, floor %d\n",side,streak,middle,lit);
        int changed=0;
        for (int y=129;y<231;++y)
            for (int x=153;x<231;++x)
                changed+=red(x,y)!=119;
        printf("Changed claw pixels: %d of 7956\n",changed);
        if (lines) {
            int fast=0;
            for(int y=0;y<360;++y) for(int x=0;x<640;++x) {
                int& ref=baseline[y*640+x];
                if(lines<0) ref=red(x,y);
                const int delta=red(x,y)-ref;
                if(abs(x-320)<70 && abs(y-180)<40) CHECK(!delta);
                if(delta>35) ++fast;
            }
            printf("Bright peripheral line pixels: %d\n",fast);
            CHECK(lines==1 ? fast>250 : fast==0);
        }
        OK(read->UnlockRect());
        CHECK(mask ? middle==119 : middle>150);
        CHECK(!mask || changed==0);
        CHECK(streak>side+10 && lit>150);
        return lit;
    };
    int low=sample(0,true,0);
    int high=sample(1,false,1200000000);
    CHECK(high>low+25);
    vr::mutant_vision::Reset();
    CHECK(sample(2,true,0)==low);
    sample(3,true,1200000000,-1);
    vr::mutant_vision::NoteDash(1200000000);
    sample(4,true,1200000000,2);
    vr::mutant_vision::NoteDash(1160000000);
    sample(5,true,1200000000,1);
    vr::mutant_vision::NoteDash(1045000000);
    sample(6,true,1200000000,2);
    CheckWrist(d.Get(),back.Get(),read.Get());
    vr::mutant_vision::Reset();
    puts("Mask, outward blur, pulse, device state and reset passed.");
}
