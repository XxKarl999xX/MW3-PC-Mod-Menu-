#pragma once
#include "pch.h"

// =====================================================================
//  Bot control - move, freeze and weaken enemy bots.
//
//  A bot's position is stored in its entity (the same place the ESP reads)
//  and in the AI data the entity points to. Writing only one of them gets
//  overwritten by the game, so the first time a bot is touched we look for
//  every copy of its position reachable from the entity and write them all.
//
//  EXPERIMENTAL: this changes game state the game does not expect to
//  change. Bots can end up inside walls or behave oddly.
// =====================================================================

namespace BotCtl
{
    struct Settings
    {
        bool forge         = true;   // forge key active
        bool teleport      = true;   // teleport key active
        int  forgeKey      = 0;      // key list index, see KEY_NAMES
        int  teleportKey   = 1;
        int  teleportMode  = 0;      // 0 = the bot you look at, 1 = all enemies
        int  forgeDistance = 0;      // meters in front of you, 0 = keep the distance it had
        bool freeze        = false;  // enemies stay where they are
        bool lowHealth     = false;  // enemies are kept at 1 HP
    };
    Settings& Config();

    extern const std::vector<std::string> KEY_NAMES;

    void Tick();                     // call every frame while Bot Control is ON
    void Stop();                     // let go of everything
    void Hold(int entNum, const float pos[3]);   // put a bot at this position (all copies of its position)
    std::string Status();
}
