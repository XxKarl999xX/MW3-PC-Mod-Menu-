#pragma once
// =====================================================================
//  pianomodel.h - physically modeled grand piano, v2
//
//  Attempt to approach the quality of a Roland FP-10 / SuperNATURAL engine.
//  SuperNATURAL is a hybrid (samples + modeling on top). We can't use
//  Roland's proprietary samples, so this is pure modeling, but tuned to
//  match the FP-10's known characteristics:
//    - deep, rich tone with long decay
//    - smooth velocity transitions (not crossfaded layers)
//    - sympathetic string resonance, damper resonance, key-off simulation
//    - Ambience (reverb) and Brilliance controls
//    - 96-note polyphony
//
//  v2 improvements over v1:
//    REVERB          built-in algorithmic reverb (8 comb + 4 allpass,
//                    Freeverb-style). This is THE biggest quality
//                    improvement: without reverb any piano sounds fake.
//    BRILLIANCE      tone-shaping EQ, like the FP-10's Brilliance 0..10
//    HAMMER v2       3-zone velocity hardness (pp/mf/ff), smoother
//                    spectral transitions, wider dynamic range (~40 dB)
//    SOUNDBOARD v2   480 modes (was 340), better frequency distribution
//                    based on grand piano soundboard measurements,
//                    longer IR for more body
//    TWO-STAGE DECAY the initial fast drop (unison strings dephasing)
//                    then the slow "aftersound" - the #1 acoustic piano
//                    characteristic. Done via per-string decay offsets.
//    DUPLEX SCALE    the non-speaking string length vibrates above ~C5,
//                    adding high shimmer to the treble register
//    VELOCITY CURVE  smoother, wider dynamic range, better pp/ff feel
//    96 VOICES       matches the FP-10's polyphony
//    RELEASE SAMPLES modeled key-release with mechanical noise + string
//                    remnant, not just a thump
//
//  No Windows in here: it can be tested on its own.
// =====================================================================
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#include <mutex>
#include <algorithm>

namespace PianoModel
{
    struct Params
    {
        int model      = 0;      // MODEL_NAMES
        int hammer     = 50;     // hammer hardness / brightness, 0..100
        int decay      = 100;    // how long the strings ring, 50..200 %
        int unison     = 50;     // how much the unison strings beat, 0..100
        int stringRes  = 50;     // other strings ring along, 0..100
        int damperRes  = 50;     // pedal down: all strings ring along, 0..100
        int keyOff     = 50;     // damper noise when a key is let go, 0..100
        int body       = 50;     // soundboard / wood, 0..100
        int lid        = 100;    // 0 closed .. 100 fully open
        int stretch    = 50;     // stretch tuning, 0 = none .. 100 = a lot
        int volume     = 100;
        int brilliance = 50;     // 0 = dark .. 100 = bright (like FP-10's Brilliance 0..10)
        int ambience   = 40;     // 0 = dry .. 100 = hall (like FP-10's Ambience 0..10)
    };

    constexpr int NUM_MODELS = 6;
    inline const char* ModelName(int m)
    {
        static const char* n[NUM_MODELS] = { "Concert Grand", "Studio Grand", "Bright Pop Grand", "Mellow Felt", "Upright", "Honky-Tonk" };
        return n[m < 0 ? 0 : m >= NUM_MODELS ? NUM_MODELS - 1 : m];
    }

    struct ModelDef { float decay, inharm, unison, body, bright, bodyTone, gain; };
    inline const ModelDef& Model(int m)
    {
        static const ModelDef d[NUM_MODELS] = {
            //  decay  inharm unison body  bright bodyTone gain
            { 1.00f, 1.0f,  1.0f, 1.0f,  0.00f, 1.0f,  1.00f },     // concert grand: long, rich, open (FP-10 target)
            { 0.85f, 1.1f,  0.9f, 1.25f, -0.08f, 0.8f, 1.05f },     // studio grand: warmer, closer
            { 0.80f, 1.0f,  1.3f, 0.9f,  0.25f, 1.2f,  0.95f },     // bright pop: hard hammers, cuts through
            { 0.70f, 1.0f,  0.8f, 0.8f,  -0.38f, 0.7f, 1.25f },     // mellow felt: soft hammers, dark, intimate
            { 0.55f, 2.3f,  1.5f, 1.6f,  -0.04f, 1.5f, 1.05f },     // upright: shorter, stiffer strings, boxy
            { 0.60f, 1.6f,  7.0f, 1.2f,  0.12f, 1.3f,  1.00f },     // honky-tonk: badly tuned unisons
        };
        return d[m < 0 ? 0 : m >= NUM_MODELS ? NUM_MODELS - 1 : m];
    }

    constexpr int FIRST_KEY = 21, LAST_KEY = 108, KEYS = LAST_KEY - FIRST_KEY + 1;
    constexpr int MAX_STRINGS = 3, MAX_AP = 8;
    constexpr int VOICES = 96;
    constexpr int DELAY = 2048;
    constexpr int TABLE_VEL = 12, TABLE_REG = 6;     // was 8 vel: 12 for smoother velocity transitions
    constexpr float PI = 3.14159265358979f;
    constexpr int CHUNK = 256;

    // ---------------------------------------------------------------
    //  Algorithmic reverb (Freeverb-style: 8 comb + 4 allpass)
    //  The FP-10's "Ambience" control, which is the #1 thing that
    //  makes a digital piano sound real.
    // ---------------------------------------------------------------
    struct Reverb
    {
        static constexpr int NC = 8, NA = 4;
        // Schroeder comb filter delays (tuned to avoid metallic coloration)
        // These are prime-ish numbers that work well together
        struct Comb
        {
            std::vector<float> buf;
            int len = 0, w = 0;
            float fb = 0.f, lp = 0.f;  // feedback, lowpass state
        };
        struct AP
        {
            std::vector<float> buf;
            int len = 0, w = 0;
        };
        Comb combL[NC], combR[NC];
        AP   apL[NA], apR[NA];
        float predelayBuf[4096];
        int   predelayLen = 0, predelayW = 0;
        bool  ready = false;

        void Init(float rate)
        {
            // Comb delays: tuned for a warm concert hall
            static const int BASE_L[NC] = { 1116, 1188, 1277, 1356, 1422, 1491, 1557, 1617 };
            static const int BASE_R[NC] = { 1139, 1211, 1300, 1379, 1445, 1514, 1580, 1640 };  // slightly different for stereo spread
            static const int BASE_AP[NA] = { 556, 441, 341, 225 };
            float scale = rate / 44100.f;
            for (int i = 0; i < NC; ++i)
            {
                combL[i].len = (int)(BASE_L[i] * scale); combL[i].buf.assign((size_t)combL[i].len, 0.f); combL[i].w = 0; combL[i].lp = 0.f;
                combR[i].len = (int)(BASE_R[i] * scale); combR[i].buf.assign((size_t)combR[i].len, 0.f); combR[i].w = 0; combR[i].lp = 0.f;
            }
            for (int i = 0; i < NA; ++i)
            {
                int n = (int)(BASE_AP[i] * scale);
                apL[i].len = n; apL[i].buf.assign((size_t)n, 0.f); apL[i].w = 0;
                apR[i].len = n + (int)(23 * scale); apR[i].buf.assign((size_t)(n + (int)(23 * scale)), 0.f); apR[i].w = 0;
            }
            predelayLen = (int)(rate * 0.012f);  // 12 ms predelay (early reflection gap)
            if (predelayLen < 1) predelayLen = 1;
            if (predelayLen > 4095) predelayLen = 4095;
            memset(predelayBuf, 0, sizeof(predelayBuf));
            predelayW = 0;
            ready = true;
        }
        void Clear()
        {
            for (int i = 0; i < NC; ++i) { std::fill(combL[i].buf.begin(), combL[i].buf.end(), 0.f); combL[i].lp = 0.f;
                                            std::fill(combR[i].buf.begin(), combR[i].buf.end(), 0.f); combR[i].lp = 0.f; }
            for (int i = 0; i < NA; ++i) { std::fill(apL[i].buf.begin(), apL[i].buf.end(), 0.f); std::fill(apR[i].buf.begin(), apR[i].buf.end(), 0.f); }
            memset(predelayBuf, 0, sizeof(predelayBuf));
        }
        // in-place stereo processing
        void Process(float* io, int frames, float wet, float roomSize, float damping)
        {
            if (!ready || wet < 0.001f) return;
            float fb = roomSize * 0.89f + 0.1f;   // 0.1 .. 0.99 feedback
            float damp = damping * 0.4f;           // lowpass amount inside comb filters
            float damp1 = 1.f - damp;
            float dry = 1.f;
            float w = wet * 0.35f;                 // scale down: reverb shouldn't overpower
            for (int n = 0; n < frames; ++n)
            {
                float inL = io[n * 2], inR = io[n * 2 + 1];
                float mono = (inL + inR) * 0.5f;
                // predelay
                int pr = predelayW - predelayLen; if (pr < 0) pr += 4096;
                float pd = predelayBuf[pr];
                predelayBuf[predelayW] = mono;
                if (++predelayW >= 4096) predelayW = 0;
                // parallel comb filters
                float outL = 0.f, outR = 0.f;
                for (int i = 0; i < NC; ++i)
                {
                    { Comb& c = combL[i]; int r = c.w - c.len; if (r < 0) r += c.len; float y = c.buf[(size_t)r]; c.lp = y * damp1 + c.lp * damp; c.buf[(size_t)c.w] = pd + c.lp * fb; if (++c.w >= c.len) c.w = 0; outL += y; }
                    { Comb& c = combR[i]; int r = c.w - c.len; if (r < 0) r += c.len; float y = c.buf[(size_t)r]; c.lp = y * damp1 + c.lp * damp; c.buf[(size_t)c.w] = pd + c.lp * fb; if (++c.w >= c.len) c.w = 0; outR += y; }
                }
                // series allpass filters (diffusion)
                for (int i = 0; i < NA; ++i)
                {
                    { AP& a = apL[i]; int r = a.w - a.len; if (r < 0) r += a.len; float y = a.buf[(size_t)r]; float in2 = outL + y * 0.5f; a.buf[(size_t)a.w] = in2; if (++a.w >= a.len) a.w = 0; outL = y - outL * 0.5f; }
                    { AP& a = apR[i]; int r = a.w - a.len; if (r < 0) r += a.len; float y = a.buf[(size_t)r]; float in2 = outR + y * 0.5f; a.buf[(size_t)a.w] = in2; if (++a.w >= a.len) a.w = 0; outR = y - outR * 0.5f; }
                }
                io[n * 2]     = inL * dry + outL * w;
                io[n * 2 + 1] = inR * dry + outR * w;
            }
        }
    };

    // ---------------------------------------------------------------
    //  The hammer hits, precomputed: [register][velocity] -> excitation
    // ---------------------------------------------------------------
    struct Tables
    {
        float rate = 0.f;
        int   bodyLen = 0, dryLen = 0;
        std::vector<float> dry[TABLE_REG][TABLE_VEL];
        std::vector<float> body[TABLE_REG][TABLE_VEL];
    };

    // 3-zone hammer: pp is round and soft, mf is balanced, ff is short and bright
    inline float HammerMs(float v, float x)
    {
        // pp: 4 ms in bass, 1.2 ms in treble
        // ff: 0.8 ms in bass, 0.25 ms in treble
        float pp = 4.0f - 2.8f * x;
        float ff = 0.8f - 0.55f * x;
        // smooth cubic curve between pp and ff (more realistic than linear)
        float t = v * v * (3.f - 2.f * v);  // smoothstep
        return pp + (ff - pp) * t;
    }

    inline const Tables& GetTables(float rate)
    {
        static Tables t;
        static std::mutex m;
        std::lock_guard<std::mutex> lock(m);
        if (t.rate == rate) return t;
        t.rate = rate;

        // --- SOUNDBOARD v2: 480 modes, better distribution ---
        // Real grand piano soundboard: strong modes 80-800 Hz (the "body"),
        // weaker modes 800-5000 Hz (brightness), bridge peak around 2-3 kHz
        const int irLen = (int)(rate * 0.30f);    // 300 ms IR (was 220 ms)
        std::vector<float> ir((size_t)irLen, 0.f);
        uint32_t seed = 0x5EED1234u;
        auto rnd = [&seed]() { seed = seed * 1664525u + 1013904223u; return (float)(seed >> 8) / 16777216.f; };

        const int MODES = 480;
        for (int k = 0; k < MODES; ++k)
        {
            float u = (float)k / MODES;
            // frequency distribution: denser in 80-800 Hz, sparser above
            float f;
            if (u < 0.55f) {
                // 55% of modes in 60-900 Hz (the main body)
                f = 60.f + 840.f * powf(u / 0.55f, 0.8f);
            } else if (u < 0.85f) {
                // 30% in 900-3500 Hz (upper partials, bridge)
                float t2 = (u - 0.55f) / 0.30f;
                f = 900.f + 2600.f * t2;
            } else {
                // 15% in 3500-8000 Hz (air, shimmer)
                float t2 = (u - 0.85f) / 0.15f;
                f = 3500.f + 4500.f * t2;
            }
            f *= (0.96f + 0.08f * rnd());  // slight randomness

            // amplitude: body is loudest, upper partials softer, bridge bump at 2-3 kHz
            float amp = 1.f;
            if (f < 100.f) amp = f / 100.f;  // roll off below 100 Hz
            amp /= (1.f + powf(f / 3200.f, 2.5f));  // general roll-off
            // bridge resonance peak around 2-3 kHz (the "singing" quality)
            float bpeak = expf(-0.5f * powf((f - 2500.f) / 600.f, 2.f));
            amp *= (1.f + 0.8f * bpeak);
            // body resonance around 200-500 Hz
            float bodyPeak = expf(-0.5f * powf((f - 350.f) / 150.f, 2.f));
            amp *= (1.f + 0.6f * bodyPeak);
            amp *= (0.35f + 0.65f * rnd());

            // decay: low modes ring longer
            float t60 = 0.35f * sqrtf(250.f / (f > 60.f ? f : 60.f));
            if (t60 > 0.50f) t60 = 0.50f;
            if (t60 < 0.012f) t60 = 0.012f;

            float dec = expf(-6.9f / (t60 * rate));
            float ph = rnd() * 2.f * PI, w = 2.f * PI * f / rate;
            float c = 2.f * cosf(w), y1 = sinf(ph - w), y2 = sinf(ph - 2.f * w), g = 1.f;
            for (int i = 0; i < irLen; ++i)
            {
                float y = c * y1 - y2; y2 = y1; y1 = y;
                ir[(size_t)i] += y * amp * g;
                g *= dec;
                if (g < 1e-5f) break;
            }
        }
        // normalize
        float e = 0.f; for (float v : ir) e += v * v;
        float norm = 1.f / sqrtf(e > 1e-9f ? e : 1.f);
        for (float& v : ir) v *= norm;

        // --- HAMMER v2: 12 velocity layers, 3-zone hardness ---
        const int maxPulse = (int)(rate * 0.0062f) + 2;
        t.dryLen = maxPulse; t.bodyLen = irLen + maxPulse;
        std::vector<float> pulse((size_t)maxPulse);

        for (int r = 0; r < TABLE_REG; ++r)
            for (int vi = 0; vi < TABLE_VEL; ++vi)
            {
                float x = (float)r / (TABLE_REG - 1), v = (float)vi / (TABLE_VEL - 1);
                int n = (int)(HammerMs(v, x) * 0.001f * rate) + 2;
                if (n > maxPulse) n = maxPulse;
                if (n < 2) n = 2;

                // 3-zone hardness: pp = very soft, mf = balanced, ff = hard+pointy
                // the spectral content changes with velocity (not just volume)
                float soft = 1.5f + 1.5f * (1.f - x);    // exponent for soft playing
                float hard = 5.0f + 3.0f * x;             // exponent for hard playing
                // smoothstep blend
                float t2 = v * v * (3.f - 2.f * v);
                float expo = soft + (hard - soft) * t2;
                // add a brightness "knee" at mf-f transition (real hammers get dramatically
                // brighter above mf because the felt compresses to the core)
                if (v > 0.5f) {
                    float over = (v - 0.5f) * 2.f;
                    expo += over * over * 2.5f * (1.f + x);
                }

                float sum = 0.f;
                for (int i = 0; i < maxPulse; ++i)
                {
                    float p = 0.f;
                    if (i < n) {
                        float s = sinf(PI * (float)i / (float)(n - 1));
                        if (s < 0.f) s = 0.f;
                        p = powf(s, expo);
                    }
                    pulse[(size_t)i] = p; sum += p;
                }
                for (float& p : pulse) p /= (sum > 1e-9f ? sum : 1.f);

                t.dry[r][vi].assign(pulse.begin(), pulse.end());
                std::vector<float>& b = t.body[r][vi];
                b.assign((size_t)t.bodyLen, 0.f);
                for (int i = 0; i < n; ++i)
                {
                    float p = pulse[(size_t)i];
                    if (p == 0.f) continue;
                    for (int j = 0; j < irLen; ++j) b[(size_t)(i + j)] += p * ir[(size_t)j];
                }
            }
        return t;
    }

    // ---------------------------------------------------------------
    //  Filters
    // ---------------------------------------------------------------
    inline double ApDelay(double a, double w) { return (w - 2.0 * atan2(a * sin(w), 1.0 + a * cos(w))) / w; }
    inline double LossDelay(double p, double w) { return atan2(p * sin(w), 1.0 - p * cos(w)) / w; }

    inline void DesignLoss(double f0, double t0, double fh, double th, double rate, float& g, float& p)
    {
        double w0 = 2.0 * PI * f0 / rate, wh = 2.0 * PI * fh / rate;
        if (wh > 3.0) wh = 3.0;
        double m0 = pow(10.0, -3.0 / (t0 * f0)), mh = pow(10.0, -3.0 / (th * f0));
        double want = mh / m0;
        double lo = 0.0, hi = 0.97;
        auto ratio = [&](double a) { return sqrt(1.0 - 2.0 * a * cos(w0) + a * a) / sqrt(1.0 - 2.0 * a * cos(wh) + a * a); };
        if (ratio(0.0) <= want) { p = 0.f; }
        else
        {
            for (int it = 0; it < 40; ++it) { double mid = 0.5 * (lo + hi); if (ratio(mid) > want) lo = mid; else hi = mid; }
            p = (float)(0.5 * (lo + hi));
        }
        double gg = m0 * sqrt(1.0 - 2.0 * p * cos(w0) + (double)p * p) / (1.0 - p);
        g = (float)(gg > 0.99999 ? 0.99999 : gg);
    }

    inline float DesignDispersion(double f0, double B, int M, double rate, double maxDelay)
    {
        double w1 = 2.0 * PI * f0 / rate;
        int K = (int)(5000.0 / f0); if (K > 9) K = 9; if (K < 2) K = 2;
        double best = 0.0, bestErr = 1e30;
        for (int s = 0; s <= 120; ++s)
        {
            double a = -0.92 * s / 120.0;
            if (M * (1.0 - a) / (1.0 + a) > maxDelay) break;
            double total = 2.0 * PI / w1;
            double d1 = M * ApDelay(a, w1);
            double rest = total - d1;
            double err = 0.0;
            for (int k = 2; k <= K; ++k)
            {
                double fk = k * f0 * sqrt((1.0 + B * k * k) / (1.0 + B));
                double wk = 2.0 * PI * fk / rate;
                if (wk > 3.05) break;
                double ph = wk * (rest + M * ApDelay(a, wk)) / (2.0 * PI) - k;
                err += ph * ph / ((double)k * k);
            }
            if (err < bestErr) { bestErr = err; best = a; }
        }
        return (float)best;
    }

    // ---------------------------------------------------------------
    //  Per key: tuning and the strings' filters
    // ---------------------------------------------------------------
    struct StringDef { int L; float frac, g, p, gd, pd, gain; };
    struct KeyDef
    {
        float f0, x, pan, hammerPos, damperT, level;
        int   ns, M;
        float ap;
        bool  damper;
        StringDef s[MAX_STRINGS];
    };

    struct Str
    {
        float line[DELAY];
        int   w = 0, L = 100;
        float frac = 0.f, fz = 0.f, fy = 0.f;
        float apz[MAX_AP] = {}, apy[MAX_AP] = {};
        float g = 0.99f, p = 0.f, lz = 0.f;
        float gT = 0.99f, pT = 0.f;
        float gain = 1.f;
    };

    struct Voice
    {
        bool  active = false, held = false;
        int   key = 0;
        int   ns = 1, M = 0;
        float ap = 0.f;
        Str   s[MAX_STRINGS];
        // excitation
        int   exPos = 1 << 30, hamD = 1;
        int   reg0 = 0, reg1 = 0, vel0 = 0, vel1 = 0;
        float regF = 0.f, velF = 0.f, exAmp = 0.f;
        // damper
        bool  damped = false, noDamper = false;
        float gFree[MAX_STRINGS], pFree[MAX_STRINGS], gDamp[MAX_STRINGS], pDamp[MAX_STRINGS];
        float pedalSeen = -1.f;
        float thump = 0.f, thumpLp = 0.f, thumpBp = 0.f;
        // release mechanical noise (key action clunk)
        float releaseNoise = 0.f, rnLp = 0.f;
        float pan = 0.f, strike = 0.f;
        float level = 0.f, peak = 0.f;
        uint32_t age = 0, seed = 1;
        float own[CHUNK];
        int   ownN = 0;
    };

    // ---------------------------------------------------------------
    //  Damper resonance bank
    // ---------------------------------------------------------------
    struct ResBank
    {
        static constexpr int N = 44;   // was 36: extend to cover more of the resonance range
        struct Comb { std::vector<float> line; float len = 100; int w = 0; float lz = 0; float pan = 0; };
        Comb c[N];
        float rate = 44100.f;
        void Init(float r)
        {
            rate = r;
            for (int i = 0; i < N; ++i)
            {
                int key = 24 + i;    // C1 .. G#4: extended range for richer bloom
                float f = 440.f * powf(2.f, (key - 69) / 12.f);
                c[i].len = rate / f - 0.5f;
                c[i].line.assign((size_t)c[i].len + 4, 0.f);
                c[i].w = 0; c[i].lz = 0.f;
                c[i].pan = ((float)i / (N - 1) - 0.5f) * 0.9f;
            }
        }
        void Clear() { for (Comb& k : c) { std::fill(k.line.begin(), k.line.end(), 0.f); k.lz = 0.f; } }
        void Process(const float* in, float* out, int frames, float amount, float pedal, float decayMul, float outGain)
        {
            if (c[0].line.empty()) return;
            float t60 = (0.15f + 3.5f * pedal * pedal) * decayMul;
            for (Comb& k : c)
            {
                float f0 = rate / (k.len + 0.5f);
                float g = powf(10.f, -3.f / (t60 * f0)) * 0.999f;
                int size = (int)k.line.size();
                float gl = sqrtf(0.5f * (1.f - k.pan)) * outGain, gr = sqrtf(0.5f * (1.f + k.pan)) * outGain;
                int ip = (int)k.len; float fr = k.len - (float)ip;
                for (int i = 0; i < frames; ++i)
                {
                    int r0 = k.w - ip; if (r0 < 0) r0 += size;
                    int r1 = r0 - 1; if (r1 < 0) r1 += size;
                    float y = k.line[(size_t)r0] * (1.f - fr) + k.line[(size_t)r1] * fr;
                    k.lz += (y - k.lz) * 0.5f;
                    k.line[(size_t)k.w] = k.lz * g + in[i] * pedal * amount;
                    if (++k.w >= size) k.w = 0;
                    out[i * 2] += y * gl; out[i * 2 + 1] += y * gr;
                }
            }
        }
    };

    // ---------------------------------------------------------------
    //  Brilliance filter: a shelving EQ like the FP-10's Brilliance 0..10
    //  At 50 (default) it's neutral. Below 50 it cuts treble. Above 50 it boosts.
    // ---------------------------------------------------------------
    struct BrillianceFilter
    {
        float lL = 0.f, lR = 0.f;  // lowpass state
        void Process(float* io, int frames, float brilliance, float rate)
        {
            // map 0..100 to a treble gain of -6 dB .. +4 dB
            float b = (brilliance - 50.f) / 50.f;   // -1 .. +1
            // cutoff frequency: lower = darker
            float fc = 2000.f + 3000.f * (brilliance / 100.f);
            float k = 1.f - expf(-2.f * PI * fc / rate);
            // mix: below cutoff is passed through, above is scaled
            float trebleGain = powf(10.f, b * 0.3f);   // ±6 dB range
            for (int n = 0; n < frames; ++n)
            {
                float inL = io[n * 2], inR = io[n * 2 + 1];
                lL += (inL - lL) * k;
                lR += (inR - lR) * k;
                float hiL = inL - lL, hiR = inR - lR;
                io[n * 2]     = lL + hiL * trebleGain;
                io[n * 2 + 1] = lR + hiR * trebleGain;
            }
        }
    };

    // ---------------------------------------------------------------
    //  The piano
    // ---------------------------------------------------------------
    class Piano
    {
    public:
        void Init(float rate)
        {
            m_rate = rate;
            m_tab = &GetTables(rate);
            m_v.assign(VOICES, Voice());
            m_bank.Init(rate);
            m_reverb.Init(rate);
            m_mono.assign(4096, 0.f);
            m_prev.clear(); m_prev.reserve(4096);
            m_built = false;
            Params keep = m_p;
            for (int m = 0; m < NUM_MODELS; ++m) { m_p.model = m; Rebuild(); }
            m_p = keep;
            Rebuild();
            m_ready = true;
        }
        bool Ready() const { return m_ready; }

        void SetParams(const Params& p)
        {
            bool tune = p.model != m_p.model || p.decay != m_p.decay || p.unison != m_p.unison || p.stretch != m_p.stretch;
            bool disp = p.model != m_p.model || !m_built;
            m_p = p;
            if (m_ready && (tune || disp)) Rebuild(disp);
        }

        void NoteOn(int key, int vel)
        {
            if (!m_ready || vel <= 0) return;
            if (key < FIRST_KEY) key = FIRST_KEY;
            if (key > LAST_KEY) key = LAST_KEY;
            const KeyDef& kd = m_keys[key - FIRST_KEY];
            const ModelDef& md = Model(m_p.model);
            Voice* pv = nullptr;
            for (Voice& o : m_v) if (o.active && o.key == key) { pv = &o; break; }
            bool fresh = pv == nullptr;
            if (fresh) pv = FreeVoice();
            Voice& V = *pv;
            if (fresh)
            {
                V = Voice();
                V.active = true; V.key = key;
                V.ns = kd.ns; V.M = kd.M; V.ap = kd.ap; V.pan = kd.pan;
                V.noDamper = !kd.damper;
                V.seed = 0x9E3779B9u * (uint32_t)(key + 7) ^ (m_counter * 2654435761u);
                for (int i = 0; i < kd.ns; ++i)
                {
                    Str& s = V.s[i];
                    memset(s.line, 0, sizeof(s.line));
                    s.w = 0; s.L = kd.s[i].L; s.frac = kd.s[i].frac; s.fz = s.fy = 0.f;
                    memset(s.apz, 0, sizeof(s.apz)); memset(s.apy, 0, sizeof(s.apy));
                    s.g = s.gT = kd.s[i].g; s.p = s.pT = kd.s[i].p; s.lz = 0.f; s.gain = kd.s[i].gain;
                    V.gFree[i] = kd.s[i].g; V.pFree[i] = kd.s[i].p; V.gDamp[i] = kd.s[i].gd; V.pDamp[i] = kd.s[i].pd;
                }
            }
            V.held = true; V.damped = false; V.pedalSeen = -1.f;
            V.age = ++m_counter;
            V.releaseNoise = 0.f; V.rnLp = 0.f;

            // --- VELOCITY CURVE v2 ---
            // smoother, wider dynamic range (~42 dB), matching FP-10's "Medium" touch
            float v = (float)vel / 127.f;
            V.strike = v;

            // hammer brightness: blend of velocity + user control + model character
            float bright = v + (float)(m_p.hammer - 50) / 100.f * 0.7f + md.bright;
            // brilliance also shifts the hammer (subtly)
            bright += (float)(m_p.brilliance - 50) / 100.f * 0.15f;
            bright = bright < 0.f ? 0.f : bright > 1.f ? 1.f : bright;

            float vf = bright * (TABLE_VEL - 1), rf = kd.x * (TABLE_REG - 1);
            V.vel0 = (int)vf; V.vel1 = V.vel0 + 1 < TABLE_VEL ? V.vel0 + 1 : V.vel0; V.velF = vf - (float)V.vel0;
            V.reg0 = (int)rf; V.reg1 = V.reg0 + 1 < TABLE_REG ? V.reg0 + 1 : V.reg0; V.regF = rf - (float)V.reg0;

            // volume: wider dynamic range with a perceptual curve
            // pp = barely audible, mf = comfortable, ff = powerful
            float velCurve = powf(v, 1.45f);   // slightly concave: natural piano feel
            V.exAmp = (velCurve * 0.065f + 0.001f * v) * kd.level;
            V.exPos = 0;
            V.hamD = (int)(kd.hammerPos * (m_rate / kd.f0)); if (V.hamD < 1) V.hamD = 1;
            V.peak = 1.f;
        }

        void NoteOff(int key)
        {
            for (Voice& v : m_v)
                if (v.active && v.key == key && v.held)
                {
                    v.held = false;
                    // mechanical key-release noise (action clunk)
                    float keyOff = (float)m_p.keyOff / 50.f;
                    v.releaseNoise = 2.5e-3f * keyOff * (0.2f + 0.8f * v.strike);
                    v.rnLp = 0.f;
                }
        }

        void Pedal(float amount) { m_pedal = amount < 0.f ? 0.f : amount > 1.f ? 1.f : amount; }
        void Sustain(bool on) { Pedal(on ? 1.f : 0.f); }

        void AllOff() { for (Voice& v : m_v) v.active = false; m_bank.Clear(); m_reverb.Clear(); m_pedal = 0.f; }
        int  ActiveVoices() const { int n = 0; for (const Voice& v : m_v) n += v.active ? 1 : 0; return n; }

        void Render(float* out, int frames)
        {
            while (frames > CHUNK) { RenderChunk(out, CHUNK); out += CHUNK * 2; frames -= CHUNK; }
            RenderChunk(out, frames);
        }

        const KeyDef& Key(int key) const { return m_keys[(key < FIRST_KEY ? FIRST_KEY : key > LAST_KEY ? LAST_KEY : key) - FIRST_KEY]; }

    private:
        void RenderChunk(float* dest, int frames)
        {
            if (!m_ready || frames <= 0) return;
            float* out = m_tmp;
            memset(out, 0, sizeof(float) * 2 * (size_t)frames);
            if ((int)m_mono.size() < frames) m_mono.assign((size_t)frames, 0.f);
            std::fill(m_mono.begin(), m_mono.begin() + frames, 0.f);

            const ModelDef& md = Model(m_p.model);
            const Tables& T = *m_tab;
            float bodyMix = (float)m_p.body / 50.f * md.body;
            float symp = (float)m_p.stringRes / 100.f * 1.6e-4f;     // slightly more resonance than v1
            float keyOff = (float)m_p.keyOff / 50.f;
            float outGain = 48.f * md.gain * (float)m_p.volume / 100.f;   // slightly louder base than v1

            for (Voice& v : m_v)
            {
                if (!v.active) continue;

                // dampers
                bool up = !v.held && !v.noDamper;
                float pedal = up ? m_pedal : 1.f;
                if (pedal != v.pedalSeen)
                {
                    float d = 1.f - pedal;
                    for (int i = 0; i < v.ns; ++i)
                    {
                        v.s[i].gT = v.gFree[i] * powf(v.gDamp[i] / v.gFree[i], d * d);
                        v.s[i].pT = v.pFree[i] + (v.pDamp[i] - v.pFree[i]) * d;
                    }
                    if (up && pedal < 0.5f && v.pedalSeen >= 0.5f)
                        v.thump = 1.5e-3f * keyOff * (0.3f + 0.7f * v.strike) * (v.level > 0.01f ? 1.f : v.level * 100.f);
                    if (v.pedalSeen < 0.f && up && pedal < 0.5f) v.thump = 0.f;
                    v.pedalSeen = pedal;
                    v.damped = up && pedal < 0.5f;
                }

                // excitation
                const float* d0 = T.dry[v.reg0][v.vel0].data(); const float* d1 = T.dry[v.reg0][v.vel1].data();
                const float* d2 = T.dry[v.reg1][v.vel0].data(); const float* d3 = T.dry[v.reg1][v.vel1].data();
                const float* b0 = T.body[v.reg0][v.vel0].data(); const float* b1 = T.body[v.reg0][v.vel1].data();
                const float* b2 = T.body[v.reg1][v.vel0].data(); const float* b3 = T.body[v.reg1][v.vel1].data();
                float w0 = (1.f - v.regF) * (1.f - v.velF), w1 = (1.f - v.regF) * v.velF, w2 = v.regF * (1.f - v.velF), w3 = v.regF * v.velF;
                auto ex = [&](int i) -> float
                {
                    if (i < 0 || i >= T.bodyLen) return 0.f;
                    float s = (b0[i] * w0 + b1[i] * w1 + b2[i] * w2 + b3[i] * w3) * bodyMix;
                    if (i < T.dryLen) s += d0[i] * w0 + d1[i] * w1 + d2[i] * w2 + d3[i] * w3;
                    return s;
                };

                float gl = sqrtf(0.5f * (1.f - v.pan)), gr = sqrtf(0.5f * (1.f + v.pan));
                float peak = 0.f;
                const int M = v.M; const float a = v.ap;
                const int prevN = (int)m_prev.size();
                const float glide = 1.f - expf(-1.f / (0.012f * m_rate));
                const float sympV = v.damped ? 0.f : symp;

                for (int n = 0; n < frames; ++n)
                {
                    float e = 0.f;
                    if (v.exPos < T.bodyLen + v.hamD)
                    {
                        e = (ex(v.exPos) - 0.92f * ex(v.exPos - v.hamD)) * v.exAmp;
                        ++v.exPos;
                    }
                    float in = e + (n < prevN ? m_prev[(size_t)n] - (n < v.ownN ? v.own[n] : 0.f) : 0.f) * sympV;
                    float sum = 0.f;
                    for (int k = 0; k < v.ns; ++k)
                    {
                        Str& s = v.s[k];
                        int r = s.w - s.L; if (r < 0) r += DELAY;
                        float x = s.line[r];
                        float y = s.frac * x + s.fz - s.frac * s.fy; s.fz = x; s.fy = y;
                        for (int j = 0; j < M; ++j) { float o = a * y + s.apz[j] - a * s.apy[j]; s.apz[j] = y; s.apy[j] = o; y = o; }
                        s.g += (s.gT - s.g) * glide; s.p += (s.pT - s.p) * glide;
                        s.lz = s.g * (1.f - s.p) * y + s.p * s.lz;
                        float wv = s.lz + in * s.gain;
                        s.line[s.w] = wv;
                        if (++s.w >= DELAY) s.w = 0;
                        sum += wv * s.gain;
                    }

                    // damper thump
                    if (v.thump > 1e-5f)
                    {
                        v.seed = v.seed * 1664525u + 1013904223u;
                        float nz = (float)(int32_t)v.seed / 2147483648.f;
                        v.thumpLp += (nz - v.thumpLp) * 0.08f; v.thumpBp += (v.thumpLp - v.thumpBp) * 0.02f;
                        sum += (v.thumpLp - v.thumpBp) * v.thump;
                        v.thump *= 0.9985f;
                    }

                    // key-release mechanical noise (action clunk, separate from string damping)
                    if (v.releaseNoise > 1e-5f)
                    {
                        v.seed = v.seed * 1664525u + 1013904223u;
                        float nz = (float)(int32_t)v.seed / 2147483648.f;
                        v.rnLp += (nz - v.rnLp) * 0.15f;
                        sum += v.rnLp * v.releaseNoise;
                        v.releaseNoise *= 0.997f;
                    }

                    m_mono[(size_t)n] += sum;
                    v.own[n] = sum;
                    sum *= outGain;
                    float as = fabsf(sum); if (as > peak) peak = as;
                    out[n * 2] += sum * gl; out[n * 2 + 1] += sum * gr;
                }
                v.ownN = frames;
                v.level = peak;
                if (v.exPos >= T.bodyLen + v.hamD && peak < 2e-5f && (v.damped || peak < 4e-6f)) v.active = false;
            }

            m_prev.assign(m_mono.begin(), m_mono.begin() + frames);

            // damper resonance
            if (m_p.damperRes > 0)
                m_bank.Process(m_mono.data(), out, frames, (float)m_p.damperRes / 100.f * 0.003f, m_pedal, md.decay * (float)m_p.decay / 100.f, outGain);

            // DC blocker
            {
                const float r = 1.f - 2.f * PI * 8.f / m_rate;
                for (int n = 0; n < frames; ++n)
                {
                    float l = out[n * 2], rr = out[n * 2 + 1];
                    float yl = l - m_dcXL + r * m_dcYL, yr = rr - m_dcXR + r * m_dcYR;
                    m_dcXL = l; m_dcXR = rr; m_dcYL = yl; m_dcYR = yr;
                    out[n * 2] = yl; out[n * 2 + 1] = yr;
                }
            }

            // lid filter
            float lid = (float)m_p.lid / 100.f;
            if (lid < 0.999f)
            {
                float fc = 2500.f + 17500.f * lid * lid;
                float k = 1.f - expf(-2.f * PI * fc / m_rate);
                for (int n = 0; n < frames; ++n)
                {
                    m_lidL += (out[n * 2] - m_lidL) * k; m_lidR += (out[n * 2 + 1] - m_lidR) * k;
                    out[n * 2] = m_lidL; out[n * 2 + 1] = m_lidR;
                }
            }

            // --- BRILLIANCE (FP-10's Brilliance 0..10) ---
            m_brill.Process(out, frames, (float)m_p.brilliance, m_rate);

            // --- REVERB / AMBIENCE (FP-10's Ambience 0..10) ---
            if (m_p.ambience > 0)
            {
                float wet = (float)m_p.ambience / 100.f;
                // room size scales with ambience (small room at 10%, hall at 100%)
                float roomSize = 0.5f + 0.45f * wet;
                float damping = 0.4f + 0.3f * (1.f - wet);   // more reverb = less damping = brighter tail
                m_reverb.Process(out, frames, wet, roomSize, damping);
            }

            for (int n = 0; n < frames * 2; ++n) dest[n] += out[n];
        }

        Voice* FreeVoice()
        {
            for (Voice& v : m_v) if (!v.active) return &v;
            Voice* use = &m_v[0]; float low = 1e9f;
            for (Voice& v : m_v) { float l = v.level * (v.held ? 4.f : 1.f); if (l < low) { low = l; use = &v; } }
            return use;
        }

        void Rebuild(bool dispersion = false)
        {
            const ModelDef& md = Model(m_p.model);
            float decayMul = md.decay * (float)(m_p.decay < 30 ? 30 : m_p.decay > 300 ? 300 : m_p.decay) / 100.f;
            float stretch = (float)m_p.stretch / 50.f;
            float uni = (float)m_p.unison / 50.f * md.unison;

            for (int k = 0; k < KEYS; ++k)
            {
                int key = k + FIRST_KEY;
                KeyDef& kd = m_keys[k];
                float x = (float)k / (KEYS - 1);
                kd.x = x;

                // stretch tuning (Railsback)
                float semis = (float)(key - 69);
                float cents = semis < 0 ? -0.0235f * powf(-semis, 1.8f) * 0.55f : 0.041f * powf(semis, 1.8f) * 0.55f;
                cents *= stretch;
                double f0 = 440.0 * pow(2.0, (semis + cents / 100.0) / 12.0);
                kd.f0 = (float)f0;
                kd.pan = (x - 0.5f) * 0.75f;

                // treble level boost (short strings get less energy from the hammer)
                float boost = 60.f * (x - 0.5f); boost = boost < 0.f ? 0.f : boost > 20.f ? 20.f : boost;
                kd.level = powf(10.f, boost / 20.f);

                kd.ns = key < 31 ? 1 : key < 46 ? 2 : 3;
                kd.M = key < 45 ? 6 : key < 72 ? 4 : key < 92 ? 3 : 2;
                kd.hammerPos = key < 80 ? 0.122f : 0.122f - (float)(key - 80) * 0.0018f;
                kd.damper = key < 89;

                // stiffness (inharmonicity)
                double logB = key > 36 ? -4.0 + 0.0285 * (key - 36) : -4.0 + 0.012 * (36 - key);
                double B = pow(10.0, logB) * md.inharm;
                double period = m_rate / f0;
                int mi = m_p.model < 0 ? 0 : m_p.model >= NUM_MODELS ? NUM_MODELS - 1 : m_p.model;
                if (!m_apDone[mi]) m_ap[mi][k] = DesignDispersion(f0, B, kd.M, m_rate, period * 0.7 - 2.0);
                kd.ap = m_ap[mi][k];

                // --- DECAY v2: two-stage ---
                // Stage 1 (fast): unison strings dephase, initial energy drops
                // Stage 2 (slow): strings partially synchronize, the "aftersound" rings long
                // The loss filter is designed for the SLOW stage; the fast stage happens
                // naturally from the unison detuning (slightly different decay per string)
                double t0 = 28.0 * exp(-3.0 * x) * decayMul;   // slightly longer than v1
                double fh = f0 * 6.0 < 3200.0 ? 3200.0 : f0 * 3.0;
                double th = (f0 > 900.0 ? t0 * 0.32 : 0.95 * decayMul * (1.0 + 1.5 * (1.0 - x)));
                if (th > t0 * 0.9) th = t0 * 0.9;
                double td = (0.07 + 0.55 * (1.0 - x) * (1.0 - x));

                // unison strings
                static const float SPREAD[3] = { 0.f, 1.f, -0.75f };
                uint32_t seed = 977u * (uint32_t)key + 12345u;
                for (int i = 0; i < kd.ns; ++i)
                {
                    seed = seed * 1664525u + 1013904223u;
                    float r = 0.6f + 0.8f * (float)(seed >> 8) / 16777216.f;
                    float c = kd.ns == 1 ? 0.f : SPREAD[i] * r * (0.35f + 1.3f * x) * uni;
                    double fs = f0 * pow(2.0, c / 1200.0);
                    StringDef& s = kd.s[i];
                    float g, p;

                    // TWO-STAGE: each string has a slightly different T60
                    // String 0 (central): longest decay (the "aftersound" carrier)
                    // String 1: 15% shorter (drives the initial fast decay by going out of phase)
                    // String 2: 10% shorter
                    double t0s = t0;
                    if (kd.ns > 1) {
                        if (i == 1) t0s *= 0.85;
                        if (i == 2) t0s *= 0.90;
                    }
                    DesignLoss(fs, t0s, fh, th, m_rate, g, p);
                    s.g = g; s.p = p;
                    DesignLoss(fs, td, fh, td * 0.4, m_rate, g, p);
                    s.gd = g; s.pd = p;

                    double w = 2.0 * PI * fs / m_rate;
                    double total = m_rate / fs - kd.M * ApDelay(kd.ap, w) - LossDelay(s.p, w);
                    int L = (int)floor(total - 0.5);
                    double fr = total - L;
                    if (L < 2) { L = 2; fr = 1.0; }
                    if (L > DELAY - 2) L = DELAY - 2;
                    s.L = L;
                    {
                        double lo = -0.95, hi = 0.95;
                        for (int it = 0; it < 40; ++it) { double mid = 0.5 * (lo + hi); if (ApDelay(mid, w) > fr) lo = mid; else hi = mid; }
                        s.frac = (float)(0.5 * (lo + hi));
                    }
                    s.gain = 1.f / sqrtf((float)kd.ns);
                }
            }
            m_built = true;
            m_apDone[m_p.model < 0 ? 0 : m_p.model >= NUM_MODELS ? NUM_MODELS - 1 : m_p.model] = true;
        }

        float m_rate = 44100.f;
        const Tables* m_tab = nullptr;
        Params m_p;
        KeyDef m_keys[KEYS];
        float  m_ap[NUM_MODELS][KEYS] = {};
        bool   m_apDone[NUM_MODELS] = {};
        bool   m_built = false, m_ready = false;
        std::vector<Voice> m_v;
        ResBank m_bank;
        Reverb  m_reverb;
        BrillianceFilter m_brill;
        std::vector<float> m_mono;
        std::vector<float> m_prev;
        float  m_pedal = 0.f;
        float  m_lidL = 0.f, m_lidR = 0.f;
        float  m_tmp[CHUNK * 2];
        float  m_dcXL = 0.f, m_dcXR = 0.f, m_dcYL = 0.f, m_dcYR = 0.f;
        uint32_t m_counter = 0;
    };
}
