// Exercise the actual Direct3D filters on x86. No live game or headset required.
#include "../src/stereo.cpp"
#define MESON_NO_DRAW
#include "../src/meson.cpp"
#include "../src/xr_session.cpp"
#include <cstdlib>
#include <fstream>
#include "stereo_fixture.hpp"
namespace vr {
std::string Narrow(const std::wstring&) { return {}; }
std::wstring ModuleDirectory() { return {}; }
namespace movies {
Rect SkipButton() { return {}; }
float SkipProgress() { return 0; }
bool IsSkippablePlaying() { return false; }
bool CinemaSkippable() { return false; }
bool CinemaTap() { return false; }
bool StartScreenShowing() { return false; }
}
namespace skip_prompt { void Draw(uint8_t*, int, int, int, int, int, int, bool, float) {} }   // tested in skip_prompt.cpp
namespace gpu_capture {   // tested in gpu_capture.cpp
bool Copy(Target, IDirect3DDevice9*, IDirect3DSurface9*, ID3D11Device*, ID3D11DeviceContext*, ID3D11Texture2D*) { return false; }
void Reset() {}
bool Waiting() { return false; }
}
namespace vr_settings {
bool IsOpen() { return false; }
void Draw(unsigned char*, int, int, int) {}
}
}
using namespace vr;
using namespace vr::stereo;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr,"Failed at %d: %s\n",__LINE__,#c); std::exit(1); } } while(0)

static Mat4 Projection()
{
    Mat4 p{};
    p.m[0][0]=-1.f/std::tan(37.6f/kRadToDeg);
    p.m[1][1]=-p.m[0][0]*16.f/9.f;
    p.m[2][2]=20000.f/19990.f;
    p.m[2][3]=1;
    p.m[3][2]=-10.f*p.m[2][2];
    return p;
}

static void Eyes(float x=0)
{
    EyePose poses[2]{};
    for(int e=0;e<2;++e) {
        auto& p=poses[e];
        p.position[0]=x+(e ? .03365f : -.03365f);
        p.orientation[3]=1;
        p.angleLeft=(e ? -40.f : -54.f)/kRadToDeg;
        p.angleRight=(e ? 54.f : 40.f)/kRadToDeg;
        p.angleUp=42.f/kRadToDeg;
        p.angleDown=-54.f/kRadToDeg;
    }
    SetEyePoses(poses);
}

static Mat4 Transpose(Mat4 m)
{
    for(int r=0;r<4;++r) for(int c=0;c<r;++c) std::swap(m.m[r][c],m.m[c][r]);
    return m;
}

static Mat4 Shader(Mat4 m,bool transpose=false)
{
    if(transpose) m=Transpose(m);
    float scratch[16];
    const float* out=FilterVertexShaderConstants(92,&m.m[0][0],4,scratch,4);
    CHECK(out==scratch);
    std::memcpy(&m,out,sizeof m);
    return transpose ? Transpose(m) : m;
}

struct Screen { double x,y,z; };
static Screen Project(const Mat4& m,double x,double y,double z)
{
    double p[4];
    for(int i=0;i<4;++i) p[i]=x*m.m[0][i]+y*m.m[1][i]+z*m.m[2][i]+m.m[3][i];
    CHECK(p[3]>0);
    return {1920*p[0]/p[3],1080*p[1]/p[3],p[2]/p[3]};
}
static double Error(Screen a,Screen b) { return std::hypot(a.x-b.x,a.y-b.y); }

struct Errors { double seam,drift,depth; };
static Errors TileSeams(const float pos[3])
{
    // Synthetic sweep using the log's gameplay coordinates, near/far and
    // 3840x2160 backbuffer. The headset is still. Only the native camera
    // rotates. Test both possible multiplication orders and upload layouts.
    g=State{};
    Eyes();
    g.active=g.haveSceneProj=g.haveSceneView=true;
    g.sceneProj=Projection();
    g.renderView=LevelCamera(pos,0,1);
    const Mat4 a=Translation(pos[0]-100,pos[1]-170,pos[2]+300);
    const Mat4 b=Translation(pos[0]+100,pos[1]-170,pos[2]+300);
    double worst=0,drift=0,depth=0;
    for(int i=0;i<720;++i) for(int e=0;e<2;++e) {
        g.eye=e;
        g.gameView=Mul(LevelCamera(pos,i*.013f,1),PitchUp(65*std::sin(i*.043f)));
        g.w2cDirty=true;
        const Mat4 fixed=Mul(EyeView(g.renderView,e),EyeProjection(g.sceneProj,e));
        const Screen expected=Project(fixed,pos[0],pos[1]-170,pos[2]+300);
        for(int order=0;order<2;++order) {
            auto tile=[&](Mat4 object,float localX) {
                const Mat4 game=order ? Mul(object,Mul(g.gameView,g.sceneProj)) :
                                        Mul(Mul(object,g.gameView),g.sceneProj);
                auto p=Project(Shader(game,(i+e)%2==1),localX,0,0);
                drift=std::max(drift,Error(p,expected));
                depth=std::max(depth,std::fabs(p.z-expected.z));
                return p;
            };
            const auto left=tile(a,100),right=tile(b,-100);
            worst=std::max(worst,Error(left,right));
        }
    }
    return {worst,drift,depth};
}

static void Campaign(const char* path)
{
    std::ifstream file(path);
    std::string map;
    unsigned count=0;
    double spawn=0,extreme=0;
    while (file>>map) {
        for(int test=0;test<3;++test) {
            float xyz[3];
            CHECK(file>>xyz[0]>>xyz[1]>>xyz[2]);
            if(!test) xyz[1]+=170;
            const auto run=TileSeams(xyz);
            double& peak=test ? extreme : spawn;
            peak=std::max(peak,run.seam);
            CHECK(run.seam<(test ? 1.5 : .1) && run.drift<(test ? 1.5 : .1));
        }
        ++count;
    }
    std::printf("%u campaign maps, %u synthetic tile pairs: worst spawn seam %.5f px, extreme bounds %.5f px.\n",
                count,count*3*2880,spawn,extreme);
    CHECK(count==19);
}
static Mat4 Filter(D3DTRANSFORMSTATETYPE type, const Mat4& m)
{
    D3DMATRIX input{}, output{};
    ToD3D(m,&input);
    return FromD3D(*FilterTransform(type,&input,&output));
}

static bool NearMatrix(const Mat4& a,const Mat4& b,float eps=.005f)
{
    for(int r=0;r<4;++r) for(int c=0;c<4;++c)
        if(!(std::fabs(a.m[r][c]-b.m[r][c])<=eps)) return false;
    return true;
}

static void Geometry()
{
    g=State{};
    Eyes();
    SetActiveEye(0,true);
    const float pos[]={-11533.f,-1526.7f,10705.1f};
    const Mat4 v=Mul(LevelCamera(pos,1.6f,1),PitchUp(-36));
    const Mat4 view=Filter(D3DTS_VIEW,v);
    const auto proj=Projection(),eyeProj=Filter(D3DTS_PROJECTION,proj);
    const Mat4 world=Mul(v,proj),fixed=Mul(view,eyeProj);
    CHECK(NearMatrix(Shader(world),fixed));
    D3DMATRIX skin{};
    CHECK(GetSkinCamera(&skin) && NearMatrix(FromD3D(skin),fixed));
    // Rotated, reflected and non-uniformly scaled scenery, with an upload
    // embedded in a larger group of unrelated constants.
    auto object=Mul(PitchUp(28),Translation(-11436,-1290,10478));
    object.m[0][0]*=-2;
    for(int i=0;i<3;++i) object.m[1][i]*=.7f;
    const auto clip=Mul(object,world);
    const auto expected=Mul(object,fixed);
    for(bool transpose : {true,false}) {
        CHECK(NearMatrix(Shader(clip,transpose),expected,.012f));
        float block[24]{}, out[24]{};
        block[0]=37; block[23]=16;
        const auto upload=transpose ? Transpose(clip) : clip;
        std::memcpy(block+4,&upload,sizeof upload);
        CHECK(FilterVertexShaderConstants(0,block,6,out,6)==out);
        CHECK(out[0]==37 && out[23]==16);
        Mat4 copy{};
        std::memcpy(&copy,out+4,sizeof copy);
        CHECK(NearMatrix(transpose ? Transpose(copy) : copy,expected,.012f));
        CHECK(FilterVertexShaderConstants(0,block,6,out,5)==block);
    }
    auto invalid=clip;
    float scratch[16];
    auto unchanged=[&](const Mat4& m) {
        CHECK(FilterVertexShaderConstants(92,m.m[0],4,scratch,4)==m.m[0]);
    };
    invalid.m[3][2]+=2.f;
    unchanged(invalid);
    unchanged(Identity());
    unchanged(Mat4{});
    invalid=clip;
    invalid.m[0][1]=NAN;
    unchanged(invalid);
    // Projected light and shadow UVs must still hit the same world points.
    auto shadow=Projection();
    shadow.m[2][2]=1.001f;
    shadow.m[3][2]=-shadow.m[2][2];
    auto uv=Identity();
    uv.m[0][0]=.5f; uv.m[1][1]=-.5f; uv.m[3][0]=uv.m[3][1]=.5f;
    shadow=Mul(Mul(Translation(20,7,300),PitchUp(20)),Mul(shadow,uv));
    auto adjusted=Filter(D3DTS_TEXTURE2,shadow);
    CHECK(g.projectedTextures==1 && NearMatrix(Mul(view,adjusted),Mul(v,shadow),.015f));
    CHECK(NearMatrix(Filter(D3DTS_TEXTURE0,uv),uv,0));
    CHECK(NearMatrix(Filter(D3DTS_TEXTURE1,proj),proj,0));
    // A sprite's vertices are already in native view space.
    const auto sprite=Filter(D3DTS_VIEW,Identity());
    CHECK(NearMatrix(Mul(v,sprite),view,.012f));
    CHECK(NearMatrix(Filter(D3DTS_PROJECTION,Identity()),Identity()));
    const auto reset=TakeViewFixup();
    CHECK(reset && NearMatrix(FromD3D(*reset),Identity()));
    SetActiveEye(1,true);
    unchanged(clip); // no camera from the previous eye
    CHECK(!CanCaptureEye());
    InvalidatePoses();
    SetActiveEye(0,true);
    CHECK(!IsActive() && NearMatrix(Filter(D3DTS_VIEW,v),v));
    CHECK(NearMatrix(Filter(D3DTS_PROJECTION,proj),proj));
    unchanged(clip);
    std::puts("PASS: shader and fixed-function agreement, both layouts, sprites, invalid data, inactive views.");
}

static void Camera()
{
    g=State{};
    gamestate::boundsValid=true;
    float* feet=gamestate::base;
    feet[0]=12031; feet[1]=-900; feet[2]=-8000;
    gamestate::bodyHeight=180;
    long long time=1000000000;
    const auto simulate=[&](int eye,float dx,float dy,float yaw) {
        if(eye==0) time+=11111111;
        SetActiveEye(eye,true,time);
        const float native[]={feet[0]+dx,feet[1]+gamestate::bodyHeight-10+dy,feet[2]-dx*.4f};
        const auto view=Filter(D3DTS_VIEW,LevelCamera(native,yaw,1));
        Filter(D3DTS_PROJECTION,Projection());
        return view;
    };
    Eyes();
    simulate(0,0,0,0);
    const auto base=g.frameRender;
    auto first=simulate(1,21,10,1.2f);
    CHECK(CanCaptureEye() && NearMatrix(g.frameRender,base,0));
    CHECK(NearMatrix(first,EyeView(base,1),0));
    CHECK(g.anchoredViews==1 && g.lockedPairs==1);
    float left[3],right[3];
    CHECK(RenderEyePosition(0,left) && RenderEyePosition(1,right));
    CHECK(std::fabs(right[0]-left[0]-.063f)<1e-6f);
    for(int i=1;i<=300;++i) {
        const float dx=19.f*std::sin(i*.5f),dy=13.f*std::sin(i*.2f);
        simulate(0,dx,dy,i*.022f);
        CHECK(std::fabs(ViewStepSeconds()-1.f/90)<1e-6f && CanCaptureEye());
        CHECK(NearMatrix(g.frameRender,base,0));
        simulate(1,-dx,-dy,i*.022f-.6f);
        CHECK(ViewStepSeconds()==0 && CanCaptureEye() && NearMatrix(base,g.frameRender,0));
    }
    CHECK(g.anchoredViews==301 && g.fallbackViews==0 && g.rigSamples==0);
    Eyes(.2f);
    simulate(0,0,0,0);
    float head[3],rows[3][3];
    CHECK(GetHeadWorld(head,rows) && std::fabs(head[0]-feet[0]+20)<.01f);
    auto headWorld=Translation(head[0],head[1],head[2]);
    for (int i=0;i<3;++i) for (int j=0;j<3;++j) headWorld.m[i][j]=rows[i][j];
    CHECK(NearMatrix(Filter(D3DTS_VIEW,InverseRigid(headWorld)),EyeView(g.frameRender,0),0));
    CHECK(g.headCopies==1);
    Eyes();
    TurnBody(.9f);
    simulate(0,0,0,.9f);
    CHECK(GetHeadWorld(head,rows) && std::fabs(head[0]-feet[0])<.01f && std::fabs(head[2]-feet[2])<.01f);
    CHECK(std::fabs(rows[2][0]+std::sin(.9f))<1e-5f);
    // Five 61 cm or shorter simulation steps. The view must arrive without
    // a smoothing tail even if the last step occurred on a right eye.
    for (int i=0;i<5;++i) {
        const float before=g.stablePos[0];
        feet[0]+=i==4 ? 60.8f : 61.f;
        NoteMutantDashStep();
        simulate(1-(i%2),0,0,0);
        CHECK(CanCaptureEye() && g.stablePos[0]==(i%2 ? feet[0] : before));
    }
    simulate(0,0,0,0);
    CHECK(g.stablePos[0]==feet[0] && !g.dashStep);
    puts("Dash reaches the collision endpoint without a camera tail. Stereo pairs stay locked.");
    // A locked teleport can arrive on either half of the pair, on a new floor.
    for (int firstEye:{0,1}) {
        feet[0]+=350; feet[1]+=20; feet[2]+=1150;
        NoteMutantDashStep(true);
        if (firstEye==1) {
            simulate(1,0,0,0);
            CHECK(!CanCaptureEye());
        }
        simulate(0,0,0,0);
        CHECK(CanCaptureEye() && !g.dashStep && !g.inJump);
        CHECK(g.stablePos[0]==feet[0] && g.stablePos[1]==feet[1]+170 && g.stablePos[2]==feet[2]);
        const auto landing=g.frameRender;
        simulate(1,0,0,0);
        CHECK(CanCaptureEye() && NearMatrix(g.frameRender,landing,0));
        simulate(0,0,0,0);
    }
    puts("Locked teleports reach the new floor on the first complete stereo pair.");
    // A short step, a lift, then crouch. Residual motion should settle to
    // the physical destination, even for moves smaller than the old dead zone.
    feet[0]+=3; feet[1]+=4;
    for(int i=0;i<90;++i) simulate(0,0,0,0);
    CHECK(std::fabs(g.stablePos[0]-feet[0])<.01f && std::fabs(g.stablePos[1]-feet[1]-170)<.01f);
    gamestate::bodyHeight-=70;
    for(int i=0;i<90;++i) simulate(0,0,0,0);
    CHECK(!g.inJump && std::fabs(g.stablePos[1]-feet[1]-100)<.01f);
    gamestate::bodyHeight+=70;
    for(int i=0;i<90;++i) simulate(0,0,0,0);
    CHECK(!g.inJump && std::fabs(g.stablePos[1]-feet[1]-170)<.01f);
    NoteJumpPressed();
    feet[1]+=12;
    simulate(0,0,0,0);
    CHECK(g.inJump && g.stablePos[1]>feet[1]+158);
    // A teleport between the eyes must never submit a mixed pair.
    const auto rejected=g.rejectedPairs;
    feet[0]+=400;
    simulate(1,0,0,0);
    CHECK(!CanCaptureEye() && g.rejectedPairs==rejected+1);
    simulate(0,0,0,0);
    CHECK(CanCaptureEye() && g.stablePos[0]==feet[0] && !g.inJump);
    gamestate::boundsValid=false;
    simulate(0,0,0,0);
    CHECK(g.fallbackViews==1);
    gamestate::boundsValid=true;
    simulate(0,100,0,0);
    CHECK(g.fallbackViews==2);
    testConfig.bodyCameraAnchor=false;
    simulate(0,0,0,0);
    CHECK(g.fallbackViews==3);
    testConfig.bodyCameraAnchor=true;
    SetCinema(true);
    simulate(0,0,0,1);
    CHECK(!RenderEyePosition(0,left) && NearMatrix(g.frameCamera,g.frameRender));
    simulate(1,0,0,1.8f);
    CHECK(!CanCaptureEye());
    SetCinema(false);
    testConfig.lockCamera=false;
    simulate(0,0,0,0);
    simulate(1,0,0,.8f);
    CHECK(CanCaptureEye() && ViewStepSeconds()==0);
    testConfig.lockCamera=true;
    testConfig.ipdMM=0;
    Eyes();
    simulate(0,0,0,0);
    CHECK(RenderEyePosition(0,left) && RenderEyePosition(1,right));
    CHECK(std::fabs(right[0]-left[0]-.0673f)<1e-6f);
    testConfig.ipdMM=63;
    // The staged CAVES move must replace the tunnel's heading once, even
    // with a turned head and the game aiming in a different direction.
    const float gateYaw=std::atan2(20.f,159.f);
    EyePose turned[2]{};
    for (auto& pose:turned) {
        pose.orientation[1]=std::sin(.25f);
        pose.orientation[3]=std::cos(.25f);
        pose.angleLeft=pose.angleDown=-.7f;
        pose.angleRight=pose.angleUp=.7f;
    }
    SetEyePoses(turned);
    CHECK(std::fabs(g.headYaw)>.4f);
    CHECK(FaceCheckpoint(gateYaw));
    simulate(0,0,0,3.054f);
    CHECK(GetHeadWorld(head,rows) && std::fabs(std::atan2(rows[2][0],rows[2][2])-gateYaw)<.001f);
    simulate(1,0,0,.15f);
    CHECK(CanCaptureEye());
    TurnBody(.4f);
    simulate(0,0,0,gateYaw);
    CHECK(GetHeadWorld(head,rows) && std::fabs(std::atan2(rows[2][0],rows[2][2])-gateYaw+.4f)<.001f);
    Eyes();
    std::puts("PASS: CAVES terminal heading with a rotated headset and free turning after arrival.");
    std::puts("PASS: static anchor, head tracking, fast aim, IPD, turning, walking, lift, crouch, jump, teleport, cinema, fallback.");
}

// Inspect the actual OpenXR layer structs while xrEndFrame owns them.
namespace vr::xr {
static int expectedLayers;
static int submits;
static XrPosef screen;
static XrResult XRAPI_CALL Inspect(XrSession,const XrFrameEndInfo* end)
{
    ++submits;
    CHECK(end->layerCount==unsigned(expectedLayers));
    if (!g_cinemaMode) {
        CHECK(end->layers[0]->type==XR_TYPE_COMPOSITION_LAYER_PROJECTION);
        const auto* layer=reinterpret_cast<const XrCompositionLayerProjection*>(end->layers[0]);
        CHECK(layer->viewCount==2);
        CHECK(std::fabs(layer->views[1].pose.position.x-layer->views[0].pose.position.x-.063f)<1e-6f);
        return XR_SUCCESS;
    }
    for(int i=0;i<expectedLayers;++i) {
        CHECK(end->layers[i]->type==XR_TYPE_COMPOSITION_LAYER_QUAD);
        const auto* quad=reinterpret_cast<const XrCompositionLayerQuad*>(end->layers[i]);
        CHECK(quad->eyeVisibility==(expectedLayers==1 ? XR_EYE_VISIBILITY_BOTH :
                                   i==0 ? XR_EYE_VISIBILITY_LEFT : XR_EYE_VISIBILITY_RIGHT));
        CHECK(quad->subImage.swapchain==g_swapchains[g_eyeCaptured[0] ? i : 1].handle);
        CHECK(!std::memcmp(&screen,&quad->pose,sizeof screen));
    }
    return XR_SUCCESS;
}
static void Submit(bool left,bool right,int layers)
{
    const int before=submits;
    p_xrEndFrame=&Inspect;
    g_frameBegun=g_viewsValid=true;
    g_frameState.shouldRender=XR_TRUE;
    g_eyeCaptured[0]=left;
    g_eyeCaptured[1]=right;
    expectedLayers=layers;
    EndFrame();
    CHECK(submits==before+1 && !FrameBegun());
}
static void Layers()
{
    for(int i=0;i<2;++i) {
        g_views[i].pose.position.x=i ? .03365f : -.03365f;
        g_views[i].pose.orientation.w=1;
        g_swapchains[i].handle=i+1;
        g_swapchains[i].width=3840;
        g_swapchains[i].height=2160;
    }
    Submit(true,true,1);
    SetCinemaMode(true);
    PlaceMenu(3840,2160);
    screen=g_menuPose;
    Submit(true,true,2);
    g_views[0].pose.position.y+=.25f;
    g_views[1].pose.position.y+=.25f;
    Submit(true,true,2);
    Submit(true,false,1);
    Submit(false,true,1);
    Submit(false,false,0);
    testConfig.cutsceneDepth=0;
    Submit(true,true,1);
    testConfig.cutsceneDepth=1;
    SetCinemaMode(false);
    std::puts("PASS: OpenXR layer IPD, stable screen, per-eye visibility, cut fallback, flat mode and missing frames.");
}
}

static void Film()
{
    g=State{};
    Eyes();
    SetActiveEye(0,true,1000000000);
    xr::Layers();
    SetCinema(true);
    const Mat4 proj=Projection();
    Mat4 zoom=proj;
    zoom.m[0][0]*=1.02f;
    zoom.m[1][1]*=1.02f;
    long long now=1000000000;
    const auto pass=[&](int eye,float x,float yaw,const Mat4& lens) {
        if (!eye) now+=11111111;
        SetActiveEye(eye,true,now);
        const float position[]={x,-1500,10256};
        auto native=LevelCamera(position,yaw,1);
        auto v=Filter(D3DTS_VIEW,native);
        auto p=Filter(D3DTS_PROJECTION,lens);
        auto fixed=Mul(v,p);
        CHECK(NearMatrix(Shader(Mul(native,lens)),fixed,.01f));
        return fixed;
    };
    const auto l=pass(0,9000,0,proj);
    const auto r=pass(1,9001,.02f,zoom);
    CHECK(CanCaptureEye());
    auto compare=[&](float cm) {
        const auto a=Project(l,9000,-1500,10256+cm);
        const auto b=Project(r,9000,-1500,10256+cm);
        CHECK(std::fabs(a.y-b.y)<.01);
        return a.x-b.x;
    };
    CHECK(std::fabs(compare(250))<.02 && compare(100)*compare(700)<0);
    // The script vibrates by 4 mm and .057 degrees around a fixed shot.
    float peak=0;
    for(int i=0;i<120;++i) {
        const float sign=(i%2==0 ? 1.f : -1.f);
        pass(0,9000+sign*.4f,sign*.001f,proj);
        float p[3]; CameraPosition(g.frameRender,p);
        peak=std::max(peak,std::fabs(p[0]-9000));
        const auto film=g.frameRender;
        CHECK(std::fabs(Handedness(film)-1)<.00001f);
        pass(1,9000-sign*.4f,-sign*.001f,zoom);
        CHECK(CanCaptureEye() && NearMatrix(g.frameRender,film,0));
    }
    CHECK(peak<.23f && g.filmPairs==121);
    pass(0,9000,0,proj);
    pass(1,9600,1.2f,proj);
    CHECK(!CanCaptureEye());
    pass(0,9600,1.2f,proj);
    CHECK(CanCaptureEye() && NearMatrix(g.frameCamera,g.frameRender,0));
    zoom.m[0][0]*=1.4f;
    pass(1,9600,1.2f,zoom);
    CHECK(!CanCaptureEye());
    pass(0,9600,1.2f,zoom);
    pass(1,9600,1.2f,zoom);
    CHECK(CanCaptureEye());
    SetCinema(false);
    CHECK(!g.haveFilmHistory && !g.haveFilmLens);
    std::printf("PASS: film zoom, convergence, 3D disparity, cut recovery, pose damping (4 mm shake to %.2f mm peak).\n",peak*10);
}

static void ScopeProjection()
{
    g=State{};
    Eyes();
    heldType="Sniper Rifle";
    empty=false;
    const float pos[]={-13700,2360,-11490};
    const auto camera=LevelCamera(pos,.35f,1);
    const auto native=Projection();
    // Off-axis right hand and asymmetric eye fields. Observe the real
    // model once, then move the headset through it with no new lens draws.
    SetActiveEye(0,true);
    g.handAimUsed=g.handValid[1]=true;
    g.localFromHand[1]=PitchUp(8.f);
    g.haveFrameCamera=true;
    g.frameRender=camera;
    auto glass=InverseRigid(g.eyes[0].eyeFromCamera);
    glass.m[3][2]+=3.f;
    ToD3D(Mul(glass,InverseRigid(camera)),&g_lensPose);
    g_lensPoseFrame=g_frameNo;
    D3DMATRIX eyes[2]{};
    CHECK(GetScopeEyes(eyes));
    g.localFromHand[1].m[3][2]-=11.f;
    for (float zoom:{3.f,6.f}) {
        SetActiveEye(0,true);
        PrepareScopePass(zoom);
        CHECK(ScopeRenderZoom()==zoom);
        const auto view=Filter(D3DTS_VIEW,camera);
        const auto projected=Filter(D3DTS_PROJECTION,native);
        CHECK(GetScopeEyes(eyes) && scope::NearEye(eyes[0],true)==1.f);
        CHECK(NearMatrix(Shader(Mul(camera,native)),Mul(view,projected),.04f));
        CHECK(projected.m[2][2]==native.m[2][2] && projected.m[3][2]==native.m[3][2]);
        D3DMATRIX eye{},flat{};
        float origin[3]{},direction[3]{};
        CHECK(GetLaser(&eye,&flat,origin,direction));
        CHECK(NearMatrix(FromD3D(flat),EyeProjection(native,0)));
        const auto clip=Mul(FromD3D(eye),projected);
        float ray[4]{};
        for(int j=0;j<4;++j) for(int i=0;i<3;++i) ray[j]+=direction[i]*clip.m[i][j];
        CHECK(std::fabs(ray[0])<.0001f && std::fabs(ray[1])<.0001f);
        CHECK(std::fabs(projected.m[0][0]*scope::kField+zoom)<.0001f);
        CHECK(std::fabs(projected.m[1][1]*scope::kField-zoom)<.0001f);
        SetActiveEye(1,true);
        PrepareScopePass(zoom);
        CHECK(!ScopeRenderZoom() && NearMatrix(Filter(D3DTS_PROJECTION,native),EyeProjection(native,1)));
    }
    SetActiveEye(0,true);
    g.localFromHand[1].m[3][1]-=14;
    PrepareScopePass(6);
    CHECK(!ScopeRenderZoom() && !g.followLens);
    g.localFromHand[1].m[3][1]+=14;
    g.handValid[1]=false; PrepareScopePass(6); CHECK(!ScopeRenderZoom());
    g.handValid[1]=true; ++testWeapon; PrepareScopePass(6); CHECK(!ScopeRenderZoom()); --testWeapon;
    g.cinema=true; PrepareScopePass(6); CHECK(!ScopeRenderZoom());
    g.cinema=false;
    heldType="SMP Rifle";
    SetActiveEye(0,true);
    g.smpLensItem=testWeapon;
    g.smpLensFrame=g_frameNo;
    g.smpLensInHand=Mul(glass,InverseRigid(g.localFromHand[1]));
    CHECK(!g.haveFrameCamera && GetScopeEyes(eyes) && scope::NearEye(eyes[0])==1.f);
    auto rightGlass=InverseRigid(g.eyes[1].eyeFromCamera);
    rightGlass.m[3][2]+=3.f;
    g.smpLensInHand=Mul(rightGlass,InverseRigid(g.localFromHand[1]));
    CHECK(GetScopeEyes(eyes) && scope::NearEye(eyes[1])==1.f);
    for (const float zoom:{scope::kSmpBaseZoom,scope::kSmpGripZoom}) {
        const float range=zoom==scope::kSmpBaseZoom ? 170.f : 1800.f;
        SetSmpScopeAimDistance(range);
        PrepareScopePass(zoom);
        CHECK(ScopeRenderZoom()==zoom);
        const auto view=Filter(D3DTS_VIEW,camera);
        const auto projection=Filter(D3DTS_PROJECTION,native);
        CHECK(NearMatrix(view,EyeView(g.frameRender,1),.001f));
        CHECK(std::fabs(projection.m[0][0]*scope::kField+zoom)<.0001f);
        float origin[3],direction[3],hit[3],inEye[3];
        CHECK(GunMuzzle(0,origin,direction));
        for (int i=0;i<3;++i) hit[i]=origin[i]+range*direction[i];
        TransformPoint(hit,view,inEye);
        CHECK(std::fabs(projection.m[0][0]*inEye[0]/inEye[2]+projection.m[2][0])<.0001f);
        CHECK(std::fabs(projection.m[1][1]*inEye[1]/inEye[2]+projection.m[2][1])<.0001f);
        SetActiveEye(0,true);
    }
    std::puts("PASS: SMG scope centres on the same shot at near and far depths using the right eye.");
    SetActiveEye(0,true);
    g.smpLensFrame=g_frameNo-11;
    CHECK(!GetScopeEyes(eyes));
    PrepareScopePass(1.5f);
    CHECK(!ScopeRenderZoom());
    heldType="Sniper Rifle";
    g=State{};
    std::puts("PASS: full-frame 3x/6x world and shader projections, unchanged depth, exact off-axis aim, close overlap, stereo recovery and tracking guards.");
}

static void ScopeTracking()
{
    heldType="Sniper Rifle";
    g.active=g.headAim=g.handAimUsed=g.posesValid=g.handValid[1]=true;
    g.cinema=false;
    empty=false;
    const float bone[]={-1,0,0,-15900, 0,1,0,1500, 0,0,-1,-24000};
    g_lensPose=scope::FromBone(bone);
    g_lensPoseFrame=g_frameNo;
    D3DMATRIX lens{};
    CHECK(GetScopeLens(lens) && lens._41==-15900.f && std::fabs(lens._42-1519.39445f)<.001f);
    D3DMATRIX eyes[2]{};
    Eyes();
    g.haveFrameCamera=true;
    g.frameRender=Translation(-lens._41,-lens._42,-lens._43+2.f);
    CHECK(GetScopeEyes(eyes));
    CHECK(std::fabs(eyes[0]._41-eyes[1]._41)>5.f);
    CHECK(scope::NearEye(eyes[0])<1 && scope::NearEye(eyes[1])<1);
    g.frameRender.m[3][0]-=eyes[0]._41;
    CHECK(GetScopeEyes(eyes) && scope::NearEye(eyes[0])==1 && scope::NearEye(eyes[1])==0);
    g.haveFrameCamera=false; CHECK(!GetScopeEyes(eyes)); g.haveFrameCamera=true;
    g.handValid[1]=false; CHECK(!GetScopeLens(lens)); g.handValid[1]=true;
    g.cinema=true; CHECK(!GetScopeLens(lens)); g.cinema=false;
    empty=true; CHECK(!GetScopeLens(lens)); empty=false;
    heldType="SMP Rifle"; CHECK(!GetScopeLens(lens));
    heldType="Sniper Rifle"; ++g_frameNo; CHECK(!GetScopeLens(lens) && !GetScopeEyes(eyes));
    std::puts("PASS: scope drops out on tracking loss, cinema, unarmed, switch and stale model pose.");
}

static void ScannerLook()
{
    g=State{};
    scanner=1;
    testConfig.body=BodyMode::HazmatResponder;
    testConfig.scannerOnArm=true;
    testConfig.scannerForearm=false;
    gamestate::boundsValid=true;
    float* feet=gamestate::base;
    feet[0]=91.f; feet[1]=20.f; feet[2]=-70.f;
    gamestate::bodyHeight=180.f;
    long long time=1000000000;
    auto frame=[&](int eye) {
        if (!eye) time+=11111111;
        SetActiveEye(eye,true,time);
        const float native[]={feet[0]+eye,feet[1]+170.f,feet[2]};
        Filter(D3DTS_VIEW,LevelCamera(native,.65f+.04f*eye,1));
        Filter(D3DTS_PROJECTION,Projection());
    };
    Eyes();
    frame(0);
    const Mat4 rest=Translation(-5.f,-10.f,10.f);
    const Mat4 initial=Mul(rest,InverseRigid(g.frameRender));
    CHECK(NearMatrix(OriginalAnchor(false),initial));
    const Mat4 part=Translation(1.f,-8.f,26.f);
    NoteScannerPart(&part,100,part);
    D3DMATRIX device{};
    CHECK(GetScannerDeviceTransform(&device) && !g_scanCal);
    CHECK(NearMatrix(Mul(InverseRigid(g.frameCamera),FromD3D(device)),initial));

    // Turn, nod, roll and lean during boot and after the native clip settles.
    for (int step=1;step<=4;++step) {
        EyePose poses[2]{};
        const auto rotation=DirectX::XMQuaternionRotationRollPitchYaw(.12f*step,.31f*step,-.08f*step);
        DirectX::XMFLOAT4 q;
        DirectX::XMStoreFloat4(&q,rotation);
        for (int eye=0;eye<2;++eye) {
            auto& p=poses[eye];
            const auto offset=DirectX::XMVectorSet(eye ? .032f : -.032f,0,0,0);
            DirectX::XMFLOAT3 ipd;
            DirectX::XMStoreFloat3(&ipd,DirectX::XMVector3Rotate(offset,rotation));
            p.position[0]=.04f*step+ipd.x;
            p.position[1]=-.02f*step+ipd.y;
            p.position[2]=.03f*step+ipd.z;
            p.angleLeft=p.angleDown=-.8f;
            p.angleRight=p.angleUp=.8f;
            std::memcpy(p.orientation,&q,sizeof q);
        }
        SetEyePoses(poses);
        if (step==2) g_scanShownAt=GetTickCount()-2600;
        if (step==4) { feet[0]+=20.f; TurnBody(.55f); }
        for (int eye=0;eye<2;++eye) {
            frame(eye);
            NoteScannerPart(&part,100,part);
            const Mat4 expected=Mul(rest,InverseRigid(g.frameRender));
            CHECK(NearMatrix(expected,initial)==(step!=4));
            CHECK(NearMatrix(OriginalAnchor(false),expected));
            CHECK(GetScannerDeviceTransform(&device) && g_scanCal==(step>=2));
            Mat4 arm,mesh,head;
            if (!ScannerLeftArmTransform(arm)) arm=Mul(g.frameCamera,OriginalAnchor(false));
            if (!ScannerPartTransform(&part,&part,mesh)) mesh=Mul(g.frameCamera,OriginalAnchor(true));
            const Mat4 toNative=InverseRigid(g.frameCamera);
            CHECK(NearMatrix(Mul(toNative,arm),expected));
            CHECK(NearMatrix(Mul(toNative,mesh),expected) && NearMatrix(FromD3D(device),mesh));
            D3DMATRIX aim{};
            CHECK(HeadToWorld(head) && GetScannerTransform(&aim));
            CHECK(NearMatrix(Mul(toNative,FromD3D(aim)),head));
            CHECK(std::fabs(head.m[2][1])>.05f && !NearMatrix(head,expected));
        }
    }
    // A quick stow and redraw should start in front of the new gaze.
    scanner=0;
    frame(0);
    CHECK(!GetScannerDeviceTransform(&device));
    scanner=1;
    frame(0);
    CHECK(GetScannerDeviceTransform(&device) && !g_scanCal);
    Mat4 turned;
    CHECK(HeadToWorld(turned));
    const Mat4 redraw=OriginalAnchor(false);
    for (int i=0;i<3;++i) for (int j=0;j<3;++j)
        CHECK(std::fabs(redraw.m[i][j]-turned.m[i][j])<.001f);
    SetCinema(true);
    CHECK(!GetScannerDeviceTransform(&device));
    SetCinema(false);
    Eyes(.15f);
    frame(0);
    CHECK(GetScannerDeviceTransform(&device) && !g_scanCal);
    CHECK(NearMatrix(OriginalAnchor(false),Mul(Translation(-20.f,-10.f,10.f),InverseRigid(g.frameRender))));
    InvalidatePoses();
    frame(0);
    CHECK(!GetScannerDeviceTransform(&device));
    Eyes();
    frame(0);
    CHECK(NearMatrix(OriginalAnchor(false),Mul(rest,InverseRigid(g.frameRender))));
    scanner=0;
    frame(0);
    gamestate::boundsValid=false;
    std::puts("PASS: scanner arm and emitter stay with the player through head movement, walking and turns. Aim follows gaze and redraw resets the pose.");
}

static void ScannerMount()
{
    g=State{};
    scanner=1;
    testConfig.body=BodyMode::HazmatResponder;
    testConfig.scannerOnArm=true;
    testConfig.scannerForearm=false;
    Eyes();
    const float at[]={21.f,165.f,-32.f};
    for (int eye=0;eye<2;++eye)
    {
        SetActiveEye(eye,true,1000000000);
        Filter(D3DTS_VIEW,LevelCamera(at,.65f,1));
        Filter(D3DTS_PROJECTION,Projection());
        for (bool settled : {false,true})
        {
            g_scanLastCall=GetTickCount();
            g_scanCal=settled;
            g_scanBodyLock=Translation(1.f,-2.f,3.f);
            std::fill_n(hazmat::mountOffset,3,0.f);
            D3DMATRIX origin, moved, aim, aimAfter;
            CHECK(GetScannerTransform(&aim) && GetScannerDeviceTransform(&origin));
            const auto arm=OriginalAnchor(false);
            hazmat::mountOffset[0]=-1.6f;
            hazmat::mountOffset[2]=1.2f;
            CHECK(GetScannerDeviceTransform(&moved) && GetScannerTransform(&aimAfter));
            const auto expected=Mul(FromD3D(origin),Translation(-1.6f,0.f,1.2f));
            CHECK(NearMatrix(FromD3D(moved),expected));
            CHECK(NearMatrix(OriginalAnchor(false),arm) && NearMatrix(FromD3D(aim),FromD3D(aimAfter)));
            Mat4 device;
            if (!ScannerPartTransform(nullptr,nullptr,device)) device=Mul(g.frameCamera,OriginalAnchor(true));
            CHECK(NearMatrix(device,expected));
        }
    }
    std::puts("PASS: both eyes, scanner boot and hold, device and laser origin move 2 cm together, arm and aim unchanged.");
}

int main(int argc,char** argv)
{
    const float pos[3]={-11533.f,-1526.7f,10705.1f};
    const auto e=TileSeams(pos);
    std::printf("2880 synthetic tile pairs: worst seam %.5f px, drift from fixed view %.5f px, depth delta %.8f\n",
                e.seam,e.drift,e.depth);
    CHECK(e.seam<.1 && e.drift<.1 && e.depth<.00003);
    if(argc>1) Campaign(argv[1]);
    Geometry();
    Camera();
    Film();
    ScopeProjection();
    ScopeTracking();
    ScannerLook();
    ScannerMount();
    std::puts("PASS: world stability");
}
