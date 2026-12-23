#include "movies.hpp"

#include "log.hpp"

#include <windows.h>
#include <MinHook.h>

#include <atomic>
#include <cctype>
#include <cstring>
#include <string>

namespace vr::movies {
namespace {

// Start of Bink 1's public BINK structure (bink.h): enough for frame counts.
struct BinkHeader
{
    unsigned Width;
    unsigned Height;
    unsigned Frames;
    unsigned FrameNum;
    unsigned LastFrameNum;
    unsigned FrameRate;      // frames per second = FrameRate / FrameRateDiv
    unsigned FrameRateDiv;
};

constexpr float kMinSkipSeconds = 10.0f;   // shorter movies (logos) get no SKIP button

// The movie's length in seconds; the rate is read guarded and checked, else 30 fps
// (the game's movies are all *_30.bik).
float MovieSeconds(const BinkHeader* b, float* fpsOut)
{
    float fps = 30.0f;
    __try
    {
        if (b->FrameRateDiv != 0)
        {
            const float f = static_cast<float>(b->FrameRate) / static_cast<float>(b->FrameRateDiv);
            if (f >= 5.0f && f <= 120.0f)
                fps = f;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
    *fpsOut = fps;
    return static_cast<float>(b->Frames) / fps;
}
using HBINK = BinkHeader*;

using BinkOpen_t      = HBINK(__stdcall*)(const char* name, unsigned flags);
using BinkClose_t     = void(__stdcall*)(HBINK bink);
using BinkNextFrame_t = void(__stdcall*)(HBINK bink);
using BinkGoto_t      = void(__stdcall*)(HBINK bink, unsigned frame, int flags);

BinkOpen_t      o_BinkOpen      = nullptr;
BinkClose_t     o_BinkClose     = nullptr;
BinkNextFrame_t o_BinkNextFrame = nullptr;
BinkGoto_t      p_BinkGoto      = nullptr;

std::atomic<HBINK> g_current{ nullptr };       // the skippable movie playing, if any
std::atomic<unsigned> g_movieSerial{1};
std::atomic<bool>  g_skipRequested{ false };
std::string        g_currentName;
std::atomic<bool>  g_currentLocked{ false };  // plays to the end: no skip button, A ignored
std::atomic<HBINK> g_startScreen{ nullptr };   // the title screen's background movie ("press Enter")

bool IsStartScreen(const std::string& name)
{
    std::string lower = name;
    for (char& c : lower)
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return lower.find("startscreen") != std::string::npos;
}

bool IsBackgroundMovie(const std::string& name)
{
    std::string lower = name;
    for (char& c : lower)
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    return lower.find("menubackground") != std::string::npos || lower.find("startscreen") != std::string::npos;
}

std::string BaseName(const char* path)
{
    if (!path)
        return "?";
    const char* name = path;
    for (const char* p = path; *p; ++p)
        if (*p == '\\' || *p == '/')
            name = p + 1;
    return name;
}

HBINK __stdcall Hook_BinkOpen(const char* name, unsigned flags)
{
    HBINK bink = o_BinkOpen(name, flags);
    const std::string base = BaseName(name);
    if (bink)
    {
        float fps = 30.0f;
        const float seconds = MovieSeconds(bink, &fps);
        const bool background = IsBackgroundMovie(base);
        const bool skippable = !background && seconds >= kMinSkipSeconds;
        if (IsStartScreen(base))
            g_startScreen = bink;
        else if (background && g_startScreen.exchange(nullptr))
            VR_LOG_INFO("Menu: main background opened before the title closed. Switching to normal pointer input.");
        VR_LOG_INFO("Movie: %s opened (%u frames, %ux%u, %.1f s at %.0f fps)%s", base.c_str(), bink->Frames, bink->Width,
                    bink->Height, seconds, fps,
                    skippable ? " - skippable" : background ? " - background, not skippable" : " - under 10 s, not skippable");
        if (skippable)
        {
            g_currentName = base;
            ++g_movieSerial;
            g_skipRequested = false;
            // User, Dec 18: the ending film after the core explosion plays in full.
            g_currentLocked = _stricmp(base.c_str(), "CinemaOutro") == 0 || _strnicmp(base.c_str(), "CinemaOutro_", 12) == 0;
            if (g_currentLocked) VR_LOG_INFO("Movie: %s plays to the end, no skip.", base.c_str());
            g_current = bink;
        }
    }
    else
    {
        VR_LOG_WARN("Movie: BinkOpen(%s) failed", base.c_str());
    }
    return bink;
}

void __stdcall Hook_BinkClose(HBINK bink)
{
    if (bink && bink == g_startScreen.load())
        g_startScreen = nullptr;
    if (bink && bink == g_current.load())
    {
        VR_LOG_INFO("Movie: %s closed at frame %u of %u", g_currentName.c_str(), bink->FrameNum, bink->Frames);
        g_current = nullptr;
        g_skipRequested = false;
    }
    o_BinkClose(bink);
}

void __stdcall Hook_BinkNextFrame(HBINK bink)
{
    o_BinkNextFrame(bink);
    if (bink && bink == g_current.load() && g_skipRequested.exchange(false) && p_BinkGoto && bink->Frames > 1)
    {
        VR_LOG_INFO("Movie: skipping %s (frame %u -> %u)", g_currentName.c_str(), bink->FrameNum, bink->Frames);
        p_BinkGoto(bink, bink->Frames, 0);   // last frame: the game's end check fires
    }
}

template <typename T>
bool HookExport(HMODULE module, const char* name, T detour, T* original)
{
    void* target = reinterpret_cast<void*>(GetProcAddress(module, name));
    if (!target)
    {
        VR_LOG_ERROR("Movie: binkw32.dll has no %s", name);
        return false;
    }
    MH_STATUS status = MH_CreateHook(target, reinterpret_cast<LPVOID>(detour), reinterpret_cast<LPVOID*>(original));
    if (status == MH_OK)
        status = MH_EnableHook(target);
    if (status != MH_OK)
    {
        VR_LOG_ERROR("Movie: could not hook %s: %s", name, MH_StatusToString(status));
        return false;
    }
    return true;
}

} // namespace

bool StartScreenShowing()
{
    return g_startScreen.load() != nullptr;
}

bool InstallBinkHooks()
{
    static bool installed = false;
    if (installed)
        return true;
    installed = true;

    HMODULE bink = GetModuleHandleW(L"binkw32.dll");
    if (!bink)
    {
        VR_LOG_WARN("Movie: binkw32.dll is not loaded; cutscene skipping is unavailable.");
        return false;
    }
    p_BinkGoto = reinterpret_cast<BinkGoto_t>(GetProcAddress(bink, "_BinkGoto@12"));
    const bool ok = p_BinkGoto && HookExport(bink, "_BinkOpen@8", &Hook_BinkOpen, &o_BinkOpen) &&
                    HookExport(bink, "_BinkClose@4", &Hook_BinkClose, &o_BinkClose) &&
                    HookExport(bink, "_BinkNextFrame@4", &Hook_BinkNextFrame, &o_BinkNextFrame);
    if (ok)
        VR_LOG_INFO("Movie: Bink hooks installed (cutscenes can be skipped from VR).");
    else
        VR_LOG_ERROR("Movie: Bink hooks failed; cutscene skipping is unavailable.");
    return ok;
}

namespace {
std::atomic<DWORD> g_mainThread{ 0 };
std::atomic<DWORD> g_loadingUntil{ 0 };
bool               g_loggedLoading = false;
}

void NotePresentThread()
{
    const DWORD id = GetCurrentThreadId();
    DWORD expected = 0;
    if (g_mainThread.compare_exchange_strong(expected, id))
        return;   // the first Present: the game's main thread
    if (id != g_mainThread.load())
    {
        // Level loading: the game's background renderer shows the loading
        // slideshow (state_mgr::StartBackgroundRendering) while the main thread loads.
        g_loadingUntil = GetTickCount() + 500;
        if (!g_loggedLoading)
        {
            g_loggedLoading = true;
            VR_LOG_INFO("Loading screen: shown by the game's background renderer; it can be skipped like a cutscene.");
        }
    }
}

bool IsLoadingScreen()
{
    const DWORD until=g_loadingUntil.load();
    return until && static_cast<LONG>(until - GetTickCount()) > 0;
}

bool IsSkippablePlaying()
{
    return SkipSource()!=0 && !(g_current.load() && g_currentLocked.load());
}

unsigned SkipSource()
{
    return g_current.load() ? g_movieSerial.load() : IsLoadingScreen() ? 1u : 0u;
}

void RequestSkip()
{
    if (g_current.load() && !g_currentLocked.load() && !g_skipRequested.exchange(true))
        VR_LOG_INFO("Movie: skip requested from VR.");
}

Rect SkipButton()
{
    // Bottom-right corner of the game image.
    return { 0.80f, 0.905f, 0.965f, 0.945f };
}

bool HitsSkipButton(float u, float v)
{
    const Rect r = SkipButton();
    return u >= r.u0 && u <= r.u1 && v >= r.v0 && v <= r.v1;
}

namespace {
std::atomic<int> g_cinemaPrompt{0};
std::atomic<float> g_skipProgress{0.f};
} // namespace

void NoteCinema(bool active,bool rescue)
{
    g_cinemaPrompt=active ? (rescue ? 2 : 1) : 0;
}

bool CinemaRescue() { return g_cinemaPrompt.load()==2; }
bool CinemaSkippable() { return g_cinemaPrompt.load()!=0; }
bool MovieSkipLocked() { return g_current.load() && g_currentLocked.load(); }
void SetSkipProgress(float progress)
{
    g_skipProgress = progress < 0.0f ? 0.0f : progress > 1.0f ? 1.0f : progress;
}

float SkipProgress()
{
    return g_skipProgress.load();
}
} // namespace vr::movies
