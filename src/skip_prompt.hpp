#pragma once
// The cutscene prompts (HOLD A TO SKIP, PRESS A TO RESCUE) in the menus' letters.
// User, Dec 21: the menu font, 30% smaller than the old block letters.
#include <cstdint>

namespace vr::skip_prompt {
// `pixels`: B,G,R,x rows. The text ends at x1 and is centred between y0 and y1.
// `progress`: how much of the ring is filled (a held skip only).
void Draw(uint8_t* pixels, int pitch, int width, int height, int x1, int y0, int y1, bool rescue, float progress);
}
