#include "pch.h"
#include "piano.h"
#include "menu.h"
#include <algorithm>
#include <filesystem>
#include <memory>
#include <cmath>

// Uses the game's D3D9 overlay and input routing. No desktop windows or dialogs.
// Disk and offline audio operations run on a worker; drawing never waits for them.
namespace Piano { namespace LoopGui {
    enum { NONE, PICKER, TEXT, CONFIRM, HELP };
    struct Box { float x,y,w,h; bool In(float px,float py) const { return px>=x&&px<x+w&&py>=y&&py<y+h; } };
    struct File { std::wstring path; std::string name; };
    struct Job { int kind; std::wstring path; bool ok=false; };
    static bool g_open=false,g_sample=false,g_busy=false,g_fresh=false,g_blocked=false,g_audition=false,g_previewActive=false,g_bindingStatus=false;
    static int g_modal=NONE,g_focus=0,g_drag=0,g_selectedSection=0,g_track=0,g_trackScroll=0,g_sectionScroll=0,g_sampleFile=0,g_sampleScroll=0,g_pick=0,g_pickScroll=0;
    static float g_scale=1,g_x=0,g_y=0;
    static Menu::MouseState g_mouse;
    static std::vector<int> g_focusOrder;
    static bool g_rackPage=false;
    static int g_rackTarget=-1;
    static std::vector<std::string> g_choices;
    static std::vector<std::string> g_trackDescriptions;
    static DWORD g_descriptionsAt=0;
    static int g_describedSection=-1,g_describedTracks=-1;
    static std::vector<File> g_samples,g_projects;
    static std::function<void(int)> g_choose;
    static std::function<void(std::string)> g_submit;
    static std::function<void()> g_confirm;
    static std::string g_title,g_text,g_notice="Projects include instruments, effects and embedded sample audio.";
    static std::wstring g_projectPath;
    static HANDLE g_job=nullptr;
    static std::unique_ptr<Job> g_work;
    static DWORD g_repeatAt[256]={};
    static const D3DCOLOR BG=0xFA10151E,PANEL=0xFF18212E,CONTROL=0xFF263347,INK=0xFFE2EAF4,DIM=0xFFA2B4C9,TEAL=0xFF54D2BC,ORANGE=0xFFFFAB67,BLUE=0xFF84ABFF;
    static int Clamp(int v,int lo,int hi) { return (std::max)(lo,(std::min)(hi,v)); }
    static Box B(float x,float y,float w,float h) { return {g_x+x*g_scale,g_y+y*g_scale,w*g_scale,h*g_scale}; }
    static void Fill(const Box& b,D3DCOLOR c) { Menu::DrawRect(b.x,b.y,b.w,b.h,c); }
    static void Line(float x,float y,float xx,float yy,D3DCOLOR c,float thickness=1) { Menu::DrawLine(g_x+x*g_scale,g_y+y*g_scale,g_x+xx*g_scale,g_y+yy*g_scale,thickness*g_scale,c); }
    static std::string Fit(std::string s,float width) { int n=(std::max)(0,(int)(width/12.f)); if((int)s.size()>n) s=n>3?s.substr(0,n-3)+"...":s.substr(0,n); return s; }
    static void Label(std::string s,float x,float y,float width=1150,D3DCOLOR color=INK) { Menu::DrawUiString(Fit(s,width),g_x+x*g_scale,g_y+y*g_scale,color,g_scale); }
    static bool Key(int vk) { return Menu::KeyPressed(vk); }
    static bool Down(int vk) { return Menu::KeyDown(vk); }
    static bool Repeat(int vk)
    {
        DWORD now=GetTickCount(); if(Key(vk)) { g_repeatAt[vk]=now+350; return true; }
        if(Down(vk)&&g_repeatAt[vk]&&(int)(now-g_repeatAt[vk])>=0) { g_repeatAt[vk]=now+65; return true; }
        if(!Down(vk)) g_repeatAt[vk]=0; return false;
    }
    static std::string Utf8(const std::wstring& s) { if(s.empty()) return {}; int n=WideCharToMultiByte(CP_UTF8,0,s.data(),(int)s.size(),nullptr,0,nullptr,nullptr); std::string a(n,' '); WideCharToMultiByte(CP_UTF8,0,s.data(),(int)s.size(),a.data(),n,nullptr,nullptr); return a; }
    static std::wstring Wide(const std::string& s) { if(s.empty()) return {}; int n=MultiByteToWideChar(CP_UTF8,0,s.data(),(int)s.size(),nullptr,0); std::wstring w(n,L' '); MultiByteToWideChar(CP_UTF8,0,s.data(),(int)s.size(),w.data(),n); return w; }
    static void Scan(std::vector<File>& files,const std::wstring& folder,const wchar_t* extension)
    {
        files.clear(); std::error_code ec;
        for(std::filesystem::directory_iterator it(folder,ec),end;!ec&&it!=end&&files.size()<4096;it.increment(ec))
        { if(!it->is_regular_file(ec)) continue; if(_wcsicmp(it->path().extension().c_str(),extension)) continue; files.push_back({it->path().wstring(),it->path().filename().u8string()}); }
        std::sort(files.begin(),files.end(),[](const File& a,const File& b){ return _wcsicmp(a.path.c_str(),b.path.c_str())<0; });
    }
    static void Picker(const std::string& title,std::vector<std::string> choices,int current,std::function<void(int)> apply)
    { g_title=title; g_choices=std::move(choices); g_pick=Clamp(current,0,(std::max)(0,(int)g_choices.size()-1)); g_pickScroll=(std::max)(0,g_pick-5); g_choose=std::move(apply); g_modal=PICKER; g_fresh=true; g_drag=0; }
    static void Input(const std::string& title,const std::string& initial,std::function<void(std::string)> apply)
    { g_title=title; g_text=initial; g_submit=std::move(apply); g_modal=TEXT; g_fresh=true; g_drag=0; }
    static void Confirm(const std::string& title,std::function<void()> apply)
    { g_title=title; g_confirm=std::move(apply); g_modal=CONFIRM; g_fresh=true; g_drag=0; }
    static void Hide()
    { g_open=false; g_drag=0; g_modal=NONE; g_focus=0; g_focusOrder.clear(); SampleEditorPreview(false); g_audition=false; g_previewActive=false; Menu::SetOverlayMouse(Config().studio); }
    static void Page(bool sample) { SampleEditorPreview(false); g_previewActive=false; g_audition=false; g_bindingStatus=false; g_rackPage=false; g_sample=sample; g_focus=0; g_drag=0; g_focusOrder.clear(); }
    static bool Front()
    {
#ifdef PIANO_OVERLAY_INPUT_TEST
        return true;
#else
        DWORD process=0; GetWindowThreadProcessId(GetForegroundWindow(),&process); return process==GetCurrentProcessId();
#endif
    }
    static DWORD WINAPI Worker(void* p)
    {
        auto& j=*(Job*)p;
        if(j.kind==1) j.ok=SaveLoopProject(j.path); if(j.kind==2) j.ok=LoadLoopProject(j.path);
        if(j.kind==3) j.ok=SampleEditorBake(); if(j.kind==4) j.ok=SampleEditorExport(j.path); if(j.kind==5) j.ok=SampleEditorLoad(j.path);
        return 0;
    }
    static void PollJob()
    {
        if(!g_job||WaitForSingleObject(g_job,0)!=WAIT_OBJECT_0) return;
        CloseHandle(g_job); g_job=nullptr; g_busy=false; const auto& j=*g_work;
        if(j.kind<=2) { g_notice=LoopProjectStatus(); if(j.ok) { g_projectPath=j.path; g_selectedSection=LoopActiveSection(); g_track=0; g_sectionScroll=0; g_trackScroll=0; } }
        else if(!j.ok) g_notice="Sample operation failed: "+KeySampleStatus();
        else if(j.kind==3) g_notice="Trim and effects baked to a copy. Ready to bind or export; source WAV kept.";
        else if(j.kind==4) { g_notice="Exported: "+Utf8(j.path); Scan(g_samples,SampleEditorFolder(),L".wav"); }
        else g_notice="Sample loaded. Drag IN / OUT, then preview, edit or bind it.";
        g_work.reset();
    }
    static void BeginJob(int kind,const std::wstring& path=L"")
    {
        if(g_busy) return; g_bindingStatus=false; g_work=std::make_unique<Job>(); g_work->kind=kind; g_work->path=path;
        g_job=CreateThread(nullptr,0,Worker,g_work.get(),0,nullptr); g_busy=g_job!=nullptr;
        if(!g_busy) { g_work.reset(); g_notice="Could not start file/audio work."; }
    }
    static bool FileName(const std::string& name) { return !name.empty()&&name!="."&&name!=".."&&name.find_first_of("\\/:*?\"<>|")==std::string::npos&&name.back()!='.'&&name.back()!=' '; }
    static void SaveAs(bool sample)
    {
        Input(sample?"Export edited WAV to key-samples":"Save project in looper-projects",sample?"Edited sample":g_projectPath.empty()?"My loop":std::filesystem::path(g_projectPath).stem().u8string(),[sample](std::string name)
        {
            if(!FileName(name)) { g_notice="Use a file name without path separators or reserved characters."; return; }
            std::wstring filename=Wide(name),ext=sample?L".wav":L".plproj";
            if(filename.size()<ext.size()||_wcsicmp(filename.substr(filename.size()-ext.size()).c_str(),ext.c_str())) filename+=ext;
            auto path=(std::filesystem::path(sample?SampleEditorFolder():LoopProjectFolder())/filename).wstring();
            if(std::filesystem::exists(path)) Confirm("Replace "+name+"?",[sample,path]{ BeginJob(sample?4:1,path); }); else BeginJob(sample?4:1,path);
        });
    }
    static void Save() { if(g_projectPath.empty()) SaveAs(false); else BeginJob(1,g_projectPath); }
    static void OpenProject()
    {
        Scan(g_projects,LoopProjectFolder(),L".plproj"); std::vector<std::string> names; for(const auto& file:g_projects) names.push_back(file.name);
        if(names.empty()) { g_notice="No projects yet. Save one in looper-projects\\ next to the DLL."; return; }
        Picker("Open project (replaces current arrangement)",std::move(names),0,[](int i){ auto path=g_projects[i].path; Confirm("Open "+g_projects[i].name+"? Save current work first.",[path]{ BeginJob(2,path); }); });
    }
    static bool Available() { return !g_busy&&g_modal==NONE&&!g_blocked; }
    static bool Focus(int id,const Box& b)
    {
        if(!g_busy&&g_modal==NONE) g_focusOrder.push_back(id);
        bool hover=g_mouse.active&&b.In(g_mouse.x,g_mouse.y); if(Available()&&hover&&g_mouse.pressed) g_focus=id; return hover;
    }
    static void Border(const Box& b,bool focus) { if(focus) Menu::DrawOutline(b.x,b.y,b.w,b.h,g_scale,TEAL); }
    static bool Button(int id,std::string label,float x,float y,float w,bool active=false,bool allowBusy=false,float height=30)
    {
        auto box=B(x,y,w,height); bool hover=Focus(id,box); bool enabled=Available()||(allowBusy&&g_modal==NONE&&!g_blocked);
        Fill(box,active?0xFF216F72:hover&&enabled?0xFF3B506A:CONTROL); Label(label,x+9,y+(height-14)/2,w-18,enabled?INK:DIM); Border(box,g_focus==id);
        return enabled&&((hover&&g_mouse.pressed)||(g_focus==id&&!Down(VK_CONTROL)&&!Down(VK_MENU)&&Key(VK_RETURN)));
    }
    template<class Apply> static void Number(int id,const std::string& label,int value,int lo,int hi,int step,float x,float y,float w,Apply apply)
    {
        auto box=B(x,y,w,48); bool hover=Focus(id,box); int next=value;
        Fill(box,PANEL); if(w<210) { Label(label,x+8,y+3,w-16,DIM); Label(std::to_string(value),x+8,y+22,w-16,ORANGE); } else { Label(label,x+8,y+6,w-80,DIM); Label(std::to_string(value),x+w-70,y+6,64,ORANGE); }
        float fraction=hi>lo?(value-lo)/(float)(hi-lo):0; Fill(B(x+8,y+(w<210?43.f:32.f),w-16,w<210?3.f:5.f),CONTROL); Fill(B(x+8,y+(w<210?43.f:32.f),(w-16)*fraction,w<210?3.f:5.f),TEAL); Border(box,g_focus==id);
        if(Available())
        {
            if(hover&&g_mouse.pressed) g_drag=id;
            if(g_drag==id&&g_mouse.down) { double f=(g_mouse.x-(g_x+(x+8)*g_scale))/((w-16)*g_scale); next=lo+(int)std::round(f*(hi-lo)/step)*step; }
            if(hover&&g_mouse.wheel) next+=step*(g_mouse.wheel>0?1:-1);
            if(g_focus==id&&!Down(VK_CONTROL)&&!Down(VK_MENU)) { int s=step*(Down(VK_SHIFT)?10:1); if(Repeat(VK_LEFT)) next-=s; if(Repeat(VK_RIGHT)) next+=s;
                if(Key(VK_RETURN)) Input(label+" ("+std::to_string(lo)+" to "+std::to_string(hi)+")",std::to_string(value),[apply,lo,hi](std::string text) mutable { try { size_t end=0; int n=std::stoi(text,&end); if(end==text.size()) apply(Clamp(n,lo,hi)); } catch(...) {} }); }
            next=Clamp(next,lo,hi); if(next!=value) apply(next);
        }
    }
    static void Choice(int id,const std::string& label,const std::vector<std::string>& values,int value,float x,float y,float w,std::function<void(int)> apply)
    {
        if(values.empty()) return; value=Clamp(value,0,(int)values.size()-1);
        auto box=B(x,y,w,48); bool hover=Focus(id,box); Fill(box,PANEL); Label(label,x+8,y+4,w-16,DIM); Label(values[value],x+8,y+25,w-38); Label("v",x+w-22,y+25,18,TEAL); Border(box,g_focus==id);
        if(!Available()) return;
        if((hover&&g_mouse.pressed)||(g_focus==id&&!Down(VK_CONTROL)&&!Down(VK_MENU)&&Key(VK_RETURN))) Picker(label,values,value,std::move(apply));
        else { int delta=hover&&g_mouse.wheel?(g_mouse.wheel>0?1:-1):0; if(g_focus==id&&!Down(VK_CONTROL)&&!Down(VK_MENU)) { if(Repeat(VK_LEFT)) --delta; if(Repeat(VK_RIGHT)) ++delta; } if(delta) apply(Clamp(value+delta,0,(int)values.size()-1)); }
    }
    static void DrawWave(const SampleEditInfo& info)
    {
        auto box=B(304,106,858,166); Fill(box,0xFF0B111B);
        if(!info.ready) { Label("Load a sample from the folder on the left.",324,165,800,DIM); return; }
        for(int i=0;i<256;++i) { float x=316+i*834.f/255,amp=info.peaks[i]*60; Line(x,189-amp,x,189+amp,TEAL); }
        for(int side=0;side<2;++side) { float x=316+(side?info.end:info.start)*834.f/(std::max)(1,info.frames); Line(x,129,x,256,side?ORANGE:BLUE,2); Label(side?"OUT":"IN",side?x-38:x+4,111,40,side?ORANGE:BLUE); }
        bool hover=box.In(g_mouse.x,g_mouse.y)&&g_mouse.active;
        if(Available()&&hover&&g_mouse.pressed) { float frame=(g_mouse.x-(g_x+316*g_scale))*info.frames/(834*g_scale); g_drag=fabsf(frame-info.start)<fabsf(frame-info.end)?-1:-2; }
        if(Available()&&g_drag<0&&g_mouse.down) { int frame=(int)((g_mouse.x-(g_x+316*g_scale))*info.frames/(834*g_scale)); SampleEditorTrim(g_drag==-1?frame:info.start,g_drag==-2?frame:info.end); }
    }
    static void SamplePage()
    {
        g_sampleFile=Clamp(g_sampleFile,0,(std::max)(0,(int)g_samples.size()-1)); g_sampleScroll=Clamp(g_sampleScroll,0,(std::max)(0,(int)g_samples.size()-12));
        Fill(B(14,76,274,536),PANEL); Label("SAMPLE FOLDER",24,85,250,TEAL);
        if(Button(300,"RESCAN",24,111,116)) { Scan(g_samples,SampleEditorFolder(),L".wav"); g_sampleFile=Clamp(g_sampleFile,0,(std::max)(0,(int)g_samples.size()-1)); }
        if(Button(301,"LOAD",148,111,130)&&!g_samples.empty()) BeginJob(5,g_samples[g_sampleFile].path);
        if(g_samples.empty()) { Label("Put PCM WAV files in",24,168,250,DIM); Label("key-samples\\ next",24,193,250,DIM); Label("to mw3menu.dll.",24,218,250,DIM); }
        auto files=B(24,156,254,336);
        if(Available()&&g_mouse.active&&files.In(g_mouse.x,g_mouse.y)&&g_mouse.wheel) g_sampleScroll=Clamp(g_sampleScroll+(g_mouse.wheel>0?-3:3),0,(std::max)(0,(int)g_samples.size()-12));
        for(int row=0;row<12&&row+g_sampleScroll<(int)g_samples.size();++row)
        { int i=row+g_sampleScroll; if(Button(5000+i,g_samples[i].name,24,156+row*28.f,254,i==g_sampleFile,false,26)) g_sampleFile=i; }
        Label(std::to_string(g_samples.size())+" WAV files / scroll",24,504,250,DIM);
        if(Button(302,"LOAD KEY FILE",24,536,254)) { if(SampleEditorLoadSelected()) g_notice="Selected Sample Keys file loaded."; else g_notice=KeySampleStatus(); }
        Label("Original WAVs kept.",24,582,250,DIM);
        auto s=SampleEditorInfo(); Label(s.ready?s.name:"SAMPLE STUDIO",304,80,850,TEAL); DrawWave(s);
        Label("Drag IN / OUT to trim. Pitch changes speed and duration.",304,281,850,DIM);
        if(!s.ready) return;
        int start=(int)((int64_t)s.start*1000/s.rate),end=(int)((int64_t)s.end*1000/s.rate),duration=(int)((int64_t)s.frames*1000/s.rate);
        Number(310,"IN ms",start,0,(std::max)(0,end-1),1,304,310,272,[s](int v){SampleEditorTrim((int)((int64_t)v*s.rate/1000),s.end);});
        Number(311,"OUT ms",end,(std::min)(duration,start+1),(std::max)(1,duration),1,590,310,272,[s](int v){SampleEditorTrim(s.start,(int)((int64_t)v*s.rate/1000));});
        if(Button(312,s.oneShot?"ONE SHOT: ON":"ONE SHOT: OFF",878,319,284,s.oneShot)) SampleEditorSettings(s.pitch,s.volume,s.cutoff,s.drive,!s.oneShot);
        Number(313,"PITCH st",s.pitch,-48,48,1,304,375,200,[s](int v){SampleEditorSettings(v,s.volume,s.cutoff,s.drive,s.oneShot);});
        Number(314,"VOLUME %",s.volume,0,200,1,518,375,200,[s](int v){SampleEditorSettings(s.pitch,v,s.cutoff,s.drive,s.oneShot);});
        Number(315,"FILTER %",s.cutoff,0,100,1,732,375,208,[s](int v){SampleEditorSettings(s.pitch,s.volume,v,s.drive,s.oneShot);});
        Number(316,"DRIVE %",s.drive,0,100,1,954,375,208,[s](int v){SampleEditorSettings(s.pitch,s.volume,s.cutoff,v,s.oneShot);});
        Choice(317,"SAMPLE EFFECT",FX_PRESETS,s.effect,304,441,560,[s](int v){SampleEditorEffect(v,s.amount);});
        Number(318,"FX AMOUNT %",s.amount,0,100,1,878,441,284,[s](int v){SampleEditorEffect(s.effect,v);});
        if(Button(319,"PREVIEW",304,505,140)) { SampleEditorPreview(true); g_previewActive=true; }
        if(Button(320,"STOP",458,505,110,false,true)) { SampleEditorPreview(false); g_previewActive=false; }
        if(Button(321,"BAKE FX TO COPY",582,505,290)) BeginJob(3);
        if(Button(322,"EXPORT WAV",886,505,276)) SaveAs(true);
        Number(323,"MIDI KEY",Config().sampleKey,0,127,1,304,553,200,[](int v){Config().sampleKey=v;});
        if(Button(324,"BIND TO KEY",518,562,200)) { SampleEditorBind(false); g_bindingStatus=true; }
        if(Button(325,"BIND: PLAY A KEY",732,562,250)) { SampleEditorBind(true); g_bindingStatus=true; }
        if(Button(326,Config().sampleKeys?"KEYS ON":"KEYS OFF",996,562,166,Config().sampleKeys)) Config().sampleKeys=!Config().sampleKeys;
        Label("Hold SPACE for gated preview. Bake the chosen FX before binding.",304,620,855,DIM);
    }
    static void LoopPage()
    {
        auto& c=Config(); int sections=LoopSectionCount(),active=LoopActiveSection(),queued=LoopQueuedSection();
        g_selectedSection=Clamp(g_selectedSection,0,(std::max)(0,sections-1));
        Fill(B(14,76,232,562),PANEL); Label("LOOP SECTIONS",24,85,212,TEAL);
        auto list=B(24,116,212,252); if(Available()&&g_mouse.active&&list.In(g_mouse.x,g_mouse.y)&&g_mouse.wheel) g_sectionScroll=Clamp(g_sectionScroll+(g_mouse.wheel>0?-2:2),0,(std::max)(0,sections-8));
        for(int row=0;row<8&&row+g_sectionScroll<sections;++row)
        { int i=row+g_sectionScroll; std::string name=(i==active?"> ":i==queued?"+ ":"  ")+LoopSectionName(i)+" x"+std::to_string(LoopSectionRepeats(i)); if(Button(1000+i,name,24,116+row*31.f,212,i==g_selectedSection)) g_selectedSection=i; }
        if(Button(101,"+ NEW LOOP",24,376,212)) { LoopAddSection(); g_selectedSection=LoopActiveSection(); g_sectionScroll=(std::max)(0,g_selectedSection-7); }
        if(Button(102,"RENAME",24,414,212)) { int i=g_selectedSection; Input("Rename loop",LoopSectionName(i),[i](std::string s){LoopSectionRename(i,s);}); }
        Number(103,"REPEATS",LoopSectionRepeats(g_selectedSection),1,128,1,24,453,212,[](int v){LoopSectionSetRepeats(g_selectedSection,v);});
        if(Button(104,LoopAutoAdvance()?"AUTO: ON":"AUTO: OFF",24,512,212,LoopAutoAdvance())) LoopSetAutoAdvance(!LoopAutoAdvance());
        if(Button(105,"QUEUE",24,550,98)) LoopSelectSection(g_selectedSection);
        if(Button(106,"NOW",132,550,104)) LoopSelectSection(g_selectedSection,true);
        if(Button(107,"NEXT LOOP",24,588,212)) LoopNextSection();
        if(Button(110,"PLAY / STOP",262,76,168)) LoopPlayStop(); if(Button(111,"REC / OVERDUB",440,76,190)) LoopRecord();
        if(Button(112,"UNDO",640,76,100)) LoopUndo(); if(Button(113,"CLEAR LOOP",750,76,170)) Confirm("Clear the active loop?",[]{LoopClear();});
        Number(114,"BPM",c.bpm,30,300,1,934,76,228,[](int v){Config().bpm=v;});
        Choice(115,"LOOP LENGTH",{"1 bar","2 bars","4 bars","8 bars","Free","Custom quarter beats","Custom seconds"},c.loopBars,262,126,300,[](int v){Config().loopBars=v;});
        Number(116,c.loopBars==6?"TIME x0.1s":"LENGTH x1/4",c.loopBars==6?c.loopTenths:c.loopBeats,c.loopBars==6?2:1,c.loopBars==6?1800:256,1,576,126,286,[](int v){if(Config().loopBars==6)Config().loopTenths=v;else Config().loopBeats=v;});
        Choice(117,"QUANTIZE",{"Off","1/8","1/16"},c.loopQuantize,876,126,286,[](int v){Config().loopQuantize=v;});
        Choice(118,"LIVE / NEXT INSTRUMENT",SoundNames(),CurrentSound(),262,187,440,[](int v){SetSound(v);});
        Choice(119,"LIVE / NEXT EFFECT",FX_PRESETS,c.fxPreset,716,187,446,[](int v){ApplyFxPreset(v);});
        Number(120,"LIVE FX %",c.fx.amount,0,100,1,262,247,270,[](int v){Config().fx.amount=v;});
        Number(121,"LOOP VOL %",c.loopVolume,0,200,1,546,247,286,[](int v){Config().loopVolume=v;});
        if(Button(122,c.loopWaitNote?"WAIT NOTE: ON":"WAIT NOTE: OFF",846,247,316,c.loopWaitNote)) c.loopWaitNote=!c.loopWaitNote;
        int tracks=LoopTrackCount(); g_track=Clamp(g_track,0,(std::max)(0,tracks-1)); c.loopTrack=g_track+1;
        DWORD now=GetTickCount(); if(now-g_descriptionsAt>=250||active!=g_describedSection||tracks!=g_describedTracks)
        { g_trackDescriptions=LoopTrackInfos(); g_descriptionsAt=now; g_describedSection=active; g_describedTracks=tracks; }
        const auto& descriptions=g_trackDescriptions; Label("RECORDED TRACKS / wheel to scroll",262,311,896,TEAL);
        if(Button(141,"LIVE RACK",854,301,148)) { g_rackTarget=-1; g_rackPage=true; g_focus=0; }
        if(Button(142,"TRACK RACK",1014,301,148)) { if(tracks) { g_rackTarget=g_track; g_rackPage=true; g_focus=0; } else g_notice="Record a track before adding track inserts."; }
        auto rows=B(262,335,900,112); if(Available()&&g_mouse.active&&rows.In(g_mouse.x,g_mouse.y)&&g_mouse.wheel) g_trackScroll=Clamp(g_trackScroll+(g_mouse.wheel>0?-2:2),0,(std::max)(0,tracks-4));
        g_trackScroll=Clamp(g_trackScroll,0,(std::max)(0,tracks-4));
        for(int row=0;row<4&&row+g_trackScroll<tracks;++row) { int i=row+g_trackScroll; if(Button(2000+i,std::to_string(i+1)+"  "+(i<(int)descriptions.size()?descriptions[i]:""),262,335+row*28.f,900,i==g_track,false,26)) g_track=i; }
        if(!tracks) Label("Record a layer to add a track with its own sound and effects.",274,371,875,DIM);
        // Compact note overview below the track list.
        Fill(B(262,448,900,12),PANEL); auto transport=GetTransport(); std::vector<float> positions; std::vector<int> keys,tracksOfNotes; GetLoopNotes(positions,keys,tracksOfNotes);
        float length=(std::max)(0.1f,transport.loopLen); for(size_t i=0;i<positions.size();++i) Fill(B(262+(std::max)(0.f,(std::min)(1.f,positions[i]/length))*896,449,3,8),tracksOfNotes[i]==g_track?ORANGE:TEAL);
        if(tracks)
        {
            int track=g_track;
            Choice(130,"TRACK INSTRUMENT",SoundNames(),LoopTrackSound(track),262,465,440,[track](int v){LoopTrackSetSound(track,v);});
            Choice(131,"TRACK EFFECT",FX_PRESETS,LoopTrackEffect(track),716,465,446,[track](int v){LoopTrackSetFx(track,v);});
            Number(132,"TRACK VOL %",LoopTrackVolume(track),0,200,1,262,523,290,[track](int v){LoopTrackSetVolume(track,v);});
            Number(133,"TRACK FX %",LoopTrackFxAmount(track),0,100,1,566,523,296,[track](int v){LoopTrackSetFxAmount(track,v);});
            if(Button(134,"MUTE / UNMUTE",876,523,286)) LoopTrackMute(track);
            if(Button(135,"USE LIVE SOUND",876,560,286)) LoopTrackUseCurrentSound(track);
        }
        Number(136,"SOUND SLOT",c.quickSoundSlot,1,8,1,262,584,240,[](int v){Config().quickSoundSlot=v;});
        if(Button(137,"LOAD SLOT",516,592,170)) LoadSoundSlot(); if(Button(138,"STORE SLOT",700,592,170)) StoreSoundSlot();
        if(Button(139,c.loopPedal?"PEDAL: REC":"PEDAL: OFF",884,600,278,c.loopPedal)) c.loopPedal=!c.loopPedal;
    }
    static void RackPage()
    {
        Label("INSTRUMENT INSERT RACK / BUILT-IN DEVICES",24,84,900,TEAL);
        if(Button(600,"BACK TO LOOPER",930,78,232)) { g_rackPage=false; g_focus=0; }
        std::vector<std::string> targets{"Live / next recorded instrument"}; for(int i=0;i<LoopTrackCount();++i) targets.push_back("Track "+std::to_string(i+1));
        if(g_rackTarget>=LoopTrackCount()) g_rackTarget=-1;
        Choice(601,"TARGET",targets,g_rackTarget+1,24,118,670,[](int v){g_rackTarget=v-1;});
        Label("Signal flows from slot 1 to 4.",720,138,442,DIM);
        auto rack=InstrumentRack(g_rackTarget); int target=g_rackTarget;
        auto apply=[target](PianoRack::Params p){ if(!SetInstrumentRack(target,p)) g_notice="Could not update inserts (track unavailable or memory full)."; };
        for(int i=0;i<PianoRack::SLOTS;++i)
        {
            int id=620+i*10; float y=190+i*106.f; const auto d=rack.slots[i];
            Choice(id,"SLOT "+std::to_string(i+1),PianoRack::Names(),d.type,24,y,254,[rack,i,apply](int v) mutable { rack.slots[i]=PianoRack::Device(); rack.slots[i].type=v; if(v==PianoRack::FILTER) rack.slots[i].c=0; if(v==PianoRack::DELAY) rack.slots[i].c=100; if(v==PianoRack::DRIVE) rack.slots[i].b=100; apply(rack); });
            if(!d.type) continue;
            if(Button(id+1,d.bypass?"BYPASSED":"ENABLED",292,y,124,!d.bypass)) { auto p=rack; p.slots[i].bypass=!d.bypass; apply(p); }
            if(Button(id+2,"REMOVE",292,y+38,124)) { auto p=rack; p.slots[i]=PianoRack::Device(); apply(p); }
            Number(id+3,"MIX %",d.mix,0,100,1,430,y,150,[rack,i,apply](int v) mutable {rack.slots[i].mix=v;apply(rack);});
            Number(id+4,PianoRack::Control(d.type,0),d.a,0,100,1,594,y,150,[rack,i,apply](int v) mutable {rack.slots[i].a=v;apply(rack);});
            Number(id+5,PianoRack::Control(d.type,1),d.b,0,100,1,758,y,150,[rack,i,apply](int v) mutable {rack.slots[i].b=v;apply(rack);});
            Number(id+6,PianoRack::Control(d.type,2),d.c,0,100,1,922,y,150,[rack,i,apply](int v) mutable {rack.slots[i].c=v;apply(rack);});
            if(Button(id+7,"UP",1086,y,76)&&i>0) { auto p=rack; std::swap(p.slots[i],p.slots[i-1]); apply(p); }
            if(Button(id+8,"DOWN",1086,y+38,76)&&i+1<PianoRack::SLOTS) { auto p=rack; std::swap(p.slots[i],p.slots[i+1]); apply(p); }
        }
        Label("Choose a device in an empty slot. Inserts follow the existing instrument FX.",24,620,1138,DIM);
    }
    static bool ModalButton(const std::string& label,float x,float y,float w)
    { auto b=B(x,y,w,32); bool hover=g_mouse.active&&b.In(g_mouse.x,g_mouse.y); Fill(b,hover?0xFF3B506A:CONTROL); Label(label,x+10,y+9,w-20); return !g_fresh&&!g_blocked&&hover&&g_mouse.pressed; }
    static void DrawModal()
    {
        if(g_modal==NONE) return; bool input=!g_fresh&&!g_blocked;
        Fill(B(0,40,1180,610),0xDC060A12); Fill(B(240,140,700,420),PANEL); auto panel=B(240,140,700,420); Menu::DrawOutline(panel.x,panel.y,panel.w,panel.h,g_scale,TEAL); Label(g_title,260,159,660,TEAL);
        if(g_modal==PICKER)
        {
            int count=(int)g_choices.size(); auto area=B(260,195,660,300);
            if(input)
            {
                int move=0; if(Repeat(VK_UP)) --move; if(Repeat(VK_DOWN)) ++move; if(Key(VK_PRIOR)) move-=10; if(Key(VK_NEXT)) move+=10;
                g_pick=Clamp(g_pick+move,0,(std::max)(0,count-1)); if(move) { if(g_pick<g_pickScroll) g_pickScroll=g_pick; if(g_pick>=g_pickScroll+10) g_pickScroll=g_pick-9; }
                if(g_mouse.active&&area.In(g_mouse.x,g_mouse.y)&&g_mouse.wheel) g_pickScroll=Clamp(g_pickScroll+(g_mouse.wheel>0?-3:3),0,(std::max)(0,count-10));
            }
            int chosen=-1;
            for(int row=0;row<10&&row+g_pickScroll<count;++row)
            { int i=row+g_pickScroll; auto b=B(260,195+row*30.f,660,28); bool hover=g_mouse.active&&b.In(g_mouse.x,g_mouse.y); Fill(b,i==g_pick?0xFF216F72:hover?CONTROL:PANEL); Label(g_choices[i],270,202+row*30.f,640); if(input&&hover&&g_mouse.pressed) chosen=i; }
            Label(std::to_string(count)+" items / wheel, arrows, PageUp/Down",260,501,650,DIM);
            bool accept=ModalButton("SELECT",260,523,318)||(input&&Key(VK_RETURN)); bool cancel=ModalButton("CANCEL / ESC",592,523,328)||(input&&Key(VK_ESCAPE));
            if(chosen>=0||(accept&&count>0)) { int selection=chosen>=0?chosen:g_pick; auto callback=g_choose; g_modal=NONE; if(callback) callback(selection); } else if(cancel) g_modal=NONE;
        }
        else if(g_modal==TEXT)
        {
            Fill(B(260,230,660,48),CONTROL); Label(g_text+((GetTickCount()/500)%2?"_":""),270,247,640);
            Label("Type a name or number. Enter accepts; Esc cancels.",260,302,660,DIM); Label("Ctrl+A clears. Letters, digits, spaces, - and _.",260,331,660,DIM);
            if(input&&Down(VK_CONTROL)&&Key('A')) g_text.clear();
            if(input&&!Down(VK_CONTROL)&&!Down(VK_MENU))
            {
                if(Repeat(VK_BACK)&&!g_text.empty()) g_text.pop_back();
                for(int vk='A';vk<='Z';++vk) if(Repeat(vk)&&g_text.size()<64) g_text+=(char)(Down(VK_SHIFT)?vk:vk+32);
                for(int vk='0';vk<='9';++vk) if(Repeat(vk)&&g_text.size()<64) g_text+=(char)vk;
                for(int vk=VK_NUMPAD0;vk<=VK_NUMPAD9;++vk) if(Repeat(vk)&&g_text.size()<64) g_text+=(char)('0'+vk-VK_NUMPAD0);
                if(Key(VK_SPACE)&&g_text.size()<64) g_text+=' '; if(Key(VK_OEM_MINUS)&&g_text.size()<64) g_text+=Down(VK_SHIFT)?'_':'-'; if(Key(VK_SUBTRACT)&&g_text.size()<64) g_text+='-'; if(Key(VK_OEM_PERIOD)&&g_text.size()<64) g_text+='.';
            }
            bool accept=ModalButton("APPLY / ENTER",260,478,318)||(input&&Key(VK_RETURN)); bool cancel=ModalButton("CANCEL / ESC",592,478,328)||(input&&Key(VK_ESCAPE));
            if(accept) { auto callback=g_submit; auto value=g_text; g_modal=NONE; if(callback) callback(value); } else if(cancel) g_modal=NONE;
        }
        else if(g_modal==CONFIRM)
        {
            Label("Confirm this action, or go back with Escape.",260,245,660,DIM);
            bool accept=ModalButton("CONFIRM / ENTER",260,478,318)||(input&&Key(VK_RETURN)); bool cancel=ModalButton("CANCEL / ESC",592,478,328)||(input&&Key(VK_ESCAPE));
            if(accept) { auto callback=g_confirm; g_modal=NONE; if(callback) callback(); } else if(cancel) g_modal=NONE;
        }
        else if(g_modal==HELP)
        {
            const char* lines[]={"F10: open / close. Esc: close / cancel.","Tab / Shift+Tab: focus. Enter: activate / type value.","Arrows: change value. Shift: larger steps.","Ctrl+Tab: looper / samples. Ctrl+Right: next loop.","Space: play / stop; hold for gated sample preview.","R: record. Ctrl+Z: undo. Ctrl+S: save.","Ctrl+Shift+S: save as. Ctrl+O: open project.","Samples: key-samples\\ beside the DLL.","Projects: looper-projects\\. Browsing stays in-game."};
            for(int i=0;i<9;++i) Label(lines[i],260,205+i*28.f,660,DIM);
            if(ModalButton("CLOSE / ESC",260,508,660)||(input&&(Key(VK_ESCAPE)||Key(VK_RETURN)))) g_modal=NONE;
        }
        g_fresh=false;
    }
    bool IsOpen() { return g_open; }
    void Open()
    {
        if(!g_open) { Config().studio=false; Config().tombola=false; Menu::CloseMenu(); g_open=true; g_sample=false; g_modal=NONE; g_focus=0; g_drag=0; g_focusOrder.clear(); Scan(g_samples,SampleEditorFolder(),L".wav"); }
        Menu::SetOverlayMouse(true);
    }
    void OpenSampleEditor() { Open(); Page(true); }
    void Close() { Hide(); }
    void Shutdown() { Hide(); if(g_job) { WaitForSingleObject(g_job,INFINITE); PollJob(); } }
    void Tick(bool inMatch)
    {
        (void)inMatch; PollJob(); if(Front()&&Key(VK_F10)) { if(g_open) Hide(); else Open(); }
        if(!g_open) return; if(Menu::IsOpen()) { Hide(); return; }
        Menu::SetOverlayMouse(true); bool front=Front(); if(!front&&g_previewActive) { SampleEditorPreview(false); g_previewActive=false; g_audition=false; }
        float w=(float)Menu::ScreenWidth(),h=(float)Menu::ScreenHeight(); if(w<320||h<240) return;
        g_scale=(std::min)(w/1204.f,h/704.f); g_x=(w-1180*g_scale)*0.5f; g_y=(h-680*g_scale)*0.5f;
        g_mouse=Menu::Mouse(); if(!front) g_mouse=Menu::MouseState(); if(!g_mouse.down) g_drag=0; g_blocked=!front;
        bool ctrl=Down(VK_CONTROL),shift=Down(VK_SHIFT);
        if(front&&g_modal==NONE&&!g_busy)
        {
            if(ctrl&&Key('S')) { if(shift) SaveAs(false); else Save(); } else if(ctrl&&Key('O')) OpenProject(); else if(ctrl&&Key(VK_TAB)) Page(!g_sample);
            else if(ctrl&&Key(VK_RIGHT)) LoopNextSection(); else if(ctrl&&Key('Z')) LoopUndo(); else if(Key(VK_ESCAPE)) { Hide(); return; }
            else if(Key(VK_SPACE)) { if(g_sample) { SampleEditorPreview(true); g_previewActive=true; g_audition=true; } else LoopPlayStop(); } else if(!ctrl&&Key('R')&&!g_sample) LoopRecord();
            if(!ctrl&&Key(VK_TAB)&&!g_focusOrder.empty()) { auto it=std::find(g_focusOrder.begin(),g_focusOrder.end(),g_focus); int i=it==g_focusOrder.end()?(shift?0:-1):(int)(it-g_focusOrder.begin()); g_focus=g_focusOrder[(i+(shift?-1:1)+(int)g_focusOrder.size())%g_focusOrder.size()]; }
            // List navigation also reaches rows beyond the currently visible page.
            if(!ctrl&&((g_focus>=1000&&g_focus<1032)||(g_focus>=2000&&g_focus<2064)||(g_focus>=5000&&g_focus<9096)))
            {
                int move=0; if(Repeat(VK_UP)) --move; if(Repeat(VK_DOWN)) ++move; if(Key(VK_PRIOR)) move-=8; if(Key(VK_NEXT)) move+=8;
                if(move)
                {
                    int base=g_focus>=5000?5000:g_focus>=2000?2000:1000;
                    int count=base==5000?(int)g_samples.size():base==2000?LoopTrackCount():LoopSectionCount(); int visible=base==5000?12:base==2000?4:8;
                    int selected=Clamp(g_focus-base+move,0,(std::max)(0,count-1)); int& scroll=base==5000?g_sampleScroll:base==2000?g_trackScroll:g_sectionScroll;
                    if(selected<scroll) scroll=selected; if(selected>=scroll+visible) scroll=selected-visible+1;
                    if(base==5000) g_sampleFile=selected; else if(base==2000) g_track=selected; else g_selectedSection=selected;
                    g_focus=base+selected;
                }
            }
        }
        if(g_audition&&!Down(VK_SPACE)) { if(!SampleEditorInfo().oneShot) { SampleEditorPreview(false); g_previewActive=false; } g_audition=false; }
        g_focusOrder.clear(); Fill(B(0,0,1180,680),BG); auto panel=B(0,0,1180,680); Menu::DrawOutline(panel.x,panel.y,panel.w,panel.h,g_scale,0xFF3C526C);
        if(Button(1,"LOOPER",14,12,160,!g_sample)) Page(false); if(Button(2,"SAMPLE STUDIO",186,12,220,g_sample)) Page(true);
        if(Button(3,"OPEN",420,12,108)) OpenProject(); if(Button(4,"SAVE",540,12,108)) Save(); if(Button(5,"SAVE AS",660,12,140)) SaveAs(false);
        if(Button(6,"HELP",814,12,108)) { g_title="IN-GAME PIANO STUDIO"; g_modal=HELP; g_fresh=true; } if(Button(7,"CLOSE / F10",936,12,226,false,true)) { Hide(); return; }
        const char* states[]={"EMPTY","ARMED","RECORDING","PLAYING","OVERDUB","STOPPED"}; auto t=GetTransport(); Label(LoopSectionName(LoopActiveSection())+" / "+states[Clamp(t.loopState,0,5)]+" / "+std::to_string(Config().bpm)+" BPM",16,53,1148,DIM);
        if(g_sample) SamplePage(); else if(g_rackPage) RackPage(); else LoopPage(); Label(g_busy?"Working on audio/project... playback continues.":g_sample&&g_bindingStatus?KeySampleStatus():g_notice,16,655,1148,g_busy?ORANGE:DIM); g_blocked=g_blocked||g_busy; DrawModal();
    }
} }
