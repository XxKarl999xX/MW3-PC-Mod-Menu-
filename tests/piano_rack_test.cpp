#include "../pianorack.h"
#include "../pianoproject.h"
#include <cassert>
#include <iostream>
static std::vector<float> Signal() { std::vector<float> v(8192); for(int i=0;i<4096;++i) v[i*2]=v[i*2+1]=0.6f*sinf(i*0.23f)+0.2f*sinf(i*0.07f); return v; }
static std::vector<float> Render(PianoRack::Params p) { auto v=Signal(); PianoRack::Runtime r; r.Prepare(p); r.Process(v.data(),4096,p,0,2.0/44100); return v; }
int main() {
    using namespace PianoRack; Params p; auto dry=Signal(); assert(Render(p)==dry);
    for(int type=1;type<COUNT;++type) { p={}; p.slots[0]={type,0,100,90,30,80}; auto out=Render(p); for(float x:out) assert(std::isfinite(x)); assert(out!=dry); p.slots[0].bypass=1; assert(Render(p)==dry); p.slots[0].bypass=0; p.slots[0].mix=0; assert(Render(p)==dry); }
    p={}; p.slots[0]={DRIVE,0,100,80,100,50}; auto wet=Render(p); p.slots[0].mix=50; auto half=Render(p); for(size_t i=0;i<dry.size();++i) assert(fabsf(half[i]-(dry[i]+wet[i])*0.5f)<0.00001f);
    p.slots[1]={FILTER,0,100,30,20,0}; auto ordered=Render(p); std::swap(p.slots[0],p.slots[1]); assert(Render(p)!=ordered);
    auto legacy=std::filesystem::path("artifacts/project-tests/legacy-v1.plproj"); if(std::filesystem::exists(legacy)) { auto old=PianoProject::Load(legacy); for(auto& d:old.live.inserts.slots) assert(d.type==0); }
    PianoProject::Project project; project.live.inserts=p; project.sections.emplace_back(); project.sections[0].tracks.emplace_back(); project.sections[0].tracks[0].inserts=p;
    auto file="artifacts/project-tests/rack.plproj"; PianoProject::Save(file,project); auto loaded=PianoProject::Load(file); assert(loaded.live.inserts.slots[1].type==DRIVE&&loaded.sections[0].tracks[0].inserts.slots[0].type==FILTER); assert(Render(loaded.live.inserts)==Render(p));
    project.live.inserts.slots[0].type=999; PianoProject::Save(file,project); bool rejected=false;try{PianoProject::Load(file);}catch(...){rejected=true;}assert(rejected);
    std::cout<<"Rack: ten devices, bypass, zero mix, wet/dry, order, legacy projects, persistence and validation passed\n";
}
