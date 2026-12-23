#pragma once
#include <d3d9.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vr::scope {

enum class Weapon { None, Sniper, Smp };
inline constexpr float kSmpBaseZoom=1.5f, kSmpGripZoom=3.f;

// ILLUMIN RESOURCE.000, WPN_SNI_BINDPOSE.SKINGEOM at 16485936.
// Same indexed XYZ hash as AnalyseDraw. The lens and the rigid housing
// share bone 0. Some game passes skip the two transparent lens lists.
inline bool IsLensRig(uint32_t hash, unsigned vertices, unsigned triangles)
{
    return (hash==0x3e514ce4 && vertices==25 && triangles==36) ||
           (hash==0xbde0a263 && vertices==13 && triangles==12) ||
           (hash==0x51a3038c && vertices==213 && triangles==279) ||
           (hash==0x5e55f886 && vertices==192 && triangles==249) ||
           (hash==0xf45d88c7 && vertices==1260 && triangles==1562) ||
           (hash==0xd950a3f5 && vertices==228 && triangles==390);
}

// ILLUMIN WPN_SNI_BINDPOSE submesh 0 -> material 6 -> texture 14.
// The PC game leaves the red SCOPE_MATERIAL bitmap on this inner disc.
// Submesh 1 (13/12) is the separate green glass overlay.
inline bool RedDisc(bool matchedRig,unsigned vertices,unsigned triangles)
{
    return matchedRig && vertices==25 && triangles==36;
}

// The 13-vertex overlay at asset offset 4276 has its centre at vertex 2
// and a 2.204 cm perimeter at z=7.992. Stay just inside the visible rim.
// The draw uploads three float4 rows. Output rows are right, down, forward.
inline D3DMATRIX FromBone(const float bone[12],float height=19.39445f,float depth=7.992f)
{
    D3DMATRIX m{};
    for(int j=0;j<3;++j) {
        const float* b=bone+4*j;
        m.m[0][j]=b[0];
        m.m[1][j]=-b[1];
        m.m[2][j]=-b[2];
        m.m[3][j]=b[3]+height*b[1]+depth*b[2];
    }
    m._44=1.f;
    return m;
}

// HOTZONE WPN_SMP_BINDPOSE submesh 1 (13/12, hash 4188617B),
// vertex 0 of the stock overlay. It shares bone 0 with the 1194/1206 receiver.
inline D3DMATRIX SmpFromBone(const float bone[12]) { return FromBone(bone,18.96498f,-.319953f); }

// A circular opening in headset angles. Calculate proximity before perspective
// division so moving the glass up to the eye never crosses a near-plane cutoff.
inline constexpr float kField=.72f;
inline float Smooth(float t)
{
    t=std::clamp(t,0.f,1.f);
    return t*t*(3.f-2.f*t);
}
inline bool ValidBasis(const D3DMATRIX& m)
{
    for (int i=0;i<3;++i) {
        const float* a=m.m[i];
        const float len=a[0]*a[0]+a[1]*a[1]+a[2]*a[2];
        if (!(len>.90f && len<1.10f && std::isfinite(m.m[3][i]))) return false;
    }
    return true;
}
// Eye-to-lens distance (cm) that closes an open view. It fades over the last 5.
// v0.1.122 (user, Dec 21): the SMG lets go 7 cm later than the sniper.
inline constexpr float kSniperExit=20.f, kSmpExit=27.f;
inline float ExitDistance(Weapon weapon) { return weapon==Weapon::Smp ? kSmpExit : kSniperExit; }
// Fresh approach: the view starts to open at this distance and is full 5 cm closer.
// v0.1.128 (user, Dec 21): the SMG had to come too close to the eye.
inline constexpr float kSniperEnter=12.f, kSmpEnter=18.f;
inline constexpr float kSniperEnterSide=4.f, kSmpEnterSide=5.f;   // cm off the optic's axis
inline float NearEye(const D3DMATRIX& m,bool engaged=false,Weapon weapon=Weapon::Sniper)
{
    if (!ValidBasis(m) || !(m._33>.80f)) return 0;
    const auto along=[&](int i) {
        return m._41*m.m[i][0]+m._42*m.m[i][1]+m._43*m.m[i][2];
    };
    const float d=along(2), lateral=std::hypot(along(0),along(1));
    const float nearSide=engaged ? 1.f : (d+14.f)/4.f;
    // Halfway between 18/11 and 6/3 cm. Passing through the glass
    // keeps the image open. Relax lateral alignment once acquired.
    // beta v0.1.26 (user, Dec 18: make the scope stickier): once engaged it
    // stays fully open out to 15 cm and only closes by 20 cm, so small head
    // moves back and forth keep the view; entering still needs 12 / 7 cm.
    const float exitAt=engaged ? ExitDistance(weapon) : weapon==Weapon::Smp ? kSmpEnter : kSniperEnter;   // (not "far": a windows.h macro)
    // v0.1.27 (user, Dec 18): once engaged, pushing the scope into (or past)
    // the face never fades the view; only the 14 cm limit for a fresh approach.
    return Smooth((std::min)({(exitAt-d)/5.f,nearSide,
                              ((engaged ? 5.5f : weapon==Weapon::Smp ? kSmpEnterSide : kSniperEnterSide)-lateral)/1.5f,(m._33-.80f)/.13f}));
}

// Keep the whole squeeze even if the user lowers the model before releasing.
// A missing sample is never a release and a wheel squeeze cannot become zoom.
struct ZoomGrip {
    bool down=false,claimed=false,boosted=false;
    bool Update(bool eligible,bool valid,bool pressed,bool toggle=true)
    {
        if (valid) {
            if (!pressed) claimed=false;
            else if (!down) {
                claimed=eligible;
                if (claimed && toggle) boosted=!boosted;
            }
            down=pressed;
        }
        return claimed;
    }
};

struct Point { float x,y,w; };
struct View {
    D3DMATRIX lens{},projection{};
    float width=0,height=0,alpha=0;
    Point centre{};
    bool scoped=false;

    // Centre each eye on the same forward direction, allowing asymmetric
    // projections and non-square pixel densities in the game back buffer.
    bool Open(const D3DMATRIX& proj,float w,float h,float amount)
    {
        if (!(amount>.01f && w>0 && h>0 && proj._11<0 && proj._22>0 && proj._34==1.f &&
              std::fabs(proj._31)<1 && std::fabs(proj._32)<1)) return false;
        scoped=true;
        projection=proj; width=w; height=h; alpha=amount;
        centre={.5f*w*(1.f+proj._31),.5f*h*(1.f-proj._32),1.f};
        return true;
    }

    // Project the physical disc, including oblique views, headset asymmetry
    // and the different X and Y pixel densities of the stretched eye image.
    Point Project(float x,float y) const
    {
        if (scoped) return {centre.x-.5f*width*projection._11*kField*x,
                            centre.y+.5f*height*projection._22*kField*y,1.f};
        constexpr float radius=2.09f;
        float p[3];
        for(int j=0;j<3;++j)
            p[j]=lens.m[3][j]+radius*(x*lens.m[0][j]+y*lens.m[1][j]);
        return {width*.5f*(1.f+projection._31+projection._11*p[0]/p[2]),
                height*.5f*(1.f-projection._32-projection._22*p[1]/p[2]),p[2]};
    }

    bool Locate(const D3DMATRIX& eyeLens,const D3DMATRIX& proj,float w,float h)
    {
        scoped=false;
        alpha=0;
        if (!(w>0 && h>0 && eyeLens._43>5.f && eyeLens._43<48.f &&
              proj._11<0 && proj._22>0 && proj._34==1.f)) return false;
        if (!ValidBasis(eyeLens)) return false;
        // Only the eye behind the glass should see a live picture.
        const auto along=[&](int i) {
            return eyeLens._41*eyeLens.m[i][0]+eyeLens._42*eyeLens.m[i][1]+eyeLens._43*eyeLens.m[i][2];
        };
        const float d=along(2), x=along(0), y=along(1);
        const float offset=std::sqrt(x*x+y*y);
        if (!(d>5.f && d<48.f && offset<3.0f && eyeLens._33>.76f)) return false;
        lens=eyeLens; projection=proj; width=w; height=h;
        centre=Project(0,0);
        if (!(centre.x>=0 && centre.x<w && centre.y>=0 && centre.y<h)) return false;
        const float a=std::clamp((std::min)({(d-5.f)/3.f,(48.f-d)/10.f,(3.f-offset)/1.45f}),0.f,1.f);
        alpha=a*a*(3.f-2.f*a);
        return alpha>.01f;
    }
};

// Crop the scene around the same projected direction as the normal VR
// crosshair. Keep subpixel aiming coordinates when rounding the copy box.
struct Crop {
    RECT rect{};
    float x=0,y=0;
    bool Set(const D3DMATRIX& clip,const float dir[3],int w,int h,float spanX=.25f,float spanY=.25f)
    {
        auto axis=[&](int j){return dir[0]*clip.m[0][j]+dir[1]*clip.m[1][j]+dir[2]*clip.m[2][j];};
        const float z=axis(3);
        if (!(z>.01f && w>=128 && h>=128)) return false;
        x=.5f*w*(1.f+axis(0)/z);
        y=.5f*h*(1.f-axis(1)/z);
        if (!(x>=0 && x<w && y>=0 && y<h)) return false;
        // Retain enough pixels for the complete magnified opening. Quantise
        // the size so tiny changes in FOV cannot churn render targets.
        auto size=[](int side,float span) {
            if (!(span>.25f)) return side/4;
            return (std::min)(side,(int(side*(std::min)(span,1.f))+35)&~31);
        };
        const int cw=size(w,spanX),ch=size(h,spanY);
        const int left=std::clamp(int(x)-cw/2,0,w-cw), top=std::clamp(int(y)-ch/2,0,h-ch);
        rect={left,top,left+cw,top+ch};
        return true;
    }
    bool Sample(Point p,Point centre,float zoom,float& u,float& v) const
    {
        u=(x-rect.left+(p.x-centre.x)/zoom)/(rect.right-rect.left);
        v=(y-rect.top+(p.y-centre.y)/zoom)/(rect.bottom-rect.top);
        return u>=0 && u<=1 && v>=0 && v<=1;
    }
};
} // namespace vr::scope
