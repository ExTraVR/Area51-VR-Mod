#pragma once

#include <DirectXMath.h>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace vr::melee {

// Player.hpp animation_state, checked against the retail name parser below.
// 11 is a different action (spear). Dispatch entries 18/19 do nothing.
inline bool IsSwing(int state)
{
    return (state >= 12 && state <= 17) || (state >= 20 && state <= 22);
}

// Retail SetAnimState at 0052F4B0 saves the old state to player+2444,
// writes the new state at +2440 and calls BeginState. The dispatcher at
// 0052ABA0 indexes 0052ACD8 by state+1. Check the names too, since the
// player state enum in another revision need not have the same ordering.
// Caller guards all accesses to the loaded image with SEH.
constexpr unsigned stateOffset = 0x2440;
inline bool MatchesRetail(const unsigned char* image)
{
    constexpr unsigned char assign[] = {
        0x8B,0x86,0x40,0x24,0,0,0x8B,0x16,0x8B,0xCE,0x89,0x86,0x44,0x24,0,0,
        0x89,0xBE,0x40,0x24,0,0,0xFF,0x92,0x44,3,0,0 };
    constexpr unsigned char begin[] = {
        0x8B,0x91,0x40,0x24,0,0,0x0F,0x57,0xC0,0x8D,0x81,0x40,0x24,0,0,0x42,0x83,0xFA,0x2A };
    if (!image || std::memcmp(image+0x12F4B0,assign,sizeof(assign)) ||
        std::memcmp(image+0x12ABA0,begin,sizeof(begin))) return false;
    struct Clip { int state; const char* name; std::uint32_t handler; };
    constexpr Clip clips[] = {
        {12,"_Melee",0x52AC14}, {13,"_AttackFromCenter",0x52AC1C},
        {14,"_AttackFromDown",0x52AC1C}, {15,"_AttackFromLeft",0x52AC1C},
        {16,"_AttackFromRight",0x52AC1C}, {17,"_AttackFromUp",0x52AC1C},
        {20,"_ComboBegin",0x52AC26}, {21,"_ComboHit",0x52AC2E}, {22,"_ComboEnd",0x52AC36}
    };
    // 00449475..0044954C: nine push name / call / mov eax,state / ret blocks.
    const auto* code = image+0x49475;
    for (const auto& clip : clips)
    {
        std::uint32_t name=0, state=0, handler=0;
        std::memcpy(&name,code+1,4);
        std::memcpy(&state,code+19,4);
        std::memcpy(&handler,image+0x12ACD8+4*(clip.state+1),4);
        if (code[0]!=0x68 || code[18]!=0xB8 || code[23]!=0xC3 ||
            name<0x70EB78 || name>0x70EBF4 || state!=static_cast<unsigned>(clip.state) ||
            handler!=clip.handler || std::memcmp(image+(name-0x400000),clip.name,std::strlen(clip.name)+1))
            return false;
        code += 24;
    }
    return true;
}

// Same verified player state field. In the retail BeginState jump table,
// 37 dispatches through 0052ACAE (vtable +4B0h, BeginDeath) and 39 through
// 0052ACBE (+4C8h, BeginFallingToDeath). Only these states claim fallback hands.
inline bool DeathLayout(const unsigned char* image)
{
    if (!MatchesRetail(image)) return false;
    constexpr unsigned char death[]={0x8B,0x11,0xFF,0xA2,0xB0,0x04,0,0};
    constexpr unsigned char falling[]={0x8B,0x11,0xFF,0xA2,0xC8,0x04,0,0};
    std::uint32_t a=0,b=0;
    std::memcpy(&a,image+0x12ACD8+4*38,4);
    std::memcpy(&b,image+0x12ACD8+4*40,4);
    return a==0x52ACAE && b==0x52ACBE && !std::memcmp(image+0x12ACAE,death,8) &&
           !std::memcmp(image+0x12ACBE,falling,8);
}
inline bool IsDeath(int state) { return state==37 || state==39; }

// Retail player::SetAnimState (0052F436): while m_bDead (+C4h) is set, every
// requested state but MISSION_FAILED (41) becomes DEATH (37). A normal state
// after a death therefore proves the player is alive again.
inline bool LifeLayout(const unsigned char* image)
{
    constexpr unsigned char dead[]={0x8B,0x8E,0xC4,0,0,0,0x85,0xC9,0x74,0x0A,0x83,0xFF,0x29,0x74,0x05,0xBF,0x25,0,0,0};
    return DeathLayout(image) && !std::memcmp(image+0x12F436,dead,sizeof dead);
}
inline bool IsLiving(int state) { return state>=0 && state<=38 && !IsDeath(state); }

// v0.1.126: counts respawns the player's address does not show. The game often
// builds the new player at the same address as the dead one.
struct Lives
{
    std::uintptr_t player=0;
    bool dead=false;
    unsigned count=0;

    bool Update(std::uintptr_t now,int state)
    {
        if (!now) return false;
        if (now!=player) { player=now; dead=IsDeath(state); return false; }   // the new address says it
        if (IsDeath(state)) { dead=true; return false; }
        if (!dead || !IsLiving(state)) return false;
        dead=false;
        ++count;
        return true;
    }
};
inline bool DeathHandFallback(bool dying,bool nativeHand,bool tracking)
{
    return dying && !nativeHand && tracking;
}

// Only the two transitions are timed. The native animation player determines
// the duration of the swing, including any consecutive combo stages.
struct Blend
{
    std::uintptr_t player=0, item=0;
    unsigned tick=0;
    float phase=0.f;
    bool swinging=false;

    float Weight() const { return phase*phase*(3.f-2.f*phase); }
    bool Visible() const { return swinging || phase>0.f; }

    void Update(unsigned now, std::uintptr_t owner, std::uintptr_t held, int state)
    {
        const bool active=IsSwing(state);
        if (!owner || !held || (!active && state!=2 && state!=3))
        {
            *this={};
            return;
        }
        if (player!=owner || item!=held || now-tick>250)
        {
            *this={};
            player=owner;
            item=held;
            tick=now;
        }
        const float ms=static_cast<float>(now-tick);
        tick=now;
        swinging=active;
        phase=active ? std::fmin(1.f,phase+ms/80.f) : std::fmax(0.f,phase-ms/120.f);
    }
};

// Rigid row-vector maps from the game's camera space to OpenXR LOCAL.
// Interpolate the anchor position and shortest rotation separately. Blending
// matrix elements would shrink the model as it turns through the swing.
template<class Matrix>
Matrix BlendAt(const Matrix& from, const Matrix& to, const float anchor[3], float weight)
{
    using namespace DirectX;
    if (weight<=0.f) return from;
    if (weight>=1.f) return to;
    static_assert(sizeof(Matrix)==sizeof(XMFLOAT4X4));
    XMFLOAT4X4 a,b,out;
    std::memcpy(&a,&from,sizeof(a));
    std::memcpy(&b,&to,sizeof(b));
    const XMMATRIX start=XMLoadFloat4x4(&a), end=XMLoadFloat4x4(&b);
    const XMVECTOR p=XMVectorSet(anchor[0],anchor[1],anchor[2],1.f);
    const XMVECTOR pos=XMVectorLerp(XMVector3TransformCoord(p,start),XMVector3TransformCoord(p,end),weight);
    const XMVECTOR q=XMQuaternionSlerp(XMQuaternionNormalize(XMQuaternionRotationMatrix(start)),
                                      XMQuaternionNormalize(XMQuaternionRotationMatrix(end)),weight);
    XMMATRIX pose=XMMatrixRotationQuaternion(XMQuaternionNormalize(q));
    pose.r[3]=XMVectorSetW(XMVectorSubtract(pos,XMVector3TransformNormal(p,pose)),1.f);
    XMStoreFloat4x4(&out,pose);
    Matrix result;
    std::memcpy(&result,&out,sizeof(out));
    return result;
}
} // namespace vr::melee
