// Standalone input replay. Read A51.exe as data without installing hooks.
#include <windows.h>
#include <cassert>
#include <fstream>
#include <vector>
static DWORD tick=1000;
#define GetTickCount() tick
#include "../src/ui_cursor.cpp"
#include "../build/menu-input.inl"
#include "../src/movies.cpp"
#undef GetTickCount

namespace vr {
void LogWrite(LogLevel,const char*,...) {}
namespace xr {
void GetScreenSize(unsigned& w,unsigned& h){ w=3840;h=2160; }
}
}

using namespace vr;
using namespace vr::input;
using namespace vr::ui_cursor;

static HRESULT STDMETHODCALLTYPE EmptyRead(IUnknown*,DWORD size,void* data) {
    std::memset(data,0,size);
    return DI_OK;
}
static void MouseRead(LONG dx,LONG dy) {
    DIMOUSESTATE mouse{};
    assert(CommonGetDeviceState(EmptyRead,nullptr,sizeof mouse,&mouse)==DI_OK);
    assert(mouse.lX==dx && mouse.lY==dy);
}

int main(int argc,char** argv) {
    assert(argc==2);
    std::ifstream exe(argv[1],std::ios::binary);
    std::vector<unsigned char> image(0x320000);
    assert(exe.read(reinterpret_cast<char*>(image.data()),image.size()));
    assert(CheckLiveCursorSite(image.data()));
    for (auto at:{0x1C2D56,0x1C2D90,0x1C3AC6,0x1C3F02}) {
        image[at]^=1;
        assert(!CheckLiveCursorSite(image.data()));
        image[at]^=1;
    }
    assert(!std::strcmp(reinterpret_cast<const char*>(image.data()+0x31C3C8),"FocusObject_Negative"));
    assert(!std::strcmp(reinterpret_cast<const char*>(image.data()+0x31C3E0),"FocusObject_Positive"));
    constexpr unsigned char negative[]={0xc7,0x86,0x50,0x01,0,0,0xc8,0xc3,0x71,0};
    assert(!std::memcmp(image.data()+0xB0360,negative,sizeof negative));
    std::puts("PASS: menu site, hit test, hover and previous coordinates, changed bytes rejected, retail cue names.");

    int32_t user[26]={1};
    auto hover=[&]() { ApplyLiveCursor(user,3840,2160); };
    xr::ControllerInput c{};
    bool title=true, menu=true;
    auto poll=[&](bool down,int dir=-1,bool tracked=true) {
        tick+=10;
        c.click=down;
        bool result=MenuPointer(c,menu,tracked,title,dir,tick);
        g_wasMenu=menu; g_wasTitle=title;
        return result;
    };
    g_liveCursor=true;
    c.pointerOnScreen=true;
    c.u=.25f; c.v=.75f;
    assert(!poll(false)); hover();
    assert(user[22]==960 && user[23]==1619);
    user[24]=user[22]; user[25]=user[23];
    assert(!poll(true));   // earlier hover cannot confirm the new press
    hover();
    assert(user[24]!=user[22]);
    c.u=.9f; c.v=.1f;
    assert(poll(false));  // short tap pinned despite a moving hand
    hover(); assert(user[22]==960 && user[23]==1619);
    assert(!poll(false)); hover(); assert(user[22]>3400);
    assert(!poll(true)); hover(); assert(poll(true));
    title=false;
    assert(!poll(true)); hover(); assert(!poll(true)); // no held click across title exit
    assert(!poll(false));
    c.u=0; c.v=1;
    assert(!poll(true)); hover(); assert(poll(true));
    assert(user[22]==0 && user[23]==2159);
    c.u=1; c.v=0;
    assert(poll(true)); hover(); assert(user[22]==3839 && user[23]==0);
    assert(!poll(false));
    assert(!poll(false,kDown)); assert(!g_livePointer.load());
    assert(!poll(false)); assert(!g_livePointer.load());
    c.u=.6f; assert(!poll(false)); assert(g_livePointer.load());
    assert(!poll(true)); hover();
    c.back=true; assert(!poll(false)); c.back=false;
    hover(); assert(!poll(false));
    assert(!poll(true)); hover();
    assert(!poll(false,-1,false)); assert(!poll(false));
    assert(!poll(true)); hover(); tick+=300; assert(!poll(false));
    menu=false; assert(!poll(false));
    assert(!g_livePointer.load() && !g_applied.load());
    std::puts("PASS: menu title, stationary hover, short tap, held exit, drag, stick, cancellation and expiry.");

    menu=true; c.u=1; c.v=1;
    assert(!poll(true));
    user[0]=0; hover(); assert(!g_applied.load());
    user[0]=1; ApplyLiveCursor(user,0,5); assert(!g_applied.load());
    tick+=120;
    assert(!poll(false)); MouseRead(-kCursorHome,-kCursorHome);
    assert(!poll(false)); MouseRead(3839,2159);
    assert(poll(false)); assert(!poll(false));
    hover(); assert(!poll(false)); assert(!g_cursorActive);
    assert(!poll(true)); hover(); assert(poll(false));
    g_liveCursor=false;
    assert(!poll(true)); MouseRead(-kCursorHome,-kCursorHome);
    assert(!poll(false)); MouseRead(3839,2159);
    assert(poll(false));
    std::puts("PASS: menu timeout, relative motion, callback recovery, unavailable site.");
    // Some runtimes open the background before closing the old movie.
    using namespace vr::movies;
    static BinkHeader titleMovie{640,480,948,1,0,30,1},menuMovie{640,480,601,1,0,30,1};
    o_BinkOpen=[](const char* name,unsigned) -> HBINK {
        return std::strstr(name,"StartScreen") ? &titleMovie : &menuMovie;
    };
    Hook_BinkOpen("StartScreen_640x480_30.bik",0);
    assert(StartScreenShowing());
    Hook_BinkOpen("MenuBackground_640x480_30.bik",0);
    assert(!StartScreenShowing() && !IsSkippablePlaying());
    std::puts("PASS: menu background replaces an unclosed title.");
}
