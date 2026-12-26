// Exercise the actual Direct3D filters on x86. No live game or headset required.
#include "../src/pair_time.hpp"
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
bool CinemaSkippable() { return false; } bool IsLoadingScreen(){return false;} bool CinemaRescue(){return false;}
bool CinemaTap() { return false; }
bool StartScreenShowing() { return false; }
}
namespace skip_prompt { void Draw(uint8_t*, int, int, int, int, int, int, bool, float) {} }   // tested in skip_prompt.cpp
namespace gpu_capture {   // tested in gpu_capture.cpp
bool Copy(Target, IDirect3DDevice9*, IDirect3DSurface9*, ID3D11Device*, ID3D11DeviceContext*, ID3D11Texture2D*, Packing) { return false; }
void Reset() {}
static bool ready=true;
static int hudFences=0;
static bool hudSignal=true;
bool FenceHudDraw() { ++hudFences; return hudSignal; }
bool Finish(unsigned) { return ready; }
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
    // A real launch, then a press in mid-air: the view must keep following the
    // same jump (no new start height, no 1.80x), and a held-over press that
    // launches on landing knows its height from the first frame.
    feet[1]-=12;
    for(int i=0;i<90;++i) simulate(0,0,0,0);
    CHECK(!g.inJump);
    {
        const float floor=feet[1];
        const auto fly=[&](bool pressInAir) {
            float worst=0, before=g.stablePos[1];
            for (int f=0; f<98; ++f) {
                const float t=f/90.f, up=540.f*t-500.f*t*t;
                feet[1]=floor+(up>0?up:0);
                if (pressInAir && (f==40 || f==70)) NoteJumpPressed();
                simulate(0,0,0,0);
                worst=std::fmax(worst,std::fabs(g.stablePos[1]-before));
                before=g.stablePos[1];
                if (f && f<90) CHECK(g.inJump && std::fabs(g_jumpPeakPredicted-145.8f)<.01f);
                CHECK(g.stablePos[1]<floor+170+147.f);
            }
            return worst;
        };
        NoteJumpPressed();
        NoteJumpLaunched(145.8f);
        const float plain=fly(false);
        NoteJumpLaunched(145.8f);   // held over until landing: no press this time
        const float held=fly(true);
        CHECK(plain<10.f && held<10.f);
        // The game's own steps arrive up to 2 ms early or late. The shown jump must be
        // smoother than the old filter made it, and still end on the floor.
        const auto jitter=[&](bool arc) {
            feet[1]=floor;
            for(int i=0;i<90;++i) simulate(0,0,0,0);
            CHECK(!g.inJump && std::fabs(g.stablePos[1]-floor-170)<.01f);
            NoteJumpPressed(); NoteJumpLaunched(145.8f);
            unsigned seed=7; float a=g.stablePos[1],b=a,rough=0,lowest=1e9f; int n=0;
            for (int f=0; f<112; ++f) {
                seed=seed*1103515245u+12345u;
                const float t=(std::max)(0.f,f/90.f+(float((seed>>16)&1023)/1023.f-.5f)*.004f);
                const float up=540.f*t-500.f*t*t;
                feet[1]=floor+(up>0?up:0);
                simulate(0,0,0,0);
                if (!arc) g.jumpArc=false;
                const float now=g.stablePos[1];
                if (f>3 && f<92) { const float bend=now-2*b+a+1000.f/8100.f; rough+=bend*bend; ++n; }
                lowest=std::fmin(lowest,now);
                a=b; b=now;
            }
            CHECK(lowest>floor+170-3.5f);
            return std::sqrt(rough/n);
        };
        const float before=jitter(false), after=jitter(true);
        std::printf("Jump judder with 2 ms game jitter: %.3f cm before, %.3f cm now.\n",before,after);
        CHECK(after<before*.35f);
        // A ceiling at 60 cm: never far through it, and back down with the body.
        feet[1]=floor;
        for(int i=0;i<90;++i) simulate(0,0,0,0);
        NoteJumpPressed(); NoteJumpLaunched(145.8f);
        for (int f=0; f<80; ++f) {
            const float t=f/90.f, up=540.f*t-500.f*t*t, hit=.1258f;
            const float down=60.f-500.f*(t-hit)*(t-hit);
            feet[1]=floor+(t<hit ? up : down>0 ? down : 0);
            simulate(0,0,0,0);
            CHECK(g.stablePos[1]<floor+170+64.f && g.stablePos[1]>floor+170-3.5f);
        }
        feet[1]=floor;
        for(int i=0;i<90;++i) simulate(0,0,0,0);
        CHECK(!g.inJump && std::fabs(g.stablePos[1]-floor-170)<.01f);
        NoteJumpPressed();
        feet[1]+=12;
        simulate(0,0,0,0);
        CHECK(g.inJump);
    }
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
static int acquired, released;
static bool expectJoined;
static int eyeW=3840, eyeH=2160, rightX=3840, rightY=0;
static unsigned rightSlice=0;
static float expectedIPD=.063f;
static XrResult XRAPI_CALL CreateTest(XrSession,const XrSwapchainCreateInfo* info,XrSwapchain* handle)
{
    CHECK(acquired==released && info->width==unsigned(eyeW+rightX) && info->height==unsigned(eyeH+rightY));
    CHECK(info->arraySize==rightSlice+1 && info->width<=8192 && info->height<=8192);
    *handle=3;
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL DestroyTest(XrSwapchain handle)
{
    CHECK(handle==3 && acquired==released);
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL ImagesTest(XrSwapchain handle,uint32_t capacity,uint32_t* count,XrSwapchainImageBaseHeader*)
{
    CHECK(handle==3 && (capacity==0 || capacity==3));
    *count=3;
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL AcquireTest(XrSwapchain handle,const XrSwapchainImageAcquireInfo*,uint32_t* index)
{
    CHECK(handle==3 && acquired==released);
    *index=0;
    ++acquired;
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL WaitTest(XrSwapchain handle,const XrSwapchainImageWaitInfo*)
{
    CHECK(handle==3 && acquired==released+1);
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL ReleaseTest(XrSwapchain handle,const XrSwapchainImageReleaseInfo*)
{
    CHECK(handle==3 && acquired==released+1);
    ++released;
    return XR_SUCCESS;
}
static XrPosef screen;
static XrResult XRAPI_CALL Inspect(XrSession,const XrFrameEndInfo* end)
{
    ++submits;
    CHECK(acquired==released && !g_stereoImage.held);
    CHECK(end->layerCount==unsigned(expectedLayers));
    if (!expectedLayers) return XR_SUCCESS;
    if (!g_cinemaMode || g_projectedFilm[0]) {
        CHECK(end->layers[0]->type==XR_TYPE_COMPOSITION_LAYER_PROJECTION);
        const auto* layer=reinterpret_cast<const XrCompositionLayerProjection*>(end->layers[0]);
        CHECK(layer->viewCount==2);
        for (int i=0;i<2;++i) {
            const auto& image=layer->views[i].subImage;
            CHECK(image.swapchain==(expectJoined ? 3 : g_swapchains[i].handle));
            CHECK(image.imageRect.offset.x==(expectJoined?i*rightX:0));
            CHECK(image.imageRect.offset.y==(expectJoined?i*rightY:0));
            CHECK(image.imageArrayIndex==(expectJoined?i*rightSlice:0));
            CHECK(image.imageRect.extent.width==eyeW && image.imageRect.extent.height==eyeH);
            CHECK(std::memcmp(&layer->views[i].fov,&g_views[i].fov,sizeof(XrFovf))==0);
        }
        CHECK(std::fabs(layer->views[1].pose.position.x-layer->views[0].pose.position.x-expectedIPD)<1e-6f);
        for (int i=1;i<expectedLayers;++i) {
            CHECK(end->layers[i]->type==XR_TYPE_COMPOSITION_LAYER_QUAD);
            const auto* hud=reinterpret_cast<const XrCompositionLayerQuad*>(end->layers[i]);
            CHECK(hud->space==(expectedLayers==2 ? g_aimSpaces[1] : g_viewSpace));
            CHECK(hud->eyeVisibility==XR_EYE_VISIBILITY_BOTH && hud->subImage.swapchain==g_hudSwapchain.handle);
            CHECK(hud->subImage.imageRect.extent.width==1920);
            CHECK(hud->subImage.imageRect.extent.height==(expectedLayers==2 ? 1080 : 540));
            CHECK(hud->subImage.imageRect.offset.y==(expectedLayers==3 && i==1 ? 540 : 0));
        }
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
static void FrontPanel()
{
    // Use real D3D11 shaders with the test headset's asymmetric FOV, even
    // without a headset. The two rows and each side must be distinguishable.
    using Microsoft::WRL::ComPtr;
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,0,nullptr,0,
                                    D3D11_SDK_VERSION,&g_d3d11,nullptr,&g_d3d11Context)));
    const auto format=DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    g_swapchainFormat=format;
    CHECK(g_frontHud.Prepare(g_d3d11,160,96,format));
    std::vector<DWORD> pixels(160*96,0);
    for(int y=4;y<92;++y) for(int x=4;x<156;++x) {
        if (y<40) pixels[y*160+x]=0xff0000ff;
        if (y>=60 && x<68) pixels[y*160+x]=0xffff0000;
        if (y>=60 && x>92) pixels[y*160+x]=0xff00ff00;
    }
    g_d3d11Context->UpdateSubresource(g_frontHud.image.Get(),0,nullptr,pixels.data(),160*4,0);
    g_frontHud.draws=44; // exercise the asynchronous pixel check
    g_hudReady=g_frontHud.direct=true;
    const int start=gpu_capture::hudFences;
    // A separate-eye frame between upload and submission must not switch
    // the next valid pair back to the SteamVR overlay.
    expectJoined=false;
    g_hudTick=GetTickCount();
    Submit(true,true,1);
    CHECK(g_hudReady && !g_frontHud.disabled && gpu_capture::hudFences==start);
    expectJoined=true;
    eyeW=640; eyeH=360;
    for (int mode=0;mode<3;++mode) {
        rightX=mode==0 ? eyeW:0;
        rightY=mode==1 ? eyeH:0;
        rightSlice=mode==2 ? 1:0;
        auto& limits=g_systemProps.graphicsProperties;
        limits.maxSwapchainImageWidth=mode==0?1280:640;
        limits.maxSwapchainImageHeight=mode==2?360:720;
        // A resize forces the same layout selection the real preset uses.
        DestroySwapchain(g_stereoImage.chain);
        g_stereoImage={};
        D3D11_TEXTURE2D_DESC d{};
        d.Width=eyeW+rightX; d.Height=eyeH+rightY; d.ArraySize=1+rightSlice;
        d.MipLevels=d.SampleDesc.Count=1;
        d.Format=DXGI_FORMAT_B8G8R8A8_TYPELESS; d.BindFlags=D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> eyes,read;
        CHECK(SUCCEEDED(g_d3d11->CreateTexture2D(&d,nullptr,&eyes)));
        std::vector<DWORD> background(d.Width*d.Height,0xff232323);
        for(UINT j=0;j<d.ArraySize;++j)
            g_d3d11Context->UpdateSubresource(eyes.Get(),j,nullptr,background.data(),4*d.Width,0);
        d.Usage=D3D11_USAGE_STAGING; d.BindFlags=0; d.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        CHECK(SUCCEEDED(g_d3d11->CreateTexture2D(&d,nullptr,&read)));
        CHECK(AcquireStereoImage(0,eyeW,eyeH));
        g_stereoImage.chain.images[0].texture=eyes.Get();
        g_stereoImage.written=3;
        g_hudTick=GetTickCount();
        Submit(true,true,1);
        CHECK(gpu_capture::hudFences==start+1+mode && !g_frontHud.disabled);
        g_d3d11Context->CopyResource(read.Get(),eyes.Get());
        for (int i=0;i<2;++i) {
            D3D11_MAPPED_SUBRESOURCE map{};
            CHECK(SUCCEEDED(g_d3d11Context->Map(read.Get(),i*rightSlice,D3D11_MAP_READ,0,&map)));
            int left=0,right=0,top=0,clear=0,minPanel=eyeH,maxText=0;
            for(int y=0;y<eyeH;++y) {
                auto row=reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(map.pData)+(i*rightY+y)*map.RowPitch)+i*rightX;
                for(int x=0;x<eyeW;++x) {
                    if (row[x]==0xffff0000) {++left; minPanel=(std::min)(y,minPanel);}
                    if (row[x]==0xff00ff00) {++right; minPanel=(std::min)(y,minPanel);}
                    if (row[x]==0xff0000ff) {++top; maxText=(std::max)(y,maxText);}
                    if (row[x]==0xff232323) ++clear;
                }
            }
            std::printf("Layout %d eye %d, health %d ammo %d text %d background %d, health starts %d text ends %d\n",
                        mode,i,left,right,top,clear,minPanel,maxText);
            CHECK(left>500 && right>500 && top>500 && clear>eyeW*eyeH/2);
            CHECK(minPanel>maxText && minPanel>eyeH/3 && maxText<eyeH*2/3);
            g_d3d11Context->Unmap(read.Get(),i*rightSlice);
        }
        if (mode==2) {
            CHECK(AcquireStereoImage(0,eyeW,eyeH));
            g_stereoImage.written=3;
            g_hudTick=GetTickCount()-301;
            Submit(true,true,1);
            CHECK(gpu_capture::hudFences==start+3);
            CHECK(AcquireStereoImage(0,eyeW,eyeH));
            g_stereoImage.written=3;
            g_hudTick=GetTickCount();
            gpu_capture::hudSignal=false;
            Submit(true,true,0);
            gpu_capture::hudSignal=true;
            CHECK(!g_hudReady && g_frontHud.disabled && acquired==released);
        }
    }
    CHECK(g_frontHud.left && g_frontHud.right);
    DestroySwapchain(g_stereoImage.chain);
    g_stereoImage={};
    g_frontHud={};
    g_d3d11Context->Release(); g_d3d11Context=nullptr;
    g_d3d11->Release(); g_d3d11=nullptr;
    g_systemProps.graphicsProperties.maxSwapchainImageWidth=g_systemProps.graphicsProperties.maxSwapchainImageHeight=8192;
    g_hudReady=false;
    eyeW=rightX=3840; eyeH=2160; rightY=rightSlice=0;
    std::puts("PASS: real D3D11 HUD text, health, ammo, clear background and pixel checks in both eyes, all three layouts.");
    std::puts("PASS: transient separate eyes recover, expired HUD skipped and failed HUD signal discards the pair.");
}
static void SteamFilm()
{
    g_steamVR=true;
    EyePose poses[2]{};
    screen_overlay::FilmScreen image[2];
    const XrPosef flat={{0,0,0,1},{0,0,-2}};
    for (int i=0;i<2;++i) {
        auto& eye=g_views[i];
        eye.pose={{0,0,0,1},{i?.03315f:-.03315f,0,0}};
        eye.fov={ (i?-40.f:-54.f)/kRadToDeg,(i?54.f:40.f)/kRadToDeg,42.f/kRadToDeg,-54.f/kRadToDeg };
        CHECK(FilmScreenForEye(flat,{2.87f,1.61f},eye,3840,2160,image[i]));
        CHECK(image[i].count==4);
        auto& p=image[i].points[0];
        // Reconstruct the upper left corner in tracking space from its pixel.
        const float x=std::tan(eye.fov.angleLeft)+(p.x+.5f)/3840*(std::tan(eye.fov.angleRight)-std::tan(eye.fov.angleLeft));
        CHECK(std::fabs(x/p.rhw+eye.pose.position.x+1.435f)<1e-5f);
        CHECK(p.u==0 && p.v==0 && image[i].points[2].u==1 && image[i].points[2].v==1);
    }
    CHECK(image[0].points[0].y==image[1].points[0].y);
    screen_overlay::FilmScreen clipped;
    XrView turn=g_views[0];
    turn.pose.orientation={0,.70710678f,0,.70710678f};
    CHECK(FilmScreenForEye(flat,{2.87f,1.61f},turn,3840,2160,clipped));
    CHECK(clipped.count>=3 && clipped.count<=5);
    turn.pose.orientation={0,1,0,0};
    CHECK(FilmScreenForEye(flat,{2.87f,1.61f},turn,3840,2160,clipped) && !clipped.count);
    g_frameBegun=true;
    CHECK(GetEyePoses(poses));
    CHECK(!testConfig.steamVRHeadsetIPD && testConfig.ipdMM==63);
    testConfig.steamVRHeadsetIPD=true;
    expectedIPD=.0663f;
    SetEyePoses(poses,true);
    Submit(true,true,1);
    testConfig.steamVRHeadsetIPD=false;
    expectedIPD=.063f;
    SetEyePoses(poses,true);
    CHECK(std::fabs(FilmView(1).pose.position.x-FilmView(0).pose.position.x-.063f)<1e-6f);
    CHECK(std::fabs(g_views[1].pose.position.x-g_views[0].pose.position.x-.0663f)<1e-6f);
    p_xrAcquireSwapchainImage=&AcquireTest;
    p_xrWaitSwapchainImage=&WaitTest;
    p_xrReleaseSwapchainImage=&ReleaseTest;
    p_xrCreateSwapchain=&CreateTest;
    p_xrDestroySwapchain=&DestroyTest;
    p_xrEnumerateSwapchainImages=&ImagesTest;
    auto& limits=g_systemProps.graphicsProperties;
    limits.maxSwapchainImageWidth=limits.maxSwapchainImageHeight=8192;
    auto capture=[](bool right) {
        CHECK(AcquireStereoImage(0,eyeW,eyeH));
        g_stereoImage.written=1;
        if (right) {
            CHECK(AcquireStereoImage(1,eyeW,eyeH));
            g_stereoImage.written|=2;
        }
        CHECK(acquired==released+1);
    };
    expectJoined=true;
    for (int skip=0;skip<2;++skip) {
        SetCinemaMode(true);
        capture(true);
        g_projectedFilm[0]=g_projectedFilm[1]=true;
        Submit(true,true,1);
        if (skip) {
            capture(false);
            g_projectedFilm[1]=false;
            Submit(true,false,0);
            Submit(true,true,0); // one eye fell back to unprojected
        }
        g_projectedFilm[0]=g_projectedFilm[1]=false;
        SetCinemaMode(false);
        CHECK(g_resumePending);
        Submit(true,false,0);
        CHECK(g_resumePending);
        capture(true);
        Submit(true,true,1);
        CHECK(!g_resumePending);
    }
    gpu_capture::ready=false;
    capture(true);
    Submit(true,true,0);
    gpu_capture::ready=true;
    CHECK(acquired==6 && released==6);
    for (int step : {2,3,4,5,6,7,8,5,4}) {
        eyeW=step*960;
        eyeH=step*540;
        rightX=step<=4 ? eyeW : 0;
        rightY=step>4 && step<8 ? eyeH : 0;
        rightSlice=step==8 ? 1 : 0;
        capture(true);
        Submit(true,true,1);
        CHECK(!g_stereoImage.disabled && acquired==released);
        if(step==5) {
            stereo::SetCinema(true);
            SetCinemaMode(true);
            g_projectedFilm[0]=g_projectedFilm[1]=true;
            capture(true);
            Submit(true,true,1);
            g_projectedFilm[0]=g_projectedFilm[1]=false;
            stereo::SetCinema(false);
            SetCinemaMode(false);
            capture(false);
            CHECK(!AcquireStereoImage(1,3840,2160));
            Submit(true,false,0);
            capture(true);
            Submit(true,true,1);
        }
    }
    std::puts("PASS: all 7 resolution presets, 8192 cap, mid-pair resize and 63 mm through film and gameplay.");
    expectJoined=false;
    CHECK(!AcquireStereoImage(0,9000,2160) && g_stereoImage.disabled);
    Submit(false,false,0);
    expectJoined=true;
    capture(true);
    Submit(true,true,1);
    FrontPanel();
    expectJoined=false;
    DestroySwapchain(g_stereoImage.chain);
    g_stereoImage={};
    limits.maxSwapchainImageWidth=limits.maxSwapchainImageHeight=0;
    std::puts("PASS: one acquire/release for two SteamVR views, interrupted pair discarded, size fallback.");
    const float lens=.77f;
    CHECK(cull::FilmTangent(lens,4.6f,10,1,true)>=lens+.5f);
    CHECK(cull::FilmTangent(lens,4.6f,10,1,false)<1.1f);
    CHECK(cull::FilmTangent(lens,4.6f,0,1,true)==4.6f);
    g_hudSwapchain.handle=9; g_hudSwapchain.width=1920; g_hudSwapchain.height=1080;
    g_viewSpace=8; g_hudReady=true; g_hudTick=GetTickCount();
    Submit(true,true,3); // SteamVR separate-eye fallback
    testConfig.hudPosition=1; g_aimSpaces[1]=7;
    Submit(true,true,2);
    testConfig.hudPosition=0; g_aimSpaces[1]=XR_NULL_HANDLE;
    std::puts("PASS: SteamVR fallback keeps both HUD quads and wrist mode keeps its hand space.");
    g_steamVR=false;
    CHECK(!AcquireStereoImage(0,4800,2700));
    SetEyePoses(poses,false);
    Submit(true,true,3);
    g_hudTick-=301;
    Submit(true,true,1);
    g_hudReady=false; g_hudSwapchain={}; g_viewSpace=XR_NULL_HANDLE;
    std::puts("PASS: Virtual Desktop keeps both original HUD overlays and hides expired panels.");
    std::puts("PASS: SteamVR headset override at 66.3 mm, default 63 mm, VDXR still 63 mm.");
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
    SteamFilm();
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

// Deep Underground's double hatch, seen down the shaft as in the elevator cutscene:
// how often a pixel can't tell the upper copy from the lower (24-bit depth).
static double HatchFlicker(float lowerX,float from,float to)
{
    g=State{};
    Eyes();
    g.active=g.haveSceneProj=g.haveSceneView=true;
    g.sceneProj=Projection();
    g.sceneProj.m[2][2]=50000.f/49990.f;
    g.sceneProj.m[3][2]=-10.f*g.sceneProj.m[2][2];
    int wrong=0,total=0;
    for(float y=from;y>to;y-=37.3f) for(int e=0;e<2;++e) {
        g.eye=e;
        const float eye[]={-13200,y,2300};
        g.gameView=g.renderView=Mul(LevelCamera(eye,.3f,1),PitchUp(80));
        g.w2cDirty=true;
        const Mat4 w2c=Mul(g.gameView,g.sceneProj);
        const auto upper=Shader(Mul(Translation(-12500,-19200,0),w2c));
        const auto lower=Shader(Mul(Translation(lowerX,-19201,0),w2c));
        for(int i=0;i<40;++i) {
            const double x=-1100+13.7*i, z=1700+17.1*i;
            double c[4];
            for(int k=0;k<4;++k) c[k]=x*upper.m[0][k]+50*upper.m[1][k]+z*upper.m[2][k]+upper.m[3][k];
            if(c[3]<20) continue;
            const double near24=std::floor(Project(upper,x,50,z).z*16777215+.5);
            const double far24=std::floor(Project(lower,x-(lowerX+12500),50,z).z*16777215+.5);
            wrong+=near24>=far24;
            ++total;
        }
    }
    CHECK(total>1000);
    return 100.*wrong/total;
}

// The doubled wall panel behind the elevator, through the real upload path: how often a
// pixel can't tell the lower copy (Y 0) from the upper one (Y 800) where they overlap.
static double WallFlicker(double upperX,float from,float to)
{
    g=State{};
    Eyes();
    g.active=g.posesValid=g.haveSceneProj=g.haveSceneView=true;
    g.sceneProj=Projection();
    g.sceneProj.m[2][2]=50000.f/49990.f;
    g.sceneProj.m[3][2]=-10.f*g.sceneProj.m[2][2];
    int wrong=0,total=0;
    for(float y=from;y>to;y-=37.3f) for(int e=0;e<2;++e) {
        g.eye=e;
        const float eye[]={-12500,y,300};
        g.gameView=g.renderView=Mul(LevelCamera(eye,.3f,1),PitchUp(80));
        g.w2cDirty=true;
        const Mat4 w2c=Mul(g.gameView,g.sceneProj);
        Mat4 made[2];
        for(int copy=0;copy<2;++copy) {
            const auto send=Shader(Mul(copy?Translation(static_cast<float>(upperX),800,2400):Translation(-12500,0,2400),w2c));
            float scratch[16];
            const float* got=FilterVertexShaderConstants(0,&send.m[0][0],4,scratch,4);
            std::memcpy(&made[copy],got,sizeof(Mat4));
        }
        const auto lower=made[0],upper=made[1];
        for(int i=0;i<40;++i) {
            const double x=-1100+53.7*i, h=810+19.3*i;
            double c[4];
            for(int k=0;k<4;++k) c[k]=x*lower.m[0][k]+h*lower.m[1][k]+lower.m[3][k];
            if(c[3]<20) continue;
            const double front=std::floor(Project(lower,x,h,0).z*16777215+.5);
            const double back=std::floor(Project(upper,x-(upperX+12500),h-800,0).z*16777215+.5);
            wrong+=front>=back;
            ++total;
        }
    }
    CHECK(total>1000);
    return 100.*wrong/total;
}

static void Wall()
{
    const double before=WallFlicker(-12501.5,10000,3000), after=WallFlicker(-12500,10000,3000);
    std::printf("Elevator wall: %.1f%% of sampled pixels ambiguous before, %.1f%% after.\n",before,after);
    CHECK(before>20 && after==0);
    // Only the upper copy, only from above, and never as a jump.
    const double upper[]={-12500,800,2400,1},lower[]={-12500,0,2400,1},next[]={-12500,2400,2400,1},across[]={-12500,800,-2400,1};
    CHECK(hatch::WallPush(upper,6000)==hatch::kWallPush && !hatch::WallPush(upper,2400) && !hatch::WallPush(upper,1000));
    CHECK(!hatch::WallPush(lower,6000) && !hatch::WallPush(next,6000) && !hatch::WallPush(across,6000));
    for(double y=2000;y<6000;y+=5) CHECK(std::fabs(hatch::WallPush(upper,y+5)-hatch::WallPush(upper,y))<.06);
    // No gap opens at either end of the panel for a steep look down the wall.
    for(double slope=.5;slope<=35;slope+=.5) CHECK(1600-slope*hatch::kWallPush>800);
}

// The elevator film's clock: the lift falls 7.3 m/s and both eyes must see it in one place,
// while the film still runs at its real speed.
static void FilmClock()
{
    double worst[2]={},total[2]={},real=0;
    for(int fixed=0;fixed<2;++fixed) {
        pair_time::Clock clock;
        double at=0,left=0; real=0;
        for(int i=0;i<10000;++i) {
            const float t=i%97==0 ? .0004f : .0045f+.002f*float(i%5)/4;
            real+=t;
            at+=fixed ? clock.Step(t,i&1,pair_time::kFilmStep) : t;
            if(i&1) worst[fixed]=(std::max)(worst[fixed],(at-left)*730); else left=at;
        }
        total[fixed]=at+clock.carried;
    }
    std::printf("Elevator lift between the eyes: up to %.2f cm before, %.2f cm after.\n",worst[0],worst[1]);
    CHECK(worst[0]>3 && worst[1]<.2);
    CHECK(std::fabs(total[1]-real)<.02);
    pair_time::Clock clock;
    CHECK(clock.Step(.005f,true,pair_time::kFilmStep)>0);
    CHECK(clock.Step(2.f,false,pair_time::kFilmStep)==2.f && clock.carried==0);
    // The lift is measured once per pair, and the fixed pieces on its line don't count.
    g.watchLift=false; WatchLift(true);
    const double lift[]={-13200,8123.4,2400,1},moved[]={-13200,8119.4,2400,1},wall[]={-13200,800,2400,1};
    const auto frame=g_frameNo; const int eye=g.eye;
    g.eye=0; NoteLift(wall); CHECK(!g.liftSeen); NoteLift(lift);
    ++g_frameNo; g.eye=1; NoteLift(wall); NoteLift(moved); NoteLift(moved);
    CHECK(g.liftPairs==1 && std::fabs(g.liftWorst-4)<.001);
    WatchLift(false); g_frameNo=frame; g.eye=eye;
}

static void Hatch(const char* catwalks)
{
    Wall();
    FilmClock();
    const double before=HatchFlicker(-12501.5f,10000,-18900), after=HatchFlicker(-12500,10000,-18900);
    std::printf("Elevator hatch: %.1f%% of sampled pixels ambiguous before, %.1f%% after.\n",before,after);
    CHECK(before>20 && after==0);
    // Only the lower copy, and only from above.
    const double lower[]={-12500,-19201,0,1},upper[]={-12500,-19200,0,1},other[]={-12500,-19201,40,1};
    CHECK(hatch::Drop(lower,-10000)>0 && !hatch::Drop(lower,-19300) && !hatch::Drop(upper,-10000) && !hatch::Drop(other,-10000));
    // Run all six walkways through the actual clip reconstruction.
    g.cinema=true;
    for (int eye=0;eye<2;++eye) {
        g.eye=eye;
        g.w2cDirty=true;
        const auto basis=Mul(g.gameView,g.sceneProj);
        if (catwalks) {
            std::ifstream tiles(catwalks);
            unsigned counts[7]={},deck;
            float x,y,z;
            while (tiles>>deck>>x>>y>>z) {
                Shader(Mul(Translation(x,y,z),basis));
                CHECK(deck>=1 && deck<=6 && CatwalkDeck()==deck);
                ++counts[deck];
            }
            for (unsigned i=1;i<=6;++i) CHECK(counts[i]==(i==4 ? 28u : 20u));
        }
        Shader(Mul(Translation(-13100,-4800,1400),basis));
        CHECK(!CatwalkDeck());
    }
    if (catwalks) std::puts("PASS: both eyes identify all 128 retail floor pieces across six decks, excluding the shaft hatch.");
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
    Hatch(argc>2 ? argv[2] : nullptr);
    ScopeProjection();
    ScopeTracking();
    ScannerLook();
    ScannerMount();
    std::puts("PASS: world stability");
}
namespace vr::screen_overlay {
bool DrawCursor(IDirect3DDevice9*,IDirect3DSurface9*,float,float){return false;}
bool DrawPrompt(IDirect3DDevice9*,IDirect3DSurface9*,int,int,int,bool,float){return false;}
IDirect3DSurface9* ProjectFilm(IDirect3DDevice9*,IDirect3DSurface9*,const FilmScreen&){return nullptr;}
void OnDeviceReset(){}
}
