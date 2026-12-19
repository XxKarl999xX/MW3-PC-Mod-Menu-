// =====================================================================
//  Line-of-sight check - see trace.h
// =====================================================================

#include "pch.h"
#include "trace.h"
#include "memory.h"
#include "log.h"
#include "minhook/include/MinHook.h"
#include <cmath>
#include <intrin.h>

namespace Trace
{
    constexpr uintptr_t REL_LOCATIONAL_TRACE = 0x406910 - 0x400000;
    constexpr uintptr_t REL_PRIORITY_MAP     = 0x92B2D8 - 0x400000;   // table the game passes along
    constexpr int       SIGHT_MASK           = 0x802003;              // same mask the game uses for sight
    constexpr int       PLAYER_ENTITY        = 0;                      // ignore ourselves

    static const uint8_t CHECK[12] = { 0x8B,0x44,0x24,0x10,0x83,0xEC,0x0C,0x50,0x8D,0x4C,0x24,0x04 };

    using tLocationalTrace = void (__cdecl*)(void* results, const float* start, const float* end,
                                             int passEntityNum, int contentMask, const void* priorityMap);
    static tLocationalTrace fTrace;

    static bool g_tried = false, g_ok = false;
    static int  g_faults = 0;
    static std::string g_status = "not started";

    std::string Status()   { return g_status; }
    bool Available()       { return g_ok; }

    bool Init()
    {
        if (g_tried) return g_ok;
        g_tried = true;
        uint8_t now[12];
        for (int i = 0; i < 12; ++i) now[i] = Mem::Read<uint8_t>(Mem::Game(REL_LOCATIONAL_TRACE) + i, 0);
        if (memcmp(now, CHECK, 12) != 0)
        {
            Log::Write("[TRACE] trace function does not match - different game version? Visibility check OFF.");
            g_status = "game version mismatch";
            return false;
        }
        fTrace = (tLocationalTrace)Mem::Game(REL_LOCATIONAL_TRACE);
        g_status = "ready";
        g_ok = true;
        Log::Write("[TRACE] game trace verified - visibility check ready");
        return true;
    }

    // Returns the trace fraction (1.0 = reached the end), or -1 on error
    static float SafeTrace(const float* from, const float* to)
    {
        alignas(16) uint8_t results[256];              // trace result, bigger than needed
        memset(results, 0, sizeof(results));
        __try
        {
            fTrace(results, from, to, PLAYER_ENTITY, SIGHT_MASK, (const void*)Mem::Game(REL_PRIORITY_MAP));
            float f; memcpy(&f, results, 4);
            return f;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1.f; }
    }

    // =================================================================
    //  Silent aim - bullet redirect
    //
    //  Every trace in the game (bullets, sight checks, physics...) ends up in
    //  one core function:
    //
    //    0x44BAA0  TraceCore(results, start, end, bounds, mask, context)
    //
    //  The hook bends traces that look like YOUR bullet: bullet mask, starts
    //  at your eyes, while the fire button is down. It also notes which kinds
    //  of traces happen while you fire (Log Aim Info writes them out).
    // =================================================================
    constexpr uintptr_t REL_TRACE_CORE = 0x44BAA0 - 0x400000;
    constexpr int       BULLET_MASK    = 0x280E091;
    constexpr int       PLAYER_BULLET_MASK = 0x280E831;
    static const uint8_t CORE_CHECK[12] = { 0x56,0x8B,0x74,0x24,0x08,0x6A,0x2C,0x6A,0x00,0x56,0xE8,0x31 };

    using tTraceCore = void (__cdecl*)(void* results, const float* start, float* end, const void* bounds, int mask, void** context);
    static tTraceCore oTraceCore = nullptr;
    static bool  g_hookTried = false, g_hooked = false;
    static volatile long g_tgtValid = 0;
    static float g_tgt[3], g_eye[3];
    static DWORD g_tgtTick = 0;
    static volatile long g_redirected = 0;
    static const float* volatile g_liveFeet = nullptr;   // target's position inside the game (current)
    static float g_feetThen[3];                          // ...and what it was when g_tgt was measured
    static volatile long g_ledShots = 0;
    static volatile long g_tgtEnt = -1;                  // target's entity number (-1 = unknown)
    static float g_alt[6][3];                            // other body points of the same enemy
    static volatile long g_altCount = 0;
    static volatile long g_shots = 0, g_shotsOnTarget = 0;
    static int ProbeHit(const float* from, const float* to, int entityNum);
    static thread_local int t_ownProbe = 0;              // >0 while THIS thread runs one of our probe traces
    static volatile DWORD g_ownThread = 0;       // thread currently running one of OUR probe traces

    struct Seen { uintptr_t ret, cb; int mask; float dist; int count; };
    constexpr int MAX_SEEN = 40;
    static Seen g_seen[MAX_SEEN];
    static volatile int g_seenCount = 0;

    // ---- tracers ----
    constexpr int MAX_TRACERS = 48;
    static Tracer g_tracers[MAX_TRACERS];
    static volatile long g_tracerNext = 0, g_tracersOn = 0;
    static float g_trEye[3];
    static DWORD g_trTick = 0;

    void SetTracers(bool on, const float eye[3])
    {
        if (!on || !eye) { g_tracersOn = 0; return; }
        for (int i = 0; i < 3; ++i) g_trEye[i] = eye[i];
        g_trTick = GetTickCount();
        g_tracersOn = 1;
    }

    int GetTracers(Tracer* out, int max, DWORD maxAgeMs)
    {
        DWORD now = GetTickCount();
        int n = 0;
        for (int i = 0; i < MAX_TRACERS && n < max; ++i)
            if (g_tracers[i].tick && now - g_tracers[i].tick < maxAgeMs) out[n++] = g_tracers[i];
        return n;
    }

    static volatile long g_noSpread = 0, g_straightened = 0;
    static float g_nsEye[3];
    static const float* volatile g_nsFwd = nullptr;
    static DWORD g_nsTick = 0;

    void SetNoSpread(bool on, const float eye[3], const float* liveForward)
    {
        if (!on || !eye || !liveForward) { g_noSpread = 0; return; }
        for (int i = 0; i < 3; ++i) g_nsEye[i] = eye[i];
        g_nsFwd = liveForward;
        g_nsTick = GetTickCount();
        g_noSpread = 1;
    }
    int ShotsStraightened() { return (int)g_straightened; }

    static void __cdecl hkTraceCore(void* results, const float* start, float* end, const void* bounds, int mask, void** context)
    {
        // ---- No spread: point your bullet exactly along the view direction ----
        // (skipped while silent aim has a target - that bends the bullet itself)
        if (g_noSpread && mask == PLAYER_BULLET_MASK && start && end && t_ownProbe == 0 && GetTickCount() - g_nsTick < 300)
        {
            bool silentBusy = g_tgtValid && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) && GetTickCount() - g_tgtTick < 200;
            const float* f = g_nsFwd;
            float ex = start[0] - g_nsEye[0], ey = start[1] - g_nsEye[1], ez = start[2] - g_nsEye[2];
            if (!silentBusy && f && ex * ex + ey * ey + ez * ez < 20.f * 20.f)
            {
                float fx = f[0], fy = f[1], fz = f[2];
                float fl = sqrtf(fx * fx + fy * fy + fz * fz);
                float lx = end[0] - start[0], ly = end[1] - start[1], lz = end[2] - start[2];
                float len = sqrtf(lx * lx + ly * ly + lz * lz);
                // only if the bullet already goes roughly forward (a real shot, spread is a few degrees)
                if (fl > 0.9f && fl < 1.1f && len > 1.f && (lx * fx + ly * fy + lz * fz) / (len * fl) > 0.9f)
                {
                    float k = len / fl;                                 // keep the bullet's range
                    end[0] = start[0] + fx * k; end[1] = start[1] + fy * k; end[2] = start[2] + fz * k;
                    ++g_straightened;
                }
            }
        }

        if (g_tgtValid && start && end && (GetAsyncKeyState(VK_LBUTTON) & 0x8000) && GetTickCount() - g_tgtTick < 200 &&
            t_ownProbe == 0)
        {
            float ex = start[0] - g_eye[0], ey = start[1] - g_eye[1], ez = start[2] - g_eye[2];
            float d2 = ex * ex + ey * ey + ez * ez;
            if (d2 < 100.f * 100.f && mask != SIGHT_MASK)
            {
                // diagnostics: one entry per (caller, context, mask)
                uintptr_t ret = (uintptr_t)_ReturnAddress();
                uintptr_t cb  = context ? (uintptr_t)*context : 0;
                int i = 0;
                for (; i < g_seenCount; ++i)
                    if (g_seen[i].ret == ret && g_seen[i].cb == cb && g_seen[i].mask == mask) break;
                if (i == g_seenCount && g_seenCount < MAX_SEEN)
                {
                    g_seen[i].ret = ret; g_seen[i].cb = cb; g_seen[i].mask = mask; g_seen[i].dist = sqrtf(d2); g_seen[i].count = 0;
                    ++g_seenCount;
                }
                if (i < g_seenCount) ++g_seen[i].count;

                // 0x280E831 = your bullets (seen live: starts 1 unit from your eyes,
                // once per shot). 0x280E091 = the bots' bullet mask, kept in case
                // some weapon of yours uses it.
                if ((mask == PLAYER_BULLET_MASK || mask == BULLET_MASK) && d2 < 20.f * 20.f)
                {
                    // Where is the target NOW? The aim point was measured on a drawn
                    // frame; the bullet is fired a little later by the game. Move
                    // the aim point by however far the target has moved since.
                    float tx = g_tgt[0], ty = g_tgt[1], tz = g_tgt[2];
                    const float* live = g_liveFeet;
                    if (live)
                    {
                        float mx = live[0] - g_feetThen[0], my = live[1] - g_feetThen[1], mz = live[2] - g_feetThen[2];
                        if (mx == mx && fabsf(mx) < 80.f && fabsf(my) < 80.f && fabsf(mz) < 80.f)
                        {
                            tx += mx; ty += my; tz += mz;
                            if (mx != 0.f || my != 0.f || mz != 0.f) ++g_ledShots;
                        }
                    }
                    // Check right now whether this bullet lands; if not, try the
                    // other body points of the same enemy.
                    int ent = (int)g_tgtEnt;
                    if (ent >= 0)
                    {
                        float c[3] = { tx, ty, tz };
                        bool lands = ProbeHit(start, c, ent) == 1;
                        int n = (int)g_altCount;
                        for (int a = 0; a < n && !lands; ++a)
                        {
                            float q[3] = { g_alt[a][0] + (tx - g_tgt[0]), g_alt[a][1] + (ty - g_tgt[1]), g_alt[a][2] + (tz - g_tgt[2]) };
                            if (ProbeHit(start, q, ent) == 1) { lands = true; tx = q[0]; ty = q[1]; tz = q[2]; }
                        }
                        ++g_shots;
                        if (lands) ++g_shotsOnTarget;
                    }
                    float dx = tx - start[0], dy = ty - start[1], dz = tz - start[2];
                    float toTarget = sqrtf(dx * dx + dy * dy + dz * dz);
                    float lx = end[0] - start[0], ly = end[1] - start[1], lz = end[2] - start[2];
                    float len = sqrtf(lx * lx + ly * ly + lz * lz);
                    if (toTarget > 1.f && len > 1.f)
                    {
                        float k = len / toTarget;                       // keep the bullet's range
                        end[0] = start[0] + dx * k; end[1] = start[1] + dy * k; end[2] = start[2] + dz * k;
                        ++g_redirected;
                    }
                }
            }
        }
        // remember this bullet for the tracer line (first leg only: starts at your eyes)
        bool record = false;
        if (g_tracersOn && mask == PLAYER_BULLET_MASK && start && end && t_ownProbe == 0 && GetTickCount() - g_trTick < 300)
        {
            float ex = start[0] - g_trEye[0], ey = start[1] - g_trEye[1], ez = start[2] - g_trEye[2];
            record = ex * ex + ey * ey + ez * ez < 20.f * 20.f;
        }
        oTraceCore(results, start, end, bounds, mask, context);
        if (record && results)
        {
            float frac = *(const float*)results;                 // how far the bullet got
            if (frac < 0.f) frac = 0.f; if (frac > 1.f) frac = 1.f;
            Tracer& t = g_tracers[(unsigned long)(g_tracerNext++) % MAX_TRACERS];
            for (int i = 0; i < 3; ++i) { t.from[i] = start[i]; t.to[i] = start[i] + (end[i] - start[i]) * frac; }
            t.tick = GetTickCount();
        }
    }

    bool InstallBulletHook()
    {
        if (g_hookTried) return g_hooked;
        g_hookTried = true;
        uint8_t now[12];
        for (int i = 0; i < 12; ++i) now[i] = Mem::Read<uint8_t>(Mem::Game(REL_TRACE_CORE) + i, 0);
        if (memcmp(now, CORE_CHECK, 12) != 0)
        {
            Log::Write("[TRACE] core trace function does not match - different game version? Silent aim OFF.");
            return false;
        }
        void* target = (void*)Mem::Game(REL_TRACE_CORE);
        MH_STATUS s = MH_CreateHook(target, (void*)&hkTraceCore, (void**)&oTraceCore);
        if (s == MH_OK) s = MH_EnableHook(target);
        g_hooked = (s == MH_OK) && oTraceCore;
        Log::Write("[TRACE] bullet hook for silent aim: %s", g_hooked ? "installed" : MH_StatusToString(s));
        return g_hooked;
    }

    void SetBulletTarget(const float target[3], const float eye[3], const float* liveFeet, const float* feetThen)
    {
        g_tgtValid = 0;
        for (int i = 0; i < 3; ++i) { g_tgt[i] = target[i]; g_eye[i] = eye[i]; }
        g_tgtEnt = -1; g_altCount = 0;                 // set again by SetBulletBackups
        g_liveFeet = (liveFeet && feetThen) ? liveFeet : nullptr;
        if (g_liveFeet) for (int i = 0; i < 3; ++i) g_feetThen[i] = feetThen[i];
        g_tgtTick = GetTickCount();
        g_tgtValid = 1;
    }
    void SetBulletBackups(int entityNum, const float points[][3], int count)
    {
        if (count > 6) count = 6;
        g_altCount = 0;
        for (int a = 0; a < count; ++a) for (int i = 0; i < 3; ++i) g_alt[a][i] = points[a][i];
        g_altCount = count;
        g_tgtEnt = entityNum;
    }
    void ShotStats(int& shots, int& onTarget) { shots = (int)g_shots; onTarget = (int)g_shotsOnTarget; }
    void ClearBulletTarget() { g_tgtValid = 0; }
    int  BulletsRedirected() { return (int)g_redirected; }

    void LogBulletDiagnostics()
    {
        Log::Write("[TRACE] no spread: %s, %d bullets straightened", g_noSpread ? "on" : "off", (int)g_straightened);
        Log::Write("[TRACE] bullets corrected for target movement at fire time: %d", (int)g_ledShots);
        Log::Write("[TRACE] bullet hook: %s | bent %d | %d kinds of traces from your eyes while firing:",
                   g_hooked ? "installed" : "not installed", (int)g_redirected, (int)g_seenCount);
        for (int i = 0; i < g_seenCount; ++i)
            Log::Write("[TRACE]   via iw5sp.exe+%X  context %X  mask %X  starts %.0f units from your eyes  x%d",
                       (unsigned)(g_seen[i].ret - Mem::GameBase()), (unsigned)g_seen[i].cb, (unsigned)g_seen[i].mask, g_seen[i].dist, g_seen[i].count);
    }

    // Bullet-style trace; the result layout comes from the game's own helper at
    // 0x524920: +0x1C = what was hit (1 = an entity), +0x20 = u16 entity number.
    static int SafeBulletProbe(const float* from, const float* to, int* hitEnt, float* fraction)
    {
        alignas(16) uint8_t results[256];
        memset(results, 0, sizeof(results));
        __try
        {
            ++t_ownProbe;                              // our probe must not be bent by the silent-aim hook
            fTrace(results, from, to, PLAYER_ENTITY, PLAYER_BULLET_MASK, (const void*)Mem::Game(0x92B300 - 0x400000));
            --t_ownProbe;
            int type; uint16_t ent;
            memcpy(fraction, results, 4);
            memcpy(&type, results + 0x1C, 4);
            memcpy(&ent, results + 0x20, 2);
            *hitEnt = (type == 1) ? ent : -1;
            return 1;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { t_ownProbe = 0; return -1; }
    }

    // 1 = a bullet from `from` toward `to` hits that entity (used inside the hook)
    static int ProbeHit(const float* from, const float* to, int entityNum)
    {
        if (!g_ok) return -1;
        float end[3];
        for (int i = 0; i < 3; ++i) end[i] = from[i] + (to[i] - from[i]) * 1.25f;
        int hit = -1; float frac = 1.f;
        if (SafeBulletProbe(from, end, &hit, &frac) < 0) return -1;
        return hit == entityNum ? 1 : 0;
    }

    int WouldHit(const float from[3], const float to[3], int entityNum)
    {
        if (!Init()) return -1;
        // aim a little past the point so the trace goes through the body
        float end[3];
        for (int i = 0; i < 3; ++i) end[i] = from[i] + (to[i] - from[i]) * 1.25f;
        int hit = -1; float frac = 1.f;
        if (SafeBulletProbe(from, end, &hit, &frac) < 0) return -1;
        if (hit == entityNum) return 1;
        if (hit >= 0) return 0;                        // another entity is in the way
        return frac >= 0.999f ? 2 : 0;                 // nothing hit / a wall
    }

    float Fraction(const float from[3], const float to[3])
    {
        if (!Init()) return -1.f;
        return SafeTrace(from, to);
    }

    // =================================================================
    //  Real autowall - the game's bullet penetration, replayed
    // =================================================================
    struct BulletFireParams                       // 0x44 bytes, layout from 0x5B5210 / 0x5B63A0
    {
        int   weaponEntIndex;                     // +00
        int   ignoreEntIndex;                     // +04
        float damageMultiplier;                   // +08  bullet power left, starts at 1
        int   methodOfDeath;                      // +0C
        int   flags;                              // +10
        float origStart[3];                       // +14
        float start[3];                           // +20
        float end[3];                             // +2C
        float dir[3];                             // +38
    };
    struct BulletTraceResults                     // 0x44 bytes
    {
        float    fraction;                        // +00
        float    normal[3];                       // +04
        int      surfaceFlags, contents, material;// +10 +14 +18
        int      hitType;                         // +1C  1 = entity
        uint16_t hitId, modelIndex, partName, partGroup;   // +20..+26
        uint8_t  allsolid, startsolid, walkable, pad;      // +28..+2B
        uint32_t hitEnt;                          // +2C  entity address
        float    hitPos[3];                       // +30
        uint8_t  ignoreHitEnt, pad2[3];           // +3C
        int      depthSurfaceType;                // +40
    };
    static_assert(sizeof(BulletFireParams) == 0x44 && sizeof(BulletTraceResults) == 0x44, "bullet structs");

    constexpr uintptr_t REL_BULLET_TRACE  = 0x5B5210 - 0x400000;
    constexpr uintptr_t REL_SURF_DEPTH    = 0x43BDE0 - 0x400000;
    constexpr uintptr_t REL_ADVANCE_TRACE = 0x41BC80 - 0x400000;
    constexpr uintptr_t REL_BULLET_FIRE   = 0x5B63A0 - 0x400000;
    constexpr uintptr_t REL_ENTITIES      = 0x1197AD8 - 0x400000;   // same entity array the ESP uses

    struct PenCheck { uintptr_t rel; uint8_t bytes[8]; int len; };
    static const PenCheck PEN_CHECKS[] = {
        { REL_BULLET_TRACE,  { 0x53,0x55,0x8B,0x6C,0x24,0x0C,0x56,0x57 }, 8 },
        { REL_SURF_DEPTH,    { 0x83,0xEC,0x0C,0x55,0x8B,0x6C,0x24,0x1C }, 8 },
        { REL_ADVANCE_TRACE, { 0x56,0x8B,0x74,0x24,0x0C,0x56,0xE8 }, 7 },
        { REL_BULLET_FIRE,   { 0x81,0xEC,0xC8,0x03,0x00,0x00,0x53,0x8B }, 8 },
    };

    using tSurfDepth    = float (__cdecl*)(int weapon, int isAlternate, int surfaceType);
    using tAdvanceTrace = bool  (__cdecl*)(BulletFireParams* bp, BulletTraceResults* br, float dist);
    using tBulletFire   = void  (__cdecl*)(void* attacker, float spread, void* weaponParms, void* weaponEnt, int gameTime, int unknown);
    static tSurfDepth    fSurfDepth = nullptr;
    static tAdvanceTrace fAdvance   = nullptr;
    static tBulletFire   oBulletFire = nullptr;
    static uintptr_t     g_fnBulletTrace = 0;

    static int  g_penState = -1;                 // -1 not set up, 0 unavailable, 1 ready
    static volatile long g_weapon = 0, g_weaponAlt = 0, g_weaponKnown = 0;
    static std::string g_penStatus = "not started";

    // Hook on the game's "player fires a bullet": remembers which weapon you use.
    static void (*volatile g_shotCallback)() = nullptr;      // custom shoot sound (sounds.cpp)
    void SetShotCallback(void (*callback)()) { g_shotCallback = callback; }
    static bool (*volatile g_fireFilter)(uintptr_t) = nullptr;       // dancing enemies do not shoot (dancebones.cpp)
    void SetFireFilter(bool (*filter)(uintptr_t attackerEntity)) { g_fireFilter = filter; }

    // =================================================================
    //  Explosive bullets
    //
    //  The game has explosive bullets built in. Every weapon has a
    //  definition (table of pointers at 0x1D39E70, index = weapon number)
    //  with three values for it, read from the game's own code:
    //    +0x778  byte   "bullets explode on impact"    (checked at 0x423D98)
    //    +0x4F4  float  explosion damage multiplier    (used at 0x4E5D0A:
    //                   damage = weapon damage x this x a game setting)
    //    +0x4F8  float  explosion radius multiplier    (used at 0x41482D:
    //                   radius = this x a game setting)
    //  Normal guns have them at 0. The bots share these definitions, so the
    //  values are only switched on while YOUR shot is being processed
    //  (inside the "player fires a bullet" hook) and put back right after.
    // =================================================================
    constexpr uintptr_t REL_WEAPON_DEFS = 0x1D39E70 - 0x400000;
    constexpr uintptr_t REL_EXPL_DMG_SETTING = 0x1D397B8 - 0x400000, REL_EXPL_RADIUS_SETTING = 0x1D39730 - 0x400000;
    static volatile long g_explosive = 0;
    static float g_explDamage = 1.f, g_explRadius = 1.f;
    static int   g_explState = -1;               // -1 not checked, 0 code mismatch, 1 ok
    static volatile long g_explShots = 0;

    struct ExplSaved { uint8_t* def; uint8_t flag; float dmg, radius; };

    static bool ExplosiveCheck()
    {
        if (g_explState >= 0) return g_explState == 1;
        static const uint8_t a[6] = { 0xD8,0x8A,0xF4,0x04,0x00,0x00 };            // fmul [edx+0x4F4]
        static const uint8_t b[6] = { 0xD9,0x81,0xF8,0x04,0x00,0x00 };            // fld  [ecx+0x4F8]
        static const uint8_t c[7] = { 0x80,0xBA,0x78,0x07,0x00,0x00,0x00 };       // cmp byte [edx+0x778],0
        g_explState = 1;
        for (int i = 0; i < 6; ++i) if (Mem::Read<uint8_t>(Mem::Game(0x4E5D0A - 0x400000) + i, 0) != a[i]) g_explState = 0;
        for (int i = 0; i < 6; ++i) if (Mem::Read<uint8_t>(Mem::Game(0x41482D - 0x400000) + i, 0) != b[i]) g_explState = 0;
        for (int i = 0; i < 7; ++i) if (Mem::Read<uint8_t>(Mem::Game(0x423D98 - 0x400000) + i, 0) != c[i]) g_explState = 0;
        Log::Write(g_explState ? "[TRACE] explosive bullet values verified" : "[TRACE] weapon code does not match - explosive bullets OFF");
        return g_explState == 1;
    }

    static bool ExplApply(int weapon, ExplSaved* s)
    {
        s->def = nullptr;
        __try
        {
            uint8_t* def = *(uint8_t**)(Mem::Game(REL_WEAPON_DEFS) + (uintptr_t)(weapon & 0xFF) * 4);
            if ((uintptr_t)def < 0x10000) return false;
            s->flag = def[0x778]; s->dmg = *(float*)(def + 0x4F4); s->radius = *(float*)(def + 0x4F8);
            def[0x778] = 1; *(float*)(def + 0x4F4) = g_explDamage; *(float*)(def + 0x4F8) = g_explRadius;
            s->def = def;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    static void ExplRestore(const ExplSaved* s)
    {
        if (!s->def) return;
        __try { s->def[0x778] = s->flag; *(float*)(s->def + 0x4F4) = s->dmg; *(float*)(s->def + 0x4F8) = s->radius; }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    static float SettingValue(uintptr_t rel)
    {
        __try { uintptr_t d = *(uint32_t*)Mem::Game(rel); return d < 0x10000 ? 0.f : *(float*)(d + 0x0C); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0.f; }
    }

    static bool PenInit();                       // installs the "player fires a bullet" hook (below)
    // ---- the explosion you see and hear ----
    // The damage above happens at the moment of the shot. The picture and
    // sound are chosen a little later, when the game draws the bullet hit:
    //   0x57AB60  "a bullet hit something" (its 8th argument is the event:
    //             0x3A / 0x3E = an exploding bullet)
    //   0x4C28E0  picks the effect + sound for a hit from the weapon's
    //             "impact type" and the surface that was hit:
    //               effect = effectTable[type * 35 + surface]   (table: [[0x9AB7A0]+4])
    //               sound  = soundTable[surface]                 (one table per type)
    //             types: 4 = exploding bullet, 12 = grenade explosion, 13 = rocket explosion
    // We hook 0x4C28E0 and, for exploding-bullet hits only, swap in the
    // effect and sound of the chosen explosion type.
    constexpr uintptr_t REL_IMPACT_FX = 0x4C28E0 - 0x400000;
    constexpr uintptr_t ADDR_BULLET_HIT_RETURN = 0x57ABB4;      // where 0x57AB60 continues after calling 0x4C28E0
    using tImpactFx = void (__cdecl*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    static tImpactFx oImpactFx = nullptr;
    static int  g_fxState = -1;                  // -1 not set up, 0 unavailable, 1 hooked
    static volatile long g_explFx = 0;           // 0 = leave the normal bullet hit, 1 small, 2 grenade, 3 rocket
    static volatile long g_fxSwapped = 0;

    static void SwapImpact(uint32_t surface, uint32_t fxOut, uint32_t sndOut, int kind)
    {
        static const int       FX_ROW[4]    = { 0, 4, 12, 13 };
        static const uintptr_t SND_TABLE[4] = { 0, 0x9A8710, 0x9A8618, 0x9A8694 };
        if (surface >= 31 || kind < 1 || kind > 3) return;
        __try
        {
            if (fxOut < 0x10000 || *(uint32_t*)(uintptr_t)fxOut == 0) return;        // the game decided: no effect here
            uintptr_t holder = *(uint32_t*)Mem::Game(0x9AB7A0 - 0x400000);
            if (holder < 0x10000) return;
            uintptr_t table = *(uint32_t*)(holder + 4);
            if (table < 0x10000) return;
            uint32_t fx = *(uint32_t*)(table + ((uintptr_t)FX_ROW[kind] * 0x23 + surface) * 4);
            if (fx < 0x10000) return;                                                // this map has no such effect
            *(uint32_t*)(uintptr_t)fxOut = fx;
            InterlockedIncrement(&g_fxSwapped);
            if (sndOut >= 0x10000 && *(uint32_t*)(uintptr_t)sndOut != 0)
            {
                uint32_t snd = *(uint32_t*)(Mem::Game(SND_TABLE[kind] - 0x400000) + surface * 4);
                if (snd >= 0x10000) *(uint32_t*)(uintptr_t)sndOut = snd;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    static int CallerEvent(const uint32_t* firstArg)
    {
        // the caller's own arguments sit above ours on the stack (see 0x57AB60)
        __try { return *(const int*)((const uint8_t*)firstArg + 0x20 + 0x58); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }

    static void __cdecl hkImpactFx(uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t surface, uint32_t flags,
                                   uint32_t fxOut, uint32_t sndOut)
    {
        void* ret = _ReturnAddress();
        oImpactFx(a1, a2, a3, a4, surface, flags, fxOut, sndOut);
        long kind = g_explFx;
        if (!kind || (uintptr_t)ret != Mem::Game(ADDR_BULLET_HIT_RETURN - 0x400000)) return;
        int ev = CallerEvent(&a1);
        if (ev != 0x3A && ev != 0x3E) return;                 // not an exploding bullet
        SwapImpact(surface, fxOut, sndOut, (int)kind);
    }

    static bool FxInit()
    {
        if (g_fxState >= 0) return g_fxState == 1;
        g_fxState = 0;
        static const uint8_t chk[8] = { 0x83,0xEC,0x14,0x53,0x8B,0x5C,0x24,0x30 };
        for (int i = 0; i < 8; ++i)
            if (Mem::Read<uint8_t>(Mem::Game(REL_IMPACT_FX) + i, 0) != chk[i])
            { Log::Write("[TRACE] impact effect function does not match - explosion effect OFF"); return false; }
        void* target = (void*)Mem::Game(REL_IMPACT_FX);
        MH_STATUS s = MH_CreateHook(target, (void*)&hkImpactFx, (void**)&oImpactFx);
        if (s == MH_OK) s = MH_EnableHook(target);
        if (s != MH_OK || !oImpactFx) { Log::Write("[TRACE] impact effect hook: %s", MH_StatusToString(s)); return false; }
        g_fxState = 1;
        Log::Write("[TRACE] impact effect function hooked (explosion effect for explosive bullets)");
        return true;
    }

    void SetExplosiveBullets(bool on, float damageMult, float radiusMult, int effect)
    {
        g_explDamage = damageMult; g_explRadius = radiusMult;
        g_explosive = (on && ExplosiveCheck() && PenInit()) ? 1 : 0;
        g_explFx = (g_explosive && effect >= 1 && effect <= 3 && FxInit()) ? effect : 0;
    }
    std::string ExplosiveStatus()
    {
        if (g_explState == 0) return "game version mismatch";
        if (g_explState < 0) return "off";
        char buf[96];
        sprintf_s(buf, "%ld shots, %ld effects, dmg x%.2f, radius %.0f",
                  (long)g_explShots, (long)g_fxSwapped, SettingValue(REL_EXPL_DMG_SETTING), SettingValue(REL_EXPL_RADIUS_SETTING));
        return buf;
    }

    // ---- your bullets' damage (rhythm combat): 0x5B64BD "fld1 / mov [esp+30h],eax" -> our value ----
    static float (*volatile g_dmgProvider)() = nullptr;
    static float g_shotDamage = 1.f;                         // read by the patched game code
    static int   g_dmgState = -1;
    static uint8_t* g_dmgStub = nullptr;

    static bool DamagePatch()
    {
        if (g_dmgState >= 0) return g_dmgState == 1;
        g_dmgState = 0;
        uint8_t* at = (uint8_t*)Mem::Game(0x5B64BD - 0x400000);
        static const uint8_t want[10] = { 0xD9, 0xE8, 0x89, 0x44, 0x24, 0x30, 0xD9, 0x5C, 0x24, 0x38 };
        for (int i = 0; i < 10; ++i) if (Mem::Read<uint8_t>((uintptr_t)at + i, 0) != want[i]) { Log::Write("[TRACE] bullet power code differs - shot damage cannot be changed"); return false; }
        g_dmgStub = (uint8_t*)VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        if (!g_dmgStub) return false;
        // stub: fld dword ptr [g_shotDamage] ; mov [esp+30h], eax ; jmp back to 0x5B64C3
        uint8_t* p = g_dmgStub;
        *p++ = 0xD9; *p++ = 0x05; uint32_t a = (uint32_t)(uintptr_t)&g_shotDamage; memcpy(p, &a, 4); p += 4;
        *p++ = 0x89; *p++ = 0x44; *p++ = 0x24; *p++ = 0x30;
        *p++ = 0xE9; int32_t rel = (int32_t)((intptr_t)(at + 6) - (intptr_t)(p + 4)); memcpy(p, &rel, 4); p += 4;
        DWORD old;
        if (!VirtualProtect(at, 6, PAGE_EXECUTE_READWRITE, &old)) return false;
        at[0] = 0xE9; int32_t jr = (int32_t)((intptr_t)g_dmgStub - (intptr_t)(at + 5)); memcpy(at + 1, &jr, 4); at[5] = 0x90;
        VirtualProtect(at, 6, old, &old);
        FlushInstructionCache(GetCurrentProcess(), at, 6);
        g_dmgState = 1;
        Log::Write("[TRACE] shot damage patch installed (0x5B64BD)");
        return true;
    }

    bool SetShotDamage(float (*provider)())
    {
        if (provider && (!PenInit() || !DamagePatch())) return false;
        g_dmgProvider = provider;
        return true;
    }

    static void __cdecl hkBulletFire(void* attacker, float spread, void* wp, void* weaponEnt, int gameTime, int unknown)
    {
        ExplSaved saved; saved.def = nullptr;
        bool mine = wp && (uintptr_t)attacker == Mem::Game(REL_ENTITIES);
        if (mine) { float (*dp)() = g_dmgProvider; float m = dp ? dp() : 1.f; g_shotDamage = m > 0.f && m < 100.f ? m : 1.f; }
        else g_shotDamage = 1.f;
        if (mine)                                                            // entity 0 = you
        {
            g_weapon    = *(int*)((uintptr_t)wp + 0x3C);
            g_weaponAlt = *(uint8_t*)((uintptr_t)wp + 0x40);
            g_weaponKnown = 1;
            if (void (*cb)() = g_shotCallback) cb();
            if (g_explosive && ExplApply((int)g_weapon, &saved)) InterlockedIncrement(&g_explShots);
        }
        else if (bool (*filter)(uintptr_t) = g_fireFilter)
        {
            if (filter((uintptr_t)attacker)) return;                         // this shot is cancelled
        }
        oBulletFire(attacker, spread, wp, weaponEnt, gameTime, unknown);
        g_shotDamage = 1.f;
        ExplRestore(&saved);
    }

    static bool PenInit()
    {
        if (g_penState >= 0) return g_penState == 1;
        g_penState = 0;
        for (const PenCheck& c : PEN_CHECKS)
            for (int i = 0; i < c.len; ++i)
                if (Mem::Read<uint8_t>(Mem::Game(c.rel) + i, 0) != c.bytes[i])
                {
                    g_penStatus = "game version mismatch";
                    Log::Write("[TRACE] penetration functions do not match - real autowall OFF (cover thickness used instead)");
                    return false;
                }
        g_fnBulletTrace = Mem::Game(REL_BULLET_TRACE);
        fSurfDepth = (tSurfDepth)Mem::Game(REL_SURF_DEPTH);
        fAdvance   = (tAdvanceTrace)Mem::Game(REL_ADVANCE_TRACE);
        void* target = (void*)Mem::Game(REL_BULLET_FIRE);
        MH_STATUS s = MH_CreateHook(target, (void*)&hkBulletFire, (void**)&oBulletFire);
        if (s == MH_OK) s = MH_EnableHook(target);
        if (s != MH_OK || !oBulletFire)
        {
            g_penStatus = "weapon hook failed";
            Log::Write("[TRACE] weapon hook for autowall: %s", MH_StatusToString(s));
            return false;
        }
        g_penState = 1;
        g_penStatus = "ready";
        Log::Write("[TRACE] real autowall ready (game penetration functions verified)");
        return true;
    }

    bool EnsureWeaponHook() { return PenInit(); }
    bool PenetrationReady() { return PenInit() && g_weaponKnown; }
    std::string PenetrationStatus()
    {
        if (!PenInit()) return g_penStatus;
        return g_weaponKnown ? "ready (weapon " + std::to_string((int)g_weapon) + ")" : "fire one shot first";
    }

    // The game's BulletTrace takes two of its arguments in registers
    // (ecx = results, al = alternate-fire flag), so it needs a few lines of
    // assembly to call.
    static bool CallBulletTrace(BulletFireParams* params, int weapon, void* attacker, int lastSurface,
                                BulletTraceResults* results, int alt)
    {
#if defined(_MSC_VER) && defined(_M_IX86)
        uintptr_t fn = g_fnBulletTrace;
        unsigned char r = 0;
        __asm
        {
            push lastSurface
            push attacker
            push weapon
            push params
            mov  ecx, results
            mov  eax, alt
            call fn
            add  esp, 0x10
            mov  r, al
        }
        return r != 0;
#else
        (void)params; (void)weapon; (void)attacker; (void)lastSurface; (void)results; (void)alt;
        return false;                              // only exists in the 32-bit game build
#endif
    }

    static float Dist3(const float* a, const float* b)
    {
        float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
        return sqrtf(x * x + y * y + z * z);
    }

    // Same steps as the game's own penetration loop at 0x5B5A10.
    static int PenetrateLoop(const float* from, const float* to, int entityNum)
    {
        int weapon = (int)g_weapon, alt = (int)g_weaponAlt;
        void* me = (void*)Mem::Game(REL_ENTITIES);
        uint32_t targetAddr = (uint32_t)(Mem::Game(REL_ENTITIES) + (uintptr_t)entityNum * 0x270);

        BulletFireParams bp; memset(&bp, 0, sizeof(bp));
        BulletTraceResults br; memset(&br, 0, sizeof(br));
        bp.weaponEntIndex = 0; bp.ignoreEntIndex = 0;
        bp.damageMultiplier = 1.f; bp.methodOfDeath = 2;
        float len = Dist3(from, to);
        if (len < 1.f) return 0;
        for (int i = 0; i < 3; ++i)
        {
            bp.origStart[i] = bp.start[i] = from[i];
            bp.dir[i] = (to[i] - from[i]) / len;
            bp.end[i] = from[i] + bp.dir[i] * (len + 30.f);       // a little past the aim point
        }

        if (!CallBulletTrace(&bp, weapon, me, 0, &br, alt)) return 0;       // nothing hit at all
        for (int step = 0; step < 5; ++step)
        {
            if (br.hitEnt == targetAddr) return bp.damageMultiplier > 0.f ? 1 : 0;
            if (br.hitEnt) return 0;                                         // another entity is in the way

            float depth = fSurfDepth(weapon, alt, br.depthSurfaceType);     // how far this weapon gets into this surface
            if (depth <= 0.f) return 0;
            float lastHit[3] = { br.hitPos[0], br.hitPos[1], br.hitPos[2] };
            if (!fAdvance(&bp, &br, 0.135f)) return 0;
            bool hit = CallBulletTrace(&bp, weapon, me, br.depthSurfaceType, &br, alt);

            // the same line backwards, to find where the wall ends
            BulletFireParams rbp = bp;
            BulletTraceResults rbr = br;
            for (int i = 0; i < 3; ++i)
            {
                rbp.dir[i]   = -bp.dir[i];
                rbp.start[i] = bp.end[i];
                rbp.end[i]   = lastHit[i] + rbp.dir[i] * 0.01f;
                rbr.normal[i] = -br.normal[i];
            }
            if (hit) fAdvance(&rbp, &rbr, 0.01f);
            bool revHit = CallBulletTrace(&rbp, weapon, me, rbr.depthSurfaceType, &rbr, alt);
            bool allSolid = (revHit && rbr.allsolid) || (br.startsolid && rbr.startsolid);

            if (revHit || allSolid)
            {
                float wall = allSolid ? Dist3(rbp.end, rbp.start) : Dist3(rbr.hitPos, lastHit);
                if (wall < 1.f) wall = 1.f;
                if (revHit)
                {
                    float d2 = fSurfDepth(weapon, alt, rbr.depthSurfaceType);
                    if (d2 < depth) depth = d2;
                    if (depth <= 0.f) return 0;
                }
                bp.damageMultiplier -= wall / depth;
                if (bp.damageMultiplier <= 0.f) return 0;
            }
            else if (!hit) return 0;                                         // went through and hit nothing after

            if (!hit) return 0;
        }
        return 0;
    }

    static int SafePenetrate(const float* from, const float* to, int entityNum)
    {
        __try
        {
            ++t_ownProbe;                          // these probe traces must not be bent by the silent-aim hook
            int r = PenetrateLoop(from, to, entityNum);
            --t_ownProbe;
            return r;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { t_ownProbe = 0; return -2; }
    }

    int CanPenetrate(const float from[3], const float to[3], int entityNum)
    {
        if (!PenInit() || !g_weaponKnown || entityNum <= 0 || entityNum >= 2048) return -1;
        static int faults = 0;
        int r = SafePenetrate(from, to, entityNum);
        if (r == -2)
        {
            if (++faults >= 3)
            {
                g_penState = 0; g_penStatus = "turned off after errors";
                Log::Write("[TRACE] real autowall turned OFF after errors (cover thickness used instead)");
            }
            return -1;
        }
        return r;
    }

    float WallThickness(const float from[3], const float to[3])
    {
        if (!Init()) return -1.f;
        float f1 = SafeTrace(from, to);
        if (f1 < 0.f) return -1.f;
        if (f1 >= 0.99f) return 0.f;                     // clear line
        float f2 = SafeTrace(to, from);
        if (f2 < 0.f) return -1.f;
        float dx = to[0] - from[0], dy = to[1] - from[1], dz = to[2] - from[2];
        float len = sqrtf(dx * dx + dy * dy + dz * dz);
        float t = len * (1.f - f1 - f2);                 // from the first surface on your side to the last one on theirs
        return t < 0.5f ? 0.5f : t;
    }

    bool Visible(const float from[3], const float to[3])
    {
        if (!Init()) return false;
        float f = SafeTrace(from, to);
        if (f < 0.f)
        {
            if (++g_faults >= 5)
            {
                g_ok = false;
                g_status = "turned off after errors";
                Log::Write("[TRACE] %d errors - visibility check turned OFF", g_faults);
            }
            return false;
        }
        return f >= 0.99f;
    }
}
