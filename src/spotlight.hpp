#pragma once

// The swivelling spotlight on the fence of the two-turret gate (CAVES, Buried
// Secrets) can be shot out: the glass flies out with a pop, the lens goes dark, its
// pool of light goes off, and it sparks like the damaged fence beside it.
// It keeps turning. Loading the level or a checkpoint brings it back.
namespace vr::spotlight {

void Install();                    // once MinHook is initialised; does nothing if A51.exe doesn't match
void SwitchOn();                   // the gate checkpoint: start the lamp as a normal play-through does
void LogState(const char* when);   // one log line: light on or off, and where it and the lens are

} // namespace vr::spotlight
