#include "key_bindings.hpp"
#include "log.hpp"
#include "mirror_window.hpp"

#include <windows.h>

// Keep DllMain minimal: nothing that loads libraries or talks to the GPU /
// OpenXR runtime runs here (loader-lock rules). All real start-up happens the
// first time the game calls Direct3DCreate9 (see d3d9_proxy.cpp). The one exception
// is the key bindings file, which must be right before the game reads it.
namespace vr { bool g_defaultKeysRestored = false; }

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved)
{
    switch (reason)
    {
    case DLL_PROCESS_ATTACH:
        DisableThreadLibraryCalls(module);
        if (GetPrivateProfileIntW(L"VR", L"EnableXR", 1, (vr::ExeDirectory() + L"\\vr_mod.ini").c_str()))
            vr::g_defaultKeysRestored = vr::bindings::UseDefaults(vr::ExeDirectory());
        if (GetPrivateProfileIntW(L"VR", L"MirrorWindow", 2, (vr::ExeDirectory() + L"\\vr_mod.ini").c_str()))
            vr::mirror_window::UseMonitorPixels();   // must come before the game makes its window
        break;

    case DLL_PROCESS_DETACH:
        // reserved != nullptr means the process is exiting; the OS reclaims the
        // OpenXR session, D3D11 device and hooks, so we only close the log.
        VR_LOG_INFO(reserved ? "Process exiting, mod unloading." : "Mod DLL unloaded.");
        vr::LogShutdown();
        break;

    default:
        break;
    }
    return TRUE;
}
