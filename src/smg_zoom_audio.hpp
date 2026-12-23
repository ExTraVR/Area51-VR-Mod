#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace vr::smg_zoom {

constexpr unsigned sampleRate=32000;
using Samples=std::array<int16_t,12052>;

// Retail PC AUDIO/HOT.DFS: WEAPON_SNIPERRIFLE.AUDIOPKG at 212068352.
// SNI_ZOOM_X10 is descriptor 3, hot sample 4, with a mono PCM payload.
// Read the exact sample independently of which weapons the mixer has loaded.
inline bool Load(const std::wstring& path,Samples& samples)
{
    constexpr long package=212068352;
    constexpr uint32_t pcm=173762;
    constexpr long length=sizeof(Samples);
    FILE* file=nullptr;
    if (_wfopen_s(&file,path.c_str(),L"rb") || !file) return false;
    uint8_t header[1050]{};
    const bool read=std::fseek(file,package,SEEK_SET)==0 &&
        std::fread(header,1,sizeof header,file)==sizeof header &&
        std::fseek(file,package+pcm,SEEK_SET)==0 &&
        std::fread(samples.data(),1,length,file)==length;
    std::fclose(file);
    auto word=[&](size_t offset) {
        uint32_t value=0;
        std::memcpy(&value,header+offset,sizeof value);
        return value;
    };
    if (!read || std::memcmp(header,"v1.8",4) || std::memcmp(header+16,"Windows",7) ||
        std::memcmp(header+403,"SNI_ZOOM_X10",13) || (word(674)&0xffffu)!=4 ||
        (word(830)&0xffffu)!=4 || word(1014)!=pcm || word(1018)!=length ||
        word(1030)!=1 || word(1038)!=sampleRate) return false;
    uint32_t hash=2166136261u;
    const auto* bytes=reinterpret_cast<const uint8_t*>(samples.data());
    for (long i=0;i<length;++i) hash=(hash^bytes[i])*16777619u;
    return hash==0xA828FBD3u;
}

} // namespace vr::smg_zoom
