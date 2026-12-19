#include "../pianocleaner.h"
#include "../pianosynth.h"
#include "../pianopresets.h"
#include <iostream>
#include <fstream>
#include <filesystem>
#include <cassert>

static PianoSampler::Sample Read(const std::filesystem::path& p)
{
    std::ifstream f(p, std::ios::binary | std::ios::ate); assert(f.good());
    size_t size = (size_t)f.tellg(); f.seekg(0);
    std::vector<uint8_t> bytes(size); f.read((char*)bytes.data(), size);
    PianoSampler::Sample s; assert(PianoSampler::ParseWav(bytes.data(), bytes.size(), s)); return s;
}
static void Write(const std::filesystem::path& path, const PianoSampler::Sample& s)
{
    std::ofstream f(path, std::ios::binary); assert(f.good());
    uint32_t bytes = (uint32_t)s.data.size() * 2, riff = bytes + 36, len = 16, rate = s.rate, byteRate = rate * 4;
    uint16_t format = 1, channels = 2, align = 4, bits = 16;
    auto w = [&f](const auto& v) { f.write((const char*)&v, sizeof(v)); };
    f.write("RIFF", 4); w(riff); f.write("WAVEfmt ", 8); w(len); w(format); w(channels); w(rate); w(byteRate); w(align); w(bits);
    f.write("data", 4); w(bytes); f.write((const char*)s.data.data(), bytes);
}
static double Rms(const PianoSampler::Sample& s, int start, int count)
{
    double e = 0; count = (std::min)(count, s.frames - start);
    for (int i = start * 2; i < (start + count) * 2; ++i) e += (double)s.data[i] * s.data[i];
    return sqrt(e / (count * 2)) / 32768;
}
int main(int argc, char** argv)
{
    PianoSampler::Sample silence, signal;
    silence.frames = 44100; silence.data.resize(88200);
    signal.frames = 44100 * 4; signal.data.resize(signal.frames * 2);
    uint32_t seed = 31337;
    auto noise = [&]() { seed = seed * 1664525u + 1013904223u; return (int32_t)seed / 2147483648.f * 0.00029f; };
    for (auto& x : silence.data) x = (int16_t)(noise() * 32768);
    for (int i = 0; i < signal.frames; ++i)
        for (int c = 0; c < 2; ++c)
        {
            float tone = i < 44100 * 2 ? 0.08f * sinf(6.283185307f * 440 * i / 44100) : 0;
            signal.data[(size_t)i * 2 + c] = (int16_t)((tone + noise()) * 32768);
        }
    auto profile = PianoCleaner::Estimate({}, 0, &silence);
    auto clean = signal; PianoCleaner::Clean(clean, profile, 65);
    double reduction = 20 * log10(Rms(clean, 44100 * 3, 22050) / Rms(signal, 44100 * 3, 22050));
    double toneChange = 20 * log10(Rms(clean, 4410, 22050) / Rms(signal, 4410, 22050));
    std::cout << "Synthetic noise change " << reduction << " dB; tone change " << toneChange << " dB\n";
    assert(reduction < -7 && fabs(toneChange) < 0.25);
    auto bypass = signal; PianoCleaner::Clean(bypass, profile, 0); assert(bypass.data == signal.data);

    // Every new instrument must produce finite audio and release completely.
    PianoSynth::Synth synth; synth.Init(44100);
    for (int instrument = 0; instrument < PianoSynth::NUM_INSTRUMENTS; ++instrument)
    {
        synth.AllOff(); synth.NoteOn(instrument, 60, 100);
        double energy = 0;
        for (int block = 0; block < 200; ++block)
        {
            float out[512] = {}; synth.Render(out, 256);
            for (float x : out) { assert(std::isfinite(x) && fabsf(x) < 4); energy += x * x; }
        }
        assert(energy > 0.001); synth.NoteOff(60);
        for (int block = 0; block < 1700; ++block) { float out[512] = {}; synth.Render(out, 256); }
        assert(synth.ActiveVoices() == 0);
    }
    auto names = PianoPresets::Names(); assert(names.size() == 56);
    for (int preset = 0; preset < (int)names.size(); ++preset)
    {
        PianoFx::Chain fx; fx.Init(44100);
        auto p = PianoPresets::Get(preset);
        for (int block = 0; block < 180; ++block)
        {
            float out[512] = {};
            if (block < 30)
                for (int i = 0; i < 256; ++i) out[i * 2] = out[i * 2 + 1] = 0.12f * sinf((block * 256 + i) * 6.283185307f * 220 / 44100);
            fx.Process(out, 256, p, block * 256.0 / 22050, 1.0 / 22050);
            for (float x : out) assert(std::isfinite(x) && fabsf(x) < 16);
        }
    }
    PianoFx::Chain dryFx; dryFx.Init(44100); auto dry = PianoPresets::Get(48); dry.amount = 0;
    float original[512]; for (float& x : original) x = 0.125f;
    dryFx.Process(original, 256, dry);
    for (float x : original) assert(fabsf(x - 0.125f) < 1e-6f);
    PianoFx::Chain tempo; tempo.Init(44100); PianoFx::Params echo; echo.delaySync = 1; echo.delayMix = 100; echo.delayFeedback = 0;
    std::vector<float> pulse(44101 * 2); pulse[0] = pulse[1] = 0.5f;
    tempo.Process(pulse.data(), 44101, echo, 0, 1.0 / 44100);
    assert(fabsf(pulse[44100 * 2]) > 0.1f && fabsf(pulse[22050 * 2]) < 1e-6f);
    std::cout << "32 instruments, 56 effects, dry macro, tempo echo and cleanup bypass passed\n";

    if (argc < 3) return 0;
    std::filesystem::path folder(argv[1]), output(argv[2]); std::filesystem::create_directories(output);
    std::vector<PianoSampler::Sample> tails;
    for (const auto& entry : std::filesystem::directory_iterator(folder))
        if (entry.path().extension() == ".wav" && entry.path().filename().string()[0] == 'r')
        { auto s = Read(entry.path()); s.release = true; tails.push_back(std::move(s)); }
    auto realProfile = PianoCleaner::Estimate(tails, 0.0001647f);
    assert(realProfile.windows > 10);
    std::cout << "Recorded noise profile RMS " << realProfile.rms << " from " << realProfile.windows << " windows\n";
    for (const char* name : { "n060_v020.wav", "n060_v127.wav", "n096_v020.wav", "n021_v020.wav" })
    {
        auto raw = Read(folder / name), processed = raw; PianoCleaner::Clean(processed, realProfile, 65);
        int start = raw.frames - raw.rate / 4, count = raw.rate / 5;
        double tailChange = 20 * log10(Rms(processed, start, count) / Rms(raw, start, count));
        double attackChange = 20 * log10(Rms(processed, 0, raw.rate / 10) / Rms(raw, 0, raw.rate / 10));
        std::cout << name << ": tail " << tailChange << " dB; attack " << attackChange << " dB\n";
        assert(attackChange > -1.2 && attackChange < 0.1);
        Write(output / (std::string("raw-") + name), raw); Write(output / (std::string("clean-") + name), processed);
    }
}
