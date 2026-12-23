#include "sound.hpp"

#include "config.hpp"
#include "glass_tap_sound.hpp"
#include "log.hpp"

#include <windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace vr::sound {
namespace {

constexpr int kRate = 44100;

std::vector<uint8_t> MakeWav(const int16_t* pcm, size_t count, int rate)
{
    const uint32_t dataBytes = static_cast<uint32_t>(count * 2);
    std::vector<uint8_t> wav(44 + dataBytes);
    uint8_t* p = wav.data();
    auto u32 = [&](uint32_t v) { std::memcpy(p, &v, 4); p += 4; };
    auto u16 = [&](uint16_t v) { std::memcpy(p, &v, 2); p += 2; };
    std::memcpy(p, "RIFF", 4); p += 4;
    u32(36 + dataBytes);
    std::memcpy(p, "WAVEfmt ", 8); p += 8;
    u32(16);
    u16(1);                 // PCM
    u16(1);                 // mono
    u32(static_cast<uint32_t>(rate));
    u32(static_cast<uint32_t>(rate * 2));
    u16(2);
    u16(16);
    std::memcpy(p, "data", 4); p += 4;
    u32(dataBytes);
    std::memcpy(p, pcm, dataBytes);
    return wav;
}

// A mono 16-bit sound built from a float buffer (the fallback effects).
struct Clip
{
    std::vector<float> samples;

    explicit Clip(float seconds) : samples(static_cast<size_t>(seconds * kRate), 0.0f) {}

    // Decaying sine: start (s), frequency (Hz), amplitude, decay time constant (s)
    void Ring(float start, float frequency, float amplitude, float tau)
    {
        const size_t first = static_cast<size_t>(start * kRate);
        const size_t count = static_cast<size_t>(tau * 7.0f * kRate);
        for (size_t i = 0; i < count && first + i < samples.size(); ++i)
        {
            const float t = static_cast<float>(i) / kRate;
            const float attack = t < 0.0004f ? t / 0.0004f : 1.0f;
            samples[first + i] += amplitude * attack * std::exp(-t / tau) * std::sin(6.2831853f * frequency * t);
        }
    }

    // A struck piece of steel: the inharmonic modes of a small plate / bar.
    void Strike(float start, float base, float amplitude, float tau)
    {
        static const float ratio[5] = { 1.0f, 2.76f, 5.40f, 8.93f, 13.34f };
        static const float level[5] = { 0.55f, 0.45f, 0.35f, 0.22f, 0.12f };
        for (int k = 0; k < 5; ++k)
            Ring(start, base * ratio[k], amplitude * level[k], tau / (1.0f + 0.35f * k));
        Noise(start, amplitude * 0.9f, 0.0009f, static_cast<uint32_t>(base));
    }

    // High-passed noise burst (the transient of a click), decaying
    void Noise(float start, float amplitude, float tau, uint32_t seed)
    {
        const size_t first = static_cast<size_t>(start * kRate);
        const size_t count = static_cast<size_t>(tau * 7.0f * kRate);
        float previous = 0.0f;
        for (size_t i = 0; i < count && first + i < samples.size(); ++i)
        {
            seed = seed * 1664525u + 1013904223u;
            const float white = static_cast<float>(seed >> 8) / 8388608.0f - 1.0f;
            const float t = static_cast<float>(i) / kRate;
            samples[first + i] += amplitude * std::exp(-t / tau) * (white - previous) * 0.5f;
            previous = white;
        }
    }

    // Metal sliding on metal: band-limited noise over `length` s
    void Scrape(float start, float length, float amplitude, uint32_t seed)
    {
        const size_t first = static_cast<size_t>(start * kRate);
        const size_t count = static_cast<size_t>(length * kRate);
        float low = 0.0f, previous = 0.0f;
        for (size_t i = 0; i < count && first + i < samples.size(); ++i)
        {
            seed = seed * 1664525u + 1013904223u;
            const float white = static_cast<float>(seed >> 8) / 8388608.0f - 1.0f;
            low += 0.55f * (white - low);
            const float band = low - previous;
            previous = low;
            const float x = static_cast<float>(i) / static_cast<float>(count);
            samples[first + i] += amplitude * std::sin(3.14159265f * x) * band * 2.0f;
        }
    }

    // A low electric buzz: a few odd harmonics of `frequency` (square-ish), soft edges.
    void Buzz(float start, float length, float frequency, float amplitude)
    {
        const size_t first = static_cast<size_t>(start * kRate);
        const size_t count = static_cast<size_t>(length * kRate);
        for (size_t i = 0; i < count && first + i < samples.size(); ++i)
        {
            const float t = static_cast<float>(i) / kRate;
            const float edge = std::fmin(1.0f, std::fmin(t / 0.01f, (length - t) / 0.03f));
            float v = 0.0f;
            for (int k = 1; k <= 7; k += 2)
                v += std::sin(6.2831853f * frequency * k * t) / static_cast<float>(k);
            samples[first + i] += amplitude * edge * v;
        }
    }

    std::vector<uint8_t> Build(float level = 0.9f) const
    {
        float peak = 1e-6f;
        for (float s : samples)
            peak = std::fmax(peak, std::fabs(s));
        const float gain = level / peak;
        std::vector<int16_t> pcm(samples.size());
        for (size_t i = 0; i < samples.size(); ++i)
        {
            float v = samples[i] * gain;
            v = v > 1.0f ? 1.0f : v < -1.0f ? -1.0f : v;
            pcm[i] = static_cast<int16_t>(v * 32767.0f);
        }
        return MakeWav(pcm.data(), pcm.size(), kRate);
    }
};

// ---- the game's own samples ----------------------------------------------
//
// AUDIO\HOT.DFS lists the files packed into AUDIO\HOT.000 (io_dfs.hpp: header,
// dfs_file entries, string table). WEAPON_DEAGLE.AUDIOPKG is an audio package
// (audio_package::Init): 64-byte identifier, package_header (the parameter
// block makes the counts start at 192), string table, identifiers,
// descriptors, sample indices, then 40-byte hot sample headers whose PCM data
// lies inside the package.

uint32_t U32(const std::vector<uint8_t>& b, size_t o)
{
    if (o + 4 > b.size())
        return 0;
    uint32_t v;
    std::memcpy(&v, b.data() + o, 4);
    return v;
}
uint16_t U16(const std::vector<uint8_t>& b, size_t o)
{
    if (o + 2 > b.size())
        return 0;
    uint16_t v;
    std::memcpy(&v, b.data() + o, 2);
    return v;
}
std::string CStr(const std::vector<uint8_t>& b, size_t o)
{
    std::string s;
    while (o < b.size() && b[o] && s.size() < 256)
        s.push_back(static_cast<char>(b[o++]));
    return s;
}

std::wstring GameFolder()
{
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring s = path;
    const size_t slash = s.find_last_of(L"\\/");
    return slash == std::wstring::npos ? L"." : s.substr(0, slash);
}

bool ReadRange(const std::wstring& path, uint32_t offset, uint32_t length, std::vector<uint8_t>& out)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    if (length == 0)
        length = GetFileSize(f, nullptr);
    out.resize(length);
    LARGE_INTEGER at;
    at.QuadPart = offset;
    DWORD got = 0;
    const bool ok = SetFilePointerEx(f, at, nullptr, FILE_BEGIN) && ReadFile(f, out.data(), length, &got, nullptr) && got == length;
    CloseHandle(f);
    return ok;
}

struct Pcm
{
    std::vector<int16_t> samples;
    int rate = 0;
};

// The game's sample called `name` in the package (16-bit mono PCM).
// firstOfList: also accept a descriptor of type 2 (a list the game picks from) and
// take its first element (the footstep-on-glass cues are stored that way).
bool ExtractSample(const std::vector<uint8_t>& p, const char* name, Pcm& out, bool firstOfList = false)
{
    constexpr size_t kCounts = 192;
    const int nDesc = static_cast<int>(U32(p, kCounts)), nId = static_cast<int>(U32(p, kCounts + 4));
    const uint32_t descFoot = U32(p, kCounts + 8), strFoot = U32(p, kCounts + 12);
    const uint32_t lip = U32(p, kCounts + 16), brk = U32(p, kCounts + 20), mus = U32(p, kCounts + 24);
    const int nHot = static_cast<int>(U32(p, kCounts + 28));
    int nIndices[3];
    for (int t = 0; t < 3; ++t)
        nIndices[t] = static_cast<int>(U32(p, kCounts + 40 + 4 * t));
    const uint32_t hotSize = U32(p, kCounts + 64);
    if (nDesc <= 0 || nDesc > 5000 || nId <= 0 || nId > 5000 || nHot <= 0 || nHot > 5000 || hotSize < 40 || hotSize > 256)
        return false;

    size_t c = (kCounts + 76 + 15) & ~static_cast<size_t>(15);
    const size_t strings = c;
    c += strFoot + mus + lip + brk;
    const size_t ids = c;
    c += 8u * nId;
    const size_t descTable = c;
    c += 4u * nDesc;
    const size_t descBuffer = c;
    c += descFoot;
    size_t indexTable[3] = {};
    for (int t = 0; t < 3; ++t)
    {
        indexTable[t] = c;
        if (nIndices[t] > 0)
            c += 2u * (nIndices[t] + 1);
    }
    const size_t hot = c;
    if (hot + static_cast<size_t>(hotSize) * nHot > p.size())
        return false;

    for (int i = 0; i < nId; ++i)
    {
        if (_stricmp(CStr(p, strings + U16(p, ids + 8u * i)).c_str(), name) != 0)
            continue;
        const uint16_t descriptor = U16(p, ids + 8u * i + 2);
        if (descriptor >= nDesc)
            return false;
        const size_t d = descBuffer + U32(p, descTable + 4u * descriptor);
        const uint16_t head = U16(p, d);
        const unsigned kind = (head >> 14) & 3;
        if (kind != 0 && !(firstOfList && kind == 2))   // SIMPLE: one element
            return false;
        const size_t params = (head & (1u << 13)) ? (U16(p, d + 4) >> 1) : 0;
        const uint16_t element = U16(p, d + 2 + 2 * (1 + params));
        if (((element >> 14) & 3) != 0)   // a HOT sample
            return false;
        int index = element & 0x1FFF;
        if (index >= nIndices[0])
        {
            // A list in a package holding only its own samples (GLASSBREAK): the first one.
            if (kind != 2 || nId != 1 || nIndices[0] <= 0)
                return false;
            index = 0;
        }
        const int header = U16(p, indexTable[0] + 2u * index);
        if (header >= nHot)
            return false;
        const size_t h = hot + static_cast<size_t>(hotSize) * header;
        const uint32_t offset = U32(p, h + 4), length = U32(p, h + 8), compression = U32(p, h + 20);
        const int rate = static_cast<int>(U32(p, h + 28));
        if (compression != 1 || length < 64 || offset + length > p.size() || rate < 4000 || rate > 96000)
            return false;   // PCM only

        out.samples.resize(length / 2);
        std::memcpy(out.samples.data(), p.data() + offset, out.samples.size() * 2);
        out.rate = rate;
        return true;
    }
    return false;
}

// A piece [first, last) of a sample as a WAV image: the peak brought to about
// -1 dB (they are mixed quietly in the game), a short fade in at a cut.
std::vector<uint8_t> Piece(const Pcm& s, size_t first, size_t last)
{
    last = (std::min)(last, s.samples.size());
    if (first >= last)
        return {};
    std::vector<int16_t> pcm(s.samples.begin() + first, s.samples.begin() + last);
    int peak = 1;
    for (int16_t v : pcm)
        peak = (std::max)(peak, std::abs(static_cast<int>(v)));
    const float gain = (std::min)(3.0f, 29000.0f / static_cast<float>(peak));
    const size_t fade = first > 0 ? static_cast<size_t>(s.rate * 0.003f) : 0;
    for (size_t i = 0; i < pcm.size(); ++i)
    {
        const float ramp = i < fade ? static_cast<float>(i) / static_cast<float>(fade) : 1.0f;
        pcm[i] = static_cast<int16_t>((std::max)(-32767.0f, (std::min)(32767.0f, pcm[i] * gain * ramp)));
    }
    return MakeWav(pcm.data(), pcm.size(), s.rate);
}

// Loudness of each 10 ms window.
std::vector<int> Envelope(const Pcm& s, size_t& window)
{
    window = (std::max)(static_cast<size_t>(1), static_cast<size_t>(s.rate / 100));
    std::vector<int> env;
    for (size_t i = 0; i < s.samples.size(); i += window)
    {
        int m = 0;
        for (size_t j = i; j < (std::min)(s.samples.size(), i + window); ++j)
            m = (std::max)(m, std::abs(static_cast<int>(s.samples[j])));
        env.push_back(m);
    }
    return env;
}

size_t Loudest(const std::vector<int>& env)
{
    return static_cast<size_t>(std::max_element(env.begin(), env.end()) - env.begin());
}

bool g_built = false;
Pcm g_game[6];                         // EGL_RELOAD_1..5 (index 1..5)
std::vector<uint8_t> g_panLoop, g_panStop;   // TRA_Move_Loop / _Stop, else SECURITYCAM_MOVE_*
bool g_panOwn = false;

// A whole sample at `level` of full scale (the camera servo sits under the gunfire).
std::vector<uint8_t> Quiet(const Pcm& s, float level)
{
    std::vector<int16_t> pcm(s.samples);
    int peak = 1;
    for (int16_t v : pcm)
        peak = (std::max)(peak, std::abs(static_cast<int>(v)));
    const float gain = (std::min)(3.0f, level * 32767.0f / static_cast<float>(peak));
    for (int16_t& v : pcm)
        v = static_cast<int16_t>((std::max)(-32767.0f, (std::min)(32767.0f, v * gain)));
    return MakeWav(pcm.data(), pcm.size(), s.rate);
}
constexpr int kEffects = static_cast<int>(Effect::Denied) + 1;
// Half the previous turret sample amplitude, including samples whose
// normalization hit Quiet's gain cap. Leave all other effects alone.
std::vector<uint8_t> TurretSample(const Pcm& sample)
{
    auto wav=Quiet(sample,.45f);
    for(size_t at=44;at+1<wav.size();at+=2) {
        int16_t value;
        std::memcpy(&value,wav.data()+at,2);
        value=static_cast<int16_t>(value/2);
        std::memcpy(wav.data()+at,&value,2);
    }
    return wav;
}
std::vector<uint8_t> g_synth[kEffects];       // per Effect
std::vector<uint8_t> g_fromGame[kEffects];    // per Effect: the game's sample chosen in vr_mod.ini

void LoadShotgunSamples(const std::vector<uint8_t>& package)
{
    Pcm pump,click,seat;
    if (ExtractSample(package,"SHT_FIRE_COCK",pump))
    {
        // The retail cue includes the delay after firing. Trim that lead
        // and split in the quiet interval between its two transients.
        const auto ms=[&](size_t time) { return time*pump.rate/1000; };
        g_fromGame[int(Effect::PumpBack)]=Piece(pump,ms(420),ms(730));
        g_fromGame[int(Effect::PumpHome)]=Piece(pump,ms(730),pump.samples.size());
    }
    // No separate dry-fire cue in this bank. Use its short mechanical click.
    if (ExtractSample(package,"SH2_SWITCH_TO",click))
        g_fromGame[int(Effect::ShotgunEmpty)]=Piece(click,0,click.samples.size());
    if (ExtractSample(package,"SH2_RELOAD_02",seat))
        g_fromGame[int(Effect::ShotgunSeat)]=Piece(seat,seat.rate/10,seat.samples.size());
    VR_LOG_INFO("Shotgun sound: pump %d Hz, click %d Hz, insert %d Hz.",pump.rate,click.rate,seat.rate);
}

// Mix the native transient with a falling bass hit and short, staggered
// cracks. Soft limiting keeps the body audible on smaller headset drivers.
std::vector<uint8_t> MutantHit(const Pcm& flesh)
{
    Clip hit(.32f);
    hit.Noise(.000f,.35f,.009f,41);
    hit.Noise(.013f,.27f,.015f,137);
    hit.Noise(.034f,.17f,.012f,53);
    hit.Ring(.001f,237.f,.39f,.029f);
    hit.Ring(.013f,369.f,.23f,.023f);
    hit.Ring(.021f,124.f,.31f,.052f);
    size_t start=0;
    int peak=0;
    if (flesh.rate>0 && !flesh.samples.empty())
    {
        size_t window=1;
        const auto env=Envelope(flesh,window);
        peak=env[Loudest(env)];
        while (start+1<env.size() && env[start]<peak/10) ++start;
        start*=window;
    }
    for (size_t i=0;i<hit.samples.size();++i)
    {
        const float t=float(i)/kRate;
        const float cycles=78.f*t+1.82f*(1.f-std::exp(-t/.016f));
        float v=hit.samples[i]+.87f*std::sin(6.2831853f*cycles)*std::exp(-t/.065f);
        const double pos=start+double(i)*flesh.rate/kRate;
        const size_t n=size_t(pos);
        if (peak && n+1<flesh.samples.size())
            v+=.91f*(flesh.samples[n]+float(pos-n)*(flesh.samples[n+1]-flesh.samples[n]))/peak;
        // Add body behind the transient while keeping peaks below full scale.
        const float drive=4.6f+1.4f*std::fmin(1.f,t/.08f);
        hit.samples[i]=std::tanh(drive*v)*std::fmin(1.f,(.32f-t)/.072f);
    }
    return hit.Build(.985f);
}

// A bulb's pop with the game's shattering glass over it, dying away in 1.4 s.
// Without the sample, synthesized shards take its place.
std::vector<uint8_t> LampBreak(const Pcm& glass)
{
    Clip hit(1.4f);
    hit.Noise(0.0f, 0.9f, 0.004f, 61);
    hit.Ring(0.0f, 150.0f, 0.8f, 0.030f);
    hit.Ring(0.0f, 410.0f, 0.4f, 0.012f);
    int peak = 0;
    for (int16_t v : glass.samples)
        peak = (std::max)(peak, std::abs(static_cast<int>(v)));
    if (!peak || glass.rate <= 0)
        for (int k = 0; k < 14; ++k)
            hit.Ring(0.012f + 0.045f * k, 2100.0f + 617.0f * ((k * 5) % 9), 0.45f / (1.0f + 0.25f * k), 0.035f);
    for (size_t i = 0; i < hit.samples.size(); ++i)
    {
        const float t = static_cast<float>(i) / kRate;
        const double pos = static_cast<double>(i) * glass.rate / kRate;
        const size_t n = static_cast<size_t>(pos);
        if (peak && n + 1 < glass.samples.size())
            hit.samples[i] += 0.8f * std::exp(-t / 0.55f) *
                (glass.samples[n] + static_cast<float>(pos - n) * (glass.samples[n + 1] - glass.samples[n])) / peak;
        hit.samples[i] *= std::fmin(1.0f, (1.4f - t) / 0.4f);
    }
    return hit.Build(0.7f);
}

// The labels in FP_WPN_SNI.ANIM name the six separate handling events.
// Play them on controller transitions, independently of the native animation.
void LoadSniperSamples(const std::vector<uint8_t>& package)
{
    constexpr struct Cue { const char* name; Effect effect; } cues[]={
        {"SNI_RELOAD_02",Effect::SniperButton}, {"SNI_RELOAD_03",Effect::SniperPull},
        {"SNI_RELOAD_04",Effect::SniperInsert}, {"SNI_RELOAD_05",Effect::SniperSeat},
        {"SNI_RELOAD_06",Effect::SniperRack},   {"SNI_RELOAD_07",Effect::SniperSnap}
    };
    int count=0;
    for (const auto& cue:cues) {
        Pcm pcm;
        if (!ExtractSample(package,cue.name,pcm)) continue;
        g_fromGame[int(cue.effect)]=Piece(pcm,0,pcm.samples.size());
        ++count;
    }
    VR_LOG_INFO("Sound: loaded %d/6 sniper handling cues (SNI_RELOAD_02..07).",count);
}

void LoadGameSamples(const std::wstring& folder)
{
    std::vector<uint8_t> dfs;
    if (!ReadRange(folder + L"HOT.DFS", 0, 0, dfs) || dfs.size() < 64 || std::memcmp(dfs.data(), "SFDX", 4) != 0)
    {
        VR_LOG_WARN("Sound: AUDIO\\HOT.DFS not readable; using the mod's own gun sounds.");
        return;
    }
    const uint32_t nFiles = U32(dfs, 20), files = U32(dfs, 36), strings = U32(dfs, 44);
    for (uint32_t i = 0; i < nFiles && i < 4096; ++i)
    {
        const size_t o = files + 24u * i;
        std::string name = CStr(dfs, strings + U32(dfs, o)) + CStr(dfs, strings + U32(dfs, o + 4)) +
                           CStr(dfs, strings + U32(dfs, o + 12));
        for (char& ch : name)
            ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
        if (name != "WEAPON_DEAGLE.AUDIOPKG" && name != "WEAPON_SHOTGUN.AUDIOPKG" &&
            name != "WEAPON_SNIPERRIFLE.AUDIOPKG" && name != "WEAPON_MUT.AUDIOPKG" &&
            name != "DESTRUCT_BLACK_SECURITYCAM.AUDIOPKG" && name != "AI_TURRET_MANNED.AUDIOPKG" &&
            name != "SFX_WATERCOOLER.AUDIOPKG" && name != "FOOTFALLS_MRB.AUDIOPKG" &&
            name != "SFX_LEVELBLUE_SL1.AUDIOPKG" && name != "SFX_DESTRUCTABLEGLASS.AUDIOPKG")
            continue;
        std::vector<uint8_t> package;
        if (!ReadRange(folder + L"HOT.000", U32(dfs, o + 16), U32(dfs, o + 20), package) || package.size() < 300 ||
            std::memcmp(package.data(), "v1.8", 4) != 0 || std::memcmp(package.data() + 16, "Windows", 7) != 0)
        {
            VR_LOG_WARN("Sound: could not read %s.",name.c_str());
            continue;
        }
        if (name=="WEAPON_SHOTGUN.AUDIOPKG") { LoadShotgunSamples(package); continue; }
        if (name=="WEAPON_SNIPERRIFLE.AUDIOPKG") { LoadSniperSamples(package); continue; }
        if (name=="AI_TURRET_MANNED.AUDIOPKG" || name=="DESTRUCT_BLACK_SECURITYCAM.AUDIOPKG") {
            // Prefer the manned turret's own servo (the BOARDING turrets name
            // TRA_Move_Loop / TRA_Move_Stop); the security camera is the fallback.
            const bool own=name=="AI_TURRET_MANNED.AUDIOPKG";
            Pcm loop, stop;
            if (ExtractSample(package,own ? "TRA_Move_Loop" : "SECURITYCAM_MOVE_LOOP",loop) && (own || g_panLoop.empty()))
                { g_panLoop=TurretSample(loop); g_panOwn=own; }
            if (ExtractSample(package,own ? "TRA_Move_Stop" : "SECURITYCAM_MOVE_STOP",stop) && (own || g_panStop.empty()))
                g_panStop=TurretSample(stop);
            VR_LOG_INFO("Sound: %s move loop %s (%d Hz, %.2f s), stop %s.",own ? "manned turret" : "security camera",
                        loop.rate ? "found" : "missing",loop.rate,loop.rate ? double(loop.samples.size())/loop.rate : 0.0,
                        stop.rate ? "found" : "missing");
            continue;
        }
        if (name=="SFX_WATERCOOLER.AUDIOPKG" || name=="FOOTFALLS_MRB.AUDIOPKG" || name=="SFX_LEVELBLUE_SL1.AUDIOPKG") {
            // Glass knock (BOARDING booth). User, Dec 17 (after hearing the extracted candidates):
            // use the game's SCIENTIST_GLASS_POUND (SFX_LEVELBLUE_SL1, 0.76 s), "shorten it slightly
            // and make it slightly less loud", then "shorter and quieter": first 0.55 s (the hit and its natural echo), the last 0.45 s faded gradually to silence, 50% of full
            // scale (the original peaks at ~94%). Fallbacks, in order: FF_BOOT_TOE_GLASS (a short
            // glass tap, 40%), then HITGLASS trimmed to 0.30 s at 28%.
            static int loadedRank=0;   // 3 pound, 2 tap, 1 HITGLASS
            auto& slot=g_fromGame[int(Effect::GlassKnock)];
            const auto shorten=[](Pcm s,float keepS,float fadeS) {
                const size_t keep=(std::min)(s.samples.size(),static_cast<size_t>(s.rate*keepS));
                s.samples.resize(keep);
                const size_t fade=(std::min)(keep,static_cast<size_t>(s.rate*fadeS));
                // Smooth (raised-cosine) fade to silence, so the tail dies away
                // instead of stopping (user, Dec 17: "can it fade out at the end", then "slightly more
                // gradual ... so it sounds like it echoes": plain raised cosine, was squared).
                for (size_t k=0;k<fade;++k) {
                    const float x=static_cast<float>(k)/static_cast<float>(fade);   // 0 at the last sample
                    const float g=0.5f-0.5f*std::cos(3.14159265f*x);
                    s.samples[keep-1-k]=static_cast<int16_t>(s.samples[keep-1-k]*g);
                }
                return s;
            };
            Pcm got;
            if (name=="SFX_LEVELBLUE_SL1.AUDIOPKG") {
                if (loadedRank<3 && ExtractSample(package,"SCIENTIST_GLASS_POUND",got)) {
                    slot=Quiet(shorten(got,.55f,.45f),.50f);
                    loadedRank=3;
                    VR_LOG_INFO("Sound: glass knock SCIENTIST_GLASS_POUND loaded (%d Hz, %.2f s, played 0.55 s at 50%%).",
                                got.rate,got.rate ? double(got.samples.size())/got.rate : 0.0);
                }
            } else if (name=="FOOTFALLS_MRB.AUDIOPKG") {
                if (loadedRank<2 && ExtractSample(package,"FF_BOOT_TOE_GLASS",got,true)) {
                    slot=Quiet(got,.40f);
                    loadedRank=2;
                    VR_LOG_INFO("Sound: glass knock FF_BOOT_TOE_GLASS loaded as a fallback (%d Hz, %.2f s).",
                                got.rate,got.rate ? double(got.samples.size())/got.rate : 0.0);
                }
            } else if (loadedRank<1 && ExtractSample(package,"HITGLASS",got)) {
                slot=Quiet(shorten(got,.30f,.10f),.28f);
                loadedRank=1;
                VR_LOG_INFO("Sound: glass knock HITGLASS loaded as a fallback (%d Hz, %.2f s).",
                            got.rate,got.rate ? double(got.samples.size())/got.rate : 0.0);
            }
            continue;
        }
        if (name=="SFX_DESTRUCTABLEGLASS.AUDIOPKG") {
            Pcm glass;
            if (ExtractSample(package,"GLASSBREAK",glass,true)) {
                g_fromGame[int(Effect::SpotlightBreak)]=LampBreak(glass);
                VR_LOG_INFO("Sound: spotlight glass GLASSBREAK loaded (%d Hz, %.2f s).",glass.rate,
                            double(glass.samples.size())/glass.rate);
            } else VR_LOG_WARN("Sound: GLASSBREAK not found; the spotlight uses the mod's own shards.");
            continue;
        }
        if (name=="WEAPON_MUT.AUDIOPKG") {
            Pcm flesh;
            if (ExtractSample(package,"MUT_MELEE_FLESH",flesh))
            {
                g_fromGame[int(Effect::MutantImpact)]=MutantHit(flesh);
                VR_LOG_INFO("Sound: reinforced MUT_MELEE_FLESH (%d Hz) with crunch and bass.",flesh.rate);
            }
            Pcm swipe;
            if (ExtractSample(package,"MUT_MELEE",swipe)) {
                g_fromGame[int(Effect::MutantSwipe)]=Piece(swipe,0,swipe.samples.size());
                VR_LOG_INFO("Sound: mutant claw swing MUT_MELEE loaded (%d Hz, %.2f s).",swipe.rate,
                            swipe.rate ? double(swipe.samples.size())/swipe.rate : 0.0);
            } else VR_LOG_WARN("Sound: MUT_MELEE not found in WEAPON_MUT.AUDIOPKG.");
            continue;
        }
        int found = 0;
        for (int n = 1; n <= 5; ++n)
        {
            char id[32];
            sprintf_s(id, "EGL_RELOAD_%d", n);
            if (ExtractSample(package, id, g_game[n]))
                ++found;
        }
        VR_LOG_INFO("Sound: %d of the game's Desert Eagle reload sounds loaded (EGL_RELOAD_1..5).", found);
    }
    // User, Dec 17: the booth glass knock is a tap cut from the user's own recording
    // (glass_tap_sound.hpp), replacing the game sounds chosen above (they stay as the
    // fallback if this is ever removed).
    g_fromGame[int(Effect::GlassKnock)]=MakeWav(kGlassTap,sizeof(kGlassTap)/sizeof(kGlassTap[0]),kGlassTapRate);
    VR_LOG_INFO("Sound: glass knock = the tap from your recording (%d Hz, %.2f s).",kGlassTapRate,
                double(sizeof(kGlassTap)/sizeof(kGlassTap[0]))/kGlassTapRate);
}

void BuildClips()
{
    if (g_built)
        return;
    g_built = true;
    LoadGameSamples(GameFolder()+L"\\AUDIO\\");

    // Fallbacks, all steel on steel.
    Clip eject(0.12f);
    eject.Strike(0.000f, 2300.0f, 1.0f, 0.020f);       // the release catch
    eject.Scrape(0.010f, 0.070f, 0.35f, 17);            // the magazine sliding out
    g_synth[static_cast<int>(Effect::MagazineEject)] = eject.Build();

    Clip insert(0.20f);
    insert.Scrape(0.000f, 0.040f, 0.30f, 23);
    insert.Strike(0.040f, 1500.0f, 1.0f, 0.030f);      // seating
    insert.Strike(0.075f, 3100.0f, 0.8f, 0.018f);      // the catch snapping in
    g_synth[static_cast<int>(Effect::MagazineInsert)] = insert.Build();

    Clip grab(0.06f);
    grab.Noise(0.0f, 0.5f, 0.0015f, 71);
    grab.Ring(0.0f, 2600.0f, 0.25f, 0.006f);
    g_synth[static_cast<int>(Effect::MagazineGrab)] = grab.Build();

    Clip dry(0.09f);
    dry.Strike(0.000f, 3400.0f, 1.0f, 0.012f);         // the hammer falling on nothing
    dry.Strike(0.004f, 5200.0f, 0.5f, 0.008f);
    g_synth[static_cast<int>(Effect::DryFire)] = dry.Build();

    Clip back(0.16f);
    back.Scrape(0.000f, 0.110f, 0.45f, 31);
    back.Strike(0.105f, 1800.0f, 0.9f, 0.025f);        // hitting the rear stop
    g_synth[static_cast<int>(Effect::SlideBack)] = back.Build();

    Clip forward(0.22f);
    forward.Scrape(0.000f, 0.030f, 0.35f, 37);
    forward.Strike(0.030f, 1200.0f, 1.0f, 0.045f);     // slamming home
    forward.Strike(0.032f, 2700.0f, 0.7f, 0.030f);
    g_synth[static_cast<int>(Effect::SlideForward)] = forward.Build();
    g_synth[int(Effect::PumpBack)]=g_synth[int(Effect::SlideBack)];
    g_synth[int(Effect::PumpHome)]=g_synth[int(Effect::SlideForward)];
    g_synth[int(Effect::ShotgunEmpty)]=g_synth[int(Effect::DryFire)];
    g_synth[int(Effect::ShotgunSeat)]=g_synth[int(Effect::MagazineInsert)];
    g_synth[int(Effect::SniperButton)]=g_synth[int(Effect::MagazineGrab)];
    g_synth[int(Effect::SniperPull)]=g_synth[int(Effect::MagazineEject)];
    g_synth[int(Effect::SniperInsert)]=g_synth[int(Effect::MagazineGrab)];
    g_synth[int(Effect::SniperSeat)]=g_synth[int(Effect::MagazineInsert)];
    g_synth[int(Effect::SniperRack)]=g_synth[int(Effect::SlideBack)];
    g_synth[int(Effect::SniperSnap)]=g_synth[int(Effect::SlideForward)];

    if (g_fromGame[int(Effect::MutantImpact)].empty())
        g_synth[int(Effect::MutantImpact)] = MutantHit({});

    if (g_fromGame[int(Effect::SpotlightBreak)].empty())
        g_synth[int(Effect::SpotlightBreak)] = LampBreak({});

    Clip denied(0.24f);
    denied.Buzz(0.000f, 0.24f, 95.0f, 1.0f);           // a low "no" buzz, quieter than the gun sounds
    g_synth[static_cast<int>(Effect::Denied)] = denied.Build(0.45f);

    // The game's samples, as picked in vr_mod.ini.
    auto chosen = [](int n) -> const Pcm* {
        return n >= 1 && n <= 5 && !g_game[n].samples.empty() ? &g_game[n] : nullptr;
    };
    const Config& config = GetConfig();
    if (const Pcm* s = chosen(config.gunSound[0]))
        g_fromGame[static_cast<int>(Effect::MagazineEject)] = Piece(*s, 0, s->samples.size());
    if (const Pcm* s = chosen(config.gunSound[1]))
        g_fromGame[static_cast<int>(Effect::MagazineInsert)] = Piece(*s, 0, s->samples.size());
    if (const Pcm* s = chosen(config.gunSound[2]))
    {
        // Dry fire: from just before its loudest click, so it sounds the moment the trigger breaks.
        size_t window = 1;
        const std::vector<int> env = Envelope(*s, window);
        const size_t click = Loudest(env) * window;
        const size_t lead = static_cast<size_t>(s->rate * 0.008f);
        g_fromGame[static_cast<int>(Effect::DryFire)] = Piece(*s, click > lead ? click - lead : 0, s->samples.size());
    }
    if (const Pcm* s = chosen(config.gunSound[3]))
    {
        // The rack: the slide hitting the rear, a quiet gap, then the slam forward (the loudest
        // hit). Cut at the quietest 10 ms between them.
        size_t window = 1;
        const std::vector<int> env = Envelope(*s, window);
        const size_t slam = Loudest(env);
        size_t first = 0;
        while (first < slam && env[first] < env[slam] * 35 / 100)
            ++first;
        size_t cut = 0;
        for (size_t k = first + 1; k + 1 < slam; ++k)
            if (cut == 0 || env[k] < env[cut])
                cut = k;
        if (cut > 0)
        {
            g_fromGame[static_cast<int>(Effect::SlideBack)] = Piece(*s, 0, cut * window);
            g_fromGame[static_cast<int>(Effect::SlideForward)] = Piece(*s, cut * window, s->samples.size());
            VR_LOG_INFO("Sound: rack sound EGL_RELOAD_%d cut at %.0f ms (slide back / slide home).", config.gunSound[3],
                        1000.0 * cut * window / s->rate);
        }
        else
            g_fromGame[static_cast<int>(Effect::SlideForward)] = Piece(*s, 0, s->samples.size());
    }
}

} // namespace

void Play(Effect effect)
{
    BuildClips();
    const int e = static_cast<int>(effect);
    const std::vector<uint8_t>* wav = g_fromGame[e].empty() ? &g_synth[e] : &g_fromGame[e];
    if (wav->empty())
        return;
    if (!PlaySoundA(reinterpret_cast<LPCSTR>(wav->data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT))
    {
        static bool logged = false;
        if (!logged)
        {
            logged = true;
            VR_LOG_WARN("Sound: PlaySound failed (no default audio output?); the mod's sound effects are silent.");
        }
    }
}

void TurretPan(bool moving)
{
    static bool panning = false;
    if (moving == panning)
        return;
    BuildClips();
    panning = moving;
    if (moving && !g_panLoop.empty())
        PlaySoundA(reinterpret_cast<LPCSTR>(g_panLoop.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_LOOP | SND_NODEFAULT);
    else if (!moving && !g_panStop.empty())
        PlaySoundA(reinterpret_cast<LPCSTR>(g_panStop.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
    else if (!moving)
        PlaySoundA(nullptr, nullptr, 0);
}

} // namespace vr::sound
