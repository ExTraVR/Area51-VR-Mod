// Read-only test against the installed game bank. No playback.
#include "../src/sound.cpp"
#include <cstdarg>
namespace vr {
const Config& GetConfig() { static Config config; return config; }
void LogWrite(LogLevel,const char* fmt,...) {
    va_list args; va_start(args,fmt); vprintf(fmt,args); va_end(args); puts("");
}
}
using namespace vr::sound;
static double Level(const std::vector<uint8_t>& wav)
{
    double sum=0;
    int peak=0;
    for (size_t i=44;i+1<wav.size();i+=2)
    {
        int n=int16_t(U16(wav,i));
        peak=std::max(peak,std::abs(n));
        if (i<44+kRate/5) sum+=double(n)*n;
    }
    printf("Peak %d, samples %zu\n",peak,(wav.size()-44)/2);
    if (peak>=32767 || !peak) return 0;
    return std::sqrt(sum/(kRate/10));
}
int main()
{
    LoadGameSamples(L"..\\Area 51 Game\\AREA-51\\AUDIO\\");
    const auto& hit=g_fromGame[int(Effect::MutantImpact)];
    if(hit.empty() || hit==MutantHit({})) return 1;
    Clip old(.15f);
    old.Ring(.001f,97.f,1.f,.029f);
    old.Ring(.002f,173.f,.5f,.019f);
    old.Noise(0,.38f,.011f,41);
    double before=Level(old.Build(.72f)),after=Level(hit),fallback=Level(MutantHit({}));
    printf("First 100ms: %.2f dB over v0.9.23\n",20*std::log10(after/before));
    // First 100 ms RMS measured with v0.9.30 on the same retail sound bank.
    const double gain=20*std::log10(after/20812.43);
    printf("Impact gain over v0.9.30: %.2f dB, fallback %.2f dB\n",gain,20*std::log10(fallback/18049.82));
    return before>0 && gain>1.5 && fallback>18049.82*1.18 ? 0 : 1;
}
