#pragma once
#include <d3d9.h>
#include <algorithm>
#include <cmath>

namespace vr::items {

// Keep pistol and SMP magazines upright in the tracked hand (+Y up,
// +Z forward). Use one frame for the rendered model, grasp and guide.
inline D3DMATRIX MagazineFrame(const D3DMATRIX& hand,const float size[3],bool clip=true)
{
    // Keep the previous centre and lift so the familiar insertion gesture
    // still reaches the guide. Only the shotgun bundle uses the tilted axes.
    constexpr float rad=.01745329252f;
    const float s=std::sin(43*rad), c=std::cos(43*rad);
    const float t=std::sin(14*rad), u=std::cos(14*rad);
    const float a=std::sin(54*rad), b=std::cos(54*rad);
    D3DMATRIX m{};
    for(int k=0;k<3;++k) {
        const float across=c*hand.m[0][k]+s*hand.m[1][k];
        const float upright=c*hand.m[1][k]-s*hand.m[0][k];
        const float depth=t*upright+u*hand.m[2][k];
        m.m[0][k]=b*across-a*depth;
        m.m[1][k]=u*upright-t*hand.m[2][k];
        m.m[2][k]=a*across+b*depth;
        // Keep the lower third between the fingers as the model gets longer.
        m.m[3][k]=hand.m[3][k]+1.5f*hand.m[0][k]-2.f*hand.m[1][k]-3.25f*hand.m[2][k]
            +(.5f*size[1]-4.f)*m.m[1][k];
    }
    m._44=1;
    if (clip) for(int k=0;k<3;++k) {
        m.m[3][k]+=2.54f*hand.m[1][k];
        for(int row=0;row<3;++row) m.m[row][k]=hand.m[row][k];
    }
    return m;
}

// v0.1.131 (user: loading the shotgun, the left arm bends in a strange way): the
// tilted frame above put the glove's wrist in front of the controller, fingers
// pointing back at you, so the arm had to fold around to reach it. Here the hand
// is where the real one is: fingers ahead, palm facing in and a little up, thumb
// on top, with the shells lying across it. The glove takes its place from this
// frame (stereo.cpp MagazinePose::Build, `hold` for the bundle), so it is solved
// backwards from the palm wanted.
inline D3DMATRIX ShellFrame(const D3DMATRIX& hand,const float size[3])
{
    constexpr float ahead[3]={-.10f,0.f,.995f}, facing[3]={-.90f,.436f,0.f}, palm[3]={.8f,-1.5f,-7.5f};
    const float spread=std::clamp((size[2]-3.6f)/8.f,0.f,1.f);
    const float s=.5f+.26f*spread, c=std::sqrt(1.f-s*s);
    const float hold[3]={-.5f*size[0]-2.2f,-.5f*size[1]+.7f+spread,.2f+.5f*spread};
    float n[3], f[3], t[3], axis[3][3], dot=0, nn=0, ff=0;
    for (int k=0;k<3;++k) ff+=ahead[k]*ahead[k];
    for (int k=0;k<3;++k) { f[k]=ahead[k]/std::sqrt(ff); dot+=facing[k]*f[k]; }
    for (int k=0;k<3;++k) { n[k]=facing[k]-dot*f[k]; nn+=n[k]*n[k]; }
    for (float& v:n) v/=std::sqrt(nn);
    for (int k=0;k<3;++k) t[k]=n[(k+1)%3]*f[(k+2)%3]-n[(k+2)%3]*f[(k+1)%3];   // the thumb's side
    for (int k=0;k<3;++k) { axis[0][k]=n[k]; axis[1][k]=s*t[k]+c*f[k]; axis[2][k]=c*t[k]-s*f[k]; }
    D3DMATRIX m{};
    for (int k=0;k<3;++k) {
        for (int r=0;r<3;++r) for (int j=0;j<3;++j) m.m[r][k]+=axis[r][j]*hand.m[j][k];
        m.m[3][k]=hand.m[3][k];
        for (int j=0;j<3;++j) {
            float at=palm[j];
            for (int r=0;r<3;++r) at-=hold[r]*axis[r][j];
            m.m[3][k]+=at*hand.m[j][k];
        }
    }
    m._44=1;
    return m;
}

// Desert Eagle: the glove keeps the place it had with the diagonal clip, and
// the clip alone turns 90 deg to stand straight out of the palm (an upside-
// down T: palm = bar, clip = stem), its base a little up toward the fingers,
// top toward the gun, bullet facing the finger side, leaning kPistolClipLean
// toward the fingers. Palm frame (glove): X thumb side, Y out of the palm,
// Z along the fingers. kPistolPalmHold is the glove's palm in the old clip's
// turned-around frame, the same numbers stereo.cpp MagazinePose::Build uses
// for the pistol (row 3 = -width-2.2, bottom+.7, .2 with width 1.3,
// bottom -8.54). Returns the clip in the old (diagonal) clip frame.
constexpr float kPistolClipLean=15.f;               // deg, top toward the fingers
constexpr float kPistolClipBase[3]={.3f,1.9f,2.f};  // base plate centre in the palm frame
inline void PistolPalmHold(float hold[4][3])
{
    const float s=.65f, c=std::sqrt(1.f-s*s);
    const float h[4][3]={{0,s,c},{1,0,0},{0,c,-s},{-3.5f,-7.84f,.2f}};
    for (int r=0;r<4;++r) for (int k=0;k<3;++k) hold[r][k]=h[r][k];
}
// Palm-frame point or direction -> old clip frame (mag X across, Y up, Z forward).
inline void PistolPalmToClip(const float p[3],bool point,float out[3])
{
    float hold[4][3];
    PistolPalmHold(hold);
    for (int k=0;k<3;++k) {
        float g=p[0]*hold[0][k]+p[1]*hold[1][k]+p[2]*hold[2][k]+(point ? hold[3][k] : 0.f);
        out[k]=k==1 ? g : -g;   // the glove's frame is the clip's turned 180 deg about Y
    }
}
inline D3DMATRIX PistolClipInMag()
{
    const float a=kPistolClipLean*.01745329252f, ls=std::sin(a), lc=std::cos(a);
    const float axes[3][3]={{1,0,0},{0,lc,ls},{0,-ls,lc}};
    const float centre[3]={kPistolClipBase[0],kPistolClipBase[1]+6.f*lc,kPistolClipBase[2]+6.f*ls};
    D3DMATRIX m{};
    for (int r=0;r<3;++r) PistolPalmToClip(axes[r],false,m.m[r]);
    PistolPalmToClip(centre,true,m.m[3]);
    m._44=1;
    return m;
}

// Choose the grip once on pickup. A turned-over controller can reverse
// either axis at the belt. Keep the centre and use a proper rotation for
// the model, saved glove and insertion guide as the wrist moves afterwards.
struct MagazineGrip
{
    float up=1.f, forward=1.f;

    void Grab(const D3DMATRIX& hand,const D3DMATRIX& reference)
    {
        auto sign=[&](int row) {
            float alignment=0;
            for (int k=0;k<3;++k) alignment+=hand.m[row][k]*reference.m[row][k];
            // Leave a sideways or downward reach alone.
            return alignment<-.5f ? -1.f : 1.f;
        };
        up=sign(1);
        forward=sign(2);
    }

    D3DMATRIX Frame(const D3DMATRIX& hand,const float size[3]) const
    {
        auto m=MagazineFrame(hand,size);
        for (int k=0;k<3;++k) {
            m.m[0][k]*=up*forward;
            m.m[1][k]*=up;
            m.m[2][k]*=forward;
        }
        return m;
    }
};

// Shared OpenXR LOCAL belt frame. Keep the existing magazine anchor and
// yaw dead zone. Both sides now turn together even after changing items.
struct Belt
{
    bool valid=false;
    float yaw=0;
    D3DMATRIX At(const float head[3],float look,bool left)
    {
        if (!valid) { yaw=look; valid=true; }
        const float d=std::remainder(look-yaw,6.2831853f);
        yaw+=d-std::clamp(d,-.6f,.6f);
        const float c=std::cos(yaw),s=std::sin(yaw);
        const float x=left ? 20.f : -20.f;
        D3DMATRIX m{};
        m._11=c; m._13=-s; m._22=1; m._31=s; m._33=c;
        m._41=head[0]+x*c+4.f*s;
        m._42=head[1]-60.f;
        m._43=head[2]-x*s+4.f*c;
        m._44=1;
        return m;
    }
};

// All directions below are in the glove's local frame. The model's Y
// axis follows the diagonal from the heel toward the thumb/index gap.
inline void PalmPose(int hand,const float surface[3],const float out[3],const float fingers[3],
                     float centre[3],float facing[3],float up[3])
{
    for (int k=0;k<3;++k)
    {
        const int i=(k+1)%3,j=(k+2)%3;
        const float thumb=(hand ? 1.f : -1.f)*(fingers[i]*out[j]-fingers[j]*out[i]);
        facing[k]=out[k];
        up[k]=.8f*fingers[k]+.6f*thumb;
        centre[k]=surface[k]+3.45f*out[k]+2.f*fingers[k]+.8f*thumb;
    }
}

// Left face of the displayed SMP. A side approach gets a forgiving
// fore/aft extent. The lower support zone is never resized or moved.
inline bool LeverHit(const float point[3],const float at[3])
{
    const float x=point[0]-at[0], y=point[1]-at[1], z=point[2]-at[2];
    return x>=-7.f && y>=-4.5f && x*x/169.f+y*y/100.f+z*z/196.f<=1.f;
}

inline bool LeverContact(const float palm[3],const float controller[3],const float at[3])
{
    return controller[1]>=at[1]-6.f && (LeverHit(palm,at) || LeverHit(controller,at));
}

struct Lever
{
    static constexpr float travel=7.f;
    float startZ=0,offset=0;
    bool latched=false,full=false;
    bool Busy() const { return latched || offset>0 || full; }
    void Grab(float z) { startZ=z; offset=0; latched=true; full=false; }
    bool Drag(float z)
    {
        if (!latched || !std::isfinite(z)) return false;
        const float pull=startZ-z;
        offset=std::clamp(pull+std::max(0.f,pull-4.f),0.f,travel);
        if (offset<travel || full) return false;
        full=true;
        return true;
    }
    // Return on release only. Report a completed cycle exactly once.
    bool Release(float dt)
    {
        latched=false;
        offset=std::max(0.f,offset-90.f*dt);
        if (offset>0) return false;
        const bool done=full;
        *this={};
        return done;
    }
};
}
