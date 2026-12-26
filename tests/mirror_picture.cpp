// The desktop picture: round things in the eye's view are round in the window, nothing black at
// the edges, and both game frames show the left eye. Uses the game's DXVK, never starts the game.
#include "../src/mirror_picture.hpp"
#include <cstdio>
#include <cstdint>
#include <vector>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { std::printf("FAIL line %d: %s\n", __LINE__, #x); ++failures; } } while (0)

// The user's headset (vr_mod.log, Dec 25): left eye L -54 R 40 U 42 D -54 degrees.
static const float kL = std::tan(54.f / 57.29578f), kR = std::tan(40.f / 57.29578f),
                   kU = std::tan(42.f / 57.29578f), kD = std::tan(54.f / 57.29578f);
static const float kSpan[2] = { kL + kR, kU + kD }, kCentre[2] = { kL / (kL + kR), kU / (kU + kD) };
constexpr UINT W = 3840, H = 2160;

static float Shape(const RECT& r, UINT w, UINT h)   // the part's true width / height
{
    return (float(r.right - r.left) / w * kSpan[0]) / (float(r.bottom - r.top) / h * kSpan[1]);
}

int wmain(int argc, wchar_t** argv)
{
    using namespace vr::mirror_picture;
    for (const float aspect : { 16.f / 9, 16.f / 10, 21.f / 9, 4.f / 3, 9.f / 16 })
    {
        const RECT r = Crop(W, H, kCentre, kSpan, aspect);
        CHECK(r.left >= 0 && r.top >= 0 && r.right <= LONG(W) && r.bottom <= LONG(H) && r.right > r.left && r.bottom > r.top);
        CHECK(std::fabs(Shape(r, W, H) / aspect - 1.f) < .003f);
        CHECK(r.right - r.left == LONG(W) || r.bottom - r.top == LONG(H));   // the largest possible
    }
    const RECT wide = Crop(W, H, kCentre, kSpan, 16.f / 9);
    std::printf("16:9 part of the eye image: %ld,%ld to %ld,%ld\n", wide.left, wide.top, wide.right, wide.bottom);
    CHECK(wide.left == 0 && wide.right == LONG(W));
    CHECK(std::fabs((wide.top + wide.bottom) * .5f - kCentre[1] * H) < 1.5f);    // level with the view
    const float low[2] = { .5f, 1.f }, bad[2] = { 0.f, 0.f };
    CHECK(Crop(W, H, low, kSpan, 16.f / 9).bottom == LONG(H));                     // stays inside the image
    const RECT whole = Crop(W, H, kCentre, bad, 16.f / 9);
    CHECK(whole.left == 0 && whole.top == 0 && whole.right == LONG(W) && whole.bottom == LONG(H));

    HMODULE dxvk = argc > 1 ? LoadLibraryW(argv[1]) : nullptr;
    auto create = dxvk ? reinterpret_cast<IDirect3D9*(WINAPI*)(UINT)>(GetProcAddress(dxvk, "Direct3DCreate9")) : nullptr;
    IDirect3D9* api = create ? create(D3D_SDK_VERSION) : nullptr;
    CHECK(api != nullptr);
    if (!api) return 1;
    HWND window = CreateWindowW(L"STATIC", L"Picture check", WS_POPUP, 0, 0, 320, 180, nullptr, nullptr, nullptr, nullptr);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.hDeviceWindow = window;
    pp.BackBufferWidth = W; pp.BackBufferHeight = H; pp.BackBufferFormat = D3DFMT_A8R8G8B8; pp.BackBufferCount = 1;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    IDirect3DDevice9* d = nullptr;
    CHECK(SUCCEEDED(api->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d)));
    if (!d) return 1;
    IDirect3DSurface9 *back = nullptr, *memory = nullptr, *eye = nullptr;
    CHECK(SUCCEEDED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)));
    CHECK(SUCCEEDED(d->CreateOffscreenPlainSurface(W, H, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &memory, nullptr)));
    CHECK(SUCCEEDED(d->CreateRenderTarget(W, H, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &eye, nullptr)));

    // The left eye: green, with a white ball straight ahead that is round to the eye.
    D3DLOCKED_RECT lock{};
    CHECK(SUCCEEDED(memory->LockRect(&lock, nullptr, 0)));
    constexpr float kBall = .25f;
    for (UINT y = 0; y < H; ++y)
        for (UINT x = 0; x < W; ++x)
        {
            const float tx = ((x + .5f) / W - kCentre[0]) * kSpan[0], ty = ((y + .5f) / H - kCentre[1]) * kSpan[1];
            reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(lock.pBits) + size_t(y) * lock.Pitch)[x] =
                tx * tx + ty * ty < kBall * kBall ? 0xFFFFFFFF : 0xFF008000;
        }
    memory->UnlockRect();
    CHECK(SUCCEEDED(d->UpdateSurface(memory, nullptr, eye, nullptr)));

    struct Seen { float width, height, x, y; int other; };
    auto look = [&] {   // the ball in the back buffer, as fractions of the window
        Seen s{}; long l = W, r = -1, t = H, b = -1;
        CHECK(SUCCEEDED(d->GetRenderTargetData(back, memory)));
        CHECK(SUCCEEDED(memory->LockRect(&lock, nullptr, D3DLOCK_READONLY)));
        for (long y = 0; y < long(H); ++y)
            for (long x = 0; x < long(W); ++x)
            {
                const uint32_t p = reinterpret_cast<uint32_t*>(static_cast<uint8_t*>(lock.pBits) + size_t(y) * lock.Pitch)[x];
                if ((p & 0xFF) > 128) { l = (std::min)(l, x); r = (std::max)(r, x); t = (std::min)(t, y); b = (std::max)(b, y); }
                if (((p >> 8) & 0xFF) < 100) ++s.other;   // neither the ball nor the green: black, or the right eye
            }
        memory->UnlockRect();
        s.width = float(r - l + 1) / W; s.height = float(b - t + 1) / H; s.x = (l + r) * .5f / W; s.y = (t + b) * .5f / H;
        return s;
    };

    Mirror mirror;
    for (const float aspect : { 16.f / 9, 16.f / 10, 21.f / 9 })
    {
        d->StretchRect(eye, nullptr, back, nullptr, D3DTEXF_NONE);
        const Seen before = look();
        CHECK(mirror.Show(d, 0, kCentre, kSpan, aspect));
        const Seen left = look();
        CHECK(SUCCEEDED(d->Present(nullptr, nullptr, nullptr, nullptr)));
        d->ColorFill(back, nullptr, 0xFFFF0000);                 // the right eye's frame
        CHECK(mirror.Show(d, 1, nullptr, nullptr, aspect));
        const Seen right = look();
        CHECK(SUCCEEDED(d->Present(nullptr, nullptr, nullptr, nullptr)));
        std::printf("Window %.2f:1, a round ball is %.3f times too wide (was %.3f).\n", aspect,
                    left.width / left.height * aspect, before.width / before.height * aspect);
        CHECK(std::fabs(left.width / left.height * aspect - 1.f) < .01f);
        CHECK(left.other == 0 && right.other == 0);              // no black border, no right eye
        CHECK(std::fabs(left.y - .5f) < .002f);
        CHECK(std::fabs(left.width - right.width) < .001f && std::fabs(left.height - right.height) < .001f);
    }
    // Cutscenes already have the screen's shape: shown whole. Menus: left alone.
    d->StretchRect(eye, nullptr, back, nullptr, D3DTEXF_NONE);
    const Seen film = look();
    CHECK(mirror.Show(d, 0, nullptr, nullptr, 16.f / 9));
    const Seen after = look();
    CHECK(film.width == after.width && film.height == after.height);
    d->ColorFill(back, nullptr, 0xFF008000);
    CHECK(!mirror.Show(d, -1, kCentre, kSpan, 16.f / 9) && !mirror.Show(d, 1, nullptr, nullptr, 16.f / 9));
    CHECK(look().other == 0 && look().width < 0.f + 1e-6f + 1.f);

    // Cost on the graphics card's queue, both frames of a pair.
    LARGE_INTEGER f, a, b; QueryPerformanceFrequency(&f);
    IDirect3DQuery9* query = nullptr; d->CreateQuery(D3DQUERYTYPE_EVENT, &query);
    auto finish = [&] { if (query) { query->Issue(D3DISSUE_END); while (query->GetData(nullptr, 0, D3DGETDATA_FLUSH) == S_FALSE) YieldProcessor(); } };
    finish(); QueryPerformanceCounter(&a);
    for (int i = 0; i < 200; ++i) { mirror.Show(d, 0, kCentre, kSpan, 16.f / 9); mirror.Show(d, 1, nullptr, nullptr, 16.f / 9); }
    finish(); QueryPerformanceCounter(&b);
    std::printf("Cost: %.3f ms per headset frame.\n", 1000. * double(b.QuadPart - a.QuadPart) / double(f.QuadPart) / 200);

    if (query) query->Release();
    mirror.Release(); eye->Release(); memory->Release(); back->Release();
    CHECK(SUCCEEDED(d->Reset(&pp)));                              // nothing of ours is left in the way
    d->Release(); api->Release(); DestroyWindow(window);
    std::printf(failures ? "%d picture checks failed\n" : "PASS: the desktop picture has the right shape, no borders and no flicker.\n", failures);
    return failures != 0;
}
