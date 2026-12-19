#pragma once
#include "pch.h"

// =====================================================================
//  Basic aimbot for bots: while the aim key is held, turns your view
//  toward the chosen body point of the best target inside the FOV circle.
//
//  It works by changing the game's view angles (where you look), so it
//  aims exactly like moving the mouse would. Aim points are the real
//  bones from the game (Head = j_head, Neck = j_neck, Chest = j_spineupper,
//  Stomach = j_spinelower), falling back to approximate points if needed.
// =====================================================================

namespace Aimbot
{
    struct Settings
    {
        int  key          = 0;      // 0 Right Mouse, 1 Left Mouse, 2 Left Alt, 3 Left Shift,
                                    // 4 Mouse 4, 5 Mouse 5, 6 Always on
        int  bone         = 0;      // 0 Head, 1 Neck, 2 Chest, 3 Stomach, 4 Auto (first one a bullet can reach)
        int  fov          = 150;    // circle radius in pixels
        int  smooth       = 5;      // 1 = snap instantly, higher = slower / smoother
        int  priority     = 0;      // 0 = closest to crosshair, 1 = closest distance, 2 = lowest health
        bool sticky       = false;  // stay on the same bot until it is dead / can't be hit any more
        int  fireMode     = 0;      // auto shoot: 0 = tap (one decision per shot), 1 = hold (fastest)
        int  tapMs        = 30;     // tap mode: how long each press / each pause lasts
        int  switchDelay  = 60;     // auto shoot: wait this many ms after changing to a new target
        int  maxDistance  = 0;      // meters, 0 = no limit
        bool drawFov      = true;   // draw the FOV circle
        bool showTarget   = true;   // mark the point being aimed at
        bool ignoreDowned = true;   // skip bots in last stand
        bool visibleOnly  = true;   // skip bots behind walls (game's own sight check, trace.h)
        bool fullCircle   = false;  // 360: also target bots outside the FOV circle / behind you
        bool helicopters  = true;   // also aim at enemy helicopters
        bool explosives   = false;  // also aim at enemy claymores / gas canisters (shoot them from a distance!)
        bool silent       = false;  // silent aim: your view stays, your bullets fly at the target
        bool autowall     = false;  // also take bots behind cover thin enough to shoot through
        int  autowallMax  = 24;     // thickest cover to shoot through, in game units (inches)
        bool hitCheck     = true;   // only lock on when a bullet would really land (bodies / glass in the way count)
        bool autoShoot    = false;  // fire automatically while a target is lined up
    };
    Settings& Config();

    void Tick();                    // call every frame while the aimbot is ON
    void Stop();                    // release the fire button + stop bending bullets
    void LogInfo();                 // write view angle / camera info to the log

    std::string StatusText();
}
