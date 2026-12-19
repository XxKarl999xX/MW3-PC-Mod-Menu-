// Standalone QA host for the same D3D9 overlay used by the injected DLL.
// --render exports the render target without displaying/controlling a window.
#define PIANO_ENGINE_TEST
#define PIANO_OVERLAY_INPUT_TEST
#include "../piano.cpp"
#include "../menu.cpp"
#include "../pianoloopgui.cpp"
#include <cassert>
namespace Piano { void Draw(bool) {} namespace Studio { void Tick(bool) {} } }
static bool running=true;
static LRESULT CALLBACK PreviewProc(HWND h,UINT m,WPARAM w,LPARAM l)
{ if(m==WM_CLOSE) { running=false; return 0; } return DefWindowProcW(h,m,w,l); }
static void SaveFrame(IDirect3DDevice9* dev,const std::filesystem::path& path)
{
    IDirect3DSurface9 *target=nullptr,*copy=nullptr; assert(SUCCEEDED(dev->GetRenderTarget(0,&target)));
    D3DSURFACE_DESC desc{}; target->GetDesc(&desc); assert(SUCCEEDED(dev->CreateOffscreenPlainSurface(desc.Width,desc.Height,desc.Format,D3DPOOL_SYSTEMMEM,&copy,nullptr)));
    assert(SUCCEEDED(dev->GetRenderTargetData(target,copy))); D3DLOCKED_RECT locked{}; assert(SUCCEEDED(copy->LockRect(&locked,nullptr,D3DLOCK_READONLY)));
    BITMAPFILEHEADER file{}; BITMAPINFOHEADER info{}; info.biSize=sizeof(info); info.biWidth=desc.Width; info.biHeight=-(int)desc.Height; info.biPlanes=1; info.biBitCount=32; info.biCompression=BI_RGB;
    file.bfType=0x4D42; file.bfOffBits=sizeof(file)+sizeof(info); file.bfSize=file.bfOffBits+desc.Width*desc.Height*4;
    std::ofstream out(path,std::ios::binary); out.write((char*)&file,sizeof(file)); out.write((char*)&info,sizeof(info));
    for(unsigned y=0;y<desc.Height;++y) out.write((char*)locked.pBits+y*locked.Pitch,desc.Width*4);
    copy->UnlockRect(); copy->Release(); target->Release();
}
int WINAPI WinMain(HINSTANCE instance,HINSTANCE,LPSTR args,int)
{
    bool render=strstr(args,"--render")!=nullptr; using namespace Piano; Init(); g_cfg.volume=0; g_cfg.loopWaitNote=false;
    auto track=[](int i,int voice) { EnsureRig(i); g_cfg.engine=1; g_cfg.voice=voice; PrepareRig(i); SnapshotRig(i); };
    track(0,1); track(1,13); g_loopLayers=2; g_loopLen=8; g_loopState=LOOP_STOPPED;
    for(int beat=0;beat<8;++beat) { g_loop.push_back({(double)beat,EV_ON,(uint8_t)(60+(beat%4)*2),100,0}); g_loop.push_back({beat+0.35,EV_OFF,(uint8_t)(60+(beat%4)*2),0,0}); }
    g_sections[0].name="Verse"; LoopAddSection(); track(0,6); g_loopLayers=1; g_loopLen=8; g_loopState=LOOP_STOPPED; g_loop={{0,EV_ON,60,100,0},{6,EV_OFF,60,0,0}}; g_sections[1].name="Chorus"; LoopSelectSection(0,true);
    std::vector<int16_t> sample(44100*2); for(int i=0;i<44100;++i) sample[i*2]=sample[i*2+1]=(int16_t)(18000*sin(i*6.283185307*261.625/44100)*exp(-i/18000.0));
    auto file=SampleEditorFolder()+L"overlay-preview.wav"; WriteWav(file,sample.data(),44100); SampleEditorLoad(file);
    auto artifacts=std::filesystem::path(DllFolder())/L".."/L"artifacts"/L"overlay"; std::filesystem::create_directories(artifacts);
    WNDCLASSW cls{}; cls.lpfnWndProc=PreviewProc; cls.hInstance=instance; cls.lpszClassName=L"PianoOverlayPreview"; RegisterClassW(&cls);
    HWND window=CreateWindowW(cls.lpszClassName,L"Piano overlay QA host",WS_OVERLAPPEDWINDOW,100,100,1280,760,nullptr,nullptr,instance,nullptr); assert(window);
    IDirect3D9* d3d=Direct3DCreate9(D3D_SDK_VERSION); assert(d3d); D3DPRESENT_PARAMETERS pp{}; pp.Windowed=TRUE; pp.SwapEffect=D3DSWAPEFFECT_DISCARD; pp.hDeviceWindow=window; pp.BackBufferWidth=1280; pp.BackBufferHeight=720; pp.BackBufferFormat=D3DFMT_X8R8G8B8;
    IDirect3DDevice9* device=nullptr; assert(SUCCEEDED(d3d->CreateDevice(D3DADAPTER_DEFAULT,D3DDEVTYPE_HAL,window,D3DCREATE_SOFTWARE_VERTEXPROCESSING,&pp,&device)));
    Menu::Layout().watermark=false; Menu::AddAlwaysTick([] {
        ProcessEvents(); { Guard sq(g_seqLock); Guard g(g_synthLock); SeqChunk(441); Transport t; t.bpm=g_cfg.bpm; t.beat=g_beat; t.loopState=g_loopState; t.loopLayers=g_loopLayers; t.loopLen=(float)g_loopLen; t.loopPos=(float)LoopPos(g_beat); Guard v(g_viewLock); g_transport=t; }
        LoopGui::Tick(false);
    });
    LoopGui::Open(); if(!render) ShowWindow(window,SW_SHOW);
    if(render) Menu::SetInputHook([] { memset(Menu::g_down,0,sizeof(Menu::g_down)); memset(Menu::g_pressed,0,sizeof(Menu::g_pressed)); });
    int frame=0; MSG msg{};
    while(running)
    {
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        device->Clear(0,nullptr,D3DCLEAR_TARGET,0xFF343B40,1,0); device->BeginScene(); Menu::Render(device); device->EndScene();
        if(render) { if(frame==1) { SaveFrame(device,artifacts/L"looper.bmp"); LoopGui::OpenSampleEditor(); } if(frame==3) { SaveFrame(device,artifacts/L"sample-studio.bmp"); LoopGui::SaveAs(false); } if(frame==5) { SaveFrame(device,artifacts/L"project-save.bmp"); LoopGui::g_modal=LoopGui::NONE; LoopGui::Page(false); LoopGui::g_rackPage=true; PianoRack::Params p; p.slots[0]={PianoRack::EQ,0,100,55,45,60}; p.slots[1]={PianoRack::DRIVE,0,40,70,100,50}; p.slots[2]={PianoRack::DELAY,0,30,20,40,100}; p.slots[3]={PianoRack::REVERB,0,35,70,55,70}; SetInstrumentRack(-1,p); } if(frame==7) {SaveFrame(device,artifacts/L"instrument-rack.bmp");running=false;} }
        device->Present(nullptr,nullptr,nullptr,nullptr); ++frame; if(!render) Sleep(10);
    }
    Menu::ReleaseInput(); Piano::Shutdown(); device->Release(); d3d->Release(); DestroyWindow(window); UnregisterClassW(cls.lpszClassName,instance); return 0;
}
