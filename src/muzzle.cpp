#include "muzzle.hpp"

#include "ammo.hpp"
#include "config.hpp"
#include "gamestate.hpp"
#include "rifle.hpp"
#include "shotgun.hpp"
#include "sound.hpp"
#include "log.hpp"
#include "stereo.hpp"
#include "wheel.hpp"

#include <windows.h>
#include <MinHook.h>

#include <cmath>
#include <algorithm>
#include <cstdint>
#include <cstring>

// ---------------------------------------------------------------------------
// Two places in the retail A51.exe (image base 0x400000), found in its disassembly
// against NewWeapon.cpp:
//
// new_weapon::FireWeapon (NewWeapon.cpp:786), 0046C0C0. Whole-program optimised:
//   ESI = this, EDX = &InitRot, ECX = &Owner; on the stack &InitPos, &BaseVelocity,
//   &Power, iFirePoint (ret 10h). It calls FireWeaponProtected (vtable +1C4h, the
//   SMP's is 0049F950), which creates the bullet at InitPos along InitRot, then
//   InitMuzzleFx (vtable +1E0h, 0046DDD0).
//     0046C0C0  8B 06        mov eax,[esi]
//               53 57        push ebx / push edi
//               8B 7C 24 18  mov edi,[esp+18h]      ; iFirePoint
//
// new_weapon::AdvanceMuzzleFX (NewWeapon.cpp:1559, vtable +1DCh, 0046D540): per fire
// point, L2W = firing bone L2W (pre-translated by its bind position), then
//     0046D780  8D 74 24 70                 lea esi,[esp+70h]       ; &L2W
//     0046D784  F3 0F 11 84 24 AC 00 00 00  movss [esp+0ACh],xmm0
//     0046D78D  E8 8E AB 14 00              call 005B8320           ; fx_handle::SetTransform
//   with EDI = &m_MuzzleFX[i] (this + 530h + 4 i), ESI = &L2W.
//
// For the player's SMP rifle (single / dual) the flash's L2W is moved onto the gun
// as the mod draws it, and the shot's InitPos / InitRot are replaced by the drawn
// barrel's muzzle and direction (stereo::GunMuzzle).
// ---------------------------------------------------------------------------
namespace {

constexpr DWORD kFireRva     = 0x0006C0C0;
constexpr DWORD kSetFxRva    = 0x0006D780;   // checked from here; hooked at +0x0D (the call)
constexpr DWORD kSetFxCall   = 0x0006D78D;
constexpr DWORD kMuzzleFxOff = 0x530;
const unsigned char kFireBytes[]  = { 0x8B, 0x06, 0x53, 0x57, 0x8B, 0x7C, 0x24, 0x18, 0x57, 0x51, 0x8B, 0x4C, 0x24, 0x1C, 0x52 };
const unsigned char kSetFxBytes[] = { 0x8D, 0x74, 0x24, 0x70, 0xF3, 0x0F, 0x11, 0x84, 0x24, 0xAC, 0x00, 0x00, 0x00,
                                      0xE8, 0x8E, 0xAB, 0x14, 0x00 };

// weapon_bbg::AdvanceReloadFx (WeaponBBG.cpp:1396), player branch. The
// recharge glow follows the "firepoint" bone (the barrel tip) as the game
// holds the gun. EBX = this, ESI = &L2W, EDI = &m_ReloadFxHandle (+680h):
//     004D5CC3  8D 74 24 10        lea esi,[esp+10h]
//     004D5CC7  8D BB 80 06 00 00  lea edi,[ebx+680h]
//     004D5CCD  E8 4E 26 0E 00     call 005B8320   ; fx_handle::SetTransform
// The NPC handle at +684h is set separately at 004D6079 and left alone.
constexpr DWORD kReloadFxRva  = 0x000D5CC3;
constexpr DWORD kReloadFxCall = 0x000D5CCD;
constexpr DWORD kReloadFxOff  = 0x680;
const unsigned char kReloadFxBytes[] = { 0x8D, 0x74, 0x24, 0x10, 0x8D, 0xBB, 0x80, 0x06, 0x00, 0x00,
                                         0xE8, 0x4E, 0x26, 0x0E, 0x00 };
void* s_reloadFxTrampoline = nullptr;
unsigned long s_glowMoved = 0;

void* s_fireTrampoline  = nullptr;
void* s_setFxTrampoline = nullptr;
bool  s_active          = false;
unsigned long s_shotsMoved = 0, s_shotsLeft = 0, s_flashesMoved = 0, s_faults = 0, s_pistolShots = 0;

// The shot's new start and direction (FireWeaponProtected reads them before returning).
alignas(16) float s_initPos[4] = {};
alignas(16) float s_initRot[4] = {};   // radian3: pitch, yaw, roll

// Dual SMGs and shotguns: one loaded count per gun, mirrored into the game's clip for
// its fire/discard state machine. The native total still tracks every round.
// Keep hand counts independent across wheel swaps and scanner restores.
struct PairLoad {
    const void* weapon=nullptr;
    int rounds[2]{};
    LONG pickup=0;
};
PairLoad rifles, shotguns;
ULONGLONG s_shotAt[2]{};
// Dual shotgun flash diagnostics, per hand (0 left, 1 right): confirmed shots,
// flash frames placed on the drawn barrel, and flash frames left where the game had them.
unsigned long s_pairShots[2]{}, s_pairFlashMoved[2]{}, s_pairFlashKept[2]{};
PairLoad* pairLoad=&rifles;
bool        s_dualTrigger[2] = {};
bool        s_dualControl = false;
bool        s_dualDiscardPending = false;
uintptr_t   s_dualPlayer = 0;
int         s_dualTotal = 0;
int         s_lastSide     = 1;
unsigned long s_dualBlocked = 0, s_dualDiscards = 0;
// v0.1.62: a pull that hasn't fired yet stays wanted for 900 ms (a quick tap
// during the other gun's fire clip is no longer lost), and shots moved to
// the other barrel because that hand pulled.
ULONGLONG   s_pullAt[2] = {};
ULONGLONG   s_releaseUntil = 0;
unsigned long s_dualRedirected = 0, s_dualRetaps = 0;
constexpr ULONGLONG kPullWindowMs = 900;
bool DualWants(int h, ULONGLONG now)
{
    return s_dualTrigger[h] || (s_pullAt[h] && now - s_pullAt[h] < kPullWindowMs);
}

// player::ShouldSwitchToWeapon2 (PlayerCombat.cpp:1847) at 004FF4E0: after the dual
// check (ECX = this pickup makes the held weapon dual) and the profile's auto-switch flag (EBP):
//     004FF55B  85 ED     test ebp,ebp
//     004FF55D  5D        pop ebp
//     004FF55E  74 08        je 004FF568     ; auto-switch off: only the dual case
//     004FF560  8B 44 24 0C  mov eax,[esp+0Ch]   ; bFirstPickup
//     004FF564  85 C0        test eax,eax
//     004FF566  75 04        jne 004FF56C    ; -> compare the auto-switch ratings
//     004FF568  85 C9        test ecx,ecx    ; the dual case
// Rewritten from 004FF55E (user tests 2026-12-08: no switching to a "better" weapon, but
// a picked-up rifle seemed not to be taken at all - it went into the inventory unseen):
//     004FF55E  8B 44 24 0C  mov eax,[esp+0Ch]   ; a weapon picked up for the first time...
//     004FF562  85 C0        test eax,eax
//     004FF564  75 2D        jne 004FF593    ; ...is taken in hand (RetVal = TRUE)
//     004FF566  90 90        nop nop         ; otherwise only the dual case, as before
// The profile's auto-switch flag no longer matters; picking up one you already have never switches.
// Revised (user test 2026-12-08 late: the first scanner pickup put the scanner in hand as a weapon and
// broke the arms and controls). EBX is the item; INVEN_WEAPON_SCANNER = 1 is never taken in hand:
//     004FF55E  83 FB 01        cmp ebx,1             ; the scanner...
//     004FF561  74 07           je 004FF56A           ; ...only the dual case (never true for it)
//     004FF563  83 7C 24 0C 00  cmp dword [esp+0Ch],0 ; bFirstPickup
//     004FF568  75 29           jne 004FF593          ; first pickup: taken in hand (RetVal = TRUE)
//     004FF56A  E3 2F           jecxz 004FF59B        ; not the dual case: FALSE
//     004FF56C  (unchanged)     the dual case compares the auto-switch ratings, as before
constexpr DWORD kAutoSwitchRva = 0x000FF55B;
const unsigned char kAutoSwitchBytes[] = { 0x85, 0xED, 0x5D, 0x74, 0x08, 0x8B, 0x44, 0x24, 0x0C, 0x85, 0xC0, 0x75, 0x04,
                                           0x85, 0xC9, 0x74, 0x2F };
const unsigned char kAutoSwitchPatch[] = { 0x83, 0xFB, 0x01, 0x74, 0x07, 0x83, 0x7C, 0x24, 0x0C, 0x00, 0x75, 0x29,
                                           0xE3, 0x2F };
bool s_autoSwitchOff = false;

    
// Retail player::ReloadWeapon at VA 0x500690 receives player in EDI.
// 0x500690 reads m_CurrentWeaponItem at +0x244; 0x50072C returns false with ret 8.
constexpr DWORD kReloadRva = 0x00100690;
const unsigned char kReloadBytes[] = {
    0x8B, 0x87, 0x44, 0x02, 0x00, 0x00, 0x8B, 0x8C, 0xC7, 0xDC, 0x01, 0x00, 0x00
};
const unsigned char kReloadReturn[] = {0x33, 0xC0, 0x5E, 0xC2, 0x08, 0x00};
void* s_reloadTrampoline = nullptr;
bool s_reloadGuard = false;

int __cdecl BlocksNativeReload(uintptr_t player)
{
    __try
    {
        if (!player || player != vr::gamestate::CurrentPlayer())
            return 0;
        const int held = *reinterpret_cast<const int*>(player + 0x244);
        if (held==7 && s_active && vr::ammo::Active() && vr::wheel::SeparatePairs()) return 1;
        if (s_dualDiscardPending && player == s_dualPlayer &&
            (pairLoad==&shotguns ? held==6 : held==4 || held==5))
        {
            VR_LOG_INFO("Dual wield: skipped automatic reload during discard.");
            return 1;
        }
        if (held==8 && vr::gamestate::HoldsWeaponType("Sniper Rifle"))
            return vr::rifle::OwnsBButton();
        return held == 6 && vr::shotgun::Active() && vr::shotgun::Held();
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

__declspec(naked) void Detour_Reload()
{
    __asm
    {
        pushfd
        pushad
        push edi
        call BlocksNativeReload
        add esp, 4
        test eax, eax
        jnz skip
        popad
        popfd
        jmp dword ptr [s_reloadTrampoline]
    skip:
        popad
        popfd
        xor eax, eax
        ret 8
    }
}
int SideOf(int firePoint)
{
    return firePoint == 1 ? 0 : 1;   // FIRE_POINT_LEFT / FIRE_POINT_RIGHT (DEFAULT: right)
}

// Dual shotguns: the game's fire clip picks its own barrel, and a shot the
// mod blocks (that hand's trigger is up) can still start that barrel's flash,
// so a flash appeared on the gun that did not kick. Each flash is judged when
// it starts (first update after a 120 ms gap): it plays only if that side
// fired within 250 ms; otherwise it is hidden until it ends.
ULONGLONG s_fireAt[2]{}, s_flashSeen[2]{};
bool s_flashAllowed[2]{true,true};
unsigned long s_pairFlashHidden[2]{};
bool PairFlashAllowed(int side, ULONGLONG now)
{
    if (now - s_flashSeen[side] > 120)
        s_flashAllowed[side] = now - s_fireAt[side] < 250;
    s_flashSeen[side] = now;
    return s_flashAllowed[side];
}

bool HoldsDual()
{
    return vr::gamestate::Valid() && (vr::gamestate::HoldsWeaponType("Dual SMP Rifles") ||
        vr::gamestate::HoldsWeaponType("Dual Shotguns"));
}

bool Matches(const unsigned char* at, const unsigned char* bytes, size_t count)
{
    __try
    {
        return std::memcmp(at, bytes, count) == 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// PainMgr.cpp FillPainHealthProfileData, retail PC. 005126C7 uses
// "%s\Tweak_DamageTable.txt", offset 4, float. The multiplayer call
// shares that store, so check the filename as well as the profile.
// 005122BE reads the filename at esp+5CC before the push edi at 005122FB.
// 00512427..64 hashes the uppercase row (5381, *33 ^ char) into the
// 0x4xxxxxxx pain namespace and saves it at esp+14h (18h after push).
// 005124C4 saves the parsed value at esp+18h. Intercept only the float
// reload at 00512507. The original code stores it at [eax+edx].
void* s_damageTrampoline=nullptr;
bool DamageLayout(const unsigned char* base)
{
    constexpr unsigned char fileArg[]={0x8b,0x84,0x24,0xcc,5,0,0,0x8d,0x74,0x24,0x30};
    constexpr unsigned char savedEdi[]={0x57,0x8b,0x7c,0x24,0x40};
    constexpr unsigned char profile[]={0x81,0xe1,0xff,0xff,0xff,0x0f,0x8d,0x54,0x24,0x14,
        0x81,0xc9,0,0,0,0x40,0x52,0xbf,8,0xa4,0x91,0,0x89,0x4c,0x24,0x18};
    constexpr unsigned char value[]={0xf3,0x0f,0x11,0x44,0x24,0x18};
    constexpr unsigned char store[]={0x8b,0x8c,0x24,0xd8,5,0,0,0x85,0xc9,0x8b,0x94,0x24,0xd4,5,0,0,0x74,0x0d,
        0xf3,0x0f,0x10,0x44,0x24,0x18,0xf3,0x0f,0x11,4,0x10};
    constexpr unsigned char caller[]={0x8b,0,0x6a,1,0x6a,4,0x50,0xe8,0x89,0xfb,0xff,0xff};
    return Matches(base+0x1122BE,fileArg,sizeof fileArg) && Matches(base+0x1122FB,savedEdi,sizeof savedEdi) &&
           Matches(base+0x11244A,profile,sizeof profile) && Matches(base+0x1124C4,value,sizeof value) &&
           Matches(base+0x1124F5,store,sizeof store) && Matches(base+0x1126DB,caller,sizeof caller);
}

void __cdecl ScaleCampaignDamage(unsigned char* frame)
{
    static bool seen[2]{}, fault=false;
    __try {
        const auto id=*reinterpret_cast<const DWORD*>(frame+0x14);
        if (id!=0x46df533a && id!=0x49ba3ed3) return; // PLAYER_SNIPER and PLAYER_SNIPER_NOZOOM
        if (*reinterpret_cast<const int*>(frame+0x5D4)!=4 ||
            *reinterpret_cast<const int*>(frame+0x5D8)!=1) return;
        const auto path=*reinterpret_cast<const char* const*>(frame+0x5D0);
        if (!path) return;
        const char* name=path;
        unsigned i=0;
        for (;i<MAX_PATH && path[i];++i)
            if (path[i]=='\\' || path[i]=='/') name=path+i+1;
        if (i==MAX_PATH || _stricmp(name,"Tweak_DamageTable.txt")) return;
        auto& value=*reinterpret_cast<float*>(frame+0x18);
        if (!(value>0 && std::isfinite(value*2.f))) return;
        value*=2.f;
        const bool unzoomed=id==0x49ba3ed3;
        if (!seen[unzoomed]) {
            seen[unzoomed]=true;
            VR_LOG_INFO("Sniper: doubled campaign damage for PLAYER_SNIPER%s.",unzoomed ? "_NOZOOM" : "");
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        if (!fault) VR_LOG_WARN("Sniper: unreadable campaign row. Keeping the game's damage.");
        fault=true;
    }
}

__declspec(naked) void Detour_CampaignDamage()
{
    __asm {
        pushfd
        pushad
        lea eax,[esp+36]
        push eax
        call ScaleCampaignDamage
        add esp,4
        popad
        popfd
        jmp dword ptr [s_damageTrampoline]
    }
}

bool LongGunInHand(const void* weapon)
{
    if (!weapon || !vr::gamestate::Valid() || reinterpret_cast<uintptr_t>(weapon) != vr::gamestate::CurrentWeapon())
        return false;
    const char* type = vr::gamestate::CurrentWeaponType();
    return std::strcmp(type, "SMP Rifle") == 0 || std::strcmp(type, "Dual SMP Rifles") == 0 ||
           std::strcmp(type, "Dual Shotguns") == 0 || std::strcmp(type, "Sniper Rifle") == 0;
}

// Retail SMP FireWeaponProtected at VA 0049F950. EBX is this (0049F969).
// The hash is tagged as a pain profile at 0049F9F2 and stored at 0049F9FC.
// 0049FA3B passes that stack local to CreateBullet.
constexpr DWORD kSmpPainRva=0x0009F9FC;
constexpr unsigned char kSmpPainBytes[]={
    0x25,0xFF,0xFF,0xFF,0x0F,0x0D,0x00,0x00,0x00,0x40,
    0x89,0x44,0x24,0x10,0xC7,0x44,0x24,0x1C,0x00,0x00,0x00,0x00
};
void* s_smpPainTrampoline=nullptr;

DWORD __cdecl SmpPainForShot(const void* weapon,DWORD original)
{
    // PLAYER_DEAGLE is the Desert Eagle's native profile in every retail
    // campaign damage table. Both weapons use identical pain falloff tweaks.
    return vr::rifle::UseSmpSingleDamage(weapon) ? 0x489c71e7 : original;
}

__declspec(naked) void Detour_SmpPain()
{
    __asm {
        pushad
        pushfd
        push eax
        push ebx
        call SmpPainForShot
        add esp,8
        mov [esp+32],eax
        popfd
        popad
        jmp dword ptr [s_smpPainTrampoline]
    }
}

// The Desert Eagle in hand: its shots leave the drawn barrel too (user test Dec 8: the
// aim was slightly off with shots from the eyes). Its flash, sounds and timing are untouched.
bool PistolInHand(const void* weapon)
{
    if (!weapon || !vr::gamestate::Valid() || reinterpret_cast<uintptr_t>(weapon) != vr::gamestate::CurrentWeapon())
        return false;
    return std::strstr(vr::gamestate::CurrentWeaponType(), "Eagle") != nullptr;
}

// Returns 1 to skip the shot (that dual rifle is empty).
int __cdecl OnFire(const void* weapon, const float** initPosSlot, const float** initRotSlot, int* firePointSlot)
{
    __try
    {
        int firePoint = *firePointSlot;
        if (vr::wheel::Unarmed() && weapon && reinterpret_cast<uintptr_t>(weapon) == vr::gamestate::CurrentWeapon() &&
            vr::gamestate::HoldsScanner() == 0)
            return 1;
        if (vr::shotgun::Active() && vr::shotgun::Held() &&
            reinterpret_cast<uintptr_t>(weapon) == vr::gamestate::CurrentWeapon() &&
            vr::shotgun::BlocksFire())
            return 1;
        const bool pistol = PistolInHand(weapon);
        if (!LongGunInHand(weapon) && !pistol)
            return 0;
        if (!pistol && vr::rifle::BlockSmpShot(weapon))
            return 1;
        if (vr::gamestate::HoldsWeaponType("Sniper Rifle") && vr::rifle::BlocksFire())
            return 1;
        if (!pistol && HoldsDual())
        {
            s_lastSide = SideOf(firePoint);
            // v0.1.62 (user: right then a quick left pull fired nothing). The
            // game's fire clip picks the barrel itself, alternating. A fresh
            // pull on the other hand wins: the shot moves to that barrel
            // (its flash and bullet follow the fire point).
            if (s_dualControl && pairLoad->weapon == weapon && !s_dualDiscardPending)
            {
                const ULONGLONG t = GetTickCount64();
                const int game = s_lastSide, other = 1 - game;
                auto ready = [&](int h) { return DualWants(h, t) && pairLoad->rounds[h] > 0; };
                const bool freshOther = s_pullAt[other] && !s_pullAt[game];
                if (ready(other) && (!ready(game) || freshOther))
                {
                    s_lastSide = other;
                    firePoint = *firePointSlot = other == 0 ? 1 : 2;   // FIRE_POINT_LEFT / FIRE_POINT_RIGHT
                    ++s_dualRedirected;
                }
            }
            if (s_dualControl && pairLoad->weapon == weapon &&
                (!DualWants(s_lastSide, GetTickCount64()) || pairLoad->rounds[s_lastSide] <= 0 || s_dualDiscardPending))
            {
                if (s_dualTrigger[s_lastSide] && pairLoad->rounds[s_lastSide] <= 0)
                    ++s_dualBlocked;
                return 1;
            }
            s_pullAt[s_lastSide] = 0;   // this pull is spent
            s_fireAt[s_lastSide] = GetTickCount64();
        }
        float pos[3], dir[3];
        if (!vr::stereo::GunMuzzle(firePoint, pos, dir))
        {
            ++s_shotsLeft;   // the game's muzzle not seen yet (its first flash): from the eyes this once
            return 0;
        }
        s_initPos[0] = pos[0];
        s_initPos[1] = pos[1];
        s_initPos[2] = pos[2];
        s_initPos[3] = 1.0f;
        // vector3::GetPitch / GetYaw (x_math_v3_inline.hpp:896-921)
        s_initRot[0] = -std::atan2(dir[1], std::sqrt(dir[0] * dir[0] + dir[2] * dir[2]));
        s_initRot[1] = std::atan2(dir[0], dir[2]);
        s_initRot[2] = 0.0f;
        *initPosSlot = s_initPos;
        *initRotSlot = s_initRot;
        ++(pistol ? s_pistolShots : s_shotsMoved);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        ++s_faults;
    }
    return 0;
}

// The game still updates the held weapon's effects while the wheel is on
// None. Hide this update only. The next native transform restores the effect.
void HideWeaponFx(float* l2w)
{
    std::fill_n(l2w,12,0.f);
    l2w[13]=-100000.f;
    l2w[15]=1.f;
}

void __cdecl OnSetMuzzleFx(float* l2w, const unsigned char* handle)
{
    __try
    {
        const uintptr_t weapon = vr::gamestate::Valid() ? vr::gamestate::CurrentWeapon() : 0;
        if (!weapon || !l2w)
            return;
        const intptr_t off = reinterpret_cast<intptr_t>(handle) - static_cast<intptr_t>(weapon) - static_cast<intptr_t>(kMuzzleFxOff);
        if (off < 0 || off > 8 || (off & 3))
            return;   // not the held weapon's player flash
        if (PistolInHand(reinterpret_cast<const void*>(weapon)))
        {
            vr::stereo::NoteMuzzle(static_cast<int>(off / 4), l2w);   // measured only: the flash stays as it was
            return;
        }
        // BBG uses its own projectile start in WeaponBBG.cpp. Only move
        // the held player's flash here, leaving its firing logic intact.
        const bool bbg=vr::gamestate::HoldsWeaponType("BBG");
        if (bbg && vr::wheel::Unarmed()) {
            HideWeaponFx(l2w);
            return;
        }
        if (!bbg && !LongGunInHand(reinterpret_cast<const void*>(weapon)))
            return;
        const bool pairShotguns = vr::gamestate::HoldsWeaponType("Dual Shotguns");
        const int side = SideOf(static_cast<int>(off / 4));
        if (pairShotguns && !PairFlashAllowed(side, GetTickCount64()))
        {
            HideWeaponFx(l2w);
            ++s_pairFlashHidden[side];
            return;
        }
        const bool moved = vr::stereo::MoveMuzzleFx(static_cast<int>(off / 4), l2w);
        if (moved)
            ++s_flashesMoved;
        if (pairShotguns)
            ++(moved ? s_pairFlashMoved : s_pairFlashKept)[side];
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        ++s_faults;
    }
}

// The BBG recharge glow: carry the native barrel tip onto the gun as drawn,
// with the same native-to-hand map as its flash.
void __cdecl OnSetReloadFx(float* l2w, const unsigned char* handle)
{
    __try
    {
        const uintptr_t weapon = vr::gamestate::Valid() ? vr::gamestate::CurrentWeapon() : 0;
        if (!weapon || !l2w || reinterpret_cast<uintptr_t>(handle) != weapon + kReloadFxOff ||
            !vr::gamestate::HoldsWeaponType("BBG"))
            return;
        if (vr::wheel::Unarmed()) {
            HideWeaponFx(l2w);
            return;
        }
        if (vr::stereo::MoveMuzzleFx(0, l2w) && !s_glowMoved++)
            VR_LOG_INFO("BBG: recharge glow follows the drawn barrel tip.");
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        ++s_faults;
    }
}

__declspec(naked) void Detour_SetReloadFx()
{
    __asm
    {
        pushad
        pushfd
        push edi                     // &m_ReloadFxHandle
        push esi                     // &L2W
        call OnSetReloadFx
        add  esp, 8
        popfd
        popad
        jmp  dword ptr [s_reloadFxTrampoline]
    }
}

__declspec(naked) void Detour_FireWeapon()
{
    __asm
    {
        pushad
        pushfd
        mov  eax, esp
        lea  ecx, [eax + 34h]        // &iFirePoint (v0.1.62: a dual shot may switch barrels)
        push ecx
        lea  ecx, [eax + 18h]        // saved EDX: &InitRot
        push ecx
        lea  ecx, [eax + 28h]        // the caller's first argument: &InitPos
        push ecx
        push dword ptr [eax + 08h]   // saved ESI: this
        call OnFire
        add  esp, 16
        test eax, eax
        jnz  skip
        popfd
        popad
        jmp  dword ptr [s_fireTrampoline]
    skip:
        popfd
        popad
        xor  eax, eax                // FireWeapon returns FALSE: nothing fired
        ret  10h
    }
}

__declspec(naked) void Detour_SetMuzzleFx()
{
    __asm
    {
        pushad
        pushfd
        push edi                     // &m_MuzzleFX[i]
        push esi                     // &L2W
        call OnSetMuzzleFx
        add  esp, 8
        popfd
        popad
        jmp  dword ptr [s_setFxTrampoline]
    }
}

} // namespace

namespace vr::muzzle {
// v0.9.71: a new level or checkpoint starts the held pair full (min(clip, total)),
// split between the hands like a first draw. A pair mid-discard is left alone.
bool RefillLoaded(uintptr_t weapon)
{
    if (!HoldsDual()) return false;
    if (s_dualDiscardPending) return true;
    const bool isShotgun=gamestate::HoldsWeaponType("Dual Shotguns");
    const int n=ammo::FillClip(weapon);
    if (n<0) return true;
    PairLoad& p=isShotgun ? shotguns : rifles;
    p.weapon=reinterpret_cast<const void*>(weapon);
    p.rounds[0]=(n+1)/2;
    p.rounds[1]=n/2;
    if (isShotgun) p.pickup=wheel::ShotgunPickupCount();
    pairLoad=&p;
    s_shotAt[0]=s_shotAt[1]=0;
    VR_LOG_INFO("Dual %s: level start or checkpoint, %d left and %d right.",isShotgun ? "shotguns" : "rifles",p.rounds[0],p.rounds[1]);
    return true;
}


int LastDualHand() { return s_lastSide; }

// v0.1.62: a second fire sound right after the first is a real shot (not the
// clip's echo) when both guns fired within 300 ms, or a pull is still waiting.
bool DualSecondShot()
{
    const ULONGLONG now = GetTickCount64();
    if (s_pullAt[0] || s_pullAt[1]) return true;
    if (!s_fireAt[0] || !s_fireAt[1]) return false;
    const ULONGLONG newer = (std::max)(s_fireAt[0], s_fireAt[1]), older = (std::min)(s_fireAt[0], s_fireAt[1]);
    return newer - older < 300 && now - newer < 300;
}

unsigned EmptyShotgunHands()
{
    // Draw ownership survives a missed ammo read. The firing gate is reset
    // on each input poll and can be false for a frame during discard.
    if (pairLoad!=&shotguns || !shotguns.weapon || (shotguns.rounds[0] && shotguns.rounds[1]) ||
        s_dualPlayer!=gamestate::CurrentPlayer() ||
        shotguns.weapon!=reinterpret_cast<const void*>(gamestate::CurrentWeapon()) ||
        !gamestate::HoldsWeaponType("Dual Shotguns")) return 0;
    return (shotguns.rounds[0]==0 ? 1u : 0u) | (shotguns.rounds[1]==0 ? 2u : 0u);
}

bool DualRifleDiscarding()
{
    return s_dualDiscardPending && pairLoad==&rifles && rifles.weapon &&
           s_dualPlayer==gamestate::CurrentPlayer() &&
           rifles.weapon==reinterpret_cast<const void*>(gamestate::CurrentWeapon()) &&
           gamestate::HoldsWeaponType("Dual SMP Rifles");
}

unsigned EmptyPairHands()
{
    return EmptyShotgunHands() | (DualRifleDiscarding() ? 1u : 0u);
}

PairPose ShotgunPose(unsigned long long now)
{
    PairPose pose{};
    if (pairLoad!=&shotguns || !shotguns.weapon || s_dualPlayer!=gamestate::CurrentPlayer() ||
        shotguns.weapon!=reinterpret_cast<const void*>(gamestate::CurrentWeapon()) ||
        !gamestate::HoldsWeaponType("Dual Shotguns")) return pose;
    pose.tracked=true;
    // The retail clip animates the whole rig. Hold its last quiet pose
    // through the clip and animate only confirmed per-hand events.
    pose.holdRest=s_dualTrigger[0] || s_dualTrigger[1] || !shotguns.rounds[0] || !shotguns.rounds[1];
    for (int hand=0;hand<2;++hand) {
        if (!s_shotAt[hand] || now<s_shotAt[hand]) continue;
        const auto age=now-s_shotAt[hand];
        if (age<800) pose.holdRest=true;
        if (age>=260 || !shotguns.rounds[hand]) continue;
        const float t=age<45 ? float(age)/45.f : float(260-age)/215.f;
        pose.kick[hand]=t*t*(3.f-2.f*t);
    }
    return pose;
}

bool DualTriggers(bool left, bool right, bool& fire)
{
    const bool edge[2]={left && !s_dualTrigger[0],right && !s_dualTrigger[1]};
    s_dualTrigger[0] = left;
    s_dualTrigger[1] = right;
    s_dualControl = false;
    const uintptr_t player = gamestate::CurrentPlayer();
    if (player!=s_dualPlayer || !gamestate::HoldsWeaponType("Dual Shotguns") ||
        shotguns.weapon!=reinterpret_cast<const void*>(gamestate::CurrentWeapon()))
        s_shotAt[0]=s_shotAt[1]=0;
    if (player != s_dualPlayer)
    {
        s_dualPlayer = player;
        rifles={}; shotguns={};
        s_dualDiscardPending = false;
    }
    if (!s_active || !ammo::Active() || !HoldsDual())
        return false;
    const bool isShotgun=gamestate::HoldsWeaponType("Dual Shotguns");
    if (isShotgun && (!s_reloadGuard || !wheel::SeparatePairs())) return false;
    auto* selected=isShotgun ? &shotguns : &rifles;
    if (pairLoad!=selected) { pairLoad=selected; s_dualDiscardPending=false; }
    const uintptr_t weapon = gamestate::CurrentWeapon();
    auto* block = ammo::PrimaryBlock(weapon);
    int total = 0;
    if (!ammo::ReadAmount(block, total))
        return false;
    __try
    {
        int clip = block->inClip;
        const int capacity = block->perClip;
        if (clip < 0 || clip > capacity || clip > total)
            return false;
        if (isShotgun && !s_dualDiscardPending) {
            const LONG pickup=wheel::ShotgunPickupCount();
            if (pickup!=shotguns.pickup) s_shotAt[0]=s_shotAt[1]=0;
            // Another pickup runs SetupDualAmmo in the game. Make its
            // available rounds immediately usable without a reload action.
            if (pickup!=shotguns.pickup && capacity>0 && total>0)
                block->inClip=clip=std::min(total,capacity);
            const int previous=shotguns.rounds[0]+shotguns.rounds[1];
            if (shotguns.weapon==reinterpret_cast<const void*>(weapon) && pickup==shotguns.pickup && clip>previous)
                block->inClip=clip=previous; // ammo boxes and re-equipping can't refill a pair
            if (pickup!=shotguns.pickup && clip>previous) VR_LOG_INFO("Dual shotguns: pickup replenished the pair.");
            shotguns.pickup=pickup;
        }
        if (pairLoad->weapon != reinterpret_cast<const void*>(weapon))
        {
            pairLoad->weapon = reinterpret_cast<const void*>(weapon);
            s_dualDiscardPending = false;
            pairLoad->rounds[0] = (clip + 1) / 2;
            pairLoad->rounds[1] = clip / 2;
            VR_LOG_INFO("Dual %s: independent triggers, %d rounds left and %d right.", isShotgun ? "shotguns" : "rifles", pairLoad->rounds[0], pairLoad->rounds[1]);
        }
        else if (!s_dualDiscardPending && clip != pairLoad->rounds[0] + pairLoad->rounds[1])
        {
            // A native pickup can refill the dual clip. Only distribute rounds
            // that actually arrived, and keep the existing hand counts otherwise.
            const int change = clip - pairLoad->rounds[0] - pairLoad->rounds[1];
            pairLoad->rounds[0] = std::clamp(pairLoad->rounds[0] + change, 0, (capacity + 1) / 2);
            pairLoad->rounds[1] = clip - pairLoad->rounds[0];
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { ++s_faults; return false; }
    if (isShotgun && !s_dualDiscardPending &&
        ((edge[0] && !shotguns.rounds[0]) || (edge[1] && !shotguns.rounds[1])))
        sound::Play(sound::Effect::DryFire);
    s_dualControl = true;
    // v0.1.62: remember each new pull until it fires. A pull while the
    // native button is already down (the other trigger held, or a pull still
    // waiting) releases the button for 40 ms, so the game sees a new tap.
    const ULONGLONG now = GetTickCount64();
    static bool wasFiring = false;
    for (int h = 0; h < 2; ++h) {
        if (s_pullAt[h] && now - s_pullAt[h] >= kPullWindowMs) s_pullAt[h] = 0;
        if (edge[h] && pairLoad->rounds[h] > 0 && !s_dualDiscardPending) {
            s_pullAt[h] = now;
            if (wasFiring && isShotgun) { s_releaseUntil = now + 40; ++s_dualRetaps; }
        }
    }
    const bool wants = !s_dualDiscardPending &&
        ((DualWants(0, now) && pairLoad->rounds[0] > 0) || (DualWants(1, now) && pairLoad->rounds[1] > 0));
    fire = wants && now >= s_releaseUntil;
    wasFiring = wants;
    return true;
}

bool FinishDualDiscard()
{
    const bool isShotgun=pairLoad==&shotguns;
    if (!s_dualDiscardPending || s_dualPlayer != gamestate::CurrentPlayer() ||
        !(isShotgun ? shotgun::Held() : gamestate::HoldsWeaponType("SMP Rifle")))
        return false;
    bool owned[13];
    int currentItem = 0;
    if (!gamestate::OwnedWeapons(owned, currentItem) || currentItem != (isShotgun ? 6 : 4) || owned[isShotgun ? 7 : 5])
        return false;   // the native discard removes the dual item before switching
    auto* block = ammo::PrimaryBlock(gamestate::CurrentWeapon());
    int current = 0;
    if (!ammo::ReadAmount(block, current))
        return false;
    __try
    {
        // Retail SetupDualAmmo copies the single weapon's reserve to the dual
        // object. After the native discard, carry back the remaining total and
        // restore the right clip that SetupDualWeaponDiscard cleared.
        block->amount = (std::min)(s_dualTotal, block->max);
        const int right = (std::min)({pairLoad->rounds[1], block->amount, block->perClip, isShotgun ? 6 : block->perClip});
        s_dualDiscardPending=false;
        pairLoad->weapon=nullptr;
        s_dualControl=false;
        // Manual reload holds an empty native clip at one to stop native auto-reload.
        // The rifle's hand-reload state holds the actual rounds and blocks fire.
        const Config& config = GetConfig();
        block->inClip = right == 0 && config.manualReload && config.armsFollowHands ? 1 : right;
        if (isShotgun) shotgun::AfterDualDiscard(right);
        else rifle::AfterDualDiscard(right);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { ++s_faults; return false; }
}

void OnDualShot(void* weapon, void* blockPtr)
{
    if (!s_dualControl || pairLoad->weapon != weapon || s_dualDiscardPending)
        return;
    auto* block = static_cast<ammo::Block*>(blockPtr);
    __try
    {
        if (pairLoad->rounds[s_lastSide] > 0) {
            --pairLoad->rounds[s_lastSide];
            if (pairLoad==&shotguns) { s_shotAt[s_lastSide]=GetTickCount64(); ++s_pairShots[s_lastSide]; }
        }
        const bool pairedShotguns=pairLoad==&shotguns;
        if (pairedShotguns && pairLoad->rounds[s_lastSide]==0)
            VR_LOG_INFO("Dual shotguns: %s hand empty. Hiding its model and reticle.",s_lastSide ? "right" : "left");
        if (pairLoad->rounds[0] == 0 && (!pairedShotguns || pairLoad->rounds[1]==0))
        {
            // UpdateFire sees an empty clip and starts the native discard.
            // Restore the remaining right-hand rounds on return to single.
            s_dualTotal = (std::max)(0, block->amount - 1);
            block->inClip = 0;
            s_dualDiscardPending = true;
            ++s_dualDiscards;
            // Let the game retire the inventory pair only after both run
            // out. None hides its discard and the empty single that follows.
            if (pairedShotguns) {
                wheel::SetUnarmed(true);
                VR_LOG_INFO("Dual shotguns: both hands empty. Keeping None through the discard.");
            } else VR_LOG_INFO("Dual rifles: left empty, keeping %d in the right.",pairLoad->rounds[1]);
            return;
        }
        block->inClip = pairLoad->rounds[0] + pairLoad->rounds[1];
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        ++s_faults;
    }
}

bool Install()
{
    static bool tried = false;
    if (tried)
        return s_active;
    tried = true;

    const auto base = reinterpret_cast<unsigned char*>(GetModuleHandleW(nullptr));
    if (!base)
        return false;
    unsigned char* fire  = base + kFireRva;
    unsigned char* setFx = base + kSetFxRva;
    if (!Matches(fire, kFireBytes, sizeof(kFireBytes)) || !Matches(setFx, kSetFxBytes, sizeof(kSetFxBytes)))
    {
        VR_LOG_WARN("Muzzle: A51.exe is not the version the mod knows (FireWeapon / AdvanceMuzzleFX not found); shots and "
                    "flashes stay the game's.");
        return false;
    }
    MH_STATUS status = MH_CreateHook(fire, reinterpret_cast<LPVOID>(&Detour_FireWeapon), &s_fireTrampoline);
    if (status == MH_OK)
        status = MH_CreateHook(base + kSetFxCall, reinterpret_cast<LPVOID>(&Detour_SetMuzzleFx), &s_setFxTrampoline);
    if (status == MH_OK)
        status = MH_EnableHook(fire);
    if (status == MH_OK)
        status = MH_EnableHook(base + kSetFxCall);
    if (status != MH_OK)
    {
        VR_LOG_ERROR("Muzzle: could not hook FireWeapon / AdvanceMuzzleFX: %s", MH_StatusToString(status));
        MH_DisableHook(fire);
        MH_DisableHook(base + kSetFxCall);
        return false;
    }
    auto* glow = base + kReloadFxCall;
    if (!Matches(base + kReloadFxRva, kReloadFxBytes, sizeof(kReloadFxBytes)) ||
        MH_CreateHook(glow, reinterpret_cast<LPVOID>(&Detour_SetReloadFx), &s_reloadFxTrampoline) != MH_OK ||
        MH_EnableHook(glow) != MH_OK)
        VR_LOG_WARN("BBG: recharge glow site not found. The glow stays where the game holds the gun.");
    else
        VR_LOG_INFO("BBG: hooked the recharge glow transform (%p).", static_cast<void*>(glow));
    auto* damage=base+0x112507;
    if (!DamageLayout(base) ||
        MH_CreateHook(damage,reinterpret_cast<LPVOID>(&Detour_CampaignDamage),&s_damageTrampoline)!=MH_OK ||
        MH_EnableHook(damage)!=MH_OK)
        VR_LOG_WARN("Sniper: campaign damage loader unavailable. Keeping retail values.");
    else
        VR_LOG_INFO("Sniper: campaign damage loader verified. Waiting for the two player rows.");
    auto* smpPain=base+kSmpPainRva;
    const bool smpSelector=Matches(smpPain-10,kSmpPainBytes,sizeof kSmpPainBytes) &&
        MH_CreateHook(smpPain,reinterpret_cast<LPVOID>(&Detour_SmpPain),&s_smpPainTrampoline)==MH_OK &&
        MH_EnableHook(smpPain)==MH_OK;
    rifle::SetSmpSelectorHookReady(smpSelector);
    if (smpSelector) VR_LOG_INFO("SMG: verified single-shot damage and fire hooks.");
    else VR_LOG_WARN("SMG: single-shot damage site unavailable. Keeping standard fire.");
    auto* reload = base + kReloadRva;
    s_reloadGuard = Matches(reload, kReloadBytes, sizeof(kReloadBytes)) &&
                    Matches(reload + 0x9C, kReloadReturn, sizeof(kReloadReturn)) &&
                    MH_CreateHook(reload, reinterpret_cast<LPVOID>(&Detour_Reload), &s_reloadTrampoline) == MH_OK &&
                    MH_EnableHook(reload) == MH_OK;
    if (s_reloadGuard)
        VR_LOG_INFO("Weapons: installed the manual reload guard.");
    else
        VR_LOG_WARN("Weapons: manual reload guard unavailable; native shotgun and rifle discard reload stay enabled.");
    // No switching to a better weapon on pickup (user request 2026-12-08).
    unsigned char* autoSwitch = base + kAutoSwitchRva;
    DWORD old = 0;
    if (Matches(autoSwitch, kAutoSwitchBytes, sizeof(kAutoSwitchBytes)) &&
        VirtualProtect(autoSwitch + 3, sizeof(kAutoSwitchPatch), PAGE_EXECUTE_READWRITE, &old))
    {
        std::memcpy(autoSwitch + 3, kAutoSwitchPatch, sizeof(kAutoSwitchPatch));
        VirtualProtect(autoSwitch + 3, sizeof(kAutoSwitchPatch), old, &old);
        FlushInstructionCache(GetCurrentProcess(), autoSwitch + 3, sizeof(kAutoSwitchPatch));
        s_autoSwitchOff = true;
        VR_LOG_INFO("Weapons: a weapon picked up for the first time is taken in hand (never the scanner); no switch to a better weapon you "
                    "already have (ShouldSwitchToWeapon2 patched at %p).",
                    static_cast<void*>(autoSwitch));
    }
    else
        VR_LOG_WARN("Weapons: ShouldSwitchToWeapon2 not found; the game's own auto-switch on pickup stays.");

    s_active = true;
    VR_LOG_INFO("Muzzle: hooked new_weapon::FireWeapon (%p) and AdvanceMuzzleFX's flash transform (%p): the SMP rifle's "
                "shots and flashes leave its barrel as drawn.", static_cast<void*>(fire), static_cast<void*>(base + kSetFxCall));
    return true;
}

bool ManualReloadGuardActive() { return s_reloadGuard; }

void LogStats()
{
    if (!s_active)
        return;
    VR_LOG_INFO("Muzzle: %lu long gun shots from the drawn barrel (%lu from the eyes before its muzzle was seen), %lu flash "
                "updates moved onto it, %lu faults | dual: %d left / %d right rounds, %lu empty-gun shots held, %lu put down, "
                "%lu shots moved to the pulled barrel, %lu re-taps | %lu pistol shots from its drawn barrel",
                s_shotsMoved, s_shotsLeft, s_flashesMoved, s_faults, pairLoad->rounds[0], pairLoad->rounds[1], s_dualBlocked, s_dualDiscards,
                s_dualRedirected, s_dualRetaps, s_pistolShots);
    if (s_pairShots[0] || s_pairShots[1])
        VR_LOG_INFO("Muzzle: dual shotgun flashes | left %lu shots, %lu flash frames on the barrel, %lu left in place, "
                    "%lu hidden (no shot) | right %lu shots, %lu on the barrel, %lu left in place, %lu hidden",
                    s_pairShots[0], s_pairFlashMoved[0], s_pairFlashKept[0], s_pairFlashHidden[0],
                    s_pairShots[1], s_pairFlashMoved[1], s_pairFlashKept[1], s_pairFlashHidden[1]);
}

} // namespace vr::muzzle
