#include "skip_prompt.hpp"
#include <algorithm>
#include <cmath>
#include <vector>
#include "smooth_text.hpp"

namespace vr::skip_prompt {
namespace {
constexpr float kSize = 0.7f;             // of the old prompt
struct Picture {
    int boxH = 0, w = 0, h = 0, capital = 0, margin = 0;
    std::vector<uint8_t> ink, edge;       // the letters, and the dark edge around them
};

void Build(Picture& p, const wchar_t* text, int boxH)
{
    p = Picture{};
    p.boxH = boxH;
    const int oldScale = (std::max)(1, boxH * 6 / 10 / 7);
    p.capital = (std::max)(6, static_cast<int>(std::lround(7 * oldScale * kSize)));
    smooth_text::Face face(static_cast<float>(p.capital));
    if (!face.Ok()) return;
    const int m = p.margin = (std::max)(1, p.capital / 14);
    const float air = 0.04f * p.capital;
    float pen = 0.f;
    for (const wchar_t* c = text; *c; ++c) pen += face.Get(*c).advance + air;
    p.w = static_cast<int>(std::ceil(pen)) + 2 * m;
    p.h = p.capital + 4 * m;
    p.ink.assign(static_cast<size_t>(p.w) * p.h, 0);
    p.edge = p.ink;
    const int base = p.h - 2 * m;
    pen = static_cast<float>(m);
    for (const wchar_t* c = text; *c; ++c) {
        const smooth_text::Glyph& g = face.Get(*c);
        const int left = static_cast<int>(std::lround(pen)) + g.left;
        for (int y = 0; y < g.h; ++y)
            for (int x = 0; x < g.w; ++x) {
                const int px = left + x, py = base - g.top + y;
                if (px < 0 || py < 0 || px >= p.w || py >= p.h) continue;
                uint8_t& to = p.ink[static_cast<size_t>(py) * p.w + px];
                to = (std::max)(to, g.a[static_cast<size_t>(y) * g.w + x]);
            }
        pen += g.advance + air;
    }
    for (int y = 0; y < p.h; ++y)
        for (int x = 0; x < p.w; ++x) {
            uint8_t most = 0;
            for (int oy = -m; oy <= m; ++oy)
                for (int ox = -m; ox <= m; ++ox) {
                    const int px = x + ox, py = y + oy;
                    if (ox * ox + oy * oy > m * m + 1 || px < 0 || py < 0 || px >= p.w || py >= p.h) continue;
                    most = (std::max)(most, p.ink[static_cast<size_t>(py) * p.w + px]);
                }
            p.edge[static_cast<size_t>(y) * p.w + x] = most;
        }
}

void Blend(uint8_t* px, int value, int alpha)
{
    for (int i = 0; i < 3; ++i) px[i] = static_cast<uint8_t>((px[i] * (255 - alpha) + value * alpha) / 255);
}
}

void Draw(uint8_t* pixels, int pitch, int width, int height, int x1, int y0, int y1, bool rescue, float progress)
{
    static Picture pictures[2];           // drawn once for each size
    const int boxH = y1 - y0;
    if (!pixels || boxH <= 0) return;
    Picture& p = pictures[rescue ? 1 : 0];
    if (p.boxH != boxH) Build(p, rescue ? L"PRESS A TO RESCUE" : L"HOLD A TO SKIP", boxH);
    if (p.ink.empty()) return;

    const int left = x1 - p.w + p.margin, top = (y0 + y1 - p.capital) / 2 - 2 * p.margin;
    for (int y = (std::max)(0, -top); y < p.h && top + y < height; ++y)
        for (int x = (std::max)(0, -left); x < p.w && left + x < width; ++x) {
            const size_t at = static_cast<size_t>(y) * p.w + x;
            if (!p.edge[at]) continue;
            uint8_t* px = pixels + static_cast<size_t>(top + y) * pitch + static_cast<size_t>(left + x) * 4;
            Blend(px, 0, p.edge[at]);
            Blend(px, 255, p.ink[at]);
        }
    if (rescue) return;                   // a tap: nothing to fill

    // The ring left of the text: a dim full circle, white over the part already held.
    const float r = 0.5f * boxH * kSize, w = (std::max)(2.f, 0.22f * r);
    const float cx = left - 0.8f * boxH * kSize, cy = 0.5f * (y0 + y1);
    for (int y = (std::max)(0, static_cast<int>(cy - r - 1)); y <= cy + r + 1 && y < height; ++y)
        for (int x = (std::max)(0, static_cast<int>(cx - r - 1)); x <= cx + r + 1 && x < width; ++x) {
            const float dx = x + 0.5f - cx, dy = y + 0.5f - cy, d = std::sqrt(dx * dx + dy * dy);
            const float cover = (std::min)(r - d, d - (r - w)) + 0.5f;
            if (cover <= 0.f) continue;
            float a = std::atan2(dx, -dy) / 6.2831853f;   // 0 at the top, clockwise
            if (a < 0.f) a += 1.f;
            Blend(pixels + static_cast<size_t>(y) * pitch + static_cast<size_t>(x) * 4,
                  a <= progress && progress > 0.f ? 255 : 110, static_cast<int>((std::min)(1.f, cover) * 255));
        }
}
}
