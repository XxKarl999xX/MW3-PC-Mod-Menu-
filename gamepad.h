#pragma once
#include "pch.h"

// =====================================================================
//  Controller - an Xbox (or any XInput) controller for the menu AND the game
//
//  MW3 on PC has no controller support of its own. This reads the
//  controller with XInput (the Windows controller API) every frame and:
//    menu open   -> D-pad / left stick move, A = select, B = back,
//                   LB / RB = change a value, menu combo opens / closes it
//    menu closed -> plays the game: buttons press keyboard keys / mouse
//                   buttons, left stick = W A S D, right stick = looking
//                   around (fed to the game like a mouse, no acceleration)
//
//  Which button presses which key: gamepad_binds.txt next to the DLL
//  (written with console-like defaults the first time). Two lists:
//  [match] while playing, [menus] in the game's own menus (main menu,
//  pause menu) where the right stick moves the mouse cursor.
//
//  Wired Xbox One / Series controllers, Xbox 360 controllers and the
//  wireless adapter work as they are. A PlayStation controller needs a
//  program that makes it look like an Xbox controller (DS4Windows, Steam).
// =====================================================================

namespace Gamepad
{
    struct Settings
    {
        bool enabled    = true;     // read the controller
        bool playGame   = true;     // menu closed: play the game with it
        int  menuCombo  = 0;        // see COMBO_NAMES
        int  lookSpeed  = 100;      // percent
        int  lookSpeedY = 80;       // up / down, percent of the left / right speed
        int  aimSpeed   = 55;       // while aiming (LT held), percent
        int  curve      = 2;        // 0 linear, 1 a little, 2 normal, 3 strong (finer aiming near the centre)
        int  deadzone   = 18;       // percent of the stick that does nothing
        bool invertY    = false;
        bool autoSprint = false;    // left stick pushed all the way = sprint
        bool rumble     = true;     // when you fire
        int  rumbleStrength = 60;
        int  cursorSpeed = 100;     // game's own menus: how fast the stick moves the cursor
    };
    Settings& Config();

    extern const std::vector<std::string> COMBO_NAMES;

    void Tick(bool inMatch);        // every frame, right after the menu read the keys (Menu::SetInputHook)
    void Shutdown();                // lets go of every key / stops rumble

    std::string Status();           // "Controller 1 connected" ...
    std::string BindStatus();       // gamepad_binds.txt
    std::string LiveInput();        // which buttons are down right now (for testing)
    void ReloadBinds();
}
