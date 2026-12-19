#pragma once
#include <vector>
#include <cstdint>
#include <cmath>
#include <algorithm>

namespace PianoCapture
{
    struct Levels { float rms = 0, peak = 0, dc[2] = {}; size_t clipped = 0; };
    inline Levels Measure(const std::vector<int16_t>& audio)
    {
        Levels l; size_t frames = audio.size() / 2;
        if (!frames) return l;
        double sum[2] = {}, energy = 0;
        for (size_t i = 0; i < frames; ++i)
            for (int c = 0; c < 2; ++c) sum[c] += audio[i * 2 + c] / 32768.0;
        for (int c = 0; c < 2; ++c) l.dc[c] = (float)(sum[c] / frames);
        for (size_t i = 0; i < frames; ++i)
            for (int c = 0; c < 2; ++c)
            {
                float raw = audio[i * 2 + c] / 32768.f;
                float x = raw - l.dc[c]; energy += x * x;
                l.peak = (std::max)(l.peak, fabsf(raw));
                if (fabsf(raw) >= 0.998f) ++l.clipped;
            }
        l.rms = (float)sqrt(energy / (frames * 2));
        return l;
    }
    // A sustained 1 ms RMS rise, measured after DC removal, ignores isolated
    // input clicks. Keep 4 ms before it so quiet hammer transients survive.
    inline size_t Onset(const std::vector<int16_t>& audio, const Levels& noise, int rate)
    {
        size_t frames = audio.size() / 2, window = (std::max)(8, rate / 1000);
        double sum = 0;
        float threshold = (std::max)(0.00012f, noise.rms * 3.5f);
        auto energy = [&](size_t i)
        {
            double a = audio[i * 2] / 32768.0 - noise.dc[0];
            double b = audio[i * 2 + 1] / 32768.0 - noise.dc[1];
            return (a * a + b * b) * 0.5;
        };
        int consecutive = 0;
        for (size_t i = 0; i < frames; ++i)
        {
            sum += energy(i); if (i >= window) sum -= energy(i - window);
            if (i + 1 < window) continue;
            if (sum / window > threshold * threshold) ++consecutive; else consecutive = 0;
            if (consecutive >= (int)window * 2)
            {
                size_t back = window * 3 + (size_t)rate / 250;
                return i > back ? i - back : 0;
            }
        }
        return frames;
    }
}
