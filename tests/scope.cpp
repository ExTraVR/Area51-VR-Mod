// Exercise retail data, stereo maths and the actual overlay on a hidden D3D9 surface.
#include "../src/sight.cpp"
namespace vr::hit_shake { void OnScopeView() {} }
#include "../src/smg_zoom_audio.hpp"
#include "../src/smp_selector.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>

#define CHECK(c) do { if (!(c)) { std::fprintf(stderr,"Scope check failed at %d: %s\n",__LINE__,#c); std::exit(1); } } while(0)

namespace vr {
Config config;
const Config& GetConfig(){ return config; }
void LogWrite(LogLevel,const char*,...) {}
namespace focus {
bool haveArt=false;
IDirect3DTexture9* LoadGameTexture(IDirect3DDevice9* device,const char* name)
{
    if (!haveArt) return nullptr;
    CHECK(!std::strcmp(name,"HUD_RETICLE_000.XBMP"));
    std::ifstream f("../Area 51 Game/AREA-51/LEVELS/CAMPAIGN/ILLUMIN/RESOURCE.000",std::ios::binary);
    CHECK(f.seekg(4047712+32));
    IDirect3DTexture9* tex=nullptr;
    CHECK(SUCCEEDED(device->CreateTexture(16,32,1,0,D3DFMT_A8R8G8B8,D3DPOOL_MANAGED,&tex,nullptr)));
    D3DLOCKED_RECT r{};
    CHECK(SUCCEEDED(tex->LockRect(0,&r,nullptr,0)));
    for(int y=0;y<32;++y) CHECK(f.read(static_cast<char*>(r.pBits)+r.Pitch*y,64));
    CHECK(SUCCEEDED(tex->UnlockRect(0)));
    return tex;
}
}
namespace input { bool MutantTargetHighlighted(bool){return false;} }
namespace xr {
long long display=100;
long long DisplayTimeNs(){return display;}
}
namespace muzzle { unsigned EmptyPairHands(){return 0;} }
namespace wheel {
bool open=false;
bool IsOpen(){return open;}
bool Unarmed(){return false;}
}
namespace gamestate {
uintptr_t CurrentWeapon(){return 1;}
bool sniper=true;
int zoomIn=0,zoomOut=0,smgZoom=0;
void PlayCue(Cue cue) {
    CHECK(cue==Cue::ZoomIn || cue==Cue::ZoomOut);
    ++(cue==Cue::ZoomIn ? zoomIn : zoomOut);
}
void PlaySmgZoomCue() { ++smgZoom; }
bool HoldsWeaponType(const char* name){ return !std::strcmp(name,sniper ? "Sniper Rifle" : "SMP Rifle"); }
bool PlayerHasControl(){ return true; }
bool HoldsMutation(){return false;}
}
namespace stereo {
unsigned frame=1;
int eye=0;
D3DMATRIX lens{},proj{};
bool tracked=true;
float detail=0,request=0;
float ScopeRenderZoom(){return detail;}
void PrepareScopePass(float zoom){request=zoom;}
unsigned FrameNumber(){return frame;}
int CurrentEye(){return eye;}
bool HandAimActive(){return true;}
bool CinemaActive(){return false;}
bool MutantHeadAim(){return false;}
void SetAimDistance(bool,float){}
void SetSmpScopeAimDistance(float){}
bool GetSmpScopeProbe(D3DMATRIX*,D3DMATRIX*,float*,float*){return false;}
bool GetSmpScopeAim(float* dir){dir[0]=dir[1]=0; dir[2]=1; return true;}
bool GetHeadWorld(float*,float[][3]){return false;}
bool GetEyeFrame(D3DMATRIX*,D3DMATRIX*,D3DMATRIX*){return false;}
bool GetHandLocal(int,D3DMATRIX*){return false;}
bool GunMuzzle(int,float*,float*){return false;}
bool GunBarrel(int,float*,float*){return false;}
bool GameArmsShown(){return true;}
bool GetLaser(D3DMATRIX* v,D3DMATRIX* p,float*,float dir[3]){
    *v={}; v->_11=v->_22=v->_33=v->_44=1;
    *p=proj; dir[0]=dir[1]=0; dir[2]=1; return true;
}
int alignedEye=0;
bool GetScopeEyes(D3DMATRIX (&m)[2]){
    m[0]=m[1]=lens;
    m[1-alignedEye]._41+=6.5f;
    return tracked;
}
}
}
using namespace vr;

static void Assets()
{
    std::ifstream f("../Area 51 Game/AREA-51/LEVELS/CAMPAIGN/ILLUMIN/RESOURCE.000",std::ios::binary);
    std::vector<unsigned char> data(218244);
    CHECK(f.seekg(16485936) && f.read(reinterpret_cast<char*>(data.data()),data.size()));
    struct Mesh { unsigned index,vertex,n,tri; };
    for (auto m:{Mesh{2708,2932,25,36},Mesh{4180,4276,13,12},Mesh{4948,14324,1260,1562},
                 Mesh{90036,91732,213,279},Mesh{104820,106324,192,249},Mesh{182644,185012,228,390}}) {
        uint32_t hash=2166136261u;
        for(unsigned i=0;i<m.tri*3;++i) {
            uint16_t id;
            std::memcpy(&id,&data[m.index+i*2],2);
            CHECK(id<m.n);
            uint32_t xyz[4];
            std::memcpy(xyz,&data[m.vertex+id*48],16);
            CHECK(xyz[3]==0);
            for(int k=0;k<3;++k) hash=(hash^xyz[k])*16777619u;
        }
        CHECK(scope::IsLensRig(hash,m.n,m.tri));
        CHECK(!scope::IsLensRig(hash^1,m.n,m.tri));
        CHECK(scope::RedDisc(scope::IsLensRig(hash,m.n,m.tri),m.n,m.tri)==(m.index==2708));
        CHECK(!scope::RedDisc(false,m.n,m.tri));
    }
    // Geom::submesh, material and texture arrays, then the string pool.
    auto u16=[&](int at){return unsigned(data[at])+(unsigned(data[at+1])<<8);};
    for (int i=0;i<2;++i) {
        const auto material=u16(1014+12*i);
        CHECK(material==6+i);
        const auto texture=data[1236+24*material+20];
        CHECK(texture==14+i);
        const char* name=reinterpret_cast<const char*>(data.data()+1748+u16(1494+texture*4));
        CHECK(!std::strcmp(name,i ? "WPN_Sniper_scope_Overlay[4_0000].xbmp" : "SCOPE_MATERIAL[4_0000].xbmp"));
    }
    unsigned char red[8*8*4];
    CHECK(f.seekg(8752448+32) && f.read(reinterpret_cast<char*>(red),sizeof red));
    for (int j=0;j<64;++j) {
        // The texture has a white 2x2 corner. The other 60 pixels are red.
        const int corner=(j%8<2 && j/8<2) ? 255 : 0;
        CHECK(red[4*j]==corner && red[4*j+1]==corner && red[4*j+2]==255);
    }
    float centre[3];
    std::memcpy(centre,&data[4276+2*48],12);
    for (int i=0;i<13;++i) if (i!=2) {
        float p[3]; std::memcpy(p,&data[4276+48*i],12);
        CHECK(std::fabs(std::hypot(p[0]-centre[0],p[1]-centre[1])-2.204f)<.01f);
        CHECK(std::fabs(p[2]-7.992f)<.01f);
    }
    CHECK(std::fabs(centre[1]-19.39445f)<.001f);
    std::ifstream smp("../Area 51 Game/AREA-51/LEVELS/CAMPAIGN/HOTZONE/RESOURCE.000",std::ios::binary);
    CHECK(smp.seekg(16023036) && smp.read(reinterpret_cast<char*>(data.data()),100000));
    for (auto m:{Mesh{4372,4468,13,12},Mesh{34324,41588,1194,1206}}) {
        uint32_t hash=2166136261u;
        for (unsigned i=0;i<m.tri*3;++i) {
            uint16_t id;
            std::memcpy(&id,&data[m.index+i*2],2);
            CHECK(id<m.n);
            uint32_t xyz[4];
            std::memcpy(xyz,&data[m.vertex+id*48],16);
            CHECK(xyz[3]==0);
            for (int k=0;k<3;++k) hash=(hash^xyz[k])*16777619u;
        }
        CHECK(hash==(m.n==13 ? 0x4188617bu : 0x1512c659u));
    }
    // The retail vertex manager passes BaseVertexIndex=0 and a nonzero
    // MinVertexIndex for a submesh. Exercise that exact shared-stream layout.
    namespace dial=vr::rifle::selector_mesh;
    const UINT sharedMin=317, streamOffset=2*dial::stride;
    UINT start=0;
    INT privateBase=0;
    CHECK(dial::Range(streamOffset,0,sharedMin,start,privateBase));
    CHECK(start==streamOffset+sharedMin*dial::stride && privateBase==-INT(sharedMin));
    CHECK(!dial::Range(UINT_MAX,0,sharedMin,start,privateBase));
    CHECK(dial::Range(streamOffset,0,sharedMin,start,privateBase));
    std::vector<BYTE> shared(start+dial::bytes), rotated(dial::bytes);
    std::memcpy(shared.data()+start,&data[41588],dial::bytes);
    CHECK(!dial::Matches(shared.data()+streamOffset));
    CHECK(dial::Matches(shared.data()+start));
    dial::Pose(rotated.data(),shared.data()+start,1.57079633f);
    CHECK(!std::memcmp(rotated.data(),&data[41588],561*dial::stride));
    CHECK(!std::memcmp(rotated.data()+597*dial::stride,&data[41588+597*dial::stride],(dial::vertices-597)*dial::stride));
    CHECK(std::memcmp(rotated.data()+561*dial::stride,&data[41588+561*dial::stride],36*dial::stride));
    for (UINT i=0;i<dial::triangles*3;++i) {
        uint16_t id;
        std::memcpy(&id,&data[34324+i*2],2);
        CHECK(INT(sharedMin+id)+privateBase==id);
    }
    std::puts("PASS: SMG selector found in a nonzero indexed vertex range; only the knob moves and shared indices rebase correctly.");
    const float bind[]={1,0,0,0, 0,1,0,0, 0,0,1,0};
    const auto smpLens=scope::SmpFromBone(bind);
    std::memcpy(centre,&data[4468],12);
    CHECK(std::fabs(smpLens._41-centre[0])<.0001f &&
          std::fabs(smpLens._42-centre[1])<.0001f && std::fabs(smpLens._43-centre[2])<.0001f);
    smg_zoom::Samples click{};
    CHECK(!smg_zoom::Load(L"tests/scope.cpp",click));
    CHECK(smg_zoom::Load(L"../Area 51 Game/AREA-51/AUDIO/HOT.000",click));
    CHECK(*std::max_element(click.begin(),click.end())>18000);
    std::puts("PASS: the exact original 32 kHz SNI_ZOOM_X10 sample loads directly from the retail archive.");
    std::puts("PASS: retail sniper glass and the SMG's real overlay centre and receiver bone.");
}

static void Projection()
{
    using namespace stereo;
    // Bind-space +Z faces the player and the game camera uses +X left.
    const float bone[]={-1,0,0,0, 0,1,0,-19.39445f, 0,0,-1,27.992f};
    lens=scope::FromBone(bone);
    CHECK(std::fabs(lens._43-20.f)<.001f);
    proj._11=-.91f;proj._22=1.07f;proj._34=1;
    scope::View v;
    for(int i:{-1,1}) {
        proj._31=i*.17f; proj._32=-.034f;
        CHECK(v.Locate(lens,proj,3840,2160) && v.alpha==1.f);
        auto other=lens;
        other._41+=i*6.4f;
        CHECK(!v.Locate(other,proj,3840,2160));
        other._41=i*2.4f;
        CHECK(v.Locate(other,proj,3840,2160) && v.alpha>0 && v.alpha<1);
        other=lens; other._43=80;
        CHECK(!v.Locate(other,proj,3840,2160));
        other._43=-10; CHECK(!v.Locate(other,proj,3840,2160));
        other=lens; other._33=-1; CHECK(!v.Locate(other,proj,3840,2160));
        CHECK(v.Locate(lens,proj,3840,2160));
        scope::Crop crop{};
        float d[]={0,0,1};
        CHECK(crop.Set(proj,d,3840,2160));
        CHECK(std::fabs(crop.x-v.centre.x)<.001f && std::fabs(crop.y-v.centre.y)<.001f);
        float a,b,c,e;
        CHECK(crop.Sample(v.centre,v.centre,3,a,b));
        auto p=v.Project(.66f,.42f);
        CHECK(crop.Sample(p,v.centre,3,c,e));
        CHECK(std::fabs((c-a)*960*3-(p.x-v.centre.x))<.001f);
        CHECK(std::fabs((e-b)*540*3-(p.y-v.centre.y))<.001f);
        CHECK(v.Open(proj,3840,2160,1.f));
        CHECK(std::fabs(v.centre.x-crop.x)<.001f && std::fabs(v.centre.y-crop.y)<.001f);
        CHECK(std::fabs((v.Project(1,0).x-v.centre.x)/(1920*-proj._11)-
                        (v.Project(0,1).y-v.centre.y)/(1080*proj._22))<.00001f);
        CHECK(crop.Set(proj,d,3840,2160,-proj._11*scope::kField/3.f,proj._22*scope::kField/3.f));
        CHECK(crop.Sample(v.Project(0,1),v.centre,3,a,b));
        CHECK(crop.Sample(v.Project(1,0),v.centre,3,a,b));
    }
    auto close=lens;
    for(float z:{-10.f,-8.f,-2.f,0.f,1.f,3.f,6.f,7.f}) {
        close._43=z;
        CHECK(scope::NearEye(close)==1.f);
    }
    close._43=9.5f; CHECK(std::fabs(scope::NearEye(close)-.5f)<.0001f);
    for (float z:{12.f,14.f,18.f,20.f,-14.f}) {close._43=z; CHECK(!scope::NearEye(close));}
    // v0.1.26: once engaged, fully open to 15 cm and closed by 20 cm.
    for (float z:{12.f,14.f,15.f}) {close._43=z; CHECK(scope::NearEye(close,true)==1.f);}
    close._43=17.5f; CHECK(std::fabs(scope::NearEye(close,true)-.5f)<.0001f);
    close._43=20.f; CHECK(!scope::NearEye(close,true));
    // v0.1.122: the SMG stays open to 22 cm and closes by 27.
    // v0.1.128: it opens from 18 cm and is full at 13, up to 3.5 cm off centre. Not the sniper.
    for (float z:{-10.f,0.f,7.f,13.f}) {close._43=z; CHECK(scope::NearEye(close,false,scope::Weapon::Smp)==1.f);}
    close._43=15.5f; CHECK(std::fabs(scope::NearEye(close,false,scope::Weapon::Smp)-.5f)<.0001f);
    for (float z:{18.f,20.f,25.f,-14.f}) {close._43=z; CHECK(!scope::NearEye(close,false,scope::Weapon::Smp));}
    { auto side=close; side._43=10.f; side._42=3.4f; CHECK(scope::NearEye(side,false,scope::Weapon::Smp)==1.f);
      side._42=5.f; CHECK(!scope::NearEye(side,false,scope::Weapon::Smp)); }
    for (float z:{-25.f,7.f,15.f,20.f,22.f}) {close._43=z; CHECK(scope::NearEye(close,true,scope::Weapon::Smp)==1.f);}
    close._43=24.5f; CHECK(std::fabs(scope::NearEye(close,true,scope::Weapon::Smp)-.5f)<.0001f);
    close._43=27.f; CHECK(!scope::NearEye(close,true,scope::Weapon::Smp));
    // v0.1.27: engaged, the scope pushed into or past the face stays open.
    for (float z:{-12.f,-14.f,-25.f,-40.f}) {close._43=z; CHECK(scope::NearEye(close,true)==1.f);}
    close._43=-8.f; close._42=4.f; CHECK(scope::NearEye(close,true)==1 && !scope::NearEye(close));
    close._43=4.f; close._42=7; CHECK(!scope::NearEye(close));
    close._42=0; close._33=-1; CHECK(!scope::NearEye(close));
    scope::ZoomGrip grip;
    CHECK(!grip.Update(false,true,true) && !grip.Update(true,true,true)); // wheel already owns it
    CHECK(!grip.Update(true,true,false) && grip.Update(true,true,true));
    CHECK(grip.Update(true,false,false) && grip.Update(false,true,true));
    CHECK(grip.boosted);
    CHECK(!grip.Update(false,true,false) && !grip.Update(false,true,true));
    CHECK(grip.boosted && !grip.Update(true,true,true));
    CHECK(!grip.Update(true,true,false) && grip.Update(true,true,true) && !grip.boosted);
    config.vrScope=false;
    CHECK(sight::HeldScopeWeapon()==scope::Weapon::None);
    gamestate::sniper=false;
    CHECK(sight::HeldScopeWeapon()==scope::Weapon::Smp);
    config.vrScope=true;
    config.smgScope=false;
    CHECK(sight::HeldScopeWeapon()==scope::Weapon::None);
    gamestate::sniper=true;
    CHECK(sight::HeldScopeWeapon()==scope::Weapon::Sniper);
    config.smgScope=true;
    proj._31=proj._32=0;
    std::puts("PASS: asymmetric eyes, alignment fade, 3x sampling, off-eye and invalid pose rejection.");
}

static void CheckSelectorDraw(IDirect3DDevice9* device,D3DFORMAT format)
{
    // The last headset log reported BaseVertexIndex=0, MinVertexIndex=25465.
    // Draw an actual triangle from a private stream using that original index
    // range and confirm D3D9 renders it with the corrected negative base.
    struct Vertex { float x,y,z,w; DWORD color; float padding[7]; };
    static_assert(sizeof(Vertex)==vr::rifle::selector_mesh::stride);
    const Vertex triangle[]={{20,20,.5f,1,0xffffffff,{}},{120,20,.5f,1,0xffffffff,{}},{20,120,.5f,1,0xffffffff,{}}};
    const WORD indices[]={25465,25466,25467};
    IDirect3DStateBlock9* state=nullptr;
    CHECK(SUCCEEDED(device->CreateStateBlock(D3DSBT_ALL,&state)) && SUCCEEDED(state->Capture()));
    IDirect3DVertexBuffer9* vb=nullptr;
    IDirect3DIndexBuffer9* ib=nullptr;
    CHECK(SUCCEEDED(device->CreateVertexBuffer(sizeof triangle,D3DUSAGE_WRITEONLY,0,D3DPOOL_MANAGED,&vb,nullptr)));
    CHECK(SUCCEEDED(device->CreateIndexBuffer(sizeof indices,D3DUSAGE_WRITEONLY,D3DFMT_INDEX16,D3DPOOL_MANAGED,&ib,nullptr)));
    void* data=nullptr;
    CHECK(SUCCEEDED(vb->Lock(0,sizeof triangle,&data,0)));
    std::memcpy(data,triangle,sizeof triangle);
    CHECK(SUCCEEDED(vb->Unlock()));
    CHECK(SUCCEEDED(ib->Lock(0,sizeof indices,&data,0)));
    std::memcpy(data,indices,sizeof indices);
    CHECK(SUCCEEDED(ib->Unlock()));
    CHECK(SUCCEEDED(device->SetStreamSource(0,vb,0,sizeof(Vertex))));
    CHECK(SUCCEEDED(device->SetIndices(ib)));
    CHECK(SUCCEEDED(device->SetFVF(D3DFVF_XYZRHW|D3DFVF_DIFFUSE)));
    device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
    device->SetRenderState(D3DRS_ZENABLE,FALSE);
    device->SetTexture(0,nullptr);
    device->SetTextureStageState(0,D3DTSS_COLOROP,D3DTOP_SELECTARG1);
    device->SetTextureStageState(0,D3DTSS_COLORARG1,D3DTA_DIFFUSE);
    CHECK(SUCCEEDED(device->BeginScene()));
    CHECK(SUCCEEDED(device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff000000,1,0)));
    CHECK(SUCCEEDED(device->DrawIndexedPrimitive(D3DPT_TRIANGLELIST,-25465,25465,3,0,1)));
    CHECK(SUCCEEDED(device->EndScene()));
    IDirect3DSurface9 *src=nullptr,*pixels=nullptr;
    CHECK(SUCCEEDED(device->GetRenderTarget(0,&src)));
    CHECK(SUCCEEDED(device->CreateOffscreenPlainSurface(1024,768,format,D3DPOOL_SYSTEMMEM,&pixels,nullptr)));
    CHECK(SUCCEEDED(device->GetRenderTargetData(src,pixels)));
    D3DLOCKED_RECT r{};
    CHECK(SUCCEEDED(pixels->LockRect(&r,nullptr,D3DLOCK_READONLY)));
    const auto* row=reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(r.pBits)+40*r.Pitch);
    CHECK((row[40]&0xffffff)==0xffffff && (row[140]&0xffffff)==0);
    pixels->UnlockRect();
    pixels->Release(); src->Release();
    CHECK(SUCCEEDED(state->Apply()));
    state->Release(); vb->Release(); ib->Release();
    std::puts("PASS: D3D9 draws the replacement stream with the actual SMG receiver's nonzero index offset.");
}
static void Render()
{
    using namespace stereo;
    auto wnd=CreateWindowW(L"STATIC",L"Scope check",WS_POPUP,0,0,1024,768,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    CHECK(wnd);
    auto api=Direct3DCreate9(D3D_SDK_VERSION);
    CHECK(api);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed=TRUE; pp.SwapEffect=D3DSWAPEFFECT_DISCARD; pp.hDeviceWindow=wnd;
    pp.BackBufferWidth=1024; pp.BackBufferHeight=768; pp.BackBufferFormat=D3DFMT_X8R8G8B8;
    IDirect3DDevice9* device=nullptr;
    auto parameters=pp;
    const HRESULT hardware=api->CreateDevice(0,D3DDEVTYPE_HAL,wnd,D3DCREATE_SOFTWARE_VERTEXPROCESSING,&parameters,&device);
    if (FAILED(hardware)) {
        // Keep every pixel assertion. Use the game's DXVK path when a
        // desktop session has no native D3D9 device (as in mutant_render).
        std::printf("Native D3D9 unavailable (0x%08lx, %u adapters), trying DXVK.\n",
                    hardware,api->GetAdapterCount());
        api->Release();
        wchar_t path[MAX_PATH]{};
        const auto n=GetFullPathNameW(L"..\\Area 51 Game\\AREA-51\\d3d9_dxvk.dll",MAX_PATH,path,nullptr);
        CHECK(n && n<MAX_PATH);
        SetEnvironmentVariableW(L"DXVK_LOG_PATH",L"build");
        const auto dxvk=LoadLibraryW(path);
        CHECK(dxvk);
        const auto make=reinterpret_cast<decltype(&Direct3DCreate9)>(GetProcAddress(dxvk,"Direct3DCreate9"));
        CHECK(make);
        api=make(D3D_SDK_VERSION);
        CHECK(api);
        for (DWORD flags:{D3DCREATE_HARDWARE_VERTEXPROCESSING,D3DCREATE_SOFTWARE_VERTEXPROCESSING}) {
            parameters=pp;
            if (SUCCEEDED(api->CreateDevice(0,D3DDEVTYPE_HAL,wnd,flags,&parameters,&device))) break;
        }
        CHECK(device);
    }
    CheckSelectorDraw(device,pp.BackBufferFormat);
    auto capture=[&] {
        CHECK(SUCCEEDED(device->BeginScene()));
        device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff000000,1,0);
        // The first-person pass may precede the world. Never copy it here.
        if (lens._43<=3 && eye==0) CHECK(sight::HideScopeModel());
        // Different scenes in the two passes expose any unintended stereo
        // disparity or second capture inside the close-up.
        device->Clear(0,nullptr,D3DCLEAR_TARGET,eye ? 0xFF851615 : 0xFF183070,1,0);
        D3DRECT bar{516,360,520,410};
        device->Clear(1,&bar,D3DCLEAR_TARGET,0xFFF88812,1,0);
        CHECK(SUCCEEDED(device->EndScene()));
        sight::CaptureScope(device); // Present, before the remaining VR overlays
        device->Clear(0,nullptr,D3DCLEAR_TARGET,0xFF661433,1,0);
        sight::CaptureScope(device); // already drew the model, never recapture
    };
    capture();
    eye=1; CHECK(!sight::DrawScope(device)); eye=0;
    tracked=false; CHECK(!sight::DrawScope(device)); tracked=true;
    wheel::open=true; CHECK(!sight::DrawScope(device)); wheel::open=false;
    DWORD oldFVF=0,after=0;
    device->SetFVF(D3DFVF_XYZ);
    device->GetFVF(&oldFVF);
    CHECK(!sight::DrawScope(device) && !sight::HideScopeModel());
    device->GetFVF(&after); CHECK(oldFVF==after);
    IDirect3DSurface9 *src=nullptr,*pixels=nullptr;
    CHECK(SUCCEEDED(device->GetRenderTarget(0,&src)));
    CHECK(SUCCEEDED(device->CreateOffscreenPlainSurface(1024,768,pp.BackBufferFormat,D3DPOOL_SYSTEMMEM,&pixels,nullptr)));
    CHECK(SUCCEEDED(device->GetRenderTargetData(src,pixels)));
    D3DLOCKED_RECT r{};
    CHECK(SUCCEEDED(pixels->LockRect(&r,nullptr,D3DLOCK_READONLY)));
    auto pixel=[&](int x,int y){return reinterpret_cast<DWORD*>(static_cast<BYTE*>(r.pBits)+r.Pitch*y)[x]&0xffffff;};
    CHECK(pixel(530,394)==0x661433 && pixel(518,394)==0x661433);
    CHECK(pixel(575,384)==0x661433);
    int green=0;
    for(int j=340;j<428;++j) for(int i=462;i<562;++i) if ((pixel(i,j)&0xff00)>0xb000) ++green;
    CHECK(green==0);
    pixels->UnlockRect();
    ++frame; eye=1; CHECK(!sight::DrawScope(device));
    ++frame;
    alignedEye=1; lens._43=2;
    std::vector<DWORD> firstEye(1024*768);
    const auto closeFrame=[&](int e,bool boosted) {
        eye=e;
        if (!eye) ++xr::display;
        capture();
        CHECK(sight::DrawScope(device));
        CHECK(SUCCEEDED(device->GetRenderTargetData(src,pixels)));
        CHECK(SUCCEEDED(pixels->LockRect(&r,nullptr,D3DLOCK_READONLY)));
        CHECK(pixel(4,4)==0 && pixel(1020,764)==0 && pixel(900,384)==0);
        CHECK(pixel(512,384)==0x183070 && pixel(640,394)==0x183070);
        CHECK(pixel(boosted ? 548 : 530,394)==0xf88812);
        CHECK(pixel(boosted ? 530 : 548,394)==0x183070);
        CHECK((pixel(815,390)&255)>0 && (pixel(815,390)&255)<0x70);
        int marks=0;
        for(int y=185;y<580;++y) for(int x=300;x<720;++x)
            if ((pixel(x,y)&0xff00)>0xb000) ++marks;
        CHECK(config.gunCrosshair ? marks>600 : marks==0);
        if (config.gunCrosshair) {
            // Bright T ends, two dim graduated side scales and an open centre.
            for (int y:{319,449}) CHECK((pixel(512,y)&0xff00)>0xd000);
            for (int x:{438,586}) CHECK((pixel(x,384)&0xff00)>0xd000);
            for (int x:{420,604}) {
                CHECK((pixel(x,366)&0xff00)>0x4000 && (pixel(x,366)&0xff00)<0xb000);
                CHECK(pixel(x,370)==0x183070);
            }
        }
        for (int y=0;y<768;++y) for (int x=0;x<1024;++x) {
            if (!eye) firstEye[y*1024+x]=pixel(x,y);
            else CHECK(firstEye[y*1024+x]==pixel(x,y));
        }
        pixels->UnlockRect();
    };
    CHECK(!sight::ConsumeScopeGrip(true,true,false));
    closeFrame(0,false); // right eye at the lens also activates the left view
    ++frame; CHECK(sight::ConsumeScopeGrip(true,true,true));
    CHECK(request==6 && gamestate::zoomIn==1 && gamestate::zoomOut==0);
    closeFrame(1,false); // squeeze between eyes must not split magnification
    ++frame; CHECK(sight::ConsumeScopeGrip(true,false,false));
    closeFrame(0,true);
    ++frame; CHECK(!sight::ConsumeScopeGrip(true,true,false));
    closeFrame(1,true);
    ++frame; config.gunCrosshair=false; alignedEye=0; lens._43=0;
    CHECK(!sight::ConsumeScopeGrip(true,true,false) && request==6);
    closeFrame(0,true);
    ++frame; lens._43=-8.f; closeFrame(1,true);
    ++frame; CHECK(sight::ConsumeScopeGrip(true,true,true) && request==3);
    CHECK(gamestate::zoomIn==1 && gamestate::zoomOut==1);
    closeFrame(0,false);
    ++frame; CHECK(sight::ConsumeScopeGrip(true,true,true) && gamestate::zoomOut==1);
    closeFrame(1,false);
    CHECK(!sight::ConsumeScopeGrip(true,true,false));
    // A different optical centre and a narrower projection must move the
    // image and reticle together, sampling the same part of the first crop.
    ++frame; config.gunCrosshair=true; closeFrame(0,false);
    ++frame; eye=1; const auto original=proj;
    proj._31=.125f; proj._11*=.5f;
    capture(); CHECK(sight::DrawScope(device));
    CHECK(SUCCEEDED(device->GetRenderTargetData(src,pixels)));
    CHECK(SUCCEEDED(pixels->LockRect(&r,nullptr,D3DLOCK_READONLY)));
    CHECK(pixel(576,384)==0x183070 && pixel(585,394)==0xf88812 && pixel(594,394)==0x183070);
    pixels->UnlockRect();
    proj=original;
    ++frame; closeFrame(0,false);
    ++frame; eye=1; ++xr::display; // a new XR frame cannot reuse the previous crop
    CHECK(!sight::DrawScope(device));
    capture(); CHECK(!sight::DrawScope(device));
    // Simulate a narrow world pass with distinct details far beyond the
    // old crop. The outer strip must remain resolved at BOTH zoom stops.
    auto* texture=sight::g_scope.texture;
    for(float z:{3.f,6.f}) {
        ++frame; eye=0; ++xr::display; detail=z;
        sight::g_scope.grip.boosted=(z==6);
        device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff183070,1,0);
        D3DRECT strip{762,426,770,476};
        device->Clear(1,&strip,D3DCLEAR_TARGET,0xfff88812,1,0);
        sight::CaptureScope(device);
        CHECK(sight::g_scope.texture==texture && sight::g_scope.detail);
        D3DSURFACE_DESC info{};
        CHECK(SUCCEEDED(texture->GetLevelDesc(0,&info)) && info.Width==1024 && info.Height==768);
        for (int i=0;i<2;++i) {
            if (i) {++frame; eye=1; detail=0; capture();}
            CHECK(sight::DrawScope(device));
            CHECK(SUCCEEDED(device->GetRenderTargetData(src,pixels)));
            CHECK(SUCCEEDED(pixels->LockRect(&r,nullptr,D3DLOCK_READONLY)));
            CHECK(pixel(678,435)==0xf88812 && pixel(672,435)==0x183070 && pixel(685,435)==0x183070);
            pixels->UnlockRect();
        }
    }
    sight::g_scope.grip.boosted=false;
    std::puts("PASS: full-resolution image at both stops, shared eye detail, toggled grip and one cue per press.");
    // A fresh approach (not engaged for 10+ frames, v0.1.26) fades in at 9.5 cm.
    frame+=12; config.gunCrosshair=true; lens._43=9.5f; eye=0; capture();
    CHECK(sight::DrawScope(device));
    CHECK(SUCCEEDED(device->GetRenderTargetData(src,pixels)));
    CHECK(SUCCEEDED(pixels->LockRect(&r,nullptr,D3DLOCK_READONLY)));
    CHECK(pixel(4,4)>0 && pixel(4,4)<0x661433);
    pixels->UnlockRect();
    ++frame; eye=1; capture(); CHECK(sight::DrawScope(device));
    ++frame; eye=0; lens._43=60; capture(); CHECK(!sight::DrawScope(device));
    ++frame; CHECK(!sight::ConsumeScopeGrip(true,true,true));
    CHECK(!sight::ConsumeScopeGrip(true,true,false));
    // No SMP HUD draw yet. Verify the actual sniper fallback has white
    // diamond brackets and a centre dot rather than a generic plus.
    device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff000000,1,0);
    sight::DrawCrosshair(device);
    CHECK(SUCCEEDED(device->GetRenderTargetData(src,pixels)));
    CHECK(SUCCEEDED(pixels->LockRect(&r,nullptr,D3DLOCK_READONLY)));
    CHECK(pixel(512,384)>0xd0d0d0);
    int edges=0;
    for(int y=376;y<=392;++y) for(int x=503;x<=521;++x)
        if (std::abs(x-512)+std::abs(y-384)>=5 && pixel(x,y)>0xd0d0d0) ++edges;
    CHECK(edges>=8);
    pixels->UnlockRect();
    // A direct sniper save, an SMP draw and a switch back to sniper.
    // Use real alpha art and compare the resulting reticles pixel for pixel.
    focus::haveArt=true;
    sight::OnDeviceReset();
    config.reticleSizeDeg=4.f;
    for (int pass=0;pass<3;++pass) {
        ++frame;
        gamestate::sniper=pass!=1;
        if (pass==1) {
            CHECK(sight::g_smpArt.size()==1 && sight::g_smpArt[0].vertices.size()==16);
            sight::g_buildFrame=frame;
            sight::g_building=sight::g_smpArt;
            sight::g_building[0].texture->AddRef();
            for (auto& v:sight::g_building[0].vertices) v.color=0xffff0000;
        }
        device->Clear(0,nullptr,D3DCLEAR_TARGET,0xff000000,1,0);
        sight::DrawCrosshair(device);
        if (pass) CHECK(!sight::g_rifleFrame.empty());
        CHECK(SUCCEEDED(device->GetRenderTargetData(src,pixels)));
        CHECK(SUCCEEDED(pixels->LockRect(&r,nullptr,D3DLOCK_READONLY)));
        int white=0;
        for(int y=352;y<416;y++) for(int x=480;x<544;x++) {
            const auto c=pixel(x,y);
            CHECK((c&255)==(c>>16) && (c&255)==((c>>8)&255));
            if (c && std::abs(x-512)+std::abs(y-384)>4) ++white;
            if (!pass) firstEye[1024*y+x]=c;
            else CHECK(firstEye[1024*y+x]==c);
        }
        CHECK(white>=8);
        pixels->UnlockRect();
    }
    std::puts("PASS: original SMP bitmap, identical white pixels before and after switching, no red tint.");
    std::puts("PASS: either-eye entry, soft black vignette, identical mono pixels at 3x/6x, asymmetric FOV, release, side scales, hidden marks and unscoped diamond.");
    gamestate::sniper=false;
    const int inBefore=gamestate::zoomIn, outBefore=gamestate::zoomOut;
    CHECK(!gamestate::smgZoom);
    eye=0; ++frame; ++xr::display;
    lens._43=80.f;
    CHECK(!sight::ConsumeScopeGrip(true,true,true)); // out of range: the wheel owns this squeeze
    lens._43=15.5f;
    CHECK(!sight::ConsumeScopeGrip(true,true,true));
    CHECK(!sight::ConsumeScopeGrip(true,true,false));
    capture();
    CHECK(sight::DrawScope(device) && sight::g_scope.capturedZoom==1.5f);
    CHECK(!gamestate::smgZoom && gamestate::zoomIn==inBefore && gamestate::zoomOut==outBefore);
    CHECK(std::fabs(sight::g_scope.mono.alpha-.5f)<.001f);
    ++frame; eye=1; capture();
    CHECK(sight::DrawScope(device) && sight::g_scope.capturedZoom==1.5f);
    ++frame; eye=0; ++xr::display;
    lens._43=3.f;
    CHECK(sight::ConsumeScopeGrip(true,true,true));
    CHECK(gamestate::smgZoom==1 && gamestate::zoomIn==inBefore && gamestate::zoomOut==outBefore);
    CHECK(sight::HideScopeModel());
    capture();
    CHECK(sight::DrawScope(device) && sight::g_scope.capturedZoom==3.f);
    CHECK(SUCCEEDED(device->GetRenderTargetData(src,pixels)));
    CHECK(SUCCEEDED(pixels->LockRect(&r,nullptr,D3DLOCK_READONLY)));
    auto reticlePixel=[&](float x,float y) {
        const auto p=sight::g_scope.mono.Project(x,y);
        return pixel(int(p.x),int(p.y));
    };
    const unsigned arrows[]={reticlePixel(-.08f,0),reticlePixel(.08f,0),
                             reticlePixel(0,-.08f),reticlePixel(0,.08f)};
    for (unsigned c:arrows)
        CHECK(c==0xffffff);
    CHECK(reticlePixel(0,0)==0x183070);
    CHECK(reticlePixel(-.052f,0)==0xffffff && reticlePixel(-.034f,0)==0x183070);
    CHECK(reticlePixel(-.067f,.008f)==0xffffff && reticlePixel(-.067f,.024f)==0x183070);
    for (float side:{-1.f,1.f}) {
        CHECK(reticlePixel(.095f*side,0)==0x183070 && reticlePixel(.12f*side,0)==0xffffff);
        CHECK(reticlePixel(0,.095f*side)==0x183070 && reticlePixel(0,.12f*side)==0xffffff);
        CHECK(reticlePixel(.21f*side,0)==0xffffff && reticlePixel(.247f*side,0)==0x183070);
        CHECK(reticlePixel(0,.21f*side)==0xffffff && reticlePixel(0,.247f*side)==0x183070);
    }
    for (float side:{-.44f,.44f}) {
        CHECK(reticlePixel(side,.15f)==0x183070);
        CHECK(reticlePixel(.15f,side)==0x183070);
    }
    CHECK(pixel(4,4)==0);
    pixels->UnlockRect();
    ++frame; eye=1;
    CHECK(sight::ConsumeScopeGrip(true,false,false)); // a missed poll keeps the squeeze
    capture();
    CHECK(sight::DrawScope(device) && sight::g_scope.capturedZoom==3.f);
    ++frame; eye=0; ++xr::display;
    CHECK(sight::ConsumeScopeGrip(true,true,true) && request==3.f);
    CHECK(!sight::ConsumeScopeGrip(true,true,false));
    CHECK(request==1.5f && gamestate::smgZoom==1 && gamestate::zoomIn==inBefore && gamestate::zoomOut==outBefore);
    CHECK(sight::HideScopeModel());
    capture();
    CHECK(sight::DrawScope(device) && sight::g_scope.capturedZoom==1.5f);
    ++frame; eye=1; capture();
    CHECK(sight::DrawScope(device) && sight::g_scope.capturedZoom==1.5f);
    ++frame; eye=0; ++xr::display;
    lens._43=60.f;
    capture();
    CHECK(!sight::DrawScope(device));
    std::puts("PASS: four white vector triangles with a tiny gap before each stem. The SMG zooms in with one cue and returns to 1.5x quietly.");
    pixels->Release();src->Release();
    lens._43=60.f;
    ++frame; gamestate::sniper=true; config.sniperScopeZoom=1; capture(); CHECK(!sight::DrawScope(device));
    sight::OnDeviceReset();
    CHECK(!sight::DrawScope(device));
    device->Release();api->Release();DestroyWindow(wnd);
    std::puts("PASS: D3D9 image, magnified detail, green reticle, unchanged surroundings, state restore, frame and reset guards.");
}

int main(int argc,char**)
{
    Assets(); Projection();
    if (argc>1) Render();
}
