// Exercise the actual overlay widgets/backend with deterministic frame input.
#define PIANO_ENGINE_TEST
#define PIANO_OVERLAY_INPUT_TEST
#include "../piano.cpp"
#include "../pianoloopgui.cpp"
#include <cassert>
#include <iostream>
namespace Piano { void Draw(bool) {} namespace Studio { void Tick(bool) {} } }
namespace Menu {
    static bool pressed[256]={},down[256]={},open=true,overlay=false;
    static int width=1280,height=720,draws=0;
    static MouseState mouse;
    bool IsOpen(){return open;} void CloseMenu(){open=false;}
    bool KeyPressed(int vk){return pressed[vk];} bool KeyDown(int vk){return down[vk];}
    void SetOverlayMouse(bool on){overlay=on;} MouseState Mouse(){return mouse;}
    int ScreenWidth(){return width;} int ScreenHeight(){return height;}
    void DrawRect(float,float,float,float,D3DCOLOR){++draws;}
    void DrawOutline(float,float,float,float,float,D3DCOLOR){++draws;}
    void DrawLine(float,float,float,float,float,D3DCOLOR){++draws;}
    void DrawUiString(const std::string&,float,float,D3DCOLOR,float){++draws;}
}
static void Frame(int key=0,bool ctrl=false,bool shift=false)
{
    std::fill(std::begin(Menu::pressed),std::end(Menu::pressed),false);
    std::fill(std::begin(Menu::down),std::end(Menu::down),false);
    if(key) Menu::pressed[key]=Menu::down[key]=true; Menu::down[VK_CONTROL]=ctrl; Menu::down[VK_SHIFT]=shift;
    Piano::LoopGui::Tick(false); Menu::mouse.pressed=false; Menu::mouse.wheel=0;
}
static void Click(float x,float y)
{
    using namespace Piano::LoopGui; Menu::mouse={}; Menu::mouse.active=true; Menu::mouse.down=Menu::mouse.pressed=true;
    Menu::mouse.x=g_x+x*g_scale; Menu::mouse.y=g_y+y*g_scale; Frame(); Menu::mouse.down=false; Frame();
}
static void FinishJob()
{ using namespace Piano::LoopGui; assert(g_job); assert(WaitForSingleObject(g_job,10000)==WAIT_OBJECT_0); Frame(); assert(!g_busy&&!g_job); }
int main()
{
    using namespace Piano; Init(); g_cfg.volume=0; g_cfg.studio=true;
    auto source=SampleEditorFolder()+L"overlay-regression.wav";
    std::vector<int16_t> pcm(44100*2); for(int i=0;i<44100;++i) pcm[i*2]=pcm[i*2+1]=(int16_t)(12000*sin(i*6.283185307*220/44100));
    assert(WriteWav(source,pcm.data(),44100)); assert(SampleEditorLoad(source));
    LoopGui::OpenSampleEditor(); assert(LoopGui::IsOpen()&&Menu::overlay&&!Menu::open&&!g_cfg.studio); Frame(); assert(Menu::draws>100);
    using namespace Piano::LoopGui;
    // Mouse trim, numeric keyboard editing, and one-shot selection.
    Menu::mouse={}; Menu::mouse.active=true; Menu::mouse.down=Menu::mouse.pressed=true; Menu::mouse.x=g_x+1150*g_scale; Menu::mouse.y=g_y+180*g_scale; Frame();
    Menu::mouse.x=g_x+733*g_scale; Frame(); Menu::mouse.down=false; Frame(); assert(SampleEditorInfo().end>21000&&SampleEditorInfo().end<23000);
    Click(404,410); Frame(VK_RIGHT); assert(SampleEditorInfo().pitch==1);
    Frame(VK_RETURN); assert(g_modal==TEXT); Frame('A',true); assert(g_text.empty()); Frame('2'); Frame('4'); Frame(VK_RETURN); assert(g_modal==NONE&&SampleEditorInfo().pitch==24);
    Click(1000,330); assert(SampleEditorInfo().oneShot); Click(1000,330); assert(!SampleEditorInfo().oneShot);
    g_cfg.sampleKey=65; Click(610,577); assert(g_keySamples.keys[65].sample&&!g_keySamples.keys[65].oneShot);
    Click(820,577); assert(g_sampleBinding); LiveNote(66,100,true); assert(!g_sampleBinding&&g_keySamples.keys[66].sample);
    // The effect picker is modal and must not also trigger widgets beneath it.
    Click(500,466); assert(g_modal==PICKER);
    Menu::mouse.x=g_x+500*g_scale; Menu::mouse.y=g_y+300*g_scale; Menu::mouse.wheel=-120; Frame(); int scrolled=g_pickScroll; assert(scrolled>0); Frame(); assert(g_pickScroll==scrolled);
    Frame(VK_DOWN); Frame(VK_RETURN); assert(g_modal==NONE&&SampleEditorInfo().effect==1);
    Click(700,520); assert(g_busy); Close(); assert(!LoopGui::IsOpen()); FinishJob(); assert(SampleEditorInfo().effect==0);
    assert(std::filesystem::file_size(source)==44+pcm.size()*2);
    // Save and open use in-game text/list/confirmation panels, including async load.
    LoopGui::Open(); Frame(); Frame('S',true,true); assert(g_modal==TEXT); g_text="overlay-regression"; Frame(VK_RETURN);
    if(g_modal==CONFIRM) Frame(VK_RETURN); FinishJob(); assert(std::filesystem::exists(g_projectPath));
    Frame('O',true); assert(g_modal==PICKER); for(int i=0;i<(int)g_projects.size();++i) if(g_projects[i].path==g_projectPath) g_pick=i;
    Frame(VK_RETURN); assert(g_modal==CONFIRM); Frame(VK_RETURN); FinishJob();
    Frame(VK_TAB,true); assert(g_sample); Frame(VK_TAB); assert(g_focus!=0);
    int pitch=SampleEditorInfo().pitch; g_focus=313; Frame(VK_RIGHT,true); assert(SampleEditorInfo().pitch==pitch); // shortcut must not edit a slider
    Frame(VK_F10); assert(!LoopGui::IsOpen()&&!Menu::overlay); Frame(VK_F10); assert(LoopGui::IsOpen());
    Menu::width=640; Menu::height=480; Frame(); auto panel=B(0,0,1180,680); assert(panel.x>=0&&panel.y>=0&&panel.x+panel.w<=640.1&&panel.y+panel.h<=480.1);
    Menu::width=1280; Menu::height=720; Page(false); Frame(); Click(920,315); assert(g_rackPage&&g_rackTarget==-1);
    Click(120,220); assert(g_modal==PICKER); g_pick=PianoRack::DRIVE; Frame(VK_RETURN); assert(InstrumentRack().slots[0].type==PianoRack::DRIVE);
    Click(340,203); assert(InstrumentRack().slots[0].bypass==1);
    Click(120,320); assert(g_modal==PICKER); g_pick=PianoRack::FILTER; Frame(VK_RETURN);
    Click(1120,238); assert(InstrumentRack().slots[0].type==PianoRack::FILTER&&InstrumentRack().slots[1].type==PianoRack::DRIVE);
    Click(340,347); assert(InstrumentRack().slots[1].type==0);
    Menu::open=true; Frame(); assert(!LoopGui::IsOpen()); Piano::Shutdown();
    std::cout<<"In-game overlay: mouse trim, keyboard values, modal FX, binding, async bake/save/load, focus, shortcut isolation and viewport scaling passed\n";
}
