#include "../pianosampler.h"
#include "../pianocapture.h"
#include "../pianocleaner.h"
#include <cassert>
#include <iostream>
#include <fstream>
#include <filesystem>

static PianoSampler::Sample Tone(int velocity, int rate = 44100, bool quadrature = false)
{
    PianoSampler::Sample s; s.key = 60; s.vel = velocity; s.rate = rate;
    s.frames = rate * 3; s.data.resize(s.frames * 2);
    for (int i = 0; i < s.frames; ++i)
        s.data[i * 2] = s.data[i * 2 + 1] = (int16_t)(12000 * sin(6.283185307 * 440 * i / rate + (quadrature ? 1.570796327 : 0)));
    return s;
}
static double RenderEnergy(PianoSampler::Sampler& s, int frames)
{
    double energy = 0;
    while (frames > 0)
    {
        int n = (std::min)(frames, 256); float audio[512] = {};
        s.Render(audio, n);
        for (int i = 0; i < n * 2; ++i) { assert(std::isfinite(audio[i])); energy += audio[i] * audio[i]; }
        frames -= n;
    }
    return energy;
}
static double PedalTail(float pedal)
{
    PianoSampler::Sampler s; std::vector<PianoSampler::Sample> tones{Tone(100)};
    assert(s.Load(tones) == 1); s.SetReleaseSounds(false, 0); s.Pedal(pedal, 44100);
    s.NoteOn(60, 100, 44100); RenderEnergy(s, 4410); s.NoteOff(60, 44100);
    RenderEnergy(s, 22050); return RenderEnergy(s, 4410);
}
static void WriteWav(const std::filesystem::path& file, const std::vector<int16_t>& pcm)
{
    std::ofstream f(file, std::ios::binary);
    uint32_t size = (uint32_t)pcm.size() * 2, riff = size + 36, fmt = 16, rate = 44100, byteRate = 176400;
    uint16_t format = 1, channels = 2, align = 4, bits = 16;
    auto w = [&f](const auto& v) { f.write((const char*)&v, sizeof(v)); };
    f.write("RIFF", 4); w(riff); f.write("WAVEfmt ", 8); w(fmt); w(format); w(channels); w(rate); w(byteRate); w(align); w(bits);
    f.write("data", 4); w(size); f.write((const char*)pcm.data(), size); assert(f.good());
}
int main(int argc, char** argv)
{
    using PianoSampler::Sampler;
    double dry = PedalTail(0), half = PedalTail(0.5f), full = PedalTail(1);
    assert(half > dry * 10 && full > half * 2);

    // Correlated layers retain level; independent phases do not create a
    // 3 dB dip between velocity anchors. Mixed source rates keep their pitch.
    Sampler s; std::vector<PianoSampler::Sample> tones{ Tone(40), Tone(120) };
    assert(s.Load(tones) == 1); s.NoteOn(60, 80, 44100);
    double correlated = RenderEnergy(s, 4410);
    s.AllOff(); tones = { Tone(40), Tone(120, 48000, true) };
    assert(s.Load(tones) == 1); s.NoteOn(60, 80, 44100);
    double independent = RenderEnergy(s, 4410);
    assert(independent / correlated > 0.9 && independent / correlated < 1.1);

    // A recorded track owns its library after both a reload and the source's
    // destruction. Loading invalid data cannot erase a working piano.
    Sampler track;
    {
        Sampler source; tones = { Tone(100) }; source.Load(tones); track.ShareSamples(&source);
        tones = { Tone(100, 32000) }; source.Load(tones);
    }
    assert(track.Ready() && track.Count() == 1);
    track.NoteOn(60, 100, 44100); assert(RenderEnergy(track, 1024) > 1);
    std::vector<PianoSampler::Sample> empty; assert(track.Load(empty) == 0 && track.Ready());

    s.AllOff(); s.Pedal(1, 44100);
    for (int i = 0; i < 3; ++i) { s.NoteOn(60, 90, 44100); s.NoteOff(60, 44100); }
    assert(s.ActiveVoices() >= 3);
    s.Pedal(0, 44100); RenderEnergy(s, 44100); assert(s.ActiveVoices() == 0);
    s.AllOff(); s.NoteOn(60, 100, 44100); s.NoteOff(60, 44100);
    RenderEnergy(s, 13230); s.Pedal(1, 44100); // an almost inaudible release must not become an immortal voice
    RenderEnergy(s, 44100); assert(s.ActiveVoices() == 0);
    s.SetResonance(100); s.Pedal(1, 44100); s.NoteOn(60, 100, 44100);
    RenderEnergy(s, 44100); s.NoteOff(60, 44100); s.Pedal(0, 44100); RenderEnergy(s, 44100);
    s.AllOff(); assert(RenderEnergy(s, 256) == 0);

    // Low noise + DC offset + a soft hammer attack: preserve pre-roll without
    // treating the DC or an isolated click as an onset.
    std::vector<int16_t> noise(4410 * 2, 300);
    auto levels = PianoCapture::Measure(noise); assert(levels.rms < 0.000001f);
    std::vector<int16_t> audio(8820 * 2, 300); audio[500 * 2] = 7000;
    for (int i = 3000; i < 8820; ++i)
        audio[i * 2] = audio[i * 2 + 1] = (int16_t)(300 + 160 * sin(6.283185307 * 440 * (i - 3000) / 44100));
    size_t onset = PianoCapture::Onset(audio, levels, 44100);
    assert(onset >= 2700 && onset <= 3050);
    audio.assign(8820 * 2, 300); audio[500 * 2] = 7000;
    assert(PianoCapture::Onset(audio, levels, 44100) == audio.size() / 2);
    audio.assign(200, 32767); assert(PianoCapture::Measure(audio).clipped == 200);
    std::cout << "Piano fidelity: half pedal, velocity blending, mixed rates, immutable libraries, retrigger, resonance and capture passed\n";

    if (argc < 3) return 0;
    std::vector<PianoSampler::Sample> recordings;
    for (const auto& entry : std::filesystem::directory_iterator(argv[1]))
    {
        if (entry.path().extension() != ".wav") continue;
        int key = 0, vel = 0; std::string name = entry.path().filename().string(); bool release = false;
        if (!PianoSampler::ParseName(name.c_str(), key, vel))
        { if (!PianoSampler::ParseReleaseName(name.c_str(), key, vel)) continue; release = true; }
        std::ifstream in(entry.path(), std::ios::binary | std::ios::ate);
        size_t size = (size_t)in.tellg(); in.seekg(0);
        std::vector<uint8_t> bytes(size); in.read((char*)bytes.data(), size);
        PianoSampler::Sample sample; assert(PianoSampler::ParseWav(bytes.data(), bytes.size(), sample));
        sample.key = key; sample.vel = vel; sample.release = release; recordings.push_back(std::move(sample));
    }
    if (argc > 3)
    {
        int strength = atoi(argv[3]);
        auto profile = PianoCleaner::Estimate(recordings, 0.0001647f);
        for (auto& sample : recordings) PianoCleaner::Clean(sample, profile, strength);
    }
    Sampler real; int keys = real.Load(recordings);
    assert(keys == 88 && real.ReleaseCount() > 0);
    real.SetResonance(20); real.Pedal(1, 44100);
    std::vector<int16_t> pcm(44100 * 12 * 2);
    double peak = 0;
    for (int offset = 0; offset < 44100 * 12; offset += 441)
    {
        if (offset == 0) { real.NoteOn(48, 65, 44100); real.NoteOn(60, 55, 44100); real.NoteOn(64, 70, 44100); real.NoteOn(67, 80, 44100); }
        if (offset == 44100 * 2) { real.NoteOff(48, 44100); real.NoteOff(60, 44100); real.NoteOff(64, 44100); real.NoteOff(67, 44100); }
        if (offset == 44100 * 3) real.Pedal(0.45f, 44100);
        if (offset == 44100 * 4) real.Pedal(0, 44100);
        if (offset >= 44100 * 5 && offset < 44100 * 9 && offset % 22050 == 0)
        { int n = (offset - 44100 * 5) / 22050; real.NoteOn(60 + n, 25 + n * 13, 44100); }
        if (offset >= 44100 * 5 + 13230 && offset < 44100 * 9 && (offset - 13230) % 22050 == 0)
        { int n = (offset - 44100 * 5 - 13230) / 22050; real.NoteOff(60 + n, 44100); }
        float out[882] = {}; real.Render(out, 441);
        for (int i = 0; i < 882; ++i)
        {
            assert(std::isfinite(out[i])); peak = (std::max)(peak, (double)fabsf(out[i]));
            pcm[(size_t)offset * 2 + i] = (int16_t)((std::max)(-0.98f, (std::min)(0.98f, out[i] * 0.65f)) * 32767);
        }
    }
    assert(peak > 0.01 && peak < 8);
    WriteWav(argv[2], pcm);
    real.AllOff(); real.Pedal(1, 44100);
    for (int k = 21; k <= 108; ++k) real.NoteOn(k, 100, 44100);
    RenderEnergy(real, 4410);
    for (int k = 21; k <= 108; ++k) real.NoteOff(k, 44100);
    real.Pedal(0, 44100); RenderEnergy(real, 44100);
    std::cout << "Existing Roland set: " << keys << " keys, " << real.Count() << " recordings, " << real.Bytes() / 1048576 << " MB, preview rendered; peak " << peak << "\n";
}
