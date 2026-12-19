#pragma once
#include "pch.h"
#include "pianofx.h"
#include "pianorack.h"
#include "pianosynth.h"
#include "pianomodel.h"

// =====================================================================
//  Piano - play your real piano / keyboard while in the game
//
//  CONNECTING
//      Any MIDI keyboard works. A Roland FP-10 shows up in Windows as a
//      normal MIDI device when it is plugged in with USB (USB "COMPUTER"
//      port -> PC). The menu listens to it with the Windows MIDI functions.
//      Only one program can listen to a MIDI device at a time: close the
//      Roland Piano App / a DAW first.
//      Bluetooth: the FP-10 sends only MIDI over Bluetooth (no sound), and
//      Windows does not offer Bluetooth MIDI to normal programs by itself.
//      With a "Bluetooth MIDI -> MIDI port" bridge program it shows up as a
//      MIDI device and works here as well. USB is quicker and simpler.
//
//  SOUND (the FP-10 sends no sound over USB, only which keys are pressed)
//      Built-in Synth  - small synthesizer in the menu (pianosynth.h)
//      SoundFont       - real recorded instruments from a .sf2 file in
//                        <folder of the DLL>\soundfonts\  (TinySoundFont)
//      Windows Synth   - the "Microsoft GS Wavetable Synth" (higher delay)
//      Sampled Piano   - recordings of YOUR piano (pianosampler.h), made by
//                        "Sample My Piano": the menu plays every few keys on
//                        the piano over USB and records its sound through an
//                        audio cable (piano PHONES -> PC line in). After that
//                        it sounds like your piano without the cable.
//      Real Piano Sound- the piano's own sound live through the audio cable
//      Modeled Grand   - a physically modeled grand piano (pianomodel.h): real
//                        simulated strings, hammers, soundboard, dampers and
//                        pedal resonance, like the modeling digital pianos do
//      Off             - only the piano's own speakers / headphones
//  All sounds made by the PC go through the effects in pianofx.h.
//
//  STUDIO (like in a DAW)
//      Layer / Split  - a second sound on top, or a different sound for the left hand
//      Synth Lab      - build your own synth sound (wave, ADSR, detune)
//      Chord Trigger  - one key plays a whole chord
//      Arpeggiator    - plays the held keys one after the other, in time
//      Metronome, Drum Machine (12 beats), Tap Tempo
//      Looper         - bars or any length you like; every layer is a track with its
//                       own sound + effects, the sustain pedal is recorded too
//
//  ALSO
//      on-screen keyboard, rising note trails, chord names, particles;
//      record what you play to a .mid file; play .mid files from
//      <folder of the DLL>\piano-songs\ (keys light up, Synthesia style);
//      play the game with the piano (piano_keys.txt: note -> game key).
// =====================================================================

namespace Piano
{
    constexpr int LOOP_TRACK_LIMIT = 64;
    struct Settings
    {
        bool enabled   = false;     // listen to the piano
        int  device    = 0;         // 0 = automatic, 1.. = MIDI input number
        int  engine    = 1;         // 0 off, 1 built-in synth, 2 SoundFont, 3 Windows synth, 4 sampled piano, 5 real piano sound (cable), 6 modeled grand
        PianoModel::Params model;   // the modeled grand piano (pianomodel.h)
        int  voice     = 0;         // built-in synth: see PianoSynth::Names()
        int  soundfont = 1;         // file number in soundfonts\ (alphabetical)
        int  preset    = 1;         // instrument inside the SoundFont
        int  volume    = 80;        // 0..200 (100 = the old maximum)
        int  transpose = 0;         // half steps, -24..24
        int  latency   = 2;         // 0 lowest .. 3 safe (bigger = fewer crackles, more delay)
        int  sampleSet = 1;         // folder number in piano-samples\ (alphabetical)
        int  release   = 100;       // how long notes ring after letting go, percent
        int  audioInput = 0;        // 0 = Windows' default recording device, 1.. = that input
        int  inputVolume = 100;     // percent, for "Real Piano Sound"
        int  sampleQuality = 1;     // 0 quick, 1 good, 2 best, 3 every key, 4 FP-10 detail
        int  sampleMemoryMB = 384;  // capture length budget, fits the 32-bit sample loader
        bool sampleRelease = true;  // Sample My Piano: also record the sound of letting go
        int  sampleLength  = 1;     // Sample My Piano: 0 short, 1 normal, 2 long notes
        bool releaseSounds = true;  // Sampled Piano: play the recorded release sounds
        int  releaseVolume = 100;   // percent
        int  sampleResonance = 20;  // extra cross-note / pedal resonance; 0 preserves captured audio alone
        int  sampleCleanup = 65;    // offline noise reduction on load; originals stay intact
        int  fxPreset = 0, quickSoundSlot = 1;
        int  velCurve      = 0;     // 0 normal, 1 light touch, 2 heavy touch, 3 fixed (always loud)

        // studio
        PianoSynth::Lab lab;        // "Synth Lab" voice
        int  layerMode   = 0;       // 0 off, 1 layer (both sounds), 2 split (left hand = layer sound)
        int  layerVoice  = 6;       // built-in voice for the layer / left hand
        int  layerVolume = 60;
        int  layerOctave = 0;       // -2..2
        int  splitKey    = 60;      // split point: keys below it play the layer sound
        int  chordMode   = 0;       // PianoDaw::ChordNotes
        bool arp         = false;
        int  arpPattern  = 0;       // up, down, up-down, random, as played, chord, down-up, converge
        int  arpRate     = 2;       // 1/4, 1/8, 1/16, 1/32, 1/8 triplets, 1/16 triplets
        int  arpOctaves  = 1;
        int  arpGate     = 60;      // percent of a step the note is held
        bool arpLatch    = false;   // keeps playing after letting go
        int  bpm         = 100;
        bool metronome   = false;
        int  metroVolume = 50;
        int  beatsPerBar = 4;
        bool drums       = false;
        int  drumPattern = 0;
        int  drumVolume  = 70;
        int  swing       = 0;       // percent
        bool drumFills   = true;
        int  loopBars    = 1;       // 0 = 1 bar, 1 = 2, 2 = 4, 3 = 8, 4 = free (press again to close, exact), 5 = custom beats, 6 = custom seconds
        int  loopBeats   = 24;      // custom length in quarter beats (24 = 6 beats)
        int  loopTenths  = 50;      // custom length in tenths of a second (50 = 5.0 s)
        bool loopPedal   = true;    // the sustain pedal is recorded into the loop
        int  loopTrack   = 1;       // the track the menu shows (1..LOOP_TRACK_LIMIT)
        bool sampleKeys = false, samplePitched = false, sampleOneShot = false;
        int sampleFile = 1, sampleKey = 60, sampleRoot = 60;
        int samplePitch = 0, sampleGain = 100, sampleCutoff = 100, sampleDrive = 0;
        int  loopQuantize = 0;      // 0 off, 1 = 1/8, 2 = 1/16
        bool loopWaitNote = true;   // recording starts with the first note
        int  loopVolume  = 100;

        // Studio (F9) - Teenage Engineering style: Pocket Operator sequencer + punch-in effects, OP-1 Tombola
        bool studio      = false;   // the Studio window is open
        int  studioMode  = 0;       // 0 synth, 1 drums (sequencer), 2 tonic (drum sounds), 3 tombola, 4 punch-in, 5 sampler
        int  studioX = -1, studioY = -1;   // position (-1 = above the keyboard)
        int  studioSize  = 100;     // percent
        bool seqPlay     = false;   // the step sequencer runs
        bool seqRec      = false;   // playing records into the pattern
        int  pattern     = 1;       // 1..16
        int  chainTo     = 1;       // play patterns pattern..chainTo one after the other
        int  track       = 0;       // 0..6 drums, 7 = notes
        bool drumPads    = true;    // the 7 lowest white keys play / record the 7 drums
        bool punchKeys   = true;    // the 16 highest keys hold punch-in effects
        int  teA = 50, teB = 50;    // FM / String / Pulse character
        bool tombola     = false;   // piano keys drop balls into the Tombola (Studio: TOMBOLA)
        int  tombGravity = 50, tombSpin = 25, tombSides = 6, tombLife = 12;
        int  drumTone[7][4] = { { 50, 50, 50, 50 }, { 50, 50, 50, 50 }, { 50, 50, 50, 50 }, { 50, 50, 50, 50 },
                                { 50, 50, 50, 50 }, { 50, 50, 50, 50 }, { 50, 50, 50, 50 } };   // pitch, decay, colour, level (saved with the patterns)
        int  drumKit = 0;           // PianoDaw::KitName: 808, 909, Pocket Lo-Fi, Electro FM, Acoustic, Trap 808
        int  koSource = 1;          // K.O. sampler: 0 line in / mic, 1 what you hear (the PC's sound, game included)
        int  koLength = 20;         // seconds x10 that GRAB takes
        int  koStart  = 0;          // percent: where the sample starts playing

        // Jam Band: your left hand plays chords, a band plays along (drums, bass, chords)
        bool jam         = false;
        int  jamStyle    = 0;       // PianoDaw::JamStyles
        int  jamSplit    = 54;      // keys below this (F#3) are the chord hand
        int  jamVolume   = 80;
        bool jamDrums = true, jamBass = true, jamChords = true;
        bool jamMemory   = true;    // keeps playing the last chord after you let go (lowest key A0 = stop)
        bool jamHearLeft = false;   // also hear the left hand's own notes
        // Magic Keys: no wrong notes
        int  magicMode   = 0;       // 0 off, 1 snap to the scale, 2 white keys play the scale, 3 follow the band's chord
        int  magicScale  = 0;       // PianoDaw::Scales
        int  magicKey    = 0;       // 0 = C .. 11 = B
        // Note Echo (Ableton Live MIDI effect): notes repeat in time
        bool noteEcho     = false;
        int  echoRepeats  = 3;
        int  echoTime     = 1;      // 1/16, 1/8, dotted 1/8, 1/4, 1/8 triplet
        int  echoFeedback = 60;     // percent of the loudness each repeat keeps
        int  echoPitch    = 0;      // half steps up / down every repeat
        PianoFx::Params fx;         // sound effects (pianofx.h)
        PianoRack::Params inserts; // ordered instrument inserts, independent for each looper track

        // on screen
        bool keyboard     = true;
        int  keyboardPos  = 0;      // 0 bottom, 1 top
        int  keyboardSize = 100;    // percent
        int  opacity      = 85;
        bool trails       = true;
        int  trailSpeed   = 100;    // percent
        int  colorMode    = 0;      // 0 rainbow (by note), 1 by velocity, 2.. = ESP colours
        bool chordName    = true;
        bool particles    = true;
        int  show         = 0;      // 0 always, 1 only in the menus, 2 only in a match

        // playing the game with the piano
        bool controls  = false;
        int  lookSpeed = 8;         // mouse movement per frame for the LOOK keys
        int  song      = 1;         // MIDI player: file number in piano-songs\ (alphabetical)
    };
    Settings& Config();

    void Tick(bool inMatch);        // call EVERY frame (connects, plays songs, draws)
    void Shutdown();                // menu unloads

    // status lines for the menu
    std::string Status();           // "FP-10 connected" / "no MIDI device found" ...
    std::string DeviceName();       // name of "MIDI Device" (0 = automatic)
    std::string EngineStatus();     // sound output state, voices
    std::string SoundFontName();
    std::string PresetName();
    std::string RecordStatus();
    std::string SongName();
    std::string PlayerStatus();
    std::string ControlsStatus();

    void Reconnect();
    void ReloadSoundFonts();
    void ReloadSongs();
    void ReloadControls();
    void ReloadSampleSets();
    std::string SampleSetName();
    std::string AudioInputName();
    void StartSampling();           // "Sample My Piano"
    void CancelSampling();
    std::string SamplingStatus();
    extern const std::vector<std::string> FX_PRESETS;
    void ApplyFxPreset(int index);
    void TestChord();
    void AllNotesOff();
    void RecordToggle();
    void PlaySong();
    void StopSong();

    // studio
    std::vector<std::string> DrumPatternNames();
    void TapTempo();
    void LoopRecord();              // record / close the loop / overdub on / off
    void LoopPlayStop();
    void LoopUndo();                // remove the last layer
    void LoopClear();
    constexpr int LOOP_SECTION_LIMIT = 32;
    int LoopSectionCount();
    int LoopActiveSection();
    int LoopQueuedSection();
    int LoopSectionPasses();
    std::string LoopSectionName(int section);
    int LoopSectionRepeats(int section);
    void LoopSectionSetRepeats(int section, int repeats);
    void LoopSectionRename(int section, const std::string& name);
    void LoopAddSection();
    void LoopSelectSection(int section, bool immediate = false);
    void LoopNextSection();
    bool LoopAutoAdvance();
    void LoopSetAutoAdvance(bool on);
    bool SaveLoopProject(const std::wstring& path);
    bool LoadLoopProject(const std::wstring& path);
    std::string LoopProjectStatus();
    std::wstring LoopProjectFolder();
    void GetLoopNotes(std::vector<float>& positions, std::vector<int>& keys, std::vector<int>& tracks);
    namespace LoopGui { void Open(); void OpenSampleEditor(); void Close(); void Shutdown(); bool IsOpen(); void Tick(bool inMatch); }
    void LoopSave();                // -> piano-songs\loop ....mid
    std::string LoopStatus();
    std::string LoopLengthInfo();
    // every layer of the loop is a track with its own sound (instrument, layer, K.O. sample, effects, pedal)
    int  LoopTrackCount();
    std::string LoopTrackInfo(int track);          // zero-based track
    std::vector<std::string> LoopTrackInfos();
    void ReloadKeySamples();
    void UseFP10Setup();
    void PrepareFP10Capture();
    std::string FP10SetupStatus();
    std::string SamplingPlan();
    void ReloadPianoSound();
    std::string KeySampleName();
    std::string KeySampleStatus();
    std::string KeySampleBindingInfo();
    void BindKeySample();
    void CancelKeySampleBind();
    void UsePitchedKeySample();
    void UpdateKeySample();
    void ClearKeySample();
    struct SampleEditInfo
    {
        bool ready=false, oneShot=false;
        int frames=0, rate=44100, start=0, end=0, pitch=0, volume=100, cutoff=100, drive=0, effect=0, amount=100;
        std::string name;
        float peaks[256] = {};
    };
    bool SampleEditorLoad(const std::wstring& path);
    bool SampleEditorLoadSelected();
    std::wstring SampleEditorFolder();
    SampleEditInfo SampleEditorInfo();
    void SampleEditorTrim(int startFrame, int endFrame);
    void SampleEditorSettings(int pitch, int volume, int cutoff, int drive, bool oneShot);
    void SampleEditorEffect(int preset, int amount);
    void SampleEditorPreview(bool on);
    void SampleEditorBind(bool learn);
    bool SampleEditorBake();
    bool SampleEditorExport(const std::wstring& path);
    int  LoopTrackVolume(int track);
    void LoopTrackSetVolume(int track, int volume);  // 0..200 %
    void LoopTrackMute(int track);
    void LoopTrackUseCurrentSound(int track);       // the track takes the sound that is set right now
    void LoopTrackSetSound(int track, int sound);
    int LoopTrackSound(int track);
    int LoopTrackEffect(int track);
    void LoopTrackSetFx(int track, int preset);
    int LoopTrackFxAmount(int track);
    void LoopTrackSetFxAmount(int track, int amount);
    std::string LoopEditStatus();
    PianoRack::Params InstrumentRack(int track = -1); // -1 live; otherwise active-loop track
    bool SetInstrumentRack(int track, const PianoRack::Params& rack);
    std::vector<std::string> SoundNames();
    void LoadSoundSlot();
    void StoreSoundSlot();
    std::string SoundSlotInfo();
    std::string StudioStatus();     // BPM, what is running

    struct Transport
    {
        bool  running = false;      // metronome / drums / looper / arp clock
        int   bpm = 100, beatsPerBar = 4;
        double beat = 0.0;          // position in beats
        int   loopState = 0;        // 0 empty, 1 waiting for the first note, 2 recording, 3 playing, 4 overdub, 5 stopped
        float loopPos = 0.f, loopLen = 0.f;   // in beats
        int   loopLayers = 0;
        bool  arp = false, drums = false, metronome = false;
        bool  seqPlay = false, seqRec = false;
        int   seqStep = -1, seqPattern = 1;   // which step / pattern the sequencer plays
        int   punch = -1;           // punch-in effect held right now
        bool  jamPlaying = false;
        int   jamRoot = -1, jamType = 0;
    };
    Transport GetTransport();

    // Original voice IDs 0..20 are stable; new instruments follow the five TE voices.
    constexpr int NUM_VOICES = PianoSynth::NUM_INSTRUMENTS + 5;
    constexpr int VOICE_TE_FIRST = PianoSynth::LEGACY_INSTRUMENTS;
    constexpr int VOICE_KO = VOICE_TE_FIRST + 4; // keep existing saved voice IDs stable
    constexpr int SOUND_FIRST_VOICE = 3;   // the sound list: 0 your sampled piano, 1 SoundFont, 2 modeled grand, then every voice
    std::vector<std::string> VoiceNames();
    // every sound in one list (Studio SOUND knob): your sampled piano, the SoundFont, then all voices
    int  SoundCount();
    int  CurrentSound();
    std::string SoundListName(int i);
    void SetSound(int i);
    void ToggleStudio();

    // ---- for other parts of the menu (funfx.cpp) ----
    void KeepAudio(bool on);         // keep the PC's sound output running even with the piano off
    void ChoirNote(int key, int vel, bool on);   // Choir of the Fallen: a sung "aah" (Speak engine), held until off
    void ChoirAllOff();

    std::vector<std::string> JamStyleNames();
    std::vector<std::string> ScaleNames();
    std::string JamStatus();
    void Capture();                  // Ableton-style Capture MIDI: what you just played -> .mid + loop
    std::string CaptureStatus();         // "Funk: Am7" / "waiting for a chord (left hand)" ...

    // ---- for the on-screen part (pianoview.cpp) ----
    struct NoteBar
    {
        uint8_t  key, vel;
        bool     fromSong;
        DWORD    start, end;        // GetTickCount; end = 0 while the key is held
        uint32_t serial;            // counts up with every note
        uint8_t source;             // input, MIDI song, generated notes, looper
    };
    void GetKeys(uint8_t vel[128], bool& sustain);       // velocity of every held key (0 = up)
    int  GetBars(NoteBar* out, int max);                 // the newest notes, oldest first
    void Draw(bool inMatch);                             // pianoview.cpp
}
