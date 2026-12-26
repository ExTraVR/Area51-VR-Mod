// The game's flat HUD parts: on the VR panel while the headset shows the game, not drawn at all
// while it doesn't (headset off), and as the game does it without VR. Never starts the game.
#include "../src/hud_panel.cpp"
#include <cstdio>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

static vr::Config g_test;
static bool g_running, g_menu, g_cinema, g_showing;
namespace vr {
const Config& GetConfig() { return g_test; }
void LogWrite(LogLevel, const char*, ...) {}
namespace xr {
bool IsRunning() { return g_running; }
bool IsMenuMode() { return g_menu; }
bool IsCinemaMode() { return g_cinema; }
bool HudPanelActive() { return g_running && g_showing && !g_menu && !g_cinema; }   // as in xr_session.cpp
void ClearHud() {}
bool UploadHud(IDirect3DDevice9*, IDirect3DSurface9*, IDirect3DSurface9*, int, int) { return true; }
}
namespace gpu_capture { void Reset() {} }
}
extern "C" MH_STATUS WINAPI MH_CreateHook(LPVOID, LPVOID, LPVOID*) { return MH_OK; }
extern "C" MH_STATUS WINAPI MH_EnableHook(LPVOID) { return MH_OK; }

static IDirect3DDevice9* g_dev;
static IDirect3DSurface9* g_back;
static int g_calls, g_onBack;
struct Part { void* vtable; int flags; float x, y; };
static void __fastcall Draw(void*, void*, void*)
{
    ++g_calls;
    IDirect3DSurface9* target = nullptr;
    g_dev->GetRenderTarget(0, &target);
    if (target == g_back) ++g_onBack;
    if (target) target->Release();
}

int wmain(int argc, wchar_t** argv)
{
    HMODULE dxvk = argc > 1 ? LoadLibraryW(argv[1]) : nullptr;
    auto create = dxvk ? reinterpret_cast<IDirect3D9*(WINAPI*)(UINT)>(GetProcAddress(dxvk, "Direct3DCreate9")) : nullptr;
    IDirect3D9* api = create ? create(D3D_SDK_VERSION) : nullptr;
    HWND window = CreateWindowW(L"STATIC", L"HUD check", WS_POPUP, 0, 0, 320, 180, nullptr, nullptr, nullptr, nullptr);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.hDeviceWindow = window;
    pp.BackBufferWidth = 1280; pp.BackBufferHeight = 720; pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    CHECK(api && SUCCEEDED(api->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &g_dev)));
    if (!g_dev) return 1;
    g_dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &g_back);

    Part health{ nullptr, 0, 10.f, 650.f };
    auto draw = [&](bool running, bool showing, bool menu, bool cinema) {
        g_running = running; g_showing = showing; g_menu = menu; g_cinema = cinema;
        g_calls = g_onBack = 0;
        vr::hud_panel::Render(&Draw, &health, nullptr, nullptr);
        CHECK(health.x == 10.f && health.y == 650.f);   // the game's own position is left as it was
    };
    // Without VR the game keeps its own HUD.
    draw(false, false, false, false); CHECK(g_calls == 1 && g_onBack == 1);
    // The headset is off from the start.
    draw(true, false, false, false); CHECK(g_calls == 0);
    // VR gameplay: the panel, never the desktop picture.
    vr::hud_panel::Capture(g_dev, 0);
    draw(true, true, false, false); CHECK(g_calls == 1 && g_onBack == 0);
    // Headset taken off, also when the session ends for it: nothing at the bottom of the window.
    draw(true, false, false, false); CHECK(g_calls == 0);
    draw(false, false, false, false); CHECK(g_calls == 0);
    // Menus and cutscenes (subtitles) as before.
    draw(true, true, true, false); CHECK(g_calls == 1 && g_onBack == 1);
    draw(true, true, false, true); CHECK(g_calls == 1 && g_onBack == 1);
    draw(true, false, false, true); CHECK(g_calls == 1 && g_onBack == 1);
    // Back on: the panel again.
    draw(true, true, false, false); CHECK(g_calls == 1 && g_onBack == 0);

    vr::hud_panel::OnReset();
    g_back->Release(); g_dev->Release(); api->Release(); DestroyWindow(window);
    std::printf(failures ? "%d HUD checks failed\n" : "PASS: the flat HUD is off the desktop picture; the VR panel is unchanged.\n", failures);
    return failures != 0;
}
