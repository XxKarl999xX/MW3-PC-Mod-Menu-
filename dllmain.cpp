#include "pch.h"
#include "hooks.h"
#include "log.h"
#include "features.h"
#include "menu.h"
#include "sounds.h"
#include "music.h"
#include "piano.h"
#include "gamepad.h"
#include "memory.h"

// The folders people drop their own files into, next to the DLL.
static void CreateUserFolders(HMODULE hSelf)
{
    char path[MAX_PATH]{};
    GetModuleFileNameA(hSelf, path, MAX_PATH);
    char* slash = strrchr(path, '\\');
    if (!slash) return;
    slash[1] = 0;
    const char* folders[] = { "sounds", "death-sounds", "hit-sounds", "backgrounds", "music", "profiles", "soundfonts", "piano-songs", "piano-samples", "maps", "ko-samples", "key-samples" };
    for (const char* f : folders)
    {
        char full[MAX_PATH]{};
        strcpy_s(full, path);
        strcat_s(full, f);
        CreateDirectoryA(full, nullptr);       // does nothing if it is already there
    }
}

DWORD WINAPI MainThread(LPVOID lpParam)
{
    HMODULE hSelf = (HMODULE)lpParam;
    Log::Init(hSelf);

    char exe[MAX_PATH]{};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    const char* exeName = strrchr(exe, '\\');
    exeName = exeName ? exeName + 1 : exe;
    Log::Write("Injected into: %s", exeName);

    // Single player / Spec Ops only. Never run inside the multiplayer game.
    if (_stricmp(exeName, "iw5sp.exe") != 0)
    {
        Log::Write("This is not iw5sp.exe - the menu does not load here.");
        MessageBoxA(NULL, "This menu only works in iw5sp.exe (MW3 single player / Spec Ops).",
                    "MW3 Mod Menu", MB_OK | MB_ICONWARNING | MB_TOPMOST);
        FreeLibraryAndExitThread(hSelf, 0);
        return 0;
    }
    if (!Mem::GameVersionOk())
        Log::Write("WARNING: this iw5sp.exe is a different version than the menu was made for (Steam). "
                   "Options that cannot find their place in the game switch themselves off; some may not work.");
    CreateUserFolders(hSelf);

    // Build the menu options (features.cpp) before the menu starts drawing
    Features::Register();

    if (!Hooks::Init())
    {
        Log::Write("Hooks::Init FAILED — see lines above.");
        MessageBoxA(NULL, "Hook failed. Check mw3menu_log.txt next to the DLL.",
                    "MW3 Mod Menu", MB_OK | MB_ICONWARNING | MB_TOPMOST);
        FreeLibraryAndExitThread(hSelf, 0);
        return 0;
    }

    // Wait until the user holds END or picks Settings > Unload Menu
    while (!(GetAsyncKeyState(VK_END) & 0x8000) && !Menu::UnloadRequested())
        Sleep(50);

    Log::Write("Unloading...");
    Menu::RequestUnload();          // stops the menu drawing / running options
    Sleep(100);                     // let the current frame finish
    Piano::Shutdown();              // let go of the piano, stop its sound thread
    Music::Shutdown();              // stop our music thread
    Sounds::Shutdown();             // stop the sound thread before the DLL goes away
    Gamepad::Shutdown();            // let go of every key the controller holds, stop rumble
    Menu::ReleaseInput();           // give the game window / mouse back before the hooks go
    Hooks::Cleanup();
    Log::Write("Unloaded. You can rebuild and inject again now.");
    FreeLibraryAndExitThread(hSelf, 0);
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD dwReason, LPVOID)
{
    if (dwReason == DLL_PROCESS_ATTACH)
    {
        DisableThreadLibraryCalls(hModule);
        HANDLE h = CreateThread(NULL, 0, MainThread, hModule, 0, NULL);
        if (h) CloseHandle(h);
    }
    return TRUE;
}
