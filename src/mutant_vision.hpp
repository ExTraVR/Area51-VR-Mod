#pragma once
#include <d3d9.h>
#include <cmath>

namespace vr::mutant_vision {
inline float Pulse(long long timeNs)
{
    constexpr long long period = 2400000000;
    const double phase = static_cast<double>(timeNs % period) / period;
    return static_cast<float>(0.5 - 0.5 * std::cos(phase * 6.283185307179586));
}

inline float Strength(int level)
{
    constexpr float levels[] = {0.f, 0.55f, 0.87f, 0.94f, 1.f};
    return level >= 0 && level <= 4 ? levels[level] : levels[2];
}

using SetTarget = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,DWORD,IDirect3DSurface9*);
using DrawMesh = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*,D3DPRIMITIVETYPE,INT,UINT,UINT,UINT,UINT);
void Mask(IDirect3DDevice9* device, SetTarget set, DrawMesh draw, unsigned long long frame,
          D3DPRIMITIVETYPE type, INT base, UINT first, UINT count, UINT start, UINT triangles);
void NoteDash(long long displayTimeNs);
void Apply(IDirect3DDevice9* device, SetTarget set, unsigned long long frame,
           int strength, long long displayTimeNs, const float centre[2],const float* span=nullptr);
void Reset();
}
