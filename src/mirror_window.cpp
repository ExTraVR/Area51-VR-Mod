#include "mirror_window.hpp"

#include "config.hpp"
#include "import_table.hpp"
#include "log.hpp"

#include <algorithm>

namespace vr::mirror_window {
namespace {

HWND g_window = nullptr;
SIZE g_render{};          // the size the game asked for and must keep seeing
bool g_active = false;
bool g_checkOnPresent = false;
RECT g_wanted{};          // where the window was last put
DWORD g_followNext = 0;

// The game takes its render size from the window (d3deng_UpdateDisplayWindow,
// retail 630170 and 630DF0), so a smaller window would shrink the headset image.
// Only A51.exe's own imports are redirected: DXVK still sees the real window.
decltype(&GetClientRect)  o_GetClientRect  = nullptr;
decltype(&MoveWindow)     o_MoveWindow     = nullptr;
decltype(&SetWindowPos)   o_SetWindowPos   = nullptr;
decltype(&SetWindowLongA) o_SetWindowLongA = nullptr;

constexpr LONG kStyle = static_cast<LONG>(WS_POPUP | WS_VISIBLE | WS_SYSMENU);   // the game's own fullscreen style

bool Ours(HWND window) { return g_active && window == g_window; }

RECT RealMonitor()
{
    MONITORINFO info{ sizeof(info) };
    if (!GetMonitorInfoW(MonitorFromWindow(g_window, MONITOR_DEFAULTTOPRIMARY), &info))
        info.rcMonitor = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    return info.rcMonitor;
}
RECT (*g_monitor)() = &RealMonitor;   // tests stand in another one

RECT Wanted()
{
    const RECT monitor = g_monitor();
    const Config& config = GetConfig();
    if (config.mirrorWindow == 2)
        return monitor;
    if (config.mirrorWidth <= 0 || config.mirrorHeight <= 0)
        return Automatic(monitor, g_render.cx, g_render.cy);
    return Fit(monitor, config.mirrorWidth, config.mirrorHeight);
}

void Place(UINT more = 0)
{
    if (GetWindowLongW(g_window, GWL_STYLE) != kStyle)
        SetWindowLongW(g_window, GWL_STYLE, kStyle);
    const RECT r = g_wanted = Wanted();
    o_SetWindowPos(g_window, HWND_NOTOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top,
                   SWP_FRAMECHANGED | SWP_SHOWWINDOW | more);
}

BOOL WINAPI Game_GetClientRect(HWND window, RECT* rect)
{
    if (!Ours(window) || !rect) return o_GetClientRect(window, rect);
    *rect = { 0, 0, g_render.cx, g_render.cy };
    return TRUE;
}

BOOL WINAPI Game_MoveWindow(HWND window, int x, int y, int width, int height, BOOL repaint)
{
    if (!Ours(window)) return o_MoveWindow(window, x, y, width, height, repaint);
    Place();
    return TRUE;
}

BOOL WINAPI Game_SetWindowPos(HWND window, HWND after, int x, int y, int width, int height, UINT flags)
{
    if (!Ours(window)) return o_SetWindowPos(window, after, x, y, width, height, flags);
    Place();
    return TRUE;
}

LONG WINAPI Game_SetWindowLongA(HWND window, int index, LONG value)
{
    if (Ours(window) && index == GWL_STYLE) value = kStyle;
    return o_SetWindowLongA(window, index, value);
}

bool Install()
{
    static int state = 0;   // 0 = not tried, 1 = installed, -1 = failed
    if (state) return state > 0;
    state = -1;
    struct Import { const char* name; void* hook; void** original; void** slot; };
    Import imports[] = {
        { "GetClientRect",  reinterpret_cast<void*>(&Game_GetClientRect),  reinterpret_cast<void**>(&o_GetClientRect),  nullptr },
        { "MoveWindow",     reinterpret_cast<void*>(&Game_MoveWindow),     reinterpret_cast<void**>(&o_MoveWindow),     nullptr },
        { "SetWindowPos",   reinterpret_cast<void*>(&Game_SetWindowPos),   reinterpret_cast<void**>(&o_SetWindowPos),   nullptr },
        { "SetWindowLongA", reinterpret_cast<void*>(&Game_SetWindowLongA), reinterpret_cast<void**>(&o_SetWindowLongA), nullptr } };
    // All or nothing: without these the headset image would shrink with the window.
    for (Import& i : imports)
        if (!(i.slot = imports::Find("user32.dll", i.name)) || !(*i.original = *i.slot)) return false;
    for (Import& i : imports)
        if (!imports::Set(i.slot, i.hook)) return false;   // inactive hooks pass through
    state = 1;
    return true;
}

} // namespace

// Per monitor where Windows has it: with one scale for the whole session, Windows would blow the
// window up (blurred, wrong size) after the desktop's scaling changes during play.
void UseMonitorPixels()
{
    const HMODULE user32 = GetModuleHandleW(L"user32.dll");
    const auto set = user32 ? reinterpret_cast<BOOL(WINAPI*)(HANDLE)>(GetProcAddress(user32, "SetProcessDpiAwarenessContext")) : nullptr;
    if (!set || (!set(reinterpret_cast<HANDLE>(-4)) && !set(reinterpret_cast<HANDLE>(-3))))   // per monitor v2, v1
        SetProcessDPIAware();
}

float Aspect()
{
    RECT client{};
    if (!g_active || !o_GetClientRect(g_window, &client) || client.right < 1 || client.bottom < 1) return 0.f;
    return static_cast<float>(client.right) / client.bottom;
}

// The size times scale, centred on the monitor.
static RECT Centred(const RECT& monitor, int width, int height, float scale)
{
    const int mw = monitor.right - monitor.left, mh = monitor.bottom - monitor.top;
    const int w = (std::min)(mw, static_cast<int>(width * scale + .5f));
    const int h = (std::min)(mh, static_cast<int>(height * scale + .5f));
    const int x = monitor.left + (mw - w) / 2, y = monitor.top + (mh - h) / 2;
    return { x, y, x + w, y + h };
}

static float Largest(const RECT& monitor, int width, int height)
{
    return (std::min)(static_cast<float>(monitor.right - monitor.left) / width,
                      static_cast<float>(monitor.bottom - monitor.top) / height);
}

// Filling the monitor looks like fullscreen (user, Dec 25, on a 1920x1080 desktop), so a
// window that does not fit becomes two thirds of it, as the automatic one always is.
RECT Fit(const RECT& monitor, int width, int height)
{
    return Largest(monitor, width, height) < 1.f ? Automatic(monitor, width, height)
                                                 : Centred(monitor, width, height, 1.f);
}

RECT Automatic(const RECT& monitor, int pictureWidth, int pictureHeight)
{
    return Centred(monitor, pictureWidth, pictureHeight, Largest(monitor, pictureWidth, pictureHeight) * 2.f / 3.f);
}

bool Refresh()
{
    if (g_active) g_checkOnPresent = true;
    return g_active;
}

Request Begin(HWND window, D3DPRESENT_PARAMETERS* params)
{
    Request request;
    g_active = false;
    if (!GetConfig().mirrorWindow || !window || !params || params->Windowed ||
        !params->BackBufferWidth || !params->BackBufferHeight)
        return request;
    if (!Install())
    {
        VR_LOG_WARN("Mirror window: the game's window calls were not found; the desktop stays fullscreen.");
        return request;
    }
    g_window = window;
    g_render = { static_cast<LONG>(params->BackBufferWidth), static_cast<LONG>(params->BackBufferHeight) };
    g_active = true;
    Place();

    request.changed = true;
    request.refreshRate = params->FullScreen_RefreshRateInHz;
    params->Windowed = TRUE;
    params->FullScreen_RefreshRateInHz = 0;
    g_checkOnPresent = true;
    return request;
}

void End(const Request& request, D3DPRESENT_PARAMETERS* params)
{
    if (!request.changed || !params) return;
    params->Windowed = FALSE;
    params->FullScreen_RefreshRateInHz = request.refreshRate;
}

void OnPresent()
{
    if (!g_active) return;
    if (!g_checkOnPresent)
    {
        const DWORD now = GetTickCount();
        if (static_cast<LONG>(now - g_followNext) < 0) return;
        g_followNext = now + 500;
        const RECT want = Wanted();
        if (EqualRect(&want, &g_wanted) || IsIconic(g_window)) return;
        Place(SWP_NOACTIVATE | SWP_NOZORDER);   // no stealing the focus from another program
        VR_LOG_INFO("Mirror window: the desktop changed, now %ldx%ld.", want.right - want.left, want.bottom - want.top);
        return;
    }
    g_checkOnPresent = false;
    const RECT want = Wanted();
    RECT have{};
    GetWindowRect(g_window, &have);
    if (!EqualRect(&want, &have) || GetWindowLongW(g_window, GWL_STYLE) != kStyle)
    {
        ShowWindow(g_window, SW_SHOWNORMAL);   // a shortcut can start the game maximised
        Place();
    }
    RECT client{};
    o_GetClientRect(g_window, &client);
    VR_LOG_INFO("Mirror window: borderless %ldx%ld on the desktop; the game still renders %ldx%ld for the headset.",
                client.right, client.bottom, g_render.cx, g_render.cy);
}

} // namespace vr::mirror_window
