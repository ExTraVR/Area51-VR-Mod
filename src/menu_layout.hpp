// Where a menu page's text goes so the space above the title equals the space under the
// last item. Pure numbers, tested by tests/menu_layout.cpp.
#pragma once
#include <algorithm>

namespace vr::menu_layout {
struct Span { int top, bottom; };
struct Shift { int title, items; };

// Capitals take the part from 24% to 79% of a line in both menu fonts.
constexpr int CapTop(int line) { return line * 24 / 100; }
constexpr int CapBottom(int line) { return line * 79 / 100; }

// The part of an item that is seen. `line` 0, or a box of several lines: all of it.
inline Span Letters(int top, int bottom, int line, bool centred)
{
    if (line <= 0 || bottom - top > line * 4) {
        if (line <= 0 || centred) return { top, bottom };
    }
    const int first = centred ? (top + bottom - line) / 2 : top;
    return { first + CapTop(line), first + CapBottom(line) };
}

// `titleInset`: where the game starts the title's line under the panel's top edge.
inline Shift Centre(int height, int line, int titleInset, const Span* items, int count)
{
    if (count <= 0 || line <= 0) return { 0, 0 };
    Span block = items[0];
    for (int i = 1; i < count; ++i) block = { (std::min)(block.top, items[i].top), (std::max)(block.bottom, items[i].bottom) };
    const int titleTop = titleInset + CapTop(line), titleBottom = titleInset + CapBottom(line);
    const int spare = titleTop + height - block.bottom;
    if (block.top < titleBottom || spare <= 0) return { 0, 0 };        // not a page laid out like the others
    // A page that is nearly full takes some of the wide gap under its title for the edges.
    const int wanted = line * 3 / 2, closest = line * 17 / 10;
    const int take = (std::max)(0, (std::min)(2 * wanted - spare, block.top - titleBottom - closest));
    const int title = (spare + take) / 2 - titleTop;
    return { title, title - take };
}
}