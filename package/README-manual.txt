AREA 51 PCVR MOD {{LABEL}} - MANUAL VERSION - made by ExTra
================================================================

Play the PC version of Area 51 (2005) in VR with motion controllers.
This is a fan-made mod. It contains no game files: you need your own copy of
the game.

This version has no installer: you copy the files in yourself. If you would
rather have it done for you, download Area51_PCVR_Mod_v{{VERSION}}.zip instead.
The mod itself is the same.

Made for the single-player campaign. Multiplayer is not supported and has not
been tested. This is a beta, so expect a few rough edges.


QUICK VERSION
-------------
1. Install the free 2008 US release of the game. Don't start it yet.
2. Add the US v1.2 patch, then the DirectX 9 wrappers.
3. Start the game once on your monitor, close it, and back up the folder.
4. Copy everything from this zip into the game folder, replacing files.
5. In UserVConfig.ini, set ScreenWidth to 3840 and ScreenHeight to 2160.
6. Optional: run VR_Levels\Install VR levels.cmd.
7. Connect your headset and start A51.exe.

The order matters. The mod replaces files from the wrappers, so it goes in last.


WHAT YOU NEED
-------------
- Windows 10 or 11 (64-bit), and about 3 GB for the game.
- A graphics card with up-to-date drivers that support Vulkan 1.3.
- A PC VR headset with motion controllers, and an OpenXR runtime that supports
  32-bit games. Tested on a Meta Quest Pro through Virtual Desktop (VDXR) and
  Steam Link. Steam Link needs SteamVR 2.17 or newer.
  Quest 2, 3 and 3S use the same controls and should work the same way. Valve
  Index controllers have bindings but are untested.
- These three downloads from Lulech23's Preservation Project guide:
  https://lucasc.me/post/area-51-2005-windows-10-11-patches-guide

      The game                       about 2.1 GB
      Official updates (US version)  about 60 MB
      DirectX 9 wrappers             about 5 MB

  You don't need the guide's controller support or widescreen cutscenes.
  Other versions of the game have not been tested. The European version and
  Project Dreamland use a different A51.exe and may not work.


INSTALL
-------
The "game folder" is the AREA-51 folder with A51.exe in it.

1. INSTALL THE GAME in a folder outside Program Files, such as
   C:\Games\AREA-51. Don't start it yet: it still has its old copy protection.

2. ADD THE PATCH. Open the updates zip and copy what is inside the folder
   "USA (1.2 MP)" into the game folder. Say yes to replacing files.

3. ADD THE WRAPPERS. Copy the contents of the wrappers zip into the game folder.
   Say yes to replacing files.

4. TEST IT. Start A51.exe on your monitor, then close it. If it closes by itself
   the first time, start it again (see PROBLEMS).

5. BACK UP the whole game folder. You need the backup to uninstall the mod.

6. COPY EVERYTHING FROM THIS ZIP into the game folder. Say yes to replacing
   files.

7. SET THE RESOLUTION. Open UserVConfig.ini in Notepad and set
   ScreenWidth to 3840 and ScreenHeight to 2160. This is RESOLUTION SCALE 1.00,
   and works on any monitor. The game's own default looks blurry in a headset.
   You can change it later in VR SETTINGS.

8. OPTIONAL: extra checkpoints and level fixes. In the game folder, open
   VR_Levels and double-click "Install VR levels.cmd". It changes six of your own
   level files and keeps the originals in VR_Levels\Backup. A level that isn't
   the original version is left alone. The mod plays without this step.


FILES IN THIS ZIP
-----------------
d3d9.dll                The mod. Replaces the wrappers' d3d9.dll.
d3d9_dxvk.dll           DXVK 2.5.3, unchanged. The mod loads it.
openxr_loader.dll       Connects the mod to your headset.
vr_mod.ini              The mod's settings.
vr_mod_*.ini            Hand and gun poses. Without them you have no hands until
vr_scanner_anchor.txt   you have held the pistol for a few seconds.
dxvk.conf               DXVK settings for VR. Replaces the wrappers' file.
dxwrapper.ini           DxWrapper settings for VR. Replaces the wrappers' file,
                        which crashes the game with this mod.
VR_Levels               Optional checkpoints and level fixes.
VR README.txt           This file.
THIRD-PARTY-NOTICES.txt, DXVK-LICENSE.txt    Licences.


UPDATE
------
Close the game and copy the new files over the old ones, except:

- vr_mod.ini: leave it out to keep your settings.
- vr_mod_*.ini and vr_scanner_anchor.txt: leave them out if you already have
  them.

You don't need to run the VR levels step again unless the release notes say so.


{{SHARED}}
PROBLEMS
--------
The mod writes vr_mod.log next to A51.exe each time you play. Windows may show it
as just "vr_mod" with the type "Text Document". Include it when you report a
problem. It can contain folder paths from your PC, so look through it first.

- The game closes right after you start it:
  start it again. The FOV fix in the game's patches (Area51.asi, not part of this
  mod) sometimes fails at startup.
- The game crashes every time, starts without VR, or looks broken:
  the wrappers were probably added after the mod. Copy d3d9.dll, d3d9_dxvk.dll,
  dxvk.conf and dxwrapper.ini from this zip again. Then update your graphics
  driver.
- Nothing shows in the headset:
  connect it before you start the game, and check that your OpenXR runtime
  supports 32-bit games. With Virtual Desktop, choose VDXR.
- "A51.exe not found" when you add the VR levels:
  copy the whole VR_Levels folder into the game folder and run it from there.
- No hands at the start:
  copy the vr_mod_*.ini files from this zip into the game folder.
- The trigger or other buttons do nothing:
  the controllers use the game's default keys. When the game starts, the mod
  renames a UserInputConfig.ini that changes them to
  UserInputConfig.before_vr.ini. If that file is locked or read-only, rename it
  yourself.
- The Menu button opens SteamVR instead of pausing:
  with Steam Link, press the left stick in and hold it to pause.
- Steam Link looks less sharp or less smooth than Virtual Desktop:
  in SteamVR's settings, raise the refresh rate to 90 Hz if your PC can keep up,
  and raise the render resolution.
- The game stutters:
  lower RESOLUTION SCALE in VR SETTINGS and restart the game.
- Recording or streaming:
  use a Window Capture of A51.exe in OBS. Don't minimize the game, or OBS shows
  black. For a smaller window, set DESKTOP VIEW to WINDOW in VR SETTINGS, under
  DISPLAY.
- The window on your monitor causes trouble:
  close the game and set MirrorWindow=0 in vr_mod.ini. If the line isn't there,
  add it under [VR]. That is the game's real fullscreen.
- White outlines, or no picture in the headset:
  don't force anti-aliasing in your graphics card's control panel.


UNINSTALL
---------
The simple way: delete the game folder and use your backup. Copy your saves out
first if they are in it. To remove only the mod:

1. If you added the VR levels, run "Undo VR levels.cmd" in VR_Levels. A save made
   at one of the added checkpoints may not load afterwards.
2. Delete the VR_Levels folder, d3d9.dll, d3d9_dxvk.dll, openxr_loader.dll,
   dxvk.conf, dxwrapper.ini, VR README.txt, THIRD-PARTY-NOTICES.txt,
   DXVK-LICENSE.txt and every file starting with vr_.
3. Copy d3d9.dll, dxvk.conf, dxwrapper.ini and UserVConfig.ini back from your
   backup.
4. If there is a UserInputConfig.before_vr.ini, rename it to UserInputConfig.ini.


DXVK is by Philip Rebohle, Joshua Ashton and others, and is included unchanged:
https://github.com/doitsujin/dxvk. Licences are in DXVK-LICENSE.txt and
THIRD-PARTY-NOTICES.txt.
Area 51 belongs to its owners. This mod is not affiliated with them.
