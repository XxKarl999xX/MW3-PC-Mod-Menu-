#pragma once
// =====================================================================
//  pianostudio.h - the Studio window (F9), only used inside the piano code
//
//  Teenage Engineering style:
//    Pocket Operator   16-step sequencer, 16 patterns, chaining, live
//                      recording, step ratchets / chance (OP-Z), and the
//                      punch-in effects held while playing
//    OP-1              the Tombola sequencer (balls bounce in a turning
//                      shape and play notes on every hit), colour knobs,
//                      FM / String / Pulse sounds, a little black screen
//
//  piano.cpp   owns the patterns and makes the sound
//  pianostudio.cpp   draws the window and handles the mouse / keys
// =====================================================================
#include "pch.h"

namespace Piano
{
    namespace Studio
    {
        constexpr int PATTERNS = 16, STEPS = 16, DRUMS = 7, NOTE_TRACK = 7;

        // step byte of a drum track
        enum : uint8_t { S_ON = 1, S_ACCENT = 2, S_RATCHET = 12 /* 2 bits: 1-4 hits */, S_CHANCE = 16, S_SOFT = 32 };

        // ---- piano.cpp ----
        uint8_t* DrumSteps(int pattern, int drum);     // 16 bytes (pattern 0..15)
        uint8_t* NoteKeys(int pattern);                // 16 keys (0 = none)
        uint8_t* NoteVels(int pattern);
        void ClearPattern(int pattern);
        void CopyPattern(int from, int to);
        void SavePatterns();
        void PreviewDrum(int drum, int vel);           // a click on a drum: hear it
        void PlayNote(int key, int vel, bool on);      // Tombola notes (go through layer / looper like keys)
        void SetPunch(int fx);                         // -1 = none (the mouse / PC keys; the piano keys also set it)
        void GetScope(float* out, int n);              // the last n output samples, mono (n <= 512)
        bool TakeBall(int& key, int& vel);             // a piano key for the Tombola
        void SeqPlay(bool on);

        // K.O. sampler (PO-33 style)
        void KoCapture(bool on);                       // keep listening to the chosen source (rolling buffer)
        void KoGrab();                                 // the last koLength seconds become the sample
        void KoLoadNext();                             // next WAV from ko-samples\ .
        void KoPlay(int key, bool on);                 // hear the sample (Studio keys), whatever sound is chosen
        std::string KoStatus();
        void KoRingPeaks(float* out, int n);           // what is being heard right now (last koLength seconds), 0..1
        void KoSamplePeaks(float* out, int n);         // the current sample, 0..1
        bool KoHasSample();

        // ---- pianostudio.cpp ----
        void Tick(bool inMatch);                       // every frame: F9, drawing, mouse, Tombola
    }
}
