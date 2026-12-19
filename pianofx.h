#pragma once
// =====================================================================
//  pianofx.h - sound effects for the piano (only used by piano.cpp)
//
//  Works on the finished stereo sound (44.1 kHz, float), in this order:
//    EQ (bass / mid / treble) -> compressor -> filter (+ LFO "wah") -> drive
//    -> bit crusher -> ring modulator -> vibrato / tape wobble -> chorus
//    -> flanger -> phaser -> tremolo / auto-pan -> trance gate / pump
//    -> echo -> reverb -> stereo width
//
//  Trance gate and pump follow the tempo (BPM) of the metronome / drums.
//
//  LFO = "low frequency oscillator": a slow wave (0.1 - 20 times a second)
//  that moves another setting up and down - the volume (tremolo), the pitch
//  (vibrato), left/right (auto-pan) or the filter (wah).
//
//  Header only and plain C++, so it can be tested without Windows.
// =====================================================================
#include <cmath>
#include <cstring>
#include <vector>
#include <algorithm>

namespace PianoFx
{
    // All values as the menu shows them (whole numbers).
    struct Params
    {
        bool on = true;
        int amount = 100;                       // overall character amount; 0 = dry
        int delaySync = 0;                      // 0 milliseconds, then musical divisions
        int bass = 0, treble = 0;                 // dB, -12..12
        int cutoff = 100, resonance = 0;          // filter: 0..100 (100 = open)
        int drive = 0, crush = 0;                 // 0..100
        int lfoShape = 0;                         // 0 sine, 1 triangle, 2 square, 3 saw, 4 random
        int lfoRate = 40;                         // tenths of a hertz, 1..200 (40 = 4 Hz)
        int tremolo = 0, vibrato = 0, autopan = 0, filterLfo = 0;    // LFO amounts 0..100
        int chorus = 0;                           // 0..100
        int delayMs = 0, delayFeedback = 35, delayMix = 0;
        int reverbSize = 50, reverbDamp = 50, reverbMix = 0;
        int width = 100;                          // 0 = mono, 100 = normal, 200 = extra wide
        // added later
        int mid = 0, midFreq = 1000;              // dB -12..12, Hz 200..5000
        int comp = 0;                             // compressor 0..100 (evens out loud and soft)
        int ringFreq = 0, ringMix = 0;            // ring modulator: Hz 0..2000, 0..100 (robot / metal)
        int wow = 0;                              // tape wobble 0..100 (old cassette)
        int flanger = 0;                          // 0..100 (jet plane sweep)
        int phaser = 0, phaserRate = 5;           // 0..100, tenths of a hertz 1..100
        int gate = 0, gateRate = 2;               // trance gate 0..100, 0 = 1/4, 1 = 1/8, 2 = 1/16, 3 = 1/32 notes
        int pump = 0;                             // "sidechain" pump on every beat 0..100
    };

    constexpr float PI = 3.14159265f;

    struct Biquad
    {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1[2] = {}, z2[2] = {};
        float Run(float x, int c)
        {
            float y = b0 * x + z1[c];
            z1[c] = b1 * x - a1 * y + z2[c];
            z2[c] = b2 * x - a2 * y;
            return y;
        }
        // RBJ shelf filters
        void Shelf(bool high, float freq, float db, float rate)
        {
            float A = powf(10.f, db / 40.f), w = 2.f * PI * freq / rate, cs = cosf(w), sn = sinf(w);
            float alpha = sn / 2.f * sqrtf(2.f), sA = 2.f * sqrtf(A) * alpha;
            float B0, B1, B2, A0, A1, A2;
            if (!high)
            {
                B0 = A * ((A + 1) - (A - 1) * cs + sA); B1 = 2 * A * ((A - 1) - (A + 1) * cs); B2 = A * ((A + 1) - (A - 1) * cs - sA);
                A0 = (A + 1) + (A - 1) * cs + sA;       A1 = -2 * ((A - 1) + (A + 1) * cs);    A2 = (A + 1) + (A - 1) * cs - sA;
            }
            else
            {
                B0 = A * ((A + 1) + (A - 1) * cs + sA); B1 = -2 * A * ((A - 1) + (A + 1) * cs); B2 = A * ((A + 1) + (A - 1) * cs - sA);
                A0 = (A + 1) - (A - 1) * cs + sA;       A1 = 2 * ((A - 1) - (A + 1) * cs);      A2 = (A + 1) - (A - 1) * cs - sA;
            }
            b0 = B0 / A0; b1 = B1 / A0; b2 = B2 / A0; a1 = A1 / A0; a2 = A2 / A0;
        }
    };

    // RBJ peaking EQ
    inline void Peak(Biquad& q, float freq, float db, float rate)
    {
        float A = powf(10.f, db / 40.f), w = 2.f * PI * freq / rate, cs = cosf(w), sn = sinf(w);
        float alpha = sn / (2.f * 0.8f);
        float A0 = 1 + alpha / A;
        q.b0 = (1 + alpha * A) / A0; q.b1 = -2 * cs / A0; q.b2 = (1 - alpha * A) / A0;
        q.a1 = -2 * cs / A0;         q.a2 = (1 - alpha / A) / A0;
    }

    struct DelayLine
    {
        std::vector<float> buf; int pos = 0;
        void Init(int n) { buf.assign((size_t)n, 0.f); pos = 0; }
        void Push(float x) { buf[(size_t)pos] = x; pos = (pos + 1) % (int)buf.size(); }
        float Tap(float delaySamples) const          // 1 = the sample pushed last
        {
            int n = (int)buf.size();
            if (delaySamples < 1.f) delaySamples = 1.f;
            if (delaySamples > (float)(n - 2)) delaySamples = (float)(n - 2);
            int d = (int)delaySamples; float f = delaySamples - (float)d;
            int i0 = ((pos - d) % n + n) % n, i1 = ((pos - d - 1) % n + n) % n;
            return buf[(size_t)i0] + (buf[(size_t)i1] - buf[(size_t)i0]) * f;
        }
    };

    // Freeverb (Jezar at Dreampoint, public domain) - 8 combs + 4 allpasses per side
    struct Reverb
    {
        struct Comb { std::vector<float> b; int i = 0; float store = 0; };
        struct All  { std::vector<float> b; int i = 0; };
        Comb comb[2][8]; All all[2][4];
        void Init(float rate)
        {
            static const int ct[8] = { 1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617 }, at[4] = { 556, 441, 341, 225 };
            float s = rate / 44100.f;
            for (int c = 0; c < 2; ++c)
            {
                for (int k = 0; k < 8; ++k) { comb[c][k].b.assign((size_t)((ct[k] + c * 23) * s), 0.f); comb[c][k].i = 0; comb[c][k].store = 0; }
                for (int k = 0; k < 4; ++k) { all[c][k].b.assign((size_t)((at[k] + c * 23) * s), 0.f); all[c][k].i = 0; }
            }
        }
        float Run(float in, int c, float room, float damp)
        {
            float out = 0.f;
            for (Comb& k : comb[c])
            {
                float y = k.b[(size_t)k.i];
                k.store = y * (1.f - damp) + k.store * damp;
                k.b[(size_t)k.i] = in + k.store * room;
                if (++k.i >= (int)k.b.size()) k.i = 0;
                out += y;
            }
            for (All& a : all[c])
            {
                float b = a.b[(size_t)a.i];
                a.b[(size_t)a.i] = out + b * 0.5f;
                out = b - out;
                if (++a.i >= (int)a.b.size()) a.i = 0;
            }
            return out;
        }
    };

    class Chain
    {
    public:
        void Clear()
        {
            for (int c = 0; c < 2; ++c)
            {
                for (DelayLine* line : { &m_vib[c], &m_cho[c], &m_echo[c], &m_wowLine[c], &m_flg[c] })
                { std::fill(line->buf.begin(), line->buf.end(), 0.f); line->pos = 0; }
                for (auto& comb : m_rev.comb[c]) { std::fill(comb.b.begin(), comb.b.end(), 0.f); comb.store = 0; comb.i = 0; }
                for (auto& ap : m_rev.all[c]) { std::fill(ap.b.begin(), ap.b.end(), 0.f); ap.i = 0; }
            }
            memset(m_low.z1, 0, sizeof(m_low.z1)); memset(m_low.z2, 0, sizeof(m_low.z2));
            memset(m_high.z1, 0, sizeof(m_high.z1)); memset(m_high.z2, 0, sizeof(m_high.z2));
            memset(m_midQ.z1, 0, sizeof(m_midQ.z1)); memset(m_midQ.z2, 0, sizeof(m_midQ.z2));
            memset(m_ic1, 0, sizeof(m_ic1)); memset(m_ic2, 0, sizeof(m_ic2));
            memset(m_phaX, 0, sizeof(m_phaX)); memset(m_phaY, 0, sizeof(m_phaY)); memset(m_phaFb, 0, sizeof(m_phaFb));
            m_compEnv = 0;
        }
        void Init(float rate)
        {
            m_rate = rate;
            for (int c = 0; c < 2; ++c)
            {
                m_vib[c].Init((int)(rate * 0.03f));
                m_cho[c].Init((int)(rate * 0.05f));
                m_echo[c].Init((int)(rate * 2.1f));
                m_wowLine[c].Init((int)(rate * 0.04f));
                m_flg[c].Init((int)(rate * 0.012f));
            }
            m_rev.Init(rate);
            m_ready = true;
        }

        // beat = tempo position at the first frame (in beats), beatsPerFrame = how far it moves per frame
        void Process(float* io, int frames, const Params& settings, double beat = 0.0, double beatsPerFrame = 0.0)
        {
            Params p = settings;
            float amount = (float)Clamp(p.amount, 0, 100) / 100.f;
            if (amount < 1.f)
            {
                p.bass = (int)(p.bass * amount); p.mid = (int)(p.mid * amount); p.treble = (int)(p.treble * amount);
                p.cutoff = 100 - (int)((100 - p.cutoff) * amount);
                p.resonance = (int)(p.resonance * amount); p.drive = (int)(p.drive * amount); p.crush = (int)(p.crush * amount);
                p.chorus = (int)(p.chorus * amount); p.comp = (int)(p.comp * amount);
                p.tremolo = (int)(p.tremolo * amount); p.vibrato = (int)(p.vibrato * amount); p.autopan = (int)(p.autopan * amount);
                p.filterLfo = (int)(p.filterLfo * amount); p.flanger = (int)(p.flanger * amount); p.phaser = (int)(p.phaser * amount);
                p.ringMix = (int)(p.ringMix * amount); p.wow = (int)(p.wow * amount);
                p.gate = (int)(p.gate * amount); p.pump = (int)(p.pump * amount);
                p.delayMix = (int)(p.delayMix * amount); p.reverbMix = (int)(p.reverbMix * amount);
                p.width = 100 + (int)((p.width - 100) * amount);
            }
            if (!m_ready || !p.on) return;
            if (beatsPerFrame <= 0.0) { beatsPerFrame = 2.0 / m_rate; beat = m_ownBeat; }      // no tempo given: 120 BPM
            m_ownBeat = beat + beatsPerFrame * frames;
            // ---- settings that only change when the menu changes ----
            if (p.bass != m_bass || p.treble != m_treble)
            {
                m_bass = p.bass; m_treble = p.treble;
                m_low.Shelf(false, 200.f, (float)p.bass, m_rate);
                m_high.Shelf(true, 4000.f, (float)p.treble, m_rate);
            }
            if (p.mid != m_mid || p.midFreq != m_midFreq)
            {
                m_mid = p.mid; m_midFreq = p.midFreq;
                Peak(m_midQ, (float)Clamp(p.midFreq, 100, 8000), (float)p.mid, m_rate);
            }
            bool eq = p.bass != 0 || p.treble != 0;
            bool midEq = p.mid != 0;
            float comp = (float)Clamp(p.comp, 0, 100) / 100.f;
            float compThr = powf(10.f, -30.f * comp / 20.f);                       // threshold down to -30 dB
            float compMakeup = powf(10.f, 30.f * comp * 0.75f * 0.6f / 20.f);      // gives back most of the lost loudness
            float compAtt = expf(-1.f / (0.005f * m_rate)), compRel = expf(-1.f / (0.12f * m_rate));
            float ringMix = (float)Clamp(p.ringMix, 0, 100) / 100.f;
            float ringInc = (float)Clamp(p.ringFreq, 0, 4000) / m_rate;
            float wow = (float)Clamp(p.wow, 0, 100) / 100.f;
            float flg = (float)Clamp(p.flanger, 0, 100) / 100.f;
            float pha = (float)Clamp(p.phaser, 0, 100) / 100.f;
            float phaInc = (float)Clamp(p.phaserRate, 1, 100) * 0.1f / m_rate;
            float gateAmt = (float)Clamp(p.gate, 0, 100) / 100.f;
            static const double GATE_LEN[4] = { 1.0, 0.5, 0.25, 0.125 };
            double gateLen = GATE_LEN[Clamp(p.gateRate, 0, 3)];
            float pumpAmt = (float)Clamp(p.pump, 0, 100) / 100.f;
            float smooth = 1.f - expf(-1.f / (0.002f * m_rate));                   // 2 ms, no clicks
            bool filt = p.cutoff < 100 || p.filterLfo > 0;
            float baseCut = 60.f * powf(20000.f / 60.f, (float)Clamp(p.cutoff, 0, 100) / 100.f);
            float k = 2.f - 1.9f * (float)Clamp(p.resonance, 0, 100) / 100.f;     // 2 = no resonance
            float drive = (float)Clamp(p.drive, 0, 100) / 100.f;
            float driveGain = 1.f + drive * 12.f, driveNorm = 1.f / tanhf(driveGain);
            int crush = Clamp(p.crush, 0, 100);
            float levels = powf(2.f, 15.f - (float)crush * 0.11f);                // 16 bit .. about 4 bit
            int hold = 1 + crush / 8;
            float lfoInc = (float)Clamp(p.lfoRate, 1, 200) * 0.1f / m_rate;
            float trem = (float)Clamp(p.tremolo, 0, 100) / 100.f;
            float vib = (float)Clamp(p.vibrato, 0, 100) / 100.f;
            float pan = (float)Clamp(p.autopan, 0, 100) / 100.f;
            float fl = (float)Clamp(p.filterLfo, 0, 100) / 100.f;
            float cho = (float)Clamp(p.chorus, 0, 100) / 100.f;
            float echoSamples = (float)Clamp(p.delayMs, 0, 2000) * m_rate / 1000.f;
            if (p.delaySync > 0 && beatsPerFrame > 0)
            {
                static const float beats[] = { 0, 1.f, 0.5f, 0.25f, 0.75f, 1.5f, 1.f / 3.f };
                echoSamples = (std::min)(m_rate * 2.f, beats[Clamp(p.delaySync, 0, 6)] / (float)beatsPerFrame);
            }
            float echoFb = (float)Clamp(p.delayFeedback, 0, 95) / 100.f, echoMix = (float)Clamp(p.delayMix, 0, 100) / 100.f;
            float room = 0.70f + 0.28f * (float)Clamp(p.reverbSize, 0, 100) / 100.f;
            float damp = 0.4f * (float)Clamp(p.reverbDamp, 0, 100) / 100.f;
            float revMix = (float)Clamp(p.reverbMix, 0, 100) / 100.f;
            float width = (float)Clamp(p.width, 0, 200) / 100.f;

            for (int i = 0; i < frames; ++i)
            {
                // the LFO
                m_lfoPhase += lfoInc;
                if (m_lfoPhase >= 1.f) { m_lfoPhase -= 1.f; m_lfoRandomTarget = Random(); }
                float lfo = Lfo(p.lfoShape);
                // chorus has its own slow wave, left and right a quarter turn apart
                m_choPhase += 0.8f / m_rate; if (m_choPhase >= 1.f) m_choPhase -= 1.f;

                if (filt && (i & 15) == 0)                                     // filter: new numbers every 16 samples
                {
                    float fc = baseCut * powf(2.f, lfo * fl * 3.f);
                    if (fc < 30.f) fc = 30.f;
                    if (fc > m_rate * 0.45f) fc = m_rate * 0.45f;
                    m_g = tanf(PI * fc / m_rate);
                    m_k = k;
                }

                float s[2] = { io[i * 2], io[i * 2 + 1] };
                if (midEq) { s[0] = m_midQ.Run(s[0], 0); s[1] = m_midQ.Run(s[1], 1); }
                if (comp > 0.f)                                                // compressor (both sides together)
                {
                    float lvl = fabsf(s[0]) > fabsf(s[1]) ? fabsf(s[0]) : fabsf(s[1]);
                    float envelopeRate = lvl > m_compEnv ? compAtt : compRel;
                    m_compEnv = lvl + (m_compEnv - lvl) * envelopeRate;
                    float g = 1.f;
                    if (m_compEnv > compThr) g = powf(m_compEnv / compThr, 1.f / 4.f - 1.f);   // ratio 4:1
                    s[0] *= g * compMakeup; s[1] *= g * compMakeup;
                }
                if (ringMix > 0.f && ringInc > 0.f)
                {
                    m_ringPh += ringInc; if (m_ringPh >= 1.f) m_ringPh -= 1.f;
                    float r = (1.f - ringMix) + ringMix * sinf(2.f * PI * m_ringPh);
                    s[0] *= r; s[1] *= r;                                      // (done before the per-side effects below)
                }
                float wowMod = 0.f;
                if (wow > 0.f)                                                 // slow wow + fast flutter + a little randomness
                {
                    m_wowPh += 0.55f / m_rate; if (m_wowPh >= 1.f) { m_wowPh -= 1.f; m_wowTarget = Random(); }
                    m_wowRnd += (m_wowTarget - m_wowRnd) * 0.00005f;
                    m_flutPh += 7.f / m_rate; if (m_flutPh >= 1.f) m_flutPh -= 1.f;
                    wowMod = sinf(2.f * PI * m_wowPh) * 0.7f + m_wowRnd * 0.5f + sinf(2.f * PI * m_flutPh) * 0.12f;
                }
                if (flg > 0.f) { m_flgPh += 0.18f / m_rate; if (m_flgPh >= 1.f) m_flgPh -= 1.f; }
                if (pha > 0.f && (i & 15) == 0)
                {
                    m_phaPh += phaInc * 16.f; if (m_phaPh >= 1.f) m_phaPh -= 1.f;
                    float sweep = 0.5f + 0.5f * sinf(2.f * PI * m_phaPh);
                    float fc = 250.f * powf(2.f, sweep * 3.5f * pha + 0.5f);         // about 350 Hz .. 4 kHz
                    float t = tanf(PI * fc / m_rate);
                    m_phaA = (1.f - t) / (1.f + t);
                }
                for (int c = 0; c < 2; ++c)
                {
                    float x = s[c];
                    if (eq) { x = m_low.Run(x, c); x = m_high.Run(x, c); }
                    if (filt)                                                  // state variable filter, low-pass
                    {
                        float a1 = 1.f / (1.f + m_g * (m_g + m_k)), a2 = m_g * a1, a3 = m_g * a2;
                        float v3 = x - m_ic2[c];
                        float v1 = a1 * m_ic1[c] + a2 * v3;
                        float v2 = m_ic2[c] + a2 * m_ic1[c] + a3 * v3;
                        m_ic1[c] = 2.f * v1 - m_ic1[c];
                        m_ic2[c] = 2.f * v2 - m_ic2[c];
                        x = v2;
                    }
                    if (drive > 0.f) x = tanhf(x * driveGain) * driveNorm * (1.f - 0.4f * drive);
                    if (crush > 0)
                    {
                        if (m_holdCount[c]-- <= 0) { m_holdCount[c] = hold - 1; m_held[c] = floorf(x * levels + 0.5f) / levels; }
                        x = m_held[c];
                    }
                    if (vib > 0.f)
                    {
                        m_vib[c].Push(x);
                        x = m_vib[c].Tap(m_rate * (0.006f + 0.005f * vib * (0.5f + 0.5f * lfo)));
                    }
                    if (wow > 0.f)
                    {
                        m_wowLine[c].Push(x);
                        x = m_wowLine[c].Tap(m_rate * (0.012f + 0.0045f * wow * wowMod));
                    }
                    if (cho > 0.f)
                    {
                        m_cho[c].Push(x);
                        float ph = m_choPhase + (c ? 0.25f : 0.f);
                        float d = m_rate * (0.015f + 0.006f * sinf(2.f * PI * ph));
                        x = x * (1.f - 0.4f * cho) + m_cho[c].Tap(d) * 0.7f * cho;
                    }
                    if (flg > 0.f)                                             // flanger: very short delay, swept, with feedback
                    {
                        float ph = m_flgPh + (c ? 0.08f : 0.f);
                        float d = m_rate * (0.0006f + 0.0045f * (0.5f + 0.5f * sinf(2.f * PI * ph)));
                        float wet = m_flg[c].Tap(d);
                        m_flg[c].Push(x + wet * 0.65f * flg);
                        x = x * (1.f - 0.3f * flg) + wet * 0.75f * flg;
                    }
                    if (pha > 0.f)                                             // phaser: 4 all-pass stages + feedback
                    {
                        float y = x + m_phaFb[c] * 0.55f;
                        for (int st = 0; st < 4; ++st)
                        {
                            float o = -m_phaA * y + m_phaX[c][st] + m_phaA * m_phaY[c][st];
                            m_phaX[c][st] = y; m_phaY[c][st] = o; y = o;
                        }
                        m_phaFb[c] = y;
                        x = x * (1.f - 0.5f * pha) + y * 0.5f * pha;              // dry + shifted = moving notches
                    }
                    s[c] = x;
                }
                if (trem > 0.f) { float g = 1.f - trem * (0.5f - 0.5f * lfo); s[0] *= g; s[1] *= g; }
                if (pan > 0.f)
                {
                    float pp = lfo * pan;
                    s[0] *= pp > 0.f ? 1.f - pp : 1.f;
                    s[1] *= pp < 0.f ? 1.f + pp : 1.f;
                }
                if (gateAmt > 0.f || pumpAmt > 0.f)
                {
                    double b = beat + beatsPerFrame * (double)i;
                    float target = 1.f;
                    if (gateAmt > 0.f)
                    {
                        double ph = fmod(b, gateLen) / gateLen;                // on for the first 55 % of every step
                        target *= ph < 0.55 ? 1.f : 1.f - gateAmt;
                    }
                    if (pumpAmt > 0.f)
                    {
                        float ph = (float)(b - floor(b));                      // ducks on every beat and swells back
                        float rec = ph * 2.2f; if (rec > 1.f) rec = 1.f;
                        target *= 1.f - pumpAmt * (1.f - rec * rec * (3.f - 2.f * rec));
                    }
                    m_gateG += (target - m_gateG) * smooth;
                    s[0] *= m_gateG; s[1] *= m_gateG;
                }
                if (echoMix > 0.f && echoSamples >= 1.f)
                {
                    for (int c = 0; c < 2; ++c)
                    {
                        float e = m_echo[c].Tap(echoSamples);
                        m_echoLp[c] += (e - m_echoLp[c]) * 0.35f;              // each repeat a little darker
                        m_echo[c].Push(s[c] + m_echoLp[c] * echoFb);
                        s[c] += e * echoMix;
                    }
                }
                if (revMix > 0.f)
                {
                    float in = (s[0] + s[1]) * 0.015f;
                    float l = m_rev.Run(in, 0, room, damp), r = m_rev.Run(in, 1, room, damp);
                    s[0] = s[0] * (1.f - 0.5f * revMix) + l * revMix * 1.2f;
                    s[1] = s[1] * (1.f - 0.5f * revMix) + r * revMix * 1.2f;
                }
                if (width != 1.f)
                {
                    float mid = (s[0] + s[1]) * 0.5f, side = (s[0] - s[1]) * 0.5f * width;
                    s[0] = mid + side; s[1] = mid - side;
                }
                io[i * 2] = s[0]; io[i * 2 + 1] = s[1];
            }
        }

    private:
        static int Clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }
        float Random() { m_seed = m_seed * 1664525u + 1013904223u; return (float)(m_seed >> 8) / 8388608.f - 1.f; }
        float Lfo(int shape)
        {
            float t = m_lfoPhase;
            switch (shape)
            {
            case 1: return t < 0.5f ? 4.f * t - 1.f : 3.f - 4.f * t;                    // triangle
            case 2: { float v = sinf(2.f * PI * t) * 6.f; return v > 1.f ? 1.f : v < -1.f ? -1.f : v; }   // square, edges softened
            case 3: return 2.f * t - 1.f;                                              // saw
            case 4: m_lfoRandom += (m_lfoRandomTarget - m_lfoRandom) * 0.002f; return m_lfoRandom;   // random, smoothed
            default: return sinf(2.f * PI * t);                                        // sine
            }
        }

        float m_rate = 44100.f;
        bool  m_ready = false;
        int   m_bass = 99999, m_treble = 99999;
        Biquad m_low, m_high;
        float m_g = 0.f, m_k = 2.f, m_ic1[2] = {}, m_ic2[2] = {};
        float m_held[2] = {}; int m_holdCount[2] = {};
        float m_lfoPhase = 0.f, m_choPhase = 0.f, m_lfoRandom = 0.f, m_lfoRandomTarget = 0.f;
        unsigned m_seed = 12345u;
        DelayLine m_vib[2], m_cho[2], m_echo[2];
        float m_echoLp[2] = {};
        Reverb m_rev;
        // added later
        int   m_mid = 99999, m_midFreq = 0;
        Biquad m_midQ;
        float m_compEnv = 0.f, m_ringPh = 0.f;
        float m_wowPh = 0.f, m_wowRnd = 0.f, m_wowTarget = 0.f, m_flutPh = 0.f;
        DelayLine m_wowLine[2], m_flg[2];
        float m_flgPh = 0.f;
        float m_phaPh = 0.f, m_phaA = 0.f, m_phaX[2][4] = {}, m_phaY[2][4] = {}, m_phaFb[2] = {};
        float m_gateG = 1.f;
        double m_ownBeat = 0.0;
    };
}
