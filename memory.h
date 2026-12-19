#pragma once
#include "pch.h"
#include <cstdlib>

// =====================================================================
//  Memory helpers for reading / writing game memory.
//
//  Cheat Engine shows addresses like  iw5sp.exe+F82118
//  In code that is:                   Mem::Game(0xF82118)
// =====================================================================

namespace Mem
{
    // Where the game's .exe is loaded in memory (0x400000 for MW3)
    inline uintptr_t GameBase()
    {
        static uintptr_t base = (uintptr_t)GetModuleHandleA(nullptr);
        return base;
    }

    // Is this the exact game file the menu was made for?
    // (Steam version of iw5sp.exe; every .exe carries the date it was built.)
    // Other versions have their code and data at other addresses, so options
    // may do nothing there - most of them check first and switch themselves off.
    constexpr uint32_t SUPPORTED_GAME_BUILD = 0x50B8E96C;
    inline bool GameVersionOk()
    {
        static int ok = -1;
        if (ok < 0)
        {
            ok = 0;
            const uint8_t* base = (const uint8_t*)GameBase();
            if (base && base[0] == 'M' && base[1] == 'Z')
            {
                const uint8_t* pe = base + *(const int32_t*)(base + 0x3C);
                ok = *(const uint32_t*)(pe + 8) == SUPPORTED_GAME_BUILD ? 1 : 0;
            }
        }
        return ok == 1;
    }

    // iw5sp.exe + offset  ->  real address
    inline uintptr_t Game(uintptr_t offset) { return GameBase() + offset; }

    // Safe read / write: if the address is invalid, nothing happens
    // instead of crashing the game.
    template<typename T>
    inline T Read(uintptr_t addr, T fallback = T{})
    {
        __try { return *reinterpret_cast<T*>(addr); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return fallback; }
    }

    template<typename T>
    inline bool Write(uintptr_t addr, T value)
    {
        __try { *reinterpret_cast<T*>(addr) = value; return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // Follow a pointer chain, like Cheat Engine's pointer scan result
    //   [[iw5sp.exe+123456]+1C]+2C8  ->  Mem::Chain(Mem::Game(0x123456), {0x1C, 0x2C8})
    // Returns 0 if any pointer on the way is null.
    inline uintptr_t Chain(uintptr_t start, std::vector<uintptr_t> offsets)
    {
        uintptr_t addr = start;
        for (uintptr_t off : offsets)
        {
            addr = Read<uintptr_t>(addr, 0);
            if (!addr) return 0;
            addr += off;
        }
        return addr;
    }

    // Search the game's code for a byte pattern ("signature").
    // "BA ? ? ? ? C6 85" -> '?' matches any byte. Returns the address of the
    // first match, or 0. Code bytes stay the same between game restarts,
    // so this finds addresses reliably even if they were to move.
    inline uintptr_t FindPattern(const char* pattern)
    {
        // Parse "BA ? ? C6" into bytes, -1 = wildcard
        std::vector<int> pat;
        for (const char* p = pattern; *p; )
        {
            if (*p == ' ') { ++p; continue; }
            if (*p == '?') { pat.push_back(-1); ++p; if (*p == '?') ++p; continue; }
            pat.push_back((int)strtoul(p, const_cast<char**>(&p), 16));
        }
        if (pat.empty()) return 0;

        uintptr_t base = GameBase();
        auto dos = (IMAGE_DOS_HEADER*)base;
        auto nt  = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
        auto sec = IMAGE_FIRST_SECTION(nt);

        for (int s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++sec)
        {
            if (!(sec->Characteristics & IMAGE_SCN_CNT_CODE)) continue;   // code sections only
            const uint8_t* start = (const uint8_t*)(base + sec->VirtualAddress);
            size_t size = sec->Misc.VirtualSize;
            if (size < pat.size()) continue;

            for (size_t i = 0; i + pat.size() <= size; ++i)
            {
                size_t k = 0;
                while (k < pat.size() && (pat[k] < 0 || start[i + k] == (uint8_t)pat[k])) ++k;
                if (k == pat.size()) return (uintptr_t)(start + i);
            }
        }
        return 0;
    }

    // "Never let this value go DOWN" - used for unlimited ammo / shield.
    // If the value drops, the previous value is written back.
    // If it goes UP (reload, pickup, weapon switch), the new value is kept.
    template<typename T>
    struct NoDecrease
    {
        T    held{};
        bool has = false;

        void Reset() { has = false; }        // call when the option turns ON

        void Tick(uintptr_t addr)             // call every frame
        {
            T cur = Read<T>(addr, T{});
            if (!has || cur > held) { held = cur; has = true; }
            else if (cur < held)    { Write<T>(addr, held); }
        }
    };
}
