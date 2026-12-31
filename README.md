<p align="center">
  <img src="assets/hero.webp" alt="Vice Editor" width="100%">
</p>

<p align="center">
  <a href="https://github.com/ttolerantss/ViceEditor/releases/latest"><img src="https://img.shields.io/github/v/release/ttolerantss/ViceEditor?style=flat-square&amp;label=release&amp;color=ff8ab5&amp;labelColor=1b1829" alt="Latest release"></a>
  <a href="https://github.com/ttolerantss/ViceEditor/releases"><img src="https://img.shields.io/github/downloads/ttolerantss/ViceEditor/ViceEditor.asi?style=flat-square&amp;label=downloads&amp;color=5fae6e&amp;labelColor=1b1829" alt="Downloads"></a>
  <a href="#known-limits"><img src="https://img.shields.io/badge/GTA%20VI-1.0.2.1-7a45c4?style=flat-square&amp;labelColor=1b1829" alt="GTA VI 1.0.2.1"></a>
  <a href="https://github.com/letilav0/VISE"><img src="https://img.shields.io/badge/VISE-0.9.5%2B-2a7fff?style=flat-square&amp;labelColor=1b1829" alt="VISE 0.9.5 or later"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-MIT-efb73e?style=flat-square&amp;labelColor=1b1829" alt="MIT license"></a>
</p>

# Vice Editor

**Record your game, then direct it.** Vice Editor is a clip recorder and video editor for the PC-playable build of GTA VI, in the spirit of the Rockstar Editor.

It doesn't capture video. It records what happened: where everyone was, how they moved, the cars, the weather and the sound. Open the clip later and the scene is played back in the game, so you can put the camera anywhere, change your mind, and export when it looks right.

> **Early release.** Recording, editing and exporting work, but this is a work in progress. See [Known limits](#known-limits) before you rely on it.

## How it looks

<p align="center">
  <img src="assets/ui_project.webp" alt="A project open in Vice Editor: camera settings on the left, the project's clips and the current clip's keyframes along the bottom" width="100%">
</p>

<p align="center"><sub>Rendered from the mod's own menu code with sample clips. In the game, your scene is where the plain background is.</sub></p>

<details>
<summary>More: moving the camera, the other tabs and the main menu</summary>
<br>
<p align="center">
  <img src="assets/ui_camera.webp" alt="Edit Camera turned on: the keys that move, turn, roll and zoom the camera are shown along the bottom" width="100%">
</p>
<p align="center">
  <img src="assets/ui_panels.webp" alt="The Effects, Lighting, Clip and Export tabs" width="80%">
</p>
<p align="center">
  <img src="assets/ui_menu.webp" alt="The main menu: Create New Project, Load Project, Clip Management, Radio in Recordings and Exit ViceEditor" width="100%">
</p>
</details>

## Features

**Record**
- Press **F5**, or hold **RB + D-pad Right**, to start and stop. A prompt in the bottom right shows that you're recording.
- Clips keep people's full body movement, clothes, weapons and shots, and vehicles with their parts, paint, lights, wheels, doors and damage. The game's sound is saved beside each clip.
- Animals have places of their own, so a flock of birds doesn't push people out of a clip.
- Your car's radio is silent while a clip records, so each clip in a project can have its own: the station you had on, another one, or none. Set Radio in Recordings to Recorded in the main menu to hear it, and keep it in the clip's sound for good.

**Edit**
- Open **Vice Editor** from the pause menu. The menus are drawn in the game's own style.
- Name a project, pick your clips, and trim and arrange them on a timeline. Add more clips at any time, and use the same one as often as you like.
- Split clips, drag them into order, and copy keyframes or a whole look from one to another.
- Fades from and to black, crossfades, and speed ramps that ease in and out of slow motion. The sound follows.
- Fly the camera with no distance limit and no collision.
- Set keyframes with Cut, Linear, Smooth, Ease In, Ease Out or Spline between them.
- Let the camera look at, follow, chase or ride along with the player, a car or anyone else in the clip.
- Photo-mode controls for every shot: FOV, roll, focus distance, aperture, shutter speed, exposure, color, grain, bloom, vignette, lens effects and filters. All of them can be keyframed.
- A Focus Guide that shows what is in and out of focus while you set up a shot.
- Photo Studio's own lights, placed in the world, on the camera or on a person or car. Set `EditorLights=0` in `ViceEditor.ini` if they cause trouble.
- Undo and redo, mouse, keyboard and controller.
- Works on any screen shape. Aspect Ratio starts at Full Screen; pick another to see its bars while you frame a shot.
- Menus can be [translated](#translations).

**Export**
- MP4 (H.264 or H.265), MOV (ProRes 422 HQ), WebM (VP9), GIF or a PNG sequence, at 24, 30 or 60 fps, saved wherever you like.
- Rendered frame by frame, so a slow PC takes longer but drops no frames. Motion blur and 1.5x or 2x upscaling are optional.

## Known limits

- Built for one version of the game, **1.0.2.1**. On another version, features that depend on it turn themselves off.
- In the editor, a crossfade holds the last picture of the clip that ends. Exports blend both clips moving.
- Only the people and vehicles nearest to you are recorded and played back. Traffic farther off can appear late or be missing.
- Clips recorded before clothes were saved play back with people in other outfits.
- Explosions are saved with new clips but don't play back yet.
- Faces are recorded and played back from 0.1.5 on, but nobody has seen it work in the game yet. Clips recorded before 0.1.5 keep still faces.
- Placed lights and their lamps can be seen and moved, but in our last test they didn't light up the scene.
- Animals may play back in another coat than the one recorded.
- Lighting, a radio for each clip, cloth movement, breaking windows, doors, burnout smoke, tire marks, and dust and dirt from the wheels are the newest parts, and still being tested in the game.

## Requirements

- A legal copy of **GTA VI** (version 1.0.2.1), running on VODKA or [Tequila](https://github.com/recompdev/tequila) with **[VISE](https://github.com/letilav0/VISE) 0.9.5 or later**. Vice Editor uses `register_pause_entry`, `register_hud`, `register_hook` and the game-UI prompt table.
- **On Tequila:** recording, playback and exporting have worked on its Classic version, with a test build of 0.1.5. The finished 0.1.5 hasn't been tried there yet, and 0.1.4 wasn't made for Tequila. Support for Tequila's native version is written but not tested in the game yet.
- **ffmpeg.exe** for every video format. PNG sequence works without it. Vice Editor doesn't ship ffmpeg: put `ffmpeg.exe` in `ViceEditor\`, put it on PATH, or set `FfmpegPath=` in `ViceEditor.ini`.

## Install

1. Install [VISE](https://github.com/letilav0/VISE) for your launcher if you haven't already.
2. Download `ViceEditor.asi` from the [latest release](https://github.com/ttolerantss/ViceEditor/releases/latest).
3. Close the game, then drag `ViceEditor.asi` into VODKA's `plugins` folder. To get there, paste `%LOCALAPPDATA%\VODKA\plugins` into File Explorer's address bar. For Tequila, use the `plugins` folder next to `tequila-launcher.exe`.
4. Start the game. Vice Editor makes a `ViceEditor` folder next to the plugin, with your settings file, clips and projects. There is no installer or script to run.
5. To export video, put `ffmpeg.exe` in that `ViceEditor` folder.

**To update,** drag the new `ViceEditor.asi` over the old one. Your clips, projects and settings are kept.

Prefer to compile it yourself? See [Build](#build), then start from step 3 with `build\ViceEditor.asi`.

## Build

Install **Visual Studio 2022 Build Tools** with the *Desktop development with C++* workload, then run:

```
build.bat
```

The output is `build\ViceEditor.asi`. `build.bat deploy` also copies it to `%VISE_PLUGINS%`.

### On Linux

`build.sh` makes a native mod, for PengVIn and for [VISE's Linux bundle](https://github.com/letilav0/VISE). It is not for Proton or Wine: those load the Windows `.asi`.

```sh
./build.sh           # needs clang, pkg-config, and the development files of xcb and libpulse
./tools/test.sh      # optional: needs Xvfb and xcb-xtest
```

- **PengVIn** (0.3.2 or later): copy the folder `build/vice-editor` into PengVIn's `mods` folder, and switch on **Vice Editor** and **VISE** under Mods in the launcher. It works on Wayland and X11. Clips, settings and the log are in `mods/.pengvin/data/vice-editor/ViceEditor`.
- **VISE's Linux bundle**: copy `build/ViceEditor.so` into VISE's `plugins` folder. The game's window has to be on X11 or XWayland, and controllers need read access to `/dev/input`.

**F12** starts and stops recording here, not F5, which PengVIn's Villain Wear mod takes (`RecordKey` in `ViceEditor.ini`). **F6** opens the editor (`EditorKey`); with PengVIn there is also the row in the pause menu.

This version has been tested in PengVIn's and VISE's own code with a stand-in for the game, **but not in the game itself yet**. What is different from Windows:

- Exports use `ffmpeg` from `PATH`. There is no save dialog: files go to `ViceEditor/Exports`, or to `ExportFolder` in the ini.
- The game's HUD is only hidden by the game's own switches, so parts of it (the minimap, for one) may stay in exports.
- Sound needs PipeWire or PulseAudio, and deleting clips needs `gio`, which puts them in the trash.
- With PengVIn it doesn't look for updates: mods have no network there.
- If an exported frame is one behind, raise `CaptureFrames` (2) in the ini.

## Controls

These are the defaults. Nearly all of them can be changed in [ViceEditor.ini](#settings-and-keybinds).

**In game:**
- **F5**, or hold **RB + D-pad Right** for a little over half a second: start or stop recording.
- **Vice Editor** row in the pause menu: open the editor.
- Optional: give `EditorKey=` a key in `ViceEditor.ini` to open the editor without the pause menu.

**Editor menus:** arrows / D-pad to move, Enter / A to select, Esc / B to go back. Or the mouse: click rows, tabs and the prompts at the bottom, wheel to scroll.

**Project screen:**

| Action | Keyboard | Controller |
|---|---|---|
| Edit Camera on / off (the camera only moves while it is on) | F, or the first Camera row | A on the first Camera row; B also ends it |
| Move the camera (Edit Camera on, as are the next four) | WASD; Shift faster, Alt slower | left stick |
| Turn the camera | mouse, or the arrows | right stick |
| Camera down / up | Ctrl / Space | LT / RT |
| Roll the camera | Q / E | LB / RB |
| Camera speed; zoom | wheel; - and + | Speed and Field of View rows |
| Move Light on / off, on the Lighting tab: the camera's controls move, turn and roll the light instead | L, or the first Lighting row | A on the first Lighting row; B also ends it |
| Switch tab (Edit Camera off) | Q / E | LB / RB |
| Choose or change a setting; held, sliders speed up | arrows (Edit Camera off) | D-pad |
| Play / pause | P | X |
| Scrub | Z / C (Shift for single frames) | LT / RT (Edit Camera off) |
| Jump to the next stop: keyframe, speed point, clip start / end, then the clip beside it | [ and ] (or Home / End) | LT+LB / RT+RB |
| Undo / redo | Ctrl+Z / Ctrl+Y | |
| Move the playhead, trim, move a keyframe | drag on the timeline (Edit Camera off); the playhead by its head or anywhere on the track | Clip tab: Set Start / End Here |
| Split the clip at the playhead | Ctrl+K | Clip tab: Split Here |
| Copy / paste: the keyframe at the playhead, or with none there, the look | Ctrl+C / Ctrl+V | Camera and Effects tabs |
| Move a clip | drag it on the project bar | Clip tab: Move Clip Earlier / Later |
| Zoom the timeline; move along it | wheel over it, or + and -; Shift + wheel | |
| Drag without catching on marks | hold Shift | |
| Previous / next keyframe | PgUp / PgDn | |
| Add or update keyframe | K, or the Camera row | Y |
| Delete keyframe | Delete, or the Camera row | R3 |
| Hide UI | H | L3 |
| Hide / show your character | J | |
| Game camera / free camera | G | |
| Save | O | |
| Back (saves the project) | Esc | B |

## Settings and keybinds

Vice Editor writes `plugins\ViceEditor\ViceEditor.ini` the first time the game starts, with every setting and key in it and a line on what each one does. Close the game, change what you like in Notepad, and start it again.

Keys and buttons go by name:

```ini
KeyPlay=P               ; one key
KeyClipStart=[, Home    ; either of two
KeyUndo=Ctrl+Z          ; with Ctrl, Shift or Alt held
PadClipStart=LT+LB      ; controller buttons held together
KeySave=None            ; off
```

- The arrows, Enter and Esc, and the D-pad, A and B, always work the menus.
- A name it can't read goes back to the default. That, and two actions on the same key, are noted in the [log](#if-something-goes-wrong).
- Delete a line, or the whole file, to get the defaults back.
- Once per game session, when you first open the editor, it asks GitHub if a newer version is out and says so in the main menu. It downloads nothing. `CheckForUpdates=0` turns this off.
- After an update, new settings are added and yours are kept. The file as it was is saved as `ViceEditor.ini.bak`.

## Translations

The menus follow Windows' language when there is a file for it in `plugins\ViceEditor\Locales`, and are in English otherwise. None are included yet. To make one:

1. Copy `en-US.ini` in that folder to a file named after your language, such as `de-DE.ini` or `pt-BR.ini`.
2. Change the text after each `=` and save it as UTF-8. Leave anything in `{braces}` as it is.
3. Restart the game. `Language=de-DE` in `ViceEditor.ini` picks a file yourself; `auto` follows Windows.

Lines you leave out stay in English. `en-US.ini` is written again by every version, so don't change that one.

## If something goes wrong

Vice Editor keeps a log at `plugins\ViceEditor\ViceEditor.log`. It starts a new one each time the game starts, and keeps the last three as `ViceEditor.1.log` to `ViceEditor.3.log`. After a crash, copy the log before you start the game four more times.

Open an [issue](https://github.com/ttolerantss/ViceEditor/issues) with the log, what you did and what happened. Windows user names are left out of the log. Clip and project names, and any other folder names, are not. Nothing is ever sent for you.

If an export stops with a "Frame grab failed" message, turn off frame generation, restart the game and try again, and send the log.

If the game crashes, Vice Editor tries to write down what failed and in which file. Some crashes close the game too fast for that. For those, send `vise.log` from the `VODKA` folder too, but check it for your name first.

<details>
<summary>Settings for finding faults (not written to the file; add them under <code>[ViceEditor]</code>)</summary>

| Key | Default | |
|---|---|---|
| `NativePrompt` | `1` | the game's own Stop Recording prompt on a controller; 0 = always the drawn one, 2 = also with the keyboard, without a button picture (untested) |
| `PauseIconIndex` | `4` | the pause row's stock icon |
| `PauseAutoClose` | `1` | close the pause menu after picking Vice Editor |
| `CaptureHookAtStart` | `0` | 1 = hook the frame grab at startup instead of at export |

</details>

## Credits and licences

- **[Simple Camera VI](https://github.com/crxhvrd/simplecameraVI)** by [crxhvrd](https://github.com/crxhvrd) (MIT): the free camera, camera driver, input, game helpers and VISE host shim. See [LICENSE](LICENSE) and [upstream/](upstream/).
- **[VISE](https://github.com/letilav0/VISE)** by [letilav0](https://github.com/letilav0) (MIT): plugin ABI, game-UI prompt header, the pose-hook approach (AnimPoseBridge) and the HUD natives as used in `photo_mode_director.luau`.
- **[Kerosene](https://github.com/ACDevkit/Kerosene)** by [ACDevkit](https://github.com/ACDevkit) (MIT): the [ViceHook plugin SDK](https://github.com/ACDevkit/Kerosene/tree/main/sdk/vicehook), the weather list and how 1.0.2.1 takes `SET_WEATHER_TYPE`.
- **ScriptHook VI NativeDB** by modpapi ([CC BY 4.0](https://creativecommons.org/licenses/by/4.0/)): native ids. Its repository is no longer online.
- **[rpf9-research](https://github.com/JoshRob297/rpf9-research)** by [JoshRob297](https://github.com/JoshRob297): the chunk layout of the game's font file.
- **[ViceCam](https://github.com/PEVsufferer/ViceCam)** by [PEVsufferer](https://github.com/PEVsufferer): the approach only. It's GPL-3.0, so none of its code is used.
- Headers and protocol for Simple Camera's ReShade support: **[ReShade](https://github.com/crosire/reshade)** by [crosire](https://github.com/crosire) (BSD-3-Clause or MIT), **[Dear ImGui](https://github.com/ocornut/imgui)** by [ocornut](https://github.com/ocornut) (MIT) and **[IGCS Connector](https://github.com/FransBouma/IgcsConnector)** by [FransBouma](https://github.com/FransBouma) (MIT). Vice Editor doesn't need any of them installed.

See [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt) for the full notices.

## Legal

Vice Editor is an unofficial fan project. It is not made, endorsed or supported by Rockstar Games or Take-Two Interactive. Grand Theft Auto and Rockstar Editor are their trademarks. No game files are included: you need your own copy of the game.

<sub>portwatch-verify-gcgmoxt8lupd</sub>
