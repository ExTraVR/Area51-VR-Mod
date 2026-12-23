// The space above a menu page's title equals the space under its last item.
#include "../src/menu_layout.hpp"
#include <cstdio>
#include <cstdlib>
#include <vector>
using namespace vr::menu_layout;
#define CHECK(x) do { if (!(x)) { std::printf("Failed at %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

static void Page(const char* name, int height, int line, std::vector<Span> items)
{
    const Shift s = Centre(height, line, 6, items.data(), int(items.size()));
    int top = 1 << 30, bottom = 0;
    for (const Span& i : items) { top = (std::min)(top, i.top + s.items); bottom = (std::max)(bottom, i.bottom + s.items); }
    const int above = 6 + CapTop(line) + s.title, below = height - bottom, gap = top - (6 + CapBottom(line) + s.title);
    std::printf("%-9s above %d, below %d, under the title %d (title %+d, items %+d)\n", name, above, below, gap, s.title, s.items);
    CHECK(above - below <= 1 && below - above <= 1);
    CHECK(above > 6 + CapTop(line));
    CHECK(gap >= (std::min)(line * 17 / 10, items[0].top - 6 - CapBottom(line)) - 1);
}

int main()
{
    // Real positions from the game at 3840x2160.
    std::vector<Span> main, campaign;
    for (int i = 0; i < 8; ++i) main.push_back(Letters(289 + 1181 * i / 7, 457 + 1181 * i / 7, 96, true));
    main.push_back(Letters(1735, 1927, 68, false));
    Page("Main", 1890, 96, main);
    for (int i = 0; i < 6; ++i) campaign.push_back(Letters(289 + 193 * i, 481 + 193 * i, 96, true));
    Page("Campaign", 1890, 96, campaign);
    Page("Video", 1890, 96, { Letters(144, 336, 96, true), Letters(1494, 1686, 96, true) });
    Page("List", 1890, 96, { Letters(289, 1400, 0, false) });
    // Nothing visible, or a page laid out differently: left alone.
    Shift s = Centre(1890, 96, 6, nullptr, 0); CHECK(!s.title && !s.items);
    const Span over{ 10, 500 }; s = Centre(1890, 96, 6, &over, 1); CHECK(!s.title && !s.items);
    const Span tall{ 200, 2500 }; s = Centre(1890, 96, 6, &tall, 1); CHECK(!s.title && !s.items);
    std::puts("Menu pages: equal space above and below the text.");
}