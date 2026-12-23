#pragma once
// A new sheet for one of the game's fonts, with every glyph drawn at the size it has on
// screen. Letters, digits and punctuation are redrawn; icons and logos are the game's, enlarged.
#include <cstdint>
#include <vector>

namespace vr::menu_font {
#pragma pack(push, 2)
struct Character { uint16_t x, y, w; };
struct CharMap { uint16_t character, bitmap; };
#pragma pack(pop)
struct Sheet {
    int width = 0, height = 0;             // the game's sheet
    int line = 0;                          // text line height in it
    const uint8_t* bgra = nullptr; int pitch = 0;
    const CharMap* map = nullptr; int mapSize = 0;
    const Character* chars = nullptr; int count = 0;
};
struct Result {
    int width = 0, height = 0, line = 0;
    std::vector<uint8_t> alpha;            // width * height; the letters are white
    std::vector<Character> chars;          // where each glyph is now
    int redrawn = 0;
    int capital = 0;                       // height of a capital in the game's sheet
};
// `scale`: new pixels per pixel of the game's sheet.
bool Build(const Sheet& sheet, float scale, Result& out);
}
