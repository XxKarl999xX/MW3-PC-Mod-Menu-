// =====================================================================
//  Bot control - see botctl.h
// =====================================================================

#include "pch.h"
#include "botctl.h"
#include "esp.h"
#include "trace.h"
#include "menu.h"
#include "memory.h"
#include "log.h"
#include <cmath>

namespace BotCtl
{
    static Settings g_cfg;
    Settings& Config() { return g_cfg; }

    const std::vector<std::string> KEY_NAMES = { "Mouse 4", "Mouse 5", "Middle Mouse", "Left Alt", "Caps Lock", "F5", "F6", "F7" };
    static const int KEY_CODES[] = { 0x05, 0x06, 0x04, 0xA4, 0x14, 0x74, 0x75, 0x76 };

    constexpr int   ENT_SIZE = 0x270, ENT_POS = 0x1C, ENT_HEALTH = 0x150, MAX_ENTS = 2048;
    constexpr int   MAX_COPIES = 10;
    constexpr float RAD2DEG = 57.2957795f;

    struct Copies { int n; uintptr_t addr[MAX_COPIES]; };
    static Copies g_copies[MAX_ENTS];                 // n == 0: not looked up yet
    static bool   g_frozen[MAX_ENTS];
    static float  g_frozenPos[MAX_ENTS][3];
    static int    g_held = -1;                        // entity being carried (forge), -1 = none
    static float  g_heldDist = 200.f;
    static std::string g_status = "off";

    std::string Status() { return g_status; }

    // ---- protected memory access ----
    static bool ReadVec(uintptr_t a, float out[3])
    {
        __try { memcpy(out, (const void*)a, 12); return out[0] == out[0]; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    static bool WriteVec(uintptr_t a, const float v[3])
    {
        __try { memcpy((void*)a, v, 12); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    // Look for the 3 floats `o` inside [base, base+size). Adds every match to c.
    static void ScanFor(uintptr_t base, int size, const float o[3], Copies& c, uintptr_t skip)
    {
        __try
        {
            for (int off = 0; off + 12 <= size && c.n < MAX_COPIES; off += 4)
            {
                const float* f = (const float*)(base + off);
                if (f[0] == o[0] && f[1] == o[1] && f[2] == o[2] && base + off != skip)
                    c.addr[c.n++] = base + off;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    // Find every copy of the bot's position: in the entity itself and in the
    // AI data it points to.
    static void FindCopies(int ent)
    {
        Copies& c = g_copies[ent];
        c.n = 0;
        uintptr_t e = Esp::EntityAddress(ent);
        float o[3];
        if (!e || !ReadVec(e + ENT_POS, o) || (o[0] == 0.f && o[1] == 0.f && o[2] == 0.f)) return;
        c.addr[c.n++] = e + ENT_POS;
        ScanFor(e, ENT_SIZE, o, c, e + ENT_POS);
        for (int off = 0; off < ENT_SIZE && c.n < MAX_COPIES; off += 4)
        {
            uintptr_t p = Mem::Read<uint32_t>(e + off, 0);
            if (p < 0x10000 || p >= 0x7FFF0000 || (p & 3)) continue;
            if (p >= e && p < e + ENT_SIZE) continue;
            ScanFor(p, 0x800, o, c, 0);
        }
        static int8_t logged[MAX_ENTS];
        if (logged[ent] != c.n) { logged[ent] = (int8_t)c.n; Log::Write("[BOTS] entity #%d: %d copies of its position found", ent, c.n); }
    }

    // Move a bot: write the new position to every copy that still belongs to it.
    static void Move(int ent, const float pos[3])
    {
        if (ent <= 0 || ent >= MAX_ENTS) return;
        uintptr_t e = Esp::EntityAddress(ent);
        float now[3];
        if (!e || !ReadVec(e + ENT_POS, now)) return;
        // look again now and then while only the entity's own copy is known
        // (a new bot in a reused slot, or the first look was at a bad moment)
        static uint8_t retry[MAX_ENTS];
        if (g_copies[ent].n == 0 || (g_copies[ent].n == 1 && ++retry[ent] >= 60)) { retry[ent] = 0; FindCopies(ent); }
        Copies& c = g_copies[ent];
        for (int i = 0; i < c.n; ++i)
        {
            // a copy that no longer holds roughly this bot's position has been
            // reused by the game for something else - never write there
            float cur[3];
            if (!ReadVec(c.addr[i], cur) ||
                fabsf(cur[0] - now[0]) > 80.f || fabsf(cur[1] - now[1]) > 80.f || fabsf(cur[2] - now[2]) > 80.f)
            {
                if (i == 0) { c.n = 0; return; }
                c.addr[i] = c.addr[--c.n]; --i;
                continue;
            }
        }
        for (int i = 0; i < c.n; ++i) WriteVec(c.addr[i], pos);
    }

    static bool Pressed(int listIndex, bool& was)
    {
        int n = (int)(sizeof(KEY_CODES) / sizeof(KEY_CODES[0]));
        if (listIndex < 0 || listIndex >= n) return false;
        bool down = (GetAsyncKeyState(KEY_CODES[listIndex]) & 0x8000) != 0;
        bool hit = down && !was;
        was = down;
        return hit;
    }

    void Hold(int entNum, const float pos[3]) { Move(entNum, pos); }

    void Stop()
    {
        g_held = -1;
        for (int i = 0; i < MAX_ENTS; ++i) { g_frozen[i] = false; g_copies[i].n = 0; }
        g_status = "off";
    }

    void Tick()
    {
        if (!Esp::Update()) { g_status = "not in a match"; g_held = -1; return; }

        Esp::Vec3 cam = Esp::CameraPos();
        float pitch = 0.f, yaw = 0.f;
        if (!Esp::CameraAngles(pitch, yaw)) return;
        float cp = cosf(pitch / RAD2DEG), sp = sinf(pitch / RAD2DEG);
        float fwd[3] = { cp * cosf(yaw / RAD2DEG), cp * sinf(yaw / RAD2DEG), -sp };

        // The enemy closest to the crosshair (within 20 degrees), and whether
        // the carried bot is still alive
        int look = -1; float bestAng = 20.f; bool heldAlive = false;
        for (int i = 0; i < Esp::TargetCount(); ++i)
        {
            const Esp::Target& t = Esp::GetTarget(i);
            if (t.ally || t.vehicle || t.object) continue;
            if (t.entNum == g_held) heldAlive = true;
            float dx = t.feet.x - cam.x, dy = t.feet.y - cam.y, dz = t.feet.z + t.height * 0.5f - cam.z;
            float len = sqrtf(dx * dx + dy * dy + dz * dz);
            if (len < 1.f) continue;
            float dot = (dx * fwd[0] + dy * fwd[1] + dz * fwd[2]) / len;
            float ang = acosf(dot > 1.f ? 1.f : (dot < -1.f ? -1.f : dot)) * RAD2DEG;
            if (ang < bestAng) { bestAng = ang; look = i; }
        }
        if (g_held >= 0 && !heldAlive) g_held = -1;

        // ---- Forge: press once to pick up the bot you look at, again to drop it ----
        static bool forgeWas = false, tpWas = false;
        if (!g_cfg.forge && g_held >= 0) { Log::Write("[BOTS] dropped #%d (forge turned off)", g_held); g_held = -1; }
        if (Pressed(g_cfg.forgeKey, forgeWas) && g_cfg.forge)
        {
            if (g_held >= 0)
            {
                Log::Write("[BOTS] dropped #%d", g_held);
                g_held = -1;
            }
            else if (look >= 0)
            {
                const Esp::Target& t = Esp::GetTarget(look);
                g_held = t.entNum;
                g_heldDist = t.meters / 0.0254f;
                if (g_heldDist < 80.f) g_heldDist = 80.f;
                if (g_heldDist > 800.f) g_heldDist = 800.f;
                g_copies[g_held].n = 0;
                Log::Write("[BOTS] picked up #%d (%s)", g_held, t.type);
            }
        }
        if (g_held >= 0)
        {
            float d = g_cfg.forgeDistance > 0 ? g_cfg.forgeDistance / 0.0254f : g_heldDist;
            // the bot's feet go 35 units below the crosshair point, so its body is centred on it
            float pos[3] = { cam.x + fwd[0] * d, cam.y + fwd[1] * d, cam.z + fwd[2] * d - 35.f };
            Move(g_held, pos);
            if (g_frozen[g_held]) { g_frozenPos[g_held][0] = pos[0]; g_frozenPos[g_held][1] = pos[1]; g_frozenPos[g_held][2] = pos[2]; }
        }

        // ---- Teleport to the crosshair ----
        if (Pressed(g_cfg.teleportKey, tpWas) && g_cfg.teleport)
        {
            // where the crosshair hits the world (up to 100 m), a little in front of the surface
            float range = 4000.f;
            float from[3] = { cam.x, cam.y, cam.z };
            float to[3]   = { cam.x + fwd[0] * range, cam.y + fwd[1] * range, cam.z + fwd[2] * range };
            float frac = Trace::Fraction(from, to);
            if (frac < 0.f || frac > 1.f) frac = 300.f / range;          // trace not available: 7.5 m ahead
            float dist = range * frac - 40.f; if (dist < 60.f) dist = 60.f;
            float base[3] = { cam.x + fwd[0] * dist, cam.y + fwd[1] * dist, cam.z + fwd[2] * dist };
            int moved = 0;
            for (int i = 0; i < Esp::TargetCount(); ++i)
            {
                const Esp::Target& t = Esp::GetTarget(i);
                if (t.ally || t.vehicle || t.object) continue;
                if (g_cfg.teleportMode == 0 && i != look) continue;
                // several bots: put them on a small ring so they don't stack
                float a = moved * 0.9f, r = g_cfg.teleportMode == 0 ? 0.f : 30.f + moved * 4.f;
                float pos[3] = { base[0] + cosf(a) * r, base[1] + sinf(a) * r, base[2] };
                Move(t.entNum, pos);
                if (g_frozen[t.entNum]) { g_frozenPos[t.entNum][0] = pos[0]; g_frozenPos[t.entNum][1] = pos[1]; g_frozenPos[t.entNum][2] = pos[2]; }
                ++moved;
            }
            Log::Write("[BOTS] teleported %d bot(s) to the crosshair", moved);
        }

        // ---- Freeze / low health ----
        int frozen = 0;
        for (int i = 0; i < Esp::TargetCount(); ++i)
        {
            const Esp::Target& t = Esp::GetTarget(i);
            if (t.ally || t.entNum <= 0 || t.entNum >= MAX_ENTS) continue;
            int n = t.entNum;
            if (t.vehicle)
            {
                // Helicopters: the game counts 20000 of their health as a buffer and
                // treats them as destroyed below it, so "1 HP" is 20001. Never frozen / moved.
                if (g_cfg.lowHealth && t.hp > 1) Mem::Write<int>(Esp::EntityAddress(n) + ENT_HEALTH, 20001);
                continue;
            }
            if (g_cfg.freeze)
            {
                // a different bot now uses this slot (the old one died): freeze it where IT is
                if (g_frozen[n] && n != g_held &&
                    (fabsf(t.feet.x - g_frozenPos[n][0]) > 200.f || fabsf(t.feet.y - g_frozenPos[n][1]) > 200.f ||
                     fabsf(t.feet.z - g_frozenPos[n][2]) > 200.f))
                { g_frozen[n] = false; g_copies[n].n = 0; }
                if (!g_frozen[n])
                {
                    g_frozen[n] = true;
                    g_frozenPos[n][0] = t.feet.x; g_frozenPos[n][1] = t.feet.y; g_frozenPos[n][2] = t.feet.z;
                }
                if (n != g_held) Move(n, g_frozenPos[n]);
                ++frozen;
            }
            else g_frozen[n] = false;

            if (g_cfg.lowHealth && t.hp > 1)
                Mem::Write<int>(Esp::EntityAddress(n) + ENT_HEALTH, 1);
        }

        g_status = g_held >= 0 ? "carrying #" + std::to_string(g_held)
                 : (look >= 0 ? "looking at " + std::string(Esp::GetTarget(look).type) : "no bot in view");
        if (frozen) g_status += " | " + std::to_string(frozen) + " frozen";
    }
}
