#include "../pianoproject.h"
#include "../pianodaw.h"
#include <cassert>
#include <iostream>

static std::shared_ptr<PianoSampler::Sample> Tone()
{
    auto s=std::make_shared<PianoSampler::Sample>(); s->frames=4410; s->data.resize(8820);
    for(int i=0;i<s->frames;++i) s->data[i*2]=s->data[i*2+1]=(int16_t)(12000*sin(6.283185307*440*i/44100)); return s;
}
static std::vector<float> Render(const PianoProject::Track& t)
{
    PianoKeySamples::Player player; auto bank=t.samples; bank.enabled=true; player.On(bank,60,100,44100);
    std::vector<float> out(8820); player.Render(out.data(),4410); return out;
}
int main()
{
    namespace P=PianoProject;
    auto sample=Tone(); std::vector<PianoSampler::Sample> notes{*sample}; PianoSampler::Sampler sampler; sampler.Load(notes);
    P::Track track; track.patch.engine=4; track.patch.fx.delaySync=4; track.patch.fx.delayMix=32; track.patch.lab.detune=23;
    track.patch.model.brilliance=37; track.patch.volume=83; track.patch.flags=5; track.patch.fxPreset=35;
    track.piano=sampler.GetLibrary(); track.samples.enabled=true; auto& slot=track.samples.keys[60]; slot.sample=sample; slot.pitch=7; slot.startFrame=300; slot.endFrame=3000; slot.oneShot=false;
    track.samples.keys[61]=slot; track.ko=std::make_shared<std::vector<float>>(1000,0.1f);
    track.font=std::make_shared<std::vector<uint8_t>>(100,42); // codec preserves opaque SoundFont bytes; runtime validates the format
    P::Project project; project.live=track; project.bpm=123; project.automatic=true; project.active=1;
    for(int i=0;i<3;++i) { P::Section s; s.name="Loop "+std::to_string(i+1); s.length=8+i; s.repeats=i+1; s.tracks={track,track}; s.events={{0,1,60,100,0},{1,0,60,0,0},{2,4,64,57,1}}; project.sections.push_back(std::move(s)); }
    std::filesystem::create_directories("artifacts/project-tests"); std::filesystem::path file="artifacts/project-tests/roundtrip.plproj";
    P::Save(file,project); auto restored=P::Load(file);
    assert(restored.sections.size()==3&&restored.active==1&&restored.bpm==123&&restored.automatic);
    const auto& a=restored.sections[0].tracks[0]; const auto& b=restored.sections[2].tracks[1];
    assert(a.piano==b.piano&&a.ko==b.ko&&a.font==b.font&&a.samples.keys[60].sample==b.samples.keys[61].sample);
    assert(a.samples.keys[60].startFrame==300&&a.samples.keys[60].endFrame==3000&&!a.samples.keys[60].oneShot);
    assert(a.patch.fx.delaySync==4&&a.patch.fxPreset==35&&a.patch.lab.detune==23&&a.patch.model.brilliance==37&&a.patch.volume==83);
    assert(Render(track)==Render(a));
    assert(restored.sections[2].repeats==3&&restored.sections[1].events[2].vel==57);
    auto size=std::filesystem::file_size(file); assert(size<80000); // audio/assets embedded once, not once per track
    auto corrupt="artifacts/project-tests/corrupt.plproj"; std::filesystem::copy_file(file,corrupt,std::filesystem::copy_options::overwrite_existing);
    { std::fstream f(corrupt,std::ios::binary|std::ios::in|std::ios::out); f.seekp(100); char c=127; f.write(&c,1); }
    bool rejected=false; try{P::Load(corrupt);}catch(const std::exception&){rejected=true;} assert(rejected);
    auto truncated="artifacts/project-tests/truncated.plproj"; {std::ofstream f(truncated,std::ios::binary); f<<"not a project";}
    rejected=false; try{P::Load(truncated);}catch(const std::exception&){rejected=true;} assert(rejected);
    PianoKeySamples::Bank gated; gated.enabled=true; gated.keys[60].sample=sample; PianoKeySamples::Player player;
    assert(!gated.keys[60].oneShot); player.On(gated,60,100,44100); float first[128]={}; player.Render(first,64); player.Off(60);
    float after[1024]={}; player.Render(after,512); for(int i=500;i<1024;++i) assert(after[i]==0);
    gated.keys[60].oneShot=true; player.On(gated,60,100,44100); player.Off(60); float shot[1024]={}; player.Render(shot,512); double energy=0; for(float x:shot) energy+=x*x; assert(energy>1);
    PianoDaw::TeSynth ko; ko.Init(44100); std::vector<float> raw(4410); for(int i=0;i<4410;++i)raw[i]=0.2f*sinf(i*6.2831853f*440/44100); ko.SetSample(raw.data(),4410,44100); ko.SetSampleOneShot(false); ko.NoteOn(4,60,100); ko.Render(first,64); ko.NoteOff(60); std::fill(std::begin(after),std::end(after),0.f); ko.Render(after,512); for(int i=500;i<1024;++i) assert(after[i]==0);
    std::cout<<"Project roundtrip, asset sharing, exact sample render, corruption rejection, trim, gated samples and K.O. release passed ("<<size<<" bytes)\n";
}
