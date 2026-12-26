// Builds the sharp menu letters from the game's own font files and checks the layout.
#include "../src/smooth_text.cpp"
#include "../src/menu_font.cpp"
#include <cstdio>
#include <string>
using namespace vr;
static std::vector<uint8_t> Read(const std::string& path)
{
    std::vector<uint8_t> b; FILE* f = nullptr;
    if (!fopen_s(&f, path.c_str(), "rb") && f) {
        static uint8_t t[65536]; size_t n;
        while ((n = fread(t, 1, sizeof t, f)) > 0) b.insert(b.end(), t, t + n);
        fclose(f);
    }
    return b;
}
// PRELOAD.DFS/.000 entry (see wheel.cpp).
static std::vector<uint8_t> Entry(const std::string& dir, const std::string& want)
{
    const auto d = Read(dir + "\\PRELOAD.DFS"); std::vector<uint8_t> out;
    auto u = [&](size_t o) { uint32_t v = 0; if (o + 4 <= d.size()) memcpy(&v, &d[o], 4); return v; };
    auto str = [&](size_t o) { std::string s; while (o < d.size() && d[o]) s += char(toupper(d[o++])); return s; };
    const uint32_t files = u(36), strings = u(44), count = u(20);
    for (uint32_t i = 0; i < count; ++i) {
        const size_t e = files + 24u * i;
        if (str(strings + u(e)) + str(strings + u(e + 4)) + str(strings + u(e + 12)) != want) continue;
        FILE* f = nullptr;
        if (fopen_s(&f, (dir + "\\PRELOAD.000").c_str(), "rb") || !f) return out;
        out.resize(u(e + 20)); _fseeki64(f, u(e + 16), SEEK_SET);
        if (fread(out.data(), 1, out.size(), f) != out.size()) out.clear();
        fclose(f);
        return out;
    }
    return out;
}
#define CHECK(c) do { if (!(c)) { std::printf("Failed at line %d: %s\n", __LINE__, #c); return 1; } } while (0)
static int Run(const std::string& dir, const char* name, int count, int line, int h, const char* bmp)
{
    const auto font = Entry(dir, std::string(name) + ".FONT"), image = Entry(dir, std::string(name) + ".XBMP");
    CHECK(font.size() > 6 && image.size() > 32);
    uint16_t head[3]; memcpy(head, font.data(), 6);
    int hdr[8]; memcpy(hdr, image.data(), 32);
    std::printf("%s: map %d, %d glyphs, line %d, %dx%d format %d\n", name, head[0], head[1], head[2], hdr[2], hdr[3], hdr[7]);
    CHECK(head[0] == 256 && head[1] == count && head[2] == line && hdr[2] == 256 && hdr[3] == h && hdr[7] == 3);
    menu_font::Sheet s; s.width = 256; s.height = h; s.line = line; s.bgra = image.data() + 32; s.pitch = 1024;
    s.map = reinterpret_cast<const menu_font::CharMap*>(font.data() + 6); s.mapSize = 256;
    s.chars = reinterpret_cast<const menu_font::Character*>(font.data() + 6 + 1024); s.count = count;
    for (const float scale : { 4.f, 2.f, 1.f, 1.3333f }) {
        menu_font::Result r; CHECK(menu_font::Build(s, scale, r));
        CHECK(r.width == 2048 && int(r.chars.size()) == count && r.line == int(std::lround(line * scale)) && r.height <= 4096);
        // Glyphs lie inside the sheet and none touches another.
        std::vector<uint8_t> used(size_t(r.width) * r.height, 0);
        for (const auto& c : r.chars) {
            CHECK(c.x + c.w <= r.width && c.y + r.line <= r.height);
            for (int y = c.y; y < c.y + r.line; ++y) for (int x = c.x; x < c.x + c.w; ++x) { CHECK(!used[size_t(y) * r.width + x]); used[size_t(y) * r.width + x] = 1; }
        }
        // Every letter has a picture; text isn't wider than the game's own at this scale.
        float was = 0, now = 0;
        for (const char* c = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789"; *c; ++c) {
            const int i = s.map[int(*c)].bitmap; int lit = 0;
            for (int y = 0; y < r.line; ++y) for (int x = 0; x < r.chars[i].w; ++x) lit += r.alpha[size_t(r.chars[i].y + y) * r.width + r.chars[i].x + x] > 100;
            if (lit < 8 * scale) { std::printf("%s: no picture for %c\n", name, *c); return 1; }
            was += s.chars[i].w * scale; now += r.chars[i].w;
        }
        std::printf("%s x%.2f: %d of %d redrawn, sheet %dx%d, letters %.0f%% as wide.\n", name, scale, r.redrawn, count, r.width, r.height, 100 * now / was);
        // Text is sized height/540 but the menus are laid out width/512, so on a 5:4 screen, the
        // narrowest, letters may be 1.25 * 540 / 512 = 1.318 times as wide and still fit as before.
        // Screens under 800 lines are 4:3 or wider, and rounding to whole pixels counts for more: 1.406.
        CHECK(now < was * (scale < 1.4f ? 1.406f : 1.318f));
        if (scale == 4.f) {
            // v0.1.151: the credit under the menu keeps its capitals ("ExTra").
            const std::string label = "beta v0.9.18" " - made by ExTra";
            for (const char* pair : { "eE", "xX", "tT", "rR", "aA", "mM", "dD", "bB", "yY" })
                CHECK(s.map[int(pair[0])].bitmap != s.map[int(pair[1])].bitmap);
            int wide = 0;
            for (char c : label) wide += r.chars[s.map[int(c)].bitmap].w;
            // The game centres this line without clipping. At 540 lines a 5:4 screen, the narrowest, is 675 wide.
            std::printf("%s: the version line is %.0f of 675 wide.\n", name, wide / scale);
            CHECK(wide / scale < 675 / 2.f);
            std::vector<uint8_t> px(size_t(wide) * r.line * 4, 20);
            int at = 0;
            for (char c : label) {
                const auto& g = r.chars[s.map[int(c)].bitmap];
                for (int y = 0; y < r.line; ++y) for (int x = 0; x < g.w; ++x) for (int k = 0; k < 3; ++k)
                    px[(size_t(y) * wide + at + x) * 4 + k] = (std::max)(uint8_t(20), r.alpha[size_t(g.y + y) * r.width + g.x + x]);
                at += g.w;
            }
            BITMAPFILEHEADER f{}; BITMAPINFOHEADER b{}; b.biSize = sizeof b; b.biWidth = wide; b.biHeight = -r.line; b.biPlanes = 1; b.biBitCount = 32;
            f.bfType = 0x4D42; f.bfOffBits = sizeof f + sizeof b; f.bfSize = DWORD(f.bfOffBits + px.size()); FILE* o = nullptr;
            if (!fopen_s(&o, (std::string("build\\label-") + name + ".bmp").c_str(), "wb") && o) { fwrite(&f, sizeof f, 1, o); fwrite(&b, sizeof b, 1, o); fwrite(px.data(), 1, px.size(), o); fclose(o); }
        }
        if (bmp && scale == 4.f) {
            std::vector<uint8_t> px(size_t(r.width) * r.height * 4);
            for (size_t i = 0; i < r.alpha.size(); ++i) for (int k = 0; k < 3; ++k) px[i * 4 + k] = (std::max)(uint8_t(30), r.alpha[i]);
            BITMAPFILEHEADER f{}; BITMAPINFOHEADER b{}; b.biSize = sizeof b; b.biWidth = r.width; b.biHeight = -r.height; b.biPlanes = 1; b.biBitCount = 32;
            f.bfType = 0x4D42; f.bfOffBits = sizeof f + sizeof b; f.bfSize = DWORD(f.bfOffBits + px.size()); FILE* o = nullptr;
            if (!fopen_s(&o, bmp, "wb") && o) { fwrite(&f, sizeof f, 1, o); fwrite(&b, sizeof b, 1, o); fwrite(px.data(), 1, px.size(), o); fclose(o); }
        }
    }
    return 0;
}int main(int argc, char** argv)
{
    if (argc < 2) return 1;
    if (Run(argv[1], "UI_A51FONTLARGE", 220, 24, 256, argc > 2 ? argv[2] : nullptr) ||
        Run(argv[1], "UI_A51FONTLEGAL", 208, 17, 128, argc > 3 ? argv[3] : nullptr)) return 1;
    std::puts("PASS: every menu letter has a clean picture at each size.");
    return 0;
}
