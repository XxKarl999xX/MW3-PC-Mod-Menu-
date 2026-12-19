#pragma once
#include <cstdint>

// =====================================================================
//  Game offsets - all are  iw5sp.exe + offset  (static / green in
//  Cheat Engine) and 4-byte ints unless noted.
//  Source: offsets/mw3 pc offsets.txt
//
//  Use in code:  Mem::Game(Offsets::Money)
// =====================================================================

namespace Offsets
{
    constexpr uintptr_t PrimaryClip     = 0xF82118;
    constexpr uintptr_t PrimaryAmmo     = 0xF820A0;   // inventory / reserve
    constexpr uintptr_t SecondaryClip   = 0xF8213C;
    constexpr uintptr_t SecondaryAmmo   = 0xF820B8;   // inventory / reserve
    constexpr uintptr_t Grenades        = 0xF82124;   // 4 = normal max
    constexpr uintptr_t ShieldHealth    = 0x172E5C0;
    constexpr uintptr_t Health          = 0xD97C28;   // max 100 - NEVER write more
    constexpr uintptr_t Money           = 0x1668880;

    // View angles (2 floats: pitch, yaw) - from mw3-surviv0r, listed there as
    // the absolute address 0xB36408 = iw5sp.exe (0x400000) + 0x736408.
    // Right next to the "connection state" our signature finds at +0x736218.
    constexpr uintptr_t ViewAngles      = 0x736408;
}
