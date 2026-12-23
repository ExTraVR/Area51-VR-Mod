#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vr::melee {
struct Stroke
{
    struct Sample { double time; float p[3]; };
    Sample ring[16]{};
    int count=0, next=0;
    bool armed=true;
    float direction[3]{};

    float Speed(double time,const float* p)
    {
        if (!p) { *this={}; return 0; }
        if (count && time-ring[(next+15)%16].time>.1) *this={};
        ring[next]={time,{p[0],p[1],p[2]}};
        next=(next+1)%16;
        count=std::min(count+1,16);
        for(int k=1;k<count;++k) {
            const auto& old=ring[(next+31-k)%16];
            const double dt=time-old.time;
            if(dt<.04 || dt>=.25) continue;
            float d2=0;
            for(int j=0;j<3;++j) {
                direction[j]=p[j]-old.p[j];
                d2+=direction[j]*direction[j];
            }
            const float length=std::sqrt(d2);
            if (length>0) for(float& v:direction) v/=length;
            return length/float(dt);
        }
        return 0;
    }
};

// Two independent histories, one native action. Never replay a gesture
// sampled during a throw, wheel selection or change of mode.
struct Gestures
{
    Stroke hands[2]{};
    bool unarmed=false;
    double nextHit=0, holdUntil=0;
    int Step(double time,bool none,bool blocked,float threshold,const float* left,const float* right)
    {
        if (blocked || none!=unarmed) {
            hands[0]={}; hands[1]={};
            holdUntil=0;
            unarmed=none;
            if (blocked) return -1;
        }
        int best=-1;
        float peak=0;
        for(int h=none ? 0 : 1;h<2;++h) {
            auto& hand=hands[h];
            const float speed=hand.Speed(time,h ? right : left);
            if (speed<.8f) hand.armed=true;
            if (!hand.armed || speed<threshold) continue;
            hand.armed=false;
            if (time>=nextHit && speed>peak) { peak=speed; best=h; }
        }
        if (best>=0) { nextHit=time+.6; holdUntil=time+.12; }
        return best;
    }
};
} // namespace vr::melee
