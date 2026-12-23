// The arms are held through the whole death and released on the respawn, also
// when the game reuses the dead player's address (v0.1.126).
#include "../src/melee_pose.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>
using namespace vr;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr,"Failed at %d: %s\n",__LINE__,#x); std::exit(1); } } while (0)

int main(int argc,char** argv)
{
    CHECK(argc==2);
    std::ifstream file(argv[1],std::ios::binary);
    std::vector<unsigned char> image((std::istreambuf_iterator<char>(file)),{});
    CHECK(image.size()>0x30EC00 && melee::LifeLayout(image.data()));
    for (unsigned at=0x12F436;at<0x12F44A;++at) { image[at]^=1; CHECK(!melee::LifeLayout(image.data())); image[at]^=1; }

    // A long death at one address: nothing the dead player can show releases it.
    melee::Lives lives;
    CHECK(!lives.Update(100,2));
    for (int death : {37,39}) {
        const unsigned before=lives.count;
        for (int frame=0;frame<2000;++frame) CHECK(!lives.Update(100,death));
        for (int state : {37,41,40,-1,37}) CHECK(!lives.Update(100,state));
        CHECK(!lives.Update(0,2) && lives.count==before);   // level loading, no player
        CHECK(!lives.Update(100,-1));                       // new player, not started
        CHECK(lives.Update(100,0) && lives.count==before+1);
        for (int state=-1;state<=41;++state) if (!melee::IsDeath(state)) CHECK(!lives.Update(100,state));
    }
    // A new address is already recognised by its users; it is not counted twice.
    const unsigned count=lives.count;
    lives.Update(100,37);
    CHECK(!lives.Update(200,0) && !lives.Update(200,2) && lives.count==count);
    std::puts("Death held to the end; released once on a same-address respawn; new address unchanged.");
}
