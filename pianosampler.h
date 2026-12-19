#pragma once
// =====================================================================
//  pianosampler.h - plays recorded piano notes ("Sampled Piano")
//
//  A sample set is a folder of WAV files, one per recorded note and
//  loudness:  n060_v100.wav = key 60 (middle C) played with velocity 100.
//  "Sample My Piano" (piano.cpp) records such a folder from your own piano.
//
//  Playing a key: the nearest recorded key is used and sped up / slowed
//  down to the right pitch (at most a few half steps), and the two
//  recordings closest in loudness are mixed - so soft and hard playing
//  really sound different, like on the real piano.
//
//  Release sounds:  r060_v080.wav = what key 60 sounds like when it is let
//  go (the damper falling on the string). When you let go of a key, that
//  recording is played at the level the note has at that moment, while the
//  note itself fades out quickly - so the end of every note sounds real too.
//
//  Header only and plain C++, so it can be tested without Windows.
// =====================================================================
#include <cmath>
#include <cstring>
#include <cctype>
#include <cstdint>
#include <vector>
#include <algorithm>
#include <memory>

namespace PianoSampler
{
    struct Sample
    {
        int key = 60, vel = 100, rate = 44100;
        std::vector<int16_t> data;        // stereo, L R L R ...
        int frames = 0;
        bool release = false;             // r060_v080.wav: the sound of letting go
        float headRms = 0.f;              // loudness of its first 20 ms (release sounds)
        float lowerCorrelation = 0.f;    // correlation with the preceding velocity layer
    };

    // Reads a WAV (16 or 24 bit PCM, mono or stereo) into a stereo 16-bit sample. false = not usable.
    inline bool ParseWav(const uint8_t* d, size_t n, Sample& out)
    {
        if (n < 44 || memcmp(d, "RIFF", 4) != 0 || memcmp(d + 8, "WAVE", 4) != 0) return false;
        size_t pos = 12; int fmt = 0, ch = 0, bits = 0, rate = 0; bool haveFmt = false;
        while (pos + 8 <= n)
        {
            uint32_t len; memcpy(&len, d + pos + 4, 4);
            size_t body = pos + 8;
            if (memcmp(d + pos, "fmt ", 4) == 0 && body + 16 <= n)
            {
                uint16_t f, c, b; uint32_t r;
                memcpy(&f, d + body, 2); memcpy(&c, d + body + 2, 2); memcpy(&r, d + body + 4, 4); memcpy(&b, d + body + 14, 2);
                fmt = f; ch = c; rate = (int)r; bits = b; haveFmt = true;
            }
            else if (memcmp(d + pos, "data", 4) == 0 && haveFmt)
            {
                if ((fmt != 1 && fmt != 0xFFFE) || (bits != 16 && bits != 24) || ch < 1 || ch > 2 || rate < 8000) return false;
                size_t avail = n - body; if (len < avail) avail = len;
                int bytes = bits / 8;
                size_t frames = avail / (size_t)(bytes * ch);
                out.data.resize(frames * 2);
                for (size_t i = 0; i < frames; ++i)
                    for (int c = 0; c < 2; ++c)
                    {
                        const uint8_t* s = d + body + (i * ch + (c < ch ? c : 0)) * bytes;
                        int v = bits == 16 ? (int16_t)(s[0] | (s[1] << 8)) : (int16_t)(s[1] | (s[2] << 8));
                        out.data[i * 2 + c] = (int16_t)v;
                    }
                out.frames = (int)frames; out.rate = rate;
                return frames > 0;
            }
            size_t next = body + len + (len & 1);
            if (next <= pos) break;
            pos = next;
        }
        return false;
    }

    // "n060_v100.wav" -> key 60, velocity 100
    inline bool ParseName(const char* name, int& key, int& vel)
    {
        for (const char* p = name; *p; ++p)
        {
            if (*p != 'n' || !isdigit((unsigned char)p[1])) continue;
            const char* q = p + 1; int k = 0, v = 0;
            while (isdigit((unsigned char)*q)) k = k * 10 + (*q++ - '0');
            if (q[0] != '_' || q[1] != 'v' || !isdigit((unsigned char)q[2])) continue;
            q += 2;
            while (isdigit((unsigned char)*q)) v = v * 10 + (*q++ - '0');
            if (k <= 127 && v >= 1 && v <= 127) { key = k; vel = v; return true; }
        }
        return false;
    }

    // "r060_v080.wav" -> key 60, velocity 80 (release sound)
    inline bool ParseReleaseName(const char* name, int& key, int& vel)
    {
        for (const char* p = name; *p; ++p)
        {
            if (*p != 'r' || !isdigit((unsigned char)p[1])) continue;
            const char* q = p + 1; int k = 0, v = 0;
            while (isdigit((unsigned char)*q)) k = k * 10 + (*q++ - '0');
            if (q[0] != '_' || q[1] != 'v' || !isdigit((unsigned char)q[2])) continue;
            q += 2;
            while (isdigit((unsigned char)*q)) v = v * 10 + (*q++ - '0');
            if (k <= 127 && v >= 1 && v <= 127) { key = k; vel = v; return true; }
        }
        return false;
    }

    // RMS of 'frames' stereo frames starting at 'from'
    inline float Rms(const Sample& s, double from, int frames)
    {
        int a = (int)from; if (a < 0) a = 0;
        int b = a + frames; if (b > s.frames) b = s.frames;
        if (b <= a) return 0.f;
        double sum = 0.0;
        for (int i = a; i < b; ++i) { double l = s.data[(size_t)i * 2], r = s.data[(size_t)i * 2 + 1]; sum += l * l + r * r; }
        return (float)sqrt(sum / (double)((b - a) * 2)) / 32768.f;
    }

    struct Voice
    {
        bool active = false, held = false, sustained = false, releasing = false;
        int key = 0;
        const Sample* a = nullptr; const Sample* b = nullptr;
        float mix = 0.f;                  // 0 = only a, 1 = only b
        double pos = 0.0, step = 1.0, posB = 0.0, stepB = 1.0;
        float gain = 1.f, env = 1.f, relMul = 1.f;
        bool isRelease = false;           // plays a release sound, ends by itself
        uint32_t age = 0;
    };

    struct Library
    {
        std::vector<Sample> m_s;
        std::vector<int> m_layers[128];
        int m_relFor[128] = {};
        int m_relCount = 0;
        float m_norm = 1.f;
    };

    class Sampler
    {
    public:
        static constexpr int VOICES = 128;

        // Builds an immutable library. Returns the number of recorded keys.
        int Load(std::vector<Sample>& samples)
        {
            auto next = std::make_shared<Library>();
            Library& D = *next;
            D.m_s.swap(samples);
            for (int& r : D.m_relFor) r = -1;
            for (Sample& s : D.m_s) s.headRms = Rms(s, s.rate / 100, s.rate / 10);
            // release sounds go to their own list
            std::vector<int> rel;
            for (int i = 0; i < (int)D.m_s.size(); ++i)
                if (D.m_s[i].release) { D.m_s[i].headRms = Rms(D.m_s[i], 0, D.m_s[i].rate / 50); rel.push_back(i); }
            D.m_relCount = (int)rel.size();
            for (int k = 0; k < 128 && !rel.empty(); ++k)
            {
                int best = rel[0];
                for (int i : rel) if (abs(D.m_s[i].key - k) < abs(D.m_s[best].key - k)) best = i;
                D.m_relFor[k] = best;
            }
            bool anyNote = false;
            for (const Sample& s : D.m_s) if (!s.release) anyNote = true;
            if (!anyNote) return 0;
            // loudest point of all recordings -> one gain for the whole set (soft stays soft)
            int peak = 1;
            for (const Sample& s : D.m_s) if (!s.release) for (int16_t v : s.data) { int a = v < 0 ? -v : v; if (a > peak) peak = a; }
            D.m_norm = 0.5f / ((float)peak / 32768.f);                         // headroom: many notes together must not overload
            // for every key: the recordings of the nearest recorded key, softest first
            std::vector<int> keys;
            for (const Sample& s : D.m_s) if (!s.release && std::find(keys.begin(), keys.end(), s.key) == keys.end()) keys.push_back(s.key);
            for (int k = 0; k < 128; ++k)
            {
                int best = keys[0];
                for (int sk : keys)
                {
                    int d = abs(sk - k), bd = abs(best - k);
                    if (d < bd || (d == bd && sk > best)) best = sk;      // tie: the higher one (pitching down sounds better)
                }
                for (int i = 0; i < (int)D.m_s.size(); ++i) if (D.m_s[i].key == best && !D.m_s[i].release) D.m_layers[k].push_back(i);
                std::sort(D.m_layers[k].begin(), D.m_layers[k].end(), [&D](int x, int y) { return D.m_s[x].vel < D.m_s[y].vel; });
                const auto& layers = D.m_layers[k];
                for (size_t j = 1; j < layers.size(); ++j)
                {
                    const Sample& a = D.m_s[layers[j - 1]]; Sample& b = D.m_s[layers[j]];
                    double ab = 0, aa = 0, bb = 0;
                    for (int n = 0; n < 2205; n += 2)
                    {
                        int ai = a.rate / 100 + (int)((double)n * a.rate / 22050);
                        int bi = b.rate / 100 + (int)((double)n * b.rate / 22050);
                        if (ai >= a.frames || bi >= b.frames) break;
                        for (int c = 0; c < 2; ++c)
                        {
                            double x = a.data[(size_t)ai * 2 + c], y = b.data[(size_t)bi * 2 + c];
                            aa += x * x; bb += y * y; ab += x * y;
                        }
                    }
                    b.lowerCorrelation = aa > 0 && bb > 0 ? (float)(ab / sqrt(aa * bb)) : 0.f;
                }
            }
            AllOff(); m_library = next;
            return (int)keys.size();
        }

        bool Ready() const { return !Data().m_layers[60].empty(); }
        std::shared_ptr<const Library> GetLibrary() const { return m_library; }
        void UseLibrary(std::shared_ptr<const Library> library) { AllOff(); m_library = std::move(library); }

        // Plays the recordings of another sampler (the looper's tracks: no second copy in memory).
        // A track retains this immutable library even if the live piano loads
        // another set. The WAV audio is never duplicated between players.
        void ShareSamples(const Sampler* other) { AllOff(); if (other != this) m_library = other ? other->m_library : nullptr; }
        int  ReleaseCount() const { return Data().m_relCount; }
        void SetReleaseSounds(bool on, float volume) { m_relOn = on; m_relVol = volume; }
        size_t Bytes() const { size_t b = 0; for (const Sample& s : Data().m_s) b += s.data.size() * 2; return b; }
        int  Count() const { return (int)Data().m_s.size(); }

        void SetRelease(float seconds) { m_release = seconds < 0.03f ? 0.03f : seconds; }
        void SetResonance(int amount)
        {
            m_resonance = (std::max)(0, (std::min)(100, amount)) / 100.f;
            if (m_resonance == 0.f) for (auto& m : m_modes) m.y1 = m.y2 = 0.f;
        }

        void NoteOn(int key, int vel, int outRate)
        {
            const Library& D = Data();
            if (D.m_s.empty() || key < 0 || key > 127 || vel <= 0) return;
            PrepareResonance(outRate); m_held[key] = true;
            const std::vector<int>& L = D.m_layers[key];
            if (L.empty()) return;
            // With the pedal down previous strikes keep ringing underneath the
            // new hammer strike; do not choke every repetition to 50 ms.
            for (Voice& v : m_v) if (v.active && v.key == key && !v.releasing && !v.isRelease)
            { v.held = false; if (m_pedal >= 0.65f) v.sustained = true; else Release(v, 0.06f, outRate); }

            // the two recordings around this loudness
            int lo = L[0], hi = L[0];
            for (int i : L) { if (D.m_s[i].vel <= vel) lo = i; }
            hi = lo;
            for (int i : L) if (D.m_s[i].vel >= vel) { hi = i; break; }
            if (D.m_s[lo].vel > vel) hi = lo;                                   // softer than the softest recording
            float mix = 0.f;
            if (hi != lo) mix = (float)(vel - D.m_s[lo].vel) / (float)(D.m_s[hi].vel - D.m_s[lo].vel);
            float gain = 1.f;
            if (vel < D.m_s[lo].vel) gain = powf((float)vel / (float)D.m_s[lo].vel, 1.3f);     // even softer: turn it down
            if (vel > D.m_s[hi].vel) gain = powf((float)vel / (float)D.m_s[hi].vel, 0.6f);

            Voice& v = *FreeVoice();
            v = Voice();
            v.active = true; v.held = true; v.key = key;
            v.a = &D.m_s[lo]; v.b = &D.m_s[hi]; v.mix = mix;
            v.step = pow(2.0, (double)(key - v.a->key) / 12.0) * (double)v.a->rate / (double)outRate;
            v.stepB = pow(2.0, (double)(key - v.b->key) / 12.0) * (double)v.b->rate / (double)outRate;
            v.gain = gain * D.m_norm;
            // Independent analogue captures are not phase locked. Linear
            // crossfades lose energy in the middle of a velocity interval.
            // Equal-power interpolation preserves their recorded dynamics.
            if (hi != lo)
            {
                float a = v.a->headRms, b = v.b->headRms;
                float linear = a * (1.f - mix) + b * mix;
                float energy = sqrtf((std::max)(0.f, a * a * (1.f - mix) * (1.f - mix) + b * b * mix * mix +
                    2.f * a * b * mix * (1.f - mix) * v.b->lowerCorrelation));
                if (energy > 0.00001f) v.gain *= (std::min)(1.414214f, linear / energy);
            }
            v.env = 1.f;
            v.age = ++m_counter;
        }

        void NoteOff(int key, int outRate)
        {
            if (key >= 0 && key < 128) m_held[key] = false;
            for (Voice& v : m_v)
                if (v.active && v.key == key && v.held)
                {
                    v.held = false;
                    if (key >= 89) continue;                    // the top keys of a real piano have no dampers: they ring out
                    if (m_pedal >= 0.65f) v.sustained = true;
                    else LetGo(v, outRate);
                }
        }

        void Sustain(bool on, int outRate)
        {
            Pedal(on ? 1.f : 0.f, outRate);
        }
        void Pedal(float amount, int outRate)
        {
            PrepareResonance(outRate);
            float old = m_pedal;
            m_pedal = (std::max)(0.f, (std::min)(1.f, amount));
            for (Voice& v : m_v)
            {
                if (!v.active || v.held || v.isRelease || v.key >= 89) continue;
                if (m_pedal >= 0.65f)
                {
                    if (v.env > 0.01f) { v.sustained = true; v.releasing = false; }
                }
                else if (v.sustained || (v.releasing && old != m_pedal))
                { v.sustained = false; LetGo(v, outRate); }
            }
        }

        void AllOff()
        {
            for (Voice& v : m_v) v.active = false;
            for (Voice& v : m_fading) v.active = false;
            for (auto& m : m_modes) m.y1 = m.y2 = 0.f;
            memset(m_held, 0, sizeof(m_held)); m_pedal = 0.f;
        }
        int  ActiveVoices() const { int n = 0; for (const Voice& v : m_v) n += v.active ? 1 : 0; return n; }

        void Render(float* out, int frames)
        {
            if (m_resonance > 0.f && m_resRate)
            {
                while (frames > 0)
                {
                    int n = (std::min)(frames, 256);
                    float dry[512] = {};
                    for (Voice& v : m_v) RenderVoice(v, dry, n);
                    for (Voice& v : m_fading) RenderVoice(v, dry, n);
                    for (int j = 0; j < RES_MODES; ++j)
                    {
                        auto& m = m_modes[j];
                        float open = m_held[j + 24] ? 1.f : m_pedal;
                        float r = m.damped + (m.free - m.damped) * open * open;
                        float a = 2.f * r * m.cs, b = r * r;
                        float inputGain = (1.f - r) * m.sn * open;
                        float pan = (j / (float)(RES_MODES - 1) - 0.5f) * 0.6f;
                        for (int i = 0; i < n; ++i)
                        {
                            float y = inputGain * (dry[i * 2] + dry[i * 2 + 1]) * 0.5f + a * m.y1 - b * m.y2;
                            m.y2 = m.y1; m.y1 = fabsf(y) < 1e-20f ? 0.f : y;
                            out[i * 2] += y * m_resonance * 0.12f * (1.f - pan);
                            out[i * 2 + 1] += y * m_resonance * 0.12f * (1.f + pan);
                        }
                    }
                    for (int i = 0; i < n * 2; ++i) out[i] += dry[i];
                    out += n * 2; frames -= n;
                }
                return;
            }
            for (Voice& v : m_v) RenderVoice(v, out, frames);
            for (Voice& v : m_fading) RenderVoice(v, out, frames);         // notes taken over by new ones: a quick fade, no click
        }

    private:
        static constexpr int RES_MODES = 48;
        struct Resonator { float y1 = 0, y2 = 0, cs = 0, sn = 0, damped = 0, free = 0; };
        Resonator m_modes[RES_MODES];
        bool m_held[128] = {};
        int m_resRate = 0;
        float m_resonance = 0.f;
        void PrepareResonance(int rate)
        {
            if (m_resRate == rate || rate <= 0) return;
            m_resRate = rate;
            for (int i = 0; i < RES_MODES; ++i)
            {
                auto& m = m_modes[i]; m = Resonator();
                float w = 6.283185307f * 440.f * powf(2.f, (i + 24 - 69) / 12.f) / rate;
                m.cs = cosf(w); m.sn = sinf(w);
                m.damped = expf(-6.907755f / (0.06f * rate));
                m.free = expf(-6.907755f / (1.8f * rate));
            }
        }
        void Release(Voice& v, float sec, int rate) { v.releasing = true; v.relMul = expf(-6.9f / (sec * (float)rate)); }

        // 4-point (Hermite) interpolation: cleaner than a straight line between two samples,
        // so notes played higher than they were recorded do not get a gritty edge
        static inline float Hermite(const int16_t* d, int idx, int frames, int c, float f)
        {
            float xm1 = idx > 0 ? (float)d[(size_t)(idx - 1) * 2 + c] : (float)d[(size_t)idx * 2 + c];
            float x0 = (float)d[(size_t)idx * 2 + c];
            float x1 = idx + 1 < frames ? (float)d[(size_t)(idx + 1) * 2 + c] : 0.f;
            float x2 = idx + 2 < frames ? (float)d[(size_t)(idx + 2) * 2 + c] : 0.f;
            float c1 = 0.5f * (x1 - xm1), c2 = xm1 - 2.5f * x0 + 2.f * x1 - 0.5f * x2, c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
            return ((c3 * f + c2) * f + c1) * f + x0;
        }

        static void RenderVoice(Voice& v, float* out, int frames)
        {
            if (!v.active) return;
            const float k16 = 1.f / 32768.f;
            const Sample* A = v.a; const Sample* B = v.b;
            float ma = (1.f - v.mix) * v.gain * k16, mb = v.mix * v.gain * k16;
            const int FADE = 1323;                                             // 30 ms
            for (int i = 0; i < frames; ++i)
            {
                int idx = (int)v.pos;
                int idxB = (int)v.posB;
                if (idx + 1 >= A->frames && (mb <= 0.f || idxB + 1 >= B->frames)) { v.active = false; break; }
                float f = (float)(v.pos - (double)idx);
                float l = 0.f, r = 0.f;
                if (idx + 1 < A->frames)
                {
                    int left = A->frames - idx;                                // each recording fades out on its own at its end
                    float g = ma * (left < FADE ? (float)left / FADE : 1.f);
                    l += Hermite(A->data.data(), idx, A->frames, 0, f) * g;
                    r += Hermite(A->data.data(), idx, A->frames, 1, f) * g;
                }
                if (mb > 0.f && idxB + 1 < B->frames)
                {
                    int left = B->frames - idxB;
                    float g = mb * (left < FADE ? (float)left / FADE : 1.f);
                    float fB = (float)(v.posB - idxB);
                    l += Hermite(B->data.data(), idxB, B->frames, 0, fB) * g;
                    r += Hermite(B->data.data(), idxB, B->frames, 1, fB) * g;
                }
                out[i * 2]     += l * v.env;
                out[i * 2 + 1] += r * v.env;
                v.pos += v.step;
                v.posB += v.stepB;
                if (v.releasing) { v.env *= v.relMul; if (v.env < 0.0003f) { v.active = false; break; } }
            }
        }

        Voice* FreeVoice()
        {
            for (Voice& v : m_v) if (!v.active) return &v;
            Voice* use = &m_v[0]; float low = 1e9f;
            for (Voice& v : m_v) { float l = v.env * (v.releasing ? 0.1f : 1.f) * (v.isRelease ? 0.05f : 1.f); if (l < low) { low = l; use = &v; } }
            // the note that makes room fades out over 5 ms instead of stopping dead
            Voice& f = m_fading[m_nextFade]; m_nextFade = (m_nextFade + 1) % FADES;
            f = *use;
            f.releasing = true; f.held = false; f.relMul = expf(-6.9f / (0.005f * 44100.f));
            return use;
        }

        // a key (or the pedal) lets a note go
        void LetGo(Voice& v, int outRate)
        {
            if (v.isRelease) return;
            const Library& D = Data();
            int ri = m_relOn && m_pedal < 0.2f && !v.releasing ? D.m_relFor[v.key] : -1;
            float release = m_release / ((1.f - m_pedal) * (1.f - m_pedal));
            release *= (float)pow(2.0, (60 - v.key) / 48.0); // bass dampers settle more slowly
            if (ri < 0 || D.m_s[(size_t)ri].headRms <= 0.f) { Release(v, release, outRate); return; }
            // how loud is the note right now?
            const Sample& A = *v.a; const Sample& B = *v.b;
            float now = (Rms(A, v.pos, A.rate / 50) * (1.f - v.mix) + Rms(B, v.posB, B.rate / 50) * v.mix) * v.gain * v.env;
            const Sample& R = D.m_s[(size_t)ri];
            float g = now / (R.headRms * D.m_norm);
            if (g > 3.f) g = 3.f;
            Release(v, 0.07f, outRate);                         // the note fades fast ...
            if (g < 0.002f) return;
            int key = v.key; // FreeVoice may steal this voice under full polyphony
            Voice& r = *FreeVoice();                            // ... while the real release sound takes over
            r = Voice();
            r.active = true; r.isRelease = true; r.releasing = false; r.key = key;
            r.a = &R; r.b = &R; r.mix = 0.f;
            r.step = pow(2.0, (double)(key - R.key) / 12.0) * (double)R.rate / (double)outRate;
            r.stepB = r.step;
            r.gain = g * D.m_norm * m_relVol;
            r.env = 1.f;
            r.age = ++m_counter;
        }

        const Library& Data() const { static const Library empty; return m_library ? *m_library : empty; }
        std::shared_ptr<const Library> m_library;
        Voice m_v[VOICES];
        static constexpr int FADES = 16;
        Voice m_fading[FADES];
        int   m_nextFade = 0;
        float m_release = 0.35f;
        bool  m_relOn = true;
        float m_relVol = 1.f;
        float m_pedal = 0.f;
        uint32_t m_counter = 0;
    };
}
