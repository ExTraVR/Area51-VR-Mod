// d3d9.dll proxy.
//
// A51.exe loads "d3d9.dll" from its own folder, which is now this DLL. Every
// export is forwarded to the real DXVK d3d9 (renamed to d3d9_dxvk.dll in the
// same folder). Direct3DCreate9 is the one place we step in: after DXVK creates
// the IDirect3D9 object we hook its CreateDevice (see hooks.cpp).

#include "config.hpp"
#include "hooks.hpp"
#include "log.hpp"
#include "version.hpp"

#include <windows.h>
#include <d3d9.h>

#include <mutex>
#include <string>

static_assert(sizeof(void*) == 4, "A51-VR-Mod must be built as 32-bit (x86): A51.exe is a 32-bit game.");

namespace vr { extern bool g_defaultKeysRestored; }   // dllmain.cpp

namespace {

HMODULE        g_realD3D9 = nullptr;
std::once_flag g_startOnce;

void LoadRealD3D9()
{
    const std::wstring dxvkPath = vr::ModuleDirectory() + L"\\d3d9_dxvk.dll";
    g_realD3D9 = LoadLibraryW(dxvkPath.c_str());

    // Guard against d3d9_dxvk.dll being a copy of this proxy (infinite recursion).
    if (g_realD3D9 && GetProcAddress(g_realD3D9, "A51VR_IsModProxy"))
    {
        VR_LOG_ERROR("d3d9_dxvk.dll is a copy of the A51-VR-Mod proxy, not DXVK. Restore DXVK's original d3d9.dll as d3d9_dxvk.dll.");
        FreeLibrary(g_realD3D9);
        g_realD3D9 = nullptr;
    }

    if (g_realD3D9)
    {
        VR_LOG_INFO("Chained to DXVK: %s", vr::Narrow(dxvkPath).c_str());
        return;
    }

    VR_LOG_ERROR("Could not load %s (error %lu).", vr::Narrow(dxvkPath).c_str(), GetLastError());
    VR_LOG_ERROR("Falling back to the Windows d3d9.dll; the game may not render correctly.");

    wchar_t systemDir[MAX_PATH] = {};
    GetSystemDirectoryW(systemDir, MAX_PATH);
    const std::wstring systemPath = std::wstring(systemDir) + L"\\d3d9.dll";
    g_realD3D9 = LoadLibraryW(systemPath.c_str());
    if (g_realD3D9)
        VR_LOG_WARN("Using system d3d9: %s", vr::Narrow(systemPath).c_str());
    else
        VR_LOG_ERROR("Could not load the system d3d9.dll either (error %lu).", GetLastError());
}

HMODULE RealD3D9()
{
    std::call_once(g_startOnce, [] {
        VR_LOG_INFO("%s %s starting (32-bit, built %s %s)", A51VR_NAME, A51VR_VERSION, __DATE__, __TIME__);
        vr::LoadConfig();
        if (vr::g_defaultKeysRestored)
            VR_LOG_INFO("Keys: UserInputConfig.ini moved the keys the controllers press (a fresh install has fire on Enter). "
                        "It is now UserInputConfig.before_vr.ini and the game uses its default keys.");
        LoadRealD3D9();
    });
    return g_realD3D9;
}

template <typename Fn>
Fn GetReal(const char* name)
{
    HMODULE real = RealD3D9();
    return real ? reinterpret_cast<Fn>(GetProcAddress(real, name)) : nullptr;
}

} // namespace

// ---------------------------------------------------------------------------
// Exports. Names are prefixed with Proxy_ to avoid clashing with <d3d9.h>;
// the /EXPORT pragmas below publish them under the real d3d9 names.
// ---------------------------------------------------------------------------
extern "C" {

IDirect3D9* WINAPI Proxy_Direct3DCreate9(UINT sdkVersion)
{
    using Fn = IDirect3D9*(WINAPI*)(UINT);
    const auto real = GetReal<Fn>("Direct3DCreate9");
    if (!real)
    {
        VR_LOG_ERROR("Direct3DCreate9 is missing from the real d3d9.dll.");
        return nullptr;
    }

    IDirect3D9* d3d = real(sdkVersion);
    VR_LOG_INFO("Direct3DCreate9(SDK version %u) -> %p", sdkVersion, static_cast<void*>(d3d));
    if (d3d)
        vr::hooks::OnDirect3DCreated(d3d);
    return d3d;
}

HRESULT WINAPI Proxy_Direct3DCreate9Ex(UINT sdkVersion, IDirect3D9Ex** out)
{
    using Fn = HRESULT(WINAPI*)(UINT, IDirect3D9Ex**);
    const auto real = GetReal<Fn>("Direct3DCreate9Ex");
    VR_LOG_WARN("Direct3DCreate9Ex called: forwarded without hooks (Area 51 is expected to use Direct3DCreate9).");
    return real ? real(sdkVersion, out) : E_NOTIMPL;
}

int WINAPI Proxy_D3DPERF_BeginEvent(D3DCOLOR color, LPCWSTR name)
{
    using Fn = int(WINAPI*)(D3DCOLOR, LPCWSTR);
    const auto real = GetReal<Fn>("D3DPERF_BeginEvent");
    return real ? real(color, name) : 0;
}

int WINAPI Proxy_D3DPERF_EndEvent()
{
    using Fn = int(WINAPI*)();
    const auto real = GetReal<Fn>("D3DPERF_EndEvent");
    return real ? real() : 0;
}

void WINAPI Proxy_D3DPERF_SetMarker(D3DCOLOR color, LPCWSTR name)
{
    using Fn = void(WINAPI*)(D3DCOLOR, LPCWSTR);
    if (const auto real = GetReal<Fn>("D3DPERF_SetMarker"))
        real(color, name);
}

void WINAPI Proxy_D3DPERF_SetRegion(D3DCOLOR color, LPCWSTR name)
{
    using Fn = void(WINAPI*)(D3DCOLOR, LPCWSTR);
    if (const auto real = GetReal<Fn>("D3DPERF_SetRegion"))
        real(color, name);
}

BOOL WINAPI Proxy_D3DPERF_QueryRepeatFrame()
{
    using Fn = BOOL(WINAPI*)();
    const auto real = GetReal<Fn>("D3DPERF_QueryRepeatFrame");
    return real ? real() : FALSE;
}

void WINAPI Proxy_D3DPERF_SetOptions(DWORD options)
{
    using Fn = void(WINAPI*)(DWORD);
    if (const auto real = GetReal<Fn>("D3DPERF_SetOptions"))
        real(options);
}

DWORD WINAPI Proxy_D3DPERF_GetStatus()
{
    using Fn = DWORD(WINAPI*)();
    const auto real = GetReal<Fn>("D3DPERF_GetStatus");
    return real ? real() : 0;
}

void* WINAPI Proxy_Direct3DShaderValidatorCreate9()
{
    using Fn = void*(WINAPI*)();
    const auto real = GetReal<Fn>("Direct3DShaderValidatorCreate9");
    return real ? real() : nullptr;
}

int WINAPI Proxy_Direct3D9EnableMaximizedWindowedModeShim(UINT value)
{
    using Fn = int(WINAPI*)(UINT);
    const auto real = GetReal<Fn>("Direct3D9EnableMaximizedWindowedModeShim");
    return real ? real(value) : 0;
}

void WINAPI Proxy_DebugSetMute()
{
    using Fn = void(WINAPI*)();
    if (const auto real = GetReal<Fn>("DebugSetMute"))
        real();
}

// Marker export: lets the proxy (and deploy.cmake, via the string) recognise itself.
int WINAPI A51VR_IsModProxy()
{
    return 1;
}

} // extern "C"

// 32-bit __stdcall names are decorated as _Name@<argument bytes>.
#pragma comment(linker, "/EXPORT:Direct3DCreate9=_Proxy_Direct3DCreate9@4")
#pragma comment(linker, "/EXPORT:Direct3DCreate9Ex=_Proxy_Direct3DCreate9Ex@8")
#pragma comment(linker, "/EXPORT:D3DPERF_BeginEvent=_Proxy_D3DPERF_BeginEvent@8")
#pragma comment(linker, "/EXPORT:D3DPERF_EndEvent=_Proxy_D3DPERF_EndEvent@0")
#pragma comment(linker, "/EXPORT:D3DPERF_SetMarker=_Proxy_D3DPERF_SetMarker@8")
#pragma comment(linker, "/EXPORT:D3DPERF_SetRegion=_Proxy_D3DPERF_SetRegion@8")
#pragma comment(linker, "/EXPORT:D3DPERF_QueryRepeatFrame=_Proxy_D3DPERF_QueryRepeatFrame@0")
#pragma comment(linker, "/EXPORT:D3DPERF_SetOptions=_Proxy_D3DPERF_SetOptions@4")
#pragma comment(linker, "/EXPORT:D3DPERF_GetStatus=_Proxy_D3DPERF_GetStatus@0")
#pragma comment(linker, "/EXPORT:Direct3DShaderValidatorCreate9=_Proxy_Direct3DShaderValidatorCreate9@0")
#pragma comment(linker, "/EXPORT:Direct3D9EnableMaximizedWindowedModeShim=_Proxy_Direct3D9EnableMaximizedWindowedModeShim@4")
#pragma comment(linker, "/EXPORT:DebugSetMute=_Proxy_DebugSetMute@0")
#pragma comment(linker, "/EXPORT:A51VR_IsModProxy=_A51VR_IsModProxy@0")
