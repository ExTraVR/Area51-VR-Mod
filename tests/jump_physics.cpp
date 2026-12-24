// The jump fix (src/physics.cpp) against the game's own ground check, written out from
// character_physics::UpdatePhysics: a jump must survive ground that measures higher
// than the feet, still land, and always leave the game's tolerance behind.
#include "../src/physics.cpp"
#include <cstdio>
#include <cstdlib>

namespace vr {
void LogWrite(LogLevel, const char*, ...) {}
const Config& GetConfig() { static Config c; return c; }
namespace stereo {
bool GetGameCameraPosition(float*) { return false; }
void NoteJumpPredicted(float) {}
}
}
#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

// Peak height of a 540 cm/s jump. bump: how far above the feet's start the ground measures.
float Jump(float bump, bool fixed, float& tolerance)
{
    using namespace vr::physics;
    alignas(16) float memory[64] = {};
    float* t = memory + 40;
    t[0] = 5.f; t[1] = 50.f; t[2] = 980.f; t[3] = -1000.f; t[-9] = 1.f;
    const int flagsAt = FindFlags(t);
    CHECK(flagsAt != 0);
    auto* flags = reinterpret_cast<int32_t*>(t + flagsAt);
    float& vy = t[-7];
    float& y = t[-3];
    const float dt = 1.f / 180.f;
    vy = 540.f; flags[0] = 1; y = vy * dt;          // the first tick of a jump only moves
    float peak = y;
    for (int n = 0; n < 400 && flags[0]; ++n) {
        if (fixed) CHECK(SafeStep(t, flagsAt));     // once per frame, before the next tick
        if (y - bump > t[0]) vy -= 1000.f * dt;
        else { flags[0] = 0; y = bump; vy = 0; }
        y += vy * dt;
        if (y < 0.f) y = 0.f;                       // the floor itself stops the body
        if (y > peak) peak = y;
    }
    CHECK(!flags[0]);                               // it always lands
    if (fixed) CHECK(SafeStep(t, flagsAt));
    tolerance = t[0];
    return peak;
}

int main()
{
    float tolerance = 0;
    CHECK(Jump(0.f, false, tolerance) < 6.f);       // the game alone: dead at VR frame rates
    for (float bump : { 0.f, 1.f, 4.f, 8.f }) {
        const float peak = Jump(bump, true, tolerance);
        std::printf("ground %.0f cm above the feet: rose %.0f cm, tolerance back at %.0f\n", bump, peak, tolerance);
        CHECK(peak > 130.f && tolerance == 5.f);
    }
    std::puts("Jump physics test passed");
    return 0;
}
