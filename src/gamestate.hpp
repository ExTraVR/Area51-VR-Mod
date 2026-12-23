#pragma once

#include <cstdint>
namespace vr::waypoint { struct Point; }
namespace vr::mission { struct LunarProgress; }
namespace vr::dash { struct Target; }
namespace vr::script { struct State; }

// The game's own "who has the camera" flags, read from the active player object
// of the retail A51.exe (found by disassembly; see gamestate.cpp).
namespace vr::gamestate
{
enum class Cue { Terminal, ZoomIn, ZoomOut, EmptySocket };
void PlayCue(Cue cue);
void PlaySmgZoomCue();

// Once per presented frame (game thread).
void Update();

// True when the player object was found and its flags could be read.
bool Valid();

// The player steers (no cutscene, no scripted look). True when the flags
// can't be read, so the mod behaves as before.
bool PlayerHasControl();
int GetWaypoints(waypoint::Point* out,int capacity);
bool ReadLunarProgress(mission::LunarProgress& out);
bool StartHangarReturn(bool call);
bool StartCommScan(uintptr_t terminal);
enum class CommReport { Waiting, Started, Native };
CommReport StartCommReport();

// A cutscene (player::m_Cinema.m_bCinemaOn).
bool CinemaOn();

// That cutscene uses a camera object (its view is WYSIWYG from the camera,
// not the player's eyes); camera position in engine cm when it does.
bool CinemaCamera(float position[3]);

// A scripted look (lock_player_view: m_ViewCinematicPlaying).
bool ViewCinematic();

// The game hides the first-person arms ("Hide Player Arms", e.g. the decontamination walk).
bool ArmsHidden();

// The player holds a weapon (player::GetCurrentWeaponPtr). True when it can't be read.
bool HasWeapon();
// A weapon other than the scanner is in hand (the scanner counts as empty hands for
// the body, the game's arms and the grip offset, so they stay as before the pickup).
bool HoldsGun();
// The player's weapons by inventory item (1 scanner, 2 Desert Eagle, 3 dual Eagles, 4 SMP,
// 5 dual SMP, 6 shotgun, 7 dual shotguns, 8 sniper rifle, 9 BBG, 10 meson cannon, 11 TRA,
// 12 mutation) and the item in hand. False when the inventory couldn't be read safely.
bool OwnedWeapons(bool owned[13], int& current);
enum class IntroPistolGrab { Other, Reserved, Taken };
IntroPistolGrab GrabIntroPistol(const float hand[3]);
bool GrenadeStock(uintptr_t& player, bool stock[2]);
bool SelectGrenade(uintptr_t player, int type);
bool ResponderGlovesSelected();
// The held weapon object (new_weapon*), 0 if none or unknown.
uintptr_t CurrentWeapon();
uintptr_t CurrentPlayer();
// Player origin and top of the current collision bounds, in world centimetres.
bool PlayerBounds(float feet[3], float& top);
// A level object with this GUID stands within 2 cm of `at` (proves which level is loaded).
bool StaticObjectAt(uint64_t guid, const float at[3]);
bool ReadHangarRestore(float feet[3], bool& arrived);
// Read after the current simulation step. Returns -1 when unavailable.
int PlayerAnimationState();
// Verified native death/falling-to-death state, including when arms are hidden.
bool DeathAnimation();
// Goes up when the same player object is alive again after a death.
unsigned Respawns();
// The weapon in hand is the scanner: 1 yes, 0 no, -1 unavailable.
int HoldsScanner();
// The held weapon's type name ("Desert Eagle", "SMP Rifle", ...), "" if none / unknown.
// Looked up once per weapon change (cached).
inline const char* ShotgunSlotName(int item)
{
    return item==7 ? "Dual Shotguns" : item==6 ? "Shotgun" : nullptr;
}
const char* CurrentWeaponType();
bool HoldsWeaponType(const char* name);
// The mutant claws (One of Them): weapon type "Mutation ".
bool HoldsMutation();
bool HasDemutationChamber();
// A zero ID samples the game's current enemy. The teleport uses the original ID.
bool MutantTarget(uintptr_t player, uint64_t id, dash::Target& out);
bool WideMutantTarget(uintptr_t player,const float* eye,const float* ray,bool allowFeeding,dash::Target& out);
uintptr_t FeedingActor(uintptr_t player,uint64_t id);
// Ends the in-game cutscene playing now, the game's own way (cinema_object::OnActivate(FALSE):
// voice and animations stop, characters go to their end marks, the script goes on).
// Returns how many cinema objects were told; -1 if it can't be done safely.
int SkipCinemas(bool rescue=false);
// CAVES #159 at the turret gate. The earlier Edgar line has no cinema object.
inline constexpr uint64_t kBurialGate=0xAE5A8D5E5087FC00ull;
// Probe returns a static descriptor and the trigger ID. Finish rechecks
// that same trigger and returns null if the line or scene changed.
const char* EdgarDialog(uint64_t& id,bool finish);
// Probe the current scripted camera shot or commit the previous probe.
bool ScriptedScene(script::State& state,unsigned long now,bool finish);
bool RescueAvailable(bool& expired);
bool ReturningFromRescue();
void UpdateRescue();
bool CrispyCamera();
inline constexpr uint64_t kGrayShieldCinema=0x415898DDBBED9400ull;
bool GrayShieldSkipReady();
bool RecoverBlackFadeAfterSkip(bool rescueFade=false);
// Cinema objects playing now (the ones SkipCinemas can end); 0 if unknown.
int ActiveCinemas(uint64_t* firstGuid=nullptr,bool* reliable=nullptr);
// The first cinema playing now: its audio descriptor (its name, "" if none), action-marker count
// and audio length in seconds (-1 if unreadable). False if none playing or it can't be read.
bool PlayingCinemaName(char* out, unsigned size, int* actionMarkers, float* seconds);

// Offers every pickup (ammo, weapons, health, ...) within radius[i] cm of any of
// the world points to the player, as if the player had walked into it (the game
// still decides: full ammo / health means it stays). Returns how many were offered.
int TakePickupsNear(const float (*points)[3], const float* radius, int count);

// The level's scannable objects (lore_object): each one's world box (object::m_WorldBBox).
// Active lore objects in the player's standing range. Native scan lock still depends on its own aim and line of sight.
struct LoreBox
{
    uintptr_t object;
    float     min[3], max[3];
};
int GetLoreObjects(LoreBox* out, int max);
int GetFocusObjects(LoreBox* out, int max);
bool CanReadLoreObjects();
bool GetScanObjectBounds(unsigned long long guid, LoreBox& box);

// Milliseconds since the player last got control back (0 if never / has none).
unsigned ControlFor();
}

