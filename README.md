<p align="center">
  <img src="assets/hero.webp" alt="Vice Editor" width="100%">
</p>

# Vice Editor

**Record your game, then direct it.** Vice Editor is a clip recorder and video editor for the PC-playable build of GTA VI, in the spirit of the Rockstar Editor.

It doesn't capture video. It records what happened: where everyone was, how they moved, the cars, the weather and the sound. Open the clip later and the scene is played back in the game, so you can put the camera anywhere, change your mind, and export when it looks right.

> **Early release.** Recording, editing and exporting work, but this is a work in progress. See [Known limits](#known-limits) before you rely on it.

## Features

**Record**
- Press **F5**, or hold **RB + D-pad Right**, to start and stop. A prompt in the bottom right shows that you're recording.
- Clips keep people's full body movement, clothes, weapons and shots, and vehicles with their parts, paint, lights, wheels, doors and damage. The game's sound is saved beside each clip.

**Edit**
- Open **Vice Editor** from the pause menu. The menus are drawn in the game's own style.
- Name a project, pick your clips, and trim and arrange them on a timeline.
- Fly the camera with no distance limit and no collision.
- Set keyframes with Cut, Linear, Smooth, Ease In, Ease Out or Spline between them.
- Let the camera look at, follow, chase or ride along with the player, a car or anyone else in the clip.
- Photo-mode controls for every shot: FOV, roll, focus distance, aperture, shutter speed, exposure, colour, grain, bloom, vignette, lens effects and filters. All of them can be keyframed.
- Undo and redo, mouse, keyboard and controller.

**Export**
- MP4 (H.264 or H.265), MOV (ProRes 422 HQ), WebM (VP9), GIF or a PNG sequence, at 24, 30 or 60 fps, saved wherever you like.
- Rendered frame by frame, so a slow PC takes longer but drops no frames. Motion blur and 1.5x or 2x upscaling are optional.

## Known limits

- Built for one version of the game, **1.0.2.1**. On another version, features that depend on it turn themselves off.
- Only the people and vehicles nearest to you are recorded and played back. Traffic farther off can appear late or be missing.
- Clips recorded before clothes were saved play back with people in other outfits.
- Lighting tools, explosions, facial animation and tyre marks aren't in yet.
- Cloth movement, breaking windows, doors and burnout smoke are the newest parts, and still being tested in the game.

## Requirements

- GTA VI 1.0.2.1 on VODKA, with **[VISE](https://github.com/letilav0/VISE) 0.9.5 or later**. Vice Editor uses `register_pause_entry`, `register_hud`, `register_hook` and the game-UI prompt table.
- **ffmpeg.exe** for every video format. PNG sequence works without it. Vice Editor doesn't ship ffmpeg: put `ffmpeg.exe` in `ViceEditor\`, put it on PATH, or set `FfmpegPath=` in `ViceEditor.ini`.

## Install

1. Install [VISE](https://github.com/letilav0/VISE) for VODKA if you haven't already.
2. Download `ViceEditor.asi` from the [latest release](https://github.com/ttolerantss/ViceEditor/releases/latest).
3. Close the game, then drag `ViceEditor.asi` into VODKA's `plugins` folder. To get there, paste `%LOCALAPPDATA%\VODKA\plugins` into File Explorer's address bar.
4. Start the game. Vice Editor makes a `ViceEditor` folder next to the plugin for your settings, clips and projects.
5. To export video, put `ffmpeg.exe` in that `ViceEditor` folder.

**To update,** drag the new `ViceEditor.asi` over the old one. Your clips, projects and settings are kept.

Prefer to compile it yourself? See [Build](#build), then start from step 3 with `build\ViceEditor.asi`.

## Build

Install **Visual Studio 2022 Build Tools** with the *Desktop development with C++* workload, then run:

```
build.bat
```

The output is `build\ViceEditor.asi`. `build.bat deploy` also copies it to `%VISE_PLUGINS%`.

## Controls

**In game:**
- **F5**, or hold **RB + D-pad Right** for a little over half a second: start or stop recording.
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
| `RecordPadCombo` | `0x0208` | XInput button bits held together (RB + D-pad Right) |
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
| `PauseAutoClose` | `1` | close the pause menu after picking Vice Editor |
| `EditorKey` | `0` | |
| `UiBackend` | `0` | 0 = own click-through window over the game (works with frame generation), 1 = VISE's DX12 overlay |
| `CaptureHookAtStart` | `0` | 1 = hook the frame grab at startup instead of at export |
| `FfmpegPath` | | |
| `ExportSettleFrames` | `2` | frames per render step for streaming and TAA to settle |

See [DESIGN.md](DESIGN.md) for how it works.

## Credits and licences

- **Simple Camera VI** by crxhvrd (MIT): the free camera, camera driver, input, game helpers and VISE host shim. See `LICENSE` and `upstream/`.
- **VISE** by letilav0 (MIT): plugin ABI, game-UI prompt header, the pose-hook approach (AnimPoseBridge) and the HUD natives as used in `photo_mode_director.luau`.
- **ScriptHook VI NativeDB** (CC BY 4.0): native ids.
- **Kerosene** (ACDevkit, MIT): how 1.0.2.1 takes `SET_WEATHER_TYPE`, via Simple Camera.
- **PEVsufferer's ViceCam**: the approach only. It's GPL-3.0, so none of its code is used.

See `THIRD_PARTY_NOTICES.txt` for the full notices.

## Legal

Vice Editor is an unofficial fan project. It is not made, endorsed or supported by Rockstar Games or Take-Two Interactive. Grand Theft Auto and Rockstar Editor are their trademarks. No game files are included: you need your own copy of the game.
