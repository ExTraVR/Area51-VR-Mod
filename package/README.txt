AREA 51 PCVR MOD {{LABEL}} - made by ExTra
================================================

Play the PC version of Area 51 (2005) in VR with motion controllers.
This is a fan-made mod. It contains no game files: you need your own copy of
the game.

Made for the single-player campaign. Multiplayer is not supported and has not
been tested.

This is a beta. It has only been tested on two PCs so far, so expect a few rough
edges. If something goes wrong, please report it on the mod's GitHub page and
include vr_mod.log (see PROBLEMS).


WHAT YOU NEED
-------------
- Area 51 (2005) for PC, installed and working on your monitor. The mod was made
  and tested on the free 2008 US release (sponsored by the U.S. Air Force) with
  the official v1.2 patch and the DirectX 9 wrappers from Lulech23's Preservation
  Project. To set up the same game, follow this guide:
  https://lucasc.me/post/area-51-2005-windows-10-11-patches-guide
  Other setups have not been tested, including the retail disc and the game
  without the Preservation Project. More install help:
  https://www.pcgamingwiki.com/wiki/Area_51_(2005)
- Windows 10 or 11 (64-bit).
- A graphics card with up-to-date drivers that support Vulkan 1.3.
- A PC VR headset with motion controllers, and an OpenXR runtime that supports
  32-bit games. Tested on a Meta Quest Pro through Virtual Desktop (VDXR) and
  Steam Link. Steam Link needs SteamVR 2.17 or newer.
  Quest 2, 3 and 3S use the same controls and should work the same way. Valve
  Index controllers have bindings but are untested. Other controllers may not
  have all the buttons mapped.


EASY INSTALL
------------
1. Right-click the zip and choose "Extract All".
2. In the extracted folder, double-click "Install Area 51 VR.cmd".
3. Choose "Install everything", or "I already have the game" to add the mod to a
   game you already set up. Then click Install.

"Install everything" downloads about 2.1 GB from the Preservation Project's site
and installs the game, its patches, the mod and the extra checkpoints in a new
folder. It needs 8 GB of free space while it works and about 3 GB afterwards. An
interrupted download continues where it stopped.

Windows may warn you about the file, because it isn't digitally signed. If it
does, click "More info" and then "Run anyway".

The same window can update or remove the mod later.


MANUAL INSTALL
--------------
Install the game's patches and wrappers before the mod. The mod goes in last,
because it replaces some of the same files.

Close the game first. The "game folder" is the AREA-51 folder with A51.exe in it.

1. BACK UP the whole game folder: copy it somewhere safe. The mod replaces
   d3d9.dll, dxvk.conf and dxwrapper.ini if you have them, and you need those to
   uninstall it.

   Updating the mod? Skip this step and keep the backup you made the first time.

2. COPY everything from the zip into the game folder. Say yes to replacing files.

       d3d9.dll             the mod
       d3d9_dxvk.dll        DXVK 2.5.3, which draws the game's graphics
       openxr_loader.dll    connects the mod to your headset
       vr_mod.ini           the mod's settings
       vr_mod_*.ini and     hand and gun poses. Without them you have no hands
       vr_scanner_anchor.txt  until you have held the pistol
       dxvk.conf            DXVK settings for VR
       dxwrapper.ini        DxWrapper settings for VR (the ones that come with
                            the wrappers crash the game with this mod)
       VR_Levels            optional, see step 3

   Updating? Leave out vr_mod.ini to keep your settings.

3. OPTIONAL: extra checkpoints and level fixes.
   In the game folder, open VR_Levels and double-click
   "Install VR levels.cmd". It changes six of your own level files and keeps the
   originals in VR_Levels\Backup. The mod plays without this step, using the
   game's original checkpoints.

   It adds checkpoints in the generator room (first Blue level), after the turret
   room (Excavation 3) and at the maglev drop-off (The Last Exit), and moves the
   ones at the caves gate and the second UFO hangar. It also fixes a few spots in
   Excavation 3 and Ascension that were hard to get through in VR.

   A level that isn't the original version is skipped and left alone.


PLAY
----
1. Connect your headset. With Virtual Desktop, set its OpenXR runtime to VDXR.
   With Steam Link, wait until you see the SteamVR home.
2. Start the game as usual.
3. The bottom of the main menu shows "{{LABEL}} - made by ExTra".
   Open VR SETTINGS there for comfort, display and weapon options, including
   seated or standing play and snap or smooth turning.

With Steam Link, turn SHOW HUD on and set HUD POSITION to IN FRONT to see
health and ammo in both eye images. The wrist HUD and Virtual Desktop with
VDXR keep their existing overlays.

SteamVR now follows IPD in vr_mod.ini for gameplay and films (default 63 mm).
An update keeps your settings. If SteamVRHeadsetIPD=1 is already in the
file, SteamVR uses headset spacing. Set it to 0 to use IPD and restart.


CONTROLS
--------
Left stick            Move. Press: flashlight.
Right stick           Turn. Hold up or down: change weapon. Press: crouch.
Right trigger         Fire.
Left trigger          Fire the left gun with paired guns. Work the slide or side
                      lever on the pistol, SMG and sniper rifle.
Right grip            Raise your hand and hold: weapon wheel. Release to choose.
                      With your eye to a scope: zoom.
Left grip             Take a magazine from your left hip, a grenade from your
                      right hip, rack the pistol, or steady a long gun.
A                     Jump.
B                     Eject the magazine. Shotgun: open or close the side door.
X                     Tap: use or pick up. Hold: scanner.
Y                     Tap: use. Hold: mutant form, once you have it.
Menu button (left)    Pause. With Steam Link this button belongs to SteamVR:
                      press the left stick in and hold it to pause instead.
Both sticks pressed   Recentre the menu or cutscene screen.
Swing right hand      Melee.

In menus, point at the screen and pull the trigger.


PROBLEMS
--------
The mod writes vr_mod.log next to A51.exe each time you play. Windows may show it
as just "vr_mod" with the type "Text Document". Include it when you report a
problem. It can contain folder paths from your PC, so look through
it first.

- The game starts but nothing shows in the headset:
  check that the headset is connected before you start the game, and that your
  OpenXR runtime supports 32-bit games.
- The game closes right after you start it:
  start it again. The FOV fix in the game's patches (Area51.asi, not part of this
  mod) sometimes fails at startup.
- The game crashes every time, or looks broken:
  copy d3d9.dll, d3d9_dxvk.dll and dxwrapper.ini from the zip into the game folder
  again. Installing the wrappers after the mod replaces them. Then update your
  graphics driver.
- The Menu button opens SteamVR instead of pausing:
  with Steam Link, press the left stick in and hold it to pause.
- Steam Link looks less sharp or less smooth than Virtual Desktop:
  in SteamVR's settings, raise the refresh rate to 90 Hz if your PC can keep up,
  and raise the render resolution.
- The game stutters:
  lower its resolution. If it stutters mostly when new things appear, delete the
  dxvk.enableGraphicsPipelineLibrary line from dxvk.conf. That line avoids a
  crash seen on an NVIDIA card, so put it back if the game starts crashing.
- Recording or streaming:
  use a Window Capture of A51.exe in OBS. Don't minimize the game, or OBS shows
  black. For a smaller window, set DESKTOP VIEW to WINDOW in VR SETTINGS, under
  DISPLAY.
- The window on your monitor causes trouble:
  close the game and set MirrorWindow=0 in vr_mod.ini. If the line isn't there,
  add it under [VR]. That is the game's real fullscreen.
- White outlines, or no picture in the headset:
  don't force anti-aliasing in your graphics card's control panel.
- The log says it could not load d3d9_dxvk.dll:
  copy d3d9_dxvk.dll from the zip into the game folder again.
- The log says d3d9_dxvk.dll is a copy of the mod:
  copy both d3d9.dll and d3d9_dxvk.dll from the zip again, without renaming them.
- The controllers use the game's default keys. If you changed them, the mod puts
  the defaults back and keeps yours in UserInputConfig.before_vr.ini.
- The mod looks best at RESOLUTION SCALE 1.00 (VR SETTINGS). The installer sets
  that for you. After a manual install, set it yourself and restart the game.
- Undoing the VR levels: a save made at one of the added checkpoints may not
  load afterwards. Start from an earlier checkpoint or from the mission list.


UNINSTALL
---------
If you used the installer, open it again and choose "Remove the VR mod".

If you installed the mod by hand and added the VR levels, first run "Undo VR levels.cmd" in the VR_Levels
folder, then delete that folder.

1. Delete d3d9.dll, d3d9_dxvk.dll, openxr_loader.dll, dxvk.conf, dxwrapper.ini,
   THIRD-PARTY-NOTICES.txt and DXVK-LICENSE.txt, plus any files starting with
   vr_ (settings and logs the mod wrote).
2. Copy d3d9.dll, dxvk.conf and dxwrapper.ini back from your backup, if it has
   them.
3. If there is a UserInputConfig.before_vr.ini, rename it to UserInputConfig.ini.


DXVK is by Philip Rebohle, Joshua Ashton and others, and is included unchanged:
https://github.com/doitsujin/dxvk. Its licence is in DXVK-LICENSE.txt. Licences
for the other open-source parts are in THIRD-PARTY-NOTICES.txt.
Area 51 belongs to its owners. This mod is not affiliated with them.
