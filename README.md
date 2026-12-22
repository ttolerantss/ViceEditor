# ViceEditor

A Rockstar Editor-style recorder and editor for GTA VI (build 1.0.2.1 on VODKA / larp), as a VISE plugin.

> **Status (12-22): builds, and is being tested in the game.** The newest changes, listed at the end of DESIGN.md, have only been checked offline.

## What it does

| You asked for | How ViceEditor does it |
|---|---|
| A key, or a held controller combo, starts and stops recording; clips are saved with the mod; a prompt shows bottom right like "Detach Trailer" | **F5**, or hold **both sticks pressed in (L3 + R3)** for 0.6 s, toggles recording. While it records, a "Stop Recording" prompt names the key or the buttons to hold, with a REC dot and timer. Clips are saved to `<VISE plugins>\ViceEditor\Clips\*.veclip`, each with the game's sound beside it as a `.wav`. |
| "ViceEditor" in the pause menu, opening a fullscreen menu like Rockstar Editor's, in GTA VI's style, without Director Mode, Video Gallery and Tutorials | A **Vice Editor** row is added to the pause menu (VISE `register_pause_entry`). It opens a fullscreen menu with *Create New Project / Load Project / Clip Management / Exit ViceEditor*, a description panel and control hints, drawn in the game's pause-menu look (ink panels, white focus rows, pink accent, GTA Art Deco type). |
| De-render the game behind the menu so it's quicker | While the menus show, the world is frozen (time scale 0), there's no traffic or pedestrians, the minimap is off, and the camera looks at empty sky 300 m up behind the opaque menu, so the game draws very little. |
| Name a new project and pick clips | Create New Project asks for a name (keyboard) and then lets you tick clips. |
| Photo mode's camera settings in the same menu style | The project screen has a Photo Studio-style panel top left with tabs **Camera / Effects / Lighting / Clip / Export**: speed, FOV, roll, depth of field, focus distance, aperture, shutter speed (motion blur), shake, aspect ratio, grid, the photo filters with intensity, exposure, contrast, saturation, gamma, shadows, highlights, temperature, tint, vignette, grain, bloom, lens flare, chromatic aberration and mirror. Each row has a one-line description under the panel, and control hints sit bottom right. |
| Keyframes between camera positions with different transitions; camera and lights tracking the car or the player, or any other target | **K / Y** adds a keyframe at the playhead from wherever you've flown the camera. Transitions are *Cut, Linear, Smooth, Ease In, Ease Out, Spline*. Camera modes are *Free, Look At, Follow, Chase, Mounted*, aimed at any recorded entity (the player, their car, a nearby ped or vehicle). Every setting is keyed too, so focus, FOV and look blend between keys. Lights can be fixed in the world, track a target, or move with the camera. |
| No distance limit and no camera collision | The camera is a script camera with no collision and no range clamp, and world streaming follows it (`SET_FOCUS_POS_AND_VEL`). |
| Export to a location and file type of your choice, with optional slow upscaled rendering | **Export** opens a Windows Save dialog. The formats are MP4 (H.264 / H.265), MOV (ProRes 422 HQ), WebM (VP9), GIF and PNG sequence, at 24 / 30 / 60 fps. Rendering is offline and frame by frame, with optional motion-blur sub-frames (4 / 8 / 16) and 1.5x / 2x lanczos upscaling. |

## Requirements

- GTA VI 1.0.2.1 on VODKA / larp, with **VISE 0.9.5** (the version it is tested with). ViceEditor uses `register_pause_entry`, `register_hud`, `register_hook` and the game-UI prompt table.
- **ffmpeg.exe** for every video format. PNG sequence works without it. ViceEditor doesn't ship ffmpeg: put `ffmpeg.exe` in `ViceEditor\`, put it on PATH, or set `FfmpegPath=` in `ViceEditor.ini`.
- **Fonts:** nothing to install. At start ViceEditor reads the GTA Art Deco faces straight out of the game's own `data.rpf` (the Scaleform font library `gfxfontlib_efigs.gfx`), rebuilds them as fonts in memory and uses them for the menus. It only reads the game folder and never writes to it or saves the fonts anywhere. If that fails (another game build), it falls back to any `.ttf` files in `ViceEditor\Fonts\`, then to Segoe UI. Set `GameFolder` or `FontLibOffset` in the ini if needed.
- **ReShade is not needed.**

## Install

1. Build it (see below) and copy `build\ViceEditor.asi` into VISE's `plugins` folder.
2. Start the game. `ViceEditor.ini` and the `Clips`, `Projects` and `Fonts` folders are created next to the plugin on first use.

## Build

Install **Visual Studio 2022 Build Tools** with the *Desktop development with C++* workload, then run:

```
build.bat
```

The output is `build\ViceEditor.asi`. `build.bat deploy` also copies it to `%VISE_PLUGINS%`.

## Controls

**In game:**
- **F5**, or hold **both sticks pressed in (L3 + R3)**: start or stop recording.
- **Vice Editor** row in the pause menu: open the editor.
- Optional: set `EditorKey=` to a virtual-key code to open the editor without the pause menu.

**Editor menus:** arrows / D-pad to move, Enter / A to select, Esc / B to go back. Or the mouse: click rows, tabs and the prompts at the bottom, wheel to scroll.

**Project screen:**

| Action | Keyboard | Controller |
|---|---|---|
| Edit Camera on / off (the camera only moves while it is on) | F, or the first Camera row | A on the first Camera row; B also ends it |
| Fly the camera (Edit Camera on) | WASD + mouse, Space / Ctrl up and down | sticks (no up/down on the pad in the editor: the triggers scrub) |
| Switch tab | Q / E (roll is on the Roll row) | LB / RB |
| Choose or change a setting | arrows | D-pad |
| Play / pause | P | X |
| Scrub | Z / C (Shift for single frames) | LT / RT |
| Jump to start / end (again: the end of the untrimmed recording) | [ and ] (or Home / End) | LT+LB / RT+RB |
| Undo / redo | Ctrl+Z / Ctrl+Y | |
| Trim, scrub, move a keyframe | drag on the timeline (Edit Camera off) | Clip tab: Set Start / End Here |
| Previous / next keyframe | PgUp / PgDn | |
| Add or update keyframe | K, or the Camera row | Y |
| Delete keyframe | Delete, or the Camera row | R3 |
| Hide UI | H | L3 |
| Save | O | |
| Back (saves the project) | Esc | B |

## ViceEditor.ini (`[ViceEditor]`)

| Key | Default | |
|---|---|---|
| `RecordKey` | `0x74` (F5) | virtual-key code |
| `StandInPeds` | `24` | most passers-by staged per clip (those that came closest to you) |
| `StandInVehicles` | `32` | most other cars staged per clip |
| `StandInTotal` | `160` | most stand-ins for the whole project, shared evenly between its clips (each one takes a slot in the game's entity pools) |
| `ReplayShots` | `1` | fire recorded shots again during playback and export (flash, sound, impacts, broken glass) |
| `GameFolder` | read from VODKA's launcher config | where `data.rpf` is, for the fonts |
| `RecordPadCombo` | `0x00C0` | XInput button bits held together (L3 + R3) |
| `RecordPadHoldMs` | `600` | |
| `RecordRate` | `30` | samples per second |
| `RecordRadius` / `RecordPeds` | `60` / `24` | how far off (m) and how many of the nearest people get recorded |
| `RecordVehicleRadius` / `RecordVehicles` | `150` / `40` | the same for cars |
| `MenuMusic` / `MenuMusicVolume` | `1` / `40` | music in the editor's menus, from `ViceEditor\Music` (M or Y in the main menu turns it off and on), and its volume in percent |
| `MuteGameInEditor` | `1` | silence the live game while the editor is open, so only the clip's own sound plays |
| `RecordSound` | `1` | record the game's sound with each clip (this game only: no microphone, no other programs) |
| `NativePrompt` | `0` | 1 = the game's own Stop Recording prompt (on a controller its button is A, so the handbrake also stops the recording) |
| `PromptAction` | `0x5181713D` | the control action the native prompt shows |
| `PauseIconIndex` | `4` | the pause row's stock icon |
| `PauseAutoClose` | `1` | close the pause menu after picking ViceEditor |
| `EditorKey` | `0` | |
| `UiBackend` | `0` | 0 = own click-through window over the game (works with frame generation), 1 = VISE's DX12 overlay |
| `CaptureHookAtStart` | `0` | 1 = hook the frame grab at startup instead of at export |
| `FfmpegPath` | | |
| `ExportSettleFrames` | `2` | frames per render step for streaming and TAA to settle |

See [DESIGN.md](DESIGN.md) for how it works and what's still unverified.

## Credits and licences

- **Simple Camera VI** by crxhvrd (MIT): the free camera, camera driver, input, game helpers and VISE host shim. See `LICENSE` and `upstream/`.
- **VISE** by letilav0 (MIT): plugin ABI, game-UI prompt header, the pose-hook approach (AnimPoseBridge) and the HUD natives as used in `photo_mode_director.luau`.
- **ScriptHook VI NativeDB** (CC BY 4.0): native ids.
- **Kerosene** (ACDevkit, MIT): how 1.0.2.1 takes `SET_WEATHER_TYPE`, via Simple Camera.
- **PEVsufferer's ViceCam**: the approach only. It's GPL-3.0, so none of its code is used.
- The research behind the UI look and photo-mode variables is in `F:\Projects\viprojects\docs\` (private reference).
