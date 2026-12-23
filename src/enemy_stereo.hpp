#pragma once
#include <cstdint>

namespace vr::enemy_stereo {
void Install();
void BeginEye(int eye, unsigned frame, long long display, uintptr_t player);
void Reset();
void LogStats();
}
