// Simple DLL injector: loads mw3menu.dll into the running iw5sp.exe.
// Built as a separate 32-bit program (injector.exe), next to mw3menu.dll.
// Usage: start the game, wait for the main menu, then run injector.exe.

#include <Windows.h>
#include <TlHelp32.h>
#include <stdio.h>
#include <string.h>

static DWORD FindProcess(const wchar_t* name)
{
    DWORD pid = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;

    PROCESSENTRY32W pe{ sizeof(pe) };
    if (Process32FirstW(snap, &pe))
    {
        do {
            if (_wcsicmp(pe.szExeFile, name) == 0) { pid = pe.th32ProcessID; break; }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return pid;
}

static bool Inject(DWORD pid, const char* dllPath)
{
    HANDLE hProc = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!hProc)
    {
        printf("[!] Could not open the game (error %lu).\n"
               "    If the game runs as administrator, run the injector as administrator too.\n", GetLastError());
        return false;
    }

    size_t pathLen = strlen(dllPath) + 1;
    LPVOID remote  = VirtualAllocEx(hProc, nullptr, pathLen, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) { printf("[!] VirtualAllocEx failed (error %lu)\n", GetLastError()); CloseHandle(hProc); return false; }

    if (!WriteProcessMemory(hProc, remote, dllPath, pathLen, nullptr))
    {
        printf("[!] WriteProcessMemory failed (error %lu)\n", GetLastError());
        VirtualFreeEx(hProc, remote, 0, MEM_RELEASE); CloseHandle(hProc);
        return false;
    }

    // kernel32.dll sits at the same address in every 32-bit program, so our
    // own LoadLibraryA address is also right inside the game.
    FARPROC pLL    = GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryA");
    HANDLE hThread = CreateRemoteThread(hProc, nullptr, 0, (LPTHREAD_START_ROUTINE)pLL, remote, 0, nullptr);
    if (!hThread)
    {
        printf("[!] CreateRemoteThread failed (error %lu)\n", GetLastError());
        VirtualFreeEx(hProc, remote, 0, MEM_RELEASE); CloseHandle(hProc);
        return false;
    }

    WaitForSingleObject(hThread, 10000);
    DWORD loaded = 0;                               // what LoadLibraryA returned inside the game
    GetExitCodeThread(hThread, &loaded);
    CloseHandle(hThread);
    VirtualFreeEx(hProc, remote, 0, MEM_RELEASE);
    CloseHandle(hProc);

    if (!loaded || loaded == STILL_ACTIVE)
    {
        printf("[!] The game did not load the DLL.\n"
               "    Is it the 32-bit Release build? Is an antivirus blocking it?\n");
        return false;
    }
    return true;
}

int main()
{
    printf("=== MW3 Mod Menu Injector ===\n");

    // mw3menu.dll is expected in the same folder as this injector.exe,
    // no matter from where the injector was started.
    char dllPath[MAX_PATH]{};
    GetModuleFileNameA(nullptr, dllPath, MAX_PATH);
    char* slash = strrchr(dllPath, '\\');
    if (slash) slash[1] = 0; else dllPath[0] = 0;
    strcat_s(dllPath, "mw3menu.dll");

    if (GetFileAttributesA(dllPath) == INVALID_FILE_ATTRIBUTES)
    {
        printf("[!] mw3menu.dll was not found next to injector.exe:\n    %s\n"
               "    Build the solution (Release | Win32) first.\n", dllPath);
        printf("Press ENTER to exit.\n"); getchar();
        return 1;
    }

    printf("Looking for iw5sp.exe ...\n");
    DWORD pid = FindProcess(L"iw5sp.exe");          // single player / Spec Ops only, never the multiplayer exe
    if (!pid)
    {
        printf("[!] iw5sp.exe is not running. Start MW3 single player / Spec Ops first,\n"
               "    wait for the main menu, then run this again.\n");
        printf("Press ENTER to exit.\n"); getchar();
        return 1;
    }
    printf("[+] Found the game (process %lu)\n", pid);
    printf("[*] Injecting: %s\n", dllPath);

    if (Inject(pid, dllPath))
        printf("[+] Done!\n"
               "    Press INSERT (or F8) in the game to open the menu.\n"
               "    Hold END to unload it again.\n");
    else
        printf("[!] Injection failed.\n");

    printf("Press ENTER to exit.\n");
    getchar();
    return 0;
}
