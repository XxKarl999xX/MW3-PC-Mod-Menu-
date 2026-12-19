#pragma once
#include "pianofx.h"
#include <array>
#include <memory>
#include <string>

namespace PianoRack {
    constexpr int SLOTS=4;
    enum { EMPTY, EQ, COMPRESSOR, FILTER, DRIVE, CHORUS, DELAY, REVERB, CRUSHER, TREMOLO, PHASER, COUNT };
    struct Device { int type=0,bypass=0,mix=100,a=50,b=50,c=50; };
    struct Params { std::array<Device,SLOTS> slots{}; };
    inline std::vector<std::string> Names() { return {"Empty","Three-band EQ","Compressor","Resonant filter","Saturation","Chorus","Stereo delay","Reverb","Bit crusher","Tremolo / pan","Phaser"}; }
    inline bool Valid(const Params& p) { for(const auto& d:p.slots) if(d.type<0||d.type>=COUNT||d.bypass<0||d.bypass>1||d.mix<0||d.mix>100||d.a<0||d.a>100||d.b<0||d.b>100||d.c<0||d.c>100) return false; return true; }
    inline const char* Control(int type,int i) {
        static const char* labels[COUNT][3]={{"A","B","C"},{"Bass","Mid","Treble"},{"Compression","Bass","Treble"},{"Cutoff","Resonance","Wah"},{"Drive","Tone","Bass"},{"Depth","Vibrato","Width"},{"Time","Feedback","Tone"},{"Size","Damping","Width"},{"Crush","Tone","Drive"},{"Depth","Rate","Auto-pan"},{"Depth","Rate","Tone"}};
        return labels[type>=0&&type<COUNT?type:0][i%3];
    }
    inline PianoFx::Params Effect(const Device& d) {
        PianoFx::Params f; f.amount=d.mix; f.on=!d.bypass; f.bass=f.mid=f.treble=0;
        switch(d.type) {
        case EQ: f.bass=(d.a-50)*12/50; f.mid=(d.b-50)*12/50; f.treble=(d.c-50)*12/50; break;
        case COMPRESSOR: f.comp=d.a; f.bass=(d.b-50)*12/50; f.treble=(d.c-50)*12/50; break;
        case FILTER: f.cutoff=d.a; f.resonance=d.b; f.filterLfo=d.c; break;
        case DRIVE: f.drive=d.a; f.cutoff=d.b; f.bass=(d.c-50)*12/50; break;
        case CHORUS: f.chorus=d.a; f.vibrato=d.b/3; f.width=d.c*2; break;
        case DELAY: f.delayMs=20+d.a*19; f.delayFeedback=d.b*90/100; f.delayMix=65; f.cutoff=d.c; break;
        case REVERB: f.reverbSize=d.a; f.reverbDamp=d.b; f.width=d.c*2; f.reverbMix=65; break;
        case CRUSHER: f.crush=d.a; f.cutoff=d.b; f.drive=d.c; break;
        case TREMOLO: f.tremolo=d.a; f.lfoRate=1+d.b*2; f.autopan=d.c; break;
        case PHASER: f.phaser=d.a; f.phaserRate=1+d.b; f.cutoff=d.c; break;
        default: f.on=false;
        } return f;
    }
    class Runtime {
        std::array<std::unique_ptr<PianoFx::Chain>,SLOTS> chains;
        std::array<int,SLOTS> types{};
        std::array<float,512> dry{};
    public:
        // Called on setup/edit, never first allocated by the audio callback.
        void Prepare(const Params& p) { for(int i=0;i<SLOTS;++i) {
            if(!p.slots[i].type) { chains[i].reset(); types[i]=0; continue; }
            if(!chains[i]) { auto chain=std::make_unique<PianoFx::Chain>(); chain->Init(44100); chains[i]=std::move(chain); }
            if(types[i]!=p.slots[i].type) chains[i]->Clear(); types[i]=p.slots[i].type;
        } }
        void Process(float* audio,int frames,const Params& p,double beat,double bpf) {
            for(int i=0;i<SLOTS;++i) if(chains[i]&&p.slots[i].type&&!p.slots[i].bypass&&p.slots[i].mix) {
                auto effect=Effect(p.slots[i]); effect.amount=100; float wet=p.slots[i].mix/100.f;
                for(int off=0;off<frames;off+=256) { int n=(std::min)(256,frames-off); float* block=audio+off*2;
                    std::copy(block,block+n*2,dry.begin()); chains[i]->Process(block,n,effect,beat+off*bpf,bpf);
                    for(int k=0;k<n*2;++k) block[k]=dry[k]+wet*(block[k]-dry[k]);
                }
            }
        }
        void Clear() { for(auto& chain:chains) if(chain) chain->Clear(); }
        void Swap(Runtime& other) { chains.swap(other.chains); types.swap(other.types); }
    };
}
