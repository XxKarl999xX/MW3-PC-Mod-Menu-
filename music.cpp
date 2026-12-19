// =====================================================================
//  music.cpp - see music.h
// =====================================================================
#include "pch.h"
#include "music.h"
#include "sounds.h"
#include "log.h"
#include "memory.h"
#include "minhook/include/MinHook.h"
#include <cctype>
#include <cwctype>
#include <cwchar>
#include <string>
#include <vector>
#include <cstdlib>
#include <mmsystem.h>
#include <algorithm>
#include <cstdio>
#include "musicdec.h"       // the MP3 / WAV decoder

namespace Music
{
    static Settings g_cfg;
    Settings& Config() { return g_cfg; }

    // ---- shared between the game thread and the music thread ----
    static CRITICAL_SECTION g_lock;
    static bool   g_lockReady = false;
    static std::vector<std::wstring> g_paths;        // full paths, alphabetical
    static std::vector<std::string>  g_names;        // file names for the menu
    static bool   g_scanned = false;
    static std::string g_filesStatus = "not loaded";
    static std::string g_now;                        // what is playing (text for the menu)

    static HANDLE g_thread = nullptr;
    static volatile LONG g_quit = 0;
    static volatile LONG g_want = 0;                 // 1 = a song should be playing now
    static volatile LONG g_skip = 0;                 // counts up for every Next/Previous
    static volatile LONG g_skipDir = 1;
    static volatile LONG g_paused = 0;
    static volatile LONG g_unloading = 0;

    // ---- game side ----
    static volatile LONG g_mode = 0, g_block = 0;
    static volatile LONG g_gameOn = 0;               // replace mode: the game wants music right now
    static volatile DWORD g_stopTick = 0;            // the game asked to stop the music at this time
    static volatile LONG g_plays = 0, g_stops = 0, g_aliasHits = 0;
    static int  g_hookState = -1;                    // -1 not tried, 0 failed, 1 ok
    static char g_lastGameTrack[64] = "";

    static void Lock()   { if (g_lockReady) EnterCriticalSection(&g_lock); }
    static void Unlock() { if (g_lockReady) LeaveCriticalSection(&g_lock); }
    static void EnsureLock() { if (!g_lockReady) { InitializeCriticalSection(&g_lock); g_lockReady = true; } }

    static void SetNow(const std::string& s) { Lock(); g_now = s; Unlock(); }

    // -----------------------------------------------------------------
    //  The music folder
    // -----------------------------------------------------------------
    static std::wstring Folder()
    {
        wchar_t path[MAX_PATH] = L"";
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)&Folder, &self);
        GetModuleFileNameW(self, path, MAX_PATH);
        std::wstring p = path;
        size_t slash = p.find_last_of(L"\\/");
        if (slash != std::wstring::npos) p.resize(slash + 1);
        return p + L"music\\";
    }

    static std::string Narrow(const std::wstring& w)
    {
        std::string s;
        for (wchar_t c : w) s += (c >= 0x20 && c < 0x7F) ? (char)c : '?';
        return s;
    }

    static bool IsMusicFile(const std::wstring& name)
    {
        size_t dot = name.find_last_of(L'.');
        if (dot == std::wstring::npos) return false;
        std::wstring ext = name.substr(dot);
        for (wchar_t& c : ext) c = (wchar_t)towlower(c);
        return ext == L".mp3" || ext == L".wav";
    }

    void Reload()
    {
        EnsureLock();
        std::wstring folder = Folder();
        CreateDirectoryW(folder.c_str(), nullptr);               // so the folder is there to drop songs into
        std::vector<std::wstring> files;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((folder + L"*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                if (IsMusicFile(fd.cFileName)) files.push_back(fd.cFileName);
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        std::sort(files.begin(), files.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });

        Lock();
        g_paths.clear(); g_names.clear();
        for (const std::wstring& f : files) { g_paths.push_back(folder + f); g_names.push_back(Narrow(f)); }
        g_filesStatus = files.empty() ? "no songs in " + Narrow(folder) : std::to_string(files.size()) + (files.size() == 1 ? " song" : " songs");
        Unlock();
        g_scanned = true;
        Log::Write("[MUSIC] %s (%s)", g_filesStatus.c_str(), Narrow(folder).c_str());
    }

    std::string Files() { if (!g_scanned) return "not loaded"; Lock(); std::string s = g_filesStatus; Unlock(); return s; }

    std::string TrackName()
    {
        if (!g_scanned) Reload();
        Lock();
        int i = g_cfg.track - 1;
        std::string s = (i >= 0 && i < (int)g_names.size()) ? g_names[i] : std::string("(no such song)");
        Unlock();
        return s;
    }

    std::string NowPlaying()
    {
        if (g_cfg.mode == 0) return "(off)";
        Lock(); std::string s = g_now; Unlock();
        if (s.empty()) return g_cfg.mode == 2 ? "(waiting for game music)" : "(nothing)";
        return g_paused ? s + " (paused)" : s;
    }

    // -----------------------------------------------------------------
    //  The music thread: all the Windows playback happens here
    // -----------------------------------------------------------------
    // ---- reading the file ----
    static bool ReadWholeFile(const std::wstring& path, std::vector<uint8_t>& out)
    {
        out.clear();
        FILE* f = nullptr;
        if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        bool ok = size > 0 && size < 400 * 1024 * 1024;
        if (ok) { out.resize((size_t)size); ok = fread(out.data(), 1, out.size(), f) == out.size(); }
        fclose(f);
        if (!ok) out.clear();
        return ok;
    }

    // ---- the sound output (waveOut, the same Windows part sounds.cpp uses) ----
    // The song is handed to Windows in small pieces of 1/10 second; 4 pieces
    // are kept queued, so there is always ~0.4 s ready to play.
    constexpr int NBUF = 4;
    struct Out
    {
        HWAVEOUT dev = nullptr;
        WAVEHDR  hdr[NBUF];
        std::vector<int16_t> buf[NBUF];
        bool     queued[NBUF];
        int      next = 0;              // piece that gets filled next (they go round in order)
        int      hz = 44100, channels = 2;
        unsigned written = 0;           // sample frames handed to Windows since the song started
        bool     eof = false;           // the file has no more samples
    };

    static void OutClose(Out& o)
    {
        if (!o.dev) return;
        waveOutReset(o.dev);            // stop at once, all pieces come back
        for (int i = 0; i < NBUF; ++i)
            if (o.queued[i]) { waveOutUnprepareHeader(o.dev, &o.hdr[i], sizeof(WAVEHDR)); o.queued[i] = false; }
        waveOutClose(o.dev);
        o.dev = nullptr;
    }

    static bool OutOpen(Out& o, int hz, int channels)
    {
        OutClose(o);
        WAVEFORMATEX f{};
        f.wFormatTag = WAVE_FORMAT_PCM;
        f.nChannels = (WORD)channels;
        f.nSamplesPerSec = (DWORD)hz;
        f.wBitsPerSample = 16;
        f.nBlockAlign = (WORD)(channels * 2);
        f.nAvgBytesPerSec = (DWORD)(hz * channels * 2);
        if (waveOutOpen(&o.dev, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) { o.dev = nullptr; return false; }
        for (int i = 0; i < NBUF; ++i)
        {
            o.buf[i].assign((size_t)(hz / 10) * channels, 0);
            memset(&o.hdr[i], 0, sizeof(WAVEHDR));
            o.queued[i] = false;
        }
        o.next = 0; o.eof = false;
        o.hz = hz; o.channels = channels; o.written = 0;
        return true;
    }

    // ---- data for the visualizer (visualizer.cpp) ----
    // The last ~0.37 s of the song (mono) are remembered; Windows tells us
    // which sample is coming out of the speakers right now, and the piece
    // just before that is analysed.
    constexpr unsigned RING = 16384;                 // power of two
    static int16_t g_ring[RING];
    static float g_visBands[VIS_BANDS], g_visWave[VIS_WAVE], g_visLevel = 0.f;
    static volatile LONG g_visLive = 0;

    static void VisCapture(Out& o, const int16_t* smp, size_t got)
    {
        size_t frames = got / (size_t)o.channels;
        for (size_t f = 0; f < frames; ++f)
        {
            int v = o.channels == 2 ? (smp[f * 2] + smp[f * 2 + 1]) / 2 : smp[f];
            g_ring[(o.written + (unsigned)f) & (RING - 1)] = (int16_t)v;
        }
        o.written += (unsigned)frames;
    }

    static void VisSilence()
    {
        if (!g_visLive) return;
        Lock();
        memset(g_visBands, 0, sizeof(g_visBands)); memset(g_visWave, 0, sizeof(g_visWave)); g_visLevel = 0.f;
        Unlock();
        InterlockedExchange(&g_visLive, 0);
    }

    static void VisAnalyse(Out& o)
    {
        if (!o.dev) return;
        unsigned pos = 0;
        MMTIME mt{};
        mt.wType = TIME_SAMPLES;
        if (waveOutGetPosition(o.dev, &mt, sizeof(mt)) == MMSYSERR_NOERROR && mt.wType == TIME_SAMPLES) pos = mt.u.sample;
        else pos = o.written > (unsigned)(o.hz / 4) ? o.written - (unsigned)(o.hz / 4) : 0;
        if (pos > o.written) pos = o.written;
        if (o.written - pos > RING - 64) pos = o.written - (RING - 64);

        static float in[MusicDec::SPEC_N];
        float bands[VIS_BANDS], wave[VIS_WAVE];
        double sum = 0.0;
        for (int i = 0; i < MusicDec::SPEC_N; ++i)
        {
            long long idx = (long long)pos - MusicDec::SPEC_N + i;
            float v = idx < 0 ? 0.f : (float)g_ring[(unsigned)idx & (RING - 1)] / 32768.f;
            in[i] = v; sum += (double)v * v;
        }
        MusicDec::Spectrum(in, o.hz, bands);
        int step = MusicDec::SPEC_N / 2 / VIS_WAVE;                          // the newest half, thinned out
        for (int i = 0; i < VIS_WAVE; ++i) wave[i] = in[MusicDec::SPEC_N / 2 + i * step];
        float level = (float)sqrt(sum / MusicDec::SPEC_N) * 3.f;
        if (level > 1.f) level = 1.f;

        Lock();
        memcpy(g_visBands, bands, sizeof(bands)); memcpy(g_visWave, wave, sizeof(wave)); g_visLevel = level;
        Unlock();
        InterlockedExchange(&g_visLive, 1);
    }

    bool GetVisData(float* bands, float* wave, float* level)
    {
        if (!g_visLive || !g_lockReady)
        {
            if (bands) memset(bands, 0, sizeof(float) * VIS_BANDS);
            if (wave)  memset(wave, 0, sizeof(float) * VIS_WAVE);
            if (level) *level = 0.f;
            return false;
        }
        Lock();
        if (bands) memcpy(bands, g_visBands, sizeof(g_visBands));
        if (wave)  memcpy(wave, g_visWave, sizeof(g_visWave));
        if (level) *level = g_visLevel;
        Unlock();
        return true;
    }

    // Give Windows the next pieces. false = the song is over and everything was played.
    static bool OutFeed(Out& o, MusicDec::Decoder& dec, int volume)
    {
        if (volume < 0) volume = 0;
        if (volume > 100) volume = 100;
        int gain = volume * volume * 256 / 10000;                // 0..256, quieter steps at the low end
        for (int n = 0; n < NBUF; ++n)
        {
            int i = o.next;
            if (o.queued[i])
            {
                if (!(o.hdr[i].dwFlags & WHDR_DONE)) break;       // still playing: the ones after it are too
                waveOutUnprepareHeader(o.dev, &o.hdr[i], sizeof(WAVEHDR));
                o.queued[i] = false;
            }
            if (o.eof) break;
            size_t got = dec.Read(o.buf[i].data(), o.buf[i].size());
            if (got == 0) { o.eof = true; break; }
            int16_t* smp = o.buf[i].data();
            VisCapture(o, smp, got);
            if (gain != 256) for (size_t k = 0; k < got; ++k) smp[k] = (int16_t)((smp[k] * gain) >> 8);
            memset(&o.hdr[i], 0, sizeof(WAVEHDR));
            o.hdr[i].lpData = (LPSTR)smp;
            o.hdr[i].dwBufferLength = (DWORD)(got * 2);
            if (waveOutPrepareHeader(o.dev, &o.hdr[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) { o.eof = true; break; }
            if (waveOutWrite(o.dev, &o.hdr[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR)
            { waveOutUnprepareHeader(o.dev, &o.hdr[i], sizeof(WAVEHDR)); o.eof = true; break; }
            o.queued[i] = true;
            o.next = (i + 1) % NBUF;
        }
        if (!o.eof) return true;
        for (int i = 0; i < NBUF; ++i)
            if (o.queued[i] && !(o.hdr[i].dwFlags & WHDR_DONE)) return true;
        return false;
    }

    static int PickNext(int order, int chosen, int cur, int dir, int count, std::vector<int>& history)
    {
        if (count <= 0) return -1;
        if (chosen < 0) chosen = 0;
        if (chosen >= count) chosen = count - 1;
        if (order == 2) return chosen;
        if (order == 1)
        {
            if (cur < 0) return chosen;
            return ((cur + (dir < 0 ? -1 : 1)) % count + count) % count;
        }
        if (dir < 0 && !history.empty())
        {
            int back = history.back(); history.pop_back();
            if (back >= 0 && back < count) return back;
        }
        int next = rand() % count;
        if (count > 1 && next == cur) next = (next + 1 + rand() % (count - 1)) % count;
        if (cur >= 0) { history.push_back(cur); if (history.size() > 64) history.erase(history.begin()); }
        return next;
    }

    static MusicDec::Decoder g_dec;      // big (decoder state), so not on the thread's stack
    static Out g_out;

    static DWORD WINAPI Worker(LPVOID)
    {
        srand(GetTickCount());
        bool  open = false, paused = false;
        int   cur = -1, fails = 0;
        LONG  skipSeen = g_skip;
        std::vector<int> history;
        for (int i = 0; i < NBUF; ++i) g_out.queued[i] = false;

        while (!g_quit)
        {
            Sleep(20);

            int dir = 0;
            LONG skip = g_skip;
            if (skip != skipSeen) { skipSeen = skip; dir = g_skipDir < 0 ? -1 : 1; }

            if (!g_want)
            {
                if (open) { OutClose(g_out); g_dec.Close(); open = false; SetNow(""); }
                VisSilence();
                continue;
            }

            int order = g_cfg.order, chosen = g_cfg.track - 1;
            Lock(); int count = (int)g_paths.size(); Unlock();

            bool start = !open || dir != 0;
            if (open && !start && order == 2 && chosen != cur && chosen >= 0 && chosen < count) start = true;   // another song number picked
            if (open && !start && !paused && !OutFeed(g_out, g_dec, g_cfg.volume)) { start = true; dir = 1; }   // the song is over

            if (start)
            {
                if (open) { OutClose(g_out); g_dec.Close(); open = false; }
                if (count <= 0) { SetNow("(no songs in the music folder)"); Sleep(500); continue; }
                if (fails >= count) { fails = 0; Sleep(2000); }                                     // nothing can be played: do not spin

                int next = PickNext(order, chosen, cur, dir, count, history);
                std::wstring path; std::string name;
                Lock();
                if (next >= 0 && next < (int)g_paths.size()) { path = g_paths[next]; name = g_names[next]; }
                Unlock();
                cur = next;
                if (path.empty()) continue;

                std::vector<uint8_t> data;
                const char* why = nullptr;
                if (!ReadWholeFile(path, data)) why = "the file could not be read";
                else if (!g_dec.Open(data)) why = "not an MP3 or a 16-bit PCM WAV";
                else if (!OutOpen(g_out, g_dec.hz, g_dec.channels)) { why = "Windows did not open the sound output"; g_dec.Close(); }
                if (why)
                {
                    ++fails;
                    Log::Write("[MUSIC] cannot play \"%s\": %s", name.c_str(), why);
                    SetNow("(cannot play " + name + ")");
                    Sleep(200);
                    continue;
                }
                fails = 0; open = true; paused = false;
                InterlockedExchange(&g_paused, 0);
                OutFeed(g_out, g_dec, g_cfg.volume);
                SetNow(name);
                Log::Write("[MUSIC] playing \"%s\" (%d Hz, %s)", name.c_str(), g_dec.hz, g_dec.channels == 2 ? "stereo" : "mono");
            }

            if (open && !paused) VisAnalyse(g_out); else VisSilence();
            if (open)
            {
                bool wantPause = g_paused != 0;
                if (wantPause != paused)
                {
                    if (wantPause) waveOutPause(g_out.dev); else waveOutRestart(g_out.dev);
                    paused = wantPause;
                }
            }
        }
        if (open) { OutClose(g_out); g_dec.Close(); }
        return 0;
    }

    static void StartThread()
    {
        if (g_thread) return;
        EnsureLock();
        g_quit = 0;
        g_thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    }

    void Next()
    {
        if (g_cfg.order == 2)
        {
            Lock(); int count = (int)g_paths.size(); Unlock();
            g_cfg.track = (count > 0 && g_cfg.track < count) ? g_cfg.track + 1 : 1;
            return;
        }
        InterlockedExchange(&g_skipDir, 1); InterlockedIncrement(&g_skip);
    }

    void Previous()
    {
        if (g_cfg.order == 2)
        {
            Lock(); int count = (int)g_paths.size(); Unlock();
            g_cfg.track = g_cfg.track > 1 ? g_cfg.track - 1 : (count > 0 ? count : 1);
            return;
        }
        InterlockedExchange(&g_skipDir, -1); InterlockedIncrement(&g_skip);
    }

    void TogglePause() { InterlockedExchange(&g_paused, g_paused ? 0 : 1); }

    // -----------------------------------------------------------------
    //  The game's own music
    // -----------------------------------------------------------------
    constexpr uintptr_t REL_MUSIC_PLAY = 0x59290;     // iw5sp.exe+59290  (0x459290)
    constexpr uintptr_t REL_MUSIC_STOP = 0x82AE0;     // iw5sp.exe+82AE0  (0x482AE0)
    static const uint8_t PLAY_CHECK[12] = { 0x83, 0xEC, 0x08, 0x80, 0x3D, 0xD8, 0xC3, 0x80, 0x02, 0x00, 0x0F, 0x84 };
    static const uint8_t STOP_CHECK[12] = { 0x80, 0x3D, 0xD8, 0xC3, 0x80, 0x02, 0x00, 0x74, 0x1E, 0x56, 0x57, 0x8B };

    typedef uint32_t(__cdecl* MusicPlayFn)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    typedef uint32_t(__cdecl* MusicStopFn)(uint32_t);
    static MusicPlayFn oMusicPlay = nullptr;
    static MusicStopFn oMusicStop = nullptr;

    // name of a sound alias list (first field = pointer to the name), lower case
    static bool ListName(uint32_t list, char* out, int outSize)
    {
        out[0] = 0;
        if (list < 0x10000) return false;
        __try
        {
            const char* n = *(const char**)(uintptr_t)list;
            if ((uintptr_t)n < 0x10000) return false;
            int i = 0;
            for (; i < outSize - 1 && n[i]; ++i)
            {
                unsigned char ch = (unsigned char)n[i];
                if (ch < 0x20 || ch > 0x7E) { out[0] = 0; return false; }
                out[i] = (char)tolower(ch);
            }
            out[i] = 0;
            return i > 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return false; }
    }

    // The game wants music now (called from the hooks, on the game's thread).
    static void GameWantsMusic(const char* name)
    {
        bool changed = name[0] && strcmp(name, g_lastGameTrack) != 0;
        if (changed)
        {
            strncpy_s(g_lastGameTrack, sizeof(g_lastGameTrack), name, _TRUNCATE);
            if (g_cfg.logNames) Log::Write("[MUSIC] game music \"%s\"", name);
        }
        g_stopTick = 0;
        if (g_mode == 2)
        {
            if (changed && g_gameOn && g_cfg.newSongOnChange) { InterlockedExchange(&g_skipDir, 1); InterlockedIncrement(&g_skip); }
            InterlockedExchange(&g_gameOn, 1);
        }
    }

    static uint32_t __cdecl hkMusicPlay(uint32_t a1, uint32_t a2, uint32_t a3, uint32_t a4, uint32_t a5, uint32_t a6)
    {
        if (!g_unloading)
        {
            InterlockedIncrement(&g_plays);
            char name[64];
            ListName(a2, name, sizeof(name));
            GameWantsMusic(name);
            if (g_block) return 0;                    // the game's track is not started
        }
        return oMusicPlay(a1, a2, a3, a4, a5, a6);
    }

    static uint32_t __cdecl hkMusicStop(uint32_t fadeMs)
    {
        if (!g_unloading)
        {
            InterlockedIncrement(&g_stops);
            if (g_cfg.logNames && g_stops <= 20) Log::Write("[MUSIC] game stops its music (fade %u ms)", fadeMs);
            if (g_mode == 2 && g_gameOn) g_stopTick = GetTickCount() | 1;      // Tick() stops ours a moment later
        }
        return oMusicStop(fadeMs);
    }

    // Sounds started through the normal sound function (menu music): by name.
    static volatile LONG g_muteOnly = 0;               // "Mute Main Menu / In-Match Music" with the player off

    static bool AliasFilter(const char* name)
    {
        if (g_unloading || (!g_mode && !g_muteOnly)) return false;
        if (!strstr(name, "music") && strncmp(name, "mus_", 4) != 0) return false;
        InterlockedIncrement(&g_aliasHits);
        GameWantsMusic(name);
        return g_block != 0;                          // true = do not start it
    }

    static bool BytesMatch(uintptr_t rel, const uint8_t* check, int n)
    {
        for (int i = 0; i < n; ++i)
            if (Mem::Read<uint8_t>(Mem::Game(rel) + i, 0) != check[i]) return false;
        return true;
    }

    static void HooksInit()
    {
        if (g_hookState >= 0) return;
        g_hookState = 0;
        Sounds::SetAliasFilter(&AliasFilter);
        Sounds::EnsureAliasHook();
        if (!BytesMatch(REL_MUSIC_PLAY, PLAY_CHECK, 12) || !BytesMatch(REL_MUSIC_STOP, STOP_CHECK, 12))
        {
            Log::Write("[MUSIC] the game's music functions do not match - your songs still play, the game's music cannot be replaced");
            return;
        }
        void* play = (void*)Mem::Game(REL_MUSIC_PLAY);
        void* stop = (void*)Mem::Game(REL_MUSIC_STOP);
        MH_STATUS s = MH_CreateHook(play, (void*)&hkMusicPlay, (void**)&oMusicPlay);
        if (s == MH_OK) s = MH_CreateHook(stop, (void*)&hkMusicStop, (void**)&oMusicStop);
        if (s == MH_OK) s = MH_EnableHook(play);
        if (s == MH_OK) s = MH_EnableHook(stop);
        if (s != MH_OK || !oMusicPlay || !oMusicStop) { Log::Write("[MUSIC] music hooks: %s", MH_StatusToString(s)); return; }
        g_hookState = 1;
        Log::Write("[MUSIC] game music functions hooked");
    }

    // Fade out whatever game music is running right now (the game's own stop function).
    static void FadeGameMusic()
    {
        if (g_hookState != 1 || !oMusicStop) return;
        __try { oMusicStop(500); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    std::string Status()
    {
        const char* h = g_hookState < 0 ? "not started" : g_hookState == 0 ? "NOT hooked" : "hooked";
        return std::string(h) + ", play " + std::to_string(g_plays) + ", stop " + std::to_string(g_stops) + ", menu " + std::to_string(g_aliasHits);
    }

    void Tick(bool inMatch)
    {
        if (g_unloading) return;
        static int lastMode = 0;
        static bool lastBlock = false;

        int mode = g_cfg.mode;
        if (mode < 0 || mode > 2) mode = g_cfg.mode = 0;
        if (mode != 0)
        {
            if (!g_scanned) Reload();
            HooksInit();
            StartThread();
        }
        // muting the game's music only where you want it: menus / match (no own songs needed)
        bool muteHere = inMatch ? g_cfg.muteMatch : g_cfg.muteMenu;
        if (muteHere) HooksInit();
        InterlockedExchange(&g_muteOnly, muteHere ? 1 : 0);
        bool block = mode == 2 || (mode == 1 && g_cfg.muteGame) || muteHere;
        InterlockedExchange(&g_mode, mode);
        InterlockedExchange(&g_block, block ? 1 : 0);

        if (block && !lastBlock) FadeGameMusic();
        if (mode == 2 && lastMode != 2)
        {
            // We cannot see whether game music is running at this moment, so start
            // with a song; from here on the game's start/stop calls decide.
            InterlockedExchange(&g_gameOn, 1);
            g_stopTick = 0;
        }
        if (mode == 2)
        {
            DWORD st = g_stopTick;
            if (st && GetTickCount() - st > 400) { g_stopTick = 0; InterlockedExchange(&g_gameOn, 0); }   // no new track followed the stop
        }
        InterlockedExchange(&g_want, (mode == 1 || (mode == 2 && g_gameOn)) ? 1 : 0);
        lastMode = mode; lastBlock = block;
    }

    void Shutdown()
    {
        InterlockedExchange(&g_unloading, 1);
        Sounds::SetAliasFilter(nullptr);
        InterlockedExchange(&g_want, 0);
        InterlockedExchange(&g_quit, 1);
        if (g_thread)
        {
            WaitForSingleObject(g_thread, 3000);
            CloseHandle(g_thread);
            g_thread = nullptr;
        }
    }
}
