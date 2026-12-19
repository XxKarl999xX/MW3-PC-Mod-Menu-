#pragma once
#include "pch.h"

// =====================================================================
//  Real chams - the enemy models themselves are drawn in a flat colour,
//  one colour where you can see them and another behind walls.
//
//  HOW IT WORKS
//  Everything the game draws goes through one Direct3D function,
//  DrawIndexedPrimitive ("draw this piece of a model"). We hook it and,
//  for pieces that belong to an enemy, draw them ourselves in a plain
//  colour (once ignoring walls, once normally) instead of the game's draw.
//
//  HOW WE KNOW A PIECE BELONGS TO AN ENEMY
//  By its texture (skin). For every enemy in the entity list:
//      entity -> model object -> its models (bones.h)
//      model  -> its materials        (list found inside the model)
//      material -> its colour texture (same path the weapon icons use)
//  Those textures are remembered. A draw that has one of them bound is an
//  enemy piece. Allies use other models, so they keep their normal look.
//
//  Every step is checked (names must be text, a texture must be a real
//  Direct3D texture). If nothing is found the game simply draws as usual.
// =====================================================================

namespace Chams
{
    struct Settings
    {
        int  style        = 0;       // 0 = flat colour, 1 = outline only (enemy keeps its normal look), 2 = outline + see-through fill
        int  fillOpacity  = 30;      // style 2: how solid the fill is, 0..100
        int  outlineWidth = 3;       // outline thickness in pixels
        bool throughWalls = true;    // also show the hidden colour behind walls
        bool weapons      = false;   // also colour the guns the enemies carry
        int  colorVisible = 3;       // index into Esp::COLOR_NAMES (Green)
        int  colorHidden  = 0;       // Red
        int  fadeVisible  = 0;       // fade for each colour (0 = none), same list as the ESP colours
        int  fadeHidden   = 0;
    };
    Settings& Config();

    void Tick();                     // call every frame while the option is ON
    void Stop();                     // option turned off
    void OnDeviceReset();            // Direct3D device is about to reset (hooks.cpp)
    void Shutdown();                 // menu unloads
    void Reset();                    // forget all textures (leaving a match)
    std::string Status();
    void LogInfo();                  // log models / materials / counters

    // Called by the SetTexture hook (hooks.cpp): the game plugs a texture into a slot.
    void OnSetTexture(DWORD stage, IDirect3DBaseTexture9* texture);

    // Called by the DrawIndexedPrimitive hook (hooks.cpp).
    using tDraw = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT);
    HRESULT OnDraw(tDraw original, IDirect3DDevice9* dev, D3DPRIMITIVETYPE type,
                   INT baseVertex, UINT minIndex, UINT numVerts, UINT startIndex, UINT primCount);
}
