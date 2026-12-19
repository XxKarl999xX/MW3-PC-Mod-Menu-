#pragma once
#include "pch.h"

// =====================================================================
//  ESP - boxes, skeleton, health, snaplines, radar and more for
//  bots / dogs / allies. Also provides the target list + screen math
//  that the aimbot uses.
//
//  Addresses are found with code signatures (byte patterns in the game's
//  code), with known addresses as a fallback. Struct layouts and patterns
//  are based on cragson's mw3-surviv0r (BSD-3):
//  https://github.com/cragson/mw3-surviv0r
// =====================================================================

namespace Esp
{
    // Colour choices used by the colour options (index into this list)
    constexpr int NUM_COLORS = 9;
    extern const char* const COLOR_NAMES[NUM_COLORS];   // "Red", "Orange", ...
    D3DCOLOR PaletteColor(int index);
    D3DCOLOR FadedColor(int index, int fade);            // palette colour with a fade (0 = none), as used by all ESP colours

    // All ESP settings. The menu links its options straight to these
    // variables (see the ESP submenu in features.cpp).
    struct Settings
    {
        // Players
        bool boxes            = true;
        int  boxStyle         = 0;       // 0 = 2D, 1 = corners, 2 = 3D
        int  itemBoxStyle     = 0;       // same, for guns / explosives on the ground
        bool skeleton         = false;   // real bones when available, otherwise approximate
        bool chams            = false;   // filled body shape that follows the bones (see through walls)
        int  chamsAlpha       = 150;     // 40 = see-through .. 255 = solid
        bool showType         = true;    // bot type ("Dog", "Juggernaut", ...) above the box
        bool healthBar        = true;
        bool healthText       = false;   // "35/50" above the box
        bool distance         = true;
        bool highlightClosest = true;    // closest enemy in its own colour, thicker box
        bool allies           = false;   // draw friendly AI too
        int  boxHeightMode    = 0;       // 0 = auto (crouch aware), 1 = always standing size
        int  boxScale         = 100;     // % size of the box
        int  maxDistance      = 0;       // meters, 0 = no limit

        // Snaplines
        bool snaplines        = false;
        int  snapFrom         = 0;       // 0 = top, 1 = crosshair, 2 = bottom

        // Extras
        bool offscreenArrows  = false;   // arrows around the crosshair to enemies you can't see
        bool radar            = false;   // 2D radar in the top-right corner
        int  radarRange       = 50;      // meters
        bool crosshair        = false;
        bool enemyCounter     = true;    // "ENEMIES: 7" at the top
        bool tracers          = false;   // a line along each of your bullets
        int  tracerMs         = 800;     // how long a tracer stays, milliseconds
        int  colorTracer      = 2;       // Yellow
        int  tracerStyle      = 0;       // 0 line, 1 beam, 2 dashed, 3 dotted, 4 impact only
        bool impactBoxes      = false;   // a small box that stays where each of your bullets hit
        int  impactMs         = 4000;    // how long a box stays, milliseconds
        int  impactSize       = 6;       // box size in game units (inches)
        int  colorImpact      = 4;       // COLOR_NAMES index
        int  fadeImpact       = 0;
        bool weapons          = false;   // guns lying on the ground
        bool weaponNames      = true;    // gun name under its box
        bool weaponIcons      = true;    // small gun symbol above its box
        bool explosives       = true;    // claymores, gas canisters, mines, grenades
        bool aimObjects       = false;   // set by the aimbot: also list enemy claymores / gas canisters as targets
        bool vehicles         = true;    // enemy helicopters / vehicles (ESP + aimbot)

        // Colours (index into COLOR_NAMES)
        int  colorEnemy       = 0;       // Red
        int  colorAlly        = 3;       // Green
        int  colorClosest     = 1;       // Orange
        int  colorSkeleton    = 8;       // White
        int  colorWeapon      = 2;       // Yellow
        int  colorChams       = 6;       // Purple
        int  colorCrosshair   = 3;       // Green
        int  colorExplosive   = 1;       // Orange
        // Fade per colour: 0 = off, 1..9 = glide to that colour and back, 10 = rainbow
        int  fadeEnemy = 0, fadeAlly = 0, fadeClosest = 0, fadeSkeleton = 0, fadeWeapon = 0, fadeChams = 0,
             fadeCrosshair = 0, fadeExplosive = 0, fadeTracer = 0, fadeSnap = 0;
        int  fadeSpeed        = 10;      // 10 = one full cycle per second
        int  colorSnap        = 0;       // 0 = same as the box, otherwise COLOR_NAMES[colorSnap - 1]

        // Setup
        int  screenMode       = 0;       // 0 = drawing area, 1 = game view, 2 = back buffer
        int  boneSource       = 0;       // 0 = real bones from the game, 1 = approximate
        int  cameraDelay      = 0;       // draw with the camera from N frames ago (0 = newest)
        int  cameraSource     = 0;       // camera position: 0 = player (smooth), 1 = player (raw), 2 = game camera (old)
    };
    Settings& Config();

    // ---- Game data (used by ESP and aimbot) ----
    struct Vec3 { float x, y, z; };

    struct Target
    {
        int   entNum;          // entity number (index in the entity list)
        Vec3  feet;
        float height;          // body height in game units (crouch aware)
        int   hp, maxHp;
        bool  ally, downed;
        float meters;          // distance from the camera
        char  className[48];   // the game's class name, e.g. "actor_enemy_dog"
        char  type[24];        // readable type, e.g. "Dog"
        bool  vehicle = false; // helicopter / other vehicle: no skeleton, aim at its centre
        bool  object  = false; // enemy claymore / gas canister: only there for the aimbot, the ESP shows it as an explosive
    };

    // Body points: real bone positions from the game (bones.h) when
    // available, otherwise approximated from the feet and body height.
    enum class Bone { Head, Neck, Chest, Stomach, Pelvis };
    Vec3 BonePos(const Target& t, Bone bone);

    uintptr_t     EntityAddress(int entNum); // address of an entity in the game, 0 if not available
    const float*  LiveForward();            // address of the camera's forward direction in the game, or null
    const float*  LiveFeet(int entNum);     // address of an entity's position in the game (always current), or null
    bool          Update();                 // read the game once per frame (called automatically)
    int           TargetCount();
    const Target& GetTarget(int i);
    bool          WorldToScreen(const Vec3& p, float& sx, float& sy);
    Vec3          CameraPos();
    bool          CameraAngles(float& pitch, float& yaw);   // degrees, pitch > 0 = looking down
    void          ScreenCenter(float& x, float& y);

    // ---- ESP ----
    void Init();                 // find addresses (called automatically)
    bool Ready();                // addresses found
    bool InMatch();              // fully loaded into a match (not loading / main menu)
    void Draw();                 // draw ESP - call every frame (toggle whileOn)
    void LogHelicopters();       // write every helicopter / vehicle entity with its raw data to the log
    void LogNearby();            // write EVERY entity within 20 m to the log, whatever its type
    void LogEntities();          // write nearby entities to the log (debugging)
    void LogBones();             // write the nearest bot's bone positions to the log

    std::string StatusText();
    std::string CountText();
}
