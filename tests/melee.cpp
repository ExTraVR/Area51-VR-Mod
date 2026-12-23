// Exercise the renderer's real transform, bone and wrist functions with
// synthetic poses. Discard unused D3D entry points with /Gy /OPT:REF.
#include "../src/stereo.cpp"
#define MESON_NO_DRAW
#include "../src/meson.cpp"
#include "../src/melee_input.hpp"
#include <fstream>
#include <iterator>
#include <sstream>
#include <cstdlib>

#include "stereo_fixture.hpp"

using namespace vr;
using namespace vr::stereo;

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"Failed at %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)

static void CheckRetail(const char* path)
{
    std::ifstream file(path,std::ios::binary);
    std::vector<unsigned char> data((std::istreambuf_iterator<char>(file)),{});
    CHECK(data.size()>0x30EC00);
    CHECK(melee::MatchesRetail(data.data()));
    CHECK(melee::DeathLayout(data.data()));
    for (unsigned offset : {0x12ACAEu,0x12ACBEu,0x12ACD8u+4u*38u,0x12ACD8u+4u*40u}) {
        data[offset]^=1; CHECK(!melee::DeathLayout(data.data())); data[offset]^=1;
    }
    for (int s=-1;s<=41;++s) {
        CHECK(melee::IsDeath(s)==(s==37 || s==39));
        CHECK(melee::DeathHandFallback(melee::IsDeath(s),false,true)==(s==37 || s==39));
        CHECK(!melee::DeathHandFallback(melee::IsDeath(s),true,true));
        CHECK(!melee::DeathHandFallback(melee::IsDeath(s),false,false));
    }
    std::puts("Death and falling dispatch verified; fallback only for a missing tracked death hand, not live gameplay or native glove.");
    for (unsigned offset : {0x12F4C2u,0x12ABA2u,0x49488u,0x49548u,0x12AD0Cu,0x30EBF4u})
    {
        data[offset]^=1;
        CHECK(!melee::MatchesRetail(data.data()));
        data[offset]^=1;
    }
    std::puts("Retail state assignment, nine clip names, dispatch table and mismatch fallback passed.");
}

static void CheckTiming()
{
    for (int state=-1; state<=41; ++state)
    {
        melee::Blend f;
        f.Update(0,1,2,2);
        f.Update(16,1,2,state);
        CHECK(f.Visible()==((state>=12 && state<=17) || (state>=20 && state<=22)));
    }
    melee::Blend f;
    f.Update(0,1,2,2);
    f.Update(40,1,2,12);
    CHECK(f.Weight()==.5f);
    for (unsigned t=80;t<=1600;t+=40)
    {
        f.Update(t,1,2,t<1000 ? 12 : t<1200 ? 20 : t<1400 ? 21 : 22);
        CHECK(f.Weight()==1.f && f.swinging);
    }
    f.Update(1660,1,2,3);
    CHECK(f.Weight()==.5f && !f.swinging);
    f.Update(1720,1,2,2);
    CHECK(!f.Visible());
    f.Update(1800,1,2,12);
    f.Update(1810,1,3,2);
    CHECK(!f.Visible());
    f.Update(1890,1,3,12);
    f.Update(1900,1,3,23);
    CHECK(!f.Visible());
    f.Update(1980,1,3,12);
    f.Update(2000,0,0,-1);
    CHECK(!f.Visible());
    f.Update(0xfffffff0u,1,2,2);
    f.Update(64,1,2,12);
    CHECK(f.Weight()==1.f);
    std::puts("Rejected requests, long swings, combo continuity, return, interrupts and clock wrap passed.");
}

static void CheckPose()
{
    g.frameCamera=Mul(Translation(30,-60,81),RollAboutForward(27));
    g.frameRender=Mul(Translation(-21,11,62),PitchUp(12));
    const Mat4 world=InverseRigid(g.frameRender);
    Mat4 head=PitchUp(-19);
    head.m[3][0]=6; head.m[3][1]=11; head.m[3][2]=-5;
    for (int i=0;i<3;++i)
        g.eyes[0].offsetCm[i]=g.eyes[1].offsetCm[i]=head.m[3][i];
    g.eyes[0].offsetCm[0]+=3;
    g.eyes[1].offsetCm[0]-=3;
    for (int h=0;h<2;++h)
    {
        Mat4 eye=head;
        for (int i=0;i<3;++i) eye.m[3][i]=g.eyes[h].offsetCm[i];
        g.eyes[h].eyeFromCamera=InverseRigid(eye);
    }
    const Mat4 native=Mul(Mul(g.frameCamera,head),world);
    const Mat4 tracked[2]={Mul(RollAboutForward(-151),Translation(28,12,11)),
                           Mul(RollAboutForward(134),Translation(-16,18,32))};
    for (int supported : {0,1})
    {
        g.twoHandGrip=supported!=0;
        g_captureMeleeEntry=true;
        g.handValid[0]=g.handValid[1]=true;
        for (int step=0;step<=20;++step)
        {
            g_melee.swinging=step<=10;
            g_melee.phase=(step<=10 ? step : 20-step)/10.f;
            for (int h=0;h<2;++h)
                g.handXform[h]=Mul(Mul(g.frameCamera,tracked[supported ? 1 : h]),world);
            const Mat4 from=g.handXform[1];
            MapMeleeHands(world);
            if (step==10) CHECK(MatrixEqual(g.handXform[1],native) && MatrixEqual(g.handXform[0],native));
            if (step==0 || step==20) CHECK(MatrixEqual(g.handXform[1],from));
            if (supported) CHECK(MatrixEqual(g.handXform[0],g.handXform[1]));
            // Two animated bones share one grip point despite rotation.
            const float angle=step*.23f, c=std::cos(angle), s=std::sin(angle);
            const float handBone[]={c,-s,0,13, s,c,0,-6, 0,0,1,3};
            const float modelBone[]={c,-s,0,13-8*c, s,c,0,-6-8*s, 0,0,1,3};
            float hand[12], model[12];
            MoveBone(handBone,hand,g.handXform[1]);
            MoveBone(modelBone,model,g.handXform[1]);
            CHECK(LooksRigid(model));
            for (int k=0;k<3;++k)
                CHECK(std::fabs(model[k*4+3]+8*model[k*4]-hand[k*4+3])<.001f);
            float delta[3]={8*model[0],8*model[4],8*model[8]};
            CHECK(std::fabs(Length3(delta)-8)<.001f);
        }
    }
    g_melee.swinging=true;
    g.handValid[1]=false;
    MapMeleeHands(world);
    CHECK(MatrixEqual(g.handXform[0],native) && MatrixEqual(g.handXform[1],native));
    std::puts("Entry, shared native pose, recovery, rigid grip alignment and lost tracking passed.");
}

static void CheckWrists()
{
    g_melee.swinging=true;
    g_frameNo=7;
    for (int h=0;h<2;++h)
    {
        const float centre[]={h ? 29.2f : -29.2f,.8f,-61.3f};
        const float bone[]={0,-1,0,5, 1,0,0,-17, 0,0,1,45};
        DrawCall call{};
        call.numVertices=844;
        call.primitiveCount=h ? 425 : 633;
        NoteGloveHeel(call,centre,h,bone);
        float expected[3], wrist[3], axis[3];
        BonePoint(bone,centre,expected);
        CHECK(GetGloveWrist(h,wrist,axis) && GetWristTarget(h,wrist));
        CHECK(std::fabs(Length3(axis)-1)<.001f);
        for (int i=0;i<3;++i) CHECK(std::fabs(wrist[i]-expected[i])<.001f);
    }
    g_frameNo+=2;
    float wrist[3];
    CHECK(!GetWristTarget(0,wrist) && !GetWristTarget(1,wrist));
    std::puts("Animated left and right glove seams and stale wrist rejection passed.");
}

static void CheckPistolSupport()
{
    const auto saved = g;
    g_melee={};
    heldType="Desert Eagle";
    empty=false; scanner=0; anim=2;
    g.handValid[0]=g.handValid[1]=true;
    g.gripChanged=g.twoHandGrip=false;
    const float idle[3]={-18.7f,-22.9f,51.4f};
    const float recoil[3]={-21.1f,-21.f,39.f};
    // Start 10 cm from centre, within the 12 cm approach radius. Animation
    // alone then moves the learned point beyond the 20 cm release radius.
    auto frame=[&](const float* learned,float offset,float angle) {
        std::memcpy(g.anchorLeft,learned,sizeof idle);
        const auto& origin=GetConfig().gunOffset;
        g.localFromHand[1]=Mul(PitchUp(angle),Translation(9,-15,32));
        g.localFromHand[0]=Mul(Translation(idle[0]-origin[0],idle[1]-origin[1],
                                          idle[2]-origin[2]+offset),g.localFromHand[1]);
        g.handXformValid=false;
        CHECK(ComputeHandXform());
    };
    SetLeftGripOnGun(true);
    frame(idle,10,0);
    CHECK(TwoHandGrip() && ConsumeGripChanged());
    for(int i=0;i<12;++i) {
        testConfig.armScale=i<6 ? 1.f : .9f;
        frame(i%2 ? idle : recoil,10,float(i*4));
        CHECK(TwoHandGrip() && !ConsumeGripChanged());
        CHECK(MatrixEqual(g.armXform[0],g.armXform[1]));
    }
    testConfig.armScale=1.f;
    SetLeftGripOnGun(false);
    frame(recoil,10,45);
    CHECK(!TwoHandGrip() && ConsumeGripChanged());
    CHECK(!MatrixEqual(g.handXform[0],g.handXform[1]));
    SetLeftGripOnGun(true);
    frame(idle,0,0);
    CHECK(TwoHandGrip());
    frame(idle,21,0);
    CHECK(!TwoHandGrip());
    frame(idle,0,0);
    CHECK(TwoHandGrip());
    heldType="Dual Eagles";
    frame(idle,0,0);
    CHECK(!TwoHandGrip() && !MatrixEqual(g.handXform[0],g.handXform[1]));
    heldType="Desert Eagle";
    frame(idle,16,0);
    CHECK(!TwoHandGrip()); // No stale latch after switching back.
    frame(idle,0,0);
    CHECK(TwoHandGrip());
    empty=true;
    frame(idle,0,0);
    CHECK(!TwoHandGrip());
    empty=false;
    SetLeftGripOnGun(false);
    g=saved;
    std::puts("Pistol support passed repeated animation, scaling, release, separation and switching.");
}

static void CheckIntegration()
{
    g.active=g.headAim=g.posesValid=g.bodyYawValid=g.haveFrameCamera=true;
    g.handValid[0]=g.handValid[1]=true;
    g.localFromHand[0]=Translation(25,-22,38);
    g.localFromHand[1]=Translation(-28,-15,35);
    heldType="Dual Shotguns";
    g_melee={};
    g.handXformValid=false;
    CHECK(ComputeHandXform() && g.dualWeapon && !g.twoHandGrip);
    for (int h=0;h<2;++h) {
        float origin[3],direction[3];
        CHECK(GunMuzzle(h+1,origin,direction));
        const auto hand=Mul(g.localFromHand[h],InverseRigid(g.frameRender));
        for(int i=0;i<3;++i) {
            CHECK(std::fabs(origin[i]-hand.m[3][i])<.001f);
            CHECK(std::fabs(direction[i]-hand.m[2][i])<.001f);
        }
    }
    const Mat4 quiet[]={g.handXform[0],g.handXform[1]};
    for(int h=0;h<2;++h) {
        vr::muzzle::pose={true,true,{}};
        vr::muzzle::pose.kick[h]=1;
        g.eye=0; g.handXformValid=false;
        CHECK(ComputeHandXform());
        CHECK(!MatrixEqual(g.handXform[h],quiet[h]));
        CHECK(MatrixEqual(g.handXform[1-h],quiet[1-h]));
    }
    vr::muzzle::pose={};
    heldType="SMP Rifle";
    g_melee={};
    g.handXformValid=false;
    CHECK(ComputeHandXform());
    const auto left=g.handXform[0], right=g.handXform[1], physical=g.localFromHand[0];
    vr::rifle::latch=true;
    g.handXformValid=false;
    CHECK(ComputeHandXform() && !g.twoHandGrip);
    CHECK(MatrixEqual(g.handXform[1],right) && MatrixEqual(physical,g.localFromHand[0]));
    const Mat4 base=InverseRigid(g.frameRender);
    for(int i=0;i<3;++i) {
        const float shift=4*base.m[0][i]+3*base.m[1][i]-2*base.m[2][i];
        CHECK(std::fabs(g.armXform[0].m[3][i]-left.m[3][i]-shift)<.001f);
    }
    vr::rifle::latch=false;
    g.handXformValid=false;
    CHECK(ComputeHandXform() && MatrixEqual(g.handXform[0],left));
    std::puts("Latch moved only the visible left arm and restored its pose on release.");
    // The native clip supplies digit motion while the gesture owns its side.
    {
        heldType="Mutation ";
        g_melee={};
        anim=2;
        UpdateMeleePose();
        {
            const auto state=g;
            const auto cfg=testConfig;
            testConfig.body=BodyMode::HazmatResponder;
            testConfig.armIK=true;
            g.frameRender=g.frameCamera=Identity();
            const float raw[]={-1,0,0,0, 0,1,0,-15, 0,0,-1,-25};
            for (int s:{0,1,7}) {
                g.slots[s].close=true;
                std::memcpy(g.slots[s].raw,raw,sizeof raw);
            }
            DrawInfo palms[2]{};
            palms[0].clawHash=kClawLeft; palms[0].mask=3;
            palms[1].clawHash=kClawRight; palms[1].mask=1u<<7;
            // Deliberately bend the native forearm away from the palm.
            g.slots[0].raw[3]+=28.f;
            for (unsigned hash:{0xB79F2DFFu,0xCA6FB880u,0xD25C2517u,kClawRight,kClawLeft}) {
                DrawInfo part{}; part.clawHash=hash; part.mask=3;
                {
                    MutantPoseScope scoped;
                    scoped.HoldLeftForearm(part);
                    CHECK(g.slots[0].raw[3]==(hash==kClawLeft ? 0.f : 28.f));
                    if (hash==kClawLeft) NoteClawHeel(part);
                }
                CHECK(g.slots[0].raw[3]==28.f);
            }
            NoteClawHeel(palms[1]);
            ++g_frameNo;
            g.handXformValid=false;
            CHECK(ComputeHandXform());
            for (int h=0;h<2;++h) {
                ArmChain chain{};
                chain.upper=0; chain.fore=1;
                chain.S[2]=-15; chain.E[2]=-42; chain.W[2]=-64;
                Mat4 upper,fore;
                const auto map=g.armXform[h];
                if (!h) {
                    MutantPoseScope scoped;
                    scoped.HoldLeftForearm(palms[h]);
                    NoteClawHeel(palms[h]); // hand before sleeve
                }
                CHECK(SolveArm(chain,h,upper,fore));
                if (h) NoteClawHeel(palms[h]); // sleeve before hand
                CHECK(MatrixEqual(map,g.armXform[h]));
                float expected[3],local[3],wrist[3],heel[3],dir[3],before[3],after[3];
                hazmat::RestingWrist(h,local);
                if (!h) local[0]-=testConfig.leftHandShift;
                TransformPoint(local,g.localFromHand[h],expected);
                CHECK(GetWristTarget(h,wrist) && GetGloveWrist(h,heel,dir));
                const float seam[]={h ? 29.26f : -29.22f,.83f,h ? -61.34f : -63.70f};
                BonePoint(g.slots[1].raw,seam,before);
                TransformPoint(before,g.armXform[h],after);
                for (int i=0;i<3;++i) {
                    CHECK(std::fabs(expected[i]-wrist[i])<.001f);
                    CHECK(std::fabs(expected[i]-heel[i])<.001f);
                    CHECK(std::fabs(expected[i]-after[i])<.001f);
                }
            }
            ++g_frameNo; ++g_frameNo;
            g.handXformValid=false;
            CHECK(ComputeHandXform() && !g.clawAligned[0] && !g.clawAligned[1]);
            g_frameNo-=3;
            g=state; testConfig=cfg;
            std::puts("Both claw heels and sleeve targets coincide with the calibrated weapon wrists.");
        }
        RequestMutantSwipe(0);
        anim=16;
        UpdateMeleePose();
        CHECK(!MeleePoseActive() && g_mutantSwing && g_mutantSwingHand==0);
        RequestMutantSwipe(1);
        UpdateMeleePose();
        CHECK(g_mutantSwingHand==0);
        anim=2;
        UpdateMeleePose();
        CHECK(!MeleePoseActive() && !g_mutantSwing);
        RequestMutantSwipe(1);
        anim=15;
        UpdateMeleePose();
        CHECK(g_mutantSwing && g_mutantSwingHand==1);
        const auto saved=g;
        g.eye=0;
        g.eyes[0].tanLeft=-1.4f; g.eyes[0].tanRight=.8f;
        g.eyes[0].tanUp=.9f; g.eyes[0].tanDown=-1.3f;
        float uv[2];
        EyeForwardUV(uv);
        CHECK(std::fabs(uv[0]-1.4f/2.2f)<.001f && std::fabs(uv[1]-.9f/2.2f)<.001f);
        g.handXformValid=false;
        CHECK(ComputeHandXform());
        const Mat4 idle[]={g.armXform[0],g.armXform[1]};
        for(int h=0;h<2;++h)
        {
            g.eye=0;
            g_mutantSwingHand=h;
            g_mutantStarted=GetTickCount()-400;
            UpdateMeleePose();
            CHECK(g_clawSweep.weight==1.f);
            g.handXformValid=false;
            CHECK(ComputeHandXform());
            CHECK(!MatrixEqual(g.armXform[h],idle[h]) && MatrixEqual(g.armXform[1-h],idle[1-h]));
            const Mat4 strike=g.armXform[h];
            g.eye=1;
            g_mutantStarted-=33;
            UpdateMeleePose();
            g.handXformValid=false;
            CHECK(ComputeHandXform() && MatrixEqual(g.armXform[h],strike));
        }
        g=saved;
        std::puts("Asymmetric eye axis, paired arc and opposite-hand isolation passed.");
        const float centre[3]={0,0,0};
        const auto root=Mul(PitchUp(45),Translation(80,-20,10));
        const auto digit=Translation(0,0,3);
        CHECK(MatrixEqual(MutantDigitPose(Mul(digit,root),root,Identity(),Identity(),centre,1.f),digit));
        CHECK(MatrixEqual(MutantDigitPose(Mul(digit,root),root,Identity(),Identity(),centre,0.f),Identity()));
        std::puts("Mutant swipe preserves local motion and independent hand ownership.");
    }
    for (const char* type : {"Desert Eagle","Dual Eagles","SMP Rifle","Dual SMP Rifles",
                             "Shotgun","Dual Shotguns","Sniper Rifle","BBG","Meson Cannon"})
    {
        heldType=type;
        g_melee={};
        anim=2;
        UpdateMeleePose();
        CHECK(!MeleePoseActive());
        anim=12;
        g_melee.tick-=100;
        UpdateMeleePose();
        CHECK(MeleePoseActive() && g_melee.Weight()==1.f);
        g.handXformValid=false;
        CHECK(ComputeHandXform());
        CHECK(MatrixEqual(g.handXform[1],g.armXform[1]));
        CHECK(MatrixEqual(g.handXform[1],g.armXform[0]));
        CHECK(MatrixEqual(g.handXform[1],g.handXform[0]));
    }
    ArmChain chain{};
    chain.upper=0; chain.fore=1;
    chain.E[2]=25; chain.W[2]=50;
    for (int s=0;s<2;++s)
    {
        auto& slot=g.slots[s];
        slot.close=true;
        const float raw[]={1,0,0,-10, 0,1,0,-15, 0,0,1,0};
        std::memcpy(slot.raw,raw,sizeof(raw));
    }
    Mat4 upper,fore;
    CHECK(SolveArm(chain,1,upper,fore));
    float wrist[3];
    CHECK(GetWristTarget(1,wrist));
    for (int i=0;i<3;++i) CHECK(std::isfinite(wrist[i]));
    scanner=1;
    UpdateMeleePose();
    CHECK(!MeleePoseActive());
    scanner=0;
    g.cinema=true;
    UpdateMeleePose();
    CHECK(!MeleePoseActive());
    g.cinema=false;
    empty=true;
    UpdateMeleePose();
    CHECK(!MeleePoseActive());
    std::puts("Simulated loadouts, paired arm transforms, IK fallback and scanner/cinema guards passed.");
}

static unsigned uploaded;
static float bones[21][12];
static void Capture(UINT reg,const float* data,UINT count)
{
    CHECK(count==3 && reg%3==0 && reg/3<21);
    uploaded |= 1u<<(reg/3);
    std::memcpy(bones[reg/3],data,sizeof(bones[0]));
}

static void CheckDraws()
{
    empty=false;
    g.boneLogFrames=2;
    g.handValid[0]=g.handValid[1]=true;
    float posed[21][3]{};
    const float raw[]={1,0,0,12, 0,1,0,5, 0,0,1,15};
    for (auto& slot : g.slots)
    {
        slot.close=true;
        std::memcpy(slot.raw,raw,sizeof(raw));
    }
    g_melee={};
    g_melee.Update(0,1,2,2);
    g_melee.Update(80,1,2,12);
    g_captureMeleeEntry=true;
    g.handXformValid=false;
    heldType="SMP Rifle";
    DrawCall call{};
    DrawInfo info{};
    info.mask=1;
    info.twoArmed=true;
    call.numVertices=844;
    for (int h=0;h<2;++h)
    {
        const float dir=h ? 1.f : -1.f;
        call.primitiveCount=h ? 425 : 633;
        float* centre=info.centroid[0];
        centre[0]=29.2f*dir; centre[1]=.8f; centre[2]=-61.3f;
        // Even when the cuff folds, the IK seam follows the unfolded heel.
        g_bindArmValid[h]=true;
        g_bindShoulder[h][0]=40.3f*dir;
        g_bindShoulder[h][1]=-6.2f;
        g_bindShoulder[h][2]=-14.8f;
        g_bindWrist[h][0]=36.f*dir;
        g_bindWrist[h][1]=1.7f;
        g_bindWrist[h][2]=-64.5f;
        uploaded=0;
        CHECK(PoseFirstPerson(&Capture,&call,&info,posed,0,true));
        CHECK(uploaded==1 && !TakeSkipDraw());
        float wrist[3],expected[3],unfolded[12];
        MoveBone(raw,unfolded,g.handXform[h]);
        BonePoint(unfolded,centre,expected);
        CHECK(GetWristTarget(h,wrist));
        for (int i=0;i<3;++i) CHECK(std::fabs(wrist[i]-expected[i])<.001f);
    }
    // Each single SMP display list must use the same right-hand transform
    // during the blend as well as full playback, even across the midline.
    g_melee.phase=.5f;
    g.handXformValid=false;
    g_captureMeleeEntry=true;
    info={};
    info.mask=3;
    info.heldModel=2;
    info.leftSlots=3;
    call.numVertices=128;
    for (auto part : {RifleDraw::Single,RifleDraw::SingleMagazine,RifleDraw::SingleBolt})
    {
        info.rifleDraw=part;
        uploaded=0;
        CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1,true));
        CHECK(uploaded==3 && !TakeSkipDraw());
        float expected[12];
        MoveBone(raw,expected,g.handXform[1]);
        for (int k=0;k<12;++k)
            CHECK(bones[0][k]==expected[k] && bones[1][k]==expected[k]);
    }
    heldType="Shotgun";
    info.rifleDraw=RifleDraw::Other;
    for (auto part : {shotgun::Part::Body,shotgun::Part::Pump,shotgun::Part::Chamber})
    {
        info.shotgunDraw=part;
        uploaded=0;
        CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1,true));
        CHECK(uploaded==3 && !TakeSkipDraw());
        float expected[12];
        MoveBone(raw,expected,g.handXform[1]);
        for (int k=0;k<12;++k)
            CHECK(bones[0][k]==expected[k] && bones[1][k]==expected[k]);
    }
    info.shotgunDraw=shotgun::Part::Other;
    heldType="Dual SMP Rifles";
    g.handXformValid=false;
    g_captureMeleeEntry=true;
    info.rifleDraw=RifleDraw::DualScope;
    posed[0][0]=-60; posed[1][0]=60;
    CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1,true));
    CHECK(!MatrixEqual(g.handXform[0],g.handXform[1]));
    for (int h=0;h<2;++h)
    {
        float expected[12];
        MoveBone(raw,expected,g.handXform[h]);
        for (int k=0;k<12;++k) CHECK(bones[h][k]==expected[k]);
    }
    info.rifleDraw=RifleDraw::Other;
    g_lastMatchesGlove=false;
    call.numVertices=340; call.primitiveCount=310;
    CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1,false) && TakeSkipDraw());
    heldType="Sniper Rifle";
    CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1,false) && TakeSkipDraw());
    call.numVertices=1260; call.primitiveCount=1562;
    info.rifleDraw=RifleDraw::Sniper;
    // The cached dual scope has a left slot. Both sniper bones must
    // still follow the firing hand even with the old split in the cache.
    uploaded=0;
    CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1,true) && !TakeSkipDraw() && uploaded==3);
    float rightBone[12];
    MoveBone(raw,rightBone,g.handXform[1]);
    for (int k=0;k<12;++k) CHECK(bones[0][k]==rightBone[k] && bones[1][k]==rightBone[k]);
    info.rifleDraw=RifleDraw::Other;
    call.numVertices=340; call.primitiveCount=310;
    heldType="Dual Shotguns";
    CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1,false) && TakeSkipDraw());
    for(int hand=0;hand<2;++hand) {
        info.shotgunDraw=IdentifyShotgunDraw(hand ? 0x227a6e7f : 0xd6ef1a13);
        CHECK(info.shotgunDraw==(hand ? shotgun::Part::DualRight : shotgun::Part::DualLeft));
        muzzle::hidden=1u<<hand;
        uploaded=0;
        CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1,true) && TakeSkipDraw() && !uploaded);
        muzzle::hidden=1u<<(1-hand);
        uploaded=0;
        CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1,true) && !TakeSkipDraw());
        float expected[12];
        MoveBone(raw,expected,g.handXform[hand]);
        for(int k=0;k<12;++k) CHECK(bones[0][k]==expected[k] && bones[1][k]==expected[k]);
        muzzle::hidden=0;
    }
    scanner=1;
    UpdateMeleePose();
    CHECK(!MeleePoseActive());
    g.replaceThisFrame=true;
    g_gameCamValid=true;
    D3DMATRIX scan{};
    CHECK(GetScannerTransform(&scan));
    Mat4 head=InverseRigid(g.eyes[0].eyeFromCamera);
    for (int i=0;i<3;++i)
        head.m[3][i]=.5f*(g.eyes[0].offsetCm[i]+g.eyes[1].offsetCm[i]);
    CHECK(MatrixEqual(FromD3D(scan),Mul(Mul(g.frameCamera,head),InverseRigid(g.frameRender))));
    std::puts("Draw uploads, folded cuff seams, single SMP model parts, crossed dual slots and scanner exclusion passed.");
}

static void CheckHandling()
{
    // Check real indexed positions and bind bone numbers, including both
    // detail levels. Do not export any game meshes.
    std::ifstream source("../Area 51 Game/AREA-51/LEVELS/CAMPAIGN/SEARCH/RESOURCE.000",std::ios::binary);
    auto verify=[&](int offset,int bytes,int directory,int lists,bool dual) {
        std::vector<unsigned char> data(bytes);
        source.seekg(offset);
        CHECK(source.read(reinterpret_cast<char*>(data.data()),bytes));
        auto word=[&](int p) {
            CHECK(p>=0 && p<=bytes-4);
            uint32_t n;
            std::memcpy(&n,&data[p],4);
            return n;
        };
        for (int i=0;i<lists;++i) {
            const int entry=directory+48*i;
            const unsigned count=word(entry), indices=20+word(entry+4), vertices=20+word(entry+20);
            const unsigned bone=word(24+word(entry+36));
            uint32_t hash=2166136261u;
            CHECK(indices+2*count<=data.size());
            for (unsigned n=0;n<count;++n) {
                uint16_t index;
                std::memcpy(&index,&data[indices+2*n],2);
                for (int j=0;j<3;++j) hash=(hash^word(vertices+48*index+4*j))*16777619u;
            }
            using Part=shotgun::Part;
            const auto part=IdentifyShotgunDraw(hash);
            CHECK(part!=Part::Other);
            if (dual) CHECK(part==((bone==3 || bone==4 || bone==5) ? Part::DualLeft : Part::DualRight));
            else if (bone==2) CHECK(part==Part::Pump);
            else if (bone==3 || bone==4) CHECK(part==(count==54 ? Part::Latch : Part::Door));
        }
    };
    verify(14427588,128340,127480,18,false);
    verify(13993176,214948,213560,29,true);
    std::puts("All 47 retail shotgun display lists, latch, doors, pumps and dual sides passed.");
    // Rigid body follows equip and reload translations.
    auto savedFrame=g.frameRender, savedHand=g.localFromHand[1];
    g.frameRender=g.localFromHand[1]=Identity();
    shotgun::sample=true;
    DrawInfo hatch{};
    hatch.shotgunDraw=shotgun::Part::Root;
    hatch.refs[0]=20;
    for (int k=0;k<3;++k) { hatch.boxMin[0][k]=-2; hatch.boxMax[0][k]=2; }
    float bone[]={1,0,0,2,0,1,0,-21,0,0,1,18};
    MoveShotgunPart(hatch,0,bone);
    CHECK(shotgun::sampleSurface[1]==-21);
    bone[7]=3;
    ++g_frameNo;
    MoveShotgunPart(hatch,0,bone);
    CHECK(shotgun::sampleSurface[0]==2 && shotgun::sampleSurface[1]==3 && shotgun::sampleSurface[2]==18);
    // v0.1.148 (user: the shotgun's grip flashes constantly). The body sways a
    // little every frame. The pump must sit on THIS frame's body in every pass,
    // whether it is drawn before or after the body.
    {
        shotgun::align=true;
        DrawInfo pumpDraw{};
        pumpDraw.shotgunDraw=shotgun::Part::Pump;
        for (int order=0;order<2;++order)
            for (int n=0;n<40;++n) {
                ++g_frameNo;
                const float sway=1.5f*std::sin(.7f*n);
                const float live[]={-1,0,0,2+sway,0,1,0,-21+.5f*sway,0,0,-1,18-sway};
                float first[12],body[12],second[12];
                std::copy_n(live,12,first);
                std::copy_n(live,12,body);
                std::copy_n(live,12,second);
                if (order) MoveShotgunPart(hatch,0,body);
                MoveShotgunPart(pumpDraw,0,first);
                if (!order) MoveShotgunPart(hatch,0,body);
                MoveShotgunPart(pumpDraw,0,second);
                for (int k=0;k<12;++k) {
                    CHECK(first[k]==second[k]);
                    CHECK(std::fabs(first[k]-live[k])<.001f);
                }
            }
        // The game's own pump clip after a shot is still cancelled.
        float worst=0;
        for (int n=0;n<30;++n) {
            ++g_frameNo;
            const float slide=6.f*std::sin(3.14159f*n/29.f);
            float pumpBone[]={-1,0,0,2,0,1,0,-21,0,0,-1,18-slide}, bodyBone[]={-1,0,0,2,0,1,0,-21,0,0,-1,18};
            MoveShotgunPart(pumpDraw,0,pumpBone);
            MoveShotgunPart(hatch,0,bodyBone);
            worst=(std::max)(worst,std::fabs(pumpBone[11]-18.f));
        }
        CHECK(worst<.7f);
        shotgun::align=false;
        std::puts("Shotgun pump stays on the swaying body in every pass and draw order.");
    }
    shotgun::sample=false;
    g.frameRender=savedFrame; g.localFromHand[1]=savedHand;
    ItemWeight weight;
    const Mat4 start=Identity(), next=Mul(PitchUp(5),Translation(0,0,3));
    const float pistol=ItemWeight::ScaleFor("Desert Eagle");
    CHECK(std::fabs(pistol-1.3225f)<.0001f);
    for (auto type:{"Dual Eagles","Frag Grenade","Jumping Bean","Scanner","Mutation"})
        CHECK(ItemWeight::ScaleFor(type)==pistol);
    for (auto type:{"SMP Rifle","Dual SMP Rifles","Shotgun","Dual Shotguns","Sniper Rifle","BBG","Meson Cannon"})
        CHECK(std::fabs(ItemWeight::ScaleFor(type)/pistol-1.30f)<.0001f);
    CHECK(MatrixEqual(weight.Follow(start,1,10,pistol,false),start));
    const Mat4 follow=weight.Follow(next,1,21,pistol,false);
    CHECK(follow.m[3][2]<3 && follow.m[3][2]>=2.205f && follow.m[2][1]<next.m[2][1]);
    ItemWeight linear;
    linear.Follow(start,1,10,pistol,false);
    CHECK(std::fabs(linear.Follow(Translation(0,0,3),1,21,pistol,false).m[3][2]-2.2065f)<.001f);
    const float scale=ItemWeight::ScaleFor("Shotgun");
    CHECK(MatrixEqual(weight.Follow(next,2,32,scale,true),next));
    CHECK(MatrixEqual(weight.Follow(start,2,500,scale,true),start));
    const auto weighted=weight.Follow(Translation(0,0,3),2,511,scale,true);
    CHECK(std::fabs(weighted.m[3][2]-(3.f-1.058f*1.30f))<.001f);
    {
        const auto before=g;
        const auto type=heldType;
        const bool wasEmpty=empty;
        heldType="Shotgun"; empty=false;
        g.active=g.headAim=g.haveFrameCamera=g.haveSceneProj=g.posesValid=g.handValid[1]=true;
        g.bodyYawValid=g.frameAnglesValid=true;
        g.cinema=g.scanAim=g.aimDistanceValid=false;
        g.eye=0; g.frameRender=g.frameCamera=g.sceneProj=Identity();
        g.localFromHand[1]=weight.Follow(next,2,522,scale,true);
        CHECK(g.localFromHand[1].m[2][1]<next.m[2][1]);
        D3DMATRIX view{},projection{};
        float origin[3],dir[3];
        CHECK(GetLaser(&view,&projection,origin,dir));
        for(int k=0;k<3;++k) {
            CHECK(std::fabs(dir[k]-g.localFromHand[1].m[2][k])<.001f);
            CHECK(std::fabs(origin[k]-g.localFromHand[1].m[3][k])<.001f);
        }
        SetActiveEye(1,true);
        CHECK(g.aim.valid && g.handAimUsed && std::fabs(g.aimLocalPitch-std::asin(dir[1]))<.001f);
        g=before; heldType=type; empty=wasEmpty;
    }
    SupportMotion motion;
    CHECK(MatrixEqual(motion.Adjustment(start,100),start));
    motion.shot=101; motion.firing=true;
    const auto adjusted=Mul(next,motion.Adjustment(next,110));
    CHECK(std::fabs(adjusted.m[3][2]-1.95f)<.001f);
    CHECK(std::fabs(adjusted.m[2][1]-std::sin(3.25f*.01745329f))<.001f);
    CHECK(MatrixEqual(motion.Adjustment(next,300),start));
    const auto saved=g;
    const auto oldType=heldType;
    heldType="SMP Rifle";
    g_melee={};
    g.frameCamera=Identity();
    g.twoHandGrip=g.handValid[0]=g.handValid[1]=true;
    g.dualWeapon=false;
    SetLeftGripOnGun(true);
    DrawInfo info{};
    DrawCall call{};
    call.numVertices=844; call.primitiveCount=633;
    info.mask=3;
    const float right[]={30.739f,1.792f,-69.264f};
    std::memcpy(info.centroid[0],right,sizeof right);
    std::memcpy(info.centroid[1],kPalmBind[0],sizeof right);
    const float* offset=GetConfig().gunOffset;
    for(int step=0;step<2;++step) {
        const Mat4 base=Translation(-offset[0],-offset[1],-offset[2]);
        for(int h=0;h<2;++h) {
            g.handXform[h]=g.armXform[h]=base;
            const auto* c=info.centroid[h];
            const float raw[]={1,0,0,-c[0],0,1,0,-c[1],0,0,1,-c[2]+step*4.f};
            std::memcpy(g.slots[h].raw,raw,sizeof raw);
        }
        ++g_frameNo;
        StabilizeSupport(call,info);
        float raw[3],shown[3],at[3];
        BonePoint(g.slots[1].raw,info.centroid[1],raw);
        TransformPoint(raw,g.armXform[0],shown);
        rifle::SupportPoint(at);
        CHECK(std::fabs(shown[2]-at[2]-step*2.6f)<.01f);
        CHECK(std::fabs(shown[0]-at[0])<.01f && std::fabs(shown[1]-at[1])<.01f);
        CHECK(NoteSupportShot());
    }
    heldType="Shotgun";
    shotgun::attached=true;
    g.frameRender=Identity();
    g.localFromHand[1]=Translation(3,-5,9);
    for (float travel : {0.f,5.f,11.f,0.f}) {
        shotgun::travel=travel;
        ++g_frameNo;
        StabilizeSupport(call,info);
        float raw[3],shown[3];
        BonePoint(g.slots[1].raw,info.centroid[1],raw);
        TransformPoint(raw,g.armXform[0],shown);
        CHECK(std::fabs(shown[2]-(53.f-travel))<.01f);
        CHECK(std::fabs(shown[0]-5.f)<.01f && std::fabs(shown[1]+4.f)<.01f);
        CHECK(NoteSupportShot());
    }
    shotgun::attached=false;
    SetLeftGripOnGun(false);
    CHECK(!NoteSupportShot());
    g=saved;
    heldType=oldType;
    std::puts("Bounded weight, item change, pause, supported recoil and recovery passed.");
}

static void CheckBbgSteadiness()
{
    const float scale=ItemWeight::ScaleFor("BBG");
    for (const int hz:{72,90,120}) {
        ItemWeight oldGrip,steady;
        double before=0,after=0;
        const float tip[3]={0,5.874f,86.81f};
        for (int i=0;i<240;++i) {
            const float sign=i%2 ? 1.f : -1.f;
            const auto pose=Mul(PitchUp(sign*.23f),Translation(sign*.12f,sign*.1f,0));
            // Simulate a prediction clock with a coarser host timer.
            const auto tick=ULONGLONG(i*1000/hz/15)*15;
            float p[3],q[3];
            TransformPoint(tip,oldGrip.Follow(pose,7,tick,scale,false),p);
            TransformPoint(tip,steady.Follow(pose,7,tick,scale,false,true,1.f/hz),q);
            if (i>24) for (int k=0;k<3;++k) {
                before+=(p[k]-tip[k])*(p[k]-tip[k]);
                after+=(q[k]-tip[k])*(q[k]-tip[k]);
            }
        }
        CHECK(after<.5*before);
        std::printf("BBG %d Hz simulated alternating shake, barrel RMS %.3f -> %.3f cm.\n",
                    hz,std::sqrt(before/215),std::sqrt(after/215));
    }
    ItemWeight normal,steady;
    const auto turn=Mul(PitchUp(8),Translation(3,0,0));
    normal.Follow(Identity(),1,10,scale,false);
    steady.Follow(Identity(),1,10,scale,false,true,.011f);
    CHECK(MatrixEqual(normal.Follow(turn,1,21,scale,false),steady.Follow(turn,1,21,scale,false,true,.011f)));
    CHECK(MatrixEqual(steady.Follow(Identity(),1,98,scale,false,true,.011f),Identity()));
    CHECK(MatrixEqual(steady.Follow(turn,2,109,scale,false,true,.011f),turn));
}

static void CheckMeson()
{
    std::ifstream file("../Area 51 Game/AREA-51/LEVELS/CAMPAIGN/ASCEND1/RESOURCE.000",std::ios::binary);
    std::vector<unsigned char> mesh(150948), arms(331559);
    CHECK(file.seekg(16315960) && file.read(reinterpret_cast<char*>(mesh.data()),mesh.size()));
    CHECK(file.seekg(19908835) && file.read(reinterpret_cast<char*>(arms.data()),arms.size()));
    const char idle[]="MSN_PLR_Idle_01";
    CHECK(std::search(arms.begin(),arms.end(),idle,idle+sizeof(idle)-1)!=arms.end());
    auto word=[&](size_t p){unsigned v; CHECK(p+4<=mesh.size());std::memcpy(&v,mesh.data()+p,4);return v;};
    auto link=[&](unsigned offset){
        for(size_t i=mesh.size()-16*word(12);i<mesh.size();i+=16)
            if(20+word(i)==offset) return 20+word(i+8);
        CHECK(false); return 0u;
    };
    CHECK(link(168)==3540);
    for(unsigned i=0;i<16;++i){
        if(i==6) continue; // multibone distortion field
        const auto p=3540+i*28, refs=word(p), count=word(p+8), ix=link(p+4), v=link(p+12);
        uint32_t hash=2166136261u;
        for(unsigned j=0;j<refs;++j){
            const auto id=word(ix+2*j)&65535u;
            CHECK(id<count);
            for(unsigned k=0;k<3;++k) hash=(hash^word(v+48*id+4*k))*16777619u;
        }
        CHECK(MesonSection(hash,count,refs/3,1)==(i<10));
        CHECK(!MesonSection(hash^1,count,refs/3,1));
    }
    std::puts("PASS: Meson native arm idle clip and nine player weapon lists, NPC lists excluded.");
}

static void CheckBbg()
{
    CheckBbgSteadiness();
    const auto saved=g;
    const auto oldType=heldType;
    g_melee={}; empty=false; scanner=0; heldType="BBG";
    g.frameCamera=g.frameRender=Identity();
    g.active=g.posesValid=g.handValid[0]=g.handValid[1]=true;
    g.cinema=false;
    g.boneLogFrames=2;
    g.handXformValid=false;
    g.localFromHandRaw[0]=g.localFromHand[0]=Mul(RollAboutForward(24),Translation(35,-8,40));
    g.localFromHand[1]=Mul(PitchUp(27),Translation(-22,-9,38));
    SetLeftGripOnGun(false);
    ++g_frameNo;
    CHECK(ComputeHandXform() && !TwoHandGrip());
    std::ifstream file("../Area 51 Game/AREA-51/LEVELS/CAMPAIGN/LIESPAST/RESOURCE.000",std::ios::binary);
    std::vector<unsigned char> mesh(211652);
    CHECK(file.seekg(15354224) && file.read(reinterpret_cast<char*>(mesh.data()),mesh.size()));
    auto word=[&](size_t p){
        CHECK(p+4<=mesh.size()); unsigned v;
        std::memcpy(&v,mesh.data()+p,4); return v;
    };
    auto link=[&](unsigned offset){
        for(size_t i=mesh.size()-16*word(12);i<mesh.size();i+=16)
            if(20+word(i)==offset) return 20+word(i+8);
        CHECK(false);return 0u;
    };
    CHECK(link(168)==3380 && word(12)==114);
    float posed[21][3]{};
    auto& slot=g.slots[0];slot.close=true;
    const auto* grip=GetConfig().gunOffset;
    const float base[]={-1,0,0,grip[0],0,1,0,grip[1],0,0,-1,grip[2]};
    g_lastMatchesGlove=false;
    for (unsigned i=0;i<34;++i) {
        const auto at=3380+i*28,refs=word(at),n=word(at+8),ix=link(at+4),v=link(at+12);
        uint32_t hash=2166136261u;
        for(unsigned j=0;j<refs;++j) {
            const auto id=word(ix+j*2)&65535;
            CHECK(id<n && word(v+48*id+12)==0);
            for(unsigned k=0;k<3;++k) hash=(hash^word(v+48*id+4*k))*16777619u;
        }
        const auto part=bbg::Identify(hash,n,refs/3,1);
        CHECK((part!=bbg::Part::None)==(i<28));
        DrawInfo info{}; info.mask=1; info.bbgPart=part;
        CHECK(!info.StowedLongGun(false) && info.StowedLongGun(true)==(i<28));
        CHECK(bbg::Identify(hash^1,n,refs/3,1)==bbg::Part::None);
        CHECK(bbg::Identify(hash,n,refs/3,3)==bbg::Part::None);
        if (i>=28) continue;
        CHECK((part==bbg::Part::Body)==(i==5));
        CHECK((part==bbg::Part::Barrel)==(i==4));
        if (i==5) {
            // Both ends of the actual narrow underside strip. A moved
            // palm and grab volume must still meet that strip.
            bool ends[2][2]{};
            for (unsigned j=0;j<n;++j) {
                float xyz[3]; std::memcpy(xyz,mesh.data()+v+j*48,sizeof xyz);
                const float z=-xyz[2],dx=-xyz[0]-bbg::rail[0];
                const int end=z>10.f;
                if (std::fabs(z-(end ? 19.88f : .14f))>.02f ||
                    std::fabs(xyz[1]-(end ? -5.59f : -6.12f))>.02f) continue;
                const auto slope=PitchUp(bbg::pitch);
                CHECK(std::fabs(bbg::rail[1]+(z-bbg::rail[2])*slope.m[2][1]-xyz[1])<.02f);
                CHECK(std::fabs(std::fabs(dx)-(end ? .76f : 1.26f))<.02f);
                ends[end][dx>0]=true;
            }
            for (auto& pair:ends) CHECK(pair[0] && pair[1]);
            // v0.9.69: support hand near the rear of the rail; width read at that point.
            CHECK(bbg::rail[2]>=1 && bbg::rail[2]<=2.5f &&
                  std::fabs(bbg::halfWidth-(1.26f-.5f*(bbg::rail[2]-.14f)/19.74f))<.03f);
        }
        DrawCall call{}; call.numVertices=n; call.primitiveCount=refs/3;
        std::memcpy(slot.raw,base,sizeof base);
        if (i==4 || i==3) slot.raw[11]+=22.f; // extended barrel and front cover
        float expected[12];
        MoveBone(slot.raw,expected,g.handXform[1]);
        uploaded=0;
        CHECK(PoseFirstPerson(&Capture,&call,&info,posed,-1.f,false) && uploaded==1);
        CHECK(!info.leftSlots && slot.applied==-2);
        for(int k=0;k<12;k++) CHECK(std::fabs(expected[k]-bones[0][k])<.001f);
    }
    Mat4 rail;
    CHECK(g_bbgRail.Local(rail));
    CHECK(!LeftHandAtGunGrip());
    g.localFromHand[0]=Mul(Translation(0,-5,15),rail);
    CHECK(LeftHandAtGunGrip()); // The added forward contact covers this point.
    g.localFromHand[0]=Mul(Translation(3,-5,1),rail);
    CHECK(LeftHandAtGunGrip());
    Mat4 flash=Translation(grip[0],grip[1]+5.874f,grip[2]+86.81f);
    const auto expected=Mul(flash,g.handXform[1]);
    float fx[16]; std::memcpy(fx,flash.m,sizeof fx);
    CHECK(MoveMuzzleFx(0,fx));
    ++g_frameNo;
    g.handXformValid=false;
    std::memcpy(fx,flash.m,sizeof fx);
    CHECK(MoveMuzzleFx(0,fx));
    ++testWeapon;
    float other[16]; std::memcpy(other,flash.m,sizeof other);
    CHECK(!MoveMuzzleFx(0,other) && !std::memcmp(other,flash.m,sizeof other));
    --testWeapon;
    std::memcpy(flash.m,fx,sizeof fx);
    CHECK(MatrixEqual(expected,flash));
    int left=0;
    for(int step=0;step<5;step++) {
        const bool support=step>0 && step<4;
        SetLeftGripOnGun(support);
        ++g_frameNo;
        g.localFromHand[0]=g.localFromHandRaw[0];
        g.localFromHand[1]=Mul(Mul(PitchUp(step*24.f),RollAboutForward(step*53.f)),Translation(-10,5,48));
        g.handXformValid=false;
        CHECK(ComputeHandXform() && TwoHandGrip()==support);
        float moved[12]; MoveBone(base,moved,g.handXform[1]); NoteBbgBody(moved);
        CHECK(g_bbgRail.Local(rail));
        const auto* wrap=CurrentSupportPose();
        CHECK(!!wrap==support);
        float thumbZ[3]={};
        for (const auto& b:g_template) if(!b.hand) {
            DrawInfo info{};info.mask=1;info.twoArmed=true;
            DrawCall call{};call.numVertices=b.vertices;call.primitiveCount=b.triangles;
            std::memcpy(info.centroid[0],b.centre,sizeof b.centre);
            g_lastMatchesGlove=MatchesGloveTemplate(call,info);
            CHECK(g_lastMatchesGlove);
            uploaded=0;
            CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1.f,false) && uploaded==1);
            float want[12];
            MoveBone(b.rel,want,wrap ? wrap->Map(b) : TemplateHandWorld(0));
            for(int k=0;k<12;k++) CHECK(std::fabs(want[k]-bones[0][k])<.001f);
            if (support && b.vertices==844) {
                float world[3],p[3];BonePoint(bones[0],b.centre,world);
                TransformPoint(world,InverseRigid(rail),p);
                if(std::fabs(b.centre[2]+68.19f)<.1f) CHECK(std::fabs(p[1]+2.1f)<.02f);
                if(b.centre[0]>-24.f && b.centre[1]<0) {
                    const int joint=b.centre[2]>-70 ? 0 : b.centre[2]>-73 ? 1 : 2;
                    thumbZ[joint]=p[2];
                    CHECK(p[0]>bbg::halfWidth);
                    if(joint==2) CHECK(p[0]<3.f && p[1]>1 && p[1]<3.2f);
                }
                if(b.centre[2]<-80 && b.centre[1]<1.6f) CHECK(p[0]<-1.4f && p[0]>-2.8f && p[1]>.1f && p[1]<3.2f);
            }
            ++left;
        }
        if (support) CHECK(thumbZ[0]>4 && thumbZ[1]>thumbZ[0]+1 && thumbZ[2]>thumbZ[1]+1);
        float wrist[3],axis[3],target[3];
        CHECK(GetGloveWrist(0,wrist,axis) && GetWristTarget(0,target));
        for(int k=0;k<3;k++) CHECK(std::fabs(target[k]-wrist[k])<.001f);
    }
    CHECK(left>=150);
    heldType="Sniper Rifle";
    CHECK(!g_bbgRail.Local(rail));
    g_bbgRail={};g_lastMatchesGlove=false;
    heldType=oldType;g=saved;
    std::puts("PASS: BBG 28 player parts, six excluded NPC lists, moving barrel flash, free glove, rail grip, turns, wrist and release.");
}

static void CheckMagazine()
{
    const auto saved=g;
    g_melee={}; empty=false; scanner=0;
    g.frameRender=Identity();
    g.handValid[0]=g.handValid[1]=true;
    g.boneLogFrames=2;
    g.twoHandGrip=false; g.dualWeapon=false; SetLeftGripOnGun(true);
    heldType="SMP Rifle";
    g.frameCamera=Identity();
    g.localFromHand[0]=Translation(-80,10,0);
    for (const char* type:{"SMP Rifle","Sniper Rifle"}) for (float angle:{0.f,65.f,-85.f,135.f}) {
        heldType=type;
        ++g_frameNo;
        g.handXformValid=false;
        g.localFromHand[1]=Mul(Mul(PitchUp(angle),RollAboutForward(angle)),Translation(angle,3,44));
        g.handValid[0]=angle!=65.f;
        CHECK(ComputeHandXform() && TwoHandGrip() && CurrentSupportPose());
        CHECK(MatrixEqual(g.handXform[0],g.handXform[1]));
    }
    SetLeftGripOnGun(false); g.handXformValid=false;
    CHECK(ComputeHandXform() && !TwoHandGrip() && !CurrentSupportPose());
    g.twoHandGrip=true; SetLeftGripOnGun(true);
    g.localFromHand[1]=Mul(PitchUp(25),Translation(4,8,15));
    for (float travel : {-1.f,0.f,5.f,11.f,0.f}) {
        ++g_frameNo;
        const bool pump=travel>=0;
        heldType=pump ? "Shotgun" : "SMP Rifle";
        shotgun::attached=pump;
        shotgun::travel=travel;
        D3DMATRIX local;
        CHECK(pump ? shotgun::SupportFrame(local) : rifle::SupportFrame(local));
        const auto inv=InverseRigid(Mul(FromD3D(local),g.localFromHand[1]));
        const auto* wrap=CurrentSupportPose();
        CHECK(wrap);
        for(const auto& b:g_template) if (!b.hand && b.vertices==844) {
            float bone[12],world[3],p[3];
            MoveBone(b.rel,bone,wrap->Map(b));
            BonePoint(bone,b.centre,world);
            TransformPoint(world,inv,p);
            const float side=pump ? 4.95f : 3.1f;
            if (std::fabs(b.centre[2]+68.19f)<.1f) {
                CHECK(std::fabs(p[0])<.01f && std::fabs(p[2])<.01f && std::fabs(p[1]+2.1f)<.01f);
            }
            if (b.centre[0]>-22.2f && b.centre[1]<0)
                CHECK(p[0]>side && p[0]<side+1 && p[1]>4);
            else if (b.centre[2]<-80 && b.centre[1]<1.6f)
                CHECK(p[0]<-side+.15f && p[0]>-side-1.f && p[1]>1 && std::fabs(p[2])<5);
        }
    }
    g.twoHandGrip=false; SetLeftGripOnGun(false); shotgun::attached=false;
    CHECK(!CurrentSupportPose());
    const float sizes[3][3]={{2.6f,12.f,3.6f},{3.7f,15.4f,11.6f},{4.f,9.6f,6.f}};
    for(int model=0;model<3;++model) {
        heldType=model==2 ? "Shotgun" : model ? "SMP Rifle" : "Desert Eagle";
        const auto* size=sizes[model];
        std::memcpy(reload::dimensions,size,sizeof reload::dimensions);
        D3DMATRIX hand;
        ToD3D(Identity(),&hand);
        const auto neutral=model==2 ? items::ShellFrame(hand,size) : items::MagazineFrame(hand,size,true);
        if (model!=2) {
            CHECK(neutral._22>.999f && neutral._33>.999f);
            items::MagazineGrip grip;
            for (float up:{-1.f,1.f}) for (float forward:{-1.f,1.f}) {
                auto reversed=hand;
                reversed._11=up*forward; reversed._22=up; reversed._33=forward;
                grip.Grab(reversed,hand);
                const auto aligned=grip.Frame(reversed,size);
                const auto previous=items::MagazineFrame(reversed,size);
                CHECK(aligned._11>.999f && aligned._22>.999f && aligned._33>.999f);
                for(int k=0;k<3;++k) CHECK(aligned.m[3][k]==previous.m[3][k]);
                // No second flip after pickup, even if the player turns.
                D3DMATRIX turned;
                ToD3D(Mul(FromD3D(reversed),RollAboutForward(155)),&turned);
                CHECK(MatrixEqual(FromD3D(grip.Frame(turned,size)),Mul(FromD3D(aligned),RollAboutForward(155))));
            }
        }
        const Mat4 original=FromD3D(neutral);
        CHECK(MatrixEqual(Mul(original,InverseRigid(original)),Identity()));
        reload::carrying=true;
        for(int turn=0;turn<3;++turn) {
            ++g_frameNo;
            const auto tracked=turn ? Mul(PitchUp(26),Translation(15,-7,28)) : Identity();
            ToD3D(tracked,&hand);
            reload::model=model==2 ? items::ShellFrame(hand,size) : items::MagazineFrame(hand,size,true);
            if (turn==2) {
                ToD3D(Translation(15,-7,28),&reload::model);
            } else CHECK(MatrixEqual(FromD3D(reload::model),Mul(original,tracked)));
            const auto frame=FromD3D(reload::model);
            const auto* pose=CurrentMagazinePose();
            CHECK(pose && HoldingMagazine());
            DrawInfo info{};
            info.mask=1; info.twoArmed=true;
            DrawCall call{};
            float posed[21][3]{};
            int pieces=0,pads=0;
            float heelZ=0,palmZ=0;
            for(const auto& b:g_template) if (!b.hand) {
                call.numVertices=b.vertices; call.primitiveCount=b.triangles;
                std::memcpy(info.centroid[0],b.centre,sizeof b.centre);
                g_lastMatchesGlove=MatchesGloveTemplate(call,info);
                CHECK(g_lastMatchesGlove);
                uploaded=0;
                CHECK(PoseFirstPerson(&Capture,&call,&info,posed,0,false) && uploaded==1);
                float expected[12],world[3],p[3];
                MoveBone(b.rel,expected,pose->Map(b));
                for(int k=0;k<12;++k) CHECK(std::fabs(expected[k]-bones[0][k])<.001f);
                BonePoint(bones[0],b.centre,world);
                TransformPoint(world,InverseRigid(frame),p);
                if (b.vertices==46) CHECK(MatrixEqual(pose->Map(b),pose->palm));
                if (b.vertices==654) CHECK(!MatrixEqual(pose->Map(b),pose->palm));
                if (b.vertices==844) {
                    if (std::fabs(b.centre[2]+61.339f)<.1f) {
                        float wrist[3],relative[3];
                        CHECK(GetWristTarget(0,wrist));
                        TransformPoint(wrist,InverseRigid(frame),relative);
                        heelZ=relative[2];
                    }
                    if (model==2 && turn==0 && std::fabs(b.centre[2]+68.195f)<.1f) {
                        // Carried shells: the wrist is behind the palm, as on the real hand.
                        float wrist[3];
                        CHECK(GetWristTarget(0,wrist));
                        std::printf("Shell hand: palm %.1f %.1f %.1f, wrist %.1f %.1f %.1f\n",world[0],world[1],world[2],wrist[0],wrist[1],wrist[2]);
                        CHECK(wrist[2]<world[2]-4.f && std::fabs(wrist[0]-world[0])<4.f && std::fabs(wrist[1]-world[1])<4.f);
                    }
                    if (std::fabs(b.centre[2]+68.195f)<.1f) palmZ=p[2];
                    if (model!=2) {p[0]=-p[0];p[2]=-p[2];}
                    const float halfW=.5f*size[0],halfD=.5f*size[2];
                    const float halfH=.5f*size[1];
                    CHECK(std::fabs(p[0])>=halfW || std::fabs(p[1])>=halfH || std::fabs(p[2])>=halfD);
                    if (b.centre[0]>-22.2f && b.centre[1]<0) {
                        CHECK(p[0]>halfW && p[0]<halfW+1.5f && p[1]<2.f);
                        ++pads;
                    } else if (b.centre[2]<-80 && b.centre[1]<1.6f) {
                        CHECK(p[2]<-halfD && p[2]>-halfD-1.5f);
                        ++pads;
                    }
                }
                ++pieces;
            }
            CHECK(pieces==31 && pads==5);
            if (model!=2) {
                std::printf("Magazine %d pose %d, heel %.2f, palm %.2f\n",model,turn,heelZ,palmZ);
                CHECK(palmZ>heelZ+2.f);
            }
        }
        reload::carrying=false;
        ++g_frameNo;
        CHECK(!HoldingMagazine() && !CurrentMagazinePose());
    }
    g_lastMatchesGlove=false;
    g=saved;
    std::puts("Magazine and shotgun refill poses, tracked rotations, 31 left glove pieces and release passed.");
}

static void CheckSlidePinch()
{
    const auto saved=g;
    const auto original=heldType;
    heldType="Desert Eagle"; empty=false; scanner=0; anim=2;
    g_melee={}; g.cinema=g.dualWeapon=g.twoHandGrip=g_freezeArms=false;
    g.handValid[0]=g.handValid[1]=true;
    g.boneLogFrames=2;
    g.localFromHand[0]=Translation(9,3,15);
    g.localFromHand[1]=Mul(Mul(PitchUp(26),RollAboutForward(-33)),Translation(4,8,15));
    for(bool trigger:{true,false}) for(float width:{1.4f,1.8f,2.35f}) {
        reload::racking=false;
        reload::triggerPinch=trigger;
        // Use the measured height and rear from the last play session.
        for(int i=0;i<12;++i) for(float sign:{-1.f,1.f}) {
            const float x=-2.8f+sign*width;
            g_gunPoints.insert(g_gunPoints.end(),{x,-9.1f,16.8f,x,-4.f,16.0f,
                x,11.5f,18.3f,x,9.5f,20.8f});
        }
        g_gunPointsFrame=++g_frameNo;
        FinishGunFrame();
        CHECK(std::fabs(g_slideHalfWidth-width)<.001f);
        CHECK(g_gunGeo.slideBack[1]==0 && g_gunGeo.slideBack[2]==-1);
        reload::racking=true;
        float reference[31][3]{};
        for(float travel:{0.f,2.f,5.f,5.6f,3.f}) {
            ++g_frameNo;
            if (travel==5.f) {
                g_frameNo+=12; // temporarily no geometry samples
                GunGeometry held{};
                CHECK(GetGunGeometry(held) && std::fabs(held.slideRear[2]-18.3f)<.001f);
            }
            // A different sight sample must not move the pinched fingers.
            g_gunPoints.assign(180,0.f);
            for (int i=0;i<30;++i) g_gunPoints[3*i+1]=15.f;
            g_gunPointsFrame=g_frameNo;
            FinishGunFrame();
            g.frameRender=Mul(PitchUp(-12),Translation(travel,-4,9));
            g.handXformValid=false;
            SetSlideBack(travel);
            const auto* pose=CurrentSlidePose();
            CHECK(pose && LeftReloadPose() && !HoldingMagazine());
            const auto toHand=Mul(g.frameRender,InverseRigid(g.localFromHand[1]));
            if (!travel && width==1.8f) {
                DrawCall glove{}; glove.numVertices=844; glove.primitiveCount=633;
                float drawn[12],at[3],local[3],back[3];
                const auto* palm=FindTemplate(glove,kPalmBind[0]);
                MoveBone(palm->rel,drawn,Mul(pose->palm,toHand));
                BonePoint(drawn,palm->centre,at);
                for(int k=0;k<3;++k) { back[k]=drawn[4*k+1]; local[k]=at[k]-(k==0 ? -2.8f : k==1 ? 10.7f : 18.3f); }
                std::printf("%s: back of hand (%.2f %.2f %.2f), palm from slide rear (%.1f %.1f %.1f).\n",
                            trigger ? "Trigger pinch" : "Grip overhand",back[0],back[1],back[2],local[0],local[1],local[2]);
                CHECK(back[1]>(trigger ? .9f : .5f));   // knuckles up either way, level for the pinch
                if (trigger) CHECK(local[1]<5.f);     // palm behind the slide, not over it
            }
            int count=0,contacts=0;
            DrawInfo info{}; info.mask=1; info.twoArmed=true;
            DrawCall call{}; float posed[21][3]{};
            for(const auto& b:g_template) if(!b.hand) {
                call.numVertices=b.vertices; call.primitiveCount=b.triangles;
                std::memcpy(info.centroid[0],b.centre,sizeof b.centre);
                g_lastMatchesGlove=MatchesGloveTemplate(call,info);
                uploaded=0;
                CHECK(g_lastMatchesGlove && PoseFirstPerson(&Capture,&call,&info,posed,0,false) && uploaded==1);
                float expected[12],world[3],p[3];
                MoveBone(b.rel,expected,pose->Map(b));
                for(int k=0;k<12;++k) CHECK(std::fabs(expected[k]-bones[0][k])<.001f);
                BonePoint(bones[0],b.centre,world);
                TransformPoint(world,toHand,p);
                p[0]+=2.8f; p[1]-=10.7f; p[2]+=travel-18.3f;
                CHECK(count<31);
                for(int k=0;k<3;++k) {
                    if (travel==0) reference[count][k]=p[k];
                    CHECK(std::fabs(p[k]-reference[count][k])<.01f);
                }
                ++count;
                if (b.vertices!=844) continue;
                if (std::fabs(b.centre[2]+61.339f)<.1f) {
                    // Wrist IK follows the original heel, not the folded sleeve vertex.
                    float wrist[3],heel[3]; CHECK(GetWristTarget(0,wrist));
                    MoveBone(b.pose,expected,pose->Map(b));
                    BonePoint(expected,b.centre,heel);
                    for(int k=0;k<3;++k) CHECK(std::fabs(wrist[k]-heel[k])<.01f);
                }
                const bool thumb=b.centre[0]>-22.2f && b.centre[1]<0;
                const bool index=b.centre[0]>-25 && b.centre[2]<-81;
                if (!thumb && !index) continue;
                ++contacts;
                if (!trigger) continue;   // pad contacts of the rear pinch only
                const float clearance=(thumb ? -p[0] : p[0])-width;
                if (!travel) std::printf("Slide %.2f, %s pad %.2f %.2f %.2f\n",width,thumb?"thumb":"index",p[0],p[1],p[2]);
                CHECK(clearance>.45f && clearance<1.35f && std::fabs(p[1])<1.25f && std::fabs(p[2])<1.f);
            }
            CHECK(count==31 && contacts==2);
            CHECK(MatrixEqual(g.localFromHand[0],Translation(9,3,15)));
        }
    }
    g.handValid[0]=false; CHECK(!CurrentSlidePose()); g.handValid[0]=true;
    heldType="SMP Rifle"; CHECK(!CurrentSlidePose()); heldType="Desert Eagle";
    g_gunGeoFrame=0; ++g_frameNo; CHECK(!CurrentSlidePose());
    reload::racking=reload::triggerPinch=false; CHECK(!CurrentSlidePose() && !LeftReloadPose());
    SetSlideBack(0); g_lastMatchesGlove=false;
    g=saved; heldType=original;
    std::puts("Slide pinch passed pad, overlay, wrist, full travel, tracking loss and release checks.");
}

static void CheckPinch()
{
    const auto saved=g;
    g.frameRender=Identity();
    g.localFromHand[1]=Identity();
    for(float z:{42.f,39.f,35.f,40.f}) {
        const float handle[3]={4,-4,z};
        LeverPose pinch;
        CHECK(pinch.Build(handle));
        float tips[2][3]{};
        int count=0;
        for(const auto& b:g_template) {
            if(b.hand) continue;
            float out[12];
            MoveBone(b.rel,out,pinch.Map(b));
            if(LooksRigid(b.rel)) CHECK(LooksRigid(out));
            if (b.vertices!=844) continue;
            const bool thumb=b.centre[0]>-22.2f && b.centre[1]<0;
            const bool index=b.centre[0]>-25 && b.centre[2]<-81;
            if (!thumb && !index) continue;
            ++count;
            BonePoint(out,b.centre,tips[index]);
        }
        CHECK(count==2);
        float span[3];
        for(int k=0;k<3;++k) {
            CHECK(std::fabs(.5f*(tips[0][k]+tips[1][k])-handle[k])<.01f);
            span[k]=tips[0][k]-tips[1][k];
        }
        std::printf("Pinch at %.1f cm, pad centres %.2f cm apart.\n",z,Length3(span));
        CHECK(span[1]>1.f && Length3(span)<2.6f);
    }
    // Exercise the actual upload path, including the overlay, wrist and patch.
    g_melee={};
    empty=false; scanner=0; anim=2; heldType="SMP Rifle";
    g.handValid[0]=g.handValid[1]=true;
    g.boneLogFrames=2;
    g.handXformValid=false;
    vr::rifle::latch=true;
    const float target[3]={4,-4,42};
    LeverPose pose;
    CHECK(pose.Build(target));
    float posed[21][3]{};
    DrawInfo info{};
    info.mask=1; info.twoArmed=true;
    DrawCall call{};
    for(const auto& b:g_template) if(!b.hand) {
        call.numVertices=b.vertices;
        call.primitiveCount=b.triangles;
        std::memcpy(info.centroid[0],b.centre,sizeof b.centre);
        g_lastMatchesGlove=MatchesGloveTemplate(call,info);
        CHECK(g_lastMatchesGlove);
        uploaded=0;
        CHECK(PoseFirstPerson(&Capture,&call,&info,posed,0,false) && uploaded==1);
        float expected[12];
        MoveBone(b.rel,expected,pose.Map(b));
        for(int k=0;k<12;++k) CHECK(std::fabs(expected[k]-bones[0][k])<.001f);
    }
    // The selector is the very same index/thumb pinch, with its target and
    // whole-glove rotation changed to follow the rear knob as it turns.
    {
        // Both detents: knuckles up, wrist level and to the left/rear, pads on the knob.
        const auto* palmBone=[&] { DrawCall c{}; c.numVertices=844; c.primitiveCount=633; return FindTemplate(c,kPalmBind[0]); }();
        for (float degrees:{5.f,20.f,35.f}) {
            const float a=degrees*.01745329f, at[3]={4.4f,6.5f,3.f};
            D3DMATRIX rock{}; rock._11=rock._44=1;
            rock._22=rock._33=std::cos(a); rock._23=std::sin(a); rock._32=-rock._23;
            LeverPose p; CHECK(p.Build(at,&rock,true));
            float palmAt[12],wrist[3],pads[2][3]{};
            MoveBone(palmBone->rel,palmAt,p.world);
            BonePoint(palmAt,palmBone->centre,wrist);
            for(const auto& b:g_template) if(!b.hand && b.vertices==844) {
                const bool thumb=b.centre[0]>-22.2f && b.centre[1]<0, index=b.centre[0]>-25 && b.centre[2]<-81;
                if (!thumb && !index) continue;
                float out[12]; MoveBone(b.rel,out,p.Map(b)); BonePoint(out,b.centre,pads[index]);
            }
            std::printf("Dial rock %.1f: back of hand (%.2f %.2f %.2f), palm from dial (%.1f %.1f %.1f), index minus thumb (%.2f %.2f %.2f).\n",
                        degrees,palmAt[1],palmAt[5],palmAt[9],wrist[0]-at[0],wrist[1]-at[1],wrist[2]-at[2],
                        pads[1][0]-pads[0][0],pads[1][1]-pads[0][1],pads[1][2]-pads[0][2]);
            CHECK(palmAt[5]>.8f && palmAt[9]>-.2f && wrist[0]>at[0]+3.f);
        }
    }
    const float dial[3]={4.4f,7.69f,4.626f};
    std::memcpy(vr::rifle::pinchTarget,dial,sizeof dial);
    auto& turn=vr::rifle::pinchTurn;
    turn._22=turn._33=std::cos(.6108652f); turn._23=std::sin(.6108652f); turn._32=-turn._23;
    vr::rifle::pinchKnucklesUp=true;
    LeverPose dialPose;
    CHECK(dialPose.Build(dial,&turn,true));
    float tips[2][3]{};
    int tipCount=0;
    for(const auto& b:g_template) if(!b.hand) {
        call.numVertices=b.vertices;
        call.primitiveCount=b.triangles;
        std::memcpy(info.centroid[0],b.centre,sizeof b.centre);
        g_lastMatchesGlove=MatchesGloveTemplate(call,info);
        uploaded=0;
        CHECK(PoseFirstPerson(&Capture,&call,&info,posed,0,false) && uploaded==1);
        float expected[12];
        MoveBone(b.rel,expected,dialPose.Map(b));
        for(int k=0;k<12;++k) CHECK(std::fabs(expected[k]-bones[0][k])<.001f);
        if (b.vertices!=844) continue;
        const bool thumb=b.centre[0]>-22.2f && b.centre[1]<0;
        const bool index=b.centre[0]>-25 && b.centre[2]<-81;
        if (!thumb && !index) continue;
        ++tipCount;
        BonePoint(expected,b.centre,tips[index]);
    }
    CHECK(tipCount==2);
    float span[3];
    for(int k=0;k<3;++k) {
        CHECK(std::fabs(.5f*(tips[0][k]+tips[1][k])-dial[k])<.01f);
        span[k]=tips[0][k]-tips[1][k];
    }
    CHECK(span[2]<-1.f && Length3(span)<2.6f); // index ahead of the thumb, knuckles up
    std::memcpy(vr::rifle::pinchTarget,target,sizeof target);
    turn={}; turn._11=turn._22=turn._33=turn._44=1;
    vr::rifle::pinchKnucklesUp=false;
    vr::rifle::latch=false;
    g_lastMatchesGlove=false;
    std::puts("Pinch skin, patch, overlay and cuff draws passed for both the lever and rotating dial.");
    g=saved;
}

static void CheckEmptyShotgunGloves()
{
    const auto saved=g;
    const auto type=heldType;
    heldType="Dual Shotguns"; empty=false; scanner=0; g_melee={};
    g.frameRender=g.frameCamera=Identity();
    g.handValid[0]=g.handValid[1]=true;
    g.boneLogFrames=2;
    g.eye=0;
    g.haveFrameCamera=true;g.replaceThisFrame=false;
    const float xrMotion[]={0,0,-2};
    float velocity[3]{};
    g.frameCamera=Translation(-500,300,500);
    TrackingVelocityToWorld(xrMotion,velocity);
    CHECK(velocity[0]==0 && velocity[1]==0 && velocity[2]==200*vr::GetConfig().worldScale);
    g.frameCamera=Identity();
    // Simulate a retail fire clip translating both sides on a shared slot.
    // Each draw should read its own saved rest bone and only one should move.
    for (int fired=0;fired<2;++fired) {
        DrawCall call{};DrawInfo parts[2]{};float posed[21][3]{},rest[2][12]{};
        call.numVertices=250;
        g_pairRest.clear();
        for(int pass=0;pass<2;++pass) {
            muzzle::pose={true,pass!=0,{}};
            muzzle::pose.kick[fired]=float(pass);
            ++g_frameNo;g.handXformValid=false;
            for(int h=0;h<2;++h) {
                auto& info=parts[h];info.mask=1;
                info.shotgunDraw=h ? shotgun::Part::DualRight : shotgun::Part::DualLeft;
                auto& slot=g.slots[0];slot.close=true;slot.applied=-1;
                const float shared[]={1,0,0,float(10*h+30*pass),0,1,0,5,0,0,1,20};
                std::memcpy(slot.raw,shared,sizeof shared);
                uploaded=0;
                CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1,false) && !TakeSkipDraw() && uploaded==1);
                CHECK(!std::memcmp(shared,slot.raw,sizeof shared));
                if (!pass) std::memcpy(rest[h],bones[0],sizeof shared);
                else CHECK((std::memcmp(rest[h],bones[0],sizeof shared)!=0)==(h==fired));
            }
        }
    }
    g_pairRest.clear();muzzle::pose={};
    for(int hand=0;hand<2;++hand) {
        muzzle::hidden=1u<<hand;
        const bool valid[2]={true,true};
        const float rot[2][4]={{.173648f,0,0,.984808f},{0,0,.374607f,.927184f}};
        const float pos[2][3]={{.2f,1,-.6f},{-.2f,1,-.6f}};
        g.eye=0;
        SetHandPoses(valid,rot,pos);
        CHECK(MatrixEqual(g.localFromHandRaw[hand],g.localFromController[hand]));
        CHECK(!MatrixEqual(g.localFromHandRaw[1-hand],g.localFromController[1-hand]));
        // Last shot arrived after the controller sample for this frame.
        g.localFromHandRaw[hand]=Mul(PitchUp(-15),g.localFromController[hand]);
        ++g_frameNo; g.handXformValid=false;
        int pieces=0;
        for(const auto& b:g_template) if (b.hand==hand) {
            DrawCall call{}; DrawInfo info{}; float posed[21][3]{};
            info.mask=1; info.twoArmed=true;
            call.numVertices=b.vertices; call.primitiveCount=b.triangles;
            std::memcpy(info.centroid[0],b.centre,sizeof b.centre);
            g_lastMatchesGlove=MatchesGloveTemplate(call,info);
            uploaded=0;
            CHECK(PoseFirstPerson(&Capture,&call,&info,posed,0,false) && !TakeSkipDraw() && uploaded==1);
            float expected[12];
            MoveBone(b.rel,expected,g.localFromController[hand]);
            for(int k=0;k<12;++k) CHECK(std::fabs(expected[k]-bones[0][k])<.001f);
            ++pieces;
        }
        CHECK(pieces>=31);
        float wrist[3]; CHECK(GetWristTarget(hand,wrist));
    }
    muzzle::hidden=0;
    {
        // v0.9.9 report: the left dual rifle's discard clip pulled the left arm
        // across to the right rifle. The left glove stays on its controller
        // and the discarded rifle collapses.
        heldType="Dual SMP Rifles";
        muzzle::discarding=true;
        ++g_frameNo; g.handXformValid=false;
        int pieces=0;
        for(const auto& b:g_template) if (!b.hand) {
            DrawCall call{}; DrawInfo info{}; float posed[21][3]{};
            info.mask=1; info.twoArmed=true;
            call.numVertices=b.vertices; call.primitiveCount=b.triangles;
            std::memcpy(info.centroid[0],b.centre,sizeof b.centre);
            g_lastMatchesGlove=MatchesGloveTemplate(call,info);
            uploaded=0;
            CHECK(PoseFirstPerson(&Capture,&call,&info,posed,0,false) && !TakeSkipDraw() && uploaded==1);
            float expected[12];
            MoveBone(b.rel,expected,g.localFromController[0]);
            for(int k=0;k<12;++k) CHECK(std::fabs(expected[k]-bones[0][k])<.001f);
            ++pieces;
        }
        CHECK(pieces>=31);
        float wrist[3]; CHECK(GetWristTarget(0,wrist));
        g_lastMatchesGlove=false;
        DrawCall call{}; DrawInfo info{}; float posed[21][3]{};
        call.numVertices=250; info.mask=1; info.rifleDraw=RifleDraw::DualLeft;
        g.slots[0].close=true;
        uploaded=0;
        CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1,false) && !TakeSkipDraw() && uploaded==1);
        for(int k=0;k<12;++k) CHECK(bones[0][k]==0.f);
        muzzle::discarding=false;
    }
    {
        // v0.9.9 report: choosing the single shotgun played the retail equip
        // clip (one shell loaded). Hold the idle pose through SWITCH_TO.
        heldType="Shotgun";
        g_shotgunRest.clear(); g_shotgunIdle.clear(); g_shotgunIdleLoaded=true; g_shotgunClip={};
        DrawCall call{}; DrawInfo info{}; float posed[21][3]{};
        call.numVertices=250; info.mask=1; info.shotgunDraw=shotgun::Part::Body;
        auto& slot=g.slots[0];
        const float idle[]={1,0,0,4,0,1,0,-20,0,0,1,40}, clip[]={1,0,0,-12,0,1,0,-35,0,0,1,25};
        anim=0;  // first equip before any idle pose: hidden, never the clip
        std::memcpy(slot.raw,clip,sizeof clip); slot.close=true; slot.applied=-1;
        ++g_frameNo; g.handXformValid=false;
        CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1,false) && TakeSkipDraw());
        Sleep(300);
        anim=2;  // idle, past the blend: learn the rest pose
        std::memcpy(slot.raw,idle,sizeof idle); slot.applied=-1;
        ++g_frameNo; g.handXformValid=false; uploaded=0;
        CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1,false) && !TakeSkipDraw() && uploaded==1);
        float rested[12]; std::memcpy(rested,bones[0],sizeof rested);
        anim=0;  // next equip: the clip's bone is replaced by the idle one
        std::memcpy(slot.raw,clip,sizeof clip); slot.applied=-1;
        ++g_frameNo; g.handXformValid=false; uploaded=0;
        CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1,false) && !TakeSkipDraw() && uploaded==1);
        for(int k=0;k<12;++k) CHECK(std::fabs(rested[k]-bones[0][k])<.001f);
        // v0.1.131: the same pose from the file after a level load or restart.
        g_shotgunIdle[ShotgunIdleKey(call,info)]=g_shotgunRest[&info];
        SaveShotgunIdle();
        g_shotgunRest.clear(); g_shotgunIdle.clear(); g_shotgunIdleLoaded=false;
        std::memcpy(slot.raw,clip,sizeof clip); slot.applied=-1;
        ++g_frameNo; g.handXformValid=false; uploaded=0;
        CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1,false) && !TakeSkipDraw() && uploaded==1);
        for(int k=0;k<12;++k) CHECK(std::fabs(rested[k]-bones[0][k])<.001f);
        anim=2; // the game is still blending out of the clip: held, not learned
        slot.applied=-1; ++g_frameNo; g.handXformValid=false; uploaded=0;
        CHECK(PoseFirstPerson(&Capture,&call,&info,posed,1,false) && uploaded==1);
        for(int k=0;k<12;++k) CHECK(std::fabs(rested[k]-bones[0][k])<.001f);
        // v0.1.133: the left hand reference ignores the clip, so nothing lunges after it.
        for (const auto& b:g_template) if (!b.hand && b.vertices==654) {
            DrawCall gc{}; DrawInfo gi{}; float gp[21][3]{};
            gc.numVertices=b.vertices; gc.primitiveCount=b.triangles;
            gi.mask=1; gi.twoArmed=true;
            std::memcpy(gi.centroid[0],b.centre,sizeof b.centre);
            g_lastMatchesGlove=true;
            const auto draw=[&](const float* bone,int state) {
                float world[3];
                std::memcpy(slot.raw,bone,sizeof slot.raw); slot.applied=-1; slot.close=true;
                BonePoint(bone,b.centre,world); TransformPoint(world,g.frameCamera,gp[0]);
                anim=state; ++g_frameNo; g.handXformValid=false; g.leftFrontValid=false;
                CHECK(PoseFirstPerson(&Capture,&gc,&gi,gp,0,false));
            };
            g_shotgunClip={}; g_anchorSnap=false;
            draw(clip,0);                       // nothing known: ask for a snap, never the clip
            CHECK(!g.leftFrontValid && g_anchorSnap);
            g_shotgunClip={}; g_anchorSnap=false; g_shotgunClip.seen=GetTickCount64(); g_shotgunClip.changed=0;
            draw(idle,2);
            CHECK(g.leftFrontValid);
            float want[3]; std::memcpy(want,g.leftFront,sizeof want);
            for (int state:{0,2}) {             // the clip, then the blend out of it
                draw(clip,state);
                CHECK(g.leftFrontValid && !g_anchorSnap);
                for(int k=0;k<3;++k) CHECK(std::fabs(g.leftFront[k]-want[k])<.001f);
            }
            std::printf("Shotgun draw: left hand reference stays at %.1f %.1f %.1f (clip %.1f %.1f %.1f).\n",want[0],want[1],want[2],gp[0][0],gp[0][1],gp[0][2]);
            // v0.1.135: settled and free, the glove is the recorded one on the controller,
            // whatever the game plays (idle, run, or a hand far away).
            float steady[12];
            MoveBone(b.rel,steady,TemplateHandWorld(0));
            g.twoHandGrip=false;
            for (const float* bone:{idle,clip}) for (int state:{2,3}) {
                g_shotgunClip={}; g_shotgunClip.seen=GetTickCount64();
                std::memset(bones[0],0,sizeof bones[0]);
                draw(bone,state);
                for(int k=0;k<12;++k) CHECK(std::fabs(bones[0][k]-steady[k])<.001f);
                CHECK(g.leftFrontValid);
                for(int k=0;k<3;++k) CHECK(std::fabs(g.leftFront[k]-gp[0][k])<.001f);
            }
            std::puts("Shotgun free: the left glove stays on the controller in the recorded pose.");
            // v0.1.136: the forearm goes to the drawn glove, wherever the clip's wrist is.
            {
                const float heel[3]={12,3,40}, dir[3]={0,0,1};
                std::memcpy(g_gloveHeel[0],heel,sizeof heel); std::memcpy(g_gloveDir[0],dir,sizeof dir);
                g_gloveFrame[0]=g_lastWristFrame[0]=g_frameNo;
                float axis[3],glove[3],at[3];
                CHECK(GetGloveWrist(0,glove,axis));
                for (float away:{0.f,20.f,29.f,31.f,60.f}) {
                    const float clipWrist[3]={12+away,3,40};
                    std::memcpy(g_lastWrist[0],clipWrist,sizeof clipWrist);
                    CHECK(GetWristTarget(0,at));
                    for(int k=0;k<3;++k) CHECK(at[k]==glove[k]);
                }
                g_gloveFrame[0]=0;                  // no glove drawn: the controller, never the clip
                CHECK(!GetWristTarget(0,at));
                std::puts("Shotgun arm: the forearm follows the glove, not the switch clip.");
            }
            g.leftFrontValid=g_lastMatchesGlove=false;
            break;
        }
        DeleteFileW(ShotgunIdlePath().c_str());
        g_shotgunIdle.clear(); g_shotgunClip={};
        std::puts("Shotgun draw: the resting pose survives a level load and a restart.");
        anim=-1; g_shotgunRest.clear();
    }
    {
        // v0.1.137 (user: with the dual shotguns the hands disappear for a second before
        // they are drawn). Gloves always show; known poses hold through the switch clip.
        heldType="Dual Shotguns"; muzzle::pose={}; muzzle::pose.tracked=true; muzzle::hidden=0;
        g_lastMatchesGlove=false; g.eye=0;
        const auto reset=[&]{ g_pairRest.clear(); g_pairIdle.clear(); g_pairNoted.clear(); g_pairIdleLoaded=true; g_pairIdleSaved=false; g_pairClip={}; };
        reset();
        DrawCall call{}; DrawInfo gun[2]{}; float posed[21][3]{}, rested[2][12]{};
        call.numVertices=250;
        for(int h=0;h<2;++h) { gun[h].mask=1; gun[h].shotgunDraw=h ? shotgun::Part::DualRight : shotgun::Part::DualLeft; }
        auto& slot=g.slots[0];
        const auto draw=[&](int h,float x,int state) {
            const float bone[]={1,0,0,x,0,1,0,-20,0,0,1,40};
            std::memcpy(slot.raw,bone,sizeof bone); slot.close=true; slot.applied=-1;
            anim=state; uploaded=0; ++g_frameNo; g.handXformValid=false;
            CHECK(PoseFirstPerson(&Capture,&call,&gun[h],posed,1,false));
            return !TakeSkipDraw() && uploaded==1;
        };
        const auto same=[&](int h) { for(int k=0;k<12;++k) CHECK(std::fabs(rested[h][k]-bones[0][k])<.001f); };
        for(int h=0;h<2;++h) CHECK(!draw(h,-60,0));       // nothing known yet: no gun, never the clip
        // The gloves are there even then, each on its own controller.
        int pieces=0;
        for(const auto& b:g_template) {
            DrawCall gc{}; DrawInfo gi{}; float gp[21][3]{};
            gc.numVertices=b.vertices; gc.primitiveCount=b.triangles;
            gi.mask=1; gi.twoArmed=true; std::memcpy(gi.centroid[0],b.centre,sizeof b.centre);
            g_lastMatchesGlove=MatchesGloveTemplate(gc,gi);
            if(!g_lastMatchesGlove) continue;
            slot.applied=-1; uploaded=0; ++g_frameNo; g.handXformValid=false;
            CHECK(PoseFirstPerson(&Capture,&gc,&gi,gp,0,false) && !TakeSkipDraw() && uploaded==1);
            float want[12]; MoveBone(b.rel,want,TemplateHandWorld(b.hand));
            for(int k=0;k<12;++k) CHECK(std::fabs(bones[0][k]-want[k])<.001f);
            ++pieces;
        }
        CHECK(pieces>=62);
        g_lastMatchesGlove=false;
        g_pairClip={}; g_pairClip.seen=GetTickCount64();
        for(int h=0;h<2;++h) { CHECK(draw(h,h ? -10.f : 10.f,2)); std::memcpy(rested[h],bones[0],sizeof rested[h]); }
        for(int h=0;h<2;++h) { CHECK(draw(h,-60,0)); same(h); }   // the clip
        for(int h=0;h<2;++h) { CHECK(draw(h,-50,2)); same(h); }   // the blend out of it: held, not learned
        muzzle::pose.tracked=false;                               // before the pair is tracked
        for(int h=0;h<2;++h) { CHECK(draw(h,-60,0)); same(h); }
        muzzle::pose.tracked=true;
        // A new weapon object must not forget the poses.
        g_pairClip={};
        for(int h=0;h<2;++h) { CHECK(draw(h,-60,0)); same(h); }
        // The two guns share mesh and bind space here, and keep their own remembered pose.
        CHECK(PairIdleKey(call,gun[0])!=PairIdleKey(call,gun[1]));
        for(int h=0;h<2;++h) g_pairIdle[PairIdleKey(call,gun[h])]=g_pairRest[&gun[h]];
        wchar_t folder[MAX_PATH]{}; GetTempPathW(MAX_PATH,folder);
        const std::wstring file=std::wstring(folder)+L"a51_pair_idle_test.ini";
        SaveIdle(file,g_pairIdle,"Dual shotguns");
        reset(); LoadIdle(file,g_pairIdle,"Dual shotguns"); DeleteFileW(file.c_str());
        CHECK(g_pairIdle.size()==2);
        for(int h=0;h<2;++h) { CHECK(draw(h,-60,0)); same(h); }
        // v0.1.139: walking. The noted pose stays through idle, run and shots, whatever the
        // game's own arms do, on the guns and on the gloves.
        for (int step=0;step<40;++step) for(int h=0;h<2;++h) {
            const int state=step%7==3 ? 2 : step%7==5 ? 9 : 3;
            CHECK(draw(h,20.f*std::sin(step*.7f)-30.f,state)); same(h);
        }
        {   // Not noted yet: a run frame is shown but never becomes the rest pose.
            reset(); g_pairClip.seen=GetTickCount64();
            float shown[12];
            CHECK(draw(0,10,2)); std::memcpy(shown,bones[0],sizeof shown);
            CHECK(draw(0,-35,3)); CHECK(std::fabs(shown[3]-bones[0][3])>1.f);
            CHECK(draw(0,-60,0));
            for(int k=0;k<12;++k) CHECK(std::fabs(shown[k]-bones[0][k])<.001f);
            // Standing still for a second notes it; from then on it is held.
            g_pairClip={}; g_pairClip.seen=GetTickCount64(); g_pairClip.still=GetTickCount64()-1500;
            CHECK(draw(0,10,2)); CHECK(g_pairNoted.count(&gun[0])==1);
            CHECK(draw(0,-35,3));
            for(int k=0;k<12;++k) CHECK(std::fabs(shown[k]-bones[0][k])<.001f);
        }
        // Both forearms go to the drawn gloves.
        const float dir[3]={0,0,1}, far_[3]={90,3,40};
        for(int h=0;h<2;++h) {
            const float heel[3]={h ? -12.f : 12.f,3,40}; float at[3];
            std::memcpy(g_gloveHeel[h],heel,sizeof heel); std::memcpy(g_gloveDir[h],dir,sizeof dir);
            std::memcpy(g_lastWrist[h],far_,sizeof far_); g_gloveFrame[h]=g_lastWristFrame[h]=g_frameNo;
            CHECK(GetWristTarget(h,at)); for(int k=0;k<3;++k) CHECK(at[k]==heel[k]);
        }
        reset(); g_pairIdleLoaded=false; muzzle::pose={}; anim=-1;
        std::printf("Dual shotgun draw: %d glove pieces always shown, both guns hold their own rest pose, arms on the gloves.\n",pieces);
    }
    g_lastMatchesGlove=false; muzzle::hidden=0; g=saved; heldType=type;
    std::puts("Both empty shotgun hands and the discarding left rifle hand matched the saved None glove and wrist.");
}

// Replay the user's actual responder pose without modifying the saved glove file.
static void CheckRightCarry(bool pinchOnly=false)
{
    std::ifstream file("../Area 51 Game/AREA-51/vr_mod_pistol_hands.ini");
    if (!file) { std::puts("No recorded gloves yet, skipping recorded grip replay."); return; }
    std::string line;
    g_template.clear();
    g_templateLoaded=g_carryDirty=true;
    while (std::getline(file,line))
    {
        if (line.compare(0,6,"Bone2=")) continue;
        std::istringstream row(line.substr(6));
        TemplateBone b;
        row>>b.vertices>>b.triangles>>b.hand;
        for (float& v:b.centre) row>>v;
        for (float& v:b.rel) row>>v;
        for (float& v:b.pose) row>>v;
        CHECK(row);
        g_template.push_back(b);
    }
    const auto saved = g_template;
    CheckPinch();
    CheckSlidePinch();
    if (pinchOnly) return;
    {
        const auto state=g;
        const auto previous=testConfig.body;
        const auto originalType=heldType;
        testConfig.body=BodyMode::HazmatResponder;
        g.active=false;
        const bool valid[2]={true,true};
        const float rot[2][4]={{0,0,0,1},{0,0,0,1}}, pos[2][3]={{.2f,1,-.6f},{-.2f,1,-.6f}};
        for (const auto* type:{"Dual Eagles","Dual Shotguns","Dual SMP Rifles","Desert Eagle"}) {
            heldType=type;
            SetHandPoses(valid,rot,pos);
            const float expected=std::strcmp(type,"Desert Eagle")==0 ? hazmat::kWeaponGripPullback : 0.f;
            CHECK(std::fabs(g.localFromHand[0].m[3][2]-g.localFromHand[1].m[3][2]-expected)<.001f);
        }
        testConfig.body=previous;
        heldType=originalType; g=state;
    }
    CheckBbg();
    CheckMeson();
    CheckMagazine();
    g_checkWristOffsets=true;
    CheckTemplateWrists();
    float shift[2][3]{};
    bool checked[2]{};
    for (size_t i=0; i<saved.size(); ++i)
    {
        const auto& b=g_template[i];
        if (b.vertices!=844 || std::fabs(std::fabs(b.centre[0])-29.214f)>.05f) continue;
        float before[3],after[3],target[3];
        BonePoint(saved[i].pose,b.centre,before);
        BonePoint(b.pose,b.centre,after);
        hazmat::RestingWrist(b.hand,target);
        CHECK(Length3(after)<30.f);
        for (int k=0;k<3;++k) {
            shift[b.hand][k]=after[k]-before[k];
            if (Length3(before)>30.f) CHECK(std::fabs(after[k]-target[k])<.001f);
        }
        checked[b.hand]=true;
    }
    CHECK(checked[0] && checked[1]);
    for (size_t i=0;i<saved.size();++i)
        for (int k=0;k<12;++k) {
            const float d=k%4==3 ? shift[saved[i].hand][k/4] : 0.f;
            CHECK(std::fabs(g_template[i].rel[k]-saved[i].rel[k]-d)<.001f);
            CHECK(std::fabs(g_template[i].pose[k]-saved[i].pose[k]-d)<.001f);
        }
    std::puts("None: both saved wrists within reach, all finger and cuff offsets preserved.");
    CheckEmptyShotgunGloves();
    g.haveFrameCamera=g.replaceThisFrame=g.handValid[0]=g.handValid[1]=true;
    g.frameRender=Identity();
    g.localFromHandRaw[0]=Identity();
    g.localFromHandRaw[1]=Mul(PitchUp(.45f),Translation(8,-12,24));
    g_melee={}; scanner=0; empty=true; g.twoHandGrip=false;
    grenade::carrying=true;
    DrawCall call{};
    DrawInfo info{};
    info.mask=1;
    auto draw=[&](const TemplateBone& b) {
        call.numVertices=b.vertices;
        call.primitiveCount=b.triangles;
        std::memcpy(info.centroid[0],b.centre,sizeof b.centre);
        info.boxMin[0][1]=b.hand ? -.2f : -1.f;
        uploaded=0;
        CHECK(DrawFromTemplate(call,info,&Capture) && uploaded==1);
    };
    int changed=0, unchanged=0;
    const TemplateBone* index=nullptr;
    for (const auto& b:g_template)
    {
        draw(b);
        CHECK(g_carryReady);
        float original[12];
        MoveBone(b.rel,original,TemplateHandWorld(b.hand));
        if (b.hasCarry)
        {
            CHECK(b.hand==1 && LooksRigid(bones[0]));
            ++changed;
            if (b.vertices==844 && std::fabs(b.centre[0]-23.9f)<.2f && b.centre[2]<-81) index=&b;
        }
        else { CHECK(!std::memcmp(bones[0],original,sizeof original)); ++unchanged; }
    }
    CHECK(index && changed==32 && unchanged==35);
    float pos[3],face[3],up[3];
    CHECK(GetGrenadePalm(1,pos,face,up,true));
    // Project through the actual right palm. The expected centre, tilt
    // and index position are the left glove reflected in bind space.
    auto local=[](const float* b,const float* p,int axis,bool point) {
        float v=0;
        for(int i=0;i<3;++i) v+=b[4*i+axis]*(p[i]-(point?b[4*i+3]:0.f));
        return v;
    };
    const float target[]={28.515f-.8f,-1.f-3.45f,-68.195f-2.f};
    const float top[]={-.6f,0,-.8f};
    for(int i=0;i<3;++i) {
        // Compare in world space. Transposing a recorded, slightly scaled
        // palm matrix is not its exact inverse at long bind offsets.
        const float* row=g_rightPalmBone+4*i;
        CHECK(std::fabs(pos[i]-(Dot3(row,target)+row[3]))<.005f);
        CHECK(std::fabs(local(g_rightPalmBone,up,i,false)-top[i])<.005f);
    }
    draw(*index);
    float tip[3];
    for (int i=0;i<3;++i) tip[i]=Dot3(bones[0]+i*4,index->centre)+bones[0][i*4+3];
    // The saved pose is re-recorded during play. Check the mirrored index
    // against that recording on all axes, rather than a fixed Z from one run.
    DrawCall leftCall{};
    leftCall.numVertices=844; leftCall.primitiveCount=633;
    const float mirrored[]={-index->centre[0],index->centre[1],index->centre[2]};
    const auto* leftIndex=FindTemplate(leftCall,mirrored);
    const auto* leftPalm=FindTemplate(leftCall,kPalmBind[0]);
    CHECK(leftIndex && leftPalm);
    float leftTip[3],expected[3];
    BonePoint(leftIndex->rel,mirrored,leftTip);
    for(int i=0;i<3;++i)
        expected[i]=(i==0 ? -1.f : 1.f)*local(leftPalm->rel,leftTip,i,true);
    float projected[3];
    BonePoint(g_rightPalmBone,expected,projected);
    for(int i=0;i<3;++i) CHECK(std::fabs(tip[i]-projected[i])<.01f);
    // The visual overlay must not rewrite the tracked release point or
    // reuse a previous eye's bone if the next draw is missing.
    g_havePalm[1]=false;
    CHECK(!GetGrenadePalm(1,pos,face,up));
    ++g_frameNo;
    CHECK(!GetGrenadePalm(1,pos,face,up,true));
    g.localFromHandRaw[1]=Mul(RollAboutForward(-70),Translation(-16,12,30));
    call.numVertices=844;
    call.primitiveCount=425;
    const auto* palm=FindTemplate(call,kPalmBind[1]);
    CHECK(palm);
    draw(*palm);
    CHECK(GetGrenadePalm(1,pos,face,up,true));
    for (int i=0;i<3;++i)
        CHECK(std::fabs(pos[i]-(Dot3(bones[0]+4*i,target)+bones[0][4*i+3]))<.005f);
    float normal[12];
    MoveBone(index->rel,normal,TemplateHandWorld(1));
    scanner=1;
    draw(*index); CHECK(!std::memcmp(bones[0],normal,sizeof normal));
    scanner=0; grenade::carrying=false;
    draw(*index); CHECK(!std::memcmp(bones[0],normal,sizeof normal));
    g.active=g.headAim=g.posesValid=true;
    g.cinema=false;
    for(int h=0;h<2;++h) {
        anim=2;
        UpdateMeleePose();
        const float direction[]={0,0,-1};
        RequestPunch(h,direction);
        UpdateMeleePose();
        CHECK(!MeleePoseActive());
        anim=12;
        UpdateMeleePose();
        CHECK(MeleePoseActive() && g_punch.accepted && g_punch.hand==h);
        g_melee.phase=1;
        g_punch.started=g_melee.tick-115;
        ++g_frameNo;
        FistPose pose;
        CHECK(pose.Build(h,1));
        int curled=0;
        for (const auto& b:g_template) {
            draw(b);
            float rest[12];
            MoveBone(b.rel,rest,TemplateHandWorld(b.hand));
            if (h!=b.hand) CHECK(!std::memcmp(bones[0],rest,sizeof rest));
            else {
                for (int j=0;j<12;++j) CHECK(std::isfinite(bones[0][j]));
                if (!MatrixEqual(pose.Map(b,Identity()),Identity())) {
                    CHECK(LooksRigid(bones[0]));
                    ++curled;
                } else {
                    // Sleeve folds in this saved pose are deliberately flat.
                    for(int j=0;j<12;++j)
                        CHECK(std::fabs(bones[0][j]-rest[j]-(j==11 ? 6.f : 0.f))<.01f);
                }
            }
        }
        CHECK(curled>=15);
        float wrist[3],axis[3];
        CHECK(GetGloveWrist(h,wrist,axis));
        grenade::carrying=true;
        UpdateMeleePose();
        CHECK(!MeleePoseActive());
        grenade::carrying=false;
        UpdateMeleePose();
        CHECK(!MeleePoseActive());
    }
    std::puts("Both fists, saved glove pieces, idle opposite hand and grenade interruption passed.");
    g_template.clear(); CHECK(!BuildCarryPose());
    std::puts("Right carry replay passed for all 67 recorded glove pieces, palm placement, index curl, scanner and release.");
}

int main(int argc,char** argv)
{
    for(int side=0;side<2;++side) {
        vr::melee::Gestures swings;
        float hands[2][3]{};
        auto step=[&](double t,bool none,bool held){return swings.Step(t,none,held,2.5f,hands[0],hands[1]);};
        CHECK(step(1,true,false)==-1);
        hands[side][2]=-.22f;
        CHECK(step(1.05,true,false)==side);
        CHECK(step(1.06,true,true)==-1 && swings.holdUntil==0);
        hands[side][2]=-.72f;
        CHECK(step(2,true,true)==-1 && step(2.05,true,false)==-1);
        CHECK(step(3,false,false)==-1);
        hands[side][2]=-.1f;
        CHECK(step(3.05,false,false)==(side ? 1 : -1));
    }
    CHECK(argc==2 || (argc==3 && !std::strcmp(argv[2],"--selector-pinch")));
    CheckRetail(argv[1]);
    CheckTiming();
    CheckPose();
    CheckWrists();
    CheckPistolSupport();
    CheckHandling();
    CheckIntegration();
    CheckDraws();
    CheckRightCarry(argc==3);
}
