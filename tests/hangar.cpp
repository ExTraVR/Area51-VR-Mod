#include "../src/hangar_slides.cpp"
#include "../src/hangar_probe.hpp"
#include <fstream>
#include <string>
#include <cmath>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <set>
#include <vector>
#define CHECK(c) do { if (!(c)) { std::printf("FAILED line %d: %s\n",__LINE__,#c); std::exit(1); } } while(0)
#define OK(c) CHECK(SUCCEEDED(c))
namespace vr {
std::wstring ExeDirectory(){ return L"..\\Area 51 Game\\AREA-51"; }
void LogWrite(LogLevel,const char* fmt,...) {
    va_list a; va_start(a,fmt); std::vprintf(fmt,a); va_end(a); std::puts("");
}
}
using namespace vr::hangar;
// Exercise the real x86 decision and register bridge with local destinations.
static int newCount, branch;
static DWORD argDialog;
__declspec(naked) void StubCount() {
    __asm {
        mov newCount,eax
        mov argDialog,esi
        ret
    }
}
__declspec(naked) void StubNormal() {
    __asm {
        mov branch,eax
        ret
    }
}
__declspec(naked) void StubSilent() {
    __asm {
        mov branch,esi
        ret
    }
}
__declspec(naked) void StubSlideCall() {
    __asm {
        pushad
        sub esp,900h
        mov dword ptr [esp+87ch],63616c42h
        mov dword ptr [esp+880h],305f326bh
        mov dword ptr [esp+884h],35h
        mov ebx,1234h
        mov eax,8
        call SelectSlides
        add esp,900h
        popad
        ret
    }
}
void CheckBriefing()
{
    std::vector<BYTE> image(0x500000);
    std::ifstream exe("../Area 51 Game/AREA-51/A51.exe",std::ios::binary);
    CHECK(exe.read(reinterpret_cast<char*>(image.data()),0x220000));
    CHECK(SlideLayout(image.data()));
    for(auto i:{0x3158,0x3297,0x31d55,0x31ff0,0x300c3,0x30139,0x1d68a0,0x1d6905,0x30535,0x30605}) {
        image[i]^=1; CHECK(!SlideLayout(image.data())); image[i]^=1;
    }
    module=image.data();
    originalSlides=&StubNormal; setCount=&StubCount; silentLoad=&StubSilent;
    auto* manager=image.data()+0x4cd9c8;
    auto& restored=image[0x4780a0];
    auto* slot=manager+0x10+4*0x1c0;
    manager[8]=4; *slot=1;
    for (uint64_t id:{0xE0AAC95CEB0BC000ull,0xF2A1955600010001ull}) {
        std::memcpy(slot+0x10,&id,8);
        newCount=branch=-1;
        restored=0; StubSlideCall(); CHECK(branch==8 && newCount==-1);
        restored=1;
        CHECK(!SkipBriefing("Black2_04",8) && !SkipBriefing("Black2_05",7));
        StubSlideCall(); CHECK(branch==0 && newCount==0 && argDialog==0x1234);
        *slot=0; StubSlideCall(); CHECK(branch==8); *slot=1;
        manager[8]=6; CHECK(!SkipBriefing("Black2_05",8)); manager[8]=4;
        slot[0x10]^=1; CHECK(!SkipBriefing("Black2_05",8));
    }
    const uint64_t cp2=0x94CA625BFC8A7000ull;
    std::memcpy(slot+0x10,&cp2,8);
    StubSlideCall(); CHECK(branch==8);
    // v0.9.69 CAVES gate checkpoint: only its #530 restore, only in EXCAVATION2.
    const uint64_t caves=0xAE5A81DC2503B000ull, cavesCp2=0xAE5A8F1D4D984000ull;
    std::memcpy(slot+0x10,&caves,8);
    CHECK(SkipBriefing("EXCAVATION2",8) && !SkipBriefing("EXCAVATION2",7) && !SkipBriefing("EXCAVATION1",8));
    CHECK(!SkipBriefing("Black2_05",8)); // the hangar never accepts the CAVES restore
    restored=0; CHECK(!SkipBriefing("EXCAVATION2",8)); restored=1;
    *slot=0; CHECK(!SkipBriefing("EXCAVATION2",8)); *slot=1;
    std::memcpy(slot+0x10,&cavesCp2,8);
    CHECK(!SkipBriefing("EXCAVATION2",8)); // retail CAVES Checkpoint 2 keeps its briefing
    for (uint64_t id:{0xE0AAC95CEB0BC000ull,0xF2A1955600010001ull}) {
        std::memcpy(slot+0x10,&id,8); CHECK(!SkipBriefing("EXCAVATION2",8));
    }
    // beta v0.1.18 HOTZONE generator-room checkpoint: only its restore, only in Blue1_1.
    const uint64_t hotzone=0xF2A1958000040004ull;
    std::memcpy(slot+0x10,&hotzone,8);
    CHECK(SkipBriefing("Blue1_1",8) && !SkipBriefing("Blue1_1",7) && !SkipBriefing("Blue1_2",8));
    CHECK(!SkipBriefing("EXCAVATION2",8) && !SkipBriefing("Black2_05",8));
    restored=0; CHECK(!SkipBriefing("Blue1_1",8)); restored=1;
    std::memcpy(slot+0x10,&caves,8); CHECK(!SkipBriefing("Blue1_1",8)); // other restores keep the briefing
    module=nullptr;
    std::puts("PASS: retail load signatures, mismatch rejection, x86 slide and voice bypass, fresh start and unrelated saves.");
}

void CheckProbe()
{
    // Use the installed game's DXVK D3D9 driver on a hidden window.
    wchar_t path[MAX_PATH]{};
    const auto length=GetFullPathNameW(L"..\\Area 51 Game\\AREA-51\\d3d9_dxvk.dll",MAX_PATH,path,nullptr);
    CHECK(length && length<MAX_PATH);
    SetEnvironmentVariableW(L"DXVK_LOG_PATH",L"build");
    const auto driver=LoadLibraryW(path);
    CHECK(driver);
    auto make=reinterpret_cast<decltype(&Direct3DCreate9)>(GetProcAddress(driver,"Direct3DCreate9"));
    CHECK(make);
    auto* api=make(D3D_SDK_VERSION);
    HWND wnd=CreateWindowW(L"STATIC",L"Arrival",WS_POPUP,0,0,640,360,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    CHECK(wnd && api);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed=TRUE; pp.hDeviceWindow=wnd; pp.SwapEffect=D3DSWAPEFFECT_DISCARD;
    pp.BackBufferWidth=640; pp.BackBufferHeight=360; pp.BackBufferFormat=D3DFMT_A8R8G8B8;
    IDirect3DDevice9* d=nullptr;
    OK(api->CreateDevice(0,D3DDEVTYPE_HAL,wnd,D3DCREATE_SOFTWARE_VERTEXPROCESSING,&pp,&d));
    OK(d->Clear(0,nullptr,D3DCLEAR_TARGET,0xff000000,1,0));
    unsigned black=0;
    CHECK(ReadLuma(d,black)==0 && black==576);
    const D3DRECT half{0,0,320,360};
    OK(d->Clear(1,&half,D3DCLEAR_TARGET,0xff808080,1,0));
    CHECK(ReadLuma(d,black)==64 && black==288);
    const float cp2[]={-13800,1200,-9175}, bay[]={-11850,1810,-9350}, desk[]={-6335,1820,-11835};
    ArrivalProbe probe;
    for(unsigned i=0;i<9;++i) probe.Observe(d,cp2,false,100+i*80);
    for(unsigned i=0;i<7;++i) probe.Observe(d,bay,false,850+i*80);
    probe.Observe(d,desk,true,1500);
    probe.Observe(d,desk,true,3299);
    CHECK(probe.samples==0 && probe.cp2Frames==9 && probe.bayFrames==7);
    probe.Observe(d,desk,true,3300);
    CHECK(probe.samples==1);
    probe.Observe(d,desk,true,6500);
    probe.Observe(d,desk,true,9000);
    CHECK(probe.samples==2 && ReadLuma(d,black)==64 && black==288);
    probe.Observe(d,cp2,false,9500);
    CHECK(probe.samples==0 && !probe.entered && probe.cp2Frames==1 && probe.bayFrames==0);
    d->Release(); api->Release(); DestroyWindow(wnd); FreeLibrary(driver);
    std::puts("PASS: DXVK native brightness, unchanged image, CP2 and bay frame counts, two readings and respawn reset.");
}

int main() { CheckBriefing(); CheckProbe(); }
