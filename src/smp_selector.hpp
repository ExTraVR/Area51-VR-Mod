#pragma once

#include "rifle.hpp"
#include <climits>
#include <cmath>
#include <cstring>

namespace vr::rifle::selector_mesh {

inline constexpr UINT vertices=1194, triangles=1206, stride=48;
inline constexpr UINT bytes=vertices*stride;

// Retail D3D draws can use absolute indices in a shared stream. A private
// stream starts at the first referenced vertex, so retain the original index
// buffer and compensate for its minimum index with a negative base vertex.
inline bool Range(UINT streamOffset, INT base, UINT minIndex, UINT& offset, INT& privateBase)
{
    if (base<0 || minIndex>INT_MAX) return false;
    const uint64_t start=uint64_t(streamOffset)+(uint64_t(base)+minIndex)*stride;
    if (start>UINT_MAX-bytes) return false;
    offset=UINT(start);
    privateBase=-INT(minIndex);
    return true;
}

// The retail receiver's 36 knob vertices (HOTZONE RESOURCE.000 list 3).
inline bool Matches(const BYTE* source)
{
    if (!source) return false;
    uint32_t fingerprint=2166136261u;
    for (UINT i=561;i<=596;++i)
        for (UINT b=0;b<12;++b)
            fingerprint=(fingerprint^source[i*stride+b])*16777619u;
    return fingerprint==0x58bfacd2u;
}

inline void Pose(void* destination,const BYTE* source,float angle)
{
    std::memcpy(destination,source,bytes);
    const float c=std::cos(angle), s=std::sin(angle);
    for (UINT i=561;i<=596;++i) {
        auto* vertex=reinterpret_cast<float*>(static_cast<BYTE*>(destination)+i*stride);
        const float dy=vertex[1]-kSmpSelectorY, dz=vertex[2]-kSmpSelectorZ;
        const float ny=vertex[5], nz=vertex[6];
        vertex[1]=kSmpSelectorY+dy*c+dz*s;
        vertex[2]=kSmpSelectorZ-dy*s+dz*c;
        vertex[5]=ny*c+nz*s;
        vertex[6]=-ny*s+nz*c;
    }
}

} // namespace vr::rifle::selector_mesh
