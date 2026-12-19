#pragma once
#include "pch.h"

// =====================================================================
//  Evil Mustache - every NPC gets one, stuck to the face of its model
//
//  The game has no mustache model and cannot load new 3D models, so the
//  mustache is a small 3D shape the menu builds itself. Every frame it is
//  placed on the NPC's real head bone (position AND rotation, bones.h):
//  it turns, nods and tilts with the head, wraps around the face, gets
//  smaller with distance, is seen from the side when the NPC looks away,
//  and is hidden behind walls and when the back of the head faces you.
// =====================================================================

namespace Mustache
{
    struct Settings
    {
        int  style    = 0;      // see STYLE_NAMES
        int  color    = 0;      // see COLOR_NAMES
        int  size     = 100;    // percent
        bool twirl    = true;   // the tips twitch now and then (very evil)
        bool allies   = false;  // also friendly NPCs
        bool dogs     = false;  // dogs too (they have a head bone as well)
        // fine tuning where it sits on the face (game units x10)
        int  forward  = 42;     // in front of the head bone
        int  height   = 28;     // above the head bone
        int  side     = 0;      // left / right
    };
    Settings& Config();

    extern const std::vector<std::string> STYLE_NAMES;   // Handlebar, Villain, Walrus, Fu Manchu, Pencil, Chevron
    extern const std::vector<std::string> COLOR_NAMES;   // Black, Dark Brown, Ginger, Grey, Blonde, Rainbow

    void Draw();                // every frame while the option is on
    std::string Status();       // "12 mustaches" / why not
}
