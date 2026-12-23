#pragma once
#include <d3d9.h>
#include <cmath>

namespace vr::mutant_overlay {
// hud_MutantVision.cpp:47: while the player is mutated, the game switches to
// a second camera at (0, 425, 0) looking straight down (radian3(R_90,0,0),
// s_MutantOverlayHeight) and draws a particle effect at the world origin. On a
// flat screen that fills the screen as a tint; in the headset it is a large
// white ball in front of the face (One of Them, 2026-12-14), because the VR
// view and projection were applied to it. From that VIEW until the game
// restores its own camera, the game's own matrices and draws pass through
// untouched, so the pulsing filter covers each eye's view as on a flat screen.
inline bool IsOverlayView(const D3DMATRIX& view)
{
    // Camera position from the inverse rigid view (engine centimetres).
    float p[3];
    for (int i = 0; i < 3; ++i)
        p[i] = -(view._41 * view.m[i][0] + view._42 * view.m[i][1] + view._43 * view.m[i][2]);
    // View Z (line of sight) in world space is the matrix's third column.
    const float lookY = view.m[1][2];
    return std::fabs(p[0]) < 1.f && std::fabs(p[1] - 425.f) < 1.f && std::fabs(p[2]) < 1.f &&
           std::fabs(lookY) > .99f;
}

inline bool IsIdentityView(const D3DMATRIX& v)
{
    return v._41 == 0 && v._42 == 0 && v._43 == 0 && v._11 == 1 && v._22 == 1 && v._33 == 1;
}

// The flat game showed this camera on a 16:9 screen (X FOV 60, Y FOV ~36).
// An eye image is much taller, so the same projection also showed the
// effect's top and bottom that no monitor ever did (2026-12-14: two large
// white patches at the bottom of the view). Zoom Y back to the 16:9 framing
// so each eye sees exactly what the monitor showed. Returns false if the
// projection already frames 16:9 or less.
inline bool FlatFraming(D3DMATRIX& projection, float aspect = 16.f / 9.f)
{
    const float w = std::fabs(projection._11), h = std::fabs(projection._22);
    if (w <= 0.f || h >= w * aspect) return false;
    projection._22 = (projection._22 < 0.f ? -1.f : 1.f) * w * aspect;
    return true;
}

// The effect's sprite emitter (HUD_MUTATIONBORDER.FXO: cloud puffs rising
// toward the camera) goes through platform_Render3dSprites (pc_Render.cpp:1273),
// which builds the quads in view space and sets WORLD = the camera's V2W, so
// WORLD's translation is the overlay camera itself. The cylinders and the big
// sprite use the effect's own L2W at the origin, or identity.
inline bool IsCameraWorld(const D3DMATRIX& world)
{
    return std::fabs(world._41) < 1.f && std::fabs(world._42 - 425.f) < 1.f && std::fabs(world._43) < 1.f;
}

struct Pass {
    bool active = false;
    bool cameraWorld = false;   // the current WORLD is the overlay camera's (emitter sprites)
    unsigned long skipped = 0;
    // In-view sprites temporarily reset VIEW to identity: they belong to the
    // overlay. Any other camera ends it.
    void View(const D3DMATRIX& view)
    {
        if (active && IsIdentityView(view)) return;
        const bool was = active;
        active = IsOverlayView(view);
        if (active != was) cameraWorld = false;
    }
    void World(const D3DMATRIX& world) { if (active) cameraWorld = IsCameraWorld(world); }
    // The 2026-12-14 report: two white mushroom-cloud shapes at the bottom of the view.
    bool HideDraw(bool keepClouds) const { return active && cameraWorld && !keepClouds; }
};
}
