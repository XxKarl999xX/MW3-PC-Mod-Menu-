#pragma once
// Tiny file logger. Writes mw3menu_log.txt next to mw3menu.dll.
// MessageBoxes don't work reliably inside a fullscreen game (they hide
// behind it and freeze the render thread), so we log to a file instead.

#include "pch.h"
#include <cstdio>
#include <cstdarg>
#include <cstring>

namespace Log
{
    inline char g_path[MAX_PATH] = {};

    inline void Init(HMODULE hSelf)
    {
        GetModuleFileNameA(hSelf, g_path, MAX_PATH);
        char* slash = strrchr(g_path, '\\');
        if (slash) *(slash + 1) = 0;
        strcat_s(g_path, "mw3menu_log.txt");

        FILE* f = nullptr;
        if (fopen_s(&f, g_path, "w") == 0 && f)   // fresh log each injection
        {
            fprintf(f, "=== mw3menu injected ===\n");
            fclose(f);
        }
    }

    inline void Write(const char* fmt, ...)
    {
        if (!g_path[0]) return;
        FILE* f = nullptr;
        if (fopen_s(&f, g_path, "a") != 0 || !f) return;

        SYSTEMTIME t; GetLocalTime(&t);
        fprintf(f, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);

        va_list args; va_start(args, fmt);
        vfprintf(f, fmt, args);
        va_end(args);

        fprintf(f, "\n");
        fclose(f);
    }
}
