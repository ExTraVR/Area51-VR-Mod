// Real retail code signatures, simulated Edgar scenes and x86 voice calls.
#include "../src/burial_skip.hpp"
#include "../src/script_skip.hpp"
#include <cassert>
#include <fstream>
#include <vector>

using namespace vr::burial;
static unsigned checked,released,releaseTime,live;
__declspec(naked) void validStub() {
    __asm {
        mov checked,eax
        mov eax,live
        ret
    }
}
__declspec(naked) void releaseStub() {
    __asm {
        mov released,eax
        mov eax,[esp+4]
        mov releaseTime,eax
        ret 4
    }
}
#include "../build/burial-bridge.inl"

struct Object {
    unsigned words[260]{};
    uintptr_t ptr() { return uintptr_t(words); }
    void identify(unsigned type,uint64_t guid) {
        words[0]=type;
        std::memcpy(words+2,&guid,8);
    }
    void run(uint64_t id,unsigned index) {
        identify(0x710778,id);
        words[0x320/4]=words[0x330/4]=1;
        words[0x334/4]=index;
    }
    void attach(unsigned index,Object& action,unsigned type,uint64_t owner) {
        words[0x8C/4+index]=action.ptr();
        action.identify(type,owner);
    }
    void block() {
        words[0x20/4]=0x72C710;
        words[0x40/4]=words[0x44/4]=words[0x48/4]=1;
    }
    void seconds(float value) { std::memcpy(words+0x20/4,&value,4); }
    float seconds() { return vr::rescue::Read<float>(ptr(),0x20); }
};
static Object talk,line,scene,on,off,crawl,endMarker,fadeOut,delay,fadeIn;
static Object tracker,path,fade,end;
static unsigned npc[1120]{},keys[7][16]{};
static const EdgarScene* current;
static uintptr_t resolve(uintptr_t selector) {
    assert(selector==line.ptr()+0x20);
    return uintptr_t(npc);
}
static uintptr_t find(uint64_t guid) {
    if (current) {
        if (guid==current->tracker) return tracker.ptr();
        if (guid==current->path) return path.ptr();
        if (guid==current->fade) return fade.ptr();
        if (guid==current->end) return end.ptr();
    }
    return guid==gateCinema ? scene.ptr() : guid==gateOn ? on.ptr() : guid==gateOff ? off.ptr() : 0;
}

static void checkPath(const EdgarScene& s,uint8_t* image) {
    current=&s;
    talk.run(s.trigger,0);
    talk.attach(0,line,0x72EA44,s.trigger);
    tracker.identify(0x712DF0,s.tracker);
    tracker.words[1]=1;
    std::memcpy(tracker.words+0xC0/4,&s.path,8);
    auto& time=*reinterpret_cast<float*>(tracker.ptr()+0xD0);
    time=3.f;
    tracker.words[0xD4/4]=tracker.words[0xD8/4]=0x3f800000;
    path.identify(0x7224B0,s.path);
    path.words[0x80/4]=0x40;
    path.words[0x88/4]=uintptr_t(keys);
    path.words[0x8C/4]=7;
    path.words[0x9C/4]=1;
    fade.identify(0x710778,s.fade);
    end.identify(0x710778,s.end);
    for (int i=1;i<7;++i) {
        const float delta=i<=2 ? 2.f : i<=4 ? (s.fadeTime-4.f)/2 : 1.f;
        std::memcpy(keys[i]+0x2C/4,&delta,4);
    }
    std::memcpy(keys[4]+8,&s.fade,8);
    std::memcpy(keys[6]+8,&s.end,8);
    keys[4][10]=keys[6][10]=8;
    strcpy_s(reinterpret_cast<char*>(npc)+0xCD8,64,s.voice);
    npc[0x1028/4]=12;
    npc[0x103C/4]=0xa501;
    released=0;
    auto run=[&](bool finish=true) {return Edgar(image,s,talk.ptr(),find,resolve,finish ? StopEdgarVoice : nullptr);};
    assert(run(false)==Line::Ready && !released && time==3.f && npc[0x103C/4]==0xa501);
    auto reject=[&](unsigned& word) {
        word^=1;
        assert(run()==Line::Mismatch && !released && time==3.f && npc[0x103C/4]==0xa501);
        word^=1;
    };
    reject(npc[0x1028/4]); reject(tracker.words[1]); reject(tracker.words[0xC0/4]);
    reject(tracker.words[0xC8/4]); reject(tracker.words[0xD8/4]);
    reject(path.words[0x8C/4]); reject(keys[3][8]); reject(keys[4][8]); reject(keys[6][8]);
    reject(keys[3][11]); reject(fade.words[0x320/4]); reject(end.words[2]);
    image[0x715C6]^=1;
    assert(run()==Line::Mismatch && !released);
    image[0x715C6]^=1;
    time=s.fadeTime; assert(run()==Line::Inactive && !released && time==s.fadeTime);
    time=3.f; live=0;
    assert(run()==Line::Mismatch && !released && time==3.f && npc[0x103C/4]==0xa501);
    live=1;
    assert(run()==Line::Stopped && released==npc[0x430/4] && npc[0x103C/4]==0xa50d);
    assert(time<s.fadeTime && time+.02f>s.fadeTime && talk.words[0x334/4]==0);
    // Native forward playback fires each event exactly once, including
    // when one frame is too short to cross the fade key.
    for (const float step : {.005f,1.f/30,1.f/90}) {
        unsigned fades=0,ends=0;
        for (float t=time;t<s.fadeTime+2.f;t+=step) {
            if (t<s.fadeTime && t+step>=s.fadeTime) ++fades;
            if (t+step>=s.fadeTime+2.f) ++ends;
        }
        assert(fades==1 && ends==1);
    }
    printf("PASS: %s %s. Camera crosses fade at %.0f s, then control at %.0f s.\n",
           s.level,s.voice,s.fadeTime,s.fadeTime+2.f);
    current=nullptr;
}

namespace campaign {
using namespace vr::script;
static const Scene* shot;
static Object trigger,closing,target,pullback,pan;
static bool unfinished,replaced,fault;
static uintptr_t lookup(uint64_t id) {
    if (id==shot->trigger) return replaced ? on.ptr() : trigger.ptr();
    if (id==shot->prerequisite && fault) RaiseException(EXCEPTION_ACCESS_VIOLATION,0,0,nullptr);
    if (id==shot->prerequisite && unfinished) return off.ptr();
    if (id==0x4F0C665C27F49000ull) return pullback.ptr();
    if (id==0x4F0C665C27FC9400ull) return pan.ptr();
    if (id==0x80CED7DC7F87BC00ull) return target.ptr();
    return 0;
}
static void setTracker(Object& t,uint64_t id,uint64_t p) {
    t.identify(0x712DF0,id);
    std::memcpy(t.words+0xC0/4,&p,8);
    t.words[0xD0/4]=0x40400000; // 3 seconds
}
static void setLine(const Step& step,unsigned voice) {
    trigger.run(shot->trigger,step.index);
    trigger.attach(step.index,line,0x72EA44,shot->trigger);
    line.block();
    line.words[0x38/4]=step.actor ? 0 : 1;
    std::memcpy(line.words+0x30/4,&step.actor,8);
    line.words[0x6C/4]=step.kind==Kind::Goal;
    std::memcpy(npc+2,&step.actor,8);
    std::memcpy(npc+0x1150/4,&shot->trigger,8);
    npc[0x430/4]=voice;
    npc[0xE8C/4]=2;
    npc[0x1028/4]=12;
    npc[0x103C/4]=0xa501;
    strcpy_s(reinterpret_cast<char*>(npc)+0xCD8,64,step.name);
}
static void check(uint8_t* image) {
    setTracker(pullback,0x4F0C665C27F49000ull,0x4F0C665C27F2D800ull);
    setTracker(pan,0x4F0C665C27FC9400ull,0x4F0C665C27FA6C00ull);
    unsigned lines=0,waits=0;
    for (const Scene& s:scenes) {
        shot=&s;
        trigger={}; line={}; closing={}; released=0;
        const auto& step=s.steps[0];
        State state;
        auto run=[&](bool finish=false,DWORD now=1234) {
            return Update(state,image,s.camera,lookup,resolve,StopEdgarVoice,now,finish);
        };
        if (step.kind==Kind::Delay) {
            ++waits;
            trigger.run(s.trigger,step.index);
            trigger.attach(step.index,line,0x72F0DC,s.trigger);
            line.seconds(step.duration);
            line.words[0x24/4]=0x3f800000;
            trigger.attach(step.index+1,closing,step.fade ? 0x72E63C : 0x72E02C,s.trigger);
            if (step.fade) {
                closing.seconds(step.fade);
                closing.words[0x24/4]=0xFF000000;
            } else {
                const uint64_t id=0x80CED7DC7F87BC00ull;
                std::memcpy(closing.words+0x38/4,&id,8);
                target.identify(0x710778,id);
            }
        } else setLine(step,0x10001);
        assert(Update(state,image,s.camera^1,lookup,resolve,StopEdgarVoice,0,false)==Line::Inactive);
        if (s.prerequisite) {
            unfinished=true; assert(run()==Line::Inactive); unfinished=false;
            fault=true; assert(run()==Line::Mismatch && !released); fault=false;
        }
        if (!strcmp(s.level,"DREAMLND")) {
            pan.words[0xD0/4]^=1; assert(run()==Line::Inactive); pan.words[0xD0/4]^=1;
        }
        assert(run()==Line::Ready && !released);
        image[0x13F0]^=1; assert(run(true)==Line::Mismatch && !released); image[0x13F0]^=1;
        auto reject=[&](unsigned& field) {
            assert(run()==Line::Ready);
            field^=1;
            assert(run(true)!=Line::Stopped && !released);
            field^=1;
        };
        reject(trigger.words[0x320/4]); reject(trigger.words[0x330/4]);
        reject(trigger.words[0x334/4]); reject(line.words[2]); reject(line.words[0]);
        assert(run()==Line::Ready);
        replaced=true; assert(run(true)==Line::Inactive); replaced=false;
        const auto offset=step.kind==Kind::Delay ? 0x1A98DF : 0x162B9C;
        assert(run()==Line::Ready);
        image[offset]^=1; assert(run(true)==Line::Mismatch && !released); image[offset]^=1;
        if (step.kind==Kind::Delay) {
            reject(line.words[0x20/4]); reject(closing.words[0]);
            reject(closing.words[step.fade ? 0x24/4 : 0x38/4]);
            if (!step.fade) reject(target.words[0x320/4]);
            assert(line.words[0x24/4]==0x3f800000);
            line.words[0x24/4]=0x7fc00000; assert(run()==Line::Inactive);
            line.words[0x24/4]=0x3f800000;
            assert(run()==Line::Ready && run(true)==Line::Stopped);
            assert(vr::rescue::Read<float>(line.ptr(),0x24)>step.duration && line.seconds()==step.duration);
            assert(run()==Line::Inactive && trigger.words[0x334/4]==step.index);
            continue;
        }
        reject(line.words[0x38/4]); reject(line.words[0x48/4]); reject(line.words[0x6C/4]);
        reject(npc[0xCD8/4]); reject(npc[0x430/4]);
        reject(npc[step.kind==Kind::Goal ? 0x1028/4 : 0x1150/4]);
        if (step.actor) {reject(line.words[0x30/4]);reject(npc[2]);}
        live=0; assert(run()==Line::Ready && run(true)==Line::Mismatch && !released);
        live=1;
        assert(run()==Line::Ready && run(true)==Line::Stopped);
        for (unsigned i=0;i<3 && s.steps[i].name;++i) {
            const auto& part=s.steps[i];
            ++lines;
            if (i) {
                assert(state.continuing);
                State pending=state;
                const DWORD at=pending.stoppedAt;
                assert(run(false,at+2501)==Line::Inactive && !state.continuing);
                state=pending;
                replaced=true; assert(run(false,at+10)==Line::Inactive && !state.continuing); replaced=false;
                state=pending;
                assert(Update(state,image,s.camera^1,lookup,resolve,StopEdgarVoice,at+10,false)==Line::Inactive);
                assert(!state.continuing);
                state=pending;
                assert(run(false,at+10)==Line::Inactive && state.continuing);
                setLine(part,0x10001+i);
                npc[0xE8C/4]=0; assert(run(false,at+20)==Line::Inactive && state.continuing);
                npc[0xE8C/4]=2; assert(run(false,at+30)==Line::Stopped);
            }
            assert(released==0x10001+i && !releaseTime);
            assert(npc[0x103C/4]==(part.kind==Kind::Goal ? 0xa50d : 0xa501));
            assert(trigger.words[0x334/4]==part.index && line.words[0x48/4]==1);
        }
        assert(!state.continuing);
    }
    assert(lines==19 && waits==4);
    printf("PASS: %u blocking lines and %u camera waits. Retail signatures, script ownership and scene changes verified.\n",lines,waits);
}
}

int main(int argc,char** argv) {
    _set_error_mode(_OUT_TO_STDERR);
    assert(argc==2);
    std::ifstream file(argv[1],std::ios::binary);
    std::vector<uint8_t> image(0x37E000);
    assert(file.read(reinterpret_cast<char*>(image.data()),image.size()));
    const auto& caves=edgarScenes[0];
    talk.run(caves.trigger,1);
    talk.attach(1,line,0x72EA44,caves.trigger);
    line.block();
    line.words[0x38/4]=1;
    npc[0x430/4]=0x1234000A;
    auto dialog=[&](){return Edgar(image.data(),caves,talk.ptr(),find,resolve,StopEdgarVoice);};
    assert(dialog()==Line::Inactive); // voice has not started
    npc[0xE8C/4]=2;
    char* descriptor=reinterpret_cast<char*>(npc)+0xCD8;
    strcpy_s(descriptor,64,"EDGAR_EXC_050");
    assert(dialog()==Line::Mismatch && !checked);
    strcpy_s(descriptor,64,"EDGAR_EXC_05");
    assert(Edgar(image.data(),caves,talk.ptr(),find,resolve,nullptr)==Line::Ready && !checked);
    image[0x233C50]^=1;
    assert(dialog()==Line::Mismatch && !checked);
    image[0x233C50]^=1;
    assert(dialog()==Line::Mismatch && checked==npc[0x430/4] && !released);
    live=1; releaseTime=~0u;
    assert(dialog()==Line::Stopped && released==npc[0x430/4] && !releaseTime);
    assert(line.words[0x48/4]==1 && talk.words[0x334/4]==1);
    talk.words[0x334/4]=2;
    released=0;
    assert(dialog()==Line::Inactive && !released);
    assert(Edgar(image.data(),caves,1,find,resolve,nullptr)==Line::Mismatch);
    puts("PASS: retail Edgar dialog checks, voice validation, EAX/stack release and native script ownership.");
    for (const auto& s : edgarScenes) if (s.tracker) checkPath(s,image.data());
    campaign::check(image.data());

    scene.words[0x8C/4]=1;
    on.run(gateOn,4);
    off.identify(0x710778,gateOff);
    on.attach(4,crawl,0x72F058,gateOn);
    crawl.block();
    std::memcpy(crawl.words+0x30/4,&leaper,8);
    on.attach(6,endMarker,0x72F14C,gateOn);
    std::memcpy(endMarker.words+0x20/4,&gateCinema,8);
    off.attach(0,fadeOut,0x72E63C,gateOff);
    off.attach(1,delay,0x72F0DC,gateOff);
    off.attach(7,fadeIn,0x72E63C,gateOff);
    fadeOut.words[0x24/4]=0xff000000;
    auto reset=[](){fadeOut.seconds(1); fadeIn.seconds(1); delay.seconds(1.25f);};
    reset();
    auto finish=[&](){return FinishGate(image.data(),find,scene.ptr());};
    auto reject=[&](unsigned& word){
        word^=1;
        assert(finish()==Gate::Mismatch);
        word^=1;
        assert(crawl.words[0x48/4] && fadeOut.seconds()==1 && fadeIn.seconds()==1 && delay.seconds()==1.25f);
    };
    reject(scene.words[0x88/4]); reject(scene.words[0x8C/4]);
    reject(on.words[0x330/4]); reject(on.words[0x334/4]);
    reject(crawl.words[0]); reject(crawl.words[2]); reject(crawl.words[0x30/4]);
    reject(crawl.words[0x44/4]); reject(crawl.words[0x48/4]);
    reject(endMarker.words[0x20/4]); reject(off.words[0x320/4]);
    reject(fadeIn.words[0x24/4]); reject(fadeOut.words[0x28/4]); reject(delay.words[0x20/4]);
    image[0x58E00]^=1;
    assert(finish()==Gate::Mismatch && crawl.words[0x48/4] && delay.seconds()==1.25f);
    image[0x58E00]^=1;
    assert(finish()==Gate::Released && !crawl.words[0x48/4] && crawl.words[0x44/4]);
    assert(on.words[0x334/4]==4 && !off.words[0x320/4]);
    assert(fadeOut.seconds()==.06f && delay.seconds()==.08f && fadeIn.seconds()==.12f);
    assert(finish()==Gate::Mismatch); // no repeat
    reset(); on.words[0x334/4]=6; crawl.words[0x44/4]=0;
    assert(finish()==Gate::AlreadyFinished && delay.seconds()==.08f && on.words[0x334/4]==6);
    puts("PASS: gate early/late skips, fade timings, native cleanup order and refusal on changed code or actions.");
}
