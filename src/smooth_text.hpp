#pragma once
// Smooth letters for the menus, drawn by Windows (GDI) from its Bahnschrift font.
#include <windows.h>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace vr::smooth_text {
struct Glyph {
    int w = 0, h = 0;          // bitmap size
    int left = 0, top = 0;     // from the pen position on the baseline; top is upwards
    float advance = 0.f;
    std::vector<uint8_t> a;    // w * h coverage, 0..255
};
class Face {
public:
    // Capital letters `capPixels` tall; widths multiplied by xScale.
    explicit Face(float capPixels, float xScale = 1.f);
    ~Face();
    Face(const Face&) = delete;
    Face& operator=(const Face&) = delete;
    bool Ok() const { return m_font != nullptr; }
    const Glyph& Get(wchar_t c);
    // One glyph with its width multiplied again by `stretch` (not cached).
    Glyph Make(wchar_t c, float stretch = 1.f) const;
    float Cap() const { return m_cap; }
private:
    HDC m_dc = nullptr;
    HFONT m_font = nullptr;
    HGDIOBJ m_old = nullptr;
    float m_cap, m_xScale, m_yScale = 1.f;
    std::unordered_map<wchar_t, Glyph> m_cache;
};
}
