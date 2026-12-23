// Use the production HOTZONE mesh decoder and skinning code. Only the eye
// frame and animated glove are simulated. No headset or game process needed.
#include "../src/hazmat.cpp"
#include <cassert>
#include <limits>

namespace vr {
static Config settings;
const Config& GetConfig() { return settings; }
void LogWrite(LogLevel, const char*, ...) {}
std::wstring ExeDirectory() { return L"build"; }
namespace gamestate {
bool Valid() { return true; }
bool PlayerHasControl() { return true; }
bool HoldsGun() { return false; }
bool DeathAnimation() { return false; }
int HoldsScanner() { return 1; }
const char* CurrentWeaponType() { return "Scanner"; }
bool HoldsWeaponType(const char*) { return false; }
bool HoldsMutation() { return false; }
}
namespace physics { bool GetPlayerFeet(float*) { return false; } }
namespace reload { bool PinchingSlide() { return false; } bool TriggerPinch() { return false; } }
namespace shotgun { bool Loading() { return false; } bool Supporting() { return false; } }
namespace sight {
void DrawItem(IDirect3DDevice9*,const D3DMATRIX&,IDirect3DTexture9*,const ItemVertex*,unsigned) {}
}
namespace wheel { bool Unarmed() { return false; } }
namespace xr { bool IsMenuMode() { return false; } }
namespace stereo {
bool MeleePoseActive() { return false; }
bool GetGameCameraPosition(float*) { return false; }
bool ClawSwipeActive(int) { return false; }
bool GetWristTarget(int,float*) { return false; }
bool GetHandWorld(int,float*,float*,float*,bool,ControllerAxes*) { return false; }
bool TwoHandGrip() { return false; }
bool LeftReloadPose() { return false; }
bool MesonHandleFrame(D3DMATRIX*) { return false; }
bool GameArmsShown() { return true; }
bool CinemaActive() { return false; }
unsigned frame = 20;
bool eyeReady = true, glove = true;
float heel[3], direction[3];
unsigned FrameNumber() { return frame; }
bool GetEyeFrame(D3DMATRIX*, D3DMATRIX*, D3DMATRIX*) { return eyeReady; }
bool GetBodyFrame(float head[3], float forward[3])
{
    std::fill_n(head,3,0.f);
    head[1] = 171.f;
    forward[0] = forward[1] = 0;
    forward[2] = -1;
    return true;
}
bool GetGloveWrist(int hand, float p[3], float axis[3])
{
    assert(hand == 0);
    std::copy_n(heel,3,p);
    std::copy_n(direction,3,axis);
    return glove;
}
}
}

int main()
{
    using namespace vr;
    using namespace vr::hazmat;
    using namespace DirectX;
    FILE* file = nullptr;
    assert(!fopen_s(&file,"../Area 51 Game/AREA-51/LEVELS/CAMPAIGN/HOTZONE/RESOURCE.000","rb"));
    Bytes model, pixels;
    assert(ReadEntry(file,kModel,model));
    for (const auto& map : kMaps) assert(ReadEntry(file,map,pixels));
    fclose(file);
    for (int i=0;i<JointCount;++i)
        g_suit.pivot[i] = Read<XMFLOAT3>(model,20+7616+i*176+48);
    for (size_t i=0;i<g_suit.parts.size();++i) assert(DecodePart(model,kLists[i],g_suit.parts[i]));
    SplitForearmPlates(g_suit);
    assert(g_suit.gold.armedTriangles == 80 && !g_suit.leftPlateBodyIndices.empty());
    assert(PrepareScannerTrim(g_suit));
    assert(g_suit.scannerTrim.armedTriangles==12);
    assert(g_suit.scannerGearIndices.size()+36==3*g_suit.parts[2].armedTriangles);
    settings.scannerForearm = false;

    assert(!fopen_s(&file,"../Area 51 Game/AREA-51/PRELOAD.000","rb"));
    assert(ReadEntry(file,{5147719,16416,0x5C7A294A},pixels)); // hazmat_enviro
    g_suit.compartmentReady = LoadCompartment(file,g_suit);
    fclose(file);
    assert(g_suit.compartmentReady);
    assert(g_suit.compartment[0].armedTriangles == 256);
    assert(g_suit.compartment[1].armedTriangles == 140);
    assert(g_suit.compartment[2].armedTriangles == 130);
    auto matrix = [](FXMMATRIX m) {
        XMFLOAT4X4 out;
        XMStoreFloat4x4(&out,m);
        D3DMATRIX result;
        std::memcpy(&result,&out,sizeof(result));
        return result;
    };
    const auto elbow = XMVectorSet(-19.f,142.f,-34.f,1.f);
    const auto eb = V(g_suit.scannerElbow), wb = V(g_suit.scannerWrist);
    const auto arm = matrix(At(eb,XMMatrixIdentity(),elbow));
    assert(!UseScannerSleeve(&arm)); // suit not loaded
    g_ready = true;
    auto next = [] { g_lastDraw = stereo::frame++; };
    next();
    stereo::eyeReady = false;
    assert(!UseScannerSleeve(&arm));
    stereo::eyeReady = true;
    assert(!UseScannerSleeve(&arm)); // same eye, second material
    next();
    assert(!UseScannerSleeve(nullptr)); // unknown mesh
    next();
    auto invalid = arm;
    invalid._41 = std::numeric_limits<float>::quiet_NaN();
    assert(!UseScannerSleeve(&invalid));
    next();
    invalid = arm;
    invalid._11 = 0;
    assert(!UseScannerSleeve(&invalid));

    const auto b = V(g_suit.pivot[LeftForearm]), c = V(g_suit.pivot[LeftHand]);
    const auto bind = XMVector3Normalize(c-b);
    const auto side = XMVector3Normalize(-g_XMIdentityR0+bind*XMVectorGetX(bind));
    XMFLOAT2 reflection[2]{};
    for (int i=0;i<120;++i)
    {
        next();
        const float t = i/119.f, roll = 1.4f*t;
        const auto world = XMMatrixScaling(.95f,.95f,.95f)*XMMatrixRotationY(.6f*t);
        const auto inv = XMMatrixInverse(nullptr,world);
        const auto mount = At(eb,XMMatrixRotationRollPitchYaw(t,-1.4f,roll),elbow);
        const auto current = matrix(mount);
        const auto wrist = XMVector3TransformCoord(wb,mount);
        const auto axis = XMVector3Normalize(wrist-elbow);
        const auto outside = XMVector3Normalize(-mount.r[0]+axis*Dot(mount.r[0],axis));
        stereo::glove = i != 0;
        for (int k=0;k<3;++k)
        {
            stereo::direction[k] = XMVectorGetByIndex(axis,k);
            stereo::heel[k] = XMVectorGetByIndex(wrist,k)+(i == 1 ? 60.f : 2.f)*stereo::direction[k];
        }
        assert(!ScannerSleeveActive() && !UseScannerCover(0,current));
        float offset[3], early[3];
        if (i%2) ScannerMountOffset(early); // scanner device drawn before sleeve
        assert(UseScannerSleeve(&current));
        ScannerMountOffset(offset);
        if (i%2) assert(!std::memcmp(offset,early,sizeof offset));
        assert(std::abs(Length(V(offset))-2.f)<.0001f && Dot(V(offset),axis)<-1.998f);
        const auto shifted = mount*XMMatrixTranslationFromVector(V(offset));
        assert(UseScannerSleeve(nullptr)); // same pass cannot change the choice
        assert(!UseScannerCover(0,invalid) && !UseScannerCover(2,current));
        const auto hinge = XMVectorSet(-29.71f,3.24f,-55.94f,1.f);
        // Sweep the halves outwards under the gold lip and close them again.
        const float opening = 1.4f*(1.f-std::abs(2.f*t-1.f));
        const XMMATRIX door[] = {At(hinge,XMMatrixRotationZ(-opening),hinge)*shifted,
                                 At(hinge,XMMatrixRotationZ(opening),hinge)*shifted};
        for (unsigned k=0;k<2;++k) assert(UseScannerCover(k,matrix(door[k])));
        Pose pose;
        pose.fill(XMMatrixIdentity());
        PoseScannerSleeve(pose,inv);
        const auto fore = pose[LeftForearm]*world;
        assert(Length(XMVector3TransformCoord(b,pose[LeftArm]*world)-elbow) < .001f);
        assert(Length(XMVector3TransformCoord(b,fore)-elbow) < .001f);
        assert(Length(XMVector3TransformCoord(c,fore)-wrist) < .001f);
        assert(Length(XMVector3TransformNormal(side,fore)-outside*(.95f*kForearmThick)) < .001f);
        assert(Length(XMVector3TransformCoord(V(g_sleeveEnd[0].end),world)-
                      (i<2 ? wrist : V(stereo::heel))) < .001f);
        BuildSleeve(0,pose,world);
        assert(g_sleeveDrawn[0]);
        for (size_t j=0;j<g_suit.parts.size();++j)
            Skin(g_suit.parts[j],pose,world,kPartMap[j]==0 || kPartMap[j]==2);
        Skin(g_suit.gold,pose,world,false);
        Skin(g_suit.scannerTrim,pose,world,false);
        FitCompartment(world,world);
        for (size_t k=0;k<g_suit.scannerTrim.posed.size();++k)
        {
            const auto& v = g_suit.scannerTrim.posed[k];
            const auto& original = g_suit.parts[2].posed[112+k+(k>=9)];
            assert(Length(V(v.position)-V(original.position)) < .001f);
            assert(v.uv.x>=.19f && v.uv.x<=.481f && v.uv.y>=.008f && v.uv.y<=.097f);
        }
        // Check the original armor as well as the fabric. In the bind pose
        // the scanner floor starts at 5.2 cm above the rig's origin.
        const auto toBind = world*XMMatrixInverse(nullptr,shifted);
        unsigned seated = 0;
        for (auto* part : {&g_suit.parts[0],&g_suit.parts[1],&g_suit.parts[2],&g_suit.gold,&g_suit.sleevePart[0]})
            for (size_t j=0;j<part->posed.size();++j)
            {
                const auto& v = part->skin[j];
                if (part!=&g_suit.sleevePart[0] && v.joint[0]!=LeftForearm && v.joint[1]!=LeftForearm) continue;
                const auto p = XMVector3TransformCoord(V(part->posed[j].position),toBind);
                if (XMVectorGetZ(p)>-64.f && XMVectorGetZ(p)<-47.f)
                {
                    assert(XMVectorGetY(p)<5.2f);
                    ++seated;
                }
            }
        assert(seated>15);
        for (unsigned k=0;k<3;++k)
        {
            const auto& part = g_suit.compartment[k];
            assert(part.reflective);
            const auto expected = k ? door[k-1] : shifted;
            for (auto j : part.indices)
            {
                const auto& v = part.posed[j];
                assert(Length(XMVector3TransformCoord(V(v.position),world)-
                              XMVector3TransformCoord(V(part.skin[j].position),expected)) < .001f);
                if (k) assert(v.uv.x>=.48f && v.uv.x<=.995f && v.uv.y>=.215f && v.uv.y<=.581f);
                else assert(v.uv.x>=.19f && v.uv.x<=.481f && v.uv.y>=.008f && v.uv.y<=.097f);
            }
            if (k)
            {
                const auto& visible = g_suit.visibleCovers[k-1];
                if (i==0 || i==119) assert(visible.armedTriangles==part.armedTriangles);
                if (opening>1.2f) assert(visible.indices.empty() && visible.posed.empty());
                if (opening>.3f && opening<.6f) assert(!visible.indices.empty());
                for (auto j : visible.indices)
                {
                    assert(j<visible.posed.size());
                    const auto& v = visible.posed[j];
                    const auto p = OpeningPoint(XMVector3TransformCoord(V(v.position),toBind));
                    assert(p.y>=5.199f && p.x>=-2.861f && p.x<=2.731f && std::abs(p.z)<=6.851f);
                    assert(std::abs(p.z)+std::abs(p.x)<=(p.x<0.f ? 9.121f : 9.001f));
                    assert(v.uv.x>=.48f && v.uv.x<=.995f && v.uv.y>=.215f && v.uv.y<=.581f);
                    assert(std::isfinite(v.env.x) && std::isfinite(v.env.y));
                }
                const auto uv = part.posed[0].env;
                if (i==0) reflection[k-1] = uv;
                if (i==119) assert(std::hypot(uv.x-reflection[k-1].x,uv.y-reflection[k-1].y)>.01f);
            }
        }
        // Every plate corner must stay exactly on its source fabric vertex.
        for (size_t k=0;k<g_suit.leftPlateBodyIndices.size();++k)
        {
            const auto& gold = g_suit.gold.posed[g_suit.gold.indices[k]];
            const auto& suit = g_suit.parts[0].posed[g_suit.leftPlateBodyIndices[k]];
            assert(Length(V(gold.position)-V(suit.position)) < .001f);
        }
        // Compare a cover and the regular Gear_A draw at equal orientation.
        // The moving covers must use the suit's lighting and olive tint even
        // at the limits of the brightness range. Check the rim against gold.
        if (i==60)
        {
            for (float level : {.3f,1.f,3.f}) for (float olive : {0.f,1.f,2.f})
            {
                settings.bodyBrightness = level;
                settings.bodyOlive = olive;
                const auto view = world*XMMatrixRotationY(.4f*level);
                FitCompartment(world,view);
                for (unsigned k=0;k<3;++k)
                {
                    const auto& panel = g_suit.compartment[k];
                    Part reference;
                    reference.skin.push_back(panel.skin[panel.indices.front()]);
                    reference.posed.resize(1);
                    Pose body;
                    body.fill((k ? door[k-1] : shifted)*inv);
                    Skin(reference,body,view,k && kPartMap[2]==2);
                    const auto& sample = panel.posed[panel.indices.front()];
                    const auto& expected = reference.posed.front();
                    assert(sample.color==expected.color && sample.env.x==expected.env.x && sample.env.y==expected.env.y);
                }
            }
            settings = Config{};
            settings.scannerForearm = false;
            std::puts("PASS: gold rim and both olive covers match suit lighting and reflection coordinates at nine brightness/tint combinations.");
        }
    }
    stereo::frame += 3;
    float stale[3];
    ScannerMountOffset(stale);
    assert(Length(V(stale))==0);
    assert(!ScannerSleeveActive() && !UseScannerSleeve(&arm)); // stale suit
    std::puts("PASS: 2 cm toward elbow for both draw orders, stationary wrist, matching gold panel, no stale displacement.");
    std::puts("PASS: both covers stay inside the opening, disappear behind the housing and return intact on closing.");
    std::puts("PASS: retail hazmat sleeve, seven textures, 120 poses, hinged covers, moving reflections, recessed rim, armor clearance, gold seams, cuff and per-eye fallback.");
}
