// =====================================================================
//  Real chams - see chams.h
// =====================================================================

#include "pch.h"
#include "chams.h"
#include "esp.h"
#include "bones.h"
#include "hooks.h"
#include "menu.h"
#include "log.h"

namespace Chams
{
    static Settings g_cfg;
    Settings& Config() { return g_cfg; }

    static void ComposeOutline(IDirect3DDevice9* dev);      // outline style, defined further down

    // ---- remembered enemy textures (written by the menu thread, read by the draw hook) ----
    constexpr int TABLE = 1024;                      // must be a power of two
    static volatile uintptr_t g_table[TABLE];
    static volatile uint8_t   g_kind[TABLE];         // 1 = body, 2 = gun
    static volatile LONG g_numTextures = 0;
    static volatile LONG g_active = 0;               // hook does its work
    static volatile LONG g_drawsThisFrame = 0;
    static int  g_drawsLastFrame = 0;
    static DWORD g_lastTick = 0;

    static uintptr_t g_models[96];                   // models already looked at
    static int  g_numModels = 0;
    static int  g_numMaterials = 0;
    static bool g_logNext = false;
    static bool g_logStates = true;                  // log the game's depth test once (and on "Log Chams Info")

    static inline unsigned Slot(uintptr_t p) { return (unsigned)((p >> 4) * 2654435761u) & (TABLE - 1); }

    // 0 = not an enemy texture, 1 = enemy body, 2 = enemy gun
    static int Known(uintptr_t tex)
    {
        for (unsigned i = Slot(tex), n = 0; n < 16; ++n, i = (i + 1) & (TABLE - 1))
        {
            uintptr_t v = g_table[i];
            if (v == tex) return g_kind[i];
            if (!v) return 0;
        }
        return 0;
    }
    static void Remember(uintptr_t tex, int kind)
    {
        for (unsigned i = Slot(tex), n = 0; n < 16; ++n, i = (i + 1) & (TABLE - 1))
        {
            if (g_table[i] == tex) { if (kind == 1) g_kind[i] = 1; return; }      // body wins over gun
            if (!g_table[i])
            {
                if (g_numTextures >= TABLE / 4) return;
                g_kind[i] = (uint8_t)kind; g_table[i] = tex; InterlockedIncrement(&g_numTextures);
                return;
            }
        }
    }

    void Reset()
    {
        InterlockedExchange(&g_active, 0);
        for (int i = 0; i < TABLE; ++i) { g_table[i] = 0; g_kind[i] = 0; }
        g_numTextures = 0; g_numModels = 0; g_numMaterials = 0;
    }
    void Stop() { InterlockedExchange(&g_active, 0); }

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

    static bool GoodPtr(uintptr_t p) { return p >= 0x10000 && p < 0xFFF00000; }

    static bool ReadBlock(uintptr_t p, void* out, size_t n)
    {
        __try { memcpy(out, (const void*)p, n); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }
    static uint32_t ReadU32(uintptr_t p)
    {
        uint32_t v = 0;
        return ReadBlock(p, &v, 4) ? v : 0;
    }
    static int ReadU8(uintptr_t p)
    {
        uint8_t v = 0;
        return ReadBlock(p, &v, 1) ? v : 0;
    }

    // Does `p` point to something that starts with a readable name?
    static bool NameAt(uintptr_t p, char* name, int nameSize)
    {
        name[0] = 0;
        if (!GoodPtr(p)) return false;
        __try
        {
            const char* n = *(const char**)p;
            if (!GoodPtr((uintptr_t)n)) return false;
            int len = 0;
            for (; len < nameSize - 1 && n[len]; ++len)
            {
                unsigned char c = (unsigned char)n[len];
                if (c < 0x20 || c > 0x7E) { name[0] = 0; return false; }
                name[len] = (char)c;
            }
            name[len] = 0;
            return len >= 3 && n[len] == 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { name[0] = 0; return false; }
    }

    // image -> Direct3D texture (the image's first field), 0 if it is not one
    static uintptr_t TextureOf(uintptr_t image)
    {
        if (!GoodPtr(image)) return 0;
        __try
        {
            uintptr_t tex = *(uint32_t*)image;
            if (!GoodPtr(tex)) return 0;
            return InD3D9(*(uint32_t*)tex) ? tex : 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }
    static bool BigEnough(uintptr_t tex)
    {
        __try
        {
            IDirect3DTexture9* t = (IDirect3DTexture9*)tex;
            D3DSURFACE_DESC d;
            if (t->GetType() != D3DRTYPE_TEXTURE || t->GetLevelDesc(0, &d) < 0) return false;
            return d.Width >= 64 && d.Height >= 64;          // tiny = a shared plain colour
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // One material: collect its colour texture(s).
    //   material +0x00   name
    //   material +T      pointer to the texture list (T is found by trying 0x40..0x90),
    //                    the number of textures is a byte shortly before it
    //   texture list entry (12 bytes): +7 kind (2 = colour map), +8 image -> first field = texture
    // Returns the number of textures written to out.
    static int MaterialTextures(uintptr_t m, uintptr_t* out, int max)
    {
        for (int off = 0x40; off <= 0x90; off += 4)
        {
            uintptr_t table = ReadU32(m + off);
            if (!GoodPtr(table)) continue;
            int count = ReadU8(m + off - 10);                             // game build with a 54 byte block before it
            if (count < 1 || count > 16) count = ReadU8(m + off - 8);
            if (count < 1 || count > 16) count = 1;

            int found = 0, valid = 0; uintptr_t first = 0;
            for (int k = 0; k < count; ++k)
            {
                uintptr_t e = table + (uintptr_t)k * 12;
                uintptr_t tex = TextureOf(ReadU32(e + 8));
                if (!tex) continue;
                ++valid;
                if (!first) first = tex;
                // Every map of the material counts (colour, normal, shine): which
                // of them sits in the first slots differs per piece. Left out:
                // detail maps (kind 3, shared with the world) and tiny textures
                // (shared plain colours / flat normal maps).
                int mapKind = ReadU8(e + 7);
                if (mapKind != 2 && mapKind != 5 && mapKind != 8) continue;   // colour, normal, shine only
                if (found < max && BigEnough(tex)) out[found++] = tex;
            }
            if (!valid) continue;                                         // not the texture list
            if (!found && first && BigEnough(first)) out[found++] = first;
            return found;
        }
        return 0;
    }

    static void Dump(const char* what, uintptr_t p, int bytes)
    {
        for (int row = 0; row < bytes; row += 32)
        {
            uint32_t v[8];
            if (!ReadBlock(p + row, v, sizeof(v))) { Log::Write("[CHAMS]   %s +%03X: not readable", what, row); return; }
            Log::Write("[CHAMS]   %s +%03X: %08X %08X %08X %08X %08X %08X %08X %08X", what, row,
                       v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
        }
    }

    // Everything needed to work out the layout by hand, when the automatic way fails
    static void DumpModel(uintptr_t model, const char* modelName)
    {
        Log::Write("[CHAMS] ---- raw data of model \"%s\" at %08X ----", modelName, (unsigned)model);
        Dump("model", model, 0x120);
        int materialsShown = 0;
        for (int off = 0x24; off < 0x120; off += 4)
        {
            uintptr_t p = ReadU32(model + off);
            if (!GoodPtr(p)) continue;
            char name[64];
            if (NameAt(p, name, sizeof(name))) Log::Write("[CHAMS]   model+%03X -> named \"%s\"", off, name);
            uintptr_t first = ReadU32(p);
            if (!NameAt(first, name, sizeof(name))) continue;
            Log::Write("[CHAMS]   model+%03X -> list, first entry %08X named \"%s\"", off, (unsigned)first, name);
            if (materialsShown++ >= 2) continue;
            Dump("entry", first, 0xA0);
            for (int o = 0x40; o <= 0x90; o += 4)
            {
                uintptr_t t = ReadU32(first + o);
                uint32_t e[6];
                if (!GoodPtr(t) || !ReadBlock(t, e, sizeof(e))) continue;
                uint32_t img[4] = { 0, 0, 0, 0 };
                bool imgOk = GoodPtr(e[2]) && ReadBlock(e[2], img, sizeof(img));
                Log::Write("[CHAMS]     entry+%02X -> %08X: %08X %08X %08X | %08X %08X %08X   [+8 -> %s %08X %08X %08X %08X, texture %s]",
                           o, (unsigned)t, e[0], e[1], e[2], e[3], e[4], e[5],
                           imgOk ? "ok" : "bad", img[0], img[1], img[2], img[3], TextureOf(e[2]) ? "YES" : "no");
            }
        }
        Log::Write("[CHAMS] ---- end ----");
    }

    // A model holds a pointer to its list of materials. Its place is found
    // by trying: the first pointer whose target is a list of named things
    // that lead to real textures.
    static bool LearnModel(uintptr_t model, const char* modelName)
    {
        int kind = (strncmp(modelName, "weapon_", 7) == 0 || strncmp(modelName, "viewmodel_", 10) == 0) ? 2 : 1;
        int surfaces = ReadU8(model + 6);                    // number of pieces = number of materials
        if (surfaces < 1 || surfaces > 48) surfaces = 8;

        for (int off = 0x28; off <= 0x11C; off += 4)
        {
            uintptr_t list = ReadU32(model + off);
            if (!GoodPtr(list)) continue;
            uintptr_t tex[8]; char name[64];
            uintptr_t m0 = ReadU32(list);
            if (!NameAt(m0, name, sizeof(name)) || MaterialTextures(m0, tex, 8) == 0) continue;

            int materials = 0, textures = 0;
            for (int k = 0; k < surfaces; ++k)
            {
                uintptr_t m = ReadU32(list + (uintptr_t)k * 4);
                if (!NameAt(m, name, sizeof(name))) break;
                int n = MaterialTextures(m, tex, 8);
                ++materials; textures += n;
                for (int i = 0; i < n; ++i) Remember(tex[i], kind);
                Log::Write("[CHAMS]   material \"%s\" (%d texture%s)", name, n, n == 1 ? "" : "s");
            }
            g_numMaterials += materials;
            Log::Write("[CHAMS] model \"%s\" (%s): material list at +0x%X, %d materials, %d textures",
                       modelName, kind == 2 ? "gun" : "body", off, materials, textures);
            return true;
        }
        Log::Write("[CHAMS] model \"%s\": no material list found", modelName);
        return false;
    }

    void Tick()
    {
        DWORD now = GetTickCount();
        g_drawsLastFrame = (int)InterlockedExchange(&g_drawsThisFrame, 0);
        InterlockedExchange(&g_active, 1);
        if (g_cfg.style >= 1 && Hooks::g_pDevice) ComposeOutline(Hooks::g_pDevice);
        if (now - g_lastTick < 250) return;                 // look for new enemy models 4x per second
        g_lastTick = now;

        if (!Esp::Update()) return;
        int count = Esp::TargetCount();
        for (int i = 0; i < count; ++i)
        {
            const Esp::Target& t = Esp::GetTarget(i);
            if (t.ally || t.vehicle || t.object) continue;
            uintptr_t models[8]; char names[8][64];
            int n = Bones::Models(t.entNum, models, names, 8);
            for (int k = 0; k < n; ++k)
            {
                bool seen = false;
                for (int j = 0; j < g_numModels; ++j) if (g_models[j] == models[k]) { seen = true; break; }
                if (seen || g_numModels >= 96) continue;
                g_models[g_numModels++] = models[k];
                static int dumps = 0;
                if (!LearnModel(models[k], names[k]) && dumps < 2) { ++dumps; DumpModel(models[k], names[k]); }
            }
        }
    }

    std::string Status()
    {
        if (!g_numModels) return "no enemy models yet";
        return std::to_string(g_numModels) + " models, " + std::to_string((int)g_numTextures) +
               " textures, " + std::to_string(g_drawsLastFrame) + " draws";
    }

    void LogInfo()
    {
        Log::Write("[CHAMS] %d models, %d materials, %d textures remembered, %d coloured draws last frame, active %d",
                   g_numModels, g_numMaterials, (int)g_numTextures, g_drawsLastFrame, (int)g_active);
        g_logNext = true;                                    // the next coloured draw logs its details
        g_logStates = true;
    }

    // ---------------------------------------------------------------
    //  The draw hook
    // ---------------------------------------------------------------
    // WHICH DRAWS ARE ENEMY PIECES
    // A texture stays "plugged in" to its slot after the draw that used it,
    // so just looking at the slots also catches later draws of other things
    // (your gun, cars, full-screen effects) that never use that slot.
    // Instead we watch the game plugging textures in (SetTexture hook):
    //   - a draw counts when an enemy texture was plugged in for THIS draw
    //     (since the previous draw), or
    //   - when the previous draw was an enemy piece and nothing changed since
    //     (same shader, same texture still in that slot: the next piece of
    //     the same material - the game does not plug it in twice).
    constexpr int SLOTS = 8;
    static uintptr_t g_bound[SLOTS];                 // texture currently in each slot
    static uint8_t   g_fresh[SLOTS];                 // kind (1 body / 2 gun) if plugged in since the last draw
    static int       g_lastKind = 0, g_lastSlot = 0; // previous draw, if it was an enemy piece
    static uintptr_t g_lastShader = 0;

    void OnSetTexture(DWORD stage, IDirect3DBaseTexture9* tex)
    {
        if (stage >= SLOTS) return;
        g_bound[stage] = (uintptr_t)tex;
        g_fresh[stage] = (tex && g_numTextures) ? (uint8_t)Known((uintptr_t)tex) : 0;
    }

    // 0 = not an enemy piece, 1 = body, 2 = gun
    static int EnemyDraw(IDirect3DDevice9* dev)
    {
        int kind = 0, slot = 0;
        for (int i = 0; i < SLOTS; ++i)
        {
            int k = g_fresh[i];
            g_fresh[i] = 0;
            if (k && (kind == 0 || k < kind)) { kind = k; slot = i; }      // body (1) wins over gun (2)
        }

        uintptr_t shader = 0;
        if (kind || g_lastKind)
        {
            IDirect3DPixelShader9* ps = nullptr;
            dev->GetPixelShader(&ps);
            shader = (uintptr_t)ps;
            if (ps) ps->Release();
        }
        if (!kind && g_lastKind && shader == g_lastShader && Known(g_bound[g_lastSlot]) == g_lastKind)
        {
            kind = g_lastKind; slot = g_lastSlot;                          // next piece of the same material
        }
        g_lastKind = kind; g_lastSlot = slot; g_lastShader = shader;
        return kind;
    }

    // =================================================================
    //  Outline style (like the glow outline known from other games)
    //
    //  1. While the game draws the frame, every enemy piece is ALSO drawn in
    //     plain white into a hidden picture of our own (the "mask"), without
    //     any depth test - so it holds the full shape of every enemy, also
    //     of those behind walls.
    //  2. Once per frame (at the end, with the rest of the overlay):
    //       - the mask is drawn 8 times, each shifted a few pixels in another
    //         direction, into a second hidden picture  -> a fattened shape
    //       - the mask is then drawn once more in the middle in a way that
    //         ERASES what it covers                    -> only the rim is left
    //       - that rim is drawn over the game in the chosen colour.
    //  Only standard Direct3D drawing is used (no shaders of our own).
    // =================================================================
#ifdef _WIN32
    // mask = every enemy's full shape (also behind walls), vis = only the parts you can really see
    static IDirect3DTexture9* g_maskTex = nullptr, * g_rimTex = nullptr, * g_visTex = nullptr;
    static IDirect3DSurface9* g_maskSurf = nullptr, * g_rimSurf = nullptr, * g_visSurf = nullptr;
    static bool g_visUsed = false, g_visNeedsClear = true, g_visLogged = false;
    static UINT g_maskW = 0, g_maskH = 0;
    static bool g_maskUsed = false;              // something was drawn into the mask this frame
    static bool g_maskNeedsClear = true;
    static bool g_targetsFailed = false;

    static void ReleaseTargets()
    {
        if (g_maskSurf) { g_maskSurf->Release(); g_maskSurf = nullptr; }
        if (g_rimSurf)  { g_rimSurf->Release();  g_rimSurf = nullptr; }
        if (g_visSurf)  { g_visSurf->Release();  g_visSurf = nullptr; }
        if (g_visTex)   { g_visTex->Release();   g_visTex = nullptr; }
        g_visUsed = false; g_visNeedsClear = true;
        if (g_maskTex)  { g_maskTex->Release();  g_maskTex = nullptr; }
        if (g_rimTex)   { g_rimTex->Release();   g_rimTex = nullptr; }
        g_maskW = g_maskH = 0; g_maskUsed = false; g_maskNeedsClear = true;
    }

    static bool EnsureTargets(IDirect3DDevice9* dev, UINT w, UINT h)
    {
        if (g_maskSurf && g_rimSurf && g_maskW == w && g_maskH == h) return true;
        ReleaseTargets();
        if (w < 64 || h < 64 || w > 8192 || h > 8192) return false;
        bool ok = SUCCEEDED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_maskTex, nullptr)) && g_maskTex
               && SUCCEEDED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_rimTex, nullptr)) && g_rimTex
               && SUCCEEDED(g_maskTex->GetSurfaceLevel(0, &g_maskSurf)) && g_maskSurf
               && SUCCEEDED(g_rimTex->GetSurfaceLevel(0, &g_rimSurf)) && g_rimSurf
               && SUCCEEDED(dev->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_visTex, nullptr)) && g_visTex
               && SUCCEEDED(g_visTex->GetSurfaceLevel(0, &g_visSurf)) && g_visSurf;
        if (!ok)
        {
            ReleaseTargets();
            if (!g_targetsFailed) Log::Write("[CHAMS] could not create the hidden pictures for the outline (%ux%u)", w, h);
            g_targetsFailed = true;
            return false;
        }
        g_maskW = w; g_maskH = h;
        Log::Write("[CHAMS] outline: hidden pictures created (%ux%u)", w, h);
        return true;
    }

    static void DrawIntoMask(tDraw original, IDirect3DDevice9* dev, D3DPRIMITIVETYPE type,
                             INT baseVertex, UINT minIndex, UINT numVerts, UINT startIndex, UINT primCount, UINT w, UINT h)
    {
        if (!EnsureTargets(dev, w, h)) return;

        IDirect3DSurface9* rt = nullptr, * ds = nullptr;
        IDirect3DPixelShader9* shader = nullptr;
        D3DVIEWPORT9 vp{}; RECT sc{};
        if (FAILED(dev->GetRenderTarget(0, &rt)) || !rt) return;
        dev->GetDepthStencilSurface(&ds);
        dev->GetViewport(&vp);
        dev->GetScissorRect(&sc);
        dev->GetPixelShader(&shader);
        DWORD zEnable, zWrite, fog, factor, blend, stencil, alphaTest, colorWrite, srgb, cOp, cArg, aOp, aArg, cOp1;
        dev->GetRenderState(D3DRS_ZENABLE, &zEnable);
        dev->GetRenderState(D3DRS_ZWRITEENABLE, &zWrite);
        dev->GetRenderState(D3DRS_FOGENABLE, &fog);
        dev->GetRenderState(D3DRS_TEXTUREFACTOR, &factor);
        dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
        dev->GetRenderState(D3DRS_STENCILENABLE, &stencil);
        dev->GetRenderState(D3DRS_ALPHATESTENABLE, &alphaTest);
        dev->GetRenderState(D3DRS_COLORWRITEENABLE, &colorWrite);
        dev->GetRenderState(D3DRS_SRGBWRITEENABLE, &srgb);
        dev->GetTextureStageState(0, D3DTSS_COLOROP, &cOp);
        dev->GetTextureStageState(0, D3DTSS_COLORARG1, &cArg);
        dev->GetTextureStageState(0, D3DTSS_ALPHAOP, &aOp);
        dev->GetTextureStageState(0, D3DTSS_ALPHAARG1, &aArg);
        dev->GetTextureStageState(1, D3DTSS_COLOROP, &cOp1);

        if (SUCCEEDED(dev->SetRenderTarget(0, g_maskSurf)))
        {
            dev->SetDepthStencilSurface(nullptr);                       // no depth test: full shape, also behind walls
            if (g_maskNeedsClear) { dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0x00000000, 1.f, 0); g_maskNeedsClear = false; }
            dev->SetViewport(&vp);                                      // switching the target resets both
            dev->SetScissorRect(&sc);

            dev->SetPixelShader(nullptr);
            dev->SetRenderState(D3DRS_ZENABLE, FALSE);
            dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
            dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
            dev->SetRenderState(D3DRS_STENCILENABLE, FALSE);
            dev->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE);
            dev->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
            dev->SetRenderState(D3DRS_SRGBWRITEENABLE, FALSE);
            dev->SetRenderState(D3DRS_TEXTUREFACTOR, 0xFFFFFFFF);       // solid white
            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
            dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
            dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);

            original(dev, type, baseVertex, minIndex, numVerts, startIndex, primCount);
            g_maskUsed = true;

            // Second picture: the same piece again, but tested against the game's
            // own depth (walls), so it only holds what you can really see. Needs
            // a depth buffer that fits our picture (same size, no anti-aliasing).
            bool depthFits = false;
            if (ds)
            {
                D3DSURFACE_DESC dd{};
                depthFits = SUCCEEDED(ds->GetDesc(&dd)) && dd.MultiSampleType == D3DMULTISAMPLE_NONE && dd.Width >= w && dd.Height >= h;
                if (!g_visLogged)
                {
                    g_visLogged = true;
                    DWORD zf = 0; dev->GetRenderState(D3DRS_ZFUNC, &zf);
                    Log::Write("[CHAMS] outline: depth buffer %ux%u, anti-aliasing %d, game depth test %u, enabled %u -> visible / hidden colours %s",
                               dd.Width, dd.Height, (int)dd.MultiSampleType, (unsigned)zf, (unsigned)zEnable, depthFits ? "ON" : "OFF (one colour)");
                }
            }
            if (depthFits && zEnable && SUCCEEDED(dev->SetRenderTarget(0, g_visSurf)))
            {
                dev->SetDepthStencilSurface(ds);
                if (g_visNeedsClear) { dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0x00000000, 1.f, 0); g_visNeedsClear = false; }
                dev->SetViewport(&vp);
                dev->SetScissorRect(&sc);
                dev->SetRenderState(D3DRS_ZENABLE, zEnable);            // the game's own depth test ...
                dev->SetRenderState(D3DRS_ZWRITEENABLE, FALSE);         // ... without changing the depth
                original(dev, type, baseVertex, minIndex, numVerts, startIndex, primCount);
                g_visUsed = true;
            }

            dev->SetRenderTarget(0, rt);
            dev->SetDepthStencilSurface(ds);
            dev->SetViewport(&vp);
            dev->SetScissorRect(&sc);
        }

        dev->SetRenderState(D3DRS_ZENABLE, zEnable);
        dev->SetRenderState(D3DRS_ZWRITEENABLE, zWrite);
        dev->SetRenderState(D3DRS_FOGENABLE, fog);
        dev->SetRenderState(D3DRS_TEXTUREFACTOR, factor);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, blend);
        dev->SetRenderState(D3DRS_STENCILENABLE, stencil);
        dev->SetRenderState(D3DRS_ALPHATESTENABLE, alphaTest);
        dev->SetRenderState(D3DRS_COLORWRITEENABLE, colorWrite);
        dev->SetRenderState(D3DRS_SRGBWRITEENABLE, srgb);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, cOp);
        dev->SetTextureStageState(0, D3DTSS_COLORARG1, cArg);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, aOp);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, aArg);
        dev->SetTextureStageState(1, D3DTSS_COLOROP, cOp1);
        dev->SetPixelShader(shader);
        if (shader) shader->Release();
        if (ds) ds->Release();
        rt->Release();
    }

    struct QVtx { float x, y, z, rhw; D3DCOLOR c; float u, v; };
    static void Quad(IDirect3DDevice9* dev, float x, float y, float w, float h, D3DCOLOR c)
    {
        float x0 = x - 0.5f, y0 = y - 0.5f, x1 = x + w - 0.5f, y1 = y + h - 0.5f;
        QVtx v[4] = { { x0, y0, 0.f, 1.f, c, 0.f, 0.f }, { x1, y0, 0.f, 1.f, c, 1.f, 0.f },
                      { x0, y1, 0.f, 1.f, c, 0.f, 1.f }, { x1, y1, 0.f, 1.f, c, 1.f, 1.f } };
        dev->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, v, sizeof(QVtx));
    }

    // Once per frame, from the overlay: mask -> rim -> onto the screen.
    static void ComposeOutline(IDirect3DDevice9* dev)
    {
        g_maskNeedsClear = true;                         // the next frame starts with an empty mask
        if (!g_maskUsed || !g_maskSurf || !g_rimSurf) return;
        g_maskUsed = false;

        IDirect3DStateBlock9* sb = nullptr;
        dev->CreateStateBlock(D3DSBT_ALL, &sb);
        IDirect3DSurface9* rt = nullptr, * ds = nullptr;
        D3DVIEWPORT9 vp{};
        dev->GetRenderTarget(0, &rt);
        dev->GetDepthStencilSurface(&ds);
        dev->GetViewport(&vp);

        dev->SetPixelShader(nullptr);
        dev->SetVertexShader(nullptr);
        dev->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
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
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        dev->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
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

        int sw = 0, sh = 0;
        Menu::RenderTargetSize(sw, sh);
        if (sw < 16 || sh < 16) { sw = (int)vp.Width; sh = (int)vp.Height; }
        float mw = (float)g_maskW, mh = (float)g_maskH;
        float t = (float)(g_cfg.outlineWidth < 1 ? 1 : g_cfg.outlineWidth > 12 ? 12 : g_cfg.outlineWidth);
        float k = t * 0.7071f;
        const float off[8][2] = { { t, 0 }, { -t, 0 }, { 0, t }, { 0, -t }, { k, k }, { -k, k }, { k, -k }, { -k, -k } };
        int fill = g_cfg.style == 2 ? (g_cfg.fillOpacity < 0 ? 0 : g_cfg.fillOpacity > 100 ? 100 : g_cfg.fillOpacity) : 0;

        // One layer: shape -> rim (in the hidden rim picture) -> rim (+ fill) onto the screen
        auto layer = [&](IDirect3DTexture9* shape, D3DCOLOR colour)
        {
            colour &= 0x00FFFFFF;
            if (SUCCEEDED(dev->SetRenderTarget(0, g_rimSurf)))
            {
                dev->SetDepthStencilSurface(nullptr);
                dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0x00000000, 1.f, 0);
                dev->SetTexture(0, shape);
                dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ONE);           // add the 8 shifted copies up
                dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_ONE);
                for (int i = 0; i < 8; ++i) Quad(dev, off[i][0], off[i][1], mw, mh, 0xFFFFFFFF);
                dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_ZERO);          // erase the middle: only the rim stays
                dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
                Quad(dev, 0.f, 0.f, mw, mh, 0xFFFFFFFF);
            }
            dev->SetRenderTarget(0, rt);
            dev->SetDepthStencilSurface(ds);
            dev->SetViewport(&vp);
            dev->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            dev->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            dev->SetTexture(0, g_rimTex);
            Quad(dev, 0.f, 0.f, (float)sw, (float)sh, colour | 0xFF000000);
            if (fill > 0)                                                    // glow fill: the shape itself, see-through
            {
                dev->SetTexture(0, shape);
                Quad(dev, 0.f, 0.f, (float)sw, (float)sh, colour | ((DWORD)(fill * 255 / 100) << 24));
            }
        };

        D3DCOLOR visible = Esp::FadedColor(g_cfg.colorVisible, g_cfg.fadeVisible);
        D3DCOLOR hidden  = Esp::FadedColor(g_cfg.colorHidden, g_cfg.fadeHidden);
        bool haveVisible = g_visUsed && g_visSurf;
        g_visUsed = false; g_visNeedsClear = true;
        if (haveVisible)
        {
            // everything in the "behind walls" colour first (if wanted), then the parts in view on top
            if (g_cfg.throughWalls) layer(g_maskTex, hidden);
            layer(g_visTex, visible);
        }
        else layer(g_maskTex, visible);                                      // no usable depth: one colour
        dev->SetTexture(0, nullptr);

        if (rt) rt->Release();
        if (ds) ds->Release();
        if (sb) { sb->Apply(); sb->Release(); }
    }
#else
    static void ReleaseTargets() {}
    static void DrawIntoMask(tDraw, IDirect3DDevice9*, D3DPRIMITIVETYPE, INT, UINT, UINT, UINT, UINT, UINT, UINT) {}
    static void ComposeOutline(IDirect3DDevice9*) {}
#endif

    void OnDeviceReset() { ReleaseTargets(); }      // our hidden pictures must be gone before the device resets
    void Shutdown()      { ReleaseTargets(); }

    HRESULT OnDraw(tDraw original, IDirect3DDevice9* dev, D3DPRIMITIVETYPE type,
                   INT baseVertex, UINT minIndex, UINT numVerts, UINT startIndex, UINT primCount)
    {
        int kind = EnemyDraw(dev);
        if (!g_active || !g_numTextures) kind = 0;
        if (kind == 0 || (kind == 2 && !g_cfg.weapons))
            return original(dev, type, baseVertex, minIndex, numVerts, startIndex, primCount);

        // Passes that write no colour (depth only / shadows) stay untouched
        DWORD colorWrite = 0;
        dev->GetRenderState(D3DRS_COLORWRITEENABLE, &colorWrite);
        bool colourTarget = false;
        UINT rtW = 0, rtH = 0;
        IDirect3DSurface9* rt = nullptr;
        if (colorWrite && dev->GetRenderTarget(0, &rt) >= 0 && rt)
        {
            D3DSURFACE_DESC d{};
            if (rt->GetDesc(&d) >= 0)
                colourTarget = d.Format == D3DFMT_A8R8G8B8 || d.Format == D3DFMT_X8R8G8B8 ||
                               d.Format == D3DFMT_A2R10G10B10 || d.Format == D3DFMT_A2B10G10R10 ||
                               d.Format == D3DFMT_A16B16G16R16F || d.Format == D3DFMT_A16B16G16R16;
            if (g_logNext)
            {
                g_logNext = false;
                char slots[80] = ""; int at = 0;
                for (int i = 0; i < SLOTS; ++i)
                    at += sprintf_s(slots + at, sizeof(slots) - at, "%d", Known(g_bound[i]));
                Log::Write("[CHAMS] coloured draw: %u vertices, %u triangles, target %ux%u format %d, colour write 0x%X, slots %s, matched slot %d",
                           numVerts, primCount, d.Width, d.Height, (int)d.Format, (unsigned)colorWrite, slots, g_lastSlot);
            }
            rtW = d.Width; rtH = d.Height;
            rt->Release();
        }
        if (!colourTarget)
            return original(dev, type, baseVertex, minIndex, numVerts, startIndex, primCount);

        InterlockedIncrement(&g_drawsThisFrame);

        // Outline style: the enemy keeps its normal look; its shape is also
        // drawn into our own hidden picture, which becomes the outline later.
        if (g_cfg.style >= 1)
        {
            DrawIntoMask(original, dev, type, baseVertex, minIndex, numVerts, startIndex, primCount, rtW, rtH);
            return original(dev, type, baseVertex, minIndex, numVerts, startIndex, primCount);
        }

        // remember what we change
        IDirect3DPixelShader9* shader = nullptr;
        dev->GetPixelShader(&shader);
        DWORD zEnable, zFunc, fog, factor, blend, cOp, cArg, aOp, aArg, cOp1;
        dev->GetRenderState(D3DRS_ZENABLE, &zEnable);
        dev->GetRenderState(D3DRS_ZFUNC, &zFunc);
        dev->GetRenderState(D3DRS_FOGENABLE, &fog);
        dev->GetRenderState(D3DRS_TEXTUREFACTOR, &factor);
        dev->GetRenderState(D3DRS_ALPHABLENDENABLE, &blend);
        dev->GetTextureStageState(0, D3DTSS_COLOROP, &cOp);
        dev->GetTextureStageState(0, D3DTSS_COLORARG1, &cArg);
        dev->GetTextureStageState(0, D3DTSS_ALPHAOP, &aOp);
        dev->GetTextureStageState(0, D3DTSS_ALPHAARG1, &aArg);
        dev->GetTextureStageState(1, D3DTSS_COLOROP, &cOp1);

        // plain colour: no pixel shader, the colour comes from "texture factor"
        dev->SetPixelShader(nullptr);
        dev->SetRenderState(D3DRS_FOGENABLE, FALSE);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TFACTOR);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TFACTOR);
        dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);

        HRESULT hr = 0;
        if (g_cfg.throughWalls)
        {
            dev->SetRenderState(D3DRS_ZENABLE, FALSE);                         // ignore walls
            dev->SetRenderState(D3DRS_TEXTUREFACTOR, Esp::FadedColor(g_cfg.colorHidden, g_cfg.fadeHidden) | 0xFF000000);
            original(dev, type, baseVertex, minIndex, numVerts, startIndex, primCount);
        }
        // Only where really visible: with the game's OWN depth test. (Forcing
        // "nearer or equal" here was wrong if the game stores depth the other
        // way round - then everything behind a wall passed as well.)
        dev->SetRenderState(D3DRS_ZENABLE, zEnable ? zEnable : TRUE);
        dev->SetRenderState(D3DRS_ZFUNC, zFunc);
        if (g_logStates)
        {
            g_logStates = false;
            Log::Write("[CHAMS] flat: game depth test %u (2 less, 4 less-equal, 5 greater, 7 greater-equal, 3 equal, 8 always), enabled %u",
                       (unsigned)zFunc, (unsigned)zEnable);
        }
        dev->SetRenderState(D3DRS_TEXTUREFACTOR, Esp::FadedColor(g_cfg.colorVisible, g_cfg.fadeVisible) | 0xFF000000);
        hr = original(dev, type, baseVertex, minIndex, numVerts, startIndex, primCount);

        // put everything back
        dev->SetRenderState(D3DRS_ZENABLE, zEnable);
        dev->SetRenderState(D3DRS_ZFUNC, zFunc);
        dev->SetRenderState(D3DRS_FOGENABLE, fog);
        dev->SetRenderState(D3DRS_TEXTUREFACTOR, factor);
        dev->SetRenderState(D3DRS_ALPHABLENDENABLE, blend);
        dev->SetTextureStageState(0, D3DTSS_COLOROP, cOp);
        dev->SetTextureStageState(0, D3DTSS_COLORARG1, cArg);
        dev->SetTextureStageState(0, D3DTSS_ALPHAOP, aOp);
        dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, aArg);
        dev->SetTextureStageState(1, D3DTSS_COLOROP, cOp1);
        dev->SetPixelShader(shader);
        if (shader) shader->Release();
        return hr;
    }
}
