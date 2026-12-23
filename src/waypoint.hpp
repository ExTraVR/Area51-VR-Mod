#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace vr::waypoint {
struct Point {
    float world[3]{};
    const char* name=nullptr;
    int batteries=-1; // collected so far, only on the lunar socket objective
};

// The lunar battery counter floats just above the socket under the ladder, at
// a fixed size, and only for a player standing by it (user, Dec 21).
inline constexpr float batteryRange=300.f, batteryLift=32.f, batteryWidth=15.f; // cm
inline bool ShowBatteries(const Point& point,const float head[3])
{
    float distance2=0;
    for (int i=0;i<3;++i) distance2+=(point.world[i]-head[i])*(point.world[i]-head[i]);
    return point.batteries>=0 && distance2<batteryRange*batteryRange;
}

// HOTZONE #906 is the upstairs POWER_GRID switch. #909 starts the
// reroute once #906 is used and destroys #906 in action 11.
inline constexpr uint64_t generatorLeverId=0xCA3DDA978F1B7400ull;
inline constexpr uint64_t generatorRerouteId=0xCA3DDB5794A5A000ull;
inline constexpr float generatorLever[3]={-2965.f,545.f,-5185.f};

inline bool InGeneratorRoom(const float feet[3])
{
    // Entrance, electric-field lane, and the ladder/catwalk above its west end.
    return feet[0]>=-4120.f && feet[0]<=350.f &&
           feet[1]>=-150.f && feet[1]<=1100.f &&
           feet[2]>=-5800.f && feet[2]<=-3350.f;
}

// Post-TOPHAT route. Marker/terminal GUID checks are done by the caller.
// Show the first lift from the upper perimeter; no marker for the return
// platform on the lower floor. Once raised, point toward the exit.
inline bool HangarRoute(const float feet[3],bool lowerWaveDone,Point& point)
{
    if (!(feet[0]>-11200.f && feet[0]<-5200.f && feet[2]>(lowerWaveDone ? -16000.f : -13650.f) && feet[2]<-6800.f &&
          feet[1]>150.f && feet[1]<2900.f)) return false;
    if (lowerWaveDone && feet[1]>=1100.f) {
        point={{-6500,1600,-15100},"EXIT"};
    } else if (feet[1]<1100.f) {
        return false;
    } else {
        point={{-6569,1623,-9914},"LIFT"};
    }
    return true;
}

// Retail nav_point::OnRender reads m_Active at 0048FEAD and m_TargetGuid
// at 0048FEFD. The two position loads are from the object and its target.
// OnActivate at 00490034 writes the same active flag. See NavPoint.cpp.
inline bool Matches(const unsigned char* image)
{
    constexpr unsigned char active[]={0x8b,0x87,0x80,0,0,0};
    constexpr unsigned char target[]={0x8b,0x87,0x88,0,0,0,0x8b,0x8f,0x8c,0,0,0};
    constexpr unsigned char position[]={0xf3,0x0f,0x10,0x57,0x40};
    constexpr unsigned char linked[]={0xf3,0x0f,0x10,0x56,0x40};
    constexpr unsigned char activate[]={0x89,0x81,0x80,0,0,0};
    return image && !std::memcmp(image+0x8fead,active,sizeof active) &&
           !std::memcmp(image+0x8fefd,target,sizeof target) &&
           !std::memcmp(image+0x8ff15,position,sizeof position) &&
           !std::memcmp(image+0x8ff87,linked,sizeof linked) &&
           !std::memcmp(image+0x90034,activate,sizeof activate);
}

// Work in headset space once, then project the same billboard into both
// eyes. A point behind the player stays on the correct side of the oval.
struct Marker
{
    float x=0,y=0,depth=0,dx=0,dy=-1;
    bool edge=false;
    char label[24]{};
    bool Locate(const Point& point,const float eye[3],const float axes[3][3])
    {
        float v[3]{},distance2=0;
        for (int i=0;i<3;++i) {
            const float d=point.world[i]-eye[i];
            distance2+=d*d;
            for (int k=0;k<3;++k) v[k]+=d*axes[k][i];
        }
        if (!(distance2>=1.f && distance2<1.e12f)) return false;
        if (point.name) std::snprintf(label,sizeof label,"%s %.1fm",point.name,std::sqrt(distance2)/100.f);
        else std::snprintf(label,sizeof label,"%.2fm",std::sqrt(distance2)/100.f);
        x=-v[0]; y=v[1];
        if (v[2]<=0 && std::fabs(x)+std::fabs(y)<.01f) x=1.f;
        const float oval=std::hypot(x/.62f,y/.49f);
        edge=v[2]<=0 || oval>v[2];
        if (edge) {
            const float length=std::hypot(x,y);
            dx=x/length; dy=y/length;
            x/=oval; y/=oval;
            depth=220.f;
        } else {
            x/=v[2]; y/=v[2];
            dx=0; dy=-1;
            depth=std::max(100.f,v[2]);
        }
        return std::isfinite(x) && std::isfinite(y) && std::isfinite(depth);
    }
};
} // namespace vr::waypoint




