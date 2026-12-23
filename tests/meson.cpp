// Meson handle: fit solver and mesh checks (no game, no device).
// Build: cl /nologo /EHsc /std:c++17 /DMESON_NO_DRAW /I..\src meson.cpp ..\src\meson.cpp
#include "meson.hpp"

#include <cmath>
#include <cstdio>
#include <vector>

using namespace vr::meson;

static int g_failures = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_failures; std::printf("FAIL %s:%d ", __FILE__, __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

// A box-ish gun body: z 0..80, x -4..4, y 0..10, with a fin below the rear.
static std::vector<float> Body(float dx, float dy, float dz)
{
    std::vector<float> v;
    for (int iz = 0; iz <= 80; iz += 2)
        for (int ix = -4; ix <= 4; ix += 2)
            for (int iy = 0; iy <= 10; iy += 2) {
                const bool surface = ix == -4 || ix == 4 || iy == 0 || iy == 10;
                if (!surface) continue;
                v.insert(v.end(), {ix + dx, iy + dy, iz + dz});
            }
    return v;
}

int main()
{
    // Fit: the underside under the handle lands just inside the grip's top.
    {
        const auto body = Body(-3.f, -20.f, -10.f);   // native pose relative to the grip anchor
        Settings s;
        Fit fit;
        CHECK(Solve(body.data(), body.size() / 3, s, fit), "solve");
        float top[3];
        GripTop(top);
        const float zA = -10.f + s.along * 80.f;
        CHECK(std::fabs(fit.attach[2] - zA) < .01f, "attach z %.2f vs %.2f", fit.attach[2], zA);
        CHECK(std::fabs(fit.attach[1] - -20.f) < .01f, "underside y %.2f", fit.attach[1]);
        CHECK(std::fabs(fit.attach[0] - -3.f) < .01f, "centre x %.2f", fit.attach[0]);
        const float seated[3] = {fit.attach[0] + fit.shift[0], fit.attach[1] + fit.shift[1], fit.attach[2] + fit.shift[2]};
        CHECK(std::fabs(seated[0] - top[0]) < .01f && std::fabs(seated[2] - top[2]) < .01f, "seated xz");
        CHECK(std::fabs(seated[1] - (top[1] - kBury)) < .01f, "seated y %.2f vs %.2f", seated[1], top[1] - kBury);
        CHECK(std::fabs(fit.length - 80.f) < .01f, "length %.1f", fit.length);
        const float ahead = fit.support[2] - seated[2];
        CHECK(std::fabs(ahead - s.supportAhead) < .01f, "support ahead %.2f", ahead);
        CHECK(std::fabs(fit.support[1] - seated[1]) < .01f, "support on the same flat underside");
        CHECK(fit.supportHalfWidth > 3.9f && fit.supportHalfWidth < 4.1f, "half width %.2f", fit.supportHalfWidth);
        // The user's nudge is added as is.
        s.extraShift[1] = 1.5f;
        Fit nudged;
        CHECK(Solve(body.data(), body.size() / 3, s, nudged) && std::fabs(nudged.shift[1] - fit.shift[1] - 1.5f) < .01f, "nudge");
        // Support never runs off the front.
        s.supportAhead = 200.f;
        CHECK(Solve(body.data(), body.size() / 3, s, nudged) && nudged.support[2] - nudged.shift[2] <= 70.f + .01f, "support clamp");
    }
    // Rejects nonsense.
    {
        Fit fit;
        Settings s;
        const float tiny[] = {0, 0, 0, 1, 1, 1};
        CHECK(!Solve(tiny, 2, s, fit) && !fit.valid, "tiny");
        auto body = Body(0, 0, 0);
        body[4] = NAN;
        CHECK(!Solve(body.data(), body.size() / 3, s, fit), "nan");
    }
    // Learner: locks only after 12 settled idle frames, from the previous frame's points.
    {
        Learner learner;
        const auto body = Body(0, 0, 0);
        const float bone[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
        const float offset[3] = {0, 0, 0};
        Settings s;
        int lockedAt = -1;
        for (unsigned f = 1; f < 40 && lockedAt < 0; ++f) {
            const bool idle = f > 5;
            if (learner.Note(7, f, idle, true, bone, body.data(), body.size() / 3, offset, s)) lockedAt = int(f);
        }
        CHECK(lockedAt == 18, "locked at frame %d", lockedAt);
        CHECK(learner.locked && learner.fit.valid, "locked");
        // A new weapon item starts over.
        learner.Note(8, 50, true, true, bone, body.data(), body.size() / 3, offset, s);
        CHECK(!learner.locked && learner.weapon == 8, "reset on new item");
        // Bone transform and gun offset are applied: a camera point p lands at p - offset.
        Learner moved;
        const float shifted[12] = {1, 0, 0, 10, 0, 1, 0, 20, 0, 0, 1, 30};
        const float gun[3] = {-14, -16, 28};
        for (unsigned f = 1; f < 40 && !moved.locked; ++f)
            moved.Note(1, f, true, true, shifted, body.data(), body.size() / 3, gun, s);
        Fit direct;
        auto expect = Body(10 + 14, 20 + 16, 30 - 28);
        Solve(expect.data(), expect.size() / 3, s, direct);
        CHECK(moved.locked && std::fabs(moved.fit.shift[1] - direct.shift[1]) < .01f &&
              std::fabs(moved.fit.shift[2] - direct.shift[2]) < .01f, "learner transform");
    }
    // Mesh: closed-ish, finite, normals unit, and inside the recorded fingers.
    {
        const auto& mesh = HandleMesh();
        CHECK(mesh.size() % 3 == 0 && mesh.size() > 900, "mesh size %zu", mesh.size());
        float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};
        int glow = 0;
        for (const auto& v : mesh) {
            const float n = std::sqrt(v.n[0] * v.n[0] + v.n[1] * v.n[1] + v.n[2] * v.n[2]);
            CHECK(std::isfinite(v.p[0] + v.p[1] + v.p[2]) && std::fabs(n - 1.f) < .02f, "vertex");
            for (int k = 0; k < 3; ++k) { lo[k] = std::fmin(lo[k], v.p[k]); hi[k] = std::fmax(hi[k], v.p[k]); }
            glow += v.glow;
        }
        CHECK(glow > 0 && glow < int(mesh.size()) / 3, "glow share %d", glow);
        std::printf("handle bounds x %.2f..%.2f y %.2f..%.2f z %.2f..%.2f, %zu triangles\n",
                    lo[0], hi[0], lo[1], hi[1], lo[2], hi[2], mesh.size() / 3);
        // The template's knuckles (x -4) and thumb (x +0.5) bracket the grip in X.
        CHECK(lo[0] > -4.0f + .2f && hi[0] < .9f, "grip between palm/knuckles and thumb in X (%.2f..%.2f)", lo[0], hi[0]);
        // Grip front sits behind the fingertips' middle phalanges (z ~6) at the index row.
        // and the back of the grip in front of the heel of the palm (z -5.7).
        CHECK(lo[2] > -5.7f, "grip back behind the palm heel: %.2f", lo[2]);
        // The palm bone (-3.6, -1.2, -4.6) must be outside the grip.
        const float palm[3] = {-3.6f, -1.2f, -4.6f};
        float d[3];
        for (int k = 0; k < 3; ++k) d[k] = palm[k] - kGripCentre[k];
        const float along = d[1] * kGripUp[1] + d[2] * kGripUp[2];
        const float fwd = d[2] * kGripUp[1] - d[1] * kGripUp[2];
        CHECK(std::fabs(d[0]) > 1.45f || std::fabs(fwd) > 2.95f, "palm outside (%.2f across, %.2f fwd, %.2f along)", d[0], fwd, along);
    }
    // The extra rake keeps the grip top in place and leans the grip forward 12 degrees.
    {
        float turn[16], top[3];
        GripTurn(turn);
        GripTop(top);
        float moved[3], up[3];
        for (int j = 0; j < 3; ++j) {
            moved[j] = top[0] * turn[j] + top[1] * turn[4 + j] + top[2] * turn[8 + j] + turn[12 + j];
            up[j] = kGripUp[0] * turn[j] + kGripUp[1] * turn[4 + j] + kGripUp[2] * turn[8 + j];
        }
        CHECK(std::fabs(moved[0] - top[0]) + std::fabs(moved[1] - top[1]) + std::fabs(moved[2] - top[2]) < 1e-4f, "pivot");
        const float rake = std::atan2(up[2], up[1]) * 57.29578f;
        CHECK(std::fabs(rake - (13.3f + kExtraRakeDeg)) < .5f && up[0] == 0.f, "rake %.1f", rake);
    }
    std::printf(g_failures ? "meson: %d failure(s)\n" : "meson: fit, learner and handle mesh OK\n", g_failures);
    return g_failures ? 1 : 0;
}
