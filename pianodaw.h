#pragma once
// =====================================================================
//  pianodaw.h - the "studio" parts of the piano (only used by piano.cpp)
//
//    Drums       a small drum machine with 6 kits (808, 909, lo-fi, FM ...):
//                every drum is synthesized (no files), 16 steps per bar
//    Click       metronome click (higher on the first beat of a bar)
//    Arp         arpeggiator: plays the held keys one after the other
//    Chords      one key -> a whole chord
//
//  Everything here runs on the audio thread and knows nothing about
//  Windows, so it can be tested on its own.
// =====================================================================
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include <algorithm>
#include <cstdlib>

namespace PianoDaw
{
    constexpr float TWO_PI = 6.2831853f;

    // -----------------------------------------------------------------
    //  Drums
    // -----------------------------------------------------------------
    enum Drum { KICK, SNARE, HAT, OPENHAT, CLAP, TOM, RIM, NUM_DRUMS };

    // One bar = 16 steps (16th notes). 'X' loud, 'x' normal, 'o' soft, '.' nothing.
    struct Pattern { const char* name; const char* row[NUM_DRUMS]; };

    inline const Pattern* Patterns(int& count)
    {
        //                     kick                 snare                hat                  open hat             clap                 tom                  rim / cowbell
        static const Pattern p[] = {
            { "Rock",        { "X.....x.X.......", "....X.......X...", "x.x.x.x.x.x.x.x.", "................", "................", "................", "................" } },
            { "Pop",         { "X.....x...X.....", "....X.......X...", "x.xox.xox.xox.xo", "..............x.", "................", "................", "................" } },
            { "Hip-Hop",     { "X......x..X.....", "....X.......X..o", "x.x.x.x.x.x.x.x.", "................", "....x.......x...", "................", "................" } },
            { "House",       { "X...X...X...X...", "................", "..x...x...x...x.", "..x...x...x...x.", "....x.......x...", "................", "................" } },
            { "Disco",       { "X...X...X...X...", "....X.......X...", "x.x.x.x.x.x.x.x.", "..x...x...x...x.", "................", "................", "................" } },
            { "Trap",        { "X.......X.X.....", "........X.......", "x.x.xxx.x.x.xxxx", "................", "........x.......", "................", "................" } },
            { "Bossa Nova",  { "X..xX..xX..xX..x", "................", "x.x.x.x.x.x.x.x.", "................", "................", "................", "x..x..x...x..x.." } },
            { "Reggaeton",   { "X...X...X...X...", "...x..x....x..x.", "x.x.x.x.x.x.x.x.", "................", "................", "................", "................" } },
            { "Funk",        { "X.x...x...X..x..", "....X..o.o..X..o", "xxxxxxxxxxxxxxxx", "................", "................", "................", "................" } },
            { "Half Time",   { "X.........x.....", "........X.......", "x.x.x.x.x.x.x.x.", "................", "................", "................", "................" } },
            { "Shuffle",     { "X.....x.X.......", "....X.......X...", "X.xX.xX.xX.xX.x.", "................", "................", "................", "................" } },
            { "Cowbell!",    { "X...X...X...X...", "....X.......X...", "x.x.x.x.x.x.x.x.", "................", "................", "................", "x.x.x.xxx.x.x.xx" } },
        };
        count = (int)(sizeof(p) / sizeof(p[0]));
        return p;
    }

    // a fill for the last 4 steps of every 4th bar
    inline const char* FillRow(int drum)
    {
        static const char* f[NUM_DRUMS] = { "X...", ".xxX", "....", "...x", "....", "xX..", "...." };
        return f[drum];
    }

    // ---- one drum sound: a body (tone with a pitch drop), noise through a filter,
    //      "metal" (six square waves like the TR-808's hats), a bell (two squares),
    //      a click, hand clap bursts, drive and lo-fi crush ----
    struct DrumDef
    {
        float f0, f1, sweep;          // body: start pitch -> end pitch (Hz), how fast it falls (s)
        float tone, toneDecay;        // body level, decay (s)
        float ratio2, tone2;          // a second partial (x the body pitch), its level
        float fm;                     // FM growl / zap on the body (0 = clean sine)
        float noise, noiseDecay, noiseCut, noiseQ; int noiseMode;   // 0 low pass, 1 band pass, 2 high pass
        float metal, metalDecay, metalCut;
        float bell, bellDecay;        // two square waves at f0 and f0 x 1.48 (TR-808 cowbell)
        float click;                  // the attack transient
        int   claps;                  // > 0: the noise comes as that many quick bursts (hand clap)
        float drive;                  // warm saturation
        float crush;                  // 0 = clean, else lo-fi: sample rate in Hz (and 7 bit)
        float gain;
    };

    // KITS: 0 808, 1 909, 2 Pocket (PO-32 like, lo-fi), 3 Electro (FM), 4 Acoustic, 5 Trap
    constexpr int NUM_KITS = 6;
    inline const char* KitName(int k)
    {
        static const char* n[NUM_KITS] = { "808 Classic", "909 Punch", "Pocket Lo-Fi", "Electro FM", "Acoustic", "Trap 808" };
        return n[k < 0 ? 0 : k >= NUM_KITS ? NUM_KITS - 1 : k];
    }
    inline const char* KitDrumName(int kit, int d)
    {
        static const char* n[NUM_KITS][NUM_DRUMS] = {
            { "KICK", "SNARE", "HAT", "OPEN HAT", "CLAP", "TOM", "COWBELL" },
            { "KICK", "SNARE", "HAT", "OPEN HAT", "CLAP", "TOM", "RIMSHOT" },
            { "KICK", "SNARE", "HAT", "OPEN HAT", "CLAP", "BLIP", "COWBELL" },
            { "ZAP KICK", "FM SNARE", "TICK", "SIZZLE", "CLAP", "LASER", "ZAP" },
            { "KICK", "SNARE", "HAT", "OPEN HAT", "CLAP", "TOM", "WOODBLOCK" },
            { "808 BOOM", "SNARE", "HAT", "OPEN HAT", "CLAP", "TOM", "PERC" },
        };
        return n[kit < 0 ? 0 : kit >= NUM_KITS ? NUM_KITS - 1 : kit][d < 0 ? 0 : d >= NUM_DRUMS ? NUM_DRUMS - 1 : d];
    }
    inline const DrumDef& KitDrum(int kit, int d)
    {
        //  f0     f1    sweep   tone toneDec  r2    tone2  fm    noise nDec   nCut   nQ  nMode  metal mDec  mCut    bell bDec  click claps drive crush  gain
        static const DrumDef K[NUM_KITS][NUM_DRUMS] = {
        {   // 808
            { 150.f, 49.f, 0.035f,  1.0f, 0.50f,  0.f,  0.f,  0.f,  0.f,  0.01f,  800.f, 0.7f, 0,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.25f, 0, 0.35f, 0.f, 1.00f },   // kick
            { 250.f, 180.f, 0.012f, 0.7f, 0.11f,  2.0f, 0.35f, 0.f,  0.8f, 0.17f, 3200.f, 0.7f, 2,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.10f, 0, 0.20f, 0.f, 0.80f },   // snare
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  0.15f, 0.03f, 9000.f, 0.7f, 2,  1.0f, 0.045f, 7500.f, 0.f, 0.1f, 0.00f, 0, 0.00f, 0.f, 0.70f },  // hat
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  0.15f, 0.30f, 9000.f, 0.7f, 2,  1.0f, 0.38f, 7500.f,  0.f, 0.1f,  0.00f, 0, 0.00f, 0.f, 0.60f },   // open hat
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  1.0f, 0.14f, 1150.f, 1.6f, 1,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.00f, 4, 0.20f, 0.f, 1.10f },   // clap
            { 170.f, 108.f, 0.06f,  1.0f, 0.38f,  0.f,  0.f,  0.f,  0.06f, 0.05f, 600.f, 0.7f, 0,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.10f, 0, 0.15f, 0.f, 0.75f },   // tom
            { 545.f, 545.f, 0.01f,  0.0f, 0.05f,  0.f,  0.f,  0.f,  0.f,  0.01f, 800.f, 0.7f, 0,  0.f,  0.1f, 8000.f,  1.0f, 0.30f, 0.05f, 0, 0.10f, 0.f, 0.55f },   // cowbell
        },
        {   // 909
            { 260.f, 54.f, 0.020f,  1.0f, 0.28f,  0.f,  0.f,  0.f,  0.25f, 0.012f, 4000.f, 0.7f, 2, 0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.70f, 0, 1.10f, 0.f, 0.95f },
            { 300.f, 190.f, 0.016f, 0.6f, 0.09f,  1.62f, 0.4f, 0.f,  1.0f, 0.21f, 5200.f, 0.6f, 1,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.20f, 0, 0.40f, 0.f, 0.80f },
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  1.0f, 0.05f, 8500.f, 0.6f, 2,  0.35f, 0.04f, 9000.f, 0.f, 0.1f, 0.00f, 0, 0.00f, 0.f, 0.60f },
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  1.0f, 0.42f, 8500.f, 0.6f, 2,  0.35f, 0.35f, 9000.f, 0.f, 0.1f, 0.00f, 0, 0.00f, 0.f, 0.50f },
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  1.0f, 0.20f, 1400.f, 1.2f, 1,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.00f, 4, 0.30f, 0.f, 1.10f },
            { 220.f, 130.f, 0.04f,  1.0f, 0.30f,  1.5f, 0.15f, 0.f,  0.15f, 0.04f, 2000.f, 0.7f, 1, 0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.30f, 0, 0.40f, 0.f, 0.75f },
            { 1750.f, 1650.f, 0.01f, 0.8f, 0.018f, 2.1f, 0.3f, 0.f, 0.6f, 0.010f, 5000.f, 0.7f, 2, 0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.40f, 0, 0.60f, 0.f, 0.60f },
        },
        {   // Pocket lo-fi (PO-32 like)
            { 190.f, 58.f, 0.025f,  1.0f, 0.22f,  0.f,  0.f,  0.f,  0.f,  0.01f,  800.f, 0.7f, 0,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.30f, 0, 0.80f, 11025.f, 0.95f },
            { 320.f, 210.f, 0.010f, 0.6f, 0.07f,  1.5f, 0.3f,  0.f,  0.9f, 0.12f, 3600.f, 0.8f, 1,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.15f, 0, 0.50f, 11025.f, 0.80f },
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  0.5f, 0.03f, 7000.f, 0.8f, 2,  0.8f, 0.035f, 6500.f, 0.f, 0.1f, 0.00f, 0, 0.00f, 16000.f, 0.65f },
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  0.5f, 0.25f, 7000.f, 0.8f, 2,  0.8f, 0.25f, 6500.f,  0.f, 0.1f, 0.00f, 0, 0.00f, 16000.f, 0.55f },
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  1.0f, 0.11f, 1300.f, 1.4f, 1,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.00f, 3, 0.40f, 11025.f, 1.10f },
            { 880.f, 440.f, 0.020f, 1.0f, 0.10f,  2.0f, 0.25f, 0.f,  0.f,  0.01f,  800.f, 0.7f, 0,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.05f, 0, 0.20f, 11025.f, 0.55f },
            { 600.f, 600.f, 0.01f,  0.0f, 0.05f,  0.f,  0.f,  0.f,  0.f,  0.01f,  800.f, 0.7f, 0,  0.f,  0.1f, 8000.f,  1.0f, 0.18f, 0.05f, 0, 0.30f, 11025.f, 0.55f },
        },
        {   // Electro FM
            { 420.f, 46.f, 0.045f,  1.0f, 0.34f,  0.f,  0.f,  1.2f, 0.f,  0.01f,  800.f, 0.7f, 0,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.20f, 0, 0.60f, 0.f, 0.90f },
            { 520.f, 170.f, 0.020f, 0.8f, 0.09f,  0.f,  0.f,  2.5f, 0.6f, 0.11f, 6000.f, 0.7f, 2,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.10f, 0, 0.50f, 0.f, 0.75f },
            { 3000.f, 2500.f, 0.01f, 0.25f, 0.012f, 1.41f, 0.2f, 3.0f, 0.4f, 0.02f, 10000.f, 0.7f, 2, 0.4f, 0.025f, 9000.f, 0.f, 0.1f, 0.00f, 0, 0.00f, 0.f, 0.60f },
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  1.0f, 0.45f, 6000.f, 2.5f, 1,  0.5f, 0.45f, 8000.f,  0.f, 0.1f,  0.00f, 0, 0.30f, 0.f, 0.45f },
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  1.0f, 0.16f, 1800.f, 2.0f, 1,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.00f, 5, 0.50f, 0.f, 1.00f },
            { 1400.f, 120.f, 0.060f, 1.0f, 0.30f, 0.f,  0.f,  0.8f, 0.f,  0.01f,  800.f, 0.7f, 0,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.05f, 0, 0.40f, 0.f, 0.60f },
            { 2600.f, 300.f, 0.025f, 1.0f, 0.12f, 0.f,  0.f,  1.5f, 0.f,  0.01f,  800.f, 0.7f, 0,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.00f, 0, 0.30f, 0.f, 0.50f },
        },
        {   // Acoustic
            { 120.f, 62.f, 0.012f,  1.0f, 0.20f,  1.6f, 0.15f, 0.f,  0.35f, 0.02f, 1500.f, 0.7f, 0, 0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.50f, 0, 0.30f, 0.f, 1.00f },
            { 205.f, 185.f, 0.008f, 0.5f, 0.12f,  1.47f, 0.35f, 0.f, 1.0f, 0.26f, 4300.f, 0.5f, 1,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.35f, 0, 0.25f, 0.f, 0.85f },
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  0.8f, 0.05f, 10500.f, 0.9f, 1, 0.55f, 0.06f, 9500.f, 0.f, 0.1f, 0.10f, 0, 0.00f, 0.f, 0.60f },
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  0.8f, 0.55f, 9500.f, 0.9f, 1,  0.55f, 0.6f, 9000.f,  0.f, 0.1f, 0.05f, 0, 0.00f, 0.f, 0.45f },
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  1.0f, 0.10f, 2200.f, 1.0f, 1,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.00f, 4, 0.10f, 0.f, 0.90f },
            { 145.f, 112.f, 0.08f,  1.0f, 0.45f,  1.5f, 0.2f,  0.f,  0.15f, 0.06f, 1200.f, 0.7f, 0, 0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.30f, 0, 0.20f, 0.f, 0.75f },
            { 900.f, 880.f, 0.01f,  1.0f, 0.045f, 2.7f, 0.35f, 0.f,  0.2f, 0.01f, 3000.f, 0.7f, 1, 0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.30f, 0, 0.10f, 0.f, 0.55f },
        },
        {   // Trap 808
            { 130.f, 45.f, 0.070f,  1.0f, 1.20f,  0.f,  0.f,  0.f,  0.f,  0.01f,  800.f, 0.7f, 0,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.30f, 0, 1.60f, 0.f, 0.85f },
            { 230.f, 195.f, 0.010f, 0.5f, 0.08f,  1.5f, 0.2f,  0.f,  1.0f, 0.15f, 2600.f, 0.7f, 2,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.30f, 2, 0.80f, 0.f, 0.80f },
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  0.4f, 0.025f, 9500.f, 0.7f, 2, 1.0f, 0.03f, 8000.f,  0.f, 0.1f, 0.00f, 0, 0.00f, 0.f, 0.65f },
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  0.4f, 0.30f, 9500.f, 0.7f, 2,  1.0f, 0.30f, 8000.f,  0.f, 0.1f, 0.00f, 0, 0.00f, 0.f, 0.55f },
            { 0.f,   0.f,  0.01f,   0.0f, 0.05f,  0.f,  0.f,  0.f,  1.0f, 0.18f, 1250.f, 1.4f, 1,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.00f, 3, 0.60f, 0.f, 1.10f },
            { 160.f, 90.f, 0.10f,   1.0f, 0.50f,  0.f,  0.f,  0.f,  0.f,  0.01f,  800.f, 0.7f, 0,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.10f, 0, 0.90f, 0.f, 0.75f },
            { 820.f, 610.f, 0.015f, 1.0f, 0.08f,  1.5f, 0.4f,  0.4f, 0.f,  0.01f,  800.f, 0.7f, 0,  0.f,  0.1f, 8000.f,  0.f, 0.1f,  0.10f, 0, 0.40f, 0.f, 0.55f },
        },
        };
        return K[kit < 0 ? 0 : kit >= NUM_KITS ? NUM_KITS - 1 : kit][d < 0 ? 0 : d >= NUM_DRUMS ? NUM_DRUMS - 1 : d];
    }

    // a 2-pole state variable filter (TPT): clean and stable at every pitch
    struct Svf
    {
        float a1 = 0, a2 = 0, a3 = 0, k = 1, ic1 = 0, ic2 = 0;
        void Set(float cut, float q, float rate)
        {
            float nyq = rate * 0.45f;
            if (cut > nyq) cut = nyq;
            if (cut < 20.f) cut = 20.f;
            float g = tanf(3.14159265f * cut / rate);
            k = 1.f / (q < 0.3f ? 0.3f : q);
            a1 = 1.f / (1.f + g * (g + k)); a2 = g * a1; a3 = g * a2;
        }
        // mode 0 low, 1 band, 2 high
        float Run(float x, int mode)
        {
            float v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.f * v1 - ic1; ic2 = 2.f * v2 - ic2;
            return mode == 0 ? v2 : mode == 1 ? v1 * k : x - k * v1 - v2;
        }
    };

    struct DrumVoice
    {
        bool  on = false;
        int   drum = 0;
        float t = 0.f, vel = 1.f;
        DrumDef d{};                       // the sound with the TONIC knobs applied
        float ph = 0.f, ph2 = 0.f, phm = 0.f, phb[2] = { 0, 0 }, phMetal[6] = { 0, 0, 0, 0, 0, 0 };
        Svf nf, mf1, mf2, bf, cf;
        float hold = 0.f, holdCount = 0.f, dc = 0.f;
        float len = 1.f, pitch = 1.f;
        uint32_t seed = 1;
    };

    // -----------------------------------------------------------------
    //  Drums: a little drum machine, six kits, every sound shaped live
    //  (PO-32 Tonic style: pitch, decay, colour, level per drum)
    // -----------------------------------------------------------------
    class Drums
    {
    public:
        void Init(float rate) { m_rate = rate; for (DrumVoice& v : m_v) v.on = false; }
        void SetKit(int kit) { m_kit = kit < 0 ? 0 : kit >= NUM_KITS ? NUM_KITS - 1 : kit; }
        int  Kit() const { return m_kit; }

        void Hit(int drum, float vel)
        {
            if (drum < 0 || drum >= NUM_DRUMS) return;
            if (drum == HAT) for (DrumVoice& v : m_v) if (v.on && v.drum == OPENHAT) v.len = v.t + 0.004f;   // a closed hat chokes an open one (quickly, no click)
            DrumVoice* use = &m_v[0];
            for (DrumVoice& v : m_v) { if (!v.on) { use = &v; break; } if (v.t > use->t) use = &v; }
            DrumVoice& v = *use;
            uint32_t seed = (m_seed = m_seed * 1664525u + 1013904223u);
            v = DrumVoice();
            v.on = true; v.drum = drum; v.vel = vel < 0.f ? 0.f : vel > 1.5f ? 1.5f : vel; v.seed = seed | 1u; v.pitch = m_pitch[drum];
            // the kit's sound, shaped by the TONIC knobs
            DrumDef d = KitDrum(m_kit, drum);
            const float P = m_pitch[drum], D = m_decay[drum], C = m_color[drum];
            d.f0 *= P; d.f1 *= P; d.noiseCut *= sqrtf(P) * powf(2.f, (C - 0.5f) * 1.6f); d.metalCut *= sqrtf(P);
            d.toneDecay *= D; d.noiseDecay *= D; d.metalDecay *= D; d.bellDecay *= D; d.sweep *= sqrtf(D);
            float toneMul = 1.6f - 1.2f * C, noiseMul = 0.3f + 1.4f * C;          // colour: body <-> noise / metal
            d.tone *= toneMul; d.tone2 *= toneMul; d.bell *= toneMul > 0.6f ? toneMul : 0.6f;
            d.noise *= noiseMul; d.metal *= noiseMul;
            d.click *= 0.4f + 1.2f * C;
            d.drive = d.drive * (0.4f + 1.2f * C) + (C > 0.7f ? (C - 0.7f) * 4.f : 0.f);
            d.fm *= 0.5f + C;
            if (drum == HAT || drum == OPENHAT) d.gain *= 1.6f;                 // hats sit a bit back in the kits: bring them up
            if (d.tone + d.tone2 + d.bell < 0.001f && d.noise + d.metal < 0.001f) d.noise = 0.5f;
            v.d = d;
            float longest = d.toneDecay;
            if (d.noise > 0) longest = longest > d.noiseDecay ? longest : d.noiseDecay;
            if (d.metal > 0) longest = longest > d.metalDecay ? longest : d.metalDecay;
            if (d.bell > 0) longest = longest > d.bellDecay ? longest : d.bellDecay;
            v.len = longest * 5.5f + (d.claps > 0 ? 0.05f : 0.f) + 0.01f;           // until ~ -60 dB
            v.nf.Set(d.noiseCut, d.noiseQ, m_rate);
            v.mf1.Set(d.metalCut, 1.2f, m_rate); v.mf2.Set(d.metalCut * 0.7f, 0.7f, m_rate);
            v.bf.Set(d.f0 * 4.5f, 1.4f, m_rate);
            v.cf.Set(3500.f, 0.7f, m_rate);
        }

        void AllOff() { for (DrumVoice& v : m_v) v.on = false; }

        // PO-32 Tonic style sound design per drum (all 0..100, 50 = the kit's own sound): pitch, decay, colour, level
        void SetTone(int drum, int pitch, int decay, int color, int level)
        {
            if (drum < 0 || drum >= NUM_DRUMS) return;
            auto c = [](int x) { return (float)(x < 0 ? 0 : x > 100 ? 100 : x) / 100.f; };
            m_pitch[drum] = powf(2.f, (c(pitch) - 0.5f) * 3.f);          // 1.5 octaves down .. up
            m_decay[drum] = powf(4.f, (c(decay) - 0.5f) * 2.f);          // 1/4 .. 4 times as long
            m_color[drum] = c(color);
            m_level[drum] = c(level) * 2.f;
        }

        // ADDS stereo samples
        void Render(float* out, int frames, float gain)
        {
            const float dt = 1.f / m_rate;
            static const float METAL[6] = { 1.f, 1.4826f, 1.8004f, 2.5461f, 2.6305f, 3.8968f };   // TR-808 hat oscillators (205 .. 800 Hz)
            for (DrumVoice& v : m_v)
            {
                if (!v.on) continue;
                const DrumDef& d = v.d;
                float pan = v.drum == HAT || v.drum == OPENHAT ? 0.3f : v.drum == TOM ? -0.25f : v.drum == RIM ? 0.2f : 0.f;
                float gl = sqrtf(0.5f * (1.f - pan)) * 1.41f, gr = sqrtf(0.5f * (1.f + pan)) * 1.41f;
                const float LV = m_level[v.drum] * d.gain * v.vel * gain;
                const float driveN = d.drive > 0.01f ? 1.f / tanhf(1.f + d.drive) : 1.f;
                const float holdStep = d.crush > 0.f ? d.crush / m_rate : 1.f;
                const float metalBase = 205.3f * v.pitch;
                for (int i = 0; i < frames; ++i)
                {
                    const float t = v.t;
                    float s = 0.f;
                    float atk = t < 0.0015f ? t / 0.0015f : 1.f;                     // 1.5 ms: no click at the start
                    // body
                    if (d.tone > 0.f || d.tone2 > 0.f)
                    {
                        float f = d.f1 + (d.f0 - d.f1) * expf(-t / d.sweep);
                        float mod = 0.f;
                        if (d.fm > 0.f) { v.phm += f * 1.41f * dt; if (v.phm >= 1.f) v.phm -= 1.f; mod = sinf(TWO_PI * v.phm) * d.fm * expf(-t / 0.06f); }
                        v.ph += f * dt; if (v.ph >= 1.f) v.ph -= 1.f;
                        float env = expf(-t / d.toneDecay);
                        s += sinf(TWO_PI * v.ph + mod) * d.tone * env * atk;
                        if (d.tone2 > 0.f)
                        {
                            v.ph2 += f * d.ratio2 * dt; if (v.ph2 >= 1.f) v.ph2 -= 1.f;
                            s += sinf(TWO_PI * v.ph2) * d.tone2 * expf(-t / (d.toneDecay * 0.6f)) * atk;
                        }
                    }
                    // noise
                    float white = Noise(v.seed);
                    if (d.noise > 0.f)
                    {
                        float env;
                        if (d.claps > 0)
                        {
                            const float gap = 0.0105f;
                            int k = (int)(t / gap);
                            if (k < d.claps - 1) env = expf(-(t - k * gap) / 0.0045f);                   // the quick bursts
                            else env = expf(-(t - (d.claps - 1) * gap) / d.noiseDecay);                  // then the tail
                        }
                        else env = expf(-t / d.noiseDecay);
                        s += v.nf.Run(white, d.noiseMode) * d.noise * env * atk * (d.noiseMode == 1 ? 1.6f : 1.f);
                    }
                    // metal (six square waves through two filters)
                    if (d.metal > 0.f)
                    {
                        float m = 0.f;
                        for (int k = 0; k < 6; ++k)
                        {
                            v.phMetal[k] += metalBase * METAL[k] * dt; if (v.phMetal[k] >= 1.f) v.phMetal[k] -= 1.f;
                            m += v.phMetal[k] < 0.5f ? 1.f : -1.f;
                        }
                        m *= 1.f / 6.f;
                        m = v.mf2.Run(v.mf1.Run(m, 1), 2);
                        s += m * d.metal * 2.2f * expf(-t / d.metalDecay) * atk;
                    }
                    // bell (TR-808 cowbell)
                    if (d.bell > 0.f)
                    {
                        v.phb[0] += d.f0 * dt; if (v.phb[0] >= 1.f) v.phb[0] -= 1.f;
                        v.phb[1] += d.f0 * 1.4826f * dt; if (v.phb[1] >= 1.f) v.phb[1] -= 1.f;
                        float b = ((v.phb[0] < 0.5f ? 1.f : -1.f) + (v.phb[1] < 0.5f ? 1.f : -1.f)) * 0.5f;
                        b = v.bf.Run(b, 1);
                        float env = 0.65f * expf(-t / 0.012f) + 0.35f * expf(-t / d.bellDecay);
                        s += b * d.bell * 1.3f * env * atk;
                    }
                    // click
                    if (d.click > 0.f && t < 0.01f) s += v.cf.Run(white, 2) * d.click * expf(-t / 0.0015f);
                    // drive, lo-fi
                    if (d.drive > 0.01f) s = tanhf(s * (1.f + d.drive)) * driveN;
                    if (d.crush > 0.f)
                    {
                        v.holdCount += holdStep;
                        if (v.holdCount >= 1.f) { v.holdCount -= 1.f; v.hold = floorf(s * 64.f + 0.5f) / 64.f; }
                        s = v.hold;
                    }
                    // the end: a short fade instead of stopping dead
                    float left = v.len - t;
                    if (left < 0.005f) { s *= left > 0.f ? left / 0.005f : 0.f; if (left <= 0.f) v.on = false; }
                    s *= LV;
                    out[i * 2] += s * gl; out[i * 2 + 1] += s * gr;
                    v.t += dt;
                    if (!v.on) break;
                }
            }
        }

    private:
        static float Noise(uint32_t& seed) { seed = seed * 1664525u + 1013904223u; return (float)(int32_t)seed / 2147483648.f; }
        DrumVoice m_v[24];
        float m_pitch[NUM_DRUMS] = { 1, 1, 1, 1, 1, 1, 1 }, m_decay[NUM_DRUMS] = { 1, 1, 1, 1, 1, 1, 1 };
        float m_color[NUM_DRUMS] = { 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f }, m_level[NUM_DRUMS] = { 1, 1, 1, 1, 1, 1, 1 };
        float m_rate = 44100.f;
        int   m_kit = 0;
        uint32_t m_seed = 22222u;
    };
    // -----------------------------------------------------------------
    //  Metronome click
    // -----------------------------------------------------------------
    class Click
    {
    public:
        void Init(float rate) { m_rate = rate; m_t = 1.f; }
        void Hit(bool accent) { m_t = 0.f; m_freq = accent ? 1650.f : 1100.f; m_amp = accent ? 1.f : 0.7f; m_ph = 0.f; }
        void Render(float* out, int frames, float gain)
        {
            for (int i = 0; i < frames && m_t < 0.05f; ++i)
            {
                m_ph += m_freq / m_rate; if (m_ph >= 1.f) m_ph -= 1.f;
                float s = sinf(TWO_PI * m_ph) * expf(-m_t * 90.f) * m_amp * gain * 0.6f;
                out[i * 2] += s; out[i * 2 + 1] += s;
                m_t += 1.f / m_rate;
            }
        }
    private:
        float m_rate = 44100.f, m_t = 1.f, m_freq = 1000.f, m_amp = 1.f, m_ph = 0.f;
    };

    // -----------------------------------------------------------------
    //  Punch-in effects (like on the Pocket Operators / EP-133):
    //  hold one and it changes the WHOLE sound while held - drums, piano, loop.
    //  The last few seconds of sound are kept in a ring buffer; loops, stutter,
    //  reverse and scratch play back out of it, in time with the BPM.
    // -----------------------------------------------------------------
    inline const char* const* PunchNames()
    {
        static const char* const n[16] = {
            "Loop 1 Beat", "Loop 1/2", "Loop 1/4", "Loop 1/8", "Stutter", "Triplet Loop", "Unison", "Unison Low",
            "Octave Up", "Octave Down", "Scratch", "Scratch Fast", "Reverse", "Tape Stop", "Phone", "Echo Throw" };
        return n;
    }

    class Punch
    {
    public:
        void Init(float rate)
        {
            m_rate = rate;
            m_len = (int)(rate * 4.f);
            m_buf.assign((size_t)m_len * 2, 0.f);
            m_echo.assign((size_t)(rate * 3.f) * 2, 0.f);
            m_w = 0; m_mix = 0.f; m_fx = -1;
        }

        // fx: 0..15 = that effect held, -1 = none. samplesPerBeat from the BPM.
        void Process(float* io, int frames, int fx, double samplesPerBeat)
        {
            if (m_buf.empty()) return;
            if (fx != m_fx)
            {
                if (fx >= 0)
                {
                    if (m_fx >= 0 && m_mix > 0.f) m_mix = 0.f;           // another effect: fade it in fresh
                    m_anchor = m_w; m_t = 0; m_readPos = (double)m_w; m_speed = 1.0;
                    for (int c = 0; c < 2; ++c) { m_ph[c][0] = 0.f; m_ph[c][1] = 0.5f; }
                    m_used = fx;
                }
                m_fx = fx;
            }
            const float fade = 1.f / (0.006f * m_rate);
            double spb = samplesPerBeat < 1000.0 ? 1000.0 : samplesPerBeat;
            int echoLen = (int)(m_echo.size() / 2);
            int echoD = (int)(spb * 0.75); if (echoD >= echoLen - 1) echoD = echoLen - 2;
            for (int i = 0; i < frames; ++i)
            {
                float dry[2] = { io[i * 2], io[i * 2 + 1] };
                size_t wi = (size_t)(m_w % (uint64_t)m_len);
                m_buf[wi * 2] = dry[0]; m_buf[wi * 2 + 1] = dry[1];

                float target = m_fx >= 0 ? 1.f : 0.f;
                if (m_mix < target) { m_mix += fade; if (m_mix > 1.f) m_mix = 1.f; }
                else if (m_mix > target) { m_mix -= fade; if (m_mix < 0.f) m_mix = 0.f; }

                float wet[2] = { dry[0], dry[1] };
                float send = 0.f;
                if (m_mix > 0.f) Effect(m_used, dry, wet, spb, send);

                // echo throw: what goes in while held keeps echoing after you let go
                size_t er = (size_t)((m_ew + (uint64_t)echoLen - (uint64_t)echoD) % (uint64_t)echoLen);
                size_t ew = (size_t)(m_ew % (uint64_t)echoLen);
                float e[2] = { m_echo[er * 2], m_echo[er * 2 + 1] };
                m_echo[ew * 2]     = dry[1] * send * m_mix + e[1] * 0.55f;      // ping-pong: sides swap
                m_echo[ew * 2 + 1] = dry[0] * send * m_mix + e[0] * 0.55f;
                ++m_ew;

                for (int c = 0; c < 2; ++c) io[i * 2 + c] = dry[c] + (wet[c] - dry[c]) * m_mix + e[c] * 0.7f;
                ++m_w; ++m_t;
            }
        }

    private:
        float ReadAt(double pos, int c) const                     // pos = absolute sample number
        {
            if (pos < 0) pos = 0;
            if (pos > (double)m_w) pos = (double)m_w;
            if ((double)m_w - pos >= (double)(m_len - 2)) pos = (double)m_w - (double)(m_len - 2);
            uint64_t a = (uint64_t)pos; float f = (float)(pos - (double)a);
            size_t i0 = (size_t)(a % (uint64_t)m_len), i1 = (size_t)((a + 1) % (uint64_t)m_len);
            return m_buf[i0 * 2 + c] + (m_buf[i1 * 2 + c] - m_buf[i0 * 2 + c]) * f;
        }

        double Loop(double len) const                             // position inside a loop that ends where the effect started
        {
            if (len > m_len - 4) len = m_len - 4;
            if (len < 32) len = 32;
            return (double)m_anchor - len + fmod((double)m_t, len);
        }

        // pitch shift: two read heads sliding through a short window, crossfaded
        float Shift(int c, int head, float ratio)
        {
            const float win = 0.06f * m_rate;
            float& ph = m_ph[c][head];
            ph += (1.f - ratio) / win;
            ph -= floorf(ph);
            float d = ph * win + 2.f;
            float g = sinf(3.14159265f * ph);
            return ReadAt((double)m_w - d, c) * g;
        }
        float Shifted(int c, float ratio) { return Shift(c, 0, ratio) + Shift(c, 1, ratio); }

        void Effect(int fx, const float* dry, float* wet, double spb, float& send)
        {
            switch (fx)
            {
            case 0: case 1: case 2: case 3: case 5:
            {
                static const double L[6] = { 1.0, 0.5, 0.25, 0.125, 0, 1.0 / 3.0 };
                double p = Loop(spb * L[fx]);
                wet[0] = ReadAt(p, 0); wet[1] = ReadAt(p, 1);
                break;
            }
            case 4:                                                     // stutter: 1/16 loop, chopped
            {
                double len = spb * 0.25;
                double p = Loop(len);
                float gate = fmod((double)m_t, len) < len * 0.5 ? 1.f : 0.f;
                wet[0] = ReadAt(p, 0) * gate; wet[1] = ReadAt(p, 1) * gate;
                break;
            }
            case 6: case 7:                                             // unison: two detuned copies (+ an octave down)
                for (int c = 0; c < 2; ++c)
                {
                    float up = Shift(c, 0, 1.012f), dn = Shift(c, 1, 0.988f);
                    wet[c] = dry[c] * 0.6f + (c ? up : dn) * 0.55f + (c ? dn : up) * 0.25f;
                    if (fx == 7) wet[c] = wet[c] * 0.6f + Shifted(c, 0.5f) * 0.4f;
                }
                break;
            case 8: case 9:
                for (int c = 0; c < 2; ++c) wet[c] = Shifted(c, fx == 8 ? 2.f : 0.5f);
                break;
            case 10: case 11:                                           // scratch: back and forth like a record
            {
                float f = fx == 10 ? 2.6f : 6.f, depth = fx == 10 ? 0.12f : 0.05f;
                double p = (double)m_anchor - depth * m_rate * (1.0 + sin(6.2831853 * f * (double)m_t / m_rate));
                wet[0] = ReadAt(p, 0); wet[1] = ReadAt(p, 1);
                break;
            }
            case 12:                                                    // reverse: backwards from where you pressed
            {
                double len = spb * 2.0; if (len > m_len * 0.8) len = m_len * 0.8;
                double p = (double)m_anchor - fmod((double)m_t, len) - 1.0;
                wet[0] = ReadAt(p, 0); wet[1] = ReadAt(p, 1);
                break;
            }
            case 13:                                                    // tape stop: slows down to nothing
            {
                m_speed -= 1.0 / (0.8 * m_rate); if (m_speed < 0) m_speed = 0;
                m_readPos += m_speed;
                float g = (float)(m_speed < 0.15 ? m_speed / 0.15 : 1.0);
                wet[0] = ReadAt(m_readPos, 0) * g; wet[1] = ReadAt(m_readPos, 1) * g;
                break;
            }
            case 14:                                                    // phone: only the middle frequencies, a bit dirty
                for (int c = 0; c < 2; ++c)
                {
                    m_hp[c] += (dry[c] - m_hp[c]) * 0.06f;
                    float x = dry[c] - m_hp[c];
                    m_lp[c] += (x - m_lp[c]) * 0.3f;
                    wet[c] = tanhf(m_lp[c] * 3.f) * 0.6f;
                }
                break;
            case 15:                                                    // echo throw: sound goes into the echo while held
                send = 1.f;
                break;
            default: break;
            }
        }

        float m_rate = 44100.f;
        std::vector<float> m_buf, m_echo;
        int m_len = 0;
        uint64_t m_w = 0, m_anchor = 0, m_t = 0, m_ew = 0;
        int m_fx = -1, m_used = -1;
        float m_mix = 0.f;
        float m_ph[2][2] = {};
        double m_readPos = 0.0, m_speed = 1.0;
        float m_hp[2] = {}, m_lp[2] = {};
    };

    // -----------------------------------------------------------------
    //  Extra synth engines in the spirit of the OP-1
    //    0 FM      - a sine that wobbles another sine: bells, e-pianos, metal
    //    1 String  - plucked string (Karplus-Strong): a short noise burst ringing in a delay line
    //    2 Pulse   - square wave whose width moves (PWM) + a sub oscillator
    //    3 Speak   - a singing robot voice (PO-35 speak): a buzz through three
    //                vowel filters; A = vowel a-e-i-o-u, B = babble (it talks)
    //    4 Sampler - your own sample (PO-33 K.O.), played across the keys (C4 = as recorded)
    //  Param A / B (0..100) change the character (see TeParamName).
    // -----------------------------------------------------------------
    inline const char* TeParamName(int engine, int which)
    {
        static const char* n[5][2] = { { "FM AMOUNT", "FM RATIO" }, { "SUSTAIN", "BRIGHT" }, { "PWM", "SUB OCT" }, { "VOWEL", "BABBLE" }, { "START", "TUNE" } };
        return n[engine < 0 ? 0 : engine > 4 ? 4 : engine][which & 1];
    }

    class TeSynth
    {
    public:
        static constexpr int VOICES = 24;
        void Init(float rate) { m_rate = rate; for (V& v : m_v) { v.on = false; v.ks.assign(4096, 0.f); } }
        void SetParams(int a, int b) { m_a = (float)Clamp(a) / 100.f; m_b = (float)Clamp(b) / 100.f; }
        // the K.O. sample (mono). The caller keeps the data alive until it sets another one.
        void SetSampleStart(int pct) { m_smpStart = (float)Clamp(pct) / 100.f; }
        void SetSampleOneShot(bool on) { m_sampleOneShot=on; }
        void SetSample(const float* data, int frames, float rate) { m_smp = data; m_smpFrames = frames; m_smpRate = rate; for (V& v : m_v) if (v.engine == 4) v.on = false; }
        void SetGain(float g) { m_gain = g; }

        void NoteOn(int engine, int key, int vel)
        {
            if (key < 0 || key > 127 || vel <= 0 || m_v[0].ks.empty()) return;
            for (V& v : m_v) if (v.on && v.key == key && !v.rel && !v.oneShot) Release(v, 0.03f);
            V* use = &m_v[0];
            for (V& v : m_v) { if (!v.on) { use = &v; break; } if (v.env * (v.rel ? 0.1f : 1.f) < use->env * (use->rel ? 0.1f : 1.f)) use = &v; }
            V& v = *use;
            float freq = 440.f * powf(2.f, ((float)key - 69.f) / 12.f);
            v.on = true; v.rel = false; v.held = true; v.sus = false; v.key = key; v.engine = engine;
            v.oneShot=engine==4&&m_sampleOneShot;
            v.inc = freq / m_rate; v.ph = 0.f; v.ph2 = 0.f; v.lfo = 0.f;
            v.amp = powf((float)vel / 127.f, 1.4f) * 0.35f * m_gain;
            v.env = 0.f; v.att = 1.f / (0.002f * m_rate); v.attacking = true;
            v.dec = expf(-6.9f / ((engine == 0 ? 2.5f : 4.f) * m_rate));
            v.relMul = 1.f;
            v.fastReleaseStep=0;
            v.idx = m_a * 9.f * (0.5f + 0.5f * (float)vel / 127.f);
            v.idxMul = expf(-1.f / (0.35f * m_rate));
            v.idxFloor = v.idx * 0.3f;
            v.ratio = 0.5f + floorf(m_b * 13.f + 0.5f) * 0.5f;          // 0.5 .. 7 in half steps of the ratio
            v.pan = ((float)key - 64.f) / 64.f * 0.3f;
            if (engine == 3) { v.dec = 1.f; v.att = 1.f / (0.03f * m_rate); v.vowel = m_a * 4.f; v.babble = 0.f; for (int k = 0; k < 3; ++k) v.f1[k] = v.f2[k] = 0.f; }
            if (engine == 4)
            {
                if (!m_smp || m_smpFrames < 64) { v.on = false; return; }
                v.pos = (double)(m_smpStart * 0.9f) * m_smpFrames;          // START: skip into the sample
                v.step = pow(2.0, ((double)key - 60.0 + (double)(m_b - 0.5f) * 24.0) / 12.0) * m_smpRate / m_rate;   // TUNE: +-1 octave
                v.dec = 1.f; v.att = 1.f / (0.002f * m_rate);
            }
            if (engine == 1)                                           // pluck: fill the string with filtered noise
            {
                float len = m_rate / freq;
                if (len > 4000.f) len = 4000.f;
                if (len < 2.f) len = 2.f;
                v.ksLen = len; v.ksPos = 0;
                float lp = 0.f, k = 0.15f + 0.85f * m_b;
                int n = (int)len + 2;
                for (int i = 0; i < n; ++i) { lp += (Noise() - lp) * k; v.ks[(size_t)i] = lp; }
                v.ksLast = 0.f;
                v.damp = 0.990f + 0.0095f * m_a;
            }
        }

        void NoteOff(int key)
        {
            for (V& v : m_v) if (v.on && v.key == key && v.held) { v.held = false; if(v.oneShot) continue; if(v.engine==4) Release(v,0.004f); else if (m_sustain) v.sus = true; else Release(v, v.engine == 1 ? 0.12f : 0.25f); }
        }
        void Sustain(bool on)
        {
            m_sustain = on;
            if (!on) for (V& v : m_v) if (v.on && v.sus && !v.held) { v.sus = false; Release(v, v.engine == 1 ? 0.12f : 0.25f); }
        }
        void AllOff() { for (V& v : m_v) v.on = false; m_sustain = false; }
        int  ActiveVoices() const { int n = 0; for (const V& v : m_v) n += v.on ? 1 : 0; return n; }

        void Render(float* out, int frames)
        {
            for (V& v : m_v)
            {
                if (!v.on) continue;
                float gl = sqrtf(0.5f * (1.f - v.pan)), gr = sqrtf(0.5f * (1.f + v.pan));
                for (int i = 0; i < frames; ++i)
                {
                    if (v.attacking) { v.env += v.att; if (v.env >= 1.f) { v.env = 1.f; v.attacking = false; } }
                    else if(v.rel&&v.fastReleaseStep>0) { v.env-=v.fastReleaseStep; if(v.env<=0) {v.on=false;break;} }
                    else v.env *= v.rel ? v.relMul : (v.engine == 1 ? 1.f : v.dec);
                    float s = 0.f;
                    switch (v.engine)
                    {
                    case 0:                                             // FM
                    {
                        v.ph2 += v.inc * v.ratio; v.ph2 -= floorf(v.ph2);
                        float mod = sinf(6.2831853f * v.ph2) * v.idx;
                        v.idx = v.idxFloor + (v.idx - v.idxFloor) * v.idxMul;      // bright at the start, then mellower
                        v.ph += v.inc; v.ph -= floorf(v.ph);
                        s = sinf(6.2831853f * v.ph + mod);
                        break;
                    }
                    case 1:                                             // string
                    {
                        int L = (int)v.ksLen;
                        float x = v.ks[(size_t)v.ksPos];
                        float y = (x + v.ksLast) * 0.5f * v.damp;
                        v.ksLast = x;
                        v.ks[(size_t)v.ksPos] = y;
                        if (++v.ksPos >= L) v.ksPos = 0;
                        s = x * 1.6f;
                        break;
                    }
                    case 3:                                             // speak: buzz -> 3 vowel filters
                    {
                        static const float F[5][3] = { { 730, 1090, 2440 }, { 530, 1840, 2480 }, { 270, 2290, 3010 }, { 570, 840, 2410 }, { 300, 870, 2240 } };
                        if (m_b > 0.02f)                                // babble: the vowel wanders like talking
                        {
                            v.lfo += (1.5f + 9.f * m_b) / m_rate;
                            if (v.lfo >= 1.f) { v.lfo -= 1.f; v.babble = Noise() * 2.f + 2.f; }
                            v.vowel += (v.babble - v.vowel) * 0.0015f;
                        }
                        else v.vowel += (m_a * 4.f - v.vowel) * 0.002f;
                        float vw = v.vowel < 0 ? 0 : v.vowel > 4 ? 4 : v.vowel;
                        int a = (int)vw; if (a > 3) a = 3;
                        float fr = vw - (float)a;
                        v.ph += v.inc * (1.f + 0.004f * sinf(6.2831853f * v.ph2)); v.ph -= floorf(v.ph);
                        v.ph2 += 5.5f / m_rate; v.ph2 -= floorf(v.ph2);
                        float src = 2.f * v.ph - 1.f - Blep(v.ph, v.inc);
                        float out = 0.f;
                        static const float G[3] = { 1.f, 0.55f, 0.3f }, Q[3] = { 0.12f, 0.09f, 0.07f };
                        for (int k = 0; k < 3; ++k)
                        {
                            float fc = F[a][k] + (F[a + 1][k] - F[a][k]) * fr;
                            float f = 2.f * sinf(3.14159265f * fc / m_rate);
                            v.f1[k] += f * v.f2[k];                         // state-variable filter, band-pass
                            float hp = src - v.f1[k] - Q[k] * v.f2[k];
                            v.f2[k] += f * hp;
                            out += v.f2[k] * G[k];
                        }
                        s = out * 0.35f;
                        break;
                    }
                    case 4:                                             // sampler
                    {
                        int idx = (int)v.pos;
                        if (!m_smp || idx + 1 >= m_smpFrames) { v.on = false; s = 0.f; break; }
                        float f = (float)(v.pos - (double)idx);
                        s = (m_smp[idx] + (m_smp[idx + 1] - m_smp[idx]) * f) * 2.2f;
                        int left = m_smpFrames - idx;
                        if (left < 600) s *= (float)left / 600.f;           // no click at the end
                        v.pos += v.step;
                        break;
                    }
                    default:                                            // pulse
                    {
                        v.lfo += 0.7f / m_rate; v.lfo -= floorf(v.lfo);
                        float width = 0.5f + 0.42f * m_a * sinf(6.2831853f * v.lfo);
                        v.ph += v.inc; v.ph -= floorf(v.ph);
                        v.ph2 += v.inc * 0.5f; v.ph2 -= floorf(v.ph2);
                        float edge = v.ph - width; if (edge < 0) edge += 1.f;
                        float subEdge = v.ph2 - 0.5f; if (subEdge < 0) subEdge += 1.f;
                        float p = (v.ph < width ? 1.f : -1.f) + Blep(v.ph, v.inc) - Blep(edge, v.inc);
                        float sub = (v.ph2 < 0.5f ? 1.f : -1.f) + Blep(v.ph2, v.inc * 0.5f) - Blep(subEdge, v.inc * 0.5f);
                        v.lp += ((p * 0.6f + sub * 0.5f * m_b) - v.lp) * 0.25f;     // round the edges a little
                        s = v.lp;
                        break;
                    }
                    }
                    s *= v.env * v.amp;
                    out[i * 2] += s * gl; out[i * 2 + 1] += s * gr;
                }
                if (v.engine == 1 && !v.attacking && !v.rel)              // a string dies by itself
                {
                    float peak = 0.f; for (int k = 0; k < (int)v.ksLen; k += 8) peak = fmaxf(peak, fabsf(v.ks[(size_t)k]));
                    if (peak < 0.0005f) v.on = false;
                }
                if (v.env < 0.0003f && !v.attacking) v.on = false;
            }
        }

    private:
        static float Blep(float phase, float increment)
        {
            if (phase < increment) { float x = phase / increment; return x + x - x * x - 1.f; }
            if (phase > 1.f - increment) { float x = (phase - 1.f) / increment; return x * x + x + x + 1.f; }
            return 0.f;
        }
        struct V
        {
            bool on = false, rel = false, held = false, sus = false, attacking = false, oneShot=false;
            int key = 0, engine = 0;
            float inc = 0, ph = 0, ph2 = 0, lfo = 0, lp = 0;
            float amp = 0, env = 0, att = 0, dec = 1, relMul = 1;
            float fastReleaseStep = 0;
            float idx = 0, idxMul = 1, idxFloor = 0, ratio = 1, pan = 0;
            std::vector<float> ks; float ksLen = 2, ksLast = 0, damp = 0.995f; int ksPos = 0;
            float vowel = 0, babble = 0, f1[3] = {}, f2[3] = {};
            double pos = 0, step = 1;
        };
        static int Clamp(int x) { return x < 0 ? 0 : x > 100 ? 100 : x; }
        void Release(V& v, float sec) { v.rel = true; v.attacking = false; v.relMul = expf(-6.9f / (sec * m_rate)); if(v.engine==4&&sec<=0.01f) v.fastReleaseStep=v.env/(std::max)(1.f,sec*m_rate); }
        float Noise() { m_seed = m_seed * 1664525u + 1013904223u; return (float)(int32_t)m_seed / 2147483648.f; }
        V m_v[VOICES];
        float m_rate = 44100.f, m_a = 0.5f, m_b = 0.5f, m_gain = 1.f;
        const float* m_smp = nullptr; int m_smpFrames = 0; float m_smpRate = 44100.f, m_smpStart = 0.f;
        bool m_sustain = false;
        bool m_sampleOneShot = false;
        uint32_t m_seed = 4242u;
    };

    // -----------------------------------------------------------------
    //  Jam Band (auto accompaniment): chords of the left hand -> drums, bass, chords
    // -----------------------------------------------------------------
    struct ChordType { const char* suffix; int n; int iv[5]; };
    inline const ChordType* ChordTypes(int& count)
    {
        static const ChordType t[] = {
            { "", 3, { 0, 4, 7 } },        { "m", 3, { 0, 3, 7 } },       { "7", 4, { 0, 4, 7, 10 } },    { "maj7", 4, { 0, 4, 7, 11 } },
            { "m7", 4, { 0, 3, 7, 10 } },  { "dim", 3, { 0, 3, 6 } },     { "aug", 3, { 0, 4, 8 } },      { "sus4", 3, { 0, 5, 7 } },
            { "sus2", 3, { 0, 2, 7 } },    { "5", 2, { 0, 7 } },          { "m7b5", 4, { 0, 3, 6, 10 } }, { "6", 4, { 0, 4, 7, 9 } },
            { "m6", 4, { 0, 3, 7, 9 } },   { "dim7", 4, { 0, 3, 6, 9 } }, { "9", 5, { 0, 4, 7, 10, 2 } },
        };
        count = (int)(sizeof(t) / sizeof(t[0]));
        return t;
    }

    // held notes (pitch classes as bits) -> chord type, root. One key = a major chord on it.
    inline int DetectChord(int mask, int lowestPc, int& root)
    {
        int count = 0;
        const ChordType* t = ChordTypes(count);
        root = lowestPc;
        if (!mask) return 0;
        int bits = 0; for (int i = 0; i < 12; ++i) bits += (mask >> i) & 1;
        if (bits == 1) return 0;
        auto shape = [](const ChordType& c) { int m = 0; for (int i = 0; i < c.n; ++i) m |= 1 << (c.iv[i] % 12); return m; };
        // 1. exactly a known chord (the bass note first, so inversions get their real root)
        for (int pass = 0; pass < 2; ++pass)
            for (int r0 = 0; r0 < 12; ++r0)
            {
                int r = (lowestPc + r0) % 12;
                if (!(mask & (1 << r))) continue;
                int rot = ((mask >> r) | (mask << (12 - r))) & 0xFFF;
                for (int k = 0; k < count; ++k)
                    if (pass == 0 ? shape(t[k]) == rot : (shape(t[k]) & rot) == rot && t[k].n <= bits + 1)
                    { root = r; return k; }
            }
        return 0;                                                          // unknown: major on the lowest note
    }

    struct JamStyle { const char* name; int drums; const char* bass; const char* keys; int keysVoice, bassVoice; float keysVel; };
    inline const JamStyle* JamStyles(int& count)
    {
        // 16 steps per bar.  bass: R root, 5 fifth, O octave, 3 third, 7 seventh, - hold, . off
        //                    keys: X chord (held), x short stab, - hold, . off
        // voices = PianoSynth instruments (1 e-piano, 2 organ, 3 synth, 6 strings, 8 brass, 13 bass, 14 warm pad)
        static const JamStyle s[] = {
            { "Pop",      1, "R--.R-5-R--.R-5-", "X-------X-------",  1, 13, 0.55f },
            { "Rock",     0, "R.R.R.R.R.R.R.R.", "X--xX--xX--xX--x",  2, 13, 0.50f },
            { "Funk",     8, "R..R..O.R.5..R7.", "..x...x...x..x.x",  1, 13, 0.70f },
            { "Bossa Nova", 6, "R--5R--5R--5R--5", "x..x..x...x..x..", 1, 13, 0.55f },
            { "Reggae",   9, "R.....R.5...R...", "..x...x...x...x.",  2, 13, 0.60f },
            { "Ballad",   9, "R-------5-------", "X---------------",  6, 13, 0.45f },
            { "EDM",      3, "..R...R...R...R.", "X---X---X---X---", 14, 13, 0.55f },
            { "Hip-Hop",  2, "R.....R..R..5...", "X-------X-------",  1, 13, 0.50f },
            { "Disco",    4, "RO.ORO.ORO.ORO.O", "..x...x...x...x.",  8, 13, 0.55f },
            { "Shuffle", 10, "R.3.5.O.R.3.5.O.", "x..x..x..x..x..x",  2, 13, 0.55f },
        };
        count = (int)(sizeof(s) / sizeof(s[0]));
        return s;
    }

    // -----------------------------------------------------------------
    //  Magic Keys: scales
    // -----------------------------------------------------------------
    struct Scale { const char* name; int n; int deg[7]; };
    inline const Scale* Scales(int& count)
    {
        static const Scale s[] = {
            { "Major", 7, { 0, 2, 4, 5, 7, 9, 11 } },          { "Minor", 7, { 0, 2, 3, 5, 7, 8, 10 } },
            { "Pentatonic Major", 5, { 0, 2, 4, 7, 9 } },       { "Pentatonic Minor", 5, { 0, 3, 5, 7, 10 } },
            { "Blues", 6, { 0, 3, 5, 6, 7, 10 } },              { "Dorian", 7, { 0, 2, 3, 5, 7, 9, 10 } },
            { "Harmonic Minor", 7, { 0, 2, 3, 5, 7, 8, 11 } },  { "Japanese (In)", 5, { 0, 1, 5, 7, 8 } },
            { "Arabic (Hijaz)", 7, { 0, 1, 4, 5, 7, 8, 10 } },  { "Whole Tone", 6, { 0, 2, 4, 6, 8, 10 } },
        };
        count = (int)(sizeof(s) / sizeof(s[0]));
        return s;
    }

    // the nearest allowed note (allowed = 12 bits of pitch classes). Ties go down.
    inline int SnapToMask(int key, int allowed)
    {
        if (!allowed) return key;
        for (int d = 0; d < 7; ++d)
        {
            if (key - d >= 0 && (allowed >> ((key - d) % 12) & 1)) return key - d;
            if (key + d <= 127 && (allowed >> ((key + d) % 12) & 1)) return key + d;
        }
        return key;
    }

    // -----------------------------------------------------------------
    //  Chords: one key -> several (semitones above the key)
    // -----------------------------------------------------------------
    inline int ChordNotes(int mode, int out[6])
    {
        static const int shapes[][6] = {
            { 0, -1 },                       // 0 off
            { 0, 4, 7, -1 },                 // major
            { 0, 3, 7, -1 },                 // minor
            { 0, 7, 12, -1 },                // power chord
            { 0, 4, 7, 11, -1 },             // maj7
            { 0, 3, 7, 10, -1 },             // m7
            { 0, 4, 7, 10, -1 },             // 7
            { 0, 5, 7, -1 },                 // sus4
            { 0, 12, -1 },                   // + octave up
            { -12, 0, -1 },                  // + octave down
            { -12, 0, 12, -1 },              // 3 octaves
            { 0, 7, -1 },                    // + fifth
            { 0, 4, 7, 14, -1 },             // add9
        };
        int count = (int)(sizeof(shapes) / sizeof(shapes[0]));
        if (mode < 0 || mode >= count) mode = 0;
        int n = 0;
        for (int i = 0; i < 6 && shapes[mode][i] != -1; ++i) out[n++] = shapes[mode][i];
        return n;
    }

    // -----------------------------------------------------------------
    //  Arpeggiator: which note(s) to play on each step
    // -----------------------------------------------------------------
    class Arp
    {
    public:
        enum { UP, DOWN, UPDOWN, RANDOM, PLAYED, CHORD, DOWNUP, CONVERGE };

        void Clear() { m_held.clear(); m_step = 0; }
        bool Empty() const { return m_held.empty(); }
        void Add(int key, int vel)
        {
            for (auto& h : m_held) if (h.key == key) { h.vel = vel; return; }
            m_held.push_back({ key, vel });
            m_lastVel = vel;
        }
        void Remove(int key)
        {
            for (size_t i = 0; i < m_held.size(); ++i) if (m_held[i].key == key) { m_held.erase(m_held.begin() + (long)i); return; }
        }
        int LastVel() const { return m_lastVel; }

        // the notes for the next step (several for CHORD), returns how many.
        // Every note keeps the velocity its key was played with (copies an octave up too).
        int Next(int pattern, int octaves, int out[16], int vels[16])
        {
            if (m_held.empty()) return 0;
            if (octaves < 1) octaves = 1;
            if (octaves > 4) octaves = 4;
            std::vector<Held> base(m_held.begin(), m_held.end());
            if (pattern != PLAYED)
                std::sort(base.begin(), base.end(), [](const Held& x, const Held& y) { return x.key < y.key; });
            std::vector<Held> seq;
            for (int o = 0; o < octaves; ++o) for (const Held& h : base) { int x = h.key + 12 * o; if (x <= 127) seq.push_back({ x, h.vel }); }
            if (seq.empty()) return 0;
            int n = (int)seq.size();
            if (pattern == CHORD)
            {
                int o = (int)(m_step % (unsigned)octaves), c = 0;
                for (const Held& h : base) { int x = h.key + 12 * o; if (x <= 127 && c < 16) { out[c] = x; vels[c] = h.vel; ++c; } }
                ++m_step;
                return c;
            }
            int idx = 0;
            unsigned s = m_step++;
            switch (pattern)
            {
            default:
            case UP: case PLAYED: idx = (int)(s % (unsigned)n); break;
            case DOWN: idx = n - 1 - (int)(s % (unsigned)n); break;
            case UPDOWN: { int len = n > 1 ? 2 * n - 2 : 1; int p = (int)(s % (unsigned)len); idx = p < n ? p : len - p; break; }
            case DOWNUP: { int len = n > 1 ? 2 * n - 2 : 1; int p = (int)(s % (unsigned)len); idx = n - 1 - (p < n ? p : len - p); break; }
            case RANDOM: m_seed = m_seed * 1664525u + 1013904223u; idx = (int)((m_seed >> 16) % (unsigned)n); break;
            case CONVERGE: { int p = (int)(s % (unsigned)n); idx = (p & 1) ? n - 1 - p / 2 : p / 2; break; }
            }
            out[0] = seq[(size_t)idx].key;
            vels[0] = seq[(size_t)idx].vel;
            return 1;
        }

    private:
        struct Held { int key, vel; };
        std::vector<Held> m_held;
        unsigned m_step = 0;
        unsigned m_seed = 777u;
        int m_lastVel = 100;
    };
}
