#pragma once

#include <windows.h>
#include <mmsystem.h>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace vr::rifle {

// PC AUDIO/HOT.DFS -> WEAPON_SMP.AUDIOPKG at 211787776. SMP_RELOAD_05
// (descriptor 902) has one hot element, index 9, header 1538. Verify
// its original mono 22050 Hz PCM and keep the isolated closing click.
// The Desert Eagle's independent sample selection and cuts stay untouched.
inline std::vector<unsigned char> LoadSmpClick(const std::wstring& path)
{
    constexpr long package=211787776;
    constexpr size_t pcm=242622, length=21086;
    FILE* f=_wfopen(path.c_str(),L"rb");
    if (!f) return {};
    unsigned char header[1618]{}, samples[length]{};
    const bool ok=!std::fseek(f,package,SEEK_SET) &&
        std::fread(header,1,sizeof(header),f)==sizeof(header) &&
        !std::fseek(f,package+static_cast<long>(pcm),SEEK_SET) &&
        std::fread(samples,1,length,f)==length;
    std::fclose(f);
    auto u32=[&](int i) { uint32_t n; std::memcpy(&n,header+i,4); return n; };
    if (!ok || std::memcmp(header,"v1.8",4) || std::memcmp(header+16,"Windows",7) ||
        std::memcmp(header+431,"SMP_RELOAD_05",14) || u32(920)!=9 ||
        u32(1542)!=pcm || u32(1546)!=length || u32(1558)!=1 || u32(1566)!=22050) return {};
    uint32_t hash=2166136261u;
    for (auto b:samples) hash=(hash^b)*16777619u;
    if (hash!=0x6FB81DDFu) return {};
    constexpr int start=7056, count=3087; // 320..460 ms, ending in silence
    std::vector<unsigned char> wav(44+count*2);
    auto write=[&](int at,uint32_t n) { std::memcpy(wav.data()+at,&n,4); };
    std::memcpy(wav.data(),"RIFF",4);
    write(4,36+count*2);
    std::memcpy(wav.data()+8,"WAVEfmt ",8);
    write(16,16); write(20,0x00010001); write(24,22050); write(28,44100);
    write(32,0x00100002);
    std::memcpy(wav.data()+36,"data",4);
    write(40,count*2);
    std::memcpy(wav.data()+44,samples+2*start,count*2);
    return wav;
}
}
