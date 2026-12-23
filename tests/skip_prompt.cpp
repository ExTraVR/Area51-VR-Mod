// The cutscene prompts: 30% smaller than the old block letters, same right edge and centre.
#undef NDEBUG
#include <cassert>
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <vector>
#include "../src/skip_prompt.cpp"

using std::min; using std::max;
struct Box { int l = 1 << 30, t = 1 << 30, r = -1, b = -1; };
int main(int argc, char** argv)
{
    for (int height : { 1080, 2160, 2700 }) {
        const int width = height * 16 / 9, x1 = int(.965f * width), y0 = int(.905f * height), y1 = int(.945f * height);
        const int oldCapital = 7 * ((y1 - y0) * 6 / 10 / 7);
        for (bool rescue : { false, true }) {
            std::vector<uint8_t> image(size_t(width) * height * 4, 60);
            vr::skip_prompt::Draw(image.data(), width * 4, width, height, x1, y0, y1, rescue, .4f);
            Box white;
            int changed = 0, dim = 0;
            const int textLeft = x1 - int((rescue ? 17 : 14) * oldCapital * .7f * .82f);   // right of the ring
            for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
                const uint8_t* p = &image[(size_t(y) * width + x) * 4];
                assert(p[0] == p[1] && p[1] == p[2]);
                if (p[0] != 60) { ++changed; assert(y >= y0 && y < y1 && x < x1 + 4); }
                dim += p[0] == 110;
                if (p[0] > 200 && x > textLeft + 20) white = { min(white.l, x), min(white.t, y), max(white.r, x), max(white.b, y) };
            }
            const int capital = white.b - white.t + 1;
            std::printf("%d %s: capitals %d (were %d), ends %d of %d\n", height, rescue ? "rescue" : "skip", capital, oldCapital, white.r, x1);
            assert(changed && std::abs(capital - oldCapital * .7f) <= 3.f);
            assert(std::abs(white.t + white.b - y0 - y1) <= 6 && x1 - white.r < capital / 3 && white.r < x1 + 2);
            assert((dim > 0) == !rescue);   // the ring is for the held skip only
            if (argc > 1 && height == 2160) {
                const int w = 900, h = 160;
                unsigned char head[54] = { 'B', 'M' };
                auto put = [&](int at, int v) { for (int i = 0; i < 4; ++i) head[at + i] = (unsigned char)(v >> (8 * i)); };
                put(2, 54 + w * h * 4); put(10, 54); put(14, 40); put(18, w); put(22, -h); head[26] = 1; head[28] = 32;
                char name[512];
                std::snprintf(name, sizeof(name), "%s%s.bmp", argv[1], rescue ? "rescue" : "skip");
                FILE* f = std::fopen(name, "wb");
                std::fwrite(head, 1, 54, f);
                for (int y = 0; y < h; ++y) std::fwrite(&image[(size_t(y0 - 40 + y) * width + x1 + 40 - w) * 4], 4, w, f);
                std::fclose(f);
            }
        }
    }
    std::puts("PASS: both prompts 30% smaller, same place, ring only while holding to skip.");
}
