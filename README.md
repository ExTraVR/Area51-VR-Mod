# Area 51 PCVR Mod

Play the PC version of **Area 51** (2005) in VR, with motion controllers. Made by ExTra.

**[Watch the trailer on YouTube](https://www.youtube.com/watch?v=9WvdMrBPgtg)**

Made for the single-player campaign. Multiplayer is not supported and has not been tested.

This is a fan-made mod. It contains no game files, so you need your own copy of the game.

> **This is a beta.** It has only been tested on two PCs so far, so expect a few rough edges. If something goes wrong, please [open an issue](../../issues) with your headset, your graphics card and `vr_mod.log`.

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

- **Game:** *Area 51* (2005) for PC, installed and working on your monitor. The mod was made and tested on the free 2008 US release (sponsored by the U.S. Air Force) with the official **v1.2** patch and the DirectX 9 wrappers from Lulech23's **Preservation Project**. Follow the [Preservation Project guide](https://lucasc.me/post/area-51-2005-windows-10-11-patches-guide) to set up the same game. Other setups have not been tested, including the retail disc, the game without the Preservation Project, the European v1.1 patch and Project Dreamland. The [PCGamingWiki page](https://www.pcgamingwiki.com/wiki/Area_51_%282005%29) has more help with installing the game.
- **Headset:** a PC VR headset with motion controllers, and an OpenXR runtime that supports 32-bit games. Tested on a Meta Quest Pro through Virtual Desktop (VDXR) and Steam Link. Steam Link needs SteamVR 2.17 or newer. Quest 2, 3 and 3S use the same controls and should work the same way. Valve Index controllers have bindings but are untested. Other controllers may not have all the buttons mapped.
- **Graphics card:** up-to-date drivers with Vulkan 1.3 support.
- **System:** Windows 10 or 11 (64-bit).

## Which download?

| Download | For |
|---|---|
| `Area51_PCVR_Mod_vX.X.X.zip` | **Most players.** An installer sets up the game, its patches and the mod. |
| `Area51_PCVR_Mod_vX.X.X_Manual.zip` | Players who want to copy the files in themselves, and mod managers. No installer. |

The mod is the same in both. Get them from the [Releases](../../releases) page. The green *Code* button is the source code, not the mod.

## Easy install

1. Get the latest `Area51_PCVR_Mod_vX.X.X.zip` from the [Releases](../../releases) page.
2. Right-click the zip and choose **Extract All**.
3. Double-click **`Install Area 51 VR.cmd`**, choose **Install everything** and click **Install**.

It downloads about 2.1 GB from the Preservation Project's site and installs the game, its patches, the mod and the extra checkpoints in a new folder. It needs 8 GB of free space while it works. An interrupted download continues where it stopped, and every file is checked before it is used.

**Already have the game?** Choose **I already have the game** and pick your `AREA-51` folder. The same window can update or remove the mod later.

Windows may warn you about the file, because it isn't digitally signed. If it does, click **More info**, then **Run anyway**.

## Manual install

1. **Set up the game first.** Install its patches and wrappers, and check that it runs on your monitor. The mod goes in last, because it replaces some of the same files.
2. **Back up your game.** Make a copy of the whole `AREA-51` folder (the one with `A51.exe`) and keep it somewhere safe.
3. **Download the mod:** get the latest `Area51_PCVR_Mod_vX.X.X_Manual.zip` from the [Releases](../../releases) page.
4. **Copy everything from the zip** into the `AREA-51` folder, next to `A51.exe`. Say yes to replacing files:
   - `d3d9.dll`: the mod
   - `d3d9_dxvk.dll`: DXVK, which draws the game's graphics
   - `openxr_loader.dll`: connects the mod to your headset
   - `vr_mod.ini`, `dxvk.conf` and `dxwrapper.ini`: settings. The `dxwrapper.ini` that comes with the wrappers crashes the game with this mod.
   - `vr_mod_*.ini` and `vr_scanner_anchor.txt`: hand and gun poses, so you have hands before you find a gun
   - `VR_Levels`: optional, see step 6
5. **Set the resolution.** In `UserVConfig.ini`, set `ScreenWidth` to 3840 and `ScreenHeight` to 2160. This is resolution scale 1.00 and works on any monitor.
6. **Optional: extra checkpoints and level fixes.** Open the `VR_Levels` folder and run `Install VR levels.cmd`. The mod plays without this step.
7. **Connect your headset** and start your PC VR software. With Virtual Desktop, set its OpenXR runtime to VDXR. With Steam Link, wait until you see the SteamVR home.
8. **Start the game** with `A51.exe`. The bottom of the main menu shows the mod's version.

**Updating?** Copy the new files over the old ones, but leave out `vr_mod.ini` to keep your settings, and any `vr_mod_*.ini` and `vr_scanner_anchor.txt` you already have.

**Pausing:** press the left Menu button. With Steam Link and SteamVR, that button belongs to SteamVR, so press the left stick in and **hold** it instead. A short press is still the flashlight.

The README in each zip lists all the controls. The one in the manual zip, `VR README.txt`, also has more detailed manual steps.

## Troubleshooting

The mod writes `vr_mod.log` next to `A51.exe` each time you play. Windows may show it as just "vr_mod" with the type "Text Document". Include it when you report a problem. It can contain folder paths from your PC, so look through it first.

- **Nothing shows in the headset:** connect the headset before you start the game, and check that your OpenXR runtime supports 32-bit games.
- **The game closes right after you start it:** start it again. The FOV fix in the game's patches (`Area51.asi`, not part of this mod) sometimes fails at startup.
- **It crashes every time, or the graphics are broken:** copy `d3d9.dll`, `d3d9_dxvk.dll` and `dxwrapper.ini` from the zip into the `AREA-51` folder again, because installing the wrappers after the mod replaces them. Then update your graphics driver.
- **The Menu button doesn't pause:** with Steam Link and SteamVR, press the left stick in and hold it instead.
- **Steam Link looks choppy.** Try a lower headset refresh rate and check for a forced half-rate frame limit in SteamVR. The mod takes its eye image size from the game's resolution.
- **Stuttering:** lower the game's resolution. If it stutters mostly when new things appear, delete the `dxvk.enableGraphicsPipelineLibrary` line from `dxvk.conf`. That line avoids a crash seen on an NVIDIA card, so put it back if the game starts crashing.
- **Recording or streaming:** use a **Window Capture** of `A51.exe` in OBS. Don't minimize the game, or OBS shows black. For a smaller window, set **DESKTOP VIEW** to **WINDOW** in VR SETTINGS, under DISPLAY.
- **The window on your monitor causes trouble:** close the game and set `MirrorWindow=0` in `vr_mod.ini`. If the line isn't there, add it under `[VR]`. That is the game's real fullscreen.
- **White outlines or no picture in the headset:** don't force anti-aliasing in your graphics card's control panel.
- **Your own key bindings are gone:** the controllers need the game's default keys, so the mod puts them back. Yours are kept in `UserInputConfig.before_vr.ini`.
- **No hands at the start:** copy the `vr_mod_*.ini` files from the zip into the `AREA-51` folder. They hold the hand poses.

### Steam Link HUD and stereo

In **VR SETTINGS**, turn **SHOW HUD** on and choose **IN FRONT** for **HUD POSITION**. With Steam Link, the mod draws the panel directly into both eye images when it can submit them together. The wrist HUD and Virtual Desktop with VDXR keep their existing overlays.

SteamVR can now receive both eyes together at higher resolution scales. If the images are too wide side by side, the mod stacks them vertically or uses two layers of the same image. It falls back to separate images when needed. Busy scenes can still stutter.

### Eye spacing

These options are in the `[VR]` section of `vr_mod.ini`. Restart the game after editing.

| Setting | Effect |
|---|---|
| `SteamVRHeadsetIPD=0` | SteamVR uses `IPD` for gameplay and films. Set this to 1 to use the reported headset spacing in SteamVR. Updates preserve an existing 1. Change it to 0 to use the new default. |
| `IPD=63` | Eye spacing in millimetres for VDXR and for SteamVR with the option above disabled. Use 0 to follow the headset. |

## Uninstall

If you used the installer, open it again and choose **Remove the VR mod**. If you installed the mod by hand:

1. If you installed the extra checkpoints, run `VR_Levels\Undo VR levels.cmd` first, then delete the `VR_Levels` folder.
2. Delete `d3d9.dll`, `d3d9_dxvk.dll`, `openxr_loader.dll`, `dxvk.conf`, `dxwrapper.ini`, `THIRD-PARTY-NOTICES.txt`, `DXVK-LICENSE.txt` and any files starting with `vr_`.
3. Copy `d3d9.dll`, `dxvk.conf`, `dxwrapper.ini` and `UserVConfig.ini` back from your backup, if it has them.
4. If there is a `UserInputConfig.before_vr.ini`, rename it to `UserInputConfig.ini`.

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
powershell -ExecutionPolicy Bypass -File .\package_release.ps1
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
| `package/` | Files that go in the release zip, the installer and the level patcher |
| `cmake/` | Install script, and the scripts that make the level changes |
| `tests/` | Test programs, run by the `check-*.ps1` scripts |

Many tests read an installed copy of the game from `..\Area 51 Game\AREA-51`. Two of them also need original level files, which are not included.

## Support the mod

The mod is free and always will be. If you enjoy it and want to support my work, you can [buy me a coffee](https://buymeacoffee.com/ExTra_VR). Donations are optional and don't unlock anything.

## Credits

- [DXVK](https://github.com/doitsujin/dxvk) by Philip Rebohle, Joshua Ashton and others (zlib)
- [MinHook](https://github.com/TsudaKageyu/minhook) by Tsuda Kageyu (BSD 2-Clause)
- [Area 51 Preservation Project](https://lucasc.me/post/area-51-2005-windows-10-11-patches-guide) by Lulech23, which the mod was built and tested on (not included)
- [OpenXR SDK](https://github.com/KhronosGroup/OpenXR-SDK) and [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers) by The Khronos Group (Apache 2.0)

Area 51 belongs to its owners. This mod is not affiliated with or endorsed by them.
