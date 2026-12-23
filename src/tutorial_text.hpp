#pragma once

#include <cstring>

namespace vr::tutorial {

struct Entry {
    const char* id;
    const wchar_t* text;
};

// English campaign string IDs verified in the installed STRINGS archive.
// Keep the identifiers and the level actions intact. The game retains the
// returned pointer while displaying its tutorial, so use static literals.
inline constexpr Entry blue[] = {
    {"BLUE_CROUCH", L"Click the right thumbstick to crouch or stand."},
    {"BLUE_CROUCH_XBOX", L"Click the right thumbstick to crouch or stand."},
    {"BLUE_FLASHLIGHT", L"Click the left thumbstick to toggle the flashlight."},
    {"BLUE_GRENADE", L"Grip a grenade at your right hip with your left hand. Swing and release to throw."},
    {"BLUE_HOWTO_LEAN", L"Lean with your head and body to peek around corners."},
    {"BLUE_HOWTO_LEAN_PC", L"Lean with your head and body to peek around corners."},
    {"BLUE_JUMP", L"Press A to jump."},
    {"BLUE_MELEE_ATTACK", L"Swing your gun hand to perform a melee attack."},
    {"BLUE_MELEE_ATTACK_XBOX", L"Swing your gun hand to perform a melee attack."},
    {"BLUE_MELEE_DUMMY", L"Swing your gun hand at the training dummy."},
    {"BLUE_MELEE_DUMMY_XBOX", L"Swing your gun hand at the training dummy."},
    {"BLUE_MELEE_LOCKERS", L"Swing your gun hand at the lockers to break them open."},
    {"BLUE_MELEE_LOCKERS_XBOX", L"Swing your gun hand at the lockers to break them open."},
    {"BLUE_PICKUP_SCANNER", L"Tap X near the scanner to pick it up."},
    {"BLUE_SAVE_HELP", L"Tap X at the save point."},
    {"BLUE_SETTINGS_YAXIS", L"Look around with your headset. Adjust gun pitch in VR SETTINGS."},
    {"BLUE_WEAPON_SIGHTS", L"Raise your weapon and aim with the right controller."},
    {"BLUE_WEAPON_SIGHTS_XBOX", L"Raise your weapon and aim with the right controller."},
    {"TRAINING_OBJ_FIRE_GUN", L"OBJECTIVE: Aim with your right hand and pull the right trigger at all five targets."},
    {"TRAINING_OBJ_FIRE_GUN_XBOX", L"OBJECTIVE: Aim with your right hand and pull the right trigger at all five targets."},
    {"TRAINING_OBJ_GRAB_GUN", L"OBJECTIVE: Reach into the drawer and squeeze the right grip to take your pistol."},
    {"TRAINING_OBJ_GRAB_SCANNER", L"OBJECTIVE: Tap X near the scanner to pick it up."},
    {"TRAINING_OBJ_GRAB_AMMO", L"OBJECTIVE: Tap X near the ammo or walk over it."},
    {"TRAINING_OBJ_SCAN_LORE", L"OBJECTIVE: Scan the arm to add its information to your databank."},
};

inline constexpr Entry black[] = {
    {"INFECTED_CORPSE_TUTOR", L"Approach an infected corpse and tap X nearby to collect mutagen."},
    {"MUTANT1", L"Hold Y for 0.6 seconds to mutate. Press Y again to return to human form."},
    {"MUTANT2", L"Swing either claw to perform a melee attack."},
    {"MUTANT2_XBOX", L"Swing either claw to perform a melee attack."},
    {"MUTANT3", L"Pull the right trigger to launch parasites."},
    {"MUTANT3_XBOX", L"Pull the right trigger to launch parasites."},
    {"MUTANT4", L"While mutated, pull the left trigger to launch Contagion. Pull it again to detonate."},
    {"MUTANT4_XBOX", L"While mutated, pull the left trigger to launch Contagion. Pull it again to detonate."},
    {"MUTANT4-TEMP", L"While mutated, pull the left trigger to launch Contagion. Pull it again to detonate."},
    {"MUTANT4-TEMP_XBOX", L"While mutated, pull the left trigger to launch Contagion. Pull it again to detonate."},
    {"MUTANT5", L"Hold Y to mutate, and press Y again to return to human form. Mutant vision reveals hidden objects."},
    {"MUTANT6", L"While mutated, pull the right trigger to launch parasites."},
    {"MUTANT6_XBOX", L"While mutated, pull the right trigger to launch parasites."},
    {"MUTANT7", L"Swing either claw to attack. Aim toward an enemy to lunge into melee range."},
    {"MUTANT7_XBOX", L"Swing either claw to attack. Aim toward an enemy to lunge into melee range."},
    {"MUTANT8", L"Swing either claw to attack enemies. The hold-to-skewer action has no VR binding."},
    {"MUTANT8_XBOX", L"Swing either claw to attack enemies. The hold-to-skewer action has no VR binding."},
};

template<size_t N>
inline const wchar_t* Find(const Entry (&entries)[N],const char* id)
{
    for (const auto& entry:entries)
        if (_stricmp(id,entry.id)==0) return entry.text;
    return nullptr;
}

inline const wchar_t* Lookup(const char* table,const char* id,bool scannerOnArm,
                             bool manualReload,bool slideRack,bool weaponWheel)
{
    if (!table || !id) return nullptr;
    if (_stricmp(table,"ENG_01_BLUE_DATAPAD")==0) {
        if (_stricmp(id,"BLUE_SCANNER_HOWTO")==0 || _stricmp(id,"BLUE_SCANNER_HOWTO_XBOX")==0)
            return scannerOnArm ? L"Hold X for half a second. Keep holding X and looking at the target to scan."
                                : L"With the scanner equipped, hold the right trigger to scan.";
        if (_stricmp(id,"BLUE_SWITCH_SCANNER")==0)
            return scannerOnArm ? L"Hold X for half a second to equip the scanner. Release X to put it away."
                                : L"Hold the right thumbstick up or down to cycle to the scanner.";
        if (_stricmp(id,"BLUE_SWITCHWEAPON")==0)
            return weaponWheel ? L"Hold the right grip at stomach height or higher, then release to select a weapon. Hold the right stick up or down for half a second to cycle."
                               : L"Hold the right thumbstick up or down for half a second to cycle weapons.";
        if (_stricmp(id,"BLUE_RELOAD")==0) {
            if (manualReload)
                return slideRack ? L"Press B to eject. Grip a magazine at your left hip, insert it, then rack the slide if the chamber is empty."
                                 : L"Press B to eject. Grip a magazine at your left hip and insert it into the pistol.";
            return scannerOnArm ? L"Manual reload is disabled in your VR settings."
                                : L"Hold X for half a second to reload.";
        }
        // SEARCH data center (user, Dec 18): no hint text over the comm
        // terminal (#985) or the red key card (#836); their rings remain.
        if (_stricmp(id,"BLUE_TERMINAL")==0 || _stricmp(id,"BLUE_DIS_RED_KEYCARD")==0 ||
            _stricmp(id,"BLUE_DIS_YELLOW_KEYCARD")==0 || _stricmp(id,"BLUE_DIS_SEC_PASS")==0 ||
            _stricmp(id,"BLUE_DIS_CRANE_CONTROLS")==0 ||   // GETBIG #211 (v0.1.28)
            _stricmp(id,"BLUE_DIS_HANG_DOOR_CONTROLS")==0) // GETBIG #212 (v0.1.30)
            return L"";
        // The mod's generator-room checkpoint in HOTZONE (cmake/patch-hotzone.mjs).
        if (_stricmp(id,"VR_BLUE_CHECKPT_GENERATOR")==0)
            return L"CHECKPOINT: Generator Room";
        return Find(blue,id);
    }
    if (_stricmp(table,"ENG_02_BLACK_DATAPAD")==0) {
        // FLYNOBJS, the first UFO hangar (user, Dec 20): no text at the hand
        // scanner #53, UFO access #158, weapon charge #184 or fire console
        // #161, ready or not. Only that level uses these IDs. Rings remain.
        static constexpr const char* captions[]={"DOOR_ACCESS","UFO","UFO_INACT",
                                                 "WEAPON_ACT","WEAPON_INACT","WEAPON_FIRE"};
        for (const char* hangar:captions)
            if (_stricmp(id,hangar)==0) return L"";
        return Find(black,id);
    }
    if (_stricmp(table,"ENG_04_ALIENBASE_DATAPAD")==0 && _stricmp(id,"DP04_PIT_PLATFORM_INFO")==0)
        return L"Look toward the destination. Tap X when its blue circle appears to move the platform.";
    if (_stricmp(table,"ENG_ALAMO")==0 && _stricmp(id,"IDS_ALAMO_OPEN_DOOR")==0)
        return L"Tap X at the door to help push it open.";
    if (_stricmp(table,"ENG_MSG_STRINGS")==0 && _stricmp(id,"BONUS_A")==0)
        return L"Nice work! Swing your gun hand to melee.";
    // "No weapon for this ammo" (MSG_NO_ITEM_AMMO_FAIL, player::
    // NoWeapon_NoAmmoPickupMessage) appeared when walking past shotgun shells
    // without a shotgun (user, Dec 18). The source loads the table as "Msg".
    if ((_stricmp(table,"Msg")==0 || _stricmp(table,"ENG_MSG_STRINGS")==0) &&
        _strnicmp(id,"NO_ITEM_AMMO_FAIL",17)==0)
        return L"";
    return nullptr;
}

} // namespace vr::tutorial
