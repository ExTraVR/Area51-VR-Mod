#include "menu_font.hpp"
#include <algorithm>
#include <cmath>
#include "smooth_text.hpp"

namespace vr::menu_font {
namespace {
struct Ink { int top = -1, bottom = -1; int Height() const { return bottom - top; } };   // rows, bottom exclusive
uint8_t Alpha(const Sheet& s, int x, int y)
{
    x = (std::max)(0, (std::min)(s.width - 1, x));
    y = (std::max)(0, (std::min)(s.height - 1, y));
    return s.bgra[static_cast<size_t>(y) * s.pitch + x * 4 + 3];
}
const Character* Find(const Sheet& s, int code, int* index = nullptr)
{
    if (code < 0 || code >= s.mapSize || !s.map[code].character || s.map[code].bitmap >= s.count) return nullptr;
    if (index) *index = s.map[code].bitmap;
    return &s.chars[s.map[code].bitmap];
}
Ink Measure(const Sheet& s, int code)
{
    Ink ink;
    const Character* c = Find(s, code);
    for (int y = 0; c && y < s.line; ++y)
        for (int x = 0; x < c->w; ++x)
            if (Alpha(s, c->x + x, c->y + y) >= 100) { if (ink.top < 0) ink.top = y; ink.bottom = y + 1; break; }
    return ink;
}
bool Redraws(int c) { return (c >= 0x20 && c < 0x7F) || (c >= 0xC0 && c <= 0xFF); }

struct Cell { int w = 0; smooth_text::Glyph glyph; int pen = 0; bool redrawn = false; };
}

bool Build(const Sheet& s, float scale, Result& out)
{
    if (!s.bgra || !s.map || !s.chars || s.count <= 0 || s.width <= 0 || s.height <= 0 || scale < 0.25f || scale > 16.f)
        return false;
    const Ink capital = Measure(s, 'H'), small = Measure(s, 'h'), x = Measure(s, 'x');
    if (capital.Height() < 5 || small.Height() < 4 || x.Height() < 3) return false;
    // The large font's lower case is drawn as small capitals. The approved look is all capitals.
    const bool allCaps = std::abs(small.Height() - x.Height()) <= 1;
    smooth_text::Face face(std::round(capital.Height() * scale));
    if (!face.Ok()) return false;

    out = Result{};
    out.width = 2048;
    out.capital = capital.Height();
    out.line = static_cast<int>(std::lround(s.line * scale));
    const int base = static_cast<int>(std::lround(capital.bottom * scale));
    const float air = 0.04f * face.Cap();

    std::vector<Cell> cells(s.count);
    for (int code = 0; code < s.mapSize; ++code) {
        int index = 0;
        const Character* c = Redraws(code) ? Find(s, code, &index) : nullptr;
        if (!c || !c->w || cells[index].redrawn) continue;
        wchar_t letter = static_cast<wchar_t>(code);
        const bool lower = (code >= 'a' && code <= 'z') || (code >= 0xE0 && code != 0xF7 && code != 0xFF);
        if (allCaps && lower) letter = static_cast<wchar_t>(code - 0x20);
        Cell& cell = cells[index];
        cell.glyph = face.Make(letter);
        if (cell.glyph.advance <= 0.f || (cell.glyph.a.empty() && code != ' ')) { cell = Cell{}; continue; }
        cell.w = (std::max)(1, static_cast<int>(std::lround(cell.glyph.advance + air)));   // the game adds a pixel between letters
        cell.pen = static_cast<int>(std::lround((cell.w - cell.glyph.advance) * 0.5f));
        cell.redrawn = true;
        ++out.redrawn;
    }
    if (out.redrawn <= 60) return false;

    // Shelves with two clear pixels around every glyph.
    int px = 2, py = 2;
    out.chars.resize(s.count);
    for (int i = 0; i < s.count; ++i) {
        if (!cells[i].redrawn) cells[i].w = static_cast<int>(std::lround(s.chars[i].w * scale));
        if (cells[i].w + 4 > out.width) return false;
        if (px + cells[i].w + 2 > out.width) { px = 2; py += out.line + 2; }
        out.chars[i] = { static_cast<uint16_t>(px), static_cast<uint16_t>(py), static_cast<uint16_t>(cells[i].w) };
        px += cells[i].w + 2;
    }
    out.height = 64;
    while (out.height < py + out.line + 2) out.height *= 2;
    if (out.height > 8192) return false;
    out.alpha.assign(static_cast<size_t>(out.width) * out.height, 0);

    for (int i = 0; i < s.count; ++i) {
        const Character& to = out.chars[i];
        const Cell& cell = cells[i];
        if (cell.redrawn) {
            const smooth_text::Glyph& g = cell.glyph;
            for (int gy = 0; gy < g.h; ++gy)
                for (int gx = 0; gx < g.w; ++gx) {
                    const int cx = cell.pen + g.left + gx, cy = base - g.top + gy;
                    if (cx < 0 || cx >= cell.w || cy < 0 || cy >= out.line) continue;
                    out.alpha[static_cast<size_t>(to.y + cy) * out.width + to.x + cx] = g.a[static_cast<size_t>(gy) * g.w + gx];
                }
            continue;
        }
        // The game's picture, enlarged: smooth between its pixels, with firmer edges.
        const Character& from = s.chars[i];
        for (int cy = 0; cy < out.line; ++cy)
            for (int cx = 0; cx < cell.w; ++cx) {
                const float fx = from.x + (cx + 0.5f) / scale - 0.5f, fy = from.y + (cy + 0.5f) / scale - 0.5f;
                const int ix = static_cast<int>(std::floor(fx)), iy = static_cast<int>(std::floor(fy));
                const float tx = fx - ix, ty = fy - iy;
                const float a = (Alpha(s, ix, iy) * (1 - tx) + Alpha(s, ix + 1, iy) * tx) * (1 - ty) +
                                (Alpha(s, ix, iy + 1) * (1 - tx) + Alpha(s, ix + 1, iy + 1) * tx) * ty;
                out.alpha[static_cast<size_t>(to.y + cy) * out.width + to.x + cx] =
                    static_cast<uint8_t>((std::max)(0.f, (std::min)(255.f, (a - 115.f) * 2.2f + 115.f)));
            }
    }
    return true;
}
}
