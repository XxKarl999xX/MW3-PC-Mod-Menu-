#pragma once
#include "pch.h"

// =====================================================================
//  DanceBones - moves the arms, legs, spine and head of dancers:
//  the Dance Party models (mapeditor.h) and, if you want, the REAL enemies.
//
//  HOW IT WORKS
//  Every frame the game works out the pose of each model: one rotation +
//  position per bone ("skeleton"), in DObjCalcSkel (0x47BDE0). A hook
//  lets that run normally and, for our dancers only, then turns chosen
//  joints (shoulders, elbows, hips, knees, spine, neck) - each joint
//  takes all bones below it along (an arm takes the hand and fingers).
//  The turns are relative to the dancer's own facing (its tag_origin
//  bone), so "arm forward" is forward for the dancer.
//  Real enemies: their own animation still plays, the dance is added on
//  top; they can be held in place (bot control) and their shots are
//  cancelled in the game's bullet function (trace.cpp hook).
// =====================================================================

namespace DanceBones
{
    extern const std::vector<std::string> MOVE_NAMES;    // "None", "Disco Point", ...
    int NumMoves();                                       // moves 1..NumMoves() (0 = none)

    struct Settings
    {
        int  bpm        = 120;      // tempo of the arm / leg moves
        int  intensity  = 100;      // percent, how big the moves are
        bool sync       = false;    // everyone in step (same timing)
        bool mirror     = true;     // some dancers do the move mirrored (left / right swapped)
        // real enemies
        bool enemies    = false;    // the real enemies dance too
        int  enemyMove  = 0;        // 0 random per enemy, 1.. = move
        bool enemyHold  = true;     // keep them where they are
        bool noShooting = true;     // their bullets are cancelled
    };
    Settings& Config();

    struct Slot { int ent; int move; float phase, speed; };
    void SetDancers(const Slot* slots, int count);        // the Dance Party models, every frame
    void SetStrength(float amp);                          // music: 1 = normal
    void Tick(bool inMatch);                              // every frame: real enemies, publishing the list
    bool Install();                                       // the hook (once)
    // Called right after the game worked out a skeleton (obj = DObj), on the game's thread. bighead.cpp
    // uses it to learn which skeleton buffer belongs to which NPC. Null = none. Must be quick.
    void SetSkelCallback(void (*cb)(uintptr_t obj));
    std::string Status();
    std::string EnemyStatus();
    void LogFirstDancer();                                // bone list of the first dancer -> log
}
