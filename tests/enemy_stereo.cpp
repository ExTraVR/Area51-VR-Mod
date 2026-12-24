// Exercise the retail checks on disk and the real x86 adapters on local
// fixture functions. No game code is executed or changed by this test.
#include <windows.h>
#include <d3d9.h>
#include <wrl/client.h>
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <vector>

static unsigned testPip;
static unsigned seenPlayer,seenFaction;
__declspec(naked) static void TestFaction()
{
    __asm {
        mov seenPlayer,ecx
        mov seenFaction,eax
        cmp eax,400h
        sete al
        movzx eax,al
        ret
    }
}
#include "../build/enemy-stereo.inl"
namespace vr {
void LogWrite(LogLevel,const char* format,...)
{
    if (!std::strstr(format,"NPC death animation")) return;
    va_list args;
    va_start(args,format);
    std::vprintf(format,args);
    va_end(args);
    std::puts("");
}
const Config& GetConfig() { static Config c; return c; }
}
using namespace vr::enemy_stereo;

struct Actor {
    unsigned data[336]{};
    void Init(uint64_t guid,unsigned faction) {
        data[4/4]=0x10000;
        std::memcpy(data+2,&guid,8);
        data[0xAC/4]=faction;
    }
};
static Actor one,two,ally,dying,corpse,player,rider;
static unsigned model[2]={0,42};
alignas(16) static float bones[2][16];
static float distortion[3]={1,2,3};
static unsigned ambient=0xAABBCCDD,flags=0x10,lod=3,count=2;
static uintptr_t actorPtr,skinPtr=uintptr_t(model),bonePtr=uintptr_t(bones);
static unsigned draws,seenColor,seenFlags,seenLod,seenXmm,seenCarry;
static uintptr_t seenBones,seenNormal;
static bool useCloak;
static uintptr_t bodyReturn=kCorpseReturn;

// Same first instructions as the hooked sites. The return from
// PoseSite accounts for one additional DWORD on the caller's stack.
__declspec(naked) static void PoseSite()
{
    __asm {
        mov edi,eax
        test edi,edi
        mov [esp+10h],edi
        ret
    }
}
__declspec(naked) static void ReceiveSkin()
{
    __asm {
        setc byte ptr [seenCarry]
        movd seenXmm,xmm2
        inc draws
        mov edx,[eax]
        mov seenColor,edx
        mov edx,[esp+4]
        mov seenBones,edx
        mov edx,[esp+8]
        mov seenFlags,edx
        mov edx,[esp+12]
        mov seenLod,edx
        ret 16
    }
}
__declspec(naked) static void ReceiveCloak()
{
    __asm {
        inc draws
        mov edx,[ecx]
        mov seenColor,edx
        mov edx,[esp+8]
        mov seenBones,edx
        mov edx,[esp+12]
        mov seenFlags,edx
        mov edx,[esp+16]
        mov seenLod,edx
        mov edx,[esp+24]
        mov seenNormal,edx
        ret 24
    }
}
__declspec(naked) static void SkinSite()
{
    __asm {
        call ReceiveSkin
        popad
        ret
    }
}
__declspec(naked) static void CloakSite()
{
    __asm {
        call ReceiveCloak
        popad
        ret
    }
}
// Reproduce physics_inst::Render's saved ESI, locals and arguments. The
// caller PC is a data marker only. Never return to an address in the game.
__declspec(naked) static void RagdollSite()
{
    __asm {
        call ReceiveSkin
        pop esi
        add esp,24
        popad
        ret
    }
}
__declspec(naked) static void RunRagdoll()
{
    __asm {
        pushad
        mov esi,actorPtr
        lea edi,[esi+0D0h]
        push ambient
        push flags
        push bodyReturn
        sub esp,0Ch
        push esi
        lea esi,[edi+0A4h]
        mov eax,count
        mov [esp+4],eax
        mov edx,lod
        mov [esp+8],edx
        xor ecx,ecx
        mov [esp+0Ch],ecx
        push ecx
        push edx
        push flags
        push bonePtr
        lea eax,[esp+28h]
        movd xmm2,lod
        stc
        jmp RagdollSite
    }
}
__declspec(naked) static void Run()
{
    __asm {
        pushad
        sub esp,32
        mov eax,count
        mov [esp+10h],eax
        mov ebx,actorPtr
        mov eax,bonePtr
        call PoseSite
        add esp,32
        mov esi,skinPtr
        cmp useCloak,0
        jne distorted
        push 0
        push lod
        push flags
        push edi
        lea eax,ambient
        movd xmm2,lod
        stc
        jmp SkinSite
    distorted:
        lea eax,distortion
        push eax
        push 0
        push lod
        push flags
        push edi
        push esi
        lea ecx,ambient
        jmp CloakSite
    }
}
// skin_prop_surface::OnRender: matrices in EDI, count at esp+18h, skin at +80.
__declspec(naked) static void PropPoseSite()
{
    __asm {
        lea eax,[esp+18h]
        mov ecx,ebx
        ret
    }
}
__declspec(naked) static void PropSite()
{
    __asm {
        call ReceiveSkin
        nop
        popad
        ret
    }
}
__declspec(naked) static void RunProp()
{
    __asm {
        pushad
        sub esp,32
        mov eax,count
        mov [esp+14h],eax
        mov ebx,actorPtr
        mov edi,bonePtr
        call PropPoseSite
        add esp,32
        lea esi,[ebx+80h]
        push 0
        push lod
        push flags
        push edi
        lea eax,ambient
        movd xmm2,lod
        stc
        jmp PropSite
    }
}
static uintptr_t Draw(Actor& actor,bool cloak=false)
{
    const unsigned before=draws;
    useCloak=cloak;
    actorPtr=uintptr_t(&actor);
    seenCarry=seenXmm=0;
    if (&actor==&corpse) RunRagdoll();
    else if (&actor==&rider) RunProp();
    else Run();
    assert(draws==before+1 && seenLod==lod);
    if (!cloak) assert(seenCarry==1 && seenXmm==lod);
    return seenBones;
}
static void Start(unsigned frame=100) { BeginEye(0,frame,777,uintptr_t(&player)); }
static void Right(unsigned frame=101) { BeginEye(1,frame,777,uintptr_t(&player)); }

struct Loco {
    unsigned data[0x6F0/4+1]{};
    void Set(Actor& actor,unsigned type,float frame) {
        actor.data[0x46C/4]=uintptr_t(data);
        actor.data[0xCC/4]=type;
        data[0x6F0/4]=1;
        data[0xD4/4]=36;
        std::memcpy(data+0xD8/4,&frame,sizeof frame);
    }
};
static Loco friendlyRig,enemyRig;

static void CheckDeathDetection()
{
    ally.Init(3,0x200);
    friendlyRig.Set(ally,3,4.f);
    enemyRig.Set(one,0,10.f);
    // This is the case the old counter missed: +C4 is still zero for
    // both factions. Reorder the right eye and advance the live frames.
    watchDeaths=true;
    Start();
    auto a=Draw(ally);
    auto b=Draw(one,true);
    assert(deaths[FriendlyClip].left==1 && deaths[EnemyClip].left==1);
    assert(!deaths[FriendlyClip].replayed && !deaths[EnemyClip].replayed);
    friendlyRig.Set(ally,3,5.f);
    enemyRig.Set(one,0,11.f);
    Right();
    assert(a!=bonePtr && b!=bonePtr && Draw(one,true)==b && Draw(ally)==a);
    assert(deaths[FriendlyClip].replayed==1 && deaths[EnemyClip].replayed==1);

    // The first live pose must not be reported as a paired death if the
    // clip only starts in the right eye. Rendering itself stays unchanged.
    friendlyRig.data[0x6F0/4]=2;
    Start(); a=Draw(ally); Right(); friendlyRig.Set(ally,3,0.f);
    assert(a!=bonePtr && Draw(ally)==a && deaths[FriendlyClip].unconfirmed==1);
    Start(); a=Draw(ally); Right(); friendlyRig.Set(ally,0,1.f);
    assert(Draw(ally)==a && deaths[FriendlyClip].unconfirmed==2);
    Start(); Draw(one); Right(); ++lod; assert(Draw(one)==bonePtr); --lod;
    assert(deaths[EnemyClip].unconfirmed==1 && deaths[EnemyClip].replayed==1);
    Start(); Draw(one); Reset(); Right(); assert(Draw(one)==bonePtr);
    assert(deaths[EnemyClip].replayed==1);

    auto replay=[](Actor& actor) {
        Start(); auto saved=Draw(actor); Right();
        assert(saved!=bonePtr && Draw(actor)==saved);
    };
    // The late actor flag alone is not evidence of a playing animation.
    replay(dying);
    replay(corpse);
    for (unsigned type : {1u,2u,4u}) {
        enemyRig.Set(one,type,7.f);
        replay(one);
    }
    enemyRig.Set(one,0,36.f); replay(one);
    enemyRig.Set(one,0,8.f);
    one.data[0xD0/4]=6; replay(one); one.data[0xD0/4]=0;
    assert(deaths[EnemyClip].replayed==1 && invalidFrames==2);
    ally.data[0xAC/4]=0x80; replay(ally); ally.data[0xAC/4]=0x200;
    assert(deaths[OtherClip].replayed==1 && deaths[FriendlyClip].replayed==1);
    one.data[0xC4/4]=1; one.data[1]=0; replay(one);
    one.data[0xC4/4]=0; one.data[1]=0x10000;
    assert(deaths[EnemyClip].replayed==2);
    const unsigned faults=stats.fault;
    one.data[0x46C/4]=1;
    replay(one);
    assert(deathReadFaults==2 && stats.fault==faults && deaths[EnemyClip].replayed==2);
    watchDeaths=false;
    replay(one);
    assert(deathReadFaults==2);
    watchDeaths=true;
    enemyRig.Set(one,0,9.f);
    replay(one);
    assert(deaths[EnemyClip].replayed==3 && deaths[FriendlyClip].replayed==1);
    LogStats();
    puts("PASS death clips by faction, late flag, transition, unmatched eye, neutral, instant ragdoll and isolated read failure.");
}

// Render simple geometry with the matrices actually supplied by the adapters.
// All four models move between passes. Only the per-eye view should change.
static void RenderCheck()
{
    using Microsoft::WRL::ComPtr;
    HWND window=CreateWindowW(L"STATIC",L"Enemy stereo fixture",WS_POPUP,0,0,320,180,nullptr,nullptr,nullptr,nullptr);
    assert(window);
    WCHAR path[MAX_PATH];
    assert(GetFullPathNameW(L"..\\Area 51 Game\\AREA-51\\d3d9_dxvk.dll",MAX_PATH,path,nullptr));
    HMODULE dxvk=LoadLibraryW(path);
    assert(dxvk);
    auto create=reinterpret_cast<decltype(&Direct3DCreate9)>(GetProcAddress(dxvk,"Direct3DCreate9"));
    assert(create);
    ComPtr<IDirect3D9> api;
    api.Attach(create(D3D_SDK_VERSION));
    assert(api);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed=TRUE; pp.SwapEffect=D3DSWAPEFFECT_DISCARD; pp.hDeviceWindow=window;
    pp.BackBufferWidth=320; pp.BackBufferHeight=180; pp.BackBufferFormat=D3DFMT_A8R8G8B8;
    pp.EnableAutoDepthStencil=TRUE; pp.AutoDepthStencilFormat=D3DFMT_D16;
    ComPtr<IDirect3DDevice9> d;
    assert(SUCCEEDED(api->CreateDevice(0,D3DDEVTYPE_HAL,window,D3DCREATE_HARDWARE_VERTEXPROCESSING,&pp,&d)));
    ComPtr<IDirect3DSurface9> target,readback;
    assert(SUCCEEDED(d->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&target)));
    assert(SUCCEEDED(d->CreateOffscreenPlainSurface(320,180,pp.BackBufferFormat,D3DPOOL_SYSTEMMEM,&readback,nullptr)));
    assert(SUCCEEDED(d->SetRenderState(D3DRS_LIGHTING,FALSE)));
    assert(SUCCEEDED(d->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE)));
    assert(SUCCEEDED(d->SetRenderState(D3DRS_ZENABLE,D3DZB_TRUE)));
    assert(SUCCEEDED(d->SetFVF(D3DFVF_XYZ|D3DFVF_DIFFUSE)));
    auto identity=[]() {D3DMATRIX m{}; m._11=m._22=m._33=m._44=1; return m;};
    D3DMATRIX proj=identity();
    proj._33=10.f/9.9f; proj._43=-proj._33*.1f;
    proj._34=1; proj._44=0;
    assert(SUCCEEDED(d->SetTransform(D3DTS_PROJECTION,&proj)));
    struct Vertex { float x,y,z; DWORD rgb; };
    auto quad=[&](const D3DMATRIX& matrix,float w,float h,DWORD color) {
        const Vertex v[]={{-w,-h,0,color},{-w,h,0,color},{w,-h,0,color},{w,h,0,color}};
        assert(SUCCEEDED(d->SetTransform(D3DTS_WORLD,&matrix)));
        assert(SUCCEEDED(d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,v,sizeof(Vertex))));
    };
    auto actorQuad=[&](Actor& actor,float x,float y,DWORD color) {
        auto matrix=identity();
        matrix._41=x; matrix._42=y; matrix._43=2.f;
        std::memcpy(bones,&matrix,sizeof matrix);
        const auto submission=Draw(actor);
        std::memcpy(&matrix,reinterpret_cast<const void*>(submission),sizeof matrix);
        quad(matrix,.25f,.25f,color);
    };
    int enemyX[2]{},allyX[2]{},dyingX[2]{},bodyX[2]{};
    const unsigned friendlyBefore=deaths[FriendlyClip].replayed,enemyBefore=deaths[EnemyClip].replayed;
    for (int eye=0;eye<2;++eye) {
        if (eye) Right(); else Start();
        friendlyRig.Set(ally,3,4.f+eye);
        enemyRig.Set(one,0,10.f+eye);
        auto view=identity();
        view._41=eye ? -.05f : .05f;
        assert(SUCCEEDED(d->SetTransform(D3DTS_VIEW,&view)));
        assert(SUCCEEDED(d->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xff000000,1.f,0)));
        assert(SUCCEEDED(d->BeginScene()));
        auto wall=identity(); wall._43=1;
        quad(wall,.025f,.05f,0xff00ff00);
        actorQuad(one,eye ? 1.f : 0.f,0,0xffff0000);
        actorQuad(ally,eye ? .5f : -.5f,-1.f,0xff0000ff);
        actorQuad(dying,eye ? -.25f : -.75f,1.f,0xffffff00);
        actorQuad(corpse,eye ? .25f : .75f,1.f,0xff00ffff);
        assert(SUCCEEDED(d->EndScene()));
        assert(SUCCEEDED(d->GetRenderTargetData(target.Get(),readback.Get())));
        D3DLOCKED_RECT locked{};
        assert(SUCCEEDED(readback->LockRect(&locked,nullptr,D3DLOCK_READONLY)));
        auto pixel=[&](int x,int y) {return reinterpret_cast<const DWORD*>(static_cast<BYTE*>(locked.pBits)+y*locked.Pitch)[x];};
        int red=0,blue=0,yellow=0,cyan=0;
        for (int x=0;x<320;++x) {
            if (pixel(x,83)==0xffff0000) { ++red; enemyX[eye]+=x; }
            if (pixel(x,135)==0xff0000ff) { ++blue; allyX[eye]+=x; }
            if (pixel(x,45)==0xffffff00) { ++yellow; dyingX[eye]+=x; }
            if (pixel(x,45)==0xff00ffff) { ++cyan; bodyX[eye]+=x; }
        }
        assert(red==40 && blue==40 && yellow==40 && cyan==40);
        enemyX[eye]/=red; allyX[eye]/=blue;
        dyingX[eye]/=yellow; bodyX[eye]/=cyan;
        assert(pixel(eye ? 152 : 168,90)==0xff00ff00); // near wall wins against later draw
        assert(pixel(eye ? 166 : 154,90)==0xffff0000);
        assert(pixel(236,90)==0xff000000); // no second copy at the newer enemy position
        assert(SUCCEEDED(readback->UnlockRect()));
    }
    assert(enemyX[0]-enemyX[1]==8 && allyX[0]-allyX[1]==8);
    assert(dyingX[0]-dyingX[1]==8 && bodyX[0]-bodyX[1]==8);
    assert(deaths[FriendlyClip].replayed==friendlyBefore+1 && deaths[EnemyClip].replayed==enemyBefore+1);
    puts("PASS DXVK enemy and friendly death clips, dead actor and ragdoll each have 8 px disparity, wall occlusion and no duplicates.");
    target.Reset(); readback.Reset(); d.Reset(); api.Reset();
    DestroyWindow(window);
}

int main(int argc,char** argv)
{
    assert(argc==2 || argc==3);
    std::ifstream file(argv[1],std::ios::binary);
    std::vector<unsigned char> image((std::istreambuf_iterator<char>(file)),{});
    assert(image.size()>0x300000 && Retail(image.data()));
    for (auto va:{kPose,kSkin,kCloak,uintptr_t(0x4F6A2F),uintptr_t(0x4B67B0),uintptr_t(0x4FBE95),
                  uintptr_t(0x4F7901),uintptr_t(0x4F79F9),uintptr_t(0x46042C)}) {
        image[va-kBase]^=1;
        assert(!Retail(image.data()));
        image[va-kBase]^=1;
    }
    assert(RagdollLayout(image.data()));
    for (auto va:{kRagdoll,kCorpseReturn,uintptr_t(0x4F7D1A),uintptr_t(0x4526BB),uintptr_t(0x452988),
                  uintptr_t(0x53E0EB),uintptr_t(0x540EF3),uintptr_t(0x452EAD),uintptr_t(0x540119),
                  uintptr_t(0x5406F6),uintptr_t(0x57A68B)}) {
        image[va-kBase]^=1;
        assert(!RagdollLayout(image.data()) && Retail(image.data()));
        image[va-kBase]^=1;
    }
    assert(PropLayout(image.data()));
    for (auto va:{kPropPose,kProp,uintptr_t(0x4C5DDB),uintptr_t(0x4C5E0B),uintptr_t(0x4C5E19)}) {
        image[va-kBase]^=1;
        assert(!PropLayout(image.data()) && Retail(image.data()) && RagdollLayout(image.data()));
        image[va-kBase]^=1;
    }
    assert(DeathLayout(image.data()));
    for (auto va:{0x56ED5F,0x56ED6A,0x5247E0,0x5248E0,0x4F7B5B,0x56EDF1,0x56EE1D,
                  0x56EE24,0x56EE58,0x56FA43,0x56F89A,0x56F0C0,0x55A697,0x4B6817}) {
        image[va-kBase]^=1;
        assert(!DeathLayout(image.data()) && Retail(image.data()) && RagdollLayout(image.data()));
        image[va-kBase]^=1;
    }
    puts("PASS retail actor, ragdoll and death animation signatures. Altered bytes rejected independently.");
    assert(MH_Initialize()==MH_OK);
    assert(MH_CreateHook(&PoseSite,&AtPose,&poseNext)==MH_OK);
    assert(MH_CreateHook(&SkinSite,&AtSkin,&skinNext)==MH_OK);
    assert(MH_CreateHook(&CloakSite,&AtCloak,&cloakNext)==MH_OK);
    assert(MH_CreateHook(&RagdollSite,&AtRagdoll,&ragdollNext)==MH_OK);
    assert(MH_CreateHook(&PropPoseSite,&AtPropPose,&propPoseNext)==MH_OK);
    assert(MH_CreateHook(&PropSite,&AtProp,&propNext)==MH_OK);
    assert(MH_EnableHook(MH_ALL_HOOKS)==MH_OK);
    renderThread=GetCurrentThreadId();
    one.Init(0x123400000001ull,0x400);
    two.Init(0x432100000001ull,0x400);
    ally.Init(3,0x80);
    player.Init(4,0x400);
    dying.Init(5,0x80);
    dying.data[0xC4/4]=1;
    corpse.Init(6,0);
    corpse.data[1]=0;
    corpse.data[0xD0/4]=0x11;
    corpse.data[0x178/4]=77;
    assert(Draw(one)==bonePtr);
    Start();
    assert(Draw(player)==bonePtr);
    one.data[0xC4/4]=2; assert(Draw(one)==bonePtr); one.data[0xC4/4]=0;
    one.data[1]=0; assert(Draw(one)==bonePtr); one.data[1]=0x10000;
    one.data[1]|=0x200; assert(Draw(one)==bonePtr); one.data[1]=0x10000;
    dying.data[1]=0x200; assert(Draw(dying)==bonePtr); dying.data[1]=0;
    testPip=1; assert(Draw(one)==bonePtr && Draw(ally)==bonePtr && Draw(corpse)==bonePtr); testPip=0;
    count=0; assert(Draw(one)==bonePtr && Draw(corpse)==bonePtr);
    count=257; assert(Draw(one)==bonePtr && Draw(corpse)==bonePtr); count=2;
    ++bodyReturn; assert(Draw(corpse)==bonePtr); --bodyReturn;
    corpse.data[0xD0/4]=1; assert(Draw(corpse)==bonePtr); corpse.data[0xD0/4]=0x11;
    player.data[0xD0/4]=6; assert(Draw(corpse)==bonePtr); player.data[0xD0/4]=0;
    corpse.data[1]=0x200; assert(Draw(corpse)==bonePtr); corpse.data[1]=0;
    assert(pair.used==0 && stats.invalidBody==3);
    puts("PASS player and own body, placed bodies, foreign caller, destroyed, invalid, monitor and inactive exclusions.");

    bones[0][12]=20.f;
    bones[1][13]=45.f;
    auto first=Draw(one);
    assert(seenPlayer==uintptr_t(&player) && seenFaction==0x400);
    assert(first!=bonePtr && first%16==0 && !std::memcmp((void*)first,bones,sizeof bones));
    assert(Draw(one)==bonePtr); // duplicate
    bones[0][12]=120.f;
    auto second=Draw(two,true);
    assert(second!=first && second!=bonePtr && seenNormal!=uintptr_t(distortion));
    distortion[1]=17.f;
    bones[0][12]=900.f;
    ambient=0xFF;
    flags=0x60;
    Right();
    assert(Draw(two,true)==second && ((float*)seenNormal)[1]==2.f && ((float*)second)[12]==120.f);
    assert(Draw(one)==first && seenFlags==0x50 && seenColor==0xAABBCCDD);
    assert(((float*)first)[12]==20.f && bones[0][12]==900.f && ambient==0xFF && flags==0x60);
    assert(Draw(one)==bonePtr && stats.first==2 && stats.second==2);
    puts("PASS actual x86 skin and cloak calls, flags, XMM, reordered actors, immutable matrices, clipping and one native draw per invocation.");

    Start(); Draw(one); Right(); one.data[0xAC/4]=0x80; assert(Draw(one)==bonePtr); one.data[0xAC/4]=0x400;
    Start(); Draw(one); Right(); one.data[0x524/4]=0x800;
    assert(Draw(one)==bonePtr && seenFaction==0x20000); one.data[0x524/4]=0;
    Start(); Draw(one); Right(); one.data[0xC4/4]=1; assert(Draw(one)==bonePtr); one.data[0xC4/4]=0;
    Start(); Draw(one); Right(); one.data[3]++; assert(Draw(one)==bonePtr); one.data[3]--;
    Start(); Draw(one); Right(); model[1]++; assert(Draw(one)==bonePtr); model[1]--;
    Start(); Draw(one); Right(); count=1; assert(Draw(one)==bonePtr); count=2;
    Start(); Draw(one); Right(); lod++; assert(Draw(one)==bonePtr); lod--;
    Start(); Draw(one); Right(); assert(Draw(one,true)==bonePtr && Draw(two)==bonePtr);
    Start(); Draw(one); Right(102); assert(Draw(one)==bonePtr);
    Start(); Draw(one); BeginEye(1,101,778,uintptr_t(&player)); assert(Draw(one)==bonePtr);
    Start(); Draw(one); BeginEye(1,101,777,uintptr_t(&two)); assert(Draw(one)==bonePtr);
    Start(); Draw(one); Reset(); Right(); assert(Draw(one)==bonePtr);
    Start(); Draw(one); Start(102); Right(103); assert(Draw(one)==bonePtr);
    assert(stats.second==2);
    puts("PASS no replay across death, allegiance, GUID, model, LOD, cloak, missing eye, display time, player or reset changes.");
    Start();
    bones[0][12]=30.f;
    auto friendly=Draw(ally);
    bones[0][12]=40.f;
    auto fall=Draw(dying);
    bones[0][12]=50.f;
    flags=0x20; ambient=0x77AABBCC;
    auto body=Draw(corpse);
    assert(friendly!=bonePtr && fall!=bonePtr && body!=bonePtr && body%16==0);
    assert(Draw(corpse)==bonePtr);
    Right();
    bones[0][12]=60.f;
    flags=0x40; ambient=0x12;
    assert(Draw(corpse)==body && seenFlags==0x60 && seenColor==0x77AABBCC);
    assert(Draw(corpse)==bonePtr && ((float*)body)[12]==50.f);
    assert(Draw(dying)==fall && ((float*)fall)[12]==40.f);
    assert(Draw(ally)==friendly && ((float*)friendly)[12]==30.f && bones[0][12]==60.f);
    assert(stats.replays[Enemy]==2 && stats.replays[NonHostile]==1 &&
           stats.replays[Dying]==1 && stats.replays[Fallen]==1);
    Start();
    one.data[0xC4/4]=1;
    auto enemyDeath=Draw(one,true);
    auto allyCloak=Draw(ally,true);
    Right();
    one.data[1]=0; // death clears ATTR_LIVING
    assert(enemyDeath!=bonePtr && Draw(one,true)==enemyDeath);
    assert(allyCloak!=bonePtr && Draw(ally,true)==allyCloak);
    one.data[0xC4/4]=0; one.data[1]=0x10000;
    Start(); Draw(dying); Right(); assert(Draw(corpse)==bonePtr); // new object, no inherited pose
    Start(); Draw(corpse); Right(); ++corpse.data[3]; assert(Draw(corpse)==bonePtr); --corpse.data[3];
    Start(); Draw(corpse); Right(); ++corpse.data[0x178/4]; assert(Draw(corpse)==bonePtr); --corpse.data[0x178/4];
    Start(); Draw(corpse); Right(); count=1; assert(Draw(corpse)==bonePtr); count=2;
    Start(); Draw(corpse); Right(); ++lod; assert(Draw(corpse)==bonePtr); --lod;
    assert(stats.second==7);
    puts("PASS friendly and cloaked NPCs, death with and without living bit, ragdoll fade, identity and transition checks.");
    Start();
    for (unsigned n=0;n<kMaxActors;++n) { one.data[2]=1+n; assert(Draw(one)!=bonePtr); }
    one.data[2]=999;
    assert(Draw(one)==bonePtr && stats.full==1);
    Start();
    bonePtr=1;
    assert(Draw(one)==1 && pair.eye==-1 && stats.fault==1);
    Start();
    assert(Draw(corpse)==1 && pair.eye==-1 && stats.fault==2);
    bonePtr=uintptr_t(bones);
    for (unsigned i=0;i<1000;++i) {
        Start(2*i);
        auto p=Draw(one);
        Right(2*i+1);
        assert(p!=bonePtr && Draw(one)==p);
    }
    assert(stats.second==1007 && stats.fault==2);
    CheckDeathDetection();
    {
        // The elevator team, and nobody else drawn by the same routine.
        const unsigned before=stats.replays[Rider];
        for (auto id:kRiders) {
            rider.Init(id,0);
            rider.data[1]=0;
            Start();
            bones[0][12]=70.f; ambient=0x11223344; flags=0x10;
            const auto pose=Draw(rider);
            assert(pose!=bonePtr);
            Right();
            bones[0][12]=80.f; ambient=0x55; flags=0x40;
            assert(Draw(rider)==pose && ((float*)pose)[12]==70.f && seenColor==0x11223344 && seenFlags==0x50);
            assert(Draw(rider)==bonePtr);
        }
        assert(stats.replays[Rider]==before+4 && ridersPaired==0xF);
        Start(); Draw(rider); Right(); ++lod; assert(Draw(rider)==bonePtr); --lod;
        Start(); Draw(rider); Right(); count=1; assert(Draw(rider)==bonePtr); count=2;
        Start(); testPip=1; assert(Draw(rider)==bonePtr); testPip=0;
        rider.data[2]^=0x100;
        Start(); assert(Draw(rider)==bonePtr && !pair.used); Right(); assert(Draw(rider)==bonePtr);
        Reset(); assert(Draw(rider)==bonePtr);
        puts("PASS elevator team replayed in the right eye with its light, crowds and other props untouched.");
    }
    if (argc==3) RenderCheck();
    assert(MH_Uninitialize()==MH_OK);
    puts("PASS cache limit, unreadable matrices, recovery, 1000 consecutive stereo pairs.");
}
