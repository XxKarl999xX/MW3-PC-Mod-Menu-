#pragma once
#include "pch.h"

// =====================================================================
//  Custom shoot sound
//
//  Plays your own sound every time you fire, on top of the game's sound.
//
//  WHERE THE FILES GO
//      <folder of mw3menu.dll>\sounds\*.wav
//      e.g. bin\Win32\Release\sounds\shoot.wav
//  FORMAT
//      WAV, uncompressed PCM, 16-bit (8-bit also works), any sample rate,
//      mono or stereo. Short, no silence at the start.
//
//  HOW IT WORKS
//  The menu already hooks the game's "player fires a bullet" function
//  (trace.cpp). That hook only raises a flag; a small thread of our own
//  then plays the sound through Windows (waveOut), so the game never
//  waits for audio. 8 copies can play at once, so automatic fire overlaps
//  instead of cutting each shot off.
// =====================================================================

namespace Sounds
{
    struct Settings
    {
        int  sound  = 1;         // which file (1 = first in the folder, alphabetical)
        int  volume = 80;        // 0..100
        bool muteGame = false;   // silence the game's own sound of YOUR gun (bots keep theirs)
        int  killChance   = 35;      // death sound: chance in % that a kill plays one
        int  killVolume   = 80;      // 0..100
        bool killOnlyMine = true;    // only when you fired within the last 1.5 s (so allies' kills stay quiet)
        bool logNames = false;   // write every new game sound name to the log (to find what to silence)
    };
    Settings& Config();

    //  SILENCING THE GAME'S OWN GUN SOUND
    //  Every sound the game starts goes through one function (0x6B2E00,
    //  found through its error text "attempted to play spatialized alias").
    //  Its first argument is the sound "alias", which starts with its name,
    //  e.g. "weap_fad_fire_plr". We hook that function and simply do not
    //  start sounds whose name says "player" + "fire / shot".

    void Tick();                 // call every frame while the option is ON
    void Stop();                 // option turned off
    void Shutdown();             // menu unloads: stop the thread, close the audio devices

    void Reload();               // look at the sounds folder again
    void PlayTest();             // play the chosen sound once
    std::string Status();        // "3 sounds" / "no .wav files in ...\sounds"
    std::string CurrentName();   // file name of the chosen sound
    // Death sounds: a random .wav from <folder of the DLL>\death-sounds\ when
    // an enemy dies, with a chance (so it only happens now and then).
    void KillTick();             // call every frame while the option is ON
    void KillStop();
    void KillTest();             // play a random death sound now
    std::string KillFiles();     // "3 sounds"
    std::string KillStatus();    // the same plus counters (debug)

    // Hit sounds: .wav files in <folder of the DLL>\hit-sounds\, played by hits.cpp
    bool ReadyForHits();         // files loaded + the shot hook installed
    int  ShotAgeMs();            // milliseconds since you last fired
    void PlayHit(int sound, int volume);   // sound: 1.. = that file, 0 = a random one
    std::string HitFiles();      // "2 sounds"
    std::string HitName(int sound);

    // Other files (music.cpp) can look at every game sound name too:
    // return true = that sound is not started.
    typedef bool (*AliasFilterFn)(const char* lowerCaseName);
    void SetAliasFilter(AliasFilterFn fn);
    void EnsureAliasHook();      // install the game sound hook now (safe to call again)

    std::string MuteStatus();    // "ready, 12 silenced" / "game version mismatch"
}
