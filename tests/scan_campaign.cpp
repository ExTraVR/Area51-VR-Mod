// Run with check-scan-campaign.ps1. Exercise real object centres and dimensions
// with synthetic eye positions. Native game collisions and scripts are not simulated.
#include "../src/scanner_flow.hpp"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <string>
#include <algorithm>

using namespace vr::scanner;
constexpr float rad=3.14159265f/180.f;

int main()
{
    std::ifstream input("build/scan-targets.txt");
    assert(input);
    std::string map;
    int slot,targets=0,cases=0,native=0,extra=0,tighter=0;
    float c[3],size[3],original,expected;
    while (input>>map>>slot>>c[0]>>c[1]>>c[2]>>size[0]>>size[1]>>size[2]>>original>>expected) {
        float lo[3],hi[3];
        for(int i=0;i<3;++i) { lo[i]=c[i]-size[i]*.5f; hi[i]=c[i]+size[i]*.5f; }
        const float height=hi[1]-lo[1];
        const float base=std::clamp(height*.01f,.25f,5.f);
        const float fit=slot<1000 ? BoxHeightScale(height,base) : base;
        assert(std::fabs(base*100-original)<.01f && std::fabs(fit*100-expected)<.01f);
        assert(fit<=base && fit*100+.01f>=height);
        if (fit<base) ++tighter;
        ++targets;
        // Headings around the object, including both sides of the original
        // 500 cm distance and 15 degree cone (TWEAK_GENERAL in each map).
        for(int h=0;h<8;++h) for(float d:{100.f,250.f,499.f,501.f})
            for(float offset:{-30.f,-16.f,-14.f,-4.f,0.f,4.f,14.f,16.f,30.f,180.f}) {
                const float a=h*45.f*rad, b=a+offset*rad;
                const float eye[]={c[0]-d*std::sin(a),c[1],c[2]-d*std::cos(a)};
                const float forward[]={std::sin(b),0.f,std::cos(b)};
                float end[3];
                bool direct=false;
                assert(SightLine(eye,forward,c,lo,hi,500.f,15*rad,end,direct));
                const float dx=c[0]-eye[0], dz=c[2]-eye[2];
                const float x=end[0]-eye[0], z=end[2]-eye[2];
                const float error=std::atan2(std::fabs(dx*z-dz*x),dx*x+dz*z);
                const bool retail=d<=500 && std::fabs(offset)<=15;
                const bool mod=std::hypot(dx,dz)<=500 && error<=15*rad;
                if (retail) {
                    assert(mod && std::fabs(error-std::fabs(offset)*rad)<.0001f);
                    ++native;
                } else if(mod) {
                    assert(direct && d<=500 && error>14.7f*rad);
                    ++extra;
                }
                assert(mod==(retail || direct));
                ++cases;
            }
    }
    assert(input.eof() && targets==91 && tighter==67 && native==10920 && extra>0);
    std::printf("PASS: %d targets, %d simulated views, %d retail cone/range matches retained, %d direct edge assists.\n",
                targets,cases,native,extra);
    std::printf("PASS: %d thin boxes fitted, %d unchanged. All contain their target height.\n",tighter,targets-tighter);
}
