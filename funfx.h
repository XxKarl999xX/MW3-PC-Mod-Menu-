#pragma once
#include "pch.h"

// =====================================================================
//  Fun FX - game effects that use the piano's sound engine and Body FX
//
//  RHYTHM COMBAT   shots fired on the beat do real extra damage (the game's
//                  own bullet power is raised for that shot, trace.cpp), a
//                  combo of on-beat shots raises it further, enemies swell
//                  on every beat, a ring around the crosshair shows the beat.
//                  The beat: the piano's drums / metronome (started for you).
//  SQUASH          enemies you hit squash flat and wobble back (bighead.cpp)
//  CHOIR           every enemy you kill starts singing one note ("aah") and
//                  keeps singing; kill by kill a big chord builds up, the
//                  last kill completes the harmony, then the next chord.
// =====================================================================

namespace FunFx
{
    struct Settings
    {
        // rhythm combat
        int  backing     = 0;       // 0 drums, 1 metronome, 2 use what is already playing
        int  window      = 18;      // how close to the beat counts, % of a beat (each side)
        int  multiplier  = 200;     // damage on the beat, %
        bool combo       = true;    // on-beat shots in a row raise it (up to 2x more)
        bool offPenalty  = false;   // shots off the beat do only half damage
        int  pulse       = 15;      // enemies swell on the beat, %
        bool ring        = true;    // the beat ring around the crosshair
        // squash
        bool squashOnlyMine = true;
        // choir
        int  choirKey    = 0;       // 0 = C .. 11 = B
        int  choirSize   = 6;       // voices until the chord is complete (3..8)
        int  choirVolume = 90;
        bool choirOnlyMine = true;
    };
    Settings& Config();

    void RhythmTick();   void RhythmStop();   std::string RhythmStatus();
    void SquashTick();   void SquashStop();
    void ChoirTick();    void ChoirStop();    std::string ChoirStatus();
}
