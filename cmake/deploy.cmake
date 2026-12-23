# Run with: cmake -DGAME_DIR=... -DMOD_DLL=... -DLOADER_DLL=... -DINI_FILE=... -P deploy.cmake
cmake_minimum_required(VERSION 3.21)

foreach(var GAME_DIR MOD_DLL LOADER_DLL INI_FILE)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "deploy.cmake: ${var} is not set")
    endif()
endforeach()

if(NOT EXISTS "${GAME_DIR}/A51.exe")
    message(FATAL_ERROR
        "A51.exe not found in '${GAME_DIR}'.\n"
        "Re-configure with -DA51_GAME_DIR=<folder containing A51.exe>")
endif()

set(game_d3d9 "${GAME_DIR}/d3d9.dll")
set(dxvk_d3d9 "${GAME_DIR}/d3d9_dxvk.dll")

# Step 1 (first deploy only): move DXVK's d3d9.dll out of the way.
if(NOT EXISTS "${dxvk_d3d9}")
    if(NOT EXISTS "${game_d3d9}")
        message(FATAL_ERROR "No d3d9.dll (DXVK) found in '${GAME_DIR}'. Nothing to chain to.")
    endif()

    # Never rename our own proxy by mistake.
    file(STRINGS "${game_d3d9}" mod_marker REGEX "A51-VR-Mod" LIMIT_COUNT 1)
    if(mod_marker)
        message(FATAL_ERROR
            "'${game_d3d9}' is already the A51-VR-Mod proxy, but d3d9_dxvk.dll is missing.\n"
            "Put DXVK's original d3d9.dll back as d3d9_dxvk.dll and deploy again.")
    endif()

    file(STRINGS "${game_d3d9}" dxvk_marker REGEX "DXVK" LIMIT_COUNT 1)
    if(NOT dxvk_marker)
        message(WARNING "'${game_d3d9}' does not look like DXVK. Renaming it anyway.")
    endif()

    file(RENAME "${game_d3d9}" "${dxvk_d3d9}")
    message(STATUS "Renamed DXVK d3d9.dll -> d3d9_dxvk.dll")
endif()

# Step 2: install the proxy and the OpenXR loader.
file(COPY_FILE "${MOD_DLL}" "${game_d3d9}")
message(STATUS "Installed proxy  -> ${game_d3d9}")

file(COPY_FILE "${LOADER_DLL}" "${GAME_DIR}/openxr_loader.dll")
message(STATUS "Installed loader -> ${GAME_DIR}/openxr_loader.dll")

# Step 3: sample settings, only if the user has none yet.
if(NOT EXISTS "${GAME_DIR}/vr_mod.ini")
    file(COPY_FILE "${INI_FILE}" "${GAME_DIR}/vr_mod.ini")
    message(STATUS "Installed settings -> ${GAME_DIR}/vr_mod.ini")
endif()

message(STATUS "Done. Launch the game, then read ${GAME_DIR}/vr_mod.log")
