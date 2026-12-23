// Read-only test against the installed game bank. No playback.
// v0.9.79: the manned turret servo loop (TRA_Move_Loop / TRA_Move_Stop in
// AI_TURRET_MANNED.AUDIOPKG) must load in preference to the security camera.
#include "../src/sound.cpp"
#include <cstdarg>
namespace vr {
const Config& GetConfig() { static Config config; return config; }
void LogWrite(LogLevel,const char* fmt,...) {
    va_list args; va_start(args,fmt); vprintf(fmt,args); va_end(args); puts("");
}
}
using namespace vr::sound;
int main()
{
    for(int peak : {100,20000}) {
        Pcm sample; sample.rate=22050; sample.samples={0,static_cast<int16_t>(peak),static_cast<int16_t>(-peak),3,-3};
        const auto previous=Quiet(sample,.45f), reduced=TurretSample(sample);
        if(previous.size()!=reduced.size() || std::memcmp(previous.data(),reduced.data(),44))return 1;
        for(size_t at=44;at+1<previous.size();at+=2){
            int16_t oldValue,newValue;
            std::memcpy(&oldValue,previous.data()+at,2);
            std::memcpy(&newValue,reduced.data()+at,2);
            if(newValue!=oldValue/2)return 1;
        }
    }
    puts("PASS: turret samples have half their previous amplitude, with identical duration and WAV format.");
    LoadGameSamples(L"..\\Area 51 Game\\AREA-51\\AUDIO\\");
    const bool ok=g_panOwn && g_panLoop.size()>44+2000 && g_panStop.size()>44+200;
    printf("%s: turret move loop %zu bytes (own=%d), stop %zu bytes.\n",ok ? "PASS" : "FAIL",
           g_panLoop.size(),int(g_panOwn),g_panStop.size());
    return ok ? 0 : 1;
}
