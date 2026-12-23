// The shield before the second generator (ASCEND3), drawn by the production code on a
// hidden Direct3D 9 surface. Saves pictures for a look by eye.
#include "../src/energy_door.cpp"
#include "../src/mission_focus.hpp"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <vector>
#define CHECK(e) do { if (!(e)) { std::printf("Failed at %d: %s\n", __LINE__, #e); std::exit(1); } } while (0)
#define OK(e) CHECK(SUCCEEDED(e))

static bool g_present = true;
// Stand-ins for the game objects: vtable, then position at +40h and "active" at +168h.
struct Fake { void** table; unsigned char rest[0x1FC]; };
alignas(16) static Fake g_door, g_terminal, g_sound, g_lower;
static bool g_objects = false, g_lowerAlive = true;
static int g_sounds = 0, g_destroyed = 0;
static unsigned long long g_lastDestroyed = 0;
static void __fastcall FakeMove(uintptr_t o, void*, const float* p) { std::memcpy(reinterpret_cast<void*>(o + 0x40), p, 12); }
static void __fastcall FakeActivate(uintptr_t, void*, int on) { if (on) ++g_sounds; }
static void __fastcall FakeDestroy(uintptr_t, void*, unsigned long long guid, int) { ++g_destroyed; g_lastDestroyed = guid; }
static long long g_time = 5000000000;
static float g_head[3];
static float g_eyeShift = 0;
constexpr int W = 960, H = 960;
namespace vr {
void LogWrite(LogLevel, const char* fmt, ...) { va_list a; va_start(a, fmt); std::vprintf(fmt, a); va_end(a); std::puts(""); }
namespace xr { long long DisplayTimeNs() { return g_time; } }
namespace gamestate {
bool StaticObjectAt(uint64_t guid, const float at[3])
{
    if (g_objects)
    {
        const auto* p = reinterpret_cast<const float*>(reinterpret_cast<uintptr_t>(&g_door) + 0x40);
        return guid == 0xA91CA89D82F97001ull && p[0] == at[0] && p[1] == at[1] && p[2] == at[2];
    }
    return g_present && guid == 0xA91CA89D82F97001ull && at[0] == 10275.f && at[1] == -11900.f && at[2] == -31250.f;
}
bool GetScanObjectBounds(unsigned long long guid, LoreBox& b)
{
    b.object = 0;
    if (g_objects)
        b.object = guid == 0xA91CA89D82F97001ull ? uintptr_t(&g_door) : guid == 0xA91CA95D83128800ull ? uintptr_t(&g_terminal) :
                   guid == 0x25AE555DC8454000ull ? uintptr_t(&g_sound) : guid == 0xA91CA95D83206000ull && g_lowerAlive ? uintptr_t(&g_lower) : 0;
    if (g_objects && !b.object) return false;
    b.min[0] = 10278; b.max[0] = 10320; b.min[1] = -12101; b.max[1] = -11699; b.min[2] = -31474; b.max[2] = -31026;
    return true;
}
}
namespace stereo {
// Looking along +X. View space: +X left, +Y up, +Z forward, as the engine has it.
bool GetWorldEye(D3DMATRIX* v, D3DMATRIX* p)
{
    *v = {}; *p = {};
    v->_13 = 1; v->_22 = 1; v->_31 = -1; v->_44 = 1;          // forward = +X, left = -Z
    v->_41 = g_head[2] + g_eyeShift; v->_42 = -g_head[1]; v->_43 = -g_head[0];
    const float n = 10, f = 8000, q = f / (f - n);
    p->_11 = -1; p->_22 = 1; p->_33 = q; p->_43 = -q * n; p->_34 = 1;
    return true;
}
bool GetHeadWorld(float h[3], float (*)[3]) { for (int i = 0; i < 3; ++i) h[i] = g_head[i]; return true; }
}
}
using Microsoft::WRL::ComPtr;

int main()
{
    const auto wnd = CreateWindowW(L"STATIC", L"Energy door check", WS_POPUP, 0, 0, W, H, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    ComPtr<IDirect3D9> api; api.Attach(Direct3DCreate9(D3D_SDK_VERSION)); CHECK(wnd && api);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.hDeviceWindow = wnd; pp.BackBufferWidth = W; pp.BackBufferHeight = H;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8; pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D24S8;
    ComPtr<IDirect3DDevice9> d;
    HRESULT made = api->CreateDevice(0, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d);
    if (FAILED(made))
    {
        const auto dxvk = LoadLibraryW(L"..\\Area 51 Game\\AREA-51\\d3d9_dxvk.dll");
        const auto create = dxvk ? reinterpret_cast<IDirect3D9*(WINAPI*)(UINT)>(GetProcAddress(dxvk, "Direct3DCreate9")) : nullptr;
        CHECK(create); api.Reset(); api.Attach(create(D3D_SDK_VERSION)); CHECK(api);
        OK(api->CreateDevice(0, D3DDEVTYPE_HAL, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d));
        std::puts("Using the game's DXVK.");
    }
    ComPtr<IDirect3DSurface9> back, read, depth;
    OK(d->GetRenderTarget(0, &back)); OK(d->GetDepthStencilSurface(&depth));
    OK(d->CreateOffscreenPlainSurface(W, H, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &read, nullptr));
    using Image = std::vector<DWORD>;
    const auto shoot = [&](float z, bool depthOn = true, const char* save = nullptr) {
        OK(d->SetDepthStencilSurface(depth.Get()));
        OK(d->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0xFF26282B, z, 0));
        // A lit panel and dark strips behind the field, to judge how much still shows.
        for (int i = 0; i < 8; ++i) { const D3DRECT r = { i * 120, 0, i * 120 + 60, H }; OK(d->Clear(1, &r, D3DCLEAR_TARGET, 0xFF000000u + 0x151310u * (i + 1), 1, 0)); }
        if (!depthOn) OK(d->SetDepthStencilSurface(nullptr));
        OK(d->SetRenderState(D3DRS_ZENABLE, FALSE)); OK(d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO));
        const D3DVIEWPORT9 vp = { 7, 9, 500, 400, .1f, .9f }; OK(d->SetViewport(&vp));
        vr::energy_door::Draw(d.Get());
        D3DVIEWPORT9 now{}; DWORD v = 0; OK(d->GetViewport(&now)); CHECK(!std::memcmp(&now, &vp, sizeof vp));
        OK(d->GetRenderState(D3DRS_ZENABLE, &v)); CHECK(v == FALSE);
        OK(d->GetRenderState(D3DRS_SRCBLEND, &v)); CHECK(v == D3DBLEND_ZERO);
        ComPtr<IDirect3DPixelShader9> ps; OK(d->GetPixelShader(&ps)); CHECK(!ps);
        const D3DVIEWPORT9 all = { 0, 0, W, H, 0, 1 }; OK(d->SetViewport(&all));
        OK(d->GetRenderTargetData(back.Get(), read.Get()));
        D3DLOCKED_RECT l; OK(read->LockRect(&l, nullptr, D3DLOCK_READONLY));
        Image out(W * H);
        for (int y = 0; y < H; ++y) std::memcpy(&out[y * W], static_cast<BYTE*>(l.pBits) + y * l.Pitch, W * 4);
        OK(read->UnlockRect());
        if (save)
        {
            BITMAPFILEHEADER fh{}; BITMAPINFOHEADER ih{};
            fh.bfType = 0x4D42; fh.bfOffBits = sizeof fh + sizeof ih; fh.bfSize = fh.bfOffBits + W * H * 4;
            ih.biSize = sizeof ih; ih.biWidth = W; ih.biHeight = -H; ih.biPlanes = 1; ih.biBitCount = 32;
            FILE* f = nullptr; CHECK(!fopen_s(&f, save, "wb") && f);
            std::fwrite(&fh, sizeof fh, 1, f); std::fwrite(&ih, sizeof ih, 1, f); std::fwrite(out.data(), 4, out.size(), f); std::fclose(f);
        }
        return out;
    };
    const auto changed = [](const Image& a, const Image& b, int& most, double& mean) {
        size_t n = 0; most = 0; mean = 0;
        for (size_t i = 0; i < a.size(); ++i)
        {
            int m = 0; for (int k = 0; k < 24; k += 8) m = (std::max)(m, std::abs(int(a[i] >> k & 255) - int(b[i] >> k & 255)));
            if (m) { ++n; mean += m; most = (std::max)(most, m); }
        }
        if (n) mean /= double(n);
        return n;
    };
    const auto stand = [](float back) { g_head[0] = 10299.f - back; g_head[1] = -11930.f; g_head[2] = -31250.f; };
    int most; double mean;

    stand(400);
    g_present = false; const auto plain = shoot(1); g_present = true;
    const auto field = shoot(1, true, "build\\energy-door-4m.bmp");
    size_t n = changed(plain, field, most, mean);
    std::printf("4 m: %zu pixels tinted, average change %.1f, most %d of 255\n", n, mean, most);
    CHECK(n > 200000 && n < 240000);                        // the 4 x 4 m opening: 480 pixels square
    CHECK(mean > 5 && mean < 40 && most < 100);             // faint, but there
    g_time += 700000000; const auto later = shoot(1);
    CHECK(changed(field, later, most, mean) > 100000);      // it moves
    g_time += 11111111; const auto next = shoot(1);
    changed(later, next, most, mean);
    std::printf("one 90 Hz frame: average change %.2f, most %d\n", mean, most);
    CHECK(most < 30);                                       // without flicker
    g_eyeShift = 6.4f; const auto other = shoot(1); g_eyeShift = 0;
    CHECK(changed(next, other, most, mean));                // its own place in each eye
    CHECK(changed(plain, shoot(.5f), most, mean) == 0);     // hidden by a wall in front
    CHECK(changed(plain, shoot(1, false), most, mean) == 0);// never drawn without depth
    std::puts("PASS: a faint moving field fills the doorway, behind anything in front of it.");

    stand(4); n = changed(plain, shoot(1, true, "build\\energy-door-touch.bmp"), most, mean);
    CHECK(n == 0);                                          // nearer than anything is drawn
    stand(40); n = changed(plain, shoot(1, true, "build\\energy-door-near.bmp"), most, mean);
    CHECK(n > size_t(W) * H * 95 / 100);                    // it fills the view up close
    stand(1000); shoot(1, true, "build\\energy-door-10m.bmp");
    stand(3900); n = changed(plain, shoot(1), most, mean); CHECK(most < 8);
    stand(4100); CHECK(changed(plain, shoot(1), most, mean) == 0);
    stand(-400); CHECK(changed(plain, shoot(1), most, mean) == 0);   // behind you
    std::puts("PASS: whole up close, gone far away and behind you.");

    stand(400); g_present = false;
    CHECK(changed(plain, shoot(1), most, mean) == 0);
    g_present = true; vr::energy_door::Reset();
    CHECK(changed(plain, shoot(1), most, mean) > 200000);
    std::puts("PASS: it goes with the shield and survives a device reset.");

    {
        using namespace vr::energy_door;
        static void* table[32]{};
        table[0x20 / 4] = reinterpret_cast<void*>(&FakeMove); table[0x3C / 4] = reinterpret_cast<void*>(&FakeActivate);
        for (auto* o : { &g_door, &g_terminal, &g_sound, &g_lower }) o->table = table;
        FakeMove(uintptr_t(&g_door), nullptr, kPlace);
        int& live = *reinterpret_cast<int*>(uintptr_t(&g_terminal) + 0x168);
        destroy = &FakeDestroy; g_objects = true; kept = true; live = 1;
        CHECK(!Toggle());                                       // the first use is the game's own
        DestroyFromTrigger(0, nullptr, 0x1234, 0); CHECK(g_destroyed == 1 && g_lastDestroyed == 0x1234);
        DestroyFromTrigger(0, nullptr, kDoor, 0); DestroyFromTrigger(0, nullptr, kTerminal, 0);
        CHECK(g_destroyed == 1);                                // both kept
        CHECK(!vr::gamestate::StaticObjectAt(kDoor, kPlace) && changed(plain, shoot(1), most, mean) == 0);
        live = 0; KeepTerminalLive(); Sleep(700); KeepTerminalLive(); CHECK(!live); // its own action still runs
        g_lowerAlive = false; KeepTerminalLive(); CHECK(!live); Sleep(700); KeepTerminalLive(); CHECK(live);
        CHECK(Toggle() && vr::gamestate::StaticObjectAt(kDoor, kPlace) && g_sounds == 1);
        Sleep(600); CHECK(changed(plain, shoot(1), most, mean) > 200000);
        CHECK(Toggle() && !vr::gamestate::StaticObjectAt(kDoor, kPlace) && changed(plain, shoot(1), most, mean) == 0);
        CHECK(Toggle() && Toggle() && g_sounds == 4);
        kept = false; CHECK(!Toggle());
        g_objects = false; raisedAt = 0;
        std::puts("PASS: the terminal raises and lowers the shield again and again.");
    }

    const auto& t = vr::mission::doorShield;
    CHECK(!t.circle && !t.ringColor && !t.label && vr::mission::AlienBasePanel(t) && !vr::mission::Lift(t));
    std::puts("PASS: the terminal has the round yellow ring, without text.");
    return 0;
}