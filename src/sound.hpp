#pragma once

// Sound effects for the mod's own gun handling (the game plays no sound for a
// magazine or a slide the mod animates).
//
// The magazine, dry-fire and slide sounds are the game's own Desert Eagle
// reload samples (EGL_RELOAD_1..5 in AUDIO\HOT.000, WEAPON_DEAGLE.AUDIOPKG:
// 16-bit PCM), read from the game's files when first needed. vr_mod.ini picks
// which sample plays for what (GunSound*); the rack sample is cut in two (slide
// back / slide home). If they can't be read, metallic synthesized clicks are
// used instead. Played asynchronously on the default audio device; a new effect
// cuts the previous one.
namespace vr::sound {

enum class Effect
{
    MagazineEject,    // the magazine released and sliding out
    MagazineInsert,   // the magazine seating: clack and latch
    MagazineGrab,     // soft tick when the hand takes a magazine
    DryFire,          // hammer click on an empty chamber
    SlideBack,        // the slide pulled to the rear
    SlideForward,     // the slide slamming home
    PumpBack, PumpHome, ShotgunEmpty, ShotgunSeat,
    SniperButton, SniperPull, SniperInsert, SniperSeat, SniperRack, SniperSnap,
    MutantSwipe,      // the mutant claw swing: the game's MUT_MELEE (WEAPON_MUT.AUDIOPKG); silent if unreadable
    MutantImpact,     // short reinforcement of the native living-target impact
    GlassKnock,       // a weapon or hand striking the BOARDING scientist's booth glass: a tap cut from the user's own recording (glass_tap_sound.hpp); the game's SCIENTIST_GLASS_POUND etc. are the fallback
    SpotlightBreak,   // the gate spotlight shot out: a pop under the game's GLASSBREAK (SFX_DESTRUCTABLEGLASS.AUDIOPKG)
    Denied,           // low buzz: reaching for the hip magazine with no ammo left (synthesized only)
};

void Play(Effect effect);

// Manned turret panning: the turret's own servo loop (TRA_Move_Loop,
// AI_TURRET_MANNED.AUDIOPKG; the security camera's SECURITYCAM_MOVE_LOOP if
// that can't be read) while `moving`, then the matching stop sound once. Call every frame while on a
// turret, and with false when leaving it. Silent if the samples can't be read.
void TurretPan(bool moving);

} // namespace vr::sound
