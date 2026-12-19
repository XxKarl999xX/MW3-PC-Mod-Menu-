#pragma once
#include "pianofx.h"
#include <string>

namespace PianoPresets
{
    inline std::vector<std::string> Names()
    {
        return {
            "Clean (no effects)", "Small Room", "Concert Hall", "Cathedral", "Warm & Soft", "Bright Pop",
            "Dreamy Chorus", "Tremolo Keys", "Vintage Vibrato", "Wah Wobble", "Space Echo", "Lo-Fi", "Distorted",
            "Phaser Dream", "Jet Flanger", "Robot Voice", "Old Cassette", "Trance Gate", "EDM Pump", "Old Radio",
            "Radio Pop (compressed)", "Underwater", "Lo-Fi Hip-Hop", "Shimmer Hall",
            "Clean Studio", "Felt Room", "Velvet Electric", "Glass Sparkle", "Rotary Organ", "Wide Ensemble",
            "Analog Dream", "Pluck Bounce", "Dub Chamber", "Cloud Echo", "Clockwork Eighths", "Dotted Tape",
            "Triplet Trails", "Short Tank", "Dark Bloom", "Crystal Hall", "Narrow Cassette", "Warm Saturation",
            "Broken Speaker", "Pixel Dust", "Arcade Echo", "Robot Choir", "Slow Bloom", "Space Flute",
            "Acid Motion", "Metallic Bell", "Deep Underwater", "Stereo Tremolo", "Tight Bass", "Bass Cabinet",
            "Long Night", "Dry Punch"
        };
    }
    inline PianoFx::Params Get(int index)
    {
        PianoFx::Params p;
        switch (index)
        {
        case 1: p.reverbSize=30; p.reverbDamp=60; p.reverbMix=25; break;
        case 2: p.reverbSize=85; p.reverbDamp=40; p.reverbMix=35; p.treble=1; break;
        case 3: p.reverbSize=100; p.reverbDamp=20; p.reverbMix=55; break;
        case 4: p.bass=3; p.treble=-5; p.cutoff=75; p.reverbSize=40; p.reverbDamp=60; p.reverbMix=25; break;
        case 5: p.bass=2; p.treble=5; p.reverbSize=45; p.reverbDamp=50; p.reverbMix=20; p.width=120; break;
        case 6: p.chorus=60; p.reverbSize=80; p.reverbDamp=30; p.reverbMix=40; p.width=140; break;
        case 7: p.lfoRate=50; p.tremolo=60; p.autopan=30; p.reverbSize=40; p.reverbMix=20; break;
        case 8: p.lfoRate=55; p.vibrato=35; p.cutoff=70; p.drive=15; p.reverbSize=35; p.reverbMix=25; break;
        case 9: p.lfoShape=1; p.lfoRate=20; p.filterLfo=80; p.cutoff=45; p.resonance=70; p.reverbMix=15; break;
        case 10: p.delayMs=420; p.delayFeedback=55; p.delayMix=40; p.chorus=30; p.reverbSize=70; p.reverbDamp=40; p.reverbMix=30; break;
        case 11: p.crush=55; p.cutoff=60; p.drive=20; p.bass=3; p.width=60; p.reverbSize=20; p.reverbMix=15; break;
        case 12: p.drive=75; p.cutoff=70; p.reverbSize=30; p.reverbMix=20; break;
        case 13: p.phaser=70; p.phaserRate=3; p.chorus=20; p.reverbSize=70; p.reverbMix=30; p.width=130; break;
        case 14: p.flanger=80; p.reverbSize=40; p.reverbMix=20; break;
        case 15: p.ringFreq=220; p.ringMix=70; p.drive=20; p.mid=4; p.midFreq=1500; p.reverbMix=10; break;
        case 16: p.wow=60; p.crush=25; p.treble=-5; p.cutoff=72; p.drive=15; p.width=70; p.reverbSize=30; p.reverbMix=15; break;
        case 17: p.gate=85; p.gateRate=2; p.delayMs=350; p.delayFeedback=40; p.delayMix=25; p.reverbSize=75; p.reverbMix=30; p.width=140; break;
        case 18: p.pump=80; p.comp=40; p.reverbSize=60; p.reverbMix=25; p.width=130; break;
        case 19: p.bass=-12; p.treble=-8; p.mid=9; p.midFreq=1800; p.drive=30; p.crush=15; p.width=0; break;
        case 20: p.comp=70; p.treble=3; p.bass=2; p.reverbSize=40; p.reverbMix=15; break;
        case 21: p.cutoff=28; p.resonance=30; p.filterLfo=25; p.lfoRate=3; p.chorus=50; p.wow=25; p.reverbSize=85; p.reverbMix=45; break;
        case 22: p.wow=40; p.crush=30; p.cutoff=62; p.bass=4; p.comp=50; p.width=80; p.reverbSize=35; p.reverbMix=20; break;
        case 23: p.chorus=40; p.delayMs=600; p.delayFeedback=60; p.delayMix=30; p.reverbSize=100; p.reverbMix=60; p.treble=3; p.width=150; break;
        case 24: p.comp=12; p.reverbSize=20; p.reverbMix=10; break;
        case 25: p.cutoff=68; p.treble=-4; p.reverbSize=35; p.reverbDamp=75; p.reverbMix=22; break;
        case 26: p.chorus=28; p.tremolo=20; p.lfoRate=35; p.cutoff=85; p.reverbMix=18; p.width=130; break;
        case 27: p.treble=3; p.chorus=18; p.delaySync=4; p.delayMix=25; p.delayFeedback=35; p.reverbSize=70; p.reverbMix=30; break;
        case 28: p.phaser=45; p.phaserRate=14; p.tremolo=35; p.autopan=55; p.lfoRate=48; p.drive=8; p.reverbMix=12; break;
        case 29: p.chorus=70; p.width=155; p.reverbSize=65; p.reverbMix=28; p.treble=-2; break;
        case 30: p.wow=18; p.chorus=42; p.phaser=25; p.phaserRate=2; p.cutoff=82; p.reverbSize=80; p.reverbMix=35; break;
        case 31: p.delaySync=2; p.delayFeedback=38; p.delayMix=30; p.width=135; p.reverbMix=12; break;
        case 32: p.delaySync=5; p.delayFeedback=72; p.delayMix=40; p.cutoff=72; p.drive=8; p.reverbSize=60; p.reverbMix=20; break;
        case 33: p.delaySync=4; p.delayFeedback=60; p.delayMix=42; p.chorus=35; p.reverbSize=90; p.reverbMix=48; break;
        case 34: p.delaySync=2; p.delayFeedback=28; p.delayMix=32; p.gate=30; p.gateRate=1; break;
        case 35: p.delaySync=4; p.delayFeedback=52; p.delayMix=35; p.wow=28; p.treble=-3; p.drive=5; break;
        case 36: p.delaySync=6; p.delayFeedback=48; p.delayMix=35; p.reverbMix=18; break;
        case 37: p.reverbSize=15; p.reverbDamp=25; p.reverbMix=35; p.mid=2; p.midFreq=1400; break;
        case 38: p.reverbSize=85; p.reverbDamp=90; p.reverbMix=48; p.cutoff=70; p.width=135; break;
        case 39: p.reverbSize=100; p.reverbDamp=15; p.reverbMix=55; p.treble=3; p.chorus=15; p.width=160; break;
        case 40: p.wow=35; p.width=35; p.cutoff=76; p.treble=-4; p.drive=6; break;
        case 41: p.drive=20; p.bass=2; p.treble=-2; p.comp=18; p.cutoff=90; break;
        case 42: p.drive=65; p.bass=-8; p.treble=-6; p.mid=7; p.midFreq=1400; p.width=30; p.crush=18; break;
        case 43: p.crush=65; p.cutoff=75; p.delaySync=3; p.delayFeedback=25; p.delayMix=20; break;
        case 44: p.crush=25; p.delaySync=2; p.delayFeedback=45; p.delayMix=35; p.treble=2; break;
        case 45: p.ringFreq=90; p.ringMix=40; p.chorus=55; p.reverbSize=85; p.reverbMix=38; break;
        case 46: p.cutoff=52; p.filterLfo=25; p.lfoRate=2; p.chorus=25; p.reverbSize=95; p.reverbMix=55; p.delaySync=1; p.delayMix=20; break;
        case 47: p.chorus=22; p.vibrato=12; p.lfoRate=45; p.delaySync=4; p.delayMix=22; p.reverbMix=38; p.reverbSize=80; break;
        case 48: p.cutoff=40; p.resonance=75; p.filterLfo=70; p.lfoShape=1; p.lfoRate=18; p.drive=25; p.delaySync=3; p.delayMix=18; break;
        case 49: p.ringFreq=640; p.ringMix=48; p.flanger=25; p.delaySync=4; p.delayMix=25; p.reverbMix=25; break;
        case 50: p.cutoff=20; p.resonance=20; p.chorus=25; p.reverbSize=80; p.reverbDamp=90; p.reverbMix=35; break;
        case 51: p.tremolo=70; p.autopan=65; p.lfoRate=40; p.reverbMix=18; p.width=150; break;
        case 52: p.bass=2; p.comp=35; p.cutoff=70; p.width=0; p.drive=8; break;
        case 53: p.cutoff=66; p.bass=4; p.mid=3; p.midFreq=700; p.drive=28; p.width=15; break;
        case 54: p.reverbSize=100; p.reverbDamp=65; p.reverbMix=65; p.delaySync=5; p.delayFeedback=78; p.delayMix=38; p.chorus=20; break;
        case 55: p.comp=40; p.drive=12; p.mid=2; p.midFreq=1700; p.width=90; break;
        default: break;
        }
        return p;
    }
}
