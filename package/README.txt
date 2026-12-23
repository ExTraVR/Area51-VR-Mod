AREA 51 PCVR MOD {{LABEL}} - made by ExTra
================================================

Play the PC version of Area 51 (2005) in VR with motion controllers.
This is a fan-made mod. It contains no game files: you need your own copy of
the game.

This is a beta. It has only been tested on one PC so far, so expect a few rough
edges. If something goes wrong, please report it on the mod's GitHub page and
include vr_mod.log (see PROBLEMS).


WHAT YOU NEED
-------------
- Area 51 (2005) for PC, installed and working on your monitor. Use the US
  version with the official v1.2 patch, from the retail disc or the free release
  sponsored by the U.S. Air Force. Other versions have not been tested. Patches
  and install help: https://www.pcgamingwiki.com/wiki/Area_51_(2005)
- Windows 10 or 11 (64-bit).
- A graphics card with up-to-date drivers that support Vulkan 1.3.
- A PC VR headset with motion controllers, and an OpenXR runtime that supports
  32-bit games. Tested on a Meta Quest Pro through Virtual Desktop (VDXR).
  Quest 2, 3 and 3S use the same controls and should work the same way. Valve
  Index controllers have bindings but are untested. Other controllers may not
  have all the buttons mapped.


INSTALL
-------
Close the game first. The "game folder" is the AREA-51 folder with A51.exe in it.

1. BACK UP the whole game folder: copy it somewhere safe. The mod replaces
   d3d9.dll and dxvk.conf if you have them, and you need those to uninstall it.

   Updating the mod? Skip this step and keep the backup you made the first time.

2. COPY everything from the zip into the game folder. Say yes to replacing files.

       d3d9.dll             the mod
       d3d9_dxvk.dll        DXVK 2.5.3, which draws the game's graphics
       openxr_loader.dll    connects the mod to your headset
       vr_mod.ini           the mod's settings
       dxvk.conf            DXVK settings for VR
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
2. Start the game as usual.
3. The bottom of the main menu shows "{{LABEL}} - made by ExTra".
   Open VR SETTINGS there for comfort, display and weapon options, including
   seated or standing play and snap or smooth turning.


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
Menu button (left)    Pause.
Both sticks pressed   Recentre the menu or cutscene screen.
Swing right hand      Melee.

In menus, point at the screen and pull the trigger.


PROBLEMS
--------
The mod writes vr_mod.log in the game folder each time you play. Include it when
you report a problem. It can contain folder paths from your PC, so look through
it first.

- The game starts but nothing shows in the headset:
  check that the headset is connected before you start the game, and that your
  OpenXR runtime supports 32-bit games.
- The game crashes on launch or looks broken:
  update your graphics driver, and check that both d3d9.dll and d3d9_dxvk.dll
  from the zip are in the game folder.
- The game stutters:
  lower its resolution. If it stutters mostly when new things appear, delete the
  dxvk.enableGraphicsPipelineLibrary line from dxvk.conf. That line avoids a
  crash seen on an NVIDIA card, so put it back if the game starts crashing.
- White outlines, or no picture in the headset:
  don't force anti-aliasing in your graphics card's control panel.
- The log says it could not load d3d9_dxvk.dll:
  copy d3d9_dxvk.dll from the zip into the game folder again.
- The log says d3d9_dxvk.dll is a copy of the mod:
  copy both d3d9.dll and d3d9_dxvk.dll from the zip again, without renaming them.
- Your hands may not appear until you have held the pistol for a few seconds the
  first time. The mod learns the pose once and remembers it.
- Undoing the VR levels: a save made at one of the added checkpoints may not
  load afterwards. Start from an earlier checkpoint or from the mission list.


UNINSTALL
---------
If you installed the VR levels, first run "Undo VR levels.cmd" in the VR_Levels
folder, then delete that folder.

1. Delete d3d9.dll, d3d9_dxvk.dll, openxr_loader.dll, dxvk.conf,
   THIRD-PARTY-NOTICES.txt and DXVK-LICENSE.txt, plus any files starting with
   vr_ (settings and logs the mod wrote).
2. Copy d3d9.dll and dxvk.conf back from your backup, if it has them.


DXVK is by Philip Rebohle, Joshua Ashton and others, and is included unchanged:
https://github.com/doitsujin/dxvk. Its licence is in DXVK-LICENSE.txt. Licences
for the other open-source parts are in THIRD-PARTY-NOTICES.txt.
Area 51 belongs to its owners. This mod is not affiliated with them.
