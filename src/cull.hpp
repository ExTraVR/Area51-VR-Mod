#pragma once

#include <d3d9.h>

// Wider culling for VR.
//
// The game culls with its own 60 x 36 degree camera frustum, so geometry at
// the edges of the headset's much wider view was never drawn. Per frame,
// RenderGame (main.cpp:888-899) does:
//
//     g_View = rView0;                    // the player's camera
//     eng_SetView( g_View );              // s.View = g_View; SetTransform(VIEW, &s.View.m_W2V),
//                                         //                  SetTransform(PROJECTION, &s.View.m_V2C)
//     g_ObjMgr.Render( TRUE, g_View, … ); // culls with g_View's frustum
//
// The SetTransform pointers point into s.View, which shows the retail layout of
// the `view` class (e_View.hpp:289-324). g_View is found once by its contents
// (a byte-identical copy of s.View in the exe's data). Then, between
// eng_SetView and the culling, g_View's field of view and viewport are
// enlarged together: the frustum covers the headset, but the screen-space
// "distance" used for level of detail stays the same.
namespace vr::cull {

// A movie uses the scripted lens. Allow 5 cm per eye at full depth
// (the maximum in CinemaEyeOffset) plus a margin for camera filtering
// and movement between the game's two frames. Never widen past the HMD.
inline float FilmTangent(float lens, float headset, float nearCm, float depth, bool horizontal)
{
    if (!(nearCm >= 1.f && nearCm < 10000.f)) return headset;
    const float closest = nearCm < 50.f ? nearCm : 50.f; // minimum convergence distance
    const float needed = lens + .25f + (horizontal ? 5.f * depth / closest : 0.f);
    return needed < headset ? needed : headset;
}

// From the SetTransform hook, before the call is passed on.
void OnSetTransform(D3DTRANSFORMSTATETYPE state, const D3DMATRIX* matrix);

// Required half-angle tangent (both axes) of the culling frustum: set from
// the eye FOVs (SetEyePoses).
void SetRequiredTangent(float tangent);

void LogStats();

} // namespace vr::cull
