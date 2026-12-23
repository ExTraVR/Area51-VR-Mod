#include "spotlight.hpp"

#include "gamestate.hpp"
#include "log.hpp"
#include "sound.hpp"

#include <windows.h>
#include <MinHook.h>

#include <cstdint>
#include <cstring>

// ---------------------------------------------------------------------------
// Retail A51.exe (image base 0x400000, file offset = RVA). CAVES objects:
//
//   C4CD73D8B6CA6801  "Spotlight 1", a turret object flagged indestructible.
//                     Model Ex_SpotLight_000: submesh 2 is the glowing lens.
//   C4CD73D8B6CDB000  "Spotlight Light 1", the light that sweeps the ground.
//
//   004D2160  turret::OnPain(pain), vtable slot 0071F1D8. A bullet's direct hit
//             lands here. It returns at once for an indestructible turret.
//   004CDE30  turret::OnRender(). Queues the pieces; each takes its material from
//             submesh.iMaterial at that moment (00415B90), so changing the index
//             around this call affects this one fixture and not the others that
//             share the model.
//   004CD090  turret::OnAdvanceLogic(seconds), vtable slot 0071F26C.
//   004F0B70  dynamic light OnActivate(flag). Called, not hooked.
//   004C54A0  particle_emitter::CreatePresetParticleAndOrient: ecx = name, stack
//             (guid* result, direction*, position*, zone), caller cleans up.
//   0045FF70  obj_mgr::CreateObject(guid* result, type), type 00917640 is
//             debris_glass_cluster: the tumbling shards of the game's broken windows.
//             Its logic (004A4FE0) and drawing (004A5240) give the layout below, and
//             it deletes itself after 5 s.
//   005053B0  object::SetZones(zones)
//
// Only OnPain is hooked from the start. The drawing and logic hooks go in when the
// lamp breaks and come out once that lamp is gone, so an unbroken spotlight runs on
// the game's own code alone.
// ---------------------------------------------------------------------------
namespace {

constexpr unsigned long long kFixtureGuid = 0xC4CD73D8B6CA6801ull;
constexpr unsigned long long kLightGuid   = 0xC4CD73D8B6CDB000ull;
constexpr unsigned long long kPathGuid    = 0xC4CD73D8B6CCB400ull;   // moves the light; the lamp aims at it
// "070 Spotlights on" (#535): a one-shot trigger that starts the lamp, light and path.
// Level start and checkpoint 1 run it. The gate checkpoint (#530) does not, so there
// the lamp stood still from the day that checkpoint was made (v0.9.75).
constexpr unsigned long long kOnTrigger   = 0xAE5A8EDC2A2F6400ull;
constexpr uintptr_t kTriggerTable = 0x710778, kTriggerActivate = 0x45AE00, kTriggerActive = 0x320;
constexpr size_t    kActivateSlot = 0x3C;
const unsigned char kActivateSlotBytes[] = { 0x00, 0xAE, 0x45, 0x00 };
const unsigned char kActivateBytes[] = { 0x53, 0x55, 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x14, 0x8B, 0xD9, 0x89, 0xBB, 0x20, 0x03, 0x00, 0x00 };

constexpr DWORD kPainRva      = 0x000D2160;
constexpr DWORD kPainSlotRva  = 0x0031F1D8;
constexpr DWORD kRenderRva    = 0x000CDE30;
constexpr DWORD kLogicRva     = 0x000CD090;
constexpr DWORD kLogicSlotRva = 0x0031F26C;
constexpr DWORD kGeomRva      = 0x000CDE56;
constexpr DWORD kQueueRva     = 0x00015B90;
constexpr DWORD kLightRva     = 0x000F0B70;
constexpr DWORD kEffectRva    = 0x000C54A0;
constexpr DWORD kFindRva      = 0x000013F0;
constexpr DWORD kCreateRva    = 0x0005FF70;
constexpr DWORD kZonesRva     = 0x001053B0;
constexpr DWORD kShardsRva    = 0x000A4FE0;
constexpr DWORD kShardDrawRva = 0x000A5240;
constexpr DWORD kPlaceRva     = 0x000C3E60;   // particle_emitter::OnTransform
const unsigned char kCreateBytes[]    = { 0x8B, 0x81, 0x80, 0xFC, 0x03, 0x00, 0x8B, 0x91, 0x84, 0xFC, 0x03, 0x00, 0x0B, 0xC2, 0x56, 0x57 };
const unsigned char kZonesBytes[]     = { 0x55, 0x8B, 0xE9, 0x33, 0xC0, 0x66, 0x8B, 0x45, 0x74, 0x56, 0x57 };
const unsigned char kShardsBytes[]    = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC, 0x24, 0xF3, 0x0F, 0x10, 0x45, 0x08, 0x53, 0x8B };
const unsigned char kShardDrawBytes[] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC, 0x54, 0x53, 0x56, 0x8B, 0xF1, 0x57, 0x8D, 0x4C };
const unsigned char kPlaceBytes[]     = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC, 0x14, 0x53, 0x56, 0x57, 0x8B, 0xF9, 0x8D, 0xB7 };
const unsigned char kPainBytes[]   = { 0x56, 0x8B, 0xF1, 0x8B, 0x86, 0x98, 0x03, 0x00, 0x00, 0xF6, 0xC4, 0x40 };
const unsigned char kSlotBytes[]   = { 0x60, 0x21, 0x4D, 0x00 };
const unsigned char kRenderBytes[] = { 0x56, 0x8B, 0xF1, 0xF7, 0x86, 0x98, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02 };
const unsigned char kLogicBytes[]  = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC, 0x24, 0x53, 0x56, 0x8B, 0xD9 };
const unsigned char kLogicSlot[]   = { 0x90, 0xD0, 0x4C, 0x00 };
const unsigned char kGeomBytes[]   = { 0x8B, 0x15, 0xB4, 0xF1, 0x8C, 0x00, 0x0F, 0xBF, 0xC9, 0x69, 0xC9, 0x98, 0x00, 0x00, 0x00,
                                       0x8B, 0x8C, 0x11, 0x84, 0x00, 0x00, 0x00 };
const unsigned char kQueueBytes[]  = { 0x8B, 0x43, 0x60, 0x8B, 0x73, 0x64, 0x8B, 0x7B, 0x7C, 0x03, 0xC1, 0x0F, 0xBF, 0x48, 0x02,
                                       0x8D, 0x0C, 0x49, 0x8D, 0x0C, 0xCE };
const unsigned char kLightBytes[]  = { 0x8B, 0x44, 0x24, 0x04, 0x85, 0xC0, 0x8B, 0xD1, 0x74, 0x30, 0x8B, 0x8A, 0xD0, 0x00, 0x00, 0x00 };
const unsigned char kEffectBytes[] = { 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x6A, 0xFF, 0x68, 0x18, 0x24, 0x6E, 0x00 };
const unsigned char kFindBytes[]   = { 0x8B, 0x44, 0x24, 0x04, 0x56, 0x8B, 0xF1, 0x33, 0xC9 };

uintptr_t           s_geomTable = 0x8CF1B4;   // the test points it elsewhere
constexpr uintptr_t kObjMgr     = 0x8D68E0;

// object
constexpr uintptr_t kFlags = 0x04, kGuid = 0x08, kMatrix = 0x10, kPosition = 0x40, kZone = 0x76;
constexpr size_t    kMoveSlot = 0x20;     // vtable: OnMove(position*)
constexpr size_t    kPlaceSlot = 0x28, kActiveSlot = 0x3C;   // OnTransform(matrix*), OnActivate(flag)
// turret
constexpr uintptr_t kGeomIndex = 0x98, kHealth = 0x290;
constexpr size_t    kBonesSlot = 0xE8;    // vtable: GetBoneL2Ws()
// pain
constexpr uintptr_t kOriginGuid = 0x40;
// geom
constexpr uintptr_t kMeshes = 0x34, kSubMeshes = 0x36, kMaterials = 0x38, kSubMeshPtr = 0x60, kMaterialPtr = 0x64;
constexpr uintptr_t kSubMeshSize = 12, kSubMeshMaterial = 2, kMaterialSize = 24, kMaterialType = 0x12;
constexpr int kLensSubMesh = 2, kLensMaterial = 2, kDarkMaterial = 1;
constexpr int kTypeDiffuse = 3, kTypeGlowing = 4;
constexpr int kLensBone = 2;
constexpr float kLensCentre[3] = { 0.4f, 123.0f, -32.0f };   // just in front of the glass
// dynamic light
constexpr uintptr_t kLightFlags = 0xD0, kLightState = 0xD4, kLightFade = 0xD8;
// particle emitter
constexpr uintptr_t kPlayType = 0x84, kOpacity = 0x9B, kScale = 0xB0;
constexpr int       kForever  = 2;

// The sparks and thin smoke of the damaged gate fence beside the lamp (emitters
// C4CD79D9B7D12C00 and E89A829A0693A400). It keeps going, as it does there.
const char kSparks[] = "Spark_000.fxo";
// The game's grey electrical smoke. Left alone it never stops, so it is switched off.
const char kSmoke[] = "Spark_Smoke_000.fxo";
constexpr float         kSmokeScale   = 2.5f;    // puffs grow from about 17 to 50 cm
constexpr unsigned char kSmokeOpacity = 128;     // 50 %
constexpr float         kSmokeSeconds = 4.0f;
const char kGlints[] = "GlassShatter.fxo";       // small sparkles from the game's window glass

// debris_glass_cluster
constexpr uintptr_t kClusterType = 0x917640;
uintptr_t           s_clusterTable = 0x71AC38;   // the test replaces it
constexpr uintptr_t kShards = 0x80, kShardSize = 0x50, kShardCount = 0x3F00, kShardTime = 0x3F04;
constexpr uintptr_t kShardCorners = 0x4090, kShardUvs = 0x8B90, kShardBox = 0x9E50;
constexpr uintptr_t kShardSpin = 0x10, kShardVelocity = 0x30, kShardGravity = 0x40;   // within a shard
constexpr int       kGlassPieces = 90;           // it holds 200

using PainFn   = void(__fastcall*)(uintptr_t self, void*, uintptr_t pain);
using RenderFn = void(__fastcall*)(uintptr_t self, void*);
using LogicFn  = void(__fastcall*)(uintptr_t self, void*, float seconds);
using LightFn  = void(__fastcall*)(uintptr_t self, void*, int on);
PainFn   s_pain   = nullptr;
RenderFn s_render = nullptr;
LogicFn  s_logic  = nullptr;
LightFn  s_trigger = reinterpret_cast<LightFn>(kTriggerActivate);   // the test replaces it
LightFn  s_light  = nullptr;
void*    s_effect = nullptr;
bool     s_ready  = false;
using CreateFn = void*(__thiscall*)(uintptr_t, unsigned long long*, uintptr_t);
using ZonesFn  = void(__thiscall*)(uintptr_t, uint32_t);
CreateFn s_create = reinterpret_cast<CreateFn>(0x400000 + kCreateRva);   // the test replaces both
ZonesFn  s_zones  = reinterpret_cast<ZonesFn>(0x400000 + kZonesRva);

// The broken lamp. The mark is one step in its health, which the game never uses on
// this object: a reloaded level builds a new lamp without it.
uintptr_t          s_fixture = 0;
uint32_t           s_mark    = 0;
unsigned long long s_sparks  = 0;   // its emitters
unsigned long long s_smoke   = 0;
unsigned long long s_glass   = 0;
float              s_smokeLeft = 0.0f;

template <class T> T& At(uintptr_t object, uintptr_t offset) { return *reinterpret_cast<T*>(object + offset); }

bool Matches(const unsigned char* at, const unsigned char* bytes, size_t count)
{
    __try
    {
        return std::memcmp(at, bytes, count) == 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

uintptr_t Find(unsigned long long guid)
{
    using Lookup = uintptr_t(__thiscall*)(uintptr_t, unsigned long long);
    return reinterpret_cast<Lookup>(0x400000 + kFindRva)(kObjMgr, guid);
}
uintptr_t (*s_find)(unsigned long long) = &Find;   // the test replaces it

// Asks the game for its present lamp: after a reload, the old one's freed memory can
// still look broken.
bool Broken()
{
    if (!s_fixture)
        return false;
    __try
    {
        return s_find(kFixtureGuid) == s_fixture && At<uint32_t>(s_fixture, kHealth) == s_mark;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// The fixture's lens entry, or null when the model isn't the one we know.
short* LensMaterial(uintptr_t geom)
{
    if (!geom || At<short>(geom, kMeshes) != 3 || At<short>(geom, kSubMeshes) != 6 || At<short>(geom, kMaterials) != 3)
        return nullptr;
    const uintptr_t materials = At<uintptr_t>(geom, kMaterialPtr);
    short* index = &At<short>(At<uintptr_t>(geom, kSubMeshPtr), kLensSubMesh * kSubMeshSize + kSubMeshMaterial);
    if (*index != kLensMaterial ||
        At<signed char>(materials, kLensMaterial * kMaterialSize + kMaterialType) != kTypeGlowing ||
        At<signed char>(materials, kDarkMaterial * kMaterialSize + kMaterialType) != kTypeDiffuse)
        return nullptr;
    return index;
}

short* FindLens(uintptr_t fixture)
{
    __try
    {
        const short index = At<short>(fixture, kGeomIndex);
        if (index < 0)
            return nullptr;
        return LensMaterial(At<uintptr_t>(At<uintptr_t>(s_geomTable, 0), index * 0x98 + 0x84));
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return nullptr;
    }
}

// Where the glass is right now, from the matrices the lamp is drawn with, and which
// way it faces.
bool LensPosition(uintptr_t fixture, float* out, float* facing = nullptr)
{
    using Bones = const float*(__fastcall*)(uintptr_t, void*);
    const float* m = At<Bones>(At<uintptr_t>(fixture, 0), kBonesSlot)(fixture, nullptr);
    if (!m)
        return false;
    m += 16 * kLensBone;
    for (int r = 0; r < 3; ++r)
        out[r] = m[r] * kLensCentre[0] + m[4 + r] * kLensCentre[1] + m[8 + r] * kLensCentre[2] + m[12 + r];
    for (int r = 0; facing && r < 3; ++r)
        facing[r] = -m[8 + r];
    return true;
}

unsigned long long SpawnEffect(const char* name, const float* position, uint32_t zone)
{
    alignas(16) static const float forward[4] = { 0.0f, 0.0f, 1.0f, 0.0f };   // level, so "up" stays up
    unsigned long long guid = 0;
    void* result = &guid;
    const void* direction = forward;
    void* function = s_effect;
    __asm
    {
        push zone
        push position
        push direction
        push result
        mov  ecx, name
        call function
        add  esp, 16
    }
    return guid;
}

void MoveTo(uintptr_t object, const float* at)
{
    using Move = void(__fastcall*)(uintptr_t, void*, const float*);
    At<Move>(At<uintptr_t>(object, 0), kMoveSlot)(object, nullptr, at);
}

float Random(float low, float high)
{
    static uint32_t seed = 0x51;
    seed = seed * 214013u + 2531011u;
    return low + (high - low) * float((seed >> 16) & 0x7FFF) / 32767.0f;
}

// A burst of real glass pieces, thrown forward out of the lens.
void ThrowGlass(const float* at, const float* facing, uint32_t zone)
{
    unsigned long long guid = 0;
    s_create(kObjMgr, &guid, kClusterType);
    const uintptr_t glass = guid ? s_find(guid) : 0;
    if (!glass || At<uintptr_t>(glass, 0) != s_clusterTable)
        return;
    for (int i = 0; i < kGlassPieces; ++i)
    {
        const uintptr_t shard = glass + kShards + i * kShardSize;
        std::memset(reinterpret_cast<void*>(shard), 0, kShardSize);
        const float speed = Random(120.0f, 520.0f);
        const float size = Random(3.0f, 8.0f);
        float* spin = &At<float>(shard, kShardSpin);
        float* velocity = &At<float>(shard, kShardVelocity);
        for (int k = 0; k < 3; ++k)
        {
            At<float>(shard, k * 4) = at[k] + Random(-12.0f, 12.0f);
            spin[k] = Random(-9.0f, 9.0f);
            spin[3 + k] = Random(-3.1f, 3.1f);
            velocity[k] = facing[k] * speed + Random(-170.0f, 170.0f);
        }
        velocity[1] += 90.0f;
        At<float>(shard, kShardGravity) = 1.0f;
        // A thin, uneven triangle, textured from the bright, cracked middle of the picture.
        const float corners[3][2] = { { -size, -size * Random(0.4f, 0.9f) }, { size, -size * Random(0.2f, 0.8f) }, { size * Random(-0.6f, 0.6f), size } };
        const float u = Random(0.44f, 0.58f), v = Random(0.52f, 0.66f);
        for (int c = 0; c < 3; ++c)
        {
            float* corner = &At<float>(glass, kShardCorners + (i * 3 + c) * 16);
            corner[0] = corners[c][0];
            corner[1] = corners[c][1];
            corner[2] = corner[3] = 0.0f;
            float* uv = &At<float>(glass, kShardUvs + (i * 3 + c) * 8);
            uv[0] = u + corners[c][0] * 0.006f;
            uv[1] = v + corners[c][1] * 0.006f;
        }
    }
    for (int k = 0; k < 3; ++k)
    {
        At<float>(glass, kShardBox + k * 4) = -800.0f;          // the size the game gives it
        At<float>(glass, kShardBox + 16 + k * 4) = 800.0f;
    }
    At<float>(glass, kShardTime) = 0.0f;
    At<int>(glass, kShardCount) = kGlassPieces;
    MoveTo(glass, at);
    s_zones(glass, zone);
    s_glass = guid;
}

void StartSmoke(const float* at, uint32_t zone)
{
    s_smoke = SpawnEffect(kSmoke, at, zone);
    const uintptr_t emitter = s_smoke ? s_find(s_smoke) : 0;
    if (!emitter)
        return;
    At<unsigned char>(emitter, kOpacity) = kSmokeOpacity;   // applied each time it's drawn
    At<float>(emitter, kScale) = kSmokeScale;               // applied by OnTransform
    alignas(16) float matrix[16];
    std::memcpy(matrix, &At<float>(emitter, kMatrix), sizeof(matrix));
    using Place = void(__fastcall*)(uintptr_t, void*, const float*);
    At<Place>(At<uintptr_t>(emitter, 0), kPlaceSlot)(emitter, nullptr, matrix);
    s_smokeLeft = kSmokeSeconds;
}

void LightOff(uintptr_t light)
{
    if (!light)
        return;
    s_light(light, nullptr, 0);
    At<int>(light, kLightState)  = 0;      // at once, no fade
    At<float>(light, kLightFade) = 0.0f;
}

// The drawing and logic hooks, wanted only while a lamp is broken.
bool HookBroken(bool on)
{
    auto* base = reinterpret_cast<unsigned char*>(0x400000);
    for (int i = 0; i < 2; ++i)
    {
        const DWORD rva = i ? kLogicRva : kRenderRva;
        const MH_STATUS status = on ? MH_EnableHook(base + rva) : MH_DisableHook(base + rva);
        if (status == MH_OK || status == MH_ERROR_ENABLED || status == MH_ERROR_DISABLED)
            continue;
        VR_LOG_ERROR("Spotlight: hook %08X: %s", 0x400000 + rva, MH_StatusToString(status));
        if (on)
        {
            HookBroken(false);
            return false;
        }
    }
    return true;
}

void Break(uintptr_t fixture)
{
    if (!HookBroken(true))
        return;
    s_mark = ++At<uint32_t>(fixture, kHealth);
    s_fixture = fixture;
    s_sparks = s_smoke = s_glass = 0;
    vr::sound::Play(vr::sound::Effect::SpotlightBreak);
    LightOff(s_find(kLightGuid));
    alignas(16) float at[4] = {};
    float facing[3] = {};
    if (LensPosition(fixture, at, facing))
    {
        const uint32_t zone = At<uint8_t>(fixture, kZone);
        s_sparks = SpawnEffect(kSparks, at, zone);
        if (const uintptr_t emitter = s_sparks ? s_find(s_sparks) : 0)
            At<int>(emitter, kPlayType) = kForever;
        StartSmoke(at, zone);
        SpawnEffect(kGlints, at, zone);
        ThrowGlass(at, facing, zone);
    }
    VR_LOG_INFO("Spotlight: shot out at %.0f %.0f %.0f; lens and light off, still turning.", at[0], at[1], at[2]);
}

// Each step while broken: a level trigger may have switched the light on again, and
// the sparks and smoke stay with the lens as the lamp turns.
void KeepBroken(uintptr_t fixture, float seconds)
{
    __try
    {
        const uintptr_t light = s_find(kLightGuid);
        if (light && ((At<uint32_t>(light, kLightFlags) & 1) || At<int>(light, kLightState)))
            LightOff(light);
        alignas(16) float at[4] = {};
        const uintptr_t sparks = s_sparks ? s_find(s_sparks) : 0;
        const uintptr_t smoke = s_smoke ? s_find(s_smoke) : 0;
        if ((sparks || smoke) && LensPosition(fixture, at))
        {
            if (sparks)
                MoveTo(sparks, at);
            if (smoke)
                MoveTo(smoke, at);
        }
        if (smoke && (s_smokeLeft -= seconds) <= 0.0f)
        {
            At<LightFn>(At<uintptr_t>(smoke, 0), kActiveSlot)(smoke, nullptr, 0);   // the last puffs fade out
            s_smoke = 0;
        }
        // The game's pull on the shards grows with the frame time; this keeps it at 1 g.
        const uintptr_t glass = s_glass ? s_find(s_glass) : 0;
        if (glass && seconds > 0.0f)
            for (int i = 0; i < kGlassPieces; ++i)
                At<float>(glass, kShards + i * kShardSize + kShardGravity) = 1.0f / (30.0f * seconds);
        else
            s_glass = glass ? s_glass : 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        s_sparks = s_smoke = s_glass = 0;
    }
}

bool HitByPlayer(uintptr_t self, uintptr_t pain)
{
    if (At<unsigned long long>(self, kGuid) != kFixtureGuid || !pain)
        return false;
    const uintptr_t player = vr::gamestate::CurrentPlayer();
    return player && At<unsigned long long>(pain, kOriginGuid) == At<unsigned long long>(player, kGuid);
}

void TryBreak(uintptr_t self, uintptr_t pain)
{
    __try
    {
        if (HitByPlayer(self, pain) && !(self == s_fixture && Broken()) && FindLens(self))
        {
            vr::spotlight::LogState("before the hit");
            Break(self);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        VR_LOG_ERROR("Spotlight: an error stopped the break part way.");
    }
}

void __fastcall Detour_OnPain(uintptr_t self, void* edx, uintptr_t pain)
{
    TryBreak(self, pain);
    s_pain(self, edx, pain);
}

void __fastcall Detour_OnRender(uintptr_t self, void* edx)
{
    short* lens = self == s_fixture && Broken() ? FindLens(self) : nullptr;
    if (lens)
        *lens = kDarkMaterial;
    s_render(self, edx);
    if (lens)
        *lens = kLensMaterial;
}

void __fastcall Detour_OnLogic(uintptr_t self, void* edx, float seconds)
{
    if (s_fixture && !Broken())
    {
        s_fixture = 0;                // reloaded: hand everything back to the game
        HookBroken(false);
        VR_LOG_INFO("Spotlight: the level was reloaded; the lamp is whole again.");
    }
    s_logic(self, edx, seconds);
    if (s_fixture && self == s_fixture)
        KeepBroken(self, seconds);
}

} // namespace

namespace vr::spotlight {

void Install()
{
    static bool tried = false;
    if (tried)
        return;
    tried = true;

    auto* base = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    if (reinterpret_cast<uintptr_t>(base) != 0x400000 ||
        !Matches(base + kPainRva, kPainBytes, sizeof(kPainBytes)) ||
        !Matches(base + kPainSlotRva, kSlotBytes, sizeof(kSlotBytes)) ||
        !Matches(base + kRenderRva, kRenderBytes, sizeof(kRenderBytes)) ||
        !Matches(base + kLogicRva, kLogicBytes, sizeof(kLogicBytes)) ||
        !Matches(base + kLogicSlotRva, kLogicSlot, sizeof(kLogicSlot)) ||
        !Matches(base + kGeomRva, kGeomBytes, sizeof(kGeomBytes)) ||
        !Matches(base + kQueueRva, kQueueBytes, sizeof(kQueueBytes)) ||
        !Matches(base + kLightRva, kLightBytes, sizeof(kLightBytes)) ||
        !Matches(base + kEffectRva, kEffectBytes, sizeof(kEffectBytes)) ||
        !Matches(base + kTriggerTable - 0x400000 + kActivateSlot, kActivateSlotBytes, sizeof(kActivateSlotBytes)) ||
        !Matches(base + kTriggerActivate - 0x400000, kActivateBytes, sizeof(kActivateBytes)) ||
        !Matches(base + kCreateRva, kCreateBytes, sizeof(kCreateBytes)) ||
        !Matches(base + kZonesRva, kZonesBytes, sizeof(kZonesBytes)) ||
        !Matches(base + kShardsRva, kShardsBytes, sizeof(kShardsBytes)) ||
        !Matches(base + kShardDrawRva, kShardDrawBytes, sizeof(kShardDrawBytes)) ||
        !Matches(base + kPlaceRva, kPlaceBytes, sizeof(kPlaceBytes)) ||
        !Matches(base + kFindRva, kFindBytes, sizeof(kFindBytes)))
    {
        VR_LOG_WARN("Spotlight: the game's code was not recognised; the gate spotlight can't be shot out.");
        return;
    }
    s_effect = base + kEffectRva;
    s_light  = reinterpret_cast<LightFn>(base + kLightRva);
    const struct { DWORD rva; void* detour; void** original; } hooks[] = {
        { kRenderRva, reinterpret_cast<void*>(&Detour_OnRender), reinterpret_cast<void**>(&s_render) },
        { kLogicRva, reinterpret_cast<void*>(&Detour_OnLogic), reinterpret_cast<void**>(&s_logic) },
        { kPainRva, reinterpret_cast<void*>(&Detour_OnPain), reinterpret_cast<void**>(&s_pain) },
    };
    MH_STATUS status = MH_OK;
    for (const auto& hook : hooks)
        if (status == MH_OK)
            status = MH_CreateHook(base + hook.rva, hook.detour, hook.original);
    if (status == MH_OK)
        status = MH_EnableHook(base + kPainRva);   // the other two wait until the lamp breaks
    if (status != MH_OK)
    {
        VR_LOG_ERROR("Spotlight: could not hook the game: %s", MH_StatusToString(status));
        return;
    }
    s_ready = true;
    VR_LOG_INFO("Spotlight: the gate spotlight in Buried Secrets can be shot out.");
}

void SwitchOn()
{
    if (!s_ready)
        return;
    __try
    {
        const uintptr_t trigger = s_find(kOnTrigger), lamp = s_find(kFixtureGuid);
        if (!trigger || !lamp || (At<uint32_t>(lamp, kFlags) & 1) || At<uintptr_t>(trigger, 0) != kTriggerTable ||
            At<int>(trigger, kTriggerActive))
            return;
        s_trigger(trigger, nullptr, 1);
        VR_LOG_INFO("Spotlight: started the gate spotlight with the level's own trigger.");
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        VR_LOG_ERROR("Spotlight: could not start the gate spotlight.");
    }
}

void LogState(const char* when)
{
    if (!s_ready)
        return;
    __try
    {
        const uintptr_t lamp = s_find(kFixtureGuid), light = s_find(kLightGuid), path = s_find(kPathGuid);
        float at[4] = {};
        if (!lamp || !light || !path || !LensPosition(lamp, at))
            return;
        const float* p = &At<float>(light, kPosition);
        VR_LOG_INFO("Spotlight: %s: %s, light state %d at %.0f %.0f %.0f, path flags %X, lens at %.0f %.0f %.0f.", when,
                    Broken() ? "broken" : "whole", At<int>(light, kLightState), p[0], p[1], p[2],
                    At<uint32_t>(path, kFlags), at[0], at[1], at[2]);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

} // namespace vr::spotlight
