// Exercise the release build's x86 calling conventions with local stubs.
#include <initializer_list>
#include <cassert>
#include <cstdio>
#include "../src/rescue.hpp"
namespace vr::smoke {
static uintptr_t buffer=0;
static unsigned door[160],requested,actorPointer,steps,kind,mgr,shots,nativeShots,itemPtr,hit;
static bool jammed,fail;
__declspec(naked) void setOpenStub(){
    __asm {
        mov actorPointer,eax
        mov requested,ecx
        ret
    }
}
__declspec(noinline) void __fastcall tickStub(uintptr_t p,uintptr_t,float dt) {
    assert(p==uintptr_t(door) && actorPointer==p && requested==7);
    assert(door[0x264/4]&8);
    ++steps;
    if(fail) RaiseException(1001,0,0,nullptr);
    if(steps==8 && !jammed) door[0x1E8/4]=7;
    assert(dt==(steps>8 && !jammed ? .01f:.05f));
}
void __stdcall checkTrace(float fade,const float* a,const float* b,const unsigned* rgba) {
    assert(kind==0 && mgr==0x9165D0);
    assert(fade==.18f && *rgba==0xffffd898);
    assert(!(uintptr_t(a)&15) && !(uintptr_t(b)&15));
    assert(a[0]==-16940.f && a[1]==460.f && a[2]==27750.f && a[3]==1.f);
    assert(b[0]==-14600.f && b[1]==420.f && b[2]==27400.f && b[3]==1.f);
    ++shots;
}
__declspec(naked) void tracerStub(){
    __asm {
        mov kind,ecx
        mov mgr,esi
        xorps xmm0,xmm0
        xorps xmm1,xmm1
        jmp checkTrace
    }
}
int __stdcall checkShot(const float* velocity,const float* to,const uint64_t* owner,float spread) {
    assert(itemPtr==0x12345678 && hit==1 && *owner==rescue::guards[0] && spread==0.f);
    assert(!(uintptr_t(velocity)&15) && !(uintptr_t(to)&15));
    assert(velocity[0]==0 && velocity[1]==0 && velocity[2]==0);
    assert(to[0]==-16067 && to[1]==420 && to[2]==27605 && to[3]==1);
    return ++nativeShots%2;
}
__declspec(naked) void shotStub(){
    __asm {
        mov itemPtr,eax
        mov hit,ecx
        jmp checkShot
    }
}
#include "../build/rescue-bridge.inl"
void check(){
    for(unsigned flags:{2u,10u}) {
        door[0x264/4]=flags; door[0x1E8/4]=1; steps=0;
        OpenRescueDoor(uintptr_t(door));
        assert(steps==9 && door[0x264/4]==flags);
    }
    jammed=true; steps=0; door[0x264/4]=2; door[0x1E8/4]=4;
    OpenRescueDoor(uintptr_t(door));
    assert(steps==60 && door[0x264/4]==2);
    fail=true;
    __try { OpenRescueDoor(uintptr_t(door)); assert(false); }
    __except(EXCEPTION_EXECUTE_HANDLER) { assert(door[0x264/4]==2); }
    rescue::Position a{-16940,320,27750},b{-14600,300,27400};
    assert(!DoorwayTracer(a,b));
    buffer=1;
    for(int i=0;i<100;++i) {
        assert(DoorwayTracer(a,b));
        assert(FireRescueShot(0x12345678,rescue::guards[0],{-16067,300,27605})==(i%2==0));
    }
    assert(shots==100 && nativeShots==100);
    puts("PASS x86 bridge mocks. Verified door, NPC shot, target, owner, alignment, success and failure, and tracer.");
}
}
int main(){vr::smoke::check();}
