# Complete menu reference

This snapshot contains **18 top-level pages**, **40 pages including submenus**, and **642 registered control/status rows** in `features.cpp`. Labels below come from that source in registration order. Repeated helper controls are listed at their call sites. Runtime lists, device names, model names, profile names and instrument/preset choices are populated by their modules.

For workflows and controls in the F9 Studio and F10 looper / Sample Studio, see [USER_GUIDE.md](USER_GUIDE.md). These interfaces also include transports, section/track lists, sound selection, per-track effects/racks, sample waveforms and save/export dialogs. The register below describes the regular menu pages.

## Contents

- [Weapons](#weapons)
- [Player](#player)
- [Money](#money)
- [Wave](#wave)
- [Map Editor](#map-editor)
- [Body Editor](#body-editor)
- [Rhythm Combat](#rhythm-combat)
- [Choir Of The Fallen](#choir-of-the-fallen)
- [Evil Mustache](#evil-mustache)
- [Dance Party](#dance-party)
- [Music](#music)
- [Controller](#controller)
- [Piano](#piano)
- [Piano > Studio Settings](#piano--studio-settings)
- [Piano > Sound Settings](#piano--sound-settings)
- [Piano > Sound Effects](#piano--sound-effects)
- [Piano > Synth Lab](#piano--synth-lab)
- [Piano > Layer & Split](#piano--layer--split)
- [Piano > Jam Band & Magic Keys](#piano--jam-band--magic-keys)
- [Piano > Chords & Arpeggiator](#piano--chords--arpeggiator)
- [Piano > Drums & Metronome](#piano--drums--metronome)
- [Piano > Looper](#piano--looper)
- [Piano > Looper > Quick Sound Slots](#piano--looper--quick-sound-slots)
- [Piano > Sample Keys](#piano--sample-keys)
- [Piano > Sample My Piano](#piano--sample-my-piano)
- [Piano > On Screen](#piano--on-screen)
- [Piano > Record & Songs](#piano--record--songs)
- [Piano > Piano Controls](#piano--piano-controls)
- [Sounds](#sounds)
- [Bots](#bots)
- [ESP](#esp)
- [ESP > Players](#esp--players)
- [ESP > Snaplines](#esp--snaplines)
- [ESP > Extras](#esp--extras)
- [ESP > Colors](#esp--colors)
- [ESP > Setup](#esp--setup)
- [Aimbot](#aimbot)
- [Settings](#settings)
- [Settings > Debug](#settings--debug)
- [Settings > Profiles](#settings--profiles)

## Weapons

[Source](../features.cpp#L573).

| Control | Type |
|---|---|
| No Recoil | On/off |
| No Spread | On/off |
| Explosive Bullets | On/off |
| Explosion Damage % | Number |
| Explosion Radius % | Number |
| Explosion Effect | Choice |

### AMMO (ALL WEAPONS)

| Control | Type |
|---|---|
| Unlimited Clip | On/off |
| Unlimited Ammo | On/off |

### EQUIPMENT

| Control | Type |
|---|---|
| Grenades | Status |
| Unlimited Grenades | On/off |

## Player

[Source](../features.cpp#L620).


### GAMERTAG

| Control | Type |
|---|---|
| Custom Gamertag | On/off |
| Gamertag | Text |
| Save Gamertag | Action |
| Reload gamertag.txt | Action |
| Gamertag Status | Status |

### HEALTH

| Control | Type |
|---|---|
| Health | Status |
| God Mode | On/off |
| God Mode (game flag) | On/off |
| Flag Type | Choice |

### MOVEMENT

| Control | Type |
|---|---|
| Noclip | On/off |
| Noclip Type | Choice |
| Noclip Use Key | On/off |
| Noclip Key | Choice |
| Apply Movement Settings | On/off |
| Move Speed (normal 190) | Number |
| Jump Height (normal 39) | Number |
| Timescale % (normal 100) | Number |

### SHIELD

| Control | Type |
|---|---|
| Shield | Status |
| Add / Take Shield | Apply choice |
| Unlimited Shield | On/off |

## Money

[Source](../features.cpp#L675).

| Control | Type |
|---|---|
| Money | Status |
| Add / Take Money | Apply choice |
| Edit Money | Live value |
| Money Never Drops | On/off |

## Wave

[Source](../features.cpp#L718).

| Control | Type |
|---|---|
| Wave Counter | Status |
| Next Wave | Number |
| Set Next Wave | Action |

## Map Editor

[Source](../features.cpp#L740).

| Control | Type |
|---|---|
| Map Editor | On/off |
| Status | Status |
| Map | Status |

### MODEL

| Control | Type |
|---|---|
| Filter (e.g. crate) | Text |
| Model Number | Number |
| Model | Status |
| Models | Status |

### COLLISION

| Control | Type |
|---|---|
| Collision | Choice |
| Box Width | Slider |
| Box Depth | Slider |
| Box Height | Slider |
| Box Size From Model | Action |
| Map Piece | Number |
| Piece | Status |

### PLACING

| Control | Type |
|---|---|
| Place At | Choice |
| Distance | Slider |
| Grid | Choice |
| Rotate Step | Slider |
| Show Boxes | On/off |

### OBJECTS

| Control | Type |
|---|---|
| Place (NUM0) | Action |
| Pick Up / Put Down (NUM5) | Action |
| Selected | Status |
| Rotate Yaw + | Action |
| Rotate Pitch + | Action |
| Rotate Roll + | Action |
| Raise | Action |
| Lower | Action |
| Delete Selected (NUM3) | Action |
| Undo Last (NUM1) | Action |
| Delete All | Action |

### SAVE

| Control | Type |
|---|---|
| Save Layout | Action |
| Load Layout | Action |
| Load On Map Start | On/off |

## Body Editor

[Source](../features.cpp#L798).

| Control | Type |
|---|---|
| Body Editor | On/off |
| Status | Status |
| Preset (ENTER) | Apply choice |

### SIZES (100 = normal)

| Control | Type |
|---|---|
| Head % | Slider |
| Neck Length % | Slider |
| Whole Body % | Slider |
| Arms % | Slider |
| Hands % | Slider |
| Legs % | Slider |
| Head Wobble | On/off |

### SQUASH & STRETCH (hit enemies)

| Control | Type |
|---|---|
| Squash & Stretch | On/off |
| Squash Strength % | Slider |
| Wobble Time % | Slider |
| Only My Hits | On/off |

## Rhythm Combat

[Source](../features.cpp#L820).

| Control | Type |
|---|---|
| Rhythm Combat | On/off |
| Status | Status |
| BPM | Slider |
| Beat | Choice |
| Drum Pattern | Choice |
| Beat Window % (each side) | Slider |
| On-Beat Damage % | Slider |
| Combo (on-beat streak = more) | On/off |
| Off-Beat Shots Half Damage | On/off |
| Enemies Pulse % | Slider |
| Beat Ring At Crosshair | On/off |

## Choir Of The Fallen

[Source](../features.cpp#L837).

| Control | Type |
|---|---|
| Choir Of The Fallen | On/off |
| Status | Status |
| Voices Per Chord | Number |
| Key | Choice |
| Choir Volume | Slider |
| Only My Kills | On/off |
| Reverb (piano effects) | Slider |

## Evil Mustache

[Source](../features.cpp#L849).

| Control | Type |
|---|---|
| Evil Mustaches | On/off |
| Status | Status |
| Style | Choice |
| Color | Choice |
| Size % | Slider |
| Evil Twitch | On/off |
| Allies Too | On/off |
| Dogs Too | On/off |

### FIT TO THE FACE

| Control | Type |
|---|---|
| Forward | Number |
| Height | Number |
| Left / Right | Number |

## Dance Party

[Source](../features.cpp#L866).

| Control | Type |
|---|---|
| Dancers | Status |
| Body Move | Choice |
| Arms & Legs | Choice |
| Dance Speed % | Slider |
| Dance To My Music | On/off |
| Spawn Dancer | Action |
| Spawn Dance Crew | Action |
| Crew Size | Slider |
| Formation | Choice |
| Everyone: This Dance | Action |
| Everyone: Random Dances | Action |
| Remove All Dancers | Action |
| Disco Floor | On/off |

### ARMS & LEGS

| Control | Type |
|---|---|
| Tempo (BPM) | Slider |
| Move Size % | Slider |
| Everyone In Step | On/off |
| Some Mirrored | On/off |

### REAL ENEMIES

| Control | Type |
|---|---|
| Enemies Dance | On/off |
| Enemy Dance | Choice |
| Keep Them In Place | On/off |
| They Can't Shoot | On/off |
| Enemies | Status |

### WHO DANCES

| Control | Type |
|---|---|
| Body Filter | Text |
| Body (0 = random) | Number |
| Body | Status |
| Attach Head | On/off |
| Head Filter | Text |
| Head (0 = random) | Number |
| Head | Status |
| Bone Hook | Status |
| Log Dancer Bones | Action |

## Music

[Source](../features.cpp#L920).

| Control | Type |
|---|---|
| Music Mode | Choice |
| Now Playing | Status |
| Music Files | Status |
| Music Volume | Number |

### WHICH SONG

| Control | Type |
|---|---|
| Song Order | Choice |
| Song Number | Number |
| Song Chosen | Status |
| Next Song | Action |
| Previous Song | Action |
| Pause / Resume | Action |
| Reload Music Files | Action |

### VISUALIZER

| Control | Type |
|---|---|
| Visualizer | Choice |
| Visualizer Color | Choice |
| Visualizer Opacity | Number |
| Visualizer Size % | Number |
| Visualizer Shown | Choice |
| Beat Flash (screen edge) | On/off |

### GAME MUSIC

| Control | Type |
|---|---|
| Mute Game Music (Music Player) | On/off |
| Mute Main Menu Music | On/off |
| Mute In-Match Music | On/off |
| New Song When Game Changes Track | On/off |

## Controller

[Source](../features.cpp#L960).

| Control | Type |
|---|---|
| Controller | On/off |
| Status | Status |
| Buttons | Status |
| Open / Close Menu | Choice |
| Play The Game With It | On/off |

### LOOKING AROUND

| Control | Type |
|---|---|
| Look Speed % | Slider |
| Up / Down Speed % | Slider |
| Speed While Aiming % | Slider |
| Response Curve | Choice |
| Stick Dead Zone % | Slider |
| Invert Look | On/off |
| Menu Cursor Speed % | Slider |

### MORE

| Control | Type |
|---|---|
| Auto Sprint (stick all the way) | On/off |
| Rumble When Firing | On/off |
| Rumble Strength % | Slider |
| Key Binds | Status |
| Reload gamepad_binds.txt | Action |

## Piano

[Source](../features.cpp#L986).

| Control | Type |
|---|---|
| Piano | On/off |
| Open In-Game Looper (F10) | Action |
| Piano Status | Status |
| Sound | Choice |
| Sound Status | Status |
| Piano Volume | Slider |
| Play Test Chord | Action |
| All Notes Off | Action |
| Studio | Status |
| Open / Close Studio (F9) | Action |
| Capture What I Just Played | Action |
| Capture | Status |

## Piano > Studio Settings

[Source](../features.cpp#L1005).

| Control | Type |
|---|---|
| Drum Pads (7 lowest white keys) | On/off |
| Punch-In Keys (16 highest keys) | On/off |
| Studio Size % | Slider |
| Studio Back To Its Place | Action |
| Tip | Status |

## Piano > Sound Settings

[Source](../features.cpp#L1015).


### SAMPLED PIANO

| Control | Type |
|---|---|
| Use Natural FP-10 Setup | Action |
| FP-10 Setup | Status |
| Sample Set | Number |
| Set | Status |
| Reload Sample Sets | Action |
| Release Length % | Slider |
| Release Sounds | On/off |
| Release Sound Volume % | Slider |
| Extra String / Pedal Resonance | Slider |
| Recorded Hiss Cleanup % | Slider |
| Cleanup | Status |
| Reload Piano Sound | Action |

### MODELED GRAND PIANO

| Control | Type |
|---|---|
| Piano | Choice |
| Hammer Hardness | Slider |
| Sustain Length % | Slider |
| Unison Detune | Slider |
| String Resonance | Slider |
| Damper Resonance (pedal) | Slider |
| Key-Off / Damper Noise | Slider |
| Soundboard / Wood | Slider |
| Lid (0 closed, 100 open) | Slider |
| Stretch Tuning | Slider |
| Grand Volume % | Slider |
| Brilliance (FP-10 style) | Slider |
| Ambience / Reverb (FP-10 style) | Slider |

### BUILT-IN SYNTH

| Control | Type |
|---|---|
| Built-in Voice | Choice |

### SOUNDFONT

| Control | Type |
|---|---|
| SoundFont Number | Number |
| SoundFont | Status |
| SoundFont Instrument | Number |
| Instrument | Status |
| Reload SoundFonts | Action |

### AUDIO CABLE (Real Piano Sound / Sample My Piano)

| Control | Type |
|---|---|
| Audio Input (0 = default) | Number |
| Input | Status |
| Input Volume % | Slider |

### GENERAL

| Control | Type |
|---|---|
| Transpose | Number |
| Touch (velocity) | Choice |
| Latency | Choice |
| MIDI Device (0 = auto) | Number |
| Device | Status |
| Reconnect | Action |

## Piano > Sound Effects

[Source](../features.cpp#L1069).

| Control | Type |
|---|---|
| Effects | On/off |
| FX Amount % | Slider |
| Preset (ENTER) | Apply choice |

### TONE

| Control | Type |
|---|---|
| Bass dB | Slider |
| Treble dB | Slider |
| Filter Cutoff | Slider |
| Filter Resonance | Slider |
| Mid dB | Slider |
| Mid Frequency Hz | Slider |
| Compressor | Slider |
| Drive | Slider |
| Bit Crusher | Slider |

### WEIRD

| Control | Type |
|---|---|
| Ring Mod Hz (robot) | Slider |
| Ring Mod Mix | Slider |
| Tape Wobble | Slider |

### LFO

| Control | Type |
|---|---|
| LFO Shape | Choice |
| LFO Speed (x0.1 Hz) | Slider |
| Tremolo (volume) | Slider |
| Vibrato (pitch) | Slider |
| Auto Pan | Slider |
| Filter Wobble (wah) | Slider |

### IN TIME WITH THE BPM (Drums & Metronome)

| Control | Type |
|---|---|
| Trance Gate | Slider |
| Gate Speed | Choice |
| Pump (sidechain) | Slider |

### SPACE

| Control | Type |
|---|---|
| Chorus | Slider |
| Flanger | Slider |
| Phaser | Slider |
| Phaser Speed (x0.1 Hz) | Slider |
| Echo Time ms | Slider |
| Echo Tempo Sync | Choice |
| Echo Feedback | Slider |
| Echo Mix | Slider |
| Reverb Size | Slider |
| Reverb Damping | Slider |
| Reverb Mix | Slider |
| Stereo Width | Slider |

## Piano > Synth Lab

[Source](../features.cpp#L1116).

| Control | Type |
|---|---|
| Use It Now (Built-in Synth) | Action |
| Wave | Choice |
| Brightness | Slider |
| Octave | Number |
| Detune (cents) | Slider |
| Vibrato | Slider |

### ENVELOPE (ADSR)

| Control | Type |
|---|---|
| Attack ms | Slider |
| Decay ms | Slider |
| Sustain % | Slider |
| Release ms | Slider |

## Piano > Layer & Split

[Source](../features.cpp#L1133).

| Control | Type |
|---|---|
| Mode | Choice |
| Layer Sound | Choice |
| Layer Volume | Slider |
| Layer Octave | Number |
| Split Key (60 = middle C) | Number |
| Tip | Status |

## Piano > Jam Band & Magic Keys

[Source](../features.cpp#L1145).

| Control | Type |
|---|---|
| Jam Band | On/off |
| Band | Status |
| Style | Choice |
| BPM | Slider |
| Band Volume | Slider |
| Split Key (chord hand below) | Number |
| Drums | On/off |
| Bass | On/off |
| Chords | On/off |
| Chord Memory (A0 = stop) | On/off |
| Hear Left Hand Too | On/off |
| Swing % | Slider |

### MAGIC KEYS (right hand)

| Control | Type |
|---|---|
| Magic Keys | Choice |
| Scale | Choice |
| Key | Choice |

## Piano > Chords & Arpeggiator

[Source](../features.cpp#L1166).

| Control | Type |
|---|---|
| Chord Trigger | Choice |

### ARPEGGIATOR (follows the BPM)

| Control | Type |
|---|---|
| Arpeggiator | On/off |
| Pattern | Choice |
| Speed | Choice |
| Octaves | Number |
| Gate (note length) % | Slider |
| Latch (keeps playing) | On/off |

### NOTE ECHO (every note repeats in time)

| Control | Type |
|---|---|
| Note Echo | On/off |
| Repeats | Number |
| Echo Time | Choice |
| Each Repeat Keeps % | Slider |
| Pitch Per Repeat (half steps) | Number |
| BPM | Slider |

## Piano > Drums & Metronome

[Source](../features.cpp#L1187).

| Control | Type |
|---|---|
| BPM | Slider |
| Tap Tempo (press in time) | Action |
| Beats Per Bar | Number |

### METRONOME

| Control | Type |
|---|---|
| Metronome | On/off |
| Metronome Volume | Slider |

### DRUM MACHINE

| Control | Type |
|---|---|
| Drums | On/off |
| Beat | Choice |
| Drum Kit | Choice |
| Drum Volume | Slider |
| Swing % | Slider |
| Fill Every 4 Bars | On/off |

## Piano > Looper

[Source](../features.cpp#L1206).

| Control | Type |
|---|---|
| Open In-Game Looper (F10) | Action |
| Play / Next Track Instrument | Choice |
| Play / Next Track Effect | Choice |
| Sample Keys Override | On/off |
| FX Amount % | Slider |
| Record / Add Layer | Action |
| Play / Stop | Action |
| Undo Last Track | Action |
| Clear | Action |
| Looper | Status |

### EDIT RECORDED TRACK

| Control | Type |
|---|---|
| Track | Number |
| Sound | Status |
| Change Track Instrument (ENTER) | Apply choice |
| Change Track Effect (ENTER) | Apply choice |
| Track FX Amount % | Live value |
| Track Edit | Status |
| Track Volume % | Live value |
| Mute / Unmute Track | Action |
| Track: Use The Current Sound | Action |

### LENGTH

| Control | Type |
|---|---|
| Loop Length | Choice |
| Custom Beats (x 1/4) | Number |
| Custom Seconds (x 0.1) | Number |
| Length | Status |
| Quantize | Choice |
| Start With First Note | On/off |
| Record Sustain Pedal | On/off |
| Loop Volume % | Slider |
| BPM | Slider |
| Metronome | On/off |
| Save Loop As MIDI | Action |
| Capture What I Just Played | Action |
| Capture | Status |

## Piano > Looper > Quick Sound Slots

[Source](../features.cpp#L1219).

| Control | Type |
|---|---|
| Slot | Number |
| Sound | Status |
| Load Slot (Live / Next Track) | Action |
| Store Current Sound + Effects | Action |

## Piano > Sample Keys

[Source](../features.cpp#L1256).

| Control | Type |
|---|---|
| Open In-Game Sample Studio | Action |
| Enable Sample Keys | On/off |
| Pitch Across Keyboard | On/off |
| Folder | Status |
| Rescan Sample Folder | Action |
| Sample File | Number |
| Selected Sample | Status |
| Status | Status |
| Bind Selected Sample: Play A Key | Action |
| Cancel Key Binding | Action |
| Original Pitch / Root MIDI Key | Number |
| Play Selected Sample Across Keyboard | Action |

### SAMPLE SETTINGS (apply / bind after editing)

| Control | Type |
|---|---|
| Edit Bound MIDI Key | Number |
| Current Binding | Status |
| Pitch (semitones) | Number |
| Sample Volume % | Slider |
| One Shot (play to end) | On/off |
| Sample Filter | Slider |
| Sample Drive | Slider |
| Apply Settings To Binding / Pitched Sample | Action |
| Clear Binding / Pitched Sample | Action |
| Effects | Status |
| Looper | Status |

## Piano > Sample My Piano

[Source](../features.cpp#L1287).

| Control | Type |
|---|---|
| 1 | Status |
| 2 | Status |
| 3 | Status |
| 4 | Status |
| Prepare Detailed FP-10 Capture | Action |
| FP-10 Setup | Status |
| Audio Input (0 = default) | Number |
| Input | Status |
| Quality | Choice |
| Note Length | Choice |
| Record Release Sounds | On/off |
| Sample Memory Budget MB | Number |
| Capture Plan | Status |
| Start Sampling | Action |
| Cancel | Action |
| Status | Status |

## Piano > On Screen

[Source](../features.cpp#L1308).

| Control | Type |
|---|---|
| Keyboard | On/off |
| Keyboard Position | Choice |
| Keyboard Size % | Slider |
| Note Trails | On/off |
| Trail Speed % | Slider |
| Chord Name | On/off |
| Sparks | On/off |
| Note Colors | Choice |
| Opacity | Slider |
| Shown | Choice |

## Piano > Record & Songs

[Source](../features.cpp#L1326).

| Control | Type |
|---|---|
| Start / Stop Recording | Action |
| Recording | Status |
| Song Number | Number |
| Song | Status |
| Play Song | Action |
| Stop Song | Action |
| Player | Status |
| Reload Songs | Action |

## Piano > Piano Controls

[Source](../features.cpp#L1340).

| Control | Type |
|---|---|
| Play The Game With The Piano | On/off |
| Look Speed | Slider |
| Key Map | Status |
| Reload piano_keys.txt | Action |

## Sounds

[Source](../features.cpp#L1350).


### SHOOT SOUND

| Control | Type |
|---|---|
| Custom Shoot Sound | On/off |
| Sound Files | Status |
| Sound Number | Number |
| Sound Chosen | Status |
| Sound Volume | Number |
| Silence Game Gun Sound | On/off |
| Play Sound (test) | Action |
| Reload Sound Files | Action |

### DEATH SOUNDS

| Control | Type |
|---|---|
| Death Sounds | On/off |
| Death Sound Files | Status |
| Death Sound Chance % | Number |
| Death Sound Volume | Number |
| Only My Kills | On/off |
| Play Death Sound (test) | Action |

### HIT SOUNDS

| Control | Type |
|---|---|
| Hit Sounds | On/off |
| Hit Sound Files | Status |
| Hit Sound Number (0 = random) | Number |
| Hit Sound Chosen | Status |
| Hit Sound Volume | Number |
| Play Hit Sound (test) | Action |

## Bots

[Source](../features.cpp#L1390).

| Control | Type |
|---|---|
| Status | Status |
| Bot Control | On/off |

### FORGE (carry one bot)

| Control | Type |
|---|---|
| Forge Mode | On/off |
| Forge Key | Choice |
| Forge Distance (m) | Number |

### TELEPORT TO CROSSHAIR

| Control | Type |
|---|---|
| Teleport Bots | On/off |
| Teleport Key | Choice |
| Teleport | Choice |

### ALL ENEMIES

| Control | Type |
|---|---|
| Freeze Bots | On/off |
| Low Health (1 HP) | On/off |

## ESP

[Source](../features.cpp#L1414).

| Control | Type |
|---|---|
| Status | Status |
| Showing | Status |
| ESP | On/off |

## ESP > Players

[Source](../features.cpp#L1422).

| Control | Type |
|---|---|
| Boxes | On/off |
| Box Style | Choice |
| Skeleton | On/off |
| Chams (overlay) | On/off |
| Real Chams | On/off |
| Real Chams Style | Choice |
| Outline Width | Number |
| Glow Fill Opacity % | Number |
| Real Chams Through Walls | On/off |
| Real Chams On Guns | On/off |
| Chams Opacity | Number |
| Bot Type | On/off |
| Health Bar | On/off |
| Health Numbers | On/off |
| Distance | On/off |
| Highlight Closest | On/off |
| Show Allies | On/off |

### SIZE

| Control | Type |
|---|---|
| Box Height | Choice |
| Box Size % | Number |
| Max Distance | Number |

## ESP > Snaplines

[Source](../features.cpp#L1451).

| Control | Type |
|---|---|
| Snaplines | On/off |
| From | Choice |

## ESP > Extras

[Source](../features.cpp#L1457).

| Control | Type |
|---|---|
| Off-Screen Arrows | On/off |
| Radar | On/off |
| Radar Range (m) | Number |
| Crosshair | On/off |
| Enemy Counter | On/off |
| Helicopters | On/off |
| Bullet Tracers | On/off |
| Tracer Type | Choice |
| Tracer Time (ms) | Number |
| Bullet Impact Boxes | On/off |
| Impact Box Time (ms) | Number |
| Impact Box Size | Number |
| Damage Numbers | On/off |
| Damage Number Time (ms) | Number |
| Only My Hits | On/off |
| Weapons On Ground | On/off |
| Weapon / Explosive Box | Choice |
| Weapon Names | On/off |
| Weapon Icons | On/off |
| Claymores / Gas / Explosives | On/off |

## ESP > Colors

[Source](../features.cpp#L1485).

| Control | Type |
|---|---|
| Fade Speed | Number |
| Enemies | Choice |
| Enemies Fade | Choice |
| Allies | Choice |
| Allies Fade | Choice |
| Closest | Choice |
| Closest Fade | Choice |
| Skeleton | Choice |
| Skeleton Fade | Choice |
| Snaplines | Choice |
| Snaplines Fade | Choice |
| Weapons | Choice |
| Weapons Fade | Choice |
| Explosives | Choice |
| Explosives Fade | Choice |
| Crosshair | Choice |
| Crosshair Fade | Choice |
| Tracers | Choice |
| Tracers Fade | Choice |
| Impact Boxes | Choice |
| Impact Boxes Fade | Choice |
| Damage Numbers | Choice |
| Damage Number (kill) | Choice |
| Real Chams Visible | Choice |
| Real Chams Visible Fade | Choice |
| Real Chams Hidden | Choice |
| Real Chams Hidden Fade | Choice |
| Chams | Choice |
| Chams Fade | Choice |

## ESP > Setup

[Source](../features.cpp#L1527).

| Control | Type |
|---|---|
| Screen Size | Choice |
| Bones | Choice |
| Camera Position | Choice |

## Aimbot

[Source](../features.cpp#L1540).

| Control | Type |
|---|---|
| Status | Status |
| Aimbot | On/off |
| 360 Mode (all around) | On/off |
| Silent Aim | On/off |
| Target Helicopters | On/off |
| Target Claymores / Gas | On/off |
| Auto Shoot | On/off |
| Auto Shoot Mode | Choice |
| Tap Length (ms) | Number |
| Aim Key | Choice |
| Aim At | Choice |
| Autowall | On/off |
| Autowall Fallback Cover (in) | Number |
| Hit Check | On/off |
| Priority | Choice |
| Sticky Target | On/off |
| Switch Delay (ms) | Number |
| FOV (pixels) | Number |
| Smoothing | Number |
| Max Distance | Number |
| Draw FOV Circle | On/off |
| Mark Target | On/off |
| Ignore Downed | On/off |
| Visible Only | On/off |

## Settings

[Source](../features.cpp#L1575).

| Control | Type |
|---|---|
| Game Version | Status |
| Menu Color | Choice |
| Menu X Position | Number |
| Menu Y Position | Number |

### CONTROL

| Control | Type |
|---|---|
| Mouse Control | On/off |
| Block Game Input While Open | On/off |

### MENU SIZE

| Control | Type |
|---|---|
| Menu Width | Number |
| Menu Length (rows) | Number |
| Text Size % | Number |
| Row Spacing | Number |
| Reset Menu Size | Action |

### WATERMARK

| Control | Type |
|---|---|
| Watermark | On/off |
| Show FPS | On/off |
| Watermark Position | Choice |

### MENU LOOK

| Control | Type |
|---|---|
| Menu Font | Choice |
| ESP Font | Choice |
| ESP Text Size % | Number |
| Background Opacity % | Number |

### MOD MENU BACKGROUND

| Control | Type |
|---|---|
| Mod Menu Picture (0 = none) | Number |
| Mod Menu Picture File | Status |
| Mod Menu Picture Opacity % | Number |
| Mod Menu Picture Darken % | Number |
| Mod Menu Effect | Choice |
| Mod Menu Effect Amount % | Number |
| Rainbow Mod Menu Color | On/off |

### GAME MAIN MENU BACKGROUND

| Control | Type |
|---|---|
| Game Menu Picture (0 = video) | Number |
| Game Menu Picture File | Status |
| Game Menu Picture Darken % | Number |
| Hide Game Menu Smoke | On/off |
| Game Menu Effect | Choice |
| Game Menu Effect Amount % | Number |
| Reload Pictures | Action |

### DEVELOPMENT

| Control | Type |
|---|---|
| Save Settings | Action |
| Load Settings | Action |
| Unload Menu | Action |

## Settings > Debug

[Source](../features.cpp#L1660).


### STATUS

| Control | Type |
|---|---|
| Movement Settings | Status |
| Shots Straightened | Status |
| Explosive Bullets | Status |
| Autowall Engine | Status |
| Silence Gun Sound | Status |
| Death Sounds | Status |
| Music | Status |
| Real Chams | Status |

### LOG

| Control | Type |
|---|---|
| Log Game Sound Names | On/off |
| Log Game Music Names | On/off |
| Log Chams Info | Action |
| Log Ammo Places | Action |
| Log Main Menu Draws | Action |
| Log Aim Info | Action |
| Log Nearby (all types) | Action |
| Log Helicopters | Action |
| Log Bones | Action |
| Log Entities | Action |
| Log All Values | Action |

### MONEY LOOKUP

| Control | Type |
|---|---|
| Lookup | Status |
| Finder | Status |
| Finder Value | Number |
| Finder: Search | Action |
| Finder: Start Over | Action |
| Log Player Fields | Action |

### SHIELD LOOKUP

| Control | Type |
|---|---|
| Lookup | Status |
| Finder | Status |
| Finder Value | Number |
| Finder: Search | Action |
| Finder: Start Over | Action |
| Log Player Fields | Action |

### WAVE LOOKUP

| Control | Type |
|---|---|
| Lookup | Status |
| Finder | Status |
| Finder Value | Number |
| Finder: Search | Action |
| Finder: Start Over | Action |
| Log Player Fields | Action |

## Settings > Profiles

[Source](../features.cpp#L1715).

| Control | Type |
|---|---|
| Active Profile | Status |
| Startup Profile | Status |

### CHOOSE

| Control | Type |
|---|---|
| Profiles Found | Status |
| Profile Number | Number |
| Selected | Status |
| Load Selected | Action |
| Save Current Settings To Selected | Action |
| Load Selected On Startup | Action |
| No Startup Profile | Action |
| Delete Selected | Action |

### NEW PROFILE

| Control | Type |
|---|---|
| New Profile Name | Text |
| Save As New Profile | Action |
