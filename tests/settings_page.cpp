// Renders every VR SETTINGS tab with the real drawing code and drives it with the real
// input code: nothing reaches past the panel's side edges, and every setting can be
// reached and changed. Usage: settings_page [background.bmp out-prefix]
#include "../src/smooth_text.cpp"
#include "../src/vr_settings.cpp"
#include <set>
#include <string>
#include <vector>
namespace vr {
void LogWrite(LogLevel, const char*, ...) {}
const char* const kPitchGunLabels[kPitchGuns] = { "PISTOL", "PISTOL", "PISTOL", "PISTOL", "PISTOL" };
static Config testConfig{};
static int saves = 0;
const Config& GetConfig() { return testConfig; }
Config& MutableConfig() { return testConfig; }
void SaveConfigValue(const wchar_t*, float) { ++saves; }
void SaveWeaponPitch(int) { ++saves; }
int PitchGunIndex(const char*) { return -1; }
namespace gamestate { bool Valid() { return false; } const char* CurrentWeaponType() { return ""; } }
namespace comfort { float ReadResolutionScale() { return 1; } bool WriteResolutionScale(float) { ++saves; return true; } }
static bool windowLive = true;
namespace mirror_window { bool Refresh() { return windowLive; } }
namespace vr_menu { void PlayMenuSound(const char*) {} }
static bool steamVr = false;
namespace xr { bool IsSteamVR() { return steamVr; } bool IsMenuMode() { return true; } void PulseClick() {} void LockEyeHeight(const char*) {} }
}
using namespace vr;
using namespace vr::vr_settings;
#define CHECK(c) do { if (!(c)) { std::printf("Failed at line %d: %s\n", __LINE__, #c); return 1; } } while (0)
static void Send(xr::ControllerInput c) { HandleInput(c, true); HandleInput(xr::ControllerInput{}, true); }
static void Click(float u, float v) { xr::ControllerInput c{}; c.pointerOnScreen = true; c.u = u; c.v = v; xr::ControllerInput aim = c; HandleInput(aim, true); c.click = true; Send(c); }
static void Stick(float x, float y) { xr::ControllerInput c{}; c.stickX = x; c.stickY = y; Send(c); }
static void Press() { xr::ControllerInput c{}; c.confirm = true; Send(c); }

static int Input()
{
    std::set<int> listed;
    for (int t = 0; t < kTabCount; ++t)
        for (int r = 0; r < kTabRows[t]; ++r) CHECK(kTabItems[t][r] >= 0 && listed.insert(kTabItems[t][r]).second);
    CHECK(int(listed.size()) == kItemCount);
    Open(); CHECK(IsOpen());
    HandleInput(*std::make_unique<xr::ControllerInput>(), true);
    CHECK(g_open && g_tab == kComfort && g_focus == 1);
    testConfig.snapTurnDegrees = 45; testConfig.snapAngle = 45; testConfig.gunCrosshair = true; testConfig.hudPosition = 0;
    // The trigger on each tab, then on each row's control: only that setting changes.
    for (int t = 0; t < kTabCount; ++t) {
        Click((kTabs[t].l + kTabs[t].r) / 2, (kTabs[t].t + kTabs[t].b) / 2);
        CHECK(g_tab == t && g_focus == 0);
        for (int r = 0; r < kTabRows[t]; ++r) {
            const int item = kTabItems[t][r];
            const Item& it = kItems[item];
            if (it.off()) continue;
            const Rect w = Widget(item); const int before = it.get();
            Click(before ? w.l + .02f : w.r - .02f, (w.t + w.b) / 2);
            CHECK(g_focus == r + 1);
            if (it.kind == Kind::Slider) {            // selected, moved with the stick, let go
                CHECK(g_editItem == item);
                Stick(before ? -1.f : 1.f, 0); CHECK(it.get() != before); Press(); CHECK(g_editItem == -1);
            } else if (it.kind == Kind::Dropdown) {   // opens, the stick picks, A takes it
                CHECK(g_dropOpen == item);
                Stick(0, -1); Press(); CHECK(g_dropOpen == -1 && it.get() != before);
            } else { if (it.get() == before) std::printf("%s stays %d\n", it.label, before); CHECK(it.get() != before); }
            if (item == 0) { testConfig.snapTurnDegrees = 45; }
            if (item == 12) testConfig.hudPosition = 0;
            if (item == 15) testConfig.gunCrosshair = true;
        }
    }
    CHECK(saves > 15);
    // DESKTOP VIEW: window <-> borderless full screen, live; after real fullscreen it asks for a restart.
    {
        const Item& view = kItems[20];
        CHECK(!std::strcmp(view.label, "DESKTOP VIEW") && TabOf(20) == kDisplay);
        testConfig.mirrorWindow = 1; g_viewChanged = false;
        Changed(20, 1); CHECK(testConfig.mirrorWindow == 2 && view.get() == 1 && !g_viewChanged);
        Changed(20, 0); CHECK(testConfig.mirrorWindow == 1 && view.get() == 0 && !g_viewChanged);
        testConfig.mirrorWindow = 0; windowLive = false; CHECK(view.get() == 1);
        Changed(20, 0); CHECK(testConfig.mirrorWindow == 1 && g_viewChanged);
        windowLive = true; g_viewChanged = false;
    }
    // Rows never overlap, and stay inside the content area.
    for (int t = 0; t < kTabCount; ++t)
        for (int r = 0; r < kTabRows[t]; ++r) {
            const Rect row = RowRect(kTabItems[t][r]), w = Widget(kTabItems[t][r]);
            CHECK(w.t >= row.t && w.b <= row.b && row.b <= kContentB + 1e-4f);
            if (r) CHECK(row.t >= RowRect(kTabItems[t][r - 1]).b - 1e-4f);
        }
    // The stick alone walks down every row to DONE and around again; the tabs wrap both ways.
    for (int t = 0; t < kTabCount; ++t) {
        PreviewState(t, 0, false);
        for (int r = 0; r <= kTabRows[t]; ++r) { Stick(0, -1); CHECK(g_focus == r + 1); }
        CHECK(g_focus == DoneFocus());
        Stick(0, -1); CHECK(g_focus == 0);
        Stick(1, 0); CHECK(g_tab == (t + 1) % kTabCount && g_focus == 0);
        Stick(-1, 0); CHECK(g_tab == t);
        Press(); CHECK(g_tab == (t + 1) % kTabCount);
    }
    PreviewState(kWeapons, 0, false); Stick(0, 1); CHECK(g_focus == DoneFocus()); Press(); CHECK(!g_open);
    PreviewState(kControls, 0, false); Click((kDone.l + kDone.r) / 2, (kDone.t + kDone.b) / 2); CHECK(!g_open);
    return 0;
}

int main(int argc, char** argv)
{
    testConfig.snapTurnDegrees = 45; testConfig.snapAngle = 45; testConfig.gunCrosshair = true;
    const int sizes[][2] = { {3840,2160}, {2560,1440}, {1920,1080}, {1600,1200}, {1280,720} };
    std::vector<uint8_t> back; int bw = 0, bh = 0, bp = 0;
    if (argc > 2) {
        HBITMAP b = static_cast<HBITMAP>(LoadImageA(nullptr, argv[1], IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE | LR_CREATEDIBSECTION));
        DIBSECTION d{}; CHECK(b && GetObjectA(b, sizeof d, &d));
        bw = d.dsBm.bmWidth; bh = d.dsBm.bmHeight; bp = d.dsBm.bmBitsPixel / 8; back.resize(size_t(d.dsBm.bmWidthBytes) * bh);
        for (int y = 0; y < bh; ++y) memcpy(&back[size_t(d.dsBm.bmWidthBytes) * y], static_cast<uint8_t*>(d.dsBm.bmBits) + size_t(d.dsBm.bmWidthBytes) * (d.dsBmih.biHeight > 0 ? bh - 1 - y : y), d.dsBm.bmWidthBytes);
    }
    int failed = 0;
    for (const bool steam : { true, false }) for (const auto& size : sizes) for (int tab = 0; tab < kTabCount; ++tab) {
        steamVr = steam;
        const int w = size[0], h = size[1];
        std::vector<uint8_t> image(size_t(w) * h * 4, 0);
        const bool picture = argc > 2 && w == 3840;
        if (picture) for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x)
            memcpy(&image[(size_t(y) * w + x) * 4], &back[(back.size() / bh) * (y * bh / h) + size_t(x * bw / w) * bp], 3);
        g_resChanged = tab == kDisplay;
        PreviewState(tab, tab == kWeapons ? 4 : 1, tab == kWeapons);
        const DWORD t0 = GetTickCount();
        Draw(image.data(), w * 4, w, h);
        const DWORD ms = GetTickCount() - t0;
        if (picture) {
            BITMAPFILEHEADER f{}; BITMAPINFOHEADER i{};
            i.biSize = sizeof i; i.biWidth = w; i.biHeight = -h; i.biPlanes = 1; i.biBitCount = 32;
            f.bfType = 0x4D42; f.bfOffBits = sizeof f + sizeof i; f.bfSize = DWORD(f.bfOffBits + image.size());
            FILE* out = nullptr;
            if (!fopen_s(&out, (std::string(argv[2]) + kTabNames[tab] + ".bmp").c_str(), "wb") && out) { fwrite(&f, sizeof f, 1, out); fwrite(&i, sizeof i, 1, out); fwrite(image.data(), 1, image.size(), out); fclose(out); }
            std::printf("%s drawn in %lu ms.\n", kTabNames[tab], ms);
            continue;
        }
        // Outside the panel nothing may be drawn; inside, bright pixels keep a clear margin.
        const Rect p = kPanel;
        const int l = int(p.l * w), r = int(p.r * w), edge = (std::max)(2, int(std::lround(h / 540.f))), margin = edge * 6;
        int outside = 0, close = 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                const uint8_t* q = &image[(size_t(y) * w + x) * 4];
                if (x < l || x >= r || y < int(p.t * h) || y >= int(p.b * h)) outside += q[0] || q[1] || q[2];
                else if ((x >= l + edge && x < l + margin) || (x < r - edge && x >= r - margin)) close += q[1] > 150;
            }
        // Row labels end before their control starts.
        int long_ = 0; Image im{ image.data(), w * 4, w, h };
        for (int i = 0; i < kItemCount; ++i) long_ += ToPx(im, RowRect(i)).l + int(26 * im.U()) + TextWidth(im, kItems[i].label, 34) >= ToPx(im, Widget(i)).l;
        if (outside || close || long_) std::printf("%dx%d %s: %d outside, %d in the margins, %d long labels.\n", w, h, kTabNames[tab], outside, close, long_);
        failed += outside || close || long_;
    }
    g_open = false; g_dropOpen = -1;
    if (Input()) return 1;
    std::puts(failed ? "FAILED: something reaches the panel edge." : "PASS: all four VR SETTINGS tabs fit and every setting works by pointer and stick.");
    return failed != 0;
}
