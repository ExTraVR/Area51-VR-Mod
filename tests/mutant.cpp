// One of Them (mutant) checks: overlay camera detection, the mutant X layout
// and the claw anchors.
#include "../src/mutant_overlay.hpp"
#include "../src/mutant_vision.hpp"
#include "../src/mutant_hands.hpp"
#include "../src/reticle.hpp"

#include <cmath>
#include <cstdio>

static int g_fail = 0;
static void Check(bool ok, const char* what)
{
    std::printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_fail;
}

// A D3D view matrix (row vectors) for a camera at `pos` with world-space axes x, y, z.
static D3DMATRIX View(const float pos[3], const float x[3], const float y[3], const float z[3])
{
    D3DMATRIX m{};
    const float* axes[3] = { x, y, z };
    for (int j = 0; j < 3; ++j)
    {
        for (int i = 0; i < 3; ++i)
            m.m[i][j] = axes[j][i];
        m.m[3][j] = -(pos[0] * axes[j][0] + pos[1] * axes[j][1] + pos[2] * axes[j][2]);
    }
    m.m[3][3] = 1.f;
    return m;
}

int main()
{
    using namespace vr;
    bool mirrored=true;
    for(int ms=-300;ms<=260;++ms)
    {
        const auto l=stereo::ClawSweep(0,float(ms)),r=stereo::ClawSweep(1,float(ms));
        mirrored &= l.side==-r.side && l.reach==r.reach && l.yaw==-r.yaw && l.roll==-r.roll &&
                    l.weight==r.weight && l.weight>=0 && l.weight<=1;
    }
    Check(mirrored,"independent arcs mirror through windup, crossing and recovery");
    const auto entry=stereo::ClawSweep(0,-65),hit=stereo::ClawSweep(0,0),exit=stereo::ClawSweep(0,65);
    Check(entry.side-exit.side>75 && hit.reach>58 && hit.rise>entry.rise && hit.rise>exit.rise &&
          entry.weight==1 && exit.weight==1 && std::fabs(hit.side)<3,"130 ms slash through centre at contact");
    Check(stereo::ClawSweep(0,-290).weight==0 && stereo::ClawSweep(1,255).weight==0,
          "arcs return to tracking");
    Check(stereo::SwipeHand(1,15,0)==1 && stereo::SwipeHand(0,16,1)==0 &&
          stereo::SwipeHand(-1,15,0)==0 && stereo::SwipeHand(-1,16,1)==1 &&
          stereo::SwipeHand(-1,17,1)==0,"gesture wins, native attacks always have a hand");
    Check(mutant_vision::Pulse(0) == 0.f && mutant_vision::Pulse(1200000000) == 1.f &&
          mutant_vision::Pulse(2400000000) == 0.f, "glow follows a smooth display-time pulse");
    Check(mutant_vision::Strength(0) == 0.f && mutant_vision::Strength(1) < mutant_vision::Strength(2) &&
          mutant_vision::Strength(2) < mutant_vision::Strength(4), "vision strength scales the grade");
    // hud_MutantVision: position (0, 425, 0), radian3(R_90, 0, 0): looking straight down.
    const float above[3] = { 0, 425, 0 }, x[3] = { 1, 0, 0 }, yDown[3] = { 0, 0, 1 }, zDown[3] = { 0, -1, 0 };
    const D3DMATRIX overlay = View(above, x, yDown, zDown);
    Check(mutant_overlay::IsOverlayView(overlay), "the mutant vision camera is recognised");

    // The player's camera standing on the same spot but looking ahead is not it.
    const float yUp[3] = { 0, 1, 0 }, zAhead[3] = { 0, 0, 1 };
    Check(!mutant_overlay::IsOverlayView(View(above, x, yUp, zAhead)), "a level camera at the same place looking ahead is not");
    const float elsewhere[3] = { 300, 425, -40 };
    Check(!mutant_overlay::IsOverlayView(View(elsewhere, x, yDown, zDown)), "a look-down camera elsewhere is not");

    mutant_overlay::Pass pass;
    D3DMATRIX identity{};
    identity._11 = identity._22 = identity._33 = identity._44 = 1.f;
    pass.View(overlay);
    pass.View(identity);   // in-view particles keep the overlay pass
    Check(pass.active, "identity sprite views stay in the overlay pass");
    pass.View(View(elsewhere, x, yUp, zAhead));
    Check(!pass.active, "the game's camera coming back ends it");

    // The mutant X: four mirrored claws, each with a corner on the centre and
    // the bitmap's bottom-right (the claw tip, u=1 v=1) at the centre.
    sight::MutantX marker{};
    marker.Update(1,false);
    const float normal=marker.HalfDegrees();
    marker.Update(2,true);
    marker.Update(2,false);
    Check(normal==1.f && marker.locked && marker.HalfDegrees()==1.32f,
          "locked X grows 32 percent and stays yellow for both eyes");
    marker.Update(3,false);
    Check(!marker.locked && marker.HalfDegrees()==normal,"unlocked X returns to normal on the next pair");
    sight::ClawVertex v[24];
    sight::MutantClaws(v, 100.f, 50.f, 20.f, 10.f, 0xFFFFFFFFu);
    int tipsAtCentre = 0;
    bool inside = true;
    for (const auto& c : v)
    {
        const float px = c.x + .5f, py = c.y + .5f;
        if (std::fabs(px - 100.f) < 1e-4f && std::fabs(py - 50.f) < 1e-4f && c.u == 1.f && c.v == 1.f)
            ++tipsAtCentre;
        inside = inside && px >= 80.f && px <= 120.f && py >= 40.f && py <= 60.f;
    }
    // Each quadrant's centre corner appears in both of its triangles, except
    // the a / d corners which appear once: count quadrants, not vertices.
    int quadrants = 0;
    for (int q = 0; q < 4; ++q)
    {
        bool tip = false;
        for (int k = 0; k < 6; ++k)
        {
            const auto& c = v[q * 6 + k];
            tip = tip || (std::fabs(c.x + .5f - 100.f) < 1e-4f && std::fabs(c.y + .5f - 50.f) < 1e-4f && c.u == 1.f && c.v == 1.f);
        }
        quadrants += tip;
    }
    Check(quadrants == 4 && tipsAtCentre >= 4, "every claw tip meets at the centre");
    Check(inside, "the X stays inside its 2 x half size box");

    // Claw anchors: tips moved back toward the hand by the claw reach.
    const float left[3] = { 14.4f, -33.4f, 51.6f }, right[3] = { -14.f, -30.f, 50.f };
    float a[2][3];
    stereo::MutantClawAnchors(left, right, a);
    Check(std::fabs(a[0][2] - (51.6f - stereo::kClawReachCm)) < 1e-4f && a[0][0] == left[0] && a[1][1] == right[1],
          "claw anchors sit behind the learned tips, sideways and height unchanged");

    // Flat framing: a tall eye projection is zoomed to 16:9; a 16:9 one is left alone.
    D3DMATRIX tall{}; tall._11 = -1.732f; tall._22 = 1.732f;
    Check(mutant_overlay::FlatFraming(tall) && std::fabs(tall._22 - 1.732f * 16.f / 9.f) < 1e-3f && tall._11 == -1.732f,
          "a square eye is zoomed to the flat 16:9 height");
    D3DMATRIX wide{}; wide._11 = -1.732f; wide._22 = 1.732f * 16.f / 9.f;
    Check(!mutant_overlay::FlatFraming(wide), "a 16:9 projection is unchanged");

    // Cloud sprites: WORLD = the overlay camera's V2W (translation 0, 425, 0).
    {
        mutant_overlay::Pass p;
        p.View(overlay);
        D3DMATRIX camWorld{}; camWorld._11 = camWorld._22 = camWorld._33 = camWorld._44 = 1; camWorld._42 = 425.f;
        D3DMATRIX effectWorld{}; effectWorld._11 = effectWorld._22 = effectWorld._33 = effectWorld._44 = 1;
        p.World(camWorld);
        Check(p.HideDraw(false) && !p.HideDraw(true), "the rising cloud sprites are hidden unless MutantVisionClouds=1");
        p.World(effectWorld);
        Check(!p.HideDraw(false), "the cylinders and the big wash sprite still draw");
        p.World(camWorld);
        p.View(View(elsewhere, x, yUp, zAhead));
        Check(!p.active && !p.HideDraw(false), "nothing is hidden once the game's camera returns");
    }

    std::printf(g_fail ? "%d mutant check(s) FAILED\n" : "All mutant checks passed.\n", g_fail);
    return g_fail ? 1 : 0;
}
