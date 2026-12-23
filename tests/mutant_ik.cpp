#include "../src/mutant_hands.hpp"
#include "../src/log.hpp"
#include <windows.h>
#include <DirectXMath.h>
#include <array>
#include <algorithm>
#include <cassert>
#include <fstream>
namespace vr {
namespace stereo { unsigned FrameNumber() { return 1; } }
void LogWrite(LogLevel,const char*,...) {}
namespace hazmat {
using namespace DirectX;
#include "../build/mutant-ik.inl"
}
}
int main()
{
    _set_error_mode(_OUT_TO_STDERR);
    using namespace vr::hazmat;
    using namespace DirectX;
    constexpr float span=57.6f;
    for (int hand=0;hand<2;++hand) {
        const int j=hand ? RightArm : LeftArm;
        g_suit.pivot[j]={0,0,0};
        g_suit.pivot[j+1]={0,-32.2f,0};
        g_suit.pivot[j+2]={0,-span,0};
        const auto shoulder=XMVectorZero(), forward=-g_XMIdentityR2;
        const auto wrist=forward*35.f;
        g_elbowBend[hand]={};
        auto pole=ArmBendDirection(hand,shoulder,wrist,-g_XMIdentityR1,forward,span);
        assert(XMVectorGetX(pole)*(hand ? 1.f : -1.f)>0.f);
        for (int step=200;step<=840;++step) {
            const float distance=step*.1f;
            const auto travel=forward*std::clamp(distance-span,0.f,18.f);
            const auto target=forward*distance;
            Pose pose;
            Bend(pose,j,target-travel,pole);
            auto joint=[&](int pivot,int bone) {
                return XMVector3TransformCoord(V(g_suit.pivot[pivot]),pose[bone])+travel;
            };
            const auto elbow=joint(j+1,j);
            assert(Length(elbow-joint(j+1,j+1))<.001f);
            assert(Length(target-joint(j+2,j+1))<.001f);
            if (distance<50.f) assert(Length(elbow-forward*Dot(forward,elbow))>8.f);
        }
    }
    // Desert Eagle trigger pinch: same wrist, controller tipped down and inward.
    for (float height:{-16.f,-8.f,0.f}) for (float reach:{30.f,38.f,46.f}) {
        const auto wrist=XMVectorSet(12,height,-reach,0);
        const auto pointing=XMVector3Normalize(XMVectorSet(.5f,-.7f,-.5f,0));
        const auto up=XMVector3Normalize(XMVectorSet(.5f,.5f,-.2f,0));
        float elbow[2];
        for (int relaxed=0;relaxed<2;++relaxed) {
            g_elbowBend[0]={};
            const auto pole=ArmBendDirection(0,XMVectorZero(),wrist,pointing,up,span,relaxed!=0);
            Pose pose;
            Bend(pose,LeftArm,wrist,pole);
            elbow[relaxed]=XMVectorGetY(XMVector3TransformCoord(V(g_suit.pivot[LeftArm+1]),pose[LeftArm]));
        }
        printf("Wrist %.0f high, %.0f ahead: elbow %.1f before, %.1f relaxed.\n",height,reach,elbow[0],elbow[1]);
        assert(elbow[1]<=elbow[0]+.01f && elbow[1]<height-5.f);
    }
    puts("The shared arm solver keeps both wrist and elbow seams closed from 20 to 84 cm.");
    std::ifstream f("../Area 51 Game/AREA-51/LEVELS/CAMPAIGN/ONEOFTHM/RESOURCE.000",std::ios::binary);
    unsigned char data[51180];
    assert(f.seekg(15785616) && f.read(reinterpret_cast<char*>(data),sizeof data));
    struct Part { unsigned ib,vb,count,tris; };
    const Part parts[]={{4020,9684,658,486},{6936,9684,658,458},{41588,41748,40,24},
                        {43764,44276,84,84},{48468,48660,42,30}};
    for (const auto& p:parts) {
        unsigned hash=2166136261u, retained=0;
        for (unsigned t=0;t<p.tris;++t) {
            bool rear=false, forearm=false;
            for (int k=0;k<3;++k) {
                unsigned short idx;
                std::memcpy(&idx,data+p.ib+6*t+2*k,2);
                assert(idx<p.count);
                auto vertex=data+p.vb+48*idx;
                float xyz[3];
                std::memcpy(xyz,vertex,sizeof xyz);
                rear|=xyz[0]<0 && xyz[2]>-63.f;
                float skin[12]; std::memcpy(skin,vertex,sizeof skin);
                for (int j=0;j<2;++j) {
                    if (skin[3+j*4]!=0 || skin[10+j]<=0) continue;
                    if (p.tris==486 && t>=17) {
                        assert(t<=40 && skin[7-j*4]==1 && std::fabs(skin[10+j]-.23f)<.02f);
                        forearm=true;
                    }
                    if (p.tris<100) assert(xyz[2]<-69.f);
                }
                for (int a=0;a<3;++a) {
                    unsigned word;
                    std::memcpy(&word,vertex+4*a,4);
                    hash=(hash^word)*16777619u;
                }
            }
            assert(rear==(p.tris==486 && t<17));
            if (forearm) ++retained;
        }
        assert(retained==(p.tris==486 ? 17u : 0u));
        assert(vr::stereo::IsClawMesh(p.count,p.tris,hash));
        assert(!vr::stereo::IsClawMesh(p.count,p.tris,hash^1));
    }
    puts("Only triangles 0 through 16 touch the left forearm strip across all five claw draws.");
}
