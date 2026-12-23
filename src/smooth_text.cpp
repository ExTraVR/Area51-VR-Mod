#include "smooth_text.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace vr::smooth_text {
namespace {
FIXED ToFixed(float v)
{
    const long f = std::lround(v * 65536.f);
    FIXED out;
    std::memcpy(&out, &f, sizeof(out));
    return out;
}
const MAT2 kIdentity{ { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };
}

Face::Face(float capPixels, float xScale) : m_cap(capPixels), m_xScale(xScale)
{
    m_dc = CreateCompatibleDC(nullptr);
    if (!m_dc) return;
    const int em = (std::max)(8, static_cast<int>(std::lround(capPixels / 0.7f)));
    for (const wchar_t* name : { L"Bahnschrift SemiBold", L"Bahnschrift", L"Segoe UI Semibold", L"Arial" }) {
        HFONT font = CreateFontW(-em, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS,
                                 CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, name);
        if (!font) continue;
        HGDIOBJ old = SelectObject(m_dc, font);
        wchar_t got[LF_FACESIZE] = {};
        GetTextFaceW(m_dc, LF_FACESIZE, got);
        GLYPHMETRICS gm{};
        if (_wcsicmp(got, name) == 0 &&
            GetGlyphOutlineW(m_dc, L'H', GGO_METRICS, &gm, 0, nullptr, &kIdentity) != GDI_ERROR && gm.gmBlackBoxY > 0) {
            m_font = font;
            m_old = old;
            m_yScale = capPixels / static_cast<float>(gm.gmBlackBoxY);
            return;
        }
        SelectObject(m_dc, old);
        DeleteObject(font);
    }
}

Face::~Face()
{
    if (m_font) { SelectObject(m_dc, m_old); DeleteObject(m_font); }
    if (m_dc) DeleteDC(m_dc);
}

Glyph Face::Make(wchar_t c, float stretch) const
{
    Glyph out;
    if (!m_font) return out;
    const float sx = m_yScale * m_xScale * stretch;
    const MAT2 m{ ToFixed(sx), { 0, 0 }, { 0, 0 }, ToFixed(m_yScale) };
    GLYPHMETRICS plain{}, gm{};
    if (GetGlyphOutlineW(m_dc, c, GGO_METRICS, &plain, 0, nullptr, &kIdentity) == GDI_ERROR) return out;
    out.advance = plain.gmCellIncX * sx;
    const DWORD bytes = GetGlyphOutlineW(m_dc, c, GGO_GRAY8_BITMAP, &gm, 0, nullptr, &m);
    if (bytes == GDI_ERROR || bytes == 0) return out;   // a space has no picture
    std::vector<uint8_t> raw(bytes);
    if (GetGlyphOutlineW(m_dc, c, GGO_GRAY8_BITMAP, &gm, bytes, raw.data(), &m) == GDI_ERROR) return out;
    const int w = static_cast<int>(gm.gmBlackBoxX), h = static_cast<int>(gm.gmBlackBoxY);
    const size_t pitch = (static_cast<size_t>(w) + 3) & ~size_t(3);
    if (pitch * h > raw.size()) return out;
    out.w = w;
    out.h = h;
    out.left = gm.gmptGlyphOrigin.x;
    out.top = gm.gmptGlyphOrigin.y;
    out.a.resize(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            out.a[static_cast<size_t>(y) * w + x] = static_cast<uint8_t>((std::min)(255, raw[y * pitch + x] * 255 / 64));
    return out;
}

const Glyph& Face::Get(wchar_t c)
{
    const auto it = m_cache.find(c);
    return it != m_cache.end() ? it->second : m_cache.emplace(c, Make(c)).first->second;
}
}
