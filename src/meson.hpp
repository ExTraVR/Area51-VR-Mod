#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

struct IDirect3DDevice9;

// Meson Cannon: a mod-drawn alien pistol grip under the gun. The right glove
// holds it with the recorded Desert Eagle grip (vr_mod_pistol_hands.ini), so
// the handle sits where that glove's fingers close. The game's Meson is moved
// so its underside rests on the handle, and the left hand supports the body
// ahead of it with the same support pose as the other long guns.
//
// Frames: "controller" is the raw right controller (GetHandLocal convention:
// cm, +X left, +Y up, +Z forward), before the hazmat grip pullback, as the
// pistol template is recorded. The game's camera space has the same axes;
// a native camera point p lands at p - GunOffset + Fit::shift.
namespace vr::meson {

// Inside the recorded pistol glove: centre line, axis (up the grip) and the
// top of the visible grip, controller frame. From the template's knuckle
// rows (index y +0.4 to pinky y -6.8, x -4), finger tips (x 0, z 5-7) and
// thumb (x +0.5): a 2.9 x 6 cm grip raked about 13 degrees.
// v0.9.87: thicker (3.3 x 6.8 cm), grown toward the palm so the back meets it.
constexpr float kGripCentre[3] = {-1.6f, -3.2f, 1.25f};
constexpr float kGripUp[3]     = {0.0f, 0.973f, 0.230f};
constexpr float kGripTopAlong  = 6.0f;   // cm from kGripCentre to the visible top
constexpr float kGripBottomAlong = -7.6f;
constexpr float kMountAlong    = 8.6f;   // hidden mount block inside the gun
constexpr float kStemTopAlong  = 13.5f;  // top of the stem that fills the equip gap
constexpr float kBury          = 1.0f;   // the grip's top sits this far inside the body
// User, Dec 18: a more angled grip like the BBG's. The handle and the right glove
// turn together about the grip top by this much more rake (13 -> 25 degrees);
// the gun stays on the controller's line.
constexpr float kExtraRakeDeg  = 12.0f;

// Row-vector 4x4 (out[row*4+col]): the extra rake about the grip top, applied
// in the controller frame to the handle mesh and the right glove alike.
void GripTurn(float out[16]);

struct Settings
{
    float along = 0.32f;        // handle position along the body, rear (0) to front (1)
    float supportAhead = 22.f;  // cm from the handle to the left hand's contact
    float extraShift[3] = {};   // user nudge of the gun on the handle (controller frame)
};

struct Fit
{
    bool  valid = false;
    float shift[3] = {};        // native camera - GunOffset -> controller, added translation
    float support[3] = {};      // left support contact on the underside (controller frame)
    float supportHalfWidth = 3.5f;
    float length = 0.f;         // body length along Z (cm), for the log
    float attach[3] = {};       // native underside point under the handle (camera - GunOffset)
};

// Pure: from the Meson's vertices in the native rest pose (camera - GunOffset).
bool Solve(const float* xyz, size_t count, const Settings& settings, Fit& out);

// Top-centre of the visible grip (controller frame).
void GripTop(float out[3]);

// Learning the rest pose. Called for each Meson display list while drawn.
// liveCam: that list's bone (3 x vec4 rows) in the game's camera space.
struct Learner
{
    uintptr_t weapon = 0;
    unsigned  frame = 0;
    int       idleFrames = 0;
    bool      sawBody = false;
    std::vector<float> points;   // this frame, camera - GunOffset
    float     bodyCam[12] = {};  // this frame's body bone (camera space)

    bool  locked = false;
    Fit   fit;
    float restBody[12] = {};     // the body bone when the fit was taken (camera space)

    void Reset();
    // Returns true when this call locked a new fit (finishing the previous frame).
    bool Note(uintptr_t item, unsigned frameNo, bool idle, bool body, const float liveCam[12],
              const float* bind, size_t count, const float gunOffset[3], const Settings& settings);
};

// The handle mesh in the controller frame: lit by the caller.
struct Vertex { float p[3], n[3]; unsigned color; bool glow; };
const std::vector<Vertex>& HandleMesh();   // triangle list

// Each eye: draws the handle at the raw right controller while ready.
void Draw(IDirect3DDevice9* device);
}
