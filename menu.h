#pragma once
#include "pch.h"

// =====================================================================
//  Menu engine.
//
//  You normally do NOT need to edit menu.cpp. To add options, call the
//  Add... functions below from Features::Register() in features.cpp.
// =====================================================================

namespace Menu
{
    // ---- Called by the hooks ----
    void Render(IDirect3DDevice9* pDevice);   // every frame
    void OnReset();                           // before device reset

    // ---- Building the menu (call these from Features::Register) ----

    // A submenu. Everything added inside `build` goes into the submenu.
    // ENTER opens it, BACKSPACE goes back. Submenus can be nested.
    void AddSubmenu(const char* label, std::function<void()> build);

    // A coloured title line that groups the options below it. Not selectable.
    void AddSection(const char* title);

    // A read-only line that shows a live value, e.g. "Money   12500".
    //   getValue runs every frame and returns the text to show.
    void AddInfo(const char* label, std::function<std::string()> getValue);

    // ON/OFF option.
    //   whileOn   : runs EVERY FRAME while the option is ON (even with the menu hidden)
    //   onEnable  : runs once when switched ON   (optional)
    //   onDisable : runs once when switched OFF  (optional)
    void AddToggle(const char* label,
                   std::function<void()> whileOn,
                   std::function<void()> onEnable  = nullptr,
                   std::function<void()> onDisable = nullptr);

    // ON/OFF linked directly to a bool variable (a setting). The option shows
    // and changes the variable - no code needed.  bool g_x = true;  AddToggle("X", &g_x);
    void AddToggle(const char* label, bool* value);

    // Pick one value from a list with LEFT / RIGHT.
    //   onChange(index) runs IMMEDIATELY each time the selection changes.
    void AddList(const char* label,
                 std::vector<std::string> choices,
                 int startIndex,
                 std::function<void(int index)> onChange);

    // List linked directly to an int variable (index of the chosen entry).
    void AddList(const char* label, std::vector<std::string> choices, int* index);

    // Pick one value from a list with LEFT / RIGHT, then press ENTER to apply it.
    //   onApply(index) runs once each time you press ENTER.
    //   Good for "add / take X" style options you may want to repeat.
    void AddPicker(const char* label,
                   std::vector<std::string> choices,
                   int startIndex,
                   std::function<void(int index)> onApply);

    // A number. LEFT / RIGHT change it by `step`,
    // ENTER lets you type any number, ENTER again applies it.
    //   onApply(value) runs once each time the value changes.
    void AddNumber(const char* label,
                   int startValue, int minValue, int maxValue, int step,
                   std::function<void(int value)> onApply);

    // Number linked directly to an int variable.
    void AddNumber(const char* label, int* value, int minValue, int maxValue, int step);

    // The same with a small bar that shows where the value sits between min and max.
    void AddSlider(const char* label, int* value, int minValue, int maxValue, int step);

    // A number that shows a value of the GAME (e.g. your money) instead of a
    // stored setting: it always displays getValue(), LEFT / RIGHT step from
    // that, ENTER lets you type. onApply(value) runs on every change. Not saved.
    void AddLiveNumber(const char* label, std::function<int()> getValue, int minValue, int maxValue, int step,
                       std::function<void(int value)> onApply);

    // A short text you can type (ENTER, type, ENTER): letters, digits, space, - and _.
    void AddText(const char* label, std::string* value, int maxLength);

    // A button: ENTER runs onPress once.
    void AddAction(const char* label, std::function<void()> onPress);

    // ---- Saving settings ----
    // Writes every toggle, list and number to mw3menu_settings.txt next to
    // the DLL, one line per option ("ESP > Players > Boxes=1"). Loading
    // matches by that name, so options added later simply keep their default
    // and options that no longer exist are skipped.
    bool SaveSettings();
    int  LoadSettings();          // returns how many options were restored (-1 = no file)

    // ---- Profiles: several settings files (profiles\\<name>.txt next to the DLL) ----
    std::vector<std::string> ProfileNames();              // all profiles, sorted
    bool SaveProfile(const std::string& name);            // create / overwrite
    int  LoadProfile(const std::string& name);            // -1 = not found
    bool DeleteProfile(const std::string& name);
    bool ProfileExists(const std::string& name);
    std::string ActiveProfile();                          // last one loaded / saved ("" = none)
    std::string StartupProfile();                         // loaded when the menu starts ("" = the normal settings file)
    void SetStartupProfile(const std::string& name);
    bool WriteProfileIfMissing(const std::string& name, const char* content);   // starter profiles

    // ---- Textures ----
    // Draws a Direct3D texture (IDirect3DTexture9*) as a rectangle, tinted
    // with `color` (white = unchanged). Drawn on top of the plain shapes.
    void DrawTexture(void* texture, float x, float y, float w, float h, D3DCOLOR color = 0xFFFFFFFF);

    // ---- Unloading ----
    // Asks the DLL to remove its hooks and unload itself (same as holding END).
    // After that you can rebuild and inject again without restarting the game.
    void RequestUnload();
    void ReleaseInput();
    // ---- Controller (gamepad.cpp) ----
    void SetInputHook(std::function<void()> fn);   // runs every frame right after the keys are read
    void PressKey(int vk);                          // makes the menu see this key as pressed this frame (VK_UP, VK_RETURN, VK_F8 ...)
    bool AddGameLook(int dx, int dy);
    bool GameLooksWithMouse();

    // ---- The mouse for other windows (piano Studio) ----
    // SetOverlayMouse(true) every frame while such a window is open: the menu then takes the mouse
    // (cursor, game gets no input) like when the menu itself is open.
    struct MouseState
    {
        bool  active = false;       // the menu has the mouse and the cursor is inside the game window
        float x = 0, y = 0;         // in drawing pixels
        bool  down = false, pressed = false, released = false;     // left button
        bool  rdown = false, rpressed = false;                      // right button
        int   wheel = 0;            // 120 per notch, up = positive
        bool  overMenu = false;     // over the mod menu window (leave those clicks to the menu)
    };
    void SetOverlayMouse(bool on);
    MouseState Mouse();                      // the game uses the mouse for looking right now (not a menu with a cursor)               // turn the game's view like a mouse would (false = not possible, move the mouse instead)            // gives the game window / mouse back (call before the hooks are removed)

    // ---- Safety gate ----
    // gate() is asked once per frame. While it returns false, no toggle's
    // "whileOn" code runs (the toggles stay ON and continue afterwards).
    // Used to pause everything while not in a match (loading, main menu).
    void SetToggleGate(std::function<bool()> gate);
    void AddAlwaysTick(std::function<void()> fn);
    bool IsOpen();                                          // the menu is shown right now          // runs every frame, also outside a match (not gated)
    void CloseMenu();                                      // hand control to an in-game overlay
    bool KeyDown(int vk);
    bool KeyPressed(int vk);
    bool UnloadRequested();

    // ---- Drawing on screen (for overlays like ESP) ----
    // Call these from a toggle's whileOn function; they are drawn this frame.
    // Coordinates are screen pixels, (0,0) = top-left.
    void  DrawRect(float x, float y, float w, float h, D3DCOLOR color);                 // filled
    void  DrawOutline(float x, float y, float w, float h, float thick, D3DCOLOR color); // box
    void  DrawLine(float x1, float y1, float x2, float y2, float thick, D3DCOLOR color);
    void  DrawTriangle(float x1, float y1, float x2, float y2, float x3, float y3, D3DCOLOR color);
    void  DrawString(const std::string& text, float x, float y, D3DCOLOR color);
    void  DrawUiString(const std::string& text, float x, float y, D3DCOLOR color, float scale);
    float TextWidth(const std::string& text);
    int   ScreenWidth();                   // size of the surface we draw into
    int   ScreenHeight();
    unsigned FrameNumber();                // counts up once per rendered frame
    void  RenderTargetSize(int& w, int& h);  // for diagnostics
    void  BackBufferSize(int& w, int& h);

    // ---- Menu appearance ----
    // Size of the menu window (Settings > MENU SIZE)
    struct LayoutSettings
    {
        int width   = 380;      // pixels
        int rows    = 18;       // options shown at once (the rest scrolls)
        int textPct = 100;      // text size in percent
        int spacing = 8;        // empty pixels between rows
        int font    = 0;        // 0 = built-in pixel font, 1.. = Windows fonts (see FONT_NAMES)
        int bgOpacity = 84;     // background: 0 = see-through .. 100 = solid
        int espFont = 0;        // font of the text drawn over the game (ESP names, counters ...)
        int espTextPct = 100;   // its size in percent
        bool watermark = true;  // info box in a corner: menu name, key to open / close
        bool showFps   = true;  // ... with the frames per second
        int  watermarkCorner = 0;   // 0 top right, 1 top left, 2 bottom left, 3 bottom right
        int  bgImage = 0;           // background picture: 0 = none, 1.. = file in the "backgrounds" folder
        int  bgImageOpacity = 100;  // how strong the picture is, 0..100
        int  bgImageDarken = 35;    // dark layer over the picture so the text stays readable, 0..100
        int  effect = 0;            // 0 none, 1 smoke, 2 snow, 3 embers, 4 stars, 5 bubbles
        int  effectAmount = 100;    // how many particles, in percent
        bool rainbow = false;       // menu colour runs through all colours
        // the GAME's main menu (before a match)
        int  lobbyImage = 0;        // picture from the "backgrounds" folder instead of the menu video (0 = keep the video)
        int  lobbyDarken = 0;       // dark layer over that picture, 0..100
        int  lobbyEffect = 0;       // particle effect over the game's menu background (see EFFECT_NAMES)
        int  lobbyEffectAmount = 100;
        bool lobbyHideSmoke = true; // leave out the game's smoke layer while our picture replaces the video
        // position + control
        int  posX = 50, posY = 60;  // top-left corner of the menu (drag the title bar with the mouse)
        bool mouse = true;          // the menu can be used with the mouse
        bool blockGame = true;      // while the menu is open the game gets no keys / clicks (off = only the menu's own keys)
    };
    LayoutSettings& Layout();
    extern const std::vector<std::string> FONT_NAMES;      // names for the "Menu Font" list
    std::vector<std::string> BackgroundNames();            // pictures in the "backgrounds" folder
    std::string BackgroundName();                          // the chosen one (for an info line)
    void ReloadBackgrounds();                              // look at the folder again
    extern const std::vector<std::string> EFFECT_NAMES;    // "None", "Smoke", "Snow" ...

    // The game's own main menu (draw hook, hooks.cpp): picture + effect behind its buttons
    void SetInMatchCheck(std::function<bool()> inMatch);   // so it is only done outside a match
    int  LobbyCheck(IDirect3DDevice9* dev, UINT primCount, const char* how);   // 0 not the video, 1 keep video, 2 replace it, 3 skip (smoke)
    void LobbyDraw(IDirect3DDevice9* dev);                 // draw picture / effect (after LobbyCheck said 1 or 2)
    std::string LobbyPictureName();
    void LogMainMenuDraws();                               // debug: log the next draws outside a match

    void SetAccentColor(D3DCOLOR color);
    void SetPosition(float x, float y);       // pass a negative number to keep that axis
}
