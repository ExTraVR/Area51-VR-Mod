#include "hall_monitor.hpp"
#include "monitor_view.hpp"
#include "log.hpp"
#include "hall_monitor_shader.hpp"
#include <DirectXMath.h>
#include <wrl/client.h>
#include <array>

namespace vr::hall_monitor {
namespace {
using Microsoft::WRL::ComPtr;
using namespace DirectX;
struct Panel {
    D3DMATRIX world{};
    XMFLOAT4 clip[4]{};
    D3DVIEWPORT9 viewport{};
    int layer=0;
};
std::array<Panel,24> leftPanels;
size_t panelCount=0;
unsigned long long leftFrame=0, copiedFrame=0;
ComPtr<IDirect3DTexture9> leftImage;
ComPtr<IDirect3DStateBlock9> state;
ComPtr<IDirect3DPixelShader9> shader;
D3DSURFACE_DESC dimensions{};
bool applied=false, warned=false;

bool GetPanel(IDirect3DDevice9* device, int layer, Panel& panel)
{
    if (FAILED(device->GetTransform(D3DTS_WORLD,&panel.world)) ||
        FAILED(device->GetViewport(&panel.viewport))) return false;
    const auto load=[](const D3DMATRIX& m) {
        XMFLOAT4X4 f;
        std::memcpy(&f,&m,sizeof f);
        return XMLoadFloat4x4(&f);
    };
    XMMATRIX camera;
    ComPtr<IDirect3DVertexShader9> vs;
    if (FAILED(device->GetVertexShader(vs.GetAddressOf()))) return false;
    if (vs)
    {
        // Retail rigid mesh shader receives local-to-clip at c92.
        D3DMATRIX clip;
        if (FAILED(device->GetVertexShaderConstantF(92,&clip.m[0][0],4))) return false;
        camera=load(clip);
    }
    else
    {
        D3DMATRIX view,proj;
        if (FAILED(device->GetTransform(D3DTS_VIEW,&view)) ||
            FAILED(device->GetTransform(D3DTS_PROJECTION,&proj))) return false;
        camera=load(panel.world)*load(view)*load(proj);
    }
    panel.layer=layer;
    const auto bounds=monitor::hallBounds[layer-monitor::kHallLayer];
    const float xs[]{bounds.left,bounds.left+400.f,bounds.left,bounds.left+400.f};
    const float ys[]{bounds.bottom+400.f,bounds.bottom+400.f,bounds.bottom,bounds.bottom};
    for (int i=0;i<4;++i)
    {
        XMStoreFloat4(&panel.clip[i],XMVector4Transform(XMVectorSet(xs[i],ys[i],0.f,1.f),camera));
        const auto& c=panel.clip[i];
        if (!(c.w>.001f && c.z>=0.f && c.z<=c.w && std::isfinite(c.x) && std::isfinite(c.y))) return false;
    }
    return true;
}

float ScreenX(const XMFLOAT4& c,const D3DVIEWPORT9& v)
{
    return v.X+v.Width*(.5f+.5f*c.x/c.w);
}
float ScreenY(const XMFLOAT4& c,const D3DVIEWPORT9& v)
{
    return v.Y+v.Height*(.5f-.5f*c.y/c.w);
}
}

void Draw(IDirect3DDevice9* device,int layer,int eye,unsigned long long frame)
{
    Panel now;
    if (!GetPanel(device,layer,now)) return;
    if (eye==0)
    {
        if (leftFrame!=frame)
        {
            panelCount=0;
            leftFrame=frame;
        }
        if (panelCount<leftPanels.size()) leftPanels[panelCount++]=now;
        return;
    }
    if (!leftImage || copiedFrame+1!=frame || leftFrame!=copiedFrame) return;
    const Panel* left=nullptr;
    for (size_t i=0;i<panelCount;++i)
        if (leftPanels[i].layer==layer && std::memcmp(&leftPanels[i].world,&now.world,sizeof now.world)==0)
        {
            left=&leftPanels[i];
            break;
        }
    if (!left) return;

    // Perspective-correct mapping from the left scene onto the physical
    // monitor plane in the right scene. Depth testing preserves foreground
    // objects. Skip incomplete source images at the edges of the eye.
    struct Vertex { float x,y,z,rhw,u,v,q; };
    Vertex quad[4];
    for (int i=0;i<4;++i)
    {
        const auto& l=left->clip[i];
        const auto& r=now.clip[i];
        const float u=(ScreenX(l,left->viewport)+.5f)/dimensions.Width;
        const float v=(ScreenY(l,left->viewport)+.5f)/dimensions.Height;
        if (!(u>0 && u<1 && v>0 && v<1)) return;
        quad[i]={ScreenX(r,now.viewport),ScreenY(r,now.viewport),
                 now.viewport.MinZ+(now.viewport.MaxZ-now.viewport.MinZ)*r.z/r.w,
                 1.f/r.w,u*l.w,v*l.w,l.w};
    }
    if ((!shader && FAILED(device->CreatePixelShader(kHallMonitorShader,shader.GetAddressOf()))) ||
        (!state && FAILED(device->CreateStateBlock(D3DSBT_ALL,state.GetAddressOf()))) ||
        FAILED(state->Capture())) return;
    device->SetVertexShader(nullptr);
    device->SetPixelShader(shader.Get());
    device->SetFVF(D3DFVF_XYZRHW|D3DFVF_TEX1|D3DFVF_TEXCOORDSIZE3(0));
    device->SetTexture(0,leftImage.Get());
    device->SetTextureStageState(0,D3DTSS_TEXCOORDINDEX,0);
    device->SetTextureStageState(0,D3DTSS_TEXTURETRANSFORMFLAGS,D3DTTFF_DISABLE);
    device->SetSamplerState(0,D3DSAMP_ADDRESSU,D3DTADDRESS_CLAMP);
    device->SetSamplerState(0,D3DSAMP_ADDRESSV,D3DTADDRESS_CLAMP);
    device->SetSamplerState(0,D3DSAMP_MINFILTER,D3DTEXF_LINEAR);
    device->SetSamplerState(0,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR);
    device->SetSamplerState(0,D3DSAMP_MIPFILTER,D3DTEXF_NONE);
    device->SetSamplerState(0,D3DSAMP_SRGBTEXTURE,FALSE);
    device->SetRenderState(D3DRS_SRGBWRITEENABLE,FALSE);
    device->SetRenderState(D3DRS_ZENABLE,TRUE);
    device->SetRenderState(D3DRS_ZWRITEENABLE,FALSE);
    device->SetRenderState(D3DRS_ZFUNC,D3DCMP_LESSEQUAL);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE,FALSE);
    device->SetRenderState(D3DRS_ALPHATESTENABLE,FALSE);
    device->SetRenderState(D3DRS_FOGENABLE,FALSE);
    device->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE);
    device->SetRenderState(D3DRS_COLORWRITEENABLE,D3DCOLORWRITEENABLE_RED |
                           D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
    const HRESULT hr=device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,quad,sizeof(Vertex));
    state->Apply();
    if (SUCCEEDED(hr) && !applied)
    {
        applied=true;
        VR_LOG_INFO("Stereo: hallway monitor picture shared between eyes on its physical screen plane.");
    }
}

void AfterFrame(IDirect3DDevice9* device,int eye,unsigned long long frame)
{
    if (eye || leftFrame!=frame || !panelCount) return;
    ComPtr<IDirect3DSurface9> back,copy;
    D3DSURFACE_DESC desc{};
    if (FAILED(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,back.GetAddressOf())) ||
        FAILED(back->GetDesc(&desc))) return;
    if (!leftImage || dimensions.Width!=desc.Width || dimensions.Height!=desc.Height || dimensions.Format!=desc.Format)
    {
        leftImage.Reset();
        if (FAILED(device->CreateTexture(desc.Width,desc.Height,1,D3DUSAGE_RENDERTARGET,desc.Format,
                                         D3DPOOL_DEFAULT,leftImage.GetAddressOf(),nullptr))) return;
        dimensions=desc;
    }
    if (SUCCEEDED(leftImage->GetSurfaceLevel(0,copy.GetAddressOf())) &&
        SUCCEEDED(device->StretchRect(back.Get(),nullptr,copy.Get(),nullptr,D3DTEXF_NONE)))
        copiedFrame=frame;
    else if (!warned)
    {
        warned=true;
        VR_LOG_WARN("Stereo: could not copy the hallway monitor source frame.");
    }
}

void Reset()
{
    leftImage.Reset();
    state.Reset();
    shader.Reset();
    leftFrame=copiedFrame=panelCount=0;
}
}
