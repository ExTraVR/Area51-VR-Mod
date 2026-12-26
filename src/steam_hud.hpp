#pragma once
#include "log.hpp"
#include <d3d11.h>
#include <wrl/client.h>

namespace vr::steam_hud {
using Microsoft::WRL::ComPtr;
#include "steam_hud_shader.hpp"

// The OpenXR device belongs to the mod, separate from the game's D3D9
// device. Never bind the desktop mirror or keep a reference to an XR image.
struct Panel {
    struct Strip { float clip[4][4]; float top, padding[3]; };
    ComPtr<ID3D11Texture2D> image, sample;
    ComPtr<ID3D11ShaderResourceView> view;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11Buffer> positions;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11SamplerState> sampler;
    int width=0, height=0;
    unsigned draws=0, sampled=0, left=0, right=0;
    bool pending=false, direct=false, disabled=false;

    bool Prepare(ID3D11Device* device, int w, int h, DXGI_FORMAT format) {
        if (!device || disabled || w<1 || h<2) return false;
        if (view && width==w && height==h) return true;
        *this=Panel{};
        D3D11_TEXTURE2D_DESC d{};
        d.Width=w; d.Height=h; d.ArraySize=d.MipLevels=d.SampleDesc.Count=1;
        d.Format=format;
        d.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_BUFFER_DESC b{};
        b.ByteWidth=sizeof(Strip);
        b.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        D3D11_BLEND_DESC alpha{};
        auto& rt=alpha.RenderTarget[0];
        rt.BlendEnable=TRUE;
        rt.SrcBlend=rt.SrcBlendAlpha=D3D11_BLEND_ONE;
        rt.DestBlend=rt.DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;
        rt.BlendOp=rt.BlendOpAlpha=D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
        D3D11_SAMPLER_DESC linear{};
        linear.Filter=D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        linear.AddressU=linear.AddressV=linear.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;
        linear.ComparisonFunc=D3D11_COMPARISON_NEVER;
        linear.MaxAnisotropy=1;
        if (FAILED(device->CreateTexture2D(&d,nullptr,&image)) ||
            FAILED(device->CreateVertexShader(vertexCode,sizeof vertexCode,nullptr,&vs)) ||
            FAILED(device->CreatePixelShader(pixelCode,sizeof pixelCode,nullptr,&ps)) ||
            FAILED(device->CreateBuffer(&b,nullptr,&positions)) ||
            FAILED(device->CreateSamplerState(&linear,&sampler)) ||
            FAILED(device->CreateBlendState(&alpha,&blend)) ||
            FAILED(device->CreateShaderResourceView(image.Get(),nullptr,&view))) return false;
        width=w; height=h;
        return true;
    }

    // A nonblocking check of the two halves of the bottom row, once after
    // startup and periodically thereafter. No images are written to disk.
    void CheckPixels(ID3D11Device* device, ID3D11DeviceContext* ctx) {
        if (pending) {
            D3D11_MAPPED_SUBRESOURCE pixels{};
            if (FAILED(ctx->Map(sample.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&pixels))) return;
            left=right=0;
            for (int y=0;y<height/2;y+=8) {
                const auto* row=static_cast<const BYTE*>(pixels.pData)+y*pixels.RowPitch;
                for (int x=0;x<width;x+=8) {
                    const BYTE* px=row+4*x;
                    if (px[3]>8 && (px[0]>8 || px[1]>8 || px[2]>8)) ++(x<width/2 ? left : right);
                }
            }
            ctx->Unmap(sample.Get(),0);
            pending=false;
            sampled=draws;
            VR_LOG_INFO("SteamVR HUD: bottom panel sampled at pair %u, %u coloured pixels on the left, %u on the right.",sampled,left,right);
        }
        if (draws%600!=45) return;
        if (!sample) {
            D3D11_TEXTURE2D_DESC d{};
            image->GetDesc(&d);
            d.Height=height/2;
            d.BindFlags=0;
            d.Usage=D3D11_USAGE_STAGING;
            d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&d,nullptr,&sample))) return;
        }
        const D3D11_BOX box={0,UINT(height-height/2),0,UINT(width),UINT(height),1};
        ctx->CopySubresourceRegion(sample.Get(),0,0,0,0,image.Get(),0,&box);
        pending=true;
    }

    bool Draw(ID3D11Device* device, ID3D11DeviceContext* ctx, ID3D11Texture2D* eyes,
              DXGI_FORMAT format, const D3D11_VIEWPORT (&port)[2], const UINT (&slice)[2],
              const Strip (&strips)[2][2]) {
        if (!device || !ctx || !eyes || !view) return false;
        D3D11_TEXTURE2D_DESC d{};
        eyes->GetDesc(&d);
        ComPtr<ID3D11RenderTargetView> target[2];
        // Prepare both views before modifying either eye.
        for (int i=0;i<2;++i) {
            if (slice[i]>=d.ArraySize || port[i].TopLeftX+port[i].Width>d.Width ||
                port[i].TopLeftY+port[i].Height>d.Height) return false;
            if (i && slice[0]==slice[1]) { target[1]=target[0]; break; }
            D3D11_RENDER_TARGET_VIEW_DESC desc{};
            desc.Format=format;
            desc.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;
            if (d.ArraySize>1) {
                desc.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
                desc.Texture2DArray={0,slice[i],1};
            }
            if (FAILED(device->CreateRenderTargetView(eyes,&desc,&target[i]))) return false;
        }
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        ctx->VSSetShader(vs.Get(),nullptr,0);
        ctx->VSSetConstantBuffers(0,1,positions.GetAddressOf());
        ctx->PSSetShader(ps.Get(),nullptr,0);
        ctx->PSSetSamplers(0,1,sampler.GetAddressOf());
        ctx->PSSetShaderResources(0,1,view.GetAddressOf());
        ctx->OMSetBlendState(blend.Get(),nullptr,~0u);
        for (int i=0;i<2;++i) {
            ctx->OMSetRenderTargets(1,target[i].GetAddressOf(),nullptr);
            ctx->RSSetViewports(1,&port[i]);
            for (int row=1;row>=0;--row) { // text on top of health and ammo
                ctx->UpdateSubresource(positions.Get(),0,nullptr,&strips[i][row],0,0);
                ctx->Draw(4,0);
            }
        }
        ctx->OMSetRenderTargets(0,nullptr,nullptr);
        ID3D11ShaderResourceView* unbind=nullptr;
        ctx->PSSetShaderResources(0,1,&unbind);
        ++draws;
        CheckPixels(device,ctx);
        return true;
    }
};
}
