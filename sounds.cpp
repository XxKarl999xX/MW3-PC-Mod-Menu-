// =====================================================================
//  Custom shoot sound - see sounds.h
// =====================================================================

#include "pch.h"
#include "sounds.h"
#include "trace.h"
#include "esp.h"
#include "log.h"
#include "memory.h"
#include "minhook/include/MinHook.h"
#include <cctype>
#include <cstdlib>
#include <mmsystem.h>
#include <algorithm>
#pragma comment(lib, "winmm.lib")

namespace Sounds
{
    static Settings g_cfg;
    Settings& Config() { return g_cfg; }

    struct Sound
    {
        std::string       name;          // file name
        WAVEFORMATEX      fmt{};
        std::vector<char> data;          // raw samples
    };

    constexpr int VOICES = 8;
    struct Voice
    {
        HWAVEOUT          dev = nullptr;
        WAVEHDR           hdr{};
        std::vector<char> buf;
        bool              prepared = false;
        WAVEFORMATEX      fmt{};         // format the output is opened for
    };

    static std::vector<Sound> g_sounds;
    static bool   g_scanned = false;
    static std::string g_folder, g_status = "not loaded";

    static Voice  g_voices[VOICES];
    static int    g_nextVoice = 0;

    constexpr int KILL_VOICES = 4;
    static std::vector<Sound> g_killSounds;
    static Voice  g_killVoices[KILL_VOICES];
    static int    g_nextKillVoice = 0;
    static std::string g_killStatus = "not loaded";
    static volatile LONG g_pendingKill = 0;

    constexpr int HIT_VOICES = 4;
    static std::vector<Sound> g_hitSounds;
    static Voice  g_hitVoices[HIT_VOICES];
    static int    g_nextHitVoice = 0;
    static std::string g_hitStatus = "not loaded";
    static volatile LONG g_pendingHit = 0;       // sound number + 1
    static volatile LONG g_hitVolume = 80;
    static volatile DWORD g_lastShotAny = 0;     // when you last fired (any weapon)

    static CRITICAL_SECTION g_lock;
    static bool   g_lockReady = false;
    static HANDLE g_event = nullptr, g_thread = nullptr;
    static volatile LONG g_quit = 0, g_pending = 0, g_armed = 0;
    static volatile DWORD g_lastShot = 0;

    static std::string Folder(const char* name)
    {
        std::string p = Log::g_path;                // ...\mw3menu_log.txt
        size_t slash = p.find_last_of('\\');
        p = (slash == std::string::npos) ? std::string() : p.substr(0, slash + 1);
        return p + name + "\\";
    }

    // Read a .wav file: only plain PCM is accepted.
    static bool LoadWav(const std::string& path, Sound& out, std::string& why)
    {
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) { why = "cannot open"; return false; }
        std::vector<char> file;
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (size < 44 || size > 20 * 1024 * 1024) { fclose(f); why = "empty or bigger than 20 MB"; return false; }
        file.resize((size_t)size);
        size_t got = fread(file.data(), 1, (size_t)size, f);
        fclose(f);
        if (got != (size_t)size) { why = "read error"; return false; }
        if (memcmp(file.data(), "RIFF", 4) != 0 || memcmp(file.data() + 8, "WAVE", 4) != 0) { why = "not a WAV file"; return false; }

        bool haveFmt = false, haveData = false;
        size_t pos = 12;
        while (pos + 8 <= file.size())
        {
            uint32_t len; memcpy(&len, file.data() + pos + 4, 4);
            size_t body = pos + 8;
            if (body + len > file.size()) len = (uint32_t)(file.size() - body);
            if (memcmp(file.data() + pos, "fmt ", 4) == 0 && len >= 16)
            {
                uint16_t tag, channels, block, bits; uint32_t rate, bytesPerSec;
                memcpy(&tag, file.data() + body, 2);       memcpy(&channels, file.data() + body + 2, 2);
                memcpy(&rate, file.data() + body + 4, 4);  memcpy(&bytesPerSec, file.data() + body + 8, 4);
                memcpy(&block, file.data() + body + 12, 2); memcpy(&bits, file.data() + body + 14, 2);
                if (tag == 0xFFFE && len >= 26) memcpy(&tag, file.data() + body + 24, 2);     // "extensible": real type is further in
                if (tag != 1) { why = "not PCM (export as 16-bit PCM WAV)"; return false; }
                if ((bits != 8 && bits != 16) || channels < 1 || channels > 2 || rate < 8000 || rate > 192000)
                { why = "needs 8/16-bit, mono or stereo"; return false; }
                out.fmt.wFormatTag = WAVE_FORMAT_PCM; out.fmt.nChannels = channels; out.fmt.nSamplesPerSec = rate;
                out.fmt.wBitsPerSample = bits; out.fmt.nBlockAlign = (WORD)(channels * bits / 8);
                out.fmt.nAvgBytesPerSec = rate * out.fmt.nBlockAlign; out.fmt.cbSize = 0;
                haveFmt = true;
            }
            else if (memcmp(file.data() + pos, "data", 4) == 0 && !haveData)
            {
                out.data.assign(file.begin() + body, file.begin() + body + len);
                haveData = true;
            }
            pos = body + len + (len & 1);
        }
        if (!haveFmt || !haveData || out.data.empty()) { why = "no sound data"; return false; }
        out.data.resize(out.data.size() - out.data.size() % out.fmt.nBlockAlign);
        return !out.data.empty();
    }

    static void CloseVoice(Voice& v)
    {
        if (!v.dev) return;
        waveOutReset(v.dev);
        if (v.prepared) { waveOutUnprepareHeader(v.dev, &v.hdr, sizeof(WAVEHDR)); v.prepared = false; }
        waveOutClose(v.dev);
        v.dev = nullptr;
    }
    static void CloseVoices()
    {
        for (Voice& v : g_voices) CloseVoice(v);
        for (Voice& v : g_killVoices) CloseVoice(v);
        for (Voice& v : g_hitVoices) CloseVoice(v);
    }

    // Runs on our own thread: play a sound on the next copy of a group.
    // Each copy is an audio output of its own; it is re-opened when the next
    // sound has a different format (sample rate / channels / bits).
    static void PlayOn(Voice* group, int count, int& next, Sound& s, int volume)
    {
        Voice& v = group[next];
        next = (next + 1) % count;
        if (v.dev && memcmp(&v.fmt, &s.fmt, sizeof(WAVEFORMATEX)) != 0) CloseVoice(v);
        if (!v.dev)
        {
            if (waveOutOpen(&v.dev, WAVE_MAPPER, &s.fmt, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
            {
                v.dev = nullptr;
                Log::Write("[SOUND] Windows could not open an audio output for \"%s\"", s.name.c_str());
                return;
            }
            v.fmt = s.fmt;
        }

        waveOutReset(v.dev);                                   // this copy may still be playing an old sound
        if (v.prepared) { waveOutUnprepareHeader(v.dev, &v.hdr, sizeof(WAVEHDR)); v.prepared = false; }

        int vol = volume < 0 ? 0 : volume > 100 ? 100 : volume;
        v.buf = s.data;
        if (vol < 100)
        {
            if (s.fmt.wBitsPerSample == 16)
            {
                int16_t* p = (int16_t*)v.buf.data();
                for (size_t i = 0, n = v.buf.size() / 2; i < n; ++i) p[i] = (int16_t)(p[i] * vol / 100);
            }
            else
            {
                uint8_t* p = (uint8_t*)v.buf.data();           // 8-bit: silence is 128
                for (size_t i = 0; i < v.buf.size(); ++i) p[i] = (uint8_t)(128 + ((int)p[i] - 128) * vol / 100);
            }
        }
        v.hdr = WAVEHDR{};
        v.hdr.lpData = v.buf.data();
        v.hdr.dwBufferLength = (DWORD)v.buf.size();
        if (waveOutPrepareHeader(v.dev, &v.hdr, sizeof(WAVEHDR)) != MMSYSERR_NOERROR) return;
        v.prepared = true;
        waveOutWrite(v.dev, &v.hdr, sizeof(WAVEHDR));
    }

    static DWORD WINAPI Worker(LPVOID)
    {
        while (!g_quit)
        {
            WaitForSingleObject(g_event, 200);
            if (g_quit) break;
            for (;;)
            {
                LONG shot = InterlockedExchange(&g_pending, 0);
                LONG kill = InterlockedExchange(&g_pendingKill, 0);        // sound number + 1
                LONG hit  = InterlockedExchange(&g_pendingHit, 0);         // sound number + 1
                if (shot <= 0 && kill <= 0 && hit <= 0) break;
                EnterCriticalSection(&g_lock);
                int i = g_cfg.sound - 1;
                if (shot > 0 && i >= 0 && i < (int)g_sounds.size())
                    PlayOn(g_voices, VOICES, g_nextVoice, g_sounds[i], g_cfg.volume);
                if (kill > 0 && kill - 1 < (LONG)g_killSounds.size())
                    PlayOn(g_killVoices, KILL_VOICES, g_nextKillVoice, g_killSounds[kill - 1], g_cfg.killVolume);
                if (hit > 0 && hit - 1 < (LONG)g_hitSounds.size())
                    PlayOn(g_hitVoices, HIT_VOICES, g_nextHitVoice, g_hitSounds[hit - 1], (int)g_hitVolume);
                LeaveCriticalSection(&g_lock);
            }
        }
        EnterCriticalSection(&g_lock);
        CloseVoices();
        LeaveCriticalSection(&g_lock);
        return 0;
    }

    static void StartThread()
    {
        if (g_thread) return;
        if (!g_lockReady) { InitializeCriticalSection(&g_lock); g_lockReady = true; }
        g_quit = 0;
        g_event = CreateEventA(nullptr, FALSE, FALSE, nullptr);
        g_thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    }

    static void Request()
    {
        InterlockedExchange(&g_pending, 1);
        if (g_event) SetEvent(g_event);
    }

    // Called from the game's "player fires a bullet" hook - must be quick.
    static void OnShot()
    {
        DWORD now = GetTickCount();
        g_lastShotAny = now;
        if (!g_armed) return;
        if (now - g_lastShot < 30) return;          // a shotgun fires all its pellets at once: one sound
        g_lastShot = now;
        Request();
    }

    // ---------------------------------------------------------------
    //  Silencing the game's own gun sound (see sounds.h)
    // ---------------------------------------------------------------
    constexpr uintptr_t REL_PLAY_ALIAS = 0x6B2E00 - 0x400000;
    static const uint8_t PLAY_CHECK[14] = { 0x83,0xEC,0x50,0x53,0x83,0xCB,0xFF,0x80,0x3D,0xD8,0xC3,0x80,0x02,0x00 };

    // The function takes its arguments on the stack only (12 are used); we
    // pass 14 raw values straight through, so their meaning does not matter.
    using tPlayAlias = int (__cdecl*)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t,
                                      uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    static tPlayAlias oPlayAlias = nullptr;
    static int  g_muteState = -1;                 // -1 not set up, 0 unavailable, 1 hooked
    static volatile LONG g_muted = 0;
    static char g_seen[256][64];
    static volatile LONG g_numSeen = 0;

    // alias -> its name in lower case. False if it does not look like one.
    static bool AliasName(uint32_t alias, char* out, int outSize)
    {
        out[0] = 0;
        if (alias < 0x10000) return false;
        __try
        {
            const char* n = *(const char**)(uintptr_t)alias;
            if ((uintptr_t)n < 0x10000) return false;
            int i = 0;
            for (; i < outSize - 1 && n[i]; ++i)
            {
                unsigned char ch = (unsigned char)n[i];
                if (ch < 0x20 || ch > 0x7E) { out[0] = 0; return false; }
                out[i] = (char)tolower(ch);
            }
            out[i] = 0;
            return i >= 3;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return false; }
    }

    // Is this the sound of the PLAYER's gun firing?
    static bool IsPlayerFire(const char* n)
    {
        if (!strstr(n, "plr") && !strstr(n, "player")) return false;
        if (!strstr(n, "fire") && !strstr(n, "shot")) return false;
        if (strstr(n, "dry") || strstr(n, "empty")) return false;      // the "click" of an empty gun stays
        return true;
    }

    static void NoteName(const char* n, bool silenced)
    {
        LONG count = g_numSeen;
        for (LONG i = 0; i < count; ++i) if (strcmp(g_seen[i], n) == 0) return;
        if (count >= 256) return;
        strncpy_s(g_seen[count], sizeof(g_seen[0]), n, _TRUNCATE);
        g_numSeen = count + 1;
        Log::Write("[SOUND] game sound \"%s\"%s", n, silenced ? "  -> SILENCED" : "");
    }

    static AliasFilterFn volatile g_aliasFilter = nullptr;
    void SetAliasFilter(AliasFilterFn fn) { g_aliasFilter = fn; }

    static int __cdecl hkPlayAlias(uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6, uint32_t a7,
                                   uint32_t a8, uint32_t a9, uint32_t a10, uint32_t a11, uint32_t a12, uint32_t a13, uint32_t a14)
    {
        AliasFilterFn filter = g_aliasFilter;
        if (filter || (g_armed && (g_cfg.muteGame || g_cfg.logNames)))
        {
            char name[64];
            if (AliasName(a1, name, sizeof(name)))
            {
                if (filter && filter(name)) return -1;           // music.cpp: game music that is replaced
                if (!g_armed) return oPlayAlias(a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14);
                bool silence = g_cfg.muteGame && IsPlayerFire(name);
                if (g_cfg.logNames) NoteName(name, silence);
                if (silence)
                {
                    InterlockedIncrement(&g_muted);
                    return -1;                       // what the game itself returns for "nothing was started"
                }
            }
        }
        return oPlayAlias(a1, a2, a3, a4, a5, a6, a7, a8, a9, a10, a11, a12, a13, a14);
    }

    static void MuteInit()
    {
        if (g_muteState >= 0) return;
        g_muteState = 0;
        for (int i = 0; i < 14; ++i)
            if (Mem::Read<uint8_t>(Mem::Game(REL_PLAY_ALIAS) + i, 0) != PLAY_CHECK[i])
            {
                Log::Write("[SOUND] the game's sound function does not match - silencing the gun sound is OFF");
                return;
            }
        void* target = (void*)Mem::Game(REL_PLAY_ALIAS);
        MH_STATUS s = MH_CreateHook(target, (void*)&hkPlayAlias, (void**)&oPlayAlias);
        if (s == MH_OK) s = MH_EnableHook(target);
        if (s != MH_OK || !oPlayAlias) { Log::Write("[SOUND] sound hook: %s", MH_StatusToString(s)); return; }
        g_muteState = 1;
        Log::Write("[SOUND] game sound function hooked");
    }

    void EnsureAliasHook() { MuteInit(); }

    std::string MuteStatus()
    {
        if (g_muteState < 0) return "turn Custom Shoot Sound on";
        if (g_muteState == 0) return "not available";
        return "ready, " + std::to_string((int)g_muted) + " silenced";
    }

    // Load every usable .wav of a folder (alphabetical order).
    static void LoadFolder(const std::string& folder, std::vector<Sound>& out, const char* what)
    {
        out.clear();
        std::vector<std::string> names;
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA((folder + "*.wav").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE)
        {
            do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) names.push_back(fd.cFileName); }
            while (FindNextFileA(h, &fd) && names.size() < 64);
            FindClose(h);
        }
        std::sort(names.begin(), names.end());
        for (const std::string& n : names)
        {
            Sound s; std::string why;
            s.name = n;
            if (LoadWav(folder + n, s, why))
            {
                Log::Write("[SOUND] %s %d: \"%s\"  %u Hz, %u-bit, %s, %.2f s", what, (int)out.size() + 1, n.c_str(),
                           (unsigned)s.fmt.nSamplesPerSec, (unsigned)s.fmt.wBitsPerSample,
                           s.fmt.nChannels == 2 ? "stereo" : "mono",
                           (double)s.data.size() / (double)s.fmt.nAvgBytesPerSec);
                out.push_back(std::move(s));
            }
            else Log::Write("[SOUND] %s \"%s\" skipped: %s", what, n.c_str(), why.c_str());
        }
        if (out.empty()) Log::Write("[SOUND] no usable .wav files in %s", folder.c_str());
    }

    void Reload()
    {
        StartThread();
        EnterCriticalSection(&g_lock);
        CloseVoices();
        LoadFolder(Folder("sounds"), g_sounds, "shoot sound");
        LoadFolder(Folder("death-sounds"), g_killSounds, "death sound");
        LoadFolder(Folder("hit-sounds"), g_hitSounds, "hit sound");
        g_hitStatus = g_hitSounds.empty() ? std::string("no usable .wav in the hit-sounds folder")
                    : std::to_string(g_hitSounds.size()) + (g_hitSounds.size() == 1 ? " sound" : " sounds");
        g_scanned = true;
        g_status = g_sounds.empty() ? std::string("no usable .wav in the sounds folder")
                 : std::to_string(g_sounds.size()) + (g_sounds.size() == 1 ? " sound" : " sounds");
        g_killStatus = g_killSounds.empty() ? std::string("no usable .wav in the death-sounds folder")
                 : std::to_string(g_killSounds.size()) + (g_killSounds.size() == 1 ? " sound" : " sounds");
        LeaveCriticalSection(&g_lock);
    }

    // The "player fires a bullet" hook also tells the death sounds when you
    // last fired, so it is installed for both options and then left in place.
    static bool EnsureShotHook()
    {
        static bool done = false;
        if (done) return true;
        if (!Trace::EnsureWeaponHook()) return false;       // installed together with the autowall engine
        Trace::SetShotCallback(&OnShot);
        done = true;
        return true;
    }

    // ---------------------------------------------------------------
    //  Death sounds
    //  Every frame the health of all living enemies is looked at. One that
    //  was alive and now has no health left was just killed.
    // ---------------------------------------------------------------
    static uint8_t g_alive[2048];                // 1 = enemy seen alive, 2 = enemy helicopter seen alive
    static int     g_kills = 0, g_killsPlayed = 0;
    static int     g_lastKillSound = -1;

    static void KillHappened()
    {
        ++g_kills;
        int count = (int)g_killSounds.size();       // only changed on this thread (Reload)
        if (count == 0) return;
        if (g_cfg.killOnlyMine && GetTickCount() - g_lastShotAny > 1500) return;    // you did not fire just now
        if (rand() % 100 >= g_cfg.killChance) return;
        int pick = rand() % count;
        if (count > 1 && pick == g_lastKillSound) pick = (pick + 1) % count;        // not the same one twice in a row
        g_lastKillSound = pick;
        ++g_killsPlayed;
        InterlockedExchange(&g_pendingKill, pick + 1);
        if (g_event) SetEvent(g_event);
    }

    void KillTick()
    {
        if (!g_scanned) { Reload(); srand(GetTickCount()); }
        EnsureShotHook();
        if (!Esp::Update()) return;

        // enemies that were alive: still alive?
        for (int ent = 1; ent < 2048; ++ent)
        {
            if (!g_alive[ent]) continue;
            uintptr_t e = Esp::EntityAddress(ent);
            int hp = e ? Mem::Read<int>(e + 0x150, 0) : 0;
            int dead = g_alive[ent] == 2 ? 20000 : 0;        // helicopters count as destroyed at 20000
            if (hp > dead) continue;
            g_alive[ent] = 0;
            KillHappened();
        }
        // remember everyone alive now
        int count = Esp::TargetCount();
        for (int i = 0; i < count; ++i)
        {
            const Esp::Target& t = Esp::GetTarget(i);
            if (t.ally || t.object || t.entNum < 1 || t.entNum >= 2048) continue;
            if (t.vehicle) { if (t.hp > 20000) g_alive[t.entNum] = 2; }
            else if (t.hp > 0) g_alive[t.entNum] = 1;
        }
    }

    // ---- hit sounds (played by hits.cpp when one of your shots hurts an enemy) ----
    bool ReadyForHits()
    {
        if (!g_scanned) { Reload(); srand(GetTickCount()); }
        return EnsureShotHook();
    }
    int ShotAgeMs()
    {
        DWORD last = g_lastShotAny;
        return last ? (int)(GetTickCount() - last) : 1000000;
    }
    void PlayHit(int sound, int volume)
    {
        int count = (int)g_hitSounds.size();
        if (!count) return;
        int pick = (sound >= 1 && sound <= count) ? sound - 1 : rand() % count;   // 0 = a random one
        g_hitVolume = volume;
        InterlockedExchange(&g_pendingHit, pick + 1);
        if (g_event) SetEvent(g_event);
    }
    std::string HitFiles() { return g_hitStatus; }
    std::string HitName(int sound)
    {
        if (!g_scanned) return "-";
        if (sound <= 0) return "random";
        std::string r = "no sound number " + std::to_string(sound);
        EnterCriticalSection(&g_lock);
        if (sound <= (int)g_hitSounds.size()) r = g_hitSounds[sound - 1].name;
        LeaveCriticalSection(&g_lock);
        return r;
    }

    void KillStop() { memset(g_alive, 0, sizeof(g_alive)); }

    void KillTest()
    {
        if (!g_scanned) Reload();
        int count = (int)g_killSounds.size();
        if (!count) return;
        InterlockedExchange(&g_pendingKill, rand() % count + 1);
        if (g_event) SetEvent(g_event);
    }

    std::string KillFiles() { return g_killStatus; }

    std::string KillStatus()
    {
        return g_killStatus + ", " + std::to_string(g_kills) + " kills, " + std::to_string(g_killsPlayed) + " played";
    }

    void Tick()
    {
        if (!g_scanned) Reload();
        MuteInit();
        if (!g_armed)
        {
            if (!EnsureShotHook()) { g_status = "shot hook not available"; return; }
            InterlockedExchange(&g_armed, 1);
        }
    }

    void Stop()
    {
        InterlockedExchange(&g_armed, 0);
    }

    void PlayTest()
    {
        if (!g_scanned) Reload();
        Request();
    }

    void Shutdown()
    {
        Stop();
        Trace::SetShotCallback(nullptr);
        if (!g_thread) return;
        InterlockedExchange(&g_quit, 1);
        SetEvent(g_event);
        WaitForSingleObject(g_thread, 2000);
        CloseHandle(g_thread); g_thread = nullptr;
        CloseHandle(g_event);  g_event = nullptr;
    }

    std::string Status() { return g_status; }

    std::string CurrentName()
    {
        if (!g_scanned) return "-";
        std::string r = "-";
        EnterCriticalSection(&g_lock);
        int i = g_cfg.sound - 1;
        if (i >= 0 && i < (int)g_sounds.size()) r = g_sounds[i].name;
        else if (!g_sounds.empty()) r = "no sound number " + std::to_string(g_cfg.sound);
        LeaveCriticalSection(&g_lock);
        return r;
    }
}
