// =====================================================================
//  piano.cpp - see piano.h
//
//  Threads:
//    MIDI thread (Windows calls MidiProc for every key)  -> Input()
//    audio thread (ours)  -> turns the queued notes into sound, plays songs
//    game thread          -> Tick(): connecting, Windows synth, drawing
//
//  A note from the piano on the audio thread:
//    velocity curve (Input) -> chord trigger -> arpeggiator (or straight on)
//    -> Play(): looper recording, counts how often a key is "on"
//    -> EngineNote(): main sound and/or layer sound (layer / split)
// =====================================================================
#include "pch.h"
#include "piano.h"
#include "log.h"
#include <mmsystem.h>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <cctype>
#include <algorithm>
#include <new>
#include <xmmintrin.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "winmm.lib")

#define TSF_NO_STDIO                 // we read the files ourselves (any path, Unicode names)
#define TSF_IMPLEMENTATION
#include "tsf.h"
#define TML_NO_STDIO
#define TML_IMPLEMENTATION
#include "tml.h"
#include "pianosynth.h"
#include "pianosampler.h"
#include "pianokeysamples.h"
#include "pianocapture.h"
#include "pianocleaner.h"
#include "pianopresets.h"
#include "pianoproject.h"
#include "pianofx.h"
#include "pianodaw.h"
#include "pianomodel.h"
#include "pianostudio.h"

namespace Piano
{
    static Settings g_cfg;
    static PianoRack::Runtime g_liveInserts;
    static volatile LONG g_projectBusy = 0;
    static PianoFx::Params FxPresetParams(int index);
    Settings& Config() { return g_cfg; }

    constexpr int RATE = 44100;

    // -----------------------------------------------------------------
    //  Small helpers
    // -----------------------------------------------------------------
    static CRITICAL_SECTION g_qLock, g_viewLock, g_synthLock, g_outLock, g_recLock, g_songLock, g_sampLock, g_seqLock;
    static bool g_init = false;
    static void Init()
    {
        if (g_init) return;
        InitializeCriticalSection(&g_qLock);   InitializeCriticalSection(&g_viewLock);
        InitializeCriticalSection(&g_synthLock); InitializeCriticalSection(&g_outLock);
        InitializeCriticalSection(&g_recLock); InitializeCriticalSection(&g_songLock);
        InitializeCriticalSection(&g_sampLock); InitializeCriticalSection(&g_seqLock);
        g_init = true;
    }
    struct Guard
    {
        CRITICAL_SECTION* c;
        explicit Guard(CRITICAL_SECTION& cs) : c(&cs) { EnterCriticalSection(c); }
        ~Guard() { LeaveCriticalSection(c); }
    };

    static std::wstring DllFolder()
    {
        wchar_t path[MAX_PATH] = L"";
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)&DllFolder, &self);
        GetModuleFileNameW(self, path, MAX_PATH);
        std::wstring p = path;
        size_t slash = p.find_last_of(L"\\/");
        if (slash != std::wstring::npos) p.resize(slash + 1);
        return p;
    }

    static std::string Narrow(const std::wstring& w)
    {
        std::string s;
        for (wchar_t c : w) s += (c >= 0x20 && c < 0x7F) ? (char)c : '?';
        return s;
    }

    static bool ReadFileW(const std::wstring& path, std::vector<uint8_t>& out, size_t maxBytes)
    {
        out.clear();
        FILE* f = nullptr;
        if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        bool ok = size > 0 && (size_t)size <= maxBytes;
        if (ok)
        {
            try { out.resize((size_t)size); }
            catch (const std::bad_alloc&) { ok = false; }
        }
        if (ok) ok = fread(out.data(), 1, out.size(), f) == out.size();
        fclose(f);
        if (!ok) std::vector<uint8_t>().swap(out);
        return ok;
    }

    static std::vector<std::wstring> ListFiles(const std::wstring& folder, const wchar_t* const* exts, int numExts)
    {
        std::vector<std::wstring> files;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((folder + L"*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                std::wstring n = fd.cFileName;
                size_t dot = n.find_last_of(L'.');
                if (dot == std::wstring::npos) continue;
                std::wstring ext = n.substr(dot);
                for (wchar_t& c : ext) c = (wchar_t)towlower(c);
                for (int i = 0; i < numExts; ++i) if (ext == exts[i]) { files.push_back(n); break; }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        std::sort(files.begin(), files.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
        return files;
    }

    static const char* NOTE_NAMES[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

    // -----------------------------------------------------------------
    //  Notes waiting for the audio thread
    // -----------------------------------------------------------------
    struct Event { uint8_t type, ch, d1, d2, drum; };
    constexpr int QSIZE = 2048;
    static Event g_queue[QSIZE];
    static int   g_qHead = 0, g_qTail = 0;
    static HANDLE g_wake = nullptr;                // wakes the audio thread

    static void Push(const Event& e)
    {
        {
            Guard g(g_qLock);
            int next = (g_qHead + 1) % QSIZE;
            if (next == g_qTail) return;           // full (cannot really happen) - drop
            g_queue[g_qHead] = e;
            g_qHead = next;
        }
        if (g_wake) SetEvent(g_wake);
    }

    // -----------------------------------------------------------------
    //  What the screen shows
    // -----------------------------------------------------------------
    static volatile uint8_t g_keyVel[128];
    static volatile bool    g_sustain = false;
    constexpr int NBARS = 512;
    static NoteBar  g_bars[NBARS];
    static uint32_t g_barSerial = 0;              // number of notes ever started

    static void BarOn(int key, int vel, bool song, int source = 0)
    {
        Guard g(g_viewLock);
        DWORD now = GetTickCount();
        for (auto& old : g_bars) if (old.serial && old.key == key && old.source == source && !old.end) old.end = now ? now : 1;
        NoteBar& b = g_bars[g_barSerial % NBARS];
        b.key = (uint8_t)key; b.vel = (uint8_t)vel; b.fromSong = song;
        b.start = GetTickCount(); b.end = 0; b.serial = ++g_barSerial;
        b.source = (uint8_t)source;
    }

    static void BarOff(int key, int source = -1)
    {
        Guard g(g_viewLock);
        DWORD now = GetTickCount();
        uint32_t n = g_barSerial < NBARS ? g_barSerial : NBARS;
        for (uint32_t i = 0; i < n; ++i)
        {
            NoteBar& b = g_bars[(g_barSerial - 1 - i) % NBARS];
            if (b.key == key && b.end == 0 && (source < 0 || b.source == source)) b.end = now ? now : 1;
        }
    }

    void GetKeys(uint8_t vel[128], bool& sustain)
    {
        for (int i = 0; i < 128; ++i) vel[i] = g_keyVel[i];
        sustain = g_sustain;
    }

    int GetBars(NoteBar* out, int max)
    {
        if (!g_init) return 0;
        Guard g(g_viewLock);
        uint32_t n = g_barSerial < NBARS ? g_barSerial : NBARS;
        if ((int)n > max) n = (uint32_t)max;
        for (uint32_t i = 0; i < n; ++i) out[i] = g_bars[(g_barSerial - n + i) % NBARS];
        return (int)n;
    }

    // -----------------------------------------------------------------
    //  Windows' own synthesizer ("Microsoft GS Wavetable Synth")
    // -----------------------------------------------------------------
    static HMIDIOUT g_out = nullptr;
    static std::string g_outStatus;

    static void OutSend(uint8_t st, uint8_t d1, uint8_t d2)
    {
        Guard g(g_outLock);
        if (g_out) midiOutShortMsg(g_out, (DWORD)st | ((DWORD)d1 << 8) | ((DWORD)d2 << 16));
    }

    static void OutOpen(bool want)
    {
        Guard g(g_outLock);
        if (want && !g_out)
        {
            MMRESULT r = midiOutOpen(&g_out, MIDI_MAPPER, 0, 0, CALLBACK_NULL);
            if (r != MMSYSERR_NOERROR) { g_out = nullptr; g_outStatus = "Windows synth could not be opened (error " + std::to_string(r) + ")"; }
            else g_outStatus = "Windows synth";
        }
        else if (!want && g_out)
        {
            midiOutReset(g_out);
            midiOutClose(g_out);
            g_out = nullptr;
        }
    }

    // -----------------------------------------------------------------
    //  Recording
    // -----------------------------------------------------------------
    struct RecEvent { DWORD ms; uint8_t st, d1, d2; };
    static std::vector<RecEvent> g_rec;
    static volatile bool g_recording = false;
    static DWORD g_recStart = 0;
    static std::string g_recStatus = "not recording";

    static void RecordEvent(uint8_t st, uint8_t d1, uint8_t d2)
    {
        if (!g_recording) return;
        Guard g(g_recLock);
        if (g_rec.size() < 2000000) g_rec.push_back({ GetTickCount() - g_recStart, st, d1, d2 });
    }

    // -----------------------------------------------------------------
    //  Playing the game with the piano (piano_keys.txt)
    // -----------------------------------------------------------------
    enum ActType : uint8_t { ACT_NONE, ACT_KEY, ACT_MOUSE, ACT_LOOK };
    struct Action { uint8_t type = ACT_NONE; uint16_t code = 0; };
    static Action g_actions[128];
    static volatile bool g_actDown[128];
    static volatile bool g_look[4];               // left, right, up, down
    static std::string g_ctrlStatus = "not loaded";
    static bool g_ctrlLoaded = false;

    static bool GameInFront()
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        return pid == GetCurrentProcessId();
    }

    static void SendKey(uint16_t vk, bool up)
    {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wScan = (WORD)MapVirtualKeyA(vk, MAPVK_VK_TO_VSC);
        in.ki.dwFlags = KEYEVENTF_SCANCODE | (up ? KEYEVENTF_KEYUP : 0);
        if (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN || vk == VK_RCONTROL || vk == VK_RMENU)
            in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        SendInput(1, &in, sizeof(INPUT));
    }

    static void SendMouseButton(int button, bool up)
    {
        INPUT in{};
        in.type = INPUT_MOUSE;
        if (button == 1)      in.mi.dwFlags = up ? MOUSEEVENTF_LEFTUP : MOUSEEVENTF_LEFTDOWN;
        else if (button == 2) in.mi.dwFlags = up ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_RIGHTDOWN;
        else                  in.mi.dwFlags = up ? MOUSEEVENTF_MIDDLEUP : MOUSEEVENTF_MIDDLEDOWN;
        SendInput(1, &in, sizeof(INPUT));
    }

    static void DoAction(int key, bool down)
    {
        const Action& a = g_actions[key];
        if (a.type == ACT_NONE) return;
        if (down)
        {
            if (!g_cfg.controls || !GameInFront() || g_actDown[key]) return;
            g_actDown[key] = true;
        }
        else
        {
            if (!g_actDown[key]) return;               // only let go of what we pressed
            g_actDown[key] = false;
        }
        if (a.type == ACT_KEY)        SendKey(a.code, !down);
        else if (a.type == ACT_MOUSE) SendMouseButton(a.code, !down);
        else if (a.type == ACT_LOOK)  g_look[a.code & 3] = down;
    }

    static void ReleaseAllActions()
    {
        for (int k = 0; k < 128; ++k) if (g_actDown[k]) DoAction(k, false);
        for (int i = 0; i < 4; ++i) g_look[i] = false;
    }

    static int ParseNote(const std::string& s)            // "C4" = 60 (middle C), "F#3", "Bb2", "A0" ... -1 = not a note
    {
        if (s.empty()) return -1;
        static const int pcs[7] = { 9, 11, 0, 2, 4, 5, 7 };   // A B C D E F G
        char c = (char)toupper((unsigned char)s[0]);
        if (c < 'A' || c > 'G') return -1;
        int pc = pcs[c - 'A'];
        size_t i = 1;
        if (i < s.size() && s[i] == '#') { ++pc; ++i; }
        else if (i < s.size() && (s[i] == 'b' || s[i] == 'B') && i + 1 < s.size()) { --pc; ++i; }
        if (i >= s.size()) return -1;
        int oct = atoi(s.c_str() + i);
        int note = (oct + 1) * 12 + pc;
        return note >= 0 && note <= 127 ? note : -1;
    }

    static bool ParseAction(std::string s, Action& a)
    {
        for (char& c : s) c = (char)toupper((unsigned char)c);
        struct Named { const char* n; uint8_t t; uint16_t code; };
        static const Named names[] = {
            { "MOUSE1", ACT_MOUSE, 1 }, { "MOUSE2", ACT_MOUSE, 2 }, { "MOUSE3", ACT_MOUSE, 3 },
            { "LOOKLEFT", ACT_LOOK, 0 }, { "LOOKRIGHT", ACT_LOOK, 1 }, { "LOOKUP", ACT_LOOK, 2 }, { "LOOKDOWN", ACT_LOOK, 3 },
            { "SPACE", ACT_KEY, VK_SPACE }, { "SHIFT", ACT_KEY, VK_LSHIFT }, { "CTRL", ACT_KEY, VK_LCONTROL },
            { "ALT", ACT_KEY, VK_LMENU }, { "TAB", ACT_KEY, VK_TAB }, { "ENTER", ACT_KEY, VK_RETURN },
            { "ESC", ACT_KEY, VK_ESCAPE }, { "BACKSPACE", ACT_KEY, VK_BACK }, { "CAPSLOCK", ACT_KEY, VK_CAPITAL },
            { "UP", ACT_KEY, VK_UP }, { "DOWN", ACT_KEY, VK_DOWN }, { "LEFT", ACT_KEY, VK_LEFT }, { "RIGHT", ACT_KEY, VK_RIGHT },
        };
        for (const Named& n : names) if (s == n.n) { a.type = n.t; a.code = n.code; return true; }
        if (s.size() >= 2 && s[0] == 'F' && isdigit((unsigned char)s[1]))
        {
            int f = atoi(s.c_str() + 1);
            if (f >= 1 && f <= 12) { a.type = ACT_KEY; a.code = (uint16_t)(VK_F1 + f - 1); return true; }
        }
        if (s.size() == 1 && (isalpha((unsigned char)s[0]) || isdigit((unsigned char)s[0]))) { a.type = ACT_KEY; a.code = (uint16_t)s[0]; return true; }
        return false;
    }

    static const char* DEFAULT_KEYS =
        "// Piano keys -> game keys  (used by Piano > \"Play The Game With The Piano\")\n"
        "// One line per key:   NOTE = KEY\n"
        "// NOTE: C4 is middle C. Sharps with #: C#3, flats with b: Db3.\n"
        "// KEY:  a letter or digit (W, 4), SPACE, SHIFT, CTRL, ALT, TAB, ENTER, ESC, BACKSPACE,\n"
        "//       CAPSLOCK, F1-F12, UP, DOWN, LEFT, RIGHT, MOUSE1 (fire), MOUSE2 (aim), MOUSE3,\n"
        "//       LOOKLEFT, LOOKRIGHT, LOOKUP, LOOKDOWN (turn the view while held, speed in the menu)\n"
        "// Keys are held as long as the piano key is held. Change them to your own game binds.\n"
        "// Lines starting with // are ignored. Piano > \"Reload piano_keys.txt\" after editing.\n"
        "\n"
        "// left hand - moving (the black key D#3 sits above D3 like W above S)\n"
        "D#3 = W\n"
        "C3  = A\n"
        "D3  = S\n"
        "E3  = D\n"
        "F3  = SPACE      // jump\n"
        "G3  = CTRL       // crouch\n"
        "A3  = SHIFT      // sprint / hold breath\n"
        "B3  = R          // reload\n"
        "\n"
        "// looking around\n"
        "C2  = LOOKLEFT\n"
        "D2  = LOOKDOWN\n"
        "D#2 = LOOKUP\n"
        "E2  = LOOKRIGHT\n"
        "\n"
        "// right hand - shooting\n"
        "C5  = MOUSE1     // fire\n"
        "D5  = MOUSE2     // aim down sights\n"
        "E5  = 1          // switch weapon\n"
        "F5  = G          // grenade\n"
        "G5  = E          // melee\n"
        "A5  = F          // use / buy\n";

    void ReloadControls()
    {
        ReleaseAllActions();
        for (Action& a : g_actions) a = Action();
        std::wstring path = DllFolder() + L"piano_keys.txt";
        std::vector<uint8_t> data;
        if (!ReadFileW(path, data, 1 << 20))
        {
            FILE* f = nullptr;
            if (_wfopen_s(&f, path.c_str(), L"wb") == 0 && f) { fwrite(DEFAULT_KEYS, 1, strlen(DEFAULT_KEYS), f); fclose(f); }
            data.assign(DEFAULT_KEYS, DEFAULT_KEYS + strlen(DEFAULT_KEYS));
        }
        std::string text(data.begin(), data.end());
        int mapped = 0, bad = 0;
        size_t pos = 0;
        while (pos < text.size())
        {
            size_t eol = text.find('\n', pos);
            std::string line = text.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
            pos = eol == std::string::npos ? text.size() : eol + 1;
            size_t cmt = line.find("//");
            if (cmt != std::string::npos) line.resize(cmt);
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            auto trim = [](std::string s) { size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r"); return a == std::string::npos ? std::string() : s.substr(a, b - a + 1); };
            std::string left = trim(line.substr(0, eq)), right = trim(line.substr(eq + 1));
            int note = ParseNote(left);
            Action a;
            if (note < 0 || !ParseAction(right, a)) { ++bad; Log::Write("[PIANO] piano_keys.txt: cannot read \"%s\"", line.c_str()); continue; }
            g_actions[note] = a;
            ++mapped;
        }
        g_ctrlLoaded = true;
        g_ctrlStatus = std::to_string(mapped) + " keys mapped" + (bad ? ", " + std::to_string(bad) + " lines not understood (see log)" : std::string());
        Log::Write("[PIANO] piano_keys.txt: %s", g_ctrlStatus.c_str());
    }

    std::string ControlsStatus() { return g_ctrlLoaded ? g_ctrlStatus : std::string("not loaded"); }

    // -----------------------------------------------------------------
    //  Every note goes through here (piano, song player, test chord)
    // -----------------------------------------------------------------
    static uint8_t g_liveMap[128];                 // live key -> key that was played (transpose can change while held)

    // ---- Studio keys on the piano (see the Studio part further down) ----
    static volatile LONG g_punchKey = -1, g_punchUi = -1;     // punch-in effect from a piano key / from the Studio window
    static int  PunchFx() { return g_punchUi >= 0 ? (int)g_punchUi : (int)g_punchKey; }
    constexpr int PUNCH_KEY0 = 93;                             // the 16 highest keys of an 88-key piano: A6 .. C8
    static const uint8_t DRUM_PAD_KEYS[Studio::DRUMS] = { 21, 23, 24, 26, 28, 29, 31 };   // the 7 lowest white keys: A0 .. G1
    static int DrumPadOf(int key) { for (int d = 0; d < Studio::DRUMS; ++d) if (DRUM_PAD_KEYS[d] == key) return d; return -1; }
    static uint8_t g_special[128];                             // how a held key was used: 0 note, 1 punch-in, 2 drum pad, 3 Tombola

    // Tombola: piano keys waiting to become balls (MIDI thread -> game thread)
    struct BallReq { uint8_t key, vel; };
    static BallReq g_ballQ[32];
    static int g_ballHead = 0, g_ballTail = 0;
    static void QueueBall(int key, int vel)
    {
        Guard g(g_viewLock);
        int next = (g_ballHead + 1) % 32;
        if (next == g_ballTail) return;
        g_ballQ[g_ballHead] = { (uint8_t)key, (uint8_t)vel };
        g_ballHead = next;
    }

    // ---- Jam Band: the chord hand (MIDI thread writes, audio thread reads) ----
    static uint8_t g_jamHeld[128];
    static int     g_jamHeldCount = 0;
    static volatile LONG g_jamRoot = -1, g_jamType = 0, g_jamCount = 0, g_jamStopReq = 0;

    static void JamKey(int key, bool on)
    {
        if (key < 0 || key > 127 || on == (g_jamHeld[key] != 0)) return;
        g_jamHeld[key] = on ? 1 : 0;
        g_jamHeldCount += on ? 1 : -1;
        if (g_jamHeldCount < 0) g_jamHeldCount = 0;
        int mask = 0, low = -1;
        for (int k = 0; k < 128; ++k) if (g_jamHeld[k]) { mask |= 1 << (k % 12); if (low < 0) low = k; }
        if (g_jamHeldCount > 0)
        {
            int root = 0;
            int type = PianoDaw::DetectChord(mask, low % 12, root);
            InterlockedExchange(&g_jamType, type);
            InterlockedExchange(&g_jamRoot, root);
        }
        InterlockedExchange(&g_jamCount, g_jamHeldCount);
    }

    // ---- Magic Keys: a key -> the note it should play ----
    static int MagicKey(int key)
    {
        int mode = g_cfg.magicMode;
        if (mode <= 0) return key;
        int count = 0;
        const PianoDaw::Scale* scales = PianoDaw::Scales(count);
        const PianoDaw::Scale& sc = scales[g_cfg.magicScale < 0 ? 0 : g_cfg.magicScale % count];
        int root = ((g_cfg.magicKey % 12) + 12) % 12;
        if (mode == 3)                                                       // follow the band: the chord's notes (+ the 9th)
        {
            int r = g_jamRoot;
            if (r >= 0 && g_cfg.jam)
            {
                int tc = 0;
                const PianoDaw::ChordType& ct = PianoDaw::ChordTypes(tc)[g_jamType < 0 ? 0 : g_jamType % tc];
                int mask = 1 << ((r + 2) % 12);
                for (int i = 0; i < ct.n; ++i) mask |= 1 << ((r + ct.iv[i]) % 12);
                return PianoDaw::SnapToMask(key, mask);
            }
            mode = 1;                                                        // no band playing: the scale
        }
        if (mode == 1)
        {
            int mask = 0;
            for (int i = 0; i < sc.n; ++i) mask |= 1 << ((root + sc.deg[i]) % 12);
            return PianoDaw::SnapToMask(key, mask);
        }
        // mode 2: the white keys play the scale step by step (C4 = its first note), black keys = the white key below
        static const int whiteIdx[12] = { 0, -1, 1, -1, 2, 3, -1, 4, -1, 5, -1, 6 };
        int pc = key % 12, w = whiteIdx[pc] >= 0 ? whiteIdx[pc] : whiteIdx[pc - 1];
        int d = (key / 12) * 7 + w - 35;                                     // white keys away from C4
        int o = d >= 0 ? d / sc.n : -((-d + sc.n - 1) / sc.n);
        int i = d - o * sc.n;
        int note = 60 + root + o * 12 + sc.deg[i];
        return note < 0 ? 0 : note > 127 ? 127 : note;
    }

    static uint8_t VelocityCurve(uint8_t v)
    {
        float x = (float)v / 127.f;
        switch (g_cfg.velCurve)
        {
        case 1: x = powf(x, 0.6f); break;           // light touch: loud with less force
        case 2: x = powf(x, 1.6f); break;           // heavy touch
        case 3: return 100;                         // always the same
        default: return v;
        }
        int r = (int)(x * 127.f + 0.5f);
        return (uint8_t)(r < 1 ? 1 : r > 127 ? 127 : r);
    }

    static void Input(uint8_t type, uint8_t origCh, uint8_t d1, uint8_t d2, bool fromSong, bool fromPiano)
    {
        if (type == 0x90 && d2 == 0) type = 0x80;
        if (fromPiano && type == 0x90) d2 = VelocityCurve(d2);
        uint8_t key = d1;
        if (!fromSong && (type == 0x90 || type == 0x80))
        {
            if (type == 0x90)
            {
                int k = (int)d1 + g_cfg.transpose;
                if (fromPiano && g_cfg.magicMode && !(g_cfg.jam && d1 < g_cfg.jamSplit)) k = MagicKey(k < 0 ? 0 : k > 127 ? 127 : k);   // Magic Keys
                key = (uint8_t)(k < 0 ? 0 : k > 127 ? 127 : k);
                g_liveMap[d1] = key;
            }
            else key = g_liveMap[d1];
        }

        // the screen
        if (type == 0x90) { g_keyVel[key] = d2 ? d2 : 1; BarOn(key, d2, fromSong, fromSong ? 1 : 0); }
        else if (type == 0x80) { g_keyVel[key] = 0; BarOff(key, fromSong ? 1 : 0); }
        else if (type == 0xB0 && d1 == 64) g_sustain = d2 >= 64;

        // Studio open: special piano keys (by their real place on the piano, before Transpose)
        if (fromPiano && (type == 0x90 || type == 0x80))
        {
            uint8_t how = 0;
            if (type == 0x90)
            {
                if (g_cfg.studio && g_cfg.punchKeys && d1 >= PUNCH_KEY0 && d1 < PUNCH_KEY0 + 16) how = 1;
                else if (g_cfg.studio && g_cfg.drumPads && DrumPadOf(d1) >= 0) how = 2;
                else if (g_cfg.studio && g_cfg.tombola) how = 3;
                else if (g_cfg.jam && g_cfg.jamMemory && d1 == 21) how = 5;                      // A0: the band stops
                else if (g_cfg.jam && d1 < g_cfg.jamSplit) how = 4;                               // the chord hand
                g_special[d1] = how;
            }
            else { how = g_special[d1]; g_special[d1] = 0; }
            if (how == 1)
            {
                LONG fx = d1 - PUNCH_KEY0;
                if (type == 0x90) InterlockedExchange(&g_punchKey, fx);
                else if (g_punchKey == fx) InterlockedExchange(&g_punchKey, -1);
                return;
            }
            if (how == 2) { if (type == 0x90) Push({ 0x90, 0, (uint8_t)DrumPadOf(d1), d2, 3 }); return; }
            if (how == 3) { if (type == 0x90) QueueBall(key, d2); return; }
            if (how == 5) { if (type == 0x90) InterlockedExchange(&g_jamStopReq, 1); return; }
            if (how == 4)
            {
                JamKey(key, type == 0x90);
                if (!g_cfg.jamHearLeft) return;                                                  // only the band plays it
            }
        }

        if (fromPiano)
        {
            if (type == 0x90 || type == 0x80) { RecordEvent(type, key, type == 0x90 ? d2 : 64); DoAction(d1, type == 0x90); }
            else if (type == 0xB0) RecordEvent(type, d1, d2);
        }

        // Windows synth (notes from the piano go there through EngineNote, after chords / arpeggiator)
        uint8_t outCh = fromSong ? origCh : 0;
        bool liveNote = !fromSong && (type == 0x90 || type == 0x80);
        if (liveNote) {}
        else if (type == 0x80) OutSend((uint8_t)(0x80 | outCh), key, 64);
        else if (type == 0x90 || type == 0xB0 || type == 0xE0) OutSend((uint8_t)(type | outCh), type == 0xE0 ? d1 : key, d2);
        else if (type == 0xC0) OutSend((uint8_t)(0xC0 | outCh), d1, 0);

        // our synthesizers
        Event e;
        e.type = type;
        e.ch = fromSong ? (uint8_t)(1 + (origCh & 15)) : 0;
        e.d1 = (type == 0x90 || type == 0x80) ? key : d1;
        e.d2 = d2;
        e.drum = (uint8_t)(fromSong && origCh == 9);
        Push(e);
    }

    // -----------------------------------------------------------------
    //  The piano (MIDI input)
    // -----------------------------------------------------------------
    static HMIDIIN g_in = nullptr;
    static UINT    g_inCount = 0, g_inId = 0;
    static int     g_inDeviceSetting = -1;
    static std::string g_inName, g_status = "off";
    static DWORD   g_lastTry = 0;

    static void CALLBACK MidiProc(HMIDIIN, UINT msg, DWORD_PTR, DWORD_PTR p1, DWORD_PTR)
    {
        if (msg != MIM_DATA) return;
        uint8_t st = (uint8_t)(p1 & 0xFF), d1 = (uint8_t)((p1 >> 8) & 0x7F), d2 = (uint8_t)((p1 >> 16) & 0x7F);
        if (st < 0x80 || st >= 0xF0) return;                       // clock, "still here" pings, system messages
        uint8_t type = st & 0xF0;
        if (type == 0x90 || type == 0x80 || type == 0xB0 || type == 0xE0)
            Input(type, 0, d1, d2, false, true);
    }

    static std::string InName(UINT id)
    {
        MIDIINCAPSA caps{};
        if (midiInGetDevCapsA(id, &caps, sizeof(caps)) != MMSYSERR_NOERROR) return "?";
        return caps.szPname;
    }

    static void CloseInput()
    {
        if (!g_in) return;
        midiInStop(g_in);
        midiInReset(g_in);
        midiInClose(g_in);
        g_in = nullptr;
        ReleaseAllActions();
        for (int k = 0; k < 128; ++k) { g_keyVel[k] = 0; }
        g_sustain = false;
        Push({ 0xB0, 0, 64, 0, 0 });
        Push({ 0xB0, 0, 123, 0, 0 });
        Log::Write("[PIANO] disconnected from %s", g_inName.c_str());
    }

    static void OpenInput()
    {
        CloseInput();
        g_inCount = midiInGetNumDevs();
        g_inDeviceSetting = g_cfg.device;
        if (g_inCount == 0) { g_status = "no MIDI device - piano on and plugged in (USB)?"; return; }

        UINT id = 0;
        if (g_cfg.device > 0)
        {
            if ((UINT)g_cfg.device > g_inCount) { g_status = "there is no MIDI device " + std::to_string(g_cfg.device); return; }
            id = (UINT)g_cfg.device - 1;
        }
        else
        {
            for (UINT i = 0; i < g_inCount; ++i)                         // automatic: prefer a Roland / FP piano
            {
                std::string n = InName(i);
                for (char& c : n) c = (char)toupper((unsigned char)c);
                if (n.find("FP-") != std::string::npos || n.find("FP ") != std::string::npos || n.find("ROLAND") != std::string::npos) { id = i; break; }
            }
        }
        g_inName = InName(id);
        MMRESULT r = midiInOpen(&g_in, id, (DWORD_PTR)&MidiProc, 0, CALLBACK_FUNCTION);
        if (r != MMSYSERR_NOERROR)
        {
            g_in = nullptr;
            if (r == MMSYSERR_ALLOCATED) g_status = g_inName + " is used by another program (close the Roland app / DAW)";
            else g_status = g_inName + " could not be opened (error " + std::to_string(r) + ")";
            Log::Write("[PIANO] %s", g_status.c_str());
            return;
        }
        midiInStart(g_in);
        g_inId = id;
        g_status = g_inName + " connected";
        Log::Write("[PIANO] connected to \"%s\" (MIDI input %u of %u)", g_inName.c_str(), id + 1, g_inCount);
    }

    void Reconnect() { if (!g_init) Init(); g_lastTry = 0; OpenInput(); }
    std::string Status() { return g_cfg.enabled ? g_status : std::string("off"); }

    std::string DeviceName()
    {
        UINT n = midiInGetNumDevs();
        if (g_cfg.device <= 0) return n ? "automatic (" + std::to_string(n) + " found)" : std::string("automatic (none found)");
        if ((UINT)g_cfg.device > n) return "(none)";
        return InName((UINT)g_cfg.device - 1);
    }

    // -----------------------------------------------------------------
    //  SoundFonts
    // -----------------------------------------------------------------
    static std::vector<std::wstring> g_sfFiles;
    static bool   g_sfScanned = false;
    static tsf*   g_tsf = nullptr;                 // the loaded one (guarded by g_synthLock)
    static std::shared_ptr<const std::vector<uint8_t>> g_tsfBytes;
    static int    g_tsfIndex = -1;                 // its file number - 1
    static int    g_tsfPresetSet = -1;
    static volatile LONG g_sfLoading = 0;
    static int    g_sfWant = -1;
    static std::string g_sfStatus = "";

    void ReloadSoundFonts()
    {
        static const wchar_t* exts[] = { L".sf2" };
        std::wstring folder = DllFolder() + L"soundfonts\\";
        CreateDirectoryW(folder.c_str(), nullptr);
        g_sfFiles = ListFiles(folder, exts, 1);
        g_sfScanned = true;
        g_sfWant = -2;                             // load again
        Log::Write("[PIANO] %d SoundFont(s) in soundfonts\\", (int)g_sfFiles.size());
    }

    std::string SoundFontName()
    {
        if (!g_sfScanned) ReloadSoundFonts();
        if (g_sfFiles.empty()) return "(no .sf2 in soundfonts\\)";
        int i = g_cfg.soundfont - 1;
        return i >= 0 && i < (int)g_sfFiles.size() ? Narrow(g_sfFiles[i]) : std::string("(no such file)");
    }

    std::string PresetName()
    {
        if (!g_init) return "-";
        Guard g(g_synthLock);
        if (!g_tsf) return "(no SoundFont loaded)";
        int count = tsf_get_presetcount(g_tsf), i = g_cfg.preset - 1;
        if (i < 0 || i >= count) return "(only " + std::to_string(count) + " instruments)";
        const char* n = tsf_get_presetname(g_tsf, i);
        return n ? std::string(n) : std::string("?");
    }

    struct SfJob { int index; std::wstring path; };

    static DWORD WINAPI SoundFontLoader(LPVOID param)
    {
        SfJob* job = (SfJob*)param;
        int index = job->index;
        std::wstring path = job->path;
        delete job;
        std::string name = Narrow(path.substr(path.find_last_of(L'\\') + 1));
        std::vector<uint8_t> data;
        tsf* f = nullptr;
        if (!ReadFileW(path, data, (size_t)700 * 1024 * 1024))
            g_sfStatus = "could not read " + name + " (too big? keep it under ~300 MB)";
        else
        {
            f = tsf_load_memory(data.data(), (int)data.size());
            if (!f) g_sfStatus = name + " is not a SoundFont the menu can read (or not enough memory)";
            else
            {
                tsf_set_output(f, TSF_STEREO_INTERLEAVED, RATE, 0.f);
                tsf_set_max_voices(f, 128);                           // all memory now, none while playing
                tsf_channel_set_presetindex(f, 0, 0);
                g_sfStatus = name;
            }
        }
        tsf* old = nullptr;
        {
            Guard g(g_synthLock);
            old = g_tsf;
            g_tsf = f;
            if (f) g_tsfBytes = std::make_shared<std::vector<uint8_t>>(std::move(data));
            else g_tsfBytes.reset();
            g_tsfIndex = f ? index : -1;
            g_tsfPresetSet = -1;
        }
        if (old) tsf_close(old);
        Log::Write("[PIANO] SoundFont: %s", g_sfStatus.c_str());
        InterlockedExchange(&g_sfLoading, 0);
        return 0;
    }

    static void SoundFontTick()
    {
        if(g_projectBusy) return;
        if (g_cfg.engine != 2 || g_sfLoading) return;
        if (!g_sfScanned) ReloadSoundFonts();
        int want = g_cfg.soundfont - 1;
        if (want < 0 || want >= (int)g_sfFiles.size()) return;
        if (want == g_tsfIndex && g_sfWant != -2) return;
        if (want == g_sfWant) return;                                  // tried already and it failed
        g_sfWant = want;
        InterlockedExchange(&g_sfLoading, 1);
        g_sfStatus = "loading " + Narrow(g_sfFiles[want]) + " ...";
        SfJob* job = new SfJob{ want, DllFolder() + L"soundfonts\\" + g_sfFiles[want] };
        HANDLE t = CreateThread(nullptr, 0, SoundFontLoader, job, 0, nullptr);
        if (t) CloseHandle(t); else { delete job; InterlockedExchange(&g_sfLoading, 0); }
    }

    static volatile LONG g_quit = 0;

    // -----------------------------------------------------------------
    //  Sampled piano: recordings of your own piano (pianosampler.h)
    //  piano-samples\<set name>\n060_v100.wav ...
    // -----------------------------------------------------------------
    static PianoSampler::Sampler g_sampler;            // guarded by g_synthLock
    static std::vector<std::wstring> g_sets;
    static bool g_setsScanned = false;
    static std::string g_fp10Status = "use your recorded Roland set, or the modeled piano when no set exists";
    static int  g_setLoaded = -1, g_setWant = -1;
    static int  g_setCleanupWant = -1;
    static volatile LONG g_setLoading = 0;
    static std::string g_setStatus;
    static void SetSampleStatus(const std::string& status) { Guard g(g_sampLock); g_setStatus = status; }
    static std::string ReadSampleStatus() { if (!g_init) return ""; Guard g(g_sampLock); return g_setStatus; }

    static std::wstring SamplesFolder() { return DllFolder() + L"piano-samples\\"; }

    void ReloadSampleSets()
    {
        std::wstring folder = SamplesFolder();
        CreateDirectoryW(folder.c_str(), nullptr);
        std::vector<std::wstring> sets;
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW((folder + L"*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE)
        {
            do { if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != L'.') sets.push_back(fd.cFileName); }
            while (FindNextFileW(h, &fd));
            FindClose(h);
        }
        std::sort(sets.begin(), sets.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
        g_sets = sets;
        g_setsScanned = true;
        g_setWant = -2;                                // load the chosen one again
    }

    std::string SampleSetName()
    {
        if (!g_setsScanned) ReloadSampleSets();
        if (g_sets.empty()) return "(none yet - use Sample My Piano)";
        int i = g_cfg.sampleSet - 1;
        return i >= 0 && i < (int)g_sets.size() ? Narrow(g_sets[i]) : std::string("(no such set)");
    }
    std::string FP10SetupStatus() { return g_fp10Status; }
    void UseFP10Setup()
    {
        Init();
        if (!g_setsScanned) ReloadSampleSets();
        size_t bestScore = 0; int best = -1;
        static const wchar_t* ext[] = { L".wav" };
        for (int i = 0; i < (int)g_sets.size(); ++i)
        {
            std::string name = Narrow(g_sets[i]);
            for (char& c : name) c = (char)toupper((unsigned char)c);
            if (name.find("ROLAND") == std::string::npos && name.find("FP-10") == std::string::npos) continue;
            auto files = ListFiles(SamplesFolder() + g_sets[i] + L"\\", ext, 1);
            bool covered[88] = {}; size_t notes = 0, keys = 0;
            for (const auto& file : files)
            {
                int key = 0, velocity = 0;
                if (!PianoSampler::ParseName(Narrow(file).c_str(), key, velocity) || key < 21 || key > 108) continue;
                if (!covered[key - 21]) { covered[key - 21] = true; ++keys; }
                ++notes;
            }
            // A complete keyboard takes precedence over an interrupted capture
            // with many velocity layers but missing keys.
            size_t score = keys * 10000 + notes;
            if (score >= bestScore && notes) { bestScore = score; best = i; }
        }
        g_cfg.velCurve = 0; g_cfg.transpose = 0; g_cfg.layerMode = 0;
        g_cfg.arp = false; g_cfg.chordMode = 0; g_cfg.noteEcho = false;
        g_cfg.sampleKeys = false;
        g_cfg.release = 100; g_cfg.releaseSounds = true; g_cfg.releaseVolume = 100;
        g_cfg.sampleResonance = 20;
        g_cfg.fx = PianoFx::Params(); // keep the stereo tone / room already in the Roland recordings
        if (best >= 0)
        {
            g_cfg.sampleSet = best + 1; g_cfg.engine = 4;
            g_fp10Status = "Recorded Roland: " + Narrow(g_sets[best]);
        }
        else
        {
            g_cfg.engine = 6; g_cfg.model = PianoModel::Params();
            g_cfg.model.ambience = 20;
            g_fp10Status = "Modeled fallback - capture your FP-10 for its actual tone";
        }
    }
    void PrepareFP10Capture()
    {
        g_cfg.sampleQuality = 4; g_cfg.sampleLength = 2;
        g_cfg.sampleRelease = true; g_cfg.sampleMemoryMB = 384;
        g_fp10Status = "FP-10 capture prepared: choose stereo LINE IN, piano Ambience 0 / Brilliance 0; then Start Sampling";
    }

    void ReloadPianoSound() { g_setWant = -2; }
    struct SetJob { int index; std::wstring folder; std::string name; int cleanup; };

    static DWORD WINAPI SampleSetLoader(LPVOID param)
    {
        SetJob* job = (SetJob*)param;
        int index = job->index;
        std::wstring folder = job->folder;
        std::string name = job->name;
        int cleanup = job->cleanup;
        delete job;

        static const wchar_t* exts[] = { L".wav" };
        std::vector<std::wstring> files = ListFiles(folder, exts, 1);
        std::vector<PianoSampler::Sample> samples;
        size_t bytes = 0;
        bool tooBig = false;
        try
        {
            for (const std::wstring& f : files)
            {
                int key = 0, vel = 0;
                std::string n = Narrow(f);
                bool rel = false;
                if (!PianoSampler::ParseName(n.c_str(), key, vel))
                {
                    if (!PianoSampler::ParseReleaseName(n.c_str(), key, vel)) continue;
                    rel = true;
                }
                std::vector<uint8_t> data;
                if (!ReadFileW(folder + f, data, (size_t)64 * 1024 * 1024)) continue;
                PianoSampler::Sample smp;
                if (!PianoSampler::ParseWav(data.data(), data.size(), smp)) continue;
                smp.key = key; smp.vel = vel; smp.release = rel;
                bytes += smp.data.size() * 2;
                if (bytes > (size_t)450 * 1024 * 1024) { tooBig = true; break; }
                samples.push_back(std::move(smp));
            }
        }
        catch (const std::bad_alloc&) { tooBig = true; }

        int count = (int)samples.size(), keys = 0;
        PianoSampler::Sampler loaded;
        if (!tooBig)
        {
            try
            {
                if (cleanup > 0 && !samples.empty())
                {
                    float noiseRms = 0;
                    FILE* info = nullptr;
                    if (_wfopen_s(&info, (folder + L"info.txt").c_str(), L"r") == 0 && info)
                    {
                        char line[512];
                        while (fgets(line, sizeof(line), info)) if (strncmp(line, "noise RMS:", 10) == 0) noiseRms = (float)atof(line + 10);
                        fclose(info);
                    }
                    PianoSampler::Sample silence;
                    std::vector<uint8_t> noiseBytes;
                    bool hasSilence = ReadFileW(folder + L"noise-profile.wav", noiseBytes, 4 * 1024 * 1024) &&
                        PianoSampler::ParseWav(noiseBytes.data(), noiseBytes.size(), silence);
                    auto profile = PianoCleaner::Estimate(samples, noiseRms, hasSilence ? &silence : nullptr);
                    for (int i = 0; i < (int)samples.size(); ++i)
                    {
                        if (g_quit) { InterlockedExchange(&g_setLoading, 0); return 0; }
                        if (i % 8 == 0) SetSampleStatus("removing recorded hiss " + std::to_string(i + 1) + "/" + std::to_string(samples.size()) + " (original WAVs kept)");
                        PianoCleaner::Clean(samples[i], profile, cleanup);
                    }
                    Log::Write("[PIANO] sample cleanup: %d%%, noise %.7f (%d windows)", cleanup, profile.rms, profile.windows);
                }
                keys = loaded.Load(samples);
            }
            catch (const std::bad_alloc&) { tooBig = true; }
        }
        if (tooBig || !keys)
        {
            std::vector<PianoSampler::Sample>().swap(samples);
            SetSampleStatus(tooBig ? name + " cannot fit in memory - previous set kept; use a smaller capture budget"
                                : "no usable notes in " + name + " - previous set kept");
            Log::Write("[PIANO] sample set: %s", ReadSampleStatus().c_str());
            InterlockedExchange(&g_setLoading, 0);
            return 0;
        }
        {
            Guard g(g_synthLock);
            g_sampler.ShareSamples(&loaded); // prepared off the audio thread; recorded tracks retain their own library
            g_setLoaded = index;
        }
        if (!tooBig)
        {
            int rels = 0;
            { Guard g(g_synthLock); rels = g_sampler.ReleaseCount(); }
            if (keys) SetSampleStatus(name + ": " + std::to_string(count - rels) + " notes" + (rels ? " + " + std::to_string(rels) + " release" : std::string()) + ", " + std::to_string(bytes / (1024 * 1024)) + " MB" + (cleanup ? ", hiss cleanup " + std::to_string(cleanup) + "%" : ", raw"));
            else SetSampleStatus("no recordings (n060_v100.wav ...) in " + name);
        }
        Log::Write("[PIANO] sample set: %s", ReadSampleStatus().c_str());
        InterlockedExchange(&g_setLoading, 0);
        return 0;
    }

    static void SampleSetTick()
    {
        if(g_projectBusy) return;
        if (g_cfg.engine != 4 || g_setLoading) return;
        if (!g_setsScanned) ReloadSampleSets();
        int want = g_cfg.sampleSet - 1;
        if (want < 0 || want >= (int)g_sets.size()) return;
        if (g_cfg.sampleCleanup != g_setCleanupWant) g_setWant = -2;
        if (want == g_setLoaded && g_setWant != -2) return;
        if (want == g_setWant) return;                 // tried already and it failed
        g_setWant = want;
        g_setCleanupWant = g_cfg.sampleCleanup;
        InterlockedExchange(&g_setLoading, 1);
        SetSampleStatus("loading " + Narrow(g_sets[want]) + " ...");
        SetJob* job = new SetJob{ want, SamplesFolder() + g_sets[want] + L"\\", Narrow(g_sets[want]), g_cfg.sampleCleanup };
        HANDLE t = CreateThread(nullptr, 0, SampleSetLoader, job, 0, nullptr);
        if (t) CloseHandle(t); else { delete job; InterlockedExchange(&g_setLoading, 0); }
    }

    // -----------------------------------------------------------------
    //  Audio input (an audio cable from the piano's PHONES jack)
    // -----------------------------------------------------------------
    std::string AudioInputName()
    {
        UINT n = waveInGetNumDevs();
        if (g_cfg.audioInput <= 0) return n ? "Windows default (" + std::to_string(n) + " inputs)" : std::string("no audio inputs");
        if ((UINT)g_cfg.audioInput > n) return "(none)";
        WAVEINCAPSA c{};
        if (waveInGetDevCapsA((UINT)g_cfg.audioInput - 1, &c, sizeof(c)) != MMSYSERR_NOERROR) return "?";
        return c.szPname;
    }

    static UINT AudioInputId() { return g_cfg.audioInput > 0 ? (UINT)g_cfg.audioInput - 1 : WAVE_MAPPER; }

    struct LineIn
    {
        HWAVEIN dev = nullptr;
        WAVEHDR hdr[8];
        std::vector<int16_t> buf[8];
        int n = 0, next = 0;
        HANDLE ev = nullptr;
        MMRESULT error = 0;

        bool Open(UINT id, int frames)
        {
            Close();
            WAVEFORMATEX f{};
            f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = 2; f.nSamplesPerSec = RATE; f.wBitsPerSample = 16;
            f.nBlockAlign = 4; f.nAvgBytesPerSec = RATE * 4;
            if (!ev) ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            error = waveInOpen(&dev, id, &f, (DWORD_PTR)ev, 0, CALLBACK_EVENT);
            if (error != MMSYSERR_NOERROR) { dev = nullptr; return false; }
            n = 8; next = 0;
            for (int i = 0; i < n; ++i)
            {
                buf[i].assign((size_t)frames * 2, 0);
                memset(&hdr[i], 0, sizeof(WAVEHDR));
                hdr[i].lpData = (LPSTR)buf[i].data();
                hdr[i].dwBufferLength = (DWORD)(frames * 4);
                waveInPrepareHeader(dev, &hdr[i], sizeof(WAVEHDR));
                waveInAddBuffer(dev, &hdr[i], sizeof(WAVEHDR));
            }
            waveInStart(dev);
            return true;
        }

        // every finished piece, in order, goes to take(samples, frames); then back to Windows
        template<class F> void Poll(F take)
        {
            if (!dev) return;
            for (int k = 0; k < n; ++k)
            {
                WAVEHDR& h = hdr[next];
                if (!(h.dwFlags & WHDR_DONE)) break;
                take(buf[next].data(), (int)(h.dwBytesRecorded / 4));
                h.dwFlags &= ~WHDR_DONE;
                waveInAddBuffer(dev, &h, sizeof(WAVEHDR));
                next = (next + 1) % n;
            }
        }

        void Close()
        {
            if (!dev) return;
            waveInReset(dev);
            for (int i = 0; i < n; ++i) waveInUnprepareHeader(dev, &hdr[i], sizeof(WAVEHDR));
            waveInClose(dev);
            dev = nullptr;
        }

        ~LineIn() { Close(); if (ev) CloseHandle(ev); }
    };

    // -----------------------------------------------------------------
    //  Sample My Piano: plays your piano over USB and records it
    // -----------------------------------------------------------------
    static volatile LONG g_sampling = 0, g_sampCancel = 0, g_sampDone = 0;
    static HANDLE g_sampThread = nullptr;
    static std::string g_sampStatus = "not started", g_sampNewSet;

    static void SampStatus(const std::string& s)
    {
        { Guard g(g_sampLock); g_sampStatus = s; }
        Log::Write("[PIANO] Sample My Piano: %s", s.c_str());
    }

    std::string SamplingStatus()
    {
        if (!g_init) return "not started";
        Guard g(g_sampLock);
        return g_sampStatus;
    }

    static UINT FindPianoOut(std::string& name)
    {
        UINT n = midiOutGetNumDevs(), pick = (UINT)-1;
        for (int pass = 0; pass < 2 && pick == (UINT)-1; ++pass)
            for (UINT i = 0; i < n; ++i)
            {
                MIDIOUTCAPSA c{};
                if (midiOutGetDevCapsA(i, &c, sizeof(c)) != MMSYSERR_NOERROR) continue;
                std::string u = c.szPname;
                for (char& ch : u) ch = (char)toupper((unsigned char)ch);
                bool piano = u.find("FP-") != std::string::npos || u.find("FP ") != std::string::npos || u.find("ROLAND") != std::string::npos;
                bool windows = u.find("MICROSOFT") != std::string::npos || u.find("WAVETABLE") != std::string::npos;
                if ((pass == 0 && piano) || (pass == 1 && !windows)) { pick = i; name = c.szPname; break; }
            }
        return pick;
    }

    static std::vector<int16_t> g_capturePending; // sampling thread only
    // Exact frame counts, retaining the remainder of a device buffer for the
    // next call. No dropped audio at note/release boundaries.
    static bool Collect(LineIn& in, size_t frames, std::vector<int16_t>* into)
    {
        size_t got = 0;
        size_t take = (std::min)(frames, g_capturePending.size() / 2);
        if (into) into->insert(into->end(), g_capturePending.begin(), g_capturePending.begin() + take * 2);
        g_capturePending.erase(g_capturePending.begin(), g_capturePending.begin() + take * 2);
        got += take;
        DWORD start = GetTickCount(), limit = (DWORD)(frames / 44) + 4000;
        while (got < frames)
        {
            if (g_sampCancel || g_quit) return false;
            WaitForSingleObject(in.ev, 30);
            in.Poll([&](const int16_t* d, int fr)
            {
                size_t count = (std::min)(frames - got, (size_t)fr);
                if (into) into->insert(into->end(), d, d + count * 2);
                got += count;
                if (count < (size_t)fr) g_capturePending.insert(g_capturePending.end(), d + count * 2, d + (size_t)fr * 2);
            });
            if (GetTickCount() - start > limit) return false;
        }
        return true;
    }

    static float PeakOf(const std::vector<int16_t>& v, size_t from = 0)
    {
        int p = 0;
        for (size_t i = from; i < v.size(); ++i) { int a = v[i] < 0 ? -v[i] : v[i]; if (a > p) p = a; }
        return (float)p / 32768.f;
    }

    static bool WriteWav(const std::wstring& path, const int16_t* data, size_t frames, int outRate = RATE)
    {
        FILE* f = nullptr;
        if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return false;
        uint32_t bytes = (uint32_t)(frames * 4), riff = 36 + bytes, fmtLen = 16, rate = outRate, byteRate = outRate * 4;
        uint16_t pcm = 1, ch = 2, align = 4, bits = 16;
        fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
        fwrite(&fmtLen, 4, 1, f); fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&rate, 4, 1, f);
        fwrite(&byteRate, 4, 1, f); fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f);
        fwrite("data", 1, 4, f); fwrite(&bytes, 4, 1, f);
        bool ok = fwrite(data, 4, frames, f) == frames;
        fclose(f);
        return ok;
    }

    static float g_lengthScale = 1.f;                  // Sample My Piano: short / normal / long notes
    static const int CAPTURE_STEPS[5] = { 4, 3, 2, 1, 1 };
    static const int CAPTURE_LAYERS[5] = { 2, 3, 4, 3, 5 };
    static const int CAPTURE_VELOCITIES[5][5] = {
        { 60, 110 }, { 40, 80, 120 }, { 30, 60, 90, 127 }, { 40, 80, 120 }, { 20, 45, 70, 95, 127 }
    };

    static float NoteSeconds(int key)                 // bass strings ring much longer than treble ones
    {
        float s = 9.f - (float)(key - 21) * 0.085f;
        s = s < 2.5f ? 2.5f : s > 9.f ? 9.f : s;
        return s * g_lengthScale;
    }
    static float CaptureScale(int quality, int length, bool releases, int budgetMB)
    {
        const float lengths[3] = { 0.6f, 1.f, 1.4f };
        float seconds = 0; int count = 0;
        for (int key = 21; key <= 108; key += CAPTURE_STEPS[quality])
        {
            seconds += (std::max)(2.5f, 9.f - (key - 21) * 0.085f) * CAPTURE_LAYERS[quality]; ++count;
        }
        if ((108 - 21) % CAPTURE_STEPS[quality]) { seconds += 2.5f * CAPTURE_LAYERS[quality]; ++count; }
        float desired = lengths[length];
        // Reserve release recordings and pre-roll. Never offer a set that the
        // loader's 450 MB ceiling cannot open after a lengthy recording run.
        float reserve = releases ? count * 2.f * RATE * 4.f : 0.f;
        float available = ((std::max)(128, (std::min)(400, budgetMB)) - 8.f) * 1024.f * 1024.f - reserve;
        return (std::min)(desired, available / (seconds * RATE * 4.f));
    }
    std::string SamplingPlan()
    {
        int q = (std::max)(0, (std::min)(4, g_cfg.sampleQuality));
        int length = (std::max)(0, (std::min)(2, g_cfg.sampleLength));
        float scale = CaptureScale(q, length, g_cfg.sampleRelease, g_cfg.sampleMemoryMB);
        char b[200];
        sprintf_s(b, "%d velocities, every %d key(s); bass %.1fs, treble %.1fs; budget %d MB%s", CAPTURE_LAYERS[q],
            CAPTURE_STEPS[q], 9.f * scale, 2.5f * scale, g_cfg.sampleMemoryMB,
            scale < (length == 0 ? 0.6f : length == 1 ? 1.f : 1.4f) ? " (length limited to fit)" : "");
        return b;
    }

    // takes out a constant offset some sound cards add (it would click when notes start / stop)
    static void RemoveDc(std::vector<int16_t>& rec, size_t start, size_t end)
    {
        if (end <= start) return;
        double sum[2] = {};
        for (size_t i = start; i < end; ++i) { sum[0] += rec[i * 2]; sum[1] += rec[i * 2 + 1]; }
        for (int c = 0; c < 2; ++c)
        {
            int dc = (int)(sum[c] / (double)(end - start));
            if (dc == 0) continue;
            for (size_t i = start; i < end; ++i)
            {
                int v = rec[i * 2 + c] - dc;
                rec[i * 2 + c] = (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
            }
        }
    }

    // trims a recording to [start, end), fades the end out, removes DC, writes it
    static bool SaveCut(std::vector<int16_t>& rec, size_t start, size_t end, const std::wstring& path, size_t& bytes)
    {
        size_t frames = rec.size() / 2;
        if (end > frames) end = frames;
        if (end <= start + 64) return false;
        RemoveDc(rec, start, end);
        size_t n = end - start, fade = RATE * 3 / 100;
        size_t attackFade = (std::min)(n, (size_t)RATE / 1000);
        for (size_t i = 0; i < attackFade; ++i)
        {
            float g = (float)i / attackFade;
            rec[(start + i) * 2] = (int16_t)(rec[(start + i) * 2] * g);
            rec[(start + i) * 2 + 1] = (int16_t)(rec[(start + i) * 2 + 1] * g);
        }
        if (fade > n) fade = n;
        for (size_t i = 0; i < fade; ++i)
        {
            float g = (float)i / (float)fade;
            size_t j = end - 1 - i;
            rec[j * 2] = (int16_t)(rec[j * 2] * g); rec[j * 2 + 1] = (int16_t)(rec[j * 2 + 1] * g);
        }
        if (!WriteWav(path, &rec[start * 2], n)) return false;
        bytes += n * 4;
        return true;
    }

    static DWORD WINAPI SamplingThread(LPVOID)
    {
        const int* steps = CAPTURE_STEPS; const int* layerCount = CAPTURE_LAYERS;
        const auto& layers = CAPTURE_VELOCITIES;
        int q = g_cfg.sampleQuality < 0 ? 0 : g_cfg.sampleQuality > 4 ? 4 : g_cfg.sampleQuality;
        bool withRelease = g_cfg.sampleRelease;
        g_lengthScale = CaptureScale(q, (std::max)(0, (std::min)(2, g_cfg.sampleLength)), withRelease, g_cfg.sampleMemoryMB);
        g_capturePending.clear();

        auto finish = [](const std::string& msg) { SampStatus(msg); InterlockedExchange(&g_sampling, 0); return (DWORD)0; };

        std::string outName;
        UINT outId = FindPianoOut(outName);
        if (outId == (UINT)-1) return finish("the piano was not found as a MIDI output - is it plugged in with USB?");
        HMIDIOUT mo = nullptr;
        if (midiOutOpen(&mo, outId, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
            return finish("could not send notes to " + outName + " (used by another program?)");
        auto send = [mo](int a, int b, int c) { midiOutShortMsg(mo, (DWORD)a | ((DWORD)b << 8) | ((DWORD)c << 16)); };
        auto quietAll = [&send]() { send(0xB0, 64, 0); send(0xB0, 123, 0); };

        LineIn in;
        if (!in.Open(AudioInputId(), 441))
        {
            midiOutClose(mo);
            return finish("the audio input could not be opened (error " + std::to_string(in.error) + ")");
        }
        quietAll();

        // 1. how quiet is it, 2. how loud is the loudest note
        SampStatus("checking the sound - do not play ...");
        std::vector<int16_t> rec;
        bool ok = Collect(in, RATE / 2, nullptr) && Collect(in, RATE / 2, &rec);
        PianoCapture::Levels noiseLevels = PianoCapture::Measure(rec);
        std::vector<int16_t> silence = rec;
        float noise = noiseLevels.rms;
        rec.clear();
        size_t preTest = 0;
        if (ok)
        {
            ok = Collect(in, RATE / 10, &rec); preTest = rec.size() / 2;
            send(0x90, 36, 127); ok = ok && Collect(in, RATE * 3 / 2, &rec); send(0x80, 36, 0);
        }
        if (ok) ok = Collect(in, RATE, nullptr);
        float loud = PeakOf(rec);
        size_t testOnset = PianoCapture::Onset(rec, noiseLevels, RATE);
        size_t captureLatency = testOnset > preTest && testOnset < rec.size() / 2 ? testOnset - preTest : 0;
        captureLatency += RATE / 250; // restore the onset detector's 4 ms look-behind
        if (captureLatency > RATE / 4) captureLatency = RATE / 4;
        if (!ok) { quietAll(); midiOutClose(mo); return finish(g_sampCancel ? "cancelled" : "no audio arrives from the audio input"); }
        Log::Write("[PIANO] Sample My Piano: noise %.4f, loudest test note %.3f", noise, loud);
        if (loud < 0.02f)
        { quietAll(); midiOutClose(mo); return finish("no piano sound on the audio input - cable in the piano's PHONES jack -> PC line in, right Audio Input chosen, piano volume up?"); }
        if (loud < 0.08f || loud < noise * 30.f)
        { quietAll(); midiOutClose(mo); return finish("piano too quiet / input too noisy for soft velocity layers - raise piano level, reduce input noise; use stereo LINE IN without AGC"); }
        if (loud > 0.97f)
        { quietAll(); midiOutClose(mo); return finish("too loud, the recording would distort - turn the piano's volume down a bit and start again"); }

        // where the recordings go
        SYSTEMTIME t; GetLocalTime(&t);
        std::string clean;
        for (char c : outName) clean += (isalnum((unsigned char)c) || c == '-' || c == ' ') ? c : '_';
        char setName[160];
        sprintf_s(setName, "%s %04d-%02d-%02d %02d-%02d-%02d", clean.empty() ? "My Piano" : clean.c_str(), t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        std::wstring wname(setName, setName + strlen(setName));
        std::wstring folder = SamplesFolder();
        CreateDirectoryW(folder.c_str(), nullptr);
        folder += wname + L"\\";
        CreateDirectoryW(folder.c_str(), nullptr);
        WriteWav(folder + L"noise-profile.wav", silence.data(), silence.size() / 2);

        std::vector<int> keys;
        for (int k = 21; k <= 108; k += steps[q]) keys.push_back(k);
        if (keys.back() != 108) keys.push_back(108);
        // release sounds: every 2nd key is plenty (one is used for its neighbours too)
        std::vector<int> relKeys;
        if (withRelease) { for (size_t i = 0; i < keys.size(); i += (steps[q] == 1 ? 2 : 1)) if (keys[i] < 89) relKeys.push_back(keys[i]); }
        int total = (int)keys.size() * layerCount[q] + (int)relKeys.size(), done = 0, saved = 0, relSaved = 0;
        float secondsLeft = 0.f;
        for (int k : keys) secondsLeft += (NoteSeconds(k) + 0.6f) * layerCount[q];
        for (int k : relKeys) secondsLeft += 0.6f + (k < 60 ? 2.0f : 1.4f) + 0.5f;
        size_t bytes = 0;
        std::string captureError;

        for (int L = 0; L < layerCount[q] && !g_sampCancel && captureError.empty(); ++L)
            for (int key : keys)
            {
                if (g_sampCancel || g_quit) break;
                int vel = layers[q][L];
                char st[160];
                sprintf_s(st, "recording %d / %d: %s%d, velocity %d - about %d min left", done + 1, total,
                          NOTE_NAMES[key % 12], key / 12 - 1, vel, (int)(secondsLeft / 60.f) + 1);
                { Guard g(g_sampLock); g_sampStatus = st; }

                rec.clear();
                if (!Collect(in, RATE / 25, &rec)) { captureError = "audio input stopped / cancelled"; break; }
                bool settled = false;
                for (int attempt = 0; attempt < 50; ++attempt)
                {
                    if (PianoCapture::Measure(rec).rms <= (std::max)(noise * 2.5f, 0.0002f)) { settled = true; break; }
                    rec.clear();
                    if (!Collect(in, RATE / 25, &rec)) break;
                }
                if (!settled) { captureError = "input did not settle between notes - set piano Ambience to 0 and remove input noise / feedback"; break; }
                send(0x90, key, vel);
                bool got = Collect(in, (size_t)(NoteSeconds(key) * RATE), &rec);
                size_t offAt = rec.size() / 2;
                send(0x80, key, 0);
                if (!got || !Collect(in, RATE / 3, &rec)) { captureError = "audio input stopped / cancelled"; break; }
                secondsLeft -= NoteSeconds(key) + 0.6f;

                // cut: from where the note starts to just after letting go, minus a silent end
                size_t frames = rec.size() / 2, onset = PianoCapture::Onset(rec, noiseLevels, RATE);
                auto levels = PianoCapture::Measure(rec);
                if (levels.clipped > 3) { captureError = "clipping at key " + std::to_string(key) + ", velocity " + std::to_string(vel) + ": lower piano / input gain"; break; }
                if (onset == frames) { captureError = "no clear note at key " + std::to_string(key) + ", velocity " + std::to_string(vel) + ": check input / noise level"; break; }
                else
                {
                    size_t start = onset;
                    size_t end = (std::min)(offAt + captureLatency, frames); // held sound only; key-off has its own recording
                    float peak = PeakOf(rec, start * 2);
                    int quiet = (int)((std::max)(peak * 0.0007f, noise * 2.f) * 32768.f) + 2;
                    size_t last = start;
                    for (size_t i = start; i < end; ++i)
                        if (abs(rec[i * 2]) > quiet || abs(rec[i * 2 + 1]) > quiet) last = i;
                    if (last + RATE / 10 < end) end = last + RATE / 10;
                    wchar_t file[64];
                    swprintf_s(file, L"n%03d_v%03d.wav", key, vel);
                    if (SaveCut(rec, start, end, folder + file, bytes)) { ++saved; ++done; }
                    else { captureError = "could not save recording - check free disk space"; break; }
                }
                if (!Collect(in, key < 60 ? RATE / 2 : RATE * 3 / 10, nullptr)) { captureError = "audio input stopped / cancelled"; break; }
            }

        // the sound of letting go: hold a moment, let go, record what follows
        for (int key : relKeys)
        {
            if (g_sampCancel || g_quit || !captureError.empty() || done < (int)keys.size() * layerCount[q]) break;
            char st[160];
            sprintf_s(st, "release sound %d / %d: %s%d - about %d min left", done + 1 - (int)keys.size() * layerCount[q], (int)relKeys.size(),
                      NOTE_NAMES[key % 12], key / 12 - 1, (int)(secondsLeft / 60.f) + 1);
            { Guard g(g_sampLock); g_sampStatus = st; }
            rec.clear();
            if (!Collect(in, RATE / 25, nullptr)) break;
            send(0x90, key, 80);
            if (!Collect(in, RATE * 6 / 10, &rec)) break;                    // held 0.6 s
            size_t offAt = rec.size() / 2;
            send(0x80, key, 0);
            float tailSec = key < 60 ? 2.0f : 1.4f;
            if (!Collect(in, (size_t)(tailSec * RATE), &rec)) break;
            secondsLeft -= 0.6f + tailSec + 0.5f;
            ++done;
            size_t frames = rec.size() / 2;
            size_t start = (std::min)(offAt + captureLatency, frames - 1);
            float peak = PeakOf(rec, start * 2);
            int quiet = (int)(peak * 32768.f * 0.001f) + 2;
            size_t last = start;
            for (size_t i = start; i < frames; ++i)
                if (abs(rec[i * 2]) > quiet || abs(rec[i * 2 + 1]) > quiet) last = i;
            size_t end = last + RATE / 20 < frames ? last + RATE / 20 : frames;
            wchar_t file[64];
            swprintf_s(file, L"r%03d_v080.wav", key);
            if (PianoCapture::Measure(rec).clipped > 3) { captureError = "clipping in release recording - lower piano / input gain"; break; }
            if (peak > (std::max)(0.0002f, noise * 3.f))
            {
                if (SaveCut(rec, start, end, folder + file, bytes)) ++relSaved;
                else { captureError = "could not save release recording - check free disk space"; break; }
            }
            if (!Collect(in, RATE / 2, nullptr)) break;
        }

        quietAll();
        midiOutClose(mo);
        in.Close();

        if (g_sampCancel || done < total || !captureError.empty())
        {
            if (saved == 0) RemoveDirectoryW(folder.c_str());
            return finish((captureError.empty() ? std::string("stopped") : captureError) + " after " + std::to_string(done) + " of " + std::to_string(total) + " recordings" +
                          (saved ? std::string(" (the finished ones are kept)") : std::string()));
        }
        FILE* f = nullptr;
        if (_wfopen_s(&f, (folder + L"info.txt").c_str(), L"w") == 0 && f)
        {
            fprintf(f, "Recorded by the MW3 mod menu (Sample My Piano)\npiano: %s\nrecordings: %d (every %d keys, %d loudness levels)\n"
                       "release sounds: %d\nnoise RMS: %.7f\ninput latency estimate: %.1f ms\nlength scale: %.3f\n"
                       "files: nKEY_vVELOCITY.wav  (key 60 = middle C), rKEY_vVELOCITY.wav = sound of letting go\n",
                    outName.c_str(), saved, steps[q], layerCount[q], relSaved, noise, captureLatency * 1000.0 / RATE, g_lengthScale);
            fclose(f);
        }
        { Guard g(g_sampLock); g_sampNewSet = setName; }
        InterlockedExchange(&g_sampDone, 1);
        return finish("done: " + std::to_string(saved) + " notes + " + std::to_string(relSaved) + " release sounds, " + std::to_string(bytes / (1024 * 1024)) + " MB - now playing as \"Sampled Piano\"");
    }

    void StartSampling()
    {
        Init();
        if (g_sampling) return;
        if (g_sampThread) { CloseHandle(g_sampThread); g_sampThread = nullptr; }
        InterlockedExchange(&g_sampCancel, 0);
        InterlockedExchange(&g_sampling, 1);
        SampStatus("starting ...");
        g_sampThread = CreateThread(nullptr, 0, SamplingThread, nullptr, 0, nullptr);
        if (!g_sampThread) { InterlockedExchange(&g_sampling, 0); SampStatus("could not start"); }
    }

    void CancelSampling() { InterlockedExchange(&g_sampCancel, 1); }

    // -----------------------------------------------------------------
    //  Songs (.mid files) - played on the audio thread
    // -----------------------------------------------------------------
    static std::vector<std::wstring> g_songs;
    static bool g_songsScanned = false;
    static tml_message* g_songAll = nullptr;
    static tml_message* g_songPos = nullptr;
    static LARGE_INTEGER g_songStart{}, g_freq{};
    static volatile bool g_songPlaying = false;
    static std::string g_songStatus = "stopped";
    static unsigned int g_songLength = 0;

    void ReloadSongs()
    {
        static const wchar_t* exts[] = { L".mid", L".midi" };
        std::wstring folder = DllFolder() + L"piano-songs\\";
        CreateDirectoryW(folder.c_str(), nullptr);
        g_songs = ListFiles(folder, exts, 2);
        g_songsScanned = true;
    }

    std::string SongName()
    {
        if (!g_songsScanned) ReloadSongs();
        if (g_songs.empty()) return "(no .mid in piano-songs\\)";
        int i = g_cfg.song - 1;
        return i >= 0 && i < (int)g_songs.size() ? Narrow(g_songs[i]) : std::string("(no such song)");
    }

    static void SongNotesOff()
    {
        for (int c = 0; c < 16; ++c) Input(0xB0, (uint8_t)c, 123, 0, true, false);
        for (int k = 0; k < 128; ++k)
            if (g_keyVel[k]) { g_keyVel[k] = 0; BarOff(k); }
    }

    static void SongStep()                       // audio thread: send every message that is due
    {
        if (!g_songPlaying) return;
        Guard g(g_songLock);
        if (!g_songPlaying || !g_songPos) return;
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        double ms = (double)(now.QuadPart - g_songStart.QuadPart) * 1000.0 / (double)g_freq.QuadPart;
        if (ms < 0) return;
        while (g_songPos && g_songPos->time <= (unsigned int)ms)
        {
            tml_message* m = g_songPos;
            uint8_t ch = (uint8_t)(m->channel & 15), k = (uint8_t)(m->key & 0x7F), v = (uint8_t)(m->velocity & 0x7F);
            switch (m->type)
            {
            case TML_NOTE_ON:        Input(0x90, ch, k, v, true, false); break;
            case TML_NOTE_OFF:       Input(0x80, ch, k, 0, true, false); break;
            case TML_CONTROL_CHANGE: Input(0xB0, ch, (uint8_t)(m->control & 0x7F), (uint8_t)(m->control_value & 0x7F), true, false); break;
            case TML_PROGRAM_CHANGE: Input(0xC0, ch, (uint8_t)(m->program & 0x7F), 0, true, false); break;
            default: break;
            }
            g_songPos = m->next;
        }
        if (!g_songPos)
        {
            g_songPlaying = false;
            g_songStatus = "finished";
            SongNotesOff();
        }
    }

    void StopSong()
    {
        if (!g_init) return;
        {
            Guard g(g_songLock);
            if (!g_songAll) return;
            g_songPlaying = false;
            g_songPos = nullptr;
            tml_free(g_songAll);
            g_songAll = nullptr;
            g_songStatus = "stopped";
        }
        SongNotesOff();
    }

    static void StartAudio();

    void PlaySong()
    {
        Init();
        if (!g_songsScanned) ReloadSongs();
        int i = g_cfg.song - 1;
        if (i < 0 || i >= (int)g_songs.size()) { g_songStatus = "no such song"; return; }
        StopSong();
        std::vector<uint8_t> data;
        if (!ReadFileW(DllFolder() + L"piano-songs\\" + g_songs[i], data, 64 * 1024 * 1024)) { g_songStatus = "could not read the file"; return; }
        tml_message* all = tml_load_memory(data.data(), (int)data.size());
        if (!all) { g_songStatus = "not a MIDI file"; return; }
        unsigned int first = 0, length = 0;
        tml_get_info(all, nullptr, nullptr, nullptr, &first, &length);
        for (int c = 0; c < 16; ++c) Input(0xC0, (uint8_t)c, 0, 0, true, false);     // every channel back to piano (drums on 10)
        StartAudio();
        {
            Guard g(g_songLock);
            g_songAll = all;
            g_songPos = all;
            g_songLength = length;
            QueryPerformanceFrequency(&g_freq);
            QueryPerformanceCounter(&g_songStart);
            g_songStart.QuadPart += g_freq.QuadPart / 4;           // a quarter second to get ready
            g_songPlaying = true;
            g_songStatus = "playing " + Narrow(g_songs[i]);
        }
        Log::Write("[PIANO] playing song \"%s\" (%u s)", Narrow(g_songs[i]).c_str(), length / 1000);
    }

    std::string PlayerStatus()
    {
        if (!g_songPlaying) return g_songStatus;
        LARGE_INTEGER now; QueryPerformanceCounter(&now);
        double ms = (double)(now.QuadPart - g_songStart.QuadPart) * 1000.0 / (double)g_freq.QuadPart;
        int s = ms > 0 ? (int)(ms / 1000) : 0, len = (int)(g_songLength / 1000);
        char t[64]; sprintf_s(t, "%d:%02d / %d:%02d", s / 60, s % 60, len / 60, len % 60);
        return t;
    }

    // -----------------------------------------------------------------
    //  The audio thread: our synthesizers -> speakers (waveOut)
    // -----------------------------------------------------------------
    static PianoSynth::Synth g_synth;
    static PianoSynth::Synth g_layer;                  // layer / split sound
    static PianoDaw::Drums   g_drums;
    static PianoDaw::Click   g_click;
    static PianoDaw::Arp     g_arp;
    static PianoDaw::TeSynth g_te, g_layerTe;          // FM / String / Pulse / Speak / K.O. (main sound and layer)
    static PianoDaw::TeSynth g_koPrev;                 // the Studio's sampler keys (always heard)
    static PianoSynth::Synth g_jamBass, g_jamKeys;     // Jam Band: bass player and keyboard player
    static PianoDaw::TeSynth g_choir;                  // Choir of the Fallen (funfx.cpp)
    static PianoModel::Piano g_model;                  // the modeled grand piano (engine 6)
    static volatile bool g_keepAudio = false;
    static bool g_jamPlaying = false;
    static std::vector<float> g_koSample;              // the current sample (g_synthLock)
    static float g_koSampleRate = 44100.f;

    static PianoDaw::Punch   g_punch;
    static HANDLE g_audioThread = nullptr;
    static volatile LONG g_waveError = 0;
    struct Latency { int buffers, frames; };
    static const Latency LATENCY[4] = { { 3, 128 }, { 3, 256 }, { 4, 441 }, { 6, 512 } };

    // ---- the tempo clock (audio thread; looper data also from the menu, both under g_seqLock) ----
    static double g_beat = 0.0;                        // where the clock is, in beats
    static double BeatsPerFrame() { int b = g_cfg.bpm < 30 ? 30 : g_cfg.bpm > 300 ? 300 : g_cfg.bpm; return (double)b / 60.0 / (double)RATE; }
    static int    BeatsPerBar()   { return g_cfg.beatsPerBar < 1 ? 1 : g_cfg.beatsPerBar > 12 ? 12 : g_cfg.beatsPerBar; }
    static bool   BackingOn()     { return g_cfg.metronome || g_cfg.drums || g_cfg.seqPlay || g_jamPlaying; }

    // Keep the five original TE voice IDs between the original and added instruments.
    static void VoiceOn(PianoSynth::Synth& s, PianoDaw::TeSynth& te, int voice, int key, int vel)
    {
        if (voice >= VOICE_TE_FIRST && voice <= VOICE_KO) te.NoteOn(voice - VOICE_TE_FIRST, key, vel);
        else s.NoteOn(voice > VOICE_KO ? voice - 5 : voice, key, vel);
    }
    static void VoiceOff(PianoSynth::Synth& s, PianoDaw::TeSynth& te, int key) { s.NoteOff(key); te.NoteOff(key); }


    // ---- notes -> sounds ----
    static uint8_t g_count[128];                       // how many sources hold each key "on"
    static uint8_t g_route[128];                       // 1 main sound, 2 layer sound (decided when the key went on)
    static uint8_t g_layerKey[128];
    static volatile uint8_t g_liveHeld[128];           // keys held on the piano right now (audio thread's view)

    // -----------------------------------------------------------------
    //  Studio (pianostudio.h): patterns of the step sequencer, punch-in, Tombola notes
    // -----------------------------------------------------------------
    struct StudioPat { uint8_t drum[Studio::DRUMS][Studio::STEPS]; uint8_t key[Studio::STEPS], vel[Studio::STEPS]; };
    static StudioPat g_pat[Studio::PATTERNS];
    static bool g_patLoaded = false;

    namespace Studio
    {
        uint8_t* DrumSteps(int p, int d) { return g_pat[p & 15].drum[d < 0 ? 0 : d >= DRUMS ? DRUMS - 1 : d]; }
        uint8_t* NoteKeys(int p) { return g_pat[p & 15].key; }
        uint8_t* NoteVels(int p) { return g_pat[p & 15].vel; }
        void ClearPattern(int p) { memset(&g_pat[p & 15], 0, sizeof(StudioPat)); }
        void CopyPattern(int from, int to) { if ((from & 15) != (to & 15)) g_pat[to & 15] = g_pat[from & 15]; }
        void SetPunch(int fx) { InterlockedExchange(&g_punchUi, fx < 0 || fx > 15 ? -1 : fx); }
    }

    static void PatternsDefault()
    {
        memset(g_pat, 0, sizeof(g_pat));
        int count = 0;
        const PianoDaw::Pattern* pre = PianoDaw::Patterns(count);
        for (int p = 0; p < count && p < Studio::PATTERNS; ++p)
            for (int d = 0; d < Studio::DRUMS; ++d)
                for (int s = 0; s < Studio::STEPS; ++s)
                {
                    char c = pre[p].row[d][s];
                    g_pat[p].drum[d][s] = c == 'X' ? (Studio::S_ON | Studio::S_ACCENT) : c == 'x' ? Studio::S_ON : c == 'o' ? (Studio::S_ON | Studio::S_SOFT) : 0;
                }
    }

    static std::wstring PatternsPath() { return DllFolder() + L"studio_patterns.txt"; }

    static void EnsurePatterns()
    {
        if (g_patLoaded) return;
        g_patLoaded = true;
        PatternsDefault();
        std::vector<uint8_t> data;
        if (!ReadFileW(PatternsPath(), data, 1 << 20)) return;
        std::string text(data.begin(), data.end());
        auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
        size_t pos = 0;
        int loaded = 0;
        while (pos < text.size())
        {
            size_t eol = text.find('\n', pos);
            std::string line = text.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
            pos = eol == std::string::npos ? text.size() : eol + 1;
            int n = 0; char body[1024] = "";
            int tone[5];
            if (sscanf_s(line.c_str(), "T %d %d %d %d %d", &tone[0], &tone[1], &tone[2], &tone[3], &tone[4]) == 5 && tone[0] >= 1 && tone[0] <= Studio::DRUMS)
            {
                for (int k = 0; k < 4; ++k) g_cfg.drumTone[tone[0] - 1][k] = tone[k + 1] < 0 ? 0 : tone[k + 1] > 100 ? 100 : tone[k + 1];
                continue;
            }
            int kit = 0;
            if (sscanf_s(line.c_str(), "K %d", &kit) == 1 && line[0] == 'K') { g_cfg.drumKit = kit < 0 ? 0 : kit >= PianoDaw::NUM_KITS ? PianoDaw::NUM_KITS - 1 : kit; continue; }
            if (sscanf_s(line.c_str(), "P %d %1000s", &n, body, (unsigned)sizeof(body)) != 2 || n < 1 || n > Studio::PATTERNS) continue;
            const size_t need = sizeof(StudioPat) * 2;
            if (strlen(body) < need) continue;
            StudioPat sp; uint8_t* b = (uint8_t*)&sp; bool ok = true;
            for (size_t i = 0; i < sizeof(StudioPat) && ok; ++i)
            {
                int hi = hex(body[i * 2]), lo = hex(body[i * 2 + 1]);
                if (hi < 0 || lo < 0) ok = false; else b[i] = (uint8_t)(hi * 16 + lo);
            }
            if (ok) { g_pat[n - 1] = sp; ++loaded; }
        }
        Log::Write("[PIANO] Studio: %d patterns from studio_patterns.txt", loaded);
    }

    namespace Studio
    {
        void SavePatterns()
        {
            if (!g_patLoaded) return;
            FILE* f = nullptr;
            if (_wfopen_s(&f, PatternsPath().c_str(), L"wb") != 0 || !f) return;
            fprintf(f, "// MW3 mod menu - Studio step sequencer patterns (one line each, written by the menu)\n");
            for (int p = 0; p < PATTERNS; ++p)
            {
                fprintf(f, "P %d ", p + 1);
                const uint8_t* b = (const uint8_t*)&g_pat[p];
                for (size_t i = 0; i < sizeof(StudioPat); ++i) fprintf(f, "%02x", b[i]);
                fprintf(f, "\n");
            }
            for (int d = 0; d < DRUMS; ++d)                                   // drum sounds (TONIC page)
                fprintf(f, "T %d %d %d %d %d\n", d + 1, g_cfg.drumTone[d][0], g_cfg.drumTone[d][1], g_cfg.drumTone[d][2], g_cfg.drumTone[d][3]);
            fprintf(f, "K %d\n", g_cfg.drumKit);                             // the drum kit (TONIC page)
            fclose(f);
        }
    }

    // pattern played at step number 'st' (counting from the start, 16 steps per pattern)
    static int PatternAt(long long st)
    {
        int a = (g_cfg.pattern < 1 ? 1 : g_cfg.pattern > 16 ? 16 : g_cfg.pattern) - 1;
        int b = (g_cfg.chainTo < 1 ? 1 : g_cfg.chainTo > 16 ? 16 : g_cfg.chainTo) - 1;
        if (b < a) b = a;
        long long bar = st < 0 ? 0 : st / Studio::STEPS;
        return a + (int)(bar % (long long)(b - a + 1));
    }

    static long long g_skipDrum[Studio::DRUMS] = { -1, -1, -1, -1, -1, -1, -1 }, g_skipNote = -1;
    static bool StudioRecording() { return g_cfg.studio && g_cfg.seqRec && g_cfg.seqPlay; }
    static long long NearestStep(bool& ahead)
    {
        double s = g_beat * 4.0;
        long long st = (long long)floor(s + 0.5);
        ahead = (double)st > s;
        return st;
    }
    static void StudioRecordDrum(int d, int vel)
    {
        if (!StudioRecording()) return;
        bool ahead = false;
        long long st = NearestStep(ahead);
        g_pat[PatternAt(st)].drum[d][st % Studio::STEPS] = (uint8_t)(Studio::S_ON | (vel >= 100 ? Studio::S_ACCENT : vel < 50 ? Studio::S_SOFT : 0));
        if (ahead) g_skipDrum[d] = st;                                   // you just played it: do not play it twice
    }
    static void StudioRecordNote(int key, int vel)
    {
        if (!StudioRecording()) return;
        bool ahead = false;
        long long st = NearestStep(ahead);
        StudioPat& p = g_pat[PatternAt(st)];
        p.key[st % Studio::STEPS] = (uint8_t)key; p.vel[st % Studio::STEPS] = (uint8_t)vel;
        if (ahead) g_skipNote = st;
    }

    namespace Studio
    {
        bool TakeBall(int& key, int& vel)
        {
            if (!g_init) return false;
            Guard g(g_viewLock);
            if (g_ballTail == g_ballHead) return false;
            key = g_ballQ[g_ballTail].key; vel = g_ballQ[g_ballTail].vel;
            g_ballTail = (g_ballTail + 1) % 32;
            return true;
        }
    }

    // the last output samples for the little screen
    static float g_scope[1024];
    static int   g_scopePos = 0;
    namespace Studio
    {
        void GetScope(float* out, int n)
        {
            if (n > 512) n = 512;
            if (!g_init) { for (int i = 0; i < n; ++i) out[i] = 0.f; return; }
            Guard g(g_viewLock);
            for (int i = 0; i < n; ++i) out[i] = g_scope[(g_scopePos - n + i + 2048) % 1024];
        }
    }

    static PianoKeySamples::Bank g_keySamples;
    static PianoKeySamples::Player g_keyPlayer;
    static PianoKeySamples::Slot g_editorSlot;
    static PianoKeySamples::Player g_editorPlayer;
    static PianoFx::Chain g_editorFx;
    static PianoFx::Params g_editorEffect;
    static int g_editorPreset=0;
    static std::string g_editorName;
    static bool g_sampleRoute[128] = {};
    static bool g_sampleBinding = false;
    static PianoKeySamples::Slot g_pendingSample;
    static int g_boundSampleKey = -1;
    static std::vector<std::wstring> g_keySampleFiles;
    static std::string g_keySampleMessage;
    static bool g_keySamplesScanned = false;
    static std::vector<std::pair<std::wstring, std::weak_ptr<const PianoSampler::Sample>>> g_keySampleCache;

    static std::wstring KeySamplesFolder()
    {
        std::wstring folder = DllFolder() + L"key-samples\\";
        CreateDirectoryW(folder.c_str(), nullptr);
        return folder;
    }
    void ReloadKeySamples()
    {
        static const wchar_t* exts[] = { L".wav" };
        g_keySampleFiles = ListFiles(KeySamplesFolder(), exts, 1);
        std::sort(g_keySampleFiles.begin(), g_keySampleFiles.end());
        g_keySamplesScanned = true;
    }
    std::string KeySampleName()
    {
        if (!g_keySamplesScanned) ReloadKeySamples();
        int i = g_cfg.sampleFile - 1;
        return i >= 0 && i < (int)g_keySampleFiles.size() ? Narrow(g_keySampleFiles[i]) : "choose a WAV in key-samples\\";
    }
    std::string KeySampleStatus()
    {
        Init(); Guard g(g_synthLock);
        if (g_sampleBinding) return "play the key to bind (after Transpose / Magic Keys)";
        if (g_boundSampleKey >= 0) return "bound to MIDI key " + std::to_string(g_boundSampleKey) + " - select another sample to bind more";
        return g_keySampleMessage.empty() ? "WAV: 16/24-bit PCM, mono/stereo; effects also use Piano Effects" : g_keySampleMessage;
    }
    std::string KeySampleBindingInfo()
    {
        Init(); Guard g(g_synthLock);
        int k = g_cfg.sampleKey;
        if (k < 0 || k > 127) return "invalid key";
        const auto& slot = g_cfg.samplePitched ? g_keySamples.chromatic : g_keySamples.keys[k];
        if (!slot.sample) return "no sample assigned";
        std::string name = "sample";
        for (const auto& entry : g_keySampleCache)
            if (entry.second.lock() == slot.sample)
                name = Narrow(entry.first.substr(entry.first.find_last_of(L"\\/") + 1));
        return name + ", pitch " + std::to_string(slot.pitch) + ", " + std::to_string(slot.volume) + "%" +
            (slot.oneShot ? ", one shot" : ", gated") + ", filter " + std::to_string(slot.cutoff) + ", drive " + std::to_string(slot.drive);
    }
    static bool LoadKeySample(PianoKeySamples::Slot& slot)
    {
        if (!g_keySamplesScanned) ReloadKeySamples();
        int i = g_cfg.sampleFile - 1;
        if (i < 0 || i >= (int)g_keySampleFiles.size()) { g_keySampleMessage = "no selected WAV - add files to key-samples\\ and Rescan"; return false; }
        std::wstring path = KeySamplesFolder() + g_keySampleFiles[i];
        try
        {
            size_t used = 0;
            for (auto& entry : g_keySampleCache)
            {
                auto sample = entry.second.lock();
                if (sample) used += sample->data.size() * sizeof(int16_t);
                if (sample && entry.first == path) slot.sample = sample;
            }
            if (!slot.sample)
            {
                std::vector<uint8_t> bytes;
                if (!ReadFileW(path, bytes, 32 * 1024 * 1024)) { g_keySampleMessage = "cannot read WAV (maximum file size 32 MB)"; return false; }
                auto sample = std::make_shared<PianoSampler::Sample>();
                if (!PianoSampler::ParseWav(bytes.data(), bytes.size(), *sample)) { g_keySampleMessage = "unsupported WAV - use 16/24-bit PCM, mono/stereo"; return false; }
                if (used + sample->data.size() * sizeof(int16_t) > 256 * 1024 * 1024) { g_keySampleMessage = "sample memory limit (256 MB) - clear unused bindings / tracks"; return false; }
                slot.sample = sample;
                g_keySampleCache.push_back({ path, sample });
            }
            slot.pitch = g_cfg.samplePitch; slot.volume = g_cfg.sampleGain;
            slot.cutoff = g_cfg.sampleCutoff; slot.drive = g_cfg.sampleDrive;
            slot.oneShot = g_cfg.sampleOneShot;
            return true;
        }
        catch (const std::bad_alloc&) { g_keySampleMessage = "not enough memory for sample"; return false; }
    }
    void CancelKeySampleBind()
    {
        Init(); Guard g(g_synthLock);
        g_sampleBinding = false; g_pendingSample = PianoKeySamples::Slot();
        g_boundSampleKey = -1;
    }
    void BindKeySample()
    {
        CancelKeySampleBind();
        PianoKeySamples::Slot slot;
        if (!LoadKeySample(slot)) return;
        Guard g(g_synthLock);
        g_cfg.sampleKeys = true; g_cfg.samplePitched = false;
        g_keySamples.enabled = true; g_keySamples.pitched = false;
        g_pendingSample = slot; g_sampleBinding = true;
    }
    void UsePitchedKeySample()
    {
        CancelKeySampleBind();
        PianoKeySamples::Slot slot;
        if (!LoadKeySample(slot)) return;
        Guard g(g_synthLock);
        g_keySamples.chromatic = slot; g_keySamples.root = g_cfg.sampleRoot;
        g_cfg.sampleKeys = true; g_cfg.samplePitched = true;
        g_keySamples.enabled = true; g_keySamples.pitched = true;
        g_keySampleMessage = "sample across keyboard - root key plays original pitch";
    }
    void UpdateKeySample()
    {
        Init(); Guard g(g_synthLock);
        int k = g_cfg.sampleKey;
        if (k < 0 || k > 127) return;
        auto& slot = g_cfg.samplePitched ? g_keySamples.chromatic : g_keySamples.keys[k];
        slot.pitch = g_cfg.samplePitch; slot.volume = g_cfg.sampleGain;
        slot.cutoff = g_cfg.sampleCutoff; slot.drive = g_cfg.sampleDrive;
        slot.oneShot = g_cfg.sampleOneShot;
        g_boundSampleKey = -1; g_keySampleMessage = "settings applied (new notes); recorded tracks keep their settings";
    }
    void ClearKeySample()
    {
        CancelKeySampleBind(); Guard g(g_synthLock);
        int k = g_cfg.sampleKey;
        if (k < 0 || k > 127) return;
        (g_cfg.samplePitched ? g_keySamples.chromatic : g_keySamples.keys[k]) = PianoKeySamples::Slot();
        g_keyPlayer.AllOff(); g_keySampleMessage = "binding cleared";
    }
    bool SampleEditorLoad(const std::wstring& path)
    {
        Init();
        { Guard g(g_synthLock); g_boundSampleKey=-1; g_keySampleMessage.clear(); }
        try
        {
            std::vector<uint8_t> bytes; auto sample=std::make_shared<PianoSampler::Sample>();
            if(!ReadFileW(path,bytes,32*1024*1024)||!PianoSampler::ParseWav(bytes.data(),bytes.size(),*sample)) throw std::runtime_error("choose a PCM WAV under 32 MB");
            Guard g(g_synthLock); g_editorPlayer.AllOff(); g_editorFx.Clear();
            g_editorSlot=PianoKeySamples::Slot(); g_editorSlot.sample=sample; g_editorName=Narrow(path.substr(path.find_last_of(L"\\/")+1));
            g_editorEffect=PianoFx::Params(); g_editorPreset=0; return true;
        }
        catch(const std::exception& e) { Guard g(g_synthLock); g_keySampleMessage=e.what(); return false; }
    }
    bool SampleEditorLoadSelected()
    {
        if(!g_keySamplesScanned) ReloadKeySamples(); int i=g_cfg.sampleFile-1;
        return i>=0&&i<(int)g_keySampleFiles.size()&&SampleEditorLoad(KeySamplesFolder()+g_keySampleFiles[i]);
    }
    std::wstring SampleEditorFolder() { return KeySamplesFolder(); }
    SampleEditInfo SampleEditorInfo()
    {
        Init(); Guard g(g_synthLock); SampleEditInfo info;
        if(!g_editorSlot.sample) return info;
        const auto& s=*g_editorSlot.sample; info.ready=true; info.frames=s.frames; info.rate=s.rate;
        info.start=g_editorSlot.startFrame; info.end=g_editorSlot.endFrame<0?s.frames:g_editorSlot.endFrame;
        info.pitch=g_editorSlot.pitch; info.volume=g_editorSlot.volume; info.cutoff=g_editorSlot.cutoff; info.drive=g_editorSlot.drive;
        info.oneShot=g_editorSlot.oneShot; info.effect=g_editorPreset; info.amount=g_editorEffect.amount; info.name=g_editorName;
        for(int i=0;i<256;++i) for(int k=(int)((int64_t)i*s.frames/256);k<(int)((int64_t)(i+1)*s.frames/256);k+=(std::max)(1,s.frames/8192))
            info.peaks[i]=(std::max)(info.peaks[i],(std::max)(abs((int)s.data[(size_t)k*2]),abs((int)s.data[(size_t)k*2+1]))/32768.f);
        return info;
    }
    void SampleEditorTrim(int start, int end)
    {
        Init(); Guard g(g_synthLock); if(!g_editorSlot.sample) return;
        int frames=g_editorSlot.sample->frames;
        start=(std::max)(0,(std::min)(frames-1,start)); end=(std::max)(start+1,(std::min)(frames,end));
        g_editorSlot.startFrame=start; g_editorSlot.endFrame=end;
    }
    void SampleEditorSettings(int pitch,int volume,int cutoff,int drive,bool oneShot)
    {
        Init(); Guard g(g_synthLock);
        g_editorSlot.pitch=(std::max)(-48,(std::min)(48,pitch)); g_editorSlot.volume=(std::max)(0,(std::min)(200,volume));
        g_editorSlot.cutoff=(std::max)(0,(std::min)(100,cutoff)); g_editorSlot.drive=(std::max)(0,(std::min)(100,drive)); g_editorSlot.oneShot=oneShot;
    }
    void SampleEditorEffect(int preset,int amount)
    { Init(); Guard g(g_synthLock); g_editorPreset=(std::max)(0,(std::min)((int)FX_PRESETS.size()-1,preset)); g_editorEffect=FxPresetParams(g_editorPreset); g_editorEffect.amount=(std::max)(0,(std::min)(100,amount)); }
    void SampleEditorPreview(bool on) { Init(); if(on) { StartAudio(); g_keepAudio=true; } if(g_audioThread) Push({(uint8_t)(on?0x90:0x80),0,60,127,7}); }
    void SampleEditorBind(bool learn)
    {
        Init(); Guard g(g_synthLock); if(!g_editorSlot.sample) return;
        g_boundSampleKey=-1; g_keySampleMessage.clear();
        if(g_editorPreset) { g_keySampleMessage="Bake FX to copy before binding to keep the editor effect"; return; }
        g_cfg.sampleKeys=true; g_keySamples.enabled=true; g_cfg.samplePitched=false; g_keySamples.pitched=false;
        if(learn) { g_pendingSample=g_editorSlot; g_sampleBinding=true; }
        else if(g_cfg.sampleKey>=0&&g_cfg.sampleKey<128) { g_keySamples.keys[g_cfg.sampleKey]=g_editorSlot; g_boundSampleKey=g_cfg.sampleKey; }
    }
    static std::shared_ptr<PianoSampler::Sample> RenderEditor()
    {
        PianoKeySamples::Slot slot; PianoFx::Params effect; double bpf=0;
        { Guard g(g_synthLock); slot=g_editorSlot; effect=g_editorEffect; bpf=(std::max)(30,(std::min)(300,g_cfg.bpm))/60.0/RATE; }
        if(!slot.sample) throw std::runtime_error("load a sample first");
        int end=slot.endFrame<0?slot.sample->frames:slot.endFrame;
        double duration=(end-slot.startFrame)/(double)slot.sample->rate/pow(2.0,slot.pitch/12.0);
        int frames=(int)ceil((duration+((effect.amount>0&&(effect.delayMix||effect.reverbMix))?8.0:0.0))*RATE);
        if(frames<1||frames>RATE*180) throw std::runtime_error("edited sample must be under three minutes");
        PianoKeySamples::Bank bank; bank.enabled=true; bank.keys[60]=slot; bank.keys[60].oneShot=true;
        PianoKeySamples::Player player; player.On(bank,60,127,RATE);
        PianoFx::Chain chain; chain.Init((float)RATE); std::vector<float> audio((size_t)frames*2,0);
        for(int off=0;off<frames;off+=256) { int n=(std::min)(256,frames-off); player.Render(audio.data()+(size_t)off*2,n); chain.Process(audio.data()+(size_t)off*2,n,effect,off*bpf,bpf); }
        for(int i=0;i<(std::min)(frames,RATE/100);++i) { float fade=i/(float)(RATE/100); audio[(size_t)(frames-1-i)*2]*=fade; audio[(size_t)(frames-1-i)*2+1]*=fade; }
        float peak=0.98f; for(float x:audio) { if(!std::isfinite(x)) throw std::runtime_error("effect produced invalid audio"); peak=(std::max)(peak,fabsf(x)); }
        auto result=std::make_shared<PianoSampler::Sample>(); result->rate=RATE; result->frames=frames; result->data.resize((size_t)frames*2);
        float gain=0.98f/peak; for(size_t i=0;i<audio.size();++i) result->data[i]=(int16_t)roundf(audio[i]*gain*32767.f); return result;
    }
    bool SampleEditorBake()
    {
        Init(); try { auto sample=RenderEditor(); Guard g(g_synthLock); bool shot=g_editorSlot.oneShot; g_editorPlayer.AllOff(); g_editorFx.Clear(); g_editorSlot=PianoKeySamples::Slot(); g_editorSlot.sample=sample; g_editorSlot.oneShot=shot; g_editorEffect=PianoFx::Params(); g_editorPreset=0; g_editorName+=" (edited copy)"; return true; }
        catch(const std::exception& e) { Guard g(g_synthLock); g_keySampleMessage=e.what(); return false; }
    }
    bool SampleEditorExport(const std::wstring& path)
    { Init(); try { auto sample=RenderEditor(); return WriteWav(path,sample->data.data(),sample->frames,sample->rate); } catch(const std::exception& e) { Guard g(g_synthLock); g_keySampleMessage=e.what(); return false; } }

    static void EngineNote(int key, int vel, bool on)
    {
        if (on) g_sampleRoute[key] = g_keyPlayer.On(g_keySamples, key, vel, RATE);
        if (g_sampleRoute[key])
        {
            if (!on) { g_keyPlayer.Off(key); g_sampleRoute[key] = false; }
            return;
        }
        if (on)
        {
            int mode = g_cfg.layerMode;
            uint8_t r = 1;
            if (mode == 1) r = 3;
            else if (mode == 2 && key < g_cfg.splitKey) r = 2;
            g_route[key] = r;
            int k2 = key + 12 * (g_cfg.layerOctave < -2 ? -2 : g_cfg.layerOctave > 2 ? 2 : g_cfg.layerOctave);
            g_layerKey[key] = (uint8_t)(k2 < 0 ? 0 : k2 > 127 ? 127 : k2);
        }
        uint8_t r = g_route[key];
        if (r & 1)
        {
            int engine = g_cfg.engine;
            if (engine == 3) OutSend(on ? 0x90 : 0x80, (uint8_t)key, on ? (uint8_t)vel : 64);
            else if (engine != 0)
            {
                if (engine == 6) { if (on) g_model.NoteOn(key, vel); else g_model.NoteOff(key); }   // the modeled grand (only when it is chosen)
                else if (on)
                {
                    VoiceOn(g_synth, g_te, g_cfg.voice, key, vel);
                    g_sampler.NoteOn(key, vel, RATE);
                    if (g_tsf) tsf_channel_note_on(g_tsf, 0, key, (float)vel / 127.f);
                }
                else
                {
                    VoiceOff(g_synth, g_te, key);
                    g_sampler.NoteOff(key, RATE);
                    if (g_tsf) tsf_channel_note_off(g_tsf, 0, key);
                }
            }
        }
        if (r & 2)
        {
            if (on) VoiceOn(g_layer, g_layerTe, g_cfg.layerVoice, g_layerKey[key], vel);
            else VoiceOff(g_layer, g_layerTe, g_layerKey[key]);
        }
    }

    // ---- looper ----
    //  Every layer of the loop is its own TRACK with its own sound: the instrument,
    //  Synth Lab, layer / split, the K.O. sample and the effects are copied when the
    //  layer is recorded, and the track plays with its own instruments + effects.
    //  The sustain pedal is recorded too and plays back on that track only.
    struct LoopEv { double pos; uint8_t on, key, vel, layer; };       // on: 0 note off, 1 note on, 2 pedal down, 3 pedal up
    enum { EV_OFF = 0, EV_ON = 1, EV_PEDAL_DOWN = 2, EV_PEDAL_UP = 3, EV_PEDAL = 4 };
    enum { LOOP_EMPTY, LOOP_ARMED, LOOP_REC, LOOP_PLAY, LOOP_OVERDUB, LOOP_STOPPED };
    constexpr int MAX_LOOP_TRACKS = LOOP_TRACK_LIMIT;
    static std::vector<LoopEv> g_loop;
    static int    g_loopState = LOOP_EMPTY;
    static double g_loopOrigin = 0.0, g_loopLen = 4.0;
    static bool   g_loopFree = false;                  // free / custom length: not tied to bar lines
    static int    g_loopLayers = 0, g_curLayer = 0;
    static uint8_t g_loopOn[128];                      // notes the loop playback holds on (all tracks, for the screen)
    static uint8_t g_recOpen[128];                     // notes recorded "on" in the layer being recorded
    static int    g_recPedal = 0;                      // full CC64 value, including half pedal
    static int    g_livePedal = 0;                     // the piano's pedal right now (audio thread)
    static double g_qDelta[128];
    static std::string g_loopMsg;
    static DWORD  g_loopFullUntil = 0;

    struct LoopRig
    {
        bool ready = false;                            // has its sound (the layer was recorded)
        // the sound, copied from the settings when the layer was recorded
        int  engine = 1, voice = 0, preset = 1, teA = 50, teB = 50, koStart = 0, release = 100, releaseVolume = 100, sampleResonance = 20;
        bool releaseSounds = true;
        bool koOneShot = false;
        PianoSynth::Lab lab;
        PianoFx::Params fx;
        int fxPreset=0;
        PianoRack::Params inserts;
        PianoRack::Runtime insertRuntime;
        int  layerMode = 0, layerVoice = 6, layerVolume = 60, layerOctave = 0, splitKey = 60;
        int  volume = 100;
        bool mute = false;
        // its own instruments and effects
        PianoSynth::Synth syn, lay;
        PianoDaw::TeSynth te, layTe;
        PianoSampler::Sampler smp;                     // plays the recordings of g_sampler (no second copy)
        PianoKeySamples::Bank samples;
        PianoKeySamples::Player samplePlayer;
        bool sampleRoute[128] = {};
        PianoModel::Piano model;                       // its own modeled grand (the hammer tables are shared)
        PianoModel::Params modelParams;
        tsf* sf = nullptr;                             // a copy of the SoundFont player (shares the SoundFont's data)
        std::shared_ptr<const std::vector<uint8_t>> sfBytes;
        int  sfIndex = -1;
        std::vector<float> ko;                         // its own K.O. sample (a gunshot on one track, a voice on another ...)
        float koRate = 44100.f;
        PianoFx::Chain chain;
        std::vector<float> buf;
        bool blockRendered = false;
        uint8_t cnt[128] = {}, route[128] = {}, layKey[128] = {}, visible[128] = {};
        bool pedal = false;
    };
    static LoopRig* g_rigs[MAX_LOOP_TRACKS] = {};
    struct LoopSection
    {
        std::string name = "Loop 1";
        int repeats = 4, layers = 0;
        double length = 4;
        bool free = false;
        std::vector<LoopEv> events;
        std::array<LoopRig*, MAX_LOOP_TRACKS> rigs{};
    };
    static std::vector<LoopSection> g_sections(1);
    static int g_section = 0, g_queuedSection = -1, g_sectionPasses = 0;
    static bool g_autoSections = false;
    template<class F> static void EachRig(F f)
    { for (auto* r : g_rigs) if (r) f(*r); for (auto& s : g_sections) for (auto* r : s.rigs) if (r) f(*r); }

    static void Play(int key, int vel, bool on, bool record, bool show);

    // game thread, no lock held: make sure track i exists (all memory is taken here, never while playing)
    static LoopRig* NewRig()
    {
        LoopRig* r = new (std::nothrow) LoopRig();
        if (!r) return nullptr;
        try
        {
        r->syn.Init(RATE); r->lay.Init(RATE);
        r->te.Init((float)RATE); r->layTe.Init((float)RATE);
        r->chain.Init((float)RATE);
        r->model.Init((float)RATE);
        r->buf.reserve(4096);
        }
        catch (const std::bad_alloc&) { delete r; return nullptr; }
        return r;
    }
    static void EnsureRig(int i)
    {
        if (i < 0 || i >= MAX_LOOP_TRACKS || g_rigs[i]) return;
        LoopRig* r = NewRig(); if (!r) return;
        Guard g(g_synthLock);
        if (!g_rigs[i]) { r->smp.ShareSamples(&g_sampler); g_rigs[i] = r; r = nullptr; }
        if (r) delete r;
    }

    static void RigAllOff(LoopRig& r)
    {
        if (r.engine == 3) for (int k = 0; k < 128; ++k) if (r.cnt[k]) OutSend(0x80, (uint8_t)k, 64);
        r.syn.AllOff(); r.lay.AllOff(); r.te.AllOff(); r.layTe.AllOff(); r.smp.AllOff(); r.model.AllOff();
        r.samplePlayer.AllOff(); memset(r.sampleRoute, 0, sizeof(r.sampleRoute));
        if (r.sf) tsf_note_off_all(r.sf);
        memset(r.cnt, 0, sizeof(r.cnt));
        memset(r.visible, 0, sizeof(r.visible));
        r.pedal = false;
    }

    // game thread, g_synthLock held: get track i ready for recording (heavy copies happen here)
    static void PrepareRig(int i)
    {
        if (i < 0 || i >= MAX_LOOP_TRACKS || !g_rigs[i]) return;
        LoopRig& r = *g_rigs[i];
        RigAllOff(r);
        r.insertRuntime.Prepare(g_cfg.inserts);
        r.smp.ShareSamples(&g_sampler);
        r.ready = false;
        r.samples = g_keySamples;  // shared WAV data, independent bindings and settings
        r.volume = 100; r.mute = false;
        if (g_tsf && (r.sfBytes != g_tsfBytes || !r.sf))
        {
            if (r.sf) tsf_close(r.sf);
            r.sf = tsf_copy(g_tsf);
            r.sfBytes = g_tsfBytes;
            if (r.sf) { tsf_set_max_voices(r.sf, 64); tsf_channel_set_presetindex(r.sf, 0, 0); }
            r.sfIndex = g_tsfIndex;
        }
        if (g_cfg.voice == VOICE_KO || r.ko.size() != g_koSample.size())
        {
            r.ko = g_koSample;
            r.koRate = g_koSampleRate;
        }
    }

    // any thread, both locks held: the track takes the sound that is set right now (cheap: no memory)
    static void SnapshotRig(int i, const Settings* patch = nullptr)
    {
        if (i < 0 || i >= MAX_LOOP_TRACKS || !g_rigs[i]) return;
        LoopRig& r = *g_rigs[i];
        const Settings& c = patch ? *patch : g_cfg;
        r.samples = g_keySamples;
        r.samples.enabled = c.sampleKeys;
        r.engine = c.engine; r.voice = c.voice; r.preset = c.preset;
        r.teA = c.teA; r.teB = c.teB; r.koStart = c.koStart;
        r.release = c.release; r.releaseSounds = c.releaseSounds; r.releaseVolume = c.releaseVolume;
        r.koOneShot=c.sampleOneShot;
        r.sampleResonance = c.sampleResonance;
        r.lab = c.lab; r.fx = c.fx;
        r.inserts=c.inserts;
        r.fxPreset=c.fxPreset;
        r.modelParams = c.model; r.model.SetParams(r.modelParams);
        r.layerMode = c.layerMode; r.layerVoice = c.layerVoice; r.layerVolume = c.layerVolume; r.layerOctave = c.layerOctave; r.splitKey = c.splitKey;
        if (r.engine == 0 || r.engine == 5) r.engine = g_sampler.Ready() ? 4 : 1;   // piano's own sound / the cable: the loop uses your sampled piano (or the synth)
        r.syn.SetLab(r.lab); r.lay.SetLab(r.lab);
        r.lay.SetGain((float)r.layerVolume / 100.f); r.layTe.SetGain((float)r.layerVolume / 100.f);
        r.te.SetParams(r.teA, r.teB); r.layTe.SetParams(r.teA, r.teB);
        r.te.SetSampleStart(r.koStart); r.layTe.SetSampleStart(r.koStart);
        r.te.SetSampleOneShot(r.koOneShot); r.layTe.SetSampleOneShot(r.koOneShot);
        r.te.SetSample(r.ko.data(), (int)r.ko.size(), r.koRate); r.layTe.SetSample(r.ko.data(), (int)r.ko.size(), r.koRate);
        r.smp.SetRelease(0.35f * (float)(r.release < 10 ? 10 : r.release) / 100.f);
        r.smp.SetReleaseSounds(r.releaseSounds, (float)r.releaseVolume / 100.f);
        r.smp.SetResonance(r.sampleResonance);
        if (r.sf)
        {
            int count = tsf_get_presetcount(r.sf), p = r.preset - 1;
            tsf_channel_set_presetindex(r.sf, 0, p >= 0 && p < count ? p : 0);
        }
        r.ready = true;
    }
    static PianoProject::Patch RigPatch(const LoopRig& r)
    {
        PianoProject::Patch p;
        p.engine=r.engine; p.voice=r.voice; p.preset=r.preset; p.teA=r.teA; p.teB=r.teB; p.koStart=r.koStart;
        p.release=r.release; p.releaseVolume=r.releaseVolume; p.resonance=r.sampleResonance; p.volume=r.volume;
        p.layerMode=r.layerMode; p.layerVoice=r.layerVoice; p.layerVolume=r.layerVolume; p.layerOctave=r.layerOctave; p.splitKey=r.splitKey;
        p.flags=(r.releaseSounds?1u:0u)|(r.mute?2u:0u)|(r.koOneShot?4u:0u); p.koRate=r.koRate; p.lab=r.lab; p.fx=r.fx; p.fxPreset=r.fxPreset; p.model=r.modelParams; return p;
    }
    static PianoProject::Track CaptureRig(const LoopRig& r)
    {
        PianoProject::Track t; t.patch=RigPatch(r); t.samples=r.samples; t.inserts=r.inserts;
        if (r.engine==4) t.piano=r.smp.GetLibrary();
        if (r.engine==2) t.font=r.sfBytes;
        if ((r.engine==4 && !t.piano) || (r.engine==2 && !t.font)) t.patch.engine=1;
        if ((r.voice==VOICE_KO || (r.layerMode && r.layerVoice==VOICE_KO)) && !r.ko.empty()) t.ko=std::make_shared<std::vector<float>>(r.ko);
        return t;
    }
    static void RestoreRig(LoopRig& r, const PianoProject::Track& t, tsf* font)
    {
        const auto& p=t.patch;
        r.insertRuntime.Prepare(t.inserts); r.inserts=t.inserts;
        r.engine=p.engine; r.voice=p.voice; r.preset=p.preset; r.teA=p.teA; r.teB=p.teB; r.koStart=p.koStart;
        r.release=p.release; r.releaseVolume=p.releaseVolume; r.sampleResonance=p.resonance; r.volume=p.volume;
        r.layerMode=p.layerMode; r.layerVoice=p.layerVoice; r.layerVolume=p.layerVolume; r.layerOctave=p.layerOctave; r.splitKey=p.splitKey;
        r.releaseSounds=(p.flags&1)!=0; r.mute=(p.flags&2)!=0; r.koRate=p.koRate; r.lab=p.lab; r.fx=p.fx; r.modelParams=p.model;
        r.fxPreset=p.fxPreset;
        r.koOneShot=(p.flags&4)!=0;
        r.samples=t.samples; r.smp.UseLibrary(t.piano); r.sfBytes=t.font;
        if(t.ko) r.ko=*t.ko;
        if(font) { r.sf=tsf_copy(font); if(!r.sf) throw std::bad_alloc(); tsf_set_max_voices(r.sf,64); tsf_channel_set_presetindex(r.sf,0,r.preset-1); }
        r.syn.SetLab(r.lab); r.lay.SetLab(r.lab); r.model.SetParams(r.modelParams);
        r.lay.SetGain(r.layerVolume/100.f); r.layTe.SetGain(r.layerVolume/100.f);
        r.te.SetParams(r.teA,r.teB); r.layTe.SetParams(r.teA,r.teB);
        r.te.SetSampleStart(r.koStart); r.layTe.SetSampleStart(r.koStart);
        r.te.SetSampleOneShot(r.koOneShot); r.layTe.SetSampleOneShot(r.koOneShot);
        r.te.SetSample(r.ko.data(),(int)r.ko.size(),r.koRate); r.layTe.SetSample(r.ko.data(),(int)r.ko.size(),r.koRate);
        r.smp.SetRelease(0.35f*r.release/100.f); r.smp.SetReleaseSounds(r.releaseSounds,r.releaseVolume/100.f); r.smp.SetResonance(r.sampleResonance);
        r.ready=true;
    }
    static void DeleteRig(LoopRig* r) { if(r) { if(r->sf) tsf_close(r->sf); delete r; } }

    static void RigNote(LoopRig& r, int key, int vel, bool on)
    {
        if (key < 0 || key > 127) return;
        if (on) { if (r.cnt[key] == 255 || r.cnt[key]++ != 0) return; }
        else { if (!r.cnt[key] || --r.cnt[key] != 0) return; }
        if (on) r.sampleRoute[key] = r.samplePlayer.On(r.samples, key, vel, RATE);
        if (r.sampleRoute[key])
        {
            if (!on) { r.samplePlayer.Off(key); r.sampleRoute[key] = false; }
            return;
        }
        if (on)
        {
            uint8_t rt = 1;
            if (r.layerMode == 1) rt = 3;
            else if (r.layerMode == 2 && key < r.splitKey) rt = 2;
            r.route[key] = rt;
            int k2 = key + 12 * (r.layerOctave < -2 ? -2 : r.layerOctave > 2 ? 2 : r.layerOctave);
            r.layKey[key] = (uint8_t)(k2 < 0 ? 0 : k2 > 127 ? 127 : k2);
        }
        uint8_t rt = r.route[key];
        if (rt & 1)
        {
            if (r.engine == 3) OutSend(on ? 0x90 : 0x80, (uint8_t)key, on ? (uint8_t)vel : 64);
            else if (r.engine == 2 && r.sf) { if (on) tsf_channel_note_on(r.sf, 0, key, (float)vel / 127.f); else tsf_channel_note_off(r.sf, 0, key); }
            else if (r.engine == 4 && r.smp.Ready()) { if (on) r.smp.NoteOn(key, vel, RATE); else r.smp.NoteOff(key, RATE); }
            else if (r.engine == 6) { if (on) r.model.NoteOn(key, vel); else r.model.NoteOff(key); }
            else { if (on) VoiceOn(r.syn, r.te, r.voice, key, vel); else VoiceOff(r.syn, r.te, key); }
        }
        if (rt & 2)
        {
            if (on) VoiceOn(r.lay, r.layTe, r.layerVoice, r.layKey[key], vel);
            else VoiceOff(r.lay, r.layTe, r.layKey[key]);
        }
    }

    static void RigPedal(LoopRig& r, int amount)
    {
        bool down = amount >= 64;
        r.pedal = down;
        r.syn.Sustain(down); r.lay.Sustain(down); r.te.Sustain(down); r.layTe.Sustain(down);
        r.smp.Pedal((float)amount / 127.f, RATE);
        r.model.Pedal((float)amount / 127.f);
        if (r.sf) tsf_channel_midi_control(r.sf, 0, 64, amount);
        if (r.engine == 3) OutSend(0xB0, 64, (uint8_t)amount);
    }

    // audio thread: one small piece of every track's sound (into its own buffer)
    static void RigRender(LoopRig& r, float* out, int n)
    {
        r.blockRendered = true;
        r.samplePlayer.Render(out, n);
        if (r.engine == 2 && r.sf) tsf_render_float(r.sf, out, n, 1);
        else if (r.engine == 4 && r.smp.Ready()) r.smp.Render(out, n);
        else if (r.engine == 6) r.model.Render(out, n);
        else { r.syn.Render(out, n); r.te.Render(out, n); }
        if (r.layerMode) { r.lay.Render(out, n); r.layTe.Render(out, n); }
    }

    static bool RigPlays(int i) { return g_rigs[i] && g_rigs[i]->ready && i < g_loopLayers && g_loopState != LOOP_EMPTY; }

    static double LoopPos(double beat)
    {
        double p = fmod(beat - g_loopOrigin, g_loopLen);
        return p < 0 ? p + g_loopLen : p;
    }

    // the length that is set (in beats); 1e9 = free (closed by pressing Record again)
    static double SetLoopBeats()
    {
        static const int bars[4] = { 1, 2, 4, 8 };
        int m = g_cfg.loopBars < 0 ? 0 : g_cfg.loopBars > 6 ? 6 : g_cfg.loopBars;
        if (m <= 3) return (double)(bars[m] * BeatsPerBar());
        if (m == 4) return 1e9;
        if (m == 5) return (double)(g_cfg.loopBeats < 1 ? 1 : g_cfg.loopBeats > 256 ? 256 : g_cfg.loopBeats) / 4.0;   // custom: quarter beats
        int tenths = g_cfg.loopTenths < 2 ? 2 : g_cfg.loopTenths > 1800 ? 1800 : g_cfg.loopTenths;                    // custom: seconds
        double bpm = (double)(g_cfg.bpm < 30 ? 30 : g_cfg.bpm > 300 ? 300 : g_cfg.bpm);
        return (double)tenths / 10.0 * bpm / 60.0;
    }

    static void LoopShow(int key, int vel, bool on)    // the keyboard / trails show what the loop plays
    {
        if (on) { if (!g_liveHeld[key]) g_keyVel[key] = (uint8_t)(vel ? vel : 1); BarOn(key, vel, true, 3); }
        else if (!g_loopOn[key]) { if (!g_liveHeld[key] && !g_count[key]) g_keyVel[key] = 0; BarOff(key, 3); }
    }

    static void LoopNotesOff()                         // whatever the loop playback holds
    {
        for (LoopRig* r : g_rigs) if (r) RigAllOff(*r);
        for (int k = 0; k < 128; ++k) if (g_loopOn[k]) { g_loopOn[k] = 0; LoopShow(k, 0, false); }
    }

    static void LoopRecordPedal(int amount);

    static void LoopStartRecording()
    {
        double bar = (double)BeatsPerBar();
        g_loopFree = g_cfg.loopBars >= 4;
        if (BackingOn()) g_loopOrigin = g_loopFree ? g_beat : floor(g_beat / bar + 0.5) * bar;   // bars: to the nearest bar line of the beat that runs
        else { g_beat = 0.0; g_loopOrigin = 0.0; }                                                // nothing running: the clock starts with you
        g_loopLen = SetLoopBeats();
        g_curLayer = 0;
        memset(g_recOpen, 0, sizeof(g_recOpen));
        g_recPedal = false;
        g_loopState = LOOP_REC;
        if (g_livePedal) LoopRecordPedal(g_livePedal);
    }

    // a recorded layer is finished: notes still held (and the pedal) get their "off" now; the track takes its sound
    static void LoopCloseLayer(double pos)
    {
        bool any = false;
        for (const LoopEv& e : g_loop) if (e.layer == g_curLayer && e.on == EV_ON) { any = true; break; }
        for (int k = 0; k < 128; ++k)
            while (g_recOpen[k]) { --g_recOpen[k]; g_loop.push_back({ pos, EV_OFF, (uint8_t)k, 0, (uint8_t)g_curLayer }); }
        if (g_recPedal) { g_loop.push_back({ pos, EV_PEDAL_UP, 64, 0, (uint8_t)g_curLayer }); g_recPedal = false; }
        if (any)
        {
            g_loopLayers = g_curLayer + 1;
            SnapshotRig(g_curLayer);
        }
        else                                                                       // nothing played: no layer (the pedal alone does not count)
        {
            int drop = g_curLayer;
            if (drop < MAX_LOOP_TRACKS && g_rigs[drop])
            { g_rigs[drop]->samples = PianoKeySamples::Bank(); g_rigs[drop]->smp.ShareSamples(nullptr); }
            g_loop.erase(std::remove_if(g_loop.begin(), g_loop.end(), [drop](const LoopEv& e) { return e.layer == drop; }), g_loop.end());
        }
    }

    static double LoopRecPos()
    {
        double pos = g_beat - g_loopOrigin;
        if (pos < 0) pos = 0;
        if (g_loopState == LOOP_OVERDUB) pos = LoopPos(g_beat);
        return pos;
    }
    // Both engine locks held. Only swap prepared storage at a boundary: no
    // sample copies, allocations or disk reads occur in the audio callback.
    static void SwitchSection(int next, double origin, bool play)
    {
        if (next < 0 || next >= (int)g_sections.size() || next == g_section) return;
        LoopNotesOff();
        auto& old = g_sections[g_section];
        old.layers = g_loopLayers; old.length = g_loopLen < 1e8 ? g_loopLen : 4; old.free = g_loopFree;
        old.events.swap(g_loop);
        for (int i = 0; i < MAX_LOOP_TRACKS; ++i) std::swap(old.rigs[i], g_rigs[i]);
        g_section = next;
        auto& section = g_sections[g_section];
        section.events.swap(g_loop);
        for (int i = 0; i < MAX_LOOP_TRACKS; ++i) std::swap(section.rigs[i], g_rigs[i]);
        for (auto* r : g_rigs) if (r) { r->chain.Clear(); r->insertRuntime.Clear(); }
        g_loopLayers = section.layers; g_loopLen = section.length; g_loopFree = section.free;
        g_loopOrigin = origin; g_curLayer = g_loopLayers;
        g_loopState = g_loopLayers ? (play ? LOOP_PLAY : LOOP_STOPPED) : LOOP_EMPTY;
        g_queuedSection = -1; g_sectionPasses = 0;
        memset(g_recOpen, 0, sizeof(g_recOpen)); g_recPedal = 0;
    }

    static void LoopRecordEvent(int key, int vel, bool on)
    {
        if (g_loopState == LOOP_ARMED && on) LoopStartRecording();
        if (g_loopState != LOOP_REC && g_loopState != LOOP_OVERDUB) return;
        if (!on && !g_recOpen[key]) return;                                    // its "on" was before the recording
        double pos = LoopRecPos();
        static const double Q[3] = { 0.0, 0.5, 0.25 };
        double q = Q[g_cfg.loopQuantize < 0 ? 0 : g_cfg.loopQuantize > 2 ? 2 : g_cfg.loopQuantize];
        if (on)
        {
            double qp = q > 0 ? floor(pos / q + 0.5) * q : pos;
            g_qDelta[key] = qp - pos;
            pos = qp;
            ++g_recOpen[key];
        }
        else
        {
            pos += g_qDelta[key];
            --g_recOpen[key];
        }
        if (g_loopState == LOOP_OVERDUB || g_loopLen < 1e8) { pos = fmod(pos, g_loopLen); if (pos < 0) pos += g_loopLen; }
        if (g_loop.size() < 200000) g_loop.push_back({ pos, (uint8_t)(on ? EV_ON : EV_OFF), (uint8_t)key, (uint8_t)vel, (uint8_t)g_curLayer });
    }

    // the sustain pedal, exactly when it was pressed / let go (never quantized)
    static void LoopRecordPedal(int amount)
    {
        if (!g_cfg.loopPedal) return;
        if (g_loopState != LOOP_REC && g_loopState != LOOP_OVERDUB) return;
        if (amount == g_recPedal) return;
        double pos = LoopRecPos();
        if (g_loopState == LOOP_OVERDUB || g_loopLen < 1e8) { pos = fmod(pos, g_loopLen); if (pos < 0) pos += g_loopLen; }
        g_recPedal = amount;
        if (g_loop.size() < 200000) g_loop.push_back({ pos, EV_PEDAL, 64, (uint8_t)amount, (uint8_t)g_curLayer });
    }

    // fires the loop's notes between two clock positions, each on its own track
    static void LoopFire(double b0, double b1)
    {
        if (g_loopState != LOOP_PLAY && g_loopState != LOOP_OVERDUB) return;
        double p0 = LoopPos(b0), p1 = p0 + (b1 - b0);
        for (int pass = 0; pass < 2; ++pass)
        {
            double lo = pass == 0 ? p0 : 0.0, hi = pass == 0 ? (p1 < g_loopLen ? p1 : g_loopLen) : p1 - g_loopLen;
            if (hi <= lo) continue;
            for (const LoopEv& e : g_loop)
            {
                if (e.pos < lo || e.pos >= hi) continue;
                if (g_loopState == LOOP_OVERDUB && e.layer == g_curLayer) continue;    // just played live
                if (e.layer >= MAX_LOOP_TRACKS || !RigPlays(e.layer)) continue;
                LoopRig& r = *g_rigs[e.layer];
                switch (e.on)
                {
                case EV_ON:
                    RigNote(r, e.key, e.vel, true);
                    if (!r.mute) { if (g_loopOn[e.key] < 255) ++g_loopOn[e.key]; if (r.visible[e.key] < 255) ++r.visible[e.key]; LoopShow(e.key, e.vel, true); }
                    break;
                case EV_OFF:
                    if (r.visible[e.key]) { --r.visible[e.key]; if (g_loopOn[e.key]) --g_loopOn[e.key]; LoopShow(e.key, 0, false); }
                    RigNote(r, e.key, 0, false);
                    break;
                case EV_PEDAL_DOWN: RigPedal(r, 127); break;
                case EV_PEDAL_UP:   RigPedal(r, 0); break;
                case EV_PEDAL:      RigPedal(r, e.vel); break;
                default: break;
                }
            }
            if (pass == 0 && p1 >= g_loopLen)
            {
                ++g_sectionPasses;
                int next = g_queuedSection;
                if (next < 0 && g_autoSections && g_loopState == LOOP_PLAY && g_sectionPasses >= g_sections[g_section].repeats)
                    for (int step = 1; step < (int)g_sections.size(); ++step)
                    { int candidate = (g_section + step) % (int)g_sections.size(); if (g_sections[candidate].layers) { next = candidate; break; } }
                if (next >= 0 && next != g_section && g_loopState == LOOP_PLAY)
                {
                    double boundary = b0 + g_loopLen - p0;
                    SwitchSection(next, boundary, true);
                    LoopFire(boundary, b1); return;
                }
            }
        }
    }

    // ---- every note that should sound goes through here ----
    static void Play(int key, int vel, bool on, bool record, bool show)
    {
        if (key < 0 || key > 127) return;
        if (on)
        {
            if (g_count[key] < 255 && g_count[key]++ == 0) EngineNote(key, vel, true);
        }
        else
        {
            if (!g_count[key]) return;
            if (--g_count[key] == 0) EngineNote(key, 0, false);
        }
        if (record) LoopRecordEvent(key, vel, on);
        if (show)
        {
            if (on) { if (!g_liveHeld[key]) g_keyVel[key] = (uint8_t)(vel ? vel : 1); BarOn(key, vel, true, 2); }
            else if (!g_count[key]) { if (!g_liveHeld[key] && !g_loopOn[key]) g_keyVel[key] = 0; BarOff(key, 2); }
        }
    }

    static void AllPlayOff()
    {
        for (int k = 0; k < 128; ++k) if (g_count[k]) { g_count[k] = 1; Play(k, 0, false, false, true); }
        memset(g_loopOn, 0, sizeof(g_loopOn));
    }

    // ---- arpeggiator ----
    static int    g_arpNotes[16], g_arpNumOn = 0;
    static double g_arpNext = -1.0, g_arpOffAt = -1.0;
    static bool   g_arpRelatch = false;
    static int    g_arpLiveHeld = 0;

    static void ArpNotesOff()
    {
        for (int i = 0; i < g_arpNumOn; ++i) Play(g_arpNotes[i], 0, false, true, true);
        g_arpNumOn = 0;
        g_arpOffAt = -1.0;
    }

    static double ArpStepBeats()
    {
        static const double len[6] = { 1.0, 0.5, 0.25, 0.125, 1.0 / 3.0, 1.0 / 6.0 };
        return len[g_cfg.arpRate < 0 ? 0 : g_cfg.arpRate > 5 ? 5 : g_cfg.arpRate];
    }

    static void ArpTick(double b0, double b1)
    {
        bool active = g_cfg.arp && !g_arp.Empty();
        if (!g_cfg.arp && !g_arp.Empty()) { g_arp.Clear(); g_arpLiveHeld = 0; }
        if (!g_cfg.arpLatch && g_arpLiveHeld == 0 && !g_arp.Empty()) g_arp.Clear();     // latch was switched off
        if (!active)
        {
            if (g_arpNumOn) ArpNotesOff();
            g_arpNext = -1.0;
            return;
        }
        double step = ArpStepBeats();
        if (g_arpNext < 0)                                                   // first key: start now, or on the beat that is running
        {
            bool synced = BackingOn() || g_loopState == LOOP_PLAY || g_loopState == LOOP_OVERDUB;
            g_arpNext = synced ? ceil(b0 / step - 1e-9) * step : b0;
        }
        if (g_arpOffAt >= 0 && g_arpOffAt < b1) ArpNotesOff();
        if (g_arpNext < b1)
        {
            if (g_arpNumOn) ArpNotesOff();
            int notes[16], vels[16];
            int n = g_arp.Next(g_cfg.arpPattern, g_cfg.arpOctaves, notes, vels);
            for (int i = 0; i < n; ++i) { Play(notes[i], vels[i], true, true, true); g_arpNotes[g_arpNumOn++] = notes[i]; }   // each with its own velocity
            int gate = g_cfg.arpGate < 5 ? 5 : g_cfg.arpGate > 100 ? 100 : g_cfg.arpGate;
            g_arpOffAt = g_arpNext + step * (double)gate / 100.0 * 0.98;
            g_arpNext += step;
            if (g_arpNext < b0) g_arpNext = ceil(b0 / step) * step;           // tempo jumped
        }
    }

    // ---- Capture MIDI (like Ableton Live): everything played is remembered, even without recording ----
    struct CapEv { double sec, beat; bool clock; uint8_t on, key, vel; };
    static std::vector<CapEv> g_cap;                   // g_recLock
    static std::string g_capMsg;
    static double NowSec() { static LARGE_INTEGER f{}; if (!f.QuadPart) QueryPerformanceFrequency(&f); LARGE_INTEGER t; QueryPerformanceCounter(&t); return (double)t.QuadPart / (double)f.QuadPart; }
    static void CaptureEvent(int key, int vel, bool on, double beat, bool clock)
    {
        Guard g(g_recLock);
        if (g_cap.size() >= 40000) g_cap.erase(g_cap.begin(), g_cap.begin() + 10000);
        g_cap.push_back({ NowSec(), beat, clock, (uint8_t)(on ? 1 : 0), (uint8_t)key, (uint8_t)vel });
    }

    // ---- Note Echo (like Ableton Live's MIDI effect): every note comes back in time, quieter, maybe higher ----
    struct EchoEv { double beat; int key, vel; bool on; };
    static std::vector<EchoEv> g_echo;                 // audio thread
    static double EchoStep()
    {
        static const double T[5] = { 0.25, 0.5, 0.75, 1.0, 1.0 / 3.0 };
        return T[g_cfg.echoTime < 0 ? 0 : g_cfg.echoTime > 4 ? 4 : g_cfg.echoTime];
    }
    static void EchoSchedule(int key, int vel)
    {
        if (!g_cfg.noteEcho || g_echo.size() > 400) return;
        double step = EchoStep();
        float fb = (float)(g_cfg.echoFeedback < 5 ? 5 : g_cfg.echoFeedback > 100 ? 100 : g_cfg.echoFeedback) / 100.f;
        int reps = g_cfg.echoRepeats < 1 ? 1 : g_cfg.echoRepeats > 12 ? 12 : g_cfg.echoRepeats;
        float v = (float)vel;
        for (int r = 1; r <= reps; ++r)
        {
            v *= fb;
            int k = key + r * g_cfg.echoPitch;
            if (v < 4.f || k < 0 || k > 127) break;
            g_echo.push_back({ g_beat + step * r, k, (int)v, true });
        }
    }

    // ---- a key on the piano ----
    static int8_t g_liveChord[128];                    // chord mode used when the key went down
    static bool g_liveSample[128] = {};
    static bool   g_liveArp[128];                      // went to the arpeggiator

    static void LiveNote(int key, int vel, bool on)
    {
        if (on && g_sampleBinding)
        {
            g_keySamples.keys[key] = g_pendingSample;
            g_pendingSample = PianoKeySamples::Slot();
            g_sampleBinding = false; g_boundSampleKey = key;
            g_cfg.sampleKey = key;
        }
        if (on) g_liveSample[key] = g_keySamples.Get(key) != nullptr;
        if (g_liveSample[key])
        {
            CaptureEvent(key, vel, on, g_beat, BackingOn() || g_loopState == LOOP_PLAY || g_loopState == LOOP_OVERDUB);
            Play(key, vel, on, true, false);
            if (!on) g_liveSample[key] = false;
            return;
        }
        if (on) StudioRecordNote(key, vel);                    // Studio REC: into the note track
        CaptureEvent(key, vel, on, g_beat, BackingOn() || g_loopState == LOOP_PLAY || g_loopState == LOOP_OVERDUB);
        if (on) EchoSchedule(key, vel);
        int offs[6];
        int mode = on ? g_cfg.chordMode : g_liveChord[key];
        int n = PianoDaw::ChordNotes(mode, offs);
        bool arp = on ? g_cfg.arp : g_liveArp[key];
        if (on)
        {
            g_liveChord[key] = (int8_t)mode;
            g_liveArp[key] = arp;
            g_liveHeld[key] = 1;
            if (arp)
            {
                if (g_arpRelatch) { g_arp.Clear(); g_arpRelatch = false; }
                ++g_arpLiveHeld;
            }
        }
        else
        {
            g_liveHeld[key] = 0;
            if (arp && g_arpLiveHeld > 0 && --g_arpLiveHeld == 0 && g_cfg.arpLatch) g_arpRelatch = true;   // next key starts a new chord
        }
        for (int i = 0; i < n; ++i)
        {
            int k = key + offs[i];
            if (k < 0 || k > 127) continue;
            if (arp)
            {
                if (on) g_arp.Add(k, vel);
                else if (!g_cfg.arpLatch) g_arp.Remove(k);
            }
            else Play(k, vel, on, true, offs[i] != 0);
        }
    }

    static void LiveAllOff()
    {
        g_arp.Clear(); g_arpLiveHeld = 0; g_arpRelatch = false;
        ArpNotesOff();
        g_echo.clear();
        AllPlayOff();
        memset((void*)g_liveHeld, 0, sizeof(g_liveHeld));
        g_synth.AllOff(); g_sampler.AllOff(); g_layer.AllOff(); g_te.AllOff(); g_layerTe.AllOff(); g_model.AllOff();
        g_keyPlayer.AllOff(); memset(g_sampleRoute, 0, sizeof(g_sampleRoute));
        g_editorPlayer.AllOff(); g_editorFx.Clear();
        memset(g_liveSample, 0, sizeof(g_liveSample));
        if (g_tsf) tsf_note_off_all(g_tsf);
        LoopNotesOff();
        for(int key=0;key<128;++key) { g_keyVel[key]=0; BarOff(key); }
    }

    // ---- what the sequencer does in one small piece of audio ----
    static bool   g_lastBacking = false;
    static Transport g_transport;                      // copy for the screen (g_viewLock)

    // ---- Jam Band (audio thread) ----
    static int    g_jamBassKey = -1, g_jamChord[6], g_jamChordN = 0;
    static int    g_jamPlayedRoot = -1, g_jamPlayedType = -1;
    static double g_jamChordOff = -1.0, g_jamIdleSince = -1.0;

    static void JamChordOff()
    {
        for (int i = 0; i < g_jamChordN; ++i) g_jamKeys.NoteOff(g_jamChord[i]);
        g_jamChordN = 0;
        g_jamChordOff = -1.0;
    }
    static void JamBassOff() { if (g_jamBassKey >= 0) g_jamBass.NoteOff(g_jamBassKey); g_jamBassKey = -1; }
    static void JamStop()
    {
        JamChordOff(); JamBassOff();
        g_jamPlaying = false; g_jamIdleSince = -1.0; g_jamPlayedRoot = -1;
    }

    static void JamChordOn(const PianoDaw::JamStyle& st, int root, int type, float vol)
    {
        JamChordOff();
        int tc = 0;
        const PianoDaw::ChordType& ct = PianoDaw::ChordTypes(tc)[type < 0 ? 0 : type % tc];
        for (int i = 0; i < ct.n && g_jamChordN < 6; ++i)
        {
            int n = 48 + (root + ct.iv[i]) % 12;
            while (n < 55) n += 12;                                          // close together around middle C
            bool dup = false;
            for (int k = 0; k < g_jamChordN; ++k) if (g_jamChord[k] == n) dup = true;
            if (dup) continue;
            g_jamChord[g_jamChordN++] = n;
            g_jamKeys.NoteOn(st.keysVoice, n, (int)(110.f * st.keysVel * vol) + 10);
        }
        g_jamPlayedRoot = root; g_jamPlayedType = type;
    }

    static void JamBassOn(const PianoDaw::JamStyle& st, char ch, int root, int type, float vol)
    {
        JamBassOff();
        int tc = 0;
        const PianoDaw::ChordType& ct = PianoDaw::ChordTypes(tc)[type < 0 ? 0 : type % tc];
        auto has = [&ct](int iv) { for (int i = 0; i < ct.n; ++i) if (ct.iv[i] == iv) return true; return false; };
        int iv = 0;
        switch (ch)
        {
        case '5': iv = has(6) ? 6 : has(8) ? 8 : 7; break;
        case 'O': iv = 12; break;
        case '3': iv = has(3) ? 3 : has(5) ? 5 : has(2) ? 2 : 4; break;
        case '7': iv = has(11) ? 11 : has(10) ? 10 : has(9) ? 9 : 12; break;
        default: iv = 0; break;
        }
        g_jamBassKey = 28 + ((root - 4 + 12) % 12) + iv;                     // E1 .. D#2 for the root
        g_jamBass.NoteOn(st.bassVoice, g_jamBassKey, (int)(105.f * vol) + 15);
        g_jamPlayedRoot = root; g_jamPlayedType = type;
    }

    static void JamTick(double b0, double b1)
    {
        if (!g_cfg.jam) { if (g_jamPlaying) JamStop(); InterlockedExchange(&g_jamStopReq, 0); return; }
        if (g_jamStopReq) { InterlockedExchange(&g_jamStopReq, 0); if (g_jamPlaying) JamStop(); return; }
        int root = g_jamRoot, type = g_jamType, held = g_jamCount;
        if (!g_jamPlaying)
        {
            if (held > 0 && root >= 0) g_jamPlaying = true;                  // the first chord starts the band (on "one", next piece)
            return;
        }
        if (!g_cfg.jamMemory)                                                // let go: the band stops after a moment
        {
            if (held == 0) { if (g_jamIdleSince < 0) g_jamIdleSince = b0; else if (b0 - g_jamIdleSince > 0.75) { JamStop(); return; } }
            else g_jamIdleSince = -1.0;
        }
        int count = 0;
        const PianoDaw::JamStyle* styles = PianoDaw::JamStyles(count);
        const PianoDaw::JamStyle& st = styles[g_cfg.jamStyle < 0 ? 0 : g_cfg.jamStyle % count];
        float vol = (float)(g_cfg.jamVolume < 0 ? 0 : g_cfg.jamVolume > 150 ? 150 : g_cfg.jamVolume) / 100.f;
        if (g_jamChordOff >= 0 && g_jamChordOff < b1) JamChordOff();

        // a new chord while something is held: change it right away
        if ((root != g_jamPlayedRoot || type != g_jamPlayedType) && g_jamPlayedRoot >= 0)
        {
            if (g_jamChordN && g_cfg.jamChords) JamChordOn(st, root, type, vol);
            if (g_jamBassKey >= 0 && g_cfg.jamBass) JamBassOn(st, 'R', root, type, vol);
            g_jamPlayedRoot = root; g_jamPlayedType = type;
        }

        double swing = (double)(g_cfg.swing < 0 ? 0 : g_cfg.swing > 100 ? 100 : g_cfg.swing) / 100.0 * 0.125;
        int pc = 0;
        const PianoDaw::Pattern* pats = PianoDaw::Patterns(pc);
        const PianoDaw::Pattern& drums = pats[st.drums % pc];
        for (long long s = (long long)floor(b0 * 4.0) - 1; s <= (long long)ceil(b1 * 4.0); ++s)
        {
            if (s < 0) continue;
            double t = (double)s / 4.0 + ((s & 1) ? swing : 0.0);
            if (t < b0 || t >= b1) continue;
            int col = (int)(s % 16);
            bool fill = (s / 16) % 4 == 3 && col >= 12;                      // every 4th bar a little fill
            if (g_cfg.jamDrums)
                for (int d = 0; d < PianoDaw::NUM_DRUMS; ++d)
                {
                    char c = fill && d != PianoDaw::HAT ? PianoDaw::FillRow(d)[col - 12] : drums.row[d][col];
                    if (fill && d == PianoDaw::HAT) c = '.';
                    float v = c == 'X' ? 1.f : c == 'x' ? 0.75f : c == 'o' ? 0.4f : 0.f;
                    if (v > 0.f) g_drums.Hit(d, v * vol);
                }
            if (g_cfg.jamBass)
            {
                char b = st.bass[col];
                if (b == '.') JamBassOff();
                else if (b != '-') JamBassOn(st, b, root, type, vol);
            }
            else JamBassOff();
            if (g_cfg.jamChords)
            {
                char k = st.keys[col];
                if (k == '.') JamChordOff();
                else if (k == 'X' || k == 'x')
                {
                    JamChordOn(st, root, type, vol);
                    if (k == 'x') g_jamChordOff = t + 0.2;                   // a short stab
                }
            }
            else JamChordOff();
        }
    }

    static void SeqChunk(int frames)
    {
        double bpf = BeatsPerFrame();
        bool backing = BackingOn();
        if (backing && !g_lastBacking && g_loopState != LOOP_PLAY && g_loopState != LOOP_OVERDUB && g_loopState != LOOP_REC)
            g_beat = 0.0;                                                    // metronome / drums switched on: start with "one"
        g_lastBacking = backing;
        double b0 = g_beat, b1 = b0 + bpf * frames;
        int bpb = BeatsPerBar();

        if (g_cfg.metronome)
            for (double n = ceil(b0 - 1e-9); n < b1; n += 1.0)
                g_click.Hit(((long long)n % bpb) == 0);

        if (g_cfg.drums)
        {
            int count = 0;
            const PianoDaw::Pattern* pats = PianoDaw::Patterns(count);
            const PianoDaw::Pattern& pat = pats[g_cfg.drumPattern < 0 ? 0 : g_cfg.drumPattern % count];
            double swing = (double)(g_cfg.swing < 0 ? 0 : g_cfg.swing > 100 ? 100 : g_cfg.swing) / 100.0 * 0.125;
            int stepsPerBar = bpb * 4;
            for (long long st = (long long)floor(b0 * 4.0) - 1; st <= (long long)ceil(b1 * 4.0); ++st)
            {
                if (st < 0) continue;
                double t = (double)st / 4.0 + ((st & 1) ? swing : 0.0);
                if (t < b0 || t >= b1) continue;
                long long bar = st / stepsPerBar;
                int inBar = (int)(st % stepsPerBar);
                int col = inBar % 16;                                        // patterns are 16 steps (4 beats) long
                bool fill = g_cfg.drumFills && (bar % 4) == 3 && inBar >= stepsPerBar - 4;
                for (int d = 0; d < PianoDaw::NUM_DRUMS; ++d)
                {
                    char c = fill && d != PianoDaw::HAT ? PianoDaw::FillRow(d)[inBar - (stepsPerBar - 4)] : pat.row[d][col];
                    if (fill && d == PianoDaw::HAT) c = '.';
                    float v = c == 'X' ? 1.f : c == 'x' ? 0.75f : c == 'o' ? 0.4f : 0.f;
                    if (v > 0.f) g_drums.Hit(d, v);
                }
            }
        }

        // the Studio step sequencer (Pocket Operator style)
        static int g_seqNote = -1;
        static double g_seqNoteOff = 0.0;
        if (g_seqNote >= 0 && (!g_cfg.seqPlay || g_seqNoteOff < b1)) { Play(g_seqNote, 0, false, false, true); g_seqNote = -1; }
        if (g_cfg.seqPlay)
        {
            double swing = (double)(g_cfg.swing < 0 ? 0 : g_cfg.swing > 100 ? 100 : g_cfg.swing) / 100.0 * 0.125;
            for (long long st = (long long)floor(b0 * 4.0) - 1; st <= (long long)ceil(b1 * 4.0); ++st)
            {
                if (st < 0) continue;
                double base = (double)st / 4.0 + ((st & 1) ? swing : 0.0);
                if (base >= b1) continue;
                const StudioPat& p = g_pat[PatternAt(st)];
                int col = (int)(st % Studio::STEPS);
                for (int d = 0; d < Studio::DRUMS; ++d)
                {
                    uint8_t v = p.drum[d][col];
                    if (!(v & Studio::S_ON)) continue;
                    if ((v & Studio::S_CHANCE) && (((uint32_t)st * 2654435761u + (uint32_t)d * 40503u) >> 16 & 1)) continue;   // 50 % - decided once per step
                    int hits = 1 + ((v >> 2) & 3);                                      // ratchet: 1-4 hits inside the step
                    float vel = (v & Studio::S_ACCENT) ? 1.f : (v & Studio::S_SOFT) ? 0.4f : 0.75f;
                    for (int k = 0; k < hits; ++k)
                    {
                        double t = base + (double)k * 0.25 / hits;
                        if (t < b0 || t >= b1) continue;
                        if (k == 0 && g_skipDrum[d] == st) { g_skipDrum[d] = -1; continue; }
                        g_drums.Hit(d, vel * (k ? 0.8f : 1.f));
                    }
                }
                if (p.key[col] && base >= b0)
                {
                    if (g_skipNote == st) g_skipNote = -1;
                    else
                    {
                        if (g_seqNote >= 0) Play(g_seqNote, 0, false, false, true);
                        g_seqNote = p.key[col] & 0x7F;
                        Play(g_seqNote, p.vel[col] ? p.vel[col] : 100, true, false, true);
                        g_seqNoteOff = base + 0.25 * 0.9;
                    }
                }
            }
        }

        // the looper
        if (g_loopState == LOOP_REC && g_loopLen < 1e8 && b1 - g_loopOrigin >= g_loopLen)
        {
            LoopCloseLayer(g_loopLen - 0.001);
            g_loopState = g_loopLayers ? LOOP_PLAY : LOOP_EMPTY;
            if (g_loopState == LOOP_PLAY) LoopFire(g_loopOrigin + g_loopLen, b1);   // the start of the 2nd time round
        }
        else LoopFire(b0, b1);

        ArpTick(b0, b1);
        JamTick(b0, b1);

        // Note Echo: repeats that are due (and their ends)
        if (!g_echo.empty())
        {
            double step = EchoStep();
            std::vector<EchoEv> later;
            for (size_t i = 0; i < g_echo.size(); ++i)
            {
                EchoEv e = g_echo[i];
                if (e.beat >= b1) { later.push_back(e); continue; }
                Play(e.key, e.vel, e.on, false, true);
                if (e.on) later.push_back({ e.beat + step * 0.85, e.key, 0, false });
            }
            g_echo.swap(later);
        }
        g_beat = b1;
    }

    static bool DawActive()
    {
        return g_cfg.sampleKeys || g_cfg.metronome || g_cfg.drums || g_cfg.arp || g_loopState != LOOP_EMPTY || g_cfg.layerMode != 0 || g_cfg.studio || g_cfg.seqPlay || g_cfg.jam || g_cfg.noteEcho;
    }

    static void ApplyEvent(const Event& e)
    {
        g_te.SetSampleOneShot(g_cfg.sampleOneShot); g_layerTe.SetSampleOneShot(g_cfg.sampleOneShot); g_koPrev.SetSampleOneShot(g_cfg.sampleOneShot);
        if(e.drum==7)
        {
            g_editorPlayer.AllOff(); g_editorFx.Clear();
            if(e.type==0x90) { PianoKeySamples::Bank bank; bank.enabled=true; bank.keys[60]=g_editorSlot; g_editorPlayer.On(bank,60,127,RATE); }
            return;
        }
        if (e.drum == 2) { Play(e.d1, e.d2, e.type == 0x90, true, true); return; }                         // Tombola note
        if (e.drum == 6) { if (e.type == 0x90) g_choir.NoteOn(3, e.d1, e.d2); else if (e.type == 0x80) g_choir.NoteOff(e.d1); else g_choir.AllOff(); return; }   // choir
        if (e.drum == 5) { if (e.type == 0x90) g_koPrev.NoteOn(4, e.d1, e.d2); else g_koPrev.NoteOff(e.d1); return; }      // Studio sampler keys
        if (e.drum == 4) { g_drums.Hit(e.d1, (float)e.d2 / 127.f); return; }                                // Studio: a click on a drum
        if (e.drum == 3) { float v = (float)e.d2 / 127.f; g_drums.Hit(e.d1, 0.3f + 0.7f * v); StudioRecordDrum(e.d1, e.d2); return; }   // drum pad
        // notes from the piano: chords, arpeggiator, layer / split, looper
        if (e.ch == 0 && !e.drum)
        {
            switch (e.type)
            {
            case 0x90: LiveNote(e.d1, e.d2, true); break;
            case 0x80: LiveNote(e.d1, 0, false); break;
            case 0xB0:
                if (e.d1 == 64)
                {
                    bool on = e.d2 >= 64;
                    g_synth.Sustain(on); g_sampler.Pedal((float)e.d2 / 127.f, RATE); g_layer.Sustain(on); g_te.Sustain(on); g_layerTe.Sustain(on);
                    g_model.Pedal((float)e.d2 / 127.f);                                  // the modeled grand: half pedalling too
                    if (e.d2 != g_livePedal) { g_livePedal = e.d2; LoopRecordPedal(e.d2); }
                }
                else if (e.d1 == 67) { g_synth.Soft(e.d2 >= 64); g_layer.Soft(e.d2 >= 64); }
                else if (e.d1 == 123 || e.d1 == 120) LiveAllOff();
                if (g_tsf) tsf_channel_midi_control(g_tsf, 0, e.d1, e.d2);
                break;
            case 0xE0: if (g_tsf) tsf_channel_set_pitchwheel(g_tsf, 0, e.d1 | (e.d2 << 7)); break;
            default: break;
            }
            return;
        }
        // songs and the test chord: built-in synth, one sound for everything except drums
        if (!e.drum)
        {
            switch (e.type)
            {
            case 0x90: if (g_cfg.engine == 6) g_model.NoteOn(e.d1, e.d2); else { VoiceOn(g_synth, g_te, g_cfg.voice, e.d1, e.d2); g_sampler.NoteOn(e.d1, e.d2, RATE); } break;
            case 0x80: if (g_cfg.engine == 6) g_model.NoteOff(e.d1); else { VoiceOff(g_synth, g_te, e.d1); g_sampler.NoteOff(e.d1, RATE); } break;
            case 0xB0:
                if (e.d1 == 64) { g_synth.Sustain(e.d2 >= 64); g_sampler.Pedal((float)e.d2 / 127.f, RATE); g_te.Sustain(e.d2 >= 64); g_model.Pedal((float)e.d2 / 127.f); }
                else if (e.d1 == 67) g_synth.Soft(e.d2 >= 64);
                break;
            default: break;
            }
        }
        // SoundFont: song channel n on n + 1
        if (g_tsf)
        {
            switch (e.type)
            {
            case 0x90: tsf_channel_note_on(g_tsf, e.ch, e.d1, (float)e.d2 / 127.f); break;
            case 0x80: tsf_channel_note_off(g_tsf, e.ch, e.d1); break;
            case 0xB0: tsf_channel_midi_control(g_tsf, e.ch, e.d1, e.d2); break;
            case 0xC0: tsf_channel_set_presetnumber(g_tsf, e.ch, e.d1, e.drum); break;
            case 0xE0: tsf_channel_set_pitchwheel(g_tsf, e.ch, e.d1 | (e.d2 << 7)); break;
            default: break;
            }
        }
    }

    static void ProcessEvents()
    {
        Event batch[256];
        for (;;)
        {
            int n = 0;
            {
                Guard g(g_qLock);
                while (g_qTail != g_qHead && n < 256) { batch[n++] = g_queue[g_qTail]; g_qTail = (g_qTail + 1) % QSIZE; }
            }
            if (!n) break;
            Guard sq(g_seqLock);
            Guard g(g_synthLock);
            g_sampler.SetRelease(0.35f * (float)(g_cfg.release < 10 ? 10 : g_cfg.release) / 100.f);
            g_sampler.SetReleaseSounds(g_cfg.releaseSounds, (float)g_cfg.releaseVolume / 100.f);
            g_sampler.SetResonance(g_cfg.sampleResonance);
            g_synth.SetLab(g_cfg.lab);
            g_layer.SetLab(g_cfg.lab);
            if (g_tsf && g_tsfPresetSet != g_cfg.preset)
            {
                int count = tsf_get_presetcount(g_tsf), p = g_cfg.preset - 1;
                if (p >= 0 && p < count) tsf_channel_set_presetindex(g_tsf, 0, p);
                g_tsfPresetSet = g_cfg.preset;
            }
            for (int i = 0; i < n; ++i) ApplyEvent(batch[i]);
        }
    }

    // the piano's own sound arriving through the audio cable (engine 5)
    constexpr unsigned RING = 65536;                   // frames, power of two
    static float    g_ring[RING * 2];
    static unsigned g_ringW = 0, g_ringR = 0;
    static volatile LONG g_inLevel = 0, g_inError = 0;
    static PianoFx::Chain g_fx;

    static DWORD WINAPI AudioThread(LPVOID)
    {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        _mm_setcsr(_mm_getcsr() | 0x8040);       // flush-to-zero + denormals-are-zero: fading reverb tails stay fast (no crackles)
        timeBeginPeriod(1);
        g_synth.Init(RATE);
        g_layer.Init(RATE);
        g_te.Init((float)RATE); g_layerTe.Init((float)RATE); g_koPrev.Init((float)RATE);
        g_jamBass.Init(RATE); g_jamKeys.Init(RATE);
        g_choir.Init((float)RATE);
        g_model.Init((float)RATE);                                          // ~0.1 s: the hammer / soundboard tables, the strings of every model
        {
            Guard g(g_synthLock);                                 // a sample loaded before the sound started
            g_te.SetSample(g_koSample.data(), (int)g_koSample.size(), g_koSampleRate);
            g_layerTe.SetSample(g_koSample.data(), (int)g_koSample.size(), g_koSampleRate);
            g_koPrev.SetSample(g_koSample.data(), (int)g_koSample.size(), g_koSampleRate);
        }
        g_punch.Init((float)RATE);
        g_drums.Init((float)RATE);
        g_click.Init((float)RATE);
        g_fx.Init((float)RATE);
        g_editorFx.Init((float)RATE);

        HANDLE doneEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        HWAVEOUT dev = nullptr;
        WAVEHDR hdr[6];
        std::vector<int16_t> pcm[6];
        bool queued[6] = {};
        int nbuf = 0, frames = 0, next = 0, openLatency = -1, lastEngine = g_cfg.engine;
        std::vector<float> mix, backing, loopMix, editorMix;
        LineIn lineIn;
        UINT lineInId = 0;
        int lineInFrames = 0;

        while (!g_quit)
        {
            int engine = g_cfg.engine;
            bool needWave = ((engine == 1 || engine == 2 || engine == 4 || engine == 5 || engine == 6 || DawActive()) && (g_cfg.enabled || g_songPlaying || g_cfg.studio)) || g_keepAudio;
            int lat = g_cfg.latency < 0 ? 0 : g_cfg.latency > 3 ? 3 : g_cfg.latency;
            if (engine != lastEngine)                 // other sound chosen: nothing may keep hanging in the old one
            {
                lastEngine = engine;
                Guard g(g_synthLock);
                g_synth.AllOff();
                g_sampler.AllOff();
                g_layer.AllOff();
                g_te.AllOff(); g_layerTe.AllOff(); g_model.AllOff();
                if (g_tsf) tsf_note_off_all(g_tsf);
                if (g_out) { Guard o(g_outLock); if (g_out) midiOutReset(g_out); }
            }
            if (!g_cfg.drums) g_drums.AllOff();

            if (dev && (!needWave || lat != openLatency))
            {
                waveOutReset(dev);
                for (int i = 0; i < nbuf; ++i) if (queued[i]) { waveOutUnprepareHeader(dev, &hdr[i], sizeof(WAVEHDR)); queued[i] = false; }
                waveOutClose(dev);
                dev = nullptr;
            }
            if (!dev && needWave)
            {
                WAVEFORMATEX f{};
                f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = 2; f.nSamplesPerSec = RATE; f.wBitsPerSample = 16;
                f.nBlockAlign = 4; f.nAvgBytesPerSec = RATE * 4;
                MMRESULT r = waveOutOpen(&dev, WAVE_MAPPER, &f, (DWORD_PTR)doneEvent, 0, CALLBACK_EVENT);
                if (r != MMSYSERR_NOERROR) { dev = nullptr; InterlockedExchange(&g_waveError, (LONG)r); Sleep(500); }
                else
                {
                    InterlockedExchange(&g_waveError, 0);
                    nbuf = LATENCY[lat].buffers; frames = LATENCY[lat].frames; next = 0; openLatency = lat;
                    for (int i = 0; i < nbuf; ++i) { pcm[i].assign((size_t)frames * 2, 0); memset(&hdr[i], 0, sizeof(WAVEHDR)); queued[i] = false; }
                    mix.assign((size_t)frames * 2, 0.f);
                    backing.assign((size_t)frames * 2, 0.f);
                }
            }

            // the audio cable input: only for "Real Piano Sound", and not while Sample My Piano uses it
            bool wantIn = dev && engine == 5 && g_cfg.enabled && !g_sampling;
            if (lineIn.dev && (!wantIn || lineInId != AudioInputId() || lineInFrames != frames)) { lineIn.Close(); g_ringW = g_ringR = 0; }
            if (!lineIn.dev && wantIn)
            {
                lineInId = AudioInputId(); lineInFrames = frames;
                if (lineIn.Open(lineInId, frames)) InterlockedExchange(&g_inError, 0);
                else { InterlockedExchange(&g_inError, (LONG)lineIn.error); Sleep(300); }
            }

            if (!dev)
            {
                // no sound of our own: still pass the notes on and play songs (Windows synth / screen only)
                SongStep();
                ProcessEvents();
                WaitForSingleObject(g_wake, 2);
                continue;
            }

            WaitForSingleObject(doneEvent, 20);
            if (lineIn.dev)
            {
                int peak = 0;
                lineIn.Poll([&peak](const int16_t* d, int fr)
                {
                    for (int i = 0; i < fr; ++i)
                    {
                        unsigned w = g_ringW & (RING - 1);
                        g_ring[w * 2] = d[i * 2] / 32768.f; g_ring[w * 2 + 1] = d[i * 2 + 1] / 32768.f;
                        ++g_ringW;
                        int a = d[i * 2] < 0 ? -d[i * 2] : d[i * 2]; if (a > peak) peak = a;
                    }
                });
                if (peak) InterlockedExchange(&g_inLevel, peak * 100 / 32768);
            }

            for (int n = 0; n < nbuf; ++n)
            {
                int i = next;
                if (queued[i])
                {
                    if (!(hdr[i].dwFlags & WHDR_DONE)) break;
                    waveOutUnprepareHeader(dev, &hdr[i], sizeof(WAVEHDR));
                    queued[i] = false;
                }
                SongStep();
                ProcessEvents();

                for (float& x : mix) x = 0.f;
                for (float& x : backing) x = 0.f;
                if (engine == 5)
                {
                    unsigned avail = g_ringW - g_ringR;
                    if (avail > (unsigned)frames * 4) { g_ringR = g_ringW - (unsigned)frames * 2; avail = (unsigned)frames * 2; }  // keep the delay small
                    unsigned take = avail < (unsigned)frames ? avail : (unsigned)frames;
                    float g = (float)g_cfg.inputVolume / 100.f;
                    for (unsigned k = 0; k < take; ++k)
                    {
                        unsigned r = (g_ringR + k) & (RING - 1);
                        mix[k * 2] = g_ring[r * 2] * g; mix[k * 2 + 1] = g_ring[r * 2 + 1] * g;
                    }
                    g_ringR += take;
                }
                double fxBeat = 0.0, fxBpf = 0.0;
                {
                    // in small pieces of 64 samples, so drums, metronome, arpeggiator and looper are on time
                    Guard sq(g_seqLock);
                    Guard g(g_synthLock);
                    fxBeat = g_beat; fxBpf = BeatsPerFrame();
                    g_layer.SetGain((float)g_cfg.layerVolume / 100.f);
                    g_layerTe.SetGain((float)g_cfg.layerVolume / 100.f);
                    g_jamBass.SetGain(1.1f); g_jamKeys.SetGain(0.8f);
                    g_choir.SetParams(0, 0); g_choir.SetGain(0.9f);              // "aah", no babbling
                    g_model.SetParams(g_cfg.model);
                    g_te.SetParams(g_cfg.teA, g_cfg.teB); g_layerTe.SetParams(g_cfg.teA, g_cfg.teB); g_koPrev.SetParams(g_cfg.teA, g_cfg.teB);
                    g_te.SetSampleStart(g_cfg.koStart); g_layerTe.SetSampleStart(g_cfg.koStart); g_koPrev.SetSampleStart(g_cfg.koStart);
                    g_drums.SetKit(g_cfg.drumKit);
                    for (int d = 0; d < PianoDaw::NUM_DRUMS; ++d)
                        g_drums.SetTone(d, g_cfg.drumTone[d][0], g_cfg.drumTone[d][1], g_cfg.drumTone[d][2], g_cfg.drumTone[d][3]);
                    float drumGain = (float)g_cfg.drumVolume / 100.f, clickGain = (float)g_cfg.metroVolume / 100.f;
                    editorMix.assign((size_t)frames*2,0.f);
                    g_te.SetSampleOneShot(g_cfg.sampleOneShot); g_layerTe.SetSampleOneShot(g_cfg.sampleOneShot); g_koPrev.SetSampleOneShot(g_cfg.sampleOneShot);
                    EachRig([&](LoopRig& r) { r.buf.assign((size_t)frames * 2, 0.f); r.blockRendered = false; });
                    for (int off = 0; off < frames; off += 64)
                    {
                        int n = frames - off < 64 ? frames - off : 64;
                        SeqChunk(n);
                        float* m = mix.data() + (size_t)off * 2;
                        g_keyPlayer.Render(m, n);
                        g_editorPlayer.Render(editorMix.data()+(size_t)off*2,n);
                        if (engine == 6) g_model.Render(m, n);
                        else if (engine == 2 && g_tsf) tsf_render_float(g_tsf, m, n, 1);
                        else if (engine == 4 && g_sampler.Ready()) g_sampler.Render(m, n);
                        else if (engine == 1 || engine == 2 || engine == 4) g_synth.Render(m, n);
                        if (engine == 1 || (engine == 2 && !g_tsf) || (engine == 4 && !g_sampler.Ready())) g_te.Render(m, n);
                        g_layer.Render(m, n);
                        g_layerTe.Render(m, n);
                        g_koPrev.Render(m, n);
                        g_drums.Render(backing.data() + (size_t)off * 2, n, drumGain);
                        g_jamBass.Render(backing.data() + (size_t)off * 2, n);
                        g_jamKeys.Render(backing.data() + (size_t)off * 2, n);
                        g_choir.Render(m, n);                                    // the choir gets the piano's reverb
                        g_click.Render(backing.data() + (size_t)off * 2, n, clickGain);
                        for (int ri = 0; ri < MAX_LOOP_TRACKS; ++ri) if (RigPlays(ri)) RigRender(*g_rigs[ri], g_rigs[ri]->buf.data() + (size_t)off * 2, n);
                    }
                    // every track through its own effects, then together
                    g_editorFx.Process(editorMix.data(),frames,g_editorEffect,fxBeat,fxBpf);
                    loopMix.assign((size_t)frames * 2, 0.f);
                    float loopVol = (float)(g_cfg.loopVolume < 0 ? 0 : g_cfg.loopVolume > 200 ? 200 : g_cfg.loopVolume) / 100.f;
                    EachRig([&](LoopRig& r)
                    {
                        if (!r.blockRendered) return;
                        r.chain.Process(r.buf.data(), frames, r.fx, fxBeat, fxBpf);
                        r.insertRuntime.Process(r.buf.data(),frames,r.inserts,fxBeat,fxBpf);
                        float tg = r.mute ? 0.f : loopVol * (float)(r.volume < 0 ? 0 : r.volume > 200 ? 200 : r.volume) / 100.f;
                        for (size_t k = 0; k < loopMix.size(); ++k) loopMix[k] += r.buf[k] * tg;
                    });
                    Transport t;
                    t.running = BackingOn() || g_loopState != LOOP_EMPTY || g_arpNumOn > 0;
                    t.bpm = g_cfg.bpm; t.beatsPerBar = BeatsPerBar(); t.beat = g_beat;
                    t.loopState = g_loopState; t.loopLayers = g_loopLayers;
                    t.loopLen = (float)(g_loopLen < 1e8 ? g_loopLen : 0.0);
                    t.loopPos = (float)(g_loopState == LOOP_REC ? g_beat - g_loopOrigin : g_loopLen < 1e8 ? LoopPos(g_beat) : 0.0);
                    t.arp = g_cfg.arp; t.drums = g_cfg.drums; t.metronome = g_cfg.metronome;
                    t.seqPlay = g_cfg.seqPlay; t.seqRec = g_cfg.seqRec;
                    if (g_cfg.seqPlay) { long long st = (long long)floor(g_beat * 4.0); t.seqStep = (int)(st % Studio::STEPS); t.seqPattern = PatternAt(st) + 1; }
                    else t.seqPattern = g_cfg.pattern;
                    t.punch = PunchFx();
                    t.jamPlaying = g_jamPlaying; t.jamRoot = g_jamRoot; t.jamType = g_jamType;
                    Guard v(g_viewLock);
                    g_transport = t;
                }
                g_fx.Process(mix.data(), frames, g_cfg.fx, fxBeat, fxBpf);
                { Guard g(g_synthLock); g_liveInserts.Process(mix.data(),frames,g_cfg.inserts,fxBeat,fxBpf); }
                for (size_t k = 0; k < mix.size(); ++k) mix[k] += backing[k] + loopMix[k] + editorMix[k];
                g_punch.Process(mix.data(), frames, PunchFx(), (double)RATE * 60.0 / (double)(g_cfg.bpm < 30 ? 30 : g_cfg.bpm));   // punch-in: on everything

                float vol = (float)g_cfg.volume / 100.f;
                float gain = vol * 1.2f; // a linear volume control; 200% must not multiply hiss and peaks by 4.8
                int16_t* out = pcm[i].data();
                // Limiter: when many notes add up, the whole sound is turned down smoothly for a
                // moment (the signal runs 2 ms late so the volume is already down when the peak
                // arrives) - no bending of the waveform, so no buzz / distortion.
                static float limDelay[88 * 2] = {};
                static int   limPos = 0;
                static float limGain = 1.f;
                const float CEIL = 0.96f;                                                     // as loud as it can be without clipping
                const float att = 1.f - expf(-1.f / (0.0007f * RATE)), rel = 1.f - expf(-1.f / (0.15f * RATE));
                for (int k = 0; k < frames; ++k)
                {
                    float l = mix[k * 2] * gain, r = mix[k * 2 + 1] * gain;
                    if (!(l == l)) l = 0.f;                                                       // never pass on a broken value
                    if (!(r == r)) r = 0.f;
                    float peak = fabsf(l) > fabsf(r) ? fabsf(l) : fabsf(r);
                    float target = peak > CEIL ? CEIL / peak : 1.f;
                    limGain += (target - limGain) * (target < limGain ? att : rel);
                    float dl = limDelay[limPos * 2], dr = limDelay[limPos * 2 + 1];          // the sound from 2 ms ago
                    limDelay[limPos * 2] = l; limDelay[limPos * 2 + 1] = r;
                    limPos = (limPos + 1) % 88;
                    float y[2] = { dl * limGain, dr * limGain };
                    for (int c = 0; c < 2; ++c)
                    {
                        float x = y[c];
                        if (x > 0.98f) x = 0.98f; else if (x < -0.98f) x = -0.98f;                // last safety net, normally never reached
                        out[k * 2 + c] = (int16_t)(x * 32767.f);
                    }
                }
                {
                    Guard v(g_viewLock);                                                          // for the Studio's little screen
                    for (int k = 0; k < frames; ++k) { g_scope[g_scopePos] = (out[k * 2] + out[k * 2 + 1]) / 65536.f; g_scopePos = (g_scopePos + 1) % 1024; }
                }
                memset(&hdr[i], 0, sizeof(WAVEHDR));
                hdr[i].lpData = (LPSTR)out;
                hdr[i].dwBufferLength = (DWORD)(frames * 4);
                if (waveOutPrepareHeader(dev, &hdr[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) break;
                if (waveOutWrite(dev, &hdr[i], sizeof(WAVEHDR)) != MMSYSERR_NOERROR) { waveOutUnprepareHeader(dev, &hdr[i], sizeof(WAVEHDR)); break; }
                queued[i] = true;
                next = (i + 1) % nbuf;
            }
        }

        lineIn.Close();
        if (dev)
        {
            waveOutReset(dev);
            for (int i = 0; i < nbuf; ++i) if (queued[i]) waveOutUnprepareHeader(dev, &hdr[i], sizeof(WAVEHDR));
            waveOutClose(dev);
        }
        CloseHandle(doneEvent);
        timeEndPeriod(1);
        return 0;
    }

    static void StartAudio()
    {
#ifdef PIANO_ENGINE_TEST
        return;
#endif
        Init();
        if (g_audioThread) return;
        if (!g_wake) g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        g_quit = 0;
        g_audioThread = CreateThread(nullptr, 0, AudioThread, nullptr, 0, nullptr);
    }

    std::string EngineStatus()
    {
        Init();
        switch (g_cfg.engine)
        {
        case 0: return g_cfg.layerMode || g_cfg.metronome || g_cfg.drums ? std::string("piano speakers + the PC plays the layer / drums") : std::string("off - you hear the piano's own speakers");
        case 3: return g_out ? std::string("Windows synth (has some delay)") : (g_outStatus.empty() ? std::string("Windows synth not open") : g_outStatus);
        default: break;
        }
        if (g_waveError) return "sound output could not be opened (error " + std::to_string(g_waveError) + ")";
        if (g_cfg.engine == 4)
        {
            std::string status = ReadSampleStatus();
            if (g_setLoading) return status;
            Guard g(g_synthLock);
            if (!g_sampler.Ready()) return (status.empty() ? std::string("no sample set yet (Sample My Piano)") : status) + " - using the built-in synth";
            return status + ", " + std::to_string(g_sampler.ActiveVoices()) + " voices";
        }
        if (g_cfg.engine == 5)
        {
            if (g_sampling) return "paused while Sample My Piano records";
            if (g_inError) return "audio input could not be opened (error " + std::to_string(g_inError) + ")";
            return "live from the audio input, level " + std::to_string(g_inLevel) + "%";
        }
        if (g_cfg.engine == 2)
        {
            if (g_sfLoading) return g_sfStatus;
            if (!g_tsf) return (g_sfStatus.empty() ? std::string("no SoundFont") : g_sfStatus) + " - using the built-in synth";
            Guard g(g_synthLock);
            return g_sfStatus + ", " + std::to_string(g_tsf ? tsf_active_voice_count(g_tsf) : 0) + " voices";
        }
        if (g_cfg.engine == 6)
        {
            int n = 0;
            { Guard g(g_synthLock); n = g_model.ActiveVoices(); }
            return std::string("modeled grand: ") + PianoModel::ModelName(g_cfg.model.model) + ", " + std::to_string(n) + " notes ringing";
        }
        return "built-in synth, " + std::to_string(g_synth.ActiveVoices()) + " voices";
    }

    // -----------------------------------------------------------------
    //  Buttons
    // -----------------------------------------------------------------
    static DWORD g_testOffAt = 0;

    void TestChord()
    {
        StartAudio();
        const uint8_t chord[4] = { 48, 60, 64, 67 };
        for (uint8_t k : chord) Input(0x90, 0, k, 90, true, false);
        g_testOffAt = GetTickCount() + 1500;
    }

    void AllNotesOff()
    {
        if (!g_init) return;
        for (int c = 0; c < 16; ++c) { Input(0xB0, (uint8_t)c, 64, 0, true, false); Input(0xB0, (uint8_t)c, 123, 0, true, false); }
        Input(0xB0, 0, 64, 0, false, false);
        Input(0xB0, 0, 123, 0, false, false);
        for (int k = 0; k < 128; ++k) if (g_keyVel[k]) { g_keyVel[k] = 0; BarOff(k); }
        g_sustain = false;
        InterlockedExchange(&g_punchKey, -1);
        Studio::SetPunch(-1);
        InterlockedExchange(&g_jamStopReq, 1);                   // the band stops too
        for (int k = 0; k < 128; ++k) if (g_jamHeld[k]) JamKey(k, false);
        {
            Guard g(g_synthLock);
            g_synth.AllOff();
            g_layer.AllOff();
            g_te.AllOff(); g_layerTe.AllOff(); g_model.AllOff();
            g_drums.AllOff();
            if (g_tsf) tsf_note_off_all(g_tsf);
        }
        ReleaseAllActions();
    }

    // Write what was played as a standard MIDI file (format 0, 1 tick = 1 ms).
    static bool WriteMidi(const std::wstring& path, const std::vector<RecEvent>& ev)
    {
        std::vector<uint8_t> trk;
        auto vlq = [&trk](uint32_t v)
        {
            uint8_t b[5]; int n = 0;
            b[n++] = (uint8_t)(v & 0x7F);
            while (v >>= 7) b[n++] = (uint8_t)(0x80 | (v & 0x7F));
            while (n) trk.push_back(b[--n]);
        };
        vlq(0); trk.insert(trk.end(), { 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20 });     // tempo 120 bpm
        vlq(0); trk.insert(trk.end(), { 0xC0, 0x00 });                             // piano
        DWORD last = 0;
        for (const RecEvent& e : ev)
        {
            vlq(e.ms - last); last = e.ms;
            trk.push_back(e.st); trk.push_back(e.d1); trk.push_back(e.d2);
        }
        vlq(0); trk.insert(trk.end(), { 0xFF, 0x2F, 0x00 });

        std::vector<uint8_t> file = { 'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x01, 0xF4 };      // 500 ticks per beat
        uint32_t len = (uint32_t)trk.size();
        file.insert(file.end(), { 'M', 'T', 'r', 'k', (uint8_t)(len >> 24), (uint8_t)(len >> 16), (uint8_t)(len >> 8), (uint8_t)len });
        file.insert(file.end(), trk.begin(), trk.end());

        FILE* f = nullptr;
        if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return false;
        bool ok = fwrite(file.data(), 1, file.size(), f) == file.size();
        fclose(f);
        return ok;
    }

    void RecordToggle()
    {
        Init();
        if (!g_recording)
        {
            { Guard g(g_recLock); g_rec.clear(); }
            g_recStart = GetTickCount();
            g_recording = true;
            g_recStatus = "RECORDING - play now";
            return;
        }
        g_recording = false;
        std::vector<RecEvent> ev;
        { Guard g(g_recLock); ev.swap(g_rec); }
        if (ev.empty()) { g_recStatus = "nothing was played"; return; }
        // start the file at the first note
        DWORD first = ev[0].ms;
        for (RecEvent& e : ev) e.ms -= first;
        SYSTEMTIME t; GetLocalTime(&t);
        wchar_t name[96];
        swprintf_s(name, L"recording %04d-%02d-%02d %02d-%02d-%02d.mid", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        std::wstring folder = DllFolder() + L"piano-songs\\";
        CreateDirectoryW(folder.c_str(), nullptr);
        if (WriteMidi(folder + name, ev))
        {
            g_recStatus = "saved " + Narrow(name);
            ReloadSongs();
            for (size_t i = 0; i < g_songs.size(); ++i) if (g_songs[i] == name) g_cfg.song = (int)i + 1;   // ready to play back
        }
        else g_recStatus = "could not save the recording";
        Log::Write("[PIANO] %s (%d events)", g_recStatus.c_str(), (int)ev.size());
    }

    std::string RecordStatus()
    {
        if (!g_recording) return g_recStatus;
        DWORD s = (GetTickCount() - g_recStart) / 1000;
        char t[64]; sprintf_s(t, "RECORDING %u:%02u", s / 60, s % 60);
        return t;
    }



    // -----------------------------------------------------------------
    //  Studio: tempo, looper (buttons in the menu, game thread)
    // -----------------------------------------------------------------
    std::vector<std::string> VoiceNames()
    {
        std::vector<std::string> n(PianoSynth::Names(), PianoSynth::Names() + PianoSynth::LEGACY_INSTRUMENTS);
        n.push_back("FM (OP-1 style)");
        n.push_back("String (plucked)");
        n.push_back("Pulse (PWM)");
        n.push_back("Speak (PO-35 style)");
        n.push_back("K.O. Sampler (yours)");
        n.insert(n.end(), PianoSynth::Names() + PianoSynth::LEGACY_INSTRUMENTS, PianoSynth::Names() + PianoSynth::NUM_INSTRUMENTS);
        return n;
    }

    void ToggleStudio()
    {
        Init();
        g_cfg.studio = !g_cfg.studio;
        if (g_cfg.studio) { EnsurePatterns(); StartAudio(); }
        else { g_cfg.seqRec = false; Studio::SetPunch(-1); Studio::SavePatterns(); }
        Log::Write("[PIANO] Studio %s", g_cfg.studio ? "opened" : "closed");
    }

    namespace Studio
    {
        void PreviewDrum(int drum, int vel) { if (g_init) Push({ 0x90, 0, (uint8_t)drum, (uint8_t)vel, 4 }); }
        void PlayNote(int key, int vel, bool on) { if (g_init) Push({ (uint8_t)(on ? 0x90 : 0x80), 0, (uint8_t)key, (uint8_t)vel, 2 }); }
        void SeqPlay(bool on)
        {
            Init();
            EnsurePatterns();
            StartAudio();
            g_cfg.seqPlay = on;
        }
    }

    // -----------------------------------------------------------------
    //  K.O. sampler (PO-33 style): listens all the time while the Studio's
    //  SAMPLE page is open; GRAB takes the last few seconds - your voice
    //  through the mic / line in, or "what you hear": the PC's own sound
    //  (WASAPI loopback), so a gunshot or explosion from the game works too.
    //  The sample plays across the keys as the voice "K.O. Sampler".
    // -----------------------------------------------------------------
    static std::vector<float> g_koRing;                // rolling buffer, mono
    static volatile LONG g_koW = 0;                    // samples written (wraps in the ring)
    static volatile LONG g_koRate = 44100;
    static volatile LONG g_koWant = 0, g_koBusy = 0;
    static HANDLE g_koThread = nullptr;
    static std::string g_koStatus = "not listening";              // g_sampLock (the thread writes it)
    static void KoSetStatus(const std::string& st) { Guard g(g_sampLock); g_koStatus = st; }
    static std::string g_koName;
    static int  g_koFileIndex = -1;
    static bool g_koTriedLoad = false;
    constexpr int KO_RING_SECONDS = 8;

    static void KoPush(const float* mono, int n, int rate)
    {
        if ((LONG)rate != g_koRate || g_koRing.empty())
        {
            Guard g(g_viewLock);
            g_koRing.assign((size_t)rate * KO_RING_SECONDS, 0.f);
            InterlockedExchange(&g_koRate, rate);
            InterlockedExchange(&g_koW, 0);
        }
        Guard g(g_viewLock);
        size_t len = g_koRing.size();
        LONG w = g_koW;
        for (int i = 0; i < n; ++i) g_koRing[(size_t)(w + i) % len] = mono[i];
        InterlockedExchange(&g_koW, (LONG)((w + n) % (LONG)(len * 64)));
    }

    // "what you hear": the default output, recorded through WASAPI loopback
    static bool KoLoopback()
    {
        bool ok = false;
        IMMDeviceEnumerator* en = nullptr; IMMDevice* dev = nullptr; IAudioClient* ac = nullptr; IAudioCaptureClient* cc = nullptr;
        WAVEFORMATEX* wf = nullptr;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)&en)) ||
            FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) ||
            FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)&ac)) ||
            FAILED(ac->GetMixFormat(&wf)) ||
            FAILED(ac->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 10000000, 0, wf, nullptr)) ||
            FAILED(ac->GetService(__uuidof(IAudioCaptureClient), (void**)&cc)) ||
            FAILED(ac->Start()))
        {
            KoSetStatus("could not listen to the PC's sound (WASAPI loopback)");
        }
        else
        {
            ok = true;
            int ch = wf->nChannels < 1 ? 1 : wf->nChannels, rate = (int)wf->nSamplesPerSec;
            bool isFloat = wf->wBitsPerSample == 32 && (wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT || wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE);
            bool is16 = wf->wBitsPerSample == 16;
            KoSetStatus("listening to what you hear (" + std::to_string(rate) + " Hz)");
            std::vector<float> mono;
            while (g_koWant && !g_quit && g_cfg.koSource == 1)
            {
                Sleep(10);
                UINT32 packet = 0;
                if (FAILED(cc->GetNextPacketSize(&packet))) break;
                while (packet)
                {
                    BYTE* data = nullptr; UINT32 frames = 0; DWORD flags = 0;
                    if (FAILED(cc->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) { packet = 0; break; }
                    mono.assign(frames, 0.f);
                    if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT) && data)
                        for (UINT32 i = 0; i < frames; ++i)
                        {
                            float sum = 0.f;
                            for (int c = 0; c < ch; ++c)
                            {
                                if (isFloat) sum += ((const float*)data)[i * ch + c];
                                else if (is16) sum += ((const int16_t*)data)[i * ch + c] / 32768.f;
                            }
                            mono[i] = sum / (float)ch;
                        }
                    KoPush(mono.data(), (int)frames, rate);
                    cc->ReleaseBuffer(frames);
                    if (FAILED(cc->GetNextPacketSize(&packet))) packet = 0;
                }
            }
            ac->Stop();
        }
        if (wf) CoTaskMemFree(wf);
        if (cc) cc->Release();
        if (ac) ac->Release();
        if (dev) dev->Release();
        if (en) en->Release();
        return ok;
    }

    static DWORD WINAPI KoThread(LPVOID)
    {
        HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        while (g_koWant && !g_quit)
        {
            if (g_cfg.koSource == 1)
            {
                if (!KoLoopback()) Sleep(1000);
                continue;
            }
            LineIn in;                                                           // line in / microphone
            if (g_sampling || !in.Open(AudioInputId(), 441))
            {
                KoSetStatus(g_sampling ? "the audio input is busy (Sample My Piano)" : "the audio input could not be opened (error " + std::to_string(in.error) + ")");
                Sleep(1000);
                continue;
            }
            KoSetStatus("listening to " + AudioInputName());
            std::vector<float> mono;
            while (g_koWant && !g_quit && g_cfg.koSource == 0)
            {
                WaitForSingleObject(in.ev, 30);
                in.Poll([&mono](const int16_t* d, int fr)
                {
                    mono.resize((size_t)fr);
                    for (int i = 0; i < fr; ++i) mono[(size_t)i] = (d[i * 2] + d[i * 2 + 1]) / 65536.f;
                    KoPush(mono.data(), fr, RATE);
                });
            }
            in.Close();
        }
        if (SUCCEEDED(co)) CoUninitialize();
        KoSetStatus("not listening");
        InterlockedExchange(&g_koBusy, 0);
        return 0;
    }

    static void KoStop()
    {
        InterlockedExchange(&g_koWant, 0);
        if (g_koThread) { WaitForSingleObject(g_koThread, 3000); CloseHandle(g_koThread); g_koThread = nullptr; }
    }

    static std::wstring KoFolder() { std::wstring f = DllFolder() + L"ko-samples\\"; CreateDirectoryW(f.c_str(), nullptr); return f; }

    // the new sample: for the voice, the layer and the Studio's own preview
    static float g_koPeaks[256];                       // the sample's shape, for the screen (g_viewLock)
    static void KoUse(std::vector<float>& data, float rate, const std::string& name)
    {
        {
            float pk[256] = {};
            size_t len = data.size(), per = len / 256 < 1 ? 1 : len / 256;
            for (size_t i = 0; i < 256 && i * per < len; ++i)
                for (size_t k = 0; k < per && i * per + k < len; k += 2) pk[i] = fmaxf(pk[i], fabsf(data[i * per + k]));
            Guard v(g_viewLock);
            memcpy(g_koPeaks, pk, sizeof(pk));
        }
        {
            Guard g(g_synthLock);
            g_koSample.swap(data);
            g_koSampleRate = rate;
            g_te.SetSample(g_koSample.data(), (int)g_koSample.size(), rate);
            g_layerTe.SetSample(g_koSample.data(), (int)g_koSample.size(), rate);
            g_koPrev.SetSample(g_koSample.data(), (int)g_koSample.size(), rate);
        }
        g_koName = name;
    }

    static bool KoWriteWav(const std::wstring& path, const std::vector<float>& d, int rate)
    {
        FILE* f = nullptr;
        if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return false;
        uint32_t bytes = (uint32_t)(d.size() * 2), riff = 36 + bytes, fmtLen = 16, r = (uint32_t)rate, byteRate = (uint32_t)rate * 2;
        uint16_t pcm = 1, ch = 1, align = 2, bits = 16;
        fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
        fwrite(&fmtLen, 4, 1, f); fwrite(&pcm, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&r, 4, 1, f);
        fwrite(&byteRate, 4, 1, f); fwrite(&align, 2, 1, f); fwrite(&bits, 2, 1, f);
        fwrite("data", 1, 4, f); fwrite(&bytes, 4, 1, f);
        for (float x : d) { int v = (int)(x * 32767.f); int16_t s = (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v); fwrite(&s, 2, 1, f); }
        fclose(f);
        return true;
    }

    static bool KoLoadFile(const std::wstring& file)
    {
        std::vector<uint8_t> raw;
        PianoSampler::Sample smp;
        if (!ReadFileW(KoFolder() + file, raw, (size_t)32 * 1024 * 1024) || !PianoSampler::ParseWav(raw.data(), raw.size(), smp)) return false;
        std::vector<float> mono((size_t)smp.frames);
        for (int i = 0; i < smp.frames; ++i) mono[(size_t)i] = (smp.data[(size_t)i * 2] + smp.data[(size_t)i * 2 + 1]) / 65536.f;
        KoUse(mono, (float)smp.rate, Narrow(file));
        return true;
    }

    static void KoEnsureLoaded()
    {
        if (g_koTriedLoad) return;
        g_koTriedLoad = true;
        static const wchar_t* exts[] = { L".wav" };
        std::vector<std::wstring> files = ListFiles(KoFolder(), exts, 1);
        if (!files.empty() && KoLoadFile(files.back())) g_koFileIndex = (int)files.size() - 1;     // the newest
    }

    namespace Studio
    {
        void KoCapture(bool on)
        {
            if (on && !g_koWant)
            {
                KoStop();
                InterlockedExchange(&g_koWant, 1);
                InterlockedExchange(&g_koBusy, 1);
                g_koThread = CreateThread(nullptr, 0, KoThread, nullptr, 0, nullptr);
                if (!g_koThread) { InterlockedExchange(&g_koWant, 0); KoSetStatus("could not start listening"); }
            }
            else if (!on && g_koWant) KoStop();
        }

        void KoGrab()
        {
            Init();
            int rate = (int)g_koRate;
            int want = (int)((float)(g_cfg.koLength < 2 ? 2 : g_cfg.koLength > 60 ? 60 : g_cfg.koLength) / 10.f * rate);
            std::vector<float> d;
            {
                Guard g(g_viewLock);
                if (g_koRing.empty()) { KoSetStatus("nothing heard yet"); return; }
                size_t len = g_koRing.size();
                if ((size_t)want > len) want = (int)len;
                LONG w = g_koW;
                d.resize((size_t)want);
                for (int i = 0; i < want; ++i) d[(size_t)i] = g_koRing[(size_t)((long long)w - want + i + (long long)len * 64) % len];
            }
            // cut the silence before and after, make it loud
            float peak = 0.f;
            for (float x : d) peak = fmaxf(peak, fabsf(x));
            if (peak < 0.003f) { KoSetStatus("only silence in the last seconds"); return; }
            float thr = peak * 0.04f;
            size_t a = 0, b = d.size();
            while (a < b && fabsf(d[a]) < thr) ++a;
            while (b > a && fabsf(d[b - 1]) < thr * 0.5f) --b;
            a = a > 64 ? a - 64 : 0;
            std::vector<float> cut(d.begin() + (long)a, d.begin() + (long)b);
            float gain = 0.9f / peak;
            for (size_t i = 0; i < cut.size(); ++i)
            {
                cut[i] *= gain;
                if (i < 64) cut[i] *= (float)i / 64.f;                               // soft start
            }
            SYSTEMTIME t; GetLocalTime(&t);
            wchar_t name[96];
            swprintf_s(name, L"ko %04d-%02d-%02d %02d-%02d-%02d.wav", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
            KoWriteWav(KoFolder() + name, cut, rate);
            char st[160];
            sprintf_s(st, "grabbed %.1f s - saved as %s", (float)cut.size() / (float)rate, Narrow(name).c_str());
            KoUse(cut, (float)rate, Narrow(name));
            KoSetStatus(st);
            g_koFileIndex = -1;
            Log::Write("[PIANO] K.O. sampler: %s", st);
        }

        void KoLoadNext()
        {
            static const wchar_t* exts[] = { L".wav" };
            std::vector<std::wstring> files = ListFiles(KoFolder(), exts, 1);
            if (files.empty()) { KoSetStatus("no WAV files in ko-samples\\ yet - GRAB one"); return; }
            for (size_t tries = 0; tries < files.size(); ++tries)
            {
                g_koFileIndex = (g_koFileIndex + 1) % (int)files.size();
                if (KoLoadFile(files[(size_t)g_koFileIndex])) { KoSetStatus("loaded " + g_koName); return; }
            }
            KoSetStatus("the WAV files could not be read (16 / 24-bit PCM only)");
        }

        void KoPlay(int key, bool on) { if (g_init) Push({ (uint8_t)(on ? 0x90 : 0x80), 0, (uint8_t)key, 100, 5 }); }
        std::string KoStatus() { Guard g(g_sampLock); return g_koStatus + (g_koName.empty() ? std::string() : "   [" + g_koName + "]"); }
        bool KoHasSample() { return !g_koSample.empty(); }

        void KoRingPeaks(float* out, int n)
        {
            for (int i = 0; i < n; ++i) out[i] = 0.f;
            if (!g_init || n <= 0) return;
            Guard g(g_viewLock);
            if (g_koRing.empty()) return;
            size_t len = g_koRing.size();
            int span = (int)((float)(g_cfg.koLength < 2 ? 2 : g_cfg.koLength) / 10.f * (float)g_koRate);
            if ((size_t)span > len) span = (int)len;
            LONG w = g_koW;
            int per = span / n < 1 ? 1 : span / n;
            for (int i = 0; i < n; ++i)
            {
                float p = 0.f;
                for (int k = 0; k < per; k += 4) p = fmaxf(p, fabsf(g_koRing[(size_t)((long long)w - span + i * per + k + (long long)len * 64) % len]));
                out[i] = p > 1.f ? 1.f : p;
            }
        }

        void KoSamplePeaks(float* out, int n)
        {
            for (int i = 0; i < n; ++i) out[i] = 0.f;
            if (!g_init || n <= 0) return;
            Guard g(g_viewLock);
            for (int i = 0; i < n; ++i) { float p = g_koPeaks[i * 256 / n]; out[i] = p > 1.f ? 1.f : p; }
        }
    }

    // ---- one list of every sound (Studio SOUND knob) ----
    int SoundCount() { return SOUND_FIRST_VOICE + NUM_VOICES; }
    int CurrentSound()
    {
        if (g_cfg.engine == 4) return 0;
        if (g_cfg.engine == 2) return 1;
        if (g_cfg.engine == 6) return 2;
        int v = g_cfg.voice < 0 ? 0 : g_cfg.voice >= NUM_VOICES ? NUM_VOICES - 1 : g_cfg.voice;
        return SOUND_FIRST_VOICE + v;
    }
    std::string SoundListName(int i)
    {
        if (i == 0) return "Your Piano (sampled)";
        if (i == 1) return "SoundFont: " + SoundFontName();
        if (i == 2) return std::string("Grand: ") + PianoModel::ModelName(g_cfg.model.model);
        std::vector<std::string> n = VoiceNames();
        int v = i - SOUND_FIRST_VOICE;
        return v >= 0 && v < (int)n.size() ? n[(size_t)v] : std::string("?");
    }
    void SetSound(int i)
    {
        if (i <= 0) g_cfg.engine = 4;
        else if (i == 1) g_cfg.engine = 2;
        else if (i == 2) g_cfg.engine = 6;
        else
        {
            g_cfg.engine = 1;
            g_cfg.voice = i - SOUND_FIRST_VOICE >= NUM_VOICES ? NUM_VOICES - 1 : i - SOUND_FIRST_VOICE;
            if (g_cfg.voice == VOICE_KO) KoEnsureLoaded();
        }
    }
    std::vector<std::string> SoundNames()
    {
        std::vector<std::string> names;
        for (int i = 0; i < SoundCount(); ++i) names.push_back(SoundListName(i));
        return names;
    }
    struct SoundSlot
    {
        int sound = 0, teA = 50, teB = 50, preset = 1, fxPreset = 0;
        bool sampleKeys = false;
        PianoSynth::Lab lab;
        PianoModel::Params model;
        PianoFx::Params fx;
        PianoRack::Params inserts;
    };
    static SoundSlot g_soundSlots[8];
    static bool g_soundSlotsReady = false;
    static std::string g_soundSlotMessage;
    static void EnsureSoundSlots()
    {
        if (g_soundSlotsReady) return;
        g_soundSlotsReady = true;
        static const int defaults[8] = { 0, 4, 19, 16, 9, 20, 35, 5 };
        for (int i = 0; i < 8; ++i) g_soundSlots[i].sound = defaults[i];
        FILE* file = nullptr;
        if (_wfopen_s(&file, (DllFolder() + L"piano-sound-slots.dat").c_str(), L"rb") != 0 || !file) return;
        uint32_t header[3] = {}; SoundSlot saved[8];
        bool ok=fread(header,sizeof(header),1,file)==1&&header[0]==0x534E4450&&
            ((header[1]==1&&header[2]==sizeof(SoundSlot)-sizeof(PianoRack::Params))||(header[1]==2&&header[2]==sizeof(SoundSlot)));
        if(ok) for(auto& slot:saved) if(fread(&slot,header[2],1,file)!=1||!PianoRack::Valid(slot.inserts)) {ok=false;break;}
        fclose(file);
        if (ok)
            for (int i = 0; i < 8; ++i)
                if (saved[i].sound >= 0 && saved[i].sound < SoundCount()) g_soundSlots[i] = saved[i];
    }
    std::string SoundSlotInfo()
    {
        EnsureSoundSlots(); int i = (std::max)(0, (std::min)(7, g_cfg.quickSoundSlot - 1));
        return SoundListName(g_soundSlots[i].sound) + (g_soundSlotMessage.empty() ? "" : " - " + g_soundSlotMessage);
    }
    void LoadSoundSlot()
    {
        EnsureSoundSlots(); int i = (std::max)(0, (std::min)(7, g_cfg.quickSoundSlot - 1));
        const auto& slot = g_soundSlots[i];
        if(!SetInstrumentRack(-1,slot.inserts)) {g_soundSlotMessage="not enough memory for inserts";return;}
        SetSound(slot.sound); g_cfg.teA = slot.teA; g_cfg.teB = slot.teB;
        g_cfg.preset = slot.preset; g_cfg.lab = slot.lab; g_cfg.model = slot.model;
        g_cfg.fx = slot.fx; g_cfg.fxPreset = slot.fxPreset; g_cfg.sampleKeys = slot.sampleKeys;
        g_soundSlotMessage = "loaded for live / next recording";
    }
    void StoreSoundSlot()
    {
        EnsureSoundSlots(); int i = (std::max)(0, (std::min)(7, g_cfg.quickSoundSlot - 1));
        auto& slot = g_soundSlots[i];
        slot.sound = CurrentSound(); slot.teA = g_cfg.teA; slot.teB = g_cfg.teB; slot.preset = g_cfg.preset;
        slot.lab = g_cfg.lab; slot.model = g_cfg.model; slot.fx = g_cfg.fx; slot.fxPreset = g_cfg.fxPreset; slot.sampleKeys = g_cfg.sampleKeys;
        slot.inserts=InstrumentRack(-1);
        FILE* file = nullptr;
        if (_wfopen_s(&file, (DllFolder() + L"piano-sound-slots.dat").c_str(), L"wb") == 0 && file)
        {
            uint32_t header[] = { 0x534E4450, 2, sizeof(SoundSlot) };
            bool ok = fwrite(header, sizeof(header), 1, file) == 1 && fwrite(g_soundSlots, sizeof(g_soundSlots), 1, file) == 1;
            fclose(file); g_soundSlotMessage = ok ? "saved with effects" : "could not save slot to disk";
        }
        else g_soundSlotMessage = "stored for session; could not write slot file";
    }

    void KeepAudio(bool on) { if (on) { Init(); StartAudio(); } g_keepAudio = on; }
    void ChoirNote(int key, int vel, bool on) { if (g_init) Push({ (uint8_t)(on ? 0x90 : 0x80), 0, (uint8_t)key, (uint8_t)vel, 6 }); }
    void ChoirAllOff() { if (g_init) Push({ 0xB0, 0, 123, 0, 6 }); }

    std::vector<std::string> JamStyleNames()
    {
        int count = 0;
        const PianoDaw::JamStyle* s = PianoDaw::JamStyles(count);
        std::vector<std::string> n;
        for (int i = 0; i < count; ++i) n.push_back(s[i].name);
        return n;
    }

    std::vector<std::string> ScaleNames()
    {
        int count = 0;
        const PianoDaw::Scale* s = PianoDaw::Scales(count);
        std::vector<std::string> n;
        for (int i = 0; i < count; ++i) n.push_back(s[i].name);
        return n;
    }

    std::string JamStatus()
    {
        if (!g_cfg.jam) return "off";
        Transport t = GetTransport();
        std::vector<std::string> styles = JamStyleNames();
        std::string style = styles[(size_t)(g_cfg.jamStyle < 0 ? 0 : g_cfg.jamStyle) % styles.size()];
        if (!t.jamPlaying) return style + ": play a chord with your left hand (below " + std::string(NOTE_NAMES[g_cfg.jamSplit % 12]) + std::to_string(g_cfg.jamSplit / 12 - 1) + ")";
        int tc = 0;
        const PianoDaw::ChordType* ct = PianoDaw::ChordTypes(tc);
        return style + ": " + NOTE_NAMES[(t.jamRoot + 12) % 12] + ct[t.jamType % tc].suffix + (g_cfg.jamMemory ? "   (A0 = stop)" : "");
    }

    std::vector<std::string> DrumPatternNames()
    {
        int count = 0;
        const PianoDaw::Pattern* p = PianoDaw::Patterns(count);
        std::vector<std::string> n;
        for (int i = 0; i < count; ++i) n.push_back(p[i].name);
        return n;
    }

    void TapTempo()
    {
        static DWORD taps[5] = {};
        static int numTaps = 0;
        DWORD now = GetTickCount();
        if (numTaps && now - taps[numTaps - 1] > 2000) numTaps = 0;          // a pause starts over
        if (numTaps == 5) { memmove(taps, taps + 1, sizeof(DWORD) * 4); numTaps = 4; }
        taps[numTaps++] = now;
        if (numTaps >= 2)
        {
            double ms = (double)(taps[numTaps - 1] - taps[0]) / (double)(numTaps - 1);
            int bpm = (int)(60000.0 / ms + 0.5);
            if (bpm >= 30 && bpm <= 300) g_cfg.bpm = bpm;
        }
    }

    void LoopRecord()
    {
        Init();
        StartAudio();
        int next = g_loopState == LOOP_EMPTY || g_loopState == LOOP_ARMED ? 0 : g_loopLayers;   // the track that will be recorded
        if (next < MAX_LOOP_TRACKS) EnsureRig(next);                                      // its memory first (no lock held)
        Guard sq(g_seqLock);
        Guard g(g_synthLock);
        if ((g_loopState == LOOP_EMPTY || g_loopState == LOOP_PLAY || g_loopState == LOOP_STOPPED) &&
            (next >= MAX_LOOP_TRACKS || !g_rigs[next]))
        {
            g_loopFullUntil = GetTickCount() + 3000;
            g_loopMsg = "cannot allocate another track (limit or insufficient memory)";
            return;
        }
        switch (g_loopState)
        {
        case LOOP_EMPTY:
            LoopNotesOff();
            g_loop.clear(); g_loopLayers = 0;
            PrepareRig(0);
            if (g_cfg.loopWaitNote) g_loopState = LOOP_ARMED;
            else LoopStartRecording();
            break;
        case LOOP_ARMED:
            g_loopState = LOOP_EMPTY;                                        // pressed again before playing: never mind
            break;
        case LOOP_REC:                                                       // close the loop now
        {
            double len = g_beat - g_loopOrigin;
            if (g_loopLen >= 1e8)                                            // free: exactly as long as you played, no rounding to beats or bars
            {
                if (len < 0.1) len = 0.1;
                g_loopLen = len;
                for (LoopEv& e : g_loop) { e.pos = fmod(e.pos, len); if (e.pos < 0) e.pos += len; }
                LoopCloseLayer(len - 0.0005);
            }
            else LoopCloseLayer(len < g_loopLen ? len : g_loopLen - 0.001);
            g_loopState = g_loopLayers ? LOOP_PLAY : LOOP_EMPTY;
            break;
        }
        case LOOP_STOPPED:
        case LOOP_PLAY:
            if (g_loopLayers >= MAX_LOOP_TRACKS || !g_rigs[g_loopLayers]) { g_loopFullUntil = GetTickCount() + 3000; break; }
            if (g_loopState == LOOP_STOPPED) g_loopOrigin = g_beat;           // play and add a layer
            g_curLayer = g_loopLayers;
            PrepareRig(g_curLayer);
            memset(g_recOpen, 0, sizeof(g_recOpen));
            g_recPedal = false;
            g_loopState = LOOP_OVERDUB;
            if (g_livePedal) LoopRecordPedal(g_livePedal);
            break;
        case LOOP_OVERDUB:
            LoopCloseLayer(LoopPos(g_beat));
            g_loopState = LOOP_PLAY;
            break;
        default: break;
        }
    }

    void LoopPlayStop()
    {
        Init();
        StartAudio();
        Guard sq(g_seqLock);
        Guard g(g_synthLock);
        if (g_loopState == LOOP_OVERDUB) { LoopCloseLayer(LoopPos(g_beat)); g_loopState = LOOP_PLAY; }
        if (g_loopState == LOOP_PLAY) { LoopNotesOff(); g_loopState = LOOP_STOPPED; }
        else if (g_loopState == LOOP_STOPPED)
        {
            double bar = (double)BeatsPerBar();
            g_loopOrigin = BackingOn() && !g_loopFree ? ceil(g_beat / bar - 1e-9) * bar : g_beat;   // bar loops with drums: on the next bar
            g_loopState = LOOP_PLAY;
        }
    }

    void LoopUndo()
    {
        if (!g_init) return;
        Guard sq(g_seqLock);
        Guard g(g_synthLock);
        int drop = -1;
        if (g_loopState == LOOP_OVERDUB) { drop = g_curLayer; g_loopState = LOOP_PLAY; }
        else if (g_loopState == LOOP_REC || g_loopState == LOOP_ARMED) { drop = 0; g_loop.clear(); g_loopLayers = 0; g_loopState = LOOP_EMPTY; }
        else if (g_loopLayers > 0) { drop = g_loopLayers - 1; g_loopLayers--; }
        if (drop >= 0)
        {
            LoopNotesOff();
            g_loop.erase(std::remove_if(g_loop.begin(), g_loop.end(), [drop](const LoopEv& e) { return e.layer == drop; }), g_loop.end());
            if (drop < MAX_LOOP_TRACKS && g_rigs[drop])
            {
                g_rigs[drop]->ready = false;
                g_rigs[drop]->samples = PianoKeySamples::Bank();
                g_rigs[drop]->smp.ShareSamples(nullptr);
            }
        }
        if (g_loopLayers == 0 && g_loopState != LOOP_OVERDUB) { g_loop.clear(); g_loopState = LOOP_EMPTY; }
    }

    // ---- the tracks of the loop (menu) ----
    int LoopTrackCount() { return g_init ? g_loopLayers : 0; }
    static std::vector<std::string> TrackDescriptions(int first,int count)
    {
        struct Info { int engine=1,voice=0,preset=1,layerMode=0,layerVoice=0,volume=100,model=0,notes=0,pedals=0; bool mute=false,fx=false,has=false,samples=false,pitched=false,recording=false; };
        std::array<Info,MAX_LOOP_TRACKS> info{};
        {
            Guard sq(g_seqLock);
            Guard g(g_synthLock);
            for(int i=first;i<first+count;++i)
            {
                auto& out=info[i]; out.recording=i==g_loopLayers&&g_loopState==LOOP_OVERDUB;
                if(i>=g_loopLayers||!g_rigs[i]||!g_rigs[i]->ready) continue;
                const LoopRig& r = *g_rigs[i];
                out.has=true; out.engine=r.engine; out.voice=r.voice; out.preset=r.preset; out.layerMode=r.layerMode; out.layerVoice=r.layerVoice;
                out.volume=r.volume; out.mute=r.mute; out.fx=r.fx.on; out.model=r.modelParams.model;
                if (r.samples.enabled)
                {
                    out.pitched=r.samples.pitched&&r.samples.chromatic.sample!=nullptr;
                    for(const auto& slot:r.samples.keys) if(slot.sample) out.samples=true;
                }
            }
            // Count the whole arrangement in one pass for the GUI.
            for(const LoopEv& e:g_loop) if(e.layer>=first&&e.layer<first+count)
            { auto& out=info[e.layer]; out.notes+=e.on==EV_ON; out.pedals+=e.on==EV_PEDAL_DOWN||(e.on==EV_PEDAL&&e.vel>0); }
        }
        std::vector<std::string> names = VoiceNames();
        auto vn = [&names](int v) { return v >= 0 && v < (int)names.size() ? names[(size_t)v] : std::string("?"); };
        std::vector<std::string> result; result.reserve(count);
        for(int i=first;i<first+count;++i)
        {
            const auto& r=info[i];
            if(!r.has) { result.push_back(r.recording?"recording ...":"empty"); continue; }
            std::string s=r.engine==4?"Your Piano":r.engine==2?"SoundFont #"+std::to_string(r.preset):r.engine==3?"Windows Synth"
                :r.engine==6?std::string("Modeled ")+PianoModel::ModelName(r.model):vn(r.voice);
            if(r.layerMode) s+=(r.layerMode==1?" + ":" / ")+vn(r.layerVoice);
            if(r.pitched) s="Pitched sample"; else if(r.samples) s+=" + sample keys";
            s+=", "+std::to_string(r.notes)+" notes"; if(r.pedals) s+=", pedal"; if(!r.fx) s+=", no fx";
            if(r.mute) s+=" - MUTED"; else if(r.volume!=100) s+=" - "+std::to_string(r.volume)+"%";
            result.push_back(std::move(s));
        }
        return result;
    }
    std::vector<std::string> LoopTrackInfos() { return g_init?TrackDescriptions(0,MAX_LOOP_TRACKS):std::vector<std::string>(); }
    std::string LoopTrackInfo(int i) { return !g_init||i<0||i>=MAX_LOOP_TRACKS?"-":TrackDescriptions(i,1)[0]; }
    int LoopTrackVolume(int i)
    {
        if (!g_init || i < 0 || i >= MAX_LOOP_TRACKS) return 100;
        Guard g(g_synthLock);
        return g_rigs[i] ? g_rigs[i]->volume : 100;
    }
    void LoopTrackSetVolume(int i, int v)
    {
        if (!g_init || i < 0 || i >= MAX_LOOP_TRACKS) return;
        Guard g(g_synthLock);
        if (g_rigs[i]) g_rigs[i]->volume = v < 0 ? 0 : v > 200 ? 200 : v;
    }
    void LoopTrackMute(int i)
    {
        if (!g_init || i < 0 || i >= MAX_LOOP_TRACKS) return;
        Guard g(g_synthLock);
        if (g_rigs[i])
        {
            auto& r = *g_rigs[i]; r.mute = !r.mute;
            if (r.mute) for (int k = 0; k < 128; ++k) if (r.visible[k])
            { g_loopOn[k] = (uint8_t)(g_loopOn[k] > r.visible[k] ? g_loopOn[k] - r.visible[k] : 0); r.visible[k] = 0; LoopShow(k, 0, false); }
        }
    }
    // a recorded track takes the sound (instrument, effects ...) that is set right now
    void LoopTrackUseCurrentSound(int i)
    {
        if (!g_init || i < 0 || i >= MAX_LOOP_TRACKS) return;
        Guard sq(g_seqLock);
        Guard g(g_synthLock);
        if (!g_rigs[i] || !g_rigs[i]->ready || i >= g_loopLayers) return;
        int vol = g_rigs[i]->volume; bool mute = g_rigs[i]->mute;
        for(int k=0;k<128;++k) if(g_rigs[i]->visible[k])
        { g_loopOn[k]=(uint8_t)(g_loopOn[k]>g_rigs[i]->visible[k]?g_loopOn[k]-g_rigs[i]->visible[k]:0); LoopShow(k,0,false); }
        PrepareRig(i);
        SnapshotRig(i);
        g_rigs[i]->volume = vol; g_rigs[i]->mute = mute;
    }
    static std::string g_loopEditMessage;
    std::string LoopEditStatus() { return g_loopEditMessage.empty() ? "choose an instrument or effect for the selected recorded track" : g_loopEditMessage; }
    void LoopTrackSetSound(int i, int sound)
    {
        if (!g_init || i < 0 || i >= MAX_LOOP_TRACKS || sound < 0 || sound >= SoundCount()) return;
        if (sound == SOUND_FIRST_VOICE + VOICE_KO) KoEnsureLoaded();
        Guard sq(g_seqLock); Guard g(g_synthLock);
        if (!g_rigs[i] || !g_rigs[i]->ready || i >= g_loopLayers) { g_loopEditMessage = "record this track first"; return; }
        if (sound == 0 && !g_sampler.Ready()) { g_loopEditMessage = "load your sampled piano first"; return; }
        if (sound == 1 && !g_tsf && !g_rigs[i]->sf) { g_loopEditMessage = "load a SoundFont in the live sound first"; return; }
        Settings patch = g_cfg;
        patch.engine = sound == 0 ? 4 : sound == 1 ? 2 : sound == 2 ? 6 : 1;
        if (sound >= SOUND_FIRST_VOICE) patch.voice = sound - SOUND_FIRST_VOICE;
        patch.sampleKeys = false;
        LoopRig& r = *g_rigs[i];
        patch.layerMode = r.layerMode; patch.layerVoice = r.layerVoice; patch.layerVolume = r.layerVolume;
        patch.layerOctave = r.layerOctave; patch.splitKey = r.splitKey;
        PianoFx::Params fx = r.fx; int fxPreset=r.fxPreset, volume = r.volume; bool mute = r.mute;
        patch.inserts=r.inserts;
        for(int k=0;k<128;++k) if(r.visible[k])
        { g_loopOn[k]=(uint8_t)(g_loopOn[k]>r.visible[k]?g_loopOn[k]-r.visible[k]:0); LoopShow(k,0,false); }
        try
        {
            PrepareRig(i);
            if (patch.voice == VOICE_KO) { r.ko = g_koSample; r.koRate = g_koSampleRate; }
            r.insertRuntime.Prepare(patch.inserts);
            SnapshotRig(i, &patch);
            r.fx = fx; r.fxPreset=fxPreset; r.volume = volume; r.mute = mute;
            g_loopEditMessage = "track " + std::to_string(i + 1) + " instrument changed; live sound kept";
        }
        catch (const std::bad_alloc&) { g_loopEditMessage = "not enough memory for that track sound"; }
    }
    void LoopTrackSetFx(int i, int preset)
    {
        if (!g_init || i < 0 || i >= MAX_LOOP_TRACKS) return;
        Guard g(g_synthLock);
        if (!g_rigs[i] || !g_rigs[i]->ready || i >= g_loopLayers) { g_loopEditMessage = "record this track first"; return; }
        int amount = g_rigs[i]->fx.amount;
        g_rigs[i]->fx = FxPresetParams(preset); g_rigs[i]->fx.amount = amount;
        g_rigs[i]->fxPreset=preset;
        g_loopEditMessage = "track " + std::to_string(i + 1) + " effect changed";
    }
    int LoopTrackFxAmount(int i)
    {
        if (!g_init || i < 0 || i >= MAX_LOOP_TRACKS) return 100;
        Guard g(g_synthLock); return g_rigs[i] ? g_rigs[i]->fx.amount : 100;
    }
    int LoopTrackSound(int i)
    { Init(); Guard g(g_synthLock); if(i<0||i>=MAX_LOOP_TRACKS||!g_rigs[i]) return 0; const auto& r=*g_rigs[i]; return r.engine==4?0:r.engine==2?1:r.engine==6?2:SOUND_FIRST_VOICE+r.voice; }
    int LoopTrackEffect(int i)
    { Init(); Guard g(g_synthLock); return i>=0&&i<MAX_LOOP_TRACKS&&g_rigs[i]?g_rigs[i]->fxPreset:0; }
    void LoopTrackSetFxAmount(int i, int amount)
    {
        if (!g_init || i < 0 || i >= MAX_LOOP_TRACKS) return;
        Guard g(g_synthLock);
        if (g_rigs[i]) g_rigs[i]->fx.amount = (std::max)(0, (std::min)(100, amount));
    }

    void LoopClear()
    {
        if (!g_init) return;
        Guard sq(g_seqLock);
        Guard g(g_synthLock);
        LoopNotesOff();
        for (LoopRig* r : g_rigs) if (r)
        { r->ready = false; r->samples = PianoKeySamples::Bank(); r->smp.ShareSamples(nullptr); }
        g_loop.clear();
        g_loopLayers = 0;
        g_loopState = LOOP_EMPTY;
        g_queuedSection = -1; g_sectionPasses = 0;
    }
    int LoopSectionCount() { Init(); Guard sq(g_seqLock); return (int)g_sections.size(); }
    int LoopActiveSection() { Init(); Guard sq(g_seqLock); return g_section; }
    int LoopQueuedSection() { Init(); Guard sq(g_seqLock); return g_queuedSection; }
    int LoopSectionPasses() { Init(); Guard sq(g_seqLock); return g_sectionPasses; }
    std::string LoopSectionName(int i) { Init(); Guard sq(g_seqLock); return i >= 0 && i < (int)g_sections.size() ? g_sections[i].name : ""; }
    int LoopSectionRepeats(int i) { Init(); Guard sq(g_seqLock); return i >= 0 && i < (int)g_sections.size() ? g_sections[i].repeats : 4; }
    void LoopSectionSetRepeats(int i, int repeats) { Init(); Guard sq(g_seqLock); if (i >= 0 && i < (int)g_sections.size()) g_sections[i].repeats = (std::max)(1, (std::min)(128, repeats)); }
    void LoopSectionRename(int i, const std::string& name) { Init(); Guard sq(g_seqLock); if (i >= 0 && i < (int)g_sections.size() && !name.empty()) g_sections[i].name = name.substr(0, 64); }
    bool LoopAutoAdvance() { Init(); Guard sq(g_seqLock); return g_autoSections; }
    void LoopSetAutoAdvance(bool on) { Init(); Guard sq(g_seqLock); g_autoSections = on; g_sectionPasses = 0; }
    void LoopSelectSection(int i, bool immediate)
    {
        Init(); StartAudio();
        if (g_loopState == LOOP_REC || g_loopState == LOOP_OVERDUB || g_loopState == LOOP_ARMED) LoopRecord();
        Guard sq(g_seqLock); Guard g(g_synthLock);
        if (i < 0 || i >= (int)g_sections.size()) return;
        if (i == g_section) { g_queuedSection = -1; return; }
        if (!immediate && g_loopState == LOOP_PLAY) g_queuedSection = i;
        else SwitchSection(i, g_beat, g_loopState == LOOP_PLAY);
    }
    void LoopNextSection()
    {
        Init(); int next=-1;
        { Guard sq(g_seqLock); for(int offset=1;offset<(int)g_sections.size();++offset)
          { int candidate=(g_section+offset)%(int)g_sections.size(); if(g_sections[candidate].layers>0) { next=candidate; break; } } }
        if(next>=0) LoopSelectSection(next);
    }
    void LoopAddSection()
    {
        Init();
        if (g_loopState == LOOP_REC || g_loopState == LOOP_OVERDUB || g_loopState == LOOP_ARMED) LoopRecord();
        Guard sq(g_seqLock); Guard g(g_synthLock);
        if (g_sections.size() >= LOOP_SECTION_LIMIT) return;
        LoopSection s; s.name = "Loop " + std::to_string(g_sections.size() + 1); g_sections.push_back(std::move(s));
        SwitchSection((int)g_sections.size() - 1, g_beat, false);
    }
    void GetLoopNotes(std::vector<float>& positions, std::vector<int>& keys, std::vector<int>& tracks)
    {
        Init(); Guard sq(g_seqLock); positions.clear(); keys.clear(); tracks.clear();
        for (const auto& e : g_loop) if (e.on == EV_ON)
        { positions.push_back((float)e.pos); keys.push_back(e.key); tracks.push_back(e.layer); if (positions.size() >= 4096) break; }
    }
    static std::string g_projectStatus = "Projects include instruments, effects and sample audio";
    static void ProjectStatus(const std::string& s) { Guard g(g_sampLock); g_projectStatus=s; }
    std::string LoopProjectStatus() { Init(); Guard g(g_sampLock); return g_projectStatus; }
    PianoRack::Params InstrumentRack(int track)
    {
        Init(); Guard g(g_synthLock);
        return track<0?g_cfg.inserts:track<g_loopLayers&&g_rigs[track]?g_rigs[track]->inserts:PianoRack::Params();
    }
    bool SetInstrumentRack(int track,const PianoRack::Params& rack)
    {
        Init(); if(!PianoRack::Valid(rack)) return false;
        Guard sq(g_seqLock); Guard g(g_synthLock);
        try {
            if(track<0) {
                g_liveInserts.Prepare(rack);
                if(g_loopState>=LOOP_ARMED&&g_loopState<=LOOP_OVERDUB&&g_curLayer<MAX_LOOP_TRACKS&&g_rigs[g_curLayer]&&!g_rigs[g_curLayer]->ready) g_rigs[g_curLayer]->insertRuntime.Prepare(rack);
                g_cfg.inserts=rack;
            }
            else if(track<g_loopLayers&&g_rigs[track]) { g_rigs[track]->insertRuntime.Prepare(rack); g_rigs[track]->inserts=rack; }
            else return false;
            return true;
        } catch(const std::bad_alloc&) { return false; }
    }
    std::wstring LoopProjectFolder() { auto f=DllFolder()+L"looper-projects\\"; CreateDirectoryW(f.c_str(),nullptr); return f; }
    static PianoProject::Track CaptureLive()
    {
        PianoProject::Track t; auto& p=t.patch; const auto& c=g_cfg; t.inserts=c.inserts;
        p.engine=c.engine; if(p.engine==0||p.engine==5) p.engine=g_sampler.Ready()?4:1;
        p.voice=c.voice; p.preset=c.preset; p.teA=c.teA; p.teB=c.teB; p.koStart=c.koStart;
        p.release=c.release; p.releaseVolume=c.releaseVolume; p.resonance=c.sampleResonance; p.lab=c.lab; p.fx=c.fx; p.model=c.model;
        p.layerMode=c.layerMode; p.layerVoice=c.layerVoice; p.layerVolume=c.layerVolume; p.layerOctave=c.layerOctave; p.splitKey=c.splitKey;
        p.flags=(c.releaseSounds?1u:0u)|(c.sampleOneShot?4u:0u); p.koRate=g_koSampleRate; p.fxPreset=c.fxPreset;
        t.piano=g_sampler.GetLibrary(); t.font=g_tsfBytes; t.samples=g_keySamples;
        if((p.engine==4&&!t.piano)||(p.engine==2&&!t.font)) p.engine=1;
        if(!g_koSample.empty()) t.ko=std::make_shared<std::vector<float>>(g_koSample);
        return t;
    }
    bool SaveLoopProject(const std::wstring& path)
    {
        Init(); if(InterlockedCompareExchange(&g_projectBusy,1,0)) return false;
        std::wstring temporary=path+L".writing";
        try
        {
            ProjectStatus("Saving project and embedded audio...");
            if(g_loopState==LOOP_REC||g_loopState==LOOP_OVERDUB||g_loopState==LOOP_ARMED) LoopRecord();
            PianoProject::Project p;
            {
                Guard sq(g_seqLock); Guard g(g_synthLock);
                p.bpm=g_cfg.bpm; p.beatsPerBar=g_cfg.beatsPerBar; p.master=g_cfg.volume; p.loopVolume=g_cfg.loopVolume; p.active=g_section; p.automatic=g_autoSections;
                p.loopBars=g_cfg.loopBars; p.quantize=g_cfg.loopQuantize; p.customBeats=g_cfg.loopBeats; p.customTenths=g_cfg.loopTenths;
                p.drums=g_cfg.drums; p.drumPattern=g_cfg.drumPattern; p.drumKit=g_cfg.drumKit; p.drumVolume=g_cfg.drumVolume; p.metro=g_cfg.metronome; p.metroVolume=g_cfg.metroVolume; p.swing=g_cfg.swing;
                p.fxPreset=g_cfg.fxPreset; memcpy(p.drumTone.data(),g_cfg.drumTone,sizeof(g_cfg.drumTone)); p.live=CaptureLive();
                for(int index=0;index<(int)g_sections.size();++index)
                {
                    const auto& stored=g_sections[index]; bool active=index==g_section;
                    PianoProject::Section s; s.name=stored.name; s.repeats=stored.repeats; s.free=active?g_loopFree:stored.free; s.length=active?g_loopLen:stored.length;
                    if(s.length>=1e8) s.length=4;
                    int count=active?g_loopLayers:stored.layers;
                    for(int i=0;i<count;++i) { auto* r=active?g_rigs[i]:stored.rigs[i]; if(!r||!r->ready) throw std::runtime_error("track is not ready to save"); s.tracks.push_back(CaptureRig(*r)); }
                    const auto& events=active?g_loop:stored.events; for(const auto& e:events) s.events.push_back({e.pos,e.on,e.key,e.vel,e.layer});
                    p.sections.push_back(std::move(s));
                }
            }
            PianoProject::Save(std::filesystem::path(temporary),p);
            if(!MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) throw std::runtime_error("cannot replace project file");
            ProjectStatus("Saved: "+Narrow(path)); InterlockedExchange(&g_projectBusy,0); return true;
        }
        catch(const std::exception& e) { DeleteFileW(temporary.c_str()); ProjectStatus(std::string("Save failed: ")+e.what()); InterlockedExchange(&g_projectBusy,0); return false; }
    }
    bool LoadLoopProject(const std::wstring& path)
    {
        Init(); if(InterlockedCompareExchange(&g_projectBusy,1,0)) return false;
        std::vector<LoopSection> staged;
        std::vector<std::pair<std::shared_ptr<const std::vector<uint8_t>>,tsf*>> fonts;
        tsf* liveFont=nullptr;
        try
        {
            ProjectStatus("Reading project and preparing instruments...");
            if(g_setLoading||g_sfLoading) throw std::runtime_error("wait for the current instrument import to finish, then open the project");
            auto p=PianoProject::Load(std::filesystem::path(path));
            PianoRack::Runtime stagedInserts; stagedInserts.Prepare(p.live.inserts);
            std::vector<float> liveKo=p.live.ko?*p.live.ko:std::vector<float>();
            auto fontFor=[&](const PianoProject::Track& t)->tsf*
            {
                if(!t.font) return nullptr;
                for(const auto& f:fonts) if(f.first==t.font) return f.second;
                tsf* font=tsf_load_memory(t.font->data(),(int)t.font->size());
                if(!font) throw std::runtime_error("embedded SoundFont cannot be loaded");
                tsf_set_output(font,TSF_STEREO_INTERLEAVED,RATE,0); fonts.push_back({t.font,font}); return font;
            };
            for(const auto& section:p.sections)
            {
                staged.emplace_back(); auto& s=staged.back(); s.name=section.name; s.repeats=section.repeats; s.length=section.length; s.free=section.free; s.layers=(int)section.tracks.size();
                for(const auto& e:section.events) s.events.push_back({e.pos,e.on,e.key,e.vel,e.layer});
                for(int i=0;i<s.layers;++i) { s.rigs[i]=NewRig(); if(!s.rigs[i]) throw std::bad_alloc(); RestoreRig(*s.rigs[i],section.tracks[i],fontFor(section.tracks[i])); }
            }
            if(auto* master=fontFor(p.live)) { liveFont=tsf_copy(master); if(!liveFont) throw std::bad_alloc(); tsf_set_max_voices(liveFont,128); tsf_channel_set_presetindex(liveFont,0,p.live.patch.preset-1); }
            if(!g_setsScanned) ReloadSampleSets(); if(!g_sfScanned) ReloadSoundFonts();
            {
                Guard sq(g_seqLock); Guard g(g_synthLock);
                LiveAllOff();
                g_liveInserts.Swap(stagedInserts); g_cfg.inserts=p.live.inserts;
                for(auto*& r:g_rigs) { DeleteRig(r); r=nullptr; }
                for(auto& s:g_sections) for(auto*& r:s.rigs) { DeleteRig(r); r=nullptr; }
                g_sections.swap(staged); g_section=p.active;
                g_loop.clear(); auto& current=g_sections[g_section]; g_loop.swap(current.events);
                for(int i=0;i<MAX_LOOP_TRACKS;++i) std::swap(g_rigs[i],current.rigs[i]);
                g_loopLayers=current.layers; g_loopLen=current.length; g_loopFree=current.free; g_loopOrigin=0; g_beat=0;
                g_loopState=g_loopLayers?LOOP_STOPPED:LOOP_EMPTY; g_queuedSection=-1; g_sectionPasses=0; g_autoSections=p.automatic;
                g_cfg.bpm=p.bpm; g_cfg.beatsPerBar=p.beatsPerBar; g_cfg.volume=p.master; g_cfg.loopVolume=p.loopVolume; g_cfg.loopBars=p.loopBars; g_cfg.loopQuantize=p.quantize; g_cfg.loopBeats=p.customBeats; g_cfg.loopTenths=p.customTenths;
                g_cfg.drums=p.drums!=0; g_cfg.drumPattern=p.drumPattern; g_cfg.drumKit=p.drumKit; g_cfg.drumVolume=p.drumVolume; g_cfg.metronome=p.metro!=0; g_cfg.metroVolume=p.metroVolume; g_cfg.swing=p.swing;
                g_cfg.fxPreset=p.fxPreset; memcpy(g_cfg.drumTone,p.drumTone.data(),sizeof(g_cfg.drumTone));
                const auto& c=p.live.patch; g_cfg.engine=c.engine; g_cfg.voice=c.voice; g_cfg.preset=c.preset; g_cfg.teA=c.teA; g_cfg.teB=c.teB; g_cfg.koStart=c.koStart;
                g_cfg.lab=c.lab; g_cfg.fx=c.fx; g_cfg.model=c.model; g_cfg.release=c.release; g_cfg.releaseVolume=c.releaseVolume; g_cfg.releaseSounds=(c.flags&1)!=0; g_cfg.sampleResonance=c.resonance;
                g_cfg.sampleOneShot=(c.flags&4)!=0;
                g_cfg.layerMode=c.layerMode; g_cfg.layerVoice=c.layerVoice; g_cfg.layerVolume=c.layerVolume; g_cfg.layerOctave=c.layerOctave; g_cfg.splitKey=c.splitKey;
                g_cfg.arp=false; g_cfg.noteEcho=false; g_cfg.jam=false; g_cfg.seqPlay=false;
                g_sampler.UseLibrary(p.live.piano); g_keySamples=p.live.samples; g_cfg.sampleKeys=g_keySamples.enabled; g_cfg.samplePitched=g_keySamples.pitched; g_cfg.sampleRoot=g_keySamples.root;
                g_keyPlayer.AllOff(); g_pendingSample=PianoKeySamples::Slot(); g_sampleBinding=false;
                g_koSample.swap(liveKo); g_koSampleRate=c.koRate;
                g_te.SetSample(g_koSample.data(),(int)g_koSample.size(),g_koSampleRate); g_layerTe.SetSample(g_koSample.data(),(int)g_koSample.size(),g_koSampleRate); g_koPrev.SetSample(g_koSample.data(),(int)g_koSample.size(),g_koSampleRate);
                if(g_tsf) tsf_close(g_tsf); g_tsf=liveFont; liveFont=nullptr; g_tsfBytes=p.live.font; g_tsfIndex=g_cfg.soundfont-1; g_sfWant=g_tsfIndex; g_tsfPresetSet=-1;
                g_setLoaded=g_cfg.sampleSet-1; g_setWant=g_setLoaded; g_setCleanupWant=g_cfg.sampleCleanup;
                g_fx.Clear(); memset(g_recOpen,0,sizeof(g_recOpen)); g_recPedal=0;
                // Old sections have been destroyed; remove their non-owning pointers before staged cleanup.
                for(auto& old:staged) old.rigs.fill(nullptr);
            }
            SetSampleStatus("Embedded project piano (reload explicitly to choose a disk set)");
            for(auto& f:fonts) tsf_close(f.second);
            StartAudio(); ProjectStatus("Loaded: "+Narrow(path)+" - press Play"); InterlockedExchange(&g_projectBusy,0); return true;
        }
        catch(const std::exception& e)
        {
            if(liveFont) tsf_close(liveFont); for(auto& s:staged) for(auto* r:s.rigs) DeleteRig(r); for(auto& f:fonts) tsf_close(f.second);
            ProjectStatus(std::string("Load failed; current project kept: ")+e.what()); InterlockedExchange(&g_projectBusy,0); return false;
        }
    }

    // -----------------------------------------------------------------
    //  Capture: what you just played -> a .mid file, and into the looper (Ableton Live's "Capture MIDI")
    // -----------------------------------------------------------------
    // guess the tempo from when the notes started (seconds)
    static double DetectTempo(const std::vector<double>& on)
    {
        if (on.size() < 4) return 0.0;
        double best = 0.0, bestScore = -1e9;
        for (double bpm = 60.0; bpm <= 180.0; bpm += 0.25)
        {
            double sub = 60.0 / bpm / 2.0;                               // eighth notes
            double re = 0, im = 0, re4 = 0, im4 = 0;
            for (double t : on)
            {
                double a = 6.283185307 * (t - on[0]) / sub;
                re += cos(a); im += sin(a);
                re4 += cos(a * 0.5); im4 += sin(a * 0.5);                 // quarter notes count too
            }
            double n = (double)on.size();
            double score = sqrt(re * re + im * im) / n + 0.5 * sqrt(re4 * re4 + im4 * im4) / n;
            score -= 0.15 * ((bpm - 110.0) / 50.0) * ((bpm - 110.0) / 50.0);  // most music is somewhere around 110
            if (score > bestScore) { bestScore = score; best = bpm; }
        }
        return best;
    }

    void Capture()
    {
        Init();
        std::vector<CapEv> ev;
        { Guard g(g_recLock); ev = g_cap; }
        if (ev.empty()) { g_capMsg = "nothing played yet"; return; }
        // the last phrase: back to the first pause of 5 seconds, at most 3 minutes
        size_t start = ev.size() - 1;
        while (start > 0 && ev[start].sec - ev[start - 1].sec < 5.0 && ev.back().sec - ev[start - 1].sec < 180.0) --start;
        while (start < ev.size() && !ev[start].on) ++start;
        if (start >= ev.size()) { g_capMsg = "nothing played yet"; return; }
        std::vector<CapEv> ph(ev.begin() + (long)start, ev.end());

        // pair the notes (a note still held ends where the phrase ends)
        struct N { double t0, t1, b0, b1; int key, vel; };
        std::vector<N> notes;
        int open[128]; for (int& o : open) o = -1;
        for (const CapEv& e : ph)
        {
            if (e.on) { if (open[e.key] >= 0) { notes[(size_t)open[e.key]].t1 = e.sec; notes[(size_t)open[e.key]].b1 = e.beat; } open[e.key] = (int)notes.size(); notes.push_back({ e.sec, -1, e.beat, -1, e.key, e.vel }); }
            else if (open[e.key] >= 0) { notes[(size_t)open[e.key]].t1 = e.sec; notes[(size_t)open[e.key]].b1 = e.beat; open[e.key] = -1; }
        }
        double endSec = ph.back().sec, endBeat = ph.back().beat;
        for (N& n : notes) if (n.t1 < 0) { n.t1 = endSec > n.t0 ? endSec : n.t0 + 0.2; n.b1 = endBeat > n.b0 ? endBeat : n.b0 + 0.25; }
        if (notes.empty()) { g_capMsg = "nothing played yet"; return; }

        // tempo: the running one, or guessed from your playing
        bool clock = ph.front().clock && ph.back().clock;
        double bpm = (double)g_cfg.bpm;
        if (!clock)
        {
            std::vector<double> onsets;
            for (const N& n : notes) if (onsets.empty() || n.t0 - onsets.back() > 0.05) onsets.push_back(n.t0);
            double guess = DetectTempo(onsets);
            if (guess > 0) bpm = guess;
        }
        double spb = 60.0 / bpm;
        int bpb = BeatsPerBar();
        double origin = clock ? floor(notes[0].b0 / bpb + 0.02) * bpb : 0.0;
        auto beatOf = [&](double sec, double beat) { return clock ? beat - origin : (sec - notes[0].t0) / spb; };

        // 1. always: a MIDI file
        std::vector<RecEvent> rec;
        double firstSec = notes[0].t0;
        for (const N& n : notes)
        {
            rec.push_back({ (DWORD)((n.t0 - firstSec) * 1000.0), 0x90, (uint8_t)n.key, (uint8_t)n.vel });
            rec.push_back({ (DWORD)((n.t1 - firstSec) * 1000.0), 0x80, (uint8_t)n.key, 64 });
        }
        std::stable_sort(rec.begin(), rec.end(), [](const RecEvent& a, const RecEvent& b) { return a.ms < b.ms; });
        SYSTEMTIME st; GetLocalTime(&st);
        wchar_t name[96];
        swprintf_s(name, L"capture %04d-%02d-%02d %02d-%02d-%02d.mid", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        std::wstring folder = DllFolder() + L"piano-songs\\";
        CreateDirectoryW(folder.c_str(), nullptr);
        bool saved = WriteMidi(folder + name, rec);
        if (saved) ReloadSongs();

        // 2. into the looper (if it is free): a loop of 1, 2, 4 or 8 bars
        double lenBeats = 0;
        for (const N& n : notes) lenBeats = fmax(lenBeats, beatOf(n.t0, n.b0) + 0.25);
        int bars = 0;
        for (int b : { 1, 2, 4, 8 }) if (b * bpb >= lenBeats - 0.25) { bars = b; break; }
        char msg[200];
        StartAudio();
        EnsureRig(0);
        {
            Guard sq(g_seqLock);
            Guard g(g_synthLock);
            if (bars && g_loopState == LOOP_EMPTY && g_rigs[0])
            {
                double L = (double)(bars * bpb);
                g_loop.clear();
                PrepareRig(0);
                for (const N& n : notes)
                {
                    double p0 = beatOf(n.t0, n.b0), p1 = beatOf(n.t1, n.b1);
                    if (p0 < 0) p0 = 0;
                    p0 = fmod(p0, L);
                    if (p1 > L - 0.01) p1 = L - 0.01;
                    if (p1 <= p0) p1 = fmin(p0 + 0.1, L - 0.005);
                    g_loop.push_back({ p0, EV_ON, (uint8_t)n.key, (uint8_t)n.vel, 0 });
                    g_loop.push_back({ p1, EV_OFF, (uint8_t)n.key, 0, 0 });
                }
                std::stable_sort(g_loop.begin(), g_loop.end(), [](const LoopEv& a, const LoopEv& b) { return a.pos < b.pos; });
                g_loopLen = L;
                g_loopLayers = 1;
                g_loopFree = false;
                SnapshotRig(0);                                                      // the track plays with the sound that is set now
                if (clock) g_loopOrigin = origin;                                    // stays in time with what is running
                else { g_cfg.bpm = (int)(bpm + 0.5); g_beat = 0.0; g_loopOrigin = 0.0; }   // the tempo you played in
                g_loopState = LOOP_PLAY;
                sprintf_s(msg, "captured %d notes at %d BPM -> looping %d bar%s%s", (int)notes.size(), (int)(bpm + 0.5), bars, bars > 1 ? "s" : "", saved ? " + saved as .mid" : "");
            }
            else
                sprintf_s(msg, "captured %d notes (%d BPM)%s%s", (int)notes.size(), (int)(bpm + 0.5), saved ? " - saved as .mid" : "",
                          g_loopState != LOOP_EMPTY ? " (looper busy: Clear it to loop)" : " (longer than 8 bars: file only)");
        }
        g_capMsg = msg;
        Log::Write("[PIANO] %s", msg);
    }

    std::string CaptureStatus() { return g_capMsg.empty() ? std::string("plays along always - nothing to start") : g_capMsg; }

    void LoopSave()
    {
        if (!g_init) return;
        std::vector<LoopEv> ev;
        double len = 4.0;
        {
            Guard sq(g_seqLock);
            for (const LoopEv& e : g_loop) if (e.layer < g_loopLayers) ev.push_back(e);
            len = g_loopLen;
        }
        if (ev.empty() || len >= 1e8) { g_loopMsg = "nothing to save yet"; return; }
        // a note whose "off" wrapped around to the start of the loop ends after the loop instead
        std::stable_sort(ev.begin(), ev.end(), [](const LoopEv& a, const LoopEv& b) { return a.pos < b.pos; });
        std::vector<LoopEv> out;
        std::vector<int> open[128];
        for (const LoopEv& e : ev) if (e.on == EV_ON) { open[e.key].push_back((int)out.size()); out.push_back(e); }
        for (const LoopEv& e : ev) if (e.on >= EV_PEDAL_DOWN) out.push_back(e);   // includes continuous half-pedal events
        for (const LoopEv& e : ev)
            if (e.on == EV_OFF)
            {
                LoopEv o = e;
                if (!open[e.key].empty())
                {
                    const LoopEv& on = out[(size_t)open[e.key].front()];
                    if (o.pos < on.pos) o.pos += len;
                    open[e.key].erase(open[e.key].begin());
                }
                out.push_back(o);
            }
        std::stable_sort(out.begin(), out.end(), [](const LoopEv& a, const LoopEv& b) { return a.pos < b.pos; });
        double msPerBeat = 60000.0 / (double)(g_cfg.bpm < 30 ? 30 : g_cfg.bpm);
        std::vector<RecEvent> rec;
        for (int rep = 0; rep < 2; ++rep)                                    // twice round, so it is easy to hear the loop
            for (const LoopEv& e : out)
            {
                DWORD ms = (DWORD)((e.pos + rep * len) * msPerBeat);
                if (e.on >= EV_PEDAL_DOWN) rec.push_back({ ms, 0xB0, 64, (uint8_t)(e.on == EV_PEDAL ? e.vel : e.on == EV_PEDAL_DOWN ? 127 : 0) });
                else rec.push_back({ ms, (uint8_t)(e.on == EV_ON ? 0x90 : 0x80), e.key, (uint8_t)(e.on == EV_ON ? e.vel : 64) });
            }
        if (!rec.empty()) rec.push_back({ (DWORD)(2.0 * len * msPerBeat), 0xB0, 64, 0 });       // the pedal up at the end
        std::stable_sort(rec.begin(), rec.end(), [](const RecEvent& a, const RecEvent& b) { return a.ms < b.ms; });
        SYSTEMTIME t; GetLocalTime(&t);
        wchar_t name[96];
        swprintf_s(name, L"loop %04d-%02d-%02d %02d-%02d-%02d.mid", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        std::wstring folder = DllFolder() + L"piano-songs\\";
        CreateDirectoryW(folder.c_str(), nullptr);
        if (WriteMidi(folder + name, rec)) { g_loopMsg = "saved " + Narrow(name); ReloadSongs(); }
        else g_loopMsg = "could not save the loop";
    }

    Transport GetTransport()
    {
        Transport t;
        if (!g_init) return t;
        Guard v(g_viewLock);
        t = g_transport;
        return t;
    }

    std::string LoopStatus()
    {
        Transport t = GetTransport();
        char b[200];
        int bpb = t.beatsPerBar < 1 ? 1 : t.beatsPerBar;
        double spb = 60.0 / (double)(t.bpm < 30 ? 30 : t.bpm);           // seconds per beat
        bool bars = !g_loopFree && t.loopLen > 0 && fabs(t.loopLen / bpb - floor(t.loopLen / bpb + 0.5)) < 0.01;
        auto where = [&](char* out, size_t n)
        {
            if (bars) sprintf_s(out, n, "bar %d / %d", (int)(t.loopPos / bpb) + 1, (int)(t.loopLen / bpb + 0.5f));
            else sprintf_s(out, n, "%.1f / %.2f s", t.loopPos * spb, t.loopLen * spb);
        };
        char pos[64] = "";
        std::string full = GetTickCount() < g_loopFullUntil ? "  (track limit or insufficient memory - Undo a track first)" : "";
        switch (t.loopState)
        {
        case LOOP_ARMED: return "waiting - starts with your first note";
        case LOOP_REC:
            if (t.loopLen > 0) { where(pos, sizeof(pos)); sprintf_s(b, "RECORDING %s", pos); }
            else sprintf_s(b, "RECORDING %.2f s - press Record again to close the loop", t.loopPos * spb);
            return b;
        case LOOP_PLAY:    where(pos, sizeof(pos)); sprintf_s(b, "playing, %d track%s, %s", t.loopLayers, t.loopLayers == 1 ? "" : "s", pos); return b + full;
        case LOOP_OVERDUB: where(pos, sizeof(pos)); sprintf_s(b, "RECORDING TRACK %d, %s", t.loopLayers + 1, pos); return b;
        case LOOP_STOPPED: sprintf_s(b, "stopped, %d track%s", t.loopLayers, t.loopLayers == 1 ? "" : "s"); return b + full;
        default: return g_loopMsg.empty() ? std::string("empty") : g_loopMsg;
        }
    }

    std::string LoopLengthInfo()
    {
        double bpm = (double)(g_cfg.bpm < 30 ? 30 : g_cfg.bpm);
        char b[96];
        switch (g_cfg.loopBars)
        {
        case 4: return "as long as you play (Record again closes it, exactly)";
        case 5: { double beats = (double)(g_cfg.loopBeats < 1 ? 1 : g_cfg.loopBeats) / 4.0; sprintf_s(b, "%.2f beats = %.2f s at %d BPM", beats, beats * 60.0 / bpm, (int)bpm); return b; }
        case 6: { double sec = (double)(g_cfg.loopTenths < 2 ? 2 : g_cfg.loopTenths) / 10.0; sprintf_s(b, "%.1f s = %.2f beats at %d BPM", sec, sec * bpm / 60.0, (int)bpm); return b; }
        default: return "in bars (in time with the drums)";
        }
    }

    std::string StudioStatus()
    {
        std::string s = std::to_string(g_cfg.bpm) + " BPM";
        if (g_cfg.drums) s += ", drums: " + DrumPatternNames()[(size_t)(g_cfg.drumPattern < 0 ? 0 : g_cfg.drumPattern) % DrumPatternNames().size()];
        if (g_cfg.metronome) s += ", metronome";
        if (g_cfg.arp) s += ", arpeggiator";
        if (g_cfg.chordMode) s += ", chords";
        if (g_cfg.layerMode) s += g_cfg.layerMode == 1 ? ", layer" : ", split";
        if (g_loopState != LOOP_EMPTY) s += ", looper";
        if (g_cfg.engine == 0 && (g_cfg.arp || g_cfg.chordMode)) s += " (chords / arp need a PC sound)";
        return s;
    }

    // -----------------------------------------------------------------
    //  Effect presets
    // -----------------------------------------------------------------
    const std::vector<std::string> FX_PRESETS = PianoPresets::Names();
    static PianoFx::Params FxPresetParams(int index) { return PianoPresets::Get(index); }
    void ApplyFxPreset(int index)
    {
        int amount = g_cfg.fx.amount;
        g_cfg.fx = FxPresetParams(index); g_cfg.fx.amount = amount;
        g_cfg.fxPreset = index;
        Log::Write("[PIANO] effects: %s", index >= 0 && index < (int)FX_PRESETS.size() ? FX_PRESETS[index].c_str() : "?");
    }
    // -----------------------------------------------------------------
    //  Every frame
    // -----------------------------------------------------------------
    void Tick(bool inMatch)
    {
        Init();
        DWORD now = GetTickCount();

        if (g_cfg.enabled)
        {
            StartAudio();
            if (!g_ctrlLoaded) ReloadControls();
            if (g_in && (g_inDeviceSetting != g_cfg.device || midiInGetNumDevs() != g_inCount)) CloseInput();   // other device chosen / unplugged
            if (!g_in && now - g_lastTry > 2000) { g_lastTry = now; OpenInput(); }
        }
        else if (g_in) { CloseInput(); g_status = "off"; }

        OutOpen(g_cfg.engine == 3 && (g_cfg.enabled || g_songPlaying));
        SoundFontTick();
        SampleSetTick();
        {
            Guard g(g_synthLock);
            if (g_keySamples.enabled && !g_cfg.sampleKeys) g_keyPlayer.AllOff();
            if (!g_cfg.sampleKeys && g_sampleBinding)
            {
                g_sampleBinding = false;
                g_pendingSample = PianoKeySamples::Slot();
            }
            g_keySamples.enabled = g_cfg.sampleKeys;
            g_keySamples.pitched = g_cfg.samplePitched;
            g_keySamples.root = g_cfg.sampleRoot;
        }
        if (g_sampDone)
        {
            InterlockedExchange(&g_sampDone, 0);
            std::string name;
            { Guard g(g_sampLock); name = g_sampNewSet; }
            ReloadSampleSets();
            for (size_t i = 0; i < g_sets.size(); ++i) if (Narrow(g_sets[i]) == name) g_cfg.sampleSet = (int)i + 1;
            g_cfg.engine = 4;                                   // play it right away
        }

        if (g_testOffAt && (int)(now - g_testOffAt) >= 0)
        {
            g_testOffAt = 0;
            const uint8_t chord[4] = { 48, 60, 64, 67 };
            for (uint8_t k : chord) Input(0x80, 0, k, 0, true, false);
        }

        // turning the view with the LOOK keys
        if (!g_cfg.controls && (g_look[0] || g_look[1] || g_look[2] || g_look[3])) ReleaseAllActions();
        if (g_cfg.controls && GameInFront())
        {
            int sp = g_cfg.lookSpeed < 1 ? 1 : g_cfg.lookSpeed;
            int dx = (g_look[1] ? sp : 0) - (g_look[0] ? sp : 0);
            int dy = (g_look[3] ? sp : 0) - (g_look[2] ? sp : 0);
            if (dx || dy)
            {
                INPUT in{};
                in.type = INPUT_MOUSE;
                in.mi.dx = dx; in.mi.dy = dy;
                in.mi.dwFlags = MOUSEEVENTF_MOVE;
                SendInput(1, &in, sizeof(INPUT));
            }
        }

        if (g_cfg.enabled || g_songPlaying) Draw(inMatch);
        if (g_cfg.studio || g_cfg.seqPlay) { EnsurePatterns(); StartAudio(); }
        if (g_cfg.studio || (g_cfg.engine == 1 && g_cfg.voice == VOICE_KO) || (g_cfg.layerMode && g_cfg.layerVoice == VOICE_KO)) KoEnsureLoaded();
        Studio::Tick(inMatch);                                   // F9, the Studio window (pianostudio.cpp)
        LoopGui::Tick(inMatch);                                  // F10, in-game looper / sample editor
    }

    void Shutdown()
    {
        if (!g_init) return;
        LoopGui::Shutdown();
        Studio::SavePatterns();
        KoStop();
        InterlockedExchange(&g_sampCancel, 1);
        if (g_sampThread) { WaitForSingleObject(g_sampThread, 5000); CloseHandle(g_sampThread); g_sampThread = nullptr; }
        CloseInput();
        ReleaseAllActions();
        StopSong();
        InterlockedExchange(&g_quit, 1);
        if (g_wake) SetEvent(g_wake);
        if (g_audioThread)
        {
            WaitForSingleObject(g_audioThread, 3000);
            CloseHandle(g_audioThread);
            g_audioThread = nullptr;
        }
        OutOpen(false);
        for (int i = 0; i < 50 && (g_sfLoading || g_setLoading); ++i) Sleep(100);     // a SoundFont / sample set still loading
        Guard g(g_synthLock);
        for (LoopRig*& r : g_rigs)                                                      // the looper's tracks
        {
            if (!r) continue;
            if (r->sf) tsf_close(r->sf);
            delete r;
            r = nullptr;
        }
        for(auto& section:g_sections) for(auto*& r:section.rigs) { DeleteRig(r); r=nullptr; }
        if (g_tsf) { tsf_close(g_tsf); g_tsf = nullptr; }
    }
}
