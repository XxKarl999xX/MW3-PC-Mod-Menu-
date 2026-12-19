#pragma once
// =====================================================================
//  musicdec.h - turns a music file into plain samples (only used by music.cpp)
//
//  .mp3  -> decoded by minimp3 (minimp3.h / minimp3_ex.h, public domain,
//           https://github.com/lieff/minimp3) - no Windows media player involved
//  .wav  -> uncompressed 16-bit PCM is passed straight through
//
//  The whole file is read into memory first (a song is a few MB), then
//  Read() hands out the next samples whenever the player asks.
// =====================================================================
#include <cstdint>
#include <cstring>
#include <cmath>
#include <vector>

#define MINIMP3_NO_STDIO            // we read the file ourselves
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"
#include "minimp3_ex.h"

namespace MusicDec
{
    struct Decoder
    {
        std::vector<uint8_t> file;
        bool   isOpen = false, isMp3 = false;
        int    hz = 0, channels = 0;
        mp3dec_ex_t mp3;
        size_t wavPos = 0, wavEnd = 0;          // byte range of the samples in a .wav

        void Close()
        {
            if (isOpen && isMp3) mp3dec_ex_close(&mp3);
            isOpen = false;
            std::vector<uint8_t>().swap(file);
        }

        // takes over 'data' (the complete file). false = not something we can play
        bool Open(std::vector<uint8_t>& data)
        {
            Close();
            file.swap(data);
            hz = channels = 0;
            if (file.size() < 64) return false;

            if (memcmp(file.data(), "RIFF", 4) == 0 && memcmp(file.data() + 8, "WAVE", 4) == 0)
            {
                size_t pos = 12; int format = 0, bits = 0; bool haveFmt = false;
                while (pos + 8 <= file.size())
                {
                    uint32_t len; memcpy(&len, file.data() + pos + 4, 4);
                    size_t body = pos + 8;
                    if (memcmp(file.data() + pos, "fmt ", 4) == 0 && len >= 16 && body + 16 <= file.size())
                    {
                        uint16_t f, c, b; uint32_t r;
                        memcpy(&f, file.data() + body, 2);      memcpy(&c, file.data() + body + 2, 2);
                        memcpy(&r, file.data() + body + 4, 4);  memcpy(&b, file.data() + body + 14, 2);
                        format = f; channels = c; hz = (int)r; bits = b; haveFmt = true;
                    }
                    else if (memcmp(file.data() + pos, "data", 4) == 0 && haveFmt)
                    {
                        if ((format != 1 && format != 0xFFFE) || bits != 16) return false;      // only 16-bit PCM
                        if (channels < 1 || channels > 2 || hz < 8000 || hz > 96000) return false;
                        wavPos = body;
                        wavEnd = body + len; if (wavEnd > file.size() || wavEnd < body) wavEnd = file.size();
                        isMp3 = false; isOpen = true;
                        return true;
                    }
                    size_t next = body + len + (len & 1);
                    if (next <= pos) break;
                    pos = next;
                }
                return false;
            }

            if (mp3dec_ex_open_buf(&mp3, file.data(), file.size(), MP3D_SEEK_TO_BYTE | MP3D_DO_NOT_SCAN) != 0) return false;
            hz = mp3.info.hz; channels = mp3.info.channels;
            if (channels < 1 || channels > 2 || hz < 8000 || hz > 96000) { mp3dec_ex_close(&mp3); return false; }
            isMp3 = true; isOpen = true;
            return true;
        }

        // next 'samples' 16-bit values (left, right, left, right ... for stereo). 0 = the song is over
        size_t Read(int16_t* out, size_t samples)
        {
            if (!isOpen) return 0;
            if (isMp3) return mp3dec_ex_read(&mp3, out, samples);
            size_t bytes = samples * 2, left = wavEnd - wavPos;
            if (bytes > left) bytes = left & ~(size_t)1;
            memcpy(out, file.data() + wavPos, bytes);
            wavPos += bytes;
            return bytes / 2;
        }
    };

    // -----------------------------------------------------------------
    //  For the visualizer: how loud each pitch range is right now.
    //  in    = SPEC_N samples (-1..1), the piece of the song being heard
    //  bands = SPEC_BANDS values 0..1, from deep bass (40 Hz) to treble (16 kHz)
    //  Standard method: FFT (splits a sound into its pitches), then the
    //  pitches are grouped into bands that get wider towards the treble,
    //  the way hearing works.
    // -----------------------------------------------------------------
    constexpr int SPEC_N = 2048;
    constexpr int SPEC_BANDS = 32;

    inline void Spectrum(const float* in, int hz, float* bands)
    {
        static float re[SPEC_N], im[SPEC_N], win[SPEC_N];
        static bool winReady = false;
        if (!winReady)
        {
            for (int i = 0; i < SPEC_N; ++i) win[i] = 0.5f - 0.5f * cosf(6.2831853f * (float)i / (float)(SPEC_N - 1));
            winReady = true;
        }
        // bit-reversed copy, then the usual in-place FFT
        int bits = 0; while ((1 << bits) < SPEC_N) ++bits;
        for (int i = 0; i < SPEC_N; ++i)
        {
            int r = 0;
            for (int b = 0; b < bits; ++b) if (i & (1 << b)) r |= 1 << (bits - 1 - b);
            re[r] = in[i] * win[i]; im[r] = 0.f;
        }
        for (int len = 2; len <= SPEC_N; len <<= 1)
        {
            float ang = -6.2831853f / (float)len;
            float wr = cosf(ang), wi = sinf(ang);
            for (int i = 0; i < SPEC_N; i += len)
            {
                float cr = 1.f, ci = 0.f;
                for (int k = 0; k < len / 2; ++k)
                {
                    int a = i + k, b = i + k + len / 2;
                    float tr = re[b] * cr - im[b] * ci, ti = re[b] * ci + im[b] * cr;
                    re[b] = re[a] - tr; im[b] = im[a] - ti;
                    re[a] += tr;        im[a] += ti;
                    float n = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = n;
                }
            }
        }
        if (hz < 8000) hz = 8000;
        float lo = 40.f, hi = hz * 0.5f < 16000.f ? hz * 0.5f : 16000.f;
        float ratio = powf(hi / lo, 1.f / (float)SPEC_BANDS);
        float f = lo;
        for (int b = 0; b < SPEC_BANDS; ++b)
        {
            float f2 = f * ratio;
            int k1 = (int)(f * SPEC_N / hz + 0.5f), k2 = (int)(f2 * SPEC_N / hz + 0.5f);
            if (k1 < 1) k1 = 1;
            if (k2 <= k1) k2 = k1 + 1;
            if (k2 > SPEC_N / 2) k2 = SPEC_N / 2;
            float peak = 0.f;
            for (int k = k1; k < k2; ++k) { float m = re[k] * re[k] + im[k] * im[k]; if (m > peak) peak = m; }
            float mag = sqrtf(peak) / (SPEC_N / 4.f);                         // 1.0 = a full-volume pure tone
            float db = 20.f * log10f(mag + 1e-9f);
            float mid = sqrtf(f * f2);
            db += 3.f * log2f((mid < 60.f ? 60.f : mid) / 250.f);             // music has less treble than bass: even it out
            float v = (db + 52.f) / 42.f;
            bands[b] = v < 0.f ? 0.f : v > 1.f ? 1.f : v;
            f = f2;
        }
    }
}
