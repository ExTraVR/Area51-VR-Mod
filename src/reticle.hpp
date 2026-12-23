#pragma once
#include <d3d9.h>

namespace vr::sight {
struct LaserVertex
{
    float x, y, z, rhw;
    DWORD color;
};

// The sniper and shotguns can be equipped before the first live SMP frame.
enum class Reticle { None, Live, Rifle, Diamond };
inline Reticle ChooseReticle(bool useRifleStyle,bool rifleReady,bool live)
{
    if (useRifleStyle) return rifleReady ? Reticle::Rifle : Reticle::Diamond;
    return live ? Reticle::Live : Reticle::None;
}

// The mutant crosshair (hud_Reticle.cpp:286, HUD_reticle_mutation.xbmp): one
// claw bitmap drawn four times around the centre, mirrored into each quadrant
// so the claw tips meet in an X. halfX / halfY: one quadrant's size in pixels.
// Share the lock colour and size across the two renders of one XR frame.
struct MutantX
{
    long long display=0;
    bool locked=false;
    void Update(long long time,bool target) {
        if (!time || time!=display) { display=time; locked=target; }
    }
    float HalfDegrees() const { return locked ? 1.32f : 1.f; }
};
struct ClawVertex
{
    float x, y, z, rhw;
    DWORD color;
    float u, v;
};
inline void MutantClaws(ClawVertex (&v)[24], float cx, float cy, float halfX, float halfY, DWORD tint)
{
    int n = 0;
    for (int q = 0; q < 4; ++q)
    {
        const bool right = (q & 1) != 0, down = (q & 2) != 0;
        // Screen corners of the quadrant: the centre is always one corner.
        const float x0 = right ? cx : cx - halfX, x1 = right ? cx + halfX : cx;
        const float y0 = down ? cy : cy - halfY, y1 = down ? cy + halfY : cy;
        // Top-left quadrant shows the bitmap as stored (claw tip at its bottom-right);
        // the others mirror it so every tip points at the centre.
        const float u0 = right ? 1.f : 0.f, u1 = 1.f - u0;
        const float v0 = down ? 1.f : 0.f, v1 = 1.f - v0;
        const ClawVertex a{ x0 - .5f, y0 - .5f, 0, 1, tint, u0, v0 }, b{ x1 - .5f, y0 - .5f, 0, 1, tint, u1, v0 },
                         c{ x0 - .5f, y1 - .5f, 0, 1, tint, u0, v1 }, d{ x1 - .5f, y1 - .5f, 0, 1, tint, u1, v1 };
        v[n++] = a; v[n++] = b; v[n++] = c;
        v[n++] = c; v[n++] = b; v[n++] = d;
    }
}

inline void Diamond(LaserVertex (&edges)[16],float cx,float cy,float x,float y,DWORD tint)
{
    int n=0;
    for (int i=0;i<4;++i) {
        const float u=float((i==0)-(i==2)), w=float((i==1)-(i==3));
        for (int sign=-1;sign<=1;sign+=2) {
            edges[n++]={cx+u*x,cy+w*y,0,1,tint};
            edges[n++]={cx+(.66f*u+.34f*sign*w)*x,cy+(.66f*w-.34f*sign*u)*y,0,1,tint};
        }
    }
}
} // namespace vr::sight
