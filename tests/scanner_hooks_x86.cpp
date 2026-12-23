// Exercise the actual MSVC x86 detours with synthetic game frames. Never
// launch, patch, or execute any part of A51.exe here.
#include "../src/beam.cpp"
#include <cassert>
#include <cstdio>

static bool tracked = true;
static bool consoleSweep = false;
static uintptr_t currentWeapon = 1234;
namespace vr {
void LogWrite(LogLevel, const char*, ...) {}
namespace focus {
bool TerminalBeamTarget(float point[3])
{
    if (!consoleSweep) return false;
    const float target[]={26.f,40.f,80.f};
    std::memcpy(point,target,sizeof target);
    return true;
}
}
namespace gamestate {
bool PlayerHasControl() { return true; }
int HoldsScanner() { return 1; }
uintptr_t CurrentWeapon() { return currentWeapon; }
}
namespace stereo {
bool IsActive() { return tracked; }
bool GetHeadWorld(float p[3], float axes[3][3])
{
    p[0]=10; p[1]=4; p[2]=0;
    axes[2][0]=0; axes[2][1]=0; axes[2][2]=1;
    return tracked;
}
bool GetScannerTransform(D3DMATRIX* t)
{
    *t={};
    t->_11=t->_22=t->_33=t->_44=1;
    t->_41=17;
    return tracked;
}
bool GetScannerDeviceTransform(D3DMATRIX*) { return false; }
}
}

static float startPos[4], endPos[4], obj[32], nativePitch, restored;
static unsigned char frameData[64];
static int savedEax, savedCarry;
static float laserStart, laserEnd, glowPos, glowMatrix, glowAxis;

__declspec(naked) static void Resume() { __asm ret }

static unsigned char scannerData[0x800]{};
static float boxScale[]={.33f,.25f,0,99.f}, boxDepth=.41f;
__declspec(naked) static void SimulateBox()
{
    __asm {
        pushad
        mov esi,offset obj
        mov edx,offset scannerData
        add edx,750h
        mov ecx,offset boxScale
        movss xmm2,boxDepth
        fld1
        stc
        call boxHook
        movss [ecx+8],xmm2
        setc al
        movzx eax,al
        mov savedCarry,eax
        fstp restored
        popad
        ret
    }
}

static void CheckBox()
{
    boxOriginal=reinterpret_cast<void*>(&Resume);
    currentWeapon=reinterpret_cast<uintptr_t>(scannerData);
    const unsigned long long guid=0x94CA685BDCC96000ull;
    std::memcpy(scannerData+0x670,&guid,sizeof guid);
    std::memcpy(obj+2,&guid,sizeof guid);
    auto& type=*reinterpret_cast<int*>(scannerData+0x738);
    obj[21]=100.f; obj[25]=102.63f;
    for (int other : {2,3,4,5}) {
        type=other;
        SimulateBox();
        assert(boxScale[1]==.25f);
    }
    type=1;
    tracked=false; SimulateBox(); tracked=true;
    assert(boxScale[1]==.25f);
    scannerData[0x670]^=1; SimulateBox(); scannerData[0x670]^=1;
    assert(boxScale[1]==.25f);
    currentWeapon=1234; SimulateBox();
    assert(boxScale[1]==.25f);
    currentWeapon=reinterpret_cast<uintptr_t>(scannerData);
    SimulateBox();
    assert(savedCarry && restored==1 && std::fabs(boxScale[1]-.06f)<.00001f);
    assert(boxScale[0]==.33f && boxScale[2]==boxDepth && boxScale[3]==99.f);
    assert(obj[21]==100.f && obj[25]==102.63f);
    obj[25]=107.36f; boxScale[1]=.25f; SimulateBox();
    assert(std::fabs(boxScale[1]-.0936f)<.00001f);
    obj[25]=135.f; boxScale[1]=.35f; SimulateBox();
    assert(boxScale[1]==.35f && !faults);
    std::puts("PASS: retail blue FX scale, collectible only, matching weapon and GUID, X/Z, x87, SSE and flags preserved.");
}

// CALL supplies a dummy return address at offset 0. The intercepted
// routine's ESP+18h is therefore ESP+14h in the test before CALL.
__declspec(naked) static void Simulate()
{
    __asm
    {
        pushad
        sub esp,128
        xor eax,eax
        mov edi,esp
        mov ecx,32
        rep stosd
        mov ebp,offset frameData
        mov eax,offset endPos
        mov [ebp+18h],eax
        mov esi,offset obj
        mov ebx,offset startPos
        mov dword ptr [esp+14h],43960000h  // 300
        mov dword ptr [esp+18h],3d800000h  // .0625
        mov dword ptr [esp+1Ch],41200000h  // 10
        mov dword ptr [esp+20h],40800000h  // 4
        mov dword ptr [esp+24h],42c80000h  // 100
        fld1
        mov eax,31337
        stc
        call aimHook
        mov savedEax,eax
        setc al
        movzx eax,al
        mov savedCarry,eax
        fstp restored
        fld1
        call pitchHook
        fstp nativePitch
        mov ebx,1234
        mov dword ptr [esp+14h],1
        mov dword ptr [esp+2ch],3f800000h
        mov dword ptr [esp+3ch],40000000h
        call firstHook
        call secondHook
        mov eax,[esp+2ch]
        mov laserStart,eax
        mov eax,[esp+3ch]
        mov laserEnd,eax
        xor eax,eax
        mov edi,esp
        mov ecx,32
        rep stosd
        mov dword ptr [esp+2ch],3f800000h
        call glowHook
        mov eax,[esp+0ch]
        mov glowPos,eax
        mov eax,[esp+5ch]
        mov glowMatrix,eax
        mov eax,[esp+2ch]
        mov glowAxis,eax
        add esp,128
        popad
        ret
    }
}

int main()
{
    // The yellow-dot pass uses the retail collision scratch address relative
    // to the image. Give it a harmless private page in this synthetic process.
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const auto address=reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr))+kCollision0-0x400000;
    const auto page=address-address%info.dwAllocationGranularity;
    void* scratch=VirtualAlloc(reinterpret_cast<void*>(page),info.dwAllocationGranularity,
                               MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    assert(scratch);
    running=true;
    aimOriginal=firstOriginal=secondOriginal=glowOriginal=pitchOriginal=reinterpret_cast<void*>(&Resume);
    obj[20]=5; obj[21]=0; obj[22]=90;
    obj[24]=15; obj[25]=8; obj[26]=110;
    Simulate();
    assert(savedEax==31337 && savedCarry && restored==1);
    assert(startPos[0]==10 && startPos[1]==4 && endPos[2]==300 && direct==1);
    assert(nativePitch==0 && laserStart==18 && laserEnd==2);
    assert(glowPos==17 && glowMatrix==17 && glowAxis==1 && !faults);
    consoleSweep=true;
    Simulate();
    assert(laserStart==18 && laserEnd==26 && !faults);
    consoleSweep=false;
    tracked=false;
    startPos[0]=77;
    Simulate();
    assert(startPos[0]==77 && nativePitch==1 && laserStart==1 && laserEnd==2);
    assert(glowPos==0 && glowMatrix==0 && glowAxis==1 && !faults);
    // A scan that outlasts the 48-draw corner sweep. Native hits are at x=100..108;
    // after the sweep the game returns its own aim, far to the side (x=-900).
    tracked=true; sweepKnown=true;
    for (int scan=0;scan<2;++scan) {
        alignas(16) static unsigned char stack[256];
        static unsigned char weapon[0x800];
        int index=0, times=0, strays=0;
        g_loreTick=0;
        for (int draw=0;draw<200;++draw) {
            const bool stray=index>=24;
            strays+=stray;
            const float x=stray ? -900.f : 100.f+index%8;
            if (!stray) {
                if (index%4==3) { if (++times<2) index-=3; else { ++index; times=0; } }
                else ++index;
            }
            const float native[3]={x,5.f,60.f};
            std::memcpy(stack+0x40,native,sizeof native);
            *reinterpret_cast<int*>(stack+0x18)=1;
            *reinterpret_cast<int*>(weapon+0x720)=index;
            float* end=reinterpret_cast<float*>(stack+0x40);
            KeepSweepOnObject(end,reinterpret_cast<uintptr_t>(weapon));
            assert(end[0]>=100.f && end[0]<108.f);
            if (!stray) assert(end[0]==x);
        }
        assert(strays==152 && *reinterpret_cast<int*>(weapon+0x720)==24);
    }
    assert(sweepsKept==304);
    CheckBox();
    std::puts("A long scan keeps the main laser on the object after the 48-draw sweep.");
    assert(VirtualFree(scratch,0,MEM_RELEASE));
    std::puts("All six scanner detours passed with simulated x86 frames and tracking loss.");
}
