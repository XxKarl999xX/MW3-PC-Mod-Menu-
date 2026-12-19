// =====================================================================
//  pianoview.cpp - what the piano draws on screen (see piano.h)
//    on-screen keyboard (88 keys, A0 - C8), notes rising from the keys,
//    chord name, little sparks on every key press
// =====================================================================
#include "pch.h"
#include "piano.h"
#include "menu.h"
#include "esp.h"
#include "pianodaw.h"
#include <cmath>

namespace Piano
{
    constexpr int LOW = 21, HIGH = 108;          // A0 .. C8, the 88 keys of a piano

    static bool IsBlack(int key) { int pc = key % 12; return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10; }

    static D3DCOLOR Hsv(float h, float s, float v, float a)
    {
        h = (h - floorf(h)) * 6.f;
        float c = v * s, x = c * (1.f - fabsf(fmodf(h, 2.f) - 1.f)), m = v - c;
        float r = 0, g = 0, b = 0;
        if      (h < 1) { r = c; g = x; }
        else if (h < 2) { r = x; g = c; }
        else if (h < 3) { g = c; b = x; }
        else if (h < 4) { g = x; b = c; }
        else if (h < 5) { r = x; b = c; }
        else            { r = c; b = x; }
        if (a < 0) a = 0;
        if (a > 1) a = 1;
        return D3DCOLOR_ARGB((int)(a * 255), (int)((r + m) * 255), (int)((g + m) * 255), (int)((b + m) * 255));
    }

    static D3DCOLOR NoteColor(int key, int vel, float alpha)
    {
        const Settings& c = Config();
        alpha *= (float)c.opacity / 100.f;
        if (c.colorMode == 0) return Hsv((float)(key % 12) / 12.f, 0.75f, 1.f, alpha);            // a colour per note name
        if (c.colorMode == 1) return Hsv(0.66f - 0.66f * (float)vel / 127.f, 0.85f, 1.f, alpha);   // soft = blue .. hard = red
        D3DCOLOR p = Esp::PaletteColor((c.colorMode - 2) % Esp::NUM_COLORS);
        if (alpha > 1) alpha = 1;
        return (p & 0x00FFFFFF) | ((D3DCOLOR)(int)(alpha * 255) << 24);
    }

    static D3DCOLOR Gray(int v, float alpha)
    {
        alpha *= (float)Config().opacity / 100.f;
        if (alpha > 1) alpha = 1;
        return D3DCOLOR_ARGB((int)(alpha * 255), v, v, v);
    }

    // ---- chord names ----
    static const char* NOTE[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    struct ChordShape { int mask; const char* name; };
    static int Mask(std::initializer_list<int> iv) { int m = 0; for (int i : iv) m |= 1 << i; return m; }
    static const ChordShape SHAPES[] = {
        { Mask({ 0, 4, 7 }), "major" },        { Mask({ 0, 3, 7 }), "minor" },
        { Mask({ 0, 3, 6 }), "dim" },          { Mask({ 0, 4, 8 }), "aug" },
        { Mask({ 0, 2, 7 }), "sus2" },         { Mask({ 0, 5, 7 }), "sus4" },
        { Mask({ 0, 4, 7, 10 }), "7" },        { Mask({ 0, 4, 7, 11 }), "maj7" },
        { Mask({ 0, 3, 7, 10 }), "m7" },       { Mask({ 0, 3, 6, 10 }), "m7b5" },
        { Mask({ 0, 3, 6, 9 }), "dim7" },      { Mask({ 0, 3, 7, 11 }), "m(maj7)" },
        { Mask({ 0, 4, 7, 9 }), "6" },         { Mask({ 0, 3, 7, 9 }), "m6" },
        { Mask({ 0, 2, 4, 7 }), "add9" },      { Mask({ 0, 2, 3, 7 }), "m(add9)" },
        { Mask({ 0, 4, 10 }), "7 (no 5)" },    { Mask({ 0, 7 }), "5 (power chord)" },
        { Mask({ 0, 2, 4, 7, 10 }), "9" },     { Mask({ 0, 2, 4, 7, 11 }), "maj9" },
        { Mask({ 0, 2, 3, 7, 10 }), "m9" },
    };

    static std::string ChordName(const uint8_t* vel)
    {
        int mask = 0, count = 0, lowest = -1;
        for (int k = 0; k < 128; ++k) if (vel[k]) { mask |= 1 << (k % 12); ++count; if (lowest < 0) lowest = k; }
        if (!count) return "";
        if (count == 1) return std::string(NOTE[lowest % 12]) + std::to_string(lowest / 12 - 1);
        int notes = 0; for (int i = 0; i < 12; ++i) notes += (mask >> i) & 1;
        if (notes == 1) return std::string(NOTE[lowest % 12]) + " (octaves)";
        for (int root = 0; root < 12; ++root)
        {
            if (!(mask & (1 << root))) continue;
            int rot = ((mask >> root) | (mask << (12 - root))) & 0xFFF;           // intervals above this root
            for (const ChordShape& s : SHAPES)
                if (s.mask == rot)
                {
                    std::string n = std::string(NOTE[root]) + " " + s.name;
                    if (lowest % 12 != root) n += std::string(" / ") + NOTE[lowest % 12];   // another note in the bass
                    return n;
                }
        }
        std::string list;                                                         // no known chord: list the notes
        for (int i = 0; i < 12; ++i) if (mask & (1 << i)) { if (!list.empty()) list += " "; list += NOTE[i]; }
        return list;
    }

    // ---- sparks ----
    struct Spark { float x, y, vx, vy, life; int key, vel; };
    static Spark g_sparks[240];
    static int   g_nextSpark = 0;
    static uint32_t g_lastSerial = 0;
    static DWORD g_lastFrame = 0;

    void Draw(bool inMatch)
    {
        const Settings& c = Config();
        if (c.show == 1 && inMatch) return;
        if (c.show == 2 && !inMatch) return;
        if (!c.keyboard && !c.trails && !c.chordName && !c.particles) return;

        float W = (float)Menu::ScreenWidth(), H = (float)Menu::ScreenHeight();
        if (W < 64 || H < 64) return;
        float u = H / 720.f;
        DWORD now = GetTickCount();
        float dt = g_lastFrame ? (float)(now - g_lastFrame) * 0.001f : 0.016f;
        if (dt > 0.1f) dt = 0.1f;
        g_lastFrame = now;

        uint8_t vel[128]; bool sustain = false;
        GetKeys(vel, sustain);

        // ---- where every key is ----
        float size = (float)(c.keyboardSize < 25 ? 25 : c.keyboardSize) / 100.f;
        float kbW = W * 0.9f * size; if (kbW > W - 8) kbW = W - 8;
        float whiteW = kbW / 52.f, whiteH = whiteW * 5.f, blackW = whiteW * 0.6f, blackH = whiteH * 0.62f;
        float x0 = (W - kbW) * 0.5f;
        bool bottom = c.keyboardPos == 0;
        float kbY = bottom ? H - whiteH - 6 * u : 6 * u;                 // top edge of the keyboard
        float edge = bottom ? kbY : kbY + whiteH;                        // where notes leave the keyboard
        float keyX[128] = {}, keyW[128] = {};
        int white = 0;
        for (int k = LOW; k <= HIGH; ++k)
        {
            if (IsBlack(k)) { keyX[k] = x0 + white * whiteW - blackW * 0.5f; keyW[k] = blackW; }
            else { keyX[k] = x0 + white * whiteW; keyW[k] = whiteW; ++white; }
        }

        // ---- notes rising from the keys ----
        static NoteBar bars[512];
        int nb = GetBars(bars, 512);
        if (!g_lastSerial && nb) g_lastSerial = bars[nb - 1].serial;       // no burst of sparks for old notes when switched on
        if (c.trails)
        {
            float speed = 0.12f * u * (float)(c.trailSpeed < 10 ? 10 : c.trailSpeed) / 100.f;     // pixels per millisecond
            float room = bottom ? edge : H - edge;
            for (int i = 0; i < nb; ++i)
            {
                const NoteBar& b = bars[i];
                if (b.key < LOW || b.key > HIGH) continue;
                float nearD = b.end ? (float)(now - b.end) * speed : 0.f;
                float farD  = (float)(now - b.start) * speed;
                if (nearD > room) continue;
                if (farD > room) farD = room;
                if (farD - nearD < 2 * u) farD = nearD + 2 * u;
                float fade = 1.f - nearD / room;
                float y1 = bottom ? edge - farD : edge + nearD;
                float x = keyX[b.key] + 1, w = keyW[b.key] - 2;
                if (IsBlack(b.key)) { x -= 1; w += 2; }
                Menu::DrawRect(x, y1, w, farD - nearD, NoteColor(b.key, b.vel, 0.75f * fade));
                Menu::DrawRect(x, bottom ? y1 : y1 + farD - nearD - 2 * u, w, 2 * u, NoteColor(b.key, b.vel, 1.f * fade));   // bright end
            }
        }

        // ---- sparks ----
        if (c.particles)
        {
            for (int i = 0; i < nb; ++i)
            {
                const NoteBar& b = bars[i];
                if (b.serial <= g_lastSerial || b.key < LOW || b.key > HIGH) continue;
                int count = 3 + b.vel / 20;
                for (int s = 0; s < count; ++s)
                {
                    Spark& p = g_sparks[g_nextSpark]; g_nextSpark = (g_nextSpark + 1) % 240;
                    float r1 = (float)((b.serial * 7919u + s * 104729u) % 1000) / 1000.f;
                    float r2 = (float)((b.serial * 104723u + s * 7907u) % 1000) / 1000.f;
                    p.x = keyX[b.key] + keyW[b.key] * 0.5f; p.y = edge;
                    p.vx = (r1 - 0.5f) * 160.f * u;
                    p.vy = (bottom ? -1.f : 1.f) * (80.f + r2 * 160.f * (float)b.vel / 127.f) * u;
                    p.life = 0.6f + r2 * 0.5f; p.key = b.key; p.vel = b.vel;
                }
            }
            for (Spark& p : g_sparks)
            {
                if (p.life <= 0) continue;
                p.life -= dt;
                p.x += p.vx * dt; p.y += p.vy * dt;
                p.vy += (bottom ? 160.f : -160.f) * u * dt;                       // they slow down and fall back
                float s = 3.f * u * (0.5f + p.life);
                Menu::DrawRect(p.x - s * 0.5f, p.y - s * 0.5f, s, s, NoteColor(p.key, p.vel, p.life));
            }
        }
        if (nb) g_lastSerial = bars[nb - 1].serial;

        // ---- the keyboard ----
        if (c.keyboard)
        {
            Menu::DrawRect(x0 - 3 * u, kbY - 3 * u, kbW + 6 * u, whiteH + 6 * u, Gray(15, 0.8f));
            for (int k = LOW; k <= HIGH; ++k)
            {
                if (IsBlack(k)) continue;
                D3DCOLOR col = vel[k] ? NoteColor(k, vel[k], 1.f) : Gray(235, 0.92f);
                Menu::DrawRect(keyX[k] + 0.5f, kbY, whiteW - 1.f, whiteH, col);
            }
            for (int k = LOW; k <= HIGH; ++k)
            {
                if (!IsBlack(k)) continue;
                D3DCOLOR col = vel[k] ? NoteColor(k, vel[k], 1.f) : Gray(20, 0.97f);
                Menu::DrawRect(keyX[k], kbY, blackW, blackH, col);
            }
            // Jam Band: a coloured strip under the chord-hand keys
            if (c.jam)
            {
                float splitX = keyX[c.jamSplit < LOW ? LOW : c.jamSplit > HIGH ? HIGH : c.jamSplit];
                Menu::DrawRect(x0, kbY + whiteH + 1 * u, splitX - x0, 3 * u, D3DCOLOR_ARGB(220, 242, 122, 26));
            }
            // middle C marker and the sustain pedal
            Menu::DrawRect(keyX[60] + whiteW * 0.3f, kbY + whiteH - 5 * u, whiteW * 0.4f, 2 * u, Gray(120, 0.9f));
            if (sustain)
            {
                std::string t = "PEDAL";
                float ty = bottom ? kbY - 18 * u : kbY + whiteH + 4 * u;
                Menu::DrawRect(x0, ty, Menu::TextWidth(t) + 10 * u, 14 * u, Gray(20, 0.7f));
                Menu::DrawString(t, x0 + 5 * u, ty + 1 * u, D3DCOLOR_ARGB(255, 255, 210, 80));
            }
        }

        // ---- tempo / looper (right above the keyboard) ----
        Transport t = GetTransport();
        if (t.running && (c.keyboard || c.chordName))
        {
            float ty = bottom ? (c.keyboard ? kbY : H) - 20 * u : (c.keyboard ? kbY + whiteH : 0) + 6 * u;
            int bpb = t.beatsPerBar < 1 ? 1 : t.beatsPerBar;
            int beatInBar = (int)floor(t.beat) % bpb;
            float frac = (float)(t.beat - floor(t.beat));
            std::string label = std::to_string(t.bpm) + " BPM";
            const char* tag = t.loopState == 1 ? "  LOOP: waiting" : t.loopState == 2 ? "  REC" : t.loopState == 3 ? "  LOOP" :
                              t.loopState == 4 ? "  LOOP + REC" : t.loopState == 5 ? "  loop stopped" : "";
            label += tag;
            if (t.arp) label += "  ARP";
            if (t.jamPlaying && t.jamRoot >= 0)
            {
                int tc = 0;
                label += std::string("  BAND ") + NOTE[t.jamRoot % 12] + PianoDaw::ChordTypes(tc)[t.jamType % tc].suffix;
            }
            float dot = 8 * u, gap = 4 * u, barW = t.loopLen > 0 && t.loopState >= 2 ? 120 * u : 0;
            float w = Menu::TextWidth(label) + bpb * (dot + gap) + barW + 30 * u;
            float tx = x0 + kbW - w;
            Menu::DrawRect(tx, ty - 3 * u, w, 18 * u, Gray(10, 0.7f));
            float x = tx + 6 * u;
            for (int b = 0; b < bpb; ++b)
            {
                bool now = b == beatInBar;
                float a = now ? 1.f - 0.6f * frac : 0.35f;
                D3DCOLOR col = b == 0 ? D3DCOLOR_ARGB((int)(a * 255), 255, 190, 60) : D3DCOLOR_ARGB((int)(a * 255), 220, 220, 220);
                Menu::DrawRect(x, ty + 2 * u, dot, dot, col);
                x += dot + gap;
            }
            x += 6 * u;
            bool rec = t.loopState == 2 || t.loopState == 4;
            Menu::DrawString(label, x, ty, rec ? D3DCOLOR_ARGB(255, 255, 80, 80) : D3DCOLOR_ARGB(255, 255, 255, 255));
            x += Menu::TextWidth(label) + 8 * u;
            if (barW > 0)
            {
                float f = t.loopPos / t.loopLen; if (f < 0) f = 0; if (f > 1) f = 1;
                Menu::DrawRect(x, ty + 3 * u, barW, 6 * u, Gray(60, 0.8f));
                Menu::DrawRect(x, ty + 3 * u, barW * f, 6 * u, rec ? D3DCOLOR_ARGB(230, 255, 70, 70) : D3DCOLOR_ARGB(230, 80, 200, 255));
                int bars = (int)(t.loopLen / bpb + 0.5f);
                if (fabsf(t.loopLen / bpb - (float)bars) > 0.01f) bars = 0;           // a free / custom length: no bar lines
                for (int b = 1; b < bars; ++b) Menu::DrawRect(x + barW * b / bars, ty + 2 * u, 1 * u, 8 * u, Gray(200, 0.8f));
            }
        }

        // ---- chord name ----
        if (c.chordName)
        {
            std::string name = ChordName(vel);
            if (!name.empty())
            {
                float tw = Menu::TextWidth(name);
                float tx = (W - tw) * 0.5f;
                float ty = bottom ? (c.keyboard ? kbY : H) - 44 * u : (c.keyboard ? kbY + whiteH : 0) + 28 * u;
                Menu::DrawRect(tx - 10 * u, ty - 4 * u, tw + 20 * u, 22 * u, Gray(10, 0.65f));
                Menu::DrawString(name, tx, ty, D3DCOLOR_ARGB(255, 255, 255, 255));
            }
        }
    }
}
