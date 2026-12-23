#include "mutant_vision.hpp"
#include "mutant_vision_shader.hpp"
#include "log.hpp"
#include <wrl/client.h>

namespace vr::mutant_vision {
namespace {
using Microsoft::WRL::ComPtr;
using Texture = ComPtr<IDirect3DTexture9>;
using Shader = ComPtr<IDirect3DPixelShader9>;
using Surface = ComPtr<IDirect3DSurface9>;
Texture scene, reduced, blurred, mask;
Shader composite, reduce, streaks, silhouette;
ComPtr<IDirect3DStateBlock9> state;
D3DSURFACE_DESC desc{};
IDirect3DDevice9* owner = nullptr;
unsigned long long maskedFrame=~0ull;
unsigned long long failedFrame=~0ull;
unsigned maskedDraws=0;
UINT width=0,height=0;
long long dashStart=0;

bool Prepare(IDirect3DDevice9* d, Surface& target,bool present)
{
    Surface back;
    D3DSURFACE_DESC current{};
    if (FAILED(d->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,back.GetAddressOf())) ||
        FAILED(d->GetRenderTarget(0,target.GetAddressOf())) ||
        FAILED(back->GetDesc(&current)) || !current.Width || !current.Height)
        return false;
    // During the rig pass the engine can still have a scene surface bound.
    // Only accept a matching eye-sized target, and restore that exact surface.
    if (target.Get()!=back.Get()) {
        D3DSURFACE_DESC bound{};
        if (present || FAILED(target->GetDesc(&bound)) ||
            bound.Width!=current.Width || bound.Height!=current.Height) return false;
    }
    if (owner==d && current.Width==desc.Width && current.Height==desc.Height &&
        current.Format==desc.Format) return true;
    Reset();
    desc=current;
    width=(desc.Width+3)/4;
    height=(desc.Height+3)/4;
    auto makeReduced=[&](Texture& t) {
        return SUCCEEDED(d->CreateTexture(width,height,1,D3DUSAGE_RENDERTARGET,D3DFMT_A8R8G8B8,
                                          D3DPOOL_DEFAULT,t.GetAddressOf(),nullptr));
    };
    if (FAILED(d->CreateTexture(desc.Width,desc.Height,1,D3DUSAGE_RENDERTARGET,desc.Format,
                                D3DPOOL_DEFAULT,scene.GetAddressOf(),nullptr)) ||
        FAILED(d->CreateTexture(desc.Width,desc.Height,1,D3DUSAGE_RENDERTARGET,D3DFMT_A8R8G8B8,
                                D3DPOOL_DEFAULT,mask.GetAddressOf(),nullptr)) ||
        !makeReduced(reduced) || !makeReduced(blurred) ||
        FAILED(d->CreatePixelShader(kVision_main,composite.GetAddressOf())) ||
        FAILED(d->CreatePixelShader(kVision_reduce,reduce.GetAddressOf())) ||
        FAILED(d->CreatePixelShader(kVision_streaks,streaks.GetAddressOf())) ||
        FAILED(d->CreatePixelShader(kVision_silhouette,silhouette.GetAddressOf())) ||
        FAILED(d->CreateStateBlock(D3DSBT_ALL,state.GetAddressOf())))
    {
        Reset();
        return false;
    }
    owner=d;
    return true;
}

// State blocks omit render targets and depth surfaces. Use the original
// SetRenderTarget so our scratch passes cannot change the PIP/HUD classifier.
struct Pass
{
    IDirect3DDevice9* d;
    SetTarget set;
    Surface back, depth;
    D3DVIEWPORT9 viewport{};
    bool captured=false, began=false;
    Pass(IDirect3DDevice9* device,SetTarget setter):d(device),set(setter) {}
    bool Begin(bool present)
    {
        if (!set || !Prepare(d,back,present) || FAILED(d->GetViewport(&viewport))) return false;
        if (present)
        {
            Surface copy;
            if (FAILED(scene->GetSurfaceLevel(0,copy.GetAddressOf())) ||
                FAILED(d->StretchRect(back.Get(),nullptr,copy.Get(),nullptr,D3DTEXF_NONE)) ||
                FAILED(d->BeginScene())) return false;
            began=true;
        }
        const HRESULT z=d->GetDepthStencilSurface(depth.GetAddressOf());
        if ((FAILED(z) && z!=D3DERR_NOTFOUND) || FAILED(state->Capture())) return false;
        captured=true;
        if (depth && FAILED(d->SetDepthStencilSurface(nullptr))) return false;
        for (auto r : {D3DRS_SRGBWRITEENABLE,D3DRS_ZENABLE,D3DRS_ZWRITEENABLE,D3DRS_STENCILENABLE,
                       D3DRS_ALPHABLENDENABLE,D3DRS_ALPHATESTENABLE,D3DRS_SCISSORTESTENABLE,
                       D3DRS_FOGENABLE,D3DRS_SEPARATEALPHABLENDENABLE,D3DRS_CLIPPLANEENABLE})
            d->SetRenderState(r,FALSE);
        d->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
        d->SetRenderState(D3DRS_FILLMODE,D3DFILL_SOLID);
        d->SetRenderState(D3DRS_COLORWRITEENABLE,15);
        return true;
    }
    bool Target(Texture& t)
    {
        Surface s;
        return SUCCEEDED(t->GetSurfaceLevel(0,s.GetAddressOf())) && SUCCEEDED(set(d,0,s.Get()));
    }
    ~Pass()
    {
        if (captured)
        {
            set(d,0,back.Get());
            if (depth) d->SetDepthStencilSurface(depth.Get());
            state->Apply();
            d->SetViewport(&viewport);
        }
        if (began) d->EndScene();
    }
};

bool Quad(IDirect3DDevice9* d,Shader& shader,UINT widthPx,UINT heightPx)
{
    const float w=float(widthPx),h=float(heightPx);
    struct Vertex { float x,y,z,rhw,u,v; };
    const Vertex quad[] = {
        {-.5f,-.5f,0,1,0,0}, {w-.5f,-.5f,0,1,1,0},
        {-.5f,h-.5f,0,1,0,1}, {w-.5f,h-.5f,0,1,1,1}
    };
    return SUCCEEDED(d->SetPixelShader(shader.Get())) &&
           SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,quad,sizeof(Vertex)));
}

bool Draw(IDirect3DDevice9* d,SetTarget set,unsigned long long frame,int strength,long long time,const float centre[2],const float* span)
{
    Pass pass(d,set);
    if (!pass.Begin(true)) return false;
    // Wait for the next complete eye pair even if input arrived between eyes.
    const long long elapsed=dashStart ? time-dashStart : 0;
    const float phase=elapsed>0 && elapsed<155000000 ? elapsed/155000000.f : 0.f;
    const float params[]={Strength(strength),Pulse(time),centre[0],centre[1],
                          1.f/desc.Width,1.f/desc.Height,maskedFrame==frame ? 1.f : 0.f,phase,
                          span ? span[0] : 2.f,span ? span[1] : 2.f,0.f,0.f};
    d->SetVertexShader(nullptr);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    d->SetPixelShaderConstantF(0,params,3);
    for (DWORD i=0;i<3;++i)
    {
        d->SetSamplerState(i,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);
        d->SetSamplerState(i,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
        d->SetSamplerState(i,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);
        d->SetSamplerState(i,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
        d->SetSamplerState(i,D3DSAMP_MIPFILTER,D3DTEXF_NONE);
        d->SetSamplerState(i,D3DSAMP_SRGBTEXTURE,FALSE);
    }
    d->SetTexture(0,scene.Get());
    d->SetTexture(2,mask.Get());
    if (!pass.Target(reduced) || !Quad(d,reduce,width,height) || !pass.Target(blurred)) return false;
    d->SetTexture(1,reduced.Get());
    if (!Quad(d,streaks,width,height) || FAILED(set(d,0,pass.back.Get()))) return false;
    d->SetTexture(1,blurred.Get());
    // The composite is 1:1 with the eye, with no interpolation across a cuff.
    d->SetSamplerState(2,D3DSAMP_MINFILTER,D3DTEXF_POINT);
    d->SetSamplerState(2,D3DSAMP_MAGFILTER,D3DTEXF_POINT);
    d->SetRenderState(D3DRS_COLORWRITEENABLE,7);
    return Quad(d,composite,desc.Width,desc.Height);
}
}

void Mask(IDirect3DDevice9* d,SetTarget set,DrawMesh draw,unsigned long long frame,
          D3DPRIMITIVETYPE type,INT base,UINT first,UINT count,UINT start,UINT triangles)
{
    Pass pass(d,set);
    auto fail=[&](const char* stage) {
        static bool warned=false;
        failedFrame=frame;
        if (!warned) VR_LOG_WARN("Mutant vision: claw mask failed during %s (%u vertices, %u triangles). Keeping native overlay.",stage,count,triangles);
        warned=true;
    };
    if (!draw || !pass.Begin(false)) return fail("capture");
    if (!pass.Target(mask)) return fail("target");
    if (frame!=maskedFrame) {
        maskedDraws=0;
        if (FAILED(d->Clear(0,nullptr,D3DCLEAR_TARGET,0,1.f,0))) return fail("clear");
    }
    if (FAILED(d->SetViewport(&pass.viewport)) || FAILED(d->SetPixelShader(silhouette.Get())))
        return fail("viewport/shader");
    if (FAILED(draw(d,type,base,first,count,start,triangles))) return fail("mesh replay");
    maskedFrame=frame;
    ++maskedDraws;
}

void NoteDash(long long displayTimeNs) { dashStart=displayTimeNs; }

void Apply(IDirect3DDevice9* d,SetTarget set,unsigned long long frame,int strength,long long time,const float centre[2],const float* span)
{
    if (!strength || frame==failedFrame) return;
    static bool logged[2]={}, warned=false;
    if (Draw(d,set,frame,strength,time,centre,span))
    {
        const bool protectedHands=maskedFrame==frame;
        if (!logged[protectedHands])
            VR_LOG_INFO("Mutant vision: radial bloom %ux%u, eye axis %.3f %.3f, full-size mask %ux%u, %u claw draws.",
                        width,height,centre[0],centre[1],desc.Width,desc.Height,protectedHands ? maskedDraws : 0u);
        logged[protectedHands]=true;
    }
    else if (!warned)
    {
        VR_LOG_WARN("Mutant vision: scene post-process unavailable. Using the game's native overlay.");
        warned=true;
    }
}

void Reset()
{
    dashStart=0;
    state.Reset();
    composite.Reset(); reduce.Reset(); streaks.Reset(); silhouette.Reset();
    scene.Reset(); reduced.Reset(); blurred.Reset(); mask.Reset();
    desc={};
    owner=nullptr;
    failedFrame=maskedFrame=~0ull;
    maskedDraws=0;
}
}
