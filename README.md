# MW3 Survival Menu

A Windows C++ mod menu for **Call of Duty: Modern Warfare 3 (2011)** single player and Spec Ops Survival. It draws a Direct3D 9 overlay inside `iw5sp.exe` and includes gameplay tools, a map editor, controller support, a music player, and a MIDI piano studio.

The DLL checks the host process name and only loads into `iw5sp.exe`. Game addresses target the original 32-bit Steam executable; other builds may disable features or fail to work. Use offline and solo.

## Features

| Area | Included features |
|---|---|
| Weapons | No recoil, no spread, explosive bullets with damage/radius/effect settings, unlimited clip, reserve ammo and grenades |
| Player | Custom gamertag, health refill, game god/demigod flags, noclip/UFO, movement speed, jump height, timescale, shield editing and lock |
| Survival | Live money editing, add/take money, money lock, next-wave editing, script-variable lookup tools |
| Bots | Carry, move, freeze and teleport bots; controls for enemy groups |
| Map editor | Loaded-model browser/filter, placement preview, grid and rotation, adjustable box/model/map-piece collision, carry/delete/undo, saved layouts and automatic loading |
| ESP and visuals | 2D/corner/3D boxes, skeletons, health, distance, snaplines, radar, off-screen arrows, helicopters, ground weapons/icons/explosives, tracers, impact boxes, damage numbers, crosshair, enemy counter, colors and fades |
| Chams | Overlay shading and real model chams; flat, outline and glow styles; wall visibility, weapon inclusion and opacity controls |
| Aim tools | Configurable aim key, target bones, priorities, smoothing/FOV/range, sticky targets, visibility and hit checks, silent aim, autowall, auto fire, helicopters and explosives |
| Character effects | Body proportions/presets, head wobble, squash and stretch, animated mustaches, spawned dance crews, formations and dancing enemies |
| Rhythm features | Beat ring, damage timing, combos, pulsing enemies and Choir Of The Fallen |
| Audio | MP3/WAV player, game-music replacement/muting, playlist/repeat controls, music visualizer, custom shot/death/hit sound support |
| Controller | XInput menu navigation and game controls, editable bindings, aiming curves, dead zones, inversion, auto sprint and rumble |
| MIDI piano | Device selection, on-screen 88-key keyboard/chords/particles, MIDI recording/playback/capture, MIDI-to-game controls, sampled piano, SoundFont, Windows synth, live audio input and modeled piano |
| Instruments and effects | 32 built-in synth entries including Synth Lab, FM/string/PWM/Speak/K.O. engines, layering/splits, 56 FX presets, detailed effects and four-slot instrument racks with ten device types |
| Composition | Jam Band, Magic Keys, chord helpers, arpeggiator, note echo, drums, metronome, step sequencer, drum kits, Tombola and punch-in effects |
| Looper and sampling | In-game looper and Sample Studio; up to 32 sections and 64 tracks per section; per-track sounds/FX, section queues/repeats, sound slots, self-contained projects, sample trim/pitch/FX/binding/export and piano capture |
| Customization | Keyboard/mouse/controller navigation, font/size/position controls, animated backgrounds, visual effects, watermark/FPS, profiles, startup settings and unload |

The [complete menu reference](docs/FEATURES.md) lists the registered controls by page. See the [user guide](docs/USER_GUIDE.md) for detailed piano, editor and studio workflows. Track counts and large sample libraries are limited by CPU and the game's 32-bit address space.

## Build

Install Visual Studio 2022 with **Desktop development with C++**, the v143 toolset and a Windows SDK. Third-party source dependencies are included.

1. Open `mw3menu.sln`.
2. Select **Release | Win32**.
3. Build the solution.

Output is `bin/Win32/Release/mw3menu.dll`, `injector.exe`, and the copied `backgrounds/` assets. Release builds use the static C++ runtime and omit compiler/linker debug information. [Build details and tests](docs/BUILD.md).

## Use

1. Keep `mw3menu.dll` and `injector.exe` together, with `backgrounds/` alongside them.
2. Start MW3 single player / Spec Ops and wait for its menu.
3. Run `injector.exe` at the same privilege level as the game.
4. Press **Insert / F8** to open the menu. Hold **End** to unload.

| Input | Action |
|---|---|
| Up / Down | Select an option |
| Enter | Open, toggle, apply, or edit |
| Left / Right | Change a value |
| Backspace / right click | Back |
| Mouse | Hover, click, scroll, drag title bar or sliders |
| Controller View + Start | Default menu toggle; D-pad/stick navigate, A select, B back, LB/RB change values |
| F9 | Desktop piano Studio |
| F10 | In-game looper / Sample Studio |

The menu creates its local settings/media folders beside the DLL. **No songs, sound effects, MIDI files, piano recordings, SoundFonts or saved sample projects are bundled.** Add only media you are entitled to use. The music player and synthesizers remain fully implemented.

## Repository layout

```text
mw3menu.sln / mw3menu.vcxproj   Visual Studio solution and menu DLL
*.cpp / *.h                   Menu, gameplay, audio and studio source
injector/                     Loader source and project
minhook/                      Vendored hook library and license
offsets/                      Game-address notes
tests/                        Existing piano/studio C++ checks and preview host
assets/backgrounds/           21 background images/animations, including me.gif
docs/                         Feature reference, user guide, build and privacy notes
licenses/                     Additional third-party license notices
```

Read [privacy and packaging notes](docs/PRIVACY.md) before sharing a folder after running the menu: logs, profiles, recordings and projects can contain private paths or audio. `.gitignore` excludes these local files. The source archive has no prior Git history or personal author metadata; the local repository starts with an empty history and no remote.

## Credits and licensing

MinHook, minimp3, TinySoundFont/TinyMidiLoader and the credited mw3-surviv0r reference retain their notices in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and the bundled license files. Background media has separate ownership. No project-wide license was present in the supplied project; this package does not assign a new license. See [LICENSE.md](LICENSE.md).

No game executable or other game assets are bundled. This project is not affiliated with Activision or the game's developers.
