// =====================================================================
//  gamepad.cpp - see gamepad.h
// =====================================================================
#include "pch.h"
#include "gamepad.h"
#include "menu.h"
#include "sounds.h"
#include "log.h"
#include <Xinput.h>
#include <cmath>
#include <cstdio>
#include <cctype>

namespace Gamepad
{
    static Settings g_cfg;
    Settings& Config() { return g_cfg; }

    const std::vector<std::string> COMBO_NAMES = {
        "View + Start", "LB + RB", "L3 + R3 (both sticks)", "LB + D-pad Down", "Hold View 1 second" };

    // -----------------------------------------------------------------
    //  XInput (loaded by name, so the DLL also starts where it is missing)
    // -----------------------------------------------------------------
    typedef DWORD(WINAPI* tXInputGetState)(DWORD, XINPUT_STATE*);
    typedef DWORD(WINAPI* tXInputSetState)(DWORD, XINPUT_VIBRATION*);
    static tXInputGetState pGetState = nullptr;
    static tXInputSetState pSetState = nullptr;
    static bool g_loadTried = false;
    static std::string g_dllName;

    static bool LoadXInput()
    {
        if (g_loadTried) return pGetState != nullptr;
        g_loadTried = true;
        const char* names[] = { "xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll" };
        for (const char* n : names)
        {
            HMODULE m = LoadLibraryA(n);
            if (!m) continue;
            pGetState = (tXInputGetState)GetProcAddress(m, "XInputGetState");
            pSetState = (tXInputSetState)GetProcAddress(m, "XInputSetState");
            if (pGetState) { g_dllName = n; Log::Write("[PAD] using %s", n); return true; }
        }
        Log::Write("[PAD] no XInput DLL found");
        return false;
    }

    // -----------------------------------------------------------------
    //  Buttons: the 14 real ones + the two triggers as buttons
    // -----------------------------------------------------------------
    enum Btn { B_A, B_B, B_X, B_Y, B_LB, B_RB, B_LT, B_RT, B_L3, B_R3, B_START, B_BACK, B_DUP, B_DDOWN, B_DLEFT, B_DRIGHT, NUM_BTN };
    static const char* BTN_NAMES[NUM_BTN] = { "A", "B", "X", "Y", "LB", "RB", "LT", "RT", "L3", "R3", "START", "BACK", "DUP", "DDOWN", "DLEFT", "DRIGHT" };
    static const WORD  BTN_MASK[NUM_BTN] = {
        XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_Y,
        XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER, 0, 0,
        XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB, XINPUT_GAMEPAD_START, XINPUT_GAMEPAD_BACK,
        XINPUT_GAMEPAD_DPAD_UP, XINPUT_GAMEPAD_DPAD_DOWN, XINPUT_GAMEPAD_DPAD_LEFT, XINPUT_GAMEPAD_DPAD_RIGHT };

    static uint32_t ButtonsOf(const XINPUT_GAMEPAD& g)
    {
        uint32_t b = 0;
        for (int i = 0; i < NUM_BTN; ++i) if (BTN_MASK[i] && (g.wButtons & BTN_MASK[i])) b |= 1u << i;
        if (g.bLeftTrigger  > 40) b |= 1u << B_LT;
        if (g.bRightTrigger > 40) b |= 1u << B_RT;
        return b;
    }

    // -----------------------------------------------------------------
    //  What a button does in the game (gamepad_binds.txt)
    // -----------------------------------------------------------------
    enum ActType : uint8_t { A_NONE, A_KEY, A_MOUSE, A_WHEEL };
    struct Action { uint8_t type = A_NONE; int16_t code = 0; };
    struct Bind { Action a[3]; };
    static Bind g_binds[2][NUM_BTN];                   // [0] match, [1] the game's menus
    static std::string g_bindStatus = "not loaded";
    static bool g_bindsLoaded = false;

    static bool ParseAction(std::string s, Action& a)
    {
        for (char& c : s) c = (char)toupper((unsigned char)c);
        struct Named { const char* n; uint8_t t; int16_t code; };
        static const Named names[] = {
            { "NONE", A_NONE, 0 },
            { "MOUSE1", A_MOUSE, 1 }, { "MOUSE2", A_MOUSE, 2 }, { "MOUSE3", A_MOUSE, 3 },
            { "WHEELUP", A_WHEEL, 1 }, { "WHEELDOWN", A_WHEEL, -1 },
            { "SPACE", A_KEY, VK_SPACE }, { "SHIFT", A_KEY, VK_LSHIFT }, { "CTRL", A_KEY, VK_LCONTROL },
            { "ALT", A_KEY, VK_LMENU }, { "TAB", A_KEY, VK_TAB }, { "ENTER", A_KEY, VK_RETURN },
            { "ESC", A_KEY, VK_ESCAPE }, { "BACKSPACE", A_KEY, VK_BACK }, { "CAPSLOCK", A_KEY, VK_CAPITAL },
            { "UP", A_KEY, VK_UP }, { "DOWN", A_KEY, VK_DOWN }, { "LEFT", A_KEY, VK_LEFT }, { "RIGHT", A_KEY, VK_RIGHT },
        };
        for (const Named& n : names) if (s == n.n) { a.type = n.t; a.code = n.code; return true; }
        if (s.size() >= 2 && s[0] == 'F' && isdigit((unsigned char)s[1]))
        {
            int f = atoi(s.c_str() + 1);
            if (f >= 1 && f <= 12) { a.type = A_KEY; a.code = (int16_t)(VK_F1 + f - 1); return true; }
        }
        if (s.size() == 1 && (isalpha((unsigned char)s[0]) || isdigit((unsigned char)s[0]))) { a.type = A_KEY; a.code = (int16_t)s[0]; return true; }
        return false;
    }

    static const char* DEFAULT_BINDS =
        "// Controller buttons -> game keys  (Controller page in the mod menu)\n"
        "// One line per button:   BUTTON = KEY [KEY] [KEY]   (up to 3 keys, pressed together)\n"
        "// BUTTONS: A B X Y LB RB LT RT L3 R3 START BACK DUP DDOWN DLEFT DRIGHT\n"
        "//          (BACK = the View button, L3 / R3 = pressing the sticks, DUP = D-pad up ...)\n"
        "// KEYS:    a letter or digit, SPACE, SHIFT, CTRL, ALT, TAB, ENTER, ESC, BACKSPACE, CAPSLOCK,\n"
        "//          F1-F12, UP, DOWN, LEFT, RIGHT, MOUSE1 (fire), MOUSE2 (aim), MOUSE3,\n"
        "//          WHEELUP, WHEELDOWN (one scroll step per press), NONE\n"
        "// Keys are held as long as the button is held. Change them to your own key binds in the game.\n"
        "// Sticks: left = W A S D, right = look around (in the game's menus: both move the cursor).\n"
        "// Lines starting with // are ignored. Controller > \"Reload gamepad_binds.txt\" after editing.\n"
        "\n"
        "[match]\n"
        "RT     = MOUSE1          // fire\n"
        "LT     = MOUSE2          // aim down sights\n"
        "A      = SPACE           // jump\n"
        "B      = C               // crouch\n"
        "X      = R F             // reload + use (hold to buy / pick up, like on console)\n"
        "Y      = WHEELDOWN       // switch weapon\n"
        "LB     = Q               // tactical grenade\n"
        "RB     = G               // lethal grenade\n"
        "L3     = SHIFT           // sprint / hold breath\n"
        "R3     = V               // melee\n"
        "START  = ESC             // pause menu\n"
        "BACK   = TAB             // scores / objectives\n"
        "DUP    = 3\n"
        "DRIGHT = 4\n"
        "DLEFT  = 5\n"
        "DDOWN  = CTRL            // prone\n"
        "\n"
        "[menus]\n"
        "A      = MOUSE1          // click where the cursor is\n"
        "B      = ESC             // back\n"
        "START  = ENTER\n"
        "X      = BACKSPACE\n"
        "LB     = WHEELUP\n"
        "RB     = WHEELDOWN\n"
        "DUP    = UP\n"
        "DDOWN  = DOWN\n"
        "DLEFT  = LEFT\n"
        "DRIGHT = RIGHT\n";

    static std::string BindsPath()
    {
        char path[MAX_PATH] = "";
        HMODULE self = nullptr;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&BindsPath, &self);
        GetModuleFileNameA(self, path, MAX_PATH);
        std::string p = path;
        size_t slash = p.find_last_of("\\/");
        if (slash != std::string::npos) p.resize(slash + 1);
        return p + "gamepad_binds.txt";
    }

    static void ReleaseAll();

    void ReloadBinds()
    {
        ReleaseAll();
        for (auto& mode : g_binds) for (Bind& b : mode) b = Bind();
        std::string path = BindsPath(), text;
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "rb") == 0 && f)
        {
            char buf[4096]; size_t n;
            while ((n = fread(buf, 1, sizeof(buf), f)) > 0 && text.size() < (1 << 20)) text.append(buf, n);
            fclose(f);
        }
        else
        {
            text = DEFAULT_BINDS;
            if (fopen_s(&f, path.c_str(), "wb") == 0 && f) { fwrite(DEFAULT_BINDS, 1, strlen(DEFAULT_BINDS), f); fclose(f); }
        }
        auto trim = [](std::string s) { size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r"); return a == std::string::npos ? std::string() : s.substr(a, b - a + 1); };
        int mode = 0, mapped = 0, bad = 0;
        size_t pos = 0;
        while (pos < text.size())
        {
            size_t eol = text.find('\n', pos);
            std::string line = text.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
            pos = eol == std::string::npos ? text.size() : eol + 1;
            size_t cmt = line.find("//");
            if (cmt != std::string::npos) line.resize(cmt);
            line = trim(line);
            if (line.empty()) continue;
            std::string up = line;
            for (char& c : up) c = (char)toupper((unsigned char)c);
            if (up == "[MATCH]") { mode = 0; continue; }
            if (up == "[MENUS]") { mode = 1; continue; }
            size_t eq = line.find('=');
            if (eq == std::string::npos) { ++bad; continue; }
            std::string left = trim(up.substr(0, eq)), right = trim(line.substr(eq + 1));
            int btn = -1;
            for (int i = 0; i < NUM_BTN; ++i) if (left == BTN_NAMES[i]) btn = i;
            if (btn < 0) { ++bad; Log::Write("[PAD] gamepad_binds.txt: unknown button in \"%s\"", line.c_str()); continue; }
            Bind b;
            int k = 0;
            size_t p = 0;
            bool ok = true;
            while (p < right.size() && k < 3)
            {
                size_t sp = right.find_first_of(" \t", p);
                std::string word = right.substr(p, sp == std::string::npos ? std::string::npos : sp - p);
                p = sp == std::string::npos ? right.size() : right.find_first_not_of(" \t", sp);
                if (p == std::string::npos) p = right.size();
                if (word.empty()) continue;
                if (!ParseAction(word, b.a[k])) { ok = false; break; }
                ++k;
            }
            if (!ok) { ++bad; Log::Write("[PAD] gamepad_binds.txt: cannot read \"%s\"", line.c_str()); continue; }
            g_binds[mode][btn] = b;
            ++mapped;
        }
        g_bindsLoaded = true;
        g_bindStatus = std::to_string(mapped) + " buttons bound" + (bad ? ", " + std::to_string(bad) + " lines not understood (see log)" : std::string());
        Log::Write("[PAD] gamepad_binds.txt: %s", g_bindStatus.c_str());
    }

    std::string BindStatus() { return g_bindsLoaded ? g_bindStatus : std::string("not loaded"); }

    // -----------------------------------------------------------------
    //  Pressing keys / mouse buttons in the game (counted: several buttons may share a key)
    // -----------------------------------------------------------------
    static uint8_t g_keyCount[256];
    static uint8_t g_mouseCount[4];

    static void SendKey(int vk, bool up)
    {
        INPUT in{};
        in.type = INPUT_KEYBOARD;
        in.ki.wScan = (WORD)MapVirtualKeyA((UINT)vk, MAPVK_VK_TO_VSC);
        in.ki.dwFlags = KEYEVENTF_SCANCODE | (up ? KEYEVENTF_KEYUP : 0);
        if (vk == VK_LEFT || vk == VK_RIGHT || vk == VK_UP || vk == VK_DOWN || vk == VK_RCONTROL || vk == VK_RMENU)
            in.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        SendInput(1, &in, sizeof(INPUT));
    }

    static void SendMouse(int button, bool up)
    {
        INPUT in{};
        in.type = INPUT_MOUSE;
        if (button == 1)      in.mi.dwFlags = up ? MOUSEEVENTF_LEFTUP : MOUSEEVENTF_LEFTDOWN;
        else if (button == 2) in.mi.dwFlags = up ? MOUSEEVENTF_RIGHTUP : MOUSEEVENTF_RIGHTDOWN;
        else                  in.mi.dwFlags = up ? MOUSEEVENTF_MIDDLEUP : MOUSEEVENTF_MIDDLEDOWN;
        SendInput(1, &in, sizeof(INPUT));
    }

    static void SendWheel(int dir)
    {
        INPUT in{};
        in.type = INPUT_MOUSE;
        in.mi.dwFlags = MOUSEEVENTF_WHEEL;
        in.mi.mouseData = (DWORD)(dir * WHEEL_DELTA);
        SendInput(1, &in, sizeof(INPUT));
    }

    static void Hold(const Action& a, bool down)
    {
        if (a.type == A_KEY)
        {
            uint8_t& c = g_keyCount[a.code & 0xFF];
            if (down) { if (c++ == 0) SendKey(a.code, false); }
            else if (c && --c == 0) SendKey(a.code, true);
        }
        else if (a.type == A_MOUSE)
        {
            uint8_t& c = g_mouseCount[a.code & 3];
            if (down) { if (c++ == 0) SendMouse(a.code, false); }
            else if (c && --c == 0) SendMouse(a.code, true);
        }
        else if (a.type == A_WHEEL && down) SendWheel(a.code);
    }

    // what each button is holding right now (so letting go releases exactly that)
    static Bind     g_active[NUM_BTN];
    static uint32_t g_activeMask = 0;
    static uint8_t  g_moveKeys = 0;                    // W A S D + sprint held by the left stick
    static const int MOVE_VK[5] = { 'W', 'A', 'S', 'D', VK_LSHIFT };

    static void ButtonUp(int b)
    {
        if (!(g_activeMask & (1u << b))) return;
        for (const Action& a : g_active[b].a) Hold(a, false);
        g_active[b] = Bind();
        g_activeMask &= ~(1u << b);
    }

    static void ReleaseAll()
    {
        for (int b = 0; b < NUM_BTN; ++b) ButtonUp(b);
        for (int i = 0; i < 5; ++i) if (g_moveKeys & (1 << i)) Hold({ A_KEY, (int16_t)MOVE_VK[i] }, false);
        g_moveKeys = 0;
    }

    // -----------------------------------------------------------------
    //  State
    // -----------------------------------------------------------------
    static int      g_pad = -1;                        // which controller (0..3), -1 = none
    static DWORD    g_lastScan = 0;
    static XINPUT_STATE g_state{};
    static uint32_t g_btn = 0, g_prevBtn = 0;
    static uint32_t g_consumed = 0;                    // buttons used for the menu combo: ignored until let go
    static DWORD    g_backDownAt = 0;
    static bool     g_holdFired = false;
    static LARGE_INTEGER g_lastTime{}, g_freq{};
    static float    g_fracX = 0.f, g_fracY = 0.f;
    static int      g_rumbleNow = -1;
    static bool     g_lastOpen = false;
    static int      g_lastMode = -1;

    // menu repeat (holding a direction keeps scrolling)
    static DWORD    g_repeatAt[4] = {};                // up, down, left, right

    std::string Status()
    {
        if (!g_cfg.enabled) return "off";
        if (!LoadXInput()) return "XInput not found on this PC";
        if (g_pad < 0) return "no controller found - plugged in / switched on?";
        return "controller " + std::to_string(g_pad + 1) + " connected (" + g_dllName + ")";
    }

    std::string LiveInput()
    {
        if (g_pad < 0) return "-";
        std::string s;
        for (int i = 0; i < NUM_BTN; ++i) if (g_btn & (1u << i)) { if (!s.empty()) s += " "; s += BTN_NAMES[i]; }
        char st[96];
        sprintf_s(st, "%sL %+.1f %+.1f  R %+.1f %+.1f", s.empty() ? "" : "  ",
                  g_state.Gamepad.sThumbLX / 32767.f, g_state.Gamepad.sThumbLY / 32767.f,
                  g_state.Gamepad.sThumbRX / 32767.f, g_state.Gamepad.sThumbRY / 32767.f);
        return s + st;
    }

    // stick -> -1..1 with the dead zone taken out (round dead zone, so diagonals feel right)
    static void Stick(SHORT sx, SHORT sy, float& x, float& y)
    {
        float fx = (float)sx / 32767.f, fy = (float)sy / 32767.f;
        float mag = sqrtf(fx * fx + fy * fy);
        float dz = (float)(g_cfg.deadzone < 0 ? 0 : g_cfg.deadzone > 90 ? 90 : g_cfg.deadzone) / 100.f;
        if (mag <= dz || mag < 1e-6f) { x = y = 0.f; return; }
        float m = (mag - dz) / (1.f - dz);
        if (m > 1.f) m = 1.f;
        x = fx / mag * m; y = fy / mag * m;
    }

    static bool GameInFront()
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        return pid == GetCurrentProcessId();
    }

    static bool ComboDown(uint32_t b)
    {
        auto has = [b](int x) { return (b & (1u << x)) != 0; };
        switch (g_cfg.menuCombo)
        {
        case 1: return has(B_LB) && has(B_RB);
        case 2: return has(B_L3) && has(B_R3);
        case 3: return has(B_LB) && has(B_DDOWN);
        case 4: return false;                                          // checked by time below
        default: return has(B_BACK) && has(B_START);
        }
    }
    static uint32_t ComboMask()
    {
        switch (g_cfg.menuCombo)
        {
        case 1: return (1u << B_LB) | (1u << B_RB);
        case 2: return (1u << B_L3) | (1u << B_R3);
        case 3: return (1u << B_LB) | (1u << B_DDOWN);
        case 4: return 1u << B_BACK;
        default: return (1u << B_BACK) | (1u << B_START);
        }
    }

    static void SetRumble(int level)
    {
        if (level == g_rumbleNow || !pSetState || g_pad < 0) return;
        g_rumbleNow = level;
        XINPUT_VIBRATION v{};
        v.wLeftMotorSpeed  = (WORD)(level * 655 * 6 / 10);
        v.wRightMotorSpeed = (WORD)(level * 655);
        pSetState((DWORD)g_pad, &v);
    }

    // -----------------------------------------------------------------
    //  Every frame
    // -----------------------------------------------------------------
    void Tick(bool inMatch)
    {
        if (!g_cfg.enabled || !LoadXInput())
        {
            if (g_activeMask || g_moveKeys) ReleaseAll();
            SetRumble(0);
            g_pad = -1;
            return;
        }
        if (!g_bindsLoaded) ReloadBinds();

        // find / read the controller
        DWORD now = GetTickCount();
        XINPUT_STATE st{};
        bool ok = false;
        if (g_pad >= 0) ok = pGetState((DWORD)g_pad, &st) == ERROR_SUCCESS;
        if (!ok)
        {
            if (g_pad >= 0) { Log::Write("[PAD] controller %d disconnected", g_pad + 1); ReleaseAll(); g_pad = -1; g_rumbleNow = -1; }
            if (now - g_lastScan > 1000)                               // asking for missing controllers is slow: once a second
            {
                g_lastScan = now;
                for (int i = 0; i < 4 && g_pad < 0; ++i)
                    if (pGetState((DWORD)i, &st) == ERROR_SUCCESS) { g_pad = i; ok = true; Log::Write("[PAD] controller %d connected", i + 1); }
            }
            if (!ok) { g_btn = g_prevBtn = 0; return; }
        }
        g_state = st;
        g_prevBtn = g_btn;
        g_btn = ButtonsOf(st.Gamepad);
        uint32_t pressed = g_btn & ~g_prevBtn;

        LARGE_INTEGER t;
        if (!g_freq.QuadPart) { QueryPerformanceFrequency(&g_freq); QueryPerformanceCounter(&g_lastTime); }
        QueryPerformanceCounter(&t);
        float dt = (float)((double)(t.QuadPart - g_lastTime.QuadPart) / (double)g_freq.QuadPart);
        g_lastTime = t;
        if (dt > 0.1f) dt = 0.1f;

        // buttons let go: no longer "used up" by the combo
        g_consumed &= g_btn;

        // ---- open / close the mod menu ----
        bool toggle = false;
        if (g_cfg.menuCombo == 4)
        {
            if (g_btn & (1u << B_BACK))
            {
                if (pressed & (1u << B_BACK)) { g_backDownAt = now; g_holdFired = false; }
                if (!g_holdFired && now - g_backDownAt >= 1000) { g_holdFired = true; toggle = true; }
            }
        }
        else if (ComboDown(g_btn) && !ComboDown(g_prevBtn)) toggle = true;
        if (toggle)
        {
            g_consumed |= ComboMask() & g_btn;
            for (int b = 0; b < NUM_BTN; ++b) if (g_consumed & (1u << b)) ButtonUp(b);
            Menu::PressKey(VK_F8);
        }

        bool open = Menu::IsOpen() != toggle;                         // what it will be after this frame
        bool front = GameInFront();
        // [match] while you look around with the mouse; [menus] when the game shows a cursor
        // (main menu, pause menu, buying screens). Without the cursor hook: by "in a match".
        bool playing = inMatch && (Menu::GameLooksWithMouse() || !Menu::AddGameLook(0, 0));
        int mode = playing ? 0 : 1;
        if (open != g_lastOpen || mode != g_lastMode || !front) { if (g_activeMask || g_moveKeys) ReleaseAll(); }
        g_lastOpen = open; g_lastMode = mode;

        float lx, ly, rx, ry;
        Stick(st.Gamepad.sThumbLX, st.Gamepad.sThumbLY, lx, ly);
        Stick(st.Gamepad.sThumbRX, st.Gamepad.sThumbRY, rx, ry);

        // ---- the mod menu is open: drive it ----
        if (open && !toggle)
        {
            SetRumble(0);
            uint32_t use = g_btn & ~g_consumed, usePressed = pressed & ~g_consumed;
            bool dir[4] = {
                (use & (1u << B_DUP)) != 0 || ly > 0.6f,
                (use & (1u << B_DDOWN)) != 0 || ly < -0.6f,
                (use & ((1u << B_DLEFT) | (1u << B_LB))) != 0 || lx < -0.6f,
                (use & ((1u << B_DRIGHT) | (1u << B_RB))) != 0 || lx > 0.6f };
            static const int VK_DIR[4] = { VK_UP, VK_DOWN, VK_LEFT, VK_RIGHT };
            for (int i = 0; i < 4; ++i)
            {
                if (!dir[i]) { g_repeatAt[i] = 0; continue; }
                if (!g_repeatAt[i]) { Menu::PressKey(VK_DIR[i]); g_repeatAt[i] = now + 380; }          // first press, then wait ...
                else if ((int)(now - g_repeatAt[i]) >= 0) { Menu::PressKey(VK_DIR[i]); g_repeatAt[i] = now + 70; }   // ... then repeat
            }
            if (usePressed & (1u << B_A)) Menu::PressKey(VK_RETURN);
            if (usePressed & (1u << B_B)) Menu::PressKey(VK_BACK);
            return;
        }
        for (DWORD& r : g_repeatAt) r = 0;

        if (!g_cfg.playGame || !front) { SetRumble(0); return; }

        // ---- playing the game ----
        for (int b = 0; b < NUM_BTN; ++b)
        {
            uint32_t m = 1u << b;
            if (g_consumed & m) continue;
            if ((pressed & m) && !(g_activeMask & m))
            {
                g_active[b] = g_binds[mode][b];
                g_activeMask |= m;
                for (const Action& a : g_active[b].a) Hold(a, true);
            }
            else if (!(g_btn & m) && (g_activeMask & m)) ButtonUp(b);
        }

        // sticks
        auto curve = [](float v)
        {
            static const float EXP[4] = { 1.f, 1.4f, 1.9f, 2.6f };
            float e = EXP[g_cfg.curve < 0 ? 0 : g_cfg.curve > 3 ? 3 : g_cfg.curve];
            return (v < 0 ? -1.f : 1.f) * powf(fabsf(v), e);
        };
        if (playing)
        {
            // left stick: W A S D (+ sprint when pushed all the way forward)
            uint8_t want = 0;
            if (ly > 0.35f) want |= 1;
            if (lx < -0.35f) want |= 2;
            if (ly < -0.35f) want |= 4;
            if (lx > 0.35f) want |= 8;
            if (g_cfg.autoSprint && ly > 0.85f && sqrtf(lx * lx + ly * ly) > 0.95f) want |= 16;
            for (int i = 0; i < 5; ++i)
            {
                bool w = (want >> i) & 1, h = (g_moveKeys >> i) & 1;
                if (w != h) Hold({ A_KEY, (int16_t)MOVE_VK[i] }, w);
            }
            g_moveKeys = want;

            // right stick: look around
            float speed = 1400.f * (float)g_cfg.lookSpeed / 100.f;           // pixels per second at full tilt
            if (g_btn & (1u << B_LT)) speed *= (float)g_cfg.aimSpeed / 100.f;
            float vx = curve(rx) * speed * dt;
            float vy = -curve(ry) * speed * (float)g_cfg.lookSpeedY / 100.f * dt;
            if (g_cfg.invertY) vy = -vy;
            g_fracX += vx; g_fracY += vy;
            int ix = (int)g_fracX, iy = (int)g_fracY;
            g_fracX -= (float)ix; g_fracY -= (float)iy;
            if ((ix || iy) && !Menu::AddGameLook(ix, iy))
            {
                INPUT in{};
                in.type = INPUT_MOUSE; in.mi.dx = ix; in.mi.dy = iy; in.mi.dwFlags = MOUSEEVENTF_MOVE;
                SendInput(1, &in, sizeof(INPUT));
            }

            // rumble when you fire
            int level = 0;
            if (g_cfg.rumble && Sounds::ReadyForHits() && Sounds::ShotAgeMs() < 90)
                level = g_cfg.rumbleStrength < 0 ? 0 : g_cfg.rumbleStrength > 100 ? 100 : g_cfg.rumbleStrength;
            SetRumble(level);
        }
        else
        {
            SetRumble(0);
            if (g_moveKeys) { for (int i = 0; i < 5; ++i) if (g_moveKeys & (1 << i)) Hold({ A_KEY, (int16_t)MOVE_VK[i] }, false); g_moveKeys = 0; }
            // the game's own menus: both sticks move the real mouse cursor
            float cx = rx + lx, cy = ry + ly;
            cx = cx > 1.f ? 1.f : cx < -1.f ? -1.f : cx;
            cy = cy > 1.f ? 1.f : cy < -1.f ? -1.f : cy;
            float speed = 1100.f * (float)g_cfg.cursorSpeed / 100.f;
            g_fracX += curve(cx) * speed * dt;
            g_fracY += -curve(cy) * speed * dt;
            int ix = (int)g_fracX, iy = (int)g_fracY;
            g_fracX -= (float)ix; g_fracY -= (float)iy;
            if (ix || iy)
            {
                POINT p{};
                if (GetCursorPos(&p)) SetCursorPos(p.x + ix, p.y + iy);
            }
        }
    }

    void Shutdown()
    {
        ReleaseAll();
        g_rumbleNow = -1;
        SetRumble(0);
    }
}
