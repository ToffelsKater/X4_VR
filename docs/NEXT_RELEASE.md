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

### Native stereo: DLSS and DLAA

- NVIDIA DLSS now works in native stereo, as upscaling or as DLAA. Each eye gets its own DLSS
  history, so the eyes never blend. The launcher no longer asks you to turn DLSS off in native
  stereo. Keep DLSS frame generation off.
- Motion vectors now follow each eye, so DLSS and other temporal effects don't see the eye
  distance as movement.
- If DLSS fails for the right eye, the right eye shows the picture without DLSS instead of an old
  one, and the log says why.

### Native stereo fixes

- Interaction outlines (the highlight around seats, consoles and other things you can use) now
  line up in the right eye on foot. Before, they sat beside the object.
- A full-screen depth pass that X4 drew for the left eye only is now drawn for both eyes.

### Launcher

- New "Graphics settings..." button under X4 settings: set X4's resolution, DLSS, anti-aliasing,
  shadows, ambient occlusion, glow, textures, level of detail, effect distance, reflections, fog,
  parallax mapping and environment reflections before you start the game. The choices are the
  ones X4's own options menu offers. In native stereo the effects X4 would draw for one eye only
  stay off. Saving backs up config.xml first; X4 must be closed.

### Loading screen

- With SteamVR, X4's loading screen stayed black in the headset. While X4 loads, the screen in
  front of you now shows an X4 Foundations VR picture instead. OpenXR keeps X4's own loading screen.

<!-- Checked in the headset 2026-12-14 (Varjo Aero, SteamVR): DLSS Quality per eye (5,395 evaluations
     per eye, no failures; X4's DLSS output has two layers), eye images equally sharp, HUD unchanged,
     outline fix, loading picture shown during a save load.
     Not checked yet: DLAA and other DLSS modes, ghosting in fast motion, GPU cost, OpenXR. -->
