cmake_minimum_required(VERSION 3.21)

project(A51VRMod VERSION 0.1.151 LANGUAGES C CXX)

# ---------------------------------------------------------------------------
# Sanity checks: the game (A51.exe) is a 32-bit process, so the proxy
# d3d9.dll must be 32-bit too, and it is built with MSVC.
# ---------------------------------------------------------------------------
if(NOT MSVC)
    message(FATAL_ERROR "A51-VR-Mod must be built with Visual Studio (MSVC).")
endif()

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR
        "A51-VR-Mod must be built as 32-bit (x86).\n"
        "Use:  cmake --preset x86    (or: cmake -B build -A Win32)")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---------------------------------------------------------------------------
# Dependencies (downloaded on first configure; no git needed)
# ---------------------------------------------------------------------------
include(FetchContent)

set(A51VR_MINHOOK_URL
    "https://github.com/TsudaKageyu/minhook/archive/refs/tags/v1.3.3.tar.gz"
    CACHE STRING "MinHook source archive")
set(A51VR_OPENXR_URL
    "https://github.com/KhronosGroup/OpenXR-SDK/archive/refs/tags/release-1.0.34.tar.gz"
    CACHE STRING "OpenXR-SDK source archive (headers + loader)")

# MinHook: we compile its sources straight into our DLL, so SOURCE_SUBDIR
# points at a folder without a CMakeLists.txt (download only, no add_subdirectory).
FetchContent_Declare(minhook
    URL ${A51VR_MINHOOK_URL}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR do-not-add-subdirectory)

# OpenXR-SDK: provides the headers and builds openxr_loader.dll (32-bit).
set(BUILD_TESTS               OFF CACHE BOOL "" FORCE)
set(BUILD_API_LAYERS          OFF CACHE BOOL "" FORCE)
set(BUILD_CONFORMANCE_TESTS   OFF CACHE BOOL "" FORCE)
set(DYNAMIC_LOADER            ON  CACHE BOOL "" FORCE)
FetchContent_Declare(openxr
    URL ${A51VR_OPENXR_URL}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE)

# Headers only. Resolve functions through the Vulkan loader already used
# by DXVK. A native D3D9 setup still works without a Vulkan runtime.
FetchContent_Declare(vkheaders
    URL "https://codeload.github.com/KhronosGroup/Vulkan-Headers/tar.gz/refs/tags/v1.3.296"
    URL_HASH SHA256=e204e0b3c19f622d197df945737f5db913d6621830999b8578d34e80a7c90585
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR do-not-add-subdirectory)
FetchContent_MakeAvailable(minhook openxr vkheaders)

# ---------------------------------------------------------------------------
# The proxy: builds d3d9.dll
# ---------------------------------------------------------------------------
add_library(a51vr_d3d9 SHARED
    src/dllmain.cpp
src/ammo.cpp
    src/muzzle.cpp
    src/beam.cpp
    src/d3d9_proxy.cpp
    src/log.cpp
    src/config.cpp
    src/cull.cpp
    src/hooks.cpp
    src/enemy_stereo.cpp
    src/hangar_slides.cpp
    src/version_label.cpp
    src/vr_menu.cpp
    src/vr_settings.cpp
    src/smooth_text.cpp
    src/skip_prompt.cpp
    src/screen_overlay.cpp
    src/eye_check.cpp
    src/menu_font.cpp
    src/menu_style.cpp
    src/comfort.cpp
    src/hud_panel.cpp
    src/energy_door.cpp
    src/hall_monitor.cpp
    src/hit_shake.cpp
    src/spotlight.cpp
    src/input.cpp
    src/mesh_copy.cpp
    src/meson.cpp
    src/movies.cpp
    src/mutant_vision.cpp
    src/reload.cpp
    src/rifle.cpp
    src/shotgun.cpp
    src/sight.cpp
    src/sound.cpp
    src/stereo.cpp
    src/ui_cursor.cpp
    src/physics.cpp
    src/body.cpp
    src/hazmat.cpp
    src/grenade.cpp
    src/focus.cpp
    src/wheel.cpp
    src/wheel_selection.cpp
    src/scanner.cpp
    src/gamestate.cpp
    src/gpu_capture.cpp
    src/xr_session.cpp

    ${minhook_SOURCE_DIR}/src/buffer.c
    ${minhook_SOURCE_DIR}/src/hook.c
    ${minhook_SOURCE_DIR}/src/trampoline.c
    ${minhook_SOURCE_DIR}/src/hde/hde32.c
    ${minhook_SOURCE_DIR}/src/hde/hde64.c
)

set_target_properties(a51vr_d3d9 PROPERTIES
    OUTPUT_NAME d3d9
    # Static CRT: the mod DLL needs no VC++ redistributable.
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

target_include_directories(a51vr_d3d9 PRIVATE
    src
    ${vkheaders_SOURCE_DIR}/include
    ${minhook_SOURCE_DIR}/include
    ${openxr_SOURCE_DIR}/include)

# package_release.ps1 gives public builds their own version (0.9.0; 0.x shows as "beta v0.x"). Everyday builds show the project's.
set(A51VR_RELEASE_VERSION "" CACHE STRING "Public version shown in the menu; empty = the project version")
if(A51VR_RELEASE_VERSION)
    set(A51VR_SHOWN_VERSION "v${A51VR_RELEASE_VERSION}")
    if(A51VR_RELEASE_VERSION MATCHES "^0\\.")
        set(A51VR_SHOWN_VERSION "beta ${A51VR_SHOWN_VERSION}")
    endif()
    set(A51VR_RELEASE_NOTE ", public v${A51VR_RELEASE_VERSION}")
else()
    set(A51VR_SHOWN_VERSION "v${PROJECT_VERSION}")
    set(A51VR_RELEASE_NOTE "")
endif()

target_compile_definitions(a51vr_d3d9 PRIVATE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    UNICODE
    _UNICODE
    _CRT_SECURE_NO_WARNINGS
    XR_NO_PROTOTYPES              # we load openxr_loader.dll at runtime ourselves
    XR_USE_PLATFORM_WIN32
    XR_USE_GRAPHICS_API_D3D11
    A51VR_MENU_VERSION="${A51VR_SHOWN_VERSION}"
    A51VR_VERSION="hybrid v${PROJECT_VERSION}${A51VR_RELEASE_NOTE}")

target_compile_options(a51vr_d3d9 PRIVATE
    /utf-8
    $<$<COMPILE_LANGUAGE:CXX>:/W4>
    $<$<COMPILE_LANGUAGE:CXX>:/permissive->)

# Third-party MinHook sources: don't hold them to our warning level.
set_source_files_properties(
    ${minhook_SOURCE_DIR}/src/buffer.c
    ${minhook_SOURCE_DIR}/src/hook.c
    ${minhook_SOURCE_DIR}/src/trampoline.c
    ${minhook_SOURCE_DIR}/src/hde/hde32.c
    ${minhook_SOURCE_DIR}/src/hde/hde64.c
    PROPERTIES COMPILE_OPTIONS /W0)

# d3d11/dxgi: the OpenXR session uses a D3D11 device (OpenXR has no D3D9 binding).
# Note: we deliberately do NOT link d3d9.lib -- we ARE d3d9.dll.
target_link_libraries(a51vr_d3d9 PRIVATE d3d11 dxgi)
# dinput8/dxguid: motion controllers are fed to the game through its DirectInput reads.
target_link_libraries(a51vr_d3d9 PRIVATE dinput8 dxguid)
# winmm: magazine sounds (PlaySound from memory).
target_link_libraries(a51vr_d3d9 PRIVATE winmm)
# gdi32: the menus' smooth letters.
target_link_libraries(a51vr_d3d9 PRIVATE gdi32)

# Make sure the loader is built, and put it + the sample ini next to d3d9.dll.
add_dependencies(a51vr_d3d9 openxr_loader)
add_custom_command(TARGET a51vr_d3d9 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            $<TARGET_FILE:openxr_loader> $<TARGET_FILE_DIR:a51vr_d3d9>
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${CMAKE_CURRENT_SOURCE_DIR}/config/vr_mod.ini $<TARGET_FILE_DIR:a51vr_d3d9>
    VERBATIM)

# ---------------------------------------------------------------------------
# "deploy" target: installs into the game folder.
#   - renames the game's DXVK d3d9.dll -> d3d9_dxvk.dll (only the first time)
#   - copies our d3d9.dll + openxr_loader.dll, and vr_mod.ini if missing
# ---------------------------------------------------------------------------
set(A51_GAME_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../Area 51 Game/AREA-51"
    CACHE PATH "Folder containing A51.exe")

add_custom_target(deploy
    COMMAND ${CMAKE_COMMAND}
            -DGAME_DIR=${A51_GAME_DIR}
            -DMOD_DLL=$<TARGET_FILE:a51vr_d3d9>
            -DLOADER_DLL=$<TARGET_FILE:openxr_loader>
            -DINI_FILE=${CMAKE_CURRENT_SOURCE_DIR}/config/vr_mod.ini
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/deploy.cmake
    DEPENDS a51vr_d3d9
    COMMENT "Deploying A51-VR-Mod to ${A51_GAME_DIR}"
    VERBATIM)


