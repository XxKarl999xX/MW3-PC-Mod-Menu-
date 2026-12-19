#include "../pianokeysamples.h"
#include <cassert>
#include <iostream>

static std::shared_ptr<PianoSampler::Sample> Tone()
{
    auto s = std::make_shared<PianoSampler::Sample>();
    s->rate = 44100; s->frames = 4410; s->data.resize(s->frames * 2);
    for (int i = 0; i < s->frames; ++i)
        s->data[i * 2] = s->data[i * 2 + 1] = (int16_t)(12000 * sin(i * 6.283185307 * 440 / 44100));
    return s;
}
static float Energy(const std::vector<float>& audio)
{
    float sum = 0;
    for (float x : audio) { assert(std::isfinite(x)); sum += x * x; }
    return sum;
}
static int Crossings(const std::vector<float>& audio)
{
    int n = 0;
    for (size_t i = 2; i < audio.size(); i += 2) if (audio[i - 2] < 0 && audio[i] >= 0) ++n;
    return n;
}
int main()
{
    using namespace PianoKeySamples;
    Bank bank; bank.keys[60].sample = Tone();
    assert(!bank.keys[60].oneShot); // gated is now the default
    bank.keys[60].oneShot = true;
    Player p;
    assert(!p.On(bank, 60, 100, 44100)); // section off
    bank.enabled = true;
    assert(!p.On(bank, 61, 100, 44100)); // unbound keys keep piano routing
    assert(p.On(bank, 60, 127, 44100));
    std::vector<float> base(2205 * 2); p.Render(base.data(), 2205);
    assert(Energy(base) > 1 && Crossings(base) >= 20 && Crossings(base) <= 23);
    p.Off(60); // one shot survives key release
    std::vector<float> tail(2205 * 2); p.Render(tail.data(), 2205); assert(Energy(tail) > 1);
    std::vector<float> silence(512 * 2); p.Render(silence.data(), 512); assert(Energy(silence) == 0);

    bank.pitched = true; bank.root = 60; bank.chromatic = bank.keys[60];
    assert(p.On(bank, 72, 127, 44100));
    std::vector<float> octave(1102 * 2); p.Render(octave.data(), 1102);
    assert(Crossings(octave) >= 20 && Crossings(octave) <= 23); // twice the frequency
    p.AllOff(); bank.chromatic.pitch = -12;
    assert(p.On(bank, 72, 127, 44100));
    std::vector<float> tuned(2205 * 2); p.Render(tuned.data(), 2205);
    assert(Crossings(tuned) == Crossings(base));
    p.AllOff(); bank.chromatic.oneShot = false;
    assert(p.On(bank, 60, 127, 44100)); p.Off(60);
    std::vector<float> release(4096 * 2); p.Render(release.data(), 4096);
    float last = 0; for (size_t i = release.size() - 512; i < release.size(); ++i) last += release[i] * release[i];
    assert(last < 0.000001f);

    // Each of 64 recorded tracks retains its immutable audio and own settings.
    std::array<Bank, 64> tracks;
    for (auto& track : tracks) track = bank;
    auto original = bank.chromatic.sample;
    bank.chromatic.sample = Tone(); bank.chromatic.pitch = 24;
    for (auto& track : tracks)
    {
        assert(track.chromatic.sample == original && track.chromatic.pitch == -12);
        p.AllOff(); assert(p.On(track, 60, 127, 44100));
        std::vector<float> out(256 * 2); p.Render(out.data(), 256); assert(Energy(out) > 0);
    }
    // Existing voices retain ownership after a sample is replaced or removed.
    p.AllOff(); bank.chromatic.oneShot = true;
    assert(p.On(bank, 60, 127, 44100)); bank.chromatic.sample.reset();
    std::vector<float> retained(256 * 2); p.Render(retained.data(), 256); assert(Energy(retained) > 0);
    p.AllOff(); bank.chromatic.sample = Tone(); bank.chromatic.cutoff = 10; bank.chromatic.drive = 80;
    for (int i = 0; i < 160; ++i) assert(p.On(bank, i % 128, 127, 44100)); // voice stealing
    std::vector<float> poly(512 * 2); p.Render(poly.data(), 512); assert(Energy(poly) > 0);
    p.AllOff(); std::fill(poly.begin(), poly.end(), 0.f); p.Render(poly.data(), 512); assert(Energy(poly) == 0);
    std::cout << "Sample keys: routing, pitch, release, 64 snapshots, ownership, effects and polyphony passed\n";
}
