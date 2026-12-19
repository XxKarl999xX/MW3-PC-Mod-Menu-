#pragma once
#include "pch.h"

// =====================================================================
//  Real bone positions from the game (found by reversing iw5sp.exe).
//
//  The game computes where every bone of a character is in the world.
//  We call the same functions the game uses:
//
//    0x5048B0  SL_GetString(name)                  "j_head" -> name id
//    0x421B20  GetClientDObj(entity, 0)            -> character model
//    0x475440  DObjGetBoneIndex(model, id, &index) -> bone number in that model
//    0x4D8C40  GetBoneWorldMatrix(0, entity, index, out[12])
//              out[0..2] = bone position, out[3..11] = bone rotation
//
//  Before using them, the first bytes of each function are compared with
//  the known game version - if they differ, real bones stay off and the
//  ESP / aimbot fall back to the approximate body points.
// =====================================================================

namespace Bones
{
    enum Id
    {
        Head, Neck, SpineUpper, SpineLower, Root,
        ShoulderL, ElbowL, WristL, ShoulderR, ElbowR, WristR,
        HipL, KneeL, AnkleL, HipR, KneeR, AnkleR,
        Count
    };

    bool Init();             // check the game functions + register bone names (automatic)
    bool Available();        // real bones can be used

    // World position of a bone. `feet` is the entity's feet position (used
    // once to confirm which part of the output is the position).
    bool Get(int entityNum, Id bone, const float feet[3], float out[3]);

    // Position AND rotation of a bone: rot = the 9 numbers of its 3x3 rotation
    // (which way the bone points; which row is "forward" depends on the model,
    // see mustache.cpp). False if not available.
    bool GetFrame(int entityNum, Id bone, const float feet[3], float pos[3], float rot[9]);

    // Name of the 3D model an entity is drawn with ("weapon_claymore" ...).
    // The entity's model object holds a list of models (count at +0x9, list
    // at +0x98 - read from the game's bone lookup at 0x475440) and every
    // model starts with a pointer to its name. False if it has no model.
    bool ModelName(int entityNum, char* out, size_t outSize);

    // All models of an entity (body, head, gear ...): addresses and names.
    // Returns how many were written (0 = none).
    int Models(int entityNum, uintptr_t* models, char names[][64], int max);

    const char* Name(Id bone);
    std::string Status();
}
