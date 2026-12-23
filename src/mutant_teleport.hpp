#pragma once
#include "mutant_target.hpp"

namespace vr::dash {
// Retail player::Teleport(position, blend, effect), not the overload
// taking pitch and yaw. Verify the movement and collision contracts before
// installing the movement hook. All live calls run under DashGoal's SEH.
inline bool TeleportLayout(const unsigned char* image)
{
    if (!image) return false;
    auto same=[image](unsigned va,const char* bytes,size_t n) {
        return !std::memcmp(image+va-0x400000,bytes,n);
    };
    return
        // Player constructor, vtable +20 (OnMove) and +1C0 (Teleport).
        same(0x4410FD,"\xC7\x45\x00\xA0\xDA\x70\x00",7) &&
        same(0x70DAC0,"\x10\x74\x44\x00",4) &&
        same(0x70DC60,"\xC0\xE5\x44\x00",4) &&
        same(0x44E5C0,"\x55\x8B\xEC\x83\xE4\xF0\x81\xEC\xA4\x00\x00\x00\x8B\x45\x0C",15) &&
        // ECX player, [ebp+8] position. InitialGroundCheck fills physics
        // +70, then actor::Teleport invokes OnMove and refreshes the zone.
        same(0x44E5D3,"\x8B\xF1\x57\x8B\x7D\x08",6) &&
        same(0x44E5E4,"\x8D\x9E\x80\x25\x00\x00\x8B\xCF\x8B\x11\x8D\x43\x70\x89\x10",15) &&
        same(0x44E60A,"\xE8\xE1\xD0\x0C\x00\x8B\x55\x10\x89\x43\x40\x8B\x5D\x0C\x52\x53\x57\x8B\xCE\xE8\x6E\x9D\x0A\x00",24) &&
        same(0x4F8390,"\x55\x8B\xEC\x83\xE4\xF0\x83\xEC\x24",9) &&
        same(0x4F84C0,"\x8B\x75\x08\x8B\x13\x56\x8B\xCB\xFF\x52\x20",11) &&
        same(0x447433,"\xF3\x0F\x10\x46\x40",5) &&
        same(0x44E764,"\x8B\x06\x8B\xCE\xFF\x90\x28\x03\x00\x00\x5F\x5E\x5B\x8B\xE5\x5D\xC2\x0C\x00",19) &&
        // UpdateGround: CylinderSetup (ESI manager, EAX end, stack
        // GUID/start/radius/height) followed by CheckCollisions for players.
        same(0x51B6F0,"\x55\x8B\xEC\x83\xE4\xF0",6) &&
        same(0x51B73A,"\x8B\x43\x14\x52\x8B\x53\x0C\x50\x8B\x43\x08",11) &&
        same(0x51B762,"\x52\x50\x8D\x44\x24\x24\xBE\x30\x8B\x91\x00\xF3\x0F\x11\x44\x24\x38\xE8\x48\xAF\xFE\xFF",22) &&
        same(0x5066C0,"\x55\x8B\xEC\x83\xE4\xF0\x83\xEC\x28\x53\x8B\x5D\x10\x57\x8B\xF8\x8B\xC6",18) &&
        same(0x506CAB,"\xC2\x14\x00",3) &&
        same(0x51B7AF,"\x68\x00\x08\x01\x00\x68\x00\x00\x80\x00\xEB\x0A",12) &&
        same(0x51B7C5,"\xB9\x30\x8B\x91\x00\x6A\xFF\xE8\xEF\xA1\xFE\xFF\xA1\x30\x9B\x91\x00",17) &&
        same(0x5059C0,"\xA1\x8C\x89\x75\x00\x83\xEC\x14\x85\xC0\x53\x8B\x5C\x24\x24",15) &&
        same(0x505D61,"\xC2\x0C\x00",3) &&
        // First collision point Y and slip normal Y.
        same(0x51B804,"\x8B\x15\x44\x8B\x91\x00",6) &&
        same(0x51AD84,"\xF3\x0F\x10\x1D\x74\x8B\x91\x00",8);
}

struct alignas(16) Position { float x,y,z,w=1.f; };

// The chamber script must still be approached on foot. Clip the segment
// against the buffered trigger so a long teleport can't skip across it.
inline bool CrossesChamber(const float* start,const Position& end)
{
    float enter=0,exit=1;
    auto clip=[&](float a,float b,float lo,float hi) {
        if (a==b) return a>=lo && a<=hi;
        const float u=(lo-a)/(b-a),v=(hi-a)/(b-a);
        enter=std::fmax(enter,std::fmin(u,v));
        exit=std::fmin(exit,std::fmax(u,v));
        return enter<=exit;
    };
    return clip(start[1],end.y,-125.f,780.f) &&
           clip(start[0],end.x,-15600.f-252.4f,-15600.f+252.4f) &&
           clip(start[2],end.z,11850.f-227.4f,11850.f+227.4f);
}

struct NativeTeleport {
    uintptr_t table=0x70DAA0, teleport=0x44E5C0;
    uintptr_t manager=0x918B30,cylinder=0x5066C0,check=0x5059C0;

    int Sweep(uintptr_t physics,const Position* from,const Position* to,float radius,float height) const
    {
        const auto guidLow=Field<unsigned>(physics,8),guidHigh=Field<unsigned>(physics,12);
        const auto mgr=manager,setup=cylinder,query=check;
        __asm {
            push height
            push radius
            push from
            push guidHigh
            push guidLow
            mov esi,mgr
            mov eax,to
            call setup
            push 10800h
            push 800000h
            push -1
            mov ecx,mgr
            call query
        }
        return Field<int>(manager,0x1000);
    }

    // Test only the space immediately next to the victim. Mid-route
    // railings, props and other obstacles never shorten a locked dash.
    bool Landing(uintptr_t physics,const Target& t,Position& point) const
    {
        const float height=Field<float>(physics,0x1C);
        if (!(height>65.f && height<=245.f)) return false;
        const Position above{point.x,t.feet[1]+40.f,point.z};
        const Position below{point.x,t.feet[1]-50.f,point.z};
        if (Sweep(physics,&above,&below,t.playerRadius,height)<=0) return false;
        const float floor=Field<float>(manager,0x14),up=Field<float>(manager,0x44);
        if (!(up>=.65f && up<=1.01f && floor>=below.y && floor<above.y)) return false;
        point.y=floor+1.f; // Same one-centimetre clearance as UpdateGround.
        // A short outward check from the target rejects a wall at the
        // endpoint. Lift the base over small floor clutter and steps.
        const Position nearBody{t.feet[0],t.feet[1]+25.f,t.feet[2]};
        const Position nearPlayer{point.x,point.y+25.f,point.z};
        return Sweep(physics,&nearBody,&nearPlayer,t.playerRadius,height-25.f)==0;
    }

    bool Move(uintptr_t player,const Position& p,float* goal) const
    {
        if (Field<uintptr_t>(player,0)!=table || Field<uintptr_t>(table,0x1C0)!=teleport) return false;
        using Fn=void (__thiscall*)(uintptr_t,const Position*,int,int);
        reinterpret_cast<Fn>(teleport)(player,&p,0,0);
        // Advance already has a stack-local goal computed from the old
        // origin. Rebase it or the game immediately sweeps backwards.
        const auto feet=player+0x25F0;
        const float actual[]={Field<float>(feet,0),Field<float>(feet,4),Field<float>(feet,8)};
        const float expected[]={p.x,p.y,p.z};
        for (unsigned i=0;i<3;++i) {
            if (!(std::fabs(actual[i])<1.e6f)) return false;
        }
        std::memcpy(goal,actual,sizeof actual);
        for (unsigned i=0;i<3;++i) {
            if (!(std::fabs(actual[i]-expected[i])<1.f &&
                  std::fabs(Field<float>(player,0x40+4*i)-actual[i])<1.f)) return false;
        }
        return true;
    }
};

inline void Teleport(Burst& b,const Target& t,float* goal,const NativeTeleport& native)
{
    const float distance=t.Distance(),stop=t.StopDistance();
    b.remaining=distance;
    if (b.steps) {
        // Confirm using the game position after Advance, never the requested goal.
        const float x=t.player[0]-b.lastX,z=t.player[2]-b.lastZ;
        b.travel=std::sqrt(x*x+z*z);
        return b.Stop(t.InReach() ? "landed in reach" : "outside reach after physics");
    }
    if (distance<=stop+.1f) return b.Stop("already close");
    const float dx=(t.feet[0]-t.player[0])/distance,dz=(t.feet[2]-t.player[2])/distance;
    if (!(dx*b.dx+dz*b.dz>0)) return b.Stop("target moved behind player");
    // Straight ahead first. If the landing itself is occupied, try two
    // positions on either side, always on the near side of the same actor.
    constexpr float offsets[]={0.f,.38268343f,-.38268343f,.70710678f,-.70710678f};
    bool chamber=false;
    for (float side:offsets) {
        const float front=std::sqrt(1.f-side*side);
        Position p{t.feet[0]-stop*(dx*front-dz*side),t.feet[1],
                   t.feet[2]-stop*(dz*front+dx*side)};
        if (!native.Landing(b.player+0x2580,t,p)) continue;
        if (b.chamber && CrossesChamber(t.player,p)) { chamber=true; continue; }
        b.lastX=t.player[0]; b.lastZ=t.player[2];
        if (!native.Move(b.player,p,goal)) return b.Stop("native teleport unconfirmed");
        ++b.steps;
        return;
    }
    b.Stop(chamber ? "chamber" : "no clear landing near target");
}
} // namespace vr::dash
