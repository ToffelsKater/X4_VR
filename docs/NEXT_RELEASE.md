# Notes for the next release

Entries for the next GitHub release notes, in release-note wording. Move them into the release
body when publishing, then clear this file.

<!-- Checks still owed from 0.6.0:
     - Linux Steam Frame fix (shared pose): built by the Linux CI only, waits for a Steam Frame player.
     - Flat screen distance and width fields: not checked in the headset yet.
     - Side panels on foot default 0.6 (0.4 overlapped the conversation menu once the HUD scaled):
       not checked in the headset yet.
     - Linux x4vr menu has no Side panels setting yet; it uses the defaults (ship 1, on foot 0.6).
     - 0.6.1: the HUD label check changed for 9.00 too (prefix field); not rechecked on 9.00.
     - GOG: config.xml path taken from PCGamingWiki (Documents\Egosoft\X4\config.xml), not seen on a
       GOG install yet. The VR patches were never checked against GOG's X4.exe.
     - Launcher fit to small screens: tested with a simulated 1080p at 125 % work area only.
     v0.6.3 shipped the GOG and launcher entries as Latest. -->

<!-- v0.7.2 (pre-release) shipped DLSS per eye, the outline fix, the loading picture and the
     graphics settings window. Checks still owed from it: DLAA and the other DLSS modes, ghosting in
     fast motion, GPU cost of the second DLSS evaluation, DLSS under OpenXR. -->

### Launcher

- When "Play X4 in VR" is greyed out, the line under it now says why and what to do: close X4,
  wait while X4 starts or closes, put the X4 VR folder inside the X4 game folder, or download the
  mod again when a file is missing.

### Fixes

- X4 no longer fails to start with "Error with Vulkan runtime ... vkCreateDevice failed with code -3
  (VK_ERROR_INITIALIZATION_FAILED)" when OFXR-Bridge is installed. OFXR-Bridge's Vulkan layer asked
  our layer for its device-creation function in a way our layer didn't answer, so device creation
  failed. Not yet tested with OFXR-Bridge itself.
