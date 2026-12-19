#pragma once
#include "pch.h"

// =====================================================================
//  Body FX - Big Head Mode, Body Proportions, Squash & Stretch, beat pulse
//
//  HOW IT WORKS (found by reversing iw5sp.exe)
//  Characters are skinned on the CPU: 0x5057C0 runs once per model and,
//  for every bone, builds the matrix that moves the model's vertices,
//  in a small helper at 0x67F490 (inverse base pose x current pose).
//  That helper is hooked: right after it, the bone's matrix is changed:
//    - bone groups (whole body, neck, head, arms, hands, legs) are scaled
//      around their own root bone - each group carries the ones below it
//      (arms carry the hands), the neck lifts the head (giraffe)
//    - squash & stretch: a hit enemy is squashed flat and wide, then
//      wobbles back like a cartoon (per enemy)
//    - beat pulse (rhythm combat): every enemy swells on the beat
//  Which bones belong to which group comes from each model's bone names;
//  the hook recognises the model by its base pose (XModel + 0x38, checked).
//  Which enemy a skeleton belongs to is learned in the game's skeleton
//  function 0x47BDE0 (dancebones.cpp hook), needed for squash only.
//  Only what you SEE changes - hit boxes stay the normal size.
// =====================================================================

namespace BigHead
{
    struct Settings
    {
        // sizes in percent, 100 = normal
        int head = 250, body = 100, neck = 100, arms = 100, hands = 100, legs = 100;
        bool wobble = false;    // heads pulse slowly bigger / smaller
        // squash & stretch
        int squash = 60;        // how strong, percent
        int bounce = 100;       // how long it wobbles, percent
    };
    Settings& Config();

    extern const std::vector<std::string> PRESET_NAMES;
    void ApplyPreset(int index);

    // Proportions: while ON every character model gets the sizes above
    void Tick(bool on);
    std::string Status();

    // Squash & stretch: while ON, Hit() squashes that enemy
    void SetSquash(bool on);
    void Hit(int entityNum, float strength);        // strength 0..1 (from the damage)

    // Rhythm combat: every character swells by `amount` (0 = none, 0.2 = 20 % bigger)
    void SetPulse(float amount);

    // The mustache follows the head: transforms a point fixed to the head the way the
    // head is moved / scaled (positions from bones.h). Returns the head's total size factor.
    float HeadTransform(const float feet[3], const float neck[3], const float head[3], float point[3]);
    float CurrentScale();                           // head size factor right now (1 = normal)
}
