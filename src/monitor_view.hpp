#pragma once
#include <d3d9.h>
#include <cmath>
#include <cstring>

namespace vr::monitor {
// BLUE_MONITORS_PIP_LG_000. Each layer has its own 3x3 grid. The
// video centre is 18.15 cm forward of the border. Keep the original
// UVs and edge trim, with just enough separation to order the layers.
struct Vertex { float x,y,z,nx,ny,nz; DWORD color; float u,v; };
static_assert(sizeof(Vertex)==36);
// The PC hallway display uses a translucent 5 x 5 grid. The actor behind
// the noise material is rendered as part of the world, so it has depth.
constexpr int kCrayNoise=4;
constexpr int kCrayVideo=5;
constexpr int kSecurity=6;
constexpr int kHallLayer=kSecurity+4;

// RO_PIP_MONITOR_F01[_FLIPPED]_BIND. Both versions use one bone per
// corner. Only the video quad has this depth and full-range UVs. Leave
// its animated frame, glass, static and back face alone.
constexpr UINT kSkinStride=48;
inline bool CrayVideo(const BYTE* data, UINT bytes)
{
    if (!data || bytes!=4*kSkinStride) return false;
    unsigned mask=0;
    int orientation=-1;
    for (int i=0;i<4;++i) {
        float v[12];
        std::memcpy(v,data+i*kSkinStride,sizeof v);
        const int right=v[0]>0, bottom=v[1]<-350.f;
        const int flip=(v[8]>.5f)!=right;
        if (i && flip!=orientation) return false;
        orientation=flip;
        if (!(std::fabs(std::fabs(v[0])-130.f)<.03f &&
              std::fabs(v[1]+(bottom ? 411.917f : 281.924f))<.02f &&
              std::fabs(v[2]+126.467f)<.02f && std::fabs(v[6]+1.f)<.01f &&
              std::fabs(v[8]-(right^flip))<.01f && std::fabs(v[9]-bottom)<.01f &&
              std::fabs(v[10]-1.f)<.01f && std::fabs(v[11])<.01f)) return false;
        mask|=1u<<(2*bottom+right);
    }
    return mask==15;
}
struct HallBounds { float left,bottom; };
inline constexpr HallBounds hallBounds[]={{46.3182f,-215.6178f},{-200.f,-200.f}};
inline int HallScreen(const BYTE* data, UINT bytes)
{
    if (!data || bytes != 25*sizeof(Vertex)) return -1;
    Vertex first;
    std::memcpy(&first,data,sizeof first);
    const int variant=std::fabs(first.x-446.3182f)<.01f ? 0 :
                      std::fabs(first.x-200.f)<.01f ? 1 : -1;
    if (variant<0) return -1;
    const auto bounds=hallBounds[variant];
    unsigned mask=0;
    for (unsigned i=0;i<25;++i)
    {
        Vertex v;
        std::memcpy(&v,data+i*sizeof(Vertex),sizeof v);
        const float x=(v.x-bounds.left)/100.f, y=(v.y-bounds.bottom)/100.f;
        if (!(x>=-.001f && x<=4.001f && y>=-.001f && y<=4.001f &&
              std::fabs(v.z)<.01f && std::fabs(v.nz+1.f)<.01f)) return -1;
        const int col=static_cast<int>(x+.5f), row=static_cast<int>(y+.5f);
        if (std::fabs(x-col)>.001f || std::fabs(y-row)>.001f ||
            std::fabs(v.u-(5.f-col*1.25f))>.01f || std::fabs(v.v-(1.f-row*1.25f))>.01f) return -1;
        mask|=1u<<(row*5+col);
    }
    return mask==0x1ffffffu ? kHallLayer+variant : -1;
}
inline int Flatten(BYTE* data,UINT bytes)
{
    Vertex grid[9];
    if (!data || bytes!=sizeof grid) return -1;
    std::memcpy(grid,data,sizeof grid);
    struct Layer { float width,height,edge,centre,plane; };
    constexpr Layer layers[]={
        {342.186f,181.430f,-3.679f,-21.831f,-24.4f},
        {340.187f,180.370f,-22.955f,-26.627f,-24.8f},
        {340.187f,180.370f,-23.619f,-27.291f,-25.2f},
        {342.186f,181.430f,-24.991f,-25.073f,-25.6f},
        // RO_MONITORS_PIP_LG_000 shares layer 0 but has its own noise grid.
        {340.187f,180.370f,-27.715f,-31.387f,-24.8f},
        {}, // animated Cray quad
        // ILLUMIN #763. Keep the four grids behind the trim at z=-31.79.
        {82.3741f,43.6755f,-24.230f,-28.600f,-30.6f},
        {82.3741f,43.6755f,-28.107f,-32.477f,-31.4f},
        {82.3741f,43.6755f,-26.396f,-30.766f,-31.0f},
        {82.3741f,43.6755f,-20.802f,-25.172f,-30.2f}
    };
    for (int layer=0;layer<kHallLayer;++layer) {
        if (layer==kCrayVideo) continue;
        const auto& d=layers[layer];
        unsigned mask=0;
        for (const auto& v:grid) {
            const int x=v.x>1 ? 1 : v.x<-1 ? -1 : 0;
            const int y=v.y>1 ? 1 : v.y<-1 ? -1 : 0;
            const bool seam=layer==3 && x==-1 && !y;
            if (!(std::fabs(v.x-(seam ? -342.724f : x*d.width))<.02f &&
                  std::fabs(v.y-y*d.height)<.02f &&
                  std::fabs(v.z-(seam ? -24.175f : (x||y) ? d.edge : d.centre))<.02f)) break;
            mask|=1u<<(4+x+3*y);
        }
        if (mask!=511) continue;
        for (auto& v:grid) { v.z=d.plane; v.nx=v.ny=0; v.nz=-1; }
        std::memcpy(data,grid,sizeof grid);
        return layer;
    }
    return -1;
}

// LASTSTND WORLD Pip A91CAB965C527C00. Its script switches between
// ten fixed origins (the targets can move). The other two cameras in
// this level belong to cinematics and must keep their normal treatment.
inline constexpr float origins[][3]={
    {2000,750,1400},{-3106,871,2339},{1850,525,4725},{1900,600,4550},
    {2000,750,4350},{-300,700,4150},{-2600,350,4800},{-200,700,2250},
    {90,510,2700},{-3000,400,4880},
    // Retail BIN_LEVEL WORLD Pip CameraGuid assignments, including script
    // changes to static and alternate feeds. All have null tracker paths.
    // ONEOFTHM, SIDETRCK, MUTATION
    {-14650,-610,10000},{-15520.949f,-570,10150.588f},
    {-8750,-620,19100},{-8700,-650,18250},
    {-14470,-625,6000},{-14400,-700,5050},
    // DR_CRAY entrance and lab. Exclude the death and intro cinematics.
    {-11510,-4320,36600},{-11450,-4350,35750},{-11450,-4385,38025},
    {-2450,-3800,40200},{-2750,-3800,37000},{1300,-6100,27750},
    {4070,-3630,43770},{4350,-3550,44150},
    // ILLUMIN WORLD Pip #830 cycles #829, #844 and #873.
    {-14399.355f,3300,-11460.089f},{-14745.206f,3300,-10248.67f},{-15800,3300,-12000}
};

enum class Feed { None, GroomLake, Cray, Security };
inline Feed FeedView(const D3DMATRIX& view)
{
    // Inverse rigid view translation in engine centimetres.
    float p[3];
    for (int i=0;i<3;++i)
        p[i]=-(view._41*view.m[i][0]+view._42*view.m[i][1]+view._43*view.m[i][2]);
    const bool groom=p[2]>1398 && p[2]<4882 && p[1]>348 && p[1]<873;
    const bool cray=p[2]>5048 && p[2]<44152 && p[1]>-6102 && p[1]<-568;
    const bool security=p[2]>-12002 && p[2]<-10246 && std::fabs(p[1]-3300.f)<2.f;
    if (!groom && !cray && !security) return Feed::None;
    for (const auto& o:origins)
        if (std::fabs(p[0]-o[0])<2.f && std::fabs(p[1]-o[1])<2.f && std::fabs(p[2]-o[2])<2.f)
            return security ? Feed::Security : groom ? Feed::GroomLake : Feed::Cray;
    return Feed::None;
}

struct Pass {
    bool texture=false;
    Feed feed=Feed::None;
    bool Native() const { return texture || feed!=Feed::None; }
    void View(const D3DMATRIX& view)
    {
        // In-view sprites temporarily reset VIEW. End the feed only on
        // another camera, a render target change or a frame boundary.
        if (feed!=Feed::None && view._41==0 && view._42==0 && view._43==0 &&
            view._11==1 && view._22==1 && view._33==1) return;
        feed=FeedView(view);
    }
};
}
