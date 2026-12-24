// Jump timing, take-off raise and the CAVES climb region (src/platforming.hpp),
// plus the retail slope-limit store the footing change depends on.
#include "../src/platforming.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

#define CHECK(x) do { if (!(x)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x); std::exit(1); } } while (0)

using namespace vr::platform;

int main()
{
    // The game's own jump: raised once, 500 -> 540.
    {
        Jumper j;
        CHECK(j.Step(1000,0,true,false,0)==Act::None);
        CHECK(j.Step(1011,1001,false,true,500)==Act::Native);
        CHECK(std::fabs(Raised(500.f)-540.f)<.01f);
        CHECK(Raised(120.f)==120.f && Raised(2000.f)==2000.f);   // walking up a slope, flings
        CHECK(j.Step(1022,1001,false,false,480)==Act::None);    // the same jump is not counted twice
    }
    // Early press: airborne, lands 150 ms later -> jumps on landing.
    {
        Jumper j;
        j.Step(1000,0,true,false,0);
        j.Step(1100,0,false,false,300);          // in the air
        CHECK(j.Step(1200,1199,false,false,-200)==Act::None);
        CHECK(j.Step(1350,1199,true,false,0)==Act::Buffered);
        CHECK(j.Step(1360,1199,false,false,530)==Act::None);
    }
    // A jump cancelled at once is launched again, at most twice. A real landing is not.
    {
        Jumper j;
        j.Step(1000,0,true,false,0);
        CHECK(j.Step(1011,1001,false,true,500)==Act::Native);
        CHECK(j.Step(1022,1001,true,false,0)==Act::Retried);
        CHECK(j.Step(1033,1001,false,false,530)==Act::None);
        CHECK(j.Step(1044,1001,true,false,0)==Act::Retried);
        CHECK(j.Step(1055,1001,true,false,0)==Act::None);
        CHECK(j.Step(1066,1001,true,false,0)==Act::None);
        Jumper k;
        k.Step(1000,0,true,false,0);
        CHECK(k.Step(1011,1001,false,true,500)==Act::Native);
        CHECK(k.Step(1022,1001,false,false,520)==Act::None);
        CHECK(k.Step(2100,1001,true,false,0)==Act::None);
        CHECK(k.Step(2200,2199,false,true,500)==Act::Native);   // the next jump works as before
    }
    // ... but not when it lands too late (over 200 ms).
    {
        Jumper j;
        j.Step(1000,0,true,false,0);
        j.Step(1100,0,false,false,-100);
        CHECK(j.Step(1200,1199,false,false,-200)==Act::None);
        CHECK(j.Step(1420,1199,true,false,0)==Act::None);
    }
    // Late press: walked off an edge 120 ms ago, still falling slowly -> jumps.
    {
        Jumper j;
        j.Step(1000,0,true,false,0);
        CHECK(j.Step(1120,1119,false,false,-60)==Act::Coyote);
    }
    // ... not after 150 ms, and never a second jump in the air.
    {
        Jumper j;
        j.Step(1000,0,true,false,0);
        CHECK(j.Step(1170,1169,false,false,-80)==Act::None);
        Jumper k;
        k.Step(1000,0,true,false,0);
        CHECK(k.Step(1011,1001,false,true,500)==Act::Native);
        CHECK(k.Step(1100,1099,false,false,300)==Act::None);    // double jump refused
    }
    // A press the game refused on the ground (no-jump scene, turret) stays refused.
    {
        Jumper j;
        j.Step(1000,0,true,false,0);
        CHECK(j.Step(1010,1009,true,false,0)==Act::None);
        CHECK(j.Step(1030,1009,true,false,0)==Act::None);
    }
    // The climb region: the walkway near Checkpoint 1 and the gate are in, the
    // kill volume and the rest of the level are out.
    {
        const float cp1[3]={2264,-5986+-170,5749}, gate[3]={5100,-6100,9150},
                    pit[3]={5000,-6400,7000}, cave[3]={-1385,-6120,6635};
        CHECK(InClimb(cp1) && InClimb(gate) && !InClimb(pit) && !InClimb(cave));
    }
    // Retail A51.exe: character_physics constructor stores the 0.5 slope limit at +94h.
    {
        std::ifstream exe("../Area 51 Game/AREA-51/A51.exe",std::ios::binary);
        std::vector<char> b((std::istreambuf_iterator<char>(exe)),std::istreambuf_iterator<char>());
        CHECK(b.size()>0x300000);
        const auto off=[&](unsigned va)->size_t {
            const int pe=*reinterpret_cast<const int*>(&b[0x3C]);
            const int n=*reinterpret_cast<const short*>(&b[pe+6]);
            const int sec=pe+24+*reinterpret_cast<const short*>(&b[pe+20]);
            for (int k=0;k<n;++k) {
                const unsigned v=*reinterpret_cast<const unsigned*>(&b[sec+40*k+12]);
                const unsigned sz=*reinterpret_cast<const unsigned*>(&b[sec+40*k+8]);
                const unsigned raw=*reinterpret_cast<const unsigned*>(&b[sec+40*k+20]);
                if (va-0x400000>=v && va-0x400000<v+sz) return va-0x400000-v+raw;
            }
            return 0;
        };
        CHECK(!std::memcmp(&b[off(0x519A94)],"\xF3\x0F\x10\x1D\x1C\x8A\x73\x00\xF3\x0F\x11\x9E\x94\x00\x00\x00",16));
        float limit=0;
        std::memcpy(&limit,&b[off(0x738A1C)],4);
        CHECK(limit==kRetailSteepest);
        // Physics flags +34..+48 and feet/velocity offsets (constructor).
        CHECK(!std::memcmp(&b[off(0x519A4A)],"\x89\x7E\x34\x89\x7E\x38\x89\x7E\x3C\x89\x46\x40\x89\x46\x44\x89\x46\x48",18));
    }
    std::puts("PASS: jump buffer, late press, single raised take-off, refused presses, CAVES climb region, retail slope limit.");
    return 0;
}
