#pragma once
#include "pch.h"

// =====================================================================
//  Hits: what happens when one of YOUR shots hurts an enemy
//
//  The game does not tell us "you hit him". So every frame the health of
//  all enemies is compared with the frame before: if it went down and you
//  fired a moment ago, that was your hit, and the difference is the damage.
//
//    - hit sound      a .wav from the "hit-sounds" folder next to the DLL
//    - damage numbers the damage floats up from the enemy and fades out
// =====================================================================

namespace Hits
{
    struct Settings
    {
        bool sound        = false;   // play a hit sound      (set by the "Hit Sounds" option)
        int  soundNumber  = 0;       // 0 = random file, 1.. = that file
        int  volume       = 80;      // 0..100
        bool numbers      = false;   // floating damage numbers (set by the "Damage Numbers" option)
        int  numberMs     = 900;     // how long a number stays
        int  colorNumber  = 2;       // Esp::COLOR_NAMES index (Yellow)
        int  colorKill    = 0;       // colour of the number that killed (Red)
        bool onlyMine     = true;    // only when you fired within the last 0.4 s
    };
    Settings& Config();

    void Tick();                     // call every frame while the option is ON
    void Stop();
    std::string Status();            // "12 hits, 843 damage"
}
