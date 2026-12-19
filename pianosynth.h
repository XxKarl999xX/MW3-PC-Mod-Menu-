#pragma once
// =====================================================================
//  pianosynth.h - the menu's own small synthesizer (only used by piano.cpp)
//
//  It does not play recordings; every voice is a "wavetable": one period
//  of a wave made of a few harmonics (overtones), read out at the speed of
//  the note's pitch. Two tables per voice - a bright one and a mellow one -
//  are mixed, and the mix moves from bright to mellow while the note dies
//  away, the way a struck string loses its high overtones first.
//
//  Voices can also have a slow attack (pads), a second slightly detuned
//  oscillator (unison: wide, "fat" sound), vibrato and tremolo.
//  "Synth Lab" is a voice you build yourself: wave, ADSR envelope, detune.
//
//  Header only and plain C++, so it can be tested without Windows.
// =====================================================================
#include <cmath>
#include <cstring>
#include <cstdint>

namespace PianoSynth
{
    constexpr int   TABLE  = 2048;           // samples in one period
    constexpr int   BANDS  = 10;             // pitch ranges with their own tables (stops high notes from sounding harsh)
    constexpr int   VOICES = 64;             // notes that can sound at once
    constexpr int   LEGACY_INSTRUMENTS = 16;
    constexpr int   NUM_INSTRUMENTS = 32;
    constexpr int   LAB = 15;                // "Synth Lab" - the one you set up yourself
    constexpr int   LAB_WAVES = 5;           // saw, square, triangle, sine, supersaw

    inline const char* const* Names()
    {
        static const char* const n[NUM_INSTRUMENTS] = {
            "Grand Piano", "Electric Piano", "Organ", "Synth", "Music Box", "Vibraphone", "Strings Pad", "Choir Aah",
            "Brass", "Harp", "Harpsichord", "Marimba", "8-Bit Square", "Synth Bass", "Warm Pad", "Synth Lab (yours)",
            "Flute", "Clarinet", "Oboe", "Harmonica", "Accordion", "Reed Electric Piano", "Clavinet", "Nylon Guitar",
            "Steel Guitar", "Electric Bass", "Round Sub Bass", "Saw Lead", "Soft Triangle Lead", "Analog Strings", "Cathedral Organ", "Celesta" };
        return n;
    }
    inline const char* const* LabWaveNames()
    {
        static const char* const n[LAB_WAVES] = { "Saw", "Square", "Triangle", "Sine", "Supersaw" };
        return n;
    }

    // Synth Lab settings (as the menu shows them)
    struct Lab
    {
        int wave = 0;            // see LabWaveNames
        int attackMs = 10, decayMs = 400, sustain = 70, releaseMs = 300;
        int detune = 12;         // cents between the two oscillators (0 = one oscillator)
        int vibrato = 0;         // 0..100
        int octave = 0;          // -2..2
        int bright = 70;         // 0..100: how many overtones
    };

    // how an instrument behaves
    struct Shape
    {
        float attack;            // seconds to full volume
        float sustain;           // level the sound settles to while held (0 = dies away like a piano)
        float decayBase;         // seconds to -60 dB for the lowest key ...
        float decayHalf;         // ... halves every this many half steps (0 = same for all keys)
        float brightSec;         // how fast the bright part fades (seconds)
        float bright0, brightVel;// brightness at the start: bright0 + brightVel * velocity
        float release;           // seconds after letting go
        float amp, velCurve;     // loudness, how much velocity matters (0 = not at all)
        float detuneCents;       // second oscillator (0 = off)
        float vibHz, vibDepth;   // vibrato (depth = fraction of the pitch)
        float tremHz, tremDepth; // tremolo
        int   octave;            // played this many octaves lower/higher
    };

    inline const Shape& ShapeOf(int instr)
    {
        static const Shape s[NUM_INSTRUMENTS] = {
            //  att    sus   decay  half  bright  b0    bVel  rel   amp   vel   det  vibHz vibD    trHz tremD oct
            { 0.0015f, 0.f,  9.0f,  18.f, 0.18f, 0.35f, 0.65f, 0.35f, 0.32f, 1.6f, 0.f,  0.f, 0.f,    0.f, 0.f,  0 },   // Grand Piano (brightSec scaled below)
            { 0.0015f, 0.f,  6.2f,  24.f, 0.25f, 0.2f,  0.8f,  0.35f, 0.32f, 1.6f, 0.f,  0.f, 0.f,    0.f, 0.f,  0 },   // Electric Piano
            { 0.004f,  1.f,  1e6f,  0.f,  1e6f,  1.f,   0.f,   0.04f, 0.22f, 0.f,  0.f,  0.f, 0.f,    0.f, 0.f,  0 },   // Organ
            { 0.0015f, 0.f,  10.f,  0.f,  0.6f,  0.5f,  0.5f,  0.25f, 0.30f, 1.6f, 0.f,  0.f, 0.f,    0.f, 0.f,  0 },   // Synth
            { 0.001f,  0.f,  2.6f,  30.f, 0.15f, 0.6f,  0.4f,  0.9f,  0.40f, 1.3f, 0.f,  0.f, 0.f,    0.f, 0.f,  1 },   // Music Box
            { 0.002f,  0.f,  5.f,   30.f, 0.4f,  0.5f,  0.5f,  0.6f,  0.30f, 1.4f, 0.f,  0.f, 0.f,    5.5f, 0.35f, 0 }, // Vibraphone
            { 0.35f,   1.f,  1e6f,  0.f,  1e6f,  0.65f, 0.f,   0.8f,  0.16f, 0.6f, 9.f,  5.f, 0.0025f, 0.f, 0.f,  0 },  // Strings Pad
            { 0.25f,   1.f,  1e6f,  0.f,  1e6f,  0.7f,  0.f,   0.6f,  0.17f, 0.6f, 7.f,  5.2f, 0.004f, 0.f, 0.f,  0 },  // Choir Aah
            { 0.05f,   0.85f, 1.2f, 0.f,  0.5f,  0.4f,  0.6f,  0.15f, 0.22f, 1.2f, 4.f,  5.f, 0.002f, 0.f, 0.f,  0 },   // Brass
            { 0.001f,  0.f,  5.f,   20.f, 0.12f, 0.4f,  0.6f,  0.5f,  0.32f, 1.4f, 0.f,  0.f, 0.f,    0.f, 0.f,  0 },   // Harp
            { 0.001f,  0.f,  4.f,   30.f, 1.0f,  1.f,   0.f,   0.12f, 0.30f, 0.f,  3.f,  0.f, 0.f,    0.f, 0.f,  0 },   // Harpsichord
            { 0.001f,  0.f,  1.0f,  30.f, 0.06f, 0.5f,  0.5f,  0.2f,  0.36f, 1.3f, 0.f,  0.f, 0.f,    0.f, 0.f,  0 },   // Marimba
            { 0.001f,  1.f,  1e6f,  0.f,  1e6f,  1.f,   0.f,   0.03f, 0.14f, 0.f,  0.f,  0.f, 0.f,    0.f, 0.f,  0 },   // 8-Bit Square
            { 0.002f,  0.3f, 1.4f,  0.f,  0.12f, 0.2f,  0.8f,  0.12f, 0.46f, 1.2f, 6.f,  0.f, 0.f,    0.f, 0.f, -1 },   // Synth Bass
            { 0.8f,    1.f,  1e6f,  0.f,  1e6f,  0.5f,  0.f,   1.5f,  0.24f, 0.5f, 6.f,  0.3f, 0.002f, 0.f, 0.f, 0 },   // Warm Pad
            { 0.01f,   0.7f, 0.4f,  0.f,  1e6f,  0.7f,  0.f,   0.3f,  0.24f, 1.f,  12.f, 5.f, 0.f,    0.f, 0.f,  0 },   // Synth Lab (filled in from Lab)
            { 0.055f,  0.85f, 1.2f, 0.f,  1e6f,  0.3f,  0.35f,  0.16f, 0.30f, 0.9f, 0.f, 5.1f, 0.0015f, 0.f, 0.f, 0 }, // flute
            { 0.028f,  0.9f,  1.5f, 0.f,  1e6f,  0.4f,  0.4f,   0.16f, 0.25f, 1.f,  0.f, 5.f,  0.001f,  0.f, 0.f, 0 }, // clarinet
            { 0.035f,  0.82f, 1.4f, 0.f,  1e6f,  0.5f,  0.4f,   0.12f, 0.21f, 1.f,  0.f, 5.5f, 0.002f,  0.f, 0.f, 0 }, // oboe
            { 0.02f,   0.85f, 1.8f, 0.f,  1e6f,  0.5f,  0.5f,   0.12f, 0.24f, 0.9f, 3.f, 5.8f, 0.003f,  0.f, 0.f, 0 }, // harmonica
            { 0.045f,  0.95f, 1.5f, 0.f,  1e6f,  0.6f,  0.3f,   0.14f, 0.20f, 0.6f, 8.f, 0.f,  0.f,      0.f, 0.f, 0 }, // accordion
            { 0.002f,  0.f,   5.f,  30.f, 0.3f,  0.2f,  0.8f,   0.28f, 0.36f, 1.4f, 2.f, 0.f,  0.f,      4.f, 0.12f, 0 }, // reed EP
            { 0.001f,  0.f,   2.4f, 24.f, 0.08f, 0.5f,  0.5f,   0.065f,0.28f, 1.5f, 0.f, 0.f,  0.f,      0.f, 0.f, 0 }, // clavinet
            { 0.003f,  0.f,   4.8f, 24.f, 0.12f, 0.25f, 0.55f,  0.16f, 0.37f, 1.3f, 0.f, 0.f,  0.f,      0.f, 0.f, 0 }, // nylon
            { 0.001f,  0.f,   6.f,  24.f, 0.22f, 0.45f, 0.55f,  0.22f, 0.29f, 1.4f, 2.f, 0.f,  0.f,      0.f, 0.f, 0 }, // steel
            { 0.003f,  0.12f, 2.2f, 0.f,  0.09f, 0.2f,  0.8f,   0.10f, 0.46f, 1.2f, 0.f, 0.f,  0.f,      0.f, 0.f, -1 }, // electric bass
            { 0.012f,  0.8f,  0.7f, 0.f,  0.1f,  0.05f, 0.3f,   0.18f, 0.48f, 1.f,  0.f, 0.f,  0.f,      0.f, 0.f, -1 }, // sub
            { 0.008f,  0.75f, 0.7f, 0.f,  0.25f, 0.6f,  0.4f,   0.22f, 0.25f, 1.1f, 7.f, 5.f,  0.0015f, 0.f, 0.f, 0 }, // saw lead
            { 0.018f,  0.9f,  0.8f, 0.f,  1e6f,  0.3f,  0.3f,   0.25f, 0.34f, 1.f,  3.f, 4.f,  0.001f,  0.f, 0.f, 0 }, // triangle lead
            { 0.28f,   0.95f, 2.f,  0.f,  1e6f,  0.55f, 0.25f,  1.2f,  0.20f, 0.6f, 14.f,0.3f, 0.003f,  0.f, 0.f, 0 }, // analog strings
            { 0.012f,  1.f,   1e6f, 0.f,  1e6f,  0.85f, 0.15f,  0.35f, 0.20f, 0.2f, 2.f, 0.f,  0.f,      0.f, 0.f, 0 }, // organ
            { 0.001f,  0.f,   4.f,  26.f, 0.2f,  0.45f, 0.55f,  0.65f, 0.35f, 1.2f, 0.f, 0.f,  0.f,      0.f, 0.f, 1 }, // celesta
        };
        return s[instr < 0 || instr >= NUM_INSTRUMENTS ? 0 : instr];
    }

    struct Voice
    {
        bool     active = false;
        uint8_t  key = 0, instr = 0;
        float    phase = 0.f, phase2 = 0.f, inc = 0.f, inc2 = 0.f;
        float    amp = 0.f;                   // loudness from the velocity
        float    att = 0.f, attStep = 1.f;    // 0 -> 1 at the start
        float    dec = 1.f, decMul = 1.f, sus = 0.f;   // level = sus + (1 - sus) * dec
        float    rel = 1.f, relMul = 1.f;     // after letting go
        float    bright = 0.f, brightMul = 1.f;
        float    vibPh = 0.f, vibInc = 0.f, vibDepth = 0.f;
        float    trPh = 0.f, trInc = 0.f, trDepth = 0.f;
        float    uni = 0.f;                   // 0 = one oscillator, 0.5 = two
        bool     held = false, sustained = false, releasing = false;
        float    panL = 0.7f, panR = 0.7f;
        int      band = 0;
        int      table = 0;                   // which table set (instrument, or 16 + lab wave)
        float    release = 0.3f;
        uint32_t age = 0;
    };

    class Synth
    {
    public:
        void Init(int sampleRate)
        {
            m_rate = sampleRate > 8000 ? sampleRate : 44100;
            BuildAll();
            AllOff();
            m_ready = true;
        }

        void SetLab(const Lab& l) { m_lab = l; }
        void SetGain(float g) { m_gain = g; }

        void NoteOn(int instr, int key, int vel)
        {
            if (!m_ready || key < 0 || key > 127 || vel <= 0) return;
            if (instr < 0 || instr >= NUM_INSTRUMENTS) instr = 0;
            // the same key again: let the old note go quickly
            for (Voice& v : m_v) if (v.active && v.key == key && !v.releasing) Release(v, 0.03f);

            Voice* use = nullptr;
            for (Voice& v : m_v) if (!v.active) { use = &v; break; }
            if (!use)                                   // all busy: take the quietest one
            {
                float low = 1e9f;
                for (Voice& v : m_v) { float l = Level(v) * (v.releasing ? 0.1f : 1.f); if (l < low) { low = l; use = &v; } }
            }
            Shape sh = ShapeOf(instr);
            int table = instr;
            if (instr == LAB)
            {
                const Lab& L = m_lab;
                sh.attack = (float)Clamp(L.attackMs, 1, 5000) / 1000.f;
                sh.sustain = (float)Clamp(L.sustain, 0, 100) / 100.f;
                sh.decayBase = (float)Clamp(L.decayMs, 10, 10000) / 1000.f * 3.f;   // decay setting = time to fall most of the way
                sh.release = (float)Clamp(L.releaseMs, 5, 8000) / 1000.f;
                sh.detuneCents = (float)Clamp(L.detune, 0, 100);
                sh.vibDepth = (float)Clamp(L.vibrato, 0, 100) / 100.f * 0.01f;
                sh.octave = Clamp(L.octave, -2, 2);
                sh.bright0 = (float)Clamp(L.bright, 0, 100) / 100.f;
                table = NUM_INSTRUMENTS + Clamp(L.wave, 0, LAB_WAVES - 1);
                if (L.wave == 4 && sh.detuneCents < 20.f) sh.detuneCents = 20.f;   // supersaw: always wide
            }
            int playKey = key + sh.octave * 12;
            if (playKey < 0) playKey = 0;
            if (playKey > 127) playKey = 127;

            Voice& v = *use;
            float velN = (float)vel / 127.f;
            if (m_soft) velN *= 0.7f;
            v = Voice();
            v.active = true; v.key = (uint8_t)key; v.instr = (uint8_t)instr; v.table = table;
            v.inc = KeyFreq(playKey) * TABLE / (float)m_rate;
            if (sh.detuneCents > 0.f)
            {
                float r = powf(2.f, sh.detuneCents / 1200.f * 0.5f);
                v.inc2 = v.inc * r; v.inc /= r; v.uni = 0.5f;
                v.phase2 = 0.37f * TABLE;                   // the two oscillators do not start together
            }
            v.amp = (sh.velCurve > 0.f ? powf(velN, sh.velCurve) : 0.7f) * sh.amp;
            v.attStep = 1.f / (sh.attack * (float)m_rate);
            v.sus = sh.sustain;
            float decaySec = sh.decayHalf > 0.f ? sh.decayBase * powf(0.5f, ((float)playKey - 21.f) / sh.decayHalf) + 0.6f : sh.decayBase;
            v.decMul = DecayMul(decaySec);
            float brightSec = instr == 0 ? decaySec * 0.18f : sh.brightSec;
            v.bright = sh.bright0 + sh.brightVel * velN;
            if (v.bright > 1.f) v.bright = 1.f;
            v.brightMul = DecayMul(brightSec);
            v.vibInc = sh.vibHz / (float)m_rate; v.vibDepth = sh.vibDepth;
            v.trInc = sh.tremHz / (float)m_rate; v.trDepth = sh.tremDepth;
            v.release = sh.release;
            v.held = true;
            v.age = ++m_counter;
            int band = (playKey - 21) / 9;
            v.band = band < 0 ? 0 : band >= BANDS ? BANDS - 1 : band;
            float pan = ((float)key - 64.f) / 64.f * 0.35f;        // low notes a bit left, high notes a bit right
            v.panL = sqrtf(0.5f * (1.f - pan)); v.panR = sqrtf(0.5f * (1.f + pan));
        }

        void NoteOff(int key)
        {
            for (Voice& v : m_v)
                if (v.active && v.key == key && v.held)
                {
                    v.held = false;
                    if (m_sustain) v.sustained = true;
                    else Release(v, v.release);
                }
        }

        void Sustain(bool on)
        {
            m_sustain = on;
            if (on) return;
            for (Voice& v : m_v)
                if (v.active && v.sustained && !v.held) { v.sustained = false; Release(v, v.release); }
        }

        void Soft(bool on) { m_soft = on; }

        void AllOff()
        {
            for (Voice& v : m_v) v.active = false;
            m_sustain = false;
        }

        int ActiveVoices() const { int n = 0; for (const Voice& v : m_v) n += v.active ? 1 : 0; return n; }

        // ADDS 'frames' stereo samples (L, R, L, R ...) to 'out'
        void Render(float* out, int frames)
        {
            if (!m_ready) return;
            for (Voice& v : m_v)
            {
                if (!v.active) continue;
                const float* mellow = Tab(v.table, 0, v.band);
                const float* bright = Tab(v.table, 1, v.band);
                float g = v.amp * m_gain;
                for (int i = 0; i < frames; ++i)
                {
                    float vib = 1.f;
                    if (v.vibDepth > 0.f)
                    {
                        v.vibPh += v.vibInc; if (v.vibPh >= 1.f) v.vibPh -= 1.f;
                        vib = 1.f + v.vibDepth * FastSin(v.vibPh);
                    }
                    float s = Read(mellow, bright, v.phase, v.bright);
                    float s2 = 0.f;
                    if (v.uni > 0.f)
                    {
                        s2 = Read(mellow, bright, v.phase2, v.bright);
                        v.phase2 += v.inc2 * vib;
                        if (v.phase2 >= (float)TABLE) v.phase2 -= (float)TABLE;
                    }
                    float trem = 1.f;
                    if (v.trDepth > 0.f)
                    {
                        v.trPh += v.trInc; if (v.trPh >= 1.f) v.trPh -= 1.f;
                        trem = 1.f - v.trDepth * (0.5f + 0.5f * FastSin(v.trPh));
                    }
                    float env = v.att * (v.sus + (1.f - v.sus) * v.dec) * v.rel * trem * g;
                    if (v.uni > 0.f)
                    {
                        // two oscillators: a little more of one on each side = wide
                        out[i * 2]     += (s * 0.62f + s2 * 0.38f) * env * v.panL;
                        out[i * 2 + 1] += (s * 0.38f + s2 * 0.62f) * env * v.panR;
                    }
                    else
                    {
                        out[i * 2]     += s * env * v.panL;
                        out[i * 2 + 1] += s * env * v.panR;
                    }

                    v.phase += v.inc * vib;
                    if (v.phase >= (float)TABLE) v.phase -= (float)TABLE;
                    if (v.att < 1.f) { v.att += v.attStep; if (v.att > 1.f) v.att = 1.f; }
                    v.dec *= v.decMul;
                    v.bright *= v.brightMul;
                    if (v.releasing) v.rel *= v.relMul;
                }
                if (Level(v) < 0.0005f) v.active = false;
            }
        }

    private:
        static int   Clamp(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; }
        static float KeyFreq(int key) { return 440.f * powf(2.f, ((float)key - 69.f) / 12.f); }
        static int   BandTopKey(int band) { return 21 + band * 9 + 8 + (band == BANDS - 1 ? 40 : 0); }
        static float FastSin(float ph)            // ph 0..1, good enough for a slow wobble
        {
            float x = ph * 2.f - 1.f;              // -1..1
            return 4.f * x * (1.f - fabsf(x)) * -1.f;
        }
        float DecayMul(float sec) const { return sec > 1e5f ? 1.f : expf(-6.9f / (sec * (float)m_rate)); }     // -60 dB after 'sec'
        static float Level(const Voice& v) { return (v.sus + (1.f - v.sus) * v.dec) * v.rel * (v.att > 0.05f ? 1.f : 0.05f); }
        void Release(Voice& v, float sec) { v.releasing = true; v.relMul = DecayMul(sec < 0.01f ? 0.01f : sec); }

        static float Read(const float* mellow, const float* bright, float phase, float mix)
        {
            int   idx  = (int)phase;
            float frac = phase - (float)idx;
            float m = mellow[idx] + (mellow[idx + 1] - mellow[idx]) * frac;
            float b = bright[idx] + (bright[idx + 1] - bright[idx]) * frac;
            return m + (b - m) * mix;
        }

        // tables are shared by every Synth (the layer sound uses a second one)
        static constexpr int NUM_TABLES = NUM_INSTRUMENTS + LAB_WAVES;
        static float* Storage() { static float s[NUM_TABLES][2][BANDS][TABLE + 1]; return &s[0][0][0][0]; }
        static const float* Tab(int t, int brightVersion, int band) { return Storage() + (((size_t)t * 2 + brightVersion) * BANDS + band) * (TABLE + 1); }
        static bool& Built() { static bool b = false; return b; }

        static void BuildAll()
        {
            if (Built()) return;
            for (int t = 0; t < NUM_TABLES; ++t)
                for (int b = 0; b < BANDS; ++b)
                {
                    float maxFreq = KeyFreq(BandTopKey(b));
                    int limit = (int)(18000.f / maxFreq);            // highest harmonic that stays below 18 kHz
                    if (limit < 1) limit = 1;
                    BuildTable((float*)Tab(t, 0, b), t, false, limit);
                    BuildTable((float*)Tab(t, 1, b), t, true,  limit);
                }
            Built() = true;
        }

        static void BuildTable(float* t, int instr, bool brightVersion, int limit)
        {
            float h[64] = {};
            int n = 0;
            auto saw = [&](int count, float power) { n = count; for (int k = 1; k <= n; ++k) h[k - 1] = 1.f / powf((float)k, power); };
            auto odd = [&](int count, float power, bool alternate)
            {
                n = count;
                for (int k = 1; k <= n; ++k) h[k - 1] = (k & 1) ? (alternate && ((k / 2) & 1) ? -1.f : 1.f) / powf((float)k, power) : 0.f;
            };
            switch (instr)
            {
            default:
            case 0:     // Grand Piano
                if (brightVersion) { n = 18; for (int k = 1; k <= n; ++k) h[k - 1] = 1.f / powf((float)k, 1.15f) * (k % 7 == 0 ? 0.4f : 1.f); }
                else { n = 4; h[0] = 1.f; h[1] = 0.32f; h[2] = 0.12f; h[3] = 0.05f; }
                break;
            case 1:     // Electric Piano
                if (brightVersion) { n = 8; float a[8] = { 1.f, 0.55f, 0.3f, 0.45f, 0.12f, 0.08f, 0.3f, 0.05f }; memcpy(h, a, sizeof(a)); }
                else { n = 2; h[0] = 1.f; h[1] = 0.06f; }
                break;
            case 2:     // Organ ("888000000" style drawbars)
                { n = 8; float a[8] = { 1.f, 0.85f, 0.65f, 0.5f, 0.f, 0.4f, 0.f, 0.3f }; memcpy(h, a, sizeof(a)); }
                break;
            case 3:     // Synth (saw wave)
                if (brightVersion) saw(24, 1.f); else saw(6, 2.f);
                break;
            case 4:     // Music Box: a pure tone with a "tinkle" high above it
                if (brightVersion) { n = 7; h[0] = 1.f; h[2] = 0.15f; h[4] = 0.2f; h[6] = 0.12f; }
                else { n = 1; h[0] = 1.f; }
                break;
            case 5:     // Vibraphone: fundamental + the 4th harmonic of a tuned bar
                if (brightVersion) { n = 10; h[0] = 1.f; h[3] = 0.4f; h[9] = 0.12f; }
                else { n = 4; h[0] = 1.f; h[3] = 0.1f; }
                break;
            case 6:     // Strings Pad: soft saw
                if (brightVersion) saw(20, 1.2f); else saw(8, 1.6f);
                break;
            case 7:     // Choir "aah": strongest around the 2nd - 4th harmonic
                { n = 12; float a[12] = { 0.7f, 1.f, 0.85f, 0.6f, 0.3f, 0.18f, 0.12f, 0.15f, 0.1f, 0.05f, 0.03f, 0.02f }; memcpy(h, a, sizeof(a)); if (!brightVersion) for (int k = 5; k < 12; ++k) h[k] *= 0.3f; }
                break;
            case 8:     // Brass: bright saw with strong low harmonics
                if (brightVersion) { n = 16; for (int k = 1; k <= n; ++k) h[k - 1] = (k <= 4 ? 1.f : 4.f / (float)k); }
                else saw(5, 1.4f);
                break;
            case 9:     // Harp / pluck: triangle-like
                if (brightVersion) saw(12, 1.6f); else { n = 3; h[0] = 1.f; h[1] = 0.15f; h[2] = 0.05f; }
                break;
            case 10:    // Harpsichord: many bright harmonics, a nasal dip
                if (brightVersion) { n = 30; for (int k = 1; k <= n; ++k) h[k - 1] = (k % 4 == 0 ? 0.25f : 1.f) / powf((float)k, 0.7f); }
                else saw(14, 0.9f);
                break;
            case 11:    // Marimba: fundamental + 4th harmonic
                if (brightVersion) { n = 10; h[0] = 1.f; h[3] = 0.5f; h[9] = 0.15f; }
                else { n = 1; h[0] = 1.f; }
                break;
            case 12:    // 8-bit square
                odd(31, 1.f, false);
                break;
            case 13:    // Synth Bass: saw + a bit of square
                if (brightVersion) saw(20, 1.f); else { n = 4; h[0] = 1.f; h[1] = 0.25f; h[2] = 0.2f; h[3] = 0.05f; }
                break;
            case 14:    // Warm Pad: sine with a soft 2nd and 3rd
                { n = 3; h[0] = 1.f; h[1] = brightVersion ? 0.35f : 0.15f; h[2] = brightVersion ? 0.2f : 0.05f; }
                break;
            case LAB:   // not used directly
                saw(16, 1.f);
                break;
            case 16: n = brightVersion ? 5 : 2; h[0] = 1; h[1] = 0.12f; h[2] = 0.045f; h[3] = 0.012f; h[4] = 0.006f; break;
            case 17: odd(brightVersion ? 19 : 7, brightVersion ? 1.15f : 1.8f, false); break;
            case 18:
                saw(brightVersion ? 24 : 8, 1.2f);
                for (int k = 1; k <= n; ++k) h[k - 1] *= k >= 3 && k <= 6 ? 1.8f : 0.65f;
                break;
            case 19: odd(brightVersion ? 21 : 9, 1.05f, false); h[1] = 0.4f; break;
            case 20: saw(brightVersion ? 22 : 9, 1.2f); h[1] *= 0.6f; h[3] *= 1.6f; break;
            case 21: n = brightVersion ? 10 : 3; h[0] = 1; h[1] = 0.38f; h[2] = 0.15f; h[3] = 0.5f; h[5] = 0.12f; h[7] = 0.09f; h[9] = 0.05f; break;
            case 22: saw(brightVersion ? 30 : 5, 0.85f); for (int k = 3; k <= n; k += 3) h[k - 1] *= 0.18f; break;
            case 23: saw(brightVersion ? 14 : 4, brightVersion ? 1.7f : 2.4f); break;
            case 24: saw(brightVersion ? 32 : 7, 1.15f); for (int k = 5; k <= n; k += 5) h[k - 1] *= 0.3f; break;
            case 25: saw(brightVersion ? 14 : 3, brightVersion ? 1.2f : 2.f); break;
            case 26: n = brightVersion ? 3 : 1; h[0] = 1; h[1] = 0.13f; h[2] = 0.04f; break;
            case 27: saw(brightVersion ? 40 : 9, brightVersion ? 1.f : 1.5f); break;
            case 28: odd(brightVersion ? 15 : 5, 2.f, true); break;
            case 29: saw(brightVersion ? 30 : 10, brightVersion ? 1.05f : 1.65f); break;
            case 30: n = 16; h[0] = 1; h[1] = 0.65f; h[2] = 0.28f; h[3] = 0.55f; h[5] = 0.3f; h[7] = 0.45f; h[11] = 0.15f; h[15] = brightVersion ? 0.18f : 0.06f; break;
            case 31: n = brightVersion ? 12 : 4; h[0] = 1; h[2] = 0.3f; h[3] = 0.14f; h[6] = 0.12f; h[11] = 0.08f; break;
            // Synth Lab waves: the bright version has all overtones, the mellow one few
            case NUM_INSTRUMENTS + 0: if (brightVersion) saw(48, 1.f); else saw(5, 1.f); break;               // saw
            case NUM_INSTRUMENTS + 1: if (brightVersion) odd(47, 1.f, false); else odd(5, 1.f, false); break; // square
            case NUM_INSTRUMENTS + 2: if (brightVersion) odd(31, 2.f, true); else odd(3, 2.f, true); break;   // triangle
            case NUM_INSTRUMENTS + 3: n = 1; h[0] = 1.f; break;                                               // sine
            case NUM_INSTRUMENTS + 4: if (brightVersion) saw(48, 0.95f); else saw(8, 1.1f); break;            // supersaw (wide detune)
            }
            if (n > limit) n = limit;
            if (n > 64) n = 64;
            float peak = 0.f;
            for (int i = 0; i < TABLE; ++i)
            {
                float x = 6.2831853f * (float)i / (float)TABLE, s = 0.f;
                for (int k = 1; k <= n; ++k) s += h[k - 1] * sinf(x * (float)k);
                t[i] = s;
                if (fabsf(s) > peak) peak = fabsf(s);
            }
            if (peak > 0.f) for (int i = 0; i < TABLE; ++i) t[i] /= peak;
            t[TABLE] = t[0];                                                // guard sample for the interpolation
        }

        Voice    m_v[VOICES];
        Lab      m_lab;
        int      m_rate = 44100;
        float    m_gain = 1.f;
        bool     m_sustain = false, m_soft = false, m_ready = false;
        uint32_t m_counter = 0;
    };
}
