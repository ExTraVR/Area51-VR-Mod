// Checks every address against the installed A51.exe, the lens against the lamp's
// structure, the glass sample against the game's bank, and runs the detours.
#include "../src/sound.cpp"
#include "../src/spotlight.cpp"

#include <cstdarg>
#include <vector>

alignas(16) static unsigned char g_player[0x1000];
namespace vr {
namespace gamestate { uintptr_t CurrentPlayer() { return reinterpret_cast<uintptr_t>(g_player); } }
const Config& GetConfig() { static Config config; return config; }
void LogWrite(LogLevel, const char* fmt, ...) { va_list a; va_start(a, fmt); std::vprintf(fmt, a); va_end(a); std::puts(""); }
}
extern "C" {
MH_STATUS WINAPI MH_CreateHook(LPVOID, LPVOID, LPVOID*) { return MH_OK; }
static int g_hooks = 0;
MH_STATUS WINAPI MH_EnableHook(LPVOID) { ++g_hooks; return MH_OK; }
MH_STATUS WINAPI MH_DisableHook(LPVOID) { --g_hooks; return MH_OK; }
const char* WINAPI MH_StatusToString(MH_STATUS) { return ""; }
}
#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

alignas(16) static unsigned char g_lamp[0x400], g_light[0x100], g_painBox[0x100];
static unsigned char g_geom[0x100], g_sub[72], g_mat[72];
static int g_pains = 0, g_drawn = -1, g_lights = -1;
static void __fastcall FakePain(uintptr_t, void*, uintptr_t) { ++g_pains; }
static void __fastcall FakeRender(uintptr_t, void*) { g_drawn = At<short>(uintptr_t(g_sub), 26); }
static int g_steps = 0;
static void __fastcall FakeLogic(uintptr_t, void*, float s) { CHECK(s == 0.25f); ++g_steps; }
static float g_moved[3];
static void __fastcall FakeMove(uintptr_t, void*, const float* at) { std::memcpy(g_moved, at, 12); }
static uintptr_t g_known = 0, g_emitter = 0, g_smoke = 0, g_glass = 0;
static uintptr_t g_trigger = 0;
static int g_started = 0;
static void __fastcall FakeTrigger(uintptr_t self, void*, int on) { CHECK(self == g_trigger && on == 1); At<int>(self, kTriggerActive) = 1; ++g_started; }
static uintptr_t FakeFind(unsigned long long guid)
{
    return guid == kFixtureGuid ? g_known : guid == kLightGuid ? uintptr_t(g_light) : guid == 0x55 ? g_emitter : guid == 0x66 ? g_smoke : guid == 0x88 ? g_glass : guid == kOnTrigger ? g_trigger : 0;
}
static void __fastcall FakeLight(uintptr_t, void*, int on) { g_lights = on; }
static int g_placed = 0, g_stopped = 0, g_glassZone = 0;
static float g_glassAt[3];
static void __fastcall FakePlace(uintptr_t self, void*, const float* m)
{
    CHECK(self == g_smoke && m[12] == 5.0f && At<float>(self, kScale) == kSmokeScale); ++g_placed;
}
static void __fastcall FakeStop(uintptr_t self, void*, int on) { CHECK(self == g_smoke && !on); ++g_stopped; }
static void __fastcall FakeGlassMove(uintptr_t, void*, const float* at) { std::memcpy(g_glassAt, at, 12); }
static void* __fastcall FakeCreate(uintptr_t manager, void*, unsigned long long* guid, uintptr_t type)
{
    CHECK(manager == kObjMgr && type == kClusterType); *guid = 0x88; return guid;
}
static void __fastcall FakeZones(uintptr_t self, void*, uint32_t zone) { CHECK(self == g_glass); g_glassZone = int(zone); }

static const char* g_name; static float g_at[3]; static uint32_t g_zone; static int g_effects = 0;
static void __cdecl EffectBody(const char* name, void* result, const float* dir, const float* at, uint32_t zone)
{
    CHECK(result && dir[2] == 1.0f && dir[1] == 0.0f);
    *static_cast<unsigned long long*>(result) = name == kSparks ? 0x55 : name == kSmoke ? 0x66 : 0x77;
    g_name = name; std::memcpy(g_at, at, 12); g_zone = zone; ++g_effects;
}
// The game's convention: name in ecx, four stack arguments the caller removes.
static __declspec(naked) void FakeEffect()
{
    __asm { push [esp+16] } __asm { push [esp+16] } __asm { push [esp+16] } __asm { push [esp+16] }
    __asm { push ecx } __asm { call EffectBody } __asm { add esp, 20 } __asm { ret }
}
alignas(16) static float g_bones[48];
static const float* __fastcall FakeBones(uintptr_t, void*) { return g_bones; }

int main(int argc, char** argv)
{
    CHECK(argc == 5);
    std::FILE* file = std::fopen(argv[1], "rb");
    CHECK(file);
    std::vector<unsigned char> exe(0x31F400);
    CHECK(std::fread(exe.data(), 1, exe.size(), file) == exe.size());
    std::fclose(file);
    CHECK(Matches(&exe[kPainRva], kPainBytes, sizeof kPainBytes));
    CHECK(Matches(&exe[kPainSlotRva], kSlotBytes, sizeof kSlotBytes));
    CHECK(Matches(&exe[kRenderRva], kRenderBytes, sizeof kRenderBytes));
    CHECK(Matches(&exe[kLogicRva], kLogicBytes, sizeof kLogicBytes));
    CHECK(Matches(&exe[kLogicSlotRva], kLogicSlot, sizeof kLogicSlot));
    CHECK(Matches(&exe[kGeomRva], kGeomBytes, sizeof kGeomBytes));
    CHECK(Matches(&exe[kQueueRva], kQueueBytes, sizeof kQueueBytes));
    CHECK(Matches(&exe[kLightRva], kLightBytes, sizeof kLightBytes));
    CHECK(Matches(&exe[kEffectRva], kEffectBytes, sizeof kEffectBytes));
    CHECK(Matches(&exe[kTriggerTable - 0x400000 + kActivateSlot], kActivateSlotBytes, sizeof kActivateSlotBytes));
    CHECK(Matches(&exe[kTriggerActivate - 0x400000], kActivateBytes, sizeof kActivateBytes));
    CHECK(Matches(&exe[kFindRva], kFindBytes, sizeof kFindBytes));
    CHECK(Matches(&exe[kCreateRva], kCreateBytes, sizeof kCreateBytes));
    CHECK(Matches(&exe[kZonesRva], kZonesBytes, sizeof kZonesBytes));
    CHECK(Matches(&exe[kShardsRva], kShardsBytes, sizeof kShardsBytes));
    CHECK(Matches(&exe[kShardDrawRva], kShardDrawBytes, sizeof kShardDrawBytes));
    CHECK(Matches(&exe[kPlaceRva], kPlaceBytes, sizeof kPlaceBytes));
    // The game's own function tables: glass logic and drawing, emitter place and stop.
    CHECK(vr::sound::U32(exe, s_clusterTable - 0x400000 + 0xC4) == 0x400000 + kShardsRva);
    CHECK(vr::sound::U32(exe, s_clusterTable - 0x400000 + 0xDC) == 0x400000 + kShardDrawRva);
    CHECK(vr::sound::U32(exe, 0x31DF50 + kPlaceSlot) == 0x400000 + kPlaceRva);
    CHECK(vr::sound::U32(exe, 0x31DF50 + kActiveSlot) == 0x4C55E0);

    // The effects are in the game's resource lists (names are split there).
    for (int list = 3; list < 5; ++list) {
        std::vector<uint8_t> dfs; const std::string path = argv[list];
        CHECK(vr::sound::ReadRange(std::wstring(path.begin(), path.end()), 0, 0, dfs));
        for (std::string want : list == 3 ? std::vector<std::string>{ kSparks, kSmoke } : std::vector<std::string>{ kGlints }) {
            bool found = false;
            for (uint32_t i = 0; i < vr::sound::U32(dfs, 20); ++i) {
                const size_t o = vr::sound::U32(dfs, 36) + 24u * i, s = vr::sound::U32(dfs, 44);
                const std::string n = vr::sound::CStr(dfs, s + vr::sound::U32(dfs, o)) + vr::sound::CStr(dfs, s + vr::sound::U32(dfs, o + 4)) +
                                      vr::sound::CStr(dfs, s + vr::sound::U32(dfs, o + 12));
                found = found || !_stricmp(n.c_str(), want.c_str());
            }
            CHECK(found);
        }
    }

    // The model as it lies in the game's file: submeshes and materials.
    At<short>(uintptr_t(g_geom), kMeshes) = 3; At<short>(uintptr_t(g_geom), kSubMeshes) = 6; At<short>(uintptr_t(g_geom), kMaterials) = 3;
    At<uintptr_t>(uintptr_t(g_geom), kSubMeshPtr) = uintptr_t(g_sub); At<uintptr_t>(uintptr_t(g_geom), kMaterialPtr) = uintptr_t(g_mat);
    At<short>(uintptr_t(g_sub), 26) = 2;
    g_mat[0x12] = 3; g_mat[24 + 0x12] = 3; g_mat[48 + 0x12] = 4;
    CHECK(LensMaterial(uintptr_t(g_geom)) == &At<short>(uintptr_t(g_sub), 26));
    g_mat[48 + 0x12] = 3; CHECK(!LensMaterial(uintptr_t(g_geom))); g_mat[48 + 0x12] = 4;
    CHECK(!LensMaterial(0));

    // Position and effect call.
    static uintptr_t vtable[64]; vtable[kBonesSlot / 4] = uintptr_t(&FakeBones);
    const uintptr_t lamp = uintptr_t(g_lamp);
    At<uintptr_t>(lamp, 0) = uintptr_t(vtable);
    float* m = g_bones + 32;   // a quarter turn about Y at (1000, 200, 3000)
    m[2] = -1; m[5] = 1; m[8] = 1; m[12] = 1000; m[13] = 200; m[14] = 3000; m[15] = 1;
    alignas(16) float at[4] = {};
    float facing[3] = {};
    CHECK(LensPosition(lamp, at, facing) && facing[0] == -1.0f && facing[1] == 0.0f && facing[2] == 0.0f);
    CHECK(std::fabs(at[0] - 968) < .01f && std::fabs(at[1] - 323) < .01f && std::fabs(at[2] - 2999.6f) < .01f);
    s_effect = reinterpret_cast<void*>(&FakeEffect);
    int before = 0, after = 0;
    __asm { mov before, esp }
    const auto made = SpawnEffect(kSparks, at, 7);
    __asm { mov after, esp }
    CHECK(before == after && g_effects == 1 && made == 0x55 && g_name == kSparks && g_zone == 7 && !std::memcmp(g_at, at, 12));

    // Whose hit, and on what.
    s_pain = &FakePain; s_render = &FakeRender; s_light = &FakeLight; s_logic = &FakeLogic; s_find = &FakeFind; g_known = lamp;
    At<unsigned long long>(uintptr_t(g_player), kGuid) = 0x1234567800000001ull;
    const uintptr_t pain = uintptr_t(g_painBox), light = uintptr_t(g_light);
    At<unsigned long long>(lamp, kGuid) = kFixtureGuid;
    At<unsigned long long>(pain, kOriginGuid) = 0x99ull;
    CHECK(!HitByPlayer(lamp, pain));                        // an enemy's bullet
    At<unsigned long long>(pain, kOriginGuid) = 0x1234567800000001ull;
    CHECK(HitByPlayer(lamp, pain));
    At<unsigned long long>(lamp, kGuid) = kFixtureGuid + 1;
    CHECK(!HitByPlayer(lamp, pain));                        // another turret
    Detour_OnPain(lamp, nullptr, pain);
    CHECK(g_pains == 1 && !s_fixture);                      // the game's own handler still runs
    At<unsigned long long>(lamp, kGuid) = kFixtureGuid;

    // An unbroken lamp: no drawing or logic hook at all.
    CHECK(g_hooks == 0);
    At<float>(lamp, kHealth) = 240.0f;
    CHECK(s_geomTable == 0x8CF1B4 && *reinterpret_cast<const uint32_t*>(kGeomBytes + 2) == s_geomTable);
    static unsigned char table[0x98 * 3];
    static uintptr_t tablePtr = uintptr_t(table);
    s_geomTable = uintptr_t(&tablePtr);
    At<uintptr_t>(tablePtr, 2 * 0x98 + 0x84) = uintptr_t(g_geom);
    At<short>(lamp, kGeomIndex) = 2;
    At<unsigned char>(lamp, kZone) = 9;

    // The break itself.
    alignas(16) static unsigned char emitter[0x100];
    static uintptr_t moves[16]; moves[kMoveSlot / 4] = uintptr_t(&FakeMove);
    At<uintptr_t>(uintptr_t(emitter), 0) = uintptr_t(moves);
    g_emitter = uintptr_t(emitter);
    alignas(16) static unsigned char smoke[0x100], glass[0x9E70];
    static uintptr_t smokeCalls[16], glassCalls[16];
    smokeCalls[kMoveSlot / 4] = uintptr_t(&FakeMove); smokeCalls[kPlaceSlot / 4] = uintptr_t(&FakePlace); smokeCalls[kActiveSlot / 4] = uintptr_t(&FakeStop);
    glassCalls[kMoveSlot / 4] = uintptr_t(&FakeGlassMove);
    g_smoke = uintptr_t(smoke); At<uintptr_t>(g_smoke, 0) = uintptr_t(smokeCalls); At<float>(g_smoke, kPosition) = 5.0f;
    g_glass = uintptr_t(glass); At<uintptr_t>(g_glass, 0) = s_clusterTable = uintptr_t(glassCalls);
    s_create = reinterpret_cast<CreateFn>(&FakeCreate); s_zones = reinterpret_cast<ZonesFn>(&FakeZones);
    At<uint32_t>(light, kLightFlags) = 1; At<int>(light, kLightState) = 1;
    Detour_OnPain(lamp, nullptr, pain);
    CHECK(g_pains == 2 && g_hooks == 2 && Broken() && g_lights == 0 && At<int>(light, kLightState) == 0);
    CHECK(g_effects == 4 && g_zone == 9 && At<int>(uintptr_t(emitter), kPlayType) == kForever);
    CHECK(g_placed == 1 && smoke[kOpacity] == 128 && !g_stopped);
    // Every piece starts at the lens, flies forward, is a real triangle, and fits the object.
    CHECK(kGlassPieces <= 200 && At<int>(g_glass, kShardCount) == kGlassPieces && g_glassZone == 9 && !std::memcmp(g_glassAt, at, 12));
    float mean = 0;
    for (int i = 0; i < kGlassPieces; ++i) {
        const uintptr_t s = g_glass + kShards + i * kShardSize;
        for (int k = 0; k < 3; ++k) CHECK(std::fabs(At<float>(s, k * 4) - at[k]) <= 12.01f);
        mean += At<float>(s, kShardVelocity) / kGlassPieces;
        const float* c = &At<float>(g_glass, kShardCorners + i * 48);
        const float area = std::fabs((c[4] - c[0]) * (c[9] - c[1]) - (c[8] - c[0]) * (c[5] - c[1])) / 2;
        CHECK(area > 8.0f && area < 140.0f);
        for (int k = 0; k < 6; ++k) { const float uv = At<float>(g_glass, kShardUvs + i * 24 + k * 4); CHECK(uv > 0.35f && uv < 0.75f); }
    }
    CHECK(mean < -200.0f);                                  // the lens faces -X here
    CHECK(At<float>(lamp, kHealth) > 240.0f && At<float>(lamp, kHealth) < 240.001f);
    Detour_OnPain(lamp, nullptr, pain);
    CHECK(g_pains == 3 && g_effects == 4);                  // breaks once

    // Dark lens on this lamp only, put back after the draw.
    Detour_OnRender(lamp, nullptr); CHECK(g_drawn == 1 && At<short>(uintptr_t(g_sub), 26) == 2);
    static unsigned char other[0x400];
    Detour_OnRender(uintptr_t(other), nullptr); CHECK(g_drawn == 2);

    // The sparks ride the turning lens, and the light can't come back on.
    m[12] = 1100; At<int>(light, kLightState) = 3;
    Detour_OnLogic(lamp, nullptr, 0.25f);
    CHECK(g_steps == 1 && std::fabs(g_moved[0] - 1068) < .01f && At<int>(light, kLightState) == 0);
    // Glass falls at 1 g whatever the frame time: the game adds -981 * 30 * dt * dt * this.
    CHECK(std::fabs(30 * .25f * At<float>(g_glass, kShards + kShardGravity) - 1) < .001f);
    for (int i = 0; i < 14; ++i) Detour_OnLogic(lamp, nullptr, 0.25f);
    CHECK(!g_stopped);
    for (int i = 0; i < 5; ++i) Detour_OnLogic(lamp, nullptr, 0.25f);
    CHECK(g_stopped == 1 && !s_smoke && s_sparks);          // smoke ends once, sparks carry on
    g_steps = 1;

    // A reload: the old lamp's memory still looks broken, but the game has a new one.
    alignas(16) static unsigned char fresh[0x400];
    std::memcpy(fresh, g_lamp, sizeof fresh);
    At<float>(uintptr_t(fresh), kHealth) = 240.0f;
    g_known = uintptr_t(fresh); At<int>(light, kLightState) = 1; g_lights = -1;
    CHECK(!Broken());
    Detour_OnRender(uintptr_t(fresh), nullptr); CHECK(g_drawn == 2);
    Detour_OnLogic(uintptr_t(fresh), nullptr, 0.25f);
    CHECK(g_steps == 2 && g_hooks == 0 && !s_fixture && g_lights == -1 && At<int>(light, kLightState) == 1);
    Detour_OnPain(uintptr_t(fresh), nullptr, pain);
    CHECK(Broken() && g_hooks == 2 && g_effects == 7);      // and that one breaks too
    // The same, with the new lamp at the old address.
    At<float>(uintptr_t(fresh), kHealth) = 240.0f; CHECK(!Broken());
    // The gate checkpoint starts a still lamp once, and leaves a running one alone.
    alignas(16) static unsigned char trigger[0x400];
    s_trigger = &FakeTrigger; s_ready = true;
    vr::spotlight::SwitchOn(); CHECK(g_started == 0);       // the level already used the trigger
    g_trigger = uintptr_t(trigger); At<uintptr_t>(g_trigger, 0) = kTriggerTable;
    At<uint32_t>(uintptr_t(fresh), kFlags) = 1;
    vr::spotlight::SwitchOn(); CHECK(g_started == 0);
    At<uint32_t>(uintptr_t(fresh), kFlags) = 0;
    vr::spotlight::SwitchOn(); vr::spotlight::SwitchOn(); CHECK(g_started == 1);

    // The glass.
    const std::string audio = argv[2];
    vr::sound::LoadGameSamples(std::wstring(audio.begin(), audio.end()));
    const auto& wav = vr::sound::g_fromGame[int(vr::sound::Effect::SpotlightBreak)];
    CHECK(wav != vr::sound::LampBreak({}));       // the game's sample, not the fallback
    CHECK(wav.size() > 44 + 44100 && wav.size() < 44 + 4 * 44100);
    int tail = 0, peak = 0;
    for (size_t i = 44; i + 1 < wav.size(); i += 2) {
        int16_t v; std::memcpy(&v, wav.data() + i, 2);
        peak = (std::max)(peak, std::abs(int(v)));
        if (i + 200 > wav.size()) tail = (std::max)(tail, std::abs(int(v)));
    }
    CHECK(peak > 12000 && peak < 32000 && tail < 600);
    std::printf("Spotlight passed: retail addresses, effects, glass pieces, smoke, hits, light, lens, reload; glass %.2f s, peak %d.\n",
                double(wav.size() - 44) / 88200, peak);
    return 0;
}
