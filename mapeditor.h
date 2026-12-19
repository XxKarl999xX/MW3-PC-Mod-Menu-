#pragma once
#include "pch.h"

// =====================================================================
//  Map Editor - build your own things into a Survival map ("forge mode")
//
//  Place any model the map has loaded (crates, barriers, cars, walls,
//  sandbags ...) where you look, give it collision (you can stand on it,
//  bullets stop at it), move / rotate / delete it, and save the layout per
//  map. With "Load On Map Start" your layout is rebuilt every time.
//
//  HOW IT WORKS (all game functions found in iw5sp.exe, see mapeditor.cpp)
//    The objects are real game entities: the same "script_model" the
//    game's own scripts spawn. The menu does what the script command
//    spawn("script_model", origin) + setModel(name) does, natively:
//      G_Spawn 0x559B70 -> classname -> G_CallSpawnEntity 0x442FE0
//      -> G_SetModel 0x47EE60 -> G_DObjUpdate 0x416380 -> SV_LinkEntity 0x46E650
//    Collision: an invisible box of any size (entity box + CONTENTS_SOLID),
//    or a copy of one of the map's own solid pieces (brush model, like the
//    script command cloneBrushModelToScriptModel does).
//    Spawning must happen on the game's own thread, so a small hook on the
//    game's per-entity frame function (0x5C4750) runs the queued changes
//    once per server frame.
//
//  Only models the map has already loaded can be used (others would need
//  loading from disk, which the game only allows while a map starts).
// =====================================================================

namespace MapEditor
{
    struct Settings
    {
        bool enabled     = false;   // editor on: hotkeys + boxes on screen
        int  model       = 1;       // number in the (filtered) model list
        int  collision   = 1;       // 0 none, 1 box, 2 the model's own (game default), 3 copy a map piece
        int  sizeX = 48, sizeY = 48, sizeZ = 48;   // collision box in game units (1 unit = 1 inch)
        int  piece       = 1;       // which map piece to copy (collision 3)
        int  placeMode   = 0;       // 0 on the surface you look at, 1 at a fixed distance
        int  distance    = 200;     // units, for placeMode 1 and while carrying
        int  grid        = 0;       // snap positions: 0 off, 1 = 4, 2 = 8, 3 = 16, 4 = 32, 5 = 64 units
        int  rotateStep  = 15;      // degrees per rotate key press
        bool showBoxes   = true;    // draw the collision boxes
        bool autoLoad    = true;    // load the saved layout when a map starts
    };
    Settings&    Config();
    std::string* Filter();          // text filter for the model list ("crate", "barrier" ...)

    void Tick(bool inMatch);        // every frame (hotkeys, drawing, carrying)
    void Shutdown();

    // buttons
    void Place();                   // the chosen model where you look
    void GrabOrRelease();           // pick up the object you look at / put it down
    void DeleteSelected();
    void Undo();                    // remove the last placed object
    void DeleteAll();
    void Rotate(int axis, int dir); // axis 0 yaw, 1 pitch, 2 roll
    void Raise(int dir);            // selected object up / down by the grid (or 8 units)
    void CopySizeFromModel();       // box size = the model's own bounds (after it was placed once)
    void Save();
    void Load();
    void ReloadModels();

    // ---- Dance Party ----
    // Character models of the map (soldiers, juggernauts, dogs ...) that dance instead of
    // fighting. They are models, not soldiers with AI, so they never attack you.
    struct DanceSettings
    {
        int  body       = 0;        // number in the body list (0 = random)
        bool attachHead = true;     // put a head on "body_..." models
        int  head       = 0;        // number in the head list (0 = random)
        int  move       = 0;        // DANCE_NAMES index (0 = random per dancer)
        int  limbMove   = 0;        // arms / legs: 0 random, 1 none, 2.. = DanceBones::MOVE_NAMES[1..]
        int  speed      = 100;      // percent
        bool musicSync  = true;     // jump / sway harder with the bass of your own music
        int  crew       = 8;        // dancers per "Spawn Dance Crew"
        int  formation  = 0;        // 0 circle, 1 line, 2 grid
        bool floor      = true;     // flashing disco floor under the dancers
    };
    DanceSettings& Dance();
    extern const std::vector<std::string> DANCE_NAMES;    // "Random", "Spin", "Bounce" ...
    std::string* BodyFilter();      // which models count as bodies ("body")
    std::string* HeadFilter();      // which models count as heads ("head")
    void SpawnDancer();             // one, where you look
    void SpawnCrew();               // a group around where you look
    void SetAllDances(int move);    // 0 = random
    void RemoveDancers();
    std::string BodyName();
    std::string HeadName();
    std::string DancerCount();

    // status lines
    std::string ModelName();
    std::string ModelCount();
    std::string PieceText();
    std::string SelectedText();
    std::string Status();
    std::string MapName();
}
