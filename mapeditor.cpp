// =====================================================================
//  mapeditor.cpp - see mapeditor.h
//
//  Threads:
//    render thread (Tick, menu buttons): keeps the list of objects, what
//      they should look like, hotkeys, drawing
//    game thread (hkRunFrameForEntity): turns that list into real game
//      entities - spawning, moving, deleting
//  The list is shared under g_lock.
// =====================================================================
#include "pch.h"
#include "mapeditor.h"
#include "menu.h"
#include "esp.h"
#include "trace.h"
#include "music.h"
#include "dancebones.h"
#include "log.h"
#include "memory.h"
#include "minhook/include/MinHook.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <algorithm>

namespace MapEditor
{
    static Settings g_cfg;
    static std::string g_filter;
    Settings& Config() { return g_cfg; }
    std::string* Filter() { return &g_filter; }

    // -----------------------------------------------------------------
    //  The game (iw5sp.exe, Steam). Absolute addresses - the exe is always at 0x400000.
    // -----------------------------------------------------------------
    constexpr uintptr_t ENTITIES      = 0x1197AD8;     // gentity_t g_entities[2048], 0x270 each
    constexpr int       ENT_SIZE      = 0x270;
    constexpr int       MAX_ENTS      = 0x7FE;          // G_Spawn gives up (fatal error) after this
    constexpr uintptr_t NUM_ENTITIES  = 0x1397ED8;     // level.num_entities
    constexpr uintptr_t FREE_LIST     = 0x1397EDC;     // first freed entity, reused first
    constexpr uintptr_t LEVEL_TIME    = 0x1397F04;     // level.time (ms)
    constexpr uintptr_t CONST_SCRIPT_MODEL = 0x15C6126;// scr_const.script_model (script string id)
    constexpr uintptr_t MODEL_TABLE   = 0x13C0220;     // XModel* of every precached model, [1..1023]
    constexpr int       MAX_MODELS    = 0x400;

    // gentity_t fields
    constexpr int E_ORIGIN_LERP = 0x1C;   // s.lerp.pos.trBase
    constexpr int E_ANGLES_LERP = 0x40;   // s.lerp.apos.trBase
    constexpr int E_BRUSHMODEL  = 0x8A;   // s.index.brushmodel
    constexpr int E_LINKED      = 0xB0;   // r.linked
    constexpr int E_BMODEL      = 0xB1;   // r.bmodel: 0 box, 4 brush model
    constexpr int E_BOX_MID     = 0xB8;   // r.box.midPoint (relative to the origin)
    constexpr int E_BOX_HALF    = 0xC4;   // r.box.halfSize
    constexpr int E_CONTENTS    = 0xD0;   // r.contents
    constexpr int E_ORIGIN      = 0xEC;   // r.currentOrigin
    constexpr int E_ANGLES      = 0xF8;   // r.currentAngles
    constexpr int E_CLIENT      = 0x10C;  // gclient_t* (players only)
    constexpr int E_CLASSNAME   = 0x128;  // script string id
    constexpr int E_SPAWNNAME   = 0x12A;  // classname given to spawn()
    constexpr int E_MODEL       = 0x25C;  // model index (G_ModelIndex)

    constexpr int CONTENTS_SOLID = 0x1;
    constexpr int CONTENTS_SCRIPT_MODEL = 0x2080;      // what solid() gives a script_model

    typedef uintptr_t (__cdecl* G_Spawn_t)();
    typedef void (__cdecl* Scr_SetString_t)(uint16_t* to, unsigned from);
    typedef int  (__cdecl* G_CallSpawnEntity_t)(uintptr_t ent);
    typedef void (__cdecl* G_FreeEntity_t)(uintptr_t ent);
    typedef void (__cdecl* G_SetModel_t)(uintptr_t ent, const char* name);
    typedef void (__cdecl* G_DObjUpdate_t)(uintptr_t ent, int flag);
    typedef void (__cdecl* SV_LinkEntity_t)(uintptr_t ent);
    typedef void (__cdecl* SV_UnlinkEntity_t)(uintptr_t ent);
    typedef bool (__cdecl* G_SetBrushModel_t)(uintptr_t ent);
    typedef const char* (__cdecl* Dvar_GetString_t)(const char* name);
    typedef void (__cdecl* RunFrameForEntity_t)(uintptr_t ent);

    struct Func { uintptr_t addr; uint8_t check[8]; const char* name; };
    static const Func FUNCS[] = {
        { 0x559B70, { 0x56, 0x8B, 0x35, 0xDC, 0x7E, 0x39, 0x01, 0x85 }, "G_Spawn" },
        { 0x4B8D10, { 0x53, 0x55, 0x8B, 0x6C, 0x24, 0x10, 0x85, 0xED }, "Scr_SetString" },
        { 0x442FE0, { 0x55, 0x8B, 0x6C, 0x24, 0x08, 0x0F, 0xB7, 0x85 }, "G_CallSpawnEntity" },
        { 0x4C8E90, { 0x53, 0x55, 0x56, 0x8B, 0x74, 0x24, 0x10, 0x57 }, "G_FreeEntity" },
        { 0x47EE60, { 0x8B, 0x44, 0x24, 0x08, 0x80, 0x38, 0x00, 0x75 }, "G_SetModel" },
        { 0x416380, { 0x81, 0xEC, 0x0C, 0x01, 0x00, 0x00, 0x55, 0x8B }, "G_DObjUpdate" },
        { 0x46E650, { 0x83, 0xEC, 0x20, 0x53, 0xD9, 0xE8, 0x56, 0x8B }, "SV_LinkEntity" },
        { 0x423C90, { 0x8B, 0x44, 0x24, 0x04, 0xC6, 0x80, 0xB0, 0x00 }, "SV_UnlinkEntity" },
        { 0x4FE490, { 0x83, 0xEC, 0x18, 0x56, 0x8B, 0x74, 0x24, 0x20 }, "G_SetBrushModel" },
        { 0x498EC0, { 0x57, 0x8B, 0x7C, 0x24, 0x08, 0xE8, 0x16, 0x1D }, "Dvar_GetString" },
        { 0x5C4750, { 0xA1, 0x00, 0x7F, 0x39, 0x01, 0x56, 0x8B, 0x74 }, "RunFrameForEntity" },
        { 0x45BE70, { 0x83, 0xEC, 0x18, 0x56, 0x57, 0x8B, 0x7C, 0x24 }, "G_EntAttach" },
        { 0x5048B0, { 0x8B, 0x44, 0x24, 0x04, 0x6A, 0x01, 0x50, 0xE8 }, "SL_GetString" },
    };
    static const G_Spawn_t           G_Spawn           = (G_Spawn_t)0x559B70;
    static const Scr_SetString_t     Scr_SetString     = (Scr_SetString_t)0x4B8D10;
    static const G_CallSpawnEntity_t G_CallSpawnEntity = (G_CallSpawnEntity_t)0x442FE0;
    static const G_FreeEntity_t      G_FreeEntity      = (G_FreeEntity_t)0x4C8E90;
    static const G_SetModel_t        G_SetModel        = (G_SetModel_t)0x47EE60;
    static const G_DObjUpdate_t      G_DObjUpdate      = (G_DObjUpdate_t)0x416380;
    static const SV_LinkEntity_t     SV_LinkEntity     = (SV_LinkEntity_t)0x46E650;
    static const SV_UnlinkEntity_t   SV_UnlinkEntity   = (SV_UnlinkEntity_t)0x423C90;
    static const G_SetBrushModel_t   G_SetBrushModel   = (G_SetBrushModel_t)0x4FE490;
    static const Dvar_GetString_t    Dvar_GetString    = (Dvar_GetString_t)0x498EC0;
    static RunFrameForEntity_t       oRunFrameForEntity = nullptr;
    // attach a second model (a head) to a tag of the first: like the script command ent attach(model, tag)
    typedef int (__cdecl* G_EntAttach_t)(uintptr_t ent, const char* model, unsigned tag, int ignoreCollision);
    typedef unsigned (__cdecl* SL_GetString_t)(const char* str);
    static const G_EntAttach_t       G_EntAttach       = (G_EntAttach_t)0x45BE70;
    static const SL_GetString_t      SL_GetString      = (SL_GetString_t)0x5048B0;

    static int  g_state = -1;                  // -1 not set up, 0 failed, 1 ready
    static std::string g_status = "off";

    static uintptr_t EntAddr(int n) { return ENTITIES + (uintptr_t)n * ENT_SIZE; }
    template<class T> static T& F(uintptr_t ent, int off) { return *(T*)(ent + off); }

    // -----------------------------------------------------------------
    //  The objects
    // -----------------------------------------------------------------
    struct Obj
    {
        int   id = 0;
        char  model[96] = "";
        float pos[3] = {}, ang[3] = {};
        int   coll = 1;                 // like Settings::collision
        float size[3] = { 48, 48, 48 };
        int   piece = 0;                // brush model index for coll 3
        // dancers (Dance Party)
        int   dance = 0;                // 0 = a normal object, 1.. = dance move (DANCE_NAMES)
        int   limb = 0;                 // arm / leg dance (DanceBones::MOVE_NAMES), 0 = none
        char  head[96] = "";            // head model attached to the body ("" = none)
        float base[3] = {};             // where it dances
        float baseYaw = 0.f, phase = 0.f, speed = 1.f;
        // game side
        int   ent = -1;                 // entity number, -1 = not spawned (yet)
        int   modelIndex = 0;           // to recognise our entity
        int   tries = 0;
        bool  dirty = true, remove = false, carried = false;
    };
    static CRITICAL_SECTION g_lock;
    static bool g_lockReady = false;
    static std::vector<Obj> g_objs;
    static int  g_nextId = 1, g_selected = 0;  // selected object id (0 = none)
    static volatile LONG g_levelChanged = 0;
    static std::string g_lastError;

    struct Guard { Guard() { EnterCriticalSection(&g_lock); } ~Guard() { LeaveCriticalSection(&g_lock); } };
    static void EnsureLock() { if (!g_lockReady) { InitializeCriticalSection(&g_lock); g_lockReady = true; } }

    static Obj* FindObj(int id) { for (Obj& o : g_objs) if (o.id == id && !o.remove) return &o; return nullptr; }

    // -----------------------------------------------------------------
    //  Game thread: entities
    // -----------------------------------------------------------------
    static bool IsOurs(const Obj& o)
    {
        if (o.ent < 0 || o.ent >= MAX_ENTS) return false;
        uintptr_t e = EntAddr(o.ent);
        return F<uint16_t>(e, E_CLASSNAME) == *(uint16_t*)CONST_SCRIPT_MODEL &&
               F<uint16_t>(e, E_MODEL) == (uint16_t)o.modelIndex && F<uint32_t>(e, E_CLIENT) == 0;
    }

    // axis-aligned box around the object's box after rotation
    static void RotatedHalf(const Obj& o, float out[3])
    {
        float hx = o.size[0] * 0.5f, hy = o.size[1] * 0.5f, hz = o.size[2] * 0.5f;
        const float d = 3.14159265f / 180.f;
        float sp = sinf(o.ang[0] * d), cp = cosf(o.ang[0] * d);
        float sy = sinf(o.ang[1] * d), cy = cosf(o.ang[1] * d);
        float sr = sinf(o.ang[2] * d), cr = cosf(o.ang[2] * d);
        // rows of the rotation matrix (forward, right, up) like the game's AnglesToAxis
        float fwd[3] = { cp * cy, cp * sy, -sp };
        float rgt[3] = { -sr * sp * cy + cr * sy, -sr * sp * sy - cr * cy, -sr * cp };
        float up[3]  = { cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp };
        for (int i = 0; i < 3; ++i) out[i] = fabsf(fwd[i]) * hx + fabsf(rgt[i]) * hy + fabsf(up[i]) * hz;
    }

    static void ApplyCollision(uintptr_t e, const Obj& o)
    {
        if (o.coll == 3 && o.piece > 0 && !o.carried)
        {
            F<uint16_t>(e, E_BRUSHMODEL) = (uint16_t)o.piece;
            F<uint8_t>(e, E_BMODEL) = 4;
            if (G_SetBrushModel(e)) return;                  // sets box + contents + links
            F<uint16_t>(e, E_BRUSHMODEL) = 0;                // not a usable piece: no collision
            F<uint8_t>(e, E_BMODEL) = 0;
            F<int>(e, E_CONTENTS) = 0;
            return;
        }
        if (F<uint8_t>(e, E_BMODEL) == 4) { F<uint16_t>(e, E_BRUSHMODEL) = 0; F<uint8_t>(e, E_BMODEL) = 0; }
        if (o.carried || o.coll == 0) { F<int>(e, E_CONTENTS) = 0; return; }
        if (o.coll == 2) { F<int>(e, E_CONTENTS) = CONTENTS_SCRIPT_MODEL; return; }
        // box: sits on the object's origin (models stand on their origin)
        float half[3];
        RotatedHalf(o, half);
        float* mid = &F<float>(e, E_BOX_MID);
        float* hs  = &F<float>(e, E_BOX_HALF);
        mid[0] = 0.f; mid[1] = 0.f; mid[2] = half[2];
        hs[0] = half[0]; hs[1] = half[1]; hs[2] = half[2];
        F<int>(e, E_CONTENTS) = CONTENTS_SOLID;
    }

    static void ApplyTransform(uintptr_t e, const Obj& o)
    {
        for (int i = 0; i < 3; ++i)
        {
            F<float>(e, E_ORIGIN + i * 4) = o.pos[i];
            F<float>(e, E_ORIGIN_LERP + i * 4) = o.pos[i];
            F<float>(e, E_ANGLES + i * 4) = o.ang[i];
            F<float>(e, E_ANGLES_LERP + i * 4) = o.ang[i];
        }
        ApplyCollision(e, o);
        SV_LinkEntity(e);
    }

    static int SpaceLeft()
    {
        int used = *(int*)NUM_ENTITIES;
        bool freed = *(uintptr_t*)FREE_LIST != 0;
        return (MAX_ENTS - used) + (freed ? 32 : 0);
    }

    static int SpawnSafe(Obj& o)                   // SEH only (no C++ objects in here)
    {
        __try
        {
            uintptr_t e = G_Spawn();
            if (!e) return -1;
            Scr_SetString(&F<uint16_t>(e, E_SPAWNNAME), *(uint16_t*)CONST_SCRIPT_MODEL);
            for (int i = 0; i < 3; ++i) { F<float>(e, E_ORIGIN + i * 4) = o.pos[i]; F<float>(e, E_ANGLES + i * 4) = o.ang[i]; }
            if (!G_CallSpawnEntity(e)) { G_FreeEntity(e); return -2; }
            G_SetModel(e, o.model);
            G_DObjUpdate(e, 1);
            if (o.head[0]) G_EntAttach(e, o.head, SL_GetString("j_spine4"), 1);    // the head sits on the upper spine bone
            o.modelIndex = F<uint16_t>(e, E_MODEL);
            int n = (int)((e - ENTITIES) / ENT_SIZE);
            o.ent = n;
            ApplyTransform(e, o);
            return n;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -3; }
    }

    static bool UpdateSafe(Obj& o)
    {
        __try { ApplyTransform(EntAddr(o.ent), o); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    static bool FreeSafe(int ent)
    {
        __try { G_FreeEntity(EntAddr(ent)); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // read back the box the game gave the model (for "size from model")
    static float g_modelBox[3] = {};
    static bool  g_modelBoxValid = false;

    static void DanceStep(Obj& o, int levelTimeMs);

    static void GameFrame()
    {
        static int lastTime = -1;
        int now = *(int*)LEVEL_TIME;
        if (now == lastTime) return;                   // once per server frame
        bool restarted = lastTime >= 0 && now < lastTime;
        lastTime = now;
        if (!Esp::InMatch()) return;

        Guard g;
        if (restarted || g_levelChanged)               // a new map / restart: the old entities are gone
        {
            InterlockedExchange(&g_levelChanged, 0);
            for (Obj& o : g_objs) { o.ent = -1; o.dirty = true; o.tries = 0; }
        }
        int budget = 6;                                // spread big layouts over a few frames
        for (size_t i = 0; i < g_objs.size();)
        {
            Obj& o = g_objs[i];
            if (o.remove)
            {
                if (IsOurs(o)) FreeSafe(o.ent);
                g_objs.erase(g_objs.begin() + i);
                continue;
            }
            if (o.ent >= 0 && !IsOurs(o)) { o.ent = -1; o.dirty = true; }      // the game removed it
            if (o.ent < 0)
            {
                if (o.tries < 3 && budget > 0)
                {
                    --budget;
                    if (SpaceLeft() < 96) { g_lastError = "too many entities in the map - not spawning more"; o.tries = 3; }
                    else
                    {
                        int r = SpawnSafe(o);
                        if (r < 0)
                        {
                            ++o.tries;
                            g_lastError = r == -3 ? "the game refused the object (crash caught)" : "could not spawn " + std::string(o.model);
                            Log::Write("[EDITOR] spawning %s failed (%d)", o.model, r);
                        }
                        else
                        {
                            o.dirty = false;
                            uintptr_t e = EntAddr(o.ent);
                            if (o.coll == 2)
                            {
                                float* hs = &F<float>(e, E_BOX_HALF);
                                g_modelBox[0] = hs[0] * 2.f; g_modelBox[1] = hs[1] * 2.f; g_modelBox[2] = hs[2] * 2.f;
                                g_modelBoxValid = hs[0] > 0.f;
                            }
                        }
                    }
                }
            }
            else if (o.dance > 0)
            {
                DanceStep(o, now);
                if (!UpdateSafe(o)) g_lastError = "moving a dancer failed";
                o.dirty = false;
            }
            else if (o.dirty)
            {
                if (!UpdateSafe(o)) g_lastError = "moving an object failed";
                o.dirty = false;
            }
            ++i;
        }
    }


    // -----------------------------------------------------------------
    //  Dance Party: character models that dance instead of fighting.
    //  They are models, not soldiers (no AI), so they cannot attack you.
    //  A model without its animations stands in its default pose; the
    //  dance is done by moving, turning and tilting the whole body every
    //  server frame (spin, bounce, moonwalk, windmill, conga line ...).
    // -----------------------------------------------------------------
    const std::vector<std::string> DANCE_NAMES = {
        "Random", "Spin", "Bounce", "Sway", "Moonwalk", "Windmill", "Headbang", "The Worm",
        "Jumping Jacks", "Orbit", "Conga Line", "Disco Mix", "Levitate"
    };
    constexpr int NUM_DANCES = 12;                         // moves 1..12 (0 = random pick)
    static DanceSettings g_dance;
    DanceSettings& Dance() { return g_dance; }
    static std::string g_bodyFilter = "body", g_headFilter = "head";
    std::string* BodyFilter() { return &g_bodyFilter; }
    std::string* HeadFilter() { return &g_headFilter; }
    static volatile LONG g_beatMilli = 1000;               // music strength * 1000 (set on the render thread)

    static void DanceStep(Obj& o, int levelTimeMs)
    {
        const float PI2 = 6.2831853f;
        float t = (float)levelTimeMs * 0.001f * o.speed + o.phase;
        float a = (float)g_beatMilli / 1000.f;             // 1 = normal, more with loud music
        int move = o.dance;
        if (move == 11) move = 1 + ((int)(t / 4.f) + (int)(o.phase * 7.f)) % 10;     // Disco Mix: a new move every 4 s
        float x = o.base[0], y = o.base[1], z = o.base[2];
        float pitch = 0.f, yaw = o.baseYaw, roll = 0.f;
        float fx = cosf(o.baseYaw * PI2 / 360.f), fy = sinf(o.baseYaw * PI2 / 360.f);    // facing direction
        switch (move)
        {
        case 1:  yaw += 180.f * t; break;                                                     // Spin
        case 2:  z += fabsf(sinf(PI2 * t)) * 18.f * a; break;                                 // Bounce
        case 3:  roll = sinf(PI2 * t) * 18.f * a; yaw += sinf(PI2 * 0.5f * t) * 25.f; break;  // Sway
        case 4:                                                                               // Moonwalk
        {
            float s = sinf(PI2 * 0.25f * t) * 48.f;
            x -= fx * s; y -= fy * s;
            z += fabsf(sinf(PI2 * 2.f * t)) * 3.f;
            break;
        }
        case 5:  pitch = -90.f; roll = 360.f * 1.5f * t; z += 10.f; break;                    // Windmill: on the back, spinning
        case 6:  pitch = (sinf(PI2 * 2.f * t) * 0.5f + 0.5f) * 35.f * a; break;               // Headbang
        case 7:                                                                               // The Worm
        {
            pitch = -80.f + sinf(PI2 * t) * 20.f;
            z += 6.f + fabsf(sinf(PI2 * t)) * 10.f;
            float s = sinf(PI2 * 0.125f * t) * 64.f;
            x += fx * s; y += fy * s;
            break;
        }
        case 8:  z += fabsf(sinf(PI2 * 1.5f * t)) * 30.f * a; roll = sinf(PI2 * 1.5f * t) * 10.f; break;   // Jumping Jacks
        case 9:                                                                               // Orbit
        case 10:                                                                              // Conga Line
        {
            float ang = t * (move == 9 ? 1.2f : 0.6f);
            float r = move == 9 ? 80.f : 140.f;
            x += cosf(ang) * r; y += sinf(ang) * r;
            yaw = ang * 360.f / PI2 + 90.f;                                                   // walking along the circle
            if (move == 10) { z += fabsf(sinf(PI2 * 2.f * t)) * 6.f * a; roll = sinf(PI2 * t) * 8.f; }
            break;
        }
        case 12: z += 30.f + sinf(PI2 * 0.3f * t) * 15.f * a; yaw += 30.f * t; roll = sinf(PI2 * 0.2f * t) * 10.f; break;  // Levitate
        default: break;
        }
        o.pos[0] = x; o.pos[1] = y; o.pos[2] = z;
        o.ang[0] = fmodf(pitch, 360.f); o.ang[1] = fmodf(yaw, 360.f); o.ang[2] = fmodf(roll, 360.f);
    }

    static void __cdecl hkRunFrameForEntity(uintptr_t ent)
    {
        if (g_lockReady) GameFrame();
        oRunFrameForEntity(ent);
    }

    static bool Setup()
    {
        if (g_state >= 0) return g_state == 1;
        g_state = 0;
        EnsureLock();
        for (const Func& f : FUNCS)
            for (int i = 0; i < 8; ++i)
                if (Mem::Read<uint8_t>(f.addr + i, 0) != f.check[i])
                {
                    g_status = std::string("game version does not match (") + f.name + ")";
                    Log::Write("[EDITOR] %s", g_status.c_str());
                    return false;
                }
        void* target = (void*)0x5C4750;
        MH_STATUS s = MH_CreateHook(target, (void*)&hkRunFrameForEntity, (void**)&oRunFrameForEntity);
        if (s == MH_OK) s = MH_EnableHook(target);
        if (s != MH_OK) { g_status = std::string("hook failed: ") + MH_StatusToString(s); Log::Write("[EDITOR] %s", g_status.c_str()); return false; }
        g_state = 1;
        g_status = "ready";
        Log::Write("[EDITOR] ready (game frame hooked)");
        return true;
    }

    // -----------------------------------------------------------------
    //  Models the map has loaded
    // -----------------------------------------------------------------
    static std::vector<std::string> g_models;       // filtered, sorted
    static std::vector<std::string> g_allModels, g_bodies, g_heads;
    static std::string g_bodiesFilter = "\x01", g_headsFilter = "\x01";
    static int  g_modelsTotal = 0;
    static DWORD g_modelsTick = 0;
    static std::string g_modelsFilter = "\x01";

    static bool ReadName(uintptr_t xmodel, char* out, int size)
    {
        out[0] = 0;
        __try
        {
            const char* n = *(const char**)xmodel;
            if ((uintptr_t)n < 0x10000) return false;
            int i = 0;
            for (; i < size - 1 && n[i]; ++i) { if ((unsigned char)n[i] < 0x20 || (unsigned char)n[i] > 0x7E) return false; out[i] = n[i]; }
            out[i] = 0;
            return i > 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    void ReloadModels()
    {
        std::vector<std::string> all;
        for (int i = 1; i < MAX_MODELS; ++i)
        {
            uintptr_t m = Mem::Read<uintptr_t>(MODEL_TABLE + i * 4, 0);
            if (m < 0x10000) continue;
            char name[96];
            if (!ReadName(m, name, sizeof(name))) continue;
            if (strncmp(name, "viewmodel", 9) == 0 || strncmp(name, "viewhands", 9) == 0) continue;   // first-person arms and guns
            all.push_back(name);
        }
        g_modelsTotal = (int)all.size();
        std::sort(all.begin(), all.end());
        all.erase(std::unique(all.begin(), all.end()), all.end());
        g_allModels = all;
        auto filtered = [&all](std::string f, std::vector<std::string>& out)
        {
            for (char& c : f) c = (char)tolower((unsigned char)c);
            out.clear();
            for (const std::string& n : all)
            {
                std::string l = n;
                for (char& c : l) c = (char)tolower((unsigned char)c);
                if (f.empty() || l.find(f) != std::string::npos) out.push_back(n);
            }
        };
        filtered(g_filter, g_models);
        filtered(g_bodyFilter, g_bodies);
        filtered(g_headFilter, g_heads);
        g_modelsFilter = g_filter; g_bodiesFilter = g_bodyFilter; g_headsFilter = g_headFilter;
        g_modelsTick = GetTickCount();
    }

    static void ModelsTick()
    {
        if (g_filter != g_modelsFilter || g_bodyFilter != g_bodiesFilter || g_headFilter != g_headsFilter ||
            GetTickCount() - g_modelsTick > 3000) ReloadModels();
    }

    std::string ModelName()
    {
        if (g_models.empty()) return Esp::InMatch() ? "(no model matches the filter)" : "(start a match)";
        int i = g_cfg.model - 1;
        return i >= 0 && i < (int)g_models.size() ? g_models[i] : "(only " + std::to_string(g_models.size()) + ")";
    }

    std::string ModelCount()
    {
        return std::to_string(g_models.size()) + " shown, " + std::to_string(g_modelsTotal) + " loaded in this map";
    }

    // the map's own solid pieces (brush models), for collision 3
    std::string PieceText()
    {
        if (g_cfg.piece <= 0) return "(none)";
        // find an entity of the map that uses this piece, for its size
        int num = Mem::Read<int>(NUM_ENTITIES, 0);
        for (int n = 0; n < num && n < MAX_ENTS; ++n)
        {
            uintptr_t e = EntAddr(n);
            if (Mem::Read<uint8_t>(e + E_BMODEL, 0) != 4 || Mem::Read<uint16_t>(e + E_BRUSHMODEL, 0) != g_cfg.piece) continue;
            char t[96];
            sprintf_s(t, "piece %d: %.0f x %.0f x %.0f", g_cfg.piece, Mem::Read<float>(e + E_BOX_HALF, 0) * 2, Mem::Read<float>(e + E_BOX_HALF + 4, 0) * 2, Mem::Read<float>(e + E_BOX_HALF + 8, 0) * 2);
            return t;
        }
        return "piece " + std::to_string(g_cfg.piece) + " (size unknown - may not exist)";
    }

    static int GridUnits()
    {
        static const int units[6] = { 0, 4, 8, 16, 32, 64 };
        int i = g_cfg.grid;
        return i >= 0 && i < 6 ? units[i] : 0;
    }

    // -----------------------------------------------------------------
    //  Where you look
    // -----------------------------------------------------------------
    static bool LookPoint(float out[3], float* yawOut = nullptr, float maxDist = 0.f)
    {
        Esp::Vec3 cam = Esp::CameraPos();
        float pitch = 0, yaw = 0;
        if (!Esp::CameraAngles(pitch, yaw)) return false;
        const float d = 3.14159265f / 180.f;
        float fwd[3] = { cosf(pitch * d) * cosf(yaw * d), cosf(pitch * d) * sinf(yaw * d), -sinf(pitch * d) };
        float from[3] = { cam.x, cam.y, cam.z };
        float dist = maxDist > 0.f ? maxDist : (float)g_cfg.distance;
        if (g_cfg.placeMode == 0 && maxDist <= 0.f)
        {
            float far_[3] = { from[0] + fwd[0] * 4000.f, from[1] + fwd[1] * 4000.f, from[2] + fwd[2] * 4000.f };
            float f = Trace::Fraction(from, far_);
            if (f >= 0.f && f < 1.f) dist = 4000.f * f;
            else dist = (float)g_cfg.distance;
        }
        for (int i = 0; i < 3; ++i) out[i] = from[i] + fwd[i] * dist;
        if (GridUnits() > 0)
            for (int i = 0; i < 3; ++i) out[i] = floorf(out[i] / GridUnits() + 0.5f) * GridUnits();
        if (yawOut) *yawOut = yaw;
        return true;
    }

    static float SnapYaw(float yaw)
    {
        int step = g_cfg.rotateStep > 0 ? g_cfg.rotateStep : 15;
        return floorf(yaw / step + 0.5f) * step;
    }

    // -----------------------------------------------------------------
    //  Buttons (render thread)
    // -----------------------------------------------------------------
    void Place()
    {
        if (!Setup()) return;
        if (!Esp::InMatch()) { g_lastError = "start a match first"; return; }
        std::string name = ModelName();
        if (name.empty() || name[0] == '(') { g_lastError = "choose a model first"; return; }
        Obj o;
        float yaw = 0;
        if (!LookPoint(o.pos, &yaw)) { g_lastError = "camera not found"; return; }
        o.ang[1] = SnapYaw(yaw + 180.f);                         // faces you
        strncpy_s(o.model, name.c_str(), _TRUNCATE);
        o.coll = g_cfg.collision;
        o.size[0] = (float)g_cfg.sizeX; o.size[1] = (float)g_cfg.sizeY; o.size[2] = (float)g_cfg.sizeZ;
        o.piece = g_cfg.piece;
        Guard g;
        o.id = g_nextId++;
        g_objs.push_back(o);
        g_selected = o.id;
        g_lastError.clear();
    }

    void GrabOrRelease()
    {
        if (!g_lockReady) return;
        Guard g;
        // carrying something: put it down
        for (Obj& o : g_objs)
            if (o.carried && !o.remove) { o.carried = false; o.dirty = true; return; }
        // otherwise pick up the object closest to where you look
        Esp::Vec3 cam = Esp::CameraPos();
        float pitch = 0, yaw = 0;
        if (!Esp::CameraAngles(pitch, yaw)) return;
        const float d = 3.14159265f / 180.f;
        float fwd[3] = { cosf(pitch * d) * cosf(yaw * d), cosf(pitch * d) * sinf(yaw * d), -sinf(pitch * d) };
        Obj* best = nullptr; float bestScore = 1e9f;
        for (Obj& o : g_objs)
        {
            if (o.remove || o.dance > 0) continue;
            float c[3] = { o.pos[0] - cam.x, o.pos[1] - cam.y, o.pos[2] + o.size[2] * 0.5f - cam.z };
            float along = c[0] * fwd[0] + c[1] * fwd[1] + c[2] * fwd[2];
            if (along < 0.f || along > 3000.f) continue;
            float px = c[0] - fwd[0] * along, py = c[1] - fwd[1] * along, pz = c[2] - fwd[2] * along;
            float off = sqrtf(px * px + py * py + pz * pz);
            float reach = 24.f + (o.size[0] + o.size[1] + o.size[2]) / 6.f;
            if (off > reach) continue;
            float score = off / reach + along / 3000.f;
            if (score < bestScore) { bestScore = score; best = &o; }
        }
        if (!best) { g_lastError = "look at an object to pick it up"; return; }
        best->carried = true;
        best->dirty = true;
        g_selected = best->id;
        // carry it at the distance it is now
        float dx = best->pos[0] - cam.x, dy = best->pos[1] - cam.y, dz = best->pos[2] - cam.z;
        g_cfg.distance = (int)sqrtf(dx * dx + dy * dy + dz * dz);
        g_lastError.clear();
    }

    void DeleteSelected()
    {
        if (!g_lockReady) return;
        Guard g;
        if (Obj* o = FindObj(g_selected)) { o->remove = true; g_selected = 0; }
    }

    void Undo()
    {
        if (!g_lockReady) return;
        Guard g;
        for (auto it = g_objs.rbegin(); it != g_objs.rend(); ++it)
            if (!it->remove) { it->remove = true; if (it->id == g_selected) g_selected = 0; return; }
    }

    void DeleteAll()
    {
        if (!g_lockReady) return;
        Guard g;
        for (Obj& o : g_objs) o.remove = true;
        g_selected = 0;
    }

    void Rotate(int axis, int dir)
    {
        if (!g_lockReady) return;
        Guard g;
        Obj* o = FindObj(g_selected);
        if (!o) return;
        int step = g_cfg.rotateStep > 0 ? g_cfg.rotateStep : 15;
        int a = axis == 1 ? 0 : axis == 2 ? 2 : 1;               // our axis order: yaw, pitch, roll -> game: pitch, yaw, roll
        o->ang[a] = fmodf(o->ang[a] + (float)(dir * step) + 360.f, 360.f);
        o->dirty = true;
    }

    void Raise(int dir)
    {
        if (!g_lockReady) return;
        Guard g;
        Obj* o = FindObj(g_selected);
        if (!o) return;
        o->pos[2] += (float)dir * (GridUnits() > 0 ? GridUnits() : 8);
        o->dirty = true;
    }

    void CopySizeFromModel()
    {
        if (!g_modelBoxValid) { g_lastError = "place the model once with Collision: Model's Own, then press this"; return; }
        g_cfg.sizeX = (int)(g_modelBox[0] + 0.5f);
        g_cfg.sizeY = (int)(g_modelBox[1] + 0.5f);
        g_cfg.sizeZ = (int)(g_modelBox[2] + 0.5f);
    }


    // -----------------------------------------------------------------
    //  Dance Party buttons (render thread)
    // -----------------------------------------------------------------
    static std::string PickFrom(const std::vector<std::string>& list, int number)     // number 0 = random
    {
        if (list.empty()) return "";
        if (number <= 0 || number > (int)list.size()) return list[(size_t)(rand() % list.size())];
        return list[(size_t)number - 1];
    }

    std::string BodyName()
    {
        if (g_bodies.empty()) return Esp::InMatch() ? "(no model matches - try another filter)" : "(start a match)";
        if (g_dance.body <= 0) return "random (" + std::to_string(g_bodies.size()) + " models)";
        return g_dance.body <= (int)g_bodies.size() ? g_bodies[(size_t)g_dance.body - 1] : "(only " + std::to_string(g_bodies.size()) + ")";
    }

    std::string HeadName()
    {
        if (!g_dance.attachHead) return "(no head attached)";
        if (g_heads.empty()) return "(no head models match)";
        if (g_dance.head <= 0) return "random (" + std::to_string(g_heads.size()) + " models)";
        return g_dance.head <= (int)g_heads.size() ? g_heads[(size_t)g_dance.head - 1] : "(only " + std::to_string(g_heads.size()) + ")";
    }

    std::string DancerCount()
    {
        if (!g_lockReady) return "0";
        Guard g;
        int n = 0;
        for (const Obj& o : g_objs) if (!o.remove && o.dance > 0) ++n;
        return std::to_string(n);
    }

    static int PickLimb()                          // limbMove: 0 random, 1 none, 2.. = DanceBones move 1..
    {
        if (g_dance.limbMove == 0) return 1 + rand() % DanceBones::NumMoves();
        return g_dance.limbMove - 1;
    }

    static void AddDancer(const float pos[3], int index)
    {
        Obj o;
        std::string body = PickFrom(g_bodies, g_dance.body);
        if (body.empty()) { g_lastError = "no character model found (Body Filter)"; return; }
        strncpy_s(o.model, body.c_str(), _TRUNCATE);
        if (g_dance.attachHead && body.compare(0, 5, "body_") == 0)
        {
            std::string head = PickFrom(g_heads, g_dance.head);
            strncpy_s(o.head, head.c_str(), _TRUNCATE);
        }
        o.coll = 0;
        memcpy(o.base, pos, sizeof(o.base));
        memcpy(o.pos, pos, sizeof(o.pos));
        Esp::Vec3 cam = Esp::CameraPos();
        o.baseYaw = atan2f(cam.y - pos[1], cam.x - pos[0]) * 57.29578f;      // facing you
        o.dance = g_dance.move > 0 ? g_dance.move : 1 + rand() % NUM_DANCES;
        o.limb = PickLimb();
        o.speed = (float)(g_dance.speed < 10 ? 10 : g_dance.speed) / 100.f;
        o.phase = o.dance == 10 ? (float)index * 1.4f : (float)(rand() % 1000) / 1000.f;   // conga: one after another
        Guard g;
        o.id = g_nextId++;
        g_objs.push_back(o);
    }

    void SpawnDancer()
    {
        if (!Setup()) return;
        if (!Esp::InMatch()) { g_lastError = "start a match first"; return; }
        float p[3];
        if (!LookPoint(p)) return;
        AddDancer(p, 0);
    }

    void SpawnCrew()
    {
        if (!Setup()) return;
        if (!Esp::InMatch()) { g_lastError = "start a match first"; return; }
        float c[3];
        float yaw = 0.f;
        if (!LookPoint(c, &yaw)) return;
        int n = g_dance.crew < 1 ? 1 : g_dance.crew > 40 ? 40 : g_dance.crew;
        const float d = 3.14159265f / 180.f;
        float rx = -sinf(yaw * d), ry = cosf(yaw * d);                       // to the side of your view
        float fx = cosf(yaw * d), fy = sinf(yaw * d);
        int cols = (int)ceilf(sqrtf((float)n));
        for (int i = 0; i < n; ++i)
        {
            float p[3] = { c[0], c[1], c[2] };
            if (g_dance.formation == 0)                                       // circle
            {
                float r = n == 1 ? 0.f : 40.f + (float)n * 9.f, a = 6.2831853f * (float)i / (float)n;
                p[0] += cosf(a) * r; p[1] += sinf(a) * r;
            }
            else if (g_dance.formation == 1)                                  // line
            {
                float off = ((float)i - (float)(n - 1) * 0.5f) * 56.f;
                p[0] += rx * off; p[1] += ry * off;
            }
            else                                                              // grid
            {
                float ox = ((float)(i % cols) - (float)(cols - 1) * 0.5f) * 64.f;
                float oy = ((float)(i / cols)) * 64.f;
                p[0] += rx * ox + fx * oy; p[1] += ry * ox + fy * oy;
            }
            AddDancer(p, i);
        }
    }

    void SetAllDances(int move)                    // 0 = everyone a random move
    {
        if (!g_lockReady) return;
        Guard g;
        int i = 0;
        for (Obj& o : g_objs)
            if (!o.remove && o.dance > 0)
            {
                o.dance = move > 0 ? move : 1 + rand() % NUM_DANCES;
                o.limb = move > 0 ? PickLimb() : 1 + rand() % DanceBones::NumMoves();
                if (o.dance == 10) o.phase = (float)(i++) * 1.4f;
                o.speed = (float)(g_dance.speed < 10 ? 10 : g_dance.speed) / 100.f;
            }
    }

    void RemoveDancers()
    {
        if (!g_lockReady) return;
        Guard g;
        for (Obj& o : g_objs) if (o.dance > 0) o.remove = true;
    }

    std::string SelectedText()
    {
        if (!g_lockReady) return "(none)";
        Guard g;
        const Obj* o = FindObj(g_selected);
        if (!o) return "(none)";
        char t[200];
        sprintf_s(t, "%s%s  yaw %.0f", o->model, o->carried ? " (carried)" : "", o->ang[1]);
        return t;
    }

    static bool MapNameRaw(char* out, int size)       // SEH only
    {
        out[0] = 0;
        __try
        {
            const char* n = Dvar_GetString("mapname");
            if (!n) return false;
            int i = 0;
            for (; i < size - 1 && n[i]; ++i) out[i] = n[i];
            out[i] = 0;
            return i > 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return false; }
    }

    std::string MapName()
    {
        if (g_state == 0) return "(not available)";
        char n[128];
        return MapNameRaw(n, sizeof(n)) ? std::string(n) : std::string("(no map)");
    }

    std::string Status()
    {
        if (g_state == 0) return g_status;
        if (!g_lockReady) return "off";
        Guard g;
        if (!g_lastError.empty()) return g_lastError;
        int spawned = 0, total = 0;
        for (const Obj& o : g_objs) if (!o.remove) { ++total; if (o.ent >= 0) ++spawned; }
        return std::to_string(total) + " objects (" + std::to_string(spawned) + " in the game), " +
               std::to_string(SpaceLeft()) + " entities free";
    }

    // -----------------------------------------------------------------
    //  Saving: <folder of the DLL>\maps\<map name>.txt
    // -----------------------------------------------------------------
    static std::string LayoutPath(bool create)
    {
        char path[MAX_PATH] = "";
        HMODULE self = nullptr;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&LayoutPath, &self);
        GetModuleFileNameA(self, path, MAX_PATH);
        std::string p = path;
        size_t slash = p.find_last_of("\\/");
        if (slash != std::string::npos) p.resize(slash + 1);
        p += "maps\\";
        if (create) CreateDirectoryA(p.c_str(), nullptr);
        std::string map = MapName();
        for (char& c : map) if (!isalnum((unsigned char)c) && c != '_' && c != '-') c = '_';
        return p + map + ".txt";
    }

    void Save()
    {
        if (!g_lockReady) { g_lastError = "nothing to save"; return; }
        std::string path = LayoutPath(true);
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "w") != 0 || !f) { g_lastError = "could not write " + path; return; }
        fprintf(f, "# MW3 mod menu - map layout for %s\n# model x y z pitch yaw roll collision sizeX sizeY sizeZ piece\n", MapName().c_str());
        int n = 0;
        {
            Guard g;
            for (const Obj& o : g_objs)
            {
                if (o.remove || o.dance > 0) continue;              // dancers are not part of the layout
                fprintf(f, "%s %.2f %.2f %.2f %.1f %.1f %.1f %d %.0f %.0f %.0f %d\n", o.model, o.pos[0], o.pos[1], o.pos[2],
                        o.ang[0], o.ang[1], o.ang[2], o.coll, o.size[0], o.size[1], o.size[2], o.piece);
                ++n;
            }
        }
        fclose(f);
        g_lastError = "saved " + std::to_string(n) + " objects";
        Log::Write("[EDITOR] saved %d objects to %s", n, path.c_str());
    }

    void Load()
    {
        if (!Setup()) return;
        std::string path = LayoutPath(false);
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "r") != 0 || !f) { g_lastError = "no saved layout for " + MapName(); return; }
        std::vector<Obj> loaded;
        char line[512];
        while (fgets(line, sizeof(line), f))
        {
            if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
            Obj o;
            int n = sscanf_s(line, "%95s %f %f %f %f %f %f %d %f %f %f %d", o.model, (unsigned)sizeof(o.model),
                             &o.pos[0], &o.pos[1], &o.pos[2], &o.ang[0], &o.ang[1], &o.ang[2], &o.coll,
                             &o.size[0], &o.size[1], &o.size[2], &o.piece);
            if (n >= 7) loaded.push_back(o);
        }
        fclose(f);
        Guard g;
        for (Obj& o : g_objs) o.remove = true;                   // replace what is there
        for (Obj& o : loaded) { o.id = g_nextId++; g_objs.push_back(o); }
        g_selected = 0;
        g_lastError = "loaded " + std::to_string(loaded.size()) + " objects";
        Log::Write("[EDITOR] loaded %d objects from %s", (int)loaded.size(), path.c_str());
    }

    // -----------------------------------------------------------------
    //  Every frame (render thread)
    // -----------------------------------------------------------------
    static void DrawBox(const float pos[3], const float half[3], float midZ, D3DCOLOR c, float thick)
    {
        float corner[8][3];
        for (int i = 0; i < 8; ++i)
        {
            corner[i][0] = pos[0] + ((i & 1) ? half[0] : -half[0]);
            corner[i][1] = pos[1] + ((i & 2) ? half[1] : -half[1]);
            corner[i][2] = pos[2] + midZ + ((i & 4) ? half[2] : -half[2]);
        }
        float sx[8], sy[8]; bool ok[8];
        for (int i = 0; i < 8; ++i) ok[i] = Esp::WorldToScreen({ corner[i][0], corner[i][1], corner[i][2] }, sx[i], sy[i]);
        static const int edges[12][2] = { {0,1},{2,3},{4,5},{6,7},{0,2},{1,3},{4,6},{5,7},{0,4},{1,5},{2,6},{3,7} };
        for (const auto& e : edges)
            if (ok[e[0]] && ok[e[1]]) Menu::DrawLine(sx[e[0]], sy[e[0]], sx[e[1]], sy[e[1]], thick, c);
    }

    static bool KeyPressed(int vk)
    {
        static bool down[256] = {};
        bool now = (GetAsyncKeyState(vk) & 0x8000) != 0;
        bool pressed = now && !down[vk];
        down[vk] = now;
        return pressed;
    }

    static bool GameInFront()
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        return pid == GetCurrentProcessId();
    }

    // a flashing disco floor under the dancers
    static void DrawDanceFloor()
    {
        if (!g_dance.floor) return;
        float lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f };
        int n = 0;
        {
            Guard g;
            for (const Obj& o : g_objs)
            {
                if (o.remove || o.dance <= 0) continue;
                for (int i = 0; i < 3; ++i) { lo[i] = fminf(lo[i], o.base[i]); hi[i] = fmaxf(hi[i], o.base[i]); }
                ++n;
            }
        }
        if (!n) return;
        const float tile = 48.f, margin = 96.f;
        float x0 = floorf((lo[0] - margin) / tile) * tile, y0 = floorf((lo[1] - margin) / tile) * tile;
        int nx = (int)((hi[0] + margin - x0) / tile) + 1, ny = (int)((hi[1] + margin - y0) / tile) + 1;
        if (nx > 24) nx = 24;
        if (ny > 24) ny = 24;
        float z = lo[2] + 1.f;
        int beat = (int)((float)GetTickCount() * 0.001f * 2.f);                   // changes twice a second
        float pulse = (float)g_beatMilli / 1000.f;
        int alpha = (int)(70.f + 50.f * (pulse > 2.f ? 1.f : pulse * 0.5f));
        static const D3DCOLOR cols[6] = { 0xFF2050, 0xFFC020, 0x30E060, 0x20B0FF, 0xA040FF, 0xFF60C0 };
        for (int ix = 0; ix < nx; ++ix)
            for (int iy = 0; iy < ny; ++iy)
            {
                float cx = x0 + ix * tile, cy = y0 + iy * tile;
                float sx[4], sy[4];
                const float corner[4][2] = { { cx + 2, cy + 2 }, { cx + tile - 2, cy + 2 }, { cx + tile - 2, cy + tile - 2 }, { cx + 2, cy + tile - 2 } };
                bool ok = true;
                for (int k = 0; k < 4 && ok; ++k) ok = Esp::WorldToScreen({ corner[k][0], corner[k][1], z }, sx[k], sy[k]);
                if (!ok) continue;
                D3DCOLOR c = cols[(ix * 3 + iy * 5 + beat) % 6] | ((D3DCOLOR)alpha << 24);
                Menu::DrawTriangle(sx[0], sy[0], sx[1], sy[1], sx[2], sy[2], c);
                Menu::DrawTriangle(sx[0], sy[0], sx[2], sy[2], sx[3], sy[3], c);
            }
    }

    void Tick(bool inMatch)
    {
        static bool wasInMatch = false;
        static std::string lastMap;
        EnsureLock();

        if (inMatch && !wasInMatch)                    // a map has (re)started
        {
            InterlockedExchange(&g_levelChanged, 1);
            std::string map = MapName();
            if (map != lastMap)
            {
                lastMap = map;
                { Guard g; g_objs.clear(); g_selected = 0; }          // another map: other layout
                if (g_cfg.autoLoad)
                {
                    FILE* f = nullptr;
                    if (fopen_s(&f, LayoutPath(false).c_str(), "r") == 0 && f) { fclose(f); Load(); }
                }
            }
        }
        wasInMatch = inMatch;
        if (!inMatch) return;

        bool haveObjects;
        { Guard g; haveObjects = !g_objs.empty(); }
        if (haveObjects) Setup();                      // a loaded layout needs the game hook too
        ModelsTick();

        // dancers move with your music: the bass makes them jump higher
        {
            static float amp = 1.f;
            float target = 1.f;
            float bands[Music::VIS_BANDS], level = 0.f;
            if (g_dance.musicSync && Music::GetVisData(bands, nullptr, &level))
                target = 0.4f + 2.0f * (bands[1] + bands[2] + bands[3] + bands[4]) * 0.25f;
            amp += (target - amp) * 0.25f;
            InterlockedExchange(&g_beatMilli, (LONG)(amp * 1000.f));
            DanceBones::SetStrength(amp);
        }
        // arms and legs of the dancers (dancebones.cpp turns the bones while the game builds the pose)
        {
            DanceBones::Slot slots[48];
            int n = 0;
            {
                Guard g;
                for (const Obj& o : g_objs)
                    if (!o.remove && o.dance > 0 && o.limb > 0 && o.ent >= 0 && n < 48)
                        slots[n++] = { o.ent, o.limb, o.phase * 3.f, o.speed };
            }
            DanceBones::SetDancers(slots, n);               // DanceBones::Tick (features.cpp) publishes them
        }
        DrawDanceFloor();
        if (!g_cfg.enabled) return;
        if (!Setup()) return;

        // hotkeys (number pad), only while playing - not while the menu is open
        if (GameInFront() && !Menu::IsOpen())
        {
            if (KeyPressed(VK_NUMPAD0)) Place();
            if (KeyPressed(VK_NUMPAD5)) GrabOrRelease();
            if (KeyPressed(VK_NUMPAD4)) Rotate(0, -1);
            if (KeyPressed(VK_NUMPAD6)) Rotate(0, +1);
            if (KeyPressed(VK_NUMPAD8)) Raise(+1);
            if (KeyPressed(VK_NUMPAD2)) Raise(-1);
            if (KeyPressed(VK_NUMPAD7)) g_cfg.model = g_cfg.model > 1 ? g_cfg.model - 1 : (int)g_models.size();
            if (KeyPressed(VK_NUMPAD9)) g_cfg.model = g_cfg.model < (int)g_models.size() ? g_cfg.model + 1 : 1;
            if (KeyPressed(VK_NUMPAD1)) Undo();
            if (KeyPressed(VK_NUMPAD3) || KeyPressed(VK_DELETE)) DeleteSelected();
            if (KeyPressed(VK_ADD)) g_cfg.distance += 25;
            if (KeyPressed(VK_SUBTRACT) && g_cfg.distance > 50) g_cfg.distance -= 25;
        }

        // the carried object follows where you look
        float look[3];
        bool haveLook = LookPoint(look, nullptr, 0.f);
        {
            Guard g;
            for (Obj& o : g_objs)
            {
                if (!o.carried || o.remove) continue;
                float p[3];
                if (!LookPoint(p, nullptr, (float)g_cfg.distance)) break;
                if (fabsf(p[0] - o.pos[0]) + fabsf(p[1] - o.pos[1]) + fabsf(p[2] - o.pos[2]) > 0.5f)
                {
                    memcpy(o.pos, p, sizeof(p));
                    o.dirty = true;
                }
            }
        }

        // boxes
        if (g_cfg.showBoxes)
        {
            Guard g;
            for (const Obj& o : g_objs)
            {
                if (o.remove || o.dance > 0) continue;
                float half[3];
                RotatedHalf(o, half);
                D3DCOLOR c = o.carried ? D3DCOLOR_ARGB(255, 60, 220, 255) : o.id == g_selected ? D3DCOLOR_ARGB(255, 255, 220, 60)
                           : o.coll == 1 ? D3DCOLOR_ARGB(140, 255, 255, 255) : D3DCOLOR_ARGB(90, 180, 180, 180);
                DrawBox(o.pos, half, half[2], c, o.id == g_selected ? 2.f : 1.f);
            }
        }
        // where the next object would go
        if (haveLook)
        {
            Obj preview;
            preview.size[0] = (float)g_cfg.sizeX; preview.size[1] = (float)g_cfg.sizeY; preview.size[2] = (float)g_cfg.sizeZ;
            float pitch = 0, yaw = 0;
            Esp::CameraAngles(pitch, yaw);
            preview.ang[1] = SnapYaw(yaw + 180.f);
            float half[3];
            RotatedHalf(preview, half);
            DrawBox(look, half, half[2], D3DCOLOR_ARGB(170, 120, 255, 120), 1.f);
            float sx, sy;
            if (Esp::WorldToScreen({ look[0], look[1], look[2] }, sx, sy))
                Menu::DrawRect(sx - 3, sy - 3, 6, 6, D3DCOLOR_ARGB(230, 120, 255, 120));
        }

        // help text
        float H = (float)Menu::ScreenHeight();
        std::string l1 = "MAP EDITOR  |  " + ModelName() + "  |  " + Status();
        std::string l2 = "NUM0 place   NUM5 pick up / put down   NUM4/6 rotate   NUM8/2 up/down   NUM7/9 model   NUM1 undo   NUM3 delete   +/- distance";
        Menu::DrawRect(8, H - 52, Menu::TextWidth(l2) + 16, 44, D3DCOLOR_ARGB(150, 0, 0, 0));
        Menu::DrawString(l1, 16, H - 48, D3DCOLOR_ARGB(255, 120, 255, 120));
        Menu::DrawString(l2, 16, H - 28, D3DCOLOR_ARGB(255, 220, 220, 220));
    }

    void Shutdown()
    {
        // the hook goes with Hooks::Cleanup (MH_DisableHook all); the objects stay in the
        // game until the map ends - nothing to free here
        if (g_lockReady) { Guard g; for (Obj& o : g_objs) o.carried = false; }
    }
}
