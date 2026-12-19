// =====================================================================
//  funfx.cpp - see funfx.h
// =====================================================================
#include "pch.h"
#include "funfx.h"
#include "piano.h"
#include "bighead.h"
#include "trace.h"
#include "sounds.h"
#include "esp.h"
#include "menu.h"
#include "memory.h"
#include "log.h"
#include <cmath>
#include <cstring>

namespace FunFx
{
    static Settings g_cfg;
    Settings& Config() { return g_cfg; }

    static bool g_rhythmOn = false, g_choirOn = false, g_squashOn = false;
    static void Audio() { Piano::KeepAudio(g_rhythmOn || g_choirOn); }

    // -----------------------------------------------------------------
    //  Who got hurt / killed this frame (enemies only)
    // -----------------------------------------------------------------
    struct Ev { int ent; int damage; bool kill; Esp::Vec3 pos; };
    static Ev  g_events[64];
    static int g_numEvents = 0;
    static int g_lastHp[2048];

    static void Track()
    {
        static unsigned last = 0xFFFFFFFF;
        unsigned frame = Menu::FrameNumber();
        if (frame == last) return;
        last = frame;
        g_numEvents = 0;
        Sounds::ReadyForHits();                                      // the shot hook: when did you fire
        if (!Esp::Update()) return;
        static unsigned char seen[2048];
        memset(seen, 0, sizeof(seen));
        for (int i = 0; i < Esp::TargetCount(); ++i)
        {
            const Esp::Target& t = Esp::GetTarget(i);
            if (t.ally || t.object || t.vehicle || t.entNum < 1 || t.entNum >= 2048) continue;
            seen[t.entNum] = 1;
            int& last = g_lastHp[t.entNum];
            if (last > 0 && t.hp < last && g_numEvents < 64)
                g_events[g_numEvents++] = { t.entNum, last - t.hp, t.hp <= 0, { t.feet.x, t.feet.y, t.feet.z + t.height } };
            last = t.hp;
        }
        for (int ent = 1; ent < 2048; ++ent)                         // gone from the list: dead?
        {
            if (g_lastHp[ent] <= 0 || seen[ent]) continue;
            uintptr_t e = Esp::EntityAddress(ent);
            int hp = e ? Mem::Read<int>(e + 0x150, 0) : 0;
            if (hp <= 0 && g_numEvents < 64) g_events[g_numEvents++] = { ent, g_lastHp[ent], true, { 0, 0, 0 } };
            g_lastHp[ent] = 0;
        }
    }

    static bool Mine() { return Sounds::ShotAgeMs() < 600; }

    // -----------------------------------------------------------------
    //  Rhythm combat
    // -----------------------------------------------------------------
    static volatile LONG g_combo = 0, g_perfect = 0, g_shots = 0;
    static long long g_lastBeatCounted = -1000;
    static volatile LONG g_judge = 0;                // 1 perfect, 2 off beat
    static volatile DWORD g_judgeAt = 0;
    static volatile LONG g_judgeMult = 100;
    static bool g_prevDrums = false, g_prevMetro = false, g_backingSet = false;

    // asked by the bullet hook for every shot you fire (game thread)
    static float ShotDamage()
    {
        Piano::Transport t = Piano::GetTransport();
        if (!t.running || t.bpm <= 0) return 1.f;
        double ph = t.beat - floor(t.beat);
        double dist = ph < 0.5 ? ph : 1.0 - ph;                      // distance to the nearest beat, in beats
        double win = (double)(g_cfg.window < 3 ? 3 : g_cfg.window > 45 ? 45 : g_cfg.window) / 100.0;
        // the sound reaches you a little later than the clock says: about one audio buffer
        InterlockedIncrement(&g_shots);
        long long beat = (long long)floor(t.beat + 0.5);
        if (dist <= win)
        {
            if (beat != g_lastBeatCounted) { g_lastBeatCounted = beat; InterlockedIncrement(&g_combo); InterlockedIncrement(&g_perfect); }
            float m = (float)g_cfg.multiplier / 100.f;
            if (g_cfg.combo) { float c = 1.f + 0.25f * (float)(g_combo / 4); m *= c > 2.f ? 2.f : c; }
            InterlockedExchange(&g_judge, 1); g_judgeAt = GetTickCount(); InterlockedExchange(&g_judgeMult, (LONG)(m * 100.f));
            return m;
        }
        if (beat != g_lastBeatCounted) InterlockedExchange(&g_combo, 0);
        InterlockedExchange(&g_judge, 2); g_judgeAt = GetTickCount();
        return g_cfg.offPenalty ? 0.5f : 1.f;
    }

    static void Ring(float cx, float cy, float r, float thick, D3DCOLOR c, int seg = 40)
    {
        for (int i = 0; i < seg; ++i)
        {
            float a0 = 6.2831853f * i / seg, a1 = 6.2831853f * (i + 1) / seg;
            Menu::DrawLine(cx + cosf(a0) * r, cy + sinf(a0) * r, cx + cosf(a1) * r, cy + sinf(a1) * r, thick, c);
        }
    }

    void RhythmTick()
    {
        Piano::Settings& p = Piano::Config();
        if (!g_rhythmOn)
        {
            g_rhythmOn = true;
            g_prevDrums = p.drums; g_prevMetro = p.metronome; g_backingSet = true;
            if (!Trace::SetShotDamage(&ShotDamage)) Log::Write("[FUN] rhythm combat: shot damage cannot be changed in this game version");
            InterlockedExchange(&g_combo, 0);
        }
        if (g_cfg.backing == 0) p.drums = true;
        else if (g_cfg.backing == 1) p.metronome = true;
        Audio();

        Piano::Transport t = Piano::GetTransport();
        double ph = t.running ? t.beat - floor(t.beat) : 0.0;
        // enemies swell on the beat and shrink back
        BigHead::SetPulse(t.running ? (float)g_cfg.pulse / 100.f * expf(-(float)ph * 7.f) : 0.f);

        if (!g_cfg.ring || !Esp::InMatch()) return;
        float cx, cy;
        Esp::ScreenCenter(cx, cy);
        float u = (float)Menu::ScreenHeight() / 1080.f;
        float target = 26.f * u;
        float win = (float)g_cfg.window / 100.f;
        // the ring closes in on the target circle and hits it on the beat
        float r = target * (1.f + 2.2f * (float)(1.0 - ph));
        bool hot = ph < win || ph > 1.0 - win;
        Ring(cx, cy, target, 2.f * u, hot ? D3DCOLOR_ARGB(230, 255, 210, 60) : D3DCOLOR_ARGB(120, 255, 255, 255));
        if (t.running) Ring(cx, cy, r, 2.f * u, D3DCOLOR_ARGB((int)(80 + 150 * (1.0 - ph)), 255, 120, 40));
        // what the last shot was
        DWORD age = GetTickCount() - g_judgeAt;
        if (g_judge && age < 600)
        {
            float a = 1.f - (float)age / 600.f;
            char txt[48];
            if (g_judge == 1) sprintf_s(txt, "PERFECT x%.2g", (float)g_judgeMult / 100.f);
            else sprintf_s(txt, "%s", g_cfg.offPenalty ? "OFF BEAT x0.5" : "off beat");
            D3DCOLOR c = g_judge == 1 ? D3DCOLOR_ARGB((int)(255 * a), 255, 220, 60) : D3DCOLOR_ARGB((int)(200 * a), 200, 200, 200);
            float w = Menu::TextWidth(txt);
            Menu::DrawString(txt, cx - w * 0.5f, cy + target + 14.f * u - (1.f - a) * 12.f * u, c);
        }
        if (g_combo >= 2)
        {
            std::string s = "COMBO " + std::to_string((int)g_combo);
            Menu::DrawString(s, cx + target + 14.f * u, cy - 7.f * u, D3DCOLOR_ARGB(230, 255, 160, 60));
        }
        if (!t.running)
        {
            const char* s = "no beat - turn on drums / metronome";
            Menu::DrawString(s, cx - Menu::TextWidth(s) * 0.5f, cy + target + 34.f * u, D3DCOLOR_ARGB(200, 255, 255, 255));
        }
    }

    void RhythmStop()
    {
        if (!g_rhythmOn) return;
        g_rhythmOn = false;
        Trace::SetShotDamage(nullptr);
        BigHead::SetPulse(0.f);
        if (g_backingSet) { Piano::Config().drums = g_prevDrums; Piano::Config().metronome = g_prevMetro; g_backingSet = false; }
        Audio();
    }

    std::string RhythmStatus()
    {
        if (!g_rhythmOn) return "off";
        return std::to_string((int)g_perfect) + " on-beat shots, combo " + std::to_string((int)g_combo) + ", " + std::to_string(Piano::Config().bpm) + " BPM";
    }

    // -----------------------------------------------------------------
    //  Squash & stretch
    // -----------------------------------------------------------------
    void SquashTick()
    {
        g_squashOn = true;
        BigHead::SetSquash(true);
        Track();
        for (int i = 0; i < g_numEvents; ++i)
        {
            const Ev& e = g_events[i];
            if (g_cfg.squashOnlyMine && !Mine()) continue;
            BigHead::Hit(e.ent, e.kill ? 1.f : (float)e.damage / 80.f);
        }
    }

    void SquashStop() { g_squashOn = false; BigHead::SetSquash(false); }

    // -----------------------------------------------------------------
    //  Choir of the fallen
    // -----------------------------------------------------------------
    static int   g_voices[8], g_numVoices = 0;
    static int   g_chord = 0;                        // place in the progression
    static DWORD g_lastKill = 0, g_completeAt = 0;
    static int   g_totalKills = 0;

    // I - vi - IV - V - I - IV - ii - V : the chords the choir builds, one note per kill
    static void ChordNotes(int step, int out[8])
    {
        static const int roots[8] = { 0, 9, 5, 7, 0, 5, 2, 7 };
        static const bool minor[8] = { false, true, false, false, false, false, true, false };
        int r = roots[step & 7] + ((g_cfg.choirKey % 12) + 12) % 12;
        int third = minor[step & 7] ? 3 : 4;
        int base = 48 + (r % 12);                     // C3 .. B3
        const int iv[8] = { 0, 7, 12, 12 + third, 19, 24, 24 + third, 31 };   // root, 5th, octave, 3rd, 5th, 2 octaves, 3rd, 5th
        for (int i = 0; i < 8; ++i) out[i] = base + iv[i];
        if ((step & 7) == 3 || (step & 7) == 7) out[6] = base + 22;  // the V chord gets its seventh
        else out[6] = base + 24 + third;
    }

    static void Release()
    {
        for (int i = 0; i < g_numVoices; ++i) Piano::ChoirNote(g_voices[i], 0, false);
        g_numVoices = 0;
    }

    void ChoirTick()
    {
        if (!g_choirOn) { g_choirOn = true; Audio(); }
        Audio();
        Track();
        DWORD now = GetTickCount();
        int size = g_cfg.choirSize < 3 ? 3 : g_cfg.choirSize > 8 ? 8 : g_cfg.choirSize;
        // the harmony was complete: let it ring, then the next chord
        if (g_completeAt && now - g_completeAt > 3500) { Release(); g_completeAt = 0; ++g_chord; }
        // nobody died for a long time: the choir falls silent
        if (g_numVoices && !g_completeAt && now - g_lastKill > 40000) Release();

        for (int i = 0; i < g_numEvents; ++i)
        {
            const Ev& e = g_events[i];
            if (!e.kill || (g_cfg.choirOnlyMine && !Mine())) continue;
            ++g_totalKills;
            g_lastKill = now;
            if (g_completeAt) { Release(); g_completeAt = 0; ++g_chord; }
            int notes[8];
            ChordNotes(g_chord, notes);
            int k = notes[g_numVoices < 8 ? g_numVoices : 7];
            int vel = (g_cfg.choirVolume < 10 ? 10 : g_cfg.choirVolume > 127 ? 127 : g_cfg.choirVolume);
            Piano::ChoirNote(k, vel, true);
            g_voices[g_numVoices++] = k;
            if (g_numVoices >= size) g_completeAt = now;             // the last voice: full harmony
        }

        // on screen: who is singing
        if (!Esp::InMatch()) return;
        float W = (float)Menu::ScreenWidth(), u = (float)Menu::ScreenHeight() / 1080.f;
        float y = 70.f * u, dot = 16.f * u, gap = 8.f * u;
        float total = size * (dot + gap) - gap;
        float x = (W - total) * 0.5f;
        bool full = g_completeAt != 0;
        float glow = full ? 0.5f + 0.5f * sinf((float)(now % 100000) * 0.012f) : 0.f;
        for (int i = 0; i < size; ++i)
        {
            bool sings = i < g_numVoices;
            D3DCOLOR c = sings ? (full ? D3DCOLOR_ARGB(255, 255, (int)(200 + 55 * glow), (int)(80 + 150 * glow)) : D3DCOLOR_ARGB(235, 240, 230, 255))
                               : D3DCOLOR_ARGB(90, 255, 255, 255);
            float bob = sings ? sinf((float)(now % 100000) * 0.006f + i) * 3.f * u : 0.f;
            Menu::DrawRect(x + i * (dot + gap), y + bob, dot, dot, c);
        }
        const char* label = full ? "HARMONY COMPLETE" : g_numVoices ? "CHOIR OF THE FALLEN" : "";
        if (*label) Menu::DrawString(label, (W - Menu::TextWidth(label)) * 0.5f, y + dot + 6.f * u, full ? D3DCOLOR_ARGB(255, 255, 220, 120) : D3DCOLOR_ARGB(200, 230, 230, 255));
    }

    void ChoirStop()
    {
        if (!g_choirOn) return;
        g_choirOn = false;
        Release();
        Piano::ChoirAllOff();
        g_completeAt = 0;
        Audio();
    }

    std::string ChoirStatus()
    {
        if (!g_choirOn) return "off";
        return std::to_string(g_numVoices) + " singing, " + std::to_string(g_totalKills) + " fallen, chord " + std::to_string(g_chord % 8 + 1) + " of 8";
    }
}
