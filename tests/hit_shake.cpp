// Runs the real detour with the game's register convention, and checks every
// address against the installed A51.exe.
#include "../src/hit_shake.cpp"

#include <cstdio>
#include <cstdlib>
#include <vector>

static bool g_scoped = false;
alignas(16) static unsigned char g_player[0x1000];
static int g_ran = 0;
namespace vr {
namespace gamestate { uintptr_t CurrentPlayer() { return reinterpret_cast<uintptr_t>(g_player); } }
namespace sight { bool ScopeViewActive() { return g_scoped; } }
void LogWrite(LogLevel, const char*, ...) {}
}
extern "C" {
MH_STATUS WINAPI MH_CreateHook(LPVOID, LPVOID, LPVOID*) { return MH_OK; }
MH_STATUS WINAPI MH_EnableHook(LPVOID) { return MH_OK; }
const char* WINAPI MH_StatusToString(MH_STATUS) { return ""; }
}

#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

static __declspec(naked) void Original() { __asm { inc g_ran } __asm { ret } }

static void Hit(void* player)
{
    int a = 0, b = 0, c = 0, d = 0, s = 0, t = 0, before = 0, after = 0;
    __asm
    {
        push ebx
        push esi
        push edi
        mov  before, esp
        mov  eax, 11h
        mov  ebx, 22h
        mov  ecx, 33h
        mov  edx, 44h
        mov  esi, 55h
        mov  edi, player
        call Detour_RespondToPain
        mov  after, esp
        mov  a, eax
        mov  b, ebx
        mov  c, ecx
        mov  d, edx
        mov  s, esi
        mov  t, edi
        pop  edi
        pop  esi
        pop  ebx
    }
    CHECK(before == after && a == 0x11 && b == 0x22 && c == 0x33 && d == 0x44 && s == 0x55 &&
          t == reinterpret_cast<int>(player));
}

int main(int argc, char** argv)
{
    CHECK(argc == 2);
    std::FILE* file = std::fopen(argv[1], "rb");
    CHECK(file);
    std::vector<unsigned char> exe(0x44000);
    CHECK(std::fread(exe.data(), 1, exe.size(), file) == exe.size());
    std::fclose(file);
    // In this executable the file offset equals the RVA.
    CHECK(Matches(&exe[kRespondRva], kRespondBytes, sizeof(kRespondBytes)));
    CHECK(Matches(&exe[kCallRva], kCallBytes, sizeof(kCallBytes)));
    CHECK(Matches(&exe[kShakeRva], kShakeBytes, sizeof(kShakeBytes)));
    CHECK(Matches(&exe[kKickRva], kKickBytes, sizeof(kKickBytes)));
    CHECK(Matches(&exe[kBlurRva], kBlurBytes, sizeof(kBlurBytes)));
    CHECK(kCallRva + 5 + *reinterpret_cast<int*>(&exe[kCallRva + 1]) == kRespondRva);

    s_trampoline = reinterpret_cast<void*>(&Original);
    Hit(g_player);
    CHECK(g_ran == 1 && s_hitPlayer);          // not scoped: the game's own reaction
    s_hitPlayer = 0;
    g_scoped = true;
    Hit(g_player);
    CHECK(g_ran == 1 && !s_hitPlayer);         // scoped: left out
    unsigned char other[16] = {};
    Hit(other);
    CHECK(g_ran == 2 && !s_hitPlayer);         // not the active player: untouched

    auto field = [](uintptr_t at) -> float& { return *reinterpret_cast<float*>(g_player + at); };
    for (uintptr_t at = 0; at < sizeof(g_player); at += 4) field(at) = 1.0f;
    int blur[2] = { 1, 7 };
    EndReaction(reinterpret_cast<uintptr_t>(g_player), blur);
    for (uintptr_t at = 0; at < sizeof(g_player); at += 4)
        CHECK(field(at) == (at == 0x670 || at == 0x96C || at == 0x970 || at == 0x974 ? 0.0f : 1.0f));
    CHECK(blur[0] == 0 && blur[1] == 7);
    std::puts("Hit shake passed: retail addresses, registers, scoped and un-scoped hits, leftover shake.");
    return 0;
}
