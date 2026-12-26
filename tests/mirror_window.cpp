// Stands in for the game: this exe imports the same user32 calls, so the mod's
// redirects land in this exe's import table. With the game's DXVK as argument it
// also draws through a real device.
#include "../src/mirror_window.cpp"
#include <cmath>
#include <cstdio>

namespace vr {
static Config g_test;
const Config& GetConfig() { return g_test; }
void LogWrite(LogLevel, const char*, ...) {}
}

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

// Called through volatile pointers read from the import table, as the game does.
static RECT GameClient(HWND w) { RECT r{}; GetClientRect(w, &r); return r; }
static RECT RealClient(HWND w)
{
    RECT r{};
    reinterpret_cast<decltype(&GetClientRect)>(GetProcAddress(GetModuleHandleA("user32.dll"), "GetClientRect"))(w, &r);
    return r;
}

int wmain(int argc, wchar_t** argv)
{
    using namespace vr;
    mirror_window::UseMonitorPixels();
    RECT r = mirror_window::Fit({ 0, 0, 3840, 2160 }, 2560, 1440);
    CHECK(r.left == 640 && r.top == 360 && r.right == 3200 && r.bottom == 1800);
    r = mirror_window::Fit({ -1920, 0, 0, 1080 }, 2560, 1440);   // smaller second monitor
    CHECK(r.left == -1600 && r.top == 180 && r.right == -320 && r.bottom == 900);   // 1280x720, centred
    r = mirror_window::Fit({ 0, 0, 1920, 1080 }, 1920, 1080);    // asked for exactly: fills it
    CHECK(r.left == 0 && r.top == 0 && r.right == 1920 && r.bottom == 1080);
    r = mirror_window::Fit({ 0, 0, 1920, 1200 }, 2560, 1440);    // 16:10 keeps the picture's shape
    CHECK(r.left == 320 && r.top == 240 && r.right == 1600 && r.bottom == 960);

    // Automatic: two thirds of any monitor, in the picture's shape.
    auto automatic = [](RECT monitor, int left, int top, int w, int h) {
        const RECT a = mirror_window::Automatic(monitor, 3840, 2160);
        return a.left == left && a.top == top && a.right - a.left == w && a.bottom - a.top == h;
    };
    CHECK(automatic({ 0, 0, 1920, 1080 }, 320, 180, 1280, 720));
    CHECK(automatic({ 0, 0, 2560, 1440 }, 426, 240, 1707, 960));
    CHECK(automatic({ 0, 0, 3840, 2160 }, 640, 360, 2560, 1440));
    CHECK(automatic({ 0, 0, 3440, 1440 }, 866, 240, 1707, 960));      // ultrawide
    CHECK(automatic({ 0, 0, 1080, 1920 }, 180, 757, 720, 405));       // upright monitor

    WNDCLASSA wc{}; wc.lpfnWndProc = DefWindowProcA; wc.lpszClassName = "MirrorTest"; wc.hInstance = GetModuleHandleW(nullptr);
    RegisterClassA(&wc);
    HWND w = CreateWindowExA(0, "MirrorTest", "Mirror test", WS_OVERLAPPEDWINDOW, 10, 10, 640, 480, nullptr, nullptr, wc.hInstance, nullptr);
    CHECK(w != nullptr);
    D3DPRESENT_PARAMETERS pp{};
    pp.BackBufferWidth = 3840; pp.BackBufferHeight = 2160; pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    pp.BackBufferCount = 1; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.hDeviceWindow = w; pp.FullScreen_RefreshRateInHz = 60;

    CHECK(g_test.mirrorWindow == 2);   // fills the monitor by default, for recording (user, Dec 25)
    // Off: nothing changes.
    g_test.mirrorWindow = 0;
    auto q = mirror_window::Begin(w, &pp);
    CHECK(!q.changed && !pp.Windowed && pp.FullScreen_RefreshRateInHz == 60);

    g_test.mirrorWindow = 1;
    q = mirror_window::Begin(w, &pp);
    CHECK(q.changed && pp.Windowed && pp.FullScreen_RefreshRateInHz == 0);
    CHECK(pp.BackBufferWidth == 3840 && pp.BackBufferHeight == 2160);
    MONITORINFO mi{ sizeof(mi) };
    GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTOPRIMARY), &mi);
    CHECK(g_test.mirrorWidth == 0 && g_test.mirrorHeight == 0);   // automatic by default
    const RECT automaticSize = mirror_window::Automatic(mi.rcMonitor, 3840, 2160);
    RECT want = automaticSize;
    auto placed = [&] {
        RECT have{}; GetWindowRect(w, &have);
        const RECT real = RealClient(w), game = GameClient(w);
        CHECK(EqualRect(&have, &want));
        CHECK(real.right == want.right - want.left && real.bottom == want.bottom - want.top);   // no border
        CHECK(game.right == 3840 && game.bottom == 2160);                                        // the game's view
        CHECK(!(GetWindowLongW(w, GWL_STYLE) & WS_CAPTION));
    };
    placed();

    if (argc > 1)
    {
        HMODULE dxvk = LoadLibraryW(argv[1]);
        auto create = dxvk ? reinterpret_cast<IDirect3D9*(WINAPI*)(UINT)>(GetProcAddress(dxvk, "Direct3DCreate9")) : nullptr;
        IDirect3D9* d3d = create ? create(D3D_SDK_VERSION) : nullptr;
        IDirect3DDevice9* device = nullptr;
        CHECK(d3d != nullptr);
        if (d3d) CHECK(SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, w, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &device)));
        if (device)
        {
            auto frame = [&](UINT width, UINT height) {
                IDirect3DSurface9* back = nullptr; D3DSURFACE_DESC desc{};
                CHECK(SUCCEEDED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)));
                if (back) { back->GetDesc(&desc); back->Release(); }
                CHECK(desc.Width == width && desc.Height == height);   // full render size
                for (int i = 0; i < 5; ++i) {
                    device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF204060, 1.f, 0);
                    CHECK(SUCCEEDED(device->Present(nullptr, nullptr, nullptr, nullptr)));
                }
            };
            frame(3840, 2160); placed();
            // DESKTOP VIEW while playing: full screen, back, and a size from the ini. The picture stays 3840x2160.
            auto change = [&](int mode, int width, int height, RECT size) {
                g_test.mirrorWindow = mode; g_test.mirrorWidth = width; g_test.mirrorHeight = height; want = size;
                CHECK(mirror_window::Refresh());
                mirror_window::OnPresent(); placed(); frame(3840, 2160); placed();
            };
            change(2, 0, 0, mi.rcMonitor);
            change(1, 0, 0, automaticSize);
            change(1, 800, 450, mirror_window::Fit(mi.rcMonitor, 800, 450));
            change(1, 0, 0, automaticSize);
            // The desktop changes its resolution during play: the window follows by itself, the picture stays.
            static RECT desktop;
            auto follow = [&](RECT monitor, int mode, RECT size) {
                desktop = monitor; g_test.mirrorWindow = mode; mirror_window::g_monitor = [] { return desktop; };
                mirror_window::g_followNext = GetTickCount(); want = size;
                mirror_window::OnPresent(); placed(); frame(3840, 2160); placed();
                CHECK(std::fabs(mirror_window::Aspect() - float(want.right - want.left) / (want.bottom - want.top)) < .001f);
            };
            follow({ 0, 0, 1280, 720 }, 1, { 213, 120, 1066, 600 });
            follow({ 0, 0, 1280, 720 }, 2, { 0, 0, 1280, 720 });
            follow({ 0, 0, 1280, 800 }, 2, { 0, 0, 1280, 800 });
            mirror_window::g_monitor = &mirror_window::RealMonitor;
            follow(mi.rcMonitor, 1, automaticSize);
            // The user moved it (Windows shortcuts): it is left there until the desktop changes.
            reinterpret_cast<decltype(&SetWindowPos)>(GetProcAddress(GetModuleHandleA("user32.dll"), "SetWindowPos"))(w, nullptr, 5, 5, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
            mirror_window::g_followNext = GetTickCount(); mirror_window::OnPresent();
            { RECT moved{}; GetWindowRect(w, &moved); CHECK(moved.left == 5 && moved.top == 5); }
            mirror_window::End(q, &pp);
            q = mirror_window::Begin(w, &pp);
            CHECK(SUCCEEDED(device->Reset(&pp)));
            frame(3840, 2160); placed();
            device->Release();
        }
        if (d3d) d3d->Release();
    }
    mirror_window::End(q, &pp);
    CHECK(!pp.Windowed && pp.FullScreen_RefreshRateInHz == 60);

    // What the game does after CreateDevice (6300C4) and on a mode change (630BC0).
    MoveWindow(w, 0, 0, 5000, 3000, TRUE);                     placed();
    SetWindowPos(w, HWND_NOTOPMOST, 0, 0, 640, 480, SWP_SHOWWINDOW); placed();
    SetWindowLongA(w, GWL_STYLE, WS_OVERLAPPEDWINDOW);         placed();
    ShowWindow(w, SW_MAXIMIZE);
    mirror_window::OnPresent();                                placed();

    // A new resolution: the game sees it, the window stays.
    pp.BackBufferWidth = 2880; pp.BackBufferHeight = 1620;
    q = mirror_window::Begin(w, &pp);
    CHECK(GameClient(w).right == 2880 && GameClient(w).bottom == 1620);
    mirror_window::End(q, &pp);

    // The game's own windowed mode is left alone.
    pp.Windowed = TRUE;
    q = mirror_window::Begin(w, &pp);
    CHECK(!q.changed && pp.Windowed && !mirror_window::Refresh() && mirror_window::Aspect() == 0.f);   // nothing to change live
    MoveWindow(w, 20, 20, 700, 500, TRUE);
    RECT have{}; GetWindowRect(w, &have);
    CHECK(have.left == 20 && have.right == 720);
    const RECT a = GameClient(w), b = RealClient(w);
    CHECK(EqualRect(&a, &b));
    DestroyWindow(w);
    std::printf(failures ? "%d mirror window checks failed\n" : "Mirror window checks passed\n", failures);
    return failures != 0;
}
