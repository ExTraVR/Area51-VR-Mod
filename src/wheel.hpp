#pragma once
// Hold right grip to move the cursor with the right hand. Release confirms.
#include <d3d9.h>
#include <cmath>

namespace vr::wheel {

constexpr int kSmg = 1, kDualSmgs = 2, kShotgun = 3, kDualShotguns = 4, kSlots = 8, kNone = kSlots;
constexpr int KeyOffset(int slot) { return slot - (slot >= kDualSmgs) - (slot >= kDualShotguns); }

// One next (+1) or previous (-1) request per continuous vertical hold.
class StickCycle
{
    int direction = 0;
    DWORD started = 0;
    bool armed = true;

public:
    static constexpr DWORD kHoldMs = 500;

    int Update(DWORD now, bool enabled, bool wheelBusy, float x, float y)
    {
        if (wheelBusy) armed = false;
        if (!enabled || wheelBusy) {
            direction = 0;
            return 0;
        }
        const float vertical = std::fabs(y);
        if (vertical < 0.3f) armed = true;
        if (!armed || vertical <= 0.75f || vertical <= 1.5f * std::fabs(x)) {
            direction = 0;
            return 0;
        }
        const int next = y > 0.f ? 1 : -1;
        if (direction != next) {
            direction = next;
            started = now;
        }
        if (now - started < kHoldMs) return 0;
        armed = false;
        direction = 0;
        return next;
    }
};

// Stomach height, relative to the headset for seated or standing play.
inline constexpr float kOpeningDropCm=50.f;
inline bool AtOpeningHeight(float handY,float scale,float headY)
{
    return scale>0.f && (handY*100.f+kOpeningDropCm)*scale>=headY;
}

// A confirmed hold without a position freezes the cursor. Only tracked releases commit.
int Update(bool enabled, bool tracked, bool held, const float hand[3], bool highEnough=true);
bool IsOpen();
void InstallSelection();
bool SeparatePairs();
void SetDualKey(bool dual);
void SetUnarmed(bool unarmed);
bool Unarmed();
void SetDualShotgunKey(bool dual);
LONG ShotgunPickupCount();
// The separate single and dual slots require confirmed inventory. Other slots retain their native fallback.
bool SlotOwned(int slot);
// The slot that holds the gun in hand, or kNone while unarmed.
int CurrentSlot();
const char* SlotName(int slot);

void Draw(IDirect3DDevice9* device);   // each eye, after the 3D scene
void DrawObjectives(IDirect3DDevice9* device);
// Reuse the game's loaded UI font for the world-space objective prompt.
void DrawTerminalLabel(IDirect3DDevice9* device, const float centre[3], const char* hint, bool ready, float progress,
                       const char* title = "COMM TERMINAL");
void OnDeviceReset();

} // namespace vr::wheel
