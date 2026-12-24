// The saved eye pictures on the game's DXVK: right eye, right time, right pixels.
#include "../src/eye_check.cpp"
#include <cstdlib>
#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

int wmain(int argc, wchar_t** argv)
{
    CHECK(argc == 3);
    const std::wstring dir = argv[2];
    HWND window = CreateWindowW(L"STATIC", L"Eye check", WS_POPUP, 0, 0, 320, 180, nullptr, nullptr, nullptr, nullptr);
    HMODULE dxvk = LoadLibraryW(argv[1]);
    CHECK(window && dxvk);
    const auto create = reinterpret_cast<decltype(&Direct3DCreate9)>(GetProcAddress(dxvk, "Direct3DCreate9"));
    IDirect3D9* api = create(D3D_SDK_VERSION);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE; pp.SwapEffect = D3DSWAPEFFECT_COPY; pp.hDeviceWindow = window;
    pp.BackBufferWidth = 3840; pp.BackBufferHeight = 2160; pp.BackBufferFormat = D3DFMT_A8R8G8B8;
    IDirect3DDevice9* d = nullptr;
    CHECK(api && SUCCEEDED(api->CreateDevice(0, D3DDEVTYPE_HAL, window, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d)));

    const auto pixel = [&](int pair, const wchar_t* side, int x, int y) {
        FILE* f = _wfopen((dir + L"\\vr_eye_" + std::to_wstring(pair) + side).c_str(), L"rb");
        CHECK(f);
        uint8_t p[3]{};
        CHECK(!std::fseek(f, 54 + ((1079 - y) * 1920 + x) * 3, SEEK_SET) && std::fread(p, 3, 1, f) == 1);
        std::fclose(f);
        return p[0] | p[1] << 8 | p[2] << 16;
    };
    const auto pair = [&](unsigned now) {
        const D3DRECT top = { 0, 0, 3840, 1080 };
        int done = 0;
        for (int eye = 0; eye < 2; ++eye) {
            d->Clear(0, nullptr, D3DCLEAR_TARGET, eye ? 0xFF102030 : 0xFFA0B0C0, 1.f, 0);
            d->Clear(1, &top, D3DCLEAR_TARGET, 0xFF00FF00, 1.f, 0);
            done = vr::eye_check::AfterEye(d, eye, now, dir);
            CHECK(eye || !done);
        }
        return done;
    };
    unsigned now = 0xFFFFF000u;   // across the clock's wrap
    int saved = 0;
    for (int visit = 0; visit < 6; ++visit) {
        const unsigned start = now;
        for (; now - start < 14000; now += 500) {
            const int done = pair(now);
            const unsigned t = now - start;
            CHECK((done != 0) == ((t == 3000 || t == 12000) && saved < vr::eye_check::kMaxPairs));
            if (done) CHECK(done == ++saved);
        }
        now += 5000;   // a film
    }
    CHECK(saved == 8);
    CHECK(pixel(8, L"_left.bmp", 900, 900) == 0xA0B0C0 && pixel(8, L"_right.bmp", 900, 900) == 0x102030);
    CHECK(pixel(8, L"_left.bmp", 900, 100) == 0x00FF00);
    std::puts("PASS: eye pictures saved 3 and 12 s after play resumes, at most 8 pairs, eyes and rows the right way round.");
    return 0;
}
