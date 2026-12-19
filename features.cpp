// =====================================================================
//  features.cpp  -  ALL MENU OPTIONS LIVE HERE.
//
//  This is the only file you need to edit to add / remove options.
//  Options appear in the menu in the same order they are added below.
//
//  Option types (see menu.h for details):
//    Menu::AddSubmenu("Name", [] { ...options inside... })   submenu
//    Menu::AddSection("TITLE")                                coloured group title
//    Menu::AddInfo   ("Name", [] { return "text"; })          live read-only value
//    Menu::AddToggle ("Name", whileOn, onEnable, onDisable)   ON / OFF
//    Menu::AddList   ("Name", {"A","B"}, start, onChange)     pick, applies instantly
//    Menu::AddPicker ("Name", {"A","B"}, start, onApply)      pick, ENTER applies
//    Menu::AddNumber ("Name", start, min, max, step, onApply) any number
//    Menu::AddAction ("Name", onPress)                        a button
//
//  Helpers in this file:
//    AddStepPicker("Name", {-10, +10}, start, [](int delta) {...})
//    AddToInt(addr, delta, min, max)     add / take from a value, clamped
//    ShowInt(addr)                       text for AddInfo
//
//  Memory helpers (see memory.h):
//    Mem::Game(0xF82118)          -> address of iw5sp.exe+F82118
//    Mem::Read<int>(addr)         -> read a 4-byte value
//    Mem::Write<int>(addr, 100)   -> write a 4-byte value
//    Mem::NoDecrease<int>         -> keep a value from going down
// =====================================================================

#include "pch.h"
#include "features.h"
#include "menu.h"
#include "memory.h"
#include "log.h"
#include "offsets.h"
#include "esp.h"
#include "aimbot.h"
#include "scriptvars.h"
#include "trace.h"
#include "icons.h"
#include "botctl.h"
#include "chams.h"
#include "sounds.h"
#include "music.h"
#include "visualizer.h"
#include "piano.h"
#include "gamepad.h"
#include "mapeditor.h"
#include "dancebones.h"
#include "mustache.h"
#include "bighead.h"
#include "funfx.h"
#include "hits.h"

// Offsets (addresses) live in offsets.h

// ---------------------------------------------------------------------
//  Limits used when adding / taking. Change these if the game misbehaves.
// ---------------------------------------------------------------------
namespace Limits
{
    constexpr int HealthMax   = 100;         // above 100 crashes the game
    constexpr int GrenadesMax = 4;           // normal max
    constexpr int ShieldMax   = 10000;       // real max unknown - lower it if needed
    constexpr int MoneyMax    = 2147483647;  // whole 32-bit range
    constexpr int MoneyMin    = -2147483647 - 1;
}

namespace Features
{
    // One "never go down" tracker per value
    // =================================================================
    //  Ammo for EVERY weapon you carry
    //
    //  The game keeps two lists with 15 places each in the player data:
    //    reserve ammo : 8 bytes per place  = weapon number, ammo
    //    clip ammo    : 12 bytes per place = weapon number, clip, second clip (two guns at once)
    //  The old fixed addresses were simply places 0 and 3 of these lists:
    //    iw5sp.exe+F820A0 (primary reserve)   = reserve place 0      +F820B8 (secondary) = place 3
    //    iw5sp.exe+F82118 (primary clip)      = clip place 0         +F8213C (secondary) = place 3
    //    iw5sp.exe+F82124 (grenades)          = clip place 1
    //  Which place a weapon gets depends on the order you picked things up,
    //  so after getting a gadget your gun can sit in another place and the
    //  fixed address then pokes the wrong thing. Now all 15 places of both
    //  lists are watched, and each one starts over when its weapon changes.
    // =================================================================
    constexpr uintptr_t AMMO_RESERVE_LIST = 0xF8209C;      // iw5sp.exe + ...
    constexpr uintptr_t AMMO_CLIP_LIST    = 0xF82114;
    constexpr int       AMMO_PLACES       = 15;

    struct AmmoLock
    {
        Mem::NoDecrease<int> value[AMMO_PLACES], value2[AMMO_PLACES];
        int weapon[AMMO_PLACES] = {};

        void Reset() { for (int i = 0; i < AMMO_PLACES; ++i) { value[i].Reset(); value2[i].Reset(); weapon[i] = 0; } }

        // listAddr: start of the list, stride: bytes per place, two: also the second clip
        void Tick(uintptr_t listAddr, int stride, bool two)
        {
            for (int i = 0; i < AMMO_PLACES; ++i)
            {
                uintptr_t e = listAddr + (uintptr_t)i * stride;
                int w = Mem::Read<int>(e, 0);
                if (w != weapon[i]) { weapon[i] = w; value[i].Reset(); value2[i].Reset(); }   // another weapon moved in
                if (w == 0) continue;                                                         // empty place
                int cur = Mem::Read<int>(e + 4, 0);
                if (cur < 0 || cur > 100000) continue;                                        // not an ammo count
                value[i].Tick(e + 4);
                if (two) { int c2 = Mem::Read<int>(e + 8, 0); if (c2 >= 0 && c2 <= 100000) value2[i].Tick(e + 8); }
            }
        }
    };
    static AmmoLock g_clipLock, g_reserveLock;

    static void LogAmmoPlaces()
    {
        Log::Write("[AMMO] place: reserve (weapon, ammo) | clip (weapon, clip, clip 2)");
        for (int i = 0; i < AMMO_PLACES; ++i)
        {
            uintptr_t r = Mem::Game(AMMO_RESERVE_LIST) + (uintptr_t)i * 8, c = Mem::Game(AMMO_CLIP_LIST) + (uintptr_t)i * 12;
            Log::Write("[AMMO]   %2d: %6d %6d | %6d %6d %6d", i, Mem::Read<int>(r, 0), Mem::Read<int>(r + 4, 0),
                       Mem::Read<int>(c, 0), Mem::Read<int>(c + 4, 0), Mem::Read<int>(c + 8, 0));
        }
    }

    // "Never goes down" for a script variable (money / shield). Starts over
    // when the variable moves to a new slot (map restart).
    struct VarLock
    {
        Mem::NoDecrease<int> nd;
        uintptr_t last = 0;
        void Tick(ScriptVars::Var& v)
        {
            uintptr_t a = v.Address();
            if (!a) return;
            if (a != last) { nd.Reset(); last = a; }
            nd.Tick(a);
        }
        void Reset() { nd.Reset(); last = 0; }
    };
    static VarLock g_money;
    static Mem::NoDecrease<int> g_shield;      // shield is a fixed address
    static int g_moneyFinderValue = 0;
    static int g_shieldFinderValue = 250;
    // ---- profiles (Settings > Profiles) ----
    static int         g_profileNumber = 1;
    static std::string g_newProfileName;
    static DWORD       g_profileListTick = 0;

    // The profile files, looked up again at most once a second
    static const std::vector<std::string>& ProfileList()
    {
        static std::vector<std::string> list;
        DWORD now = GetTickCount();
        if (!g_profileListTick || now - g_profileListTick > 1000) { list = Menu::ProfileNames(); g_profileListTick = now ? now : 1; }
        return list;
    }
    // Name of the profile "Profile Number" points at. forAction: empty if there is none.
    static std::string SelectedProfile(bool forAction = false)
    {
        const std::vector<std::string>& all = ProfileList();
        if (g_profileNumber >= 1 && g_profileNumber <= (int)all.size()) return all[g_profileNumber - 1];
        if (forAction) { Log::Write("Profiles: there is no profile number %d", g_profileNumber); return std::string(); }
        return all.empty() ? "(no profiles yet)" : "(no such number)";
    }

    static int g_explDamagePct = 100, g_explRadiusPct = 100, g_explEffect = 2;
    static int g_waveFinderValue = 1, g_waveSet = 10;

    // =================================================================
    //  Helpers
    // =================================================================

    // Text for an AddInfo line: the current value at an address
    static std::string ShowInt(uintptr_t addr)
    {
        return std::to_string(Mem::Read<int>(addr, 0));
    }

    // Add `delta` (negative = take away) to an int, kept between min and max.
    static void AddToInt(const char* what, uintptr_t addr, int delta, int minV, int maxV)
    {
        long long before = Mem::Read<int>(addr, 0);
        long long after  = before + delta;
        if (after < minV) after = minV;
        if (after > maxV) after = maxV;
        Mem::Write<int>(addr, (int)after);
        Log::Write("%s: %lld -> %lld (%+d)", what, before, after, delta);
    }

    // A picker whose entries are step amounts like -1000 / +1000.
    // LEFT/RIGHT picks the amount, ENTER calls applyDelta(amount).
    // Every ENTER applies it again, so you can press it repeatedly.
    static void AddStepPicker(const char* label, std::vector<int> steps, int startIndex,
                              std::function<void(int delta)> applyDelta)
    {
        std::vector<std::string> names;
        for (int s : steps)
            names.push_back((s > 0 ? "+" : "") + std::to_string(s));

        Menu::AddPicker(label, names, startIndex,
            [steps, applyDelta](int index) { applyDelta(steps[index]); });
    }

    // Script variables (money, shield): the address is looked up every map
    // load, see scriptvars.h
    static std::string ShowVar(ScriptVars::Var& v)
    {
        uintptr_t a = v.Address();
        return a ? std::to_string(Mem::Read<int>(a, 0)) : std::string("not found");
    }

    static void AddToVar(const char* what, ScriptVars::Var& v, int delta, int minV, int maxV)
    {
        uintptr_t a = v.Address();
        if (!a) { Log::Write("%s: not found (%s)", what, v.Status().c_str()); return; }
        AddToInt(what, a, delta, minV, maxV);
    }

    // The "Finder" options for a script variable. Only needed once: type the
    // value you see in game, press Search, change it in game (buy / earn
    // something), type the new value, press Search again -> learned & saved.
    static void AddFinder(ScriptVars::Var& v, int* value, int maxV, int step = 100)
    {
        Menu::AddInfo("Lookup",       [&v] { return v.Status(); });
        Menu::AddInfo("Finder",       [&v] { return v.FinderStatus(); });
        Menu::AddNumber("Finder Value", value, 0, maxV, step);
        Menu::AddAction("Finder: Search",     [&v, value] { v.FinderEnter(*value); });
        Menu::AddAction("Finder: Start Over", [&v] { v.FinderReset(); });
        Menu::AddAction("Log Player Fields",  [&v] { v.LogObject(); });
    }

    static void GodModeTick()
    {
        uintptr_t addr = Mem::Game(Offsets::Health);
        int hp = Mem::Read<int>(addr, 0);
        // Only top up while alive (hp > 0), and never above 100 (crashes the game)
        if (hp > 0 && hp < Limits::HealthMax)
            Mem::Write<int>(addr, Limits::HealthMax);
    }

    static void GrenadesTick()
    {
        uintptr_t addr = Mem::Game(Offsets::Grenades);
        int n = Mem::Read<int>(addr, -1);
        if (n >= 0 && n < Limits::GrenadesMax)
            Mem::Write<int>(addr, Limits::GrenadesMax);
    }

    // =================================================================
    //  The menu
    // =================================================================
    // Shield is a script variable like money: it moves when a new match
    // starts, so it is looked up by its field id (#22560, read from the game).
    static uintptr_t ShieldAddr() { return ScriptVars::Shield().Address(); }

    // Everything that writes to the game or calls game functions is paused
    // unless we have been fully inside a match for a moment. Leaving a match
    // also forgets the "never goes down" values.
    // -----------------------------------------------------------------
    //  CUSTOM GAMERTAG
    //  The game asks Steam for your name once and keeps it in its own
    //  128-character buffer: [iw5sp.exe+1AFC584] + 0x11A. Everything that
    //  shows your name copies it from there (function 0x480320), so we
    //  only overwrite that buffer. Steam itself is not touched.
    //  The name is also kept in gamertag.txt next to the DLL; edit that
    //  file by hand for characters the menu cannot type (e.g. colour
    //  codes like ^1Red ^2Green).
    // -----------------------------------------------------------------
    static std::string g_tagName;
    static bool g_tagOn = false;
    static char g_tagOriginal[128] = "";
    static bool g_tagHaveOriginal = false;
    static std::string g_tagStatus = "off";

    static std::string TagFile()
    {
        char path[MAX_PATH] = "";
        HMODULE self = nullptr;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&TagFile, &self);
        GetModuleFileNameA(self, path, MAX_PATH);
        std::string s = path;
        size_t slash = s.find_last_of("\\/");
        if (slash != std::string::npos) s.resize(slash + 1);
        return s + "gamertag.txt";
    }

    static void TagLoad()
    {
        FILE* f = nullptr;
        if (fopen_s(&f, TagFile().c_str(), "rb") != 0 || !f) return;
        char line[128] = "";
        size_t n = fread(line, 1, sizeof(line) - 1, f);
        fclose(f);
        line[n] = 0;
        for (size_t i = 0; i < n; ++i) if (line[i] == '\r' || line[i] == '\n') { line[i] = 0; break; }
        g_tagName = line;
    }

    static void TagSave()
    {
        FILE* f = nullptr;
        if (fopen_s(&f, TagFile().c_str(), "wb") != 0 || !f) return;
        fwrite(g_tagName.data(), 1, g_tagName.size(), f);
        fclose(f);
    }

    // copy 128 bytes without letting a bad address crash the game
    static bool TagCopy(char* to, const char* from)
    {
        __try { memcpy(to, from, 128); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    static char* TagBuffer()
    {
        static int ok = -1;
        if (ok < 0)
        {
            static const uint8_t check[7] = { 0xA1, 0x84, 0xC5, 0xEF, 0x01, 0x85, 0xC0 };     // start of the game's "get my name"
            ok = 1;
            for (int i = 0; i < 7; ++i) if (Mem::Read<uint8_t>(Mem::Game(0x80320) + i, 0) != check[i]) ok = 0;
            if (!ok) Log::Write("Gamertag: this game version does not match - custom name is not available");
        }
        if (!ok) return nullptr;
        uintptr_t obj = Mem::Read<uint32_t>(Mem::Game(0x1AFC584), 0);
        return obj < 0x10000 ? nullptr : (char*)(obj + 0x11A);
    }

    static void TagTick()
    {
        bool want = g_tagOn && !g_tagName.empty();
        if (!want && !g_tagHaveOriginal) { g_tagStatus = g_tagOn ? "type a name first" : "off"; return; }
        char* buf = TagBuffer();
        char now[128];
        if (!buf || !TagCopy(now, buf)) { g_tagStatus = "not available (yet)"; return; }
        now[127] = 0;

        char mine[128] = "";
        strncpy_s(mine, sizeof(mine), g_tagName.c_str(), _TRUNCATE);
        if (want)
        {
            if (strcmp(now, mine) == 0) { g_tagStatus = "active"; return; }
            // whatever is there and is not ours is the real name (Steam may also have refreshed it)
            memcpy(g_tagOriginal, now, 128); g_tagHaveOriginal = true;
            if (TagCopy(buf, mine)) { g_tagStatus = "active"; Log::Write("Gamertag: \"%s\" -> \"%s\"", now, mine); }
        }
        else
        {
            if (TagCopy(buf, g_tagOriginal)) Log::Write("Gamertag: back to \"%s\"", g_tagOriginal);
            g_tagHaveOriginal = false;
            g_tagStatus = "off";
        }
    }

    static bool MatchGate()
    {
        static int stableFrames = 0;
        if (!Esp::InMatch())
        {
            if (stableFrames > 0)
            {
                Log::Write("Left the match - options paused");
                Aimbot::Stop();
                Icons::Reset();
                BotCtl::Stop();
                Chams::Reset();
                Hits::Stop();
                g_clipLock.Reset(); g_reserveLock.Reset();
                g_shield.Reset(); g_money.Reset();
            }
            stableFrames = 0;
            return false;
        }
        if (stableFrames < 120) { if (++stableFrames == 120) Log::Write("In a match - options active"); return false; }
        return true;
    }

    // =================================================================
    //  Game settings (dvars) - speed, jump height, timescale
    //
    //  The game keeps these as named settings. Where it stores the pointer
    //  to each one was read from the exe (the code that registers them):
    //    g_speed      0x5C2518 -> pointer at 0x1357A80   (whole number, normal 190)
    //    jump_height  0x5354A0 -> pointer at 0x1D35A90   (normal 39)
    //    timescale    0x607A05 -> pointer at 0x176B530   (normal 1.0)
    //  A setting starts with its name, its value sits at +0x0C. The name is
    //  checked before every write.
    // =================================================================
    static uintptr_t DvarValueAddr(uintptr_t pointerAddr, const char* name)
    {
        uintptr_t d = Mem::Read<uint32_t>(Mem::Game(pointerAddr - 0x400000), 0);
        if (d < 0x10000) return 0;
        uintptr_t n = Mem::Read<uint32_t>(d, 0);
        if (n < 0x10000) return 0;
        for (int i = 0; i < 32; ++i)
        {
            char c = Mem::Read<char>(n + i, 0);
            if (c != name[i]) return 0;
            if (!c) return d + 0x0C;
        }
        return 0;
    }

    static int g_moveSpeed = 190, g_jumpHeight = 39, g_timescalePct = 100;

    static void MovementTick()
    {
        if (uintptr_t a = DvarValueAddr(0x1357A80, "g_speed"))     Mem::Write<int>(a, g_moveSpeed);
        if (uintptr_t a = DvarValueAddr(0x1D35A90, "jump_height")) Mem::Write<float>(a, (float)g_jumpHeight);
        if (uintptr_t a = DvarValueAddr(0x176B530, "timescale"))   Mem::Write<float>(a, g_timescalePct / 100.f);
    }
    static void MovementReset()
    {
        if (uintptr_t a = DvarValueAddr(0x1357A80, "g_speed"))     Mem::Write<int>(a, 190);
        if (uintptr_t a = DvarValueAddr(0x1D35A90, "jump_height")) Mem::Write<float>(a, 39.f);
        if (uintptr_t a = DvarValueAddr(0x176B530, "timescale"))   Mem::Write<float>(a, 1.f);
    }
    static std::string MovementStatus()
    {
        std::string s;
        s += DvarValueAddr(0x1357A80, "g_speed")     ? "speed ok" : "speed ?";
        s += DvarValueAddr(0x1D35A90, "jump_height") ? ", jump ok" : ", jump ?";
        s += DvarValueAddr(0x176B530, "timescale")   ? ", time ok" : ", time ?";
        return s;
    }

    // =================================================================
    //  No recoil
    //
    //  When you fire, the game adds "kick" to your view: a kick speed and the
    //  kick angle built up from it. Both live in the client game data
    //  (0x96F098), found in the view code at 0x574738:
    //      kick speed  +0x25F80 (3 floats)     kick angles  +0x25F8C (3 floats)
    //  Zeroing both every frame keeps the view still.
    // =================================================================
    static bool NoRecoilReady()
    {
        static int state = -1;
        if (state >= 0) return state == 1;
        static const uint8_t a[6] = { 0x8D,0x97,0x8C,0x5F,0x02,0x00 };       // lea edx,[edi+0x25F8C]
        static const uint8_t b[5] = { 0xBF,0x98,0xF0,0x96,0x00 };            // mov edi,0x96F098
        state = 1;
        for (int i = 0; i < 6; ++i) if (Mem::Read<uint8_t>(Mem::Game(0x574738 - 0x400000) + i, 0) != a[i]) state = 0;
        for (int i = 0; i < 5; ++i) if (Mem::Read<uint8_t>(Mem::Game(0x575B3F - 0x400000) + i, 0) != b[i]) state = 0;
        Log::Write(state ? "[RECOIL] view kick location verified" : "[RECOIL] code does not match - No Recoil OFF");
        return state == 1;
    }
    static void NoRecoilTick()
    {
        if (!NoRecoilReady()) return;
        uintptr_t kick = Mem::Game(0x96F098 + 0x25F80 - 0x400000);
        for (int i = 0; i < 6; ++i) Mem::Write<float>(kick + i * 4, 0.f);
    }

    // =================================================================
    //  Noclip / UFO
    //
    //  Same idea as on Xbox: the movement type is the second value of the
    //  player state (+0x4: 0 normal, 2 noclip, 3 ufo). Writing it directly
    //  does not hold - the game sets it again on every player update, in
    //  the function at 0x535CC0, from a flags value in the player data:
    //      player data = [player entity + 0x10C]
    //      flags       = player data + 0xAE04     bit 1 = noclip, bit 2 = ufo
    //  The console commands that set those flags were removed from this
    //  game, the code that reads them is still there - so we set the flag.
    // =================================================================
    static int  g_flyMode = 0;                   // 0 noclip, 1 ufo
    static bool g_flyBind = false;               // the key below switches flying on / off
    static int  g_flyKey = 5;                    // index into BotCtl::KEY_NAMES (F5)
    static bool g_flyOn = true;                  // current state when the key is used
    static bool g_flyKeyWasDown = false;
    static const int FLY_KEY_CODES[] = { 0x05, 0x06, 0x04, 0xA4, 0x14, 0x74, 0x75, 0x76 };   // same order as BotCtl::KEY_NAMES

    static bool NoclipReady()
    {
        static int state = -1;
        if (state >= 0) return state == 1;
        static const uint8_t a[6] = { 0x8B,0x83,0x04,0xAE,0x00,0x00 };            // mov eax,[ebx+0xAE04]
        static const uint8_t b[7] = { 0xA8,0x01,0x74,0x05,0x89,0x4B,0x04 };       // test al,1 / je / mov [ebx+4],ecx
        state = 1;
        for (int i = 0; i < 6; ++i) if (Mem::Read<uint8_t>(Mem::Game(0x535CF9 - 0x400000) + i, 0) != a[i]) state = 0;
        for (int i = 0; i < 7; ++i) if (Mem::Read<uint8_t>(Mem::Game(0x535D18 - 0x400000) + i, 0) != b[i]) state = 0;
        Log::Write(state ? "[NOCLIP] movement flag location verified" : "[NOCLIP] code does not match - Noclip OFF");
        return state == 1;
    }
    // address of the flags, 0 if the player is not there
    static uintptr_t NoclipFlags()
    {
        if (!NoclipReady()) return 0;
        uintptr_t ent = Esp::EntityAddress(0);
        if (!ent) return 0;
        uintptr_t client = Mem::Read<uint32_t>(ent + 0x10C, 0);
        if (client < 0x10000) return 0;
        return client + 0xAE04;
    }
    static void NoclipTick()
    {
        uintptr_t f = NoclipFlags();
        if (!f) return;
        // With "Use Key" ON the key switches flying on / off (one switch per
        // press); the menu option then only arms the key.
        if (g_flyBind)
        {
            bool down = g_flyKey >= 0 && g_flyKey < 8 && (GetAsyncKeyState(FLY_KEY_CODES[g_flyKey]) & 0x8000) != 0;
            if (down && !g_flyKeyWasDown) g_flyOn = !g_flyOn;
            g_flyKeyWasDown = down;
        }
        else g_flyOn = true;
        uint32_t now = Mem::Read<uint32_t>(f, 0);
        uint32_t want = (now & ~3u) | (!g_flyOn ? 0u : g_flyMode == 1 ? 2u : 1u);
        if (want != now) Mem::Write<uint32_t>(f, want);
    }
    static void NoclipOff()
    {
        uintptr_t f = NoclipFlags();
        if (!f) return;
        uint32_t now = Mem::Read<uint32_t>(f, 0);
        if (now & 3u) Mem::Write<uint32_t>(f, now & ~3u);
    }

    // =================================================================
    //  God mode (game flag)
    //
    //  The game's own god mode: every entity has a flags value at +0x13C.
    //  The damage code (0x45FA6E / 0x45FB61) reads it:
    //      bit 1 = god mode  (damage is ignored completely)
    //      bit 2 = demigod   (you get hurt but health never goes below 1)
    //  The player is entity 0.
    // =================================================================
    static int g_godType = 0;                    // 0 god, 1 demigod

    static uintptr_t GodFlags()
    {
        static int state = -1;
        if (state < 0)
        {
            static const uint8_t a[7] = { 0xF6,0x86,0x3C,0x01,0x00,0x00,0x01 };   // test byte [esi+0x13C],1
            static const uint8_t b[7] = { 0xF6,0x86,0x3C,0x01,0x00,0x00,0x02 };   // test byte [esi+0x13C],2
            state = 1;
            for (int i = 0; i < 7; ++i) if (Mem::Read<uint8_t>(Mem::Game(0x45FA6E - 0x400000) + i, 0) != a[i]) state = 0;
            for (int i = 0; i < 7; ++i) if (Mem::Read<uint8_t>(Mem::Game(0x45FB61 - 0x400000) + i, 0) != b[i]) state = 0;
            Log::Write(state ? "[GOD] damage flag location verified" : "[GOD] code does not match - God Mode (game flag) OFF");
        }
        if (state != 1) return 0;
        uintptr_t ent = Esp::EntityAddress(0);
        return ent ? ent + 0x13C : 0;
    }
    static void GodFlagTick()
    {
        uintptr_t f = GodFlags();
        if (!f) return;
        uint32_t now = Mem::Read<uint32_t>(f, 0);
        uint32_t want = (now & ~3u) | (g_godType == 1 ? 2u : 1u);
        if (want != now) Mem::Write<uint32_t>(f, want);
    }
    static void GodFlagOff()
    {
        uintptr_t f = GodFlags();
        if (!f) return;
        uint32_t now = Mem::Read<uint32_t>(f, 0);
        if (now & 3u) Mem::Write<uint32_t>(f, now & ~3u);
    }

    void Register()
    {
        Menu::SetToggleGate(MatchGate);
        Menu::SetInMatchCheck([] { return Esp::InMatch(); });   // the game's main menu effects: only outside a match

        // -------------------------------------------------------------
        //  WEAPONS
        // -------------------------------------------------------------
        Menu::AddSubmenu("Weapons", []
        {
            Menu::AddToggle("No Recoil", [] { NoRecoilTick(); });           // the view no longer kicks when you fire

            // Bullets go exactly where the crosshair points (hip fire too)
            Menu::AddToggle("No Spread",
                []
                {
                    if (!Esp::Update() || !Trace::InstallBulletHook()) return;
                    Esp::Vec3 e = Esp::CameraPos();
                    float eye[3] = { e.x, e.y, e.z };
                    Trace::SetNoSpread(true, eye, Esp::LiveForward());
                },
                [] {},
                [] { Trace::SetNoSpread(false); });

            // Your bullets explode where they hit (the game's own explosive bullets, trace.cpp).
            // Careful up close without God Mode: the explosion hurts you too.
            Menu::AddToggle("Explosive Bullets",
                [] { Trace::SetExplosiveBullets(true, g_explDamagePct / 100.f, g_explRadiusPct / 100.f, g_explEffect); },
                [] {},
                [] { Trace::SetExplosiveBullets(false); });
            Menu::AddNumber("Explosion Damage %", &g_explDamagePct, 10, 2000, 10);     // 100 = same as the bullet's damage
            Menu::AddNumber("Explosion Radius %", &g_explRadiusPct, 10, 2000, 10);     // 100 = the game's normal radius
            // what you see and hear where the bullet hits
            Menu::AddList("Explosion Effect", { "None (bullet hit)", "Small", "Grenade", "Rocket" }, &g_explEffect);

            // Every weapon you carry, wherever the game keeps it (see AmmoLock above).
            // The clip option also covers grenades and equipment.
            Menu::AddSection("AMMO (ALL WEAPONS)");
            Menu::AddToggle("Unlimited Clip",
                [] { g_clipLock.Tick(Mem::Game(AMMO_CLIP_LIST), 12, true); },       // every frame while ON
                [] { g_clipLock.Reset(); });                                         // once when switched ON
            Menu::AddToggle("Unlimited Ammo",
                [] { g_reserveLock.Tick(Mem::Game(AMMO_RESERVE_LIST), 8, false); },
                [] { g_reserveLock.Reset(); });

            Menu::AddSection("EQUIPMENT");
            Menu::AddInfo("Grenades", [] { return ShowInt(Mem::Game(Offsets::Grenades)); });
            Menu::AddToggle("Unlimited Grenades", [] { GrenadesTick(); });
        });

        // -------------------------------------------------------------
        //  PLAYER
        // -------------------------------------------------------------
        TagLoad();
        Menu::AddAlwaysTick([] { TagTick(); });          // works in the main menu, so not match-gated
        Menu::AddSubmenu("Player", []
        {
            // Your name as the game shows it (see CUSTOM GAMERTAG above). Set it in the main menu,
            // before starting a match. ENTER on the name, type, ENTER.
            Menu::AddSection("GAMERTAG");
            Menu::AddToggle("Custom Gamertag", &g_tagOn);
            Menu::AddText("Gamertag", &g_tagName, 31);
            Menu::AddAction("Save Gamertag", [] { TagSave(); Log::Write("Gamertag: saved \"%s\"", g_tagName.c_str()); });
            Menu::AddAction("Reload gamertag.txt", [] { TagLoad(); });
            Menu::AddInfo("Gamertag Status", [] { return g_tagStatus; });

            Menu::AddSection("HEALTH");
            Menu::AddInfo("Health", [] { return ShowInt(Mem::Game(Offsets::Health)); });
            Menu::AddToggle("God Mode", [] { GodModeTick(); });                 // keeps refilling your health
            // the game's own god mode flag: damage is ignored (God) or never kills (Demigod)
            Menu::AddToggle("God Mode (game flag)", [] { GodFlagTick(); }, [] {}, [] { GodFlagOff(); });
            Menu::AddList("Flag Type", { "God", "Demigod" }, &g_godType);

            Menu::AddSection("MOVEMENT");
            // fly through walls. Noclip: fly where you look. UFO: stay level.
            Menu::AddToggle("Noclip", [] { NoclipTick(); }, [] {}, [] { NoclipOff(); });
            Menu::AddList("Noclip Type", { "Noclip", "UFO" }, &g_flyMode);
            // Use Key ON: keep Noclip ON in the menu, the key then switches flying on / off
            Menu::AddToggle("Noclip Use Key", &g_flyBind);
            Menu::AddList("Noclip Key", BotCtl::KEY_NAMES, &g_flyKey);
            // ON: the three values below are applied every frame. OFF: back to normal.
            Menu::AddToggle("Apply Movement Settings", [] { MovementTick(); }, [] {}, [] { MovementReset(); });
            Menu::AddNumber("Move Speed (normal 190)", &g_moveSpeed, 50, 1000, 10);
            Menu::AddNumber("Jump Height (normal 39)", &g_jumpHeight, 10, 1000, 10);
            Menu::AddNumber("Timescale % (normal 100)", &g_timescalePct, 10, 500, 10);

            Menu::AddSection("SHIELD");
            Menu::AddInfo("Shield", [] { return ShieldAddr() ? ShowInt(ShieldAddr()) : std::string("not found (no armor yet?)"); });
            AddStepPicker("Add / Take Shield",
                { -100, -50, -25, -10, +10, +25, +50, +100 }, 6,        // starts at +50
                [](int delta)
                {
                    if (!Esp::InMatch()) { Log::Write("Shield: not in a match"); return; }
                    if (!ShieldAddr())
                    {
                        Log::Write("Shield: %s", ScriptVars::Shield().Status().c_str());
                        ScriptVars::Shield().LogDebug();
                        return;
                    }
                    AddToInt("Shield", ShieldAddr(), delta, 0, Limits::ShieldMax);
                    g_shield.Reset();   // so "Unlimited Shield" accepts the new value
                });
            Menu::AddToggle("Unlimited Shield",
                [] { if (ShieldAddr()) g_shield.Tick(ShieldAddr()); },
                [] { g_shield.Reset(); });
        });

        // -------------------------------------------------------------
        //  MONEY
        // -------------------------------------------------------------
        Menu::AddSubmenu("Money", []
        {
            Menu::AddInfo("Money", [] { return ShowVar(ScriptVars::Money()); });
            AddStepPicker("Add / Take Money",
                { -1000000, -100000, -10000, -5000, -1000, -500, -100,
                  +100, +500, +1000, +5000, +10000, +100000, +1000000 }, 9,                  // starts at +1000
                [](int delta)
                {
                    if (!Esp::InMatch()) { Log::Write("Money: not in a match"); return; }
                    AddToVar("Money", ScriptVars::Money(), delta, Limits::MoneyMin, Limits::MoneyMax);
                    g_money.Reset();    // so "Money Never Drops" accepts the new value
                });
            // Shows your money. LEFT / RIGHT change it by 1000, ENTER lets you type any
            // amount (- for negative) - every change is written to the game at once.
            Menu::AddLiveNumber("Edit Money",
                []
                {
                    uintptr_t a = ScriptVars::Money().Address();
                    return a ? Mem::Read<int>(a, 0) : 0;
                },
                Limits::MoneyMin, Limits::MoneyMax, 1000,
                [](int value)
                {
                    if (!Esp::InMatch()) { Log::Write("Money: not in a match"); return; }
                    uintptr_t a = ScriptVars::Money().Address();
                    if (!a) { Log::Write("Money: %s", ScriptVars::Money().Status().c_str()); return; }
                    int before = Mem::Read<int>(a, 0);
                    Mem::Write<int>(a, value);
                    g_money.Reset();    // so "Money Never Drops" accepts the new value
                    Log::Write("Money: %d -> %d (set)", before, value);
                });
            Menu::AddToggle("Money Never Drops",
                [] { g_money.Tick(ScriptVars::Money()); },
                [] { g_money.Reset(); });
        });

        // -------------------------------------------------------------
        //  WAVE
        //  The wave number is a script variable like money (scriptvars.h),
        //  but its id is not known yet - it is learned once with the Finder
        //  below and saved. The game adds 1 when the next wave starts, so
        //  writing 19 here makes the next wave number 20.
        // -------------------------------------------------------------
        Menu::AddSubmenu("Wave", []
        {
            Menu::AddInfo("Wave Counter", [] { return ShowVar(ScriptVars::Wave()); });
            Menu::AddNumber("Next Wave", &g_waveSet, -2147483647, 2147483647, 1);      // ENTER = type any number
            Menu::AddAction("Set Next Wave", []
            {
                if (!Esp::InMatch()) { Log::Write("Wave: not in a match"); return; }
                uintptr_t a = ScriptVars::Wave().Address();
                if (!a) { Log::Write("Wave: %s", ScriptVars::Wave().Status().c_str()); return; }
                int before = Mem::Read<int>(a, 0);
                Mem::Write<int>(a, g_waveSet - 1);          // range starts at -2147483647, so -1 cannot overflow
                Log::Write("Wave: counter %d -> %d (next wave should be %d)", before, g_waveSet - 1, g_waveSet);
            });
        });

        // -------------------------------------------------------------
        //  SOUNDS  (sounds.h)
        // -------------------------------------------------------------
        // -------------------------------------------------------------
        //  MAP EDITOR  (mapeditor.h) - build your own things into the map
        // -------------------------------------------------------------
        Menu::AddAlwaysTick([] { MapEditor::Tick(Esp::InMatch()); });
        Menu::AddSubmenu("Map Editor", []
        {
            MapEditor::Settings& m = MapEditor::Config();
            // Turn it on, close the menu, fly with noclip / UFO and use the number pad
            // (NUM0 place, NUM5 pick up / put down ...). Help text shows at the bottom.
            Menu::AddToggle("Map Editor", &m.enabled);
            Menu::AddInfo("Status", [] { return MapEditor::Status(); });
            Menu::AddInfo("Map", [] { return MapEditor::MapName(); });

            Menu::AddSection("MODEL");
            Menu::AddText("Filter (e.g. crate)", MapEditor::Filter(), 24);
            Menu::AddNumber("Model Number", &m.model, 1, 1024, 1);
            Menu::AddInfo("Model", [] { return MapEditor::ModelName(); });
            Menu::AddInfo("Models", [] { return MapEditor::ModelCount(); });

            Menu::AddSection("COLLISION");
            Menu::AddList("Collision", { "None (walk through)", "Box (any size)", "Model's Own", "Copy Map Piece" }, &m.collision);
            Menu::AddSlider("Box Width", &m.sizeX, 4, 1024, 4);
            Menu::AddSlider("Box Depth", &m.sizeY, 4, 1024, 4);
            Menu::AddSlider("Box Height", &m.sizeZ, 4, 1024, 4);
            Menu::AddAction("Box Size From Model", [] { MapEditor::CopySizeFromModel(); });
            Menu::AddNumber("Map Piece", &m.piece, 1, 512, 1);
            Menu::AddInfo("Piece", [] { return MapEditor::PieceText(); });

            Menu::AddSection("PLACING");
            Menu::AddList("Place At", { "Surface You Look At", "Fixed Distance" }, &m.placeMode);
            Menu::AddSlider("Distance", &m.distance, 50, 2000, 25);
            Menu::AddList("Grid", { "Off", "4", "8", "16", "32", "64" }, &m.grid);   // index, see Tick
            Menu::AddSlider("Rotate Step", &m.rotateStep, 1, 90, 1);
            Menu::AddToggle("Show Boxes", &m.showBoxes);

            Menu::AddSection("OBJECTS");
            Menu::AddAction("Place (NUM0)", [] { MapEditor::Place(); });
            Menu::AddAction("Pick Up / Put Down (NUM5)", [] { MapEditor::GrabOrRelease(); });
            Menu::AddInfo("Selected", [] { return MapEditor::SelectedText(); });
            Menu::AddAction("Rotate Yaw +", [] { MapEditor::Rotate(0, +1); });
            Menu::AddAction("Rotate Pitch +", [] { MapEditor::Rotate(1, +1); });
            Menu::AddAction("Rotate Roll +", [] { MapEditor::Rotate(2, +1); });
            Menu::AddAction("Raise", [] { MapEditor::Raise(+1); });
            Menu::AddAction("Lower", [] { MapEditor::Raise(-1); });
            Menu::AddAction("Delete Selected (NUM3)", [] { MapEditor::DeleteSelected(); });
            Menu::AddAction("Undo Last (NUM1)", [] { MapEditor::Undo(); });
            Menu::AddAction("Delete All", [] { MapEditor::DeleteAll(); });

            Menu::AddSection("SAVE");
            Menu::AddAction("Save Layout", [] { MapEditor::Save(); });
            Menu::AddAction("Load Layout", [] { MapEditor::Load(); });
            Menu::AddToggle("Load On Map Start", &m.autoLoad);
        });

        // Dance Party (mapeditor.h + dancebones.h): models - and real enemies - that dance instead of fighting
        Menu::AddAlwaysTick([] { DanceBones::Tick(Esp::InMatch()); });
        // -------------------------------------------------------------
        //  EVIL MUSTACHE (mustache.h) - on every NPC's real head bone
        // -------------------------------------------------------------
        // -------------------------------------------------------------
        //  BODY EDITOR (bighead.h) - heads, necks, arms ... really change size on the models
        // -------------------------------------------------------------
        Menu::AddSubmenu("Body Editor", []
        {
            BigHead::Settings& b = BigHead::Config();
            Menu::AddToggle("Body Editor", [] { BigHead::Tick(true); }, nullptr, [] { BigHead::Tick(false); });
            Menu::AddInfo("Status", [] { return BigHead::Status(); });
            Menu::AddPicker("Preset (ENTER)", BigHead::PRESET_NAMES, 0, [](int i) { BigHead::ApplyPreset(i); });
            Menu::AddSection("SIZES (100 = normal)");
            Menu::AddSlider("Head %", &b.head, 10, 600, 10);
            Menu::AddSlider("Neck Length %", &b.neck, 10, 600, 10);           // the head stays its size, it just sits higher
            Menu::AddSlider("Whole Body %", &b.body, 10, 400, 5);             // giants and minis (feet stay on the ground)
            Menu::AddSlider("Arms %", &b.arms, 10, 400, 5);
            Menu::AddSlider("Hands %", &b.hands, 10, 600, 10);
            Menu::AddSlider("Legs %", &b.legs, 10, 400, 5);
            Menu::AddToggle("Head Wobble", &b.wobble);
            Menu::AddSection("SQUASH & STRETCH (hit enemies)");
            Menu::AddToggle("Squash & Stretch", [] { FunFx::SquashTick(); }, nullptr, [] { FunFx::SquashStop(); });
            Menu::AddSlider("Squash Strength %", &b.squash, 10, 200, 10);
            Menu::AddSlider("Wobble Time %", &b.bounce, 20, 300, 10);
            Menu::AddToggle("Only My Hits", &FunFx::Config().squashOnlyMine);
        });

        // shots on the beat do real double damage; enemies pulse with the beat
        Menu::AddSubmenu("Rhythm Combat", []
        {
            FunFx::Settings& f = FunFx::Config();
            Menu::AddToggle("Rhythm Combat", [] { FunFx::RhythmTick(); }, nullptr, [] { FunFx::RhythmStop(); });
            Menu::AddInfo("Status", [] { return FunFx::RhythmStatus(); });
            Menu::AddSlider("BPM", &Piano::Config().bpm, 50, 200, 1);
            Menu::AddList("Beat", { "Drums (piano drum machine)", "Metronome", "Whatever is playing" }, &f.backing);
            Menu::AddList("Drum Pattern", Piano::DrumPatternNames(), &Piano::Config().drumPattern);
            Menu::AddSlider("Beat Window % (each side)", &f.window, 3, 45, 1);
            Menu::AddSlider("On-Beat Damage %", &f.multiplier, 100, 1000, 25);
            Menu::AddToggle("Combo (on-beat streak = more)", &f.combo);
            Menu::AddToggle("Off-Beat Shots Half Damage", &f.offPenalty);
            Menu::AddSlider("Enemies Pulse %", &f.pulse, 0, 60, 5);
            Menu::AddToggle("Beat Ring At Crosshair", &f.ring);
        });

        // every enemy you kill sings one note and keeps singing - the last kill completes the chord
        Menu::AddSubmenu("Choir Of The Fallen", []
        {
            FunFx::Settings& f = FunFx::Config();
            Menu::AddToggle("Choir Of The Fallen", [] { FunFx::ChoirTick(); }, nullptr, [] { FunFx::ChoirStop(); });
            Menu::AddInfo("Status", [] { return FunFx::ChoirStatus(); });
            Menu::AddNumber("Voices Per Chord", &f.choirSize, 3, 8, 1);
            Menu::AddList("Key", { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }, &f.choirKey);
            Menu::AddSlider("Choir Volume", &f.choirVolume, 10, 127, 5);
            Menu::AddToggle("Only My Kills", &f.choirOnlyMine);
            Menu::AddSlider("Reverb (piano effects)", &Piano::Config().fx.reverbMix, 0, 100, 5);
        });

        Menu::AddSubmenu("Evil Mustache", []
        {
            Mustache::Settings& m = Mustache::Config();
            Menu::AddToggle("Evil Mustaches", [] { Mustache::Draw(); });
            Menu::AddInfo("Status", [] { return Mustache::Status(); });
            Menu::AddList("Style", Mustache::STYLE_NAMES, &m.style);
            Menu::AddList("Color", Mustache::COLOR_NAMES, &m.color);
            Menu::AddSlider("Size %", &m.size, 30, 400, 10);
            Menu::AddToggle("Evil Twitch", &m.twirl);
            Menu::AddToggle("Allies Too", &m.allies);
            Menu::AddToggle("Dogs Too", &m.dogs);
            Menu::AddSection("FIT TO THE FACE");
            Menu::AddNumber("Forward", &m.forward, -40, 120, 2);
            Menu::AddNumber("Height", &m.height, -60, 80, 2);
            Menu::AddNumber("Left / Right", &m.side, -40, 40, 2);
        });

        Menu::AddSubmenu("Dance Party", []
        {
            MapEditor::DanceSettings& d = MapEditor::Dance();
            Menu::AddInfo("Dancers", [] { return MapEditor::DancerCount(); });
            Menu::AddList("Body Move", MapEditor::DANCE_NAMES, &d.move);
            {
                std::vector<std::string> limbs = { "Random" };
                limbs.insert(limbs.end(), DanceBones::MOVE_NAMES.begin(), DanceBones::MOVE_NAMES.end());
                Menu::AddList("Arms & Legs", limbs, &d.limbMove);
            }
            Menu::AddSlider("Dance Speed %", &d.speed, 25, 300, 25);
            Menu::AddToggle("Dance To My Music", &d.musicSync);
            Menu::AddAction("Spawn Dancer", [] { MapEditor::SpawnDancer(); });
            Menu::AddAction("Spawn Dance Crew", [] { MapEditor::SpawnCrew(); });
            Menu::AddSlider("Crew Size", &d.crew, 1, 40, 1);
            Menu::AddList("Formation", { "Circle", "Line", "Grid" }, &d.formation);
            Menu::AddAction("Everyone: This Dance", [] { MapEditor::SetAllDances(MapEditor::Dance().move); });
            Menu::AddAction("Everyone: Random Dances", [] { MapEditor::SetAllDances(0); });
            Menu::AddAction("Remove All Dancers", [] { MapEditor::RemoveDancers(); });
            Menu::AddToggle("Disco Floor", &d.floor);

            Menu::AddSection("ARMS & LEGS");
            DanceBones::Settings& b = DanceBones::Config();
            Menu::AddSlider("Tempo (BPM)", &b.bpm, 40, 220, 5);
            Menu::AddSlider("Move Size %", &b.intensity, 10, 200, 10);
            Menu::AddToggle("Everyone In Step", &b.sync);
            Menu::AddToggle("Some Mirrored", &b.mirror);

            // The real enemies of the match dance too (their own animation keeps playing underneath).
            // Turn on God Mode as well - they can still use grenades and knives.
            Menu::AddSection("REAL ENEMIES");
            Menu::AddToggle("Enemies Dance", &b.enemies);
            {
                std::vector<std::string> moves = { "Random" };
                moves.insert(moves.end(), DanceBones::MOVE_NAMES.begin() + 1, DanceBones::MOVE_NAMES.end());
                Menu::AddList("Enemy Dance", moves, &b.enemyMove);
            }
            Menu::AddToggle("Keep Them In Place", &b.enemyHold);
            Menu::AddToggle("They Can't Shoot", &b.noShooting);
            Menu::AddInfo("Enemies", [] { return DanceBones::EnemyStatus(); });

            Menu::AddSection("WHO DANCES");
            Menu::AddText("Body Filter", MapEditor::BodyFilter(), 24);
            Menu::AddNumber("Body (0 = random)", &d.body, 0, 512, 1);
            Menu::AddInfo("Body", [] { return MapEditor::BodyName(); });
            Menu::AddToggle("Attach Head", &d.attachHead);
            Menu::AddText("Head Filter", MapEditor::HeadFilter(), 24);
            Menu::AddNumber("Head (0 = random)", &d.head, 0, 512, 1);
            Menu::AddInfo("Head", [] { return MapEditor::HeadName(); });
            Menu::AddInfo("Bone Hook", [] { return DanceBones::Status(); });
            Menu::AddAction("Log Dancer Bones", [] { DanceBones::LogFirstDancer(); });
        });

        Menu::AddAlwaysTick([] { bool m = Esp::InMatch(); Music::Tick(m); Visualizer::Draw(m); });      // music also plays in the main menu, so not match-gated
        Menu::AddSubmenu("Music", []
        {
            // Your own songs: <folder of the DLL>\\music\\*.mp3 / .wav   (music.h)
            Menu::AddList("Music Mode", { "Off", "Music Player", "Replace Game Music" }, &Music::Config().mode);
            Menu::AddInfo("Now Playing", [] { return Music::NowPlaying(); });
            Menu::AddInfo("Music Files", [] { return Music::Files(); });
            Menu::AddNumber("Music Volume", &Music::Config().volume, 0, 100, 5);

            Menu::AddSection("WHICH SONG");
            Menu::AddList("Song Order", { "Random", "In Order", "One Song (repeat)" }, &Music::Config().order);
            Menu::AddNumber("Song Number", &Music::Config().track, 1, 999, 1);
            Menu::AddInfo("Song Chosen", [] { return Music::TrackName(); });
            Menu::AddAction("Next Song", [] { Music::Next(); });
            Menu::AddAction("Previous Song", [] { Music::Previous(); });
            Menu::AddAction("Pause / Resume", [] { Music::TogglePause(); });
            Menu::AddAction("Reload Music Files", [] { Music::Reload(); });

            // Shapes that move with your song (visualizer.h). Only while one of your songs plays.
            Menu::AddSection("VISUALIZER");
            Menu::AddList("Visualizer", Visualizer::STYLE_NAMES, &Visualizer::Config().style);
            Menu::AddList("Visualizer Color", Visualizer::COLOR_NAMES, &Visualizer::Config().color);
            Menu::AddNumber("Visualizer Opacity", &Visualizer::Config().opacity, 10, 100, 10);
            Menu::AddNumber("Visualizer Size %", &Visualizer::Config().size, 25, 300, 25);
            Menu::AddList("Visualizer Shown", { "Always", "Only In Menus", "Only In A Match" }, &Visualizer::Config().show);
            Menu::AddToggle("Beat Flash (screen edge)", &Visualizer::Config().beatFlash);

            Menu::AddSection("GAME MUSIC");
            Menu::AddToggle("Mute Game Music (Music Player)", &Music::Config().muteGame);
            Menu::AddToggle("Mute Main Menu Music", &Music::Config().muteMenu);
            Menu::AddToggle("Mute In-Match Music", &Music::Config().muteMatch);
            Menu::AddToggle("New Song When Game Changes Track", &Music::Config().newSongOnChange);
        });

        // -------------------------------------------------------------
        //  PIANO  (piano.h) - play a real piano / MIDI keyboard in the game
        // -------------------------------------------------------------
        // -------------------------------------------------------------
        //  CONTROLLER  (gamepad.h) - Xbox controller for this menu and for playing the game
        // -------------------------------------------------------------
        Menu::SetInputHook([] { Gamepad::Tick(Esp::InMatch()); });     // every frame, before the menu reads its keys
        Menu::AddSubmenu("Controller", []
        {
            Gamepad::Settings& g = Gamepad::Config();
            Menu::AddToggle("Controller", &g.enabled);
            Menu::AddInfo("Status", [] { return Gamepad::Status(); });
            Menu::AddInfo("Buttons", [] { return Gamepad::LiveInput(); });
            // menu: D-pad / left stick = move, A = select, B = back, LB / RB = change a value
            Menu::AddList("Open / Close Menu", Gamepad::COMBO_NAMES, &g.menuCombo);
            Menu::AddToggle("Play The Game With It", &g.playGame);
            Menu::AddSection("LOOKING AROUND");
            Menu::AddSlider("Look Speed %", &g.lookSpeed, 10, 400, 5);
            Menu::AddSlider("Up / Down Speed %", &g.lookSpeedY, 20, 200, 5);
            Menu::AddSlider("Speed While Aiming %", &g.aimSpeed, 10, 100, 5);
            Menu::AddList("Response Curve", { "Linear", "Slight", "Normal", "Strong (fine aiming)" }, &g.curve);
            Menu::AddSlider("Stick Dead Zone %", &g.deadzone, 0, 50, 1);
            Menu::AddToggle("Invert Look", &g.invertY);
            Menu::AddSlider("Menu Cursor Speed %", &g.cursorSpeed, 20, 300, 10);
            Menu::AddSection("MORE");
            Menu::AddToggle("Auto Sprint (stick all the way)", &g.autoSprint);
            Menu::AddToggle("Rumble When Firing", &g.rumble);
            Menu::AddSlider("Rumble Strength %", &g.rumbleStrength, 0, 100, 5);
            Menu::AddInfo("Key Binds", [] { return Gamepad::BindStatus(); });
            Menu::AddAction("Reload gamepad_binds.txt", [] { Gamepad::ReloadBinds(); });
        });

        Menu::AddAlwaysTick([] { Piano::Tick(Esp::InMatch()); });     // works in the main menu too
        Menu::AddSubmenu("Piano", []
        {
            Piano::Settings& p = Piano::Config();
            // USB cable from the piano's COMPUTER port to the PC. Close the Roland app first.
            Menu::AddToggle("Piano", &p.enabled);
            Menu::AddAction("Open In-Game Looper (F10)", [] { Piano::LoopGui::Open(); });
            Menu::AddInfo("Piano Status", [] { return Piano::Status(); });
            Menu::AddList("Sound", { "Off (piano speakers)", "Built-in Synth", "SoundFont (.sf2)", "Windows Synth",
                                     "Sampled Piano (yours)", "Real Piano Sound (cable)", "Modeled Grand Piano" }, &p.engine);
            Menu::AddInfo("Sound Status", [] { return Piano::EngineStatus(); });
            Menu::AddSlider("Piano Volume", &p.volume, 0, 200, 5);      // over 100 = louder than before (the limiter keeps it clean)
            Menu::AddAction("Play Test Chord", [] { Piano::TestChord(); });
            Menu::AddAction("All Notes Off", [] { Piano::AllNotesOff(); });
            Menu::AddInfo("Studio", [] { return Piano::StudioStatus(); });
            // Teenage Engineering style window: step sequencer, punch-in effects, Tombola, colour knobs (mouse)
            Menu::AddAction("Open / Close Studio (F9)", [] { Piano::ToggleStudio(); });
            // Ableton Live style: everything you play is remembered - turn the last bit into a loop + .mid
            Menu::AddAction("Capture What I Just Played", [] { Piano::Capture(); });
            Menu::AddInfo("Capture", [] { return Piano::CaptureStatus(); });
            Menu::AddSubmenu("Studio Settings", []
            {
                Piano::Settings& p = Piano::Config();
                Menu::AddToggle("Drum Pads (7 lowest white keys)", &p.drumPads);
                Menu::AddToggle("Punch-In Keys (16 highest keys)", &p.punchKeys);
                Menu::AddSlider("Studio Size %", &p.studioSize, 50, 200, 5);
                Menu::AddAction("Studio Back To Its Place", [] { Piano::Config().studioX = -1; Piano::Config().studioY = -1; });
                Menu::AddInfo("Tip", [] { return std::string("piano keys only change while the Studio is open"); });
            });

            Menu::AddSubmenu("Sound Settings", []
            {
                Piano::Settings& p = Piano::Config();
                Menu::AddSection("SAMPLED PIANO");
                Menu::AddAction("Use Natural FP-10 Setup", [] { Piano::UseFP10Setup(); });
                Menu::AddInfo("FP-10 Setup", [] { return Piano::FP10SetupStatus(); });
                Menu::AddNumber("Sample Set", &p.sampleSet, 1, 64, 1);
                Menu::AddInfo("Set", [] { return Piano::SampleSetName(); });
                Menu::AddAction("Reload Sample Sets", [] { Piano::ReloadSampleSets(); });
                Menu::AddSlider("Release Length %", &p.release, 10, 400, 10);
                // r060_v080.wav files from Sample My Piano: the real sound of letting go of a key
                Menu::AddToggle("Release Sounds", &p.releaseSounds);
                Menu::AddSlider("Release Sound Volume %", &p.releaseVolume, 0, 200, 10);
                Menu::AddSlider("Extra String / Pedal Resonance", &p.sampleResonance, 0, 100, 5);
                Menu::AddSlider("Recorded Hiss Cleanup %", &p.sampleCleanup, 0, 100, 5);
                Menu::AddInfo("Cleanup", [] { return std::string("reloads a cleaned playback copy; 0 = original audio"); });
                Menu::AddAction("Reload Piano Sound", [] { Piano::ReloadPianoSound(); });
                // pianomodel.h: simulated strings, hammers, soundboard, dampers (no files needed)
                Menu::AddSection("MODELED GRAND PIANO");
                Menu::AddList("Piano", { "Concert Grand", "Studio Grand", "Bright Pop Grand", "Mellow Felt", "Upright", "Honky-Tonk" }, &p.model.model);
                Menu::AddSlider("Hammer Hardness", &p.model.hammer, 0, 100, 5);
                Menu::AddSlider("Sustain Length %", &p.model.decay, 50, 200, 5);
                Menu::AddSlider("Unison Detune", &p.model.unison, 0, 100, 5);
                Menu::AddSlider("String Resonance", &p.model.stringRes, 0, 100, 5);
                Menu::AddSlider("Damper Resonance (pedal)", &p.model.damperRes, 0, 100, 5);
                Menu::AddSlider("Key-Off / Damper Noise", &p.model.keyOff, 0, 100, 5);
                Menu::AddSlider("Soundboard / Wood", &p.model.body, 0, 100, 5);
                Menu::AddSlider("Lid (0 closed, 100 open)", &p.model.lid, 0, 100, 5);
                Menu::AddSlider("Stretch Tuning", &p.model.stretch, 0, 100, 5);
                Menu::AddSlider("Grand Volume %", &p.model.volume, 0, 200, 5);
                Menu::AddSlider("Brilliance (FP-10 style)", &p.model.brilliance, 0, 100, 5);
                Menu::AddSlider("Ambience / Reverb (FP-10 style)", &p.model.ambience, 0, 100, 5);
                Menu::AddSection("BUILT-IN SYNTH");
                Menu::AddList("Built-in Voice", Piano::VoiceNames(), &p.voice);
                Menu::AddSection("SOUNDFONT");
                Menu::AddNumber("SoundFont Number", &p.soundfont, 1, 64, 1);
                Menu::AddInfo("SoundFont", [] { return Piano::SoundFontName(); });
                Menu::AddNumber("SoundFont Instrument", &p.preset, 1, 512, 1);
                Menu::AddInfo("Instrument", [] { return Piano::PresetName(); });
                Menu::AddAction("Reload SoundFonts", [] { Piano::ReloadSoundFonts(); });
                Menu::AddSection("AUDIO CABLE (Real Piano Sound / Sample My Piano)");
                Menu::AddNumber("Audio Input (0 = default)", &p.audioInput, 0, 16, 1);
                Menu::AddInfo("Input", [] { return Piano::AudioInputName(); });
                Menu::AddSlider("Input Volume %", &p.inputVolume, 0, 400, 10);
                Menu::AddSection("GENERAL");
                Menu::AddNumber("Transpose", &p.transpose, -24, 24, 1);
                Menu::AddList("Touch (velocity)", { "Normal", "Light (loud easily)", "Heavy", "Fixed (always loud)" }, &p.velCurve);
                Menu::AddList("Latency", { "Lowest", "Low", "Normal", "Safe (no crackles)" }, &p.latency);
                Menu::AddNumber("MIDI Device (0 = auto)", &p.device, 0, 16, 1);
                Menu::AddInfo("Device", [] { return Piano::DeviceName(); });
                Menu::AddAction("Reconnect", [] { Piano::Reconnect(); });
            });

            // pianofx.h - for every sound the PC makes (not Off / Windows Synth)
            Menu::AddSubmenu("Sound Effects", []
            {
                PianoFx::Params& f = Piano::Config().fx;
                Menu::AddToggle("Effects", &f.on);
                Menu::AddSlider("FX Amount %", &f.amount, 0, 100, 5);
                Menu::AddPicker("Preset (ENTER)", Piano::FX_PRESETS, 0, [](int i) { Piano::ApplyFxPreset(i); });
                Menu::AddSection("TONE");
                Menu::AddSlider("Bass dB", &f.bass, -12, 12, 1);
                Menu::AddSlider("Treble dB", &f.treble, -12, 12, 1);
                Menu::AddSlider("Filter Cutoff", &f.cutoff, 0, 100, 2);
                Menu::AddSlider("Filter Resonance", &f.resonance, 0, 100, 5);
                Menu::AddSlider("Mid dB", &f.mid, -12, 12, 1);
                Menu::AddSlider("Mid Frequency Hz", &f.midFreq, 200, 5000, 100);
                Menu::AddSlider("Compressor", &f.comp, 0, 100, 5);
                Menu::AddSlider("Drive", &f.drive, 0, 100, 5);
                Menu::AddSlider("Bit Crusher", &f.crush, 0, 100, 5);
                Menu::AddSection("WEIRD");
                Menu::AddSlider("Ring Mod Hz (robot)", &f.ringFreq, 0, 2000, 10);
                Menu::AddSlider("Ring Mod Mix", &f.ringMix, 0, 100, 5);
                Menu::AddSlider("Tape Wobble", &f.wow, 0, 100, 5);
                Menu::AddSection("LFO");
                Menu::AddList("LFO Shape", { "Sine", "Triangle", "Square", "Saw", "Random" }, &f.lfoShape);
                Menu::AddSlider("LFO Speed (x0.1 Hz)", &f.lfoRate, 1, 200, 1);
                Menu::AddSlider("Tremolo (volume)", &f.tremolo, 0, 100, 5);
                Menu::AddSlider("Vibrato (pitch)", &f.vibrato, 0, 100, 5);
                Menu::AddSlider("Auto Pan", &f.autopan, 0, 100, 5);
                Menu::AddSlider("Filter Wobble (wah)", &f.filterLfo, 0, 100, 5);
                Menu::AddSection("IN TIME WITH THE BPM (Drums & Metronome)");
                Menu::AddSlider("Trance Gate", &f.gate, 0, 100, 5);
                Menu::AddList("Gate Speed", { "1/4", "1/8", "1/16", "1/32" }, &f.gateRate);
                Menu::AddSlider("Pump (sidechain)", &f.pump, 0, 100, 5);
                Menu::AddSection("SPACE");
                Menu::AddSlider("Chorus", &f.chorus, 0, 100, 5);
                Menu::AddSlider("Flanger", &f.flanger, 0, 100, 5);
                Menu::AddSlider("Phaser", &f.phaser, 0, 100, 5);
                Menu::AddSlider("Phaser Speed (x0.1 Hz)", &f.phaserRate, 1, 100, 1);
                Menu::AddSlider("Echo Time ms", &f.delayMs, 0, 2000, 20);
                Menu::AddList("Echo Tempo Sync", { "Milliseconds", "Quarter", "Eighth", "Sixteenth", "Dotted Eighth", "Dotted Quarter", "Eighth Triplet" }, &f.delaySync);
                Menu::AddSlider("Echo Feedback", &f.delayFeedback, 0, 95, 5);
                Menu::AddSlider("Echo Mix", &f.delayMix, 0, 100, 5);
                Menu::AddSlider("Reverb Size", &f.reverbSize, 0, 100, 5);
                Menu::AddSlider("Reverb Damping", &f.reverbDamp, 0, 100, 5);
                Menu::AddSlider("Reverb Mix", &f.reverbMix, 0, 100, 5);
                Menu::AddSlider("Stereo Width", &f.width, 0, 200, 10);
            });

            // Your own synth sound: choose "Synth Lab (yours)" as Built-in Voice or as the layer sound
            Menu::AddSubmenu("Synth Lab", []
            {
                PianoSynth::Lab& l = Piano::Config().lab;
                Menu::AddAction("Use It Now (Built-in Synth)", [] { Piano::Config().engine = 1; Piano::Config().voice = PianoSynth::LAB; });
                Menu::AddList("Wave", std::vector<std::string>(PianoSynth::LabWaveNames(), PianoSynth::LabWaveNames() + PianoSynth::LAB_WAVES), &l.wave);
                Menu::AddSlider("Brightness", &l.bright, 0, 100, 5);
                Menu::AddNumber("Octave", &l.octave, -2, 2, 1);
                Menu::AddSlider("Detune (cents)", &l.detune, 0, 100, 2);
                Menu::AddSlider("Vibrato", &l.vibrato, 0, 100, 5);
                Menu::AddSection("ENVELOPE (ADSR)");
                Menu::AddSlider("Attack ms", &l.attackMs, 1, 3000, 10);
                Menu::AddSlider("Decay ms", &l.decayMs, 10, 5000, 50);
                Menu::AddSlider("Sustain %", &l.sustain, 0, 100, 5);
                Menu::AddSlider("Release ms", &l.releaseMs, 5, 5000, 50);
            });

            // a second sound on top of the main one, or a different sound for the left hand
            Menu::AddSubmenu("Layer & Split", []
            {
                Piano::Settings& p = Piano::Config();
                Menu::AddList("Mode", { "Off", "Layer (both sounds)", "Split (left hand = layer)" }, &p.layerMode);
                Menu::AddList("Layer Sound", Piano::VoiceNames(), &p.layerVoice);
                Menu::AddSlider("Layer Volume", &p.layerVolume, 0, 150, 5);
                Menu::AddNumber("Layer Octave", &p.layerOctave, -2, 2, 1);
                Menu::AddNumber("Split Key (60 = middle C)", &p.splitKey, 21, 108, 1);
                Menu::AddInfo("Tip", [] { return std::string("Sound Off + Layer = your piano + PC strings"); });
            });

            // play chords with the left hand: a band plays along. Magic Keys: no wrong notes.
            Menu::AddSubmenu("Jam Band & Magic Keys", []
            {
                Piano::Settings& p = Piano::Config();
                Menu::AddToggle("Jam Band", &p.jam);
                Menu::AddInfo("Band", [] { return Piano::JamStatus(); });
                Menu::AddList("Style", Piano::JamStyleNames(), &p.jamStyle);
                Menu::AddSlider("BPM", &p.bpm, 30, 300, 1);
                Menu::AddSlider("Band Volume", &p.jamVolume, 0, 150, 5);
                Menu::AddNumber("Split Key (chord hand below)", &p.jamSplit, 30, 72, 1);
                Menu::AddToggle("Drums", &p.jamDrums);
                Menu::AddToggle("Bass", &p.jamBass);
                Menu::AddToggle("Chords", &p.jamChords);
                Menu::AddToggle("Chord Memory (A0 = stop)", &p.jamMemory);
                Menu::AddToggle("Hear Left Hand Too", &p.jamHearLeft);
                Menu::AddSlider("Swing %", &p.swing, 0, 100, 5);
                Menu::AddSection("MAGIC KEYS (right hand)");
                Menu::AddList("Magic Keys", { "Off", "Snap To Scale", "White Keys Play The Scale", "Follow The Band's Chord" }, &p.magicMode);
                Menu::AddList("Scale", Piano::ScaleNames(), &p.magicScale);
                Menu::AddList("Key", { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" }, &p.magicKey);
            });

            Menu::AddSubmenu("Chords & Arpeggiator", []
            {
                Piano::Settings& p = Piano::Config();
                Menu::AddList("Chord Trigger", { "Off", "Major", "Minor", "Power Chord", "Maj7", "Minor 7", "Dominant 7", "Sus4",
                                                 "+ Octave Up", "+ Octave Down", "3 Octaves", "+ Fifth", "Add9" }, &p.chordMode);
                Menu::AddSection("ARPEGGIATOR (follows the BPM)");
                Menu::AddToggle("Arpeggiator", &p.arp);
                Menu::AddList("Pattern", { "Up", "Down", "Up & Down", "Random", "As Played", "Chord Hits", "Down & Up", "Outside In" }, &p.arpPattern);
                Menu::AddList("Speed", { "1/4", "1/8", "1/16", "1/32", "1/8 Triplets", "1/16 Triplets" }, &p.arpRate);
                Menu::AddNumber("Octaves", &p.arpOctaves, 1, 4, 1);
                Menu::AddSlider("Gate (note length) %", &p.arpGate, 5, 100, 5);
                Menu::AddToggle("Latch (keeps playing)", &p.arpLatch);
                Menu::AddSection("NOTE ECHO (every note repeats in time)");
                Menu::AddToggle("Note Echo", &p.noteEcho);
                Menu::AddNumber("Repeats", &p.echoRepeats, 1, 12, 1);
                Menu::AddList("Echo Time", { "1/16", "1/8", "1/8 dotted", "1/4", "1/8 triplet" }, &p.echoTime);
                Menu::AddSlider("Each Repeat Keeps %", &p.echoFeedback, 10, 100, 5);
                Menu::AddNumber("Pitch Per Repeat (half steps)", &p.echoPitch, -12, 12, 1);
                Menu::AddSlider("BPM", &p.bpm, 30, 300, 1);
            });

            Menu::AddSubmenu("Drums & Metronome", []
            {
                Piano::Settings& p = Piano::Config();
                Menu::AddSlider("BPM", &p.bpm, 30, 300, 1);
                Menu::AddAction("Tap Tempo (press in time)", [] { Piano::TapTempo(); });
                Menu::AddNumber("Beats Per Bar", &p.beatsPerBar, 2, 7, 1);
                Menu::AddSection("METRONOME");
                Menu::AddToggle("Metronome", &p.metronome);
                Menu::AddSlider("Metronome Volume", &p.metroVolume, 0, 100, 5);
                Menu::AddSection("DRUM MACHINE");
                Menu::AddToggle("Drums", &p.drums);
                Menu::AddList("Beat", Piano::DrumPatternNames(), &p.drumPattern);
                Menu::AddList("Drum Kit", { "808 Classic", "909 Punch", "Pocket Lo-Fi", "Electro FM", "Acoustic", "Trap 808" }, &p.drumKit);
                Menu::AddSlider("Drum Volume", &p.drumVolume, 0, 150, 5);
                Menu::AddSlider("Swing %", &p.swing, 0, 100, 5);
                Menu::AddToggle("Fill Every 4 Bars", &p.drumFills);
            });

            // records what you play (after chords / arpeggiator) and repeats it; add layers on top
            Menu::AddSubmenu("Looper", []
            {
                Piano::Settings& p = Piano::Config();
                Menu::AddAction("Open In-Game Looper (F10)", [] { Piano::LoopGui::Open(); });
                Menu::AddList("Play / Next Track Instrument", Piano::SoundNames(), Piano::CurrentSound(), [](int i) { Piano::SetSound(i); });
                Menu::AddList("Play / Next Track Effect", Piano::FX_PRESETS, p.fxPreset, [](int i) { Piano::ApplyFxPreset(i); });
                Menu::AddToggle("Sample Keys Override", &p.sampleKeys);
                Menu::AddSlider("FX Amount %", &p.fx.amount, 0, 100, 5);
                Menu::AddAction("Record / Add Layer", [] { Piano::LoopRecord(); });
                Menu::AddAction("Play / Stop", [] { Piano::LoopPlayStop(); });
                Menu::AddAction("Undo Last Track", [] { Piano::LoopUndo(); });
                Menu::AddAction("Clear", [] { Piano::LoopClear(); });
                Menu::AddInfo("Looper", [] { return Piano::LoopStatus(); });
                Menu::AddSubmenu("Quick Sound Slots", []
                {
                    Piano::Settings& p = Piano::Config();
                    Menu::AddNumber("Slot", &p.quickSoundSlot, 1, 8, 1);
                    Menu::AddInfo("Sound", [] { return Piano::SoundSlotInfo(); });
                    Menu::AddAction("Load Slot (Live / Next Track)", [] { Piano::LoadSoundSlot(); });
                    Menu::AddAction("Store Current Sound + Effects", [] { Piano::StoreSoundSlot(); });
                });
                Menu::AddSection("EDIT RECORDED TRACK");
                Menu::AddNumber("Track", &p.loopTrack, 1, Piano::LOOP_TRACK_LIMIT, 1);
                Menu::AddInfo("Sound", [] { return Piano::LoopTrackInfo(Piano::Config().loopTrack - 1); });
                Menu::AddPicker("Change Track Instrument (ENTER)", Piano::SoundNames(), Piano::CurrentSound(), [](int i) { Piano::LoopTrackSetSound(Piano::Config().loopTrack - 1, i); });
                Menu::AddPicker("Change Track Effect (ENTER)", Piano::FX_PRESETS, p.fxPreset, [](int i) { Piano::LoopTrackSetFx(Piano::Config().loopTrack - 1, i); });
                Menu::AddLiveNumber("Track FX Amount %", [] { return Piano::LoopTrackFxAmount(Piano::Config().loopTrack - 1); }, 0, 100, 5,
                                    [](int v) { Piano::LoopTrackSetFxAmount(Piano::Config().loopTrack - 1, v); });
                Menu::AddInfo("Track Edit", [] { return Piano::LoopEditStatus(); });
                Menu::AddLiveNumber("Track Volume %", [] { return Piano::LoopTrackVolume(Piano::Config().loopTrack - 1); }, 0, 200, 10,
                                    [](int v) { Piano::LoopTrackSetVolume(Piano::Config().loopTrack - 1, v); });
                Menu::AddAction("Mute / Unmute Track", [] { Piano::LoopTrackMute(Piano::Config().loopTrack - 1); });
                Menu::AddAction("Track: Use The Current Sound", [] { Piano::LoopTrackUseCurrentSound(Piano::Config().loopTrack - 1); });
                Menu::AddSection("LENGTH");
                Menu::AddList("Loop Length", { "1 Bar", "2 Bars", "4 Bars", "8 Bars", "Free (press Record to close)", "Custom Beats", "Custom Seconds" }, &p.loopBars);
                Menu::AddNumber("Custom Beats (x 1/4)", &p.loopBeats, 1, 256, 1);
                Menu::AddNumber("Custom Seconds (x 0.1)", &p.loopTenths, 2, 1800, 1);
                Menu::AddInfo("Length", [] { return Piano::LoopLengthInfo(); });
                Menu::AddList("Quantize", { "Off", "1/8", "1/16" }, &p.loopQuantize);
                Menu::AddToggle("Start With First Note", &p.loopWaitNote);
                Menu::AddToggle("Record Sustain Pedal", &p.loopPedal);
                Menu::AddSlider("Loop Volume %", &p.loopVolume, 0, 200, 10);
                // every layer keeps the sound it was recorded with: pick another sound / effect, add a layer
                Menu::AddSlider("BPM", &p.bpm, 30, 300, 1);
                Menu::AddToggle("Metronome", &p.metronome);
                Menu::AddAction("Save Loop As MIDI", [] { Piano::LoopSave(); });
                Menu::AddAction("Capture What I Just Played", [] { Piano::Capture(); });
                Menu::AddInfo("Capture", [] { return Piano::CaptureStatus(); });
            });

            Menu::AddSubmenu("Sample Keys", []
            {
                Piano::Settings& p = Piano::Config();
                Menu::AddAction("Open In-Game Sample Studio", [] { Piano::LoopGui::OpenSampleEditor(); });
                Menu::AddToggle("Enable Sample Keys", &p.sampleKeys);
                Menu::AddToggle("Pitch Across Keyboard", &p.samplePitched);
                Menu::AddInfo("Folder", [] { return std::string("key-samples\\ next to mw3menu.dll (PCM WAV)"); });
                Menu::AddAction("Rescan Sample Folder", [] { Piano::ReloadKeySamples(); });
                Menu::AddNumber("Sample File", &p.sampleFile, 1, 4096, 1);
                Menu::AddInfo("Selected Sample", [] { return Piano::KeySampleName(); });
                Menu::AddInfo("Status", [] { return Piano::KeySampleStatus(); });
                Menu::AddAction("Bind Selected Sample: Play A Key", [] { Piano::BindKeySample(); });
                Menu::AddAction("Cancel Key Binding", [] { Piano::CancelKeySampleBind(); });
                Menu::AddNumber("Original Pitch / Root MIDI Key", &p.sampleRoot, 0, 127, 1);
                Menu::AddAction("Play Selected Sample Across Keyboard", [] { Piano::UsePitchedKeySample(); });
                Menu::AddSection("SAMPLE SETTINGS (apply / bind after editing)");
                Menu::AddNumber("Edit Bound MIDI Key", &p.sampleKey, 0, 127, 1);
                Menu::AddInfo("Current Binding", [] { return Piano::KeySampleBindingInfo(); });
                Menu::AddNumber("Pitch (semitones)", &p.samplePitch, -48, 48, 1);
                Menu::AddSlider("Sample Volume %", &p.sampleGain, 0, 200, 5);
                Menu::AddToggle("One Shot (play to end)", &p.sampleOneShot);
                Menu::AddSlider("Sample Filter", &p.sampleCutoff, 0, 100, 5);
                Menu::AddSlider("Sample Drive", &p.sampleDrive, 0, 100, 5);
                Menu::AddAction("Apply Settings To Binding / Pitched Sample", [] { Piano::UpdateKeySample(); });
                Menu::AddAction("Clear Binding / Pitched Sample", [] { Piano::ClearKeySample(); });
                Menu::AddInfo("Effects", [] { return std::string("Piano Effects adds reverb, delay, chorus and more"); });
                Menu::AddInfo("Looper", [] { return std::string("Record / Add Layer records samples with their settings"); });
            });

            // Records your own piano's sound note by note: audio cable from the piano's PHONES
            // jack to the PC's line in, USB stays plugged in. Takes a few minutes; do not play meanwhile.
            Menu::AddSubmenu("Sample My Piano", []
            {
                Piano::Settings& p = Piano::Config();
                Menu::AddInfo("1", [] { return std::string("cable: piano PHONES -> PC LINE IN"); });
                Menu::AddInfo("2", [] { return std::string("USB stays plugged in, Piano ON"); });
                Menu::AddInfo("3", [] { return std::string("FP-10: Grand Piano 1, Ambience 0, Brilliance 0; stereo LINE IN"); });
                Menu::AddInfo("4", [] { return std::string("disable input AGC / noise suppression; leave pedal up, do not play"); });
                Menu::AddAction("Prepare Detailed FP-10 Capture", [] { Piano::PrepareFP10Capture(); });
                Menu::AddInfo("FP-10 Setup", [] { return Piano::FP10SetupStatus(); });
                Menu::AddNumber("Audio Input (0 = default)", &p.audioInput, 0, 16, 1);
                Menu::AddInfo("Input", [] { return Piano::AudioInputName(); });
                Menu::AddList("Quality", { "Quick (2 velocities)", "Good (3 velocities)", "Best (4 velocities)", "Every Key (3 velocities)", "FP-10 Detail (every key, 5 velocities)" }, &p.sampleQuality);
                Menu::AddList("Note Length", { "Short (less memory)", "Normal", "Long (more memory)" }, &p.sampleLength);
                Menu::AddToggle("Record Release Sounds", &p.sampleRelease);
                Menu::AddNumber("Sample Memory Budget MB", &p.sampleMemoryMB, 128, 400, 16);
                Menu::AddInfo("Capture Plan", [] { return Piano::SamplingPlan(); });
                Menu::AddAction("Start Sampling", [] { Piano::StartSampling(); });
                Menu::AddAction("Cancel", [] { Piano::CancelSampling(); });
                Menu::AddInfo("Status", [] { return Piano::SamplingStatus(); });
            });

            Menu::AddSubmenu("On Screen", []
            {
                Piano::Settings& p = Piano::Config();
                Menu::AddToggle("Keyboard", &p.keyboard);
                Menu::AddList("Keyboard Position", { "Bottom", "Top" }, &p.keyboardPos);
                Menu::AddSlider("Keyboard Size %", &p.keyboardSize, 25, 110, 5);
                Menu::AddToggle("Note Trails", &p.trails);
                Menu::AddSlider("Trail Speed %", &p.trailSpeed, 25, 400, 25);
                Menu::AddToggle("Chord Name", &p.chordName);
                Menu::AddToggle("Sparks", &p.particles);
                std::vector<std::string> colors = { "Rainbow (by note)", "By Velocity" };
                colors.insert(colors.end(), Esp::COLOR_NAMES, Esp::COLOR_NAMES + Esp::NUM_COLORS);
                Menu::AddList("Note Colors", colors, &p.colorMode);
                Menu::AddSlider("Opacity", &p.opacity, 10, 100, 10);
                Menu::AddList("Shown", { "Always", "Only In Menus", "Only In A Match" }, &p.show);
            });

            // Recordings are saved to piano-songs\ and can be played back right away.
            Menu::AddSubmenu("Record & Songs", []
            {
                Piano::Settings& p = Piano::Config();
                Menu::AddAction("Start / Stop Recording", [] { Piano::RecordToggle(); });
                Menu::AddInfo("Recording", [] { return Piano::RecordStatus(); });
                Menu::AddNumber("Song Number", &p.song, 1, 999, 1);
                Menu::AddInfo("Song", [] { return Piano::SongName(); });
                Menu::AddAction("Play Song", [] { Piano::PlaySong(); });
                Menu::AddAction("Stop Song", [] { Piano::StopSong(); });
                Menu::AddInfo("Player", [] { return Piano::PlayerStatus(); });
                Menu::AddAction("Reload Songs", [] { Piano::ReloadSongs(); });
            });

            // piano_keys.txt next to the DLL: which piano key presses which game key
            Menu::AddSubmenu("Piano Controls", []
            {
                Piano::Settings& p = Piano::Config();
                Menu::AddToggle("Play The Game With The Piano", &p.controls);
                Menu::AddSlider("Look Speed", &p.lookSpeed, 1, 60, 1);
                Menu::AddInfo("Key Map", [] { return Piano::ControlsStatus(); });
                Menu::AddAction("Reload piano_keys.txt", [] { Piano::ReloadControls(); });
            });
        });

        Menu::AddSubmenu("Sounds", []
        {
            Menu::AddSection("SHOOT SOUND");
            // Your own sound on every shot, on top of the game's (sounds.h).
            // Files: <folder of the DLL>\\sounds\\*.wav  (16-bit PCM WAV)
            Menu::AddToggle("Custom Shoot Sound", [] { Sounds::Tick(); }, [] {}, [] { Sounds::Stop(); });
            Menu::AddInfo("Sound Files", [] { return Sounds::Status(); });
            Menu::AddNumber("Sound Number", &Sounds::Config().sound, 1, 64, 1);
            Menu::AddInfo("Sound Chosen", [] { return Sounds::CurrentName(); });
            Menu::AddNumber("Sound Volume", &Sounds::Config().volume, 0, 100, 10);
            // also stop the game's own sound of your gun, so only yours is heard
            Menu::AddToggle("Silence Game Gun Sound", &Sounds::Config().muteGame);
            Menu::AddAction("Play Sound (test)", [] { Sounds::PlayTest(); });
            Menu::AddAction("Reload Sound Files", [] { Sounds::Reload(); });

            // A random sound from <folder of the DLL>\\death-sounds\\*.wav when an enemy dies - now and then
            Menu::AddSection("DEATH SOUNDS");
            Menu::AddToggle("Death Sounds", [] { Sounds::KillTick(); }, [] {}, [] { Sounds::KillStop(); });
            Menu::AddInfo("Death Sound Files", [] { return Sounds::KillFiles(); });
            Menu::AddNumber("Death Sound Chance %", &Sounds::Config().killChance, 1, 100, 5);
            Menu::AddNumber("Death Sound Volume", &Sounds::Config().killVolume, 0, 100, 10);
            Menu::AddToggle("Only My Kills", &Sounds::Config().killOnlyMine);
            Menu::AddAction("Play Death Sound (test)", [] { Sounds::KillTest(); });

            // A sound when one of YOUR shots hurts an enemy (hits.h). Files:
            // <folder of the DLL>/hit-sounds/*.wav - short ones work best.
            Menu::AddSection("HIT SOUNDS");
            Menu::AddToggle("Hit Sounds",
                [] { Hits::Config().sound = true; Hits::Tick(); }, [] {},
                [] { Hits::Config().sound = false; });
            Menu::AddInfo("Hit Sound Files", [] { return Sounds::HitFiles(); });
            Menu::AddNumber("Hit Sound Number (0 = random)", &Hits::Config().soundNumber, 0, 64, 1);
            Menu::AddInfo("Hit Sound Chosen", [] { return Sounds::HitName(Hits::Config().soundNumber); });
            Menu::AddNumber("Hit Sound Volume", &Hits::Config().volume, 0, 100, 10);
            Menu::AddAction("Play Hit Sound (test)", [] { Sounds::ReadyForHits(); Sounds::PlayHit(Hits::Config().soundNumber, Hits::Config().volume); });
        });

        // -------------------------------------------------------------
        //  BOTS  (experimental: moves / changes enemy bots)
        // -------------------------------------------------------------
        Menu::AddSubmenu("Bots", []
        {
            BotCtl::Settings& b = BotCtl::Config();
            Menu::AddInfo("Status", [] { return BotCtl::Status(); });
            Menu::AddToggle("Bot Control", [] { BotCtl::Tick(); }, [] {}, [] { BotCtl::Stop(); });   // master switch

            Menu::AddSection("FORGE (carry one bot)");
            Menu::AddToggle("Forge Mode", &b.forge);
            Menu::AddList("Forge Key", BotCtl::KEY_NAMES, &b.forgeKey);          // press: pick up the bot you look at, press again: drop
            Menu::AddNumber("Forge Distance (m)", &b.forgeDistance, 0, 30, 1);   // 0 = keep the distance it had

            Menu::AddSection("TELEPORT TO CROSSHAIR");
            Menu::AddToggle("Teleport Bots", &b.teleport);
            Menu::AddList("Teleport Key", BotCtl::KEY_NAMES, &b.teleportKey);
            Menu::AddList("Teleport", { "Bot I look at", "All enemies" }, &b.teleportMode);

            Menu::AddSection("ALL ENEMIES");
            Menu::AddToggle("Freeze Bots", &b.freeze);
            Menu::AddToggle("Low Health (1 HP)", &b.lowHealth);
        });

        // -------------------------------------------------------------
        //  ESP
        // -------------------------------------------------------------
        Menu::AddSubmenu("ESP", []
        {
            Esp::Settings& c = Esp::Config();   // options below change these settings directly

            Menu::AddInfo("Status",  [] { return Esp::StatusText(); });
            Menu::AddInfo("Showing", [] { return Esp::CountText(); });
            Menu::AddToggle("ESP", [] { Esp::Draw(); });              // master switch

            Menu::AddSubmenu("Players", [&c]
            {
                Menu::AddToggle("Boxes",             &c.boxes);
                Menu::AddList("Box Style", { "2D", "Corners", "3D" }, &c.boxStyle);
                Menu::AddToggle("Skeleton",          &c.skeleton);
                Menu::AddToggle("Chams (overlay)",   &c.chams);
                // Real chams: the enemy models themselves in a flat colour (chams.h).
                // Works on its own, the ESP switch above is not needed for it.
                Menu::AddToggle("Real Chams", [] { Chams::Tick(); }, [] {}, [] { Chams::Stop(); });
                // Flat: the whole enemy in one colour. Outline: normal look + a coloured rim
                // around the enemy, also through walls (colour = "Real Chams Visible").
                Menu::AddList("Real Chams Style", { "Flat", "Outline", "Outline + Glow Fill" }, &Chams::Config().style);
                Menu::AddNumber("Outline Width", &Chams::Config().outlineWidth, 1, 12, 1);
                Menu::AddNumber("Glow Fill Opacity %", &Chams::Config().fillOpacity, 0, 100, 5);
                Menu::AddToggle("Real Chams Through Walls", &Chams::Config().throughWalls);
                Menu::AddToggle("Real Chams On Guns", &Chams::Config().weapons);
                Menu::AddNumber("Chams Opacity",     &c.chamsAlpha, 40, 255, 15);
                Menu::AddToggle("Bot Type",          &c.showType);
                Menu::AddToggle("Health Bar",        &c.healthBar);
                Menu::AddToggle("Health Numbers",    &c.healthText);
                Menu::AddToggle("Distance",          &c.distance);
                Menu::AddToggle("Highlight Closest", &c.highlightClosest);
                Menu::AddToggle("Show Allies",       &c.allies);
                Menu::AddSection("SIZE");
                Menu::AddList  ("Box Height", { "Auto", "Standing" }, &c.boxHeightMode);
                Menu::AddNumber("Box Size %",   &c.boxScale, 50, 200, 5);
                Menu::AddNumber("Max Distance", &c.maxDistance, 0, 500, 10);   // 0 = no limit
            });

            Menu::AddSubmenu("Snaplines", [&c]
            {
                Menu::AddToggle("Snaplines", &c.snaplines);
                Menu::AddList  ("From", { "Top", "Crosshair", "Bottom" }, &c.snapFrom);
            });

            Menu::AddSubmenu("Extras", [&c]
            {
                Menu::AddToggle("Off-Screen Arrows", &c.offscreenArrows);
                Menu::AddToggle("Radar",             &c.radar);
                Menu::AddNumber("Radar Range (m)",   &c.radarRange, 10, 300, 10);
                Menu::AddToggle("Crosshair",         &c.crosshair);
                Menu::AddToggle("Enemy Counter",     &c.enemyCounter);
                Menu::AddToggle("Helicopters", &c.vehicles);
                Menu::AddToggle("Bullet Tracers", &c.tracers);
                Menu::AddList("Tracer Type", { "Line", "Beam", "Dashed", "Dotted", "Impact Only" }, &c.tracerStyle);
                Menu::AddNumber("Tracer Time (ms)", &c.tracerMs, 100, 10000, 100);
                // a small box that stays where each of your bullets hit
                Menu::AddToggle("Bullet Impact Boxes", &c.impactBoxes);
                Menu::AddNumber("Impact Box Time (ms)", &c.impactMs, 200, 30000, 500);
                Menu::AddNumber("Impact Box Size", &c.impactSize, 2, 40, 1);
                // the damage of each of your hits floats up from the enemy (hits.h)
                Menu::AddToggle("Damage Numbers",
                    [] { Hits::Config().numbers = true; Hits::Tick(); }, [] {},
                    [] { Hits::Config().numbers = false; });
                Menu::AddNumber("Damage Number Time (ms)", &Hits::Config().numberMs, 200, 5000, 100);
                Menu::AddToggle("Only My Hits", &Hits::Config().onlyMine);
                Menu::AddToggle("Weapons On Ground", &c.weapons);
                Menu::AddList("Weapon / Explosive Box", { "2D", "Corners", "3D" }, &c.itemBoxStyle);
                Menu::AddToggle("Weapon Names", &c.weaponNames);
                Menu::AddToggle("Weapon Icons", &c.weaponIcons);
                Menu::AddToggle("Claymores / Gas / Explosives", &c.explosives);
            });

            Menu::AddSubmenu("Colors", [&c]
            {
                std::vector<std::string> colors(Esp::COLOR_NAMES, Esp::COLOR_NAMES + Esp::NUM_COLORS);
                std::vector<std::string> snap = { "Same as box" };
                snap.insert(snap.end(), colors.begin(), colors.end());

                // Fade: "Off", glide to another colour and back, or "Rainbow"
                std::vector<std::string> fades = { "Off" };
                fades.insert(fades.end(), colors.begin(), colors.end());
                fades.push_back("Rainbow");
                Menu::AddNumber("Fade Speed", &c.fadeSpeed, 1, 100, 1);          // 10 = one cycle per second

                Menu::AddList("Enemies",        colors, &c.colorEnemy);
                Menu::AddList("Enemies Fade",   fades,  &c.fadeEnemy);
                Menu::AddList("Allies",         colors, &c.colorAlly);
                Menu::AddList("Allies Fade",    fades,  &c.fadeAlly);
                Menu::AddList("Closest",        colors, &c.colorClosest);
                Menu::AddList("Closest Fade",   fades,  &c.fadeClosest);
                Menu::AddList("Skeleton",       colors, &c.colorSkeleton);
                Menu::AddList("Skeleton Fade",  fades,  &c.fadeSkeleton);
                Menu::AddList("Snaplines",      snap,   &c.colorSnap);
                Menu::AddList("Snaplines Fade", fades,  &c.fadeSnap);
                Menu::AddList("Weapons",        colors, &c.colorWeapon);
                Menu::AddList("Weapons Fade",   fades,  &c.fadeWeapon);
                Menu::AddList("Explosives",     colors, &c.colorExplosive);
                Menu::AddList("Explosives Fade", fades, &c.fadeExplosive);
                Menu::AddList("Crosshair",      colors, &c.colorCrosshair);
                Menu::AddList("Crosshair Fade", fades,  &c.fadeCrosshair);
                Menu::AddList("Tracers",        colors, &c.colorTracer);
                Menu::AddList("Tracers Fade",   fades,  &c.fadeTracer);
                Menu::AddList("Impact Boxes",      colors, &c.colorImpact);
                Menu::AddList("Impact Boxes Fade", fades,  &c.fadeImpact);
                Menu::AddList("Damage Numbers",      colors, &Hits::Config().colorNumber);
                Menu::AddList("Damage Number (kill)", colors, &Hits::Config().colorKill);
                Menu::AddList("Real Chams Visible", colors, &Chams::Config().colorVisible);
                Menu::AddList("Real Chams Visible Fade", fades, &Chams::Config().fadeVisible);
                Menu::AddList("Real Chams Hidden",  colors, &Chams::Config().colorHidden);
                Menu::AddList("Real Chams Hidden Fade",  fades, &Chams::Config().fadeHidden);
                Menu::AddList("Chams",          colors, &c.colorChams);
                Menu::AddList("Chams Fade",     fades,  &c.fadeChams);
            });

            Menu::AddSubmenu("Setup", [&c]
            {
                // If boxes are offset / drift when turning, try another source
                Menu::AddList("Screen Size", { "Drawing area", "Game view", "Back buffer" }, &c.screenMode);
                // Real bones come from the game's own functions (bones.cpp)
                Menu::AddList("Bones", { "Real (game)", "Approximate" }, &c.boneSource);
                Menu::AddList("Camera Position", { "Player (smooth)", "Player (raw)", "Game camera (old)" }, &c.cameraSource);
            });
        });

        // -------------------------------------------------------------
        //  AIMBOT
        // -------------------------------------------------------------
        Menu::AddSubmenu("Aimbot", []
        {
            Aimbot::Settings& a = Aimbot::Config();

            Menu::AddInfo("Status", [] { return Aimbot::StatusText(); });
            Menu::AddToggle("Aimbot", [] { Aimbot::Tick(); }, [] {}, [] { Aimbot::Stop(); });   // master switch
            Menu::AddToggle("360 Mode (all around)", &a.fullCircle);
            Menu::AddToggle("Silent Aim", &a.silent);
            Menu::AddToggle("Target Helicopters", &a.helicopters);
            Menu::AddToggle("Target Claymores / Gas", &a.explosives);
            Menu::AddToggle("Auto Shoot", &a.autoShoot);
            Menu::AddList("Auto Shoot Mode", { "Tap (precise)", "Hold (fastest)" }, &a.fireMode);
            Menu::AddNumber("Tap Length (ms)", &a.tapMs, 10, 200, 5);

            Menu::AddList("Aim Key", { "Right Mouse", "Left Mouse", "Left Alt", "Left Shift",
                                       "Mouse 4", "Mouse 5", "Always On" }, &a.key);
            Menu::AddList("Aim At",  { "Head", "Neck", "Chest", "Stomach", "Auto (first hittable)" }, &a.bone);
            Menu::AddToggle("Autowall", &a.autowall);                     // also target bots behind thin cover
            Menu::AddNumber("Autowall Fallback Cover (in)", &a.autowallMax, 4, 200, 4);    // only used until the engine is ready
            Menu::AddToggle("Hit Check", &a.hitCheck);                   // only lock on when the bullet would land
            Menu::AddList("Priority", { "Near Crosshair", "Nearest Bot", "Lowest Health" }, &a.priority);
            Menu::AddToggle("Sticky Target", &a.sticky);                 // stay on one bot until it is dead
            Menu::AddNumber("Switch Delay (ms)", &a.switchDelay, 0, 300, 10);   // auto shoot pause on a new target
            Menu::AddNumber("FOV (pixels)", &a.fov, 20, 1000, 10);
            Menu::AddNumber("Smoothing",    &a.smooth, 1, 30, 1);         // 1 = instant snap
            Menu::AddNumber("Max Distance", &a.maxDistance, 0, 500, 10);  // 0 = no limit
            Menu::AddToggle("Draw FOV Circle", &a.drawFov);
            Menu::AddToggle("Mark Target",     &a.showTarget);
            Menu::AddToggle("Ignore Downed",   &a.ignoreDowned);
            Menu::AddToggle("Visible Only",    &a.visibleOnly);          // skip bots behind walls
        });

        // -------------------------------------------------------------
        //  SETTINGS  (also the reference for List / Number / Action)
        // -------------------------------------------------------------
        Menu::AddSubmenu("Settings", []
        {
            Menu::AddInfo("Game Version", [] { return std::string(Mem::GameVersionOk() ? "supported" : "DIFFERENT - options may not work"); });
            // LIST: applies instantly when you press LEFT / RIGHT.
            // onChange gets the INDEX of the chosen entry (0 = first).
            Menu::AddList("Menu Color", { "Blue", "Red", "Green", "Purple", "Orange" }, 0,
                [](int index)
                {
                    static const D3DCOLOR colors[] = {
                        D3DCOLOR_XRGB( 30, 144, 255),   // Blue
                        D3DCOLOR_XRGB(220,  40,  40),   // Red
                        D3DCOLOR_XRGB( 40, 190,  70),   // Green
                        D3DCOLOR_XRGB(150,  60, 220),   // Purple
                        D3DCOLOR_XRGB(255, 140,   0),   // Orange
                    };
                    Menu::SetAccentColor(colors[index]);
                });

            // NUMBER: LEFT/RIGHT change by step, ENTER to type any value.
            // Arguments: start value, minimum, maximum, step.
            // (or drag the menu's title bar with the mouse)
            Menu::AddNumber("Menu X Position", &Menu::Layout().posX, 0, 3800, 25);
            Menu::AddNumber("Menu Y Position", &Menu::Layout().posY, 0, 2100, 25);

            Menu::AddSection("CONTROL");
            // click options, wheel changes values / scrolls, right click = back
            Menu::AddToggle("Mouse Control", &Menu::Layout().mouse);
            // ON: while the menu is open the game gets no keys or clicks (its own menus stay put)
            // OFF: only the keys the menu uses are kept from the game (arrows, ENTER, BACKSPACE ...)
            Menu::AddToggle("Block Game Input While Open", &Menu::Layout().blockGame);

            // Size of the menu. All four are saved with "Save Settings".
            Menu::AddSection("MENU SIZE");
            Menu::AddNumber("Menu Width",       &Menu::Layout().width,    200, 1200, 20);
            Menu::AddNumber("Menu Length (rows)", &Menu::Layout().rows,     5,   40, 1);    // how many options are shown at once
            Menu::AddNumber("Text Size %",      &Menu::Layout().textPct,  50,  300, 10);
            Menu::AddNumber("Row Spacing",      &Menu::Layout().spacing,   0,   40, 1);     // empty space between rows
            Menu::AddAction("Reset Menu Size", []
            {
                Menu::LayoutSettings d;                       // size only: font and background stay
                d.font = Menu::Layout().font; d.bgOpacity = Menu::Layout().bgOpacity;
                d.espFont = Menu::Layout().espFont; d.espTextPct = Menu::Layout().espTextPct;
                d.mouse = Menu::Layout().mouse; d.blockGame = Menu::Layout().blockGame;
                Menu::Layout() = d;
            });

            // Info box in a corner of the screen: menu name, the key that opens / closes it, FPS
            Menu::AddSection("WATERMARK");
            Menu::AddToggle("Watermark", &Menu::Layout().watermark);
            Menu::AddToggle("Show FPS", &Menu::Layout().showFps);
            Menu::AddList("Watermark Position", { "Top Right", "Top Left", "Bottom Left", "Bottom Right" }, &Menu::Layout().watermarkCorner);

            Menu::AddSection("MENU LOOK");
            Menu::AddList("Menu Font", Menu::FONT_NAMES, &Menu::Layout().font);
            // text drawn over the game: ESP names, distances, counters ...
            Menu::AddList("ESP Font", Menu::FONT_NAMES, &Menu::Layout().espFont);
            Menu::AddNumber("ESP Text Size %", &Menu::Layout().espTextPct, 50, 300, 10);
            Menu::AddNumber("Background Opacity %", &Menu::Layout().bgOpacity, 0, 100, 5);

            // ---- this mod menu's window ----
            // Your own picture behind the mod menu: PNG / JPG / BMP files in the
            // "backgrounds" folder next to the DLL, chosen by number (0 = none).
            Menu::AddSection("MOD MENU BACKGROUND");
            Menu::AddNumber("Mod Menu Picture (0 = none)", &Menu::Layout().bgImage, 0, 64, 1);
            Menu::AddInfo("Mod Menu Picture File", [] { return Menu::BackgroundName(); });
            Menu::AddNumber("Mod Menu Picture Opacity %", &Menu::Layout().bgImageOpacity, 0, 100, 5);
            Menu::AddNumber("Mod Menu Picture Darken %", &Menu::Layout().bgImageDarken, 0, 100, 5);
            Menu::AddList("Mod Menu Effect", Menu::EFFECT_NAMES, &Menu::Layout().effect);
            Menu::AddNumber("Mod Menu Effect Amount %", &Menu::Layout().effectAmount, 10, 300, 10);
            Menu::AddToggle("Rainbow Mod Menu Color", &Menu::Layout().rainbow);

            // ---- the GAME's main menu (before a match) ----
            // Replaces the game's menu video with a picture from the same folder,
            // and / or adds an effect behind the game's buttons.
            Menu::AddSection("GAME MAIN MENU BACKGROUND");
            Menu::AddNumber("Game Menu Picture (0 = video)", &Menu::Layout().lobbyImage, 0, 64, 1);
            Menu::AddInfo("Game Menu Picture File", [] { return Menu::LobbyPictureName(); });
            Menu::AddNumber("Game Menu Picture Darken %", &Menu::Layout().lobbyDarken, 0, 100, 5);
            Menu::AddToggle("Hide Game Menu Smoke", &Menu::Layout().lobbyHideSmoke);     // only while your picture is shown
            Menu::AddList("Game Menu Effect", Menu::EFFECT_NAMES, &Menu::Layout().lobbyEffect);
            Menu::AddNumber("Game Menu Effect Amount %", &Menu::Layout().lobbyEffectAmount, 10, 300, 10);
            Menu::AddAction("Reload Pictures", [] { Menu::ReloadBackgrounds(); });

            // Everything that is only needed to find out why something does not work:
            // status texts, log buttons and the lookups for money / wave.
            Menu::AddSubmenu("Debug", []
            {
                Menu::AddSection("STATUS");
                Menu::AddInfo("Movement Settings",  [] { return MovementStatus(); });
                Menu::AddInfo("Shots Straightened", [] { return std::to_string(Trace::ShotsStraightened()); });
                Menu::AddInfo("Explosive Bullets",  [] { return Trace::ExplosiveStatus(); });
                Menu::AddInfo("Autowall Engine",    [] { return Trace::PenetrationStatus(); });
                Menu::AddInfo("Silence Gun Sound",  [] { return Sounds::MuteStatus(); });
                Menu::AddInfo("Death Sounds",       [] { return Sounds::KillStatus(); });
                Menu::AddInfo("Music",              [] { return Music::Status(); });
                Menu::AddInfo("Real Chams",         [] { return Chams::Status(); });

                Menu::AddSection("LOG");
                Menu::AddToggle("Log Game Sound Names", &Sounds::Config().logNames);
                Menu::AddToggle("Log Game Music Names", &Music::Config().logNames);
                Menu::AddAction("Log Chams Info", [] { Chams::LogInfo(); });
                Menu::AddAction("Log Ammo Places", [] { LogAmmoPlaces(); });
                Menu::AddAction("Log Main Menu Draws", [] { Menu::LogMainMenuDraws(); });   // use in the game's main menu
                Menu::AddAction("Log Aim Info", [] { Aimbot::LogInfo(); });
                Menu::AddAction("Log Nearby (all types)", [] { Esp::LogNearby(); });
                Menu::AddAction("Log Helicopters", [] { Esp::LogHelicopters(); });
                Menu::AddAction("Log Bones", [] { Esp::LogBones(); });
                Menu::AddAction("Log Entities", [] { Esp::LogEntities(); });
                // ACTION: runs once when you press ENTER.
                Menu::AddAction("Log All Values", []
                {
                    Log::Write("Health %s | Shield %s | Money %s | Grenades %s",
                        ShowInt(Mem::Game(Offsets::Health)).c_str(),
                        ShowInt(Mem::Game(Offsets::ShieldHealth)).c_str(),
                        ShowVar(ScriptVars::Money()).c_str(),
                        ShowInt(Mem::Game(Offsets::Grenades)).c_str());
                    Log::Write("Primary %s / %s | Secondary %s / %s",
                        ShowInt(Mem::Game(Offsets::PrimaryClip)).c_str(),
                        ShowInt(Mem::Game(Offsets::PrimaryAmmo)).c_str(),
                        ShowInt(Mem::Game(Offsets::SecondaryClip)).c_str(),
                        ShowInt(Mem::Game(Offsets::SecondaryAmmo)).c_str());
                });

                // Only needed if money / wave stop being found after a game update:
                // type the value you see, Search, change it in game, type it again.
                Menu::AddSection("MONEY LOOKUP");
                AddFinder(ScriptVars::Money(), &g_moneyFinderValue, Limits::MoneyMax);
                // Shield: needed once if "Shield" says "not found" although you have armor.
                // Type your armor value, Search, get hit or buy armor, type the new value, Search.
                Menu::AddSection("SHIELD LOOKUP");
                AddFinder(ScriptVars::Shield(), &g_shieldFinderValue, 100000, 10);
                Menu::AddSection("WAVE LOOKUP");
                AddFinder(ScriptVars::Wave(), &g_waveFinderValue, 999, 1);
            });

            Menu::AddSection("DEVELOPMENT");
            // Removes the hooks and unloads the DLL. Then rebuild in Visual
            // Studio and inject again - no need to restart the game.
            // Saves every toggle / list / number. Loaded automatically at the next injection.
            // Profiles: several complete sets of settings (profiles/<name>.txt next to the DLL).
            Menu::AddSubmenu("Profiles", []
            {
                Menu::AddInfo("Active Profile",  [] { std::string a = Menu::ActiveProfile(); return a.empty() ? std::string("(none)") : a; });
                Menu::AddInfo("Startup Profile", [] { std::string a = Menu::StartupProfile(); return a.empty() ? std::string("(normal settings file)") : a; });

                Menu::AddSection("CHOOSE");
                Menu::AddInfo("Profiles Found", [] { return std::to_string(ProfileList().size()); });
                Menu::AddNumber("Profile Number", &g_profileNumber, 1, 64, 1);
                Menu::AddInfo("Selected", [] { return SelectedProfile(); });
                Menu::AddAction("Load Selected", [] { std::string n = SelectedProfile(true); if (!n.empty()) Menu::LoadProfile(n); });
                Menu::AddAction("Save Current Settings To Selected", [] { std::string n = SelectedProfile(true); if (!n.empty()) Menu::SaveProfile(n); });
                Menu::AddAction("Load Selected On Startup", [] { std::string n = SelectedProfile(true); if (!n.empty()) Menu::SetStartupProfile(n); });
                Menu::AddAction("No Startup Profile", [] { Menu::SetStartupProfile(""); });
                Menu::AddAction("Delete Selected", [] { std::string n = SelectedProfile(true); if (!n.empty()) { Menu::DeleteProfile(n); g_profileListTick = 0; } });

                // ENTER on the name, type it (letters, digits, space, - _), ENTER, then "Save As New Profile"
                Menu::AddSection("NEW PROFILE");
                Menu::AddText("New Profile Name", &g_newProfileName, 24);
                Menu::AddAction("Save As New Profile", []
                {
                    if (g_newProfileName.empty()) { Log::Write("Profiles: type a name first"); return; }
                    if (Menu::SaveProfile(g_newProfileName))
                    {
                        g_profileListTick = 0;
                        const std::vector<std::string>& all = ProfileList();
                        for (size_t i = 0; i < all.size(); ++i) if (all[i] == Menu::ActiveProfile()) g_profileNumber = (int)i + 1;
                    }
                });
            });

            Menu::AddAction("Save Settings", [] { Menu::SaveSettings(); });
            Menu::AddAction("Load Settings", [] { Menu::LoadSettings(); });
            Menu::AddAction("Unload Menu", [] { Menu::RequestUnload(); });
        });

        // ---- More reference examples (commented out) ----
        //
        // LIST that writes a value once when changed:
        //   Menu::AddList("Set Health", { "25", "50", "100" }, 2,
        //       [](int index) {
        //           static const int values[] = { 25, 50, 100 };
        //           Mem::Write<int>(Mem::Game(Offsets::Health), values[index]);
        //       });
        //
        // PICKER with text entries, ENTER applies:
        //   Menu::AddPicker("Set Grenades", { "Empty", "Half", "Full" }, 2,
        //       [](int index) {
        //           static const int values[] = { 0, 2, 4 };
        //           Mem::Write<int>(Mem::Game(Offsets::Grenades), values[index]);
        //       });
        //
        // NUMBER you can type in, applied once:
        //   Menu::AddNumber("Set Money", 5000, 0, 999999, 1000,
        //       [](int value) { Mem::Write<int>(ScriptVars::Money().Address(), value); });
        //
        // NUMBER that is FORCED every frame while a toggle is ON
        // (declare  static int g_lockedAmmo = 300;  next to g_primClip above):
        //   Menu::AddNumber("Locked Ammo Amount", 300, 0, 999, 10,
        //       [](int value) { g_lockedAmmo = value; });
        //   Menu::AddToggle("Lock Primary Ammo",
        //       [] { Mem::Write<int>(Mem::Game(Offsets::PrimaryAmmo), g_lockedAmmo); });

        Log::Write("Features::Register - options added");

        // Restore the settings saved with Settings > Save Settings
        // Three starter profiles, written once (only while the profiles folder is empty)
        if (Menu::ProfileNames().empty())
        {
            Menu::WriteProfileIfMissing("Legit",
                "# aimbot helps a little, only on enemies you can see\n"
                "Aimbot > Aimbot=1\nAimbot > Silent Aim=0\nAimbot > 360 Mode (all around)=0\nAimbot > Auto Shoot=0\n"
                "Aimbot > Autowall=0\nAimbot > Visible Only=1\nAimbot > FOV (pixels)=120\nAimbot > Smoothing=8\nESP > ESP=1\n");
            Menu::WriteProfileIfMissing("Rage",
                "# everything on: all around, through cover, shoots by itself\n"
                "Aimbot > Aimbot=1\nAimbot > Silent Aim=1\nAimbot > 360 Mode (all around)=1\nAimbot > Auto Shoot=1\n"
                "Aimbot > Autowall=1\nAimbot > Visible Only=0\nAimbot > Sticky Target=1\nAimbot > FOV (pixels)=1000\nAimbot > Smoothing=1\nESP > ESP=1\n");
            Menu::WriteProfileIfMissing("Visuals Only",
                "# no aimbot, just the ESP\n"
                "Aimbot > Aimbot=0\nAimbot > Auto Shoot=0\nAimbot > Silent Aim=0\nESP > ESP=1\n");
        }

        // Startup: the chosen profile if there is one, otherwise the normal settings file
        std::string startup = Menu::StartupProfile();
        int restored = (!startup.empty() && Menu::ProfileExists(startup)) ? Menu::LoadProfile(startup) : Menu::LoadSettings();
        if (restored < 0) Log::Write("Settings: no saved settings yet (Settings > Save Settings)");

    }
}
