#pragma once

namespace vr::ui_cursor {
bool InstallLiveCursor();
void ClearLiveCursor();

// Applied means the verified game UI consumed these exact coordinates.
// Use only native relative mouse deltas if the callback is unavailable.
enum class Result { Waiting, Applied, Relative };
Result AimLiveCursor(float u, float v, bool freshPress);
} // namespace vr::ui_cursor
