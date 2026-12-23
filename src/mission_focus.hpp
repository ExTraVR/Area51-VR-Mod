#pragma once
#include "comms.hpp"

namespace vr::mission {
// Positive states from the campaign's LEVEL_DATA.BIN_LEVEL. Only the
// matching live state may claim X, so locked readers retain normal Use.
struct Item
{
    unsigned long long guid, action;
    float position[3];
    const char* title;
    bool card;
    unsigned ringColor=0; // RGB, zero uses the default yellow
    float viewRange=500.f;
    // Draw the console's animated rings whenever the item is live.
    bool circle=false;
    // A floor-level point: aimed when roughly ahead (ignoring pitch) or
    // within easy reach of either hand.
    bool floorAim=false;
    // Hide the game's own circle sprite and always draw the mod's rings.
    bool replaceNative=false;
    // Draw the mod's floating name and hint ("TAP X TO USE") above the item.
    // Off everywhere since v0.1.111 (user, Dec 21): no prompts the original
    // game didn't have. The game's own captions are separate.
    bool label=false;
    // Ring size relative to the console rings, and lift above the focus centre (cm).
    float ringScale=1.f, ringLift=0.f;
    // Run by a spatial trigger (focus + Use): X works anywhere in the item's
    // standing area while the item is in front of you, without precise aim.
    bool areaUse=false;
    bool spatialSwitch=false; // A one-shot spatial script checks Use and focus on the same tick.
    bool moving=false; // A coupler carries this panel through its original path.
    // Where the ring is drawn relative to the focus centre (cm, world). The
    // hit test and the focus match still use the real centre.
    float ringOffset[3]={};
};
// ILLUMIN laser-room lift. These controls have no direct action. The two
// spatial triggers (#177 and #180) test Use plus focus and start tracker #175.
// Path #174 hands control to the other stop through #181 or #182 after 5 s.
// Keep them out of the visual and gaze-selection list.
inline constexpr Item liftStops[] = {
    {0xE0AAC19C42AA9800ull,0x0000000000000000ull,{-15970,1480,-24000},"LOWER LIFT",false},
    {0xE0AAC19C42ACC400ull,0x0000000000000000ull,{-15950,2310,-24000},"UPPER LIFT",false},
};
// ILLUMIN. The two hall buttons have no SpatialGuid in their focus
// state. Their separate triggers #724/#728 check Use and focus in a
// 200 x 300 x 200 volume. The recall triggers own their standing tests.
struct Panel {
    Item button;
    unsigned long long trigger;
    bool moving=false;
    bool hall=false;
};
inline constexpr Panel controls[] = {
    {{0x94CA6B9A06B23C00ull,0x0000000000000000ull,{-13050,2750,-14682},"HALL LIFT DOWN",false},0x94CA6B9A06B23C01ull,false,true},
    {{0xE0AAC51B9C914800ull,0x0000000000000000ull,{-13050,2380,-14682},"HALL LIFT UP",false},0xE0AAC51B9C914801ull,false,true},
    {{0xE0AAC69E94748400ull,0x0000000000000000ull,{-15750,2385,-10010},"CALL LIFT BELOW",false},0xE0AAC69E9474B800ull},
    {{0xE0AAC69E94779400ull,0x0000000000000000ull,{-15750,2710,-10010},"CALL LIFT ABOVE",false},0xE0AAC69E94779402ull},
    // Coupler #877 carries the button and its standing volume. Its direct
    // action #893 must go through TestPress to start the tracker.
    {{0xE0AAC69E94452C00ull,0xAE5A8A5FC6322000ull,{-15700,2400,-9875},"RIDE LIFT",false},0xAE5A8A5FC6322000ull,true},
    {{0xE0AAC29C5116D801ull,0xE0AAC29C50E16801ull,{-12385,2270,-13400},"CYCLE CAMERAS",false},0xE0AAC29C5116D800ull}
};
inline bool ScriptedPanel(const Item* item)
{
    if (!item) return false;
    if (item->spatialSwitch || item==&liftStops[0] || item==&liftStops[1]) return true;
    for (const auto& p:controls) if (&p.button==item) return !p.moving;
    return false;
}
// #724/#728 exchange the hall controls. On path #958 key 0 (#881)
// enables the upstairs recall, key 1 (#884) enables the downstairs one.
inline const Item* ArrivalControl(const Panel& panel,float height)
{
    if (&panel==&controls[0]) return &controls[1].button;
    if (&panel==&controls[1]) return &controls[0].button;
    if (&panel==&controls[2]) return &controls[3].button;
    if (&panel==&controls[3]) return &controls[2].button;
    if (panel.moving) return &controls[height<2550.f ? 2 : 3].button;
    return nullptr;
}
inline constexpr unsigned long long gravitySequence=0xE0AAC31C35828C00ull;
inline constexpr unsigned long long gravityRoom=0xE0AACC1C3057D800ull;
inline constexpr unsigned long long gravityWalls[]={0xE0AAC39EF4DFBC00ull,0xE0AAC39EF4E59000ull};
// FLYNOBJS, Hangar A. Each of these uses the game's normal TestPress.
// Rings only, no text (user, Dec 20): labels off here, native captions blank
// in tutorial_text.hpp and HideHangarLiftLabel.
// #162 -> #163 lowers the big door lift. #158 -> #157 lowers the
// saucer platform. Its centre triggers #165/#170 automatically.
inline constexpr Item hangarLift{0x94CA61D9E815D800ull,0x94CA61D9E8171800ull,
    {-16700,2130,-12845},"HANGAR LIFT",false,0,800.f,false,false,false,false};
inline constexpr Item ufoAccess{0x94CA6BD895838000ull,0x94CA6DD895760400ull,
    {-16800,950,-11100},"UFO ACCESS",false,0,800.f,true,true,false,false};
// #187 enables #184 inside the saucer. The player must be in #177's
// volume. #180 changes #161 from negative to positive. Both states use
// the same action #160, so that GUID alone cannot identify a ready panel.
inline constexpr Item ufoCharge{0x94CA6298B6774C03ull,0x94CA6998B6359000ull,
    {-17875,1530,-9800},"CHARGE UFO",false,0,1000.f,true,true,false,false};
inline constexpr Item ufoFire{0x94CA6F59E36E0801ull,0x94CA6F59E36E0800ull,
    {-16120,925,-11075},"UFO CONTROL",false,0,800.f,true,true,false,false};
// FLYNOBJS Hangar B #354: TOPHAT -> #346, original positive yellow circle.
// The user wants the ring alone, without a floating title or instructions.
inline constexpr Item topHat{0x94CA6598DBAB4400ull,0x65F50D18B0CE2800ull,
    {-6516.6035f,1900,-11805.462f},"TOPHAT",false,0,800.f,true,false,false,false};
inline constexpr Item saucerLift{0x94CA64DC2BE8F000ull,0x94CA64DC2BE96800ull,
    {-6569,1623,-9914},"SAUCER LIFT",false,0,800.f,false,true,false,false};
// #371 and #379 both check Use and focus. #370 travels with coupler #384;
// #380 is the fixed call panel, positive only when the platform is away.
inline constexpr Item hangarRide{0x94CA665C567BA000ull,0x94CA665C567C3800ull,
    {-7900,525,-11735},"HANGAR PLATFORM",false,0,800.f,false,false,false,false,1.f,0.f,false,true,true};
inline constexpr Item hangarCall{0xE0AAC89D79AAE801ull,0xE0AAC89D79AAE800ull,
    {-7839.9985f,520,-11545.001f},"CALL HANGAR PLATFORM",false,0,800.f,false,false,false,false,1.f,0.f,false,true};
inline bool HangarReturn(const Item& item)
{
    return item.guid==hangarRide.guid || item.guid==hangarCall.guid;
}
// Use the actual panel height and player's feet to allow X from the platform
// or directly beside the recall button, never from a different floor.
inline bool ReturnReach(const Item& item,const float centre[3],const float feet[3])
{
    if (!HangarReturn(item)) return false;
    const float dx=feet[0]-centre[0], dz=feet[2]-centre[2];
    return dx*dx+dz*dz<=250.f*250.f && std::fabs(feet[1]-(centre[1]-125.f))<=120.f;
}
inline bool MatchesCentre(const Item& item,const float* centre)
{
    float d2=0;
    for (int k=0;k<3;++k) d2+=(centre[k]-item.position[k])*(centre[k]-item.position[k]);
    return d2 <= (item.moving ? 1200.f*1200.f : 4.f);
}
inline bool HangarPanel(const Item& item)
{
    return item.guid==hangarLift.guid || item.guid==ufoAccess.guid ||
           item.guid==ufoCharge.guid || item.guid==ufoFire.guid || item.guid==topHat.guid ||
           item.guid==saucerLift.guid || item.guid==hangarRide.guid || item.guid==hangarCall.guid;
}
// LIESPAST, Echelon 4 reception. Retail #519 is the yellow DOOR_UNLOCKED
// circle. #517 only defines where to stand. Native TestPress runs #505
// once, opening door #11 before starting scientist sequence #573.
// Ring only. The title identifies the control in the log.
inline constexpr Item researchDesk{0x94CA6C1DA6DAD800ull,0x94CA6C5AE5B9DC00ull,
    {-15050,2400,-9425},"DOOR CONTROL",false,0,800.f,true,false,false,false};
// LIESPAST stairwell. #458 and checkpoint restore #462 enable #315
// alongside the destructible conduit. Its locked action is zero. #109
// moves the climbing field, removes this control and lowers #319.
inline constexpr Item ladderControl{0x94CA625B0E3FA801ull,0x94CA625B0E3FA800ull,
    {-11725,2325,-16225},"LADDER CONTROL",false,0,1200.f,true,false,false,false};
// CAVES excavation gate behind the two turrets. #427 EX04_DIS_GATE_CONTROLS
// starts Positive with no standing area (2 m reach, 12 m view). TestPress
// runs #426: gate #C4CD78989202E400 to Closed, arms walk-through #469 and,
// with the v0.9.69 level patch, saves EX04_EXC2_CHECKPT3. Ring only.
inline constexpr Item gateControls{0xC4CD789892156400ull,0xC4CD78989214B800ull,
    {5882,-6010,8985},"GATE CONTROLS",false,0,1200.f,true,false,false,false};
// BOARDING tunnel wall. #623 EX04_DYNAMITE opens the case (#622, C4 Count
// +1, sets #625 Positive); the v0.9.77 level patch widens its reach to
// 2.5 m. #625 places the charge through #628 and arms bullet trigger #627
// on it: shooting the placed dynamite blows the wall. Ring only.
inline constexpr Item dynamiteCase{0xA91CA918957B5000ull,0xC4CD7F184645DC00ull,
    {12870,-5950,17100},"DYNAMITE",false,0,800.f,true,false,false,false};
// BOARDING manned turrets. "Turret 1/2 Focus" #229 / #232 run "085 Get In
// Turret 1/2" #226 / #231 (native reach 3 m with line of sight). Both start
// inactive until "085 Activate Turret 1/2" #228 / #233 switch them on.
inline constexpr Item turretOne{0x82D6051B0A241400ull,0x82D6051B0A133400ull,
    {10545,-5845,17180},"TURRET",false,0,1200.f,true,false,false,false};
inline constexpr Item turretTwo{0x82D6051B0A2AAC02ull,0x82D6051B0A2AAC01ull,
    {10495,-5844,16050},"TURRET",false,0,1200.f,true,false,false,false};
inline constexpr Item dynamiteWall{0xC4CD7D184680CC00ull,0xC4CD77188B055800ull,
    {13360.594f,-5973.754f,19592.77f},"PLACE DYNAMITE",false,0,800.f,false,false,false,false};
// ASCEND1 #442, the platform control leading to the Gray arena.
inline constexpr Item grayLift{0xA91CAD9B2ED78800ull,0xA91CAD5B2DFDC400ull,
    {-16400,570,-16675},"LIFT",false,0,800.f,false,false,false,false};
// User, Dec 21: no yellow rings once in the alien base, from "The Grays" to the end of the
// game: ASCEND1 (The Grays), ASCEND2 (Descent), ASCEND3 (The Ascension) and EXIT (The Last
// Exit). See AlienBasePanel. X is unchanged.
inline constexpr Item mesonTerminal{0xA91CA11B4DE15800ull,0xA91CA75B24BEDC00ull,
    {-18450,2025,-21900},"WEAPON SHIELD",false,0,800.f,false,false,false,false};
inline constexpr Item containmentA{0xA91CA75A9A7A4C01ull,0xA91CA75A9A7A4C00ull,
    {-19525,2025,-22550},"CONTAINMENT LOCK",false,0,800.f,false,false,false,false};
inline constexpr Item containmentB{0xA91CA75A9A787000ull,0xA91CA75A9A769800ull,
    {-19550,2025,-21225},"CONTAINMENT LOCK",false,0,800.f,false,false,false,false};
inline bool MesonPanel(const Item& item)
{
    return item.guid==mesonTerminal.guid || item.guid==containmentA.guid || item.guid==containmentB.guid;
}
// ASCEND2 entry room, where two Grays play Gray_WorkOnComputer (#377/#378):
// item dispenser focus #363 on the right runs #360 (ammo from the wall).
// (No ring since Dec 21; this is where it goes if it returns.)
// User, Dec 18: the ring sat behind the terminal. The console sounds are at
// -X and the room (cover node #353, dispenser emitter #362) at +X, so the
// ring is drawn 60 cm toward +X, in front of the panel.
inline constexpr Item grayRoomDispenser{0xA91CAF9D77848C0Cull,0xA91CAF9D77848C09ull,
    {-9525,-3350,-17500},"DISPENSER",false,0,800.f,false,false,false,false,1.f,0.f,false,false,false,{60.f,0.f,0.f}};
// ASCEND2 lift past the long corridor: #85 runs Elevator #86. Its native
// SpatialGuid #244 (1 x 4 x 1 m) is where the player must stand.
inline constexpr Item corridorLift{0xA91CA39B9D04C802ull,0xA91CA39B9D489800ull,
    {-2673,-3314,-17500},"LIFT",false,0,800.f,false,false,false,false};
// ASCEND2, the later lifts and bridge extenders (no rings since Dec 21). #91 runs Elevator #90 (stand in #243); it starts Negative
// until #116 sees the Gray shield die. #96 runs Elevator #97 (stand in #127).
// Bridge controls #92 and #120 both run #93, which extends the bridge and
// swaps which of the two is active (#120 starts inactive).
inline constexpr Item shieldLift{0xA91CA39B9D4BA405ull,0xA91CA39B9D4BA403ull,
    {2045,-5294,-21095},"LIFT",false,0,800.f,false,false,false,false};
inline constexpr Item bridgeLift{0xA91CA39B9D518C02ull,0xA91CA39B9D518C03ull,
    {2050,-8394,-14300},"LIFT",false,0,800.f,false,false,false,false};
inline constexpr Item bridgeNear{0xA91CA39B9D501800ull,0xA91CA39B9D501802ull,
    {1875,-8400,-20725},"BRIDGE EXTENDER",false,0,800.f,false,false,false,false};
inline constexpr Item bridgeFar{0xA91CA65B9DC20401ull,0xA91CA39B9D501802ull,
    {2175,-8400,-15375},"BRIDGE EXTENDER",false,0,800.f,false,false,false,false};
// EXIT (Ground Zero), the mothership cave. Ground switch #332 runs "Take
// Elevator Up" #368 (armed by #333 at the lift). Upstairs, bridge control
// #538 runs "Bridge Controls" #563: the cave bridge extends and "OneTime Core
// Preps" #537 (ONCE, DESTROY) arms the top switch #334 ("Take Elevator
// Down" #369, stand in #335) and Checkpoint1. #538 stays live afterwards, so
// its ring is dropped once #537 is gone (focus.cpp).
inline constexpr unsigned long long exitCorePreps=0x94CA6C593E438800ull;
inline constexpr unsigned long long exitTakeDown=0xA91CA21D2EFB8C00ull;
inline constexpr Item exitLiftUp{0xA91CA09C75944802ull,0xA91CA21D2EF86800ull,
    {19242.678f,150,-107.322f},"LIFT",false,0,800.f,false,false,false,false};
inline constexpr Item exitLiftDown{0xA91CA61C7626B801ull,0xA91CA21D2EFB8C00ull,
    {19167.678f,1350,-107.322f},"LIFT",false,0,800.f,false,false,false,false};
inline constexpr Item exitBridge{0x94CA6C593E489400ull,0xA91CA09C75944800ull,
    {9800,1325,-2050},"BRIDGE CONTROL",false,0,800.f,false,false,false,false};
// ILLUMIN "Turret Lab", the giant weapon started from two terminals (user, Dec
// 20: yellow ring on both). Neither has an action of its own: spatial triggers
// #1138 (charge, destroys #1139 when it runs) and #1118 "Initiate Firing
// Sequence" check Use plus focus. #1197 holds #1123 Negative for 10 s while
// the weapon fires. Rings only; X keeps its normal path to the triggers.
inline constexpr Item weaponCharge{0x94CA6A1A319B3800ull,0x0000000000000000ull,
    {-16875,3100,-17700},"CHARGE WEAPON",false,0,800.f,true,false,false,false};
inline constexpr Item weaponFire{0x94CA6B1895B17002ull,0x0000000000000000ull,
    {-16050,2700,-18300},"FIRE WEAPON",false,0,800.f,true,false,false,false};
inline bool WeaponTerminal(const Item& item)
{
    return item.guid==weaponCharge.guid || item.guid==weaponFire.guid;
}
// The user's rule since Dec 21 (v0.1.110): no lift has a ring, in any level.
// X on them is unchanged.
inline bool Lift(const Item& item)
{
    return item.guid==hangarLift.guid || item.guid==saucerLift.guid || HangarReturn(item) ||
           item.guid==grayLift.guid || item.guid==corridorLift.guid || item.guid==shieldLift.guid ||
           item.guid==bridgeLift.guid || item.guid==exitLiftUp.guid || item.guid==exitLiftDown.guid;
}
// User, Dec 18: the half-size round rings tried in ASCEND2 were approved for
// every indicator, yellow and coloured alike. Every ring is drawn round.
inline float RingSize(const Item&)
{
    return .5f;
}
// ASCEND3 "DoorShield Control" (#256, user, Dec 21): runs #263, which removes the
// shield (#255, energy_door.cpp) before the second generator, and this point too.
inline constexpr Item doorShield{0xA91CA95D83128800ull,0xA91CA95D83206000ull,
    {7925,-11925,-32375},"DOOR SHIELD",false,0,800.f,false,false,false,false};
// Alien base controls: no rings (user, Dec 21); X by native proximity.
inline bool AlienBasePanel(const Item& item)
{
    return item.guid==grayLift.guid || MesonPanel(item) ||
           item.guid==grayRoomDispenser.guid || item.guid==corridorLift.guid ||
           item.guid==shieldLift.guid || item.guid==bridgeLift.guid ||
           item.guid==bridgeNear.guid || item.guid==bridgeFar.guid ||
           item.guid==exitLiftUp.guid || item.guid==exitLiftDown.guid || item.guid==exitBridge.guid ||
           item.guid==doorShield.guid;
}
// LIESPAST. #854 and #858 destroy their pickups and add one battery each.
// #850 -> #861 -> #852 installs one per press. #848 uses #847 in BOTH
// states. Only its positive state after the second installation is ready.
inline constexpr Item lunarBatteryA{0x94CA6BD91AD07400ull,0x94CA6BD91ACD5000ull,
    {-8341.894f,-629,-22883.207f},"LUNAR BATTERY A",false,0,800.f,true,false,false,false};
inline constexpr Item lunarBatteryB{0x94CA6BD91ADD7401ull,0x94CA6BD91ADD7403ull,
    {-10266.954f,-633,-25812.096f},"LUNAR BATTERY B",false,0,800.f,true,false,false,false};
inline constexpr Item lunarSocket{0x94CA64D90FE2C400ull,0x94CA6BD91AE86400ull,
    {-7700,-605,-24660},"LUNAR BATTERY SOCKET",false,0,800.f,true,false,false,false};
inline constexpr Item lunarLaunch{0x94CA67D90F03E400ull,0x94CA67D90F01E000ull,
    {-8765,-520,-28075},"LUNAR LAUNCH",false,0,800.f,true,false,false,false};
inline bool LunarPanel(const Item& item)
{
    return item.guid==lunarBatteryA.guid || item.guid==lunarBatteryB.guid ||
           item.guid==lunarSocket.guid || item.guid==lunarLaunch.guid;
}
// LIESPAST #852 moves the first pack (#859) from below the floor
// onto marker #849. Read the current scene so an early installation,
// either pickup order and a checkpoint reload all give the same count.
struct LunarProgress
{
    bool a=false,b=false;
    int installed=-1; // unknown if the pack cannot be verified
    int Collected() const { return 2-int(a)-int(b); }
    bool Empty() const { return installed>=0 && Collected()==installed; }
    static int Placed(const float p[3]) {
        if (std::fabs(p[0]+7724.f)<=2 && std::fabs(p[1]+650.f)<=2 && std::fabs(p[2]+24666.f)<=2) return 1;
        if (std::fabs(p[0]+7725.f)<=2 && std::fabs(p[1]+800.f)<=2 && std::fabs(p[2]+24675.f)<=2) return 0;
        return -1;
    }
};
// LASTSTND #48, ALAMO_FOCUS_COMM -> Player Turn Pip On. Ring only.
inline constexpr Item lastStandPanel{0xA91CABD6963FE400ull,0xA91CA35687684C00ull,{-2815,510,-1490},
    "COMM CONSOLE",false,0,800.f,true,false,false,false};
// SIDETRCK "Life or Death", the arm room at BLACK0-2-CP1 (user, Dec 22: a
// yellow ring on the terminal and on the maintenance access door). The arm
// console #825 has two uses: Negative runs #856 (find the card), Positive
// (card held, #826) runs #823, which starts the arm room and switches on the
// door control #792. One entry per state, so the ring stays until the second
// use turns the console off. Rings only, no added text.
inline constexpr Item armConsoleLocked{0xEC33C31C46A4E400ull,0xEC33C39D34650400ull,
    {-9435,-6395,28335},"ARM CONSOLE",false,0,800.f,true,false,false,false};
inline constexpr Item armConsole{0xEC33C31C46A4E400ull,0xEC33C31C469EA400ull,
    {-9435,-6395,28335},"ARM CONSOLE",false,0,800.f,true,false,false,false};
inline constexpr Item maintenanceDoor{0xEC33CC5BE7C28C00ull,0xEC33CC5BE7C49C00ull,
    {-9310,-6020,31410},"MAINTENANCE DOOR",false,0,800.f,true,false,false,false};
inline constexpr Item items[] = {
    lastStandPanel,
    // LASTSTND ammo quest: ALAMO_FOCUS_AMMO -> Pickup Ammo 1, which arms
    // both ALAMO_FOCUS_LOADTURRET points. Load Turret 1 needs Item 1, Load
    // Turret 2 needs Ammo Box 2 > 0; ALAMO_FOCUS_USETURRET -> Man Turret.
    {0xA91CA7D6B731E000ull,0xA91CA2D642D5F000ull,{5690,-45,-3715},"AMMO CRATE",false,0,500.f,true,true},
    {0xA91CAAD700690800ull,0xD5C25A165C306C00ull,{911,-250,-3450},"LOAD TURRET",false,0,500.f,true,true},
    {0xA91CAAD7006A5000ull,0xD5C25C965BEB3000ull,{788,-250,-6350},"LOAD TURRET",false,0,500.f,true,true},
    {0x82D6031BB8501C00ull,0x82D6065AE0991400ull,{810,-250,-3630},"MAN TURRET",false,0,500.f,true,true},
    // GETBIG
    // v0.1.28 (user, Dec 18): ring only, no hint text (#211).
    {0xA91CA8578F3D6400ull,0xA91CA6999E38F000ull,{-6854,95,-10486},"CRANE CONTROLS",false,0,500.f,true,false,false,false},
    // v0.1.30 (user, Dec 18): ring only, no hint text (#212).
    {0xA91CA8578F3E8400ull,0xA91CA8D7989C2C00ull,{-7699,98,-7506},"HANGAR DOOR",false,0,500.f,true,false,false,false},
    // ILLUMIN. The first card uses a spatial condition on the focus
    // object itself, so the direct action GUID is deliberately zero.
    {0x4F0C6E9F0EBAA400ull,0x0000000000000000ull,{-17530,2215,-25320},"BLUE SECURITY CARD",true,0x499BFF},
    {0x4F0C6E9F0EC28800ull,0xE0AAC21C45B73800ull,{-16975,2345,-26330},"CARD READER",false},
    {0xE0AAC31C35797C01ull,0xE0AAC31C35797C02ull,{-13980,3035,-11820},"YELLOW KEYCARD",true,0xFFE12C},
    // MUTATION
    {0xCD58801C7B463800ull,0xCD588C98B4EF3400ull,{-15375,-2900,12905},"YELLOW SECURITY CARD",true,0xFFE12C},
    // ONEOFTHM
    {0x80CED65B97D85C00ull,0x80CED61B2E0BE800ull,{-16975,325,28375},"ORANGE SECURITY CARD",true,0xFF962C},
    // SEARCH
    // beta v0.1.20 (user, Dec 18): the two key card readers (#506/#507) that
    // open the shotgun door get the small yellow ring, without a label.
    // v0.1.23: the ring shows in both states, card held or not (AlwaysRing).
    {0xC4CD7E57AEE81800ull,0xC4CD7E57AEE63400ull,{-8695,129,3921},"YELLOW READER",false,0,500.f,true,false,false,false},
    {0xC4CD7E57AEE8B400ull,0xC4CD7E57AEE63C00ull,{-9319,130,3926},"RED READER",false,0,500.f,true,false,false,false},
    // Ring only, no floating hint (user, Dec 18).
    {0xAE5A8BDABF21F400ull,0xAE5A8BDABF21F401ull,{-12979,148,-841},"BLUE SECURITY PASS",true,0x499BFF,500.f,false,false,false,false},
    {0xAE5A8B1ABF671800ull,0xC4CD7E57AED78C00ull,{-4861,8,-1372},"YELLOW KEYCARD",true,0xFFE12C,500.f,false,false,false,false},
    // Ring only, no floating hint (user, Dec 18).
    {0xAE5A80DC6F677801ull,0xC4CD7E57AEE48400ull,{-8292,73,1912},"RED KEYCARD",true,0xFF4646,500.f,false,false,false,false},
    // The data-center comm terminal (#985): ring only. It is never chosen by
    // X; a scanner hold completes it (comms::Hold). See MissionTarget.
    {comms::terminalId,comms::actionId,{-9111,101,1754},"SCAN TERMINAL",false,0,800.f,true,false,false,false},
    // Severed arms (user, Dec 18): yellow ring above each, no label. #766 lies
    // by the armory (positive from the start, runs #765). #713 rides coupler
    // #680 and turns positive later (#661/#673/#674), running #714.
    {0xAE5A885A9FF3A800ull,0xAE5A885A9FF22C00ull,{-15147,12,-2},"SEVERED ARM",true,0,700.f,true,false,false,false,1.f,20.f},
    {0xAE5A8CDB3A36B801ull,0xAE5A8CDB3A370800ull,{-14610,25,-2326},"SEVERED ARM",true,0,800.f,true,false,false,false,1.f,20.f,false,false,true},
    // The armory's two hand scanners #663/#665 (user, Dec 18): ring only,
    // while positive (#662/#664). #714/#765 set them positive with the arm.
    {0xAE5A885AA0337801ull,0xAE5A885AA0337800ull,{-12742,105,159},"HAND SCANNER",false,0,800.f,true,false,false,false},
    {0xAE5A885AA06DCC03ull,0xAE5A885AA06DCC00ull,{-12743,106,-159},"HAND SCANNER",false,0,800.f,true,false,false,false},
    // SIDETRCK
    {0xEC33CC1C7B4FC800ull,0xEC33CC1C7B545400ull,{-9135,-6095,31770},"BLUE MAINT KEYCARD",true,0x499BFF},
    armConsoleLocked, armConsole, maintenanceDoor,
    // ILLUMIN uncensored branch (#244 removes the card path above). Focus #191 on the
    // head: Use while focused runs #190, which removes the head, sets the
    // scanner focus #189 Positive and shows BLK2_HEADTAKEN. #189 Positive plus
    // Use runs #188 (TriggerGuid), which opens the next room. #191 also uses a
    // spatial condition, so its action GUID is zero.
    {0xE0AAC21C45B1B000ull,0x0000000000000000ull,{-17619,2225,-25330},"SEVERED HEAD",true,0,500.f,true,false,true,false,.55f,25.f,true},
    {0xE0AAC21C45B59800ull,0xE0AAC21C45B73800ull,{-16975,2345,-26330},"RETINAL SCANNER",false,0,500.f,false,false,false,false,1.f,0.f,true},
    // ILLUMIN #79 uses #80 as both TriggerGuid and SpatialGuid. Let #80
    // run the mirror, laser and door sequence before #79 can turn itself off.
    // The nearby #64 OPEN_CAGES has its own spatial trigger, #65.
    {0xE0AACD9BE1467000ull,0xE0AACD9BE1476400ull,{-16385,1455,-24770},"ROTATE MIRROR",false,0x389BFF,800.f,true,false,false,false,.5f,0.f,false,true},
    // ILLUMIN #833 drops the platforms, then enables #853 and #854.
    // Both TriggerGuid and SpatialGuid refer to #854, which raises #824,
    // restarts all three engines and removes itself after the sequence.
    {0xE0AAC31C357E0800ull,0xE0AAC31C35828C00ull,{-13700,2320,-11490},"ANTI-GRAVITY",false,0,800.f,true,false,false,false,1.f,0.f,false,true},
    hangarLift, ufoAccess, ufoCharge, ufoFire, topHat, saucerLift, hangarRide, hangarCall,
    researchDesk, lunarBatteryA, lunarBatteryB, lunarSocket, lunarLaunch, ladderControl,
    gateControls, dynamiteCase, dynamiteWall, turretOne, turretTwo, grayLift, mesonTerminal, containmentA, containmentB,
    grayRoomDispenser, corridorLift, shieldLift, bridgeLift, bridgeNear, bridgeFar,
    exitLiftUp, exitLiftDown, exitBridge, doorShield, weaponCharge, weaponFire,
};

// SEARCH shotgun-door readers #506/#507: start Negative (no action) and turn
// Positive when their card is held. Their ring shows in either state (user,
// Dec 18: the reader without its card had no ring).
inline bool AlwaysRing(const Item& item)
{
    return item.guid==0xC4CD7E57AEE81800ull || item.guid==0xC4CD7E57AEE8B400ull;
}

inline float Distance2(const float a[3], const float b[3])
{
    float sum=0;
    for (int i=0;i<3;++i) sum+=(a[i]-b[i])*(a[i]-b[i]);
    return sum;
}

// Lift and scripted controls keep their own standing rules. Some switch
// themselves off when pressed outside their script, so never widen them.
inline bool OwnRules(unsigned long long guid)
{
    for (const auto& s:liftStops) if (s.guid==guid) return true;
    for (const auto& p:controls) if (p.button.guid==guid) return true;
    for (const auto& i:items) if (i.guid==guid) return i.spatialSwitch;
    return false;
}

struct Target
{
    const Item* item=nullptr;
    comms::Terminal state{};
    float score=0;

    void Consider(const Item& candidate, comms::Terminal live, const float head[3],
                  const float forward[3], const float hands[][3], int count)
    {
        const float d2=Distance2(live.centre,head);
        if (!live.object || !(d2>1 && d2<candidate.viewRange*candidate.viewRange)) return;
        float dot=0;
        for (int i=0;i<3;++i) dot+=(live.centre[i]-head[i])*forward[i];
        const bool lift=candidate.guid==hangarLift.guid;
        // Keep the original standing area (#517 at the desk, #212 at the
        // ladder), 2 m limit and sight line. No hand or head aim needed.
        const bool proximity=(candidate.guid==researchDesk.guid || candidate.guid==ladderControl.guid ||
                              candidate.guid==gateControls.guid || candidate.guid==dynamiteCase.guid ||
                              candidate.guid==dynamiteWall.guid || candidate.guid==turretOne.guid ||
                              candidate.guid==turretTwo.guid || AlienBasePanel(candidate) || LunarPanel(candidate)) &&
                             live.close && live.standing && live.visible;
        if (lift) {
            // No reticle or gaze requirement: the original standing, range
            // and line-of-sight gates define where X can use this lift.
            if (!live.close || !live.standing || !live.visible) return;
        } else if (!proximity && !(dot>0)) return;
        // Measure from the item, ignoring the engine's inflated culling box.
        // Accept a 30 degree gaze or either hand within 65 cm.
        live.aimed=lift || proximity || (dot>0 && dot*dot>=.75f*d2);
        float reach=65.f;
        if (candidate.floorAim)
        {
            // Turret load points sit at the platform floor: 45 degrees
            // either side of the head's heading, within 2.5 m, or a hand
            // within 90 cm.
            const float dx=live.centre[0]-head[0], dz=live.centre[2]-head[2];
            const float flat2=dx*dx+dz*dz, f2=forward[0]*forward[0]+forward[2]*forward[2];
            const float flatDot=dx*forward[0]+dz*forward[2];
            const float threshold=.5f;
            if (flat2<1.f || (flatDot>0 && flatDot*flatDot>=threshold*flat2*f2 && flat2<=250.f*250.f))
                live.aimed=true;
            reach=90.f;
        }
        for (int h=0;h<count;++h)
            if (Distance2(live.centre,hands[h])<=reach*reach) live.aimed=true;
        if (candidate.areaUse && live.standing) live.aimed=true;
        const float rank=(live.Ready()?4.f:0.f)+(live.aimed?2.f:0.f)+dot/std::sqrt(d2)-d2/500000.f;
        if (!item || rank>score) { item=&candidate; state=live; score=rank; }
    }

    const char* Hint() const
    {
        if (!state.close) return "MOVE CLOSER";
        if (!state.standing) return "STAND IN FRONT";
        if (!state.visible) return "CLEAR VIEW";
        if (!state.aimed) return item->replaceNative ? "LOOK AT IT" : item->card ? "LOOK AT CARD" : item->floorAim ? "FACE THE CIRCLE" : "LOOK AT PANEL";
        return item->card ? "TAP X TO TAKE" : "TAP X TO USE";
    }
};
} // namespace vr::mission

