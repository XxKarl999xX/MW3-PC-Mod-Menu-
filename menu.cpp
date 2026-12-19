// =====================================================================
//  Menu engine: pages (submenus), option list, input and drawing.
//  Pure D3D9, no D3DX. Custom 5x7 bitmap font.
//
//  Controls:
//    F8 / # / INSERT  show / hide menu
//    UP / DOWN        select option
//    ENTER            toggle, open submenu, run button, apply picker,
//                     start / confirm typing a number
//    BACKSPACE        back to previous menu (while typing: delete digit)
//    LEFT / RIGHT     change a list, picker or number option
//    0-9 / numpad     type a number (after pressing ENTER on a number)
//    Hold END         unload the DLL (or Settings > Unload Menu)
//
//  To ADD OPTIONS, don't edit this file - see features.cpp.
// =====================================================================

#include "pch.h"
#include "menu.h"
#include "log.h"
#include "minhook/include/MinHook.h"
#include <psapi.h>
#include <intrin.h>
#include <cstdlib>
#include <cmath>
#ifdef _WIN32
#include <objbase.h>
#include <wincodec.h>                  // Windows Imaging Component: reads PNG / JPG / BMP for the menu background
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "psapi.lib")
#endif

namespace Menu
{
    // =================================================================
    //  Option storage
    // =================================================================
    enum class Type { Section, Info, Submenu, Toggle, List, Picker, Number, Action, Text };

    struct Item
    {
        Type        type;
        std::string label;

        // Submenu
        int child = -1;

        // Info
        std::function<std::string()> getValue;

        // Toggle
        bool on = false;
        bool* bound = nullptr;                 // toggle linked straight to a bool setting
        std::function<void()> whileOn, onEnable, onDisable;

        // List / Picker
        std::vector<std::string> choices;
        int index = 0;

        // Number
        int value = 0, minV = 0, maxV = 0, step = 1;
        bool slider = false;                   // draw a bar for the value
        int* boundInt = nullptr;               // List / Number linked to an int: follows it when code changes it
        std::function<int()> live;             // "live" number: shows a value of the game, not a stored setting

        // Text
        std::string* text = nullptr;
        int maxLen = 24;

        // List (on change) / Picker (on ENTER) / Number (on change)
        std::function<void(int)> onChange;

        // Action
        std::function<void()> onPress;
    };

    struct Page
    {
        std::string       title;
        int               parent = -1;
        std::vector<Item> items;
        int               sel    = 0;
        int               scroll = 0;
    };

    static std::vector<Page> g_pages(1);      // page 0 = main menu
    static int g_buildPage = 0;               // where Add...() puts new items
    static int g_page      = 0;               // page currently shown

    static void Push(const Item& it) { g_pages[g_buildPage].items.push_back(it); }

    void AddSubmenu(const char* label, std::function<void()> build)
    {
        int child = (int)g_pages.size();
        Page p; p.title = label; p.parent = g_buildPage;
        g_pages.push_back(p);

        Item it; it.type = Type::Submenu; it.label = label; it.child = child;
        Push(it);

        int saved = g_buildPage;
        g_buildPage = child;
        if (build) build();
        g_buildPage = saved;
    }

    void AddSection(const char* title)
    {
        Item it; it.type = Type::Section; it.label = title;
        Push(it);
    }

    void AddInfo(const char* label, std::function<std::string()> getValue)
    {
        Item it; it.type = Type::Info; it.label = label; it.getValue = getValue;
        Push(it);
    }

    void AddToggle(const char* label, std::function<void()> whileOn,
                   std::function<void()> onEnable, std::function<void()> onDisable)
    {
        Item it; it.type = Type::Toggle; it.label = label;
        it.whileOn = whileOn; it.onEnable = onEnable; it.onDisable = onDisable;
        Push(it);
    }

    void AddToggle(const char* label, bool* value)
    {
        Item it; it.type = Type::Toggle; it.label = label; it.bound = value;
        Push(it);
    }

    void AddList(const char* label, std::vector<std::string> choices, int* index)
    {
        AddList(label, choices, *index, [index](int i) { *index = i; });
        g_pages[g_buildPage].items.back().boundInt = index;
    }

    void AddNumber(const char* label, int* value, int minValue, int maxValue, int step)
    {
        AddNumber(label, *value, minValue, maxValue, step, [value](int v) { *value = v; });
        g_pages[g_buildPage].items.back().boundInt = value;
    }

    void AddSlider(const char* label, int* value, int minValue, int maxValue, int step)
    {
        AddNumber(label, value, minValue, maxValue, step);
        g_pages[g_buildPage].items.back().slider = true;
    }

    // Lists / numbers linked to an int show what the int holds right now
    // (presets, "next song" ... change the settings from code).
    static void SyncBound()
    {
        for (auto& pg : g_pages)
            for (auto& it : pg.items)
            {
                if (!it.boundInt) continue;
                int v = *it.boundInt;
                if (it.type == Type::List)
                {
                    int n = (int)it.choices.size();
                    if (n > 0) it.index = v < 0 ? 0 : v >= n ? n - 1 : v;
                }
                else if (it.type == Type::Number && !it.live)
                    it.value = v < it.minV ? it.minV : v > it.maxV ? it.maxV : v;
            }
    }

    static bool IsOn(const Item& it) { return it.bound ? *it.bound : it.on; }

    static void AddChoices(Type t, const char* label, std::vector<std::string>& choices,
                           int startIndex, std::function<void(int)>& cb)
    {
        Item it; it.type = t; it.label = label;
        it.choices = choices;
        it.index   = (startIndex >= 0 && startIndex < (int)choices.size()) ? startIndex : 0;
        it.onChange = cb;
        Push(it);
    }

    void AddList(const char* label, std::vector<std::string> choices, int startIndex,
                 std::function<void(int)> onChange)
    {
        AddChoices(Type::List, label, choices, startIndex, onChange);
    }

    void AddPicker(const char* label, std::vector<std::string> choices, int startIndex,
                   std::function<void(int)> onApply)
    {
        AddChoices(Type::Picker, label, choices, startIndex, onApply);
    }

    void AddNumber(const char* label, int startValue, int minValue, int maxValue, int step,
                   std::function<void(int)> onApply)
    {
        Item it; it.type = Type::Number; it.label = label;
        it.minV = minValue; it.maxV = maxValue; it.step = step > 0 ? step : 1;
        it.value = startValue < minValue ? minValue : (startValue > maxValue ? maxValue : startValue);
        it.onChange = onApply;
        Push(it);
    }

    void AddLiveNumber(const char* label, std::function<int()> getValue, int minValue, int maxValue, int step,
                       std::function<void(int)> onApply)
    {
        Item it; it.type = Type::Number; it.label = label;
        it.minV = minValue; it.maxV = maxValue; it.step = step > 0 ? step : 1;
        it.live = getValue;
        it.onChange = onApply;
        Push(it);
    }

    void AddText(const char* label, std::string* value, int maxLength)
    {
        Item it; it.type = Type::Text; it.label = label;
        it.text = value; it.maxLen = maxLength < 1 ? 1 : (maxLength > 40 ? 40 : maxLength);
        Push(it);
    }

    void AddAction(const char* label, std::function<void()> onPress)
    {
        Item it; it.type = Type::Action; it.label = label; it.onPress = onPress;
        Push(it);
    }

    // =================================================================
    //  Appearance
    // =================================================================
    static D3DCOLOR g_accent = D3DCOLOR_ARGB(255, 30, 144, 255);   // blue
    static LayoutSettings g_layout;
    LayoutSettings& Layout() { return g_layout; }

    void SetAccentColor(D3DCOLOR c) { g_accent = c | 0xFF000000; }
    void SetPosition(float x, float y)
    {
        if (x >= 0.f) g_layout.posX = (int)x;
        if (y >= 0.f) g_layout.posY = (int)y;
    }

    static D3DCOLOR WithAlpha(D3DCOLOR c, int a) { return (c & 0x00FFFFFF) | ((DWORD)a << 24); }

    // =================================================================
    //  Batched drawing - every rectangle is collected into one vertex
    //  list and drawn with a single call at the end of the frame.
    // =================================================================
    struct Vtx { float x, y, z, rhw; D3DCOLOR c; };
    static std::vector<Vtx> g_verts;

    static void Rect(float x, float y, float w, float h, D3DCOLOR c)
    {
        Vtx a{ x,     y,     0.f, 1.f, c };
        Vtx b{ x + w, y,     0.f, 1.f, c };
        Vtx d{ x,     y + h, 0.f, 1.f, c };
        Vtx e{ x + w, y + h, 0.f, 1.f, c };
        g_verts.push_back(a); g_verts.push_back(b); g_verts.push_back(d);
        g_verts.push_back(b); g_verts.push_back(e); g_verts.push_back(d);
    }

    // 5x7 bitmap font, ASCII 32-126. Each byte is one column, bit 0 = top row.
    static const uint8_t g_font5x7[][5] = {
        {0x00,0x00,0x00,0x00,0x00}, // 32 ' '
        {0x00,0x00,0x5F,0x00,0x00}, // 33 '!'
        {0x00,0x07,0x00,0x07,0x00}, // 34 '"'
        {0x14,0x7F,0x14,0x7F,0x14}, // 35 '#'
        {0x24,0x2A,0x7F,0x2A,0x12}, // 36 '$'
        {0x23,0x13,0x08,0x64,0x62}, // 37 '%'
        {0x36,0x49,0x55,0x22,0x50}, // 38 '&'
        {0x00,0x05,0x03,0x00,0x00}, // 39 '\''
        {0x00,0x1C,0x22,0x41,0x00}, // 40 '('
        {0x00,0x41,0x22,0x1C,0x00}, // 41 ')'
        {0x08,0x2A,0x1C,0x2A,0x08}, // 42 '*'
        {0x08,0x08,0x3E,0x08,0x08}, // 43 '+'
        {0x00,0x50,0x30,0x00,0x00}, // 44 ','
        {0x08,0x08,0x08,0x08,0x08}, // 45 '-'
        {0x00,0x60,0x60,0x00,0x00}, // 46 '.'
        {0x20,0x10,0x08,0x04,0x02}, // 47 '/'
        {0x3E,0x51,0x49,0x45,0x3E}, // 48 '0'
        {0x00,0x42,0x7F,0x40,0x00}, // 49 '1'
        {0x42,0x61,0x51,0x49,0x46}, // 50 '2'
        {0x21,0x41,0x45,0x4B,0x31}, // 51 '3'
        {0x18,0x14,0x12,0x7F,0x10}, // 52 '4'
        {0x27,0x45,0x45,0x45,0x39}, // 53 '5'
        {0x3C,0x4A,0x49,0x49,0x30}, // 54 '6'
        {0x01,0x71,0x09,0x05,0x03}, // 55 '7'
        {0x36,0x49,0x49,0x49,0x36}, // 56 '8'
        {0x06,0x49,0x49,0x29,0x1E}, // 57 '9'
        {0x00,0x36,0x36,0x00,0x00}, // 58 ':'
        {0x00,0x56,0x36,0x00,0x00}, // 59 ';'
        {0x00,0x08,0x14,0x22,0x41}, // 60 '<'
        {0x14,0x14,0x14,0x14,0x14}, // 61 '='
        {0x41,0x22,0x14,0x08,0x00}, // 62 '>'
        {0x02,0x01,0x51,0x09,0x06}, // 63 '?'
        {0x32,0x49,0x79,0x41,0x3E}, // 64 '@'
        {0x7E,0x11,0x11,0x11,0x7E}, // 65 'A'
        {0x7F,0x49,0x49,0x49,0x36}, // 66 'B'
        {0x3E,0x41,0x41,0x41,0x22}, // 67 'C'
        {0x7F,0x41,0x41,0x22,0x1C}, // 68 'D'
        {0x7F,0x49,0x49,0x49,0x41}, // 69 'E'
        {0x7F,0x09,0x09,0x01,0x01}, // 70 'F'
        {0x3E,0x41,0x41,0x51,0x32}, // 71 'G'
        {0x7F,0x08,0x08,0x08,0x7F}, // 72 'H'
        {0x00,0x41,0x7F,0x41,0x00}, // 73 'I'
        {0x20,0x40,0x41,0x3F,0x01}, // 74 'J'
        {0x7F,0x08,0x14,0x22,0x41}, // 75 'K'
        {0x7F,0x40,0x40,0x40,0x40}, // 76 'L'
        {0x7F,0x02,0x04,0x02,0x7F}, // 77 'M'
        {0x7F,0x04,0x08,0x10,0x7F}, // 78 'N'
        {0x3E,0x41,0x41,0x41,0x3E}, // 79 'O'
        {0x7F,0x09,0x09,0x09,0x06}, // 80 'P'
        {0x3E,0x41,0x51,0x21,0x5E}, // 81 'Q'
        {0x7F,0x09,0x19,0x29,0x46}, // 82 'R'
        {0x46,0x49,0x49,0x49,0x31}, // 83 'S'
        {0x01,0x01,0x7F,0x01,0x01}, // 84 'T'
        {0x3F,0x40,0x40,0x40,0x3F}, // 85 'U'
        {0x1F,0x20,0x40,0x20,0x1F}, // 86 'V'
        {0x7F,0x20,0x18,0x20,0x7F}, // 87 'W'
        {0x63,0x14,0x08,0x14,0x63}, // 88 'X'
        {0x03,0x04,0x78,0x04,0x03}, // 89 'Y'
        {0x61,0x51,0x49,0x45,0x43}, // 90 'Z'
        {0x00,0x7F,0x41,0x41,0x00}, // 91 '['
        {0x02,0x04,0x08,0x10,0x20}, // 92 '\'
        {0x00,0x41,0x41,0x7F,0x00}, // 93 ']'
        {0x04,0x02,0x01,0x02,0x04}, // 94 '^'
        {0x40,0x40,0x40,0x40,0x40}, // 95 '_'
        {0x00,0x01,0x02,0x04,0x00}, // 96 '`'
        {0x20,0x54,0x54,0x54,0x78}, // 97 'a'
        {0x7F,0x48,0x44,0x44,0x38}, // 98 'b'
        {0x38,0x44,0x44,0x44,0x20}, // 99 'c'
        {0x38,0x44,0x44,0x48,0x7F}, // 100 'd'
        {0x38,0x54,0x54,0x54,0x18}, // 101 'e'
        {0x08,0x7E,0x09,0x01,0x02}, // 102 'f'
        {0x08,0x14,0x54,0x54,0x3C}, // 103 'g'
        {0x7F,0x08,0x04,0x04,0x78}, // 104 'h'
        {0x00,0x44,0x7D,0x40,0x00}, // 105 'i'
        {0x20,0x40,0x44,0x3D,0x00}, // 106 'j'
        {0x7F,0x10,0x28,0x44,0x00}, // 107 'k'
        {0x00,0x41,0x7F,0x40,0x00}, // 108 'l'
        {0x7C,0x04,0x18,0x04,0x78}, // 109 'm'
        {0x7C,0x08,0x04,0x04,0x78}, // 110 'n'
        {0x38,0x44,0x44,0x44,0x38}, // 111 'o'
        {0x7C,0x14,0x14,0x14,0x08}, // 112 'p'
        {0x08,0x14,0x14,0x18,0x7C}, // 113 'q'
        {0x7C,0x08,0x04,0x04,0x08}, // 114 'r'
        {0x48,0x54,0x54,0x54,0x20}, // 115 's'
        {0x04,0x3F,0x44,0x40,0x20}, // 116 't'
        {0x3C,0x40,0x40,0x20,0x7C}, // 117 'u'
        {0x1C,0x20,0x40,0x20,0x1C}, // 118 'v'
        {0x3C,0x40,0x30,0x40,0x3C}, // 119 'w'
        {0x44,0x28,0x10,0x28,0x44}, // 120 'x'
        {0x0C,0x50,0x50,0x50,0x3C}, // 121 'y'
        {0x44,0x64,0x54,0x4C,0x44}, // 122 'z'
        {0x00,0x08,0x36,0x41,0x00}, // 123 '{'
        {0x00,0x00,0x7F,0x00,0x00}, // 124 '|'
        {0x00,0x41,0x36,0x08,0x00}, // 125 '}'
        {0x08,0x04,0x08,0x10,0x08}, // 126 '~'
    };

    static const float PS = 2.f;                // font pixel size
    static const float CHAR_W = 6.f * PS;       // 5 pixels + 1 gap

    // Text with any pixel size (the menu's own text can be made bigger / smaller)
    static void TextSized(const std::string& s, float x, float y, D3DCOLOR c, float ps)
    {
        for (char ch : s)
        {
            if (ch >= 32 && ch <= 126)
            {
                const uint8_t* col = g_font5x7[ch - 32];
                for (int cx = 0; cx < 5; ++cx)
                    for (int cy = 0; cy < 7; ++cy)
                        if (col[cx] & (1 << cy))
                            Rect(x + cx * ps, y + cy * ps, ps, ps, c);
            }
            x += 6.f * ps;
        }
    }
    static void  Text(const std::string& s, float x, float y, D3DCOLOR c);     // ESP / overlay text (defined below)
    static float TextW(const std::string& s);

    // =================================================================
    //  Windows fonts for the menu (Settings > Menu Font)
    //
    //  The built-in pixel font is drawn from little squares. A real font is
    //  prepared once: Windows (GDI) draws all 95 characters into a picture,
    //  that picture becomes a Direct3D texture ("atlas"), and every letter
    //  is then one small textured rectangle cut out of it.
    // =================================================================
    struct TVtx { float x, y, z, rhw; D3DCOLOR c; float u, v; };
    // letters of this frame, drawn with an atlas texture: [0] = menu text, [1] = ESP / overlay text
    static std::vector<TVtx> g_glyphVerts[2];
    static std::vector<Vtx> g_cursorVerts;                  // the mouse cursor, drawn last
    static size_t g_menuVertStart = 0;                    // where the menu's own rectangles start in g_verts
    static IDirect3DDevice9* g_curDev = nullptr;

    static const char* const FONT_FACES[] = { nullptr, "Consolas", "Arial", "Verdana", "Tahoma", "Impact", "Comic Sans MS" };
    constexpr int NUM_FONTS = (int)(sizeof(FONT_FACES) / sizeof(FONT_FACES[0]));

    struct FontAtlas
    {
        IDirect3DTexture9* tex = nullptr;
        int font = -1, px = 0;                 // what it was built for
        bool failed = false;
        int cellW = 0, cellH = 0, texW = 0, texH = 0;
        int adv[95] = {};                      // width of each character
    };
    static FontAtlas g_atlases[2];                        // [0] menu, [1] ESP / overlay

    static bool BuildAtlas(FontAtlas& g_atlas, IDirect3DDevice9* dev, int font, int px)
    {
#ifdef _WIN32
        if (g_atlas.tex) { g_atlas.tex->Release(); g_atlas.tex = nullptr; }
        g_atlas.font = font; g_atlas.px = px; g_atlas.failed = true;
        if (!dev || font < 1 || font >= NUM_FONTS || px < 6 || px > 120) return false;

        HDC dc = CreateCompatibleDC(nullptr);
        if (!dc) return false;
        HFONT hf = CreateFontA(-px, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                               CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, FONT_FACES[font]);
        if (!hf) { DeleteDC(dc); return false; }
        HGDIOBJ oldFont = SelectObject(dc, hf);

        TEXTMETRICA tm{};
        GetTextMetricsA(dc, &tm);
        int cellH = tm.tmHeight + 2, cellW = tm.tmMaxCharWidth + 4;
        if (cellW > 200) cellW = 200;
        int needW = cellW * 16, needH = cellH * 6, texW = 64, texH = 64;
        while (texW < needW) texW *= 2;
        while (texH < needH) texH *= 2;

        BITMAPINFO bi{};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = texW; bi.bmiHeader.biHeight = -texH;          // top-down
        bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        bool ok = false;
        if (bmp && bits && texW <= 4096 && texH <= 4096)
        {
            HGDIOBJ oldBmp = SelectObject(dc, bmp);
            memset(bits, 0, (size_t)texW * texH * 4);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(255, 255, 255));
            for (int i = 0; i < 95; ++i)
            {
                char ch = (char)(32 + i);
                SIZE sz{};
                GetTextExtentPoint32A(dc, &ch, 1, &sz);
                g_atlas.adv[i] = sz.cx > cellW - 2 ? cellW - 2 : sz.cx;
                TextOutA(dc, (i % 16) * cellW + 1, (i / 16) * cellH + 1, &ch, 1);
            }
            GdiFlush();

            IDirect3DTexture9* tex = nullptr;
            if (SUCCEEDED(dev->CreateTexture((UINT)texW, (UINT)texH, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)) && tex)
            {
                D3DLOCKED_RECT lr{};
                if (SUCCEEDED(tex->LockRect(0, &lr, nullptr, 0)))
                {
                    const uint32_t* src = (const uint32_t*)bits;
                    for (int y = 0; y < texH; ++y)
                    {
                        uint32_t* dst = (uint32_t*)((uint8_t*)lr.pBits + (size_t)y * lr.Pitch);
                        for (int x = 0; x < texW; ++x)
                        {
                            uint32_t p = src[(size_t)y * texW + x];
                            uint32_t a = (p >> 16) & 0xFF, g = (p >> 8) & 0xFF, b = p & 0xFF;
                            if (g > a) a = g;
                            if (b > a) a = b;                                 // brightness -> how solid the pixel is
                            dst[x] = (a << 24) | 0x00FFFFFF;                  // white, tinted later
                        }
                    }
                    tex->UnlockRect(0);
                    g_atlas.tex = tex; g_atlas.cellW = cellW; g_atlas.cellH = cellH;
                    g_atlas.texW = texW; g_atlas.texH = texH; g_atlas.failed = false;
                    ok = true;
                }
                else tex->Release();
            }
            SelectObject(dc, oldBmp);
        }
        if (bmp) DeleteObject(bmp);
        SelectObject(dc, oldFont);
        DeleteObject(hf);
        DeleteDC(dc);
        Log::Write(ok ? "[Menu] font \"%s\" ready (%d px, atlas %dx%d)" : "[Menu] font \"%s\" could not be prepared - pixel font used",
                   FONT_FACES[font], px, texW, texH);
        return ok;
#else
        (void)dev; (void)font; (void)px;
        return false;
#endif
    }

    // ESP / overlay text: own font and size (Settings > ESP Font / ESP Text Size %)
    static float EspPixel();
    static bool  EspFontReady();

    // Is the chosen Windows font usable at this size? (prepares it when needed)
    static bool AtlasReady(int which, int font, int px)
    {
        FontAtlas& g_atlas = g_atlases[which];
        if (font < 1 || font >= NUM_FONTS) return false;
        if (g_atlas.font != font || g_atlas.px != px) BuildAtlas(g_atlas, g_curDev, font, px);
        return g_atlas.tex != nullptr && !g_atlas.failed;
    }

    static float AtlasTextW(int which, const std::string& s)
    {
        const FontAtlas& g_atlas = g_atlases[which];
        float w = 0.f;
        for (char ch : s) w += (ch >= 32 && ch <= 126) ? (float)g_atlas.adv[ch - 32] : (float)g_atlas.adv[0];
        return w;
    }

    static void AtlasText(int which, const std::string& s, float x, float y, D3DCOLOR c)
    {
        const FontAtlas& g_atlas = g_atlases[which];
        std::vector<TVtx>& out = g_glyphVerts[which];
        if (out.size() > 60000) return;
        x = floorf(x); y = floorf(y);                       // whole pixels keep the letters sharp
        const float cw = (float)g_atlas.cellW, chh = (float)g_atlas.cellH;
        const float tw = (float)g_atlas.texW, th = (float)g_atlas.texH;
        for (char ch : s)
        {
            int i = (ch >= 32 && ch <= 126) ? ch - 32 : 0;
            float a = (float)g_atlas.adv[i];
            if (i != 0)
            {
                float sx = (float)((i % 16) * g_atlas.cellW), sy = (float)((i / 16) * g_atlas.cellH);
                float w = a + 2.f;                           // 1 pixel of room on each side
                float x0 = x - 1.f - 0.5f, y0 = y - 0.5f, x1 = x0 + w, y1 = y0 + chh;
                float u0 = sx / tw, v0 = sy / th, u1 = (sx + w) / tw, v1 = (sy + chh) / th;
                TVtx p = { x0, y0, 0.f, 1.f, c, u0, v0 }, q = { x1, y0, 0.f, 1.f, c, u1, v0 };
                TVtx r = { x0, y1, 0.f, 1.f, c, u0, v1 }, t = { x1, y1, 0.f, 1.f, c, u1, v1 };
                out.push_back(p); out.push_back(q); out.push_back(r);
                out.push_back(q); out.push_back(t); out.push_back(r);
            }
            (void)cw;
            x += a;
        }
    }

    // =================================================================
    //  Input - all keys are polled once per frame
    // =================================================================
    static bool g_down[256]{};
    static bool g_pressed[256]{};

    static void PollKeys()
    {
        for (int vk = 1; vk < 256; ++vk)
        {
            bool d = (GetAsyncKeyState(vk) & 0x8000) != 0;
            g_pressed[vk] = d && !g_down[vk];
            g_down[vk] = d;
        }
    }
    static bool Pressed(int vk) { return g_pressed[vk]; }
    bool KeyDown(int vk) { return vk>=0&&vk<256&&g_down[vk]; }
    bool KeyPressed(int vk) { return vk>=0&&vk<256&&g_pressed[vk]; }
    void PressKey(int vk) { if (vk > 0 && vk < 256) g_pressed[vk] = true; }      // controller: counts as pressed this frame
    static std::function<void()> g_inputHook;
    void SetInputHook(std::function<void()> fn) { g_inputHook = fn; }

    // =================================================================
    //  Menu state
    // =================================================================
    static bool        g_open    = true;
    static volatile bool g_unload = false;

    void RequestUnload()
    {
        if (!g_unload) Log::Write("Unload requested from the menu");
        g_unload = true;
    }
    bool UnloadRequested() { return g_unload; }

    static bool        g_editing = false;   // typing a number
    static std::string g_editBuf;
    // =================================================================
    //  Keeping the game's hands off the keyboard / mouse while the menu is open
    //
    //  1. The game's window procedure is wrapped: key presses, mouse clicks,
    //     mouse movement and the wheel do not reach the game while the menu
    //     is open (key RELEASES always go through, so nothing gets stuck).
    //  2. GetCursorPos / SetCursorPos / GetAsyncKeyState / GetKeyState are
    //     hooked, but ONLY calls made from the game's own code (iw5sp.exe)
    //     are changed: the game sees a mouse that does not move and keys that
    //     are not pressed. The menu and everything else see the real ones.
    //     That way the game's cursor / view stays put while you use the menu
    //     with the mouse, and the real cursor is put back where the game left
    //     it when the menu closes (no jump).
    // =================================================================
    static HWND    g_gameWnd = nullptr;
    static WNDPROC g_oldWndProc = nullptr;
    static volatile LONG g_wheel = 0;                  // wheel steps since the last frame (120 = one notch)
    static volatile bool g_takeMouse = false;          // the menu has the mouse right now
    static volatile bool g_blockKeys = false;          // the game gets no key presses right now
    static volatile bool g_menuKeysOnly = false;       // ... only the keys the menu itself uses
    static POINT   g_frozen = { 0, 0 };                // where the game thinks the cursor is
    static uintptr_t g_gameLo = 0, g_gameHi = 0;       // iw5sp.exe in memory

    typedef BOOL  (WINAPI* tGetCursorPos)(LPPOINT);
    typedef BOOL  (WINAPI* tSetCursorPos)(int, int);
    typedef SHORT (WINAPI* tGetKeyState)(int);
    static tGetCursorPos oGetCursorPos = nullptr;
    static tSetCursorPos oSetCursorPos = nullptr;
    static tGetKeyState  oGetAsyncKeyState = nullptr, oGetKeyState = nullptr;

    static bool FromGame(void* ret) { uintptr_t r = (uintptr_t)ret; return r >= g_gameLo && r < g_gameHi; }

    // controller look (gamepad.cpp): added to the cursor position the GAME sees, until the game
    // re-centres the cursor - so it turns exactly like a mouse, without Windows' mouse acceleration
    static volatile LONG g_lookX = 0, g_lookY = 0;
    static volatile DWORD g_gameRecentered = 0;        // the game last put the cursor back in the middle (= mouse look)
    bool GameLooksWithMouse() { return oGetCursorPos && GetTickCount() - g_gameRecentered < 300; }
    bool AddGameLook(int dx, int dy)
    {
        if (!oGetCursorPos || g_gameHi == 0) return false;          // hooks not there: caller moves the real mouse
        LONG x = g_lookX + dx, y = g_lookY + dy;
        x = x > 4000 ? 4000 : x < -4000 ? -4000 : x;
        y = y > 4000 ? 4000 : y < -4000 ? -4000 : y;
        InterlockedExchange(&g_lookX, x); InterlockedExchange(&g_lookY, y);
        return true;
    }

    static bool MenuKey(WPARAM vk)               // keys the menu reacts to
    {
        switch (vk)
        {
        case VK_UP: case VK_DOWN: case VK_LEFT: case VK_RIGHT: case VK_RETURN: case VK_BACK: case VK_NUMPAD5:
        case VK_F8: case VK_INSERT: case VK_OEM_2:
            return true;
        default:
            return g_editing;                    // while typing a number / name: every key
        }
    }

    static bool KeyBlocked(int vk)
    {
        if (!g_blockKeys) return false;
        if (vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON || vk == VK_XBUTTON1 || vk == VK_XBUTTON2) return g_takeMouse;
        return g_menuKeysOnly ? MenuKey((WPARAM)vk) : true;
    }

    static BOOL WINAPI hkGetCursorPos(LPPOINT p)
    {
        bool game = p && FromGame(_ReturnAddress());
        if (g_takeMouse && game) { *p = g_frozen; return TRUE; }
        BOOL r = oGetCursorPos(p);
        if (r && game) { p->x += g_lookX; p->y += g_lookY; }       // controller look
        return r;
    }
    static BOOL WINAPI hkSetCursorPos(int x, int y)
    {
        bool game = FromGame(_ReturnAddress());
        if (game) { InterlockedExchange(&g_lookX, 0); InterlockedExchange(&g_lookY, 0); g_gameRecentered = GetTickCount(); }   // the game took the movement
        if (g_takeMouse && game) { g_frozen.x = x; g_frozen.y = y; return TRUE; }   // the game re-centres: let it think so
        return oSetCursorPos(x, y);
    }
    static SHORT WINAPI hkGetAsyncKeyState(int vk)
    {
        if (KeyBlocked(vk) && FromGame(_ReturnAddress())) return 0;
        return oGetAsyncKeyState(vk);
    }
    static SHORT WINAPI hkGetKeyState(int vk)
    {
        if (KeyBlocked(vk) && FromGame(_ReturnAddress())) return 0;
        return oGetKeyState(vk);
    }

    static LRESULT CALLBACK MenuWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (!g_unload)
        {
            switch (msg)
            {
            case WM_KEYDOWN: case WM_SYSKEYDOWN:
                if (wp == VK_F8 || wp == VK_INSERT || wp == VK_OEM_2) return 0;     // the menu's own open / close keys
                if (msg == WM_SYSKEYDOWN && wp == VK_F4) break;                      // Alt+F4 still works
                if (g_blockKeys && (!g_menuKeysOnly || MenuKey(wp))) return 0;
                break;
            case WM_CHAR: case WM_SYSCHAR: case WM_DEADCHAR:
                if (g_blockKeys && (!g_menuKeysOnly || g_editing)) return 0;
                break;
            case WM_MOUSEWHEEL:
                if (g_takeMouse) { InterlockedExchangeAdd(&g_wheel, (LONG)GET_WHEEL_DELTA_WPARAM(wp)); return 0; }
                break;
            case WM_MOUSEMOVE: case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
            case WM_LBUTTONDBLCLK: case WM_RBUTTONDBLCLK: case WM_MBUTTONDBLCLK: case WM_XBUTTONDBLCLK: case WM_MOUSEHWHEEL:
                if (g_takeMouse) return 0;
                break;
            case WM_INPUT:                                                           // raw input: only presses / movement
                if (g_takeMouse || g_blockKeys)
                {
                    RAWINPUT ri; UINT size = sizeof(ri);
                    if (GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1)
                    {
                        bool block = false;
                        if (ri.header.dwType == RIM_TYPEMOUSE && g_takeMouse)
                        {
                            USHORT f = ri.data.mouse.usButtonFlags;
                            const USHORT ups = RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_RIGHT_BUTTON_UP | RI_MOUSE_MIDDLE_BUTTON_UP | RI_MOUSE_BUTTON_4_UP | RI_MOUSE_BUTTON_5_UP;
                            block = (f & ups) == 0;
                        }
                        else if (ri.header.dwType == RIM_TYPEKEYBOARD && g_blockKeys)
                        {
                            bool up = (ri.data.keyboard.Flags & RI_KEY_BREAK) != 0;
                            block = !up && (!g_menuKeysOnly || MenuKey(ri.data.keyboard.VKey));
                        }
                        if (block) return DefWindowProcW(h, msg, wp, lp);
                    }
                }
                break;
            default: break;
            }
        }
        return CallWindowProcW(g_oldWndProc, h, msg, wp, lp);
    }

    static void InstallInput(IDirect3DDevice9* dev)
    {
        static bool tried = false;
        if (tried || !dev) return;
        tried = true;

        HMODULE game = GetModuleHandleA(nullptr);
        MODULEINFO mi{};
        if (GetModuleInformation(GetCurrentProcess(), game, &mi, sizeof(mi)))
        {
            g_gameLo = (uintptr_t)mi.lpBaseOfDll;
            g_gameHi = g_gameLo + mi.SizeOfImage;
        }

        D3DDEVICE_CREATION_PARAMETERS cp{};
        if (SUCCEEDED(dev->GetCreationParameters(&cp))) g_gameWnd = cp.hFocusWindow;
        if (g_gameWnd)
        {
            g_oldWndProc = (WNDPROC)SetWindowLongPtrW(g_gameWnd, GWLP_WNDPROC, (LONG_PTR)&MenuWndProc);
            if (!g_oldWndProc) Log::Write("Menu input: could not wrap the game window (error %lu)", GetLastError());
        }

        HMODULE user32 = GetModuleHandleA("user32.dll");
        struct { const char* name; void* hook; void** orig; } list[] = {
            { "GetCursorPos",     (void*)&hkGetCursorPos,     (void**)&oGetCursorPos },
            { "SetCursorPos",     (void*)&hkSetCursorPos,     (void**)&oSetCursorPos },
            { "GetAsyncKeyState", (void*)&hkGetAsyncKeyState, (void**)&oGetAsyncKeyState },
            { "GetKeyState",      (void*)&hkGetKeyState,      (void**)&oGetKeyState },
        };
        int ok = 0;
        for (auto& e : list)
        {
            void* target = user32 ? (void*)GetProcAddress(user32, e.name) : nullptr;
            if (!target) continue;
            if (MH_CreateHook(target, e.hook, e.orig) == MH_OK && MH_EnableHook(target) == MH_OK) ++ok;
            else *e.orig = nullptr;
        }
        if (!oGetCursorPos) oGetCursorPos = &GetCursorPos;              // hook failed: plain calls still work
        if (!oSetCursorPos) oSetCursorPos = &SetCursorPos;
        if (!oGetAsyncKeyState) oGetAsyncKeyState = &GetAsyncKeyState;
        if (!oGetKeyState) oGetKeyState = &GetKeyState;
        Log::Write("Menu input: window %s, %d of 4 input hooks, game code 0x%08X-0x%08X",
                   g_oldWndProc ? "wrapped" : "NOT wrapped", ok, (unsigned)g_gameLo, (unsigned)g_gameHi);
    }

    // the menu opens / closes: give the mouse to the menu, or back to the game
    static void SetMenuHasInput(bool open)
    {
        bool mouse = open && g_layout.mouse;
        if (mouse && !g_takeMouse)
        {
            POINT p{};
            if (oGetCursorPos && oGetCursorPos(&p)) g_frozen = p;           // the game keeps seeing this
            InterlockedExchange(&g_wheel, 0);
        }
        else if (!mouse && g_takeMouse && oSetCursorPos)
            oSetCursorPos(g_frozen.x, g_frozen.y);                          // back where the game left it: no jump
        g_takeMouse = mouse;
        g_blockKeys = open;
        g_menuKeysOnly = !g_layout.blockGame && g_open; // overlays own all PC controls while editing
    }

    void ReleaseInput()
    {
        SetMenuHasInput(false);
        g_blockKeys = false;
        if (g_gameWnd && g_oldWndProc)
        {
            if ((WNDPROC)GetWindowLongPtrW(g_gameWnd, GWLP_WNDPROC) == &MenuWndProc)
                SetWindowLongPtrW(g_gameWnd, GWLP_WNDPROC, (LONG_PTR)g_oldWndProc);
            else Log::Write("Menu input: someone else wrapped the game window after us - left it");
        }
        g_oldWndProc = nullptr;
    }

    // =================================================================
    //  Menu background picture + animated effects (Settings > MENU LOOK)
    //
    //  Picture: any PNG / JPG / BMP in the "backgrounds" folder next to the
    //  DLL. Windows' own image reader (WIC) turns it into pixels, those
    //  become a Direct3D texture that is drawn behind the menu's options.
    //  It is cut to the menu's shape (like "fill" on a desktop wallpaper).
    //
    //  Effects: little particles drawn with one soft round "blob" texture
    //  (made in code, white with soft edges) - smoke, snow, embers, stars,
    //  bubbles - plus an optional rainbow colour cycle for the menu colour.
    //  Everything is clipped to the menu window.
    // =================================================================
    static std::vector<TVtx> g_menuImageVerts, g_menuBlobVerts;    // this frame
    static size_t g_menuBgEnd = (size_t)-1;                        // after the menu's background rectangle in g_verts
    static RECT   g_menuClip = { 0, 0, 0, 0 };

    struct BgImage
    {
        IDirect3DTexture9* tex = nullptr;      // the frame to show right now (one of `frames`)
        std::vector<IDirect3DTexture9*> frames;    // 1 for a normal picture, many for an animated GIF
        std::vector<int> delaysMs;                 // how long each frame stays
        int totalMs = 0;
        int number = 0;                // which file it was loaded for (0 = none)
        int w = 0, h = 0;
        bool failed = false;
    };
    static void FreeImage(BgImage& img)
    {
        for (IDirect3DTexture9* t : img.frames) if (t) t->Release();
        img.frames.clear(); img.delaysMs.clear();
        img.tex = nullptr; img.totalMs = 0;
    }
    static BgImage g_bgImage;
    static std::vector<std::string> g_bgFiles;
    static bool g_bgScanned = false;
    static IDirect3DTexture9* g_blobTex = nullptr;

    static void ScanBackgrounds()
    {
        g_bgFiles.clear();
        g_bgScanned = true;
#ifdef _WIN32
        std::string base = Log::g_path;
        size_t slash = base.find_last_of('\\');
        base = (slash == std::string::npos) ? std::string() : base.substr(0, slash + 1);
        const char* patterns[] = { "*.png", "*.jpg", "*.jpeg", "*.bmp", "*.gif" };
        for (const char* pat : patterns)
        {
            WIN32_FIND_DATAA fd;
            HANDLE h = FindFirstFileA((base + "backgrounds\\" + pat).c_str(), &fd);
            if (h == INVALID_HANDLE_VALUE) continue;
            do
            {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                std::string n = fd.cFileName;
                bool dup = false;
                for (const std::string& e : g_bgFiles) if (_stricmp(e.c_str(), n.c_str()) == 0) dup = true;
                if (!dup && g_bgFiles.size() < 64) g_bgFiles.push_back(n);
            } while (FindNextFileA(h, &fd));
            FindClose(h);
        }
        for (size_t i = 1; i < g_bgFiles.size(); ++i)
            for (size_t j = i; j > 0 && _stricmp(g_bgFiles[j].c_str(), g_bgFiles[j - 1].c_str()) < 0; --j) g_bgFiles[j].swap(g_bgFiles[j - 1]);
        Log::Write("[Menu] %d background picture(s) in the backgrounds folder", (int)g_bgFiles.size());
#endif
    }

    std::vector<std::string> BackgroundNames() { if (!g_bgScanned) ScanBackgrounds(); return g_bgFiles; }
    static void ResetLobbyImage();                     // further down, next to the game-menu picture
    void ReloadBackgrounds()
    {
        ScanBackgrounds();
        FreeImage(g_bgImage);
        g_bgImage.number = 0; g_bgImage.failed = false;
        ResetLobbyImage();
    }

#ifdef _WIN32
    // Read a picture file with WIC into a texture (largest side at most 2048 pixels)
    static IDirect3DTexture9* LoadPicture(IDirect3DDevice9* dev, const std::string& path, int& outW, int& outH)
    {
        IDirect3DTexture9* tex = nullptr;
        HRESULT coInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);     // may already be set up by the game: fine
        IWICImagingFactory* factory = nullptr;
        IWICBitmapDecoder* decoder = nullptr;
        IWICBitmapFrameDecode* frame = nullptr;
        IWICFormatConverter* conv = nullptr;
        IWICBitmapScaler* scaler = nullptr;

        wchar_t wpath[MAX_PATH] = {};
        MultiByteToWideChar(CP_ACP, 0, path.c_str(), -1, wpath, MAX_PATH);

        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) && factory &&
            SUCCEEDED(factory->CreateDecoderFromFilename(wpath, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) && decoder &&
            SUCCEEDED(decoder->GetFrame(0, &frame)) && frame &&
            SUCCEEDED(factory->CreateFormatConverter(&conv)) && conv &&
            SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
        {
            UINT w = 0, h = 0;
            conv->GetSize(&w, &h);
            IWICBitmapSource* src = conv;
            UINT nw = w, nh = h;
            if (w > 2048 || h > 2048)
            {
                double k = 2048.0 / (double)(w > h ? w : h);
                nw = (UINT)(w * k); nh = (UINT)(h * k);
                if (nw < 1) nw = 1;
                if (nh < 1) nh = 1;
                if (SUCCEEDED(factory->CreateBitmapScaler(&scaler)) && scaler &&
                    SUCCEEDED(scaler->Initialize(conv, nw, nh, WICBitmapInterpolationModeFant)))
                    src = scaler;
                else { nw = w; nh = h; }
            }
            if (nw >= 1 && nh >= 1 && nw <= 4096 && nh <= 4096)
            {
                std::vector<uint8_t> pixels((size_t)nw * nh * 4);
                if (SUCCEEDED(src->CopyPixels(nullptr, nw * 4, (UINT)pixels.size(), pixels.data())) &&
                    SUCCEEDED(dev->CreateTexture(nw, nh, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)) && tex)
                {
                    D3DLOCKED_RECT lr{};
                    if (SUCCEEDED(tex->LockRect(0, &lr, nullptr, 0)))
                    {
                        for (UINT y = 0; y < nh; ++y)
                            memcpy((uint8_t*)lr.pBits + (size_t)y * lr.Pitch, pixels.data() + (size_t)y * nw * 4, (size_t)nw * 4);
                        tex->UnlockRect(0);
                        outW = (int)nw; outH = (int)nh;
                    }
                    else { tex->Release(); tex = nullptr; }
                }
            }
        }
        if (scaler)  scaler->Release();
        if (conv)    conv->Release();
        if (frame)   frame->Release();
        if (decoder) decoder->Release();
        if (factory) factory->Release();
        if (SUCCEEDED(coInit)) CoUninitialize();
        return tex;
    }

    // ---- animated GIF ----
    // A GIF is a row of small pictures. Each one only repaints a PART of the
    // image and says how long it stays and what happens to its area afterwards
    // (keep it / clear it / put back what was there). So the frames are built
    // up one after another on a "canvas", and a copy of the canvas after each
    // step becomes one texture. To keep the memory small the copies are scaled
    // down (largest side 640 pixels, about 40 MB in total) and very long GIFs
    // use only every 2nd / 3rd ... frame.
    static unsigned MetaUInt(IWICMetadataQueryReader* q, const wchar_t* name, unsigned fallback)
    {
        if (!q) return fallback;
        PROPVARIANT pv; PropVariantInit(&pv);
        unsigned v = fallback;
        if (SUCCEEDED(q->GetMetadataByName(name, &pv)))
        {
            if (pv.vt == VT_UI2) v = pv.uiVal;
            else if (pv.vt == VT_UI1) v = pv.bVal;
            else if (pv.vt == VT_UI4) v = pv.ulVal;
        }
        PropVariantClear(&pv);
        return v;
    }

    static bool LoadGif(IDirect3DDevice9* dev, const std::string& path, BgImage& img)
    {
        HRESULT coInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IWICImagingFactory* factory = nullptr;
        IWICBitmapDecoder* decoder = nullptr;
        wchar_t wpath[MAX_PATH] = {};
        MultiByteToWideChar(CP_ACP, 0, path.c_str(), -1, wpath, MAX_PATH);

        UINT count = 0;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) && factory &&
            SUCCEEDED(factory->CreateDecoderFromFilename(wpath, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) && decoder)
            decoder->GetFrameCount(&count);

        if (count >= 1)
        {
            // size of the whole image
            IWICMetadataQueryReader* gq = nullptr;
            decoder->GetMetadataQueryReader(&gq);
            UINT cw = MetaUInt(gq, L"/logscr/Width", 0), ch = MetaUInt(gq, L"/logscr/Height", 0);
            if (gq) gq->Release();
            if (cw == 0 || ch == 0)
            {
                IWICBitmapFrameDecode* f0 = nullptr;
                if (SUCCEEDED(decoder->GetFrame(0, &f0)) && f0) { f0->GetSize(&cw, &ch); f0->Release(); }
            }
            if (cw >= 1 && ch >= 1 && cw <= 4096 && ch <= 4096)
            {
                // how many frames we keep, and how big
                UINT step = (count + 119) / 120;                       // at most ~120 frames
                if (step < 1) step = 1;
                UINT kept = (count + step - 1) / step;
                double scale = 640.0 / (double)(cw > ch ? cw : ch);
                if (scale > 1.0) scale = 1.0;
                UINT ow = (UINT)(cw * scale), oh = (UINT)(ch * scale);
                while ((double)kept * ow * oh * 4.0 > 40.0 * 1024 * 1024 && ow > 64 && oh > 64) { ow = ow * 85 / 100; oh = oh * 85 / 100; }
                if (ow < 1) ow = 1;
                if (oh < 1) oh = 1;

                std::vector<uint32_t> canvas((size_t)cw * ch, 0), saved, part;
                std::vector<uint32_t> out((size_t)ow * oh);
                UINT prevDisposal = 0, pl = 0, pt = 0, pw = 0, ph = 0;
                int pendingDelay = 0;

                for (UINT i = 0; i < count; ++i)
                {
                    IWICBitmapFrameDecode* frame = nullptr;
                    IWICFormatConverter* conv = nullptr;
                    if (FAILED(decoder->GetFrame(i, &frame)) || !frame) break;
                    IWICMetadataQueryReader* fq = nullptr;
                    frame->GetMetadataQueryReader(&fq);
                    UINT fl = MetaUInt(fq, L"/imgdesc/Left", 0), ft = MetaUInt(fq, L"/imgdesc/Top", 0);
                    UINT delay = MetaUInt(fq, L"/grctlext/Delay", 10), disposal = MetaUInt(fq, L"/grctlext/Disposal", 0);
                    if (fq) fq->Release();
                    UINT fw = 0, fh = 0;
                    frame->GetSize(&fw, &fh);

                    // what the frame before asked for
                    if (prevDisposal == 2)                               // clear its area
                    {
                        for (UINT y = pt; y < pt + ph && y < ch; ++y)
                            for (UINT x = pl; x < pl + pw && x < cw; ++x) canvas[(size_t)y * cw + x] = 0;
                    }
                    else if (prevDisposal == 3 && saved.size() == canvas.size()) canvas = saved;   // put back what was there
                    if (disposal == 3) saved = canvas;

                    bool ok = fw >= 1 && fh >= 1 && fw <= 4096 && fh <= 4096 &&
                              SUCCEEDED(factory->CreateFormatConverter(&conv)) && conv &&
                              SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom));
                    if (ok)
                    {
                        part.resize((size_t)fw * fh);
                        ok = SUCCEEDED(conv->CopyPixels(nullptr, fw * 4, (UINT)(part.size() * 4), (BYTE*)part.data()));
                    }
                    if (ok)
                        for (UINT y = 0; y < fh && ft + y < ch; ++y)
                            for (UINT x = 0; x < fw && fl + x < cw; ++x)
                            {
                                uint32_t p = part[(size_t)y * fw + x];
                                if (p >> 24) canvas[(size_t)(ft + y) * cw + (fl + x)] = p | 0xFF000000;   // see-through pixels keep what is below
                            }
                    if (conv) conv->Release();
                    frame->Release();
                    prevDisposal = disposal; pl = fl; pt = ft; pw = fw; ph = fh;

                    int ms = (int)delay * 10;
                    if (ms < 20) ms = 100;                               // "as fast as possible" is shown at 10 per second, like browsers do
                    pendingDelay += ms;
                    if (!ok) continue;
                    if (i % step != step - 1 && i + 1 != count) continue;      // this frame is skipped, its time goes to the next kept one

                    // scaled copy of the canvas -> texture
                    for (UINT y = 0; y < oh; ++y)
                    {
                        size_t sy = (size_t)y * ch / oh;
                        for (UINT x = 0; x < ow; ++x) out[(size_t)y * ow + x] = canvas[sy * cw + (size_t)x * cw / ow];
                    }
                    IDirect3DTexture9* tex = nullptr;
                    if (FAILED(dev->CreateTexture(ow, oh, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)) || !tex) break;   // out of memory: keep what we have
                    D3DLOCKED_RECT lr{};
                    if (FAILED(tex->LockRect(0, &lr, nullptr, 0))) { tex->Release(); break; }
                    for (UINT y = 0; y < oh; ++y)
                        memcpy((uint8_t*)lr.pBits + (size_t)y * lr.Pitch, out.data() + (size_t)y * ow, (size_t)ow * 4);
                    tex->UnlockRect(0);
                    img.frames.push_back(tex);
                    img.delaysMs.push_back(pendingDelay);
                    img.totalMs += pendingDelay;
                    pendingDelay = 0;
                }
                if (!img.frames.empty()) { img.w = (int)ow; img.h = (int)oh; }
                Log::Write("[Menu] GIF: %u frames in the file, %d used, shown at %ux%u, one round takes %d ms",
                           count, (int)img.frames.size(), ow, oh, img.totalMs);
            }
        }
        if (decoder) decoder->Release();
        if (factory) factory->Release();
        if (SUCCEEDED(coInit)) CoUninitialize();
        return !img.frames.empty();
    }

    // White soft round dot, 64x64: the base of every particle
    static IDirect3DTexture9* MakeBlob(IDirect3DDevice9* dev)
    {
        IDirect3DTexture9* tex = nullptr;
        if (FAILED(dev->CreateTexture(64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)) || !tex) return nullptr;
        D3DLOCKED_RECT lr{};
        if (FAILED(tex->LockRect(0, &lr, nullptr, 0))) { tex->Release(); return nullptr; }
        for (int y = 0; y < 64; ++y)
        {
            uint32_t* row = (uint32_t*)((uint8_t*)lr.pBits + (size_t)y * lr.Pitch);
            for (int x = 0; x < 64; ++x)
            {
                float dx = (x + 0.5f - 32.f) / 32.f, dy = (y + 0.5f - 32.f) / 32.f;
                float r2 = dx * dx + dy * dy;
                float a = r2 >= 1.f ? 0.f : (1.f - r2) * (1.f - r2);
                row[x] = ((uint32_t)(a * 255.f) << 24) | 0x00FFFFFF;
            }
        }
        tex->UnlockRect(0);
        return tex;
    }
#endif

    // A picture from the "backgrounds" folder, loaded when the choice changes.
    // Null = none / not loadable.
    static IDirect3DTexture9* PictureFor(BgImage& img, int want)
    {
        if (want <= 0) return nullptr;
        if (!g_bgScanned) ScanBackgrounds();
        if (img.number != want)
        {
            FreeImage(img);
            img.number = want; img.failed = true; img.w = img.h = 0;
#ifdef _WIN32
            if (want <= (int)g_bgFiles.size() && g_curDev)
            {
                std::string base = Log::g_path;
                size_t slash = base.find_last_of('\\');
                base = (slash == std::string::npos) ? std::string() : base.substr(0, slash + 1);
                std::string path = base + "backgrounds\\" + g_bgFiles[want - 1];
                const std::string& file = g_bgFiles[want - 1];
                bool gif = file.size() > 4 && _stricmp(file.c_str() + file.size() - 4, ".gif") == 0;
                if (gif) LoadGif(g_curDev, path, img);
                if (img.frames.empty())                              // normal picture (or a GIF that could not be animated)
                {
                    if (IDirect3DTexture9* one = LoadPicture(g_curDev, path, img.w, img.h))
                    { img.frames.push_back(one); img.delaysMs.push_back(1000); img.totalMs = 1000; }
                }
                img.failed = img.frames.empty();
                if (!img.failed) img.tex = img.frames[0];
                Log::Write(!img.failed ? "[Menu] picture \"%s\" loaded (%dx%d, %d frame%s)" : "[Menu] picture \"%s\" could not be read",
                           file.c_str(), img.w, img.h, (int)img.frames.size(), img.frames.size() == 1 ? "" : "s");
            }
#endif
        }
        // animated: pick the frame that belongs to this moment
        if (img.frames.size() > 1 && img.totalMs > 0)
        {
            int t = (int)(GetTickCount() % (DWORD)img.totalMs);
            size_t k = 0;
            while (k + 1 < img.frames.size() && t >= img.delaysMs[k]) { t -= img.delaysMs[k]; ++k; }
            img.tex = img.frames[k];
        }
        return img.tex;
    }
    static IDirect3DTexture9* CurrentBackground() { return PictureFor(g_bgImage, g_layout.bgImage); }

    static std::string PictureName(const BgImage& img, int want)
    {
        if (want <= 0) return "none";
        if (!g_bgScanned) ScanBackgrounds();
        if (want > (int)g_bgFiles.size()) return g_bgFiles.empty() ? "no pictures in the backgrounds folder" : "no picture number " + std::to_string(want);
        return g_bgFiles[want - 1] + (img.number == want && img.failed ? " (could not be read)" : "");
    }
    std::string BackgroundName() { return PictureName(g_bgImage, g_layout.bgImage); }

    // Texture coordinates that make a picture fill a box without stretching it ("fill" / crop)
    static void CoverUV(int iw, int ih, float boxW, float boxH, float& u0, float& v0, float& u1, float& v1)
    {
        u0 = 0.f; v0 = 0.f; u1 = 1.f; v1 = 1.f;
        if (iw <= 0 || ih <= 0 || boxW <= 0.f || boxH <= 0.f) return;
        float boxA = boxW / boxH, picA = (float)iw / (float)ih;
        if (picA > boxA) { float keep = boxA / picA; u0 = (1.f - keep) * 0.5f; u1 = u0 + keep; }
        else             { float keep = picA / boxA; v0 = (1.f - keep) * 0.5f; v1 = v0 + keep; }
    }

    static void PushSprite(std::vector<TVtx>& out, float x, float y, float w, float h, D3DCOLOR c,
                           float u0 = 0.f, float v0 = 0.f, float u1 = 1.f, float v1 = 1.f)
    {
        float x0 = x - 0.5f, y0 = y - 0.5f, x1 = x + w - 0.5f, y1 = y + h - 0.5f;
        TVtx a = { x0, y0, 0.f, 1.f, c, u0, v0 }, b = { x1, y0, 0.f, 1.f, c, u1, v0 };
        TVtx d = { x0, y1, 0.f, 1.f, c, u0, v1 }, e = { x1, y1, 0.f, 1.f, c, u1, v1 };
        out.push_back(a); out.push_back(b); out.push_back(d);
        out.push_back(b); out.push_back(e); out.push_back(d);
    }

    // =================================================================
    //  Particle effects
    //  Positions are 0..1 inside the area they are drawn in, so the same
    //  effect works in the small menu window and on the whole screen.
    //  1 smoke, 2 snow, 3 embers, 4 stars, 5 bubbles, 6 rain, 7 fireflies,
    //  8 confetti, 9 glow orbs, 10 fireworks, 11 flames, 12 matrix rain,
    //  13 warp stars, 14 galaxy, 15 aurora, 16 lightning
    // =================================================================
    const std::vector<std::string> EFFECT_NAMES = { "None", "Smoke", "Snow", "Embers", "Stars", "Bubbles",
                                                    "Rain", "Fireflies", "Confetti", "Glow Orbs", "Fireworks",
                                                    "Flames", "Matrix Rain", "Warp Stars", "Galaxy", "Aurora", "Lightning" };
    constexpr int NUM_EFFECTS = 17;
    constexpr int MAX_PARTS = 260;

    struct Particle { float x, y, vx, vy, size, life, age, seed; bool alive; DWORD rgb; };
    struct EffectState
    {
        Particle parts[MAX_PARTS];
        int   effect = -1;
        DWORD last = 0;
        DWORD nextBurst = 0;                       // fireworks
    };
    static EffectState g_menuFx, g_lobbyFx;

    static float Rand01() { return (float)(rand() % 10000) / 10000.f; }

    static DWORD BrightColor()
    {
        static const DWORD c[] = { 0xFF4D4D, 0xFFB030, 0xFFE640, 0x5CFF5C, 0x40D8FF, 0x6A7BFF, 0xD060FF, 0xFF60B0 };
        return c[rand() % 8];
    }

    static void SpawnParticle(Particle& p, int effect, bool anywhere)
    {
        p.alive = true; p.age = 0.f; p.seed = Rand01() * 6.283f; p.rgb = 0xFFFFFF;
        p.x = Rand01();
        switch (effect)
        {
        case 1:  // smoke: big soft clouds drifting up, growing and fading
            p.y = anywhere ? Rand01() : 1.05f + Rand01() * 0.1f;
            p.vx = (Rand01() - 0.5f) * 0.03f; p.vy = -(0.025f + Rand01() * 0.03f);
            p.size = 0.25f + Rand01() * 0.25f; p.life = 7.f + Rand01() * 5.f; p.rgb = 0xB4B4BE; break;
        case 2:  // snow: small flakes falling with a sway
            p.y = anywhere ? Rand01() : -0.05f;
            p.vx = 0.f; p.vy = 0.04f + Rand01() * 0.05f;
            p.size = 0.012f + Rand01() * 0.018f; p.life = 30.f; p.rgb = 0xF0F6FF; break;
        case 3:  // embers: little glowing sparks rising
            p.y = anywhere ? Rand01() : 1.02f;
            p.vx = (Rand01() - 0.5f) * 0.05f; p.vy = -(0.06f + Rand01() * 0.08f);
            p.size = 0.008f + Rand01() * 0.014f; p.life = 4.f + Rand01() * 4.f; break;
        case 4:  // stars: twinkling dots that stay in place
            p.y = Rand01(); p.vx = 0.f; p.vy = 0.f;
            p.size = 0.01f + Rand01() * 0.02f; p.life = 2.f + Rand01() * 4.f; break;
        case 5:  // bubbles: floating up and wobbling
            p.y = anywhere ? Rand01() : 1.05f;
            p.vx = 0.f; p.vy = -(0.03f + Rand01() * 0.05f);
            p.size = 0.02f + Rand01() * 0.04f; p.life = 30.f; p.rgb = 0xC8E6FF; break;
        case 6:  // rain: fast thin streaks, a little slanted
            p.y = anywhere ? Rand01() : -0.1f;
            p.vx = 0.08f; p.vy = 1.1f + Rand01() * 0.6f;
            p.size = 0.03f + Rand01() * 0.03f; p.life = 5.f; p.rgb = 0xA8C8F0; break;
        case 7:  // fireflies: wander around, glow on and off
            p.y = Rand01(); p.vx = 0.f; p.vy = 0.f;
            p.size = 0.012f + Rand01() * 0.012f; p.life = 6.f + Rand01() * 6.f; p.rgb = 0xC8FF50; break;
        case 8:  // confetti: colourful bits falling and flipping
            p.y = anywhere ? Rand01() : -0.05f;
            p.vx = (Rand01() - 0.5f) * 0.06f; p.vy = 0.07f + Rand01() * 0.08f;
            p.size = 0.012f + Rand01() * 0.012f; p.life = 30.f; p.rgb = BrightColor(); break;
        case 9:  // glow orbs: a few big soft lights drifting slowly
            p.y = Rand01();
            p.vx = (Rand01() - 0.5f) * 0.04f; p.vy = (Rand01() - 0.5f) * 0.04f;
            p.size = 0.35f + Rand01() * 0.35f; p.life = 12.f + Rand01() * 10.f; p.rgb = BrightColor(); break;
        case 11: // flames: rise from the bottom edge, white-yellow -> orange -> red, flickering
            p.y = 1.0f + Rand01() * 0.06f;
            p.vx = (Rand01() - 0.5f) * 0.08f; p.vy = -(0.22f + Rand01() * 0.30f);
            p.size = 0.07f + Rand01() * 0.09f; p.life = 0.7f + Rand01() * 0.9f; break;
        case 12: // matrix rain: green streaks in fixed columns
            p.x = (float)(rand() % 48) / 48.f + 0.01f;
            p.y = anywhere ? Rand01() : -0.15f;
            p.vx = 0.f; p.vy = 0.30f + Rand01() * 0.55f;
            p.size = 0.02f + Rand01() * 0.012f; p.life = 8.f; p.rgb = 0x40FF70; break;
        case 13: // warp stars: fly out from the middle, faster and faster
        {
            float ang = Rand01() * 6.283f, sp = 0.03f + Rand01() * 0.07f;
            p.x = 0.5f + cosf(ang) * 0.01f; p.y = 0.5f + sinf(ang) * 0.01f;
            p.vx = cosf(ang) * sp; p.vy = sinf(ang) * sp;
            p.size = 0.004f + Rand01() * 0.006f; p.life = 6.f; p.rgb = (rand() % 4 == 0) ? 0xA0C8FF : 0xFFFFFF; break;
        }
        case 14: // galaxy: dots circling the middle (vx = distance from the middle, vy = turning speed)
            p.vx = 0.04f + Rand01() * Rand01() * 0.5f; p.vy = 0.25f / (0.15f + p.vx) * 0.25f;
            p.size = 0.006f + Rand01() * 0.012f; p.life = 1000.f;
            p.rgb = (rand() % 3 == 0) ? 0xA0B8FF : ((rand() % 3 == 0) ? 0xFFD0A0 : 0xFFFFFF); break;
        case 15: // aurora: wide soft bands of light waving in the upper half
        {
            static const DWORD band[] = { 0x40FF90, 0x30E0C0, 0x50A0FF, 0xA060FF, 0x60FFB0 };
            p.y = 0.15f + Rand01() * 0.4f;
            p.vx = (Rand01() - 0.5f) * 0.03f; p.vy = 0.f;
            p.size = 0.25f + Rand01() * 0.2f; p.life = 8.f + Rand01() * 8.f; p.rgb = band[rand() % 5]; break;
        }
        default: // fireworks / lightning: made in bursts (see UpdateEffect), not one by one
            p.alive = false; break;
        }
        if (anywhere && effect != 4 && effect != 7 && effect != 11 && effect != 14) p.age = Rand01() * p.life * 0.6f;
        if (anywhere && effect == 11) { p.age = Rand01() * p.life; p.y += p.vy * p.age; }
    }

    // Move the particles of `st` and add them as sprites (blob texture) to `out`, inside (x, y, w, h)
    static void UpdateEffect(EffectState& st, int effect, int amountPct, float x, float y, float w, float h, std::vector<TVtx>& out)
    {
        DWORD now = GetTickCount();
        float dt = st.last ? (float)(now - st.last) / 1000.f : 0.f;
        if (dt > 0.1f) dt = 0.1f;                                  // after a pause: no big jumps
        st.last = now;
        if (effect <= 0 || effect >= NUM_EFFECTS) { st.effect = -1; return; }

        amountPct = amountPct < 10 ? 10 : amountPct > 300 ? 300 : amountPct;
        static const int BASE[NUM_EFFECTS] = { 0, 26, 70, 55, 60, 30, 90, 30, 70, 7, 0, 120, 60, 90, 130, 9, 0 };
        int wanted = BASE[effect] * amountPct / 100;
        const bool bursts = effect == 10 || effect == 16;          // made in bursts, not one by one
        if (bursts) wanted = MAX_PARTS;                            // all places usable for bursts
        if (wanted > MAX_PARTS) wanted = MAX_PARTS;
        if (wanted < 1) wanted = 1;

        if (st.effect != effect)                                   // new effect: start with the area already filled
        {
            st.effect = effect; st.nextBurst = 0;
            for (int i = 0; i < MAX_PARTS; ++i) { st.parts[i].alive = false; if (i < wanted) SpawnParticle(st.parts[i], effect, true); }
        }

        // fireworks: every now and then a burst of sparks somewhere in the upper part
        if (effect == 10 && (int)(now - st.nextBurst) >= 0)
        {
            int count = 30 * amountPct / 100 + 10;
            float bx = 0.15f + Rand01() * 0.7f, by = 0.15f + Rand01() * 0.4f;
            DWORD colour = BrightColor();
            for (int i = 0; i < MAX_PARTS && count > 0; ++i)
            {
                Particle& p = st.parts[i];
                if (p.alive) continue;
                float ang = Rand01() * 6.283f, speed = 0.12f + Rand01() * 0.22f;
                p.alive = true; p.age = 0.f; p.seed = Rand01() * 6.283f;
                p.x = bx; p.y = by; p.vx = cosf(ang) * speed; p.vy = sinf(ang) * speed * (w / (h > 1.f ? h : 1.f));
                p.size = 0.01f + Rand01() * 0.01f; p.life = 1.1f + Rand01() * 0.8f; p.rgb = colour;
                --count;
            }
            st.nextBurst = now + 700 + (DWORD)(rand() % 900) * 100 / (DWORD)amountPct;
        }

        // lightning: now and then a jagged bolt from the top, with a short flash
        if (effect == 16 && (int)(now - st.nextBurst) >= 0)
        {
            float bx = 0.1f + Rand01() * 0.8f, by = 0.f, endY = 0.55f + Rand01() * 0.45f;
            float fork = 0.25f + Rand01() * 0.4f, fx = 0.f, fy = 0.f; bool forking = false;
            int placed = 0;
            for (int i = 0; i < MAX_PARTS && by < endY; ++i)
            {
                Particle& p = st.parts[i];
                if (p.alive) continue;
                p.alive = true; p.age = 0.f; p.seed = 0.f; p.vx = 0.f; p.vy = 0.f;
                p.x = bx; p.y = by; p.size = 0.016f; p.life = 0.22f + Rand01() * 0.12f; p.rgb = 0xD8E4FF;
                by += 0.012f; bx += (Rand01() - 0.5f) * 0.03f;
                if (!forking && by > fork) { forking = true; fx = bx; fy = by; }
                ++placed;
            }
            if (forking)                                           // a shorter side branch
                for (int i = 0, n = 0; i < MAX_PARTS && n < 18; ++i)
                {
                    Particle& p = st.parts[i];
                    if (p.alive) continue;
                    p.alive = true; p.age = 0.f; p.seed = 0.f; p.vx = 0.f; p.vy = 0.f;
                    p.x = fx; p.y = fy; p.size = 0.011f; p.life = 0.18f + Rand01() * 0.1f; p.rgb = 0xD8E4FF;
                    fy += 0.011f; fx += 0.012f + (Rand01() - 0.5f) * 0.025f; ++n;
                }
            for (int i = 0; i < MAX_PARTS; ++i)                    // the flash: one huge pale blob
            {
                Particle& p = st.parts[i];
                if (p.alive) continue;
                p.alive = true; p.age = 0.f; p.seed = 1.f; p.vx = 0.f; p.vy = 0.f;
                p.x = 0.5f; p.y = 0.4f; p.size = 2.2f; p.life = 0.25f; p.rgb = 0xC8D8FF;
                break;
            }
            (void)placed;
            st.nextBurst = now + (1200 + (DWORD)(rand() % 3000)) * 100 / (DWORD)amountPct;
        }

        float t = (float)(now % 100000) / 1000.f;
        D3DCOLOR accent = g_accent & 0x00FFFFFF;
        for (int i = 0; i < MAX_PARTS; ++i)
        {
            Particle& p = st.parts[i];
            if (!bursts)
            {
                if (!p.alive) { if (i < wanted) SpawnParticle(p, effect, false); else continue; }
                if (i >= wanted) { p.alive = false; continue; }
            }
            else if (!p.alive) continue;

            p.age += dt;
            float sway = 0.f;
            if (effect == 2) sway = sinf(t * 1.3f + p.seed) * 0.02f;
            if (effect == 5) sway = sinf(t * 2.0f + p.seed) * 0.015f;
            if (effect == 8) sway = sinf(t * 2.5f + p.seed) * 0.02f;
            if (effect == 7)                                       // fireflies change direction smoothly
            {
                p.vx = sinf(t * 0.7f + p.seed * 3.f) * 0.04f;
                p.vy = cosf(t * 0.9f + p.seed * 5.f) * 0.04f;
            }
            if (effect == 9)                                       // orbs bounce off the edges
            {
                if (p.x < 0.f && p.vx < 0.f) p.vx = -p.vx;
                if (p.x > 1.f && p.vx > 0.f) p.vx = -p.vx;
                if (p.y < 0.f && p.vy < 0.f) p.vy = -p.vy;
                if (p.y > 1.f && p.vy > 0.f) p.vy = -p.vy;
            }
            if (effect == 10) { p.vy += 0.18f * dt; p.vx *= (1.f - 0.8f * dt); }   // gravity + air
            if (effect == 11) sway = sinf(t * 6.f + p.seed) * 0.012f;              // flames flicker sideways
            if (effect == 13) { p.vx *= 1.f + 1.6f * dt; p.vy *= 1.f + 1.6f * dt; } // warp: speeding up
            if (effect == 15) sway = sinf(t * 0.5f + p.seed) * 0.05f;
            if (effect == 14)                                      // galaxy: placed on its circle, not moved
            {
                float ang = p.seed + t * p.vy;
                float ratio = h > 1.f ? w / h : 1.f;               // keep the circle round in a wide area
                p.x = 0.5f + cosf(ang) * p.vx / (ratio > 1.f ? ratio : 1.f);
                p.y = 0.5f + sinf(ang) * p.vx * (ratio < 1.f ? ratio : 1.f) * 0.9f;
            }
            else
            {
                p.x += (p.vx + sway * 0.5f) * dt;
                p.y += p.vy * dt;
            }
            bool gone = p.y < -0.3f || p.y > 1.3f || p.x < -0.3f || p.x > 1.3f;
            if (p.age >= p.life || gone)
            {
                if (bursts) p.alive = false; else SpawnParticle(p, effect, false);
                continue;
            }

            float k = p.age / p.life;                              // 0 .. 1 through its life
            float alpha = 1.f, size = p.size, sx = 1.f, sy = 1.f;
            DWORD rgb = p.rgb;
            bool core = false;
            switch (effect)
            {
            case 1: alpha = sinf(k * 3.14159f) * 0.22f; size *= 1.f + k * 1.2f; break;
            case 2: alpha = 0.85f; break;
            case 3: alpha = (1.f - k) * 0.95f; rgb = (0xFFu << 16) | ((DWORD)(160 - 120 * k) << 8) | 0x20; size *= 1.f - k * 0.5f; core = true; break;
            case 4: alpha = (0.5f + 0.5f * sinf(t * 3.f + p.seed * 4.f)) * sinf(k * 3.14159f);
                    rgb = (i % 3 == 0) ? accent : 0xFFFFFF; core = true; break;
            case 5: alpha = 0.35f; break;
            case 6: alpha = 0.45f; sx = 0.12f; sy = 2.5f; break;   // long thin streak
            case 7: alpha = (0.55f + 0.45f * sinf(t * 2.2f + p.seed * 7.f)) * sinf(k * 3.14159f); core = true; break;
            case 8: alpha = 0.95f; sx = 0.25f + 0.75f * fabsf(cosf(t * 4.f + p.seed * 3.f)); break;   // flipping
            case 9: alpha = sinf(k * 3.14159f) * 0.16f; break;
            case 10: alpha = (1.f - k) * (1.f - k); core = true; break;   // fireworks fade fast
            case 11:                                               // flames: hot core colour cooling down as it rises
            {
                float heat = 1.f - k;
                int r = 255, g = (int)(60 + 180 * heat * heat), b = (int)(20 + 120 * heat * heat * heat);
                rgb = ((DWORD)r << 16) | ((DWORD)g << 8) | (DWORD)b;
                alpha = (k < 0.15f ? k / 0.15f : heat) * 0.55f;
                size *= 0.6f + 0.8f * heat; sy = 1.5f; break;
            }
            case 12: alpha = 0.75f; sx = 0.35f; sy = 4.5f; core = true; break;      // long green streak, bright head
            case 13:                                               // warp: grows and brightens on its way out
            {
                float dx = p.x - 0.5f, dy = p.y - 0.5f, d = sqrtf(dx * dx + dy * dy);
                alpha = d * 3.f; if (alpha > 1.f) alpha = 1.f;
                size *= 1.f + d * 6.f; break;
            }
            case 14: alpha = 0.35f + 0.55f * (0.5f + 0.5f * sinf(t * 1.5f + p.seed * 9.f)); if (p.vx < 0.1f) size *= 1.6f; break;
            case 15: alpha = sinf(k * 3.14159f) * (0.10f + 0.05f * sinf(t * 0.8f + p.seed * 3.f)); sx = 3.0f; sy = 0.7f; break;
            default:                                               // lightning: bolt pieces + the flash (seed 1)
                alpha = (1.f - k) * (p.seed > 0.5f ? 0.10f : 1.f); core = p.seed < 0.5f; break;
            }
            if (alpha < 0.01f) continue;
            float px = x + (p.x + sway) * w, py = y + p.y * h;
            float sz = size * h;                                   // size relative to the area's height
            float szx = sz * sx, szy = sz * sy;
            D3DCOLOR c = ((DWORD)(alpha * 255.f) << 24) | (rgb & 0x00FFFFFF);
            PushSprite(out, px - szx * 0.5f, py - szy * 0.5f, szx, szy, c);
            if (core)                                              // a bright little centre
                PushSprite(out, px - szx * 0.2f, py - szy * 0.2f, szx * 0.4f, szy * 0.4f,
                           ((DWORD)(alpha * 255.f) << 24) | 0x00FFFFFF);
        }
    }
    static void DrawEffect(float mx, float my, float mw, float mh)
    {
        UpdateEffect(g_menuFx, g_layout.effect, g_layout.effectAmount, mx, my, mw, mh, g_menuBlobVerts);
    }

    // =================================================================
    //  The GAME's main menu (before a match): own picture + effects
    //
    //  The game's menu background is a video. It is drawn first, the
    //  buttons after it. We catch the moment the video is drawn (in the
    //  draw hook): a draw of 2 triangles whose first texture is a big
    //  one-channel picture (videos are stored as brightness + colour
    //  planes), outside of a match. Instead of the video - or right after
    //  it - our picture and effect are drawn, so the buttons still come on top.
    // =================================================================
    static BgImage g_lobbyImage;
    static void ResetLobbyImage()
    {
        FreeImage(g_lobbyImage);
        g_lobbyImage.number = 0; g_lobbyImage.failed = false;
    }
    static EffectState* g_lobbyState = &g_lobbyFx;
    static std::function<bool()> g_inMatch;
    static unsigned g_lobbyFrame = 0xFFFFFFFF;
    static int  g_lobbyLog = 0;                    // > 0: log that many draws (Debug > Log Main Menu Draws)
    static bool g_lobbyFoundLogged = false, g_smokeLogged = false;
    static std::vector<TVtx> g_lobbyVerts;

    void SetInMatchCheck(std::function<bool()> inMatch) { g_inMatch = inMatch; }
    std::string LobbyPictureName() { return PictureName(g_lobbyImage, g_layout.lobbyImage); }
    void LogMainMenuDraws() { g_lobbyLog = 40; Log::Write("[LOBBY] logging the next 40 draws outside a match"); }

#ifdef _WIN32
    static bool TextureInfo(IDirect3DDevice9* dev, DWORD stage, D3DSURFACE_DESC& d)
    {
        IDirect3DBaseTexture9* bt = nullptr;
        if (FAILED(dev->GetTexture(stage, &bt)) || !bt) return false;
        bool ok = false;
        if (bt->GetType() == D3DRTYPE_TEXTURE)
            ok = SUCCEEDED(((IDirect3DTexture9*)bt)->GetLevelDesc(0, &d));
        bt->Release();
        return ok;
    }
#endif

    // Is this draw the game's menu video? 0 = no, 1 = yes - draw it and then call LobbyDraw,
    // 2 = yes - do NOT draw it (our picture replaces it), then call LobbyDraw,
    // 3 = the game's smoke over the video - just leave it out.
    int LobbyCheck(IDirect3DDevice9* dev, UINT primCount, const char* how)
    {
#ifdef _WIN32
        bool wantPicture = g_layout.lobbyImage > 0, wantEffect = g_layout.lobbyEffect > 0;
        if ((!wantPicture && !wantEffect && g_lobbyLog <= 0) || g_unload) return 0;
        if (g_inMatch && g_inMatch()) return 0;                       // only the game's menus

        D3DSURFACE_DESC t0{};
        bool has0 = TextureInfo(dev, 0, t0);
        if (g_lobbyLog > 0)
        {
            --g_lobbyLog;
            D3DSURFACE_DESC t1{}, t2{};
            bool has1 = TextureInfo(dev, 1, t1), has2 = TextureInfo(dev, 2, t2);
            Log::Write("[LOBBY] %s: %u triangles | tex0 %s %ux%u fmt %d | tex1 %s %ux%u fmt %d | tex2 %s %ux%u fmt %d",
                       how, primCount, has0 ? "yes" : "no", t0.Width, t0.Height, (int)t0.Format,
                       has1 ? "yes" : "no", t1.Width, t1.Height, (int)t1.Format, has2 ? "yes" : "no", t2.Width, t2.Height, (int)t2.Format);
        }
        if (!wantPicture && !wantEffect) return 0;

        // The game's smoke layer: drawn right after the video, over it - in the log a
        // draw of 4 triangles with a 1024x256 texture. Only hidden while our picture
        // replaces the video (with the video it belongs to the look).
        if (g_layout.lobbyHideSmoke && wantPicture && g_lobbyImage.tex && g_lobbyFrame == FrameNumber() &&
            has0 && t0.Width == 1024 && t0.Height == 256)
        {
            if (!g_smokeLogged) { g_smokeLogged = true; Log::Write("[LOBBY] game menu smoke layer hidden (%u triangles, 1024x256)", primCount); }
            return 3;
        }

        // The video: 2 triangles (one rectangle) with a big colour picture - seen in the
        // log as 1280x720 X8R8G8B8, the 2nd draw of every main menu frame. The game's
        // buttons and text use packed (DXT) or tiny textures, so they never match.
        if (primCount > 2 || !has0 || t0.Width < 640 || t0.Height < 360) return 0;
        if (t0.Format != D3DFMT_X8R8G8B8 && t0.Format != D3DFMT_A8R8G8B8 &&
            t0.Format != D3DFMT_L8 && t0.Format != D3DFMT_A8 && t0.Format != D3DFMT_A8L8) return 0;
        unsigned frame = FrameNumber();
        if (frame == g_lobbyFrame) return 0;                          // once per frame (the other planes of the same video)
        g_lobbyFrame = frame;
        if (!g_lobbyFoundLogged)
        {
            g_lobbyFoundLogged = true;
            Log::Write("[LOBBY] main menu video found (%s): %ux%u format %d", how, t0.Width, t0.Height, (int)t0.Format);
        }
        return (wantPicture && PictureFor(g_lobbyImage, g_layout.lobbyImage)) ? 2 : 1;
#else
        (void)dev; (void)primCount; (void)how;
        return 0;
#endif
    }

    // Our picture (if chosen) + effect over the whole screen, right where the video was
    void LobbyDraw(IDirect3DDevice9* dev)
    {
#ifdef _WIN32
        IDirect3DSurface9* rt = nullptr;
        D3DSURFACE_DESC rd{};
        if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
        rt->GetDesc(&rd);
        rt->Release();
        float sw = (float)rd.Width, sh = (float)rd.Height;
        bool wantEffect = g_layout.lobbyEffect > 0;
        IDirect3DTexture9* pic = g_layout.lobbyImage > 0 ? PictureFor(g_lobbyImage, g_layout.lobbyImage) : nullptr;
        if (!g_blobTex) g_blobTex = MakeBlob(dev);

        IDirect3DStateBlock9* sb = nullptr;
        dev->CreateStateBlock(D3DSBT_ALL, &sb);
        dev->SetPixelShader(nullptr);
        dev->SetVertexShader(nullptr);
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
        dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        dev->SetRenderState(D3DRS_ZENABLE, FALSE);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);
        dev->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
        dev->SetRenderState(D3DRS_LIGHTING, FALSE);
        dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
        dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
        dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
        dev->SetTextureStageState(0, D3DTSS_COLOROP,   D3DTOP_MODULATE);
        dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
        dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP,   D3DTOP_MODULATE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        dev->SetTextureStageState(1, D3DTSS_COLOROP,   D3DTOP_DISABLE);
        dev->SetTextureStageState(1, D3DTSS_ALPHAOP,   D3DTOP_DISABLE);
        dev->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        dev->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        dev->SetSamplerState(0, D3DSAMP_ADDRESSU,  D3DTADDRESS_CLAMP);
        dev->SetSamplerState(0, D3DSAMP_ADDRESSV,  D3DTADDRESS_CLAMP);
        dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);

        if (pic)
        {
            float u0, v0, u1, v1;
            CoverUV(g_lobbyImage.w, g_lobbyImage.h, sw, sh, u0, v0, u1, v1);
            g_lobbyVerts.clear();
            PushSprite(g_lobbyVerts, 0.f, 0.f, sw, sh, 0xFFFFFFFF, u0, v0, u1, v1);
            dev->SetTexture(0, pic);
            dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, g_lobbyVerts.data(), sizeof(TVtx));
            int dark = g_layout.lobbyDarken < 0 ? 0 : g_layout.lobbyDarken > 100 ? 100 : g_layout.lobbyDarken;
            if (dark > 0)                                             // darken: a black see-through layer
            {
                g_lobbyVerts.clear();
                PushSprite(g_lobbyVerts, 0.f, 0.f, sw, sh, D3DCOLOR_ARGB(dark * 255 / 100, 0, 0, 0));
                dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);    // colour + alpha from the vertex only
                dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG2);
                dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, g_lobbyVerts.data(), sizeof(TVtx));
                dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
                dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
            }
        }
        if (wantEffect && g_blobTex)
        {
            g_lobbyVerts.clear();
            UpdateEffect(*g_lobbyState, g_layout.lobbyEffect, g_layout.lobbyEffectAmount, 0.f, 0.f, sw, sh, g_lobbyVerts);
            if (!g_lobbyVerts.empty())
            {
                dev->SetTexture(0, g_blobTex);
                dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)(g_lobbyVerts.size() / 3), g_lobbyVerts.data(), sizeof(TVtx));
            }
        }
        dev->SetTexture(0, nullptr);
        if (sb) { sb->Apply(); sb->Release(); }
#else
        (void)dev;
#endif
    }

    // Rainbow: the menu colour slowly runs through all colours
    static void RainbowTick()
    {
        if (!g_layout.rainbow) return;
        float h = (float)(GetTickCount() % 8000) / 8000.f * 6.f;   // hue 0..6
        float f = h - floorf(h);
        int i = (int)h % 6;
        float r = 0, g = 0, b = 0;
        switch (i)
        {
        case 0: r = 1; g = f; break;      case 1: r = 1 - f; g = 1; break;
        case 2: g = 1; b = f; break;      case 3: g = 1 - f; b = 1; break;
        case 4: r = f; b = 1; break;      default: r = 1; b = 1 - f; break;
        }
        g_accent = D3DCOLOR_ARGB(255, (int)(40 + r * 215), (int)(40 + g * 215), (int)(40 + b * 215));
    }

    static float EspPixel()
    {
        int pct = g_layout.espTextPct < 50 ? 50 : g_layout.espTextPct > 300 ? 300 : g_layout.espTextPct;
        return PS * (float)pct / 100.f;
    }
    static bool EspFontReady() { return AtlasReady(1, g_layout.espFont, (int)(7.f * EspPixel() * 1.3f + 0.5f)); }

    static void Text(const std::string& s, float x, float y, D3DCOLOR c)
    {
        float ps = EspPixel();
        if (EspFontReady()) AtlasText(1, s, x, y + (7.f * ps - (float)g_atlases[1].cellH) * 0.5f, c);
        else                TextSized(s, x, y, c, ps);
    }
    static float TextW(const std::string& s)
    {
        return EspFontReady() ? AtlasTextW(1, s) : (float)s.size() * 6.f * EspPixel();
    }
    const std::vector<std::string> FONT_NAMES = { "Pixel (built-in)", "Consolas", "Arial", "Verdana", "Tahoma", "Impact", "Comic Sans" };

    static bool Selectable(const Item& it)
    {
        return it.type != Type::Section && it.type != Type::Info;
    }

    static void MoveSelection(Page& pg, int dir)
    {
        int n = (int)pg.items.size();
        for (int tries = 0; tries < n; ++tries)
        {
            pg.sel = (pg.sel + dir + n) % n;
            if (Selectable(pg.items[pg.sel])) return;
        }
    }

    // "Weapons > Unlimited Clip" - used in the log so same-named options are clear
    static std::string Path(const Item& it)
    {
        if (g_page == 0) return it.label;
        return g_pages[g_page].title + " > " + it.label;
    }

    // ---- Saving settings ----
    static std::string SettingsPath()
    {
        std::string p = Log::g_path;                // ...\mw3menu_log.txt
        size_t slash = p.find_last_of('\\');
        p = (slash == std::string::npos) ? std::string() : p.substr(0, slash + 1);
        return p + "mw3menu_settings.txt";
    }

    // "ESP > Colors > Enemies" - the option's place in the menu, used as its name in the file
    static std::string KeyOf(int page, const Item& it)
    {
        std::string key = it.label;
        for (int p = page, guard = 0; p > 0 && guard < 8; p = g_pages[p].parent, ++guard)
            key = g_pages[p].title + " > " + key;
        return key;
    }

    static bool Saveable(const Item& it)
    {
        if (it.type == Type::Number && it.live) return false;      // shows the game's value - nothing to save
        return it.type == Type::Toggle || it.type == Type::List || it.type == Type::Number;
    }

    bool SaveSettingsTo(const std::string& path)
    {
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "w") != 0 || !f) { Log::Write("Settings: could not write %s", path.c_str()); return false; }
        fprintf(f, "# mw3menu settings - one option per line, name=value\n");
        int n = 0;
        for (int p = 0; p < (int)g_pages.size(); ++p)
            for (const Item& it : g_pages[p].items)
            {
                if (!Saveable(it)) continue;
                int v = it.type == Type::Toggle ? (it.bound ? (*it.bound ? 1 : 0) : (it.on ? 1 : 0))
                      : it.type == Type::List   ? it.index : it.value;
                fprintf(f, "%s=%d\n", KeyOf(p, it).c_str(), v);
                ++n;
            }
        fclose(f);
        Log::Write("Settings: saved %d options to %s", n, path.c_str());
        return true;
    }
    bool SaveSettings() { return SaveSettingsTo(SettingsPath()); }

    int LoadSettingsFrom(const std::string& path)
    {
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "r") != 0 || !f) return -1;
        std::vector<std::pair<std::string, int>> saved;
        char line[256];
        while (fgets(line, sizeof(line), f))
        {
            if (line[0] == '#') continue;
            char* eq = strrchr(line, '=');
            if (!eq) continue;
            *eq = 0;
            saved.push_back({ line, atoi(eq + 1) });
        }
        fclose(f);

        int applied = 0;
        for (int p = 0; p < (int)g_pages.size(); ++p)
            for (Item& it : g_pages[p].items)
            {
                if (!Saveable(it)) continue;
                std::string key = KeyOf(p, it);
                const std::pair<std::string, int>* hit = nullptr;
                for (auto& kv : saved) if (kv.first == key) { hit = &kv; break; }
                if (!hit) continue;                      // new option: keeps its default
                int v = hit->second;
                if (it.type == Type::Toggle)
                {
                    bool want = v != 0, now = it.bound ? *it.bound : it.on;
                    if (it.bound) *it.bound = want;
                    it.on = want;
                    if (want != now)
                    {
                        if (want && it.onEnable)   it.onEnable();
                        if (!want && it.onDisable) it.onDisable();
                    }
                }
                else if (it.type == Type::List)
                {
                    if (it.choices.empty()) continue;
                    if (v < 0) v = 0;
                    if (v >= (int)it.choices.size()) v = (int)it.choices.size() - 1;
                    it.index = v;
                    if (it.onChange) it.onChange(v);
                }
                else
                {
                    if (v < it.minV) v = it.minV;
                    if (v > it.maxV) v = it.maxV;
                    it.value = v;
                    if (it.onChange) it.onChange(v);
                }
                ++applied;
            }
        Log::Write("Settings: restored %d of %d saved options from %s", applied, (int)saved.size(), path.c_str());
        return applied;
    }
    int LoadSettings() { return LoadSettingsFrom(SettingsPath()); }

    // =================================================================
    //  Profiles: several settings files in the "profiles" folder next to
    //  the DLL, one per profile (profiles\\Rage.txt ...). Same format as
    //  the settings file. The name of the profile to load when the menu
    //  starts is kept in mw3menu_startup.txt.
    // =================================================================
    static std::string BaseFolder()
    {
        std::string p = Log::g_path;
        size_t slash = p.find_last_of('\\');
        return (slash == std::string::npos) ? std::string() : p.substr(0, slash + 1);
    }
    static std::string g_activeProfile;

    static std::string CleanName(const std::string& name)
    {
        std::string out;
        for (char c : name)
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_') out += c;
        while (!out.empty() && out.back() == ' ') out.pop_back();
        if (out.size() > 40) out.resize(40);
        return out;
    }
    static std::string ProfilePath(const std::string& name) { return BaseFolder() + "profiles\\" + CleanName(name) + ".txt"; }

    std::vector<std::string> ProfileNames()
    {
        std::vector<std::string> names;
#ifdef _WIN32
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA((BaseFolder() + "profiles\\*.txt").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE)
        {
            do
            {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                std::string n = fd.cFileName;
                if (n.size() > 4) names.push_back(n.substr(0, n.size() - 4));
            } while (FindNextFileA(h, &fd) && names.size() < 64);
            FindClose(h);
        }
        for (size_t i = 1; i < names.size(); ++i)                    // sort by name
            for (size_t j = i; j > 0 && _stricmp(names[j].c_str(), names[j - 1].c_str()) < 0; --j) names[j].swap(names[j - 1]);
#endif
        return names;
    }

    bool SaveProfile(const std::string& name)
    {
        if (CleanName(name).empty()) { Log::Write("Profiles: no name given"); return false; }
#ifdef _WIN32
        CreateDirectoryA((BaseFolder() + "profiles").c_str(), nullptr);
#endif
        if (!SaveSettingsTo(ProfilePath(name))) return false;
        g_activeProfile = CleanName(name);
        return true;
    }
    int LoadProfile(const std::string& name)
    {
        int n = LoadSettingsFrom(ProfilePath(name));
        if (n >= 0) g_activeProfile = CleanName(name);
        else Log::Write("Profiles: \"%s\" not found", name.c_str());
        return n;
    }
    bool DeleteProfile(const std::string& name)
    {
        if (CleanName(name).empty()) return false;
        bool ok = remove(ProfilePath(name).c_str()) == 0;
        Log::Write(ok ? "Profiles: \"%s\" deleted" : "Profiles: could not delete \"%s\"", name.c_str());
        if (ok && g_activeProfile == CleanName(name)) g_activeProfile.clear();
        return ok;
    }
    bool ProfileExists(const std::string& name)
    {
        FILE* f = nullptr;
        if (CleanName(name).empty() || fopen_s(&f, ProfilePath(name).c_str(), "r") != 0 || !f) return false;
        fclose(f);
        return true;
    }
    std::string ActiveProfile() { return g_activeProfile; }

    std::string StartupProfile()
    {
        FILE* f = nullptr;
        if (fopen_s(&f, (BaseFolder() + "mw3menu_startup.txt").c_str(), "r") != 0 || !f) return std::string();
        char line[128] = "";
        if (!fgets(line, sizeof(line), f)) line[0] = 0;
        fclose(f);
        return CleanName(line);
    }
    void SetStartupProfile(const std::string& name)
    {
        FILE* f = nullptr;
        if (fopen_s(&f, (BaseFolder() + "mw3menu_startup.txt").c_str(), "w") != 0 || !f) return;
        fprintf(f, "%s\n", CleanName(name).c_str());
        fclose(f);
        Log::Write("Profiles: startup profile is now \"%s\"", CleanName(name).c_str());
    }

    // Write a small text file only if it is not there yet (the starter profiles)
    bool WriteProfileIfMissing(const std::string& name, const char* content)
    {
        if (ProfileExists(name)) return false;
#ifdef _WIN32
        CreateDirectoryA((BaseFolder() + "profiles").c_str(), nullptr);
#endif
        FILE* f = nullptr;
        if (fopen_s(&f, ProfilePath(name).c_str(), "w") != 0 || !f) return false;
        fputs(content, f);
        fclose(f);
        return true;
    }

    static void SetNumber(Item& it, int v)
    {
        if (v < it.minV) v = it.minV;
        if (v > it.maxV) v = it.maxV;
        it.value = v;
        Log::Write("%s -> %d", Path(it).c_str(), v);
        if (it.onChange) it.onChange(v);
    }

    // what LEFT / RIGHT / ENTER do on the selected option (keyboard and mouse)
    static void Act(Page& pg, bool left, bool right, bool enter)
    {
        if (pg.items.empty()) return;
        Item& cur = pg.items[pg.sel];
        switch (cur.type)
        {
        case Type::Submenu:
            if (enter || right)
            {
                g_page = cur.child;
                Page& np = g_pages[g_page];
                if (!np.items.empty() && !Selectable(np.items[np.sel])) MoveSelection(np, +1);
            }
            break;

        case Type::Toggle:
            if (enter || left || right)
            {
                if (cur.bound) { *cur.bound = !*cur.bound; cur.on = *cur.bound; }
                else cur.on = !cur.on;
                Log::Write("%s -> %s", Path(cur).c_str(), cur.on ? "ON" : "OFF");
                if (cur.on  && cur.onEnable)  cur.onEnable();
                if (!cur.on && cur.onDisable) cur.onDisable();
            }
            break;

        case Type::List:
        case Type::Picker:
            if ((left || right) && !cur.choices.empty())
            {
                int n = (int)cur.choices.size();
                cur.index = (cur.index + (right ? 1 : -1) + n) % n;
                if (cur.type == Type::List)
                {
                    Log::Write("%s -> %s", Path(cur).c_str(), cur.choices[cur.index].c_str());
                    if (cur.onChange) cur.onChange(cur.index);
                }
            }
            if (enter && cur.type == Type::Picker && !cur.choices.empty())
            {
                Log::Write("%s: apply %s", Path(cur).c_str(), cur.choices[cur.index].c_str());
                if (cur.onChange) cur.onChange(cur.index);
            }
            break;

        case Type::Number:
            if (cur.live) cur.value = cur.live();                  // step from what the game has right now
            if (left || right)
            {
                long long v = (long long)cur.value + (left ? -(long long)cur.step : (long long)cur.step);
                if (v >  2147483647LL) v =  2147483647LL;          // no wrap-around at the ends of the 32-bit range
                if (v < -2147483648LL) v = -2147483648LL;
                SetNumber(cur, (int)v);
            }
            if (enter) { g_editing = true; g_editBuf.clear(); }
            break;

        case Type::Text:
            if (enter) { g_editing = true; g_editBuf = cur.text ? *cur.text : std::string(); }
            break;

        case Type::Action:
            if (enter)
            {
                Log::Write("%s pressed", Path(cur).c_str());
                if (cur.onPress) cur.onPress();
            }
            break;

        default: break;
        }
    }

    static void HandleInput()
    {
        Page& pg = g_pages[g_page];
        if (pg.items.empty())
        {
            if (Pressed(VK_BACK) && pg.parent >= 0) g_page = pg.parent;
            return;
        }
        if (!Selectable(pg.items[pg.sel])) MoveSelection(pg, +1);

        // ---- Typing a text (profile names): letters, digits, space, - and _ ----
        if (g_editing && pg.items[pg.sel].type == Type::Text)
        {
            Item& it = pg.items[pg.sel];
            bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            auto add = [&it](char c) { if ((int)g_editBuf.size() < it.maxLen) g_editBuf += c; };
            for (int k = 'A'; k <= 'Z'; ++k) if (Pressed(k)) add((char)(shift ? k : k + 32));
            for (int d = 0; d <= 9; ++d) if ((Pressed('0' + d) && !shift) || Pressed(VK_NUMPAD0 + d)) add((char)('0' + d));
            if (Pressed(VK_SPACE)) add(' ');
            if (Pressed(VK_OEM_MINUS) || Pressed(VK_SUBTRACT)) add(shift ? '_' : '-');
            if (Pressed(VK_BACK))
            {
                if (g_editBuf.empty()) g_editing = false;      // cancel
                else g_editBuf.pop_back();
            }
            if (Pressed(VK_RETURN))
            {
                while (!g_editBuf.empty() && g_editBuf.back() == ' ') g_editBuf.pop_back();
                if (it.text && !g_editBuf.empty()) { *it.text = g_editBuf; Log::Write("%s -> \"%s\"", Path(it).c_str(), g_editBuf.c_str()); }
                g_editing = false;
            }
            return;   // everything else is ignored while typing
        }

        // ---- Typing a number ----
        if (g_editing)
        {
            Item& it = pg.items[pg.sel];
            for (int d = 0; d <= 9; ++d)
                if ((Pressed('0' + d) || Pressed(VK_NUMPAD0 + d)) &&
                    g_editBuf.size() < (g_editBuf.size() && g_editBuf[0] == '-' ? 11u : 10u))
                    g_editBuf += char('0' + d);
            // minus key: switch the sign (for negative numbers)
            if (Pressed(VK_OEM_MINUS) || Pressed(VK_SUBTRACT))
            {
                if (!g_editBuf.empty() && g_editBuf[0] == '-') g_editBuf.erase(0, 1);
                else g_editBuf.insert(0, "-");
            }

            if (Pressed(VK_BACK))
            {
                if (g_editBuf.empty()) g_editing = false;      // cancel
                else g_editBuf.pop_back();
            }
            if (Pressed(VK_RETURN))
            {
                if (!g_editBuf.empty() && g_editBuf != "-")
                {
                    // whole 32-bit range: anything bigger is cut to the largest / smallest number
                    long long v = _strtoi64(g_editBuf.c_str(), nullptr, 10);
                    if (v >  2147483647LL) v =  2147483647LL;
                    if (v < -2147483648LL) v = -2147483648LL;
                    SetNumber(it, (int)v);
                }
                g_editing = false;
            }
            return;   // everything else is ignored while typing
        }

        // ---- Back ----
        if (Pressed(VK_BACK) && pg.parent >= 0)
        {
            g_page = pg.parent;
            return;
        }

        if (Pressed(VK_DOWN)) MoveSelection(pg, +1);
        if (Pressed(VK_UP))   MoveSelection(pg, -1);

        bool left  = Pressed(VK_LEFT);
        bool right = Pressed(VK_RIGHT);
        bool enter = Pressed(VK_RETURN) || Pressed(VK_NUMPAD5);

        Act(pg, left, right, enter);
    }

    // Run every ON toggle once per frame - on ALL pages, and also while
    // the menu is hidden.
    static std::function<bool()> g_toggleGate;      // false = don't run toggles this frame
    void SetToggleGate(std::function<bool()> gate) { g_toggleGate = gate; }

    bool IsOpen() { return g_open; }
    void CloseMenu() { g_open=false; g_editing=false; }
    static std::vector<std::function<void()>> g_always;
    void AddAlwaysTick(std::function<void()> fn) { g_always.push_back(fn); }

    static void RunToggles()
    {
        for (auto& fn : g_always) fn();                         // also outside a match (music player ...)
        if (g_toggleGate && !g_toggleGate()) return;
        for (auto& pg : g_pages)
            for (auto& it : pg.items)
                if (it.type == Type::Toggle && it.on && it.whileOn)
                    it.whileOn();
    }

    // How many toggles inside a page (and its submenus) are ON -
    // shown next to the submenu name, e.g. "Weapons   2 ON  >"
    static int CountOn(int page)
    {
        int n = 0;
        for (auto& it : g_pages[page].items)
        {
            if (it.type == Type::Toggle && IsOn(it)) ++n;
            if (it.type == Type::Submenu) n += CountOn(it.child);
        }
        return n;
    }

    static std::string Upper(std::string s)
    {
        for (auto& c : s) if (c >= 'a' && c <= 'z') c = char(c - 32);
        return s;
    }

    // =================================================================
    //  Public drawing API - lets options (e.g. ESP) draw on screen.
    //  Everything drawn during a frame is submitted together at the end.
    // =================================================================
    static int g_scrW = 1920, g_scrH = 1080;

    void  DrawRect(float x, float y, float w, float h, D3DCOLOR c) { Rect(x, y, w, h, c); }
    void  DrawOutline(float x, float y, float w, float h, float t, D3DCOLOR c)
    {
        Rect(x, y, w, t, c);           Rect(x, y + h - t, w, t, c);
        Rect(x, y, t, h, c);           Rect(x + w - t, y, t, h, c);
    }
    void  DrawLine(float x1, float y1, float x2, float y2, float t, D3DCOLOR c)
    {
        float dx = x2 - x1, dy = y2 - y1;
        float len = sqrtf(dx * dx + dy * dy);
        if (len < 0.001f) return;
        float nx = -dy / len * t * 0.5f, ny = dx / len * t * 0.5f;   // half-thickness, sideways
        Vtx a{ x1 + nx, y1 + ny, 0.f, 1.f, c };
        Vtx b{ x1 - nx, y1 - ny, 0.f, 1.f, c };
        Vtx d{ x2 + nx, y2 + ny, 0.f, 1.f, c };
        Vtx e{ x2 - nx, y2 - ny, 0.f, 1.f, c };
        g_verts.push_back(a); g_verts.push_back(b); g_verts.push_back(d);
        g_verts.push_back(b); g_verts.push_back(e); g_verts.push_back(d);
    }
    void  DrawTriangle(float x1, float y1, float x2, float y2, float x3, float y3, D3DCOLOR c)
    {
        Vtx a{ x1, y1, 0.f, 1.f, c }, b{ x2, y2, 0.f, 1.f, c }, d{ x3, y3, 0.f, 1.f, c };
        g_verts.push_back(a); g_verts.push_back(b); g_verts.push_back(d);
    }
    void  DrawString(const std::string& s, float x, float y, D3DCOLOR c) { Text(s, x, y, c); }
    void DrawUiString(const std::string& s,float x,float y,D3DCOLOR c,float scale) { TextSized(s,x,y,c,2.f*scale); }
    float TextWidth(const std::string& s) { return TextW(s); }
    int   ScreenWidth()  { return g_scrW; }
    int   ScreenHeight() { return g_scrH; }

    // Size of the surface we are drawing into. MW3 draws its frame into a
    // separate 1280x720-style surface, which can differ from the device's
    // back buffer - so we measure the CURRENT render target.
    static int g_rtW = 0, g_rtH = 0, g_bbW = 0, g_bbH = 0;

    static void SurfaceSize(IDirect3DSurface9* s, int& w, int& h)
    {
        D3DSURFACE_DESC d{};
        if (s && SUCCEEDED(s->GetDesc(&d)) && d.Width && d.Height) { w = (int)d.Width; h = (int)d.Height; }
    }

    static void UpdateScreenSize(IDirect3DDevice9* dev)
    {
        static int frame = 0;
        if ((frame++ % 60) != 0) return;      // once a second is plenty

        int rtW = g_rtW, rtH = g_rtH, bbW = g_bbW, bbH = g_bbH;
        IDirect3DSurface9* s = nullptr;
        if (SUCCEEDED(dev->GetRenderTarget(0, &s)) && s) { SurfaceSize(s, rtW, rtH); s->Release(); }
        s = nullptr;
        if (SUCCEEDED(dev->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &s)) && s) { SurfaceSize(s, bbW, bbH); s->Release(); }

        if (rtW != g_rtW || rtH != g_rtH || bbW != g_bbW || bbH != g_bbH)
            Log::Write("[Menu] drawing area (render target) %d x %d, device back buffer %d x %d",
                       rtW, rtH, bbW, bbH);
        g_rtW = rtW; g_rtH = rtH; g_bbW = bbW; g_bbH = bbH;
        if (g_rtW > 0) { g_scrW = g_rtW; g_scrH = g_rtH; }
        else if (g_bbW > 0) { g_scrW = g_bbW; g_scrH = g_bbH; }
    }

    void RenderTargetSize(int& w, int& h) { w = g_rtW; h = g_rtH; }
    void BackBufferSize(int& w, int& h)   { w = g_bbW; h = g_bbH; }

    // =================================================================
    //  Menu drawing
    // =================================================================
    // where things were drawn last frame - for the mouse
    struct RowHit { int item; float y0, y1, valX0, valX1, barX0, barX1; bool bar; };
    struct HitMap
    {
        bool valid = false; int page = -1;
        float x = 0, y = 0, w = 0, headerH = 0, totalH = 0;
        std::vector<RowHit> rows;
    };
    static HitMap g_hit;

    static void DrawMenu()
    {
        Page& pg = g_pages[g_page];
        g_hit.valid = true; g_hit.page = g_page; g_hit.rows.clear();

        // ---- Size settings (kept inside sensible limits) ----
        auto clampi = [](int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; };
        const int   MAX_VISIBLE = clampi(g_layout.rows, 5, 40);
        const float MPS = 2.f * (float)clampi(g_layout.textPct, 50, 300) / 100.f;     // menu font pixel size
        // Font: 0 = built-in pixel font, otherwise a Windows font of about the same height
        const int   fontPx  = (int)(7.f * MPS * 1.3f + 0.5f);
        const bool  useFont = AtlasReady(0, g_layout.font, fontPx);
        const float fontDy  = useFont ? (7.f * MPS - (float)g_atlases[0].cellH) * 0.5f : 0.f; // centre it on the same line
        auto Text  = [MPS, useFont, fontDy](const std::string& s, float x, float y, D3DCOLOR c)
        {
            if (useFont) AtlasText(0, s, x, y + fontDy, c); else TextSized(s, x, y, c, MPS);
        };
        auto TextW = [MPS, useFont](const std::string& s) { return useFont ? AtlasTextW(0, s) : (float)s.size() * 6.f * MPS; };

        // ---- Scrolling ----
        int count = (int)pg.items.size();
        if (pg.sel < pg.scroll) pg.scroll = pg.sel;
        if (pg.sel >= pg.scroll + MAX_VISIBLE) pg.scroll = pg.sel - MAX_VISIBLE + 1;
        if (pg.sel > 0 && pg.scroll == pg.sel && !Selectable(pg.items[pg.sel - 1]))
            pg.scroll = pg.sel - 1;   // keep the section title above the selection visible
        int visible = count < MAX_VISIBLE ? count : MAX_VISIBLE;
        if (visible < 1) visible = 1;

        // ---- Layout ----
        // keep it on the screen (also after dragging it with the mouse)
        {
            float maxX = (float)g_scrW - 60.f, maxY = (float)g_scrH - 40.f;
            if (g_layout.posX > (int)maxX) g_layout.posX = (int)maxX;
            if (g_layout.posY > (int)maxY) g_layout.posY = (int)maxY;
            if (g_layout.posX < 0) g_layout.posX = 0;
            if (g_layout.posY < 0) g_layout.posY = 0;
        }
        const float MX = (float)g_layout.posX, MY = (float)g_layout.posY;
        const float MW = (float)clampi(g_layout.width, 200, 1200);
        const float PAD = 10.f;
        const float CH  = 7.f * MPS;
        const float LH  = CH + (float)clampi(g_layout.spacing, 0, 40);
        const float HEADER_H = CH + PAD * 2.f;
        const float BODY_H   = visible * LH + 6.f;
        const float FOOTER_H = LH * 2.f + 4.f;
        const float TOTAL_H  = HEADER_H + BODY_H + FOOTER_H;

        const D3DCOLOR BG     = D3DCOLOR_ARGB(clampi(g_layout.bgOpacity, 0, 100) * 255 / 100, 12, 12, 18);
        const D3DCOLOR HDR    = WithAlpha(g_accent, 230);
        const D3DCOLOR SEL    = WithAlpha(g_accent, 150);
        const D3DCOLOR BORDER = g_accent;
        const D3DCOLOR WHITE  = D3DCOLOR_ARGB(255, 255, 255, 255);
        const D3DCOLOR DIM    = D3DCOLOR_ARGB(200, 185, 185, 185);
        const D3DCOLOR GREEN  = D3DCOLOR_ARGB(255,  50, 220,  80);
        const D3DCOLOR RED    = D3DCOLOR_ARGB(255, 220,  60,  60);
        const D3DCOLOR YELLOW = D3DCOLOR_ARGB(255, 255, 210,  60);

        g_hit.x = MX; g_hit.y = MY; g_hit.w = MW; g_hit.headerH = HEADER_H; g_hit.totalH = TOTAL_H;

        // Frame + header
        Rect(MX, MY, MW, TOTAL_H, BG);
        g_menuBgEnd = g_verts.size();                             // picture + effect are drawn right after this
        g_menuClip = { (LONG)MX, (LONG)MY, (LONG)(MX + MW), (LONG)(MY + TOTAL_H) };
        if (IDirect3DTexture9* pic = CurrentBackground())
        {
            // "fill": keep the picture's shape, cut off what sticks out
            float iw = (float)g_bgImage.w, ih = (float)g_bgImage.h;
            float u0 = 0.f, v0 = 0.f, u1 = 1.f, v1 = 1.f;
            if (iw > 0.f && ih > 0.f)
            {
                float boxA = MW / TOTAL_H, picA = iw / ih;
                if (picA > boxA) { float keep = boxA / picA; u0 = (1.f - keep) * 0.5f; u1 = u0 + keep; }
                else             { float keep = picA / boxA; v0 = (1.f - keep) * 0.5f; v1 = v0 + keep; }
            }
            int op = clampi(g_layout.bgImageOpacity, 0, 100);
            PushSprite(g_menuImageVerts, MX, MY, MW, TOTAL_H, D3DCOLOR_ARGB(op * 255 / 100, 255, 255, 255), u0, v0, u1, v1);
            (void)pic;
            int dark = clampi(g_layout.bgImageDarken, 0, 100);                      // keeps the text readable
            if (dark > 0) Rect(MX, MY, MW, TOTAL_H, D3DCOLOR_ARGB(dark * 255 / 100, 0, 0, 0));
        }
        DrawEffect(MX, MY + HEADER_H, MW, TOTAL_H - HEADER_H);
        Rect(MX, MY, MW, HEADER_H, HDR);
        std::string title = (g_page == 0) ? "MW3 Mod Menu  [SURVIVAL]"
                                          : "< " + Upper(pg.title);
        Text(title, MX + PAD, MY + PAD, WHITE);

        // Items
        float y = MY + HEADER_H + 3.f;
        if (count == 0) Text("(empty)", MX + PAD + 10.f, y + (LH - CH) / 2.f, DIM);

        for (int i = pg.scroll; i < pg.scroll + visible && i < count; ++i, y += LH)
        {
            Item& it = pg.items[i];
            float ty = y + (LH - CH) / 2.f;

            g_hit.rows.push_back({ i, y, y + LH, MX + MW, MX + MW - PAD, 0.f, 0.f, false });
            if (it.type == Type::Section)
            {
                Text(it.label, MX + PAD, ty, g_accent);
                float lx = MX + PAD + TextW(it.label) + 8.f;
                Rect(lx, y + LH / 2.f, MX + MW - PAD - lx, 1.f, WithAlpha(g_accent, 120));
                continue;
            }

            bool sel = (i == pg.sel);
            if (sel) Rect(MX + 2.f, y, MW - 4.f, LH, SEL);
            Text(it.label, MX + PAD + 10.f, ty, (sel || it.type == Type::Info) ? WHITE : DIM);

            std::string val; D3DCOLOR vc = WHITE;
            switch (it.type)
            {
            case Type::Info:    val = it.getValue ? it.getValue() : ""; vc = YELLOW; break;
            case Type::Submenu:
            {
                int on = CountOn(it.child);
                val = on ? std::to_string(on) + " ON  >" : ">";
                vc  = on ? GREEN : DIM;
                break;
            }
            case Type::Toggle:  val = IsOn(it) ? "ON" : "OFF"; vc = IsOn(it) ? GREEN : RED; break;
            case Type::List:
            case Type::Picker:  val = "< " + (it.choices.empty() ? std::string("-") : it.choices[it.index]) + " >"; break;
            case Type::Number:
                if (sel && g_editing) { val = "[" + g_editBuf + "_]"; vc = YELLOW; }
                else
                {
                    if (it.live) it.value = it.live();
                    val = "< " + std::to_string(it.value) + " >";
                }
                break;
            case Type::Action:  val = ">>"; vc = DIM; break;
            case Type::Text:
                if (sel && g_editing) { val = "[" + g_editBuf + "_]"; vc = YELLOW; }
                else                  { val = (it.text && !it.text->empty()) ? *it.text : std::string("(empty)"); }
                break;
            default: break;
            }
            if (it.type == Type::Number && it.slider && !(sel && g_editing) && it.maxV > it.minV)
            {
                float bw = MW * 0.2f, bh = 4.f;
                float bx = MX + MW - PAD - TextW(val) - 10.f - bw, by = y + LH / 2.f - bh / 2.f;
                float t = (float)((double)(it.value - it.minV) / (double)(it.maxV - it.minV));
                Rect(bx, by, bw, bh, D3DCOLOR_ARGB(70, 255, 255, 255));
                Rect(bx, by, bw * t, bh, g_accent);
                Rect(bx + bw * t - 1.5f, by - 3.f, 3.f, bh + 6.f, WHITE);
                RowHit& h = g_hit.rows.back(); h.bar = true; h.barX0 = bx; h.barX1 = bx + bw;
            }
            g_hit.rows.back().valX0 = MX + MW - PAD - TextW(val);
            Text(val, MX + MW - PAD - TextW(val), ty, vc);
        }

        // Scroll position
        if (count > visible)
        {
            std::string s = std::to_string(pg.sel + 1) + "/" + std::to_string(count);
            Text(s, MX + MW - PAD - TextW(s), MY + PAD, WHITE);
        }

        // Footer: context help for the selected option
        float fy = MY + HEADER_H + BODY_H;
        Rect(MX + PAD, fy, MW - PAD * 2.f, 1.f, WithAlpha(g_accent, 120));
        const char* hint = "";
        if (count > 0)
        {
            switch (pg.items[pg.sel].type)
            {
            case Type::Submenu: hint = "ENTER = open"; break;
            case Type::Toggle:  hint = "ENTER = on/off"; break;
            case Type::List:    hint = "LEFT/RIGHT = change"; break;
            case Type::Picker:  hint = "L/R=choose  ENTER=apply"; break;
            case Type::Number:  hint = g_editing ? "type 0-9, - = minus  ENTER=apply" : "L/R=+-  ENTER=type"; break;
            case Type::Action:  hint = "ENTER = run"; break;
            case Type::Text:    hint = g_editing ? "type a name  ENTER=ok" : "ENTER = type a name"; break;
            default: break;
            }
        }
        Text(hint, MX + PAD, fy + 6.f, DIM);
        Text(g_page == 0 ? (g_layout.mouse ? "F8/#=Hide  END=Eject  drag title=move" : "F8/#=Hide  END=Eject")
                         : (g_layout.mouse ? "BACKSPACE/RIGHT-CLICK=Back  F8=Hide" : "BACKSPACE=Back  F8=Hide"),
             MX + PAD, fy + 6.f + LH, DIM);

        // Border
        Rect(MX,             MY,                 MW,  2.f,     BORDER);
        Rect(MX,             MY + TOTAL_H - 2.f, MW,  2.f,     BORDER);
        Rect(MX,             MY,                 2.f, TOTAL_H, BORDER);
        Rect(MX + MW - 2.f,  MY,                 2.f, TOTAL_H, BORDER);

    }

    // ---- Textured rectangles (weapon icons) ----
    struct TexQuad { void* tex; TVtx v[6]; };
    static std::vector<TexQuad> g_texQuads;

    void DrawTexture(void* texture, float x, float y, float w, float h, D3DCOLOR color)
    {
        if (!texture || g_texQuads.size() >= 256) return;
        TexQuad q; q.tex = texture;
        // -0.5: Direct3D 9 pixel centres, keeps the image sharp
        float x0 = x - 0.5f, y0 = y - 0.5f, x1 = x + w - 0.5f, y1 = y + h - 0.5f;
        TVtx a = { x0, y0, 0.f, 1.f, color, 0.f, 0.f }, b = { x1, y0, 0.f, 1.f, color, 1.f, 0.f };
        TVtx d = { x0, y1, 0.f, 1.f, color, 0.f, 1.f }, e = { x1, y1, 0.f, 1.f, color, 1.f, 1.f };
        q.v[0] = a; q.v[1] = b; q.v[2] = d; q.v[3] = b; q.v[4] = e; q.v[5] = d;
        g_texQuads.push_back(q);
    }

    // One textured rectangle. Separate + protected: a texture the game has
    // freed in the meantime must not take the game down.
    static bool DrawOneTexture(IDirect3DDevice9* dev, const TexQuad* q)
    {
        __try
        {
            dev->SetTexture(0, (IDirect3DBaseTexture9*)q->tex);
            dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 2, q->v, sizeof(TVtx));
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    static void Submit(IDirect3DDevice9* dev)
    {
        if (g_verts.empty() && g_texQuads.empty() && g_glyphVerts[0].empty() && g_glyphVerts[1].empty()) return;

        // ---- Submit everything in one draw call ----
        IDirect3DStateBlock9* sb = nullptr;
        dev->CreateStateBlock(D3DSBT_ALL, &sb);

        dev->SetPixelShader(nullptr);
        dev->SetVertexShader(nullptr);
        dev->SetTexture(0, nullptr);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE,  TRUE);
        dev->SetRenderState(D3DRS_SRCBLEND,          D3DBLEND_SRCALPHA);
        dev->SetRenderState(D3DRS_DESTBLEND,         D3DBLEND_INVSRCALPHA);
        dev->SetRenderState(D3DRS_BLENDOP,           D3DBLENDOP_ADD);
        dev->SetRenderState(D3DRS_ZENABLE,           FALSE);
        dev->SetRenderState(D3DRS_ZWRITEENABLE,      FALSE);
        dev->SetRenderState(D3DRS_CULLMODE,          D3DCULL_NONE);
        dev->SetRenderState(D3DRS_LIGHTING,          FALSE);
        dev->SetRenderState(D3DRS_FOGENABLE,         FALSE);
        dev->SetRenderState(D3DRS_STENCILENABLE,     FALSE);
        dev->SetRenderState(D3DRS_ALPHATESTENABLE,   FALSE);
        dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        dev->SetRenderState(D3DRS_SRGBWRITEENABLE,   FALSE);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE,  0xF);
        dev->SetTextureStageState(0, D3DTSS_COLOROP,   D3DTOP_SELECTARG2);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP,   D3DTOP_SELECTARG2);
        dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
        dev->SetTextureStageState(1, D3DTSS_COLOROP,   D3DTOP_DISABLE);
        dev->SetTextureStageState(1, D3DTSS_ALPHAOP,   D3DTOP_DISABLE);
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);

        // Drawn in layers, so the menu always sits on top of everything else:
        //   1. overlay shapes (ESP boxes, lines ...)   2. overlay text in a Windows font
        //   3. textures (weapon icons)                  4. the menu's shapes   5. the menu's text
        size_t total = g_verts.size();
        size_t split = g_menuVertStart > total ? total : g_menuVertStart;
        split -= split % 3;

        auto solidStates = [dev]
        {
            dev->SetTexture(0, nullptr);
            dev->SetTextureStageState(0, D3DTSS_COLOROP,   D3DTOP_SELECTARG2);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP,   D3DTOP_SELECTARG2);
            dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
            dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
        };
        auto textureStates = [dev](bool sharp)
        {
            dev->SetTextureStageState(0, D3DTSS_COLOROP,   D3DTOP_MODULATE);
            dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP,   D3DTOP_MODULATE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
#ifdef _WIN32
            dev->SetSamplerState(0, D3DSAMP_MINFILTER, sharp ? D3DTEXF_POINT : D3DTEXF_LINEAR);   // text: 1:1 pixels, no blur
            dev->SetSamplerState(0, D3DSAMP_MAGFILTER, sharp ? D3DTEXF_POINT : D3DTEXF_LINEAR);
#else
            (void)sharp;
#endif
            dev->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
            dev->SetSamplerState(0, D3DSAMP_ADDRESSU,  D3DTADDRESS_CLAMP);
            dev->SetSamplerState(0, D3DSAMP_ADDRESSV,  D3DTADDRESS_CLAMP);
            dev->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
            dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
        };
        auto glyphs = [dev, &textureStates](int which)
        {
            if (g_glyphVerts[which].empty() || !g_atlases[which].tex) return;
            textureStates(true);
#ifdef _WIN32
            dev->SetTexture(0, g_atlases[which].tex);
            dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)(g_glyphVerts[which].size() / 3),
                                 g_glyphVerts[which].data(), sizeof(TVtx));
            dev->SetTexture(0, nullptr);
#endif
        };

        // 1. overlay shapes
        if (split > 0)
            dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)(split / 3), g_verts.data(), sizeof(Vtx));
        // 2. overlay text
        glyphs(1);
        // 3. textures: texture colour x tint
        if (!g_texQuads.empty())
        {
            textureStates(false);
            for (const TexQuad& q : g_texQuads)
                if (!DrawOneTexture(dev, &q)) break;
            dev->SetTexture(0, nullptr);
        }
        // 4. the menu's shapes: its background, then picture + effect, then the rest
        size_t bgEnd = g_menuBgEnd < split ? split : (g_menuBgEnd > total ? total : g_menuBgEnd);
        bgEnd -= (bgEnd - split) % 3;
        if (bgEnd > split)
        {
            solidStates();
            dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)((bgEnd - split) / 3), g_verts.data() + split, sizeof(Vtx));
        }
        if (!g_menuImageVerts.empty() || !g_menuBlobVerts.empty())
        {
            textureStates(false);
#ifdef _WIN32
            if (!g_blobTex && !g_menuBlobVerts.empty()) g_blobTex = MakeBlob(dev);
            dev->SetScissorRect(&g_menuClip);                     // nothing outside the menu window
            dev->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
            if (!g_menuImageVerts.empty() && g_bgImage.tex)
            {
                dev->SetTexture(0, g_bgImage.tex);
                dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)(g_menuImageVerts.size() / 3), g_menuImageVerts.data(), sizeof(TVtx));
            }
            if (!g_menuBlobVerts.empty() && g_blobTex)
            {
                dev->SetTexture(0, g_blobTex);
                dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)(g_menuBlobVerts.size() / 3), g_menuBlobVerts.data(), sizeof(TVtx));
            }
            dev->SetTexture(0, nullptr);
            dev->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
#endif
        }
        if (total > bgEnd)
        {
            solidStates();
            dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)((total - bgEnd) / 3), g_verts.data() + bgEnd, sizeof(Vtx));
        }
        // 5. the menu's text
        glyphs(0);
        // 6. the mouse cursor, over everything
        if (!g_cursorVerts.empty())
        {
            solidStates();
            dev->DrawPrimitiveUP(D3DPT_TRIANGLELIST, (UINT)(g_cursorVerts.size() / 3), g_cursorVerts.data(), sizeof(Vtx));
        }

        if (sb) { sb->Apply(); sb->Release(); }
    }

    // =================================================================
    //  Render - called every frame by the EndScene hook
    // =================================================================
    static bool     g_firstRender = true;
    static unsigned g_frame = 0;
    unsigned FrameNumber() { return g_frame; }

    // Small info box in a corner: menu name, how to open / close it, FPS
    static void DrawWatermark()
    {
        if (!g_layout.watermark) return;
        static DWORD windowStart = 0; static int frames = 0, fps = 0;
        DWORD now = GetTickCount();
        ++frames;
        if (now - windowStart >= 500) { fps = (int)(frames * 1000.0 / (double)(now - windowStart) + 0.5); frames = 0; windowStart = now; }

        std::string text = std::string("MW3 MOD MENU  |  F8 = ") + (g_open ? "close menu" : "open menu");
        if (g_layout.showFps) text += "  |  " + std::to_string(fps) + " FPS";

        float ps = EspPixel(), th = 7.f * ps, pad = 6.f;
        float w = TextW(text) + pad * 2.f, h = th + pad * 2.f;
        int corner = g_layout.watermarkCorner;
        float x = (corner == 1 || corner == 2) ? 10.f : (float)g_scrW - w - 10.f;
        float y = (corner == 2 || corner == 3) ? (float)g_scrH - h - 10.f : 10.f;
        Rect(x, y, w, h, D3DCOLOR_ARGB(170, 12, 12, 18));
        Rect(x, y, w, 2.f, g_accent);
        Text(text, x + pad, y + pad, D3DCOLOR_ARGB(255, 255, 255, 255));
    }

    // =================================================================
    //  Mouse
    //    hover = select, click = ENTER (on / off, open, run, type a number),
    //    click on "< value >": left half = back, right half = forward,
    //    click / drag on a slider bar = set it, wheel over a value = change it,
    //    wheel elsewhere = scroll, right click = back, drag the title bar = move the menu
    // =================================================================
    static float g_mx = -1.f, g_my = -1.f, g_lastMx = -1.f, g_lastMy = -1.f;
    static bool  g_mouseIn = false;
    static int   g_drag = 0, g_dragItem = -1;                 // 1 = title bar, 2 = slider
    static float g_dragDX = 0.f, g_dragDY = 0.f, g_dragX0 = 0.f, g_dragY0 = 0.f;

    static void ReadMouse()
    {
        g_mouseIn = false;
        POINT p{};
        if (!g_gameWnd || !oGetCursorPos || !oGetCursorPos(&p)) return;
        DWORD pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &pid);
        if (pid != GetCurrentProcessId()) return;                 // another program is in front
        ScreenToClient(g_gameWnd, &p);
        RECT rc{};
        GetClientRect(g_gameWnd, &rc);
        float cw = (float)(rc.right - rc.left), ch = (float)(rc.bottom - rc.top);
        if (cw < 1.f || ch < 1.f) return;
        g_mx = (float)p.x * (float)g_scrW / cw;                   // window pixels -> the pixels we draw in
        g_my = (float)p.y * (float)g_scrH / ch;
        g_mouseIn = p.x >= 0 && p.y >= 0 && p.x < rc.right && p.y < rc.bottom;
    }

    static void SliderTo(Page& pg, const RowHit& r)
    {
        Item& it = pg.items[r.item];
        if (r.barX1 <= r.barX0 || it.maxV <= it.minV) return;
        float t = (g_mx - r.barX0) / (r.barX1 - r.barX0);
        t = t < 0.f ? 0.f : t > 1.f ? 1.f : t;
        double range = (double)it.maxV - (double)it.minV, step = it.step > 0 ? (double)it.step : 1.0;
        long long v = (long long)it.minV + (long long)floor(t * range / step + 0.5) * (long long)step;
        if (v > it.maxV) v = it.maxV;
        if (v != it.value) SetNumber(it, (int)v);
    }

    // ---- the mouse for other windows on screen (the piano Studio) ----
    static volatile bool g_overlayMouse = false;
    static LONG  g_frameWheel = 0;
    static MouseState g_mouseState;
    void SetOverlayMouse(bool on) { g_overlayMouse = on; }
    MouseState Mouse() { return g_mouseState; }

    static void ReadFrameMouse()
    {
        g_frameWheel = InterlockedExchange(&g_wheel, 0);
        MouseState m;
        if (g_takeMouse)
        {
            ReadMouse();
            m.active = g_mouseIn;
            m.x = g_mx; m.y = g_my;
            m.down = g_down[VK_LBUTTON]; m.pressed = g_pressed[VK_LBUTTON];
            m.rdown = g_down[VK_RBUTTON]; m.rpressed = g_pressed[VK_RBUTTON];
            static bool wasDown = false;
            m.released = wasDown && !m.down; wasDown = m.down;
            m.wheel = (int)g_frameWheel;
            m.overMenu = g_open && g_hit.valid && g_mx >= g_hit.x && g_mx < g_hit.x + g_hit.w && g_my >= g_hit.y && g_my < g_hit.y + g_hit.totalH;
        }
        g_mouseState = m;
    }

    static void HandleMouse()
    {
        if (!g_takeMouse) { g_drag = 0; return; }
        LONG wheel = g_mouseState.overMenu || g_drag ? g_frameWheel : 0;     // the wheel belongs to whatever is under the cursor
        if (!g_mouseIn) { if (!g_down[VK_LBUTTON]) g_drag = 0; return; }
        bool moved = fabsf(g_mx - g_lastMx) > 0.5f || fabsf(g_my - g_lastMy) > 0.5f;
        g_lastMx = g_mx; g_lastMy = g_my;
        if (!g_hit.valid || g_hit.page != g_page) return;         // a new page: its layout comes next frame
        Page& pg = g_pages[g_page];

        if (g_drag == 1)                                          // moving the menu
        {
            if (g_down[VK_LBUTTON])
            {
                g_layout.posX = (int)(g_mx - g_dragDX);
                g_layout.posY = (int)(g_my - g_dragDY);
            }
            else
            {
                g_drag = 0;
                bool click = fabsf(g_mx - g_dragX0) < 4.f && fabsf(g_my - g_dragY0) < 4.f;
                if (click && pg.parent >= 0) { g_page = pg.parent; g_editing = false; }   // a click on "< TITLE" = back
            }
            return;
        }
        if (g_drag == 2)                                          // dragging a slider
        {
            if (!g_down[VK_LBUTTON]) { g_drag = 0; return; }
            for (const RowHit& r : g_hit.rows) if (r.item == g_dragItem && r.bar && g_dragItem < (int)pg.items.size()) SliderTo(pg, r);
            return;
        }

        bool inMenu = g_mx >= g_hit.x && g_mx < g_hit.x + g_hit.w && g_my >= g_hit.y && g_my < g_hit.y + g_hit.totalH;
        bool inHeader = inMenu && g_my < g_hit.y + g_hit.headerH;
        const RowHit* row = nullptr;
        if (inMenu)
            for (const RowHit& r : g_hit.rows)
                if (g_my >= r.y0 && g_my < r.y1 && r.item < (int)pg.items.size()) { row = &r; break; }

        if (Pressed(VK_RBUTTON) && inMenu)
        {
            if (g_editing) g_editing = false;
            else if (pg.parent >= 0) g_page = pg.parent;
            return;
        }
        if (pg.items.empty()) return;
        if (row && moved && !g_editing && Selectable(pg.items[row->item])) pg.sel = row->item;     // hover

        if (wheel && inMenu && !g_editing)
        {
            int steps = wheel / 120;
            if (steps == 0) steps = wheel > 0 ? 1 : -1;
            Type t = row ? pg.items[row->item].type : Type::Section;
            bool valueRow = t == Type::List || t == Type::Picker || t == Type::Number;
            if (valueRow) pg.sel = row->item;
            for (int i = 0; i < (steps < 0 ? -steps : steps); ++i)
            {
                if (valueRow) Act(pg, steps < 0, steps > 0, false);   // wheel up = more / next
                else MoveSelection(pg, steps > 0 ? -1 : +1);         // wheel up = up the list
            }
        }

        if (!Pressed(VK_LBUTTON)) return;
        if (inHeader)
        {
            g_drag = 1;
            g_dragDX = g_mx - (float)g_layout.posX; g_dragDY = g_my - (float)g_layout.posY;
            g_dragX0 = g_mx; g_dragY0 = g_my;
            return;
        }
        if (!row || !Selectable(pg.items[row->item])) return;
        if (g_editing && pg.sel != row->item) g_editing = false;
        pg.sel = row->item;
        Item& it = pg.items[row->item];
        bool onValue = g_mx >= row->valX0 - 4.f;
        float mid = (row->valX0 + row->valX1) * 0.5f;
        switch (it.type)
        {
        case Type::Number:
            if (row->bar && g_mx >= row->barX0 - 6.f && g_mx <= row->barX1 + 6.f) { g_drag = 2; g_dragItem = row->item; SliderTo(pg, *row); }
            else if (onValue && !g_editing)
            {
                float third = (row->valX1 - row->valX0) / 3.f;
                if (g_mx < row->valX0 + third)       Act(pg, true, false, false);    // "<"
                else if (g_mx > row->valX1 - third)  Act(pg, false, true, false);    // ">"
                else                                 Act(pg, false, false, true);    // type a value
            }
            else Act(pg, false, false, true);
            break;
        case Type::List:
            if (onValue && g_mx < mid) Act(pg, true, false, false);
            else Act(pg, false, true, false);
            break;
        case Type::Picker:
            if (onValue) Act(pg, g_mx < mid, g_mx >= mid, false);
            else Act(pg, false, false, true);                       // click the name = apply
            break;
        default:
            Act(pg, false, false, true);
            break;
        }
    }

    static void DrawCursor()
    {
        g_cursorVerts.clear();
        if (!g_takeMouse || !g_mouseIn) return;
        size_t start = g_verts.size();
        struct Move { size_t s; ~Move() { g_cursorVerts.assign(g_verts.begin() + (long)s, g_verts.end()); g_verts.resize(s); } } mv{ start };
        float u = (float)g_scrH / 1080.f; if (u < 0.6f) u = 0.6f;
        float x = g_mx, y = g_my;
        // black outline, then the white arrow
        DrawTriangle(x - 1.5f * u, y - 2.5f * u, x - 1.5f * u, y + 21.f * u, x + 15.5f * u, y + 15.f * u, D3DCOLOR_ARGB(230, 0, 0, 0));
        DrawTriangle(x, y, x, y + 17.f * u, x + 12.f * u, y + 12.5f * u, D3DCOLOR_ARGB(255, 255, 255, 255));
        DrawTriangle(x + 2.f * u, y + 5.f * u, x + 2.f * u, y + 13.f * u, x + 7.5f * u, y + 11.f * u, WithAlpha(g_accent, 200));
    }

    void Render(IDirect3DDevice9* dev)
    {
        if (!dev) return;
        ++g_frame;
        if (g_firstRender)
        {
            g_firstRender = false;
            Log::Write("Menu::Render first call - %d menu pages", (int)g_pages.size());
        }

        if (g_unload) return;   // stop drawing and stop all options while unloading

        SyncBound();
        PollKeys();
        if (g_inputHook) g_inputHook();     // controller (gamepad.cpp): may press menu keys for this frame

        // Show / hide: F8, # (German keyboard), INSERT
        if (Pressed(VK_F8) || Pressed(VK_OEM_2) || Pressed(VK_INSERT))
        {
            g_open = !g_open;
            g_editing = false;
            Log::Write("Menu %s", g_open ? "shown" : "hidden");
        }

        UpdateScreenSize(dev);
        InstallInput(dev);
        SetMenuHasInput(g_open || g_overlayMouse);
        ReadFrameMouse();
        g_verts.clear();
        g_texQuads.clear();
        g_glyphVerts[0].clear(); g_glyphVerts[1].clear();
        g_menuImageVerts.clear(); g_menuBlobVerts.clear();
        g_menuBgEnd = (size_t)-1;
        RainbowTick();
        g_menuVertStart = (size_t)-1;                // "no menu drawn this frame"
        g_curDev = dev;

        RunToggles();           // ON options run here - they may also draw (ESP)
        DrawWatermark();

        if (g_open)
        {
            HandleInput();
            HandleMouse();
            g_menuVertStart = g_verts.size();
            DrawMenu();         // menu is drawn on top of any overlay
        }
        else g_hit.valid = false;
        DrawCursor();           // also for the Studio window

        Submit(dev);
    }

    void OnReset() {}   // nothing to release - no textures/fonts
}
