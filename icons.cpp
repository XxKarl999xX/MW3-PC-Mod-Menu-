// =====================================================================
//  Weapon icons - see icons.h
// =====================================================================

#include "pch.h"
#include "icons.h"
#include "memory.h"
#include "log.h"
#include <cctype>

namespace Icons
{
    // 0x4FF000  DB_FindXAssetHeader(type, name, createDefaultIfMissing)
    // Called with 0 as the last argument it returns null for a missing asset
    // (with 1 the game hands back a placeholder - the checkerboard image).
    // Asset types from the game's own table at 0x92A688: 5 = material, 29 = weapon.
    constexpr uintptr_t REL_FIND_ASSET = 0x4FF000 - 0x400000;
    constexpr int ASSET_MATERIAL = 5, ASSET_WEAPON = 29;
    static const uint8_t CHECK[10] = { 0x51,0x53,0x8B,0x1D,0x9C,0x21,0x7E,0x00,0x55,0x56 };

    using tFindAsset = void* (__cdecl*)(int type, const char* name, int createDefault);
    static tFindAsset fFind = nullptr;
    static int g_state = -1;                 // -1 not checked, 0 unavailable, 1 ready
    static std::string g_status = "not started";

    struct Entry
    {
        char  cls[48];
        void* material;                      // null = no icon for this weapon
        int   tableOffset;                   // where the image table sits inside the material
    };
    static Entry g_cache[64];
    static int   g_count = 0;
    static int   g_lookups = 0;              // game lookups made (limited, each failed one makes the game log a warning)

    std::string Status() { return g_status; }
    void Reset() { g_count = 0; }

    static bool Init()
    {
        if (g_state >= 0) return g_state == 1;
        g_state = 0;
        for (int i = 0; i < 10; ++i)
            if (Mem::Read<uint8_t>(Mem::Game(REL_FIND_ASSET) + i, 0) != CHECK[i])
            {
                g_status = "game version mismatch";
                Log::Write("[ICONS] material function does not match - weapon icons OFF (simple symbol used)");
                return false;
            }
        fFind = (tFindAsset)Mem::Game(REL_FIND_ASSET);
        g_state = 1;
        g_status = "ready";
        return true;
    }

    // Is `p` inside d3d9.dll? (a real Direct3D object starts with a pointer into it)
    static bool InD3D9(uintptr_t p)
    {
        static uintptr_t base = 0, end = 0;
        if (!base)
        {
            base = (uintptr_t)GetModuleHandleA("d3d9.dll");
            if (!base) return false;
            auto dos = (IMAGE_DOS_HEADER*)base;
            auto nt  = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
            end = base + nt->OptionalHeader.SizeOfImage;
        }
        return p >= base && p < end;
    }

    // material -> image table -> first image -> Direct3D texture. 0 if anything looks wrong.
    static uintptr_t TextureAt(uintptr_t material, int tableOffset)
    {
        __try
        {
            uintptr_t table = *(uint32_t*)(material + tableOffset);
            if (table < 0x10000 || (table & 3)) return 0;
            uintptr_t image = *(uint32_t*)(table + 8);          // {hash, 4 small fields, image*}
            if (image < 0x10000 || (image & 3)) return 0;
            uintptr_t tex = *(uint32_t*)image;                   // texture is the image's first field
            if (tex < 0x10000 || (tex & 3)) return 0;
            uintptr_t vtable = *(uint32_t*)tex;
            return InD3D9(vtable) ? tex : 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }

    static bool TextureSize(uintptr_t tex, int& w, int& h)
    {
        __try
        {
            IDirect3DTexture9* t = (IDirect3DTexture9*)tex;
            if (t->GetType() != D3DRTYPE_TEXTURE) return false;
            D3DSURFACE_DESC d;
            if (t->GetLevelDesc(0, &d) < 0) return false;
            w = (int)d.Width; h = (int)d.Height;
            return w >= 8 && h >= 8 && w <= 4096 && h <= 4096;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // Ask the game for an asset; 0 if it does not exist.
    static uintptr_t FindAsset(int type, const char* name)
    {
        __try
        {
            uintptr_t a = (uintptr_t)fFind(type, name, 0);
            return a < 0x10000 ? 0 : a;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }

    // If `p` points to something that starts with a readable name (materials
    // do), copy that name. Used to recognise icon materials inside a weapon.
    static bool NameAt(uintptr_t p, char* out, int outSize)
    {
        out[0] = 0;
        if (p < 0x10000 || (p & 3)) return false;
        __try
        {
            const char* n = *(const char**)p;
            if ((uintptr_t)n < 0x10000) return false;
            int i = 0;
            for (; i < outSize - 1 && n[i]; ++i)
            {
                char c = n[i];
                if (c < 0x20 || c > 0x7E) { out[0] = 0; return false; }
                out[i] = (char)tolower((unsigned char)c);
            }
            out[i] = 0;
            return i >= 4 && n[i] == 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return false; }
    }

    static uint32_t ReadU32(uintptr_t p)
    {
        __try { return *(uint32_t*)p; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }

    // Does this material lead to a real texture? Remembers where.
    static bool Usable(uintptr_t m, int& tableOffset, int& tw, int& th)
    {
        // the image table's place inside a material differs between game
        // builds - take the first offset that leads to a real texture
        for (int off = 0x40; off <= 0x70; off += 4)
        {
            uintptr_t tex = TextureAt(m, off);
            if (tex && TextureSize(tex, tw, th)) { tableOffset = off; return true; }
        }
        return false;
    }

    // The weapon's own definition names its icons. Look through it for a
    // material called "hud_icon_..." (best) or anything with "icon" in it.
    static uintptr_t IconFromWeaponDef(const char* weaponName, int& tableOffset, int& tw, int& th, char* foundName, int foundSize)
    {
        uintptr_t w = FindAsset(ASSET_WEAPON, weaponName);
        if (!w) return 0;
        uintptr_t blocks[2] = { w, ReadU32(w + 4) };            // the weapon, and the bigger definition it points to
        int sizes[2] = { 0x100, 0x900 };
        uintptr_t second = 0; int secondOff = 0, sw = 0, sh = 0; char secondName[64] = "";
        for (int b = 0; b < 2; ++b)
        {
            if (blocks[b] < 0x10000) continue;
            for (int off = 0; off < sizes[b]; off += 4)
            {
                uintptr_t p = ReadU32(blocks[b] + off);
                char name[64];
                if (!NameAt(p, name, sizeof(name))) continue;
                bool best = strncmp(name, "hud_icon", 8) == 0;
                bool okay = strstr(name, "icon") != nullptr && !strstr(name, "dpad") && !strstr(name, "ammo");
                if (!best && !(okay && !second)) continue;
                int o, w2, h2;
                if (!Usable(p, o, w2, h2)) continue;
                if (best)
                {
                    tableOffset = o; tw = w2; th = h2;
                    strncpy_s(foundName, foundSize, name, _TRUNCATE);
                    return p;
                }
                second = p; secondOff = o; sw = w2; sh = h2;
                strncpy_s(secondName, sizeof(secondName), name, _TRUNCATE);
            }
        }
        if (second)
        {
            tableOffset = secondOff; tw = sw; th = sh;
            strncpy_s(foundName, foundSize, secondName, _TRUNCATE);
        }
        return second;
    }

    // "weapon_iw5_fad_mp_reflex" -> full "fad_mp_reflex"... we try a few spellings
    static int Candidates(const char* cls, char out[4][64])
    {
        char low[48]; size_t n = 0;
        for (; cls[n] && n + 1 < sizeof(low); ++n) low[n] = (char)tolower((unsigned char)cls[n]);
        low[n] = 0;
        const char* p = low;
        if (strncmp(p, "weapon_", 7) == 0) p += 7;
        const char* noIw5 = strncmp(p, "iw5_", 4) == 0 ? p + 4 : p;

        char base[32]; size_t b = 0;                              // first word: "fad"
        for (; noIw5[b] && noIw5[b] != '_' && b + 1 < sizeof(base); ++b) base[b] = noIw5[b];
        base[b] = 0;
        if (!base[0]) return 0;

        int c = 0;
        sprintf_s(out[c++], "hud_icon_%s", base);
        sprintf_s(out[c++], "weapon_%s", base);
        sprintf_s(out[c++], "hud_%s", base);
        sprintf_s(out[c++], "killicon_%s", base);
        return c;
    }

    void* WeaponIcon(const char* cls, int& w, int& h)
    {
        if (!cls || !cls[0] || !Init()) return nullptr;

        Entry* e = nullptr;
        for (int i = 0; i < g_count; ++i)
            if (strcmp(g_cache[i].cls, cls) == 0) { e = &g_cache[i]; break; }

        if (!e)
        {
            if (g_count >= 64 || g_lookups >= 200) return nullptr;
            e = &g_cache[g_count++];
            strncpy_s(e->cls, sizeof(e->cls), cls, _TRUNCATE);
            e->material = nullptr; e->tableOffset = 0;

            // 1) from the weapon's own definition: "weapon_iw5_fad_mp" -> weapon "iw5_fad_mp"
            const char* weaponName = strncmp(cls, "weapon_", 7) == 0 ? cls + 7 : cls;
            int off = 0, tw = 0, th = 0; char found[64] = "";
            ++g_lookups;
            uintptr_t m = IconFromWeaponDef(weaponName, off, tw, th, found, sizeof(found));
            if (m)
            {
                e->material = (void*)m; e->tableOffset = off;
                Log::Write("[ICONS] %s -> \"%s\" from the weapon definition, texture %dx%d", cls, found, tw, th);
            }

            // 2) guess the icon's name
            char names[4][64];
            int n = e->material ? 0 : Candidates(cls, names);
            for (int k = 0; k < n && !e->material; ++k)
            {
                ++g_lookups;
                m = FindAsset(ASSET_MATERIAL, names[k]);
                if (m && Usable(m, off, tw, th))
                {
                    e->material = (void*)m; e->tableOffset = off;
                    Log::Write("[ICONS] %s -> material \"%s\" (by name), texture %dx%d", cls, names[k], tw, th);
                }
            }
            if (!e->material) Log::Write("[ICONS] %s: no icon found (weapon definition + name guesses) - simple symbol used", cls);
            g_status = "ready, " + std::to_string(g_count) + " weapons looked up";
        }

        if (!e->material) return nullptr;
        // read the texture again every time: the game can reload its textures
        uintptr_t tex = TextureAt((uintptr_t)e->material, e->tableOffset);
        if (!tex || !TextureSize(tex, w, h)) return nullptr;
        return (void*)tex;
    }
}
