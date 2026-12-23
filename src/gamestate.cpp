// Reads the active player's camera-takeover flags straight from A51.exe.
//
// Retail A51.exe (image base 0x400000), found by disassembly:
//   0x42F5C0  player* GetActivePlayer(void)   (walks the player list, returns the one
//             with m_bActivePlayer = this+0xAC8; no arguments, result in eax)
//   player+0xA98  m_ViewCinematicPlaying      (tested first in a player function that
//                                              then tests +0xC00, like UpdateUserInput)
//   player+0xBC0  m_bHidePlayerArms           (player::OnProperty "Player\Hide Player Arms")
//   player+0xC00  m_Cinema.m_bCinemaOn        (player::OnProperty "Player\Cinema\CinemaOn")
//   player+0xC38  m_Cinema.m_CinemaCameraGuid (pushed to GetObjectByGuid in ComputeView)
//   player+0xC60  m_Cinema.m_CameraV2W        (matrix4, translation at +0x30)
// The getter's first bytes are checked before it is ever called.

#include "gamestate.hpp"
#include "low_reach.hpp"
#include "burial_skip.hpp"
#include "script_skip.hpp"
#include "comms.hpp"
#include "crispy_skip.hpp"
#include "rescue.hpp"
#include "melee_pose.hpp"
#include "mutant_target.hpp"
#include "waypoint.hpp"
#include "mission_focus.hpp"
#include "smg_zoom_audio.hpp"

#include "config.hpp"
#include "log.hpp"

#include <windows.h>
#include <mmsystem.h>

#include <cmath>
#include <cstdint>
#include <cstring>

namespace vr::gamestate
{
namespace
{
constexpr uintptr_t kGetActivePlayer = 0x42F5C0;
// mov eax,[8D6D00h] ; cmp ax,0FFFFh ; je ...
const unsigned char kGetterBytes[] = { 0xA1, 0x00, 0x6D, 0x8D, 0x00, 0x66, 0x3D, 0xFF, 0xFF };

constexpr uintptr_t kViewCinematic = 0xA98;
constexpr uintptr_t kActivePlayer  = 0xAC8;
constexpr uintptr_t kHideArms      = 0xBC0;
constexpr uintptr_t kCinemaOn      = 0xC00;
constexpr uintptr_t kCinemaCamera  = 0xC38;
constexpr uintptr_t kCameraV2W     = 0xC60;

int   g_usable = -1;    // -1 unchecked, 0 no, 1 yes
bool  g_valid  = false;
bool  g_cinema = false, g_viewCine = false, g_hideArms = false, g_camera = false;
float g_cameraPos[3] = {};
uint64_t g_cameraGuid = 0;
DWORD g_controlSince = 0;
bool  g_hadControl   = true;

HWAVEOUT g_smgZoomOutput=nullptr;
WAVEHDR g_smgZoomHeader{};

void RetireSmgZoomCue()
{
    if (!g_smgZoomOutput || (g_smgZoomHeader.dwFlags&WHDR_INQUEUE)) return;
    if ((g_smgZoomHeader.dwFlags&WHDR_PREPARED) &&
        waveOutUnprepareHeader(g_smgZoomOutput,&g_smgZoomHeader,sizeof g_smgZoomHeader)!=MMSYSERR_NOERROR) return;
    if (waveOutClose(g_smgZoomOutput)==MMSYSERR_NOERROR) {
        g_smgZoomOutput=nullptr;
        g_smgZoomHeader={};
    }
}

bool CheckGetter()
{
    __try
    {
        return std::memcmp(reinterpret_cast<const void*>(kGetActivePlayer), kGetterBytes, sizeof(kGetterBytes)) == 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

uintptr_t CallGetter()
{
    uintptr_t result = 0;
    __try
    {
        using Fn = uintptr_t(__cdecl*)();
        result = reinterpret_cast<Fn>(kGetActivePlayer)();
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        result = 0;
    }
    return result;
}

bool ReadFlags(uintptr_t p, uint32_t (&flags)[6], float (&pos)[3])
{
    __try
    {
        flags[0] = *reinterpret_cast<const uint32_t*>(p + kViewCinematic);
        flags[1] = *reinterpret_cast<const uint32_t*>(p + kHideArms);
        flags[2] = *reinterpret_cast<const uint32_t*>(p + kCinemaOn);
        flags[3] = *reinterpret_cast<const uint32_t*>(p + kCinemaCamera);
        flags[4] = *reinterpret_cast<const uint32_t*>(p + kCinemaCamera + 4);
        flags[5] = *reinterpret_cast<const uint32_t*>(p + kActivePlayer);
        std::memcpy(pos, reinterpret_cast<const void*>(p + kCameraV2W + 0x30), sizeof(pos));
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

// DR_CRAY level: "Player Enters Chamber" (#299, the assistant's chamber) and
// "Close Scanner" (#534, Cray's chamber) are the only scripts in the level
// that set Player\Hide Player Arms, which makes player::OnRender skip the
// arms and weapon. #310 and #546 clear it again. While the player stands in
// either chamber, keep the flag clear so both VR hands stay drawn. The two
// chamber anim surfaces are static objects; their GUID and placement prove
// the level. Nothing else in the scripts is changed.
uintptr_t FindObjectByGuid(unsigned long long guid);
bool KeepChamberHands(uintptr_t player)
{
    struct Chamber { uint64_t guid; float x, y, z; const char* name; };
    static const Chamber chambers[] = {
        { 0x8E897F1ABF23F000ull, -2600.f, -4100.f, 42800.f, "assistant's" },
        { 0xCD5889D999C40000ull,  8910.f, -3700.f, 44630.f, "Dr. Cray's" },
    };
    static unsigned logged = 0;
    __try
    {
        float feet[3];
        std::memcpy(feet, reinterpret_cast<const void*>(player + 0x40), sizeof(feet));
        for (unsigned i = 0; i < 2; ++i)
        {
            const Chamber& c = chambers[i];
            const float dx = feet[0] - c.x, dz = feet[2] - c.z;
            if (dx * dx + dz * dz > 300.f * 300.f || std::fabs(feet[1] - c.y) > 400.f)
                continue;
            const uintptr_t surface = FindObjectByGuid(c.guid);
            if (!surface || *reinterpret_cast<const uint64_t*>(surface + 8) != c.guid)
                continue;
            float at[3];
            std::memcpy(at, reinterpret_cast<const void*>(surface + 0x40), sizeof(at));
            if (std::fabs(at[0] - c.x) > 2.f || std::fabs(at[1] - c.y) > 2.f || std::fabs(at[2] - c.z) > 2.f)
                continue;
            *reinterpret_cast<uint32_t*>(player + kHideArms) = 0;
            if (!(logged & (1u << i)))
                VR_LOG_INFO("Hands: the game hid the arms in %s decontamination chamber; keeping both hands.", c.name);
            logged |= 1u << i;
            return true;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}

bool IsBool(uint32_t v)
{
    return v <= 1;
}

// 004F9390  player::GetCurrentWeaponPtr (thiscall, ecx = player): weapon slot index at
// +0x244, its guid at +0x1D8 + 8*index, then g_ObjMgr.GetObjectByGuid. Checked before use.
constexpr uintptr_t kCurrentItem = 0x244;
int g_heldItem=0;
constexpr uintptr_t kGetWeapon = 0x4F9390;
const unsigned char kGetWeaponBytes[] = { 0x8B, 0x81, 0x44, 0x02, 0x00, 0x00, 0x8B, 0x94, 0xC1, 0xDC, 0x01, 0x00, 0x00,
                                          0x8B, 0x84, 0xC1, 0xD8, 0x01, 0x00, 0x00, 0x52, 0x50, 0xB9, 0xE0, 0x68, 0x8D, 0x00 };
int  g_weaponUsable = -1;
bool g_hasWeapon    = true;
uintptr_t g_player  = 0;

// ---- Pickups (X: take items within reach) -----------------------------------
// g_ObjMgr (0x8D68E0), by disassembly of GetObjectByGuid (0x4013F0) and the
// SelectBBox loop at 0x514DE8: m_ObjectSlot[] at +0x97C, 32 bytes each
// (pObject +0, Next +4 as u16). m_ObjectType[] (16 bytes each: InstanceCount,
// FirstType u16 at +4, FirstVis, nVis, pDesc at +12) sits before it; its start
// is found at run time from the pickup type's object_desc ("Pickup", m_Type 21).
// The player's pickup check (0x51A6E2) calls pObject->OnColNotify(actor) through
// vtable +0x38. object: m_L2W at +0x10 (position at +0x40), m_SlotID (u16) at +0x74.
constexpr uintptr_t kObjMgr      = 0x8D68E0;
constexpr uintptr_t kSlots       = kObjMgr + 0x97C;
constexpr unsigned  kSlotSize    = 32;
constexpr unsigned  kMaxSlots    = 4096;
constexpr int       kPickupType  = 21;
constexpr unsigned  kColNotifyVt = 0x38;
const unsigned char kColNotifySite[] = { 0x8B, 0x45, 0x0C, 0x8B, 0x11, 0x50, 0xFF, 0x52, 0x38 };   // at 0x51A6DC
int       g_pickupUsable = -1;
uintptr_t g_pickupNode   = 0;   // &m_ObjectType[TYPE_PICKUP]

bool NameIs(uintptr_t text, const char* want)
{
    __try
    {
        const char* s = reinterpret_cast<const char*>(text);
        for (size_t i = 0;; ++i)
        {
            if (s[i] != want[i])
                return false;
            if (!want[i])
                return true;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

uintptr_t FindPickupNode()
{
    for (uintptr_t base = kObjMgr + 4; base < kObjMgr + 0x100; base += 4)
    {
        const uintptr_t node = base + 16u * kPickupType;
        if (node + 16 > kSlots)
            break;
        uintptr_t desc = 0;
        int       type = -1;
        uintptr_t name = 0;
        __try
        {
            desc = *reinterpret_cast<const uintptr_t*>(node + 12);
            if (desc < 0x10000)
                continue;
            name = *reinterpret_cast<const uintptr_t*>(desc + 8);
            type = *reinterpret_cast<const int*>(desc + 12);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            continue;
        }
        if (type == kPickupType && NameIs(name, "Pickup"))
            return node;
    }
    return 0;
}

bool CheckPickups()
{
    bool site = false;
    __try
    {
        site = std::memcmp(reinterpret_cast<const void*>(0x51A6DC), kColNotifySite, sizeof(kColNotifySite)) == 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        site = false;
    }
    if (!site)
    {
        VR_LOG_INFO("Pickups: the game's pickup check is not as expected; X can't take items.");
        return false;
    }
    g_pickupNode = FindPickupNode();
    if (!g_pickupNode)
    {
        VR_LOG_INFO("Pickups: the game's pickup list was not found; X can't take items.");
        return false;
    }
    VR_LOG_INFO("Pickups: found the game's pickup list (type table at %p); X takes items within reach.",
                reinterpret_cast<void*>(g_pickupNode - 16u * kPickupType));
    return true;
}

// Object pointer, position and next slot in the same type list.
bool ReadSlot(uint16_t slot, uintptr_t& object, float pos[3], uint16_t& next)
{
    __try
    {
        const uintptr_t s = kSlots + kSlotSize * slot;
        object = *reinterpret_cast<const uintptr_t*>(s);
        next   = *reinterpret_cast<const uint16_t*>(s + 4);
        if (object < 0x10000)
            return false;
        if (*reinterpret_cast<const uint16_t*>(object + 0x74) != slot)
            return false;   // not laid out as expected
        std::memcpy(pos, reinterpret_cast<const void*>(object + 0x40), 3 * sizeof(float));
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

bool CallColNotify(uintptr_t object, uintptr_t player)
{
    __try
    {
        using Fn = void(__thiscall*)(void*, void*);
        const uintptr_t vtable = *reinterpret_cast<const uintptr_t*>(object);
        const Fn fn = *reinterpret_cast<const Fn*>(vtable + kColNotifyVt);
        fn(reinterpret_cast<void*>(object), reinterpret_cast<void*>(player));
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

uintptr_t FindObjectByGuid(unsigned long long guid)
{
    // Retail 0x4013F0: ECX is the object manager, GUID on stack, ret 8.
    const unsigned char entry[] = {0x8B,0x44,0x24,0x04,0x56,0x8B,0xF1,0x33,0xC9};
    const auto lookup = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr))+0x13F0;
    __try
    {
        if (std::memcmp(lookup,entry,sizeof(entry)))
        {
            static bool warned = false;
            if (!warned)
            {
                VR_LOG_WARN("Objects: the retail GUID lookup bytes did not match.");
                warned = true;
            }
            return 0;
        }
        using Lookup = uintptr_t (__thiscall*)(void*,unsigned long long);
        return reinterpret_cast<Lookup>(lookup)(reinterpret_cast<void*>(kObjMgr),guid);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

bool CheckWeaponGetter()
{
    __try
    {
        return std::memcmp(reinterpret_cast<const void*>(kGetWeapon), kGetWeaponBytes, sizeof(kGetWeaponBytes)) == 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

uintptr_t g_weaponPtr = 0;

// 1 = a weapon (its object in `weapon`), 0 = none, -1 = couldn't tell.
int CallWeaponGetter(uintptr_t player, uintptr_t& weapon)
{
    __try
    {
        using Fn = void*(__thiscall*)(void*);
        // Sample the checked index with the object, before a transition can
        // pair a cached pointer with a later frame's selection.
        g_heldItem=*reinterpret_cast<const int*>(player+kCurrentItem);
        weapon = reinterpret_cast<uintptr_t>(reinterpret_cast<Fn>(kGetWeapon)(reinterpret_cast<void*>(player)));
        return weapon ? 1 : 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        weapon = 0;
        return -1;
    }
}

// player::OnRender only draws the first-person arms and hands while a weapon is
// held (PlayerObject.cpp:3830: "Don't render the player arms if he doesn't have a
// weapon"). Retail A51.exe, by disassembly:
//   00446EF8  mov ecx,ebp / call 004F9390 (GetCurrentWeaponPtr) / test eax,eax
//   00446F01  mov ecx,25h (ANIM_STATE_DEATH)
//   00446F06  jne 00446F14          ; a weapon: draw the arms
//   00446F08  cmp [ebp+2440h],ecx   ; m_CurrentAnimState == death?
//   00446F0E  jne 00447038          ; no: skip the arms
// HandsWithoutWeapon=1 turns the jne at 00446F06 into a jmp: the arms are always
// drawn (cutscenes and "Hide Player Arms" still hide them, checked before this),
// so the hands are on the controllers from the end of the intro on.
void PatchHandsWithoutWeapon()
{
    constexpr uintptr_t kAt = 0x446EF8;
    const unsigned char expect[] = { 0x8B, 0xCD, 0xE8, 0x91, 0x24, 0x0B, 0x00, 0x85, 0xC0, 0xB9, 0x25, 0x00, 0x00, 0x00,
                                     0x75, 0x0C, 0x39, 0x8D, 0x40, 0x24, 0x00, 0x00 };
    constexpr size_t kJne = 14;   // offset of the 75 0C
    bool match = false;
    __try
    {
        match = std::memcmp(reinterpret_cast<const void*>(kAt), expect, sizeof(expect)) == 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        match = false;
    }
    if (!match)
    {
        VR_LOG_INFO("Hands: the game's 'arms only with a weapon' check is not as expected; left alone.");
        return;
    }
    unsigned char* jne = reinterpret_cast<unsigned char*>(kAt + kJne);
    DWORD old = 0;
    if (!VirtualProtect(jne, 1, PAGE_EXECUTE_READWRITE, &old))
        return;
    *jne = 0xEB;   // jmp short (same target)
    VirtualProtect(jne, 1, old, &old);
    FlushInstructionCache(GetCurrentProcess(), jne, 1);
    VR_LOG_INFO("Hands: the game draws the player's hands with no weapon too (patched 0x446F06).");
}

// Wall pullback: player::GetWeaponCollisionOffset (PlayerCombat.cpp:1329) pulls the
// first-person arms and gun back toward the eyes when the muzzle is near a wall.
// The mod has the gun on the controller, so the pulled-back bones show as a second
// pair of forearms holding the pistol. Retail A51.exe 004FEB00 (player in ESI, result
// through the hidden pointer at [esp+4], ret 10h) is replaced by: result = (0,0,0,0),
// m_WeaponCollisionOffsetScalar ([esi+0B24h]) = 0.
void PatchWeaponPullback()
{
    constexpr uintptr_t kAt = 0x4FEB00;
    const unsigned char expect[] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC, 0x78, 0x8B, 0x86, 0x3C, 0x05, 0x00, 0x00,
                                     0x53, 0x8B, 0x5D, 0x14, 0x57, 0x8D, 0x4C, 0x24, 0x10, 0x51, 0x8D };
    const unsigned char patch[] = {
        0x8B, 0x44, 0x24, 0x04,               // mov eax,[esp+4]   (result pointer)
        0x33, 0xC9,                           // xor ecx,ecx
        0x89, 0x08,                           // mov [eax],ecx
        0x89, 0x48, 0x04,                     // mov [eax+4],ecx
        0x89, 0x48, 0x08,                     // mov [eax+8],ecx
        0x89, 0x48, 0x0C,                     // mov [eax+0Ch],ecx
        0x89, 0x8E, 0x24, 0x0B, 0x00, 0x00,   // mov [esi+0B24h],ecx
        0xC2, 0x10, 0x00 };                   // ret 10h
    static_assert(sizeof(patch) <= sizeof(expect), "patch longer than the checked bytes");
    bool match = false;
    __try
    {
        match = std::memcmp(reinterpret_cast<const void*>(kAt), expect, sizeof(expect)) == 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        match = false;
    }
    if (!match)
    {
        VR_LOG_INFO("Pullback: the game's weapon wall-pullback code is not as expected; left alone.");
        return;
    }
    void* at = reinterpret_cast<void*>(kAt);
    DWORD old = 0;
    if (!VirtualProtect(at, sizeof(patch), PAGE_EXECUTE_READWRITE, &old))
        return;
    std::memcpy(at, patch, sizeof(patch));
    VirtualProtect(at, sizeof(patch), old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, sizeof(patch));
    VR_LOG_INFO("Pullback: the arms and gun are no longer pulled back at walls (patched 0x4FEB00).");
}

// Retail player::OnRender, verified in A51.exe at file offset 0x46CB0.
// The six bytes at VA 0x446CC7 branch past MESH_Hands_Hazmat when the
// inventory glove count is zero. Falling through selects the animated grey gloves.
bool SelectResponderGloves()
{
    const BYTE expected[] = { 0xF3,0x0F,0x10,0x85,0x98,0x01,0,0, 0x0F,0x2F,0x05,0x54,0x8A,0x73,0,
                              0x8D,0xB5,0x7C,0x22,0,0, 0x8B,0xCE, 0x0F,0x86,0x8E,0,0,0 };
    BYTE* code = reinterpret_cast<BYTE*>(0x446CB0);
    __try
    {
        if (std::memcmp(code, expected, sizeof(expected)) != 0)
            return false;
        BYTE* branch = code + sizeof(expected) - 6;
        DWORD old = 0;
        if (!VirtualProtect(branch, 6, PAGE_EXECUTE_READWRITE, &old))
            return false;
        std::memset(branch, 0x90, 6);
        FlushInstructionCache(GetCurrentProcess(), branch, 6);
        VirtualProtect(branch, 6, old, &old);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool g_responderGloves = false;
} // namespace

bool ResponderGlovesSelected() { return g_responderGloves; }

namespace { melee::Lives g_lives; void NoteLife(); }
unsigned Respawns() { return g_lives.count; }

void Update()
{
    RetireSmgZoomCue();
    static bool patched = false;
    if (!patched)
    {
        patched = true;
        if (GetConfig().body == BodyMode::HazmatResponder)
        {
            g_responderGloves = SelectResponderGloves();
            VR_LOG_INFO("Hazmat avatar: %s", g_responderGloves ? "selected the grey weapon gloves." :
                        "could not select the grey weapon gloves; using the game's hand selection.");
        }
        if (GetConfig().handsWithoutWeapon)
            PatchHandsWithoutWeapon();
        PatchWeaponPullback();
    }
    if (g_usable < 0)
    {
        g_usable = CheckGetter() ? 1 : 0;
        VR_LOG_INFO(g_usable ? "Game state: active-player getter found; cutscene / control flags are read from the game."
                             : "Game state: active-player getter not recognised; cutscenes are guessed from the camera.");
    }
    g_valid = false;
    if (g_usable == 1)
    {
        const uintptr_t player = CallGetter();
        uint32_t flags[6] = {};
        float pos[3] = {};
        if (player && ReadFlags(player, flags, pos) && flags[5] == 1 && IsBool(flags[0]) && IsBool(flags[1]) &&
            IsBool(flags[2]))
        {
            g_valid = true;
            g_player = player;
            if (flags[1] && KeepChamberHands(player))
                flags[1] = 0;
            const bool viewCine = flags[0] != 0, hideArms = flags[1] != 0, cinema = flags[2] != 0;
            const bool camera = cinema && (flags[3] != 0 || flags[4] != 0);
            if (viewCine != g_viewCine || hideArms != g_hideArms || cinema != g_cinema || camera != g_camera)
                VR_LOG_INFO("Game state: cutscene %d (camera object %d), scripted look %d, arms hidden %d.",
                            cinema ? 1 : 0, camera ? 1 : 0, viewCine ? 1 : 0, hideArms ? 1 : 0);
            g_viewCine = viewCine;
            g_hideArms = hideArms;
            g_cinema   = cinema;
            g_camera   = camera;
            g_cameraGuid = flags[3] | (uint64_t(flags[4]) << 32);
            std::memcpy(g_cameraPos, pos, sizeof(pos));

            if (g_weaponUsable < 0)
            {
                g_weaponUsable = CheckWeaponGetter() ? 1 : 0;
                if (!g_weaponUsable)
                    VR_LOG_INFO("Game state: current-weapon getter not recognised; the hands always use the weapon pose.");
            }
            if (g_weaponUsable == 1)
            {
                uintptr_t weaponObject = 0;
                const int previousItem=g_heldItem;
                const int weapon = CallWeaponGetter(player, weaponObject);
                if (weapon==1 && previousItem!=g_heldItem && ShotgunSlotName(g_heldItem))
                    VR_LOG_INFO("Weapon: equipped slot %d (%s).",g_heldItem,ShotgunSlotName(g_heldItem));
                g_weaponPtr = weapon == 1 ? weaponObject : 0;
                if (weapon >= 0)
                {
                    if ((weapon == 1) != g_hasWeapon)
                        VR_LOG_INFO("Game state: %s.", weapon ? "the player holds a weapon" : "the player holds no weapon");
                    g_hasWeapon = weapon == 1;
                }
            }
        }
    }
    if (!g_valid)
        g_viewCine = g_hideArms = g_cinema = g_camera = false;
    NoteLife();

    const bool control = PlayerHasControl();
    if (control && !g_hadControl)
        g_controlSince = GetTickCount();
    if (!control)
        g_controlSince = 0;
    g_hadControl = control;
}

bool Valid()
{
    return g_valid;
}

bool PlayerHasControl()
{
    return !g_valid || (!g_cinema && !g_viewCine);
}

bool CinemaOn()
{
    return g_valid && g_cinema;
}

bool CinemaCamera(float position[3])
{
    if (!g_valid || !g_camera)
        return false;
    std::memcpy(position, g_cameraPos, sizeof(g_cameraPos));
    return true;
}

bool ViewCinematic()
{
    return g_valid && g_viewCine;
}

bool ArmsHidden()
{
    return g_valid && g_hideArms;
}

// Keep the X-button reach assist for mission items. While paired, leave
// shotgun pickups to actual player contact. Retail player::TakePickup
// reads amount at +214h and item at +210h (0044CC59/62), then 0044CCBA
// compares item 6 before promoting it to 7. Never guess a different layout.
static bool LeaveForCollision(uintptr_t object)
{
    constexpr unsigned char fields[]={0xf3,0x0f,0x2c,0x87,0x14,2,0,0,0x53,0x8b,0x9f,0x10,2,0,0};
    __try {
        if (!object || std::memcmp(reinterpret_cast<const void*>(0x44CC59),fields,sizeof fields)) return false;
        const int item=*reinterpret_cast<const int*>(object+0x210);
        return item==6 || item==7;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

int TakePickupsNear(const float (*pointsIn)[3], const float* radiusIn, int countIn)
{
    if (!g_valid || !g_player || g_cinema)
    {
        VR_LOG_INFO("Pickups: X - not taken (player not readable or in a cutscene).");
        return 0;
    }
    if (g_pickupUsable < 0)
        g_pickupUsable = CheckPickups() ? 1 : 0;
    if (g_pickupUsable != 1)
        return 0;
    // The given points (hands, head) plus the game's own body: its position (feet) + 90 cm.
    float points[4][3], radius[4];
    int count = 0, body = -1;
    float feet[3]{};
    for (int i = 0; i < countIn && count < 3; ++i, ++count)
    {
        std::memcpy(points[count], pointsIn[i], sizeof(points[count]));
        radius[count] = radiusIn[i];
    }
    __try
    {
        std::memcpy(points[count], reinterpret_cast<const void*>(g_player + 0x40), sizeof(points[count]));
        std::memcpy(feet, points[count], sizeof(feet));
        body = count;
        points[count][1] += 90.0f;
        radius[count] = 180.0f;
        ++count;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    uint16_t slot = 0xFFFF;
    __try
    {
        slot = *reinterpret_cast<const uint16_t*>(g_pickupNode + 4);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
    // Collect first, then take (taking one may change the list).
    uintptr_t hits[32];
    int found = 0, seen = 0;
    while (slot != 0xFFFF && slot < kMaxSlots && seen < 1024 && found < 32)
    {
        ++seen;
        uintptr_t object = 0;
        float pos[3];
        uint16_t next = 0xFFFF;
        if (!ReadSlot(slot, object, pos, next))
            break;
        for (int i = 0; i < count; ++i)
        {
            const float d[3] = { pos[0] - points[i][0], pos[1] - points[i][1], pos[2] - points[i][2] };
            // From the body, things on the floor are reached along the floor (v0.1.149).
            if (d[0] * d[0] + d[1] * d[1] + d[2] * d[2] < radius[i] * radius[i] ||
                (i == body && low::InReach(pos, feet, feet, radius[i])))
            {
                hits[found++] = object;
                break;
            }
        }
        slot = next;
    }
    int called = 0;
    const bool paired=HoldsWeaponType("Dual Shotguns");
    for (int i = 0; i < found; ++i)
        if (!(paired && LeaveForCollision(hits[i])) && CallColNotify(hits[i], g_player))
            ++called;
    VR_LOG_INFO("Pickups: X - %d item(s) within reach offered to the player (%d pickups in the level checked, %d search points).",
                called, seen, count);
    return called;
}

IntroPistolGrab GrabIntroPistol(const float hand[3])
{
    // DREAMLND LEVEL_DATA.BIN_LEVEL: "Player's Pistol Pickup" starts away
    // from the drawer. "Give Player His Weapon" activates it and plays the
    // teller-window animation. "Move Weapon Pickup" brings it to this marker.
    constexpr unsigned long long pistolGuid = 0x4f0c6bd9e187bc01ull;
    constexpr float drawer[3] = {128.f, 85.f, -4320.f};
    constexpr float gripReach = 30.f;
    constexpr float drawerTolerance = 20.f;
    const auto within = [](const float a[3], const float b[3], float radius)
    {
        const float x = a[0]-b[0], y = a[1]-b[1], z = a[2]-b[2];
        return x*x+y*y+z*z <= radius*radius;
    };
    if (!g_valid || !g_player || !PlayerHasControl() || HasWeapon() ||
        !within(hand, drawer, gripReach+drawerTolerance))
        return IntroPistolGrab::Other;

    const uintptr_t pistol = FindObjectByGuid(pistolGuid);
    if (!pistol)
        return IntroPistolGrab::Other;
    bool owned[13];
    int current = 0;
    if (!OwnedWeapons(owned, current) || owned[2])
        return IntroPistolGrab::Other;
    if (g_pickupUsable < 0)
        g_pickupUsable = CheckPickups() ? 1 : 0;
    if (g_pickupUsable != 1)
        return IntroPistolGrab::Other;

    uint16_t slot = 0xFFFF;
    __try { slot = *reinterpret_cast<const uint16_t*>(g_pickupNode+4); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return IntroPistolGrab::Other; }
    for (int seen = 0; slot < kMaxSlots && seen < 1024; ++seen)
    {
        uintptr_t object = 0;
        float pos[3];
        uint16_t next = 0xFFFF;
        if (!ReadSlot(slot, object, pos, next))
            break;
        slot = next;
        if (object != pistol)
            continue;
        // While it is still stored offstage, reserve the grip only when the
        // hand is at the drawer. Once it is moved, reach the live pickup.
        if (!within(pos, drawer, drawerTolerance))
            return within(hand, drawer, gripReach) ? IntroPistolGrab::Reserved : IntroPistolGrab::Other;
        if (!within(hand, pos, gripReach))
            return IntroPistolGrab::Other;
        static ULONGLONG lastAttempt = 0;
        const ULONGLONG now = GetTickCount64();
        if (lastAttempt && now-lastAttempt < 100)
            return IntroPistolGrab::Reserved;
        lastAttempt = now;
        // OnColNotify refuses inactive or already collected pickups. A true
        // return from CallColNotify only means the call itself completed.
        if (CallColNotify(pistol, g_player) && OwnedWeapons(owned, current) && owned[2])
        {
            VR_LOG_INFO("Pickups: right grip took the opening pistol from the drawer.");
            return IntroPistolGrab::Taken;
        }
        return IntroPistolGrab::Reserved;
    }
    return IntroPistolGrab::Other;
}

// ---- Scannable objects -------------------------------------------------------
// Same type table as the pickups: the node whose object_desc is named "Lore Object".
// object::m_WorldBBox (two 16-byte vector3) sits right after m_L2W: Min +0x50, Max +0x60.
int       g_loreUsable = -1;
uintptr_t g_loreNode   = 0;

uintptr_t FindTypeNode(const char* typeName)
{
    const uintptr_t pickup = FindPickupNode();
    if (!pickup)
        return 0;
    const uintptr_t table = pickup - 16u * kPickupType;
    for (unsigned i = 0; i < 256; ++i)
    {
        const uintptr_t node = table + 16u * i;
        if (node + 16 > kSlots)
            break;
        uintptr_t desc = 0, name = 0;
        __try
        {
            desc = *reinterpret_cast<const uintptr_t*>(node + 12);
            if (desc < 0x10000)
                continue;
            name = *reinterpret_cast<const uintptr_t*>(desc + 8);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            continue;
        }
        if (NameIs(name, typeName))
            return node;
    }
    return 0;
}

static bool InTypeList(uintptr_t node,uintptr_t object)
{
    if (!node) return false;
    uint16_t slot=*reinterpret_cast<const uint16_t*>(node+4);
    for (int i=0;i<512 && slot<kMaxSlots;++i) {
        const auto address=kSlots+kSlotSize*slot;
        if (*reinterpret_cast<const uintptr_t*>(address)==object) return true;
        slot=*reinterpret_cast<const uint16_t*>(address+4);
    }
    return false;
}

// Native #371/#379 action lists both activate tracker #383 and its start
// sound; the ride action also disables the moving button until the path
// endpoint script re-enables it. Dispatch exactly those verified actions
// rather than depending on the flat-screen spatial Use/focus race.
bool StartHangarReturn(bool call)
{
    if (!g_valid || !PlayerHasControl()) return false;
    __try {
        constexpr unsigned char nativeActivate[]={0x8b,0x07,0x6a,0x01,0x8b,0xcf,0xff,0x50,0x3c};
        const auto base=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
        if (std::memcmp(base+0xB1AA1,nativeActivate,sizeof nativeActivate)) return false;
        const auto tracker=FindObjectByGuid(0xE0AACC1DA7EB6000ull);
        const auto ride=FindObjectByGuid(0x94CA665C567BA000ull);
        const auto sound=FindObjectByGuid(0xC017579E60A96C00ull);
        if (!tracker || !ride || !sound || !FindObjectByGuid(0x93A4511C369A2400ull) ||
            !InTypeList(FindTypeNode("Tracker"),tracker) ||
            !InTypeList(FindTypeNode("Focus Object"),ride) ||
            !InTypeList(FindTypeNode("Simple Sound Emitter"),sound)) return false;
        using Activate=void(__thiscall*)(uintptr_t,int);
        const auto trackerFn=(*reinterpret_cast<const uintptr_t* const*>(tracker))[15];
        const auto rideFn=(*reinterpret_cast<const uintptr_t* const*>(ride))[15];
        const auto soundFn=(*reinterpret_cast<const uintptr_t* const*>(sound))[15];
        const auto code=[](uintptr_t fn){return fn>=0x401000 && fn<0x6EB000;};
        if (!code(trackerFn) || !code(rideFn) || !code(soundFn)) return false;
        const float y=*reinterpret_cast<const float*>(tracker+0x44);
        const bool bottom=std::fabs(y-400.f)<15.f, upper=std::fabs(y-1180.f)<15.f;
        if (!bottom && !upper) return true; // already travelling; consume but don't restart
        if (call && !upper) return true; // call only from below when the lift is upstairs
        static uintptr_t lastTracker=0;
        static ULONGLONG lastStart=0;
        const auto now=GetTickCount64();
        if (tracker==lastTracker && now-lastStart<6000) return true;
        reinterpret_cast<Activate>(trackerFn)(tracker,1);
        if (!call) reinterpret_cast<Activate>(rideFn)(ride,0);
        reinterpret_cast<Activate>(soundFn)(sound,1);
        lastTracker=tracker; lastStart=now;
        VR_LOG_INFO("Lift: native Hangar B tracker started at %.0f (%s).",y,call ? "recall" : "ride");
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool StartCommScan(uintptr_t terminal)
{
    if (!g_valid || !PlayerHasControl()) return false;
    const auto image=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    // Retail TestPress 004B1AA1 and 004B1AD4 invoke slot 15 to activate
    // the linked TriggerEx and turn off its focus object. Constructors
    // at 00458A87 and 004B015C identify the two object vtables.
    constexpr unsigned char commTriggerActivate[]={
        0x53,0x55,0x56,0x57,0x8b,0x7c,0x24,0x14,0x8b,0xd9,0x89,0xbb,0x20,3,0,0};
    constexpr unsigned char commFocusOff[]={
        0xc7,0x81,0x68,1,0,0,0,0,0,0,0xc2,4,0};
    __try {
        if (uintptr_t(image)!=0x400000 ||
            std::memcmp(image+0x5AE00,commTriggerActivate,sizeof commTriggerActivate) ||
            std::memcmp(image+0xB2635,commFocusOff,sizeof commFocusOff)) return false;
        if (!terminal || FindObjectByGuid(comms::terminalId)!=terminal ||
            *reinterpret_cast<const uintptr_t*>(terminal)!=0x71BFD0 ||
            !*reinterpret_cast<const int*>(terminal+0x168)) return false;
        const auto state=*reinterpret_cast<const uintptr_t*>(terminal+0x160);
        if (!state || *reinterpret_cast<const uint64_t*>(state)!=comms::actionId ||
            !*reinterpret_cast<const int*>(state+0x68)) return false;
        const auto action=FindObjectByGuid(comms::actionId);
        if (!action || *reinterpret_cast<const uintptr_t*>(action)!=0x710778 ||
            *reinterpret_cast<const int*>(action+0x320) ||
            (*reinterpret_cast<const unsigned*>(action+4)&0x200u)) return false;
        using Activate=void(__thiscall*)(uintptr_t,int);
        reinterpret_cast<Activate>(0x45AE00)(action,1);
        if (!*reinterpret_cast<const int*>(action+0x320)) return false;
        reinterpret_cast<Activate>(0x4B2620)(terminal,0);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

CommReport StartCommReport()
{
    if (!g_valid || !PlayerHasControl()) return CommReport::Waiting;
    const auto image=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    // Retail ForceStartTrigger at 0045B180 takes the object in EAX.
    // It sets active (+320), action index (+334), RUN_IF (+330) and
    // ATTR_NEEDS_LOGIC_TIME (+4). Use the report relay's complete action
    // list, including its cleanup. Wait for #798's Ramirez pose to finish.
    constexpr unsigned char commForceStart[]={
        0x57,0x8b,0xf8,0x8b,0x4f,4,0xba,1,0,0,0,0x8b,0xc1,0x0b,0xc2,
        0x33,0xc8,0xf6,0xc1,8,0x89,0x97,0x20,3,0,0,0xc7,0x87,0x34,3,0,0,
        0,0,0,0,0x89,0x97,0x30,3,0,0,0x89,0x47,4};
    __try {
        if (uintptr_t(image)!=0x400000 ||
            std::memcmp(image+0x5B180,commForceStart,sizeof commForceStart)) return CommReport::Native;
        const auto scan=FindObjectByGuid(comms::actionId);
        if (scan && !(*reinterpret_cast<const unsigned*>(scan+4)&0x200u)) return CommReport::Waiting;
        const auto gate=FindObjectByGuid(comms::reportGateId);
        const auto dialog=FindObjectByGuid(comms::reportDialogId);
        if (!gate || !dialog || *reinterpret_cast<const uintptr_t*>(gate)!=0x710778 ||
            *reinterpret_cast<const uintptr_t*>(dialog)!=0x710778 ||
            (*reinterpret_cast<const unsigned*>(gate+4)&0x200u) ||
            !*reinterpret_cast<const int*>(gate+0x320) ||
            *reinterpret_cast<const int*>(gate+0x330) ||
            *reinterpret_cast<const int*>(dialog+0x320)) return CommReport::Native;
        const uintptr_t entry=0x45B180;
        __asm {
            mov eax,gate
            mov edx,entry
            call edx
        }
        return CommReport::Started;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return CommReport::Native; }
}

bool ReadLunarProgress(mission::LunarProgress& out)
{
    if (!g_valid) return false;
    __try {
        // Same retail object position (+40) and destruction flag as
        // GetWaypoints. Do not count an object waiting for removal.
        const auto a=FindObjectByGuid(mission::lunarBatteryA.guid);
        const auto b=FindObjectByGuid(mission::lunarBatteryB.guid);
        const auto pack=FindObjectByGuid(0x94CA6BD91AE12C00ull);
        if (!pack || (*reinterpret_cast<const unsigned*>(pack+4)&0x200u)) return false;
        out.a=a && !(*reinterpret_cast<const unsigned*>(a+4)&0x200u);
        out.b=b && !(*reinterpret_cast<const unsigned*>(b+4)&0x200u);
        out.installed=mission::LunarProgress::Placed(reinterpret_cast<const float*>(pack+0x40));
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

int GetWaypoints(waypoint::Point* out,int capacity)
{
    if (!g_valid || !PlayerHasControl() || !out || capacity<=0) return 0;
    static uintptr_t node=0, hazmat=0, scientist=0;
    static bool checked=false;
    __try {
        if (!checked) {
            checked=true;
            if (waypoint::Matches(reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr)))) {
                node=FindTypeNode("Nav Point");
                hazmat=FindTypeNode("NPC - Hazmat");
                scientist=FindTypeNode("Friendly Scientist");
            }
            if (node) VR_LOG_INFO("Objectives: following active campaign navigation points.");
            else VR_LOG_WARN("Objectives: navigation layout unavailable, skipping VR markers.");
        }
        int count=0;
        static const char* lastHangarGuide=nullptr;
        // This marker exists only in our patched FLYNOBJS archive. The
        // TOPHAT sequence destroys its trigger after saving the checkpoint.
        // Do not guide players in other levels or before that sequence.
        if (FindObjectByGuid(0xF2A1955600010002ull) &&
            !FindObjectByGuid(0x65F50D18B0CE2800ull)) {
            float feet[3],top=0;
            if (PlayerBounds(feet,top)) {
                const bool lowerDone=!FindObjectByGuid(0x65F50A98B55A2800ull) &&
                                     !FindObjectByGuid(0x94CA64DC2BDA6800ull);
                if (waypoint::HangarRoute(feet,lowerDone,out[count])) ++count;
            }
        }
        const char* guide=count ? out[0].name : nullptr;
        if (guide!=lastHangarGuide) {
            if (guide) VR_LOG_INFO("Objectives: TOPHAT route -> %s",guide);
            lastHangarGuide=guide;
        }
        // EXIT: once the cave bridge is out ("OneTime Core Preps" #537 has run
        // and destroyed itself), guide the player on the upper floor back to
        // the lift's top switch #334 until "Take Elevator Down" #369 is used.
        {
            auto alive=[](unsigned long long guid) {
                const auto o=FindObjectByGuid(guid);
                return o && !(*reinterpret_cast<const unsigned*>(o+4)&0x200u);
            };
            static bool lastLift=false;
            bool liftGuide=false;
            float feet[3],top=0;
            if (count<capacity && alive(mission::exitLiftDown.guid) && !alive(mission::exitCorePreps) &&
                alive(mission::exitTakeDown) && PlayerBounds(feet,top) && feet[1]>1000.f) {
                out[count]={};
                std::memcpy(out[count].world,mission::exitLiftDown.position,sizeof out[count].world);
                out[count].world[1]+=60.f;
                out[count].name="LIFT";
                ++count;
                liftGuide=true;
            }
            if (liftGuide!=lastLift) {
                VR_LOG_INFO(liftGuide ? "Objectives: EXIT bridge extended, guiding back to the lift."
                                      : "Objectives: EXIT lift guide off.");
                lastLift=liftGuide;
            }
        }
        // Both the retail walk-in and the generator checkpoint reach the
        // same live #906 and #909. Prefer #906 until the reroute starts.
        // TriggerEx's +320 flag is written at retail 0045AE0A.
        static bool lastLeverGuide=false;
        bool leverGuide=false;
        float generatorFeet[3],generatorTop=0;
        if (node && PlayerBounds(generatorFeet,generatorTop) && waypoint::InGeneratorRoom(generatorFeet) &&
            StaticObjectAt(waypoint::generatorLeverId,waypoint::generatorLever)) {
            constexpr unsigned char triggerActive[]={0x89,0xbb,0x20,3,0,0};
            const auto image=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
            const auto reroute=FindObjectByGuid(waypoint::generatorRerouteId);
            leverGuide=reroute && *reinterpret_cast<const uintptr_t*>(reroute)==0x710778 &&
                !std::memcmp(image+0x5AE0A,triggerActive,sizeof triggerActive) &&
                !*reinterpret_cast<const int*>(reroute+0x320);
        }
        if (leverGuide!=lastLeverGuide) {
            VR_LOG_INFO(leverGuide ? "Objectives: HOTZONE now points to the upstairs power lever."
                                  : "Objectives: HOTZONE power lever guide ended.");
            lastLeverGuide=leverGuide;
        }
        if (leverGuide) {
            out[0]={{waypoint::generatorLever[0],waypoint::generatorLever[1]+45.f,
                     waypoint::generatorLever[2]},"POWER LEVER"};
            return 1;
        }
        if (!node) return count;
        uint16_t slot=*reinterpret_cast<const uint16_t*>(node+4);
        for (int i=0;i<128 && slot<kMaxSlots && count<capacity;++i) {
            uintptr_t object=0;
            uint16_t next=0xffff;
            waypoint::Point p{};
            if (!ReadSlot(slot,object,p.world,next)) break;
            slot=next;
            if (!*reinterpret_cast<const int*>(object+0x80) ||
                (*reinterpret_cast<const unsigned*>(object+4)&0x200u)) continue;
            unsigned long long guid=0;
            std::memcpy(&guid,reinterpret_cast<const void*>(object+0x88),sizeof guid);
            if (guid) {
                const auto target=FindObjectByGuid(guid);
                if (target && !(*reinterpret_cast<const unsigned*>(target+4)&0x200u)) {
                    std::memcpy(p.world,reinterpret_cast<const void*>(target+0x40),sizeof p.world);
                    // #874 is active until the second battery is installed.
                    // #875 is active only from then until the launch.
                    // Leave the marker on the socket at the foot of the ladder,
                    // as in the original. The batteries have only their rings.
                    if (guid==mission::lunarSocket.guid && mission::MatchesCentre(mission::lunarSocket,p.world)) {
                        mission::LunarProgress progress{};
                        if (ReadLunarProgress(progress)) {
                            p.batteries=progress.Collected();
                            static int collected=-1,placed=-1;
                            if (collected!=p.batteries || placed!=progress.installed) {
                                VR_LOG_INFO("Objectives: lunar waypoint at the ladder socket. Batteries %d/2, first pack installed %d.",
                                            p.batteries,progress.installed);
                                collected=p.batteries;
                                placed=progress.installed;
                            }
                        }
                    } else if (guid==mission::lunarLaunch.guid && mission::MatchesCentre(mission::lunarLaunch,p.world)) {
                        static bool logged=false;
                        if (!logged) VR_LOG_INFO("Objectives: both batteries installed. Follow the launch console marker.");
                        logged=true;
                    }
                    // NavPoint.cpp places an actor marker 35 cm above the head.
                    // Approximate the head with the top of its live world box.
                    if (InTypeList(hazmat,target) || InTypeList(scientist,target)) {
                        const float top=*reinterpret_cast<const float*>(target+0x64);
                        if (top>p.world[1] && top-p.world[1]<400.f) p.world[1]=top+35.f;
                    }
                }
            }
            out[count++]=p;
        }
        return count;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

bool ReadLore(uint16_t slot, LoreBox& box, uint16_t& next)
{
    __try
    {
        const uintptr_t s = kSlots + kSlotSize * slot;
        box.object = *reinterpret_cast<const uintptr_t*>(s);
        next       = *reinterpret_cast<const uint16_t*>(s + 4);
        if (box.object < 0x10000 || *reinterpret_cast<const uint16_t*>(box.object + 0x74) != slot)
            return false;
        // Mirror all three retail lore filters at 004ABA93..004ABAB4.
        if (!*reinterpret_cast<const int*>(box.object + 0xD4) ||
            !*reinterpret_cast<const int*>(box.object + 0x100) ||
            (*reinterpret_cast<const uint32_t*>(box.object + 4) & 0x200u))
            return false;
        std::memcpy(box.min, reinterpret_cast<const void*>(box.object + 0x50), sizeof(box.min));
        std::memcpy(box.max, reinterpret_cast<const void*>(box.object + 0x60), sizeof(box.max));
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
    for (int k = 0; k < 3; ++k)
        if (!(box.min[k] <= box.max[k]) || box.max[k] - box.min[k] > 5000.0f || std::fabs(box.min[k]) > 1e6f)
            return false;   // not a box: leave it out
    return true;
}

bool CanReadLoreObjects()
{
    if (!g_valid)
        return false;
    if (g_loreUsable < 0)
    {
        constexpr unsigned char active[] = {0x8B,0x86,0xD4,0,0,0,0x85,0xC0};
        constexpr unsigned char standing[] = {0x8B,0x86,0,1,0,0,0x85,0xC0};
        constexpr unsigned char destroyed[] = {0x8B,0x46,0x04,0xF6,0xC4,0x02};
        const auto* base = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
        bool known = false;
        __try
        {
            known = base && std::memcmp(base+0xABA93, active, sizeof(active)) == 0 &&
                    std::memcmp(base+0xABAA1, standing, sizeof(standing)) == 0 &&
                    std::memcmp(base+0xABAAF, destroyed, sizeof(destroyed)) == 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { known = false; }
        g_loreNode = known ? FindTypeNode("Lore Object") : 0;
        g_loreUsable = g_loreNode ? 1 : 0;
        VR_LOG_INFO(g_loreNode ? "Scan: lore markers require active, in-range, non-destroyed objects."
                               : "Scan: the active lore list could not be verified; using the game's original brackets.");
    }
    return g_loreUsable == 1;
}

int GetLoreObjects(LoreBox* out, int max)
{
    if (!out || max <= 0 || !CanReadLoreObjects())
        return 0;
    uint16_t slot = 0xFFFF;
    __try
    {
        slot = *reinterpret_cast<const uint16_t*>(g_loreNode + 4);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
    int n = 0, seen = 0;
    while (slot != 0xFFFF && slot < kMaxSlots && seen < 512 && n < max)
    {
        ++seen;
        uint16_t next = 0xFFFF;
        if (ReadLore(slot, out[n], next))
            ++n;
        else if (next == 0xFFFF)
            break;
        slot = next;
    }
    return n;
}

bool GetScanObjectBounds(unsigned long long guid, LoreBox& box)
{
    if (!g_valid || !guid || guid == 0xffffffffull)
        return false;
    // The scanner's own 4AB904..4AB9B9 builds the centre from the object's box.
    const uintptr_t object = FindObjectByGuid(guid);
    if (!object)
        return false;
    __try
    {
        const auto* min = reinterpret_cast<const float*>(object+0x50);
        const auto* max = reinterpret_cast<const float*>(object+0x60);
        for (int k=0;k<3;++k)
        {
            if (!(min[k]<=max[k]) || max[k]-min[k]>5000.f || std::fabs(min[k])>1e6f)
                return false;
            box.min[k]=min[k];
            box.max[k]=max[k];
        }
        box.object=object;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

int GetFocusObjects(LoreBox* out, int max)
{
    if (!g_valid || !out || max<=0) return 0;
    static uintptr_t node=0;
    if (!node) node=FindTypeNode("Focus Object");
    if (!node) return 0;
    int count=0;
    __try {
        uint16_t slot=*reinterpret_cast<const uint16_t*>(node+4);
        for (int seen=0; slot<kMaxSlots && seen<512 && count<max; ++seen) {
            const uintptr_t entry=kSlots+kSlotSize*slot;
            const uintptr_t object=*reinterpret_cast<const uintptr_t*>(entry);
            const uint16_t next=*reinterpret_cast<const uint16_t*>(entry+4);
            if (object>=0x10000 && *reinterpret_cast<const uint16_t*>(object+0x74)==slot &&
                !(*reinterpret_cast<const unsigned*>(object+4)&0x200u)) {
                LoreBox box{};
                box.object=object;
                std::memcpy(box.min,reinterpret_cast<const void*>(object+0x50),sizeof box.min);
                std::memcpy(box.max,reinterpret_cast<const void*>(object+0x60),sizeof box.max);
                bool valid=true;
                for (int i=0;i<3;++i)
                    valid=valid && box.min[i]<=box.max[i] && box.max[i]-box.min[i]<=5000.f &&
                          std::fabs(box.min[i])<1e6f;
                if (valid) out[count++]=box;
            }
            slot=next;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return count; }
    return count;
}

uintptr_t CurrentWeapon()
{
    return g_valid && g_weaponUsable == 1 ? g_weaponPtr : 0;
}

bool StaticObjectAt(uint64_t guid, const float at[3])
{
    const uintptr_t object = FindObjectByGuid(guid);
    __try
    {
        if (!object || *reinterpret_cast<const uint64_t*>(object + 8) != guid)
            return false;
        const auto* p = reinterpret_cast<const float*>(object + 0x40);
        return std::fabs(p[0] - at[0]) <= 2.f && std::fabs(p[1] - at[1]) <= 2.f && std::fabs(p[2] - at[2]) <= 2.f;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

uintptr_t CurrentPlayer()
{
    return g_valid ? g_player : 0;
}

bool PlayerBounds(float feet[3], float& top)
{
    const auto player = CurrentPlayer();
    if (!player || !PlayerHasControl())
        return false;
    // Same object::m_L2W and m_WorldBBox used by pickups and lore.
    // player::GetLocalBBox takes its Y extents from character_physics,
    // including the current crouch. Reject stale bounds during transitions.
    __try
    {
        float lo[3], hi[3];
        std::memcpy(feet, reinterpret_cast<const void*>(player + 0x40), sizeof(lo));
        std::memcpy(lo, reinterpret_cast<const void*>(player + 0x50), sizeof(lo));
        std::memcpy(hi, reinterpret_cast<const void*>(player + 0x60), sizeof(hi));
        for (int i = 0; i < 3; ++i)
            if (!(std::fabs(feet[i]) < 1.e6f && lo[i] <= feet[i] + 2.f && hi[i] >= feet[i] - 2.f &&
                  hi[i] > lo[i] && hi[i] - lo[i] < 500.f))
                return false;
        top = hi[1];
        return std::fabs(lo[1] - feet[1]) < 2.f && top - feet[1] > 65.f && top - feet[1] < 245.f;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

bool ReadHangarRestore(float feet[3], bool& arrived)
{
    // Only the staged archive has the approach marker. The checkpoint
    // manager consumes exactly one restore ID, unlike a normal walk in.
    if (!g_valid || !PlayerHasControl() || !FindObjectByGuid(0xF2A1956500010002ull)) return false;
    const bool cp3 = FindObjectByGuid(0xE0AAC95CEB0BC000ull)!=0;
    const bool legacy = FindObjectByGuid(0xF2A1955600010001ull)!=0;
    if (cp3==legacy) return false;
    float top=0;
    if (!PlayerBounds(feet,top)) return false;
    arrived = !FindObjectByGuid(0x65F50D18B0CE2800ull);
    return true;
}

int PlayerAnimationState()
{
    if (!g_valid || !g_player || !PlayerHasControl() || g_hideArms)
        return -1;
    static int verified = -1;
    __try
    {
        if (verified < 0)
        {
            verified = 0;
            verified = melee::MatchesRetail(reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr))) ? 1 : 0;
            if (verified) VR_LOG_INFO("Melee: verified the retail player animation and combo states.");
            else VR_LOG_WARN("Melee: unknown player animation layout. Keeping normal controller poses.");
        }
        if (!verified) return -1;
        const int state = *reinterpret_cast<const int*>(g_player + melee::stateOffset);
        return state >= 0 && state <= 41 ? state : -1;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        static bool reported = false;
        if (!reported) VR_LOG_WARN("Melee: could not read the player animation. Keeping normal controller poses.");
        reported = true;
        return -1;
    }
}

bool DeathAnimation()
{
    if (!g_valid || !g_player || !PlayerHasControl()) return false;
    static int verified=-1;
    __try {
        if (verified<0) {
            verified=0;
            if (melee::DeathLayout(reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr)))) verified=1;
            else VR_LOG_WARN("Death hands: unknown retail state dispatcher. Leaving native rendering alone.");
        }
        return verified==1 && melee::IsDeath(*reinterpret_cast<const int*>(g_player+melee::stateOffset));
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

namespace {
void NoteLife()
{
    if (!g_valid || !g_player) return;
    static int verified=-1;
    __try {
        if (verified<0) {
            verified=melee::LifeLayout(reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr))) ? 1 : 0;
            if (!verified) VR_LOG_WARN("Death hands: unknown retail death flag. Only a new player object ends the hold.");
        }
        if (verified==1 && g_lives.Update(g_player,*reinterpret_cast<const int*>(g_player+melee::stateOffset)))
            VR_LOG_INFO("Death hands: alive again in the same player object (respawn %u).",g_lives.count);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
}

// The scanner is a weapon object of its own type ("Scanner", WeaponScanner.cpp:88).
// Held = the player's current weapon is one of the objects on that type's list.
int       g_scannerUsable = -1;
uintptr_t g_scannerNode   = 0;

int HoldsScanner()
{
    if (!g_valid || g_weaponUsable != 1)
        return -1;
    if (g_scannerUsable < 0)
    {
        g_scannerNode = FindTypeNode("Scanner");
        if (!g_scannerNode)
            g_scannerNode = FindTypeNode("Weapon Scanner");
        g_scannerUsable = g_scannerNode ? 1 : 0;
        VR_LOG_INFO(g_scannerNode ? "Scan: found the game's scanner weapon type; the scanner in hand is read from the game."
                                  : "Scan: the game's scanner weapon type was not found; automatic scanning disabled.");
    }
    if (g_scannerUsable != 1)
        return -1;
    if (!g_hasWeapon || !g_weaponPtr)
        return 0;
    uint16_t slot = 0xFFFF;
    __try
    {
        slot = *reinterpret_cast<const uint16_t*>(g_scannerNode + 4);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return -1;
    }
    for (int seen = 0; slot != 0xFFFF && slot < kMaxSlots && seen < 64; ++seen)
    {
        uintptr_t object = 0;
        uint16_t  next   = 0xFFFF;
        __try
        {
            const uintptr_t s = kSlots + kSlotSize * slot;
            object = *reinterpret_cast<const uintptr_t*>(s);
            next   = *reinterpret_cast<const uint16_t*>(s + 4);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1;
        }
        if (object == g_weaponPtr)
            return 1;
        slot = next;
    }
    return 0;
}

// The held weapon's type: the type node whose object list holds it (object_desc names,
// e.g. "Desert Eagle", "SMP Rifle"). Looked up once per weapon change (read only).
uintptr_t g_typeOfWeapon = 0;          // the weapon object the name below is for
char      g_weaponType[48] = {};
bool      g_typeLooked = false;

bool ListHolds(uintptr_t node, uintptr_t object)
{
    uint16_t slot = 0xFFFF;
    __try
    {
        slot = *reinterpret_cast<const uint16_t*>(node + 4);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
    for (int seen = 0; slot != 0xFFFF && slot < kMaxSlots && seen < 2048; ++seen)
    {
        uintptr_t o = 0;
        uint16_t  next = 0xFFFF;
        __try
        {
            const uintptr_t s = kSlots + kSlotSize * slot;
            o    = *reinterpret_cast<const uintptr_t*>(s);
            next = *reinterpret_cast<const uint16_t*>(s + 4);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
        if (o == object)
            return true;
        slot = next;
    }
    return false;
}

bool CopyName(uintptr_t node, char* out, size_t size)
{
    __try
    {
        const uintptr_t desc = *reinterpret_cast<const uintptr_t*>(node + 12);
        if (desc < 0x10000)
            return false;
        const char* name = *reinterpret_cast<const char* const*>(desc + 8);
        if (reinterpret_cast<uintptr_t>(name) < 0x10000)
            return false;
        size_t i = 0;
        for (; i + 1 < size && name[i]; ++i)
            out[i] = (name[i] >= 32 && name[i] < 127) ? name[i] : '?';
        out[i] = 0;
        return i > 0;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

const char* CurrentWeaponType()
{
    const uintptr_t weapon = CurrentWeapon();
    if (!weapon || !g_hasWeapon)
        return "";
    // WeaponDualShotgun.cpp registers TYPE_WEAPON_SHOTGUN too, so the
    // shared object list reported 'Shotgun' even for slot 7 in play logs.
    if (const auto* name=ShotgunSlotName(g_heldItem)) return name;
    if (g_typeLooked && g_typeOfWeapon == weapon)
        return g_weaponType;
    g_typeLooked   = true;
    g_typeOfWeapon = weapon;
    g_weaponType[0] = 0;
    const uintptr_t pickup = FindPickupNode();
    if (pickup)
    {
        const uintptr_t table = pickup - 16u * kPickupType;
        for (unsigned i = 0; i < 256; ++i)
        {
            const uintptr_t node = table + 16u * i;
            if (node + 16 > kSlots)
                break;
            if (ListHolds(node, weapon))
            {
                if (!CopyName(node, g_weaponType, sizeof(g_weaponType)))
                    g_weaponType[0] = 0;
                break;
            }
        }
    }
    VR_LOG_INFO("Weapon: now holding '%s'.", g_weaponType[0] ? g_weaponType : "(type not found)");
    return g_weaponType;
}

bool HoldsWeaponType(const char* name)
{
    return std::strcmp(CurrentWeaponType(), name) == 0;
}

bool MutantTarget(uintptr_t player, uint64_t id, dash::Target& out)
{
    if (!player || player!=CurrentPlayer()) return false;
    __try {
        // Recheck the original actor before teleport and on landing, even
        // if the reticle has already moved to another actor.
        if (!id) id=dash::ReticleId(player);
        if (!id) { out={}; return true; }
        return dash::ReadTarget(player,FindObjectByGuid(id),id,out);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        static bool warned=false;
        if (!warned) {
            VR_LOG_WARN("Mutant dash: could not read the enemy safely. Ignoring the target.");
            warned=true;
        }
        return false;
    }
}

namespace {
// Assembly contracts checked in dash::AssistLayout before enabling assist.
// These calls run on the game thread between logic updates, never while
// the movement or living-contact collision query is in progress.
bool DashHostile(uintptr_t player,uintptr_t actor)
{
    unsigned faction=(dash::Field<unsigned>(actor,0x524)&0x800) ?
        0x20000u : dash::Field<unsigned>(actor,0xAC);
    int result;
    __asm {
        mov ecx,player
        mov eax,faction
        mov edx,004B67B0h
        call edx
        mov result,eax
    }
    return result!=0;
}

bool DashClear(uintptr_t player,const float* eye,const dash::Target& t)
{
    __declspec(align(16)) float from[4]={eye[0],eye[1],eye[2],1.f};
    __declspec(align(16)) float to[4]={t.feet[0],t.feet[1]+.65f*t.height,t.feet[2],1.f};
    const unsigned guidLow=dash::Field<unsigned>(player,8),guidHigh=dash::Field<unsigned>(player,12);
    __asm {
        lea esi,to
        lea eax,from
        push eax
        push guidHigh
        push guidLow
        mov eax,00918B30h
        mov edx,00506FC0h
        call edx
        push 10800h
        push 20000000h
        push -1
        mov ecx,eax
        mov edx,005059C0h
        call edx
    }
    // 0x4FDFA7 reads this count after the same player LOS query.
    return dash::Field<int>(0x919B30,0)==0;
}
}

bool WideMutantTarget(uintptr_t player,const float* eye,const float* ray,bool allowFeeding,dash::Target& out)
{
    if (!player || player!=CurrentPlayer()) return false;
    __try {
        out=dash::Pick(player,dash::Field<uintptr_t>(0x80E368,0),eye,ray,
            [player](uintptr_t actor){ return DashHostile(player,actor); },
            [player,eye](const dash::Target& t){ return DashClear(player,eye,t); },allowFeeding);
        return out.id!=0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static bool warned=false;
        if (!warned) {
            VR_LOG_WARN("Mutant dash: unreadable actor list or sight check. Skipping wide targeting.");
            warned=true;
        }
        return false;
    }
}

uintptr_t FeedingActor(uintptr_t player,uint64_t id)
{
    if (!player || !id || player!=CurrentPlayer() || !PlayerHasControl() || !HoldsMutation()) return 0;
    __try {
        const auto actor=FindObjectByGuid(id);
        dash::Target target{};
        return dash::ReadTarget(player,actor,id,target) && target.InReach() && dash::Feeding(target) &&
               DashHostile(player,actor) ? actor : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

bool HasDemutationChamber()
{
    // ONEOFTHM #660 (animated doors) survives the one-shot #659 trigger.
    return FindObjectByGuid(0x80CED5DBBC6E2800ull) || FindObjectByGuid(0x80CED5DBBC6F0400ull);
}

bool HoldsMutation()
{
    // The pickup table names the mutant claws "Mutation " (trailing space, play log 2026-12-14).
    return std::strncmp(CurrentWeaponType(), "Mutation", 8) == 0;
}

// Skipping in-game cutscenes: cinema_object::OnActivate(FALSE) (Cinema.cpp:2000) is
// the game's own end of a cinema. OnActivate is the virtual right after OnColNotify
// (object.hpp:438-440; OnColNotify's slot, kColNotifyVt, is already used above), so
// slot 15. Checked before any call, against a pickup's table:
//   slot 14 OnColNotify: pickup overrides it, cinema doesn't -> different
//   slot 15 OnActivate : both override it                    -> different
//   slot 16 OnEvent    : neither overrides it                -> the same
// and every pointer inside A51.exe's code section.
constexpr unsigned kOnActivateSlot = kColNotifyVt / 4 + 1;
uintptr_t g_cinemaNode     = 0;
int       g_cinemaUsable   = -1;
uintptr_t g_cinemaActivate = 0;   // verified cinema_object::OnActivate

bool InCode(uintptr_t a)
{
    return a >= 0x401000 && a < 0x6EB000;
}

uintptr_t FirstObject(uintptr_t node)
{
    uint16_t slot = 0xFFFF;
    __try
    {
        slot = *reinterpret_cast<const uint16_t*>(node + 4);
        for (int seen = 0; slot != 0xFFFF && slot < kMaxSlots && seen < 64; ++seen)
        {
            const uintptr_t s = kSlots + kSlotSize * slot;
            const uintptr_t object = *reinterpret_cast<const uintptr_t*>(s);
            if (object >= 0x10000 && *reinterpret_cast<const uint16_t*>(object + 0x74) == slot)
                return object;
            slot = *reinterpret_cast<const uint16_t*>(s + 4);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    return 0;
}

bool VerifyCinemaActivate(uintptr_t cinema)
{
    const uintptr_t pickup = g_pickupNode ? FirstObject(g_pickupNode) : 0;
    if (!pickup)
        return false;   // no pickup in this level to compare with: try again later
    uintptr_t c[3] = {}, p[3] = {};
    __try
    {
        const uintptr_t* cv = *reinterpret_cast<uintptr_t* const*>(cinema);
        const uintptr_t* pv = *reinterpret_cast<uintptr_t* const*>(pickup);
        for (int k = 0; k < 3; ++k)
        {
            c[k] = cv[kOnActivateSlot - 1 + k];
            p[k] = pv[kOnActivateSlot - 1 + k];
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
    for (int k = 0; k < 3; ++k)
        if (!InCode(c[k]) || !InCode(p[k]))
            return false;
    const bool ok = c[0] != p[0] && c[1] != p[1] && c[2] == p[2];
    VR_LOG_INFO("Cutscene skip: cinema OnActivate at %08X %s (slots 14-16 cinema %08X %08X %08X, pickup %08X %08X %08X).",
                static_cast<unsigned>(c[1]), ok ? "verified" : "NOT as expected - skipping in-game cutscenes is off",
                static_cast<unsigned>(c[0]), static_cast<unsigned>(c[1]), static_cast<unsigned>(c[2]),
                static_cast<unsigned>(p[0]), static_cast<unsigned>(p[1]), static_cast<unsigned>(p[2]));
    if (!ok)
    {
        g_cinemaUsable = 0;
        return false;
    }
    g_cinemaActivate = c[1];
    return true;
}

// The retail cinema_object::OnActivate (004DE6B0) checked by its first bytes, so a level
// without a pickup to compare with can still use it. It stores Flag in m_bCinemaActive
// (+0x88) and sets m_bCinemaDone (+0x8C) when an active cinema is ended.
constexpr uintptr_t kRetailCinemaActivate = 0x004DE6B0;
constexpr uintptr_t kCinemaActiveOffset   = 0x88;

bool RetailCinemaActivate()
{
    static int ok = -1;
    if (ok < 0)
    {
        static const uint8_t kBytes[] = { 0x83, 0xEC, 0x24, 0x53, 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x34, 0x33, 0xDB };
        ok = 0;
        __try
        {
            ok = std::memcmp(reinterpret_cast<const void*>(kRetailCinemaActivate), kBytes, sizeof(kBytes)) == 0 ? 1 : 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        VR_LOG_INFO("Cutscene skip: retail cinema OnActivate at %08X %s.", static_cast<unsigned>(kRetailCinemaActivate),
                    ok ? "found" : "not as expected (checked against a pickup instead)");
    }
    return ok == 1;
}

bool FindCinemaNode()
{
    if (g_cinemaUsable == 0)
        return false;
    if (!g_cinemaNode)
    {
        if (!FindPickupNode())
            return false;
        g_cinemaNode = FindTypeNode("Cinema");
        if (!g_cinemaNode)
        {
            g_cinemaUsable = 0;
            VR_LOG_INFO("Cutscene skip: the game's cinema object type was not found; in-game cutscenes can't be skipped.");
            return false;
        }
    }
    if (!g_cinemaActivate && RetailCinemaActivate())
        g_cinemaActivate = kRetailCinemaActivate;
    return true;
}

// Cinema objects playing now (m_bCinemaActive): the ones a skip can end.
int ActiveCinemas(uint64_t* firstGuid,bool* reliable)
{
    if (reliable) *reliable=false;
    if (firstGuid) *firstGuid=0;
    if (!g_valid || !FindCinemaNode() || !g_cinemaActivate)
        return 0;
    uint16_t slot = 0xFFFF;
    bool complete=true;
    int active = 0;
    __try
    {
        slot = *reinterpret_cast<const uint16_t*>(g_cinemaNode + 4);
        for (int seen = 0; slot != 0xFFFF && slot < kMaxSlots && seen < 256; ++seen)
        {
            const uintptr_t s = kSlots + kSlotSize * slot;
            const uintptr_t object = *reinterpret_cast<const uintptr_t*>(s);
            if (object >= 0x10000 && *reinterpret_cast<const uint16_t*>(object + 0x74) == slot)
            {
                const uintptr_t vtable = *reinterpret_cast<const uintptr_t*>(object);
                if (reinterpret_cast<const uintptr_t*>(vtable)[kOnActivateSlot] != g_cinemaActivate)
                    complete=false;
                else if (*reinterpret_cast<const uint32_t*>(object + kCinemaActiveOffset) != 0)
                {
                    // A51.exe 5A3307 and 5A330D compare the object's GUID at +8/+C.
                    if (!active && firstGuid) std::memcpy(firstGuid,reinterpret_cast<const void*>(object+8),8);
                    ++active;
                }
            } else complete=false;
            slot = *reinterpret_cast<const uint16_t*>(s + 4);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
    if (reliable) *reliable=complete && slot==0xFFFF;
    return active;
}

// cinema_object (Cinema.hpp:119-127): rhandle m_AudioPackage, f32 m_AudioLength +0x84,
// m_bCinemaActive +0x88, then m_bCinemaDone +0x8C, m_bIs2D +0x90, m_AudioStatus +0x94,
// m_AnimStatus +0x98, m_VoiceID +0x9C, then char m_Descriptor[64] at +0xA0 (the cinema's audio
// descriptor, the one name it carries in a retail build). (+0x9C was read first by mistake:
// the voice id, logged as name "?".)
bool PlayingCinemaName(char* out, unsigned size, int* actionMarkers, float* seconds)
{
    if (!out || size < 2)
        return false;
    out[0] = 0;
    if (seconds)
        *seconds = -1.0f;
    if (!g_valid || !FindCinemaNode() || !g_cinemaActivate)
        return false;
    __try
    {
        uint16_t slot = *reinterpret_cast<const uint16_t*>(g_cinemaNode + 4);
        for (int seen = 0; slot != 0xFFFF && slot < kMaxSlots && seen < 256; ++seen)
        {
            const uintptr_t s = kSlots + kSlotSize * slot;
            const uintptr_t object = *reinterpret_cast<const uintptr_t*>(s);
            if (object >= 0x10000 && *reinterpret_cast<const uint16_t*>(object + 0x74) == slot)
            {
                const uintptr_t vtable = *reinterpret_cast<const uintptr_t*>(object);
                if (reinterpret_cast<const uintptr_t*>(vtable)[kOnActivateSlot] == g_cinemaActivate &&
                    *reinterpret_cast<const uint32_t*>(object + kCinemaActiveOffset) != 0)
                {
                    if (seconds)
                    {
                        const float length = *reinterpret_cast<const float*>(object + 0x84);
                        *seconds = std::isfinite(length) && length > 0.0f && length < 3600.0f ? length : -1.0f;
                    }
                    if (actionMarkers)
                        *actionMarkers = *reinterpret_cast<const int*>(object + 0x12C);
                    const char* name = reinterpret_cast<const char*>(object + 0xA0);
                    unsigned n = 0;
                    while (n < 64 && n + 1 < size && name[n] >= 0x20 && name[n] < 0x7F)
                    {
                        out[n] = name[n];
                        ++n;
                    }
                    out[n] = 0;
                    if (!(n > 0 && (n == 64 || name[n] == 0)))
                        out[0] = 0;
                    return true;   // a cinema is playing (its name may be empty)
                }
            }
            slot = *reinterpret_cast<const uint16_t*>(s + 4);
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        out[0] = 0;
    }
    return false;
}

// A cinema's ACTIVATING action markers switch on what comes next (the next scene, the
// triggers that hand control back) as its clock passes them (cinema_object::ProcessMarkers,
// Cinema.cpp:1485). OnActivate(FALSE) ends the cinema without them, so a skip before the last
// marker left the game waiting forever (user test Dec 9: McCann's death scene, skipped 6.6 s
// in, never moved on). Before ending it, the game's own ProcessMarkers runs once with the
// clock set past the end, so every marker not reached yet fires, in the game's own way.
// Retail ProcessMarkers 004DD610 takes the cinema in EDI; m_PrevTime +0x108, m_CurrTime +0x10C,
// m_nActionMarkers +0x12C, m_ActionMarkers +0x130 (0x68-byte markers).
constexpr uintptr_t kProcessMarkers = 0x004DD610;
constexpr uintptr_t kCinemaCurrTime = 0x10C;

bool ProcessMarkersFound()
{
    static int ok = -1;
    if (ok < 0)
    {
        static const uint8_t kBytes[] = { 0x55, 0x8B, 0xEC, 0x83, 0xE4, 0xF0, 0x83, 0xEC, 0x18, 0x8B, 0x87, 0x90, 0x00, 0x00, 0x00 };
        ok = 0;
        __try
        {
            ok = std::memcmp(reinterpret_cast<const void*>(kProcessMarkers), kBytes, sizeof(kBytes)) == 0 ? 1 : 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
        VR_LOG_INFO("Cutscene skip: retail cinema ProcessMarkers at %08X %s.", static_cast<unsigned>(kProcessMarkers),
                    ok ? "found (a skip fires the markers not reached yet)" : "not as expected (a skip only ends the cinema)");
    }
    return ok == 1;
}

__declspec(naked) void __stdcall CallProcessMarkers(uintptr_t /*cinema*/)
{
    __asm
    {
        push ebp
        mov  ebp, esp
        push ebx
        push esi
        push edi
        mov  edi, [ebp + 8]
        mov  eax, kProcessMarkers
        call eax
        pop  edi
        pop  esi
        pop  ebx
        pop  ebp
        ret  4
    }
}

int FireRemainingMarkers(uintptr_t cinema)
{
    if (!ProcessMarkersFound())
        return -1;
    __try
    {
        float* curr = reinterpret_cast<float*>(cinema + kCinemaCurrTime);
        const float saved = *curr;
        const int markers = *reinterpret_cast<const int*>(cinema + 0x12C);
        *curr = 1.0e9f;
        CallProcessMarkers(cinema);
        *curr = saved;
        return markers;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return -2;
    }
}

bool CrispyCamera()
{
    return g_valid && g_camera && g_cameraGuid == crispy::cameraGuid;
}

// Only called inside the scene checks' SEH after verifying the entry points
// and the call sites in retail A51.exe. 591E40 takes ECX=object_affecter.
static uintptr_t ResolveEdgar(uintptr_t selector)
{
    using Resolve=uintptr_t(__thiscall*)(uintptr_t);
    return reinterpret_cast<Resolve>(0x591E40)(selector);
}

// 56ED74..89 validates the voice ID in EAX (633EB0) and releases it
// with EAX=id, [esp+4]=0.0f (633C50, ret 4). No global audio changes.
__declspec(noinline) static bool StopEdgarVoice(unsigned voice)
{
    int valid;
    __asm {
        mov eax,voice
        mov edx,00633EB0h
        call edx
        mov valid,eax
        test eax,eax
        jz done
        push 0
        mov eax,voice
        mov edx,00633C50h
        call edx
    done:
    }
    return valid!=0;
}

const char* EdgarDialog(uint64_t& id,bool finish)
{
    if (!CinemaOn() || g_camera || (finish && ActiveCinemas()!=0)) return nullptr;
    const auto image=reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
    static uint64_t warned=0;
    for (const auto& scene : burial::edgarScenes) {
        if (finish && id!=scene.trigger) continue;
        const auto trigger=FindObjectByGuid(scene.trigger);
        if (!trigger) continue;
        const auto result=reinterpret_cast<uintptr_t>(image)==0x400000
            ? burial::Edgar(image,scene,trigger,FindObjectByGuid,ResolveEdgar,finish ? StopEdgarVoice : nullptr)
            : burial::Line::Mismatch;
        if (result==burial::Line::Ready || result==burial::Line::Stopped) {
            id=scene.trigger;
            if (result==burial::Line::Stopped)
                VR_LOG_INFO("Edgar skip in %s: ended %s. %s",scene.level,scene.voice,
                            scene.tracker ? "Advanced the player camera to its closing fade."
                                          : "The game will finish the camera move and fade.");
            return scene.voice;
        }
        if (result==burial::Line::Mismatch && warned!=scene.trigger) {
            VR_LOG_WARN("Edgar skip in %s: the dialogue, camera path or game code did not match. Keeping normal playback.",
                        scene.level);
            warned=scene.trigger;
        }
    }
    if (finish) VR_LOG_WARN("Edgar skip: the original scene is no longer available.");
    return nullptr;
}

// Unlike a normal optional object lookup, a fault must not mean that
// a prerequisite was destroyed. Propagate it to script::Update's SEH.
// Update verifies 4013F0 and the ECX object manager at 55E855 first.
static uintptr_t FindScriptObject(uint64_t id)
{
    using Lookup=uintptr_t(__thiscall*)(void*,uint64_t);
    return reinterpret_cast<Lookup>(0x4013F0)(reinterpret_cast<void*>(kObjMgr),id);
}

bool ScriptedScene(script::State& state,DWORD now,bool finish)
{
    const auto image=reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
    bool reliable=false;
    if (!CinemaOn() || reinterpret_cast<uintptr_t>(image)!=0x400000 ||
        ((finish || state.continuing) && (ActiveCinemas(nullptr,&reliable)!=0 || !reliable))) {
        state={};
        return false;
    }
    const auto result=script::Update(state,image,g_cameraGuid,FindScriptObject,ResolveEdgar,StopEdgarVoice,now,finish);
    if (result==burial::Line::Stopped) {
        const auto& step=state.scene->steps[state.step];
        VR_LOG_INFO("Scripted skip in %s: ended %s %s. The level script will continue.",
                    state.scene->level,step.kind==script::Kind::Delay ? "the wait for" : "the line",step.name);
        return finish;
    }
    if (result==burial::Line::Mismatch || finish) {
        static uint64_t warned=0;
        const uint64_t id=state.scene ? state.scene->trigger : 1;
        if (warned!=id || finish)
            VR_LOG_WARN("Scripted skip: %s changed or could not be verified. Leaving the scene running.",
                        state.scene ? state.scene->steps[state.step].name : "the game script");
        warned=id;
        state={};
        return false;
    }
    return result==burial::Line::Ready;
}

bool GrayShieldSkipReady()
{
    // An early OnActivate(FALSE) also interrupts the Gray's cinematic
    // animation. Allow it to establish the actor before ending the scene.
    // The successful player skip was at ~10.7 s and the failed ones at ~3.4.
    // Use the live cinema clock, not elapsed wall time or a previous attempt.
    const uintptr_t cinema=FindObjectByGuid(kGrayShieldCinema);
    if (!cinema || !RetailCinemaActivate() || !ProcessMarkersFound()) return false;
    __try {
        const auto table=*reinterpret_cast<const uintptr_t*>(cinema);
        if (reinterpret_cast<const uintptr_t*>(table)[kOnActivateSlot]!=kRetailCinemaActivate ||
            !*reinterpret_cast<const uint32_t*>(cinema+kCinemaActiveOffset)) return false;
        const float elapsed=*reinterpret_cast<const float*>(cinema+kCinemaCurrTime);
        return std::isfinite(elapsed) && elapsed>=14.f && elapsed<=26.f &&
               !FindObjectByGuid(0xA91CAF1A9618A400ull);
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

namespace {
struct Escape {
    rescue::Route route{};
    rescue::Runner scientist[5]{};
    uint64_t guards[4]={rescue::guards[0],rescue::guards[1]};
    uintptr_t player=0;
    DWORD last=0, released=0;
    DWORD deathAt[5]{};
    unsigned attacked=0, finished=0, fallen=0, pending=0, retried=0;
    unsigned aimedAt=0, shooter=0, victim=0;
    bool returning=false, fade=false, started=false;
};
Escape escape;

// Called inside UpdateRescue's SEH guard after checking the retail image.
using RescueTrigger=int(__thiscall*)(uintptr_t,const rescue::Route*);
bool Order(uintptr_t actor,const rescue::Route& action,bool wake)
{
    if (wake) {
        using Activate=void(__thiscall*)(uintptr_t,int);
        reinterpret_cast<Activate>(0x5656F0)(actor,1);
    }
    return reinterpret_cast<RescueTrigger>(0x562B30)(actor,&action)!=0;
}

// Keep the nonstandard calls out of optimized caller loops. MSVC cannot
// infer which volatile registers (including XMM) these callees overwrite.
__declspec(noinline) void SetRescueDoorOpen(uintptr_t door)
{
    __asm {
        mov eax,door
        mov ecx,7
        mov edx,0049E590h
        call edx
    }
}

void OpenRescueDoor(uintptr_t door)
{
    // Same request as the retail OPEN action at 5AA911. Advance just this
    // door's animation, collision and portal, never the game or the camera.
    auto flags=reinterpret_cast<unsigned*>(door+0x264);
    const unsigned prior=*flags&8;
    __try {
        *flags|=8;
        SetRescueDoorOpen(door);
        using Tick=void(__thiscall*)(uintptr_t,float);
        const auto tick=reinterpret_cast<Tick>(0x49E740);
        for (int i=0;i<60 && !rescue::Open(door);++i) tick(door,.05f);
        if (rescue::Open(door)) tick(door,.01f);
    } __finally {
        *flags=(*flags&~8u)|prior;
    }
}

// Use the same NPC call as character::CinemaFireWeapon. Only invoked
// for a verified room guard, never through the player's cached item.
__declspec(noinline) bool FireRescueShot(uintptr_t item,uint64_t owner,rescue::Position to)
{
    struct alignas(16) Point { float x,y,z,w; };
    Point velocity{}, destination{to.x,to.y+120,to.z,1};
    int fired;
    __asm {
        push 0
        lea eax,owner
        push eax
        lea eax,destination
        push eax
        lea eax,velocity
        push eax
        mov eax,item
        mov ecx,1
        mov edx,0046C1D0h
        call edx
        mov fired,eax
    }
    return fired==1;
}

bool GuardShot(uintptr_t guard,uint64_t id,rescue::Position to)
{
    __try {
        const auto image=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
        rescue::Position ignored{};
        if (reinterpret_cast<uintptr_t>(image)!=0x400000 || !rescue::ShotRetail(image) ||
            !rescue::Guard(guard,id,ignored) || rescue::Read<unsigned>(guard,kCurrentItem)!=4) return false;
        using GetItem=uintptr_t(__thiscall*)(uintptr_t);
        const auto item=reinterpret_cast<GetItem>(kGetWeapon)(guard);
        if (!item || rescue::Read<unsigned>(item,0)!=0x719E38 ||
            rescue::Read<uint64_t>(item,8)!=rescue::Read<uint64_t>(guard,0x1D8+4*8)) return false;
        return FireRescueShot(item,id,to);
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// 554138..554176 is the retail bullet tracer call site.
__declspec(noinline) bool DoorwayTracer(rescue::Position from,rescue::Position to)
{
    if (!rescue::Read<uintptr_t>(0x9165D0,0)) return false;
    struct alignas(16) Point { float x,y,z,w; };
    Point startPoint{from.x,from.y+140,from.z,1}, endPoint{to.x,to.y+120,to.z,1};
    unsigned color=0xffffd898;
    float fade=.18f;
    __asm {
        lea eax,color
        push eax
        lea eax,endPoint
        push eax
        lea eax,startPoint
        push eax
        push fade
        xor ecx,ecx
        mov esi,009165D0h
        mov edx,00463F60h
        call edx
    }
    return true;
}

// door::WakeUp uses EAX for this. Ask the door to respond to proximity,
// leaving locking, animations, portal updates and closing to the engine.
__declspec(noinline) void WakeRescueDoor(uintptr_t door)
{
    if (!rescue::CanWake(door)) return;
    __asm {
        mov eax,door
        mov edx,0049E400h
        call edx
    }
}

bool MatchRescue(rescue::Plan& plan)
{
    if (!g_valid || !g_cinema || !g_camera || g_cameraGuid!=rescue::camera || !g_player ||
        !RetailCinemaActivate() || g_cinemaActivate!=kRetailCinemaActivate) return false;
    const auto image=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    const auto scene=FindObjectByGuid(rescue::cinema);
    __try {
        if (reinterpret_cast<uintptr_t>(image)!=0x400000 || !scene ||
            rescue::Read<uint64_t>(scene,8)!=rescue::cinema ||
            rescue::Read<unsigned>(scene,kCinemaActiveOffset)!=1 ||
            rescue::Read<unsigned>(scene,0x12C)!=0 ||
            rescue::Read<uintptr_t>(rescue::Read<uintptr_t>(scene,0),0x3C)!=kRetailCinemaActivate)
            return false;
        // Recheck on the actual A press, before stopping the film clears its clock.
        return rescue::Retail(image) && rescue::RescueWindow(rescue::Read<float>(scene,kCinemaCurrTime),plan)
            && rescue::Prepare(FindObjectByGuid,plan);
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool SetCleanup(uintptr_t trigger,int active)
{
    if (!trigger) return true;
    __try {
        if (FindObjectByGuid(rescue::cleanup)!=trigger || rescue::Read<unsigned>(trigger,0)!=0x710778) return false;
        using Activate=void(__thiscall*)(uintptr_t,int);
        reinterpret_cast<Activate>(0x45AE00)(trigger,active);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void StartRoomScripts()
{
    __try {
        const bool extras=rescue::ReleaseExtras(FindObjectByGuid(rescue::reinforcements));
        const bool card=rescue::ReleaseObjective(FindObjectByGuid(rescue::sequence));
        VR_LOG_INFO("Rescue: reinforcement wait %s, card wait %s.",
                    extras ? "skipped" : "not active",card ? "skipped" : "not active");
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        VR_LOG_WARN("Rescue: optional room scripts unavailable. Leaving them to the level.");
    }
}

// #917's two additional guards have variable GUIDs. Resolve only its two
// RUNAIM actors once their activation actions have executed. Never pick a
// random soldier elsewhere in the level.
void FindExtraGuards(Escape& e)
{
    const auto t=FindObjectByGuid(rescue::reinforcements);
    if (!rescue::Active(t,rescue::reinforcements) || rescue::Read<unsigned>(t,0x334)<13) return;
    for (unsigned i=2;i<4;++i) {
        if (e.guards[i]) continue;
        const auto a=rescue::Action(t,rescue::reinforcements,i+9,0x72EE68);
        if (!a || rescue::Read<unsigned>(a,0x38)!=1 || rescue::Read<unsigned>(a,0x20)!=0x72C710) continue;
        using Resolve=uintptr_t(__thiscall*)(uintptr_t);
        const auto npc=reinterpret_cast<Resolve>(0x591E40)(a+0x20);
        if (npc && rescue::Read<unsigned>(npc,0)==rescue::guardVtable) e.guards[i]=rescue::Read<uint64_t>(npc,8);
    }
}

void ClearRescueRunner(uint64_t guid)
{
    using Remove=void(__thiscall*)(uintptr_t,uint64_t,int);
    reinterpret_cast<Remove>(0x4602F0)(kObjMgr,guid,0);
}

// Replace the level's run-to-cover orders that ignore sight. Keep the
// other guards fighting while one turns toward a scientist.
void EngageGuards(Escape& e,DWORD age)
{
    const auto player=rescue::Read<uint64_t>(e.player,8);
    if (!player) return;
    if (age<12000 && (!e.guards[2] || !e.guards[3])) FindExtraGuards(e);
    for (unsigned i=0;i<4;++i) {
        const bool resume=e.shooter==(1u<<i) && e.victim;
        if (!e.guards[i] || (!resume && (age>=12000 || (e.attacked&(1u<<i))))) continue;
        const auto npc=FindObjectByGuid(e.guards[i]);
        rescue::Position pos{};
        if (!rescue::Guard(npc,e.guards[i],pos) || !Order(npc,rescue::Attack(e.route,player),!resume)) continue;
        e.attacked|=1u<<i;
        if (resume) e.shooter=0;
        VR_LOG_INFO("Rescue: guard %u ordered to attack the player at +%lu ms.",i+1,age);
    }
    if (!age && !e.attacked) VR_LOG_INFO("Rescue: waiting for native guard faction changes. Scientists released.");
}

void TargetDoorwayRunner(Escape& e)
{
    if (e.victim) return;
    unsigned lead=5;
    rescue::Position target{};
    for (unsigned i=0;i<5;++i) {
        if (((e.fallen|e.finished)&(1u<<i)) || !e.scientist[i].running) continue;
        rescue::Position p{};
        if (!rescue::Actor(FindObjectByGuid(rescue::scientists[i]),i,p) ||
            !e.scientist[i].AtDoor(p)) continue;
        if (lead==5 || p.x>target.x) { lead=i; target=p; }
    }
    if (lead==5) return;
    const unsigned bit=1u<<lead;
    // The rear entrance at #990 provides the scripted line of fire if
    // the player already cleared the room. Never animate a dead guard.
    rescue::Position from{-18050,300,27400};
    uintptr_t shooter=0;
    unsigned slot=0;
    float best=0;
    for (unsigned i=0;i<4;++i) {
        if (!(e.attacked&(1u<<i))) continue;
        const auto npc=FindObjectByGuid(e.guards[i]);
        rescue::Position pos{};
        if (!rescue::Guard(npc,e.guards[i],pos)) continue;
        const float dx=pos.x-target.x,dz=pos.z-target.z;
        const float distance=dx*dx+dz*dz;
        if (!shooter || distance<best || e.shooter==(1u<<i)) {
            shooter=npc; slot=i; from=pos; best=distance;
            if (e.shooter==(1u<<i)) break;
        }
    }
    if (shooter && (e.aimedAt!=bit || e.shooter!=(1u<<slot))) {
        const bool aimed=Order(shooter,rescue::Attack(e.route,rescue::scientists[lead]),false);
        e.shooter=1u<<slot;
        e.aimedAt=bit;
        VR_LOG_INFO("Rescue: guard %u targeting scientist %u at the doorway. AI order %s.",
                    slot+1,lead+1,aimed ? "accepted" : "deferred");
    }
    // #987 is at -16200. Hit the leader a metre outside, independent
    // of where the player walked. Reserve just this actor for all retries.
    if (target.x<-16100) return;
    e.victim=bit;
    const bool fired=shooter && GuardShot(shooter,e.guards[slot],target);
    const bool traced=DoorwayTracer(from,target);
    VR_LOG_INFO("Rescue: %s aimed at scientist %u outside #987 (%.0f, %.0f). Tracer %s.",
                fired ? "Native guard shot" : shooter ? "Scripted guard shot" : "Scripted shot from rear entry",
                lead+1,target.x,target.z,traced ? "shown" : "unavailable");
}

// A successful TriggerState only means the command was queued. Keep
// fallen actors off the route until the game confirms death or removal.
void FinishRescueDeath(Escape& e,unsigned i,uintptr_t actor,DWORD now)
{
    const unsigned bit=1u<<i;
    if (!actor) {
        e.finished|=bit;
        VR_LOG_INFO("Rescue: scientist %u no longer in the live actor list.",i+1);
        return;
    }
    rescue::Position p{};
    if (!rescue::Actor(actor,i,p,true)) {
        e.finished|=bit;
        VR_LOG_WARN("Rescue: invalid scientist %u. Leaving that slot alone.",i+1);
        return;
    }
    if (rescue::Read<unsigned>(actor,0xC4)) {
        e.finished|=bit;
        VR_LOG_INFO("Rescue: game confirmed scientist %u dead after the %s shot.",i+1,
                    e.fallen&bit ? "cutscene" : "doorway");
        return;
    }
    const bool retry=(e.pending&bit)!=0;
    if (retry && now-e.deathAt[i]<750) return;
    // TriggerState checks active state +5F4, type +48 at 562B44.
    // Give an in-progress death time to transfer the body to the game.
    const auto state=rescue::Read<uintptr_t>(actor,0x5F4);
    if (state && rescue::Read<unsigned>(state,0x48)==8) return;
    const bool queued=Order(actor,rescue::FatalHit(e.route),retry);
    if (!retry || !(e.retried&bit)) {
        VR_LOG_INFO("Rescue: scientist %u %s death request %s. Waiting for confirmation.",
                    i+1,retry ? "repeat" : "initial",queued ? "accepted" : "deferred");
    }
    if (retry) e.retried|=bit;
    e.pending|=bit;
    e.deathAt[i]=now;
}


void RunEscape(Escape& e,DWORD now,uintptr_t room,uintptr_t hall)
{
    if (!e.started) {
        e.started=true;
        e.released=now;
        OpenRescueDoor(room);
        if (rescue::Open(room)) VR_LOG_INFO("Rescue: front door #987 open on return to gameplay.");
        else VR_LOG_WARN("Rescue: #987 still moving. Leaving the open request with the engine.");
    }
    const DWORD age=now-e.released;
    if (age>45000) { e={}; VR_LOG_WARN("Rescue: route timed out. Leaving remaining actors in place."); return; }
    EngageGuards(e,age);
    TargetDoorwayRunner(e);
    for (unsigned i=0;i<5;++i) {
        const unsigned bit=1u<<i;
        if (e.finished&bit) continue;
        const auto guid=rescue::scientists[i];
        const auto actor=FindObjectByGuid(guid);
        if ((e.fallen|e.victim)&bit) {
            FinishRescueDeath(e,i,actor,now);
            continue;
        }
        rescue::Position p{};
        if (!rescue::Actor(actor,i,p)) {
            VR_LOG_WARN("Rescue: scientist %u is no longer available. Leaving that slot alone.",i+1);
            e.finished|=bit;
            continue;
        }
        auto& runner=e.scientist[i];
        runner.previous=p;
        if (p.x<-15950) WakeRescueDoor(room);
        if (runner.turned && p.z>26150 && p.z<27200) WakeRescueDoor(hall);
        const auto step=runner.Next(age,p);
        if (step==rescue::Step::Wait) continue;
        if (step!=rescue::Step::Clear) {
            const bool turn=runner.turned || step==rescue::Step::Turn;
            const auto destination=turn ? rescue::exitMarker : rescue::passMarker;
            auto run=e.route;
            // Protect the escape from incidental damage only for this RUN.
            // The doorway victim's AI_DEATH replaces it with flags clear.
            run.words[0x54/4]|=0x20;
            std::memcpy(run.words+0x68/4,&destination,8);
            if (!Order(actor,run,!runner.running && !runner.retried)) {
                if (!runner.retried) VR_LOG_WARN("Rescue: scientist %u waiting for the current AI task.",i+1);
                runner.retried=true;
            } else {
                runner.started=age;
                runner.running=true;
                runner.turned=turn;
                runner.retried=step==rescue::Step::Retry;
                VR_LOG_INFO("Rescue: scientist %u running %s from (%.0f, %.0f) at +%lu ms.",i+1,
                            turn ? "to the hall beyond #3" : "through #987 past the player",p.x,p.z,age);
            }
            continue;
        }
        // #888 references all five actors during the orange card update.
        if (FindObjectByGuid(rescue::sequence)) continue;
        ClearRescueRunner(guid);
        e.finished|=bit;
        VR_LOG_INFO("Rescue: scientist %u cleared #3 and despawned in the hall at (%.0f, %.0f).",i+1,p.x,p.z);
    }
    if (e.finished==31) e={};
}
}

bool RescueAvailable(bool& expired)
{
    expired=false;
    if (!g_camera || g_cameraGuid!=rescue::camera) return false;
    rescue::Plan plan{};
    const bool valid=MatchRescue(plan);
    if (plan.fallen==rescue::fourthHit) {
        expired=true;
        VR_LOG_INFO("Rescue: fourth shot at %.3f s. Closing the rescue window.",plan.seconds);
        return false;
    }
    if (valid) return true;
    static bool warned=false;
    if (!warned) VR_LOG_WARN("Rescue: the scene, five scientists or room route did not match. Keeping the ordinary skip.");
    warned=true;
    return false;
}

bool ReturningFromRescue() { return escape.returning && escape.player==g_player && g_valid; }

void UpdateRescue()
{
    auto& e=escape;
    if (!e.player) return;
    const DWORD now=GetTickCount();
    if (!g_valid || g_player!=e.player || !FindObjectByGuid(rescue::exitMarker)) {
        VR_LOG_INFO("Rescue: player or level changed. Leaving any remaining actors in place.");
        e={};
        return;
    }
    if (!PlayerHasControl()) return;
    if (e.returning) {
        e.returning=false;
        if (e.fade) RecoverBlackFadeAfterSkip(true);
        VR_LOG_INFO("Rescue: live gameplay restored. Starting the escape and guard attack.");
    }
    if (e.started && now-e.last<33) return;
    e.last=now;
    const auto image=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    if (!rescue::Retail(image)) {
        VR_LOG_WARN("Rescue: retail action checks failed. Stopping.");
        e={};
        return;
    }
    __try {
        // A checkpoint reload can reuse both the player address and GUIDs.
        const auto scene=FindObjectByGuid(rescue::cinema);
        if (scene && rescue::Read<unsigned>(scene,kCinemaActiveOffset)) { e={}; return; }
        const auto room=FindObjectByGuid(rescue::roomDoor), hall=FindObjectByGuid(rescue::hallDoor);
        const auto cleanup=FindObjectByGuid(rescue::cleanup);
        if (!rescue::Door(room,rescue::roomDoor) || !rescue::Door(hall,rescue::hallDoor) ||
            (cleanup && rescue::Read<unsigned>(cleanup,0x320)) || !FindObjectByGuid(rescue::passMarker)) {
            VR_LOG_WARN("Rescue: room or cleanup trigger changed. Stopping.");
            e={};
            return;
        }
        RunEscape(e,now,room,hall);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        e={};
        VR_LOG_WARN("Rescue: scene access failed. Stopping the escape.");
    }
}

int SkipCinemas(bool rescuing)
{
    if (g_cinemaUsable == 0)
        return -1;
    FindCinemaNode();
    if (!g_cinemaNode)
    {
        if (!FindPickupNode())
            return -1;
        g_cinemaNode = FindTypeNode("Cinema");
        if (!g_cinemaNode)
        {
            g_cinemaUsable = 0;
            VR_LOG_INFO("Cutscene skip: the game's cinema object type was not found; in-game cutscenes can't be skipped.");
            return -1;
        }
    }
    uint16_t slot = 0xFFFF;
    __try
    {
        slot = *reinterpret_cast<const uint16_t*>(g_cinemaNode + 4);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return -1;
    }
    using OnActivateFn = void(__thiscall*)(uintptr_t, int);
    int told = 0;
    // The playing cinemas are collected first: one a marker starts now (the next scene) plays on.
    uintptr_t playingNow[32];
    int nPlaying = 0;
    for (int seen = 0; slot != 0xFFFF && slot < kMaxSlots && seen < 256; ++seen)
    {
        uintptr_t object = 0, vtable = 0;
        uint16_t  next   = 0xFFFF;
        __try
        {
            const uintptr_t s = kSlots + kSlotSize * slot;
            object = *reinterpret_cast<const uintptr_t*>(s);
            next   = *reinterpret_cast<const uint16_t*>(s + 4);
            if (object >= 0x10000 && *reinterpret_cast<const uint16_t*>(object + 0x74) == slot)
                vtable = *reinterpret_cast<const uintptr_t*>(object);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return told;
        }
        if (vtable)
        {
            if (!g_cinemaActivate && !VerifyCinemaActivate(object))
                return g_cinemaUsable == 0 ? -1 : told;
            uintptr_t fn = 0;
            __try
            {
                fn = reinterpret_cast<const uintptr_t*>(vtable)[kOnActivateSlot];
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                fn = 0;
            }
            bool playing = false;
            __try
            {
                playing = *reinterpret_cast<const uint32_t*>(object + kCinemaActiveOffset) != 0;
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
            }
            if (fn == g_cinemaActivate && playing && nPlaying < 32)   // a playing cinema object (not a subclass)
                playingNow[nPlaying++] = object;
        }
        slot = next;
    }
    const auto image = reinterpret_cast<const uint8_t*>(GetModuleHandleW(nullptr));
    const bool crispyScene = CrispyCamera();
    for (int i=0;i<nPlaying;++i)
        if (playingNow[i]==FindObjectByGuid(kGrayShieldCinema) && !GrayShieldSkipReady())
            return 0;
    rescue::Plan plan{};
    if (rescuing && (nPlaying!=1 || playingNow[0]!=FindObjectByGuid(rescue::cinema) ||
        !MatchRescue(plan) || !SetCleanup(plan.wait,0))) {
        VR_LOG_WARN("Rescue: scene changed before the press. Leaving it running.");
        return -1;
    }
    if (crispyScene && (nPlaying != 1 || playingNow[0] != FindObjectByGuid(crispy::cinemaGuid) ||
        !RetailCinemaActivate() || g_cinemaActivate != kRetailCinemaActivate ||
        !crispy::CheckDelay(image, FindObjectByGuid(crispy::triggerGuid), false)))
    {
        VR_LOG_WARN("Cutscene: Crispy's scene or 14-second wait did not match. Leaving the scene running.");
        return -1;
    }
    for (int i = 0; i < nPlaying; ++i)
    {
        const uintptr_t object = playingNow[i];
        // GETBIG's transformation has no markers. Its trigger owns the transition.
        const int fired = (crispyScene || rescuing) ? 0 : FireRemainingMarkers(object);
        if (fired == -2)
            VR_LOG_WARN("Cutscene skip: firing the cinema's remaining markers failed; it is only ended.");
        else if (fired >= 0)
            VR_LOG_INFO("Cutscene skip: the cinema's markers not reached yet fired (%d action marker(s) in it).", fired);
        __try
        {
            reinterpret_cast<OnActivateFn>(g_cinemaActivate)(object, 0);
            ++told;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            VR_LOG_WARN("Cutscene skip: the game's cinema end call failed; skipping is off.");
            if (rescuing) SetCleanup(plan.wait,1);
            g_cinemaUsable = 0;
            return -1;
        }
    }
    if (rescuing && told==1) {
        escape={};
        escape.player=g_player;
        escape.route=plan.route;
        escape.fallen=plan.fallen;
        VR_LOG_INFO("Rescue: A at %.3f s. Scientists already shot in the film (5, 4, 3): %u, %u, %u.",
                    plan.seconds,(plan.fallen>>4)&1u,(plan.fallen>>3)&1u,(plan.fallen>>2)&1u);
        escape.returning=rescue::ReleaseCamera(FindObjectByGuid,plan);
        escape.fade=plan.branch==1 && plan.delay==14;
        if (!escape.returning)
            VR_LOG_WARN("Rescue: parent script changed. Waiting for native camera release.");
        else StartRoomScripts();
        VR_LOG_INFO("Rescue: ended the film. Starting the room on the first live frame.");
    }
    if (crispyScene && told == 1) {
        if (crispy::CheckDelay(image, FindObjectByGuid(crispy::triggerGuid), true))
            VR_LOG_INFO("Cutscene: finished Crispy's 14-second wait. The game will start the fight.");
        else
            VR_LOG_WARN("Cutscene: Crispy's trigger changed. Leaving the remaining wait alone.");
    }
    if (told==1 && !rescuing && CinemaOn() && g_cameraGuid==burial::gateCamera) {
        const auto gate= g_cinemaActivate==kRetailCinemaActivate && RetailCinemaActivate()
            ? burial::FinishGate(image,FindObjectByGuid,playingNow[0]) : burial::Gate::Mismatch;
        if (gate==burial::Gate::Mismatch)
            VR_LOG_WARN("The Burial: the gate script did not match. Keeping the game's normal wait.");
        else
            VR_LOG_INFO("The Burial: %s. Shortened the gate fade and wait. The game will set up the fight.",
                        gate==burial::Gate::Released ? "Released the leaper animation wait" : "Leaper already finished");
    }
    VR_LOG_INFO("Cutscene skip: %d cinema object(s) told to end.", told);
    return told;
}

bool RecoverBlackFadeAfterSkip(bool rescueFade)
{
    if (!Valid() || !PlayerHasControl())
        return false;
    // Retail action_screen_fade::Execute at 5A5AE0 passes g_PostEffectMgr
    // (84DD30) to StartScreenFade at 43D630. That function stores start/end
    // BGRA at +0C/+10, elapsed/duration at +14/+18 and FadeAudio at +1C.
    constexpr uintptr_t manager = 0x84DD30;
    constexpr uintptr_t startFade = 0x43D630;
    constexpr unsigned char callsite[] = {0xB9,0x30,0xDD,0x84,0x00,0xE8,0x24,0x7B,0xE9,0xFF};
    constexpr unsigned char entry[] = {0x0F,0x57,0xC0,0xF3,0x0F,0x10,0x4C,0x24,0x08,0x56,0x8B,0xF1,
                                       0xF3,0x0F,0x11,0x46,0x14,0xF3,0x0F,0x11,0x4E,0x18};
    __try
    {
        if (std::memcmp(reinterpret_cast<const void*>(0x5A5B02),callsite,sizeof(callsite)) ||
            std::memcmp(reinterpret_cast<const void*>(startFade),entry,sizeof(entry)))
            return false;
        const auto end = *reinterpret_cast<const DWORD*>(manager+0x10);
        const float elapsed = *reinterpret_cast<const float*>(manager+0x14);
        const float duration = *reinterpret_cast<const float*>(manager+0x18);
        // Only the verified #961 action 14 can interrupt its own one-second
        // fade. Other skips still require a completed, opaque black frame.
        if (end != 0xFF000000 || !std::isfinite(elapsed) || !std::isfinite(duration) ||
            (rescueFade ? duration!=1.f : elapsed < duration))
            return false;
        using StartFade = void (__thiscall*)(void*,DWORD,float,int);
        reinterpret_cast<StartFade>(startFade)(reinterpret_cast<void*>(manager),0u,rescueFade ? .03f : .25f,0);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool HasWeapon()
{
    return !g_valid || g_weaponUsable != 1 || g_hasWeapon;
}

bool HoldsGun()
{
    return HasWeapon() && HoldsScanner() != 1;
}

// actor (Actor.hpp:783-789): inventory2 m_Inventory2 (f32 m_Data[INVEN_COUNT = 42]), then
// guid m_WeaponGuids[13] at +0x1D8 and inven_item m_CurrentWeaponItem at +0x244 (both
// confirmed by GetCurrentWeaponPtr's bytes, kGetWeaponBytes). 42 floats end exactly at
// +0x1D8, so the amounts start at +0x130 (as the lea ecx,[reg+130h] before inventory calls).
// Read only when every amount looks like an amount and the weapon in hand is owned.
constexpr uintptr_t kInventory   = 0x130;
constexpr int       kInvenCount  = 42;

bool ReadInventory(uintptr_t player, float (&amounts)[kInvenCount], int& current)
{
    __try
    {
        std::memcpy(amounts, reinterpret_cast<const void*>(player + kInventory), sizeof(amounts));
        current = *reinterpret_cast<const int*>(player + kCurrentItem);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

bool GrenadeStock(uintptr_t& player, bool stock[2])
{
    if (!g_valid || !g_player || g_weaponUsable != 1) return false;
    __try
    {
        // Retail 44A3A4/44A4F4 compare [edi+2468h] with 13h/15h.
        // 44A456..44A483 deducts from [edi+130h+4*item] after the throw.
        player = g_player;
        for (int i=0; i<2; ++i) {
            const float count=*reinterpret_cast<const float*>(player+kInventory+4*(19+2*i));
            stock[i]=count>=1.f && count<=100000.f;
        }
        return stock[0] || stock[1];
    }
    __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool SelectGrenade(uintptr_t player,int type)
{
    bool stock[2]; uintptr_t current=0;
    if ((type!=19 && type!=21) || !GrenadeStock(current,stock) || current!=player || !stock[(type-19)/2]) return false;
    __try {
        // Retail event handlers at 44A3A4 and 44A4F4 dispatch on this inventory item.
        *reinterpret_cast<int*>(player+0x2468)=type;
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool OwnedWeapons(bool owned[13], int& current)
{
    std::memset(owned, 0, 13 * sizeof(bool));
    current = 0;
    if (!g_valid || g_weaponUsable != 1 || !g_player)
        return false;
    float amounts[kInvenCount];
    if (!ReadInventory(g_player, amounts, current))
        return false;
    for (const float a : amounts)
        if (!(a >= 0.0f && a <= 100000.0f))   // NaN fails too
            return false;
    if (current < 0 || current > 12 || (current != 0 && amounts[current] < 1.0f))
    {
        static bool logged = false;
        if (!logged)
        {
            logged = true;
            VR_LOG_WARN("Weapon wheel: the player's inventory did not read as expected (weapon %d, amount %.2f); "
                        "SMG selection is unavailable.", current, current >= 0 && current <= 12 ? amounts[current] : -1.0f);
        }
        return false;
    }
    for (int i = 1; i <= 12; ++i)
        owned[i] = amounts[i] >= 1.0f;
    static unsigned s_lastMask = 0xFFFFFFFFu;
    unsigned mask = 0;
    for (int i = 1; i <= 12; ++i)
        mask |= owned[i] ? 1u << i : 0u;
    if (mask != s_lastMask)
    {
        s_lastMask = mask;
        VR_LOG_INFO("Weapon wheel: weapons owned (inventory items 1-12) %03X, in hand item %d.", mask >> 1, current);
    }
    return true;
}

// Retail focus_object::TestPress at 004B1ABA calls the two-argument
// audio_mgr::Play at 006335A0 with ECX=00940C00, descriptor and Start=1.
// 004B0240 initializes the positive state to FocusObject_Positive.
// WeaponSniper.cpp uses the higher step (004AE522, SNI_Zoom_x10) and
// lower step (004AE5FC, SNI_Zoom_x2). Both call the same mixer at
// 006335D0. These are cue names only. The VR lens controls magnification.
void PlayCue(Cue cue)
{
    constexpr unsigned char audioPlay[]={0x55,0x8b,0xec,0x83,0xe4,0xf0,0x83,0xec,0x10,0x8b,0x55,0x0c,
        0x6a,0x00,0x6a,0x00,0x6a,0xff,0x8d,0x44,0x24,0x0c,0x50,0x52,0x8b,0x55,0x08,0x51,0xe8,
        0x0f,0,0,0,0x8b,0xe5,0x5d,0xc2,0x08,0x00};
    constexpr unsigned char focusPlay[]={0x6a,0x01,0x50,0xb9,0x00,0x0c,0x94,0x00,0xe8,0xd9,0x1a,0x18,0x00};
    constexpr unsigned char positiveCue[]={0xc7,0x86,0xe0,0,0,0,0xe0,0xc3,0x71,0};
    constexpr unsigned char highCue[]={0xba,0x5c,0xbb,0x71,0x00,0xe9,0xd5,0,0,0};
    constexpr unsigned char lowCue[]={0xba,0x6c,0xbb,0x71,0x00,0x6a,0x01,0x68,0x00,0x0c,0x94,0x00,0xe8,0xc3,0x4f,0x18,0x00};
    // 004B0360 assigns FocusObject_Negative (0071C3C8) to the
    // negative focus state. Both descriptors are present in HOT.000.
    constexpr unsigned char negativeCue[]={0xc7,0x86,0x50,0x01,0,0,0xc8,0xc3,0x71,0};
    static bool unavailable=false,reported[4][2]{};
    if (unavailable || !PlayerHasControl()) return;
    const auto* base=reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    __try {
        if (uintptr_t(base)!=0x400000 || std::memcmp(base+0x2335A0,audioPlay,sizeof audioPlay) ||
            std::memcmp(base+0xB1ABA,focusPlay,sizeof focusPlay) ||
            std::memcmp(base+0xB0240,positiveCue,sizeof positiveCue) ||
            std::memcmp(base+0xAE522,highCue,sizeof highCue) ||
            std::memcmp(base+0xAE5FC,lowCue,sizeof lowCue)) {
            unavailable=true;
            VR_LOG_WARN("Feedback: unknown game audio layout. Skipping extra cues.");
            return;
        }
        if (cue==Cue::EmptySocket && std::memcmp(base+0xB0360,negativeCue,sizeof negativeCue)) {
            static bool warned=false;
            if (!warned) VR_LOG_WARN("Lunar: unknown error sound layout. Skipping this cue.");
            warned=true;
            return;
        }
        const char* name=cue==Cue::EmptySocket ? "FocusObject_Negative" :
                         cue==Cue::Terminal ? "FocusObject_Positive" :
                         cue==Cue::ZoomIn ? "SNI_Zoom_x10" : "SNI_Zoom_x2";
        using Play=unsigned (__thiscall*)(void*,const char*,int);
        const auto play=reinterpret_cast<Play>(base+0x2335A0);
        const bool ok=play(reinterpret_cast<void*>(0x940C00),name,1)!=0;
        if (!reported[int(cue)][ok]) {
            reported[int(cue)][ok]=true;
            if (ok) VR_LOG_INFO("Feedback: game mixer started %s.",name);
            else VR_LOG_WARN("Feedback: game mixer could not start %s.",name);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        unavailable=true;
        VR_LOG_WARN("Feedback: game audio unavailable. Skipping extra cues.");
    }
}

void PlaySmgZoomCue()
{
    static smg_zoom::Samples samples{};
    static const bool loaded=smg_zoom::Load(ExeDirectory()+L"\\AUDIO\\HOT.000",samples);
    if (!loaded) {
        static bool logged=false;
        if (!logged) VR_LOG_WARN("Scope: the original sniper zoom cue could not be read from HOT.000.");
        logged=true;
        return;
    }
    // A private wave stream avoids interrupting the pistol's independent
    // PlaySound effects. Only a second SMG zoom can restart this cue.
    if (g_smgZoomOutput) waveOutReset(g_smgZoomOutput);
    RetireSmgZoomCue();
    if (g_smgZoomOutput) return;
    WAVEFORMATEX format{WAVE_FORMAT_PCM,1,smg_zoom::sampleRate,2*smg_zoom::sampleRate,2,16,0};
    HWAVEOUT output=nullptr;
    MMRESULT result=waveOutOpen(&output,WAVE_MAPPER,&format,0,0,CALLBACK_NULL);
    if (result==MMSYSERR_NOERROR) {
        g_smgZoomOutput=output;
        g_smgZoomHeader.lpData=reinterpret_cast<char*>(samples.data());
        g_smgZoomHeader.dwBufferLength=sizeof samples;
        result=waveOutPrepareHeader(g_smgZoomOutput,&g_smgZoomHeader,sizeof g_smgZoomHeader);
        if (result==MMSYSERR_NOERROR)
            result=waveOutWrite(g_smgZoomOutput,&g_smgZoomHeader,sizeof g_smgZoomHeader);
    }
    if (result==MMSYSERR_NOERROR) {
        static bool logged=false;
        if (!logged) VR_LOG_INFO("Scope: playing the original sniper zoom click on the SMG.");
        logged=true;
    } else {
        static bool logged=false;
        if (!logged) VR_LOG_WARN("Scope: the SMG zoom audio could not start (waveOut error %u).",result);
        logged=true;
        RetireSmgZoomCue();
    }
}

unsigned ControlFor()
{
    return g_controlSince ? GetTickCount() - g_controlSince : 0;
}
} // namespace vr::gamestate



