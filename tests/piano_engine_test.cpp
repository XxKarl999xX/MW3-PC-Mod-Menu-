#define PIANO_ENGINE_TEST
#include "../piano.cpp"
#include <cassert>
#include <iostream>
namespace Piano { void Draw(bool) {} namespace Studio { void Tick(bool) {} } namespace LoopGui { void Open(){} void OpenSampleEditor(){} void Close(){} void Shutdown(){} void Tick(bool){} } }
static void AddTrack(int voice)
{
    using namespace Piano;
    EnsureRig(0); g_cfg.engine=1; g_cfg.voice=voice; PrepareRig(0); SnapshotRig(0); g_loopLayers=1; g_loopLen=1; g_loopFree=false; g_loopState=LOOP_STOPPED;
    g_loop={{0,EV_ON,60,100,0},{0.4,EV_OFF,60,0,0}};
}
int main()
{
    using namespace Piano; Init(); g_cfg.volume=0;
    PianoRack::Params inserts; inserts.slots[0]={PianoRack::DRIVE,0,65,70,100,50}; assert(SetInstrumentRack(-1,inserts));
    StoreSoundSlot(); assert(SetInstrumentRack(-1,{})); g_soundSlotsReady=false; LoadSoundSlot(); assert(InstrumentRack(-1).slots[0].mix==65);
    // Multiple note sources and repeated strikes must all get a bounded trail.
    BarOn(60,100,false,0); BarOn(60,90,false,0); BarOn(60,90,true,3);
    BarOff(60,0); NoteBar bars[512]; int count=GetBars(bars,512); int open=0;
    for(int i=0;i<count;++i) if(!bars[i].end) {++open; assert(bars[i].source==3);} assert(open==1);
    BarOff(60,3); count=GetBars(bars,512); for(int i=0;i<count;++i) assert(bars[i].end);
    AddTrack(1); LoopAddSection(); assert(g_section==1&&g_sections[0].layers==1&&g_loop.empty());
    AddTrack(6); LoopSectionSetRepeats(0,2); LoopSectionSetRepeats(1,1); LoopSelectSection(0,true);
    assert(g_loopLayers==1&&g_rigs[0]->voice==1); g_loopState=LOOP_PLAY; g_loopOrigin=0; g_autoSections=true;
    for(int i=0;i<199;++i) LoopFire(i*0.01,(i+1)*0.01);
    assert(g_section==0); LoopFire(1.99,2.01); assert(g_section==1&&g_rigs[0]->voice==6);
    LoopFire(2.01,2.1); assert(g_rigs[0]->visible[60]); LoopTrackMute(0); assert(!g_loopOn[60]&&!g_rigs[0]->visible[60]);
    LoopTrackMute(0); LoopFire(2.1,2.5); assert(!g_loopOn[60]);
    g_loopState=LOOP_STOPPED; g_autoSections=false; LoopSelectSection(0,true); g_loopState=LOOP_PLAY; g_loopOrigin=5;
    LoopSelectSection(1); assert(g_queuedSection==1&&g_section==0); LoopFire(5.9,6.01); assert(g_section==1&&g_queuedSection==-1);
    std::filesystem::create_directories("artifacts/project-tests");
    assert(SaveLoopProject(L"artifacts/project-tests/engine.plproj"));
    assert(InstrumentRack(0).slots[0].type==PianoRack::DRIVE); assert(SetInstrumentRack(-1,{})); assert(InstrumentRack(0).slots[0].mix==65);
    auto savedVoice=g_rigs[0]->voice; auto savedSections=g_sections.size();
    LoopClear(); assert(!g_loopLayers); assert(LoadLoopProject(L"artifacts/project-tests/engine.plproj"));
    assert(g_sections.size()==savedSections&&g_section==1&&g_rigs[0]->voice==savedVoice&&g_loopState==LOOP_STOPPED);
    assert(InstrumentRack(0).slots[0].type==PianoRack::DRIVE&&InstrumentRack(-1).slots[0].mix==65);
    auto corrupt=PianoProject::Load("artifacts/project-tests/engine.plproj"); corrupt.sections[0].tracks[0].patch.engine=2; corrupt.sections[0].tracks[0].font=std::make_shared<std::vector<uint8_t>>(64,0);
    PianoProject::Save("artifacts/project-tests/invalid-font.plproj",corrupt);
    assert(!LoadLoopProject(L"artifacts/project-tests/invalid-font.plproj")); assert(g_loopLayers==1&&g_rigs[0]->voice==savedVoice&&g_sections.size()==savedSections);
    LoopClear(); LoopSelectSection(0,true); assert(g_loopLayers==1&&g_rigs[0]->voice==1);
    // Replacing a sounding track must remove every visual contribution.
    g_rigs[0]->visible[60]=3; g_loopOn[60]=3; g_rigs[0]->cnt[60]=1; BarOn(60,100,true,3);
    LoopTrackUseCurrentSound(0); assert(!g_loopOn[60]);
    auto descriptions=LoopTrackInfos(); assert(descriptions.size()==64&&descriptions[0]==LoopTrackInfo(0));
    // The editor bakes trim/pitch/FX into a new buffer and keeps the source file.
    auto wav=L"artifacts/project-tests/editor-source.wav";
    std::vector<int16_t> pcm(44100*2); for(int i=0;i<44100;++i) pcm[i*2]=pcm[i*2+1]=(int16_t)(12000*sin(i*6.283185307*220/44100));
    assert(WriteWav(wav,pcm.data(),44100)); assert(SampleEditorLoad(wav));
    SampleEditorTrim(4410,26460); SampleEditorSettings(12,80,60,20,false); SampleEditorEffect(0,100);
    assert(SampleEditorBake()); auto edited=SampleEditorInfo(); assert(edited.frames==11025&&edited.start==0&&edited.end==11025&&edited.pitch==0&&!edited.oneShot);
    auto sourceBytes=std::filesystem::file_size(wav); assert(sourceBytes==44+pcm.size()*2);
    SampleEditorEffect(2,75); assert(SampleEditorExport(L"artifacts/project-tests/editor-export.wav"));
    assert(std::filesystem::file_size(wav)==sourceBytes); SampleEditorEffect(0,100); g_cfg.sampleKey=65; SampleEditorBind(false);
    assert(g_keySamples.keys[65].sample&&g_keySamples.keys[65].sample->frames==11025&&!g_keySamples.keys[65].oneShot);
    LiveAllOff(); count=GetBars(bars,512); for(int i=0;i<count;++i) assert(bars[i].end);
    LoopAddSection(); assert(g_section==2); LoopNextSection(); assert(g_section==0); LoopNextSection(); assert(g_section==0); // skip empty sections
    Shutdown(); std::cout<<"Engine: trails, track cleanup, section boundaries, repeat counts, queued launch, save/load, failed-load preservation and sample editing passed\n";
}
