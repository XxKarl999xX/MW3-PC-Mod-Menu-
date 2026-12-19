// =====================================================================
//  Real bone positions - see bones.h
// =====================================================================

#include "pch.h"
#include "bones.h"
#include "menu.h"
#include "memory.h"
#include "log.h"
#include <cmath>

namespace Bones
{
    // ---- game functions (iw5sp.exe, image base 0x400000) ----
    namespace Addr
    {
        constexpr uintptr_t SL_GetString       = 0x5048B0 - 0x400000;
        constexpr uintptr_t GetClientDObj      = 0x421B20 - 0x400000;
        constexpr uintptr_t DObjGetBoneIndex   = 0x475440 - 0x400000;
        constexpr uintptr_t GetBoneWorldMatrix = 0x4D8C40 - 0x400000;
    }

    // First bytes of each function in YOUR iw5sp.exe (checked before use)
    struct FuncCheck { const char* name; uintptr_t rel; uint8_t bytes[12]; };
    static const FuncCheck CHECKS[] = {
        { "SL_GetString",       Addr::SL_GetString,       { 0x8B,0x44,0x24,0x04,0x6A,0x01,0x50,0xE8,0x24,0x63,0xF1,0xFF } },
        { "GetClientDObj",      Addr::GetClientDObj,      { 0x8B,0x44,0x24,0x04,0x0F,0xBF,0x04,0x45,0xC0,0xBE,0x7B,0x01 } },
        { "DObjGetBoneIndex",   Addr::DObjGetBoneIndex,   { 0x51,0x8B,0x44,0x24,0x10,0x0F,0xB6,0x00,0x3D,0xFF,0x00,0x00 } },
        { "GetBoneWorldMatrix", Addr::GetBoneWorldMatrix, { 0x55,0x8B,0x6C,0x24,0x10,0x85,0xED,0x7D,0x1F,0x8B,0x44,0x24 } },
    };

    using tSL_GetString       = unsigned int (__cdecl*)(const char* name);
    using tGetClientDObj      = void*        (__cdecl*)(int entityNum, int localClient);
    using tDObjGetBoneIndex   = int          (__cdecl*)(void* obj, unsigned int name, unsigned char* index);
    using tGetBoneWorldMatrix = bool         (__cdecl*)(int localClient, int entityNum, int boneIndex, float* out12);

    static tSL_GetString       fSL_GetString;
    static tGetClientDObj      fGetClientDObj;
    static tDObjGetBoneIndex   fDObjGetBoneIndex;
    static tGetBoneWorldMatrix fGetBoneWorldMatrix;

    static const char* const NAMES[Count] = {
        "j_head", "j_neck", "j_spineupper", "j_spinelower", "j_mainroot",
        "j_shoulder_le", "j_elbow_le", "j_wrist_le", "j_shoulder_ri", "j_elbow_ri", "j_wrist_ri",
        "j_hip_le", "j_knee_le", "j_ankle_le", "j_hip_ri", "j_knee_ri", "j_ankle_ri",
    };
    static unsigned int g_ids[Count];
    static unsigned int g_originId = 0;     // "tag_origin": the bone that sits exactly on the entity's position

    static bool g_tried = false, g_ok = false;
    static int  g_faults = 0;
    static int  g_posAt = -1;           // which part of out[12] is the position (0 or 9)
    static std::string g_status = "not started";

    const char* Name(Id b) { return (b >= 0 && b < Count) ? NAMES[b] : "?"; }
    std::string Status()   { return g_status; }
    bool Available()       { return g_ok; }

    // ---- raw calls, protected so a bad call can't crash the game ----
    static bool SafeRegister(const char* name, unsigned int* id)
    {
        __try { *id = fSL_GetString(name) & 0xFFFF; return *id != 0; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    static int SafeBoneMatrix(int ent, unsigned int name, float* out12)
    {
        __try
        {
            void* obj = fGetClientDObj(ent, 0);
            if (!obj) return 0;
            unsigned char index = 0xFE;             // the game always starts with 0xFE ("not looked up")
            if (!fDObjGetBoneIndex(obj, name, &index)) return 0;
            return fGetBoneWorldMatrix(0, ent, index, out12) ? 1 : 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    static bool SafeModelName(int ent, char* out, size_t outSize)
    {
        __try
        {
            const uint8_t* obj = (const uint8_t*)fGetClientDObj(ent, 0);
            if (!obj || obj[9] == 0) return false;                       // no model object / no models
            const uintptr_t* models = *(const uintptr_t* const*)(obj + 0x98);
            if ((uintptr_t)models < 0x10000 || models[0] < 0x10000) return false;
            const char* name = *(const char* const*)models[0];
            if ((uintptr_t)name < 0x10000) return false;
            size_t i = 0;
            for (; name[i] && i + 1 < outSize; ++i)
            {
                unsigned char c = (unsigned char)name[i];
                if (c < 0x20 || c > 0x7E) return false;                  // not text
                out[i] = (char)c;
            }
            out[i] = 0;
            return i >= 2;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    static int SafeModels(int ent, uintptr_t* out, char names[][64], int max)
    {
        __try
        {
            const uint8_t* obj = (const uint8_t*)fGetClientDObj(ent, 0);
            if (!obj) return 0;
            int count = obj[9];
            const uintptr_t* models = *(const uintptr_t* const*)(obj + 0x98);
            if ((uintptr_t)models < 0x10000) return 0;
            int n = 0;
            for (int k = 0; k < count && n < max; ++k)
            {
                uintptr_t m = models[k];
                if (m < 0x10000 || (m & 3)) continue;
                const char* name = *(const char* const*)m;
                if ((uintptr_t)name < 0x10000) continue;
                int i = 0; bool text = true;
                for (; name[i] && i < 63; ++i)
                {
                    unsigned char c = (unsigned char)name[i];
                    if (c < 0x20 || c > 0x7E) { text = false; break; }
                    names[n][i] = (char)c;
                }
                names[n][i] = 0;
                if (!text || i < 2) continue;
                out[n++] = m;
            }
            return n;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }

    int Models(int ent, uintptr_t* models, char names[][64], int max)
    {
        if (!Init() || ent < 0 || ent >= 2048 || max < 1) return 0;
        return SafeModels(ent, models, names, max);
    }

    bool ModelName(int ent, char* out, size_t outSize)
    {
        if (outSize) out[0] = 0;
        if (!Init() || ent < 0 || ent >= 2048 || outSize < 4) return false;
        return SafeModelName(ent, out, outSize);
    }

    bool Init()
    {
        if (g_tried) return g_ok;
        g_tried = true;

        for (const FuncCheck& c : CHECKS)
        {
            uint8_t now[12];
            for (int i = 0; i < 12; ++i) now[i] = Mem::Read<uint8_t>(Mem::Game(c.rel) + i, 0);
            if (memcmp(now, c.bytes, 12) != 0)
            {
                Log::Write("[BONES] %s at iw5sp.exe+%X does not match - different game version? Real bones OFF.",
                           c.name, (unsigned)c.rel);
                g_status = "game version mismatch";
                return false;
            }
        }
        fSL_GetString       = (tSL_GetString)      Mem::Game(Addr::SL_GetString);
        fGetClientDObj      = (tGetClientDObj)     Mem::Game(Addr::GetClientDObj);
        fDObjGetBoneIndex   = (tDObjGetBoneIndex)  Mem::Game(Addr::DObjGetBoneIndex);
        fGetBoneWorldMatrix = (tGetBoneWorldMatrix)Mem::Game(Addr::GetBoneWorldMatrix);

        for (int i = 0; i < Count; ++i)
            if (!SafeRegister(NAMES[i], &g_ids[i]))
            {
                Log::Write("[BONES] could not register bone name %s - real bones OFF", NAMES[i]);
                g_status = "name lookup failed";
                return false;
            }
        if (!SafeRegister("tag_origin", &g_originId)) g_originId = 0;
        Log::Write("[BONES] game functions verified, %d bone names registered (j_head = %u)", (int)Count, g_ids[Head]);
        g_status = "ready";
        g_ok = true;
        return true;
    }

    // Position of the entity's "tag_origin" bone, read once per entity per frame.
    //
    // Why: the game stores bone positions relative to a moving "view offset"
    // (it follows YOU) and adds the current offset when asked. Read from our
    // draw hook, the stored bones and that offset can be from different
    // moments, so every bone is shifted by however far you just moved - the
    // skeleton slides off the enemy while you walk and settles when you stop.
    // tag_origin has the same shift, so (bone - tag_origin) is exact, and we
    // put that on top of the entity's real position (feet).
    static bool OriginBone(int ent, float out[3])
    {
        struct Cached { unsigned frame; bool ok; float p[3]; };
        static Cached cache[2048];
        if (!g_originId || g_posAt < 0 || ent < 0 || ent >= 2048) return false;
        Cached& c = cache[ent];
        unsigned frame = Menu::FrameNumber() + 1;          // +1 so 0 means "never"
        if (c.frame != frame)
        {
            c.frame = frame;
            float m[12];
            c.ok = SafeBoneMatrix(ent, g_originId, m) == 1 && m[g_posAt] == m[g_posAt];
            if (c.ok) { c.p[0] = m[g_posAt]; c.p[1] = m[g_posAt + 1]; c.p[2] = m[g_posAt + 2]; }
        }
        if (c.ok) { out[0] = c.p[0]; out[1] = c.p[1]; out[2] = c.p[2]; }
        return c.ok;
    }

    bool Get(int ent, Id bone, const float feet[3], float out[3])
    {
        if (!g_ok || bone < 0 || bone >= Count) return false;

        float m[12];
        int r = SafeBoneMatrix(ent, g_ids[bone], m);
        if (r < 0)
        {
            if (++g_faults >= 5)
            {
                g_ok = false;
                g_status = "turned off after errors";
                Log::Write("[BONES] %d errors while reading bones - real bones turned OFF (approximate points used)", g_faults);
            }
            return false;
        }
        if (r == 0) return false;       // this model has no such bone (e.g. dogs) or isn't loaded

        // First time: confirm which part of the output is the position,
        // by checking which one is close to the entity's feet.
        if (g_posAt < 0)
        {
            auto dist = [&](int at) {
                float dx = m[at] - feet[0], dy = m[at + 1] - feet[1], dz = m[at + 2] - feet[2];
                return sqrtf(dx * dx + dy * dy + dz * dz);
            };
            float d0 = dist(0), d9 = dist(9);
            if (d0 > 200.f && d9 > 200.f) return false;          // neither looks right yet
            g_posAt = (d0 <= d9) ? 0 : 9;
            Log::Write("[BONES] %s is %.0f units from the feet (position at out[%d]) - real bones working",
                       NAMES[bone], g_posAt == 0 ? d0 : d9, g_posAt);
        }
        out[0] = m[g_posAt]; out[1] = m[g_posAt + 1]; out[2] = m[g_posAt + 2];
        if (out[0] != out[0]) return false;                      // NaN

        // Anchor to the entity's real position (see OriginBone)
        float o[3];
        if (OriginBone(ent, o))
        {
            float rx = out[0] - o[0], ry = out[1] - o[1], rz = out[2] - o[2];
            if (fabsf(rx) < 150.f && fabsf(ry) < 150.f && rz > -50.f && rz < 150.f)
            {
                static bool logged = false;
                if (!logged) { logged = true; Log::Write("[BONES] bones anchored to the entity position (tag_origin)"); }
                out[0] = feet[0] + rx; out[1] = feet[1] + ry; out[2] = feet[2] + rz;
            }
        }
        return true;
    }

    bool GetFrame(int ent, Id bone, const float feet[3], float pos[3], float rot[9])
    {
        if (!Get(ent, bone, feet, pos) || g_posAt < 0) return false;
        float m[12];
        if (SafeBoneMatrix(ent, g_ids[bone], m) != 1) return false;
        const float* r = g_posAt == 0 ? m + 3 : m;                // the 9 numbers that are not the position
        for (int i = 0; i < 9; ++i) { rot[i] = r[i]; if (rot[i] != rot[i]) return false; }
        return true;
    }
}
