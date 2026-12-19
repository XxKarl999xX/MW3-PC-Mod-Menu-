#pragma once
#include "pianosampler.h"
#include <complex>
#include <array>

// Offline, stereo-linked spectral noise reduction. Runs on the sample loader,
// never the audio callback, and leaves the original WAV files untouched.
namespace PianoCleaner
{
    constexpr int N = 1024, HOP = 512, BINS = N / 2 + 1;
    using Complex = std::complex<float>;
    inline void Fft(std::array<Complex, N>& a, bool inverse)
    {
        for (int i = 1, j = 0; i < N; ++i)
        {
            int bit = N >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap(a[i], a[j]);
        }
        for (int len = 2; len <= N; len <<= 1)
        {
            float angle = (inverse ? 1.f : -1.f) * 6.283185307f / len;
            Complex step(cosf(angle), sinf(angle));
            for (int i = 0; i < N; i += len)
            {
                Complex w(1, 0);
                for (int j = 0; j < len / 2; ++j)
                {
                    Complex u = a[i + j], v = a[i + j + len / 2] * w;
                    a[i + j] = u + v; a[i + j + len / 2] = u - v; w *= step;
                }
            }
        }
        if (inverse) for (auto& x : a) x /= (float)N;
    }
    inline const std::array<float, N>& Window()
    {
        static const auto w = [] {
            std::array<float, N> result{};
            for (int i = 0; i < N; ++i) result[i] = 0.5f - 0.5f * cosf(6.283185307f * i / N);
            return result;
        }();
        return w;
    }
    struct Profile
    {
        std::array<float, BINS> power{};
        int windows = 0;
        int rate = 0;
        float rms = 0;
        void Add(const PianoSampler::Sample& sample, int start)
        {
            if (start < 0 || start + N > sample.frames) return;
            if (!windows) rate = sample.rate;
            if (rate != sample.rate) return;
            const auto& win = Window();
            std::array<Complex, N> bins;
            for (int c = 0; c < 2; ++c)
            {
                float dc = 0;
                for (int i = 0; i < N; ++i) dc += sample.data[(size_t)(start + i) * 2 + c] / (32768.f * N);
                for (int i = 0; i < N; ++i) bins[i] = (sample.data[(size_t)(start + i) * 2 + c] / 32768.f - dc) * win[i];
                Fft(bins, false);
                for (int k = 0; k < BINS; ++k) power[k] += std::norm(bins[k]);
                ++windows;
            }
        }
        void Finish()
        {
            if (!windows) return;
            for (auto& p : power) p = (std::max)(1e-14f, p / windows);
            double energy = power[0] + power[BINS - 1];
            for (int k = 1; k < BINS - 1; ++k) energy += power[k] * 2;
            rms = (float)sqrt(energy / (N * N * 0.375));
        }
    };
    inline Profile Estimate(const std::vector<PianoSampler::Sample>& samples, float knownRms = 0,
                            const PianoSampler::Sample* silence = nullptr)
    {
        Profile p;
        if (silence && silence->frames >= N)
        {
            for (int i = 0; i + N <= silence->frames; i += HOP) p.Add(*silence, i);
        }
        else
        {
            struct Candidate { const PianoSampler::Sample* s; int start; float rms; };
            std::vector<Candidate> candidates;
            // The last 40 ms are faded by the recorder. Use un-faded release
            // tails, selecting only windows close to the measured input noise.
            for (const auto& s : samples)
            {
                if (!s.release) continue;
                int end = s.frames - s.rate / 25;
                for (int start = (std::max)(0, end - s.rate / 3); start + N < end; start += N)
                    candidates.push_back({ &s, start, PianoSampler::Rms(s, start, N) });
            }
            if (candidates.empty())
                for (const auto& s : samples)
                {
                    int start = s.frames - s.rate / 25 - N;
                    if (start >= 0) candidates.push_back({ &s, start, PianoSampler::Rms(s, start, N) });
                }
            std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.rms < b.rms; });
            float ceiling = knownRms > 0 ? knownRms * 1.6f :
                (candidates.empty() ? 0.f : candidates[candidates.size() / 10].rms * 1.5f);
            for (const auto& c : candidates)
            {
                if (c.rms > ceiling || p.windows >= 400) break;
                p.Add(*c.s, c.start);
            }
        }
        p.Finish(); return p;
    }
    inline void Clean(PianoSampler::Sample& s, const Profile& profile, int strength)
    {
        if (strength <= 0 || !profile.windows || s.frames < N || s.rate != profile.rate) return;
        float amount = (std::min)(100, strength) / 100.f;
        float floorGain = powf(10.f, -30.f * amount / 20.f);
        const auto& window = Window();
        std::vector<float> output(s.data.size(), 0.f), weight(s.frames, 0.f);
        std::array<float, BINS> previous{}, smooth{};
        previous.fill(1.f);
        std::array<Complex, N> left, right;
        std::array<float, BINS> mask{};
        for (int start = -HOP; start < s.frames; start += HOP)
        {
            for (int i = 0; i < N; ++i)
            {
                int frame = start + i;
                float l = 0, r = 0;
                if (frame >= 0 && frame < s.frames)
                { l = s.data[(size_t)frame * 2] / 32768.f; r = s.data[(size_t)frame * 2 + 1] / 32768.f; }
                left[i] = l * window[i]; right[i] = r * window[i];
            }
            Fft(left, false); Fft(right, false);
            for (int k = 0; k < BINS; ++k)
            {
                float power = (std::norm(left[k]) + std::norm(right[k])) * 0.5f;
                float noise = profile.power[k] * (0.8f + amount);
                float raw = (std::max)(floorGain, 1.f - noise / (power + 1e-20f));
                // Fast recovery for hammer attacks, slower closing for natural
                // decays. One linked mask keeps the stereo image stable.
                float speed = raw > previous[k] ? 0.85f : 0.35f;
                mask[k] = previous[k] + (raw - previous[k]) * speed;
                previous[k] = mask[k];
            }
            for (int k = 0; k < BINS; ++k)
            {
                // Smooth neighbouring bins to prevent isolated "musical noise".
                smooth[k] = (mask[(std::max)(0, k - 1)] + mask[k] * 2 + mask[(std::min)(BINS - 1, k + 1)]) * 0.25f;
                left[k] *= smooth[k]; right[k] *= smooth[k];
                if (k > 0 && k < N / 2) { left[N - k] *= smooth[k]; right[N - k] *= smooth[k]; }
            }
            Fft(left, true); Fft(right, true);
            for (int i = 0; i < N; ++i)
            {
                int frame = start + i;
                if (frame < 0 || frame >= s.frames) continue;
                output[(size_t)frame * 2] += left[i].real() * window[i];
                output[(size_t)frame * 2 + 1] += right[i].real() * window[i];
                weight[frame] += window[i] * window[i];
            }
        }
        for (int frame = 0; frame < s.frames; ++frame)
            for (int c = 0; c < 2; ++c)
            {
                float x = output[(size_t)frame * 2 + c] / (std::max)(1e-8f, weight[frame]);
                s.data[(size_t)frame * 2 + c] = (int16_t)(std::max)(-32768.f, (std::min)(32767.f, roundf(x * 32768.f)));
            }
        // Once the piano has decayed into the measured noise floor, gently
        // expand the remaining hiss downward. Never hard-gate a piano decay.
        float gain = 1.f;
        int block = (std::max)(64, s.rate / 50);
        for (int start = 0; start < s.frames; start += block)
        {
            float level = PianoSampler::Rms(s, start, block);
            float opening = (std::max)(0.f, (std::min)(1.f, (level / (profile.rms + 1e-12f) - 0.2f) / 0.9f));
            float target = 1.f - amount + amount * opening * opening;
            int count = (std::min)(block, s.frames - start);
            float destination = gain + (target - gain) * (target > gain ? 0.9f : 0.25f);
            for (int i = 0; i < count; ++i)
            {
                float g = gain + (destination - gain) * (i + 1.f) / count;
                s.data[(size_t)(start + i) * 2] = (int16_t)roundf(s.data[(size_t)(start + i) * 2] * g);
                s.data[(size_t)(start + i) * 2 + 1] = (int16_t)roundf(s.data[(size_t)(start + i) * 2 + 1] * g);
            }
            gain = destination;
        }
    }
}
