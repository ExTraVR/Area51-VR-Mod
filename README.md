# Area 51 PCVR Mod

Play the PC version of **Area 51** (2005) in VR, with motion controllers. Made by ExTra.

This is a fan-made mod. It contains no game files, so you need your own copy of the game.

> **This is a beta.** It has only been tested on one PC so far, so expect a few rough edges. If something goes wrong, please [open an issue](../../issues) with your headset, your graphics card and `vr_mod.log`.

## Features

- Stereoscopic 3D with full head tracking
- Motion-controlled aiming, with hands and a body in the game's hazmat suit
- Hand-operated guns: eject and insert magazines, rack slides, pump and load the shotgun
- VR scopes for the sniper rifle and SMG
- Weapon wheel, grenades from your hip, and melee by swinging
- A hand-held scanner, with brackets that point to things you can scan
- Seated or standing play, snap or smooth turning, and in-game VR settings
- Sharper, larger menus, and cutscenes on a 3D screen
- Optional: extra checkpoints and level fixes

## Requirements

- **Game:** *Area 51* (2005) for PC, installed and working on your monitor. Use the US version with the official **v1.2** patch, from the retail disc or the free release sponsored by the U.S. Air Force. Other versions, including the European v1.1 patch and Project Dreamland, have not been tested. See the [PCGamingWiki page](https://www.pcgamingwiki.com/wiki/Area_51_(2005)) for patches and help with installing the game.
- **Headset:** a PC VR headset with motion controllers, and an OpenXR runtime that supports 32-bit games. Tested on a Meta Quest Pro through Virtual Desktop (VDXR). Quest 2, 3 and 3S use the same controls and should work the same way. Valve Index controllers have bindings but are untested. Other controllers may not have all the buttons mapped.
- **Graphics card:** up-to-date drivers with Vulkan 1.3 support.
- **System:** Windows 10 or 11 (64-bit).

## Installation

1. **Back up your game.** Make a copy of the whole `AREA-51` folder (the one with `A51.exe`) and keep it somewhere safe.
2. **Download the mod:** get the latest `Area51_PCVR_Mod_vX.X.X.zip` from the [Releases](../../releases) page. The green *Code* button is the source code, not the mod.
3. **Copy everything from the zip** into the `AREA-51` folder, next to `A51.exe`. Say yes to replacing files:
   - `d3d9.dll`: the mod
   - `d3d9_dxvk.dll`: DXVK, which draws the game's graphics
   - `openxr_loader.dll`: connects the mod to your headset
   - `vr_mod.ini` and `dxvk.conf`: settings
   - `VR_Levels`: optional, see the next step
4. **Optional: extra checkpoints and level fixes.** Open the `VR_Levels` folder and run `Install VR levels.cmd`. The mod plays without this step.
5. **Connect your headset** and start your PC VR software. With Virtual Desktop, set its OpenXR runtime to VDXR.
6. **Start the game** with `A51.exe`. The bottom of the main menu shows the mod's version.

**Updating?** Copy the new files over the old ones, but leave out `vr_mod.ini` to keep your settings.

The `README.txt` in the zip lists the controls.

## Troubleshooting

The mod writes `vr_mod.log` in the `AREA-51` folder each time you play. Include it when you report a problem. It can contain folder paths from your PC, so look through it first.

- **Nothing shows in the headset:** connect the headset before you start the game, and check that your OpenXR runtime supports 32-bit games.
- **Crash on launch or broken graphics:** update your graphics driver, and check that both `d3d9.dll` and `d3d9_dxvk.dll` from the zip are in the `AREA-51` folder. DXVK is included, so you don't need to download it.
- **Stuttering:** lower the game's resolution. If it stutters mostly when new things appear, delete the `dxvk.enableGraphicsPipelineLibrary` line from `dxvk.conf`. That line avoids a crash seen on an NVIDIA card, so put it back if the game starts crashing.
- **White outlines or no picture in the headset:** don't force anti-aliasing in your graphics card's control panel.
- **No hands at first:** hold the pistol for a few seconds. The mod learns the pose once and remembers it.

## Uninstall

1. If you installed the extra checkpoints, run `VR_Levels\Undo VR levels.cmd` first, then delete the `VR_Levels` folder.
2. Delete `d3d9.dll`, `d3d9_dxvk.dll`, `openxr_loader.dll`, `dxvk.conf`, `THIRD-PARTY-NOTICES.txt`, `DXVK-LICENSE.txt` and any files starting with `vr_`.
3. Copy `d3d9.dll` and `dxvk.conf` back from your backup, if it has them.

## How it works

The game loads the mod as `d3d9.dll`. The mod passes the graphics calls on to [DXVK](https://github.com/doitsujin/dxvk) and changes them on the way:

```
A51.exe -> d3d9.dll (this mod) -> d3d9_dxvk.dll (DXVK) -> Vulkan
                 |
                 +-> openxr_loader.dll -> OpenXR runtime -> headset
```

- **Stereo:** frames alternate between the left and right eye. Each eye gets its own camera, and enemies are drawn in the same pose for both.
- **Hooks:** [MinHook](https://github.com/TsudaKageyu/minhook) and small patches in memory. `A51.exe` on disk is never changed. Patches to the game's code compare the original bytes first and are skipped if they don't match.
- **Hands and guns:** the game's own arm and weapon models, moved to your controllers as they are drawn.
- **Level changes:** a separate patcher edits the player's own level files. It recognises them by SHA-256 and carries only values made for this mod.

## Build

You need Windows, Visual Studio 2022 with *Desktop development with C++*, and an internet connection the first time, for the libraries.

Make the release zip:

```powershell
powershell -ExecutionPolicy Bypass -File .\package_release.ps1 -Version 0.9.0
```

Or, for development, build only the DLLs. They land in `build\Release`:

```powershell
cmake --preset x86
```

```powershell
cmake --build --preset release
```

The game is a 32-bit program, so the mod must be too. The preset takes care of that.

| Folder | Contents |
|---|---|
| `src/` | The mod |
| `config/` | Default settings (`vr_mod.ini`) |
| `package/` | Files that go in the release zip, and the level patcher |
| `cmake/` | Install script, and the scripts that make the level changes |
| `tests/` | Test programs, run by the `check-*.ps1` scripts |

Many tests read an installed copy of the game from `..\Area 51 Game\AREA-51`. Two of them also need original level files, which are not included.

## Credits

- [DXVK](https://github.com/doitsujin/dxvk) by Philip Rebohle, Joshua Ashton and others (zlib)
- [MinHook](https://github.com/TsudaKageyu/minhook) by Tsuda Kageyu (BSD 2-Clause)
- [OpenXR SDK](https://github.com/KhronosGroup/OpenXR-SDK) and [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) by The Khronos Group (Apache 2.0)

Area 51 belongs to its owners. This mod is not affiliated with or endorsed by them.
