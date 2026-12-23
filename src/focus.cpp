#include "focus.hpp"
#include "low_reach.hpp"

#include "config.hpp"
#include "comms.hpp"
#include "energy_door.hpp"
#include "mission_focus.hpp"
#include "wheel.hpp"
#include "gamestate.hpp"
#include "log.hpp"
#include "scanner.hpp"
#include "sight.hpp"
#include "stereo.hpp"

#include <MinHook.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace vr::focus {
namespace {

// Retail focus_object::TestPress uses ESI for the object. At VA 0x4B19BD
// the three eligibility gates have passed. The +0x174 field is m_bLookingAt,
// also written by OnAdvanceLogic (0x4B1960). The instructions at 0x4B19C7
// honor the object's InteractLOS setting; 0x4B19D8 still checks m_bHasLOS.
// OnAdvanceLogic at 0x4B1564 reads the world box at +0x50/+0x60.
constexpr uintptr_t kUseLookRva = 0x0B19BD;
const unsigned char kUseLookBytes[] = {
    0x8B, 0x86, 0x74, 0x01, 0x00, 0x00, 0x85, 0xC0, 0x75, 0x11,
    0x8B, 0x86, 0x60, 0x01, 0x00, 0x00, 0x8B, 0x48, 0x5C, 0x85,
    0xC9, 0x0F, 0x85, 0x0E, 0x01, 0x00, 0x00,
    0x8B, 0x86, 0x7C, 0x01, 0x00, 0x00, 0x85, 0xC0
};
void* g_useLookOriginal = nullptr;
const unsigned char* g_useRequiresLook = nullptr;
const unsigned char* g_useLooksAtObject = nullptr;
ULONGLONG g_useUntil = 0;

comms::Hold g_commHold;
ULONGLONG g_scanFlashUntil=0;
ULONGLONG g_commReportDeadline=0;
uintptr_t g_commReportPlayer=0;
bool g_terminalVerified=false;
bool g_saucerStateVerified=false;
mission::Target g_pressed;
uintptr_t g_pressedObject=0;
unsigned long long g_pressedAction=0;
// Spatial triggers such as ILLUMIN's head pickup (#190) and retinal scanner
// (#188) need condition_check_focus_object, i.e. focus_object::HasFocus() =
// m_bLookingAt at +0x174, on the same tick as Use. focus_object::OnAdvanceLogic
// clears that field every tick unless the flat reticle is within 125 px of the
// object (retail 004B196F), so v0.9.43's post-render write was overwritten.
// For a short window after X, that clearing store writes 1 for the pressed
// object instead (StoreLookingAt), and the post-render write stays as a backup.
uintptr_t g_holdFocusObject=0;
ULONGLONG g_holdFocusUntil=0;
bool g_holdFocusLogged=false;
bool g_lookingAtPatched=false;
constexpr ULONGLONG kHoldFocusMs=400;

void HoldFocus(uintptr_t object)
{
    g_holdFocusObject=object;
    g_holdFocusUntil=GetTickCount64()+kHoldFocusMs;
    g_holdFocusLogged=false;
}

// Retail focus_object::TestPress (004B1990) checks active, interaction
// range and standing area before kUseLookRva. At 004B19D8 it checks LOS.
// 004B1A6D reads the action GUID from the current state at +160h.
bool TerminalLayout(const unsigned char* base)
{
    constexpr unsigned char terminalGates[] = {
        0x8B,0x86,0x68,1,0,0,0x83,0xEC,0x44,0x85,0xC0,0x0F,0x84,0x45,1,0,0,
        0x8B,0x86,0x88,1,0,0,0x85,0xC0,0x0F,0x84,0x37,1,0,0,
        0x8B,0x86,0x8C,1,0,0,0x85,0xC0,0x0F,0x84,0x29,1,0,0 };
    constexpr unsigned char terminalAction[] = {0x8B,0x86,0x60,1,0,0,0x8B,0x10,0x8B,0x48,4,0x0B,0xD1};
    __try
    {
        return !std::memcmp(base+0xB1990,terminalGates,sizeof terminalGates) &&
               !std::memcmp(base+0xB1A6D,terminalAction,sizeof terminalAction);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// FLYNOBJS #161 shares its action across states. Retail
// focus_object::OnAdvanceLogic, 004B12E6: compare [ebx+164h] with 1.
// The positive branch selects +80h into +160h. Negative uses +F0h.
bool SaucerStateLayout(const unsigned char* base)
{
    constexpr unsigned char positiveState[]={
        0x8b,0x83,0x64,0x01,0,0,0x83,0xf8,0x01,0x89,0xb3,0x78,0x01,0,0,0x75,0x0e,
        0x8d,0x83,0x80,0,0,0,0x89,0x83,0x60,0x01,0,0};
    __try { return !std::memcmp(base+0xB12E6,positiveState,sizeof positiveState); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool ReadFocusState(uintptr_t object, unsigned long long expected, comms::Terminal& t,
                    unsigned long long* currentAction=nullptr)
{
    __try
    {
        const auto* obj=reinterpret_cast<const unsigned char*>(object);
        if (!*reinterpret_cast<const int*>(obj+0x168)) return false;
        const auto* state=*reinterpret_cast<const unsigned char* const*>(obj+0x160);
        unsigned long long action=0;
        if (!state) return false;
        std::memcpy(&action,state,sizeof action);
        if ((action==mission::ufoFire.action || action==mission::hangarCall.action ||
             action==mission::lunarLaunch.action) &&
            (!g_saucerStateVerified || *reinterpret_cast<const int*>(obj+0x164)!=1)) return false;
        if (currentAction) *currentAction=action;
        else if (action!=expected) return false;
        t.close=*reinterpret_cast<const int*>(obj+0x188)!=0;
        t.standing=*reinterpret_cast<const int*>(obj+0x18C)!=0;
        t.visible=*reinterpret_cast<const int*>(obj+0x17C)!=0;
        t.object=object;
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool ReadSpatialControl(const mission::Item& stop, comms::Terminal& live)
{
    gamestate::LoreBox box{};
    if (!gamestate::GetScanObjectBounds(stop.guid,box)) return false;
    for (int k=0;k<3;++k) live.centre[k]=.5f*(box.min[k]+box.max[k]);
    return mission::MatchesCentre(stop,live.centre) &&
           ReadFocusState(box.object,stop.action,live);
}

// Observe the level's handoff between stops. Never force the tracker or
// queue another Use if the player leaves the platform or a trip stalls.
const mission::Item* g_liftDestination=nullptr;
ULONGLONG g_liftCheckAt=0, g_liftDeadline=0;
ULONGLONG g_gravityCheckAt=0, g_gravityDeadline=0;

// ILLUMIN #854 waits on the engine and room animations, then destroys
// the two blocking walls (#891/#892) and itself. Observe that transition
// only while the same room is loaded. Never move geometry or retry X.
void CheckGravityRoom(ULONGLONG now)
{
    if (!g_gravityCheckAt || now<g_gravityCheckAt) return;
    gamestate::LoreBox box{};
    if (!gamestate::GetScanObjectBounds(mission::gravityRoom,box))
        VR_LOG_WARN("Anti-gravity: the animated room is no longer available. Stopped checking.");
    else if (!gamestate::GetScanObjectBounds(mission::gravitySequence,box) &&
             !gamestate::GetScanObjectBounds(mission::gravityWalls[0],box) &&
             !gamestate::GetScanObjectBounds(mission::gravityWalls[1],box))
        VR_LOG_INFO("Anti-gravity: the platform sequence finished and both barriers are gone.");
    else if (now>=g_gravityDeadline)
        VR_LOG_WARN("Anti-gravity: the game has not cleared the platform sequence after 15 seconds.");
    else {
        g_gravityCheckAt=now+250;
        return;
    }
    g_gravityCheckAt=0;
}

void CheckLiftArrival(ULONGLONG now)
{
    if (!g_liftDestination || now<g_liftCheckAt) return;
    comms::Terminal live{};
    if (ReadSpatialControl(*g_liftDestination,live))
        VR_LOG_INFO("Lift: the game enabled the %s control on arrival.",g_liftDestination->title);
    else if (now>=g_liftDeadline)
        VR_LOG_WARN("Lift: the game did not confirm arrival at %s within 9 seconds.",g_liftDestination->title);
    else {
        g_liftCheckAt=now+250;
        return;
    }
    g_liftDestination=nullptr;
}

bool ReadTerminal(comms::Terminal& t)
{
    if (!g_terminalVerified || !gamestate::PlayerHasControl()) return false;
    float eye[3], rows[3][3];
    if (!stereo::GetHeadWorld(eye,rows)) return false;
    for (int i=0;i<3;++i)
        if (std::fabs(eye[i]-comms::station[i])>800.f) return false;
    gamestate::LoreBox box{};
    return gamestate::GetScanObjectBounds(comms::terminalId,box) &&
           t.Locate(eye,rows[2],box.min,box.max) &&
           ReadFocusState(box.object,comms::actionId,t);
}

mission::Target MissionTarget()
{
    mission::Target best{};
    float eye[3], rows[3][3], hands[2][3];
    if (!g_terminalVerified || !gamestate::PlayerHasControl() || wheel::IsOpen() ||
        !stereo::GetHeadWorld(eye,rows)) return best;
    for (const auto& item:mission::items)
    {
        if (item.spatialSwitch) continue; // Selected by the player's standing area.
        if (mission::WeaponTerminal(item)) continue; // Ring only: X reaches these as it always has.
        // The comm terminal needs a real scan (user, Dec 18): it has a ring, but X never picks it.
        if (item.guid==comms::terminalId && GetConfig().scannerOnArm) continue;
        if (mission::Distance2(eye,item.position)>(item.viewRange+10.f)*(item.viewRange+10.f)) continue;
        gamestate::LoreBox box{};
        comms::Terminal live{};
        if (!gamestate::GetScanObjectBounds(item.guid,box) ||
            !ReadFocusState(box.object,item.action,live)) continue;
        for (int i=0;i<3;++i) live.centre[i]=.5f*(box.min[i]+box.max[i]);
        if (mission::Distance2(live.centre,item.position)>4.f) continue;
        int count=0;
        float forward[3], up[3];
        for (int h=0;h<2;++h)
            if (stereo::GetHandWorld(h,hands[count],forward,up)) ++count;
        best.Consider(item,live,eye,rows[2],hands,count);
    }
    return best;
}

bool UseBytesMatch(const unsigned char* at)
{
    __try { return std::memcmp(at, kUseLookBytes, sizeof(kUseLookBytes)) == 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

int __cdecl UseHeadLook(const unsigned char* object)
{
    if (GetTickCount64() >= g_useUntil || !gamestate::PlayerHasControl())
        return 0;   // original game check
    if (g_pressedObject)
    {
        // Latch aim only. Recheck the current action and the game's gates
        // at consumption time, even if the player turned after pressing X.
        const auto address=reinterpret_cast<uintptr_t>(object);
        if (address!=g_pressedObject) return 2;
        // The lift and mirror controls have TurnOff=1. Keep TestPress from
        // switching them off before the spatial script sees Use plus focus.
        if (mission::ScriptedPanel(g_pressed.item)) return 2;
        comms::Terminal live{};
        live.aimed=true;
        if (!ReadFocusState(address,g_pressedAction,live) || !live.Ready()) return 2;
        // Consume the latched aim with the first native eligible input poll.
        g_useUntil=0;
        VR_LOG_INFO("Use: native focus check reached for %s.",g_pressed.item ? g_pressed.item->title : "the active console");
        if (g_pressed.item && g_pressed.item->guid==mission::gateControls.guid) {
            float feet[3]; float top=0;
            if (gamestate::PlayerBounds(feet,top))
                VR_LOG_INFO("Use: gate controls pressed standing at (%.0f, %.0f, %.0f).",feet[0],feet[1],feet[2]);
        }
        return 1;
    }
    comms::Terminal terminal{};
    if (ReadTerminal(terminal) && terminal.object==reinterpret_cast<uintptr_t>(object)) {
        if (GetConfig().scannerOnArm) return 2;
        return terminal.aimed ? 1 : 2;
    }
    float eye[3], rows[3][3];
    if (!stereo::GetHeadWorld(eye, rows))
        return 0;
    __try
    {
        const auto* min = reinterpret_cast<const float*>(object + 0x50);
        const auto* max = reinterpret_cast<const float*>(object + 0x60);
        float dot = 0.0f, length2 = 0.0f;
        for (int k = 0; k < 3; ++k)
        {
            if (!(min[k] <= max[k]) || std::fabs(min[k]) > 1e6f || std::fabs(max[k]) > 1e6f)
                return 0;
            const float delta = (min[k] + max[k]) * 0.5f - eye[k];
            dot += delta * rows[2][k];
            length2 += delta * delta;
        }
        constexpr float kCosine = 0.98768834f;   // 9 degrees from headset centre
        if (dot <= 0.0f || dot * dot < length2 * kCosine * kCosine)
            return 2;   // run the game's normal path for looking away
        static bool logged = false;
        if (!logged)
            VR_LOG_INFO("Use: tested the headset's aim without turning the player camera.");
        logged = true;
        return 1;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

__declspec(naked) void Detour_UseLook()
{
    __asm
    {
        pushfd
        pushad
        push esi
        call UseHeadLook
        add esp, 4
        cmp eax, 1
        je head_hit
        cmp eax, 2
        je head_miss
        popad
        popfd
        jmp dword ptr [g_useLookOriginal]
    head_hit:
        popad
        popfd
        jmp dword ptr [g_useLooksAtObject]
    head_miss:
        popad
        popfd
        jmp dword ptr [g_useRequiresLook]
    }
}

// Called from focus_object::OnAdvanceLogic's clearing store with EBX = object.
int __cdecl FocusOverride(uintptr_t object)
{
    if (!object || object!=g_holdFocusObject || GetTickCount64()>=g_holdFocusUntil) return 0;
    if (!g_holdFocusLogged)
        VR_LOG_INFO("Use: the game's focus logic kept focus on %s for its trigger.",
                    g_pressed.item ? g_pressed.item->title : "the pressed focus object");
    g_holdFocusLogged=true;
    return 1;
}

// Replaces 004B196F: mov dword ptr [ebx+174h],0 (10 bytes, then pop/ret).
__declspec(naked) void StoreLookingAt()
{
    __asm
    {
        pushfd
        pushad
        push ebx
        call FocusOverride
        add esp, 4
        mov dword ptr [ebx+174h], eax
        popad
        popfd
        ret
    }
}

// The clearing store and the function epilogue after it.
const unsigned char lookingAtClear[]={0xC7,0x83,0x74,0x01,0x00,0x00,0x00,0x00,0x00,0x00,
                                      0x5F,0x5E,0x5B,0x8B,0xE5,0x5D,0xC2,0x04,0x00};

bool PatchLookingAtClear(unsigned char* base)
{
    unsigned char* at=base+0xB196F;
    __try { if (std::memcmp(at,lookingAtClear,sizeof lookingAtClear)) return false; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    unsigned char patch[10]={0xE8,0,0,0,0,0x90,0x90,0x90,0x90,0x90};
    const auto rel=static_cast<int32_t>(reinterpret_cast<uintptr_t>(&StoreLookingAt)-
                                        (reinterpret_cast<uintptr_t>(at)+5));
    std::memcpy(patch+1,&rel,sizeof rel);
    DWORD old=0;
    if (!VirtualProtect(at,sizeof patch,PAGE_EXECUTE_READWRITE,&old)) return false;
    std::memcpy(at,patch,sizeof patch);
    VirtualProtect(at,sizeof patch,old,&old);
    FlushInstructionCache(GetCurrentProcess(),at,sizeof patch);
    return true;
}

// focus_object::OnAdvanceLogic, 004B1457: mov [ebx+188h],ecx stores "within
// interaction distance". EAX = current state (+58h interact distance), EBX =
// object, EDI = player. The distance was measured from the eyes; low things
// also count when they are within reach along the floor.
bool g_lowReachPatched=false;
int __cdecl CloseOverride(uintptr_t object,uintptr_t player,uintptr_t state,int close)
{
    if (close || !object || !player || !state || !gamestate::PlayerHasControl()) return close;
    __try
    {
        const auto* at=reinterpret_cast<const float*>(object+0x40);
        const auto* feet=reinterpret_cast<const float*>(player+0x40);
        const float limit=*reinterpret_cast<const float*>(state+0x58);
        if (std::fabs(at[1]-feet[1])>200.f) return 0;
        bool reach=low::InReach(at,feet,feet,limit);
        float eye[3], rows[3][3];
        // Leaning or stepping in the room moves the head, not the game's body.
        if (!reach && stereo::GetHeadWorld(eye,rows)) reach=low::InReach(at,feet,eye,limit);
        if (!reach) return 0;
        unsigned long long guid=0;
        std::memcpy(&guid,reinterpret_cast<const void*>(object+8),sizeof guid);
        return !mission::OwnRules(guid);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return close; }
}

__declspec(naked) void StoreClose()
{
    __asm
    {
        pushfd
        pushad
        push ecx
        push eax
        push edi
        push ebx
        call CloseOverride
        add esp, 16
        mov dword ptr [ebx+188h], eax
        popad
        popfd
        ret
    }
}

const unsigned char closeStore[]={0x3B,0xD6,0x89,0x8B,0x88,0x01,0x00,0x00,0x89,0xB3,0x8C,0x01,0x00,0x00};

bool PatchCloseStore(unsigned char* base)
{
    unsigned char* at=base+0xB1455;
    __try { if (std::memcmp(at,closeStore,sizeof closeStore)) return false; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    at+=2; // keep cmp edx,esi: its flags are used after the store
    unsigned char patch[6]={0xE8,0,0,0,0,0x90};
    const auto rel=static_cast<int32_t>(reinterpret_cast<uintptr_t>(&StoreClose)-
                                        (reinterpret_cast<uintptr_t>(at)+5));
    std::memcpy(patch+1,&rel,sizeof rel);
    DWORD old=0;
    if (!VirtualProtect(at,sizeof patch,PAGE_EXECUTE_READWRITE,&old)) return false;
    std::memcpy(at,patch,sizeof patch);
    VirtualProtect(at,sizeof patch,old,&old);
    FlushInstructionCache(GetCurrentProcess(),at,sizeof patch);
    return true;
}

// d3deng_draw.cpp: drawvertex2d = XYZRHW, colour, UV (28 bytes); sprites are
// indexed quads (4 vertices, 2 triangles each).
constexpr DWORD kFvf2D    = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;
constexpr UINT  kStride2D = 28;

struct RingVertex
{
    float x, y, z, rhw;
    DWORD color;
    float u, v;
};
constexpr DWORD kRingFvf = D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1;

// The game's own bracket art (user request 2026-12-08: use the game's assets):
// Bracket.xbmp, the corner the game's focus objects draw in their "brackets" mode
// (FocusObject.cpp:474, focus_object::m_Bracket). Read from the game's PRELOAD
// archive (PRELOAD.DFS table, PRELOAD.000 data; io_dfs.hpp) as an xbitmap file
// (x_bitmap_io.cpp: 32-byte header, then pixels): 64x64, FMT_32_ARGB_8888, which is
// D3DFMT_A8R8G8B8 byte for byte. A white curved top-left corner, tinted when drawn.
IDirect3DTexture9* g_bracketTex = nullptr;
bool               g_bracketTried = false;

bool ReadFocusXbmp(const char* asset,std::vector<BYTE>& pixels, int& width, int& height,
                   std::wstring dir={})
{
    if (dir.empty()) {
        wchar_t exe[MAX_PATH];
        const DWORD len = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (len == 0 || len >= MAX_PATH)
            return false;
        dir.assign(exe,len);
        dir.resize(dir.find_last_of(L"\\/") + 1);
    }

    // The standard rifle edge lives in campaign RESOURCE banks. Use
    // ILLUMIN's copy even when the save opens before the first SMP draw.
    const bool smpEdge=std::strcmp(asset,"HUD_RETICLE_000.XBMP")==0;
    const auto bank=dir+(smpEdge ? L"LEVELS\\CAMPAIGN\\ILLUMIN\\RESOURCE" : L"PRELOAD");
    std::vector<BYTE> dfs;
    {
        FILE* file = nullptr;
        if (_wfopen_s(&file, (bank + L".DFS").c_str(), L"rb") != 0 || !file)
            return false;
        BYTE chunk[4096];
        size_t got;
        while ((got = std::fread(chunk, 1, sizeof(chunk), file)) > 0 && dfs.size() < (1u << 20))
            dfs.insert(dfs.end(), chunk, chunk + got);
        std::fclose(file);
    }
    auto u32 = [&](size_t at) -> uint32_t {
        uint32_t v = 0;
        if (at + 4 <= dfs.size())
            std::memcpy(&v, &dfs[at], 4);
        return v;
    };
    auto str = [&](size_t at) -> std::string {
        std::string s;
        while (at < dfs.size() && dfs[at] && s.size() < 260)
            s += static_cast<char>(dfs[at++]);
        return s;
    };
    // dfs_header: Magic 'XDFS', Version 3, ..., nFiles +20, nSubFiles +24, files +36, strings +44.
    if (dfs.size() < 48 || u32(0) != 0x58444653u || u32(4) != 3 || u32(24) != 1)
        return false;
    const uint32_t files = u32(36), strings = u32(44), count = u32(20);
    uint32_t offset = 0, length = 0;
    for (uint32_t i = 0; i < count && i < 4096; ++i)
    {
        const size_t e = files + 24u * i;   // dfs_file: name1, name2, path, ext, data, length
        if (e + 24 > dfs.size())
            return false;
        std::string name = str(strings + u32(e)) + str(strings + u32(e + 4)) + str(strings + u32(e + 12));
        for (char& c : name)
            c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (name == asset)
        {
            offset = u32(e + 16);
            length = u32(e + 20);
            break;
        }
    }
    if (length < 32 || length > (1u << 20))
        return false;
    std::vector<BYTE> file(length);
    {
        FILE* data = nullptr;
        if (_wfopen_s(&data, (bank + L".000").c_str(), L"rb") != 0 || !data)
            return false;
        const bool ok = _fseeki64(data, offset, SEEK_SET) == 0 && std::fread(file.data(), 1, length, data) == length;
        std::fclose(data);
        if (!ok)
            return false;
    }
    // io_buffer: DataSize, ClutSize, Width, Height, PW, Flags, NMips, Format.
    int32_t h[8];
    std::memcpy(h, file.data(), sizeof(h));
    width  = h[2];
    height = h[3];
    if (smpEdge && (width!=16 || height!=32)) return false;
    if (h[1] != 0 || h[7] != 3 || width < 4 || height < 4 || width > 512 || height > 512 || h[4] != width ||
        h[0] < width * height * 4 || static_cast<size_t>(32) + static_cast<size_t>(width) * height * 4 > file.size())
        return false;
    pixels.assign(file.begin() + 32, file.begin() + 32 + static_cast<size_t>(width) * height * 4);
    return true;
}

IDirect3DTexture9* LoadFocusTexture(IDirect3DDevice9* device,const char* asset)
{
    std::vector<BYTE> pixels;
    int w = 0, h = 0;
    if (!ReadFocusXbmp(asset,pixels, w, h))
    {
        VR_LOG_WARN("HUD: could not read %s from the game archive.",asset);
        return nullptr;
    }
    IDirect3DTexture9* tex = nullptr;
    if (FAILED(device->CreateTexture(static_cast<UINT>(w), static_cast<UINT>(h), 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED,
                                     &tex, nullptr)) || !tex)
        return nullptr;
    D3DLOCKED_RECT locked;
    if (FAILED(tex->LockRect(0, &locked, nullptr, 0)))
    {
        tex->Release();
        return nullptr;
    }
    for (int y = 0; y < h; ++y)
        std::memcpy(static_cast<BYTE*>(locked.pBits) + static_cast<size_t>(y) * locked.Pitch, &pixels[static_cast<size_t>(y) * w * 4],
                    static_cast<size_t>(w) * 4);
    tex->UnlockRect(0);
    return tex;
}

IDirect3DTexture9* BracketTexture(IDirect3DDevice9* device)
{
    if (!g_bracketTried) {
        g_bracketTried=true;
        g_bracketTex=LoadFocusTexture(device,"BRACKET.XBMP");
    }
    return g_bracketTex;
}

// Recent circle centres: a quad that isn't rotated this frame (its angle passes
// a multiple of 90 degrees) is still a circle if it sits on one.
struct Recent
{
    float x, y;
    unsigned frame;
};
Recent g_recent[8] = {};
int    g_recentNext = 0;

IDirect3DStateBlock9* g_state = nullptr;
bool g_loggedLockFail=false;
unsigned long g_nativeHidden=0;
unsigned long g_panelCircles=0;
constexpr size_t kMissionItems=sizeof(mission::items)/sizeof(mission::items[0]);
IDirect3DTexture9* g_rings[3]{};

bool NearRecent(float x, float y, unsigned frame)
{
    for (const Recent& r : g_recent)
        if (r.frame != 0 && frame - r.frame <= 4 && std::fabs(r.x - x) < 4.0f && std::fabs(r.y - y) < 4.0f)
            return true;
    return false;
}

bool BeginOverlay(IDirect3DDevice9* device, const D3DSURFACE_DESC& desc,IDirect3DTexture9* bracket)
{
    if (!g_state && FAILED(device->CreateStateBlock(D3DSBT_ALL, &g_state)))
        return false;
    g_state->Capture();
    D3DVIEWPORT9 viewport = { 0, 0, desc.Width, desc.Height, 0.0f, 1.0f };
    device->SetViewport(&viewport);
    device->SetVertexShader(nullptr);
    device->SetPixelShader(nullptr);
    device->SetFVF(kRingFvf);
    device->SetTexture(0, bracket);
    device->SetRenderState(D3DRS_ZENABLE, D3DZB_FALSE);
    device->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    device->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_LIGHTING, FALSE);
    device->SetRenderState(D3DRS_FOGENABLE, FALSE);
    device->SetRenderState(D3DRS_STENCILENABLE, FALSE);
    device->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
    device->SetRenderState(D3DRS_COLORWRITEENABLE, 0xFu);
    device->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
    // The game's art tinted by the vertex colour (as its draw_SpriteUV does), or plain colour.
    device->SetTextureStageState(0, D3DTSS_COLOROP, bracket ? D3DTOP_MODULATE : D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_COLORARG1, bracket ? D3DTA_TEXTURE : D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ALPHAOP, bracket ? D3DTOP_MODULATE : D3DTOP_SELECTARG1);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG1, bracket ? D3DTA_TEXTURE : D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    device->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    device->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    device->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    device->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    device->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    if (FAILED(device->BeginScene()))
    {
        g_state->Apply();
        return false;
    }
    return true;
}

// LASTSTND's focus object can be usable even when no 2D sprite was
// submitted. Project its centre separately for each eye and use the
// original three transparent layers, with the same pulse for both eyes.
bool PanelQuad(RingVertex out[4],const float centre[3],const D3DMATRIX& view,
               const D3DMATRIX& proj,float w,float h,float angle,DWORD tint,float scale=1.f,bool round=false)
{
    float eye[4]{},clip[4]{};
    for (int i=0;i<4;++i) {
        eye[i]=view.m[3][i];
        for (int k=0;k<3;++k) eye[i]+=centre[k]*view.m[k][i];
    }
    for (int i=0;i<4;++i)
        for (int k=0;k<4;++k) clip[i]+=eye[k]*proj.m[k][i];
    if (!(clip[3]>1.f)) return false;
    const float x=.5f*w*(1.f+clip[0]/clip[3]),y=.5f*h*(1.f-clip[1]/clip[3]);
    const float r=scale*std::clamp(10.f*h*std::fabs(proj._22)/clip[3],.017f*h,.049f*h);
    if (x<-r || x>w+r || y<-r || y>h+r) return false;
    // A circle in the eye's view spans w*|_11| and h*|_22| pixels per unit in
    // x and y. When the eye image's pixels are not square to its field of
    // view, a pixel-square quad shows as an oval: stretch x to compensate.
    // Rotate first, then stretch, so the ring stays round as it spins.
    const float kx=round && std::fabs(proj._22)>1e-6f ? (w*std::fabs(proj._11))/(h*std::fabs(proj._22)) : 1.f;
    const float c=std::cos(angle)*r,s=std::sin(angle)*r;
    for (int i=0;i<4;++i) {
        const float u=float(i&1), v=float(i>>1), a=2*u-1,b=2*v-1;
        out[i]={x+(a*c-b*s)*kx,y+a*s+b*c,0,1,tint,u,v};
    }
    return true;
}

void DrawPanelCircle(IDirect3DDevice9* device,const D3DSURFACE_DESC& desc,
                     const D3DMATRIX& view,const D3DMATRIX& proj,const float centre[3],float scale=1.f,
                     DWORD colour=0,bool round=false)
{
    static const char* const art[]={"HUD_CAMPAIGN_LORERETICLE_1.XBMP",
        "HUD_CAMPAIGN_LORERETICLE_2.XBMP","HUD_CAMPAIGN_LORERETICLE_3.XBMP"};
    static constexpr float speed[]={1.2566371f,-1.8849556f,.6283185f};
    const float phase=float(GetTickCount64()%10000)/1000.f;
    const DWORD level=DWORD(184.f+56.f*std::cos(phase*6.2831853f));
    // Pulse the item's colour, defaulting to yellow.
    const DWORD tint=colour ? 0xC8000000u|((((colour>>16)&255u)*level/255u)<<16)|
                                 ((((colour>>8)&255u)*level/255u)<<8)|((colour&255u)*level/255u)
                            : 0xC8000000u|(level<<16)|(level<<8);
    static bool loggedRound=false;   // every ring is round since v0.9.89
    if (round && !loggedRound && std::fabs(proj._22)>1e-6f) {
        loggedRound=true;
        VR_LOG_INFO("Focus: round rings: eye image %ux%u, projection x %.3f y %.3f, x stretch %.3f.",
                    desc.Width,desc.Height,std::fabs(proj._11),std::fabs(proj._22),
                    (float(desc.Width)*std::fabs(proj._11))/(float(desc.Height)*std::fabs(proj._22)));
    }
    RingVertex quad[3][4];
    for (int i=0;i<3;++i) {
        if (!PanelQuad(quad[i],centre,view,proj,float(desc.Width),float(desc.Height),phase*speed[i],tint,scale,round)) return;
        if (!g_rings[i]) g_rings[i]=LoadFocusTexture(device,art[i]);
        if (!g_rings[i]) return;
    }
    if (!BeginOverlay(device,desc,g_rings[0])) return;
    bool drawn=true;
    for (int i=0;i<3;++i) {
        device->SetTexture(0,g_rings[i]);
        if (FAILED(device->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP,2,quad[i],sizeof(RingVertex)))) drawn=false;
    }
    device->EndScene();
    g_state->Apply();
    if (drawn && ++g_panelCircles==1) VR_LOG_INFO("Focus: drew an animated mission circle in stereo.");
}

// Each live circle item within its view range, in the level and active now.
int LiveCircles(const mission::Item* out[], float centres[][3], int max)
{
    float eye[3], rows[3][3];
    if (!g_terminalVerified || !gamestate::PlayerHasControl() || wheel::IsOpen() ||
        !stereo::GetHeadWorld(eye,rows)) return 0;
    int n=0;
    for (size_t i=0;i<kMissionItems && n<max;++i) {
        const auto& item=mission::items[i];
        if (!item.circle && !item.ringColor) continue;
        if (!item.moving && mission::Distance2(eye,item.position)>item.viewRange*item.viewRange) continue;
        gamestate::LoreBox box{};
        comms::Terminal live{};
        unsigned long long current=0;
        if (!gamestate::GetScanObjectBounds(item.guid,box) || !ReadFocusState(box.object,0,live,&current) ||
            (current!=item.action && !(mission::AlwaysRing(item) && current==0))) continue;
        // The original lift only marks itself visible inside four metres.
        // Let its stereo rings guide the approach on the upper deck. The
        // interaction itself still uses the game's normal positive state.
        if (item.guid==mission::saucerLift.guid) {
            if (eye[1]<1300.f) continue;
        } else if ((mission::HangarPanel(item) || mission::LunarPanel(item) || item.guid==mission::ladderControl.guid ||
                    item.guid==mission::researchDesk.guid || item.guid==mission::gateControls.guid ||
                    item.guid==mission::dynamiteCase.guid || item.guid==mission::dynamiteWall.guid ||
                    item.guid==mission::turretOne.guid || item.guid==mission::turretTwo.guid || mission::AlienBasePanel(item)) && !live.visible) continue;
        // Both states of these have no action, so read the state itself:
        // Positive (1) is usable, Negative is the weapon busy firing.
        if (mission::WeaponTerminal(item) &&
            (!live.visible || !g_saucerStateVerified || *reinterpret_cast<const int*>(box.object+0x164)!=1)) continue;
        if (item.guid==mission::exitBridge.guid) {
            // EXIT #538 stays live after the bridge is out; #537 is gone by then.
            gamestate::LoreBox preps{};
            if (!gamestate::GetScanObjectBounds(mission::exitCorePreps,preps)) continue;
        }
        if (item.spatialSwitch) {
            // #80 and #854 destroy themselves when their sequences finish.
            gamestate::LoreBox trigger{};
            if (!live.visible || !gamestate::GetScanObjectBounds(item.action,trigger)) continue;
        }
        float centre[3];
        for (int k=0;k<3;++k) centre[k]=.5f*(box.min[k]+box.max[k]);
        if (!mission::MatchesCentre(item,centre) || mission::Distance2(eye,centre)>item.viewRange*item.viewRange) continue;
        // #212 is centred 75 cm toward -X from the screen. Float the
        // ring 8 cm toward that side without moving the actual hit test.
        if (item.guid==mission::ladderControl.guid) centre[0]-=8.f;
        centre[1]+=item.ringLift;
        for (int k=0;k<3;++k) centre[k]+=item.ringOffset[k];
        static bool logged[kMissionItems]{};
        if (!logged[i]) VR_LOG_INFO("Focus: %s is live. Drawing its %s circle.",item.title,
                                    item.card && item.ringColor ? "card-coloured" : item.ringColor ? "blue" : "yellow");
        logged[i]=true;
        out[n]=&item;
        std::memcpy(centres[n++],centre,sizeof centre);
    }
    return n;
}

// Interaction points marked by the game's hidden circles, noted once per
// session in vr_mod.log and appended to vr_focus_points.txt beside it.
struct FocusPoint { uintptr_t object; long x, y, z; };
FocusPoint g_points[512];
int g_pointCount=0;

void RecordFocusPoint(const float centre[3], uintptr_t object, DWORD colour, const char* title)
{
    const long x=std::lround(centre[0]), y=std::lround(centre[1]), z=std::lround(centre[2]);
    for (int i=0;i<g_pointCount;++i)
        if (g_points[i].object==object && std::labs(g_points[i].x-x)<50 &&
            std::labs(g_points[i].y-y)<50 && std::labs(g_points[i].z-z)<50) return;
    if (g_pointCount>=int(sizeof g_points/sizeof g_points[0])) return;
    g_points[g_pointCount++]={object,x,y,z};
    const unsigned r=(colour>>16)&255u, g=(colour>>8)&255u, b=colour&255u;
    const char* hue=(b>r+40 && b+20>g) ? "blue" : (r>b+40 && g>b+40) ? "yellow" :
                    (r>g+40 && r>b+40) ? "red" : (g>r+40 && g>b+40) ? "green" : "white";
    VR_LOG_INFO("Focus point: hid the game's %s circle at %ld, %ld, %ld (%s).",hue,x,y,z,
                title ? title : "no mod marker");
    const std::wstring path=ModuleDirectory()+L"\\vr_focus_points.txt";
    FILE* file=nullptr;
    if (!_wfopen_s(&file,path.c_str(),L"a") && file) {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        std::fprintf(file,"%04u-%02u-%02u %02u:%02u  %7ld %7ld %7ld  %-6s  %s\n",now.wYear,now.wMonth,now.wDay,
                     now.wHour,now.wMinute,x,y,z,hue,title ? title : "-");
        const bool failed=std::ferror(file)!=0;
        if (!std::fclose(file) && !failed) return;
    }
    static bool warned=false;
    if (!warned) VR_LOG_WARN("Focus point: could not save vr_focus_points.txt. Positions are still in vr_mod.log.");
    warned=true;
}

// Retail OnAdvanceLogic averages the bounds (+50h/+60h) at 004B1854,
// calls PointToScreen at 004B189A, then stores the same X,Y for both
// rotating sprites at +1A0h and +1E0h. The HUD uses these saved pixels,
// which can differ from a new projection with the render camera.
bool g_circleVerified=false;
bool CircleLayout(const unsigned char* base)
{
    constexpr unsigned char circleStores[]={
        0xE8,0xB1,0x61,0x18,0,0x8B,0x44,0x24,0x20,0x8B,0x4C,0x24,0x24,
        0xF3,0x0F,0x10,0x05,0xB4,0x8A,0x73,0,0x8B,0x74,0x24,0x2C,
        0x8D,0xBB,0xA0,1,0,0,0x89,7,0x89,0x4F,4,0xF3,0x0F,0x11,0x44,0x24,0x28,
        0x8B,0x54,0x24,0x28,0xF3,0x0F,0x10,5,0x7C,0xEB,0x77,0,0x89,0x57,8,0x89,0x77,0x0C,
        0x8D,0xBB,0xE0,1,0,0,0x89,7,0x89,0x4F,4};
    __try { return !std::memcmp(base+0xB189A,circleStores,sizeof circleStores); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool MatchesCircle(uintptr_t object, float cx, float cy)
{
    __try {
        const auto* obj=reinterpret_cast<const unsigned char*>(object);
        if (!*reinterpret_cast<const int*>(obj+0x168)) return false; // TerminalLayout checks active
        float inner[2], outer[2];
        std::memcpy(inner,obj+0x1A0,sizeof inner);
        std::memcpy(outer,obj+0x1E0,sizeof outer);
        return (inner[0]!=0 || inner[1]!=0) && inner[0]==outer[0] && inner[1]==outer[1] &&
               std::fabs(inner[0]-cx)<=0.5f && std::fabs(inner[1]-cy)<=0.5f;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void NoteNativeCircle(float cx, float cy, DWORD colour)
{
    if (!g_circleVerified) return;
    static gamestate::LoreBox boxes[192];
    static unsigned focusFrame=~0u;
    static int count=0;
    const unsigned frame=stereo::FrameNumber();
    if (focusFrame!=frame) {
        count=gamestate::GetFocusObjects(boxes,192);
        focusFrame=frame;
    }
    float at[3]{};
    uintptr_t object=0;
    for (int i=0;i<count;++i) {
        if (!MatchesCircle(boxes[i].object,cx,cy)) continue;
        if (object) {
            static bool logged=false;
            if (!logged) VR_LOG_INFO("Focus point: two objects share a circle. Waiting for a clear match.");
            logged=true;
            return;
        }
        object=boxes[i].object;
        for (int k=0;k<3;++k) at[k]=.5f*(boxes[i].min[k]+boxes[i].max[k]);
    }
    if (!object) {
        static bool logged=false;
        if (!logged) VR_LOG_INFO("Focus point: no match for a sprite at %.1f, %.1f among %d focus objects.",cx,cy,count);
        logged=true;
        return;
    }
    const char* title=nullptr;
    for (const auto& item:mission::items)
        if (mission::Distance2(at,item.position)<4.f) title=item.title;
    RecordFocusPoint(at,object,colour,title);
}

// A filled rectangle as two triangles.
int Rect(RingVertex* out, float x0, float y0, float x1, float y1, DWORD color)
{
    const RingVertex a{ x0, y0, 0.0f, 1.0f, color }, b{ x1, y0, 0.0f, 1.0f, color }, c{ x0, y1, 0.0f, 1.0f, color },
                     d{ x1, y1, 0.0f, 1.0f, color };
    out[0] = a; out[1] = b; out[2] = c;
    out[3] = c; out[4] = b; out[5] = d;
    return 6;
}

constexpr int kReticleVertices=2*4*2*6;

// One corner sprite of the game's Bracket.xbmp: the art is the top-left corner; the
// other three are it mirrored (sx, sy = -1 / +1: left / right, top / bottom).
int Corner(RingVertex* out, float x, float y, float size, float sx, float sy, DWORD color)
{
    // The quad's outer corner on (x, y), reaching size pixels inward.
    const float x0 = x, x1 = x - sx * size, y0 = y, y1 = y - sy * size;
    const float u0 = 0.0f, u1 = 1.0f, v0 = 0.0f, v1 = 1.0f;
    const RingVertex a{ x0, y0, 0.0f, 1.0f, color, u0, v0 }, b{ x1, y0, 0.0f, 1.0f, color, u1, v0 },
                     c{ x0, y1, 0.0f, 1.0f, color, u0, v1 }, d{ x1, y1, 0.0f, 1.0f, color, u1, v1 };
    out[0] = a; out[1] = b; out[2] = c;
    out[3] = c; out[4] = b; out[5] = d;
    return 6;
}

// The game's lore brackets around a box on the screen (lore_object::OnRenderTransparent):
// Bracket.xbmp in the four corners of the rectangle, a dark copy behind each.
int RectBrackets(RingVertex* out, float x0, float y0, float x1, float y1, float size, DWORD color)
{
    const float cx = 0.5f * (x0 + x1), cy = 0.5f * (y0 + y1), rx = 0.5f * (x1 - x0), ry = 0.5f * (y1 - y0);
    int n = 0;
    const float w = (std::max)(1.5f, 0.09f * size);
    for (int pass = 0; pass < 2; ++pass)
        for (int k = 0; k < 4; ++k)
        {
            const float sx = (k & 1) ? 1.0f : -1.0f, sy = (k & 2) ? 1.0f : -1.0f;
            const DWORD c = pass == 0 ? 0xA0000000u : color;
            if (g_bracketTex)
            {
                const float o = pass == 0 ? (std::max)(1.5f, 0.06f * size) : 0.0f;
                n += Corner(out + n, cx + sx * (rx + o), cy + sy * (ry + o), size + 2.0f * o, sx, sy, c);
            }
            else
            {
                const float o = pass == 0 ? 0.8f * w : 0.0f, x = cx + sx * rx, y = cy + sy * ry, len = 0.7f * size;
                const float hx0 = (std::min)(x, x - sx * len), hx1 = (std::max)(x, x - sx * len);
                const float vy0 = (std::min)(y, y - sy * len), vy1 = (std::max)(y, y - sy * len);
                n += Rect(out + n, hx0 - o, y - w * 0.5f - o, hx1 + o, y + w * 0.5f + o, c);
                n += Rect(out + n, x - w * 0.5f - o, vy0 - o, x + w * 0.5f + o, vy1 + o, c);
            }
        }
    return n;
}

bool ProjectLoreBox(const gamestate::LoreBox& box, const D3DMATRIX& view, const D3DMATRIX& proj,
                    float width, float height, float& x0, float& y0, float& x1, float& y1)
{
    constexpr float nearDepth = 5.f;
    float corners[8][4];
    for (int i = 0; i < 8; ++i)
    {
        const float x = i & 1 ? box.max[0] : box.min[0];
        const float y = i & 2 ? box.max[1] : box.min[1];
        const float z = i & 4 ? box.max[2] : box.min[2];
        float eye[4];
        for (int j = 0; j < 4; ++j)
            eye[j] = x*view.m[0][j]+y*view.m[1][j]+z*view.m[2][j]+view.m[3][j];
        for (int j = 0; j < 4; ++j)
            corners[i][j] = eye[0]*proj.m[0][j]+eye[1]*proj.m[1][j]+eye[2]*proj.m[2][j]+eye[3]*proj.m[3][j];
    }
    x0 = y0 = 1e9f;
    x1 = y1 = -1e9f;
    const auto include = [&](float x, float y, float w)
    {
        const float sx = (x/w*.5f+.5f)*width, sy = (.5f-y/w*.5f)*height;
        x0 = (std::min)(x0,sx); x1 = (std::max)(x1,sx);
        y0 = (std::min)(y0,sy); y1 = (std::max)(y1,sy);
    };
    for (int i = 0; i < 8; ++i)
    {
        const auto& a = corners[i];
        if (a[3] >= nearDepth)
            include(a[0],a[1],a[3]);
        // A box you lean into can have corners behind an eye. Clip its edges
        // to the near plane instead of dropping the entire bracket.
        for (int bit : {1,2,4})
        {
            if (i & bit)
                continue;
            const auto& b = corners[i|bit];
            if ((a[3] >= nearDepth) == (b[3] >= nearDepth))
                continue;
            const float t = (nearDepth-a[3])/(b[3]-a[3]);
            include(a[0]+t*(b[0]-a[0]), a[1]+t*(b[1]-a[1]), nearDepth);
        }
    }
    return x0 <= x1 && y0 <= y1 && x1 >= 0.f && y1 >= 0.f && x0 <= width && y0 <= height;
}

int NearbyLoreBrackets(RingVertex* out, const gamestate::LoreBox& box, const D3DMATRIX& view, const D3DMATRIX& proj,
                       const float head[3], const float axes[3][3], float width, float height, DWORD color)
{
    float x0, y0, x1, y1;
    const float pad = .02f*(std::min)(width,height);
    if (ProjectLoreBox(box,view,proj,width,height,x0,y0,x1,y1))
    {
        x0 = std::clamp(x0,pad,width-3.f*pad);
        y0 = std::clamp(y0,pad,height-3.f*pad);
        x1 = std::clamp(x1,x0+2.f*pad,width-pad);
        y1 = std::clamp(y1,y0+2.f*pad,height-pad);
        const float span = (std::min)(x1-x0,y1-y0);
        const float size = std::clamp(.22f*span,.012f*height,.05f*height);
        return RectBrackets(out,x0,y0,x1,y1,size,color);
    }

    // Anchor the edge cue to the head rather than either eye so both eyes
    // place it on the same edge, even with a target directly behind you.
    float x = 0.f, y = 0.f;
    for (int axis = 0; axis < 3; ++axis)
    {
        const float delta = .5f*(box.min[axis]+box.max[axis])-head[axis];
        x += delta*axes[0][axis];
        y += delta*axes[1][axis];
    }
    x *= proj.m[0][0]*width;
    y *= -proj.m[1][1]*height;
    if (std::fabs(x)+std::fabs(y) < 1.f)
        x = 1.f;
    const float halfWidth = .5f*width-2.f*pad, halfHeight = .5f*height-2.f*pad;
    const float scale = 1.f/(std::max)(std::fabs(x)/halfWidth,std::fabs(y)/halfHeight);
    const float cx = .5f*width+x*scale, cy = .5f*height+y*scale;
    return RectBrackets(out,cx-pad,cy-pad,cx+pad,cy+pad,.55f*pad,color);
}

// The brackets grow a little as you get closer (to 1.35x at 1 m, from 1x at 5 m and beyond).
// Scannable objects (lore_object::OnRenderTransparent, VIEW_BRACKETS): four
// corner brackets around the object's box on the screen, red / yellow / green
// (light to dark), alpha at most 200.
bool IsLoreColor(DWORD c)
{
    const int a = static_cast<int>(c >> 24), r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    if (a == 0 || a > 200 || b > 2)
        return false;
    return (std::abs(r - g) <= 3 && r >= 120) ||   // yellow: out of range
           (r <= 2 && g >= 120) ||                 // green: in range, scannable
           (g <= 2 && r >= 170);                   // red: no scanner yet
}

unsigned long g_loreHidden=0, g_loreIcons=0;

bool IsLoreBrackets(IDirect3DDevice9* device, INT baseVertex, UINT minIndex, UINT numVertices, UINT primitiveCount, bool replace)
{
    // 4 corners in one batch (16 vertices), one at a time (4), or 2-3 when a corner is
    // off the screen (the game skips it): all hidden (user test 2026-12-08: only the
    // yellow brackets should show).
    if (numVertices < 4 || numVertices > 16 || numVertices % 4 != 0 || primitiveCount != numVertices / 2)
        return false;
    IDirect3DVertexBuffer9* buffer = nullptr;
    UINT offset = 0, stride = 0;
    if (FAILED(device->GetStreamSource(0, &buffer, &offset, &stride)) || !buffer)
        return false;
    bool lore = false;
    float qx[4] = {}, qy[4] = {};
    DWORD color = 0;
    void* data = nullptr;
    if (stride == kStride2D &&
        SUCCEEDED(buffer->Lock(offset + (static_cast<UINT>(baseVertex) + minIndex) * stride, numVertices * stride, &data,
                               D3DLOCK_READONLY)) &&
        data)
    {
        lore = true;
        color = *reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(data) + 16);
        for (UINT i = 0; i < numVertices && lore; ++i)
        {
            const BYTE* p = static_cast<const BYTE*>(data) + i * stride;
            lore = *reinterpret_cast<const DWORD*>(p + 16) == color;
            qx[i / 4] += 0.25f * reinterpret_cast<const float*>(p)[0];
            qy[i / 4] += 0.25f * reinterpret_cast<const float*>(p)[1];
        }
        lore = lore && IsLoreColor(color);
        buffer->Unlock();
    }
    buffer->Release();
    if (!lore)
        return false;

    const int quads = static_cast<int>(numVertices / 4);
    if (quads > 1 && quads < 4 && std::fabs(qx[1] - qx[0]) + std::fabs(qy[1] - qy[0]) < 10.0f)
        return false;   // sprites on one centre: the use circle, not corners
    if (!replace)
        return true;
    ++g_loreHidden;
    return true;
}

// v0.1.86 (user: remove the purple brackets the game uses, and their text; they
// are flat screen drawings that look strange in stereo). focus_object::OnRender,
// VIEW_BRACKETS (FocusObject.cpp:362): four Bracket.xbmp corners in a purple
// pulse between (255,0,255) and (175,0,175), alpha <= 200, then the label in
// white, bottom-centred on the brackets' top edge (RenderLine, :524). Only the
// draws are dropped: the object still runs, so "look at it to use it" works.
bool IsFocusPurple(DWORD c)
{
    const int a = static_cast<int>(c >> 24), r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    return a > 0 && a <= 200 && g <= 2 && std::abs(r - b) <= 3 && r >= 160;
}

struct QuadBatch { bool ok = false; bool uniform = true; DWORD color = 0; float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
                   float qx[4] = {}, qy[4] = {}; };

QuadBatch ReadBatch(IDirect3DDevice9* device, INT baseVertex, UINT minIndex, UINT numVertices, bool allColors)
{
    QuadBatch q;
    IDirect3DVertexBuffer9* buffer = nullptr;
    UINT offset = 0, stride = 0;
    if (FAILED(device->GetStreamSource(0, &buffer, &offset, &stride)) || !buffer) return q;
    void* data = nullptr;
    if (stride == kStride2D &&
        SUCCEEDED(buffer->Lock(offset + (static_cast<UINT>(baseVertex) + minIndex) * stride, numVertices * stride, &data,
                               D3DLOCK_READONLY)) && data)
    {
        q.ok = true;
        q.color = *reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(data) + 16);
        for (UINT i = 0; i < numVertices; ++i)
        {
            const BYTE* p = static_cast<const BYTE*>(data) + i * stride;
            const float x = reinterpret_cast<const float*>(p)[0], y = reinterpret_cast<const float*>(p)[1];
            const DWORD c = *reinterpret_cast<const DWORD*>(p + 16);
            if (allColors) {
                const DWORD rgb = c & 0xFFFFFF;
                q.uniform = q.uniform && (rgb == 0xFFFFFF || rgb == 0);   // the label: white, or its black shadow
            } else
                q.uniform = q.uniform && c == q.color;
            q.x0 = (std::min)(q.x0, x); q.x1 = (std::max)(q.x1, x);
            q.y0 = (std::min)(q.y0, y); q.y1 = (std::max)(q.y1, y);
            if (i < 16) { q.qx[i / 4] += .25f * x; q.qy[i / 4] += .25f * y; }
        }
        buffer->Unlock();
    }
    buffer->Release();
    return q;
}

// The brackets seen this frame (screen box) so their label right after can be dropped.
unsigned g_purpleFrame = ~0u;
float g_purpleX0 = 0, g_purpleY0 = 0, g_purpleX1 = 0, g_purpleY1 = 0;
unsigned long g_purpleHidden = 0, g_purpleLabels = 0;

bool HideFocusBrackets(IDirect3DDevice9* device, INT baseVertex, UINT minIndex, UINT numVertices, UINT primitiveCount)
{
    if (numVertices < 4 || numVertices % 4 != 0 || primitiveCount != numVertices / 2) return false;
    const unsigned frame = stereo::FrameNumber();
    if (numVertices <= 16)
    {
        const QuadBatch q = ReadBatch(device, baseVertex, minIndex, numVertices, false);
        if (q.ok && q.uniform && IsFocusPurple(q.color))
        {
            const int quads = static_cast<int>(numVertices / 4);
            if (quads > 1 && quads < 4 && std::fabs(q.qx[1] - q.qx[0]) + std::fabs(q.qy[1] - q.qy[0]) < 10.0f)
                return false;   // sprites on one centre: not corners
            if (g_purpleFrame != frame) {
                g_purpleFrame = frame;
                g_purpleX0 = q.x0; g_purpleY0 = q.y0; g_purpleX1 = q.x1; g_purpleY1 = q.y1;
            } else {
                g_purpleX0 = (std::min)(g_purpleX0, q.x0); g_purpleY0 = (std::min)(g_purpleY0, q.y0);
                g_purpleX1 = (std::max)(g_purpleX1, q.x1); g_purpleY1 = (std::max)(g_purpleY1, q.y1);
            }
            ++g_purpleHidden;
            static bool logged = false;
            if (!logged) { logged = true; VR_LOG_INFO("Focus: hiding the game's flat purple focus brackets and their labels."); }
            return true;
        }
    }
    // The label: white (or black shadow) text sitting on the brackets' top edge.
    if (g_purpleFrame == frame)
    {
        const QuadBatch q = ReadBatch(device, baseVertex, minIndex, numVertices, true);
        const float w = g_purpleX1 - g_purpleX0;
        if (q.ok && q.uniform && q.y1 <= g_purpleY0 + 24.f && q.y0 >= g_purpleY0 - 90.f &&
            q.x1 >= g_purpleX0 - w - 80.f && q.x0 <= g_purpleX1 + w + 80.f &&
            0.5f * (q.x0 + q.x1) >= g_purpleX0 - 40.f && 0.5f * (q.x0 + q.x1) <= g_purpleX1 + 40.f)
        {
            ++g_purpleLabels;
            return true;
        }
    }
    return false;
}

// BOARDING #847 "Shoot Dynamite FO" (Focus Type=Brackets, blank text) turns
// on once the charge is placed. Its flat 2D corner brackets read as a doubled
// pair in the headset (user, Dec 19: remove them). The charge itself stays
// visible and shootable. #847 has no trigger and blank text, so it only
// draws; keep it inactive (+168h, the flag TestPress and the render check).
constexpr unsigned long long kShootDynamiteFo = 0xEC33C25E4B17D000ull;

void SuppressShootDynamiteBrackets()
{
    gamestate::LoreBox box{};
    if (!gamestate::GetScanObjectBounds(kShootDynamiteFo, box) || !box.object) return;
    bool turnedOff = false;
    __try {
        int* active = reinterpret_cast<int*>(box.object + 0x168);
        if (*active) { *active = 0; turnedOff = true; }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    static bool logged = false;
    if (turnedOff && !logged) {
        logged = true;
        VR_LOG_INFO("Focus: turned off the flat 'shoot the dynamite' brackets (BOARDING #847).");
    }
}

} // namespace

IDirect3DTexture9* LoadGameTexture(IDirect3DDevice9* device, const char* asset)
{
    return device ? LoadFocusTexture(device, asset) : nullptr;
}

bool ReplaceFocusDraw(IDirect3DDevice9* device, INT baseVertex, UINT minIndex, UINT numVertices, UINT primitiveCount)
{
    if (!GetConfig().focusReticle || !stereo::IsActive() || baseVertex < 0)
        return false;
    {
        DWORD fvf = 0;
        IDirect3DBaseTexture9* texture = nullptr;
        if (FAILED(device->GetFVF(&fvf)) || fvf != kFvf2D || FAILED(device->GetTexture(0, &texture)) || !texture)
            return false;
        texture->Release();
        if (HideFocusBrackets(device, baseVertex, minIndex, numVertices, primitiveCount))
            return true;
        const bool replaceLore = gamestate::CanReadLoreObjects();
        if (IsLoreBrackets(device, baseVertex, minIndex, numVertices, primitiveCount, replaceLore))
            return replaceLore;
    }
    if (gamestate::HoldsScanner() == 1) return false; // Preserve the original scanner HUD.
    if (numVertices < 4 || numVertices > 12 || numVertices % 4 != 0 || primitiveCount != numVertices / 2)
        return false;
    DWORD fvf = 0;
    if (FAILED(device->GetFVF(&fvf)) || fvf != kFvf2D)
        return false;
    IDirect3DBaseTexture9* texture = nullptr;
    if (FAILED(device->GetTexture(0, &texture)) || !texture)
        return false;   // the circles are textured sprites
    texture->Release();

    IDirect3DVertexBuffer9* buffer = nullptr;
    UINT offset = 0, stride = 0;
    if (FAILED(device->GetStreamSource(0, &buffer, &offset, &stride)) || !buffer)
        return false;
    bool circle = false;
    float cx = 0.0f, cy = 0.0f;
    RingVertex vertices[12]{};
    void* data = nullptr;
    const unsigned frame = stereo::FrameNumber();
    if (stride == kStride2D &&
        SUCCEEDED(buffer->Lock(offset + (static_cast<UINT>(baseVertex) + minIndex) * stride, numVertices * stride, &data,
                               D3DLOCK_READONLY)) &&
        data)
    {
        // Every quad: a square, all on one centre; at least one turned off the
        // screen axes (the circles spin) or on a circle seen a moment ago.
        std::memcpy(vertices,data,numVertices*sizeof(RingVertex));
        circle = true;
        bool turned = false;
        for (UINT q = 0; q < numVertices / 4 && circle; ++q)
        {
            const BYTE* base = static_cast<const BYTE*>(data) + q * 4 * stride;
            float x[4], y[4];
            for (int k = 0; k < 4; ++k)
            {
                const float* p = reinterpret_cast<const float*>(base + k * stride);
                x[k] = p[0];
                y[k] = p[1];
            }
            const float ex = x[1] - x[0], ey = y[1] - y[0], fx = x[2] - x[1], fy = y[2] - y[1];
            const float l1 = std::sqrt(ex * ex + ey * ey), l2 = std::sqrt(fx * fx + fy * fy);
            if (l1 < 12.0f || l1 > 700.0f || l2 < 0.85f * l1 || l2 > 1.18f * l1 || std::fabs(ex * fx + ey * fy) > 0.1f * l1 * l2)
            {
                circle = false;
                break;
            }
            const float qx = 0.25f * (x[0] + x[1] + x[2] + x[3]), qy = 0.25f * (y[0] + y[1] + y[2] + y[3]);
            if (q == 0)
            {
                cx = qx;
                cy = qy;
            }
            else if (std::fabs(qx - cx) > 3.0f || std::fabs(qy - cy) > 3.0f)
            {
                circle = false;
                break;
            }
            const float angle = std::fabs(std::atan2(ey, ex)) * 57.2958f;
            const float fromAxis = std::fmod(angle, 90.0f);
            turned = turned || (fromAxis > 3.0f && fromAxis < 87.0f);
        }
        circle = circle && (turned || NearRecent(cx, cy, frame));
        buffer->Unlock();
    }
    else if (!g_loggedLockFail && stride == kStride2D)
    {
        g_loggedLockFail = true;
        VR_LOG_WARN("Focus: could not read the game's 2D sprites; its circles stay as they are.");
    }
    if (!circle) { buffer->Release(); return false; }
    g_recent[g_recentNext]={cx,cy,frame};
    g_recentNext=(g_recentNext+1)%8;
    buffer->Release();
    // The game's spinning circles are flat 2D sprites, so they sit at the
    // wrong depth in the headset. Hide every one (v0.9.44, user request);
    // LiveCircles draws the mod's stereo rings on panels, cards and the head.
    // Each hidden circle's world position is noted as an interaction point.
    NoteNativeCircle(cx,cy,vertices[0].color);
    ++g_nativeHidden;
    return true;
}

bool InstallUseHook()
{
    const auto* base = reinterpret_cast<const unsigned char*>(GetModuleHandleW(nullptr));
    if (!base || !UseBytesMatch(base + kUseLookRva))
    {
        VR_LOG_WARN("Use: retail focus check did not match; the game will use its standard view for interactions.");
        return false;
    }
    const auto* entry = base + kUseLookRva;
    g_useRequiresLook = entry + 10;
    g_useLooksAtObject = entry + 27;
    auto* target = const_cast<unsigned char*>(entry);
    MH_STATUS status = MH_CreateHook(target, reinterpret_cast<LPVOID>(&Detour_UseLook), &g_useLookOriginal);
    if (status == MH_OK)
        status = MH_EnableHook(target);
    if (status != MH_OK)
    {
        VR_LOG_WARN("Use: could not hook the focus check: %s", MH_StatusToString(status));
        return false;
    }
    g_terminalVerified=TerminalLayout(base);
    g_saucerStateVerified=g_terminalVerified && SaucerStateLayout(base);
    if (!g_saucerStateVerified)
        VR_LOG_WARN("UFO: could not verify panel state. Leaving the final console to the game.");
    if (!g_terminalVerified) VR_LOG_WARN("Comm Center: unknown terminal layout, retaining normal Use.");
    g_circleVerified=g_terminalVerified && CircleLayout(base);
    if (g_circleVerified) VR_LOG_INFO("Focus points: matching hidden circles to the game's saved sprite positions.");
    else VR_LOG_WARN("Focus points: unknown circle layout. Position logging is off.");
    g_lookingAtPatched=PatchLookingAtClear(const_cast<unsigned char*>(base));
    VR_LOG_INFO("Use: %s", g_lookingAtPatched ?
        "X keeps the game's focus on the pressed object for scripted triggers." :
        "retail focus logic not recognised; scripted focus triggers use the game's reticle.");
    g_lowReachPatched=PatchCloseStore(const_cast<unsigned char*>(base));
    VR_LOG_INFO("Use: %s",g_lowReachPatched ?
        "low items and terminals are reached along the floor, without crouching." :
        "retail reach check not recognised; low items keep the game's reach.");
    VR_LOG_INFO("Use: installed the headset focus check.");
    return true;
}

bool TerminalScan(bool held, bool polled, bool sample, bool sampling, bool& completed)
{
    const auto now=GetTickCount64();
    if (g_commReportDeadline) {
        if (gamestate::CurrentPlayer()!=g_commReportPlayer) {
            g_commReportDeadline=0;
        } else {
            const auto result=gamestate::StartCommReport();
            if (result==gamestate::CommReport::Started) {
                VR_LOG_INFO("Comm Center: started the game's Ramirez report as soon as the scan script finished.");
                g_commReportDeadline=0;
            } else if (result==gamestate::CommReport::Native || now>=g_commReportDeadline) {
                VR_LOG_INFO("Comm Center: the game will handle the report dialogue.");
                g_commReportDeadline=0;
            }
        }
    }
    comms::Terminal t{};
    if (held) ReadTerminal(t);
    gamestate::LoreBox lore{};
    completed=false;
    const bool wasSweeping=g_commHold.Sweeping();
    if (g_commHold.Step(GetTickCount(),held,polled,sample,sampling,t,scanner::GetLockedScanBox(lore))) {
        completed=gamestate::StartCommScan(t.object);
        if (!completed) {
            g_commHold.claimed=false;
            VR_LOG_WARN("Comm Center: the game could not start the scan action. No success feedback was played.");
        } else {
            g_scanFlashUntil=now+1500;
            g_commReportDeadline=now+12000;
            g_commReportPlayer=gamestate::CurrentPlayer();
            gamestate::PlayCue(gamestate::Cue::Terminal);
            VR_LOG_INFO("Comm Center: scanner sweep finished. Started the game's Scan computer action.");
        }
    }
    if (!wasSweeping && g_commHold.Sweeping())
        VR_LOG_INFO("Comm Center: scanner started sweeping across the console.");
    return g_commHold.claimed && g_commHold.sent;
}

bool TerminalBeamTarget(float point[3])
{
    return g_commHold.BeamTarget(point);
}

bool HideGroomLakeConsoleLabel()
{
    const auto& panel=mission::lastStandPanel;
    float eye[3], rows[3][3];
    return stereo::GetHeadWorld(eye,rows) &&
           mission::Distance2(eye,panel.position)<=panel.viewRange*panel.viewRange &&
           gamestate::StaticObjectAt(panel.guid,panel.position);
}

bool HideHangarLiftLabel()
{
    const auto& panel=mission::hangarLift;
    float eye[3], rows[3][3];
    return stereo::GetHeadWorld(eye,rows) &&
           mission::Distance2(eye,panel.position)<=panel.viewRange*panel.viewRange &&
           gamestate::StaticObjectAt(panel.guid,panel.position);
}

void NoteUseTap()
{
    g_pressed={};
    g_pressedObject=0;
    // Cover the injected key's short hold and the game's next input sample.
    g_useUntil = GetTickCount64() + 150;
}

void HoldMissionFocus();

bool PressSpatialControl(const mission::Item& item,const comms::Terminal& live)
{
    NoteUseTap();
    g_pressed.item=&item;
    g_pressed.state=live;
    g_pressedObject=live.object;
    g_pressedAction=item.action;
    HoldFocus(live.object);
    HoldMissionFocus(); // Before the first Use poll, even between eyes.
    if (g_holdFocusObject) {
        // Spatial scripts skip TestPress to avoid auto-off. Restore only
        // its confirmation sound. The onboard control uses native audio.
        if (mission::ScriptedPanel(&item) &&
            !(item.action==mission::gravitySequence && g_gravityCheckAt))
            gamestate::PlayCue(gamestate::Cue::Terminal);
        return true;
    }
    VR_LOG_WARN("Use: could not set focus on %s. Keeping normal Use.",item.title);
    NoteUseTap();
    return false;
}

bool BeginMissionUse(bool* handledLocally)
{
    if (handledLocally) *handledLocally=false;
    if (!g_terminalVerified || !gamestate::PlayerHasControl() || wheel::IsOpen()) return false;
    for (const auto& panel:mission::controls) {
        const auto& button=panel.button;
        gamestate::LoreBox box{},trigger{};
        comms::Terminal live{};
        if (!gamestate::GetScanObjectBounds(button.guid,box) ||
            !ReadFocusState(box.object,button.action,live) || !live.standing ||
            !gamestate::GetScanObjectBounds(panel.trigger,trigger)) continue;
        for (int k=0;k<3;++k) live.centre[k]=.5f*(box.min[k]+box.max[k]);
        if (panel.moving) {
            // The platform moves by 315 cm. Use its live position and
            // standing flag, retaining TestPress range and visibility.
            if (!live.close || !live.visible || mission::Distance2(live.centre,button.position)>400.f*400.f) continue;
        } else if (mission::Distance2(live.centre,button.position)>4.f) continue;
        if (panel.hall) {
            float feet[3],top;
            if (!gamestate::PlayerBounds(feet,top) ||
                std::fabs(feet[0]+13075.f)>100.f || std::fabs(feet[2]+14700.f)>100.f ||
                feet[1]>button.position[1]+150.f || top<button.position[1]-150.f) continue;
        }
        if (!PressSpatialControl(button,live)) return false;
        if (const auto* destination=mission::ArrivalControl(panel,live.centre[1])) {
            const auto now=GetTickCount64();
            g_liftDestination=destination;
            g_liftCheckAt=now+(panel.hall ? 3500 : 2000);
            g_liftDeadline=now+9000;
        }
        VR_LOG_INFO("Use: X requested %s at height %.0f.",button.title,live.centre[1]);
        return true;
    }
    // Either direction, including when facing away from the low control.
    // The game's standing flag checks the player's body against this stop's
    // own 2 x 4 x 2 m volume. A nearby player on another floor cannot call it.
    for (int i=0;i<2;++i) {
        const auto& stop=mission::liftStops[i];
        comms::Terminal live{};
        if (!ReadSpatialControl(stop,live)) continue;
        if (!live.standing) {
            static bool warned[2]{};
            float eye[3], axes[3][3];
            if (!warned[i] && stereo::GetHeadWorld(eye,axes) &&
                mission::Distance2(eye,stop.position)<300.f*300.f) {
                VR_LOG_INFO("Lift: X near %s. The player is outside the platform's control area.",stop.title);
                warned[i]=true;
            }
            continue;
        }
        if (!PressSpatialControl(stop,live)) return false;
        const auto now=GetTickCount64();
        g_liftDestination=&mission::liftStops[1-i];
        g_liftCheckAt=now+4000;
        g_liftDeadline=now+9000;
        VR_LOG_INFO("Lift: X in the %s control area requested a trip %s.",stop.title,i ? "down" : "up");
        return true;
    }
    // The two Hangar B return buttons use their original tracker actions.
    // Previous builds held focus but never activated these inactive scripts.
    for (const auto* button:{&mission::hangarRide,&mission::hangarCall}) {
        comms::Terminal live{};
        gamestate::LoreBox trigger{};
        if (!ReadSpatialControl(*button,live) ||
            !gamestate::GetScanObjectBounds(button->action,trigger)) continue;
        float feet[3],top;
        if (!live.standing && (!gamestate::PlayerBounds(feet,top) ||
            !mission::ReturnReach(*button,live.centre,feet))) continue;
        if (!gamestate::StartHangarReturn(button==&mission::hangarCall)) {
            VR_LOG_WARN("Lift: Hangar B native tracker request unavailable.");
            return false;
        }
        // Suppress ordinary TestPress for this same key edge, so it cannot
        // start the native tracker twice. No need to hold the game's gaze.
        NoteUseTap();
        g_pressed.item=button; g_pressed.state=live;
        g_pressedObject=live.object; g_pressedAction=button->action;
        g_holdFocusObject=0;
        return true;
    }
    // ILLUMIN #80 and #854 check Use and focus inside their 2 x 4 x 2 m areas.
    // A glance away or a missing flat-screen sight test must not lose the tap.
    for (const auto& item:mission::items) {
        if (!item.spatialSwitch || mission::HangarReturn(item)) continue;
        comms::Terminal live{};
        gamestate::LoreBox trigger{};
        if (!ReadSpatialControl(item,live) || !gamestate::GetScanObjectBounds(item.action,trigger)) continue;
        if (!live.standing) {
            if (live.close) VR_LOG_INFO("Use: X near %s, outside the control area.",item.title);
            continue;
        }
        if (!PressSpatialControl(item,live)) return false;
        if (item.action==mission::gravitySequence && !g_gravityCheckAt) {
            const auto now=GetTickCount64();
            g_gravityCheckAt=now+500;
            g_gravityDeadline=now+15000;
        }
        VR_LOG_INFO("Use: X in the %s control area requested the level sequence.",item.title);
        return true;
    }
    const auto selected=MissionTarget();
    if (selected.item && selected.item->guid==mission::researchDesk.guid && !selected.state.Ready()) {
        static unsigned reported=0;
        const unsigned reason=!selected.state.standing ? 1u : !selected.state.close ? 2u : 4u;
        if (!(reported & reason)) {
            VR_LOG_INFO("Use: Echelon 4 desk missed X (%s).",reason==1 ? "outside the desk area" :
                        reason==2 ? "beyond two metres" : "blocked line of sight");
            reported|=reason;
        }
    }
    // A trigger-run item (head, retinal scanner) needs only its standing area:
    // its spatial trigger checks focus and Use, not the 2 m interaction range.
    if (selected.item && (selected.state.Ready() ||
        (selected.item->areaUse && selected.state.standing && selected.state.aimed))) {
        // #861 with empty hands would print BATTERY2_REQUIRED, play the
        // positive focus sound, and re-arm the socket a second later. Use
        // only the error beep for that press. Unknown states stay native.
        if (handledLocally && selected.item->guid==mission::lunarSocket.guid) {
            mission::LunarProgress progress{};
            if (gamestate::ReadLunarProgress(progress) && progress.Empty()) {
                *handledLocally=true;
                gamestate::PlayCue(gamestate::Cue::EmptySocket);
                VR_LOG_INFO("Lunar: no spare battery at the socket (%d/2 collected).",progress.Collected());
                return true;
            }
        }
        // The Ascension shield after its first use: the game's own action is gone.
        if (handledLocally && selected.item->guid==mission::doorShield.guid && energy_door::Toggle()) {
            *handledLocally=true;
            gamestate::PlayCue(gamestate::Cue::Terminal);
            return true;
        }
        // #855/#856 already play FocusObject_Positive in TestPress
        // (004B1AAA reads the state's +60 cue, 004B1ABA plays it), then
        // the native pickup script plays PICKUP_BATTERY. Do not double it.
        NoteUseTap();
        g_pressed=selected;
        g_pressedObject=selected.state.object;
        g_pressedAction=selected.item->action;
        HoldFocus(selected.state.object);
        if (selected.item->guid==mission::researchDesk.guid) {
            static bool logged=false;
            if (!logged) VR_LOG_INFO("Use: X selected the Echelon 4 door control without requiring aim.");
            logged=true;
        }
        return true;
    }
    float eye[3], axes[3][3];
    if (!stereo::GetHeadWorld(eye,axes)) return false;
    // Choose from the live retail focus list so unnamed and scripted consoles
    // get the same press-to-use timing as the known campaign panels.
    gamestate::LoreBox boxes[192];
    const int count=gamestate::GetFocusObjects(boxes,192);
    float best=.8660254f; // 30 degrees
    uintptr_t object=0;
    unsigned long long action=0;
    for (int i=0;i<count;++i) {
        const auto& box=boxes[i];
        unsigned long long liveAction=0;
        comms::Terminal live{};
        live.aimed=true;
        if (!ReadFocusState(box.object,0,live,&liveAction) || !live.Ready()) continue;
        // The comm terminal is completed by scanning it, not by X.
        if (liveAction==comms::actionId && GetConfig().scannerOnArm) continue;
        // Do not consume a scripted panel through ordinary gaze selection.
        bool spatial=false;
        for (const auto& item:mission::items)
            if (item.spatialSwitch && item.action==liveAction) { spatial=true; break; }
        if (spatial) continue;
        float dot=0, d2=0;
        for (int k=0;k<3;++k) {
            const float delta=.5f*(box.min[k]+box.max[k])-eye[k];
            d2+=delta*delta;
            dot+=delta*axes[2][k];
        }
        if (!(d2>1.f && d2<500.f*500.f)) continue;
        const float alignment=dot/std::sqrt(d2);
        if (alignment<=best) continue;
        best=alignment;
        object=box.object;
        action=liveAction;
    }
    if (!object) return false;
    NoteUseTap();
    g_pressedObject=object;
    g_pressedAction=action;
    HoldFocus(object);
    return true;
}

// A tap of X (on release, so holding X still scans) that found nothing by gaze:
// take the low item or terminal you are facing, however far you look over it.
bool BeginLowUse()
{
    if (!g_terminalVerified || !gamestate::PlayerHasControl() || wheel::IsOpen()) return false;
    float eye[3], axes[3][3], hands[2][3], forward[3], up[3];
    if (!stereo::GetHeadWorld(eye,axes)) return false;
    int handCount=0;
    for (int h=0;h<2;++h)
        if (stereo::GetHandWorld(h,hands[handCount],forward,up)) ++handCount;
    gamestate::LoreBox boxes[192];
    const int count=gamestate::GetFocusObjects(boxes,192);
    float best=-1e9f;
    comms::Terminal chosen{};
    unsigned long long action=0, guid=0;
    for (int i=0;i<count;++i) {
        comms::Terminal live{};
        unsigned long long liveAction=0, liveGuid=0;
        live.aimed=true;
        if (!ReadFocusState(boxes[i].object,0,live,&liveAction) || !live.Ready()) continue;
        if (liveAction==comms::actionId && GetConfig().scannerOnArm) continue;
        __try { std::memcpy(&liveGuid,reinterpret_cast<const void*>(boxes[i].object+8),sizeof liveGuid); }
        __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
        if (mission::OwnRules(liveGuid)) continue;
        for (int k=0;k<3;++k) live.centre[k]=.5f*(boxes[i].min[k]+boxes[i].max[k]);
        float rank=0;
        bool pick=low::Facing(live.centre,eye,axes[2],rank);
        if (eye[1]-live.centre[1]>=low::kBelowEyes)
            for (int h=0;h<handCount;++h)
                if (mission::Distance2(live.centre,hands[h])<=low::kHand*low::kHand) {
                    rank=pick ? rank+1.f : 1.f;
                    pick=true;
                    break;
                }
        if (!pick || rank<=best) continue;
        best=rank; chosen=live; action=liveAction; guid=liveGuid;
    }
    if (!chosen.object) return false;
    NoteUseTap();
    for (const auto& item:mission::items)
        if (item.guid==guid && item.action==action && !mission::WeaponTerminal(item)) {
            g_pressed.item=&item;
            g_pressed.state=chosen;
        }
    g_pressedObject=chosen.object;
    g_pressedAction=action;
    HoldFocus(chosen.object);
    VR_LOG_INFO("Use: X took the low %s, %.0f cm below the eyes and %.0f cm away along the floor.",
        g_pressed.item ? g_pressed.item->title : "control",eye[1]-chosen.centre[1],
        std::hypot(chosen.centre[0]-eye[0],chosen.centre[2]-eye[2]));
    return true;
}

void HoldMissionFocus()
{
    if (!g_holdFocusObject) return;
    if (GetTickCount64()>=g_holdFocusUntil || !gamestate::PlayerHasControl()) {
        g_holdFocusObject=0;
        return;
    }
    comms::Terminal live{};
    unsigned long long action=0;
    // Still an active focus object, and the player is in its standing area.
    if (!ReadFocusState(g_holdFocusObject,0,live,&action) || !live.standing) return;
    __try { *reinterpret_cast<int*>(g_holdFocusObject+0x174)=1; }
    __except (EXCEPTION_EXECUTE_HANDLER) { g_holdFocusObject=0; return; }
}

// BOARDING tunnel wall: a see-through charge in the crack where the dynamite
// goes, before and after picking up the dynamite, while #625 "Focus Object
// Explosion" is still active (user, Dec 19: show it before the pickup too,
// only within 2 m). It fades in within kGhostNear..kGhostFar of the crack and
// out again on stepping away; placing the charge turns #625 off (TurnOff=1),
// which removes it for good and leaves the game's real, solid red dynamite.
// Placed on marker #626 "Dynamite Location" (13410, -5950, 19590), where
// #628 moves the real Ex_TnTBomb. The wall faces -X (the focus point is
// 50 cm toward -X), so the sticks stand upright in the crack's Y-Z plane
// and sit a little out toward the player.
constexpr float kGhostAt[3] = {13410.f, -5950.f, 19590.f};
constexpr float kGhostNear = 150.f, kGhostFar = 200.f;   // cm from the crack (head)

// #625 is active until the charge is placed (its states use TurnOff=1).
bool DynamiteWallActive(uintptr_t object)
{
    __try { return *reinterpret_cast<const int*>(object+0x168)!=0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void DrawDynamiteGhost(IDirect3DDevice9* device)
{
    static float shown = 0.f;           // 0..1, eased
    static ULONGLONG last = 0;
    const ULONGLONG now = GetTickCount64();
    const float dt = last ? std::min(0.1f, float(now-last)/1000.f) : 0.f;
    last = now;

    float eye[3], rows[3][3];
    float want = 0.f;
    if (g_terminalVerified && gamestate::PlayerHasControl() && !wheel::IsOpen() && stereo::GetHeadWorld(eye,rows) &&
        mission::Distance2(eye,kGhostAt) < kGhostFar*kGhostFar*1.5f) {
        gamestate::LoreBox box{};
        comms::Terminal live{};
        (void)live;
        if (gamestate::GetScanObjectBounds(mission::dynamiteWall.guid,box) && DynamiteWallActive(box.object)) {
            const float d = std::sqrt(mission::Distance2(eye,kGhostAt));
            want = std::clamp((kGhostFar-d)/(kGhostFar-kGhostNear),0.f,1.f);
        }
    }
    // About a third of a second to appear, half a second to fade away.
    shown += std::clamp(want-shown,-2.f*dt,3.f*dt);
    if (shown <= 0.01f) return;
    static bool logged = false;
    if (!logged) VR_LOG_INFO("Focus: showing the ghost dynamite in the BOARDING wall crack (player within 2 m).");
    logged = true;

    const float pulse = 0.75f+0.25f*std::cos(float(now%1600)/1600.f*6.2831853f);
    auto at = [](float x, float y, float z) {
        D3DMATRIX m{};
        m._11 = m._22 = m._33 = m._44 = 1.f;
        m._41 = kGhostAt[0]-4.f+x; m._42 = kGhostAt[1]+y; m._43 = kGhostAt[2]+z;
        return m;
    };
    sight::Box boxes[8];
    int n = 0;
    // Pale, washed-out colours: a hologram of the charge, never mistaken for
    // the real (solid red) dynamite the game puts here once it's placed.
    constexpr DWORD kStick = 0xF0A898, kTape = 0x707880, kCap = 0xF4ECDC, kTimer = 0xC0C8D0;
    for (int i = 0; i < 3; ++i)    // three sticks side by side along the crack
        boxes[n++] = {at(0.f,0.f,(i-1)*3.4f),{3.2f,20.f,3.2f},kStick,kCap};
    boxes[n++] = {at(0.f,5.5f,0.f),{3.6f,2.2f,10.6f},kTape,kTape};      // tape bands
    boxes[n++] = {at(0.f,-5.5f,0.f),{3.6f,2.2f,10.6f},kTape,kTape};
    boxes[n++] = {at(-2.6f,0.f,0.f),{1.8f,5.f,6.f},kTimer,kTimer};       // detonator on the front
    boxes[n++] = {at(-2.9f,4.2f,1.6f),{.6f,4.f,.6f},0xF09080,0xF09080};  // its wires
    boxes[n++] = {at(-2.9f,4.2f,-1.6f),{.6f,4.f,.6f},0x90A8F0,0x90A8F0};
    // Clearly see-through (about a third opaque at most) where the crack
    // lets it be seen, plus a faint pass through the rock so the spot
    // still reads from a shallow angle.
    sight::DrawBoxesEx(device,boxes,n,unsigned(85.f*shown*pulse),true,true);
    sight::DrawBoxesEx(device,boxes,n,unsigned(28.f*shown*pulse),false,true);
}

void Draw(IDirect3DDevice9* device)
{
    // After the game's render of this frame, before its next logic tick.
    HoldMissionFocus();
    if (g_liftDestination) CheckLiftArrival(GetTickCount64());
    if (g_gravityCheckAt) CheckGravityRoom(GetTickCount64());
    if (g_terminalVerified) SuppressShootDynamiteBrackets();
    if (device) DrawDynamiteGhost(device);
    if (!device || !GetConfig().focusReticle)
        return;
    // Each eye sees the live level list. No cached projection or colour
    // contributes to target selection, acquisition or scan completion.
    static gamestate::LoreBox boxes[512];
    const int count = gamestate::GetLoreObjects(boxes, 512);
    const float range = GetConfig().scanBracketRange;
    gamestate::LoreBox locked{};
    const bool hasLock = scanner::GetLockedScanBox(locked);
    comms::Terminal terminal{};
    const auto selected=hasLock ? mission::Target{} : MissionTarget();
    // Circle items keep their label until close; the rings mark them from afar.
    const bool panel=selected.item && selected.item->circle;
    const bool showMission=selected.item && (panel || selected.state.close || selected.state.visible);
    const bool showTerminal = showMission || (!hasLock && !wheel::IsOpen() && ReadTerminal(terminal));
    if (showMission)
    {
        terminal=selected.state;
        // Lunar feedback is the battery counter above the ladder socket.
        if (selected.item->label && (!panel || selected.state.close || selected.state.visible))
            wheel::DrawTerminalLabel(device,terminal.centre,selected.Hint(),terminal.Ready(),0.f,selected.item->title);
    }
    else if (showTerminal)
    {
        // beta v0.1.20 (user, Dec 18): no hint text at the terminal; its
        // yellow ring (mission::items) is the only marker.
        static bool logged=false;
        if (!logged) VR_LOG_INFO("Comm Center: found BLUE_TERMINAL and its Scan computer action (ring only, scan required).");
        logged=true;
    }
    const mission::Item* circles[kMissionItems];
    float circleAt[kMissionItems][3];
    const int circleCount=hasLock ? 0 : LiveCircles(circles,circleAt,int(kMissionItems));
    const bool scanFlash=GetTickCount64()<g_scanFlashUntil;
    const bool scanSweep=g_commHold.Sweeping();
    if (!circleCount && !hasLock && !scanFlash && !scanSweep && (count == 0 || range <= 0.0f))
        return;
    D3DMATRIX view, proj, worldFromLocal;
    if (!stereo::GetEyeFrame(&view, &proj, &worldFromLocal))
        return;
    IDirect3DSurface9* target = nullptr;
    if (FAILED(device->GetRenderTarget(0, &target)) || !target)
        return;
    D3DSURFACE_DESC desc;
    const HRESULT described = target->GetDesc(&desc);
    target->Release();
    if (FAILED(described) || !desc.Width || !desc.Height)
        return;
    const float width = static_cast<float>(desc.Width), height = static_cast<float>(desc.Height);
    for (int i=0;i<circleCount;++i) DrawPanelCircle(device,desc,view,proj,circleAt[i],
                                                 circles[i]->ringScale*mission::RingSize(*circles[i]),
                                                 circles[i]->ringColor,true);
    constexpr int kVertexCap = 8192;
    static RingVertex v[kVertexCap];
    int n = 0;

    float viewer[3], viewerRows[3][3];
    const bool haveHead = stereo::GetHeadWorld(viewer, viewerRows);
    // The game's pulse between light and dark yellow (240,240,0 / 128,128,0, alpha 200), 1 s.
    const float phase = static_cast<float>(GetTickCount() % 1000) / 500.0f;
    const float mix   = phase > 1.0f ? 2.0f - phase : phase;
    const DWORD level = static_cast<DWORD>(240.0f - 112.0f * mix);
    const DWORD yellow = 0xC8000000u | (level << 16) | (level << 8);
    if (haveHead && hasLock)
        n += NearbyLoreBrackets(v+n,locked,view,proj,viewer,viewerRows,width,height,0xDC37F568u);
    if (haveHead && (scanSweep || scanFlash)) {
        // The comm console's blue scan box (v0.1.29), about 60 x 50 cm.
        gamestate::LoreBox console{};
        constexpr float half[3]={30.f,25.f,30.f};
        for (int k=0;k<3;++k) { console.min[k]=comms::station[k]-half[k]; console.max[k]=comms::station[k]+half[k]; }
        n += NearbyLoreBrackets(v+n,console,view,proj,viewer,viewerRows,width,height,
                               scanSweep ? 0xC048B5FFu : 0xE63C8CFFu);
    }
    for (int t = 0; haveHead && !hasLock && range > 0.f && t < count && n+kReticleVertices <= kVertexCap; ++t)
    {
        const auto& box = boxes[t];
        // Within range: the nearest point of its box to your head.
        float d2 = 0.0f;
        for (int c = 0; c < 3; ++c)
        {
            const float q = std::clamp(viewer[c],box.min[c],box.max[c])-viewer[c];
            d2 += q * q;
        }
        if (d2 > range * range)
            continue;
        n += NearbyLoreBrackets(v+n,box,view,proj,viewer,viewerRows,width,height,yellow);
        ++g_loreIcons;
    }
    if (n == 0 || !BeginOverlay(device, desc,BracketTexture(device)))
        return;
    device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, static_cast<UINT>(n / 3), v, sizeof(RingVertex));
    device->EndScene();
    g_state->Apply();
}

void OnDeviceReset()
{
    if (g_state)
    {
        g_state->Release();
        g_state = nullptr;
    }
    // All focus textures are managed and survive the reset.
}

void LogStats()
{
    if (g_nativeHidden || g_panelCircles || g_loreHidden || g_loreIcons || g_purpleHidden)
        VR_LOG_INFO("Focus: %lu game circle draws hidden (%d interaction points noted), %lu mission circles, %lu flat scan brackets hidden, %lu stereo lore markers, %lu purple bracket / %lu label draws hidden.",
                    g_nativeHidden,g_pointCount,g_panelCircles,g_loreHidden,g_loreIcons,g_purpleHidden,g_purpleLabels);
}

} // namespace vr::focus

