# Detailed user guide

A mod menu for **Call of Duty: Modern Warfare 3 (2011)** on PC, for the
**single player / Spec Ops Survival** game (`iw5sp.exe`), played **offline and solo**.
It is a DLL that is loaded into the running game and draws its own menu on top.

> **Offline single player only.** The menu refuses to load into anything but
> `iw5sp.exe` and has nothing for multiplayer. Use it for your own fun, at your own risk.

## What you need

- MW3 (2011), **Steam version**, 32-bit `iw5sp.exe`. The menu was made for exactly
  that file. On another version (other store, patched or cracked .exe) options that
  cannot find their place in the game switch themselves off, and some may not work
  at all. *Settings > Game Version* in the menu shows whether your game matches.
- Windows 10 / 11.
- **Visual Studio 2022** with the "Desktop development with C++" workload
  (toolset v143, any Windows 10/11 SDK). Nothing else to install - MinHook and
  minimp3 are included as source.

## Build

1. Download / clone this repository.
2. Open `mw3menu.sln` in Visual Studio 2022.
3. At the top choose **Release** and **Win32** (the game is 32-bit; x64 will not work).
4. *Build > Build Solution*.

You get `bin\Win32\Release\mw3menu.dll` and `bin\Win32\Release\injector.exe`.
Keep the two in the same folder.

### Sharing a ready-built version

Use the prepared portable archive supplied alongside this repository. Bundled backgrounds live in `assets/backgrounds/` and are copied to the build output automatically. The shareable package includes instructions and dependency license notices.


The two files work on any Windows 10 / 11 PC as they are - nothing has to be
installed there (the C++ runtime is built in). For a fresh portable build, copy `mw3menu.dll`, `injector.exe`, the approved `backgrounds/`, documentation and dependency license notices into a clean folder. Recipients unpack these into one folder and follow "Use" below. Do not include the other files from
that folder - they are your own settings, logs and media.

## Use

1. Start MW3 single player / Spec Ops and wait for the main menu.
   Windowed or borderless mode is the easiest to work with.
2. Run `injector.exe`. It should say "Done!".
   (If the game runs as administrator, start the injector as administrator too.
   Security software may flag DLL injection; inspect the source and build locally if you need to verify the program.)
3. In the game press **INSERT** or **F8** to open the menu.
4. Hold **END** (or *Settings > Unload Menu*) to remove it again.

If something does not work, look at `mw3menu_log.txt` next to the DLL.
The log contains folder paths of your PC - read it before you post it somewhere.

## Your own files

Everything the menu reads or writes is next to `mw3menu.dll`. The folders are
created the first time the menu loads; they are not part of the repository.

| Folder / file | What goes in |
|---|---|
| `sounds\` | shoot sounds, `.wav` (16-bit PCM) |
| `death-sounds\` | sounds for kills, `.wav` |
| `hit-sounds\` | hit sounds, `.wav` |
| `music\` | your music, `.mp3` or `.wav` (*Music > Mute Main Menu Music* silences the game's menu music, also without your own songs) |
| `backgrounds\` | pictures / GIFs for the menu and main menu background |
| `profiles\` | saved settings profiles |
| `soundfonts\` | `.sf2` SoundFonts for the piano sound (see "Piano") |
| `piano-songs\` | `.mid` files to play, and your piano recordings |
| `piano-samples\` | recordings of your own piano made by *Sample My Piano* (one folder per set) |
| `maps\` | your Map Editor layouts, one file per map |
| `studio_patterns.txt` | your Studio step sequencer patterns and drum sounds |
| `ko-samples\` | sounds you grabbed with the Studio's sampler |
| `key-samples\` | WAV sounds to bind to piano keys or play pitched across the keyboard |
| `looper-projects\` | complete `.plproj` arrangements with embedded instruments and samples |
| `gamepad_binds.txt` | which controller button presses which game key (written with defaults the first time) |
| `piano_keys.txt` | which piano key presses which game key (written with defaults the first time) |
| `gamertag.txt` | the custom name (Player > GAMERTAG) |
| `mw3menu_settings.txt`, `mw3menu_vars.txt`, `mw3menu_startup.txt` | settings the menu saves itself |
| `piano-sound-slots.dat` | eight reusable instrument/effect slots saved from the looper |

### Sample Keys and looper tracks

The piano looper supports up to **64 tracks**, allocated as you add layers. The
usable count depends on CPU and free memory, especially with modeled pianos and
effects on many tracks.

In **Piano > Sample Keys**, enable Sample Keys, choose a Sample File, and use
**Bind Selected Sample: Play A Key**. Play the desired key on your keyboard to
assign it. Repeat with other files and keys. Unbound keys keep their usual piano
sound. Bindings use the note after Transpose / Magic Keys; turn off Studio drum
pads, Tombola or other special key modes when assigning keys they intercept.
Disabling Sample Keys restores normal playing and retains your bindings for
this session.

For one sound across the keyboard, set its original MIDI pitch (60 = middle C)
and choose **Play Selected Sample Across Keyboard**. Each key then plays that
sample at the corresponding pitch. Pitch changes playback speed and duration.
Set pitch, volume, one-shot/gated playback, filter and drive before binding, or
select an existing bound MIDI key and use **Apply Settings**. The regular Piano
Effects section also applies to samples, including reverb, delay and chorus.

Use **Looper > Record / Add Layer** as usual. Each track retains its sample
bindings, pitch and effects when you change the live setup. WAV audio is shared
between tracks in memory. Files must be mono/stereo 16- or 24-bit PCM WAV, up to
32 MB each; the sample bank has a 256 MB audio budget. Samples are **gated by
default**: releasing the key stops playback with a short 4 ms fade to avoid clicks,
including when a loop plays the sample. Enable **One Shot** for sounds that should
continue to the end. The Studio K.O. sampler follows the same playback option.
**Save Loop As MIDI** saves note events; use a project to retain audio and bindings.

### In-game looper, projects and arrangements

Press **F10**, or use **Piano > Open In-Game Looper**, for the studio overlay inside
the game. Both **Looper** and **Sample Studio**, including file selection and
save/export panels, use the game's renderer. It has transport/recording controls,
loop sections, a track list, instrument and effect selectors, volume/FX sliders,
sound slots and a note overview. Select a track row to edit its recorded sound;
the live selectors set what you play and record next. Tab / Shift+Tab move focus,
Left / Right adjust a focused value, and Enter activates a button, opens a list,
or lets you type a number. Shift makes larger steps. Up / Down and PageUp / PageDown
navigate focused file/section/track lists; the mouse wheel scrolls lists. Esc or
F10 closes the overlay. Opening it hides the regular menu and captures game input;
Insert / F8 returns to the regular menu.

**Save / Save as** writes a `.plproj` file in `looper-projects\` next to the DLL.
Type a name in the in-game panel; Ctrl+A clears it. **Open** lists files from that
folder. Projects store all loop sections, notes, pedal events, tempo, repeats,
track instruments, effects, layers, levels, mute state, sample bindings/trims and
embedded audio (sampled piano, WAV samples, K.O. sample and SoundFont). Shared audio
is embedded once. Reloading does not depend on the original sample folders. A load
starts stopped; press Play to restart the saved arrangement. Saving finishes an
active recording/overdub first. Invalid/failed loads keep the current project.
Project files support up to 1 GB; practical limits also depend on the game's free
32-bit memory. MIDI exports and settings profiles are separate formats.

Use **+ New loop** for another section, up to **32 sections with 64 tracks each**,
subject to CPU/memory. Each section has its own length, tracks and sounds. Select a
section and **Queue** to switch at the current loop boundary, or **Now** to
switch immediately. **Next loop** queues the next nonempty section. Set **repeats**
for each section (1-128), then enable **Auto advance** to cycle through the nonempty
sections. Automatic changes wait until recording/overdubbing finishes. **Clear loop**
clears the active section; Undo removes its latest recorded track.

| Shortcut | Action in the in-game studio |
|---|---|
| Space | Play / stop; in the sample editor, hold to audition a gated sample |
| R | Record / close recording / overdub |
| Ctrl+Z | Undo the latest track |
| Ctrl+Right | Queue the next loop |
| Ctrl+S / Ctrl+Shift+S | Save / Save as |
| Ctrl+O | Open project |
| Ctrl+Tab | Switch looper / Sample Studio |
| Esc / F10 | Close panel / studio |

### Instrument effect racks

Inside **F10 > Looper**, choose **Live Rack** for the instrument you play and record
next, or select a recorded track and choose **Track Rack**. The target selector
also switches between live audio and recorded tracks. Everything stays in-game.

Each instrument has four ordered insert slots. Select an empty slot to add a
three-band EQ, compressor, resonant filter, saturation, chorus, stereo delay,
reverb, bit crusher, tremolo/auto-pan, or phaser. Edit its three controls and
**Mix %** (true dry/wet blending). **Enabled / Bypassed** toggles a device;
**Up / Down** changes the processing order and **Remove** frees the slot.
Controls are normalized 0-100; EQ bands use 50 for neutral, 0 for -12 dB and 100
for +12 dB. Delay time spans 20-1920 ms. Inserts process the instrument's PC audio
after its existing Piano Effects preset. Audio produced by an external piano or
the Windows MIDI synth itself cannot pass through these inserts.

Recording captures the live rack into that track; later live edits leave recorded
tracks independent. Instrument changes retain a recorded track's rack, while
**Use Live Sound** replaces it with the current live rack. Projects and quick sound
slots retain device order, bypass, mix and parameter values. Earlier projects and
sound slots load with empty racks. Extra devices use CPU/memory only when added.

### Sample editor

Open the **Sample Studio** tab or **Piano > Sample Keys > Open In-Game Sample
Studio**. Put PCM WAV files in `key-samples\` beside the DLL. The in-game folder
list has **Rescan** and **Load**, plus **Load key file** for the file selected in
Sample Keys. Drag the blue IN / orange OUT markers to keep a region, or focus
IN/OUT and press Enter to type milliseconds. Pitch, volume, filter and drive
changes apply immediately. Choose an effect and amount to audition it. **One shot**
is optional; otherwise releasing the piano key stops the bound sample. Closing the
studio or leaving the game also stops editor preview playback.

**Bake FX to copy** renders trim, pitch, filter, drive and the chosen effect into a
new in-memory sample, including echo/reverb tails. Bake an editor effect before
binding it so the key retains that sound. Enter a MIDI key and **Bind to MIDI key**,
or choose **Bind: play a key** and play your piano to assign it. **Export WAV** uses
an in-game name panel and writes the edited sound into `key-samples\`, where it
appears in the browser. Replacing an existing export asks for confirmation inside
the game. Trimming/baking preserves the source WAV; save a looper project after
binding to retain the edited audio with your arrangement.

### Closer FP-10 piano playback and AUX capture

**Recorded Hiss Cleanup %** in Piano > Sound Settings removes captured input
noise while loading a playback copy. The default is 65%; use 0 for raw audio.
Changing it reloads the set in the background, with progress shown in Sound
Status. It uses a stereo-linked spectral filter and gradual expansion of the
quiet tail, keeping strong piano partials and attacks. Original recordings are
never rewritten. Future captures save `noise-profile.wav` with the measured
input noise; existing sets use their quiet release tails and capture metadata.
Cleanup cannot restore detail that was never captured or repair clipped input.
The volume control now scales linearly, so 200% no longer multiplies the signal
and hiss by 4.8 before limiting.

The looper's **Play / Next Track Instrument** and **Play / Next Track Effect**
controls sit next to Record, making it quick to choose the next layer. Under
**Edit Recorded Track**, pick a track and use **Change Track Instrument** or
**Change Track Effect**, then Enter. Instrument changes retain that track's
effects, volume and mute, and leave the live instrument alone. Changes take
effect on the next notes; an empty track asks you to record it first.
**Quick Sound Slots** stores eight combinations of instrument, synth settings
and effects, and keeps them between sessions. Sample audio and key bindings
remain in their existing libraries.

There are now 32 synthesized instruments plus FM, plucked string, PWM, Speak
and K.O. voices. Added instruments include flute, clarinet, oboe, harmonica,
accordion, reed electric piano, clavinet, nylon/steel guitar, electric/sub bass,
two leads, analog strings, cathedral organ and celesta. These are synthesized
interpretations; SoundFonts remain available for recorded acoustic instruments.
Existing saved voice numbers retain their meanings.

The 56 effect presets include rotary organ, velvet electric, glass sparkle,
dub chamber, dotted tape, triplet trails, analog dream, dark bloom, pixel dust,
acid motion and bass cabinet. **FX Amount %** controls the strength; 0 is dry.
Echo Tempo Sync offers quarter/eighth/sixteenth, dotted and triplet divisions,
following the looper tempo, within the delay buffer's two-second maximum.

In **Piano > Sound Settings**, choose **Use Natural FP-10 Setup**. It prefers your Roland
sample set with the fullest keyboard coverage, then the most velocity recordings.
Existing compatible Roland sample sets can be used directly. The setup uses normal
MIDI velocity, neutral effects and no layering, transpose, arpeggiator or sample
key overrides. If no Roland set exists, it selects the modeled grand as a fallback.
The recorded FP-10 supplies its own stereo tone and stretch tuning; the modeled
grand remains an approximation, not Roland's proprietary sound engine.

Sampled playback now has correlation-aware velocity blending, continuous damper
response, half pedal and repedaling. Repeated notes can overlap under the pedal.
**Extra String / Pedal Resonance** adds subtle cross-note resonance; set it to 0
to hear the recorded audio without that addition. Half pedal needs a pedal that
actually sends intermediate CC64 values. Looper playback and MIDI export retain
those continuous values. Recorded tracks retain their original sample library
when the live piano loads a different set.

For a new capture, connect the FP-10's stereo **PHONES/output** to a stereo line
input on the PC or audio interface, and keep USB MIDI connected. Choose Grand
Piano 1, Ambience 0 and neutral Brilliance on the piano. Turn off Windows/input
AGC, noise suppression and other recording enhancements. A mono microphone
input cannot preserve the piano's stereo sound. Keep the pedal up and do not
play during automatic capture.

Choose **Piano > Sample My Piano > Prepare Detailed FP-10 Capture**, select the
correct Audio Input, review **Capture Plan**, then **Start Sampling**. The detailed
mode records all 88 keys at velocities 20, 45, 70, 95 and 127, plus key-off sounds
for the damped register. It can take roughly 40 minutes depending on note length
and how long the input takes to settle. Capture Plan shows the actual bass and
treble durations; the memory budget shortens recordings when needed to fit the
32-bit game's loader. Every Key with three velocities leaves more room for long
decays; five velocities captures more detail in touch and timbre.

The recorder measures input noise and estimates input latency, retains quiet
attack pre-roll, waits for the previous sound to settle, and checks every note
for clipping or missing signal. Main recordings stop before the calibrated
key-off point; release sounds are captured separately. It keeps finished files
on failure and leaves your previous set intact. A successful run creates a new
timestamped folder and selects it automatically. Existing recordings are never
rewritten. Exact tonal matching still requires comparing playback against your
own FP-10 at matched volume and adjusting the capture chain.

## Map Editor

Build your own things into a Survival map (*Map Editor* page), like "forge mode":

1. Start a Survival match, *Map Editor* ON, turn on noclip / UFO (Player page) to fly around.
2. Choose a model: every model the map has loaded is listed (*Filter* narrows it down,
   e.g. `crate`, `barrier`, `car`, `sandbag`).
3. Choose the collision: *Box* (an invisible solid box, any size - you can stand on it and
   bullets stop at it), *Model's Own*, *Copy Map Piece* (a solid part of the map itself) or *None*.
4. Close the menu and use the number pad: **NUM0** place where you look, **NUM5** pick up /
   put down (carried objects follow your view), **NUM4/6** rotate, **NUM8/2** up / down,
   **NUM7/9** previous / next model, **NUM1** undo, **NUM3** delete, **+/-** carry distance.
5. *Save Layout* writes `maps\<map name>.txt`; with *Load On Map Start* it is rebuilt every
   time you play that map.

The objects are real game entities (script models, like the game's own scripts spawn).
Enemies do not know about them - they may get stuck on your walls instead of walking around.

## Body Editor, Squash & Stretch, Rhythm Combat, Choir

**Body Editor** changes the characters' bodies on the model itself (not drawn on top): head,
neck length (giraffe - the head keeps its size and sits higher), whole body (giants / minis, the
feet stay on the ground), arms, hands, legs; presets Bobblehead, T-Rex, Giraffe, Hulk, Tiny Legs,
Alien, Chibi, Giant, Mini. How: the game skins characters on the CPU (0x5057C0); a hook on its
per-bone helper 0x67F490 scales each bone group around its root bone (checked byte by byte first).
**Squash & Stretch**: an enemy you hit squashes flat and wide and wobbles back like a cartoon
(which skeleton belongs to which enemy is learned in the skeleton function 0x47BDE0).
Hit boxes keep their normal size.

**Rhythm Combat**: the piano's drums or metronome give a beat; a ring closes in on the crosshair
and hits it on the beat. Shots fired on the beat do real extra damage (the game's bullet power,
set to 1.0 at 0x5B64BD, starts higher for that shot), on-beat streaks build a combo, enemies
swell on every beat.

**Choir Of The Fallen**: every enemy you kill starts singing one note ("aah", the piano's Speak
voice) and keeps singing. Kill by kill a chord builds up; the last voice completes the harmony,
it rings out and the next chord of the progression starts.

## Evil Mustache

*Evil Mustache > Evil Mustaches* gives every enemy (optionally allies and dogs too) a villain
mustache. The game has no mustache model, so the menu builds one in 3D and puts it on the NPC's
real head bone every frame: it turns, nods and tilts with the head, wraps around the face, shrinks
with distance, and hides behind walls or when the NPC turns away. 6 styles (Handlebar, Villain,
Walrus, Fu Manchu, Pencil, Chevron), 6 colours (incl. rainbow), size, an "evil twitch" of the tips.
If it sits a little off on the face, move it with *FIT TO THE FACE*.

## Piano

Play a real piano or any MIDI keyboard while you are in the game (*Piano* page).
Made with a Roland FP-10 in mind; any USB MIDI keyboard should work the same way.

1. Connect the piano's **USB "COMPUTER" port** to the PC (USB-B cable) and switch it on.
   Close the Roland Piano App / DAWs - only one program can use the MIDI device at a time.
2. *Piano > Piano* ON. "Piano Status" should show the piano as connected
   (*MIDI Device* 0 picks a Roland / FP device automatically).
3. Choose the **Sound**. The FP-10 sends only key presses over USB, no audio, so the PC makes the sound:
   - *Built-in Synth* - works right away: 32 synth entries (grand piano, electric piano, organ, synth,
     music box, vibraphone, strings, choir, brass, harp, harpsichord, marimba, 8-bit, bass,
     warm pad) plus *Synth Lab*, a synth you set up yourself (wave, ADSR, detune, vibrato).
   - *SoundFont* - real recorded instruments. Put a `.sf2` file in `soundfonts\`.
     Free piano SoundFonts exist (e.g. "Salamander Grand Piano", "Yamaha C5 Grand");
     "GeneralUser GS" has all instruments, good for playing `.mid` songs.
     Keep it under ~300 MB - the game is a 32-bit program and has little memory to spare.
   - *Windows Synth* - Windows' own GS synth, noticeably delayed.
   - *Sampled Piano* - recordings of **your own piano**, made once with *Piano > Sample My Piano*
     (see below). Sounds like your piano, no cable needed afterwards.
   - *Real Piano Sound* - the piano's own sound live through an audio cable (see below).
   - *Off* - only the piano's own speakers / headphones.
   If it crackles, set *Latency* higher; if it feels late, lower.
   *Sound Effects*: EQ (bass / mid / treble), compressor, filter, drive, bit crusher, ring
   modulator, tape wobble, an LFO for tremolo / vibrato / auto-pan / filter wobble, chorus,
   flanger, phaser, trance gate and sidechain pump (in time with the BPM), echo, reverb, stereo
   width - and 56 presets (Concert Hall, Lo-Fi Hip-Hop, Trance Gate, Robot Voice ...).
   *Touch* changes how hard you need to play for loud notes.
4. On screen: 88-key keyboard, notes rising from the keys, chord names, sparks.
5. *Start / Stop Recording* saves what you play as a `.mid` file in `piano-songs\`.
   *Play Song* plays any `.mid` there (the keys light up).
6. Studio tools (like in a DAW):
   - *Layer & Split* - a second sound on top (piano + strings), or a different sound for the
     left hand. With *Sound: Off* the layer plays on top of the piano's own speakers.
   - *Chords & Arpeggiator* - one key plays a whole chord; the arpeggiator plays held keys one
     after the other (8 patterns, 1/4 - 1/32 and triplets, 1-4 octaves, latch).
   - *Drums & Metronome* - 12 drum beats made by the menu itself (rock, house, trap, bossa nova
     ...), 6 drum kits (808 Classic, 909 Punch, Pocket Lo-Fi, Electro FM, Acoustic, Trap 808),
     swing, fills, metronome, *Tap Tempo*.
   - *Looper* - it repeats what you play, add layers on top, undo, quantize, save as a `.mid`.
     Length: 1-8 bars, *Free* (as long as you play - Record again closes it exactly, no rounding
     to beats), *Custom Beats* (in quarter beats) or *Custom Seconds* (in tenths of a second).
     Free and custom loops do not snap to bar lines. **Every layer is a track with its own sound**:
     the instrument (sampled piano, SoundFont preset, any voice, Synth Lab, the K.O. sample), the
     layer / split and all effects are taken when the layer is recorded - record a piano, pick
     another sound and other effects, add the next layer. The sustain pedal is recorded exactly
     as you pressed it and plays back on its own track only. *Tracks*: see each track's sound,
     volume, mute, or give a track the sound that is set now. Up to 64 tracks per section; CPU and memory determine the practical limit. The tempo, beat and
     loop position show next to the keyboard.
   These work with the PC sounds (Built-in, SoundFont, Sampled, Windows Synth); drums,
   metronome and the layer also with *Off* and *Real Piano Sound*.
7. *Piano Controls*: play the game with the piano. `piano_keys.txt` maps notes to game
   keys / mouse buttons / turning the view (defaults: C3-E3 + D#3 = WASD, C5 = fire ...).

**Modeled Grand Piano (Sound: *Modeled Grand Piano*, or the Studio SOUND knob):** a piano built the
way modeling digital pianos (Roland SuperNATURAL Modeling, Pianoteq) do it - no recordings, every
string is simulated while you play (`pianomodel.h`). Tuned to get close to a Roland FP-10:
- real vibrating strings: 1 string in the low bass, 2 in the tenor, 3 from the middle up, slightly
  out of tune with each other (the slow beating / shimmer of a real piano), with **stiffness** - the
  partials are sharper than pure harmonics like on a real string (that is what makes a piano sound
  like a piano). Bass rings ~28 s, the top ~1-2 s, high partials die first. **Two-stage decay** like
  a real piano: the initial drop (unison strings dephasing) then the slow "aftersound".
- felt hammers (v2): 3-zone velocity response (pp very soft and round, mf balanced, ff short and
  hard with a brightness knee where the felt compresses). ~42 dB dynamic range.
- **Ambience** (0..100): built-in algorithmic reverb (8 comb + 4 allpass, Freeverb-style). This is
  the FP-10's main quality control - without room sound a digital piano sounds artificial. Default 40.
- **Brilliance** (0..100): treble shelving EQ, like the FP-10's Brilliance knob. Default 50.
- **480-mode soundboard** with body resonance (200-500 Hz), bridge peak (2-3 kHz) and air shimmer.
- dampers that stop the string with a soft thud and key-release mechanical noise (action clunk),
  the top 1.5 octaves have no dampers (like a grand), re-striking a ringing key hits the moving
  string, **half pedalling**, **damper resonance** (pedal down: all 44 resonance strings ring along),
  **string resonance** (held notes ring with what you play), stretch tuning, lid open / closed.
- 6 pianos: Concert Grand, Studio Grand, Bright Pop Grand, Mellow Felt, Upright, Honky-Tonk. All the
  settings are in *Sound Settings > Modeled Grand Piano*; in the Studio the knobs are PIANO,
  BRILLIANCE, AMBIENCE.
- It works in the looper tracks too. Up to 96 notes at once (matches the FP-10's polyphony).
Your own piano recorded with *Sample My Piano* is still the closest to your real piano's sound - the
modeled grand is the one that needs no files and responds like real strings.

**Capture (like Ableton Live's Capture MIDI):** the menu always remembers what you play, even
when nothing is recording. Played something good? *Piano > Capture What I Just Played* takes the
last phrase (back to the last 5-second pause): it is saved as a `.mid` in `piano-songs\` and, if the
looper is empty, it loops right away - the tempo is worked out from your playing (or taken from the
metronome / drums when they run), the loop is 1, 2, 4 or 8 bars. **Note Echo** (*Chords &
Arpeggiator*): every note you play comes back in time (1/16 - 1/4), quieter each time, and if you
like a few half steps higher or lower each repeat - cascades and arpeggios from single notes.

**Jam Band & Magic Keys (instant fun):** turn on *Jam Band*, play a chord with your left hand
(below F#3, an orange strip marks it on the screen keyboard) and a band starts on the next beat:
drums, a bass line and chord backing in 10 styles (Pop, Rock, Funk, Bossa Nova, Reggae, Ballad,
EDM, Hip-Hop, Disco, Shuffle). Change chords and the band follows; one key alone = a major chord,
inversions are understood. *Chord Memory* keeps it playing after you let go - the lowest key (A0)
stops it. *Magic Keys* for the right hand: *Snap To Scale* (every key lands on the chosen scale -
pentatonic, blues, Japanese, Arabic ...), *White Keys Play The Scale* (any scale in any key with
only white keys, C4 = its first note) or *Follow The Band's Chord* (every key lands on a note of the
chord the band plays - mash the keys, it fits).

**Studio (F9) - Teenage Engineering style:** a little OP-1 / Pocket Operator look-alike window,
used with the mouse (also *Piano > Open / Close Studio*). Four colour knobs (drag or wheel), six
modes, PLAY / REC, 16 step keys:
- *SYNTH* - the SOUND knob goes through every sound: your sampled piano, the SoundFont, all
  built-in voices and the new engines FM, plucked String, Pulse, Speak (a singing robot voice like
  the PO-35: vowel + babble) and K.O. Sampler. Shape it, live wave on the screen.
- *DRUM* - Pocket Operator step sequencer: 16 patterns (the 12 drum beats are already in them),
  7 drums + a note track, chain patterns, swing. Right click a step: accent, ratchet x2 / x3 / x4,
  50 % chance. REC + PLAY: the 7 lowest white keys of the piano are drum pads and record into the
  pattern, other keys record notes. *COPY >* copies the pattern to the next one. Saved in
  `studio_patterns.txt`.
- *TONIC* - like the PO-32 Tonic: pick a drum and change its pitch, decay, colour (body <-> noise
  / metal, drive, click) and level; you hear it while turning and the screen shows its real sound.
  *KIT >* switches between 6 synthesized kits (808 Classic, 909 Punch, Pocket Lo-Fi, Electro FM,
  Acoustic, Trap 808 - right click goes back). Saved with the patterns.
- *TOMBOLA* - the OP-1's bouncing-ball sequencer: every key you play drops a ball into a turning
  shape, every bounce plays its note. Knobs: gravity, spin, shape, how many bounces.
- *PUNCH* - 16 punch-in effects like on the Pocket Operators (loops, stutter, unison, octave,
  scratch, reverse, tape stop, phone, echo throw). Hold a step key - or one of the 16 highest piano
  keys - and everything you hear changes while held.
- *SAMPLE* - a PO-33 K.O. style sampler. It keeps listening to your mic / line in, or to *what
  you hear* (the PC's own sound - game explosions and gunshots too). *GRAB* turns the last
  0.2 - 6 seconds into a sample (silence cut off, made loud, saved in `ko-samples\`); the 16 keys
  play it at different pitches, *USE AS SOUND* puts it on the piano. *NEXT FILE* loads saved ones
  (any 16 / 24-bit WAV you put there works too).
PC keys while it is open: SPACE play / stop, R record, TAB next mode, LEFT / RIGHT pattern.

**Sounding like your own piano (Sample My Piano):** connect the piano's **PHONES** jack to
the PC's **line in** (3.5 mm stereo cable; a microphone jack works too, but noisier; a USB
audio interface works best), keep USB plugged in, choose the input under *Audio Input*, then
*Start Sampling*. The menu plays every key (or every 2nd-4th) in 2-4 loudness levels on the
piano over USB and records each one (5-30 minutes, depending on *Quality*). With *Record Release
Sounds* it also records what a key sounds like when you let go; the sampled piano plays that
at the right level when you release a key, so note endings sound real too. *Every Key* with
*Long* notes can be too big for the game's memory - the menu says so when loading. Don't play meanwhile. The set
is saved in `piano-samples\` and selected right away. Tips: turn the piano's own Ambience /
reverb off (use the menu's reverb instead) and set the piano's volume so the test note does not
distort - the menu tells you if it is too quiet or too loud. These recordings are made from
your instrument's sound engine: keep them for yourself, don't upload them.

**Real Piano Sound:** with the same cable, *Sound: Real Piano Sound* plays the piano's own
audio through the PC live (with the menu's effects). Slightly more delay than the other sounds.

**Bluetooth:** the FP-10 sends only MIDI over Bluetooth, no sound, and Windows does
not give Bluetooth MIDI devices to normal programs by itself. A bridge app that turns
the Bluetooth piano into a normal MIDI port makes it appear in *MIDI Device*. USB has
less delay and needs nothing extra.

## Credits / licenses

- [MinHook](https://github.com/TsudaKageyu/minhook) by Tsuda Kageyu - BSD 2-Clause, see `minhook/LICENSE.txt`.
- [TinySoundFont](https://github.com/schellingb/TinySoundFont) (`tsf.h`, `tml.h`) by Bernhard Schelling - MIT, see `TinySoundFont-LICENSE.txt`.
- [minimp3](https://github.com/lieff/minimp3) by lieff - CC0 (public domain).
- Some game addresses (camera, entities, view angles) are based on
  [mw3-surviv0r](https://github.com/cragson/mw3-surviv0r) by cragson - BSD 3-Clause.
- This project is not affiliated with Activision or the game's developers.
  No game files are included. See [the complete dependency notices](../THIRD_PARTY_NOTICES.md) and [licensing status](../LICENSE.md).

## Controls

| Key | Action |
|---|---|
| F8 / # / INSERT | Show / hide the menu |
| UP / DOWN | Select an option |
| ENTER | Open a submenu, toggle ON/OFF, apply a picker, press a button, start / confirm typing a number |
| BACKSPACE | Back to the previous menu (while typing a number: delete a digit / cancel) |
| LEFT / RIGHT | Change a list, picker or number option |
| 0-9 or numpad | Type a number (after pressing ENTER on a number option) |
| Hold END | Unload the DLL (also: Settings > Unload Menu) |
| Mouse: hover / click | Select / same as ENTER (toggle, open, run, type a number) |
| Mouse: click `< value >` | Left half = back, right half = forward; click or drag a slider bar to set it |
| Mouse: wheel | Over a list / number: change it; elsewhere: scroll |
| Mouse: right click | Back to the previous menu |
| Mouse: drag the title bar | Move the menu (position is saved with the settings) |

**Controller (Xbox One / Series / 360, wired or wireless adapter):** MW3 on PC has no controller
support; the menu adds it (*Controller* page). Open / close the menu with **View + Start**
(changeable); in the menu D-pad or left stick = move, A = select, B = back, LB / RB = change a
value. With the menu closed you play the game with it: left stick = W A S D, right stick =
looking around (with its own speed, aim speed, curve, dead zone, invert), RT = fire, LT = aim
and so on - which button presses which key is in `gamepad_binds.txt` next to the DLL (two lists:
`[match]` and `[menus]`; in the game's own menus the sticks move the cursor and A clicks).
Rumble when you fire. A PlayStation controller needs a tool that makes it an Xbox controller
(DS4Windows, Steam Input).

While the menu is open the game gets no key presses, clicks or mouse movement, so its own
menus and your view stay put (*Settings > CONTROL*: *Mouse Control*, *Block Game Input While
Open* - OFF keeps only the menu's own keys from the game).

Everything that happens (options switched, keys, hook status) is written to
`bin\Win32\Release\mw3menu_log.txt`.

## Files

| File | What it is | Edit it? |
|---|---|---|
| `features.cpp` | **All menu options** | **Yes - this is where you add things** |
| `offsets.h` | **All game addresses** | **Yes - add new offsets here** |
| `esp.cpp` / `esp.h` | ESP: boxes, health, snaplines, radar, arrows (settings in `esp.h`) | Only to change the ESP |
| `memory.h` | Read / write helpers for game memory | Rarely |
| `menu.cpp` / `menu.h` | Menu engine: drawing, keys, option types | Only to change the look / controls |
| `hooks.cpp` | Hooks the game's D3D9 EndScene / Present (MinHook) | No |
| `dllmain.cpp` | DLL entry point | No |
| `log.h` | Log file writer | No |
| `aimbot.*`, `bones.*`, `trace.*` | Aimbot, skeleton, bullet tracing / explosive bullets | Only to change them |
| `chams.*`, `hits.*`, `icons.*`, `botctl.*` | Chams, hit markers / damage numbers, ESP icons, bot control | Only to change them |
| `scriptvars.*` | Finds money / shield / wave (see below) | Rarely |
| `sounds.*`, `music.*`, `musicdec.h`, `visualizer.*` | Custom sounds, music player, music visualizer | Only to change them |
| `injector/` | The small program that loads the DLL into the game | No |
| `minhook/` | Hooking library (third party) | No |
| `piano.*`, `pianoview.cpp`, `pianostudio.*`, `pianosynth.h`, `pianodaw.h` | Piano: MIDI input, sound, on-screen keyboard, recording, piano controls | Only to change them |
| `minimp3.h`, `minimp3_ex.h` | MP3 decoder (third party) | No |
| `tsf.h`, `tml.h` | SoundFont synthesizer + MIDI file reader (third party) | No |

## How to add your own option

### 1. Find the address with Cheat Engine
Scan for the value, narrow it down, and make sure it is **green** (static).
Cheat Engine shows it as e.g. `iw5sp.exe+F82118`. Note the value type (4 Bytes = `int`, Float = `float`).

### 2. Add the offset in `offsets.h`
```cpp
namespace Offsets
{
    ...
    constexpr uintptr_t Kills = 0x123456;   // iw5sp.exe+123456 (example)
}
```

### 3. Add a menu line in `Features::Register()`
Options appear in the menu in the order you add them. Put the line inside the
submenu it belongs to (e.g. inside `Menu::AddSubmenu("Money", [] { ... });`).
Pick the type you need:

**ON/OFF - runs every frame while ON**
```cpp
Menu::AddToggle("Max Money",
    [] { Mem::Write<int>(Mem::Game(Offsets::Money), 999999); });
```

**ON/OFF - value can't go down** (ammo-style)
```cpp
static Mem::NoDecrease<int> g_money;    // put next to the other NoDecrease lines
...
Menu::AddToggle("Money Never Drops",
    [] { g_money.Tick(Mem::Game(Offsets::Money)); },   // every frame while ON
    [] { g_money.Reset(); });                          // when switched ON
```

**ON/OFF with something to do when switched OFF** (3rd lambda)
```cpp
Menu::AddToggle("Name",
    [] { /* every frame while ON */ },
    [] { /* once when switched ON */ },
    [] { /* once when switched OFF - e.g. restore a normal value */ });
```

**List - choose a value with LEFT/RIGHT**
```cpp
Menu::AddList("Set Money", { "1000", "5000", "50000" }, 0,
    [](int index) {
        static const int values[] = { 1000, 5000, 50000 };
        Mem::Write<int>(Mem::Game(Offsets::Money), values[index]);
    });
```

**Number - LEFT/RIGHT by step, or ENTER to type any value**
```cpp
//                   name        start  min   max     step
Menu::AddNumber("Money Amount", 1000,  0,    999999, 1000,
    [](int value) { Mem::Write<int>(Mem::Game(Offsets::Money), value); });
```

**Button - runs once on ENTER**
```cpp
Menu::AddAction("Refill Health",
    [] { Mem::Write<int>(Mem::Game(Offsets::Health), 100); });
```

**Pick an amount, ENTER applies it** (press ENTER again to repeat)
```cpp
Menu::AddPicker("Set Grenades", { "Empty", "Half", "Full" }, 2,
    [](int index) {
        static const int values[] = { 0, 2, 4 };
        Mem::Write<int>(Mem::Game(Offsets::Grenades), values[index]);
    });
```

**Add / take in steps** (helper in features.cpp, built on AddPicker)
```cpp
AddStepPicker("Add / Take Money", { -1000, -100, +100, +1000 }, 3,
    [](int delta) {
        AddToInt("Money", Mem::Game(Offsets::Money), delta, 0, Limits::MoneyMax);
    });
```

**Live value line** (read-only, updates every frame)
```cpp
Menu::AddInfo("Money", [] { return ShowInt(Mem::Game(Offsets::Money)); });
```

**Settings linked to a variable** (no code needed - the option just flips / sets the variable)
```cpp
static bool g_showThing = true;   static int g_mode = 0;   static int g_amount = 50;
Menu::AddToggle("Show Thing", &g_showThing);
Menu::AddList  ("Mode", { "A", "B", "C" }, &g_mode);
Menu::AddNumber("Amount", &g_amount, 0, 100, 5);         // min, max, step
```
The ESP submenu uses this style for all its settings (see `Esp::Settings` in `esp.h`).

**Group title**
```cpp
Menu::AddSection("MONEY");
```

**Submenu** - everything added inside the `[] { ... }` goes into it (can be nested)
```cpp
Menu::AddSubmenu("Money", []
{
    Menu::AddInfo(...);
    Menu::AddToggle(...);
});
```

### 4. Rebuild and inject
Quick test loop without restarting the game:
**Settings > Unload Menu** (or hold END) -> rebuild in Visual Studio -> inject again.
The DLL file is locked while it is loaded in the game, so unload before building.

Build **Release | Win32**, inject, and check `mw3menu_log.txt` if something doesn't work.
Every option change is logged, so you can see whether your option ran.

## Tips
- **Float values:** use `Mem::Read<float>` / `Mem::Write<float>` and `Mem::NoDecrease<float>`.
- **Pointer chains** (black address, from a pointer scan like `[[iw5sp.exe+123456]+1C]+2C8`):
  ```cpp
  uintptr_t addr = Mem::Chain(Mem::Game(0x123456), { 0x1C, 0x2C8 });
  if (addr) Mem::Write<int>(addr, 999);
  ```
- **Respect limits** - e.g. health above 100 crashes MW3, so the God Mode code only writes 100.
- Writes inside `AddToggle`'s first lambda happen ~60 times per second. For "set once", use a List, Number or Action instead.
- More than 18 lines scroll automatically.
- If an `Unlimited ...` toggle would undo a change you make yourself (e.g. taking money while "Money Never Drops" is ON), call the tracker's `.Reset()` after the change - see the Money picker.

## Money / Shield lookup (why the address moved)

Money, shield (armor) and XP in Survival are **GSC script variables**, not a fixed
C struct. All script variables live in one static array at `iw5sp.exe+163BC80`
(16 bytes each). Every map load the scripts start over and each variable lands in
whatever slot is free - so the Cheat Engine address is only right until a restart.

Each slot also stores the variable's **name**, so the menu remembers the name once
and looks it up again after every map load (`scriptvars.h/.cpp`). This is the PC
version of the Xbox "static pointer that always points to money".

**First time only** (Money > MONEY LOOKUP, same for Shield):
1. Set *Finder Value* to the money you see in game, press *Finder: Search*.
2. Change your money in game (buy / kill something), set the new value, *Search* again.
3. When one name is left it is learned and saved to `mw3menu_vars.txt` next to the DLL.

After that it is found automatically every map. *Log Player Fields* writes every
field of the same script object (name, type, value) to the log - handy for finding
wave, kills, XP and more. Delete a line in `mw3menu_vars.txt` to learn it again.
