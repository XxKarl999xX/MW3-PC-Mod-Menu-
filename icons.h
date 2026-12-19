#pragma once
#include "pch.h"

// =====================================================================
//  Weapon icons - the game's own HUD icon textures.
//
//  Reversed from iw5sp.exe:
//    0x4FF000  DB_FindXAssetHeader(type, name, createDefault)
//    0x92A688  asset type names (5 = material, 29 = weapon)
//  The weapon's own definition points at its icon materials; a material
//  points to its images, an image holds the Direct3D texture.
//
//  Every step is checked (function bytes, material name, the texture must
//  be a real Direct3D texture), and anything that fails simply means "no
//  icon" - the ESP then draws the simple gun symbol instead.
// =====================================================================

namespace Icons
{
    // className: e.g. "weapon_iw5_fad_mp". Returns the texture (for
    // Menu::DrawTexture) and its size, or null if there is no icon.
    void* WeaponIcon(const char* className, int& width, int& height);

    void Reset();                 // forget everything (call when leaving a match)
    std::string Status();
}
