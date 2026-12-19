// =====================================================================
//  bighead.cpp - Body FX, see bighead.h
// =====================================================================
#include "pch.h"
#include "bighead.h"
#include "dancebones.h"
#include "esp.h"
#include "menu.h"
#include "memory.h"
#include "log.h"
#include "minhook/include/MinHook.h"
#include <cmath>
#include <cstring>

namespace BigHead
{
    static Settings g_cfg;
    Settings& Config() { return g_cfg; }

    const std::vector<std::string> PRESET_NAMES = {
        "Normal", "Bobblehead", "T-Rex", "Giraffe", "Hulk", "Tiny Legs", "Alien", "Chibi", "Giant", "Mini" };

    void ApplyPreset(int i)
    {
        Settings& c = g_cfg;
        c.head = c.body = c.neck = c.arms = c.hands = c.legs = 100;
        switch (i)
        {
        case 1: c.head = 300; break;
        case 2: c.arms = 35; c.hands = 35; c.head = 130; break;
        case 3: c.neck = 260; break;
        case 4: c.body = 115; c.arms = 170; c.hands = 220; c.head = 80; break;
        case 5: c.legs = 45; break;
        case 6: c.head = 190; c.neck = 170; c.arms = 120; c.hands = 160; break;
        case 7: c.head = 230; c.body = 75; c.legs = 60; break;
        case 8: c.body = 160; break;
        case 9: c.body = 50; break;
        default: break;
        }
    }

    // ---- the game ----
    constexpr uintptr_t BONE_MATRIX = 0x67F490;              // inverse base pose x current pose -> skin matrix (only caller: 0x5057C0)
    constexpr uintptr_t SKIN_CALL   = 0x505BEE;              // where 0x5057C0 calls it (its stack layout is checked too)
    static const uint8_t BONE_MATRIX_BYTES[8] = { 0x8B, 0x4C, 0x24, 0x04, 0xD9, 0x01, 0xD8, 0x08 };
    static const uint8_t SKIN_CALL_BYTES[20]  = { 0x50, 0x8D, 0x84, 0x24, 0xB4, 0x00, 0x00, 0x00, 0xD9, 0x9C,
                                                  0x24, 0xF0, 0x00, 0x00, 0x00, 0xE8, 0x8E, 0x98, 0x17, 0x00 };
    static const uint8_t BONE_INDEX_STORE[4]  = { 0x89, 0x54, 0x24, 0x30 };   // 0x50587B  mov [esp+30h], edx  (bone number)
    static const uint8_t ENTRY_STORE[4]       = { 0x89, 0x44, 0x24, 0x4C };   // 0x505841  mov [esp+4Ch], eax  (model part)

    typedef uintptr_t (__cdecl* GetClientDObj_t)(int ent, int localClient);
    typedef unsigned  (__cdecl* SL_GetString_t)(const char* str);
    static const GetClientDObj_t GetClientDObj = (GetClientDObj_t)0x421B20;
    static const SL_GetString_t  SL_GetString  = (SL_GetString_t)0x5048B0;

    constexpr int O_NUM_MODELS = 0x09, O_MATS = 0x78, O_MODELS = 0x98;
    constexpr int X_NUM_BONES = 0x04, X_NUM_ROOT = 0x05, X_NAMES = 0x24, X_PARENTS = 0x28, X_BASEMAT = 0x38;

    struct Mat { float q[4]; float t[3]; float tw; };       // DObjAnimMat / base pose, 32 bytes

    // ---- bone groups, outermost first (a group's root is always inside the groups before it) ----
    enum { G_BODY, G_NECK, G_HEAD, G_ARM_L, G_HAND_L, G_ARM_R, G_HAND_R, G_LEG_L, G_LEG_R, NUM_GROUPS };
    static const char* const GROUP_ROOT[NUM_GROUPS] = { nullptr, "j_neck", "j_head", "j_shoulder_le", "j_wrist_le", "j_shoulder_ri", "j_wrist_ri", "j_hip_le", "j_hip_ri" };
    static unsigned g_rootId[NUM_GROUPS];

    struct Model
    {
        uintptr_t xmodel, baseMat;
        int numBones;
        int pivot[NUM_GROUPS];          // local bone of the group's root, -1 = not in this model (body: -1 = the DObj's bone 0)
        uint32_t mask[NUM_GROUPS][8];   // local bones in each group
    };
    constexpr int MAX_MODELS = 256;
    static Model g_models[MAX_MODELS];
    static volatile LONG g_numModels = 0;
    static uintptr_t g_seen[1024];
    static int g_numSeen = 0;

    // group factors x1000 (render thread reads them)
    static volatile LONG g_factor[NUM_GROUPS];
    static volatile LONG g_active = 0;                       // anything to do at all
    static volatile LONG g_pulseMilli = 1000;
    static volatile LONG g_scaled = 0, g_skipped = 0;
    static int  g_state = -1;
    static std::string g_status = "off";
    static void* oBoneMatrix = nullptr;
    static bool g_propOn = false, g_squashOn = false;
    static float g_pulse = 0.f;

    // ---- squash & stretch: per enemy, matched to its skeleton buffer ----
    struct Squash { int ent; uintptr_t obj; DWORD start; float amp; };
    static Squash g_sq[64];
    static int g_numSq = 0;
    struct SqMats { volatile uintptr_t mats; float dxy, dz; volatile LONG frame; };
    static SqMats g_sqMats[64];
    static volatile LONG g_sqMatsUsed = 0;

    static float Factor(int g) { return (float)g_factor[g] / 1000.f; }

    // ---------------------------------------------------------------
    //  Render thread: right after a bone's skin matrix was built
    // ---------------------------------------------------------------
    static void ScaleBone(float* out, const float* cur, uintptr_t hookEsp, uintptr_t frameEbp)
    {
        if (!g_active) return;
        __try
        {
            int bone = *(int*)(hookEsp + 0x38);                          // 0x5057C0's [esp+30h]
            const uint8_t* entry = *(const uint8_t**)(hookEsp + 0x54);   // 0x5057C0's [esp+4Ch]
            uintptr_t cmd = *(uintptr_t*)(frameEbp + 8);
            if (!entry || !cmd) return;
            int first = entry[8], count = entry[9];
            if (bone < first || bone >= first + count) return;
            uintptr_t partBase = *(const uintptr_t*)(entry + 4);
            const Mat* mats = *(const Mat* const*)(cmd + 4);
            if (!mats) return;
            int n = g_numModels;
            const Model* m = nullptr;
            int local = -1;
            for (int i = 0; i < n; ++i)
            {
                const Model& c = g_models[i];
                if (partBase < c.baseMat || partBase >= c.baseMat + (uintptr_t)c.numBones * 32) continue;
                local = (int)((partBase - c.baseMat) / 32) + (bone - first);
                if (local >= 0 && local < c.numBones) m = &c;
                break;
            }
            if (!m) return;
            const Mat& own = mats[bone];
            if (own.t[0] != cur[12] || own.t[1] != cur[13] || own.t[2] != cur[14]) { InterlockedIncrement(&g_skipped); return; }
            int offset = bone - local;                                   // global index of the model's first bone

            // 1. the size of each group the bone is in, outermost first: x -> S * x + O
            float S = 1.f, O[3] = { 0, 0, 0 };
            for (int g = 0; g < NUM_GROUPS; ++g)
            {
                if (!(m->mask[g][local >> 5] & (1u << (local & 31)))) continue;
                float f = Factor(g);
                if (g == G_BODY) f *= (float)g_pulseMilli / 1000.f;
                if (f == 1.f) continue;
                int pb = g == G_BODY ? (m->pivot[g] >= 0 ? offset + m->pivot[g] : 0) : offset + m->pivot[g];
                const float* p = mats[pb].t;
                float P[3] = { S * p[0] + O[0], S * p[1] + O[1], S * p[2] + O[2] };   // where the pivot is by now
                S *= f;
                for (int c = 0; c < 3; ++c) O[c] = f * O[c] + (1.f - f) * P[c];
            }
            // 2. squash & stretch of this enemy (flat and wide, around its feet)
            float D[3] = { 1, 1, 1 };
            bool squash = false;
            if (g_sqMatsUsed)
            {
                LONG frame = (LONG)Menu::FrameNumber();
                for (int i = 0; i < 64; ++i)
                    if (g_sqMats[i].mats == (uintptr_t)mats && frame - g_sqMats[i].frame <= 2)
                    { D[0] = D[1] = g_sqMats[i].dxy; D[2] = g_sqMats[i].dz; squash = true; break; }
            }
            if (S == 1.f && O[0] == 0.f && O[1] == 0.f && O[2] == 0.f && !squash) return;
            const float* P0 = mats[0].t;
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c) out[r * 4 + c] *= S * D[c];
            for (int c = 0; c < 3; ++c)
            {
                float t = out[12 + c] * S + O[c];
                out[12 + c] = (t - P0[c]) * D[c] + P0[c];
            }
            InterlockedIncrement(&g_scaled);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    // 0x67F490 has its own calling convention: eax = current pose, edx = result, [esp+4] = inverse base pose.
    static __declspec(naked) void hkBoneMatrix()
    {
        __asm
        {
            push    edx                 // result
            push    eax                 // current pose
            mov     ecx, [esp + 0Ch]    // the stack argument (inverse base pose)
            push    ecx
            call    dword ptr [oBoneMatrix]
            add     esp, 4
            pop     eax
            pop     edx
            pushad
            push    ebp                 // 0x5057C0's frame (its argument = the skin command)
            lea     ecx, [esp + 24h]    // our esp on entry (pushad = 20h, + the ebp push)
            push    ecx
            push    eax
            push    edx
            call    ScaleBone
            add     esp, 10h
            popad
            ret
        }
    }

    static bool Same(uintptr_t addr, const uint8_t* bytes, int n)
    {
        for (int i = 0; i < n; ++i) if (Mem::Read<uint8_t>(addr + i, 0) != bytes[i]) return false;
        return true;
    }

    // SEH-protected game call in its own function (MSVC: no __try where std::string needs cleaning up)
    static unsigned SafeStringId(const char* name)
    {
        __try { return SL_GetString(name) & 0xFFFF; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }

    static bool Install()
    {
        if (g_state >= 0) return g_state == 1;
        g_state = 0;
        if (!Same(BONE_MATRIX, BONE_MATRIX_BYTES, 8) || !Same(SKIN_CALL, SKIN_CALL_BYTES, 20) ||
            !Same(0x50587B, BONE_INDEX_STORE, 4) || !Same(0x505841, ENTRY_STORE, 4))
        {
            g_status = "this game version is different - body effects not possible";
            Log::Write("[BODYFX] %s", g_status.c_str());
            return false;
        }
        for (int g = 1; g < NUM_GROUPS; ++g) g_rootId[g] = SafeStringId(GROUP_ROOT[g]);
        if (!g_rootId[G_HEAD]) { g_status = "bone names not found"; return false; }
        for (int g = 0; g < NUM_GROUPS; ++g) g_factor[g] = 1000;
        MH_STATUS s = MH_CreateHook((void*)BONE_MATRIX, (void*)&hkBoneMatrix, &oBoneMatrix);
        if (s == MH_OK) s = MH_EnableHook((void*)BONE_MATRIX);
        if (s != MH_OK) { g_status = std::string("hook failed: ") + MH_StatusToString(s); Log::Write("[BODYFX] %s", g_status.c_str()); return false; }
        g_state = 1;
        Log::Write("[BODYFX] skinning hook installed (0x67F490)");
        return true;
    }

    // ---------------------------------------------------------------
    //  Game thread: the bone groups of every character model on screen
    // ---------------------------------------------------------------
    static bool PlausibleBase(const Mat* b)
    {
        float l = b->q[0] * b->q[0] + b->q[1] * b->q[1] + b->q[2] * b->q[2] + b->q[3] * b->q[3];
        if (!(l > 0.8f && l < 1.2f)) return false;
        float want = 2.f / l;
        return b->tw > want * 0.85f && b->tw < want * 1.15f;        // the game keeps 2 / |q|^2 there
    }

    static void LearnModel(uintptr_t xm, bool firstModel)
    {
        for (int i = 0; i < g_numSeen; ++i) if (g_seen[i] == xm) return;
        if (g_numSeen < 1024) g_seen[g_numSeen++] = xm;
        __try
        {
            int nb = *(const uint8_t*)(xm + X_NUM_BONES), nr = *(const uint8_t*)(xm + X_NUM_ROOT);
            const uint16_t* names = *(const uint16_t* const*)(xm + X_NAMES);
            const uint8_t* parents = *(const uint8_t* const*)(xm + X_PARENTS);
            uintptr_t base = *(const uintptr_t*)(xm + X_BASEMAT);
            if (nb <= 0 || nb > 255 || !names || !base) return;
            bool character = false;
            for (int i = 0; i < nb; ++i) if (names[i] == g_rootId[G_HEAD] || names[i] == g_rootId[G_LEG_L]) character = true;
            if (!character) return;                                      // a gun, a crate ...
            for (int i = 0; i < nb; ++i) if (!PlausibleBase((const Mat*)(base + (uintptr_t)i * 32))) return;
            if (g_numModels >= MAX_MODELS) return;
            Model m{};
            m.xmodel = xm; m.baseMat = base; m.numBones = nb;
            for (int g = 0; g < NUM_GROUPS; ++g) m.pivot[g] = -1;
            if (firstModel) m.pivot[G_BODY] = 0;                         // the body model: its own bone 0 (= the DObj's bone 0)
            for (int i = 0; i < nb; ++i) m.mask[G_BODY][i >> 5] |= 1u << (i & 31);
            for (int g = 1; g < NUM_GROUPS; ++g)
            {
                if (!g_rootId[g]) continue;
                int root = -1;
                for (int i = 0; i < nb; ++i) if (names[i] == g_rootId[g]) root = i;
                if (root < 0) continue;
                m.pivot[g] = root;
                m.mask[g][root >> 5] |= 1u << (root & 31);
                for (int i = nr; i < nb && parents; ++i)                 // children come after their parents
                {
                    int p = i - parents[i - nr];
                    if (p >= 0 && p < i && (m.mask[g][p >> 5] & (1u << (p & 31)))) m.mask[g][i >> 5] |= 1u << (i & 31);
                }
            }
            g_models[g_numModels] = m;
            InterlockedIncrement(&g_numModels);                         // published only when complete
            Log::Write("[BODYFX] model %p: %d bones (head %d, neck %d, arms %d/%d, legs %d/%d)", (void*)xm, nb,
                       m.pivot[G_HEAD], m.pivot[G_NECK], m.pivot[G_ARM_L], m.pivot[G_ARM_R], m.pivot[G_LEG_L], m.pivot[G_LEG_R]);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static uintptr_t SafeObj(int ent)
    {
        __try { return GetClientDObj(ent, 0); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }

    static void LearnObj(uintptr_t obj)
    {
        __try
        {
            int nm = *(const uint8_t*)(obj + O_NUM_MODELS);
            const uintptr_t* models = *(const uintptr_t* const*)(obj + O_MODELS);
            for (int k = 0; models && k < nm && k < 16; ++k) if (models[k]) LearnModel(models[k], k == 0);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    // skeleton just worked out (game thread, dancebones.cpp hook): squash values for its buffer
    static void OnSkel(uintptr_t obj)
    {
        if (!g_numSq) return;
        for (int i = 0; i < g_numSq; ++i)
        {
            const Squash& s = g_sq[i];
            if (s.obj != obj) continue;
            uintptr_t mats = 0;
            __try { mats = *(const uintptr_t*)(obj + O_MATS); }
            __except (EXCEPTION_EXECUTE_HANDLER) { mats = 0; }
            if (!mats) return;
            float bounce = (float)(g_cfg.bounce < 20 ? 20 : g_cfg.bounce) / 100.f;
            float t = (float)(GetTickCount() - s.start) / 1000.f / bounce;
            float a = s.amp * expf(-t * 5.f) * cosf(t * 17.f);           // squash, overshoot, wobble back
            float dz = 1.f - a;
            if (dz < 0.3f) dz = 0.3f;
            float dxy = 1.f / sqrtf(dz);                                  // keeps the volume: flatter = wider
            int slot = -1;
            for (int k = 0; k < 64; ++k) if (g_sqMats[k].mats == mats) { slot = k; break; }
            if (slot < 0)
            {
                LONG frame = (LONG)Menu::FrameNumber();
                for (int k = 0; k < 64; ++k) if (frame - g_sqMats[k].frame > 3 || !g_sqMats[k].mats) { slot = k; break; }
            }
            if (slot < 0) return;
            g_sqMats[slot].dxy = dxy; g_sqMats[slot].dz = dz;
            g_sqMats[slot].frame = (LONG)Menu::FrameNumber();
            g_sqMats[slot].mats = mats;
            InterlockedExchange(&g_sqMatsUsed, 1);
            return;
        }
    }

    // once per frame, whoever asks first: install, learn the models, squash bookkeeping
    static void Frame()
    {
        static unsigned last = 0xFFFFFFFF;
        unsigned frame = Menu::FrameNumber();
        if (frame == last) return;
        last = frame;
        if (!Install()) { g_active = 0; return; }
        if (Esp::InMatch() && Esp::Update())
            for (int i = 0; i < Esp::TargetCount(); ++i)
            {
                const Esp::Target& t = Esp::GetTarget(i);
                if (t.vehicle || t.object) continue;
                uintptr_t obj = SafeObj(t.entNum);
                if (obj) LearnObj(obj);
            }
        // squash: finished ones out, the rest know their skeleton
        DWORD now = GetTickCount();
        float bounce = (float)(g_cfg.bounce < 20 ? 20 : g_cfg.bounce) / 100.f;
        int keep = 0;
        for (int i = 0; i < g_numSq; ++i)
        {
            Squash s = g_sq[i];
            if (!g_squashOn || (float)(now - s.start) > 1500.f * bounce) continue;
            s.obj = SafeObj(s.ent);
            if (s.obj) g_sq[keep++] = s;
        }
        g_numSq = keep;
        if (!g_numSq) InterlockedExchange(&g_sqMatsUsed, 0);

        // the factors the hook uses
        auto pct = [](int v) { return (float)(v < 10 ? 10 : v > 600 ? 600 : v) / 100.f; };
        float f[NUM_GROUPS];
        for (float& x : f) x = 1.f;
        if (g_propOn)
        {
            float head = pct(g_cfg.head), neck = pct(g_cfg.neck), arms = pct(g_cfg.arms), hands = pct(g_cfg.hands);
            if (g_cfg.wobble) head *= 1.f + 0.12f * sinf((float)(now % 100000) * 0.004f);
            f[G_BODY] = pct(g_cfg.body);
            f[G_NECK] = neck;
            f[G_HEAD] = head / neck;                                      // the neck already scaled it: the head gets its own size
            f[G_ARM_L] = f[G_ARM_R] = arms;
            f[G_HAND_L] = f[G_HAND_R] = hands / arms;
            f[G_LEG_L] = f[G_LEG_R] = pct(g_cfg.legs);
        }
        bool any = g_numSq > 0 || g_pulse > 0.f;
        for (int g = 0; g < NUM_GROUPS; ++g) { InterlockedExchange(&g_factor[g], (LONG)(f[g] * 1000.f + 0.5f)); if (f[g] != 1.f) any = true; }
        InterlockedExchange(&g_pulseMilli, (LONG)((1.f + g_pulse) * 1000.f));
        InterlockedExchange(&g_active, any ? 1 : 0);
        char b[160];
        sprintf_s(b, "%d character models, %ld bones changed%s", (int)g_numModels, (long)g_scaled, g_skipped > 50 ? " (some skipped)" : "");
        g_status = g_numModels ? b : "looking for characters (go near some)";
    }

    void Tick(bool on)
    {
        g_propOn = on;
        if (!on && !g_squashOn && g_pulse <= 0.f) { for (int g = 0; g < NUM_GROUPS; ++g) g_factor[g] = 1000; g_active = 0; if (g_state != 0) g_status = "off"; return; }
        Frame();
    }

    void SetSquash(bool on)
    {
        if (on && !g_squashOn)
        {
            if (DanceBones::Install()) DanceBones::SetSkelCallback(&OnSkel);
            else Log::Write("[BODYFX] squash needs the skeleton hook - not available");
        }
        g_squashOn = on;
        if (on) Frame();
    }

    void Hit(int ent, float strength)
    {
        if (!g_squashOn || ent <= 0) return;
        float amp = (0.15f + 0.45f * (strength < 0 ? 0 : strength > 1 ? 1 : strength)) * (float)g_cfg.squash / 100.f;
        for (int i = 0; i < g_numSq; ++i)
            if (g_sq[i].ent == ent) { g_sq[i].start = GetTickCount(); g_sq[i].amp = amp; return; }
        if (g_numSq >= 64) return;
        g_sq[g_numSq++] = { ent, SafeObj(ent), GetTickCount(), amp };
    }

    void SetPulse(float amount)
    {
        g_pulse = amount < 0.f ? 0.f : amount > 1.f ? 1.f : amount;
        if (g_pulse > 0.f || g_propOn || g_squashOn) Frame();
        else InterlockedExchange(&g_pulseMilli, 1000);
    }

    float HeadTransform(const float feet[3], const float neck[3], const float head[3], float point[3])
    {
        if (!g_active) return 1.f;
        float S = 1.f, O[3] = { 0, 0, 0 };
        const float* piv[3] = { feet, neck, head };
        float fac[3] = { Factor(G_BODY) * (float)g_pulseMilli / 1000.f, Factor(G_NECK), Factor(G_HEAD) };
        for (int k = 0; k < 3; ++k)
        {
            float f = fac[k];
            if (f == 1.f) continue;
            float P[3] = { S * piv[k][0] + O[0], S * piv[k][1] + O[1], S * piv[k][2] + O[2] };
            S *= f;
            for (int c = 0; c < 3; ++c) O[c] = f * O[c] + (1.f - f) * P[c];
        }
        for (int c = 0; c < 3; ++c) point[c] = S * point[c] + O[c];
        return S;
    }

    float CurrentScale() { return g_active && g_numModels ? Factor(G_HEAD) * Factor(G_NECK) * Factor(G_BODY) * (float)g_pulseMilli / 1000.f : 1.f; }

    std::string Status() { return g_status; }
}
