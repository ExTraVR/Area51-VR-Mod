#pragma once
#include "log.hpp"
#include <d3d9.h>
#include <wrl/client.h>
#include <cmath>

namespace vr::hangar {

// Read two small samples of the unmodified back buffer at the terminal.
// No draw, render state change, saved image or retained device resource.
inline int ReadLuma(IDirect3DDevice9* device, unsigned& black)
{
    black=0;
    constexpr UINT width=32, height=18;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> back, reduced, read;
    D3DSURFACE_DESC desc{};
    D3DLOCKED_RECT lock{};
    if (!device || FAILED(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&back)) ||
        FAILED(back->GetDesc(&desc)) || desc.MultiSampleType!=D3DMULTISAMPLE_NONE ||
        (desc.Format!=D3DFMT_A8R8G8B8 && desc.Format!=D3DFMT_X8R8G8B8) ||
        FAILED(device->CreateRenderTarget(width,height,desc.Format,D3DMULTISAMPLE_NONE,0,FALSE,&reduced,nullptr)) ||
        FAILED(device->CreateOffscreenPlainSurface(width,height,desc.Format,D3DPOOL_SYSTEMMEM,&read,nullptr)) ||
        FAILED(device->StretchRect(back.Get(),nullptr,reduced.Get(),nullptr,D3DTEXF_LINEAR)) ||
        FAILED(device->GetRenderTargetData(reduced.Get(),read.Get())) ||
        FAILED(read->LockRect(&lock,nullptr,D3DLOCK_READONLY))) return -1;
    unsigned sum=0;
    for (UINT y=0; y<height; ++y) {
        const BYTE* p=static_cast<const BYTE*>(lock.pBits)+y*lock.Pitch;
        for (UINT x=0; x<width; ++x,p+=4) {
            sum+=54*p[2]+183*p[1]+19*p[0];
            if (!(p[0]|p[1]|p[2])) ++black;
        }
    }
    read->UnlockRect();
    return int(sum/(width*height*256));
}

struct ArrivalProbe {
    unsigned cp2Frames=0, bayFrames=0, samples=0;
    ULONGLONG entered=0;
    void Observe(IDirect3DDevice9* device, const float* feet, bool arrived, ULONGLONG now)
    {
        const auto nearPoint=[&](float x,float z){
            return std::fabs(feet[0]-x)<320.f && std::fabs(feet[2]-z)<320.f;
        };
        if (!arrived) {
            if (entered) *this=ArrivalProbe{};
            if (nearPoint(-13800,-9175) && ++cp2Frames==1)
                VR_LOG_INFO("Hangar: rendering the Checkpoint 2 approach.");
            if (nearPoint(-11850,-9350) && ++bayFrames==1)
                VR_LOG_INFO("Hangar: rendering inside the bay entrance.");
            return;
        }
        if (!entered) {
            entered=now;
            VR_LOG_INFO("Hangar: arrived at %.0f, %.0f, %.0f after %u CP2 and %u bay left-eye frames.",
                        feet[0],feet[1],feet[2],cp2Frames,bayFrames);
        }
        if (samples>=2 || now-entered<(samples ? 5000u : 1800u)) return;
        ++samples;
        unsigned black=0;
        const int luma=ReadLuma(device,black);
        if (luma>=0)
            VR_LOG_INFO("Hangar: native brightness %d of 255, %u of 576 samples black at %.0f, %.0f, %.0f.",
                        luma,black,feet[0],feet[1],feet[2]);
        else VR_LOG_WARN("Hangar: could not sample the native back buffer.");
    }
};
}
