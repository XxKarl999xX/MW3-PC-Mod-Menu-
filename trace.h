#pragma once
#include "pch.h"

// =====================================================================
//  Line-of-sight check using the game's own trace (found by reversing
//  iw5sp.exe).
//
//    0x406910  G_LocationalTrace(trace, start, end, ignoreEntity, mask, priorityMap)
//
//  The game itself calls it like this to check whether an AI can see a
//  head: mask 0x802003 (walls / solid things, NOT bodies) and the table
//  at 0x92B2D8, then treats "fraction == 1.0" (first float of the result)
//  as "nothing in the way". We do exactly the same.
// =====================================================================

namespace Trace
{
    bool Init();                                         // verify the function (automatic)
    bool Available();

    // true  = nothing solid between the two points
    // false = blocked, or the check isn't available
    bool Visible(const float from[3], const float to[3]);

    // How far a line gets before it hits something solid: 1.0 = all the way,
    // 0.5 = half way. -1 if the check isn't available.
    float Fraction(const float from[3], const float to[3]);

    // How much solid wall lies between two points, in game units (1 unit = 1 inch).
    // Measured by tracing from both ends: where the line enters the wall from
    // your side and where it enters from the far side.
    //   0 = nothing in the way, -1 = not available
    float WallThickness(const float from[3], const float to[3]);

    // ---- Real autowall: the game's own bullet penetration ----
    // Replays what the game does when YOU fire (0x5B5A10): trace, look up how
    // deep your current weapon gets through that surface, step through the
    // wall, measure it from the far side, take that off the bullet's power,
    // repeat. Uses the game's functions:
    //   0x5B5210 BulletTrace      0x43BDE0 surface penetration depth
    //   0x41BC80 advance trace    0x5B63A0 Bullet_Fire (hooked: tells us your weapon)
    //   1 = a bullet reaches that entity, 0 = it does not,
    //  -1 = not available yet (fire one shot so the menu learns your weapon)
    int  CanPenetrate(const float from[3], const float to[3], int entityNum);
    bool PenetrationReady();                             // weapon known + functions verified
    std::string PenetrationStatus();

    std::string Status();

    // Would a bullet fired from `from` at `to` hit entity `entityNum`?
    // Uses the same trace + mask as your real bullets, so bodies, glass and
    // other bots in the way count.
    //   1 = hits that entity   0 = something else is hit first
    //   2 = nothing hit at all (the point is not inside a hitbox)   -1 = not available
    int WouldHit(const float from[3], const float to[3], int entityNum);

    // ---- Silent aim: bend YOUR bullets toward a point ----
    // Your weapon fire (0x4351B0) traces its bullet through 0x41B9B0. A hook
    // on that rewrites the bullet's end point, so it flies at the target
    // while your view stays where it is. Bots' bullets are not touched.
    bool InstallBulletHook();                            // once; false if not possible
    // liveFeet: address of the target's position in the game + where the feet
    // were when `target` was measured. The hook reads the position again at
    // the moment the bullet is fired and moves the aim point along with it,
    // so shots at running enemies are not a frame or two behind.
    void SetBulletTarget(const float target[3], const float eye[3], const float* liveFeet = nullptr, const float* feetThen = nullptr);

    // Optional: the target's entity number and other body points of the same
    // enemy. With these the hook checks AT THE MOMENT OF THE SHOT whether the
    // bullet lands, and if the first point is blocked it takes the next one.
    void SetBulletBackups(int entityNum, const float points[][3], int count);

    // Shots the hook handled / how many of them its check said would land
    void ShotStats(int& shots, int& onTarget);
    void ClearBulletTarget();
    int  BulletsRedirected();
    void LogBulletDiagnostics();

    // ---- Bullet tracers: where your last bullets went ----
    struct Tracer { float from[3], to[3]; DWORD tick; };
    // Call every frame while tracers are on (needs the bullet hook; eye = camera position)
    void SetTracers(bool on, const float eye[3] = nullptr);
    // Copies the tracers younger than maxAgeMs; returns how many
    int  GetTracers(Tracer* out, int max, DWORD maxAgeMs);

    // ---- No spread: your bullets fly exactly where the crosshair points ----
    // Call every frame while the option is on. `eye` = your camera position,
    // `liveForward` = address of the camera's forward direction in the game
    // (read again at the moment of the shot). Silent aim wins when it has a target.
    void SetNoSpread(bool on, const float eye[3] = nullptr, const float* liveForward = nullptr);
    int  ShotsStraightened();                         // what the hook saw while you fired

    // The "player fires a bullet" hook (installed with the autowall engine).
    bool EnsureWeaponHook();                         // install it if needed; false = not available
    void SetShotCallback(void (*callback)());        // called on every shot you fire (null = none); must be quick
    // Shots of OTHER shooters (bots): return true to cancel that shot. Null = none. Must be quick.
    void SetFireFilter(bool (*filter)(uintptr_t attackerEntity));
    // Damage of YOUR bullets: asked at the moment of every shot you fire (1 = normal, 2 = double ...).
    // The game's bullet power ("damageMultiplier", set to 1.0 at 0x5B64BD) starts at this value instead.
    // Null = normal. Returns false if this game version does not allow it.
    bool SetShotDamage(float (*provider)());

    // Explosive bullets for YOUR shots (the game's own feature, see trace.cpp).
    // damageMult: explosion damage = weapon damage x this; radiusMult: 1 = the game's normal radius.
    // effect: 0 = normal bullet hit, 1 = small explosion, 2 = grenade explosion, 3 = rocket explosion (picture + sound)
    void SetExplosiveBullets(bool on, float damageMult = 1.f, float radiusMult = 1.f, int effect = 0);
    std::string ExplosiveStatus();
}
