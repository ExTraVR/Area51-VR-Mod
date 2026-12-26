#include "xr_session.hpp"

#include "config.hpp"
#include "gpu_capture.hpp"
#include "log.hpp"
#include "movies.hpp"
#include "screen_overlay.hpp"
#include "steam_hud.hpp"
#include "pacing.hpp"
#include "eye_pair.hpp"
#include "skip_prompt.hpp"
#include "stick_pause.hpp"
#include "vr_settings.hpp"
#include "stereo.hpp"
#include "version.hpp"
#include "xr_layers.hpp"

#include <windows.h>
#include <tlhelp32.h>
#include <unknwn.h>
#include <d3d11.h>
#include <dxgi.h>
#include <d3d9.h>
#include <DirectXMath.h>

// XR_USE_PLATFORM_WIN32, XR_USE_GRAPHICS_API_D3D11 and XR_NO_PROTOTYPES come from CMake.
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace vr::xr {
namespace {

// ---------------------------------------------------------------------------
// OpenXR entry points, loaded from openxr_loader.dll at runtime
// ---------------------------------------------------------------------------
HMODULE                    g_loader                  = nullptr;
PFN_xrGetInstanceProcAddr  p_xrGetInstanceProcAddr   = nullptr;

#define VR_XR_GLOBAL_FUNCS(X)                     \
    X(xrEnumerateInstanceExtensionProperties)     \
    X(xrCreateInstance)

#define VR_XR_INSTANCE_FUNCS(X)                   \
    X(xrDestroyInstance)                          \
    X(xrGetInstanceProperties)                    \
    X(xrResultToString)                           \
    X(xrPollEvent)                                \
    X(xrGetSystem)                                \
    X(xrGetSystemProperties)                      \
    X(xrEnumerateViewConfigurationViews)          \
    X(xrEnumerateEnvironmentBlendModes)           \
    X(xrGetD3D11GraphicsRequirementsKHR)          \
    X(xrCreateSession)                            \
    X(xrDestroySession)                           \
    X(xrBeginSession)                             \
    X(xrEndSession)                               \
    X(xrCreateReferenceSpace)                     \
    X(xrDestroySpace)                             \
    X(xrEnumerateSwapchainFormats)                \
    X(xrCreateSwapchain)                          \
    X(xrDestroySwapchain)                         \
    X(xrEnumerateSwapchainImages)                 \
    X(xrAcquireSwapchainImage)                    \
    X(xrWaitSwapchainImage)                       \
    X(xrReleaseSwapchainImage)                    \
    X(xrWaitFrame)                                \
    X(xrBeginFrame)                               \
    X(xrEndFrame)                                 \
    X(xrLocateViews)                              \
    X(xrStringToPath)                             \
    X(xrCreateActionSet)                          \
    X(xrCreateAction)                             \
    X(xrSuggestInteractionProfileBindings)        \
    X(xrAttachSessionActionSets)                  \
    X(xrSyncActions)                              \
    X(xrGetActionStateBoolean)                    \
    X(xrGetActionStateFloat)                      \
    X(xrGetActionStateVector2f)                   \
    X(xrGetActionStatePose)                       \
    X(xrCreateActionSpace)                        \
    X(xrLocateSpace)                              \
    X(xrApplyHapticFeedback)

#define VR_XR_DECLARE(name) PFN_##name p_##name = nullptr;
VR_XR_GLOBAL_FUNCS(VR_XR_DECLARE)
VR_XR_INSTANCE_FUNCS(VR_XR_DECLARE)
#undef VR_XR_DECLARE

// ---------------------------------------------------------------------------
// Session state
// ---------------------------------------------------------------------------
XrInstance             g_instance       = XR_NULL_HANDLE;
XrSystemId             g_systemId       = XR_NULL_SYSTEM_ID;
XrSession              g_session        = XR_NULL_HANDLE;
XrSpace                g_localSpace     = XR_NULL_HANDLE;
// Eye-height lock (user, Dec 10: height changed between sessions with where the runtime's
// LOCAL origin was set). g_localSpace is LOCAL moved up by g_eyeLockY metres, so the headset's
// height at the lock is the game's eye height; crouching still lowers you from there.
float                  g_eyeLockY       = 0.0f;
// Over SteamVR g_localSpace stays LOCAL for the whole session and the mod subtracts the height
// itself: everything read from the space loses HeldY(), everything handed over gets it back.
// (User, Dec 23: over Steam Link the 3D broke after cutscenes and loads, when the lock used to
// destroy and replace the space. Not proven to be the cause.)
float HeldY();
bool                   g_eyeLockPending = false;
DWORD                  g_eyeLockAfter   = 0;      // GetTickCount() before which the lock waits
const char*            g_eyeLockWhy     = "";
XrSessionState         g_sessionState   = XR_SESSION_STATE_UNKNOWN;
bool                   g_sessionRunning = false;
XrEnvironmentBlendMode g_blendMode      = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
XrSystemProperties     g_systemProps    = { XR_TYPE_SYSTEM_PROPERTIES };
bool                   g_initAttempted  = false;

ID3D11Device*        g_d3d11        = nullptr;
ID3D11DeviceContext* g_d3d11Context = nullptr;

int64_t g_swapchainFormat = 0;

struct EyeSwapchain
{
    XrSwapchain                            handle = XR_NULL_HANDLE;
    int32_t                                width  = 0;
    int32_t                                height = 0;
    uint32_t                               layers = 1;
    std::vector<XrSwapchainImageD3D11KHR>  images;
};
EyeSwapchain g_swapchains[2];
// SteamVR reads two non-overlapping regions or array layers of one image.
// Keep ownership from the left copy through the right copy and its fence.
struct StereoImage
{
    EyeSwapchain chain;
    int32_t eyeWidth = 0, eyeHeight = 0;
    gpu_capture::Packing packing = gpu_capture::Packing::Single;
    uint32_t index = 0;
    unsigned written = 0;
    bool held = false, disabled = false, logged = false;
} g_stereoImage;
EyeSwapchain g_menuSwapchain;
EyeSwapchain g_hudSwapchain;            // HUD panel (hud_panel.cpp)
steam_hud::Panel g_frontHud;
XrSpace      g_viewSpace = XR_NULL_HANDLE;
bool         g_hudReady = false;
DWORD        g_pointerOffSince = 0;   // when the menu pointer hand left the panel
DWORD        g_hudTick = 0;
std::vector<uint8_t> g_hudPixels;

// Current frame
bool         g_frameBegun = false;
XrFrameState g_frameState = { XR_TYPE_FRAME_STATE };
XrView       g_views[2]   = { { XR_TYPE_VIEW }, { XR_TYPE_VIEW } };
bool         g_viewsValid = false;
bool         g_eyeCaptured[2] = { false, false };
bool         g_projectedFilm[2] = {};
bool         g_filmUnavailable = false, g_resumePending = false;
bool         g_menuCaptured   = false;

// Menu screen: a world-locked quad, placed in front of the head when menu mode starts.
bool        g_menuMode   = false;
bool        g_cinemaMode = false;   // the eye images on the menu screen, one per eye (cutscenes)
bool        g_menuPlaced = false;
bool        g_recentreLook = false;   // the next placement follows the head's pitch too (both sticks)
XrPosef     g_menuPose   = {};
XrExtent2Df g_menuSize   = {};

// The front-end UI is laid out on a 512x448 virtual screen (ui_font.cpp) and
// stretched to the window. Menu text glyphs are about this many of those 448
// lines tall; it converts "text height" into a screen size. Tune with MenuScale.
constexpr float kUiLines     = 448.0f;
constexpr float kUiTextLines = 12.0f;
constexpr float kUiRowLines  = 22.0f;   // menu button row height (ui_font.cpp ButtonHeight)

// Laser-pointer dot on the menu screen (texture coordinates, 0..1 from top-left)
bool                 g_cursorVisible = false;
float                g_cursorU       = 0.5f;
float                g_cursorV       = 0.5f;
std::vector<uint8_t> g_cursorPixels;

// Motion controllers (OpenXR actions). Index 0 = left hand, 1 = right hand.
XrActionSet g_actionSet     = XR_NULL_HANDLE;
XrAction    g_aimAction     = XR_NULL_HANDLE;   // pose
XrAction    g_selectAction  = XR_NULL_HANDLE;   // trigger (float)
XrAction    g_confirmAction = XR_NULL_HANDLE;   // A / X
XrAction    g_backAction    = XR_NULL_HANDLE;   // B / Y
XrAction    g_pauseAction   = XR_NULL_HANDLE;   // left Menu button
XrAction    g_stickAction   = XR_NULL_HANDLE;   // thumbstick (vector2)
XrAction    g_hapticAction  = XR_NULL_HANDLE;   // vibration
XrAction    g_gripAction    = XR_NULL_HANDLE;   // grip (float)
XrAction    g_stickClickAction = XR_NULL_HANDLE;   // thumbstick press
bool        g_gripDown[2]   = { false, false };
XrPath      g_handPaths[2]  = { XR_NULL_PATH, XR_NULL_PATH };
XrSpace     g_aimSpaces[2]  = { XR_NULL_HANDLE, XR_NULL_HANDLE };
bool        g_actionsReady  = false;
int         g_pointerHand   = 1;      // hand that points at the menu (last to pull its trigger)
int         g_menuPressHand = -1;     // button owner until release, including slider drags
bool        g_triggerDown[2] = { false, false };
bool        g_wasOnScreen   = false;
bool        g_warnedSync    = false;
bool        g_loggedControllers = false;

// D3D9 read-back surface (system memory)
IDirect3DSurface9*   g_readback       = nullptr;
UINT                 g_readbackWidth  = 0;
UINT                 g_readbackHeight = 0;
UINT                 g_screenWidth    = 0;       // the game's picture, however it is copied
UINT                 g_screenHeight   = 0;
D3DFORMAT            g_readbackFormat = D3DFMT_UNKNOWN;
std::vector<uint8_t> g_swizzle;
bool                 g_gpuCaptureOk   = true;   // false after a failed GPU copy, until a device reset

// Statistics
unsigned long long g_framesBegun     = 0;
unsigned long long g_framesSubmitted = 0;
unsigned long long g_framesEmpty     = 0;
unsigned long long g_eyesCaptured    = 0;
double             g_captureMsTotal  = 0.0;
unsigned long long g_captureSamples  = 0;
bool               g_steamVR         = false;   // the runtime is SteamVR (Steam Link and its headsets)
double             g_finishMsTotal   = 0.0;     // waiting for finished eye pictures, since the last stats
double             g_finishMsWorst   = 0.0;
unsigned long      g_finishWaits     = 0, g_finishLate = 0;
pacing::Meter      g_pacing;
eye_pair::Meter    g_eyePair;
float HeldY() { return g_steamVR ? g_eyeLockY : 0.0f; }
XrPosef Handed(XrPosef pose) { pose.position.y += HeldY(); return pose; }
double             g_paceWaitMs = 0.0, g_paceBegun = 0.0;   // this frame's xrWaitFrame, and when drawing began
unsigned           g_hitchesLogged = 0;
double             g_lastSteamSubmitMs = 0;
unsigned long long g_lastSteamEmpty = 0;
double NowMs()
{
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return 1000.0 * static_cast<double>(t.QuadPart) / static_cast<double>(f.QuadPart);
}
unsigned long long g_captureOnGpu    = 0;   // of those samples, copied without system memory

// One-time warnings
bool g_warnedCapture    = false;
bool g_warnedEndFrame   = false;
bool g_warnedLocate     = false;
bool g_loggedFirstViews = false;
bool g_loggedFirstSubmit = false;

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
const char* ResultString(XrResult result)
{
    static char buffer[XR_MAX_RESULT_STRING_SIZE];
    if (g_instance != XR_NULL_HANDLE && p_xrResultToString &&
        XR_SUCCEEDED(p_xrResultToString(g_instance, result, buffer)))
        return buffer;
    std::snprintf(buffer, sizeof(buffer), "XrResult %d", static_cast<int>(result));
    return buffer;
}

#define VR_XR_CHECK(call)                                                        \
    do {                                                                         \
        const XrResult vrXrResult_ = (call);                                     \
        if (XR_FAILED(vrXrResult_)) {                                            \
            VR_LOG_ERROR("OpenXR: %s failed: %s", #call, ResultString(vrXrResult_)); \
            return false;                                                        \
        }                                                                        \
    } while (0)

const char* SessionStateName(XrSessionState state)
{
    switch (state)
    {
    case XR_SESSION_STATE_IDLE:         return "IDLE";
    case XR_SESSION_STATE_READY:        return "READY";
    case XR_SESSION_STATE_SYNCHRONIZED: return "SYNCHRONIZED";
    case XR_SESSION_STATE_VISIBLE:      return "VISIBLE";
    case XR_SESSION_STATE_FOCUSED:      return "FOCUSED";
    case XR_SESSION_STATE_STOPPING:     return "STOPPING";
    case XR_SESSION_STATE_LOSS_PENDING: return "LOSS_PENDING";
    case XR_SESSION_STATE_EXITING:      return "EXITING";
    default:                            return "UNKNOWN";
    }
}

const char* DxgiFormatName(int64_t format)
{
    switch (format)
    {
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return "B8G8R8A8_UNORM_SRGB";
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return "R8G8B8A8_UNORM_SRGB";
    case DXGI_FORMAT_B8G8R8A8_UNORM:      return "B8G8R8A8_UNORM";
    case DXGI_FORMAT_R8G8B8A8_UNORM:      return "R8G8B8A8_UNORM";
    default:                              return "other";
    }
}

bool IsBgraFormat(int64_t format)
{
    return format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || format == DXGI_FORMAT_B8G8R8A8_UNORM;
}

bool LoadLoader()
{
    const std::wstring path = ModuleDirectory() + L"\\openxr_loader.dll";
    g_loader = LoadLibraryW(path.c_str());
    if (!g_loader)
    {
        VR_LOG_ERROR("OpenXR: could not load %s (error %lu). Copy the 32-bit openxr_loader.dll next to d3d9.dll.",
                     Narrow(path).c_str(), GetLastError());
        return false;
    }

    p_xrGetInstanceProcAddr =
        reinterpret_cast<PFN_xrGetInstanceProcAddr>(GetProcAddress(g_loader, "xrGetInstanceProcAddr"));
    if (!p_xrGetInstanceProcAddr)
    {
        VR_LOG_ERROR("OpenXR: openxr_loader.dll has no xrGetInstanceProcAddr export.");
        return false;
    }

    bool ok = true;
#define VR_XR_LOAD_GLOBAL(name)                                                                       \
    if (XR_FAILED(p_xrGetInstanceProcAddr(XR_NULL_HANDLE, #name,                                     \
                                          reinterpret_cast<PFN_xrVoidFunction*>(&p_##name))) ||      \
        !p_##name) {                                                                                  \
        VR_LOG_ERROR("OpenXR: loader does not provide %s", #name);                                    \
        ok = false;                                                                                   \
    }
    VR_XR_GLOBAL_FUNCS(VR_XR_LOAD_GLOBAL)
#undef VR_XR_LOAD_GLOBAL

    VR_LOG_INFO("OpenXR: loader %s", Narrow(path).c_str());
    return ok;
}

bool LoadInstanceFunctions()
{
    bool ok = true;
#define VR_XR_LOAD_INSTANCE(name)                                                                     \
    if (XR_FAILED(p_xrGetInstanceProcAddr(g_instance, #name,                                         \
                                          reinterpret_cast<PFN_xrVoidFunction*>(&p_##name))) ||      \
        !p_##name) {                                                                                  \
        VR_LOG_ERROR("OpenXR: runtime does not provide %s", #name);                                   \
        ok = false;                                                                                   \
    }
    VR_XR_INSTANCE_FUNCS(VR_XR_LOAD_INSTANCE)
#undef VR_XR_LOAD_INSTANCE
    return ok;
}

bool CheckExtensions()
{
    uint32_t count = 0;
    VR_XR_CHECK(p_xrEnumerateInstanceExtensionProperties(nullptr, 0, &count, nullptr));

    std::vector<XrExtensionProperties> extensions(count, XrExtensionProperties{ XR_TYPE_EXTENSION_PROPERTIES });
    VR_XR_CHECK(p_xrEnumerateInstanceExtensionProperties(nullptr, count, &count, extensions.data()));

    bool hasD3D11 = false;
    std::string names;
    for (const XrExtensionProperties& extension : extensions)
    {
        if (std::strcmp(extension.extensionName, XR_KHR_D3D11_ENABLE_EXTENSION_NAME) == 0)
            hasD3D11 = true;
        if (!names.empty())
            names += ", ";
        names += extension.extensionName;
    }

    VR_LOG_INFO("OpenXR: runtime offers %u extensions", count);
    VR_LOG_DEBUG("OpenXR: extensions: %s", names.c_str());

    if (!hasD3D11)
    {
        VR_LOG_ERROR("OpenXR: the runtime does not support %s, which this mod needs.", XR_KHR_D3D11_ENABLE_EXTENSION_NAME);
        return false;
    }
    return true;
}

bool CreateD3D11Device(const XrGraphicsRequirementsD3D11KHR& requirements)
{
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))))
    {
        VR_LOG_ERROR("OpenXR: CreateDXGIFactory1 failed.");
        return false;
    }

    IDXGIAdapter1* chosen = nullptr;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i)
    {
        DXGI_ADAPTER_DESC1 desc;
        adapter->GetDesc1(&desc);
        if (std::memcmp(&desc.AdapterLuid, &requirements.adapterLuid, sizeof(LUID)) == 0)
        {
            chosen = adapter;
            VR_LOG_INFO("OpenXR: headset GPU = %s", Narrow(desc.Description).c_str());
            break;
        }
        adapter->Release();
    }
    factory->Release();

    if (!chosen)
    {
        VR_LOG_ERROR("OpenXR: no DXGI adapter matches the runtime's adapter LUID.");
        return false;
    }

    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                         D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };
    D3D_FEATURE_LEVEL created = D3D_FEATURE_LEVEL_10_0;
    HRESULT hr = D3D11CreateDevice(chosen, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                                   &g_d3d11, &created, &g_d3d11Context);
    if (hr == E_INVALIDARG)   // older systems reject 11_1 in the list
        hr = D3D11CreateDevice(chosen, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               levels + 1, ARRAYSIZE(levels) - 1, D3D11_SDK_VERSION,
                               &g_d3d11, &created, &g_d3d11Context);
    chosen->Release();

    if (FAILED(hr))
    {
        VR_LOG_ERROR("OpenXR: D3D11CreateDevice failed (0x%08lX).", static_cast<unsigned long>(hr));
        return false;
    }
    if (created < requirements.minFeatureLevel)
    {
        VR_LOG_ERROR("OpenXR: D3D11 feature level 0x%X is below the runtime minimum 0x%X.",
                     static_cast<unsigned>(created), static_cast<unsigned>(requirements.minFeatureLevel));
        return false;
    }
    VR_LOG_INFO("OpenXR: D3D11 device created (feature level 0x%X).", static_cast<unsigned>(created));
    return true;
}

bool ChooseSwapchainFormat()
{
    uint32_t count = 0;
    VR_XR_CHECK(p_xrEnumerateSwapchainFormats(g_session, 0, &count, nullptr));
    std::vector<int64_t> formats(count);
    VR_XR_CHECK(p_xrEnumerateSwapchainFormats(g_session, count, &count, formats.data()));

    // The game writes gamma-encoded (sRGB) colours, so an _SRGB swapchain
    // displays them correctly. BGRA matches the D3D9 back buffer byte order.
    const int64_t preferred[] = { DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, DXGI_FORMAT_R8G8B8A8_UNORM_SRGB,
                                  DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM };
    for (int64_t wanted : preferred)
        for (int64_t offered : formats)
            if (offered == wanted)
            {
                g_swapchainFormat = wanted;
                VR_LOG_INFO("OpenXR: swapchain format %s", DxgiFormatName(wanted));
                return true;
            }

    VR_LOG_ERROR("OpenXR: the runtime offers none of the 8-bit RGBA/BGRA swapchain formats.");
    return false;
}

void DestroySwapchain(EyeSwapchain& swapchain)
{
    if (swapchain.handle != XR_NULL_HANDLE)
        p_xrDestroySwapchain(swapchain.handle);
    swapchain = EyeSwapchain{};
}

void DestroySwapchains()
{
    DestroySwapchain(g_stereoImage.chain);
    g_stereoImage = {};
    for (EyeSwapchain& swapchain : g_swapchains)
        DestroySwapchain(swapchain);
    DestroySwapchain(g_menuSwapchain);
    DestroySwapchain(g_hudSwapchain);
    g_frontHud = {};
    g_hudReady = false;
}

// (Re)creates `swapchain` if its size differs from width x height.
bool EnsureSwapchain(EyeSwapchain& swapchain, int32_t width, int32_t height, const char* name, uint32_t layers = 1)
{
    if (swapchain.handle != XR_NULL_HANDLE && swapchain.width == width && swapchain.height == height &&
        swapchain.layers == layers)
        return true;

    DestroySwapchain(swapchain);

    const uint32_t maxWidth  = g_systemProps.graphicsProperties.maxSwapchainImageWidth;
    const uint32_t maxHeight = g_systemProps.graphicsProperties.maxSwapchainImageHeight;
    if ((maxWidth && static_cast<uint32_t>(width) > maxWidth) ||
        (maxHeight && static_cast<uint32_t>(height) > maxHeight))
    {
        VR_LOG_ERROR("OpenXR: game resolution %dx%d exceeds the runtime maximum %ux%u. Lower it in UserVConfig.ini.",
                     width, height, maxWidth, maxHeight);
        return false;
    }

    XrSwapchainCreateInfo info = { XR_TYPE_SWAPCHAIN_CREATE_INFO };
    info.usageFlags  = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
    info.format      = g_swapchainFormat;
    info.sampleCount = 1;
    info.width       = static_cast<uint32_t>(width);
    info.height      = static_cast<uint32_t>(height);
    info.faceCount   = 1;
    info.arraySize   = layers;
    info.mipCount    = 1;

    VR_XR_CHECK(p_xrCreateSwapchain(g_session, &info, &swapchain.handle));
    swapchain.width  = width;
    swapchain.height = height;
    swapchain.layers = layers;

    uint32_t imageCount = 0;
    VR_XR_CHECK(p_xrEnumerateSwapchainImages(swapchain.handle, 0, &imageCount, nullptr));
    swapchain.images.assign(imageCount, XrSwapchainImageD3D11KHR{ XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR });
    VR_XR_CHECK(p_xrEnumerateSwapchainImages(swapchain.handle, imageCount, &imageCount,
                                             reinterpret_cast<XrSwapchainImageBaseHeader*>(swapchain.images.data())));

    VR_LOG_INFO("OpenXR: %s swapchain created, %dx%d (%u images).", name, width, height, imageCount);
    return true;
}

bool EnsureEyeSwapchains(int32_t width, int32_t height)
{
    return EnsureSwapchain(g_swapchains[0], width, height, "left eye") &&
           EnsureSwapchain(g_swapchains[1], width, height, "right eye");
}

// Places the menu screen in front of the head: MenuDistance away, centred
// MenuAngleBelow degrees below eye level, yaw only (level horizon), tilted to face the eyes.
void PlaceMenu(int32_t imageWidth, int32_t imageHeight)
{
    const Config& config = GetConfig();

    XrVector3f head = { 0.5f * (g_views[0].pose.position.x + g_views[1].pose.position.x),
                        0.5f * (g_views[0].pose.position.y + g_views[1].pose.position.y),
                        0.5f * (g_views[0].pose.position.z + g_views[1].pose.position.z) };

    // Head forward = orientation * (0, 0, -1), flattened to the horizon.
    const XrQuaternionf& q = g_views[0].pose.orientation;
    const float fx = -2.0f * (q.x * q.z + q.y * q.w);
    const float fz = -(1.0f - 2.0f * (q.x * q.x + q.y * q.y));
    const float yaw = (fx * fx + fz * fz > 1e-6f) ? std::atan2(-fx, -fz) : 0.0f;

    const float distance = config.menuDistance;
    float below = config.menuAngleBelow * 0.01745329252f;
    if (g_recentreLook)
    {
        // Both sticks: centred straight where the headset looks (up or down too).
        g_recentreLook = false;
        const float fy = -2.0f * (q.y * q.z - q.w * q.x);
        below = -std::atan2(fy, std::sqrt(fx * fx + fz * fz));
        below = below > 1.3f ? 1.3f : below < -1.3f ? -1.3f : below;
    }

    g_menuPose.position.x = head.x - std::sin(yaw) * distance * std::cos(below);
    g_menuPose.position.y = head.y - distance * std::sin(below);
    g_menuPose.position.z = head.z - std::cos(yaw) * distance * std::cos(below);

    // Rotation: yaw about Y, then tilt about X by -below so the screen faces the eyes.
    const float cy = std::cos(0.5f * yaw), sy = std::sin(0.5f * yaw);
    const float cp = std::cos(-0.5f * below), sp = std::sin(-0.5f * below);
    g_menuPose.orientation = { cy * sp, sy * cp, -sy * sp, cy * cp };

    // Size from the requested text height (mm of text per metre of distance).
    const float textHeight = distance * config.menuTextHeight * 0.001f;
    const float height     = textHeight * (kUiLines / kUiTextLines) * config.menuScale;
    const float aspect     = imageHeight > 0 ? static_cast<float>(imageWidth) / static_cast<float>(imageHeight) : 16.0f / 9.0f;
    g_menuSize = { height * aspect, height };
    g_menuPlaced = true;

    const float rowHeight = height * (kUiRowLines / kUiLines);
    VR_LOG_INFO("Menu screen placed: %.2f x %.2f m at %.2f m, centre %.1f deg below eye level "
                "(covers %.0f x %.0f deg). Text ~%.0f mm (%.1f mm/m), menu row ~%.1f cm (%.1f deg).",
                g_menuSize.width, g_menuSize.height, distance, config.menuAngleBelow,
                2.0f * std::atan(0.5f * g_menuSize.width / distance) * 57.2957795f,
                2.0f * std::atan(0.5f * g_menuSize.height / distance) * 57.2957795f,
                textHeight * config.menuScale * 1000.0f, config.menuTextHeight * config.menuScale,
                rowHeight * 100.0f, 2.0f * std::atan(0.5f * rowHeight / distance) * 57.2957795f);
}

// ---------------------------------------------------------------------------
// Motion controllers
// ---------------------------------------------------------------------------
XrPath ToPath(const char* text)
{
    XrPath path = XR_NULL_PATH;
    if (XR_FAILED(p_xrStringToPath(g_instance, text, &path)))
        VR_LOG_WARN("OpenXR: invalid path %s", text);
    return path;
}

bool CreateAction(XrActionType type, const char* name, const char* localizedName, XrAction* out)
{
    XrActionCreateInfo info = { XR_TYPE_ACTION_CREATE_INFO };
    info.actionType          = type;
    info.countSubactionPaths = 2;
    info.subactionPaths      = g_handPaths;
    std::strncpy(info.actionName, name, XR_MAX_ACTION_NAME_SIZE - 1);
    std::strncpy(info.localizedActionName, localizedName, XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
    VR_XR_CHECK(p_xrCreateAction(g_actionSet, &info, out));
    return true;
}

struct Binding
{
    XrAction*   action;
    const char* path;
};

void SuggestBindings(const char* profile, const Binding* bindings, size_t count)
{
    std::vector<XrActionSuggestedBinding> suggested;
    for (size_t i = 0; i < count; ++i)
    {
        const XrPath path = ToPath(bindings[i].path);
        if (path != XR_NULL_PATH)
            suggested.push_back({ *bindings[i].action, path });
    }

    XrInteractionProfileSuggestedBinding info = { XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING };
    info.interactionProfile     = ToPath(profile);
    info.countSuggestedBindings = static_cast<uint32_t>(suggested.size());
    info.suggestedBindings      = suggested.data();
    const XrResult result = p_xrSuggestInteractionProfileBindings(g_instance, &info);
    if (XR_SUCCEEDED(result))
        VR_LOG_INFO("OpenXR: controller bindings suggested for %s", profile);
    else
        VR_LOG_WARN("OpenXR: bindings for %s rejected: %s", profile, ResultString(result));
}

// Menu controls: point with either controller (aim pose), trigger = click,
// A/X = Enter, B/Y = Escape, thumbstick = arrow keys, left Menu = pause.
bool CreateActions()
{
    g_handPaths[0] = ToPath("/user/hand/left");
    g_handPaths[1] = ToPath("/user/hand/right");

    XrActionSetCreateInfo setInfo = { XR_TYPE_ACTION_SET_CREATE_INFO };
    std::strncpy(setInfo.actionSetName, "menu", XR_MAX_ACTION_SET_NAME_SIZE - 1);
    std::strncpy(setInfo.localizedActionSetName, "Menu", XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE - 1);
    VR_XR_CHECK(p_xrCreateActionSet(g_instance, &setInfo, &g_actionSet));

    if (!CreateAction(XR_ACTION_TYPE_POSE_INPUT, "aim", "Point", &g_aimAction) ||
        !CreateAction(XR_ACTION_TYPE_FLOAT_INPUT, "select", "Click", &g_selectAction) ||
        !CreateAction(XR_ACTION_TYPE_BOOLEAN_INPUT, "confirm", "Confirm (Enter)", &g_confirmAction) ||
        !CreateAction(XR_ACTION_TYPE_BOOLEAN_INPUT, "back", "Back (Escape)", &g_backAction) ||
        !CreateAction(XR_ACTION_TYPE_BOOLEAN_INPUT, "pause", "Pause", &g_pauseAction) ||
        !CreateAction(XR_ACTION_TYPE_VECTOR2F_INPUT, "navigate", "Navigate", &g_stickAction) ||
        !CreateAction(XR_ACTION_TYPE_VIBRATION_OUTPUT, "haptic", "Haptic", &g_hapticAction) ||
        !CreateAction(XR_ACTION_TYPE_FLOAT_INPUT, "grip", "Grip", &g_gripAction) ||
        !CreateAction(XR_ACTION_TYPE_BOOLEAN_INPUT, "stick_click", "Thumbstick press", &g_stickClickAction))
        return false;

    const Binding touch[] = {
        { &g_aimAction,     "/user/hand/left/input/aim/pose" },
        { &g_aimAction,     "/user/hand/right/input/aim/pose" },
        { &g_selectAction,  "/user/hand/left/input/trigger/value" },
        { &g_selectAction,  "/user/hand/right/input/trigger/value" },
        { &g_confirmAction, "/user/hand/left/input/x/click" },
        { &g_confirmAction, "/user/hand/right/input/a/click" },
        { &g_backAction,    "/user/hand/left/input/y/click" },
        { &g_backAction,    "/user/hand/right/input/b/click" },
        { &g_pauseAction,   "/user/hand/left/input/menu/click" },
        { &g_stickAction,   "/user/hand/left/input/thumbstick" },
        { &g_stickAction,   "/user/hand/right/input/thumbstick" },
        { &g_hapticAction,  "/user/hand/left/output/haptic" },
        { &g_hapticAction,  "/user/hand/right/output/haptic" },
        { &g_gripAction,    "/user/hand/left/input/squeeze/value" },
        { &g_gripAction,    "/user/hand/right/input/squeeze/value" },
        { &g_stickClickAction, "/user/hand/left/input/thumbstick/click" },
        { &g_stickClickAction, "/user/hand/right/input/thumbstick/click" },
    };
    SuggestBindings("/interaction_profiles/oculus/touch_controller", touch, ARRAYSIZE(touch));

    const Binding index[] = {
        { &g_aimAction,     "/user/hand/left/input/aim/pose" },
        { &g_aimAction,     "/user/hand/right/input/aim/pose" },
        { &g_selectAction,  "/user/hand/left/input/trigger/value" },
        { &g_selectAction,  "/user/hand/right/input/trigger/value" },
        { &g_confirmAction, "/user/hand/left/input/a/click" },
        { &g_confirmAction, "/user/hand/right/input/a/click" },
        { &g_backAction,    "/user/hand/left/input/b/click" },
        { &g_backAction,    "/user/hand/right/input/b/click" },
        { &g_stickAction,   "/user/hand/left/input/thumbstick" },
        { &g_stickAction,   "/user/hand/right/input/thumbstick" },
        { &g_hapticAction,  "/user/hand/left/output/haptic" },
        { &g_hapticAction,  "/user/hand/right/output/haptic" },
        { &g_gripAction,    "/user/hand/left/input/squeeze/value" },
        { &g_gripAction,    "/user/hand/right/input/squeeze/value" },
        { &g_stickClickAction, "/user/hand/left/input/thumbstick/click" },
        { &g_stickClickAction, "/user/hand/right/input/thumbstick/click" },
    };
    SuggestBindings("/interaction_profiles/valve/index_controller", index, ARRAYSIZE(index));

    const Binding simple[] = {
        { &g_aimAction,    "/user/hand/left/input/aim/pose" },
        { &g_aimAction,    "/user/hand/right/input/aim/pose" },
        { &g_selectAction, "/user/hand/left/input/select/click" },
        { &g_selectAction, "/user/hand/right/input/select/click" },
        { &g_pauseAction,  "/user/hand/left/input/menu/click" },
        { &g_hapticAction, "/user/hand/left/output/haptic" },
        { &g_hapticAction, "/user/hand/right/output/haptic" },
    };
    SuggestBindings("/interaction_profiles/khr/simple_controller", simple, ARRAYSIZE(simple));

    for (int hand = 0; hand < 2; ++hand)
    {
        XrActionSpaceCreateInfo spaceInfo = { XR_TYPE_ACTION_SPACE_CREATE_INFO };
        spaceInfo.action                       = g_aimAction;
        spaceInfo.subactionPath                = g_handPaths[hand];
        spaceInfo.poseInActionSpace.orientation.w = 1.0f;
        VR_XR_CHECK(p_xrCreateActionSpace(g_session, &spaceInfo, &g_aimSpaces[hand]));
    }

    XrSessionActionSetsAttachInfo attachInfo = { XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO };
    attachInfo.countActionSets = 1;
    attachInfo.actionSets      = &g_actionSet;
    VR_XR_CHECK(p_xrAttachSessionActionSets(g_session, &attachInfo));

    g_actionsReady = true;
    VR_LOG_INFO("OpenXR: motion controller actions ready (point + trigger = click, A/X = Enter, "
                "B/Y = Escape, thumbstick = arrows, left Menu = pause).");
    return true;
}

bool GetBool(XrAction action, int hand)
{
    XrActionStateGetInfo info = { XR_TYPE_ACTION_STATE_GET_INFO };
    info.action        = action;
    info.subactionPath = g_handPaths[hand];
    XrActionStateBoolean state = { XR_TYPE_ACTION_STATE_BOOLEAN };
    return XR_SUCCEEDED(p_xrGetActionStateBoolean(g_session, &info, &state)) && state.isActive && state.currentState;
}

float GetFloat(XrAction action, int hand, bool* valid=nullptr)
{
    XrActionStateGetInfo info = { XR_TYPE_ACTION_STATE_GET_INFO };
    info.action        = action;
    info.subactionPath = g_handPaths[hand];
    XrActionStateFloat state = { XR_TYPE_ACTION_STATE_FLOAT };
    const bool active=XR_SUCCEEDED(p_xrGetActionStateFloat(g_session, &info, &state)) && state.isActive;
    if (valid) *valid=active;
    return active ? state.currentState : 0.0f;
}

XrVector2f GetVector2(XrAction action, int hand)
{
    XrActionStateGetInfo info = { XR_TYPE_ACTION_STATE_GET_INFO };
    info.action        = action;
    info.subactionPath = g_handPaths[hand];
    XrActionStateVector2f state = { XR_TYPE_ACTION_STATE_VECTOR2F };
    if (XR_SUCCEEDED(p_xrGetActionStateVector2f(g_session, &info, &state)) && state.isActive)
        return state.currentState;
    return { 0.0f, 0.0f };
}

void Pulse(int hand, float amplitude, XrDuration nanoseconds)
{
    XrHapticActionInfo info = { XR_TYPE_HAPTIC_ACTION_INFO };
    info.action        = g_hapticAction;
    info.subactionPath = g_handPaths[hand];
    XrHapticVibration vibration = { XR_TYPE_HAPTIC_VIBRATION };
    vibration.amplitude = amplitude;
    vibration.duration  = nanoseconds;
    vibration.frequency = XR_FREQUENCY_UNSPECIFIED;
    p_xrApplyHapticFeedback(g_session, &info, reinterpret_cast<const XrHapticBaseHeader*>(&vibration));
}

XrVector3f Rotate(const XrQuaternionf& q, const XrVector3f& v)
{
    // v' = v + 2w (u x v) + 2 u x (u x v), u = (x, y, z)
    const XrVector3f u = { q.x, q.y, q.z };
    const XrVector3f t = { 2.0f * (u.y * v.z - u.z * v.y), 2.0f * (u.z * v.x - u.x * v.z), 2.0f * (u.x * v.y - u.y * v.x) };
    return { v.x + q.w * t.x + (u.y * t.z - u.z * t.y),
             v.y + q.w * t.y + (u.z * t.x - u.x * t.z),
             v.z + q.w * t.z + (u.x * t.y - u.y * t.x) };
}

// Ray from the hand's aim pose against the menu quad. Returns texture coordinates.
bool PointAtMenu(int hand, float& u, float& v, bool clampToPanel = false)
{
    if (!g_menuPlaced || g_aimSpaces[hand] == XR_NULL_HANDLE)
        return false;

    XrSpaceLocation location = { XR_TYPE_SPACE_LOCATION };
    if (XR_FAILED(p_xrLocateSpace(g_aimSpaces[hand], g_localSpace, g_frameState.predictedDisplayTime, &location)))
        return false;
    const XrSpaceLocationFlags needed = XR_SPACE_LOCATION_POSITION_VALID_BIT | XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    if ((location.locationFlags & needed) != needed)
        return false;

    XrVector3f origin = location.pose.position;
    origin.y -= HeldY();
    const XrVector3f dir    = Rotate(location.pose.orientation, { 0.0f, 0.0f, -1.0f });
    const XrVector3f normal = Rotate(g_menuPose.orientation, { 0.0f, 0.0f, 1.0f });
    const float facing = dir.x * normal.x + dir.y * normal.y + dir.z * normal.z;
    if (facing > -1e-3f)
        return false;   // pointing away from (or along) the screen

    const XrVector3f toCentre = { g_menuPose.position.x - origin.x, g_menuPose.position.y - origin.y,
                                  g_menuPose.position.z - origin.z };
    const float t = (toCentre.x * normal.x + toCentre.y * normal.y + toCentre.z * normal.z) / facing;
    if (t <= 0.0f)
        return false;

    const XrVector3f hit = { origin.x + dir.x * t - g_menuPose.position.x, origin.y + dir.y * t - g_menuPose.position.y,
                             origin.z + dir.z * t - g_menuPose.position.z };
    const XrQuaternionf inverse = { -g_menuPose.orientation.x, -g_menuPose.orientation.y,
                                    -g_menuPose.orientation.z, g_menuPose.orientation.w };
    const XrVector3f local = Rotate(inverse, hit);

    u = local.x / g_menuSize.width + 0.5f;
    v = 0.5f - local.y / g_menuSize.height;
    if (clampToPanel)
    {
        u = std::clamp(u,0.f,1.f);
        v = std::clamp(v,0.f,1.f);
        return true;
    }
    return u >= 0.0f && u <= 1.0f && v >= 0.0f && v <= 1.0f;
}

void HandleSessionStateChange(XrSessionState newState)
{
    VR_LOG_INFO("OpenXR: session state %s -> %s", SessionStateName(g_sessionState), SessionStateName(newState));
    g_sessionState = newState;

    switch (newState)
    {
    case XR_SESSION_STATE_READY:
    {
        XrSessionBeginInfo info = { XR_TYPE_SESSION_BEGIN_INFO };
        info.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        const XrResult result = p_xrBeginSession(g_session, &info);
        if (XR_SUCCEEDED(result))
        {
            g_sessionRunning = true;
            VR_LOG_INFO("OpenXR: session running. Frames are now sent to the headset.");
        }
        else
        {
            VR_LOG_ERROR("OpenXR: xrBeginSession failed: %s", ResultString(result));
        }
        break;
    }

    case XR_SESSION_STATE_STOPPING:
        if (g_frameBegun)
            EndFrame();
        p_xrEndSession(g_session);
        g_sessionRunning = false;
        VR_LOG_INFO("OpenXR: session ended.");
        break;

    case XR_SESSION_STATE_LOSS_PENDING:
    case XR_SESSION_STATE_EXITING:
        g_sessionRunning = false;
        VR_LOG_WARN("OpenXR: session is going away (%s). The game continues in flat mode.",
                    SessionStateName(newState));
        break;

    default:
        break;
    }
}

} // namespace

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------
namespace {

// Loads the active runtime and finds its headset.
bool OpenHeadset()
{
    for (const std::string& name : xr_layers::SkipUnusable())
        VR_LOG_WARN("OpenXR: skipped the add-on %s: it is 64-bit and this game is 32-bit. It still works in other games.", name.c_str());

    if (!LoadLoader() || !CheckExtensions())
        return false;

    // Instance
    const char* extensions[] = { XR_KHR_D3D11_ENABLE_EXTENSION_NAME };
    XrInstanceCreateInfo createInfo = { XR_TYPE_INSTANCE_CREATE_INFO };
    std::strncpy(createInfo.applicationInfo.applicationName, A51VR_NAME, XR_MAX_APPLICATION_NAME_SIZE - 1);
    std::strncpy(createInfo.applicationInfo.engineName, "Entropy (Area 51)", XR_MAX_ENGINE_NAME_SIZE - 1);
    createInfo.applicationInfo.applicationVersion = 1;
    createInfo.applicationInfo.engineVersion      = 1;
    createInfo.applicationInfo.apiVersion         = XR_MAKE_VERSION(1, 0, 0);
    createInfo.enabledExtensionCount              = 1;
    createInfo.enabledExtensionNames              = extensions;
    VR_XR_CHECK(p_xrCreateInstance(&createInfo, &g_instance));

    if (!LoadInstanceFunctions())
        return false;

    XrInstanceProperties instanceProps = { XR_TYPE_INSTANCE_PROPERTIES };
    VR_XR_CHECK(p_xrGetInstanceProperties(g_instance, &instanceProps));
    g_steamVR = std::strstr(instanceProps.runtimeName, "SteamVR") != nullptr;
    VR_LOG_INFO("OpenXR: runtime \"%s\" version %u.%u.%u", instanceProps.runtimeName,
                static_cast<unsigned>(XR_VERSION_MAJOR(instanceProps.runtimeVersion)),
                static_cast<unsigned>(XR_VERSION_MINOR(instanceProps.runtimeVersion)),
                static_cast<unsigned>(XR_VERSION_PATCH(instanceProps.runtimeVersion)));

    // System (the headset)
    XrSystemGetInfo systemInfo = { XR_TYPE_SYSTEM_GET_INFO };
    systemInfo.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    const XrResult systemResult = p_xrGetSystem(g_instance, &systemInfo, &g_systemId);
    if (systemResult == XR_ERROR_FORM_FACTOR_UNAVAILABLE)
    {
        VR_LOG_ERROR("OpenXR: no headset available. Is it connected through Virtual Desktop or SteamVR?");
        return false;
    }
    VR_XR_CHECK(systemResult);
    return true;
}

// The loader lets go of the runtime with the instance, so the next one can be another runtime.
void CloseInstance()
{
    if (g_instance == XR_NULL_HANDLE)
        return;
    PFN_xrDestroyInstance destroy = nullptr;
    if (XR_SUCCEEDED(p_xrGetInstanceProcAddr(g_instance, "xrDestroyInstance",
                                             reinterpret_cast<PFN_xrVoidFunction*>(&destroy))) && destroy)
        destroy(g_instance);
    g_instance = XR_NULL_HANDLE;
    g_systemId = XR_NULL_SYSTEM_ID;
}

// steamxr_win32.json of the SteamVR that is running now, or empty. SteamVR is never started from here.
std::wstring RunningSteamVRRuntime()
{
    DWORD id = 0;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return {};
    PROCESSENTRY32W entry = { sizeof(entry) };
    for (BOOL more = Process32FirstW(snapshot, &entry); more && !id; more = Process32NextW(snapshot, &entry))
        if (_wcsicmp(entry.szExeFile, L"vrserver.exe") == 0)
            id = entry.th32ProcessID;
    CloseHandle(snapshot);
    if (!id)
        return {};

    wchar_t path[MAX_PATH * 2] = {};
    DWORD length = ARRAYSIZE(path);
    const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
    const bool known = process && QueryFullProcessImageNameW(process, 0, path, &length);
    if (process)
        CloseHandle(process);
    // ...\SteamVR\bin\win64\vrserver.exe: the file is in the SteamVR folder.
    std::wstring folder = known ? path : L"";
    for (size_t slash; (slash = folder.find_last_of(L'\\')) != std::wstring::npos;)
    {
        folder.resize(slash);
        const std::wstring json = folder + L"\\steamxr_win32.json";
        if (GetFileAttributesW(json.c_str()) != INVALID_FILE_ATTRIBUTES)
            return json;
    }
    VR_LOG_WARN("OpenXR: SteamVR is running but has no support for 32-bit games. Update SteamVR (2.17 or newer).");
    return {};
}

} // namespace
bool Initialize()
{
    if (g_initAttempted)
        return g_session != XR_NULL_HANDLE;
    g_initAttempted = true;

    VR_LOG_INFO("OpenXR: initializing...");

    if (!OpenHeadset())
    {
        // Steam Link and other SteamVR headsets: Windows' default may still be another runtime.
        const std::wstring steamVR = RunningSteamVRRuntime();
        if (steamVR.empty())
            return false;
        VR_LOG_INFO("OpenXR: the default runtime has no headset, but SteamVR is running. Trying SteamVR.");
        CloseInstance();
        SetEnvironmentVariableW(L"XR_RUNTIME_JSON", steamVR.c_str());   // this process only
        if (!OpenHeadset())
            return false;
    }

    VR_XR_CHECK(p_xrGetSystemProperties(g_instance, g_systemId, &g_systemProps));
    VR_LOG_INFO("OpenXR: system \"%s\" (vendor 0x%X), max swapchain %ux%u, tracking: orientation %s, position %s",
                g_systemProps.systemName, static_cast<unsigned>(g_systemProps.vendorId),
                g_systemProps.graphicsProperties.maxSwapchainImageWidth,
                g_systemProps.graphicsProperties.maxSwapchainImageHeight,
                g_systemProps.trackingProperties.orientationTracking ? "yes" : "no",
                g_systemProps.trackingProperties.positionTracking ? "yes" : "no");

    // Views
    uint32_t viewCount = 0;
    VR_XR_CHECK(p_xrEnumerateViewConfigurationViews(g_instance, g_systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                                    0, &viewCount, nullptr));
    std::vector<XrViewConfigurationView> viewConfigs(viewCount, XrViewConfigurationView{ XR_TYPE_VIEW_CONFIGURATION_VIEW });
    VR_XR_CHECK(p_xrEnumerateViewConfigurationViews(g_instance, g_systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                                    viewCount, &viewCount, viewConfigs.data()));
    for (uint32_t i = 0; i < viewCount; ++i)
        VR_LOG_INFO("OpenXR: view %u recommended %ux%u", i, viewConfigs[i].recommendedImageRectWidth,
                    viewConfigs[i].recommendedImageRectHeight);
    if (viewCount != 2)
    {
        VR_LOG_ERROR("OpenXR: expected 2 stereo views, got %u.", viewCount);
        return false;
    }

    // Blend mode
    uint32_t blendCount = 0;
    VR_XR_CHECK(p_xrEnumerateEnvironmentBlendModes(g_instance, g_systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                                   0, &blendCount, nullptr));
    std::vector<XrEnvironmentBlendMode> blendModes(blendCount);
    VR_XR_CHECK(p_xrEnumerateEnvironmentBlendModes(g_instance, g_systemId, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                                   blendCount, &blendCount, blendModes.data()));
    if (blendCount > 0)
        g_blendMode = blendModes[0];

    // D3D11 device on the headset's GPU
    XrGraphicsRequirementsD3D11KHR requirements = { XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR };
    VR_XR_CHECK(p_xrGetD3D11GraphicsRequirementsKHR(g_instance, g_systemId, &requirements));
    if (!CreateD3D11Device(requirements))
        return false;

    // Session
    XrGraphicsBindingD3D11KHR binding = { XR_TYPE_GRAPHICS_BINDING_D3D11_KHR };
    binding.device = g_d3d11;
    XrSessionCreateInfo sessionInfo = { XR_TYPE_SESSION_CREATE_INFO };
    sessionInfo.next     = &binding;
    sessionInfo.systemId = g_systemId;
    VR_XR_CHECK(p_xrCreateSession(g_instance, &sessionInfo, &g_session));

    XrReferenceSpaceCreateInfo spaceInfo = { XR_TYPE_REFERENCE_SPACE_CREATE_INFO };
    spaceInfo.referenceSpaceType                 = XR_REFERENCE_SPACE_TYPE_LOCAL;
    spaceInfo.poseInReferenceSpace.orientation.w = 1.0f;
    VR_XR_CHECK(p_xrCreateReferenceSpace(g_session, &spaceInfo, &g_localSpace));
    spaceInfo.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;   // HUD panel: fixed in front of the head
    if (XR_FAILED(p_xrCreateReferenceSpace(g_session, &spaceInfo, &g_viewSpace)))
        g_viewSpace = XR_NULL_HANDLE;

    if (!ChooseSwapchainFormat())
        return false;

    if (!CreateActions())
        VR_LOG_WARN("OpenXR: motion controllers unavailable; use the keyboard and mouse for menus.");

    VR_LOG_INFO("OpenXR: initialized. Waiting for the session to become READY...");
    return true;
}

void PollEvents()
{
    if (g_instance == XR_NULL_HANDLE || !p_xrPollEvent)
        return;

    for (;;)
    {
        XrEventDataBuffer event = { XR_TYPE_EVENT_DATA_BUFFER };
        if (p_xrPollEvent(g_instance, &event) != XR_SUCCESS)
            break;

        switch (event.type)
        {
        case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED:
            HandleSessionStateChange(reinterpret_cast<const XrEventDataSessionStateChanged&>(event).state);
            break;
        case XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING:
            VR_LOG_WARN("OpenXR: instance loss pending (runtime shutting down).");
            g_sessionRunning = false;
            break;
        case XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING:
            VR_LOG_INFO("OpenXR: reference space changing (recentre).");
            // The recentre moves LOCAL's origin to the headset; lock the height again once it
            // has taken effect.
            g_eyeLockPending = true;
            g_eyeLockAfter   = GetTickCount() + 600;
            g_eyeLockWhy     = "after a recentre";
            break;
        default:
            break;
        }
    }
}

void LockEyeHeight(const char* why)
{
    g_eyeLockPending = true;
    g_eyeLockAfter   = GetTickCount();
    g_eyeLockWhy     = why ? why : "";
}

bool IsRunning()    { return g_sessionRunning; }
bool IsSteamVR()    { return g_steamVR; }
bool FrameBegun()   { return g_frameBegun; }
bool ShouldRender() { return g_frameBegun && g_frameState.shouldRender == XR_TRUE; }
long long DisplayTimeNs() { return g_frameBegun ? g_frameState.predictedDisplayTime : 0; }

bool BeginFrame()
{
    if (!g_sessionRunning || g_frameBegun)
        return false;

    XrFrameWaitInfo waitInfo = { XR_TYPE_FRAME_WAIT_INFO };
    g_frameState = XrFrameState{ XR_TYPE_FRAME_STATE };
    const double waitFrom = NowMs();
    VR_XR_CHECK(p_xrWaitFrame(g_session, &waitInfo, &g_frameState));
    g_paceBegun  = NowMs();
    g_paceWaitMs = g_paceBegun - waitFrom;

    XrFrameBeginInfo beginInfo = { XR_TYPE_FRAME_BEGIN_INFO };
    VR_XR_CHECK(p_xrBeginFrame(g_session, &beginInfo));

    g_frameBegun     = true;
    g_viewsValid     = false;
    g_eyeCaptured[0] = g_eyeCaptured[1] = false;
    g_projectedFilm[0] = g_projectedFilm[1] = false;
    g_menuCaptured   = false;
    ++g_framesBegun;

    if (g_frameState.shouldRender == XR_TRUE)
    {
        XrViewLocateInfo locateInfo = { XR_TYPE_VIEW_LOCATE_INFO };
        locateInfo.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        locateInfo.displayTime           = g_frameState.predictedDisplayTime;
        locateInfo.space                 = g_localSpace;

        XrViewState viewState = { XR_TYPE_VIEW_STATE };
        g_views[0] = XrView{ XR_TYPE_VIEW };
        g_views[1] = XrView{ XR_TYPE_VIEW };
        uint32_t located = 0;
        const XrResult result = p_xrLocateViews(g_session, &locateInfo, &viewState, 2, &located, g_views);

        for (XrView& view : g_views)
            view.pose.position.y -= HeldY();

        const XrViewStateFlags needed = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
        g_viewsValid = XR_SUCCEEDED(result) && located == 2 && (viewState.viewStateFlags & needed) == needed;

        // Eye-height lock: move the space so the eyes' height now is its zero (the game's eye).
        if (g_viewsValid && g_eyeLockPending && static_cast<int>(GetTickCount() - g_eyeLockAfter) >= 0 && p_xrDestroySpace)
        {
            const float eyeY = 0.5f * (g_views[0].pose.position.y + g_views[1].pose.position.y);   // in the current space
            const float lockY = g_eyeLockY + eyeY;                                                // in LOCAL
            XrReferenceSpaceCreateInfo info = { XR_TYPE_REFERENCE_SPACE_CREATE_INFO };
            info.referenceSpaceType                 = XR_REFERENCE_SPACE_TYPE_LOCAL;
            info.poseInReferenceSpace.orientation.w = 1.0f;
            info.poseInReferenceSpace.position.y    = lockY;
            XrSpace moved = XR_NULL_HANDLE;
            g_eyeLockPending = false;
            if (g_steamVR)
            {
                for (XrView& view : g_views)
                    view.pose.position.y -= eyeY;
                if (g_menuPlaced)
                    g_menuPose.position.y -= eyeY;
                g_eyeLockY = lockY;
                VR_LOG_INFO("Eye height locked %s: your eyes were %.1f cm %s the headset's tracking origin; "
                            "that height is now the game's eye height (tracking space kept).", g_eyeLockWhy,
                            std::fabs(lockY) * 100.0f, lockY >= 0.0f ? "above" : "below");
            }
            else if (XR_SUCCEEDED(p_xrCreateReferenceSpace(g_session, &info, &moved)))
            {
                p_xrDestroySpace(g_localSpace);   // the last frame using it has ended
                g_localSpace = moved;
                // Preserve an already placed screen when LOCAL moves up.
                if (g_menuPlaced)
                    g_menuPose.position.y -= eyeY;
                g_eyeLockY   = lockY;
                VR_LOG_INFO("Eye height locked %s: your eyes were %.1f cm %s the headset's tracking origin; "
                            "that height is now the game's eye height.", g_eyeLockWhy, std::fabs(lockY) * 100.0f,
                            lockY >= 0.0f ? "above" : "below");
                locateInfo.space = g_localSpace;
                g_views[0] = XrView{ XR_TYPE_VIEW };
                g_views[1] = XrView{ XR_TYPE_VIEW };
                const XrResult again = p_xrLocateViews(g_session, &locateInfo, &viewState, 2, &located, g_views);
                g_viewsValid = XR_SUCCEEDED(again) && located == 2 && (viewState.viewStateFlags & needed) == needed;
            }
            else
                VR_LOG_WARN("Eye height lock: the moved tracking space could not be made; height left as it was.");
        }

        if (!g_viewsValid && !g_warnedLocate)
        {
            g_warnedLocate = true;
            VR_LOG_WARN("OpenXR: eye poses not valid yet (%s, flags 0x%llX). Put the headset on.",
                        ResultString(result), static_cast<unsigned long long>(viewState.viewStateFlags));
        }
        if (g_viewsValid && !g_loggedFirstViews)
        {
            g_loggedFirstViews = true;
            VR_LOG_INFO("OpenXR: first valid head pose; left eye at (%.3f, %.3f, %.3f) m.",
                        g_views[0].pose.position.x, g_views[0].pose.position.y, g_views[0].pose.position.z);
        }
    }
    return true;
}

bool GetEyePoses(EyePose out[2])
{
    if (!g_frameBegun || !g_viewsValid)
        return false;

    for (int i = 0; i < 2; ++i)
    {
        const XrView& view = g_views[i];
        out[i].orientation[0] = view.pose.orientation.x;
        out[i].orientation[1] = view.pose.orientation.y;
        out[i].orientation[2] = view.pose.orientation.z;
        out[i].orientation[3] = view.pose.orientation.w;
        out[i].position[0]    = view.pose.position.x;
        out[i].position[1]    = view.pose.position.y;
        out[i].position[2]    = view.pose.position.z;
        out[i].angleLeft      = view.fov.angleLeft;
        out[i].angleRight     = view.fov.angleRight;
        out[i].angleUp        = view.fov.angleUp;
        out[i].angleDown      = view.fov.angleDown;
    }
    return true;
}

namespace {

// target: 0 = left eye, 1 = right eye, 2 = menu screen
constexpr int kMenuTarget = 2;

// Draws the laser-pointer dot onto the menu screen image: re-uploads a small
// box around the pointer with a ring drawn into it.
void DrawCursor(ID3D11Texture2D* texture, const D3DLOCKED_RECT& locked, UINT width, UINT height)
{
    const int radius = static_cast<int>(height / 90 > 8 ? height / 90 : 8);
    const int extent = radius + 3;
    const int cx = static_cast<int>(g_cursorU * static_cast<float>(width));
    const int cy = static_cast<int>(g_cursorV * static_cast<float>(height));
    const int x0 = cx - extent > 0 ? cx - extent : 0;
    const int y0 = cy - extent > 0 ? cy - extent : 0;
    const int x1 = cx + extent < static_cast<int>(width) ? cx + extent : static_cast<int>(width);
    const int y1 = cy + extent < static_cast<int>(height) ? cy + extent : static_cast<int>(height);
    if (x1 <= x0 || y1 <= y0)
        return;

    const int boxWidth  = x1 - x0;
    const int boxHeight = y1 - y0;
    const bool bgra     = IsBgraFormat(g_swapchainFormat);
    g_cursorPixels.resize(static_cast<size_t>(boxWidth) * boxHeight * 4);

    for (int y = 0; y < boxHeight; ++y)
    {
        const uint8_t* src = static_cast<const uint8_t*>(locked.pBits) +
                             static_cast<size_t>(y0 + y) * locked.Pitch + static_cast<size_t>(x0) * 4;
        uint8_t* dst = g_cursorPixels.data() + static_cast<size_t>(y) * boxWidth * 4;
        for (int x = 0; x < boxWidth; ++x, src += 4, dst += 4)
        {
            // Source is B,G,R,x
            uint8_t b = src[0], gr = src[1], r = src[2];
            const float dx = static_cast<float>(x0 + x - cx), dy = static_cast<float>(y0 + y - cy);
            const float d  = std::sqrt(dx * dx + dy * dy);
            if (d <= 3.0f || (d >= radius - 3.0f && d <= radius))
            {
                // Centre dot and ring: Area 51 green.
                r = 120; gr = 255; b = 120;
            }
            else if ((d > radius && d <= radius + 2.0f) || (d >= radius - 5.0f && d < radius - 3.0f) ||
                     (d > 3.0f && d <= 4.5f))
            {
                r = gr = b = 0;   // dark outline: visible on light and dark menus
            }
            dst[0] = bgra ? b : r;
            dst[1] = gr;
            dst[2] = bgra ? r : b;
            dst[3] = 255;
        }
    }

    D3D11_BOX box = { static_cast<UINT>(x0), static_cast<UINT>(y0), 0,
                      static_cast<UINT>(x1), static_cast<UINT>(y1), 1 };
    g_d3d11Context->UpdateSubresource(texture, 0, &box, g_cursorPixels.data(), static_cast<UINT>(boxWidth) * 4, 0);
}

// Draws the A prompt (story movies, loading screens, in-game cutscenes) into the
// read-back image, bottom right.
void DrawSkipButton(const D3DLOCKED_RECT& locked, UINT width, UINT height, bool rescue)
{
    const movies::Rect r = movies::SkipButton();
    const int x1 = static_cast<int>(r.u1 * width);
    const int y0 = static_cast<int>(r.v0 * height), y1 = static_cast<int>(r.v1 * height);
    if (y1 <= y0 || x1 > static_cast<int>(width) || y1 > static_cast<int>(height))
        return;
    skip_prompt::Draw(static_cast<uint8_t*>(locked.pBits), locked.Pitch, static_cast<int>(width),
                      static_cast<int>(height), x1, y0, y1, rescue, movies::SkipProgress());
}

// Copies `source` into the next image of `swapchain` on the GPU. On failure the
// caller uses the read-back path, which releases a newer image over this one.
bool CopyOnGpu(IDirect3DDevice9* device, IDirect3DSurface9* source, EyeSwapchain& swapchain, gpu_capture::Target target)
{
    uint32_t imageIndex = 0;
    XrSwapchainImageAcquireInfo acquireInfo = { XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
    if (XR_FAILED(p_xrAcquireSwapchainImage(swapchain.handle, &acquireInfo, &imageIndex)))
        return false;
    XrSwapchainImageWaitInfo waitInfo = { XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
    waitInfo.timeout = XR_INFINITE_DURATION;
    bool ok = false;
    if (XR_SUCCEEDED(p_xrWaitSwapchainImage(swapchain.handle, &waitInfo)))
    {
        ok = gpu_capture::Copy(target, device, source, g_d3d11, g_d3d11Context, swapchain.images[imageIndex].texture);
        if (!ok && !gpu_capture::Waiting())
        {
            g_gpuCaptureOk = false;
            VR_LOG_WARN("Capture: GPU copy not available, using the system-memory read-back.");
        }
    }
    XrSwapchainImageReleaseInfo releaseInfo = { XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
    p_xrReleaseSwapchainImage(swapchain.handle, &releaseInfo);
    return ok;
}

bool CanCopyOnGpu()
{
    return g_gpuCaptureOk && !gpu_capture::Waiting() && GetConfig().gpuCapture && IsBgraFormat(g_swapchainFormat);
}

void SeparateEyes(const char* reason)
{
    if (!g_stereoImage.disabled)
        VR_LOG_WARN("SteamVR stereo: %s. Using separate eyes at %dx%d until resize or device reset.",
                    reason, g_stereoImage.eyeWidth, g_stereoImage.eyeHeight);
    g_stereoImage.disabled = true;
}

bool AcquireStereoImage(int eye, int32_t w, int32_t h)
{
    using gpu_capture::Packing;
    auto& s = g_stereoImage;
    if (!g_steamVR || !GetConfig().enableStereo || w<=0 || h<=0) return false;
    if (eye == 1)
        return s.held && !s.disabled && s.written == 1 && s.eyeWidth == w && s.eyeHeight == h;
    if (eye != 0 || s.held) return false;
    if (s.eyeWidth != w || s.eyeHeight != h)
    {
        // Choose only at a pair boundary. At the observed 8192x8192 limit
        // 1.25x through 1.75x fit vertically. At 2x use one slice per eye.
        s.eyeWidth = w;
        s.eyeHeight = h;
        s.disabled = s.logged = false;
        const auto& limits = g_systemProps.graphicsProperties;
        const auto maxW = limits.maxSwapchainImageWidth;
        const auto maxH = limits.maxSwapchainImageHeight;
        if ((maxW && uint32_t(w)>maxW) || (maxH && uint32_t(h)>maxH))
        {
            SeparateEyes("a single eye exceeds the runtime limit");
            return false;
        }
        if (!maxW || uint32_t(w)<=maxW/2) s.packing = Packing::SideBySide;
        else if (!maxH || uint32_t(h)<=maxH/2) s.packing = Packing::OverUnder;
        else s.packing = Packing::Array;
    }
    if (s.disabled) return false;
    const auto layout = gpu_capture::Layout(s.packing,w,h);
    if (!EnsureSwapchain(s.chain,layout.width,layout.height,"combined stereo",layout.layers))
    {
        DestroySwapchain(s.chain);
        SeparateEyes("the runtime did not accept the combined image size");
        return false;
    }
    XrSwapchainImageAcquireInfo acquire = { XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
    if (XR_FAILED(p_xrAcquireSwapchainImage(s.chain.handle, &acquire, &s.index)))
    {
        SeparateEyes("could not acquire a combined image");
        return false;
    }
    XrSwapchainImageWaitInfo wait = { XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
    wait.timeout = XR_INFINITE_DURATION;
    if (p_xrWaitSwapchainImage(s.chain.handle, &wait) != XR_SUCCESS)
    {
        SeparateEyes("the combined image did not become available");
        DestroySwapchain(s.chain);
        return false;
    }
    s.held = true;
    s.written = 0;
    return true;
}

bool ReleaseStereoImage()
{
    auto& s = g_stereoImage;
    if (!s.held) return true;
    s.held = false;
    s.written = 0;
    XrSwapchainImageReleaseInfo release = { XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
    if (XR_SUCCEEDED(p_xrReleaseSwapchainImage(s.chain.handle, &release))) return true;
    SeparateEyes("could not release the combined image");
    return false;
}

XrSwapchainSubImage EyeImage(int eye)
{
    const auto& s = g_stereoImage;
    if (s.held && s.written == 3)
    {
        const auto layout = gpu_capture::Layout(s.packing,s.eyeWidth,s.eyeHeight);
        return { s.chain.handle, { { eye ? int32_t(layout.rightX) : 0, eye ? int32_t(layout.rightY) : 0 },
                                  { s.eyeWidth,s.eyeHeight } }, eye ? layout.rightLayer : 0u };
    }
    const auto& chain = g_swapchains[eye];
    return { chain.handle, { {0,0}, {chain.width,chain.height} }, 0 };
}

// Put the same stationary cinema screen in each tracked eye. This keeps
// SteamVR on one stereo projection throughout a film and the return to play.
// Both poses are in the same seated space. EndFrame restores HeldY once.
bool FilmScreenForEye(const XrPosef& panel, XrExtent2Df size, const XrView& eye,
                      UINT width, UINT height, screen_overlay::FilmScreen& out)
{
    using namespace DirectX;
    out = {};
    const float left = std::tan(eye.fov.angleLeft), right = std::tan(eye.fov.angleRight);
    const float down = std::tan(eye.fov.angleDown), up = std::tan(eye.fov.angleUp);
    if (!(right > left && up > down && size.width > 0 && size.height > 0)) return false;
    const auto rotation = [](XrQuaternionf q) { return XMVectorSet(q.x, q.y, q.z, q.w); };
    const auto relative = XMVectorSet(panel.position.x - eye.pose.position.x, panel.position.y - eye.pose.position.y,
                                      panel.position.z - eye.pose.position.z, 0);
    struct Corner { float x, y, depth, u, v; } corners[4];
    for (int i = 0; i < 4; ++i)
    {
        const float u = i == 1 || i == 2 ? 1.f : 0.f, v = i >= 2 ? 1.f : 0.f;
        const auto offset = XMVectorSet((u - .5f) * size.width, (.5f - v) * size.height, 0, 0);
        const auto toPoint = XMVectorAdd(relative, XMVector3Rotate(offset, rotation(panel.orientation)));
        XMFLOAT3 p;
        XMStoreFloat3(&p, XMVector3InverseRotate(toPoint, rotation(eye.pose.orientation)));
        if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
        corners[i] = { p.x, p.y, -p.z, u, v };
    }
    // Clip before dividing by depth, including when the player turns away.
    auto emit = [&](Corner p) {
        const float inv = 1.f / p.depth;
        out.points[out.count++] = { (p.x * inv - left) / (right - left) * width - .5f,
                                    (up - p.y * inv) / (up - down) * height - .5f, .5f, inv, p.u, p.v };
    };
    constexpr float nearPlane = .05f;
    Corner a = corners[3];
    for (const Corner& b : corners)
    {
        if ((a.depth >= nearPlane) != (b.depth >= nearPlane))
        {
            const float t = (nearPlane - a.depth) / (b.depth - a.depth);
            emit({ a.x + t * (b.x - a.x), a.y + t * (b.y - a.y), nearPlane,
                   a.u + t * (b.u - a.u), a.v + t * (b.v - a.v) });
        }
        if (b.depth >= nearPlane) emit(b);
        a = b;
    }
    return true;
}

// Project the SteamVR film screen and submit its pose using the same
// adjusted eyes as gameplay. The raw tracking views stay untouched.
XrView FilmView(int eye)
{
    XrView view = g_views[eye];
    float position[3];
    if (g_steamVR && stereo::RenderEyePosition(eye,position,true))
        view.pose.position = {position[0],position[1],position[2]};
    return view;
}

bool CaptureInto(IDirect3DDevice9* device, int target)
{
    if (!ShouldRender() || target < 0 || target > kMenuTarget)
        return false;

    LARGE_INTEGER start, end, frequency;
    QueryPerformanceCounter(&start);

    // 1. Back buffer -> system-memory surface
    IDirect3DSurface9* backBuffer = nullptr;
    if (FAILED(device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuffer)) || !backBuffer)
    {
        if (!g_warnedCapture) { g_warnedCapture = true; VR_LOG_ERROR("Capture: GetBackBuffer failed."); }
        return false;
    }

    D3DSURFACE_DESC desc;
    backBuffer->GetDesc(&desc);
    if (desc.MultiSampleType != D3DMULTISAMPLE_NONE ||
        (desc.Format != D3DFMT_A8R8G8B8 && desc.Format != D3DFMT_X8R8G8B8))
    {
        if (!g_warnedCapture)
        {
            g_warnedCapture = true;
            VR_LOG_ERROR("Capture: unsupported back buffer (format %d, multisample %d). Use 32-bit colour, no AA.",
                         static_cast<int>(desc.Format), static_cast<int>(desc.MultiSampleType));
        }
        backBuffer->Release();
        return false;
    }

    if (g_steamVR && target == 1 && g_eyeCaptured[0] && (desc.Width != g_screenWidth || desc.Height != g_screenHeight))
    {
        // Leave release to EndFrame. Never mix dimensions or replace the
        // first eye's swapchain while the second eye is being captured.
        g_eyeCaptured[0] = g_eyeCaptured[1] = false;
        backBuffer->Release();
        static bool logged = false;
        if (!logged) VR_LOG_INFO("Stereo: resolution changed between eyes. Skipping this pair.");
        logged = true;
        return false;
    }
    g_screenWidth  = desc.Width;
    g_screenHeight = desc.Height;

    // Straight to the headset texture on the GPU, with the pointer or skip prompt drawn
    // into the picture first. Read back only for VR SETTINGS (drawn by the CPU) and loading
    // screens (presented by the game's background thread: no state changes from there).
    const bool showSkip = target == kMenuTarget ? movies::IsSkippablePlaying() : movies::CinemaSkippable();
    const bool showSettings = target == kMenuTarget && vr_settings::IsOpen();
    const bool rescue = target != kMenuTarget && movies::CinemaRescue();
    const bool showCursor = target == kMenuTarget && g_cursorVisible;
    bool skipDrawn = false, cursorDrawn = false, fast = CanCopyOnGpu() && !showSettings &&
        !(target == kMenuTarget && movies::IsLoadingScreen());
    if (fast && showSkip)
    {
        const movies::Rect r = movies::SkipButton();
        fast = skipDrawn = screen_overlay::DrawPrompt(device, backBuffer, static_cast<int>(r.u1 * desc.Width),
                                                      static_cast<int>(r.v0 * desc.Height),
                                                      static_cast<int>(r.v1 * desc.Height), rescue, movies::SkipProgress());
    }
    if (fast && showCursor)
        fast = cursorDrawn = screen_overlay::DrawCursor(device, backBuffer, g_cursorU, g_cursorV);
    IDirect3DSurface9* source = backBuffer;
    if (fast && g_steamVR && g_cinemaMode && !g_menuMode && target < 2 && g_viewsValid &&
        !g_filmUnavailable && GetConfig().cutsceneDepth > 0.f && (target == 0 || g_projectedFilm[0]))
    {
        if (!g_menuPlaced) PlaceMenu(desc.Width, desc.Height);
        screen_overlay::FilmScreen panel;
        IDirect3DSurface9* projected = FilmScreenForEye(g_menuPose, g_menuSize, FilmView(target), desc.Width, desc.Height, panel)
            ? screen_overlay::ProjectFilm(device, backBuffer, panel) : nullptr;
        if (projected)
            source = projected;
        else
        {
            g_filmUnavailable = true;
            VR_LOG_WARN("SteamVR: could not project the film screen. Using the original film layers until device reset.");
        }
    }
    // The menu shares the left eye's slot: never both in one frame, and always the same size.
    const auto slot = target == 1 ? gpu_capture::Right : gpu_capture::Left;
    bool copied = false;
    if (fast && target < 2 && AcquireStereoImage(target, desc.Width, desc.Height))
    {
        auto& s = g_stereoImage;
        copied = s.index < s.chain.images.size() &&
                 gpu_capture::Copy(slot, device, source, g_d3d11, g_d3d11Context, s.chain.images[s.index].texture, s.packing);
        if (copied) s.written |= 1u << target;
        else SeparateEyes("a combined eye copy failed");
    }
    else if (fast && (target == kMenuTarget ? EnsureSwapchain(g_menuSwapchain, desc.Width, desc.Height, "menu screen")
                                            : EnsureEyeSwapchains(desc.Width, desc.Height)))
        copied = CopyOnGpu(device, source, target == kMenuTarget ? g_menuSwapchain : g_swapchains[target], slot);
    if (copied)
    {
        if (target < 2) g_projectedFilm[target] = source != backBuffer;
        backBuffer->Release();
        if (target == kMenuTarget)
        {
            static bool logged = false;
            if (!logged) { logged = true; VR_LOG_INFO("Capture: the menu screen is copied on the GPU."); }
            g_menuCaptured = true;
        }
        else
            g_eyeCaptured[target] = true;
        ++g_eyesCaptured;
        QueryPerformanceCounter(&end);
        QueryPerformanceFrequency(&frequency);
        g_captureMsTotal += 1000.0 * static_cast<double>(end.QuadPart - start.QuadPart) / static_cast<double>(frequency.QuadPart);
        ++g_captureSamples;
        ++g_captureOnGpu;
        return true;
    }

    if (!g_readback || g_readbackWidth != desc.Width || g_readbackHeight != desc.Height || g_readbackFormat != desc.Format)
    {
        if (g_readback)
            g_readback->Release();
        g_readback = nullptr;
        if (FAILED(device->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM,
                                                       &g_readback, nullptr)))
        {
            if (!g_warnedCapture) { g_warnedCapture = true; VR_LOG_ERROR("Capture: CreateOffscreenPlainSurface failed."); }
            backBuffer->Release();
            return false;
        }
        g_readbackWidth  = desc.Width;
        g_readbackHeight = desc.Height;
        g_readbackFormat = desc.Format;
        VR_LOG_INFO("Capture: read-back surface %ux%u created.", desc.Width, desc.Height);
    }

    const HRESULT copyResult = device->GetRenderTargetData(backBuffer, g_readback);
    backBuffer->Release();
    if (FAILED(copyResult))
    {
        if (!g_warnedCapture)
        {
            g_warnedCapture = true;
            VR_LOG_ERROR("Capture: GetRenderTargetData failed (0x%08lX).", static_cast<unsigned long>(copyResult));
        }
        return false;
    }

    // 2. Make sure the target swapchain(s) match the game resolution
    const int32_t width  = static_cast<int32_t>(desc.Width);
    const int32_t height = static_cast<int32_t>(desc.Height);
    const bool haveSwapchain = target == kMenuTarget ? EnsureSwapchain(g_menuSwapchain, width, height, "menu screen")
                                                     : EnsureEyeSwapchains(width, height);
    if (!haveSwapchain)
        return false;

    D3DLOCKED_RECT locked;
    if (FAILED(g_readback->LockRect(&locked, nullptr, (showSkip || showSettings) ? 0 : D3DLOCK_READONLY)))
    {
        if (!g_warnedCapture) { g_warnedCapture = true; VR_LOG_ERROR("Capture: LockRect failed."); }
        return false;
    }
    if (showSkip && !skipDrawn)
        DrawSkipButton(locked, desc.Width, desc.Height, rescue);
    if (showSettings)
        vr_settings::Draw(static_cast<uint8_t*>(locked.pBits), locked.Pitch, static_cast<int>(desc.Width), static_cast<int>(desc.Height));

    // 3. System memory -> OpenXR swapchain image (D3D11)
    EyeSwapchain& swapchain = target == kMenuTarget ? g_menuSwapchain : g_swapchains[target];
    bool ok = false;
    uint32_t imageIndex = 0;
    XrSwapchainImageAcquireInfo acquireInfo = { XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
    if (XR_SUCCEEDED(p_xrAcquireSwapchainImage(swapchain.handle, &acquireInfo, &imageIndex)))
    {
        XrSwapchainImageWaitInfo waitInfo = { XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
        waitInfo.timeout = XR_INFINITE_DURATION;
        if (XR_SUCCEEDED(p_xrWaitSwapchainImage(swapchain.handle, &waitInfo)))
        {
            ID3D11Texture2D* texture = swapchain.images[imageIndex].texture;

            if (IsBgraFormat(g_swapchainFormat))
            {
                // D3D9 X8R8G8B8 / A8R8G8B8 is B,G,R,A in memory: same as DXGI BGRA.
                g_d3d11Context->UpdateSubresource(texture, 0, nullptr, locked.pBits,
                                                  static_cast<UINT>(locked.Pitch), 0);
            }
            else
            {
                // RGBA swapchain: swap R and B, force alpha opaque.
                const size_t rowBytes = static_cast<size_t>(desc.Width) * 4;
                g_swizzle.resize(rowBytes * desc.Height);
                for (UINT y = 0; y < desc.Height; ++y)
                {
                    const uint8_t* src = static_cast<const uint8_t*>(locked.pBits) + static_cast<size_t>(y) * locked.Pitch;
                    uint8_t*       dst = g_swizzle.data() + y * rowBytes;
                    for (UINT x = 0; x < desc.Width; ++x, src += 4, dst += 4)
                    {
                        dst[0] = src[2];
                        dst[1] = src[1];
                        dst[2] = src[0];
                        dst[3] = 255;
                    }
                }
                g_d3d11Context->UpdateSubresource(texture, 0, nullptr, g_swizzle.data(),
                                                  static_cast<UINT>(rowBytes), 0);
            }
            if (showCursor && !cursorDrawn)
                DrawCursor(texture, locked, desc.Width, desc.Height);
            ok = true;
        }

        XrSwapchainImageReleaseInfo releaseInfo = { XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
        p_xrReleaseSwapchainImage(swapchain.handle, &releaseInfo);
    }
    g_readback->UnlockRect();

    if (!ok)
    {
        if (!g_warnedCapture) { g_warnedCapture = true; VR_LOG_ERROR("Capture: could not acquire an OpenXR swapchain image."); }
        return false;
    }

    if (target == kMenuTarget)
        g_menuCaptured = true;
    else
        g_eyeCaptured[target] = true;
    ++g_eyesCaptured;

    QueryPerformanceCounter(&end);
    QueryPerformanceFrequency(&frequency);
    g_captureMsTotal += 1000.0 * static_cast<double>(end.QuadPart - start.QuadPart) / static_cast<double>(frequency.QuadPart);
    ++g_captureSamples;
    return true;
}

} // namespace

bool CaptureEye(IDirect3DDevice9* device, int eye)
{
    return eye >= 0 && eye <= 1 && CaptureInto(device, eye);
}

bool CaptureMenu(IDirect3DDevice9* device)
{
    return CaptureInto(device, kMenuTarget);
}

void SetMenuMode(bool menu)
{
    if (menu == g_menuMode)
        return;
    g_menuMode   = menu;
    g_menuPressHand = -1;
    g_menuPlaced = false;   // re-centre in front of the head each time a menu opens
    VR_LOG_INFO(menu ? "Menu mode: no 3D scene, showing the game on a virtual screen."
                     : "Scene mode: 3D scene detected, back to stereo.");
}

void ReplaceMenu() { g_menuPlaced = false; }

bool HudPanelActive()
{
    return ShouldRender() && !g_menuMode && !g_cinemaMode && g_viewsValid;
}

void ClearHud() { g_hudReady = false; }

bool UploadHud(IDirect3DDevice9* device, IDirect3DSurface9* surface, IDirect3DSurface9* readback, int width, int height)
{
    if (!device || !surface || !readback || width <= 0 || height <= 0 || !ShouldRender())
        return false;
    // Steam Link can accept both head-locked overlays without showing the
    // health/ammo row. Keep the panel private until the stereo pair is ready.
    // VDXR, wrist HUDs and separate-eye fallback still use the XR quads.
    if (g_frontHud.direct) g_hudReady = false;  // A failed route change must not resurrect an old quad.
    g_frontHud.direct = false;
    if (g_steamVR && GetConfig().hudPosition == 0 && GetConfig().enableStereo &&
        !g_stereoImage.disabled && !g_frontHud.disabled && CanCopyOnGpu())
    {
        if (g_frontHud.Prepare(g_d3d11,width,height,static_cast<DXGI_FORMAT>(g_swapchainFormat)) &&
            gpu_capture::Copy(gpu_capture::Hud,device,surface,g_d3d11,g_d3d11Context,g_frontHud.image.Get()))
        {
            g_frontHud.direct = g_hudReady = true;
            g_hudTick = GetTickCount();
            return true;
        }
        // A temporary DXVK setup failure also puts the eyes on readback.
        // Retry the private panel when the eye transfer recovers.
        if (!gpu_capture::Waiting())
        {
            g_frontHud.disabled = true;
            VR_LOG_WARN("SteamVR HUD: private panel unavailable. Using the original overlays until device reset.");
        }
    }
    if (!EnsureSwapchain(g_hudSwapchain, width, height, "HUD panel")) return false;
    if (CanCopyOnGpu() && CopyOnGpu(device, surface, g_hudSwapchain, gpu_capture::Hud))
    {
        g_hudReady = true;
        g_hudTick = GetTickCount();
        return true;
    }
    D3DLOCKED_RECT locked{};
    if (FAILED(device->GetRenderTargetData(surface, readback)) ||
        FAILED(readback->LockRect(&locked, nullptr, D3DLOCK_READONLY)))
        return false;
    const void* data = locked.pBits;
    const int pitch = locked.Pitch;
    UINT rowBytes = static_cast<UINT>(pitch);
    if (!IsBgraFormat(g_swapchainFormat))
    {
        rowBytes = static_cast<UINT>(width) * 4;
        g_hudPixels.resize(static_cast<size_t>(rowBytes) * height);
        for (int y = 0; y < height; ++y)
        {
            const uint8_t* src = static_cast<const uint8_t*>(locked.pBits) + static_cast<size_t>(y) * pitch;
            uint8_t* dst = g_hudPixels.data() + static_cast<size_t>(y) * rowBytes;
            for (int x = 0; x < width; ++x, src += 4, dst += 4)
            {
                dst[0] = src[2]; dst[1] = src[1]; dst[2] = src[0]; dst[3] = src[3];
            }
        }
        data = g_hudPixels.data();
    }
    uint32_t imageIndex = 0;
    XrSwapchainImageAcquireInfo acquireInfo = { XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
    if (XR_FAILED(p_xrAcquireSwapchainImage(g_hudSwapchain.handle, &acquireInfo, &imageIndex)))
    {
        readback->UnlockRect();
        return false;
    }
    XrSwapchainImageWaitInfo waitInfo = { XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
    waitInfo.timeout = XR_INFINITE_DURATION;
    const bool ok = XR_SUCCEEDED(p_xrWaitSwapchainImage(g_hudSwapchain.handle, &waitInfo));
    if (ok)
        g_d3d11Context->UpdateSubresource(g_hudSwapchain.images[imageIndex].texture, 0, nullptr, data, rowBytes, 0);
    XrSwapchainImageReleaseInfo releaseInfo = { XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
    p_xrReleaseSwapchainImage(g_hudSwapchain.handle, &releaseInfo);
    readback->UnlockRect();
    if (ok)
    {
        g_hudReady = true;
        g_hudTick = GetTickCount();
    }
    return ok;
}

bool IsMenuMode()
{
    return g_menuMode;
}

bool IsCinemaMode() { return g_cinemaMode; }

void SetCinemaMode(bool cinema)
{
    if (cinema == g_cinemaMode)
        return;
    g_cinemaMode = cinema;
    if (g_steamVR && !cinema) g_resumePending = true;
    if (cinema && !g_menuMode)
        g_menuPlaced = false;   // in front of the head, like a menu
}

StickPause g_stickPause;

bool PollControllers(ControllerInput& out)
{
    out = ControllerInput{};
    g_cursorVisible = false;
    if (!g_actionsReady || !g_frameBegun || g_sessionState != XR_SESSION_STATE_FOCUSED)
    {
        g_stickPause.Lost();
        g_wasOnScreen = false;
        return false;
    }

    XrActiveActionSet active = { g_actionSet, XR_NULL_PATH };
    XrActionsSyncInfo syncInfo = { XR_TYPE_ACTIONS_SYNC_INFO };
    syncInfo.countActiveActionSets = 1;
    syncInfo.activeActionSets      = &active;
    const XrResult syncResult = p_xrSyncActions(g_session, &syncInfo);
    if (XR_FAILED(syncResult))
    {
        if (!g_warnedSync)
        {
            g_warnedSync = true;
            VR_LOG_WARN("OpenXR: xrSyncActions failed: %s", ResultString(syncResult));
        }
        return false;
    }

    // Trigger with hysteresis; pulling a trigger makes that hand the pointer.
    bool triggerPressed[2]{};
    for (int hand = 0; hand < 2; ++hand)
    {
        const float value  = GetFloat(g_selectAction, hand, &out.triggerValid[hand]);
        if (!out.triggerValid[hand]) continue; // an inactive action is not a release
        const bool  wasDown = g_triggerDown[hand];
        g_triggerDown[hand] = wasDown ? value > 0.35f : value > 0.65f;
        triggerPressed[hand] = g_triggerDown[hand] && !wasDown;
        if (!g_menuMode && triggerPressed[hand])
            g_pointerHand = hand;
    }

    for (int hand = 0; hand < 2; ++hand)
    {
        out.primary[hand]   = GetBool(g_confirmAction, hand);
        out.secondary[hand] = GetBool(g_backAction, hand);
        out.confirm = out.confirm || out.primary[hand];
        out.back    = out.back || out.secondary[hand];
        const XrVector2f stick = GetVector2(g_stickAction, hand);
        out.stick[hand][0] = stick.x;
        out.stick[hand][1] = stick.y;
        if (std::fabs(stick.x) > std::fabs(out.stickX)) out.stickX = stick.x;
        if (std::fabs(stick.y) > std::fabs(out.stickY)) out.stickY = stick.y;
        out.trigger[hand] = out.triggerValid[hand] && g_triggerDown[hand];

        const float grip = GetFloat(g_gripAction, hand, &out.gripValid[hand]);
        if (out.gripValid[hand])
            g_gripDown[hand] = g_gripDown[hand] ? grip > 0.35f : grip > 0.65f;
        out.grip[hand] = out.gripValid[hand] && g_gripDown[hand];
        out.stickClick[hand] = GetBool(g_stickClickAction, hand);
    }
    out.pause = GetBool(g_pauseAction, 0);
    out.click = out.triggerValid[g_pointerHand] && g_triggerDown[g_pointerHand];

    // Both thumbsticks pressed together: the cutscene / menu / 2D screen moves to
    // where the headset looks (pitch included), on the next frame.
    {
        static bool s_bothWas = false;
        const bool both = out.stickClick[0] && out.stickClick[1];
        if (both && !s_bothWas && (g_menuMode || g_cinemaMode))
        {
            g_menuPlaced    = false;
            g_recentreLook  = true;
            VR_LOG_INFO("Screen: both thumbsticks pressed - recentred where the headset looks.");
        }
        s_bothWas = both;
    }
    if (g_steamVR)
    {
        // In a film, both thumbsticks recentre the screen instead.
        const auto stick = g_stickPause.Update(out.stickClick[0], !g_menuMode, g_cinemaMode && out.stickClick[1], GetTickCount64());
        static bool s_pauseWas = false;
        if (stick.pause && !s_pauseWas)
            VR_LOG_INFO("Pause: left thumbstick held (SteamVR keeps the Menu button).");
        s_pauseWas = stick.pause;
        out.pause = out.pause || stick.pause;
        out.stickClick[0] = stick.press;
    }

    out.poseTimeNs=g_frameState.predictedDisplayTime;
    for (int hand = 0; hand < 2; ++hand)
    {
        if (g_aimSpaces[hand] == XR_NULL_HANDLE)
            continue;
        XrSpaceLocation location = { XR_TYPE_SPACE_LOCATION };
        if (XR_FAILED(p_xrLocateSpace(g_aimSpaces[hand], g_localSpace, g_frameState.predictedDisplayTime, &location)))
            continue;
        if (!(location.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT))
            continue;
        out.positionValid[hand] = true;
        out.handPosition[hand][0] = location.pose.position.x;
        out.handPosition[hand][1] = location.pose.position.y - HeldY();
        out.handPosition[hand][2] = location.pose.position.z;
        if (!(location.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))
            continue;
        out.handValid[hand]          = true;
        out.handOrientation[hand][0] = location.pose.orientation.x;
        out.handOrientation[hand][1] = location.pose.orientation.y;
        out.handOrientation[hand][2] = location.pose.orientation.z;
        out.handOrientation[hand][3] = location.pose.orientation.w;
    }

    if (g_menuMode)
    {
        // The title and pause menus use the same pointing hand. Require
        // a fresh pull after the title closes, even if still on the panel.
        static bool wasTitle=false;
        const bool title=movies::StartScreenShowing();
        if (title!=wasTitle || (g_menuPressHand >= 0 && !g_triggerDown[g_menuPressHand]))
            g_menuPressHand = -1;
        wasTitle=title;
        // User, Dec 18: menus kept beeping as the highlight jumped. The game only plays its
        // cursor sound when the highlight really moves, so two inputs were fighting: the
        // left controller's laser and stick against the right's. While the right controller
        // is tracked, menus take the pointer, trigger and stick from it alone (the left
        // controller still works when the right one isn't tracked).
        const bool rightOnly = out.handValid[1];
        if (rightOnly)
        {
            out.stickX = out.stick[1][0];
            out.stickY = out.stick[1][1];
            if (g_menuPressHand == 0) g_menuPressHand = -1;
            g_pointerHand = 1;
        }
        float u = 0.0f, v = 0.0f;
        for (int hand=rightOnly ? 1 : 0;g_menuPressHand<0 && hand<2;++hand)
        {
            if (triggerPressed[hand] && PointAtMenu(hand,u,v))
                g_menuPressHand = g_pointerHand = hand;
        }
        bool onScreen = false;
        if (g_menuPressHand >= 0)
        {
            // Keep the same hand during a drag. When the ray leaves the panel,
            // keep it on the edge or use the last point if tracking is lost.
            if (!PointAtMenu(g_menuPressHand,u,v,true))
            {
                u = g_cursorU;
                v = g_cursorV;
            }
            onScreen = true;
        }
        else if (PointAtMenu(g_pointerHand,u,v))
        {
            onScreen = true;
            g_pointerOffSince = 0;
        }
        else
        {
            // The other hand may be the one pointing at the screen. User, Dec 18: a resting
            // hand that grazes the panel made the pointer jump between hands and the selection
            // fight itself, so the other hand takes over only after the pointing hand has been
            // off the panel for 0.4 s (or when its trigger is pulled, above).
            const DWORD now = GetTickCount();
            if (!g_pointerOffSince) g_pointerOffSince = now ? now : 1;
            const int other = 1 - g_pointerHand;
            if (!rightOnly && now - g_pointerOffSince >= 400 && PointAtMenu(other, u, v))
            {
                g_pointerHand     = other;
                onScreen          = true;
                g_pointerOffSince = 0;
            }
        }
        out.click = g_menuPressHand >= 0;
        if (onScreen)
        {
            out.pointerOnScreen = true;
            out.u = u;
            out.v = v;
            g_cursorVisible = true;
            g_cursorU = u;
            g_cursorV = v;
            if (!g_wasOnScreen)
                Pulse(g_pointerHand, 0.25f, 15000000);   // 15 ms tick when the pointer reaches the screen
        }
        g_wasOnScreen = onScreen;
    }
    else
    {
        g_wasOnScreen = false;
    }

    if (!g_loggedControllers && (out.pointerOnScreen || out.click || out.confirm || out.back || out.pause))
    {
        g_loggedControllers = true;
        VR_LOG_INFO("OpenXR: first controller input received (pointer on screen: %s).",
                    out.pointerOnScreen ? "yes" : "no");
    }
    return true;
}

void GetScreenSize(unsigned& width, unsigned& height)
{
    width  = g_screenWidth;
    height = g_screenHeight;
}

void PulseHand(int hand, float amplitude, float seconds)
{
    if (g_actionsReady && hand >= 0 && hand <= 1)
        Pulse(hand, amplitude, static_cast<XrDuration>(seconds * 1.0e9f));
}

void PulseClick()
{
    if (g_actionsReady)
        Pulse(g_pointerHand, 0.5f, 25000000);
}

// The two original front quads share a head-relative plane. Project each
// with the exact pose, FOV, viewport and slice submitted for that eye.
static bool DrawFrontHud(const XrCompositionLayerProjectionView (&eyes)[2],
                         const XrCompositionLayerQuad& top, const XrCompositionLayerQuad& bottom)
{
    using namespace DirectX;
    auto& s = g_stereoImage;
    if (!s.held || s.written != 3 || s.index >= s.chain.images.size()) return false;
    const auto& a = eyes[0].pose;
    const auto& b = eyes[1].pose;
    const auto centre = XMVectorSet(.5f*(a.position.x+b.position.x),.5f*(a.position.y+b.position.y),
                                    .5f*(a.position.z+b.position.z),0);
    auto quat = [](XrQuaternionf q) { return XMVectorSet(q.x,q.y,q.z,q.w); };
    const auto facing = XMQuaternionSlerp(quat(a.orientation),quat(b.orientation),.5f);
    steam_hud::Panel::Strip strips[2][2]{};
    D3D11_VIEWPORT port[2]{};
    UINT slice[2]{};
    for (int i=0; i<2; ++i)
    {
        const auto& rect = eyes[i].subImage.imageRect;
        const int w=rect.extent.width, h=rect.extent.height;
        if (w<=0 || h<=0) return false;
        port[i] = {float(rect.offset.x),float(rect.offset.y),float(w),float(h),0.f,1.f};
        slice[i] = eyes[i].subImage.imageArrayIndex;
        XrView eye{ XR_TYPE_VIEW };
        eye.pose=eyes[i].pose;
        eye.fov=eyes[i].fov;
        for (int row=0; row<2; ++row)
        {
            const auto& quad = row ? bottom : top;
            const auto& p = quad.pose.position;
            const auto origin = XMVectorAdd(centre,XMVector3Rotate(XMVectorSet(p.x,p.y,p.z,0),facing));
            const XrPosef pose = {{XMVectorGetX(facing),XMVectorGetY(facing),XMVectorGetZ(facing),XMVectorGetW(facing)},
                                  {XMVectorGetX(origin),XMVectorGetY(origin),XMVectorGetZ(origin)}};
            screen_overlay::FilmScreen screen;
            if (!FilmScreenForEye(pose,quad.size,eye,w,h,screen) || screen.count!=4) return false;
            strips[i][row].top=row*.5f;
            for (int k=0; k<4; ++k)
            {
                // D3D9 fan to D3D11 strip, undo the half-pixel offset.
                const auto& v = screen.points[k<2 ? k : 5-k];
                auto& out = strips[i][row].clip[k];
                out[3]=1.f/v.rhw;
                out[0]=(2.f*(v.x+.5f)/w-1.f)*out[3];
                out[1]=(1.f-2.f*(v.y+.5f)/h)*out[3];
                out[2]=.5f*out[3];
            }
        }
    }
    return g_frontHud.Draw(g_d3d11,g_d3d11Context,s.chain.images[s.index].texture,
                           static_cast<DXGI_FORMAT>(g_swapchainFormat),port,slice,strips);
}

void EndFrame()
{
    if (!g_frameBegun)
        return;

    XrCompositionLayerProjectionView projectionViews[2] = { { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW },
                                                            { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW } };
    XrCompositionLayerProjection layer = { XR_TYPE_COMPOSITION_LAYER_PROJECTION };
    XrCompositionLayerQuad       quad  = { XR_TYPE_COMPOSITION_LAYER_QUAD };
    XrCompositionLayerQuad       film[2] = { { XR_TYPE_COMPOSITION_LAYER_QUAD }, { XR_TYPE_COMPOSITION_LAYER_QUAD } };
    XrCompositionLayerQuad       hud   = { XR_TYPE_COMPOSITION_LAYER_QUAD };
    XrCompositionLayerQuad       hudLow = { XR_TYPE_COMPOSITION_LAYER_QUAD };
    const XrCompositionLayerBaseHeader* layers[3] = { nullptr, nullptr, nullptr };
    uint32_t layerCount = 0;
    bool hudFenced = true;

    // A cut can land between the two retail frames. In that case use
    // the one valid shot for both eyes for this display interval only.
    const bool joined = g_stereoImage.held && g_stereoImage.written == 3;
    if (g_stereoImage.held && !joined)
    {
        // A cut, load or fallback interrupted this pair. Never reuse an older half.
        g_eyeCaptured[0] = g_eyeCaptured[1] = false;
        static bool logged = false;
        if (!logged) VR_LOG_INFO("SteamVR stereo: discarded an interrupted pair before submission.");
        logged = true;
    }
    const bool filmReady = g_cinemaMode && !g_menuMode && ShouldRender() && (g_eyeCaptured[0] || g_eyeCaptured[1]);

    if (g_menuMode && g_menuCaptured && ShouldRender() && !g_menuPlaced && g_viewsValid)
        PlaceMenu(g_menuSwapchain.width, g_menuSwapchain.height);
    else if (filmReady && !g_menuPlaced && g_viewsValid)
        PlaceMenu(EyeImage(0).imageRect.extent.width, EyeImage(0).imageRect.extent.height);

    // An interrupted projected pair cannot be reused as a flat quad or
    // combined with an unprojected fallback eye. Wait for a complete pair.
    const bool projected = g_projectedFilm[0] || g_projectedFilm[1];
    const bool pairedFilm = filmReady && g_projectedFilm[0] && g_projectedFilm[1];
    if (filmReady && g_menuPlaced && !projected)
    {
        const bool paired = g_eyeCaptured[0] && g_eyeCaptured[1] && GetConfig().cutsceneDepth > 0.f;
        const int first = g_eyeCaptured[0] ? 0 : 1;
        if (!paired && GetConfig().cutsceneDepth > 0.f)
        {
            static bool logged = false;
            if (!logged) VR_LOG_INFO("World stability: one film image shown to both eyes across an interrupted pair.");
            logged = true;
        }
        for (int eye = first; eye < 2; ++eye)
        {
            film[eye].space                     = g_localSpace;
            film[eye].eyeVisibility             = !paired ? XR_EYE_VISIBILITY_BOTH :
                                                   eye == 0 ? XR_EYE_VISIBILITY_LEFT : XR_EYE_VISIBILITY_RIGHT;
            film[eye].subImage                  = EyeImage(eye);
            film[eye].pose                      = Handed(g_menuPose);
            film[eye].size                      = g_menuSize;
            layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&film[eye]);
            if (!paired) break;
        }
    }
    else if (g_menuMode && g_menuCaptured && ShouldRender() && g_menuPlaced)
    {
        // Flat screen, the same image for both eyes, world-locked in LOCAL space.
        quad.space                     = g_localSpace;
        quad.eyeVisibility             = XR_EYE_VISIBILITY_BOTH;
        quad.subImage.swapchain        = g_menuSwapchain.handle;
        quad.subImage.imageRect.offset = { 0, 0 };
        quad.subImage.imageRect.extent = { g_menuSwapchain.width, g_menuSwapchain.height };
        quad.subImage.imageArrayIndex  = 0;
        quad.pose                      = Handed(g_menuPose);
        quad.size                      = g_menuSize;
        layers[0]  = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
        layerCount = 1;
    }
    else if (!g_menuMode && (pairedFilm || (!g_cinemaMode && !projected)) &&
             ShouldRender() && g_viewsValid && g_eyeCaptured[0] && g_eyeCaptured[1])
    {
        for (int eye = 0; eye < 2; ++eye)
        {
            // Pose/FOV are exactly the ones the eye was rendered with.
            projectionViews[eye].pose = pairedFilm ? FilmView(eye).pose : g_views[eye].pose;
            float rendered[3];
            if (!pairedFilm && stereo::RenderEyePosition(eye, rendered))
                projectionViews[eye].pose.position = {rendered[0], rendered[1], rendered[2]};
            projectionViews[eye].pose = Handed(projectionViews[eye].pose);
            projectionViews[eye].fov                             = g_views[eye].fov;
            projectionViews[eye].subImage                        = EyeImage(eye);
        }
        {
            const XrPosef &a = projectionViews[0].pose, &b = projectionViews[1].pose;
            const float pa[] = { a.position.x, a.position.y, a.position.z }, pb[] = { b.position.x, b.position.y, b.position.z };
            const float qa[] = { a.orientation.x, a.orientation.y, a.orientation.z, a.orientation.w };
            const float qb[] = { b.orientation.x, b.orientation.y, b.orientation.z, b.orientation.w };
            g_eyePair.Add(pa, qa, pb, qb);
        }
        layer.space     = g_localSpace;
        layer.viewCount = 2;
        layer.views     = projectionViews;
        layers[0]       = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer);
        layerCount      = 1;

        // The HUD panel over the scene: HudDistance ahead of the head, or on the inside of
        // the right wrist (the palm side of the forearm, read with the hand turned up).
        const Config& config = GetConfig();
        const bool wrist = config.hudPosition == 1 && g_aimSpaces[1] != XR_NULL_HANDLE;
        // Upload precedes acquisition of the first eye. A transient fallback
        // to separate eyes must not disable the panel on future joined pairs.
        const bool direct = g_steamVR && g_frontHud.direct && !wrist && joined;
        if (!pairedFilm && g_hudReady && GetTickCount() - g_hudTick < 300 &&
            (direct || (!g_frontHud.direct && g_hudSwapchain.handle != XR_NULL_HANDLE && (wrist || g_viewSpace != XR_NULL_HANDLE))))
        {
            const int hudWidth = direct ? g_frontHud.width : g_hudSwapchain.width;
            const int hudHeight = direct ? g_frontHud.height : g_hudSwapchain.height;
            const float aspect = static_cast<float>(hudHeight) / static_cast<float>(hudWidth);
            // User, Dec 18: never outside the headset's view. The front panel spans 72% of the
            // field both eyes share (from this frame's view FOVs) at HudDistance; the HUD's
            // own size is set by how much of the game screen it shows (hud_panel, HUD SIZE).
            float width = 0.22f;
            float downHalf = 0.75f;
            if (!wrist)
            {
                const XrFovf& a = g_views[0].fov;
                const XrFovf& b = g_views[1].fov;
                float hHalf = (std::min)(-(std::max)(a.angleLeft, b.angleLeft), (std::min)(a.angleRight, b.angleRight));
                float vHalf = (std::min)((std::min)(a.angleUp, b.angleUp), -(std::max)(a.angleDown, b.angleDown));
                if (!(hHalf > 0.2f && hHalf < 1.5f)) hHalf = 0.75f;
                if (!(vHalf > 0.2f && vHalf < 1.5f)) vHalf = 0.75f;
                downHalf = -(std::max)(a.angleDown, b.angleDown);
                if (!(downHalf > 0.2f && downHalf < 1.5f)) downHalf = 0.75f;
                const float d = config.hudDistance;
                width = (std::min)(2.f * d * std::tan(0.72f * hHalf), 2.f * d * std::tan(0.72f * vHalf) / aspect);
            }
            hud.layerFlags                = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
            hud.eyeVisibility             = XR_EYE_VISIBILITY_BOTH;
            hud.subImage.swapchain        = g_hudSwapchain.handle;
            hud.subImage.imageRect.offset = { 0, 0 };
            hud.subImage.imageRect.extent = { hudWidth, hudHeight };
            hud.subImage.imageArrayIndex  = 0;
            hud.size                      = { width, width * aspect };
            if (wrist)
            {
                // Aim space: -Z along the pointer, +Y the top of the controller, palm toward -X.
                // Quad facing -X (the palm side), its top toward the fingers, right toward +Y.
                hud.space = g_aimSpaces[1];
                hud.pose.orientation = { -0.5f, -0.5f, 0.5f, 0.5f };
                hud.pose.position    = { -0.045f, -0.03f, 0.17f };
            }
            else
            {
                // User, Dec 18: health and ammo (the bottom half of the image) sit about 3 ft lower
                // at 6 ft, as far as the view allows (bottom edge within 92% of the lower field);
                // the objective text (top half) comes down 30% as far.
                const float d = config.hudDistance, h = width * aspect;
                const float wanted = 0.9f * d / 1.8288f;
                const float room = d * std::tan(0.92f * downHalf) - 0.5f * h;
                // v0.1.12 (user): objective text stays; the bottom row comes back up 1.5 ft (at 6 ft).
                const float drop = (std::max)(0.f, (std::min)(wanted, room)), topDrop = 0.3f * drop;
                const float lowDrop = (std::max)(0.f, drop - 0.4572f * d / 1.8288f);
                const int32_t halfRows = hudHeight / 2;
                hudLow = hud;
                hud.subImage.imageRect.extent    = { hudWidth, halfRows };
                hud.size                         = { width, 0.5f * h };
                hud.space = g_viewSpace;
                hud.pose.orientation = { 0.f, 0.f, 0.f, 1.f };
                hud.pose.position    = { 0.f, 0.25f * h - topDrop, -d };
                hudLow.subImage.imageRect.offset = { 0, halfRows };
                hudLow.subImage.imageRect.extent = { hudWidth, hudHeight - halfRows };
                hudLow.size                      = { width, 0.5f * h };
                hudLow.space = g_viewSpace;
                hudLow.pose.orientation = { 0.f, 0.f, 0.f, 1.f };
                hudLow.pose.position    = { 0.f, -0.25f * h - lowDrop, -d };
                if (direct)
                {
                    const bool drawn = DrawFrontHud(projectionViews,hud,hudLow);
                    hudFenced = !drawn || gpu_capture::FenceHudDraw();
                    if (!drawn || !hudFenced)
                    {
                        g_frontHud.disabled = true;
                        g_hudReady = false;
                        VR_LOG_WARN("SteamVR HUD: %s failed. Returning to overlays on the next update.",
                                    !drawn ? "drawing both eyes" : "GPU completion signal");
                    }
                    else if (g_frontHud.draws == 1 || g_resumePending)
                        VR_LOG_INFO("SteamVR HUD: front panel drawn inside both eyes at %.2f m, %dx%d per eye.",
                                    d,g_stereoImage.eyeWidth,g_stereoImage.eyeHeight);
                }
                else layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&hudLow);
            }
            if (!direct) layers[layerCount++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&hud);
        }
    }

    XrFrameEndInfo endInfo = { XR_TYPE_FRAME_END_INFO };
    endInfo.displayTime          = g_frameState.predictedDisplayTime;
    endInfo.environmentBlendMode = g_blendMode;
    endInfo.layerCount           = layerCount;
    endInfo.layers               = layerCount ? layers : nullptr;

    const double drawn = NowMs();
    // SteamVR composes in another process. The right eye is copied last, so with a busy
    // graphics card it could be read while it still held an older picture.
    bool finishedEyes = true;
    if (g_steamVR && (layerCount || g_stereoImage.held) && GetConfig().steamVRFinishEyes)
    {
        LARGE_INTEGER from, to, frequency;
        QueryPerformanceCounter(&from);
        finishedEyes = gpu_capture::Finish(8);
        if (!finishedEyes)
            ++g_finishLate;
        QueryPerformanceCounter(&to);
        QueryPerformanceFrequency(&frequency);
        const double ms = 1000.0 * static_cast<double>(to.QuadPart - from.QuadPart) / static_cast<double>(frequency.QuadPart);
        g_finishMsTotal += ms;
        g_finishMsWorst = (std::max)(g_finishMsWorst, ms);
        ++g_finishWaits;
    }

    if (!ReleaseStereoImage() || (joined && (!finishedEyes || !hudFenced)))
    {
        static bool warned = false;
        if (!warned) VR_LOG_WARN("SteamVR stereo: skipped a late or unreleased image to keep the eyes together.");
        warned = true;
        layerCount = endInfo.layerCount = 0;
        endInfo.layers = nullptr;
    }
    const double finished = NowMs();
    const XrResult result = p_xrEndFrame(g_session, &endInfo);
    g_frameBegun = false;
    if (layerCount && !g_menuMode)
    {
        const double submitted = NowMs();
        const double parts[] = { g_paceWaitMs, drawn - g_paceBegun, finished - drawn, submitted - finished };
        const auto lastDisplay = g_pacing.lastDisplay;
        pacing::Part slowest;
        const unsigned skipped = g_pacing.Frame(parts, g_frameState.predictedDisplayTime, g_frameState.predictedDisplayPeriod, slowest);
        if (skipped && g_hitchesLogged < 150)
        {
            ++g_hitchesLogged;
            if (g_steamVR && g_lastSteamSubmitMs)
                VR_LOG_INFO("SteamVR hitch: %u missed, %.1f ms between submissions, %.1f ms between predicted displays, "
                            "%llu empty frames in between | wait %.1f, both eyes %.1f, pictures %.1f, hand-over %.1f ms.",
                            skipped, submitted-g_lastSteamSubmitMs, (g_frameState.predictedDisplayTime-lastDisplay)*1.e-6,
                            g_framesEmpty-g_lastSteamEmpty, parts[0], parts[1], parts[2], parts[3]);
            else
                VR_LOG_INFO("Hitch: %u headset frame(s) missed, mostly %s | wait %.1f, both eyes %.1f, pictures %.1f, hand-over %.1f ms.",
                            skipped, pacing::kPartNames[slowest], parts[0], parts[1], parts[2], parts[3]);
        }
        if (g_steamVR) { g_lastSteamSubmitMs = submitted; g_lastSteamEmpty = g_framesEmpty; }
    }

    if (XR_FAILED(result))
    {
        if (joined) SeparateEyes("the runtime rejected the combined frame");
        if (!g_warnedEndFrame)
        {
            g_warnedEndFrame = true;
            VR_LOG_ERROR("OpenXR: xrEndFrame failed: %s", ResultString(result));
        }
        return;
    }

    if (layerCount)
    {
        if (joined && layer.viewCount == 2)
        {
            auto& s = g_stereoImage;
            if (!s.logged || g_resumePending)
                VR_LOG_INFO("SteamVR stereo: both eyes in one %dx%d image, one release per pair. %dx%d per eye, %s.",
                            s.chain.width, s.chain.height, s.eyeWidth, s.eyeHeight,
                            s.packing==gpu_capture::Packing::Array ? "two array layers" :
                            s.packing==gpu_capture::Packing::OverUnder ? "top and bottom" : "side by side");
            s.logged = true;
        }
        if (pairedFilm && layer.viewCount == 2)
        {
            static bool logged = false;
            if (!logged) VR_LOG_INFO("SteamVR film: screen drawn inside both eyes, one stereo projection (%dx%d per eye).",
                                     projectionViews[0].subImage.imageRect.extent.width, projectionViews[0].subImage.imageRect.extent.height);
            logged = true;
        }
        if (g_resumePending && !g_cinemaMode && layer.viewCount == 2)
        {
            g_resumePending = false;
            const auto& a = projectionViews[0].pose.position;
            const auto& b = projectionViews[1].pose.position;
            VR_LOG_INFO("SteamVR after film: both gameplay eyes submitted together, %.1f mm apart, %.2f ms display period.",
                        1000.0 * std::hypot(a.x-b.x, a.y-b.y, a.z-b.z), g_frameState.predictedDisplayPeriod * 1.e-6);
        }
        ++g_framesSubmitted;
        if (!g_loggedFirstSubmit)
        {
            g_loggedFirstSubmit = true;
            if (g_menuMode)
                VR_LOG_INFO("OpenXR: first frame submitted to the headset (menu screen, %dx%d).",
                            g_menuSwapchain.width, g_menuSwapchain.height);
            else
                VR_LOG_INFO("OpenXR: first stereo frame submitted to the headset (%dx%d per eye).",
                            joined ? g_stereoImage.eyeWidth : g_swapchains[0].width,
                            joined ? g_stereoImage.eyeHeight : g_swapchains[0].height);
        }
    }
    else
    {
        ++g_framesEmpty;
    }
}

void OnDeviceReset()
{
    gpu_capture::Reset();   // before the back buffers it reads are released
    if (g_frontHud.direct) g_hudReady = false;
    g_frontHud = {};
    if (g_stereoImage.held)
    {
        ReleaseStereoImage();
        g_eyeCaptured[0] = g_eyeCaptured[1] = false;
    }
    g_stereoImage.disabled = false;
    g_stereoImage.logged = false;
    screen_overlay::OnDeviceReset();
    g_filmUnavailable = false;
    g_gpuCaptureOk = true;
    if (g_readback)
    {
        g_readback->Release();
        g_readback = nullptr;
    }
}

void LogStats()
{
    const double averageMs = g_captureSamples ? g_captureMsTotal / static_cast<double>(g_captureSamples) : 0.0;
    VR_LOG_INFO("OpenXR: session %s (%s) | frames begun %llu, submitted %llu, empty %llu | eye captures %llu, avg %.2f ms (%llu of the last %llu on the GPU)",
                g_sessionRunning ? "running" : "not running", SessionStateName(g_sessionState),
                g_framesBegun, g_framesSubmitted, g_framesEmpty, g_eyesCaptured, averageMs, g_captureOnGpu, g_captureSamples);
    g_captureMsTotal = 0.0;
    if (g_finishWaits)
        VR_LOG_INFO("SteamVR: waited for finished eye pictures %.2f ms on average, %.2f ms at most, %lu of %lu frames still unfinished.",
                    g_finishMsTotal / g_finishWaits, g_finishMsWorst, g_finishLate, g_finishWaits);
    g_finishMsTotal = g_finishMsWorst = 0.0;
    g_finishWaits = g_finishLate = 0;
    if (g_pacing.frames)
    {
        const auto& p = g_pacing;
        const double n = p.frames;
        if (g_steamVR && p.intervals)
            VR_LOG_INFO("SteamVR timing: %.1f submitted frames/s on the headset clock, %.1f requested by SteamVR.",
                        p.PairsPerSecond(), p.RequestedRate());
        VR_LOG_INFO("Frame pacing: %u headset frames missed in %u hitches over %u frames (wait %u, game %u, pictures %u, hand-over %u) | "
                    "average / worst ms: wait %.1f / %.1f, both eyes %.1f / %.1f, pictures %.1f / %.1f, hand-over %.1f / %.1f",
                    p.missed, p.gaps, p.frames, p.blamed[0], p.blamed[1], p.blamed[2], p.blamed[3],
                    p.total[0] / n, p.worst[0], p.total[1] / n, p.worst[1], p.total[2] / n, p.worst[2], p.total[3] / n, p.worst[3]);
        g_pacing.Clear();
    }
    if (g_eyePair.frames)
    {
        const auto& e = g_eyePair;
        VR_LOG_INFO("Eyes handed over: %u pairs | right eye beside the left %.2f to %.2f mm, higher %.2f to %.2f mm, "
                    "back %.2f to %.2f mm, turned %.3f to %.3f deg",
                    e.frames, e.across.low, e.across.high, e.up.low, e.up.high, e.ahead.low, e.ahead.high, e.turned.low, e.turned.high);
        g_eyePair = {};
    }
    g_captureOnGpu   = 0;
    g_captureSamples = 0;
}

} // namespace vr::xr
