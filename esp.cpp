// =====================================================================
//  ESP for MW3 Survival bots / dogs / allies.
//
//  Where things are in memory (layouts and code signatures from cragson's
//  mw3-surviv0r, BSD-3: https://github.com/cragson/mw3-surviv0r):
//
//  CAMERA ("refdef")
//    +0x08 int   width, +0x0C int height
//    +0x10 float tanHalfFovX, tanHalfFovY
//    +0x18 float position[3]
//    +0x24 float axis[3][3]      forward, left, up
//
//  GAME ENTITIES - one array, 0x270 bytes each, entity #0 = you
//    +0x000 int8  type           13 = soldier / dog,  2 = weapon on the ground
//    +0x01C float position[3]    feet
//    +0x084 int   client number  (links to the client entity below)
//    +0x0D4 float mid[3]         roughly the middle of the body (NOT the head)
//    +0x12A u16   class name     script-string id, e.g. "actor_enemy_dog"
//                                (found by reversing iw5sp.exe: 0x442FE0 reads
//                                 it and passes it to SL_ConvertToString 0x414290)
//    +0x150 int   health
//    +0x154 int   max health
//
//  CLIENT ENTITIES - second array, 0x194 bytes each, used for the team
//    +0x13C int8 team1, +0x13D int8 team2   -> friendly if team1 != 0 && team2 == 2
//    +0x150 int  client number
//
//  Bone positions (skeleton / aimbot / box height) come from the game's own
//  bone functions (bones.cpp). If those are unavailable, they are
//  approximated from the feet position and body height.
// =====================================================================

#include "pch.h"
#include "esp.h"
#include "icons.h"
#include "trace.h"
#include "menu.h"
#include "memory.h"
#include "offsets.h"
#include "log.h"
#include "bones.h"
#include <cmath>
#include <cctype>

namespace Esp
{
    // ---------------- layouts ----------------
    namespace L
    {
        constexpr int EntSize = 0x270, EntType = 0x00, EntPos = 0x1C, EntClientNum = 0x84,
                      EntHead = 0xD4, EntClassName = 0x12A, EntHealth = 0x150, EntMaxHealth = 0x154;

        // Script strings: text of id N = *(char**)0x196FB00 + N * 16 + 4
        constexpr uintptr_t StringTableRel = 0x196FB00 - 0x400000;
        constexpr int EntReadSize = 0x158;                 // bytes we need from each entity

        constexpr int CEntSize = 0x194, CEntTeam1 = 0x13C, CEntTeam2 = 0x13D, CEntClientNum = 0x150;
        constexpr int CEntCount = 1000;

        constexpr int RdFov = 0x10;

        constexpr int TypeHuman = 13, TypeWeapon = 2;
        constexpr int InGameState = 6;                     // connection state: fully connected
    }

    // Known addresses in YOUR game (iw5sp.exe + offset), used if a signature
    // isn't found. Camera: confirmed by the earlier scan. Entities: entity #0
    // health (+0x150) is exactly your health address 0xD97C28.
    namespace Fallback
    {
        constexpr uintptr_t RefDef   = 0x58F948;
        constexpr uintptr_t Entities = Offsets::Health - 0x150;   // 0xD97AD8
    }
    struct Camera { int x, y, w, h; float tanX, tanY; Vec3 org; Vec3 axis[3]; };

    static bool      g_init = false, g_ready = false;
    static uintptr_t g_refdef = 0, g_ents = 0, g_entCountAddr = 0, g_cents = 0, g_connState = 0;
    static Settings  g_cfg;
    static int       g_drawnEnemies = 0, g_drawnAllies = 0;
    static bool      g_inGame = true;

    // ---------------- colours ----------------
    const char* const COLOR_NAMES[NUM_COLORS] =
        { "Red", "Orange", "Yellow", "Green", "Cyan", "Blue", "Purple", "Pink", "White" };

    D3DCOLOR PaletteColor(int i)
    {
        static const D3DCOLOR c[NUM_COLORS] = {
            D3DCOLOR_ARGB(255, 255,  50,  50),   // Red
            D3DCOLOR_ARGB(255, 255, 150,   0),   // Orange
            D3DCOLOR_ARGB(255, 255, 220,  40),   // Yellow
            D3DCOLOR_ARGB(255,  60, 230,  60),   // Green
            D3DCOLOR_ARGB(255,  40, 220, 255),   // Cyan
            D3DCOLOR_ARGB(255,  60, 110, 255),   // Blue
            D3DCOLOR_ARGB(255, 170,  70, 255),   // Purple
            D3DCOLOR_ARGB(255, 255, 100, 200),   // Pink
            D3DCOLOR_ARGB(255, 255, 255, 255),   // White
        };
        return c[(i < 0 || i >= NUM_COLORS) ? 0 : i];
    }

    // A colour setting with its optional fade: 0 = no fade, 1..NUM_COLORS =
    // glide back and forth to that colour, NUM_COLORS + 1 = rainbow.
    static D3DCOLOR Shade(int color, int fade)
    {
        D3DCOLOR a = PaletteColor(color);
        if (fade <= 0) return a;
        int speed = g_cfg.fadeSpeed < 1 ? 1 : g_cfg.fadeSpeed;
        float t = (float)(GetTickCount() % 1000000) * 0.001f * (float)speed * 0.1f;     // cycles
        if (fade > NUM_COLORS)
        {
            // rainbow: walk around the colour wheel
            float h = (t - floorf(t)) * 6.f;
            float x = 1.f - fabsf(fmodf(h, 2.f) - 1.f);
            float r = 0.f, g = 0.f, b = 0.f;
            if      (h < 1.f) { r = 1.f; g = x; }
            else if (h < 2.f) { r = x; g = 1.f; }
            else if (h < 3.f) { g = 1.f; b = x; }
            else if (h < 4.f) { g = x; b = 1.f; }
            else if (h < 5.f) { r = x; b = 1.f; }
            else              { r = 1.f; b = x; }
            return D3DCOLOR_ARGB(255, (int)(r * 255.f), (int)(g * 255.f), (int)(b * 255.f));
        }
        D3DCOLOR b = PaletteColor(fade - 1);
        float k = 0.5f - 0.5f * cosf(t * 6.2831853f);                                    // 0 -> 1 -> 0, smooth
        auto mix = [&](int shift) { int x = (a >> shift) & 0xFF, y = (b >> shift) & 0xFF; return (int)(x + (y - x) * k); };
        return D3DCOLOR_ARGB(255, mix(16), mix(8), mix(0));
    }
    D3DCOLOR FadedColor(int index, int fade) { return Shade(index, fade); }

#define COL(name) Shade(g_cfg.color##name, g_cfg.fade##name)

    static const D3DCOLOR WHITE  = D3DCOLOR_ARGB(255, 255, 255, 255);
    static const D3DCOLOR YELLOW = D3DCOLOR_ARGB(255, 255, 220,  40);
    static const D3DCOLOR SHADOW = D3DCOLOR_ARGB(170,   0,   0,   0);

    // =================================================================
    //  Helpers
    // =================================================================
    static bool SafeCopy(void* dst, uintptr_t src, size_t n)
    {
        __try { memcpy(dst, (const void*)src, n); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    template<typename T> static T At(const uint8_t* buf, int off) { T v; memcpy(&v, buf + off, sizeof(T)); return v; }

    static std::string AddrText(uintptr_t a)
    {
        char buf[48];
        uintptr_t base = Mem::GameBase();
        if (a >= base && a < base + 0x4000000) sprintf_s(buf, "iw5sp.exe+%X", (unsigned)(a - base));
        else                                   sprintf_s(buf, "0x%08X", (unsigned)a);
        return buf;
    }

    // Find an address through a code signature: the pattern matches an
    // instruction that contains the address as a 4-byte value at `immOffset`.
    static uintptr_t FromSignature(const char* name, const char* sig, int immOffset, uintptr_t fallbackRel)
    {
        uintptr_t hit = Mem::FindPattern(sig);
        uintptr_t v   = hit ? Mem::Read<uint32_t>(hit + immOffset, 0) : 0;
        Log::Write("[ESP] %-15s signature %s -> %s", name, hit ? "found    " : "NOT found",
                   v ? AddrText(v).c_str() : "-");

        if (fallbackRel)
        {
            uintptr_t fb = Mem::Game(fallbackRel);
            if (!v)
            {
                v = fb;
                Log::Write("[ESP] %-15s using known address %s", name, AddrText(v).c_str());
            }
            else if (v != fb)
                Log::Write("[ESP] %-15s NOTE: differs from known address %s", name, AddrText(fb).c_str());
        }
        return v;
    }

    void Init()
    {
        g_init = true;
        Log::Write("[ESP] ---- finding addresses ----");
        g_refdef       = FromSignature("camera",          "BA ? ? ? ? C6 85",               1, Fallback::RefDef);
        g_ents         = FromSignature("entities",        "BF ? ? ? ? 7E 2A",               1, Fallback::Entities);
        g_entCountAddr = FromSignature("entity count",    "8B 0D ? ? ? ? 55 56",            2, 0);
        g_cents        = FromSignature("client entities", "BE ? ? ? ? EB 03 8D 49 00 85 F6", 1, 0);
        g_connState    = FromSignature("connection",      "8B 35 ? ? ? ? 83 FE 06",         2, 0);

        // Sanity check: entity #0 is you, so its health must be your health address
        Log::Write("[ESP] entity #0 health address %s your health address (%s)",
                   g_ents + L::EntHealth == Mem::Game(Offsets::Health) ? "MATCHES" : "does NOT match",
                   AddrText(Mem::Game(Offsets::Health)).c_str());

        g_ready = g_refdef && g_ents;
        Log::Write("[ESP] ready: %s", g_ready ? "yes" : "no");
    }

    bool Ready() { return g_ready; }
    Settings& Config() { return g_cfg; }

    static void LogSizes(const Camera* c)
    {
        int rw, rh, bw, bh;
        Menu::RenderTargetSize(rw, rh);
        Menu::BackBufferSize(bw, bh);
        Log::Write("[ESP] sizes: drawing area %d x %d | back buffer %d x %d | game view %s",
                   rw, rh, bw, bh,
                   c ? (std::to_string(c->w) + " x " + std::to_string(c->h) + " at " +
                        std::to_string(c->x) + "," + std::to_string(c->y)).c_str() : "?");
    }

    static bool ReadCamera(Camera& c)
    {
        int   r[4];
        float v[14];
        if (!SafeCopy(r, g_refdef, sizeof(r))) return false;                // x, y, width, height
        if (!SafeCopy(v, g_refdef + L::RdFov, sizeof(v))) return false;   // fov(2) + org(3) + axis(9)
        c.x = r[0]; c.y = r[1]; c.w = r[2]; c.h = r[3];
        c.tanX = v[0]; c.tanY = v[1];
        c.org  = { v[2], v[3], v[4] };
        for (int k = 0; k < 3; ++k) c.axis[k] = { v[5 + k * 3], v[6 + k * 3], v[7 + k * 3] };
        return c.tanX > 0.05f && c.tanY > 0.05f && c.org.x == c.org.x;
    }

    // Position relative to the camera: forward / left / up (game units)
    static void CameraSpace(const Camera& c, const Vec3& p, float& fwd, float& left, float& up)
    {
        float dx = p.x - c.org.x, dy = p.y - c.org.y, dz = p.z - c.org.z;
        fwd  = dx * c.axis[0].x + dy * c.axis[0].y + dz * c.axis[0].z;
        left = dx * c.axis[1].x + dy * c.axis[1].y + dz * c.axis[1].z;
        up   = dx * c.axis[2].x + dy * c.axis[2].y + dz * c.axis[2].z;
    }

    // Pixel area the game's 3D view covers on the surface we draw into
    static void ViewRect(const Camera& c, float& X0, float& Y0, float& W, float& H)
    {
        X0 = Y0 = W = H = 0.f;
        if (g_cfg.screenMode == 1 && c.w >= 320 && c.w <= 16384 && c.h >= 200 && c.h <= 16384)
        { X0 = (float)c.x; Y0 = (float)c.y; W = (float)c.w; H = (float)c.h; }
        else if (g_cfg.screenMode == 2)
        { int bw, bh; Menu::BackBufferSize(bw, bh); W = (float)bw; H = (float)bh; }
        if (W < 1.f || H < 1.f) { W = (float)Menu::ScreenWidth(); H = (float)Menu::ScreenHeight(); }
    }

    static bool WorldToScreen(const Camera& c, const Vec3& p, float& sx, float& sy)
    {
        float fwd, left, up;
        CameraSpace(c, p, fwd, left, up);
        if (fwd < 1.f) return false;                                     // behind the camera
        float X0, Y0, W, H;
        ViewRect(c, X0, Y0, W, H);
        sx = X0 + W * 0.5f * (1.f - left / (fwd * c.tanX));
        sy = Y0 + H * 0.5f * (1.f - up   / (fwd * c.tanY));
        return sx > -W && sx < 2.f * W && sy > -H && sy < 2.f * H;
    }

    static int EntityCount()
    {
        int n = g_entCountAddr ? Mem::Read<int>(g_entCountAddr, 0) : 0;
        if (n <= 0 || n > 2048) n = 1024;
        return n;
    }

    // Which client numbers are friendly (from the client entity list)
    static uint8_t g_friendly[2048];
    static void BuildTeamTable()
    {
        memset(g_friendly, 0, sizeof(g_friendly));
        if (!g_cents) return;
        static uint8_t seen[2048];
        memset(seen, 0, sizeof(seen));
        uint8_t buf[L::CEntClientNum + 4];
        for (int i = 0; i < L::CEntCount; ++i)
        {
            if (!SafeCopy(buf, g_cents + (uintptr_t)i * L::CEntSize, sizeof(buf))) break;
            int cn = At<int>(buf, L::CEntClientNum);
            if (cn < 0 || cn >= 2048 || seen[cn]) continue;     // first match wins
            seen[cn] = 1;
            if (At<int8_t>(buf, L::CEntTeam1) != 0 && At<int8_t>(buf, L::CEntTeam2) == 2)
                g_friendly[cn] = 1;
        }
    }

    // =================================================================
    //  Reading the game (once per frame)
    // =================================================================
    static Camera g_cam;          // camera used for drawing (may be a few frames old, see cameraDelay)
    static Camera g_camLive;      // newest camera (used by the aimbot's aim math)
    static Camera g_camHist[8];   // last cameras, newest at g_camHistAt
    static int    g_camHistAt = 0, g_camHistLen = 0;
    static bool   g_camOk = false;
    static Target g_targets[256];      static int g_numTargets = 0;
    static Vec3   g_weaponPos[128];    static float g_weaponM[128]; static int g_numWeapons = 0;
    static char   g_weaponClass[128][48];                 // raw class name, for the icon lookup
    static char   g_weaponName[128][24];                  // "AK47", "MP5" ... ("GUN" if unknown)
    struct Explosive { Vec3 pos; float m; char label[16]; };
    static Explosive g_explosives[96];  static int g_numExplosives = 0;
    static unsigned g_lastFrame = 0xFFFFFFFF;

    // Body height: +0xD4 is roughly the MIDDLE of the body, not the head -
    // so the full height is about twice the distance from the feet to it.
    // That also makes boxes shrink for crouching / prone bots.
    static float BodyHeight(const Vec3& feet, const Vec3& mid)
    {
        if (g_cfg.boxHeightMode == 1) return 72.f;                    // "Standing": fixed
        float dz = mid.z - feet.z;
        if (!(dz > 5.f && dz < 80.f)) return 72.f;                    // no usable value
        float h = dz * 2.f;
        return h < 20.f ? 20.f : (h > 80.f ? 80.f : h);
    }

    // ---- bot type from the class name ----
    static void ReadClassName(unsigned id, char* out, size_t outSize)
    {
        out[0] = 0;
        if (!id || id > 0xFFFF) return;
        uintptr_t table = Mem::Read<uintptr_t>(Mem::Game(L::StringTableRel), 0);
        if (!table) return;
        char buf[64];
        if (!SafeCopy(buf, table + (uintptr_t)id * 16 + 4, sizeof(buf))) return;
        buf[sizeof(buf) - 1] = 0;
        size_t n = 0;
        for (; n + 1 < outSize && buf[n] >= 32 && buf[n] < 127; ++n) out[n] = buf[n];
        out[n] = 0;
    }

    // Turn "actor_enemy_so_juggernaut_riotshield" into "Riot Juggernaut" etc.
    // Unknown names fall back to the class name without "actor_" / "enemy_".
    // Is this class name a vehicle (helicopter etc.)? Lower-cases into `low`.
    static bool IsVehicleClass(const char* cls)
    {
        char low[48]; size_t i = 0;
        for (; cls[i] && i + 1 < sizeof(low); ++i) low[i] = (char)tolower((unsigned char)cls[i]);
        low[i] = 0;
        // helicopters only - plain "vehicle" entities are also used for props high up in the sky
        // Transport helicopters are not targets: the Mi-17 only drops juggernauts
        // and cannot be shot down, the Blackhawk brings your own squad.
        if (strstr(low, "mi17") || strstr(low, "blackhawk")) return false;
        static const char* const words[] = { "heli", "chopper", "littlebird", "hind", "mi24", "apache", "cobra" };
        for (const char* w : words) if (strstr(low, w)) return true;
        return false;
    }

    static bool IsFriendlyClass(const char* cls)
    {
        char low[48]; size_t i = 0;
        for (; cls[i] && i + 1 < sizeof(low); ++i) low[i] = (char)tolower((unsigned char)cls[i]);
        low[i] = 0;
        if (strstr(low, "ally") || strstr(low, "allies") || strstr(low, "friendly") || strstr(low, "player")) return true;
        // Survival names its bots "actor_enemy_..." / "actor_ally_...". An actor
        // that is not called an enemy is treated as a teammate, to be safe.
        if (strncmp(low, "actor_", 6) == 0 && !strstr(low, "enemy")) return true;
        return false;
    }

    // "weapon_ak47_so" -> "AK47 SO"
    static void GunName(const char* cls, char* out, size_t outSize)
    {
        const char* p = cls;
        if (strncmp(p, "weapon_", 7) == 0) p += 7;
        if (strncmp(p, "iw5_", 4) == 0) p += 4;                  // "weapon_iw5_fad_mp" -> "FAD"
        size_t i = 0;
        for (; p[i] && i + 1 < outSize; ++i) out[i] = p[i] == '_' ? ' ' : (char)toupper((unsigned char)p[i]);
        out[i] = 0;
        if (i > 3 && (strcmp(out + i - 3, " MP") == 0 || strcmp(out + i - 3, " SP") == 0)) out[i - 3] = 0;
        if (i == 0) strncpy_s(out, outSize, "GUN", _TRUNCATE);
    }

    // Claymores, gas canisters, mines, grenades: label for the class name, or null
    static const char* ExplosiveLabel(const char* cls)
    {
        char low[48]; size_t i = 0;
        for (; cls[i] && i + 1 < sizeof(low); ++i) low[i] = (char)tolower((unsigned char)cls[i]);
        low[i] = 0;
        if (strncmp(low, "actor_", 6) == 0 || strncmp(low, "weapon_", 7) == 0) return nullptr;   // bots / guns on the ground
        if (strstr(low, "claymore"))                          return "Claymore";
        if (strstr(low, "canister") || strstr(low, "gas"))    return "Gas";
        if (strstr(low, "c4"))                                return "C4";
        if (strstr(low, "betty") || strstr(low, "mine"))      return "Mine";
        if (strstr(low, "grenade") || strstr(low, "explos"))  return "Explosive";
        return nullptr;
    }

    // Objects the survival script places for the enemies (claymores, the gas
    // canister of the chemical bots ...) are all plain "script_model" objects
    // with 100000 health. What tells them apart is the 3D model they use.
    // Fills `out` with the label; every new model name is logged once.
    static void PlacedObjectLabel(int entNum, char* out, size_t outSize)
    {
        char model[64];
        if (!Bones::ModelName(entNum, model, sizeof(model)))
        {
            strncpy_s(out, outSize, "Explosive", _TRUNCATE);     // model not known (not drawn yet)
            return;
        }
        char low[64]; size_t i = 0;
        for (; model[i] && i + 1 < sizeof(low); ++i) low[i] = (char)tolower((unsigned char)model[i]);
        low[i] = 0;

        static char seen[16][64]; static int numSeen = 0;
        bool known = false;
        for (int k = 0; k < numSeen; ++k) if (strcmp(seen[k], low) == 0) { known = true; break; }
        if (!known && numSeen < 16)
        {
            strncpy_s(seen[numSeen++], sizeof(seen[0]), low, _TRUNCATE);
            Log::Write("[ESP] placed object #%d uses model \"%s\"", entNum, model);
        }

        const char* label = nullptr;
        if      (strstr(low, "claymore"))                                   label = "Claymore";
        else if (strstr(low, "gas") || strstr(low, "canister") || strstr(low, "chem") ||
                 strstr(low, "tank") || strstr(low, "propane") || strstr(low, "oxygen")) label = "Gas";
        else if (strstr(low, "c4"))                                         label = "C4";
        else if (strstr(low, "betty") || strstr(low, "mine"))               label = "Mine";
        if (label) { strncpy_s(out, outSize, label, _TRUNCATE); return; }

        // unknown model: show its name ("weapon_xyz" -> "XYZ") so nothing is mislabelled
        const char* p = low;
        if (strncmp(p, "weapon_", 7) == 0) p += 7;
        size_t n = 0;
        for (; p[n] && n + 1 < outSize && n < 18; ++n) out[n] = p[n] == '_' ? ' ' : (char)toupper((unsigned char)p[n]);
        out[n] = 0;
        if (!n) strncpy_s(out, outSize, "Explosive", _TRUNCATE);
    }

    static void TypeLabel(const char* cls, char* out, size_t outSize)
    {
        char low[48]; size_t i = 0;
        for (; cls[i] && i + 1 < sizeof(low); ++i) low[i] = (char)tolower((unsigned char)cls[i]);
        low[i] = 0;
        auto has = [&](const char* s) { return strstr(low, s) != nullptr; };

        const char* label = nullptr;
        bool jugg = has("jugg");
        if (jugg && has("riot"))                                    label = "Riot Juggernaut";
        else if (jugg && (has("chem") || has("gas")))               label = "Chem Juggernaut";
        else if (jugg)                                              label = "Juggernaut";
        else if (has("dog"))                                        label = has("bomb") || has("c4") ? "Bomb Dog" : "Dog";
        else if (has("riot"))                                       label = "Riot Shield";
        else if (has("chem") || has("gas"))                         label = "Chemical";
        else if (has("martyr") || has("suicide") || has("bomber"))  label = "Bomber";
        else if (has("claymore"))                                   label = "Claymore";
        else if (has("sniper"))                                     label = "Sniper";
        else if (has("rpg") || has("launcher") || has("smaw"))      label = "RPG";
        else if (has("shotgun"))                                    label = "Shotgun";
        else if (has("lmg"))                                        label = "LMG";
        else if (has("smg"))                                        label = "SMG";
        else if (has("ally") || has("friendly"))                    label = "Ally";
        if (label) { strncpy_s(out, outSize, label, _TRUNCATE); return; }

        const char* s = cls;                                         // fallback: shortened class name
        if (!strncmp(s, "actor_", 6)) s += 6;
        if (!strncmp(s, "enemy_", 6)) s += 6;
        strncpy_s(out, outSize, *s ? s : "?", _TRUNCATE);
    }

    static bool UseRealBones() { return g_cfg.boneSource == 0 && Bones::Init(); }

    static bool RealBone(const Target& t, Bones::Id id, Vec3& out)
    {
        if (!UseRealBones()) return false;
        float f[3] = { t.feet.x, t.feet.y, t.feet.z }, o[3];
        if (!Bones::Get(t.entNum, id, f, o)) return false;
        out = { o[0], o[1], o[2] };
        return true;
    }

    static void Collect()
    {
        g_numTargets = g_numWeapons = g_numExplosives = 0;
        BuildTeamTable();

        int count = EntityCount();
        uint8_t e[L::EntReadSize];
        for (int j = 1; j < count; ++j)                         // #0 is you
        {
            if (!SafeCopy(e, g_ents + (uintptr_t)j * L::EntSize, sizeof(e))) break;
            int  type = At<int8_t>(e, L::EntType);
            Vec3 feet = At<Vec3>(e, L::EntPos);
            float dx = feet.x - g_cam.org.x, dy = feet.y - g_cam.org.y, dz = feet.z - g_cam.org.z;
            float meters = sqrtf(dx * dx + dy * dy + dz * dz) * 0.0254f;   // 1 unit = 1 inch
            if (g_cfg.maxDistance > 0 && meters > (float)g_cfg.maxDistance) continue;

            if (type == L::TypeWeapon)
            {
                if (g_numWeapons < 128)
                {
                    char cls[48];
                    ReadClassName(At<uint16_t>(e, L::EntClassName), cls, sizeof(cls));
                    GunName(cls, g_weaponName[g_numWeapons], sizeof(g_weaponName[0]));
                    strncpy_s(g_weaponClass[g_numWeapons], sizeof(g_weaponClass[0]), cls, _TRUNCATE);
                    g_weaponPos[g_numWeapons] = feet; g_weaponM[g_numWeapons++] = meters;
                }
                continue;
            }
            int hp = At<int>(e, L::EntHealth), maxHp = At<int>(e, L::EntMaxHealth);
            if (type != L::TypeHuman)
            {
                char cls[48];
                ReadClassName(At<uint16_t>(e, L::EntClassName), cls, sizeof(cls));
                if (!cls[0]) continue;

                // Claymores, gas canisters, mines, grenades
                if (g_cfg.explosives || g_cfg.aimObjects)
                {
                    const char* label = ExplosiveLabel(cls);
                    // Claymores placed by enemies are plain "script_model" objects.
                    // What sets them apart: the script makes them damageable with
                    // 100000 health (seen in two logs, one such object each time).
                    // Which one it is comes from its model (PlacedObjectLabel).
                    char placed[24];
                    if (!label && strcmp(cls, "script_model") == 0 && hp >= 90000 && hp <= 100000)
                    {
                        PlacedObjectLabel(j, placed, sizeof(placed));
                        label = placed;
                    }
                    if (label && !(feet.x == 0.f && feet.y == 0.f && feet.z == 0.f))
                    {
                        if (g_cfg.explosives && g_numExplosives < 96)
                        {
                            Explosive& x = g_explosives[g_numExplosives++];
                            x.pos = feet; x.m = meters;
                            strncpy_s(x.label, sizeof(x.label), label, _TRUNCATE);
                        }
                        // For the aimbot: only the objects the enemies placed (label == placed),
                        // never your own claymores, and only claymores / gas canisters.
                        if (g_cfg.aimObjects && label == placed && g_numTargets < 256 &&
                            (strcmp(label, "Claymore") == 0 || strcmp(label, "Gas") == 0))
                        {
                            Target o;
                            o.entNum = j; o.feet = feet; o.object = true;
                            o.height = 12.f; o.hp = hp; o.maxHp = maxHp > 0 ? maxHp : hp;
                            o.ally = false; o.downed = false; o.meters = meters;
                            strncpy_s(o.className, sizeof(o.className), cls, _TRUNCATE);
                            strncpy_s(o.type, sizeof(o.type), label, _TRUNCATE);
                            g_targets[g_numTargets++] = o;
                        }
                        continue;
                    }
                }

                // Helicopters are a different entity type. Take any living
                // entity whose class name says it is one.
                if (!g_cfg.vehicles || hp <= 0 || hp > 1000000) continue;
                if (!IsVehicleClass(cls)) continue;
                // The game gives vehicles 20000 extra health and counts them as
                // destroyed once they drop below that (seen in the log: an attack
                // helicopter starts at 21500 and is crashing at 19934). So its
                // real health is whatever is above 20000.
                if (maxHp > 20000)
                {
                    if (hp <= 20000) continue;                   // destroyed / crashing
                    hp -= 20000; maxHp -= 20000;
                }
                Target v;
                v.entNum = j; v.feet = feet; v.vehicle = true;
                v.height = 110.f;
                v.hp = hp; v.maxHp = maxHp > 0 ? maxHp : hp;
                v.ally = IsFriendlyClass(cls); v.downed = false; v.meters = meters;
                strncpy_s(v.className, sizeof(v.className), cls, _TRUNCATE);
                strncpy_s(v.type, sizeof(v.type), "Helicopter", _TRUNCATE);
                if (g_numTargets < 256) g_targets[g_numTargets++] = v;
                continue;
            }
            if (hp <= 0) continue;
            int  cn   = At<int>(e, L::EntClientNum);
            bool ally = (cn >= 0 && cn < 2048) && g_friendly[cn];

            Target t;
            t.entNum = j;
            t.feet   = feet;
            float h  = BodyHeight(feet, At<Vec3>(e, L::EntHead));
            if (g_cfg.boxHeightMode == 0)
            {
                Vec3 head;                                       // real head -> exact height
                if (RealBone(t, Bones::Head, head) && head.z - feet.z > 8.f && head.z - feet.z < 90.f)
                    h = head.z - feet.z + 8.f;
            }
            t.height = h * (g_cfg.boxScale / 100.f);
            t.hp = hp; t.maxHp = maxHp; t.ally = ally;
            ReadClassName(At<uint16_t>(e, L::EntClassName), t.className, sizeof(t.className));
            TypeLabel(t.className, t.type, sizeof(t.type));
            // Teammate check by class name (the client-number table alone misses
            // the allied squads you can call in)
            if (!t.ally && IsFriendlyClass(t.className)) t.ally = true;
            t.downed = (hp == 1 && maxHp == 1);
            t.meters = meters;
            if (g_numTargets < 256) g_targets[g_numTargets++] = t;
        }
    }

    uintptr_t EntityAddress(int entNum)
    {
        if (!g_ready || !g_ents || entNum < 0 || entNum >= 2048) return 0;
        return g_ents + (uintptr_t)entNum * L::EntSize;
    }

    const float* LiveForward()
    {
        if (!g_ready || !g_refdef) return nullptr;
        return (const float*)(g_refdef + L::RdFov + 20);        // fov(2 floats) + position(3 floats), then the forward axis
    }

    const float* LiveFeet(int entNum)
    {
        if (!g_ready || !g_ents || entNum < 0 || entNum >= 2048) return nullptr;
        return (const float*)(g_ents + (uintptr_t)entNum * L::EntSize + L::EntPos);
    }

    // Fully in a match? Read fresh every call (not cached per frame).
    bool InMatch()
    {
        if (!g_init) Init();
        if (!g_ready) return false;
        if (g_connState && Mem::Read<int>(g_connState, 0) != L::InGameState) return false;
        // camera must look sane too (covers the case where the state was not found)
        Camera c;
        return ReadCamera(c);
    }

    // The camera position stored by the game trails ~80 ms behind where you
    // really are while you move (measured: it lags your own player entity by
    // 10-16 units when strafing and catches up after you stop) - but the
    // picture is drawn from your current position. So for the camera's X/Y we
    // use the player entity (#0) instead. That value only updates ~25 times a
    // second, so in "smooth" mode it is carried forward with your speed in
    // between to avoid jitter. Height (Z) is handled the same way, see below.
    static void FixCameraPosition(Camera& c)
    {
        if (g_cfg.cameraSource == 2) return;                    // old behaviour
        float p[3];
        if (!SafeCopy(p, g_ents + L::EntPos, sizeof(p)) || p[0] != p[0]) return;
        float dx = p[0] - c.org.x, dy = p[1] - c.org.y;
        if (dx * dx + dy * dy > 120.f * 120.f) return;          // not our own view (cutscene, killcam...)

        static float last[3] = {}, vel[3] = {};
        static float eyeHeight = 60.f;                          // camera height above your feet
        static bool  haveEye = false;
        static double lastT = 0.0;
        static LARGE_INTEGER freq = {};
        if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
        LARGE_INTEGER now; QueryPerformanceCounter(&now);
        double t = (double)now.QuadPart / (double)freq.QuadPart;

        if (p[0] != last[0] || p[1] != last[1] || p[2] != last[2])   // a new server position arrived
        {
            double dt = t - lastT;
            bool ok = dt > 0.005 && dt < 0.25;
            for (int i = 0; i < 3; ++i) vel[i] = ok ? (float)((p[i] - last[i]) / dt) : 0.f;
            if (fabsf(vel[0]) > 600.f || fabsf(vel[1]) > 600.f || fabsf(vel[2]) > 1500.f) vel[0] = vel[1] = vel[2] = 0.f;   // teleport
            last[0] = p[0]; last[1] = p[1]; last[2] = p[2]; lastT = t;
        }
        float ahead = (float)(t - lastT);
        if (ahead > 0.1f) { ahead = 0.f; vel[0] = vel[1] = vel[2] = 0.f; }   // no update for a while = standing still
        if (g_cfg.cameraSource == 1) ahead = 0.f;                              // raw

        // Height: the camera's Z lags the same way while you jump or fall. On
        // level ground (no vertical speed) it is exact, so that is when we
        // measure how high the camera sits above your feet (changes when you
        // crouch / go prone); in the air that height is kept and put on top of
        // your real feet position.
        if (fabsf(vel[2]) < 15.f)
        {
            float h = c.org.z - p[2];
            if (h > 5.f && h < 90.f) { eyeHeight = haveEye ? eyeHeight + (h - eyeHeight) * 0.25f : h; haveEye = true; }
        }
        c.org.x = p[0] + vel[0] * ahead;
        c.org.y = p[1] + vel[1] * ahead;
        if (haveEye) c.org.z = p[2] + vel[2] * ahead + eyeHeight;
    }

    bool Update()
    {
        unsigned frame = Menu::FrameNumber();
        if (frame == g_lastFrame) return g_camOk;            // already read this frame
        g_lastFrame = frame;
        g_camOk = false; g_numTargets = g_numWeapons = 0;

        if (!g_init) Init();
        if (!g_ready) return false;
        g_inGame = !g_connState || Mem::Read<int>(g_connState, 0) == L::InGameState;
        if (!g_inGame) return false;
        if (!ReadCamera(g_camLive)) { g_camHistLen = 0; return false; }
        FixCameraPosition(g_camLive);

        // The game builds the next frame while the previous one is still being
        // drawn (which is when our hook runs). The camera in memory is therefore
        // a frame AHEAD of the picture: while you strafe, the ESP is drawn where
        // enemies will be on screen next frame and trails the picture. Drawing
        // with the camera from "cameraDelay" frames ago lines them up again.
        g_camHistAt = (g_camHistAt + 1) & 7;
        g_camHist[g_camHistAt] = g_camLive;
        if (g_camHistLen < 8) ++g_camHistLen;
        int delay = g_cfg.cameraDelay < 0 ? 0 : (g_cfg.cameraDelay > 6 ? 6 : g_cfg.cameraDelay);
        if (delay >= g_camHistLen) delay = g_camHistLen - 1;
        g_cam = g_camHist[(g_camHistAt - delay) & 7];

        // ---- F9: record 150 frames of camera / player / enemy numbers to the log ----
        static int capLeft = 0;
        if (capLeft == 0 && (GetAsyncKeyState(0x78) & 0x8000))      // 0x78 = F9
        {
            capLeft = 150;
            float rd[40];
            if (SafeCopy(rd, g_refdef, sizeof(rd)))
                for (int i = 0; i < 40; i += 4)
                    Log::Write("[CAP] refdef +%02X: %12.3f %12.3f %12.3f %12.3f", i * 4, rd[i], rd[i + 1], rd[i + 2], rd[i + 3]);
        }
        if (capLeft > 0)
        {
            --capLeft;
            float vo[6] = {}, p0[3] = {}, p0b[3] = {};
            SafeCopy(vo, g_refdef + 0x48, sizeof(vo));
            SafeCopy(p0,  g_ents + 0x1C, sizeof(p0));               // player entity (#0) position
            SafeCopy(p0b, g_ents + 0xD4, sizeof(p0b));
            Log::Write("[CAP] %3d t=%u cam %.2f %.2f %.2f | +48: %.2f %.2f %.2f %.2f %.2f %.2f | ent0 %.2f %.2f %.2f | ent0+D4 %.2f %.2f %.2f",
                       capLeft, (unsigned)GetTickCount(), g_camLive.org.x, g_camLive.org.y, g_camLive.org.z,
                       vo[0], vo[1], vo[2], vo[3], vo[4], vo[5], p0[0], p0[1], p0[2], p0b[0], p0b[1], p0b[2]);
            if (capLeft == 0) Log::Write("[CAP] done");
        }

        static bool sizesLogged = false;
        if (!sizesLogged) { sizesLogged = true; LogSizes(&g_cam); }

        g_camOk = true;
        Collect();
        return true;
    }

    int           TargetCount()     { return g_numTargets; }
    const Target& GetTarget(int i)  { return g_targets[i]; }
    bool          WorldToScreen(const Vec3& p, float& sx, float& sy) { return g_camOk && WorldToScreen(g_cam, p, sx, sy); }
    Vec3          CameraPos()       { return g_camLive.org; }

    bool CameraAngles(float& pitch, float& yaw)
    {
        if (!g_camOk) return false;
        const Vec3& f = g_camLive.axis[0];
        yaw   = atan2f(f.y, f.x) * 57.2957795f;
        pitch = -asinf(f.z < -1.f ? -1.f : (f.z > 1.f ? 1.f : f.z)) * 57.2957795f;   // down = positive
        return true;
    }

    void ScreenCenter(float& x, float& y)
    {
        float X0, Y0, W, H;
        ViewRect(g_cam, X0, Y0, W, H);
        x = X0 + W * 0.5f; y = Y0 + H * 0.5f;
    }

    // =================================================================
    //  Approximate body points
    //  Heights as a fraction of the body height (standing = 72 units).
    // =================================================================
    Vec3 BonePos(const Target& t, Bone b)
    {
        static const Bones::Id real[] = { Bones::Head, Bones::Neck, Bones::SpineUpper, Bones::SpineLower, Bones::Root };
        Vec3 r;
        if (t.object)  return { t.feet.x, t.feet.y, t.feet.z + 4.f };    // small object on the ground
        if (t.vehicle) return { t.feet.x, t.feet.y, t.feet.z + 20.f };   // no skeleton: aim at the body
        if (RealBone(t, real[(int)b], r)) return r;

        float f = 0.5f;
        switch (b)
        {
        case Bone::Head:    f = 0.92f; break;
        case Bone::Neck:    f = 0.83f; break;
        case Bone::Chest:   f = 0.70f; break;
        case Bone::Stomach: f = 0.58f; break;
        case Bone::Pelvis:  f = 0.48f; break;
        }
        return { t.feet.x, t.feet.y, t.feet.z + t.height * f };
    }

    // Real skeleton from the game's bones. Returns false if bones aren't available.
    static bool DrawRealSkeleton(const Target& t, D3DCOLOR col)
    {
        if (!UseRealBones()) return false;
        Vec3 p[Bones::Count];
        bool have[Bones::Count];
        int n = 0;
        for (int i = 0; i < Bones::Count; ++i) { have[i] = RealBone(t, (Bones::Id)i, p[i]); n += have[i]; }
        if (!have[Bones::Head] || n < 8) return false;

        using B = Bones::Id;
        static const B segs[][2] = {
            { Bones::Head, Bones::Neck }, { Bones::Neck, Bones::SpineUpper }, { Bones::SpineUpper, Bones::SpineLower },
            { Bones::SpineLower, Bones::Root },
            { Bones::Neck, Bones::ShoulderL }, { Bones::ShoulderL, Bones::ElbowL }, { Bones::ElbowL, Bones::WristL },
            { Bones::Neck, Bones::ShoulderR }, { Bones::ShoulderR, Bones::ElbowR }, { Bones::ElbowR, Bones::WristR },
            { Bones::Root, Bones::HipL }, { Bones::HipL, Bones::KneeL }, { Bones::KneeL, Bones::AnkleL },
            { Bones::Root, Bones::HipR }, { Bones::HipR, Bones::KneeR }, { Bones::KneeR, Bones::AnkleR },
        };
        for (auto& s : segs)
        {
            if (!have[s[0]] || !have[s[1]]) continue;
            float x1, y1, x2, y2;
            if (WorldToScreen(g_cam, p[s[0]], x1, y1) && WorldToScreen(g_cam, p[s[1]], x2, y2))
                Menu::DrawLine(x1, y1, x2, y2, 1.5f, col);
        }
        // head dot
        float hx, hy;
        if (WorldToScreen(g_cam, p[Bones::Head], hx, hy))
            Menu::DrawRect(hx - 2.f, hy - 2.f, 4.f, 4.f, col);
        return true;
    }

    // Stick figure facing the camera, scaled to the body height (fallback)
    static void DrawSkeleton(const Target& t, D3DCOLOR col)
    {
        if (DrawRealSkeleton(t, col)) return;

        // "right" direction on screen, flattened to the ground
        float rx = -g_cam.axis[1].x, ry = -g_cam.axis[1].y;
        float rl = sqrtf(rx * rx + ry * ry);
        if (rl < 0.01f) return;
        rx /= rl; ry /= rl;

        const float h = t.height;
        auto P = [&](float side, float up) -> Vec3
        { return { t.feet.x + rx * side * h, t.feet.y + ry * side * h, t.feet.z + up * h }; };

        struct Seg { float s1, u1, s2, u2; };
        static const Seg segs[] = {
            {  0.00f, 0.83f,  0.00f, 0.48f },   // spine: neck -> pelvis
            { -0.12f, 0.80f,  0.12f, 0.80f },   // shoulders
            { -0.12f, 0.80f, -0.17f, 0.62f },   // left upper arm
            { -0.17f, 0.62f, -0.18f, 0.46f },   // left forearm
            {  0.12f, 0.80f,  0.17f, 0.62f },   // right upper arm
            {  0.17f, 0.62f,  0.18f, 0.46f },   // right forearm
            { -0.07f, 0.48f,  0.07f, 0.48f },   // hips
            { -0.07f, 0.48f, -0.08f, 0.26f },   // left thigh
            { -0.08f, 0.26f, -0.08f, 0.00f },   // left shin
            {  0.07f, 0.48f,  0.08f, 0.26f },   // right thigh
            {  0.08f, 0.26f,  0.08f, 0.00f },   // right shin
            {  0.00f, 0.83f,  0.00f, 0.87f },   // neck -> head
        };
        for (const Seg& s : segs)
        {
            float x1, y1, x2, y2;
            if (WorldToScreen(g_cam, P(s.s1, s.u1), x1, y1) && WorldToScreen(g_cam, P(s.s2, s.u2), x2, y2))
                Menu::DrawLine(x1, y1, x2, y2, 1.5f, col);
        }

        // Head: small circle
        float hx, hy, ex, ey;
        if (WorldToScreen(g_cam, P(0.f, 0.92f), hx, hy) && WorldToScreen(g_cam, P(0.06f, 0.92f), ex, ey))
        {
            float r = fabsf(ex - hx);
            if (r < 2.f) r = 2.f;
            const int N = 12;
            for (int i = 0; i < N; ++i)
            {
                float a1 = i * 6.2831853f / N, a2 = (i + 1) * 6.2831853f / N;
                Menu::DrawLine(hx + cosf(a1) * r, hy + sinf(a1) * r, hx + cosf(a2) * r, hy + sinf(a2) * r, 1.5f, col);
            }
        }
    }

    // =================================================================
    //  Chams (overlay): a filled body shape following the real bones,
    //  drawn on top of everything so bots show through walls.
    // =================================================================
    static void FilledCircle(float cx, float cy, float r, D3DCOLOR c)
    {
        const int N = 14;
        for (int i = 0; i < N; ++i)
        {
            float a1 = i * 6.2831853f / N, a2 = (i + 1) * 6.2831853f / N;
            Menu::DrawTriangle(cx, cy, cx + cosf(a1) * r, cy + sinf(a1) * r, cx + cosf(a2) * r, cy + sinf(a2) * r, c);
        }
    }

    static void DrawChams(const Target& t, float boxH, D3DCOLOR base)
    {
        D3DCOLOR c = (base & 0x00FFFFFF) | ((DWORD)(g_cfg.chamsAlpha & 0xFF) << 24);
        float w = boxH * 0.085f;                              // limb thickness on screen
        if (w < 2.f) w = 2.f;

        Vec3 p[Bones::Count]; float sx[Bones::Count], sy[Bones::Count]; bool ok[Bones::Count];
        int n = 0;
        for (int i = 0; i < Bones::Count; ++i)
        {
            ok[i] = RealBone(t, (Bones::Id)i, p[i]) && WorldToScreen(g_cam, p[i], sx[i], sy[i]);
            n += ok[i];
        }

        if (!ok[Bones::Head] || n < 8)
        {   // no bones (e.g. dogs): fill the box area instead
            Vec3 top = { t.feet.x, t.feet.y, t.feet.z + t.height };
            float fx, fy, tx, ty;
            if (!WorldToScreen(g_cam, t.feet, fx, fy) || !WorldToScreen(g_cam, top, tx, ty)) return;
            float h = fy - ty, bw = h * 0.45f, x = (fx + tx) * 0.5f - bw * 0.5f;
            Menu::DrawRect(x, ty, bw, h, c);
            return;
        }

        using B = Bones::Id;
        auto limb = [&](B a, B b, float thick)
        { if (ok[a] && ok[b]) Menu::DrawLine(sx[a], sy[a], sx[b], sy[b], thick, c); };

        // torso as a filled shape: shoulders -> hips
        if (ok[Bones::ShoulderL] && ok[Bones::ShoulderR] && ok[Bones::HipL] && ok[Bones::HipR])
        {
            Menu::DrawTriangle(sx[Bones::ShoulderL], sy[Bones::ShoulderL], sx[Bones::ShoulderR], sy[Bones::ShoulderR],
                               sx[Bones::HipR], sy[Bones::HipR], c);
            Menu::DrawTriangle(sx[Bones::ShoulderL], sy[Bones::ShoulderL], sx[Bones::HipR], sy[Bones::HipR],
                               sx[Bones::HipL], sy[Bones::HipL], c);
        }
        else
            limb(Bones::Neck, Bones::Root, w * 2.2f);

        limb(Bones::Head, Bones::Neck, w * 1.2f);
        limb(Bones::ShoulderL, Bones::ElbowL, w);  limb(Bones::ElbowL, Bones::WristL, w * 0.8f);
        limb(Bones::ShoulderR, Bones::ElbowR, w);  limb(Bones::ElbowR, Bones::WristR, w * 0.8f);
        limb(Bones::HipL, Bones::KneeL, w * 1.3f); limb(Bones::KneeL, Bones::AnkleL, w);
        limb(Bones::HipR, Bones::KneeR, w * 1.3f); limb(Bones::KneeR, Bones::AnkleR, w);
        FilledCircle(sx[Bones::Head], sy[Bones::Head], w * 1.6f, c);
    }

    // =================================================================
    //  Drawing
    // =================================================================
    // One box in the chosen style. x/y/w/h = the 2D rectangle on screen;
    // base/halfW/height = the same thing in the world (for the 3D style).
    //   0 = 2D outline, 1 = corners only, 2 = 3D box
    static void DrawStyledBox(int style, float x, float y, float w, float h, float thick, D3DCOLOR col,
                              const Vec3& base, float halfW, float height)
    {
        if (style == 2)
        {
            float px[8], py[8]; bool ok = true;
            for (int i = 0; i < 8 && ok; ++i)
            {
                Vec3 c = { base.x + ((i & 1) ? halfW : -halfW), base.y + ((i & 2) ? halfW : -halfW), base.z + ((i & 4) ? height : 0.f) };
                ok = WorldToScreen(g_cam, c, px[i], py[i]);
            }
            if (ok)
            {
                static const int E[12][2] = { {0,1},{1,3},{3,2},{2,0}, {4,5},{5,7},{7,6},{6,4}, {0,4},{1,5},{2,6},{3,7} };
                for (auto& e : E) Menu::DrawLine(px[e[0]], py[e[0]], px[e[1]], py[e[1]], thick + 2.f, SHADOW);
                for (auto& e : E) Menu::DrawLine(px[e[0]], py[e[0]], px[e[1]], py[e[1]], thick, col);
                return;
            }
            style = 0;                                   // partly behind the camera: plain box
        }
        if (style == 1)
        {
            float l = (w < h ? w : h) * 0.28f; if (l < 3.f) l = 3.f;
            auto corner = [&](float cx, float cy, float dx, float dy)
            {
                Menu::DrawRect(dx > 0 ? cx : cx - l, cy - thick * 0.5f, l, thick, col);     // horizontal arm
                Menu::DrawRect(cx - thick * 0.5f, dy > 0 ? cy : cy - l, thick, l, col);     // vertical arm
            };
            D3DCOLOR keep = col; col = SHADOW; float t0 = thick; thick += 2.f;
            corner(x, y, 1, 1); corner(x + w, y, -1, 1); corner(x, y + h, 1, -1); corner(x + w, y + h, -1, -1);
            col = keep; thick = t0;
            corner(x, y, 1, 1); corner(x + w, y, -1, 1); corner(x, y + h, 1, -1); corner(x + w, y + h, -1, -1);
            return;
        }
        Menu::DrawOutline(x - 1.f, y - 1.f, w + 2.f, h + 2.f, thick + 2.f, SHADOW);
        Menu::DrawOutline(x, y, w, h, thick, col);
    }

    static void DrawTarget(const Target& t, bool closest, float W, float H)
    {
        Vec3 top = { t.feet.x, t.feet.y, t.feet.z + t.height };
        float fx, fy, tx, ty;
        if (!WorldToScreen(g_cam, t.feet, fx, fy) || !WorldToScreen(g_cam, top, tx, ty)) return;
        float h = fy - ty;
        if (h < 4.f) return;
        float w  = h * 0.45f;
        float cx = (fx + tx) * 0.5f;
        float x  = cx - w * 0.5f;
        D3DCOLOR col = t.ally ? COL(Ally) : (closest ? COL(Closest) : COL(Enemy));

        if (g_cfg.chams)
            if (!t.vehicle) DrawChams(t, h, t.ally ? COL(Ally) : COL(Chams));

        if (g_cfg.boxes)
        {
            float thick = closest ? 2.f : 1.f;
            DrawStyledBox(g_cfg.boxStyle, x, ty, w, h, thick, col, t.feet, t.vehicle ? 70.f : t.height * 0.22f, t.height);
        }

        if (g_cfg.skeleton)
            if (!t.vehicle) DrawSkeleton(t, COL(Skeleton));

        if (g_cfg.healthBar)
        {
            float rel = (t.maxHp > 0) ? (float)t.hp / (float)t.maxHp : 1.f;
            if (t.downed) rel = 0.01f;
            if (rel > 1.f) rel = 1.f;
            float bx = x - 6.f, bh = h * rel;
            Menu::DrawRect(bx - 1.f, ty - 1.f, 4.f, h + 2.f, SHADOW);
            Menu::DrawRect(bx, fy - bh, 2.f, bh, D3DCOLOR_ARGB(255, (int)(255 * (1.f - rel)), (int)(255 * rel), 0));
        }

        // Text above the box: type, then health / DOWNED
        float textY = ty - 18.f;
        std::string above;
        if (t.downed)              above = "DOWNED";
        else if (g_cfg.healthText) above = std::to_string(t.hp) + "/" + std::to_string(t.maxHp);
        if (!above.empty())
        {
            Menu::DrawString(above, cx - Menu::TextWidth(above) * 0.5f, textY, t.downed ? YELLOW : WHITE);
            textY -= 18.f;
        }
        if (g_cfg.showType && t.type[0])
            Menu::DrawString(t.type, cx - Menu::TextWidth(t.type) * 0.5f, textY, col);

        if (g_cfg.distance)
        {
            std::string d = std::to_string((int)t.meters) + "m";
            Menu::DrawString(d, cx - Menu::TextWidth(d) * 0.5f, fy + 4.f, col);
        }

        if (g_cfg.snaplines && !t.ally)
        {
            // From: 0 = top of screen, 1 = crosshair, 2 = bottom of screen
            float sy = g_cfg.snapFrom == 0 ? 0.f : (g_cfg.snapFrom == 1 ? H * 0.5f : H);
            float ey = g_cfg.snapFrom == 0 ? ty : (g_cfg.snapFrom == 1 ? (ty + fy) * 0.5f : fy);
            D3DCOLOR sc = g_cfg.colorSnap == 0 ? col : Shade(g_cfg.colorSnap - 1, g_cfg.fadeSnap);
            Menu::DrawLine(W * 0.5f, sy, cx, ey, 1.f, sc);
        }
    }

    // Arrow at the edge of a circle around the crosshair, pointing to
    // enemies that are behind you or outside the screen.
    static void DrawOffscreenArrow(const Target& t, float W, float H)
    {
        Vec3 center = BonePos(t, Bone::Stomach);
        float fx, fy;
        if (WorldToScreen(g_cam, center, fx, fy) && fx >= 0.f && fx <= W && fy >= 0.f && fy <= H)
            return;                                                   // visible - no arrow
        float fwd, left, up;
        CameraSpace(g_cam, center, fwd, left, up);
        float ax = -left, ay = -fwd;                                  // top-down: right / "up the screen"
        float len = sqrtf(ax * ax + ay * ay);
        if (len < 1.f) return;
        ax /= len; ay /= len;
        float r = H * 0.22f, cx = W * 0.5f + ax * r, cy = H * 0.5f + ay * r;
        float s = 9.f;                                                // arrow size
        float px = -ay, py = ax;                                      // perpendicular
        Menu::DrawTriangle(cx + ax * s, cy + ay * s,
                           cx - ax * s * 0.6f + px * s * 0.7f, cy - ay * s * 0.6f + py * s * 0.7f,
                           cx - ax * s * 0.6f - px * s * 0.7f, cy - ay * s * 0.6f - py * s * 0.7f,
                           t.ally ? COL(Ally) : COL(Enemy));
    }

    static void DrawRadar(float W)
    {
        const float size = 180.f, R = size * 0.5f;
        float x0 = W - size - 20.f, y0 = 20.f, cx = x0 + R, cy = y0 + R;
        float range = (float)(g_cfg.radarRange > 0 ? g_cfg.radarRange : 50) / 0.0254f;   // meters -> units

        Menu::DrawRect(x0, y0, size, size, D3DCOLOR_ARGB(150, 10, 10, 15));
        Menu::DrawOutline(x0, y0, size, size, 1.f, D3DCOLOR_ARGB(200, 120, 120, 120));
        Menu::DrawRect(cx, y0, 1.f, size, D3DCOLOR_ARGB(80, 200, 200, 200));
        Menu::DrawRect(x0, cy, size, 1.f, D3DCOLOR_ARGB(80, 200, 200, 200));
        Menu::DrawTriangle(cx, cy - 6.f, cx - 4.f, cy + 4.f, cx + 4.f, cy + 4.f, WHITE);   // you, facing up

        auto dot = [&](const Vec3& p, D3DCOLOR c, float s)
        {
            float fwd, left, up;
            CameraSpace(g_cam, p, fwd, left, up);
            float px = cx + (-left / range) * R, py = cy + (-fwd / range) * R;
            if (px < x0 + 2.f) px = x0 + 2.f;
            if (px > x0 + size - 2.f) px = x0 + size - 2.f;                 // pin to the edge
            if (py < y0 + 2.f) py = y0 + 2.f;
            if (py > y0 + size - 2.f) py = y0 + size - 2.f;
            Menu::DrawRect(px - s * 0.5f, py - s * 0.5f, s, s, c);
        };
        if (g_cfg.weapons)
            for (int i = 0; i < g_numWeapons; ++i) dot(g_weaponPos[i], COL(Weapon), 3.f);
        if (g_cfg.explosives)
            for (int i = 0; i < g_numExplosives; ++i) dot(g_explosives[i].pos, COL(Explosive), 4.f);
        for (int i = 0; i < g_numTargets; ++i)
        {
            if (g_targets[i].ally && !g_cfg.allies) continue;
            if (g_targets[i].object) continue;
            dot(g_targets[i].feet, g_targets[i].ally ? COL(Ally) : COL(Enemy), 5.f);
        }
        Menu::DrawString("RADAR " + std::to_string(g_cfg.radarRange) + "m", x0 + 4.f, y0 + size + 4.f,
                         D3DCOLOR_ARGB(200, 185, 185, 185));
    }

    void Draw()
    {
        g_drawnEnemies = g_drawnAllies = 0;
        if (!Update()) return;

        float X0, Y0, W, H;
        ViewRect(g_cam, X0, Y0, W, H);

        // closest enemy
        int closest = -1;
        for (int i = 0; i < g_numTargets; ++i)
            if (!g_targets[i].ally && !g_targets[i].object && (closest < 0 || g_targets[i].meters < g_targets[closest].meters))
                closest = i;

        for (int i = 0; i < g_numTargets; ++i)
        {
            const Target& t = g_targets[i];
            if (t.object) continue;                       // drawn as an explosive, not as a bot
            if (t.ally && !g_cfg.allies) continue;
            DrawTarget(t, g_cfg.highlightClosest && i == closest, W, H);
            if (g_cfg.offscreenArrows) DrawOffscreenArrow(t, W, H);
            if (t.ally) ++g_drawnAllies; else ++g_drawnEnemies;
        }

        if (g_cfg.weapons)
        {
            D3DCOLOR wc = COL(Weapon);
            for (int i = 0; i < g_numWeapons; ++i)
            {
                float sx, sy;
                if (!WorldToScreen(g_cam, g_weaponPos[i], sx, sy)) continue;
                // box sized like a gun lying on the ground (about 36 x 14 units)
                Vec3 up = { g_weaponPos[i].x, g_weaponPos[i].y, g_weaponPos[i].z + 14.f };
                float ux, uy, bh = 8.f;
                if (WorldToScreen(g_cam, up, ux, uy)) bh = fabsf(sy - uy);
                if (bh < 6.f) bh = 6.f; if (bh > 60.f) bh = 60.f;
                float bw = bh * 2.6f;
                DrawStyledBox(g_cfg.itemBoxStyle, sx - bw * 0.5f, sy - bh, bw, bh, 1.f, wc, g_weaponPos[i], 18.f, 14.f);

                if (g_cfg.weaponIcons)
                {
                    // the game's own icon for this gun; simple symbol if it has none
                    int tw = 0, th = 0;
                    void* tex = Icons::WeaponIcon(g_weaponClass[i], tw, th);
                    if (tex)
                    {
                        float ih = bh * 1.6f; if (ih < 14.f) ih = 14.f; if (ih > 48.f) ih = 48.f;
                        float iw = ih * (float)tw / (float)th;
                        Menu::DrawTexture(tex, sx - iw * 0.5f, sy - bh - ih - 3.f, iw, ih, D3DCOLOR_ARGB(255, 255, 255, 255));
                    }
                    else
                    {
                        float u = bh * 0.22f; if (u < 2.f) u = 2.f; if (u > 5.f) u = 5.f;
                        float ix = sx - u * 4.5f, iy = sy - bh - u * 4.f - 3.f;
                        Menu::DrawRect(ix,            iy + u * 0.4f, u * 9.f, u * 0.8f, wc);   // barrel
                        Menu::DrawRect(ix + u * 2.5f, iy,            u * 5.f, u * 1.8f, wc);   // body
                        Menu::DrawRect(ix + u * 6.8f, iy + u * 1.8f, u * 1.2f, u * 1.8f, wc);  // grip
                        Menu::DrawRect(ix + u * 4.0f, iy + u * 1.8f, u * 1.3f, u * 2.2f, wc);  // magazine
                    }
                }
                std::string text = g_cfg.weaponNames ? std::string(g_weaponName[i]) : std::string();
                if (g_cfg.distance) text += (text.empty() ? "" : " ") + std::to_string((int)g_weaponM[i]) + "m";
                if (!text.empty()) Menu::DrawString(text, sx - Menu::TextWidth(text) * 0.5f, sy + 3.f, wc);
            }
        }

        if (g_cfg.explosives)
        {
            D3DCOLOR xc = COL(Explosive);
            for (int i = 0; i < g_numExplosives; ++i)
            {
                const Explosive& x = g_explosives[i];
                float sx, sy;
                if (!WorldToScreen(g_cam, x.pos, sx, sy)) continue;
                Vec3 up = { x.pos.x, x.pos.y, x.pos.z + 14.f };
                float ux, uy, bh = 8.f;
                if (WorldToScreen(g_cam, up, ux, uy)) bh = fabsf(sy - uy);
                if (bh < 8.f) bh = 8.f; if (bh > 50.f) bh = 50.f;
                DrawStyledBox(g_cfg.itemBoxStyle, sx - bh * 0.5f, sy - bh, bh, bh, 2.f, xc, x.pos, 7.f, 14.f);
                std::string text = std::string(x.label) + " " + std::to_string((int)x.m) + "m";
                Menu::DrawString(text, sx - Menu::TextWidth(text) * 0.5f, sy + 3.f, xc);
            }
        }

        // Bullet tracers: a fading line from your gun to where each bullet ended
        if ((g_cfg.tracers || g_cfg.impactBoxes) && Trace::InstallBulletHook())
        {
            float eye[3] = { g_camLive.org.x, g_camLive.org.y, g_camLive.org.z };
            Trace::SetTracers(true, eye);
            Trace::Tracer tr[48];
            DWORD life = (DWORD)(g_cfg.tracerMs < 100 ? 100 : g_cfg.tracerMs), now = GetTickCount();
            DWORD boxLife = (DWORD)(g_cfg.impactMs < 200 ? 200 : g_cfg.impactMs);
            int n = Trace::GetTracers(tr, 48, g_cfg.impactBoxes && boxLife > life ? boxLife : life);

            // Bullet impact boxes: a small cube that stays where each bullet ended
            if (g_cfg.impactBoxes)
            {
                D3DCOLOR boxBase = COL(Impact);
                for (int i = 0; i < n; ++i)
                {
                    DWORD age = now - tr[i].tick;
                    if (age >= boxLife) continue;
                    float left = 1.f - (float)age / (float)boxLife;
                    float fade = left >= 0.3f ? 1.f : left / 0.3f;
                    DWORD alpha = (DWORD)(255.f * fade);
                    if (alpha < 4) continue;
                    D3DCOLOR c = (boxBase & 0x00FFFFFF) | (alpha << 24);
                    const float r = (float)g_cfg.impactSize * 0.5f;
                    float sx[8], sy[8]; bool ok = true;
                    for (int k = 0; k < 8 && ok; ++k)
                    {
                        Vec3 p = { tr[i].to[0] + ((k & 1) ? r : -r), tr[i].to[1] + ((k & 2) ? r : -r), tr[i].to[2] + ((k & 4) ? r : -r) };
                        ok = WorldToScreen(g_cam, p, sx[k], sy[k]);
                    }
                    if (!ok) continue;                               // behind you
                    static const int EDGE[12][2] = { {0,1},{2,3},{4,5},{6,7}, {0,2},{1,3},{4,6},{5,7}, {0,4},{1,5},{2,6},{3,7} };
                    for (int k = 0; k < 12; ++k)
                        Menu::DrawLine(sx[EDGE[k][0]], sy[EDGE[k][0]], sx[EDGE[k][1]], sy[EDGE[k][1]], 1.5f, c);
                }
            }
            if (!g_cfg.tracers) n = 0;                               // boxes only
            D3DCOLOR base = COL(Tracer);
            for (int i = 0; i < n; ++i)
            {
                float dx = tr[i].to[0] - tr[i].from[0], dy = tr[i].to[1] - tr[i].from[1], dz = tr[i].to[2] - tr[i].from[2];
                float len = sqrtf(dx * dx + dy * dy + dz * dz);
                if (len < 60.f) continue;
                // start a little ahead of and below the eye, so the line comes out of the gun and not your face
                Vec3 a = { tr[i].from[0] + dx / len * 40.f, tr[i].from[1] + dy / len * 40.f, tr[i].from[2] + dz / len * 40.f - 6.f };
                Vec3 b = { tr[i].to[0], tr[i].to[1], tr[i].to[2] };

                // Cut the line off where it passes behind you instead of dropping it:
                // when you walk forward, the start of an old tracer ends up behind
                // the camera, and a point behind the camera cannot be put on screen.
                float fa, fb, l, u;
                CameraSpace(g_cam, a, fa, l, u);
                CameraSpace(g_cam, b, fb, l, u);
                const float nearD = 6.f;
                if (fa < nearD && fb < nearD) continue;                    // completely behind you
                if (fa < nearD) { float k = (nearD - fa) / (fb - fa); a = { a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k }; }
                if (fb < nearD) { float k = (nearD - fb) / (fa - fb); b = { b.x + (a.x - b.x) * k, b.y + (a.y - b.y) * k, b.z + (a.z - b.z) * k }; }
                bool impactVisible = fb >= nearD;

                float ax, ay, bx, by;
                if (!WorldToScreen(g_cam, a, ax, ay) || !WorldToScreen(g_cam, b, bx, by)) continue;
                // Full brightness for the first 40% of its time, then it fades
                // smoothly all the way to nothing (no sudden disappearing).
                float left = 1.f - (float)(now - tr[i].tick) / (float)life;
                if (left < 0.f) left = 0.f;
                float fade = left >= 0.6f ? 1.f : left / 0.6f;
                fade = fade * fade * (3.f - 2.f * fade);                    // soft start and end
                DWORD alpha = (DWORD)(255.f * fade);
                if (alpha < 2) continue;
                D3DCOLOR c = (base & 0x00FFFFFF) | (alpha << 24);
                float sdx = bx - ax, sdy = by - ay, slen = sqrtf(sdx * sdx + sdy * sdy);

                switch (g_cfg.tracerStyle)
                {
                default:
                case 0:                                                     // Line
                    Menu::DrawLine(ax, ay, bx, by, 1.5f, c);
                    break;
                case 1:                                                     // Beam: soft wide glow + bright core
                    Menu::DrawLine(ax, ay, bx, by, 7.f, (base & 0x00FFFFFF) | ((alpha / 5) << 24));
                    Menu::DrawLine(ax, ay, bx, by, 3.5f, (base & 0x00FFFFFF) | ((alpha / 2) << 24));
                    Menu::DrawLine(ax, ay, bx, by, 1.2f, D3DCOLOR_ARGB(alpha, 255, 255, 255));
                    break;
                case 2:                                                     // Dashed
                    if (slen > 1.f)
                        for (float d = 0.f; d < slen; d += 22.f)
                        {
                            float e = d + 12.f > slen ? slen : d + 12.f;
                            Menu::DrawLine(ax + sdx * d / slen, ay + sdy * d / slen, ax + sdx * e / slen, ay + sdy * e / slen, 2.f, c);
                        }
                    break;
                case 3:                                                     // Dotted
                    if (slen > 1.f)
                        for (float d = 0.f; d < slen; d += 14.f)
                            Menu::DrawRect(ax + sdx * d / slen - 1.5f, ay + sdy * d / slen - 1.5f, 3.f, 3.f, c);
                    break;
                case 4:                                                     // Impact only
                    break;
                }
                if (impactVisible)
                {
                    float m = g_cfg.tracerStyle == 4 ? 4.f : 2.f;           // impact point
                    Menu::DrawRect(bx - m - 1.f, by - m - 1.f, m * 2.f + 2.f, m * 2.f + 2.f, D3DCOLOR_ARGB(alpha * 3 / 4, 0, 0, 0));
                    Menu::DrawRect(bx - m, by - m, m * 2.f, m * 2.f, c);
                }
            }
        }
        else Trace::SetTracers(false);

        if (g_cfg.radar) DrawRadar(W);

        if (g_cfg.crosshair)
        {
            float cx = W * 0.5f, cy = H * 0.5f;
            D3DCOLOR cc = COL(Crosshair);
            Menu::DrawRect(cx - 8.f, cy - 1.f, 16.f, 2.f, cc);
            Menu::DrawRect(cx - 1.f, cy - 8.f, 2.f, 16.f, cc);
        }

        if (g_cfg.enemyCounter)
        {
            std::string s = "ENEMIES: " + std::to_string(g_drawnEnemies);
            float tw = Menu::TextWidth(s);
            Menu::DrawRect(W * 0.5f - tw * 0.5f - 6.f, 6.f, tw + 12.f, 22.f, D3DCOLOR_ARGB(150, 10, 10, 15));
            Menu::DrawString(s, W * 0.5f - tw * 0.5f, 10.f, g_drawnEnemies ? COL(Enemy) : PaletteColor(3));
        }
    }

    // =================================================================
    //  Debugging / menu text
    // =================================================================
    void LogEntities()
    {
        if (!g_init) Init();
        if (!g_ready) { Log::Write("[ESP] not ready"); return; }
        Camera cam; bool haveCam = ReadCamera(cam);
        BuildTeamTable();
        LogSizes(haveCam ? &cam : nullptr);
        if (haveCam)
            Log::Write("[ESP] camera: fov %.3f %.3f | pos %.0f %.0f %.0f | fwd %.2f %.2f %.2f",
                       cam.tanX, cam.tanY, cam.org.x, cam.org.y, cam.org.z,
                       cam.axis[0].x, cam.axis[0].y, cam.axis[0].z);

        int count = EntityCount(), shown = 0;
        Log::Write("[ESP] entity count %d, connection state %d", count,
                   g_connState ? Mem::Read<int>(g_connState, -1) : -1);
        uint8_t e[L::EntReadSize];
        for (int j = 0; j < count && shown < 80; ++j)
        {
            if (!SafeCopy(e, g_ents + (uintptr_t)j * L::EntSize, sizeof(e))) break;
            int type = At<int8_t>(e, L::EntType);
            int hpNow = At<int>(e, L::EntHealth);
            // humans + weapons, and anything else that is alive (vehicles, helicopters, turrets...)
            if (type != L::TypeHuman && type != L::TypeWeapon && !(hpNow > 0 && hpNow < 1000000)) continue;
            Vec3 p = At<Vec3>(e, L::EntPos), m = At<Vec3>(e, L::EntHead);
            int cn = At<int>(e, L::EntClientNum);
            float dist = haveCam ? sqrtf((p.x - cam.org.x) * (p.x - cam.org.x) + (p.y - cam.org.y) * (p.y - cam.org.y) +
                                         (p.z - cam.org.z) * (p.z - cam.org.z)) * 0.0254f : -1.f;
            char cls[48], label[24];
            ReadClassName(At<uint16_t>(e, L::EntClassName), cls, sizeof(cls));
            TypeLabel(cls, label, sizeof(label));
            Log::Write("[ESP]   #%-4d type %-2d hp %4d/%-4d %s  class \"%s\" -> %s  feet %.0f %.0f %.0f  %.0fm",
                       j, type, At<int>(e, L::EntHealth), At<int>(e, L::EntMaxHealth),
                       ((cn >= 0 && cn < 2048 && g_friendly[cn]) || IsFriendlyClass(cls)) ? "ALLY " : "enemy",
                       cls, label, p.x, p.y, p.z, dist);
            ++shown;
        }
    }

    // Everything within 20 m, whatever its type - to find out what a claymore,
    // canister or other object is called in the game.
    void LogNearby()
    {
        if (!g_init) Init();
        Camera cam;
        if (!g_ready || !ReadCamera(cam)) { Log::Write("[ESP] not ready / not in a match"); return; }
        FixCameraPosition(cam);
        int count = EntityCount(), shown = 0;
        Log::Write("[ESP] ---- every entity within 20 m (of %d) ----", count);
        uint8_t e[L::EntReadSize];
        for (int j = 1; j < count && shown < 120; ++j)
        {
            if (!SafeCopy(e, g_ents + (uintptr_t)j * L::EntSize, sizeof(e))) break;
            Vec3 p = At<Vec3>(e, L::EntPos);
            float dx = p.x - cam.org.x, dy = p.y - cam.org.y, dz = p.z - cam.org.z;
            float m = sqrtf(dx * dx + dy * dy + dz * dz) * 0.0254f;
            if (m > 20.f || (p.x == 0.f && p.y == 0.f && p.z == 0.f)) continue;
            char cls[48];
            ReadClassName(At<uint16_t>(e, L::EntClassName), cls, sizeof(cls));
            char model[64];
            Bones::ModelName(j, model, sizeof(model));
            Log::Write("[ESP]   #%-4d type %-3d hp %6d  class \"%s\"  model \"%s\"  pos %.0f %.0f %.0f  %.1fm",
                       j, At<int8_t>(e, L::EntType), At<int>(e, L::EntHealth), cls, model, p.x, p.y, p.z, m);
            if (m < 5.f)
            {
                // raw bytes of close objects, to work out what tells a claymore apart
                char hex[3 * 48 + 1];
                for (int row = 0; row < L::EntReadSize; row += 48)
                {
                    int k = 0;
                    for (int b = row; b < row + 48 && b < L::EntReadSize; ++b) k += sprintf_s(hex + k, sizeof(hex) - k, "%02X ", e[b]);
                    Log::Write("[ESP]        +%03X: %s", row, hex);
                }
            }
            ++shown;
        }
        Log::Write("[ESP] ---- %d listed ----", shown);
    }

    // Every vehicle-like entity, at any distance, with its raw data - to work
    // out what tells a transport helicopter from an attack one, and a
    // crashing one from a live one.
    void LogHelicopters()
    {
        if (!g_init) Init();
        if (!g_ready) { Log::Write("[ESP] not ready"); return; }
        int count = EntityCount(), shown = 0;
        Log::Write("[ESP] ---- helicopters / vehicles (of %d entities) ----", count);
        uint8_t e[L::EntReadSize];
        for (int j = 1; j < count && shown < 12; ++j)
        {
            if (!SafeCopy(e, g_ents + (uintptr_t)j * L::EntSize, sizeof(e))) break;
            char cls[48];
            ReadClassName(At<uint16_t>(e, L::EntClassName), cls, sizeof(cls));
            if (!IsVehicleClass(cls) && !strstr(cls, "vehicle")) continue;
            Vec3 p = At<Vec3>(e, L::EntPos);
            if (p.x == 0.f && p.y == 0.f && p.z == 0.f) continue;
            Log::Write("[ESP]   #%-4d type %-3d hp %7d / %-7d class \"%s\"  pos %.0f %.0f %.0f  %s",
                       j, At<int8_t>(e, L::EntType), At<int>(e, L::EntHealth), At<int>(e, L::EntMaxHealth), cls, p.x, p.y, p.z,
                       IsVehicleClass(cls) ? "(shown as Helicopter)" : "(ignored)");
            char hex[3 * 48 + 1];
            for (int row = 0; row < L::EntReadSize; row += 48)
            {
                int k = 0;
                for (int b = row; b < row + 48 && b < L::EntReadSize; ++b) k += sprintf_s(hex + k, sizeof(hex) - k, "%02X ", e[b]);
                Log::Write("[ESP]        +%03X: %s", row, hex);
            }
            ++shown;
        }
        Log::Write("[ESP] ---- %d listed ----", shown);
    }

    void LogBones()
    {
        Update();
        Log::Write("[BONES] status: %s", Bones::Status().c_str());
        if (!g_numTargets) { Log::Write("[BONES] no bots in view"); return; }
        int best = 0;
        for (int i = 1; i < g_numTargets; ++i) if (g_targets[i].meters < g_targets[best].meters) best = i;
        const Target& t = g_targets[best];
        Log::Write("[BONES] nearest bot #%d at %.0fm, feet %.0f %.0f %.0f:", t.entNum, t.meters, t.feet.x, t.feet.y, t.feet.z);
        for (int i = 0; i < Bones::Count; ++i)
        {
            Vec3 p;
            if (RealBone(t, (Bones::Id)i, p))
                Log::Write("[BONES]   %-14s %+6.0f %+6.0f %+6.0f  (relative to feet)", Bones::Name((Bones::Id)i),
                           p.x - t.feet.x, p.y - t.feet.y, p.z - t.feet.z);
            else
                Log::Write("[BONES]   %-14s not available", Bones::Name((Bones::Id)i));
        }
    }

    std::string StatusText()
    {
        if (!g_init)   return "off";
        if (!g_ready)  return "addresses NOT found";
        if (!g_inGame) return "not in a match";
        return "ready";
    }

    std::string CountText()
    {
        return std::to_string(g_drawnEnemies) + " enemies, " + std::to_string(g_drawnAllies) + " allies";
    }
}
