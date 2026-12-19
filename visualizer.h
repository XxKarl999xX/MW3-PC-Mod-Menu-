#pragma once
#include "pch.h"

// =====================================================================
//  Music visualizer - shapes on screen that move with YOUR music (music.h)
//
//  music.cpp works out, about 50 times a second, how loud the bass, the
//  middle and the treble of the song are right now (32 "bands") and what
//  the sound wave looks like. This file only draws that, with the menu's
//  normal drawing functions (Menu::DrawRect / DrawLine).
//  It shows nothing while no custom song is playing.
// =====================================================================

namespace Visualizer
{
    constexpr int NUM_STYLES = 10;
    extern const std::vector<std::string> STYLE_NAMES;      // "Off", "Side Bars", ...
    extern const std::vector<std::string> COLOR_NAMES;      // the ESP colours + "Rainbow" + "Spectrum"

    struct Settings
    {
        int style   = 0;        // index into STYLE_NAMES
        int color   = 10;       // index into COLOR_NAMES
        int opacity = 70;       // 10..100
        int size    = 100;      // 25..300 percent
        int show    = 0;        // 0 always, 1 only in the menus (not in a match), 2 only in a match
        bool beatFlash = false; // the whole screen edge flashes on a bass hit (on top of any style)
    };
    Settings& Config();

    void Draw(bool inMatch);    // call every frame
}
