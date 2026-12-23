// v0.9.81: the BOARDING scientist's booth glass (booth_glass.hpp) and its
// knock sound. Geometry checks are pure; the sound is read (not played) from
// the installed game bank.
#include "../src/sound.cpp"
#include "../src/booth_glass.hpp"
#include <array>
#include <cstdarg>
namespace vr {
const Config& GetConfig() { static Config config; return config; }
void LogWrite(LogLevel,const char* fmt,...) {
    va_list args; va_start(args,fmt); vprintf(fmt,args); va_end(args); puts("");
}
}
using namespace vr;
static int failures=0;
static void Check(bool ok,const char* what) { printf("%s: %s\n",ok ? "PASS" : "FAIL",what); if (!ok) ++failures; }

int main()
{
    const float head[3]={5000.f,-5935.f,21150.f};   // outside window A (x > 4936)
    float push[2], gap;
    {   // gun tip 10 cm through window A, grip in front of it
        const float pts[2][3]={{4990.f,-5940.f,21150.f},{4926.f,-5940.f,21150.f}};
        const float d=glass::Push(head,pts,2,push,&gap);
        Check(d>12.f && d<13.f && push[0]>12.f && std::fabs(push[1])<0.01f,"tip through window A is pushed back along +x");
    }
    {   // the same reach above the glass top: no push
        const float pts[1][3]={{4926.f,-5850.f,21150.f}};
        Check(glass::Push(head,pts,1,push)==0.f,"above the glass: no push");
    }
    {   // beside window A, at the wall between A and B (z 21300): not glass
        const float pts[1][3]={{4926.f,-5940.f,21300.f}};
        Check(glass::Push(head,pts,1,push)==0.f,"between the windows: no push");
    }
    {   // in front of the glass: no push, gap reported
        const float pts[1][3]={{4960.f,-5940.f,21150.f}};
        Check(glass::Push(head,pts,1,push,&gap)==0.f && gap>23.f && gap<24.5f,"in front: no push, 24 cm gap");
    }
    {   // window D from the talk spot (head z > 21543): push toward +z
        const float talk[3]={4810.f,-5935.f,21620.f};
        const float pts[1][3]={{4810.f,-5940.f,21530.f}};
        const float d=glass::Push(talk,pts,1,push);
        Check(d>14.f && push[1]>14.f,"window D pushes toward the talk spot");
    }
    {   // the diagonal corner pane C
        const float corner[3]={4960.f,-5935.f,21560.f};
        const float pts[1][3]={{4895.f,-5940.f,21500.f}};
        const float d=glass::Push(corner,pts,1,push);
        Check(d>0.f && push[0]>0.f && push[1]>0.f,"corner pane C pushes out of the booth");
    }
    Check(glass::NearBooth(head) && !glass::NearBooth(std::array<float,3>{11720.f,-6110.f,16590.f}.data()),
          "only near the booth");

    sound::LoadGameSamples(L"..\\Area 51 Game\\AREA-51\\AUDIO\\");
    const auto& knock=sound::g_fromGame[int(sound::Effect::GlassKnock)];
    Check(knock.size()>44+200,"glass knock sample loaded");
    return failures ? 1 : 0;
}
