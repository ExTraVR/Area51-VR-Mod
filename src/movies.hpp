#pragma once

// Skipping the game's Bink cutscenes (MOVIES\*.bik: CinemaIntro, CinemaEdgar,
// CinemaInfection, CinemaOutro, the Secrets movies...).
//
// The game plays them in PlaySimpleMovie (MoviePlayer.cpp:229) and treats a
// movie as finished when FrameNum >= Frames - 1 (MoviePlayer_Bink.cpp:382).
// A skip jumps the movie to its last frame with Bink's own BinkGoto, so the
// game ends it the normal way (audio stops, the movie closes, play continues).
// Looping background movies (MenuBackground, StartScreen) are never skipped.
namespace vr::movies {

bool InstallBinkHooks();     // call once MinHook is initialised

bool IsSkippablePlaying();   // a story movie or a level-loading slideshow is on screen
unsigned SkipSource();
bool StartScreenShowing();   // the title screen ("press Enter"): its StartScreen movie is open
bool IsLoadingScreen();      // the loading slideshow (skipped with the game's own "select": Enter)
void NotePresentThread();    // every Present: loading screens are presented from another thread
void RequestSkip();          // applied on the game thread at the next frame

// The clickable SKIP button on the menu screen, in texture coordinates (0..1).
struct Rect { float u0, v0, u1, v1; };
Rect SkipButton();
bool HitsSkipButton(float u, float v);

void NoteCinema(bool active, bool rescue = false);
bool CinemaRescue();
bool CinemaSkippable();
bool MovieSkipLocked();      // the movie playing can't be skipped (the ending film)

// Fraction of the continuous X hold for the prompt ring.
void SetSkipProgress(float progress);
float SkipProgress();

} // namespace vr::movies
