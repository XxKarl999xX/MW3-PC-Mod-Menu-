#pragma once
#include "pch.h"

// =====================================================================
//  Your own music instead of (or on top of) the game's music
//
//  WHERE THE FILES GO
//      <folder of mw3menu.dll>\music\
//      e.g. bin\Win32\Release\music\my song.mp3
//  FORMATS
//      .mp3            (any normal MP3)
//      .wav            (uncompressed 16-bit PCM)
//
//  MODES
//      Music Player       - your songs play one after the other all the time
//                           (main menu, loading, in the match).
//      Replace Game Music - your songs only play while the game itself would
//                           play music; the game's own track is not started.
//
//  HOW IT WORKS
//  The file is decoded by the menu itself (musicdec.h, minimp3) and played
//  through Windows' waveOut on a small thread of our own, so the game never
//  waits for it. Two game functions are hooked:
//      0x459290  "start a music track"   -> we do not let it start, and note
//                                           that music should be playing now
//      0x482AE0  "stop the music tracks" -> our song stops too
//  Menu music that goes through the normal sound function (sounds.cpp hook)
//  is caught by its name ("...music..." / "mus_...").
// =====================================================================

namespace Music
{
    struct Settings
    {
        int  mode   = 0;        // 0 off, 1 music player, 2 replace game music
        int  order  = 0;        // 0 random, 1 in order (alphabetical), 2 one song on repeat
        int  track  = 1;        // song number for "one song" (1 = first file, alphabetical)
        int  volume = 60;       // 0..100
        bool muteGame = true;   // music player mode: also keep the game's own music quiet
        bool newSongOnChange = false;   // replace mode: start another song whenever the game switches its track
        bool logNames = false;  // write the game's music names to the log
        bool muteMenu = false;  // keep the game's music quiet in the main menu / lobby (works with the player off too)
        bool muteMatch = false; // keep the game's music quiet during a match
    };
    Settings& Config();

    void Tick(bool inMatch);    // call EVERY frame (also outside a match)
    void Shutdown();            // menu unloads

    void Reload();              // look at the music folder again
    void Next();
    void Previous();
    void TogglePause();

    std::string Files();        // "12 songs" / "no songs in ...\music"
    std::string TrackName();    // file name of "Song Number"
    std::string NowPlaying();   // file name, "(paused)", "(waiting for game music)" ...
    // For the visualizer: what the song sounds like at this moment.
    constexpr int VIS_BANDS = 32;     // loudness 0..1 of 32 pitch ranges, bass first
    constexpr int VIS_WAVE  = 256;    // the raw sound wave, -1..1
    bool GetVisData(float* bands, float* wave, float* level);   // false = nothing is playing (all zero)

    std::string Status();       // hook state + counters (debug)
}
