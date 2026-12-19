// =====================================================================
//  Hits - see hits.h
// =====================================================================

#include "pch.h"
#include "hits.h"
#include "esp.h"
#include "menu.h"
#include "sounds.h"
#include "memory.h"
#include <cmath>

namespace Hits
{
    static Settings g_cfg;
    Settings& Config() { return g_cfg; }

    struct Seen { int hp; float x, y, z; bool vehicle; };   // hp 0 = not tracked
    static Seen g_seen[2048];

    struct Number { Esp::Vec3 pos; int damage; bool kill; DWORD tick; float side; };
    static Number g_numbers[48];
    static int    g_numCount = 0;

    static int   g_hits = 0;
    static long long g_damage = 0;
    static DWORD g_lastSound = 0;

    void Stop() { memset(g_seen, 0, sizeof(g_seen)); g_numCount = 0; }
    std::string Status() { return std::to_string(g_hits) + " hits, " + std::to_string(g_damage) + " damage"; }

    static void Hit(const Seen& s, int damage, bool kill)
    {
        if (damage <= 0) return;
        if (g_cfg.onlyMine && Sounds::ShotAgeMs() > 400) return;      // someone else's hit
        ++g_hits; g_damage += damage;
        DWORD now = GetTickCount();

        if (g_cfg.sound && now - g_lastSound >= 40)                   // a shotgun: one sound, not eight
        {
            g_lastSound = now;
            Sounds::PlayHit(g_cfg.soundNumber, g_cfg.volume);
        }
        if (g_cfg.numbers)
        {
            if (g_numCount >= 48) { memmove(g_numbers, g_numbers + 1, sizeof(Number) * 47); g_numCount = 47; }
            Number& n = g_numbers[g_numCount++];
            n.pos = { s.x, s.y, s.z };
            n.damage = damage; n.kill = kill; n.tick = now;
            n.side = (float)((rand() % 41) - 20);                     // a little to the left / right, so they do not stack
        }
    }

    static void DrawNumbers()
    {
        DWORD now = GetTickCount();
        DWORD life = (DWORD)(g_cfg.numberMs < 200 ? 200 : g_cfg.numberMs);
        int keep = 0;
        for (int i = 0; i < g_numCount; ++i)
        {
            const Number n = g_numbers[i];
            DWORD age = now - n.tick;
            if (age >= life) continue;
            g_numbers[keep++] = n;

            float t = (float)age / (float)life;                       // 0 .. 1
            float x, y;
            if (!Esp::WorldToScreen(n.pos, x, y)) continue;
            y -= 10.f + 60.f * (1.f - (1.f - t) * (1.f - t));         // rises quickly, then slows down
            x += n.side;
            float fade = t < 0.6f ? 1.f : (1.f - t) / 0.4f;
            DWORD alpha = (DWORD)(255.f * fade);
            if (alpha < 8) continue;

            std::string text = std::to_string(n.damage);
            D3DCOLOR base = Esp::PaletteColor(n.kill ? g_cfg.colorKill : g_cfg.colorNumber);
            D3DCOLOR col  = (base & 0x00FFFFFF) | (alpha << 24);
            float w = Menu::TextWidth(text);
            Menu::DrawString(text, x - w * 0.5f + 1.f, y + 1.f, D3DCOLOR_ARGB(alpha * 3 / 4, 0, 0, 0));   // shadow
            Menu::DrawString(text, x - w * 0.5f, y, col);
        }
        g_numCount = keep;
    }

    void Tick()
    {
        // "Hit Sounds" and "Damage Numbers" both call this; do the work once per frame
        static unsigned lastFrame = 0xFFFFFFFF;
        unsigned frame = Menu::FrameNumber();
        if (frame == lastFrame) return;
        lastFrame = frame;
        if (!g_cfg.sound && !g_cfg.numbers) return;

        Sounds::ReadyForHits();
        if (!Esp::Update()) { DrawNumbers(); return; }

        // 1. enemies that are in view right now
        static unsigned char now[2048];
        memset(now, 0, sizeof(now));
        int count = Esp::TargetCount();
        for (int i = 0; i < count; ++i)
        {
            const Esp::Target& t = Esp::GetTarget(i);
            if (t.ally || t.object || t.entNum < 1 || t.entNum >= 2048) continue;
            now[t.entNum] = 1;
            Seen& s = g_seen[t.entNum];
            if (s.hp > 0 && t.hp < s.hp) Hit(s, s.hp - t.hp, false);
            s.hp = t.hp;
            s.x = t.feet.x; s.y = t.feet.y; s.z = t.feet.z + t.height;     // numbers start at the head
            s.vehicle = t.vehicle;
        }
        // 2. enemies that were there a frame ago and are gone: killed (or removed)
        for (int ent = 1; ent < 2048; ++ent)
        {
            Seen& s = g_seen[ent];
            if (s.hp <= 0 || now[ent]) continue;
            uintptr_t e = Esp::EntityAddress(ent);
            int hp = e ? Mem::Read<int>(e + 0x150, 0) : 0;
            if (s.vehicle) hp -= 20000;                                    // helicopters: see esp.cpp
            if (hp <= 0) Hit(s, s.hp, true);                               // the rest of its health was the last hit
            s.hp = 0;
        }
        DrawNumbers();
    }
}
