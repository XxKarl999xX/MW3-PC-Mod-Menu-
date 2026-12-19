# Build and project guide

## Requirements

- Windows 10/11 and Visual Studio 2022.
- Desktop development with C++, v143 MSVC toolset and a Windows SDK.
- Win32 target: the game and loader are 32-bit.

All source dependencies used by the projects are included. Direct3D 9, WinMM, XInput and other Windows libraries are referenced by the project/source.

## Build the menu and loader

Open `mw3menu.sln`, select **Release | Win32**, and build. From a Visual Studio developer PowerShell or command prompt:

```powershell
msbuild mw3menu.sln /m /p:Configuration=Release /p:Platform=Win32
```

Output:

```text
bin/Win32/Release/
  mw3menu.dll
  injector.exe
  backgrounds/
```

The menu project copies bundled backgrounds after building. The loader is Release-only, including when the solution's Debug configuration is selected. Object files go under `obj/`. Release has compiler/linker debug information disabled; both projects retain the PDB basename option to avoid absolute PDB paths in other configurations. The C++ runtime is linked statically.

For distribution, copy only the two binaries, the bundled backgrounds, the usage documentation and third-party license texts. Run the package privacy checks described in [PRIVACY.md](PRIVACY.md). Do not zip a working build directory after using the menu.

## Existing checks

`tests/` contains the project's existing C++ assertion programs. Keep assertions enabled: do not define `NDEBUG` for these checks. Run them from a disposable working directory, because some create `artifacts/` or exercise generated runtime files.

| Test source | Coverage |
|---|---|
| `pianokeysamples_test.cpp` | Sample routing, pitch, release, ownership, 64 snapshots, effects and polyphony |
| `piano_project_test.cpp` | Project roundtrip, shared assets, corruption rejection, trims and gated samples |
| `piano_rack_test.cpp` | Rack devices, bypass/mix, processing order, persistence and validation |
| `piano_cleanup_test.cpp` | Synthetic noise cleanup, instruments, effect presets and tempo echo; optional local-recording analysis |
| `piano_fidelity_test.cpp` | Pedal behavior, velocity blending, sample rates, resonance and capture; optional local sample-set analysis |
| `piano_engine_test.cpp` | Transport, sections, queues/repeats, sound snapshots, project load/save and sample editor backend |
| `piano_overlay_test.cpp` | Scripted in-game widget input, focus, bindings, async operations and viewport scaling |
| `piano_window_preview.cpp` | Interactive Direct3D preview host; creates a window and generated preview files |

For example, from an **x86 Native Tools Command Prompt for VS 2022**:

```bat
cl /nologo /EHsc /std:c++17 /O2 /MT tests\pianokeysamples_test.cpp /Fe:sample-test.exe
sample-test.exe
cl /nologo /EHsc /std:c++17 /O2 /MT tests\piano_project_test.cpp /Fe:project-test.exe
project-test.exe
cl /nologo /EHsc /std:c++17 /O2 /MT tests\piano_overlay_test.cpp /Fe:overlay-test.exe user32.lib
overlay-test.exe
```

These commands create object files and test executables in the current directory; they are ignored by Git and must stay out of distribution archives. Test programs that accept sample-folder arguments should be run without those arguments for checks that use only generated tones. Optional legacy-project fixtures are not bundled because project files may embed user audio.

The package-level verification report records the checks actually run for this snapshot. Building successfully does not establish compatibility with every game executable; the packaged menu was not injected into a running game during packaging.

## Source map

`features.cpp` registers menu pages and controls. `menu.*` supplies rendering, navigation, profiles and customization. `dllmain.cpp` initializes the DLL and enforces the single-player host check; `hooks.cpp` connects the renderer.

Gameplay modules include `aimbot`, `esp`, `bones`, `trace`, `chams`, `hits`, `botctl`, `mapeditor`, `dancebones`, `bighead`, `mustache`, `funfx` and `scriptvars`. `offsets.h` and `offsets/` hold address notes.

`music`, `musicdec`, `sounds` and `visualizer` implement user audio playback. `piano.cpp` coordinates MIDI, instruments, sequencing, capture and projects. The `piano*.h` modules hold the DSP/model/sampler/rack/project logic, with `pianoview.cpp`, `pianostudio.cpp` and `pianoloopgui.cpp` providing the visual interfaces. `gamepad.*` implements XInput controls.
