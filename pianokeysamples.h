#pragma once
#include "pianosampler.h"
#include <memory>
#include <array>

// Immutable audio is shared by live keys and recorded tracks. Voices retain
// ownership, so replacing a binding cannot invalidate a sound already playing.
namespace PianoKeySamples
{
    struct Slot
    {
        std::shared_ptr<const PianoSampler::Sample> sample;
        int pitch = 0, volume = 100, cutoff = 100, drive = 0;
        bool oneShot = false;
        int startFrame = 0, endFrame = -1; // non-destructive trim; -1 = sample end
    };
    struct Bank
    {
        std::array<Slot, 128> keys;
        Slot chromatic;
        bool enabled = false, pitched = false;
        int root = 60;
        const Slot* Get(int key) const
        {
            if (!enabled || key < 0 || key > 127) return nullptr;
            const Slot& s = pitched ? chromatic : keys[key];
            return s.sample ? &s : nullptr;
        }
    };
    class Player
    {
        struct Voice
        {
            Slot slot;
            int key = -1;
            double pos = 0, step = 1;
            float gain = 0, env = 1, low[2] = {};
            bool releasing = false;
            float releaseStep = 0;
            int end = 0, rate = 44100;
            unsigned age = 0;
        };
        std::array<Voice, 128> voices;
        unsigned age = 0;
    public:
        void AllOff() { for (auto& v : voices) v = Voice(); }
        void Off(int key)
        {
            for (auto& v : voices) if (v.key == key && !v.slot.oneShot)
            { v.releasing = true; v.releaseStep = v.env / (std::max)(1.f, v.rate * 0.004f); }
        }
        bool On(const Bank& bank, int key, int vel, int rate)
        {
            const Slot* slot = bank.Get(key);
            if (!slot) return false;
            Voice* dest = &voices[0];
            for (auto& v : voices)
            {
                if (v.key < 0) { dest = &v; break; }
                if (v.age < dest->age) dest = &v;
            }
            *dest = Voice(); dest->slot = *slot; dest->key = key; dest->age = ++age;
            dest->rate = rate;
            dest->end = slot->endFrame < 0 ? slot->sample->frames : (std::min)(slot->endFrame, slot->sample->frames);
            dest->pos = (std::max)(0, slot->startFrame);
            if (dest->pos >= dest->end) { *dest = Voice(); return false; }
            dest->step = (double)slot->sample->rate / rate * pow(2.0,
                (slot->pitch + (bank.pitched ? key - bank.root : 0)) / 12.0);
            dest->gain = (float)vel / 127.f * slot->volume / 100.f;
            return true;
        }
        void Render(float* out, int frames)
        {
            for (auto& v : voices)
            {
                if (v.key < 0) continue;
                const auto& s = *v.slot.sample;
                float alpha = v.slot.cutoff >= 100 ? 1.f :
                    1.f - expf(-6.2831853f * (40.f * powf(450.f, v.slot.cutoff / 100.f)) / 44100.f);
                float drive = 1.f + v.slot.drive * 0.15f;
                for (int i = 0; i < frames; ++i)
                {
                    if (v.pos >= v.end || v.env < 0.0001f) { v = Voice(); break; }
                    int a = (int)v.pos, b = a + 1 < v.end ? a + 1 : a;
                    float f = (float)(v.pos - a);
                    for (int c = 0; c < 2; ++c)
                    {
                        float x = (s.data[(size_t)a * 2 + c] * (1.f - f) + s.data[(size_t)b * 2 + c] * f) / 32768.f;
                        v.low[c] += alpha * (x - v.low[c]); x = v.low[c];
                        if (v.slot.drive) x = tanhf(x * drive) / tanhf(drive);
                        float attack = (float)((v.pos - v.slot.startFrame) / v.step / 88.0);
                        float tail = (float)((v.end - v.pos) / v.step / 88.0);
                        float fade = (std::min)(1.f, (std::min)(attack, tail));
                        out[i * 2 + c] += x * v.gain * v.env * fade;
                    }
                    v.pos += v.step;
                    if (v.releasing) v.env -= v.releaseStep;
                }
            }
        }
    };
}
