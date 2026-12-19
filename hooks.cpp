// D3D9 hooks using MinHook (inline / detour hooks).
//
// Why not vtable patching?  Patching a vtable slot only affects objects that
// use THAT vtable. The game's device may use a different copy (overlays like
// Steam / Discord / RTSS often swap in their own). An inline hook patches the
// first bytes of the actual Present / EndScene function code, so EVERY caller
// goes through us no matter which vtable they use.
//
// How we find the functions: create a throwaway D3D9 device on a hidden
// window, read its vtable to get the function addresses, then release it.

#include "pch.h"
#include "hooks.h"
#include "menu.h"
#include "chams.h"
#include "log.h"
#include "minhook/include/MinHook.h"

namespace Hooks
{
    IDirect3DDevice9* g_pDevice = nullptr;

    using tPresent  = HRESULT(__stdcall*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
    using tEndScene = HRESULT(__stdcall*)(IDirect3DDevice9*);
    using tReset    = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);

    static tPresent  oPresent  = nullptr;
    static tEndScene oEndScene = nullptr;
    static tReset    oReset    = nullptr;

    static void* g_addrPresent  = nullptr;
    static void* g_addrEndScene = nullptr;
    static void* g_addrReset    = nullptr;
    static void* g_addrDraw     = nullptr;
    static Chams::tDraw oDraw   = nullptr;
    static void* g_addrSetTex   = nullptr;
    using tSetTexture = HRESULT(__stdcall*)(IDirect3DDevice9*, DWORD, IDirect3DBaseTexture9*);
    static tSetTexture oSetTexture = nullptr;

    static volatile DWORD g_lastPresentTick = 0;
    static volatile LONG  g_presentCount    = 0;
    static volatile LONG  g_endSceneCount   = 0;
    static volatile LONG  g_insideHooks     = 0;   // for safe eject

    // ---------------------------------------------------------------
    // Draw our overlay onto the back buffer. Called from Present, where the
    // game has finished its frame, so we must open our own scene.
    static void DrawOverlayInPresent(IDirect3DDevice9* dev)
    {
        IDirect3DSurface9* backBuf = nullptr;
        IDirect3DSurface9* oldRT   = nullptr;
        D3DVIEWPORT9       oldVP{};

        if (FAILED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backBuf)) || !backBuf)
            return;

        dev->GetRenderTarget(0, &oldRT);
        dev->GetViewport(&oldVP);

        D3DSURFACE_DESC desc{};
        backBuf->GetDesc(&desc);
        D3DVIEWPORT9 vp{ 0, 0, desc.Width, desc.Height, 0.f, 1.f };

        dev->SetRenderTarget(0, backBuf);
        dev->SetViewport(&vp);

        if (SUCCEEDED(dev->BeginScene()))
        {
            Menu::Render(dev);
            oEndScene(dev);   // call the ORIGINAL, not our hook
        }

        if (oldRT) { dev->SetRenderTarget(0, oldRT); oldRT->Release(); }
        dev->SetViewport(&oldVP);
        backBuf->Release();
    }

    // ---------------------------------------------------------------
    static HRESULT __stdcall hkPresent(IDirect3DDevice9* dev, const RECT* a, const RECT* b,
                                       HWND c, const RGNDATA* d)
    {
        InterlockedIncrement(&g_insideHooks);
        if (InterlockedIncrement(&g_presentCount) == 1)
            Log::Write("hkPresent FIRED for the first time (device 0x%p)", dev);

        g_pDevice = dev;
        g_lastPresentTick = GetTickCount();
        DrawOverlayInPresent(dev);

        HRESULT hr = oPresent(dev, a, b, c, d);
        InterlockedDecrement(&g_insideHooks);
        return hr;
    }

    // Fallback only: if Present never fires (game presents via a swap chain),
    // draw from EndScene instead.
    static HRESULT __stdcall hkEndScene(IDirect3DDevice9* dev)
    {
        InterlockedIncrement(&g_insideHooks);
        if (InterlockedIncrement(&g_endSceneCount) == 1)
            Log::Write("hkEndScene FIRED for the first time (device 0x%p)", dev);

        if (GetTickCount() - g_lastPresentTick > 1000)   // Present not active
        {
            g_pDevice = dev;
            Menu::Render(dev);
        }

        HRESULT hr = oEndScene(dev);
        InterlockedDecrement(&g_insideHooks);
        return hr;
    }

    static HRESULT __stdcall hkReset(IDirect3DDevice9* dev, D3DPRESENT_PARAMETERS* pp)
    {
        InterlockedIncrement(&g_insideHooks);
        Log::Write("hkReset called");
        Menu::OnReset();
        Chams::OnDeviceReset();
        HRESULT hr = oReset(dev, pp);
        InterlockedDecrement(&g_insideHooks);
        return hr;
    }

    // Every model piece the game draws passes through here (see chams.h)
    static HRESULT __stdcall hkDrawIndexed(IDirect3DDevice9* dev, D3DPRIMITIVETYPE type, INT baseVertex,
                                           UINT minIndex, UINT numVerts, UINT startIndex, UINT primCount)
    {
        InterlockedIncrement(&g_insideHooks);
        HRESULT hr;
        int lobby = Menu::LobbyCheck(dev, primCount, "indexed");     // the game's menu video? (menu.cpp)
        if (lobby == 3) hr = S_OK;                                   // the game's menu smoke: left out
        else if (lobby)
        {
            hr = lobby == 1 ? oDraw(dev, type, baseVertex, minIndex, numVerts, startIndex, primCount) : S_OK;
            Menu::LobbyDraw(dev);
        }
        else hr = Chams::OnDraw(oDraw, dev, type, baseVertex, minIndex, numVerts, startIndex, primCount);
        InterlockedDecrement(&g_insideHooks);
        return hr;
    }

    // Plain DrawPrimitive: only used to find the game's menu video (menu.cpp)
    using tDrawPrim = HRESULT(__stdcall*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT);
    static tDrawPrim oDrawPrim = nullptr;
    static void* g_addrDrawPrim = nullptr;
    static HRESULT __stdcall hkDrawPrim(IDirect3DDevice9* dev, D3DPRIMITIVETYPE type, UINT startVertex, UINT primCount)
    {
        InterlockedIncrement(&g_insideHooks);
        HRESULT hr;
        int lobby = Menu::LobbyCheck(dev, primCount, "plain");
        if (lobby == 3) hr = S_OK;
        else if (lobby)
        {
            hr = lobby == 1 ? oDrawPrim(dev, type, startVertex, primCount) : S_OK;
            Menu::LobbyDraw(dev);
        }
        else hr = oDrawPrim(dev, type, startVertex, primCount);
        InterlockedDecrement(&g_insideHooks);
        return hr;
    }

    // The game plugs a texture into a slot (chams.h uses this to tell which draw uses which texture)
    static HRESULT __stdcall hkSetTexture(IDirect3DDevice9* dev, DWORD stage, IDirect3DBaseTexture9* tex)
    {
        Chams::OnSetTexture(stage, tex);
        return oSetTexture(dev, stage, tex);
    }

    // ---------------------------------------------------------------
    // Build a throwaway device and read Present/EndScene/Reset addresses.
    static bool GetD3D9Functions()
    {
        IDirect3D9* d3d = Direct3DCreate9(D3D_SDK_VERSION);
        if (!d3d) { Log::Write("Direct3DCreate9 failed"); return false; }

        WNDCLASSEXA wc{ sizeof(wc) };
        wc.lpfnWndProc   = DefWindowProcA;
        wc.hInstance     = GetModuleHandleA(nullptr);
        wc.lpszClassName = "mw3menu_dummy";
        RegisterClassExA(&wc);
        HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "", WS_OVERLAPPEDWINDOW,
                                    0, 0, 100, 100, nullptr, nullptr, wc.hInstance, nullptr);

        D3DPRESENT_PARAMETERS pp{};
        pp.Windowed         = TRUE;
        pp.SwapEffect       = D3DSWAPEFFECT_DISCARD;
        pp.BackBufferFormat = D3DFMT_UNKNOWN;
        pp.hDeviceWindow    = hwnd;

        IDirect3DDevice9* dev = nullptr;
        HRESULT hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
                                       D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_DISABLE_DRIVER_MANAGEMENT,
                                       &pp, &dev);
        Log::Write("Dummy HAL device: hr=0x%08X", (unsigned)hr);

        if (FAILED(hr) || !dev)
        {
            hr = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_NULLREF, hwnd,
                                   D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
            Log::Write("Dummy NULLREF device: hr=0x%08X", (unsigned)hr);
        }

        bool ok = false;
        if (SUCCEEDED(hr) && dev)
        {
            void** vt = *reinterpret_cast<void***>(dev);
            g_addrReset    = vt[IDX_RESET];
            g_addrPresent  = vt[IDX_PRESENT];
            g_addrEndScene = vt[IDX_ENDSCENE];
            g_addrDraw     = vt[IDX_DRAWINDEXED];
            g_addrSetTex   = vt[IDX_SETTEXTURE];
            g_addrDrawPrim = vt[81];             // DrawPrimitive
            Log::Write("vtable=0x%p  Reset=0x%p  Present=0x%p  EndScene=0x%p",
                       vt, g_addrReset, g_addrPresent, g_addrEndScene);
            dev->Release();
            ok = true;
        }

        d3d->Release();
        if (hwnd) DestroyWindow(hwnd);
        UnregisterClassA(wc.lpszClassName, wc.hInstance);
        return ok;
    }

    static void LogModuleFor(const char* label, void* addr)
    {
        HMODULE mod = nullptr;
        char path[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)addr, &mod) && mod)
            GetModuleFileNameA(mod, path, MAX_PATH);
        else
            strcpy_s(path, "(not inside any module — heap/overlay code)");
        Log::Write("  %s lives in: %s", label, path);
    }

    // ---------------------------------------------------------------
    bool Init()
    {
        // Wait for the game's d3d9.dll to be loaded
        for (int i = 0; i < 100 && !GetModuleHandleA("d3d9.dll"); ++i) Sleep(100);

        HMODULE d3d9 = GetModuleHandleA("d3d9.dll");
        if (!d3d9) { Log::Write("d3d9.dll never loaded — is this the right process?"); return false; }

        char path[MAX_PATH]{};
        GetModuleFileNameA(d3d9, path, MAX_PATH);
        Log::Write("d3d9.dll loaded from: %s", path);

        if (!GetD3D9Functions()) return false;
        LogModuleFor("Present ", g_addrPresent);
        LogModuleFor("EndScene", g_addrEndScene);

        MH_STATUS s = MH_Initialize();
        Log::Write("MH_Initialize: %s", MH_StatusToString(s));
        if (s != MH_OK) return false;

        s = MH_CreateHook(g_addrPresent,  reinterpret_cast<LPVOID>(&hkPresent),  reinterpret_cast<void**>(&oPresent));
        Log::Write("Hook Present:  %s", MH_StatusToString(s));
        s = MH_CreateHook(g_addrEndScene, reinterpret_cast<LPVOID>(&hkEndScene), reinterpret_cast<void**>(&oEndScene));
        Log::Write("Hook EndScene: %s", MH_StatusToString(s));
        s = MH_CreateHook(g_addrReset,    reinterpret_cast<LPVOID>(&hkReset),    reinterpret_cast<void**>(&oReset));
        Log::Write("Hook Reset:    %s", MH_StatusToString(s));
        s = MH_CreateHook(g_addrDraw,     reinterpret_cast<LPVOID>(&hkDrawIndexed), reinterpret_cast<void**>(&oDraw));
        Log::Write("Hook Draw:     %s", MH_StatusToString(s));
        s = MH_CreateHook(g_addrSetTex,   reinterpret_cast<LPVOID>(&hkSetTexture), reinterpret_cast<void**>(&oSetTexture));
        Log::Write("Hook SetTexture: %s", MH_StatusToString(s));
        s = MH_CreateHook(g_addrDrawPrim, reinterpret_cast<LPVOID>(&hkDrawPrim), reinterpret_cast<void**>(&oDrawPrim));
        Log::Write("Hook DrawPrimitive: %s", MH_StatusToString(s));

        s = MH_EnableHook(MH_ALL_HOOKS);
        Log::Write("MH_EnableHook: %s", MH_StatusToString(s));
        if (s != MH_OK) return false;

        Log::Write("Hooks active. Waiting for the game to render a frame...");

        // Report after a few seconds whether anything actually fired
        Sleep(3000);
        Log::Write("After 3s: Present fired %ld times, EndScene fired %ld times",
                   g_presentCount, g_endSceneCount);
        return true;
    }

    void Cleanup()
    {
        Chams::Stop();
        MH_DisableHook(MH_ALL_HOOKS);
        // Let any frame currently inside our hooks finish before unloading
        for (int i = 0; i < 50 && g_insideHooks > 0; ++i) Sleep(20);
        Sleep(100);
        Chams::Shutdown();              // release the outline's hidden pictures
        MH_Uninitialize();
        Log::Write("Hooks removed, ejecting.");
        g_pDevice = nullptr;
    }
}
