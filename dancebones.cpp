// =====================================================================
//  dancebones.cpp - see dancebones.h
// =====================================================================
#include "pch.h"
#include "dancebones.h"
#include "esp.h"
#include "trace.h"
#include "botctl.h"
#include "log.h"
#include "memory.h"
#include "minhook/include/MinHook.h"
#include <cmath>
#include <cstring>
#include <algorithm>

namespace DanceBones
{
    const std::vector<std::string> MOVE_NAMES = {
        "None", "Disco Point", "Arm Wave", "Floss", "Running Man", "Jumping Jacks", "Robot",
        "YMCA", "Chicken Dance", "Twist", "Club Pump", "Headbang", "Macarena",
        "Dab", "Gangnam Style", "Wave Hello", "Clapping", "Sprinkler", "Shuffle", "Swimming",
        "Air Guitar", "Raise The Roof", "Cabbage Patch", "Zombie Walk", "Ballet"
    };
    int NumMoves() { return (int)MOVE_NAMES.size() - 1; }

    static Settings g_cfg;
    Settings& Config() { return g_cfg; }

    // ---- the game ----
    typedef void (__cdecl* CalcSkel_t)(uintptr_t obj, int* partBits);
    typedef uintptr_t (__cdecl* GetClientDObj_t)(int ent, int localClient);
    typedef unsigned (__cdecl* SL_GetString_t)(const char* str);
    typedef const char* (__cdecl* SL_ConvertToString_t)(unsigned id);
    static const GetClientDObj_t      GetClientDObj      = (GetClientDObj_t)0x421B20;
    static const SL_GetString_t       SL_GetString       = (SL_GetString_t)0x5048B0;
    static const SL_ConvertToString_t SL_ConvertToString = (SL_ConvertToString_t)0x414290;
    static CalcSkel_t oCalcSkel = nullptr;
    constexpr uintptr_t ENTITIES = 0x1197AD8;
    constexpr int ENT_SIZE = 0x270, MAX_ENTS = 2048;

    // DObj fields
    constexpr int O_NUM_MODELS = 0x09, O_NUM_BONES = 0x0A, O_HAVE_BITS = 0x5C, O_MATS = 0x78, O_MODELS = 0x98;
    // XModel fields
    constexpr int X_NUM_BONES = 0x04, X_NUM_ROOT = 0x05, X_NAMES = 0x24, X_PARENTS = 0x28;

    struct Mat { float q[4]; float t[3]; float tw; };      // DObjAnimMat, 32 bytes: quaternion (x y z w), position

    enum Joint { J_SPINE, J_NECK, J_SHOULDER_L, J_SHOULDER_R, J_ELBOW_L, J_ELBOW_R, J_HIP_L, J_HIP_R, J_KNEE_L, J_KNEE_R, J_COUNT };
    static const char* const JOINT_NAMES[J_COUNT] = {
        "j_spineupper", "j_neck", "j_shoulder_le", "j_shoulder_ri", "j_elbow_le", "j_elbow_ri",
        "j_hip_le", "j_hip_ri", "j_knee_le", "j_knee_ri"
    };
    static unsigned g_jointIds[J_COUNT], g_spine4Id = 0;

    struct Cache
    {
        uintptr_t obj = 0;
        int numBones = 0;
        unsigned char parent[256];
        int joint[J_COUNT];
    };

    constexpr int MAX = 64;
    struct Live { uintptr_t obj; int ent; int move; float phase, speed; bool mirror; };
    static Live  g_live[MAX];
    static volatile LONG g_count = 0;
    static Cache g_cache[MAX];
    static float g_lastWritten[MAX][4];
    static Slot  g_modelSlots[MAX];
    static int   g_modelCount = 0;
    static volatile LONG g_ampMilli = 1000;
    static int   g_state = -1;
    static std::string g_status = "not started";
    static volatile LONG g_applied = 0, g_calls = 0, g_ours = 0, g_notReady = 0, g_noJoints = 0, g_lastJoints = -1;
    static volatile bool g_enemyDancing[MAX_ENTS];
    static volatile LONG g_shotsBlocked = 0;
    static int g_enemiesNow = 0;

    std::string Status()
    {
        if (g_state != 1) return g_status;
        return "changed " + std::to_string(g_applied) + " poses, joints " + std::to_string(g_lastJoints) + "/" + std::to_string((int)J_COUNT);
    }

    std::string EnemyStatus()
    {
        if (!g_cfg.enemies) return "off";
        return std::to_string(g_enemiesNow) + " enemies dancing, " + std::to_string(g_shotsBlocked) + " shots cancelled";
    }

    void SetStrength(float amp) { InterlockedExchange(&g_ampMilli, (LONG)(amp * 1000.f)); }

    // ---- quaternion maths ----
    static void QMul(const float a[4], const float b[4], float out[4])        // out = a * b
    {
        float x = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1];
        float y = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
        float z = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3];
        float w = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
        out[0] = x; out[1] = y; out[2] = z; out[3] = w;
    }
    static void QRot(const float q[4], const float v[3], float out[3])        // rotate a vector
    {
        float t[3] = { 2.f * (q[1] * v[2] - q[2] * v[1]), 2.f * (q[2] * v[0] - q[0] * v[2]), 2.f * (q[0] * v[1] - q[1] * v[0]) };
        out[0] = v[0] + q[3] * t[0] + (q[1] * t[2] - q[2] * t[1]);
        out[1] = v[1] + q[3] * t[1] + (q[2] * t[0] - q[0] * t[2]);
        out[2] = v[2] + q[3] * t[2] + (q[0] * t[1] - q[1] * t[0]);
    }

    static bool IsBelow(const Cache& c, int bone, int joint)                  // bone == joint or a child of it
    {
        for (int guard = 0; guard < 64; ++guard)
        {
            if (bone == joint) return true;
            int p = c.parent[bone];
            if (p == 0xFF || p >= bone) return false;
            bone = p;
        }
        return false;
    }

    // the dancer's own directions in the world: forward, left, up (from its tag_origin bone)
    struct Frame { float axis[3][3]; };

    // turn 'joint' (and everything below it) about one of the dancer's own axes
    static void Turn(const Cache& c, Mat* m, const Frame& f, int joint, int axis, float deg)
    {
        if (joint < 0 || fabsf(deg) < 0.05f) return;
        float h = deg * 3.14159265f / 360.f, s = sinf(h);
        float r[4] = { f.axis[axis][0] * s, f.axis[axis][1] * s, f.axis[axis][2] * s, cosf(h) };
        float pivot[3] = { m[joint].t[0], m[joint].t[1], m[joint].t[2] };
        for (int b = joint; b < c.numBones; ++b)
        {
            if (!IsBelow(c, b, joint)) continue;
            float nq[4];
            QMul(r, m[b].q, nq);
            memcpy(m[b].q, nq, sizeof(nq));
            float d[3] = { m[b].t[0] - pivot[0], m[b].t[1] - pivot[1], m[b].t[2] - pivot[2] }, rd[3];
            QRot(r, d, rd);
            m[b].t[0] = pivot[0] + rd[0]; m[b].t[1] = pivot[1] + rd[1]; m[b].t[2] = pivot[2] + rd[2];
        }
    }

    // ---- the dances: angles per joint for time t (in beats) ----
    // The dancer's axes: 0 = forward, 1 = its left, 2 = up.
    struct Pose { float spineTwist, spineLean, spineBow, neckNod, neckShake, lRaise, rRaise, lSwing, rSwing, lElbow, rElbow, lKick, rKick, lSpread, rSpread, lKnee, rKnee; };

    static Pose MakePose(int move, float t, float a)
    {
        const float PI2 = 6.2831853f;
        float s = sinf(PI2 * t), c = cosf(PI2 * t), s2 = sinf(PI2 * 0.5f * t);
        float as = fabsf(s);
        Pose p = {};
        switch (move)
        {
        case 1:  // Disco Point
            p.rRaise = (s2 > 0 ? 70.f : -20.f) * a; p.rSwing = 25.f;
            p.lRaise = -45.f; p.lElbow = -70.f; p.spineTwist = s * 12.f; p.lKnee = p.rKnee = as * 15.f;
            break;
        case 2:  // Arm Wave
            p.lRaise = sinf(PI2 * t) * 45.f * a; p.rRaise = -sinf(PI2 * t + 1.2f) * 45.f * a;
            p.lElbow = -sinf(PI2 * t + 1.6f) * 35.f; p.rElbow = sinf(PI2 * t + 2.8f) * 35.f;
            p.spineLean = s * 5.f;
            break;
        case 3:  // Floss
            p.lRaise = -65.f; p.rRaise = 65.f;
            p.lSwing = s * 40.f * a; p.rSwing = s * 40.f * a;
            p.spineTwist = -s * 15.f; p.spineLean = -s * 6.f;
            break;
        case 4:  // Running Man
            p.lKick = -s * 35.f * a; p.rKick = s * 35.f * a;
            p.lKnee = (s > 0 ? s : 0.f) * 50.f; p.rKnee = (s < 0 ? -s : 0.f) * 50.f;
            p.lRaise = -60.f; p.rRaise = 60.f; p.lSwing = s * 30.f; p.rSwing = s * 30.f;
            p.lElbow = -60.f; p.rElbow = 60.f;
            break;
        case 5:  // Jumping Jacks
        {
            float o = 0.5f + 0.5f * s;
            p.lRaise = (-60.f + 140.f * o) * a; p.rRaise = -p.lRaise;
            p.lSpread = 18.f * o; p.rSpread = -18.f * o;
            break;
        }
        case 6:  // Robot
        {
            int k = (int)floorf(t * 2.f);
            static const float ang[4] = { 0.f, 45.f, 90.f, -30.f };
            p.lRaise = ang[(k * 3 + 1) & 3]; p.rRaise = -ang[(k * 5 + 2) & 3];
            p.lElbow = (k & 1) ? -90.f : 0.f; p.rElbow = (k & 2) ? 90.f : 0.f;
            p.spineTwist = (float)((k * 7) % 3 - 1) * 20.f; p.neckShake = (float)((k * 5) % 3 - 1) * 25.f;
            break;
        }
        case 7:  // YMCA
        {
            int k = (int)floorf(t) & 3;
            if (k == 0)      { p.lRaise = 120.f; p.rRaise = -120.f; }
            else if (k == 1) { p.lRaise = 80.f; p.rRaise = -80.f; p.lElbow = 110.f; p.rElbow = -110.f; }
            else if (k == 2) { p.lRaise = 100.f; p.rRaise = -30.f; p.lElbow = -40.f; p.rElbow = -60.f; p.spineLean = 10.f; }
            else             { p.lRaise = 130.f; p.rRaise = -130.f; p.lElbow = 50.f; p.rElbow = -50.f; }
            break;
        }
        case 8:  // Chicken Dance
            p.lRaise = -20.f + as * 35.f * a; p.rRaise = -p.lRaise;
            p.lElbow = -120.f; p.rElbow = 120.f; p.lKnee = p.rKnee = 20.f + as * 10.f; p.neckNod = s * 15.f;
            break;
        case 9:  // Twist
            p.spineTwist = s * 30.f * a; p.lKnee = p.rKnee = 25.f;
            p.lRaise = -50.f; p.rRaise = 50.f; p.lElbow = -90.f; p.rElbow = 90.f;
            p.lSwing = -s * 25.f; p.rSwing = -s * 25.f;
            break;
        case 10: // Club Pump
            p.rRaise = -(130.f + s * 20.f * a); p.rElbow = -as * 30.f;
            p.lRaise = -50.f; p.lElbow = -40.f; p.neckNod = as * 15.f; p.lKnee = p.rKnee = as * 12.f;
            break;
        case 11: // Headbang
            p.neckNod = as * 40.f * a; p.spineBow = as * 15.f * a; p.lRaise = -40.f; p.rRaise = 40.f; p.lKnee = p.rKnee = as * 10.f;
            break;
        case 12: // Macarena
        {
            int k = (int)floorf(t) % 10;
            if (k < 2)      { p.lSwing = -80.f; if (k >= 1) p.rSwing = 80.f; }
            else if (k < 4) { p.lSwing = -80.f; p.rSwing = 80.f; p.lElbow = -20.f; p.rElbow = 20.f; }
            else if (k < 6) { p.lSwing = -60.f; p.rSwing = 60.f; p.lElbow = -120.f; p.rElbow = 120.f; }
            else if (k < 8) { p.lRaise = 90.f; p.rRaise = -90.f; p.lElbow = 100.f; p.rElbow = -100.f; }
            else            { p.lRaise = -40.f; p.rRaise = 40.f; p.spineTwist = s * 20.f * a; p.lKnee = p.rKnee = 20.f; }
            if (k < 6) { p.lRaise -= 40.f; p.rRaise += 40.f; }
            break;
        }
        case 13: // Dab: face into one elbow, the other arm up and out; sides change every 2 beats
        {
            bool left = ((int)floorf(t * 0.5f) & 1) != 0;
            float up = 55.f * a, face = -110.f;
            if (left) { p.rRaise = -up; p.rSwing = -30.f; p.lRaise = 40.f; p.lSwing = -80.f; p.lElbow = face; p.neckShake = 25.f; }
            else      { p.lRaise = up;  p.lSwing = 30.f;  p.rRaise = -40.f; p.rSwing = 80.f; p.rElbow = -face; p.neckShake = -25.f; }
            p.neckNod = 30.f; p.spineBow = 10.f;
            break;
        }
        case 14: // Gangnam Style: hands crossed in front, bouncing knees, hop from leg to leg
            p.lRaise = -20.f; p.rRaise = 20.f; p.lSwing = -70.f; p.rSwing = 70.f; p.lElbow = -50.f; p.rElbow = 50.f;
            p.lKnee = 20.f + as * 20.f * a; p.rKnee = 20.f + (1.f - as) * 20.f * a;
            p.lKick = -as * 15.f; p.rKick = -(1.f - as) * 15.f; p.spineLean = s * 6.f;
            break;
        case 15: // Wave Hello
            p.rRaise = -130.f; p.rElbow = s * 35.f * a; p.lRaise = -60.f; p.neckShake = -10.f;
            break;
        case 16: // Clapping
        {
            float clap = 0.5f + 0.5f * sinf(PI2 * 2.f * t);
            p.lSwing = -(55.f + clap * 30.f * a); p.rSwing = 55.f + clap * 30.f * a;
            p.lRaise = -10.f; p.rRaise = 10.f; p.lElbow = -40.f; p.rElbow = 40.f; p.lKnee = p.rKnee = as * 10.f;
            break;
        }
        case 17: // Sprinkler: hand behind the head, the other arm "sprays" in steps
        {
            int k = (int)floorf(t * 4.f) % 8;
            float step = (float)(k < 4 ? k : 8 - k) * 15.f;
            p.lRaise = 110.f; p.lElbow = 130.f; p.rSwing = 85.f; p.rRaise = -15.f;
            p.spineTwist = -30.f + step * a; p.lKnee = p.rKnee = 15.f;
            break;
        }
        case 18: // Shuffle
            p.lSpread = s * 20.f * a; p.rSpread = s * 20.f * a; p.lKnee = p.rKnee = 15.f + as * 15.f;
            p.lRaise = -55.f; p.rRaise = 55.f; p.lElbow = -80.f; p.rElbow = 80.f; p.lSwing = -s * 20.f; p.rSwing = s * 20.f;
            break;
        case 19: // Swimming (front crawl)
            p.lRaise = 60.f + s * 70.f * a; p.rRaise = -(60.f - s * 70.f * a);
            p.lSwing = -c * 60.f; p.rSwing = -c * 60.f; p.spineTwist = s * 15.f; p.spineBow = 15.f;
            break;
        case 20: // Air Guitar
            p.lSwing = -55.f; p.lRaise = -10.f; p.lElbow = -40.f;
            p.rSwing = 40.f; p.rRaise = 30.f; p.rElbow = sinf(PI2 * 2.f * t) * 30.f * a + 60.f;
            p.neckNod = as * 25.f; p.spineBow = -10.f + as * 10.f; p.lKnee = 20.f;
            break;
        case 21: // Raise The Roof
            p.lRaise = 100.f + as * 25.f * a; p.rRaise = -p.lRaise; p.lElbow = 70.f - as * 40.f; p.rElbow = -p.lElbow;
            p.lKnee = p.rKnee = as * 15.f; p.neckNod = -10.f;
            break;
        case 22: // Cabbage Patch: hands in front, circling
            p.lSwing = -70.f + s * 20.f * a; p.rSwing = 70.f + s * 20.f * a;
            p.lRaise = c * 25.f * a; p.rRaise = c * 25.f * a; p.lElbow = -90.f; p.rElbow = 90.f; p.spineTwist = s * 10.f;
            break;
        case 23: // Zombie Walk
            p.lSwing = -85.f; p.rSwing = 85.f; p.lRaise = -5.f; p.rRaise = 5.f;
            p.neckNod = 20.f; p.neckShake = s * 15.f; p.spineBow = 10.f;
            p.lKick = -s * 20.f * a; p.rKick = s * 20.f * a; p.lKnee = p.rKnee = 10.f;
            break;
        case 24: // Ballet
            p.lRaise = 140.f; p.rRaise = -140.f; p.lElbow = 45.f; p.rElbow = -45.f;
            p.rKick = 60.f * a; p.rKnee = 0.f; p.spineTwist = s * 20.f; p.neckNod = -10.f;
            break;
        default: break;
        }
        return p;
    }

    static void ApplyPose(const Cache& c, Mat* m, const Frame& f, Pose p, float scale, bool mirror)
    {
        float* all = &p.spineTwist;
        for (int i = 0; i < (int)(sizeof(Pose) / sizeof(float)); ++i) all[i] *= scale;
        if (mirror)
        {
            std::swap(p.lRaise, p.rRaise); std::swap(p.lSwing, p.rSwing); std::swap(p.lElbow, p.rElbow);
            std::swap(p.lKick, p.rKick); std::swap(p.lSpread, p.rSpread); std::swap(p.lKnee, p.rKnee);
            p.lRaise = -p.lRaise; p.rRaise = -p.rRaise; p.lSwing = -p.lSwing; p.rSwing = -p.rSwing;
            p.lElbow = -p.lElbow; p.rElbow = -p.rElbow; p.lSpread = -p.lSpread; p.rSpread = -p.rSpread;
            p.spineTwist = -p.spineTwist; p.spineLean = -p.spineLean; p.neckShake = -p.neckShake;
        }
        // from the body outwards (a parent before its children)
        Turn(c, m, f, c.joint[J_SPINE], 2, p.spineTwist);
        Turn(c, m, f, c.joint[J_SPINE], 0, p.spineLean);
        Turn(c, m, f, c.joint[J_SPINE], 1, p.spineBow);
        Turn(c, m, f, c.joint[J_NECK], 1, p.neckNod);
        Turn(c, m, f, c.joint[J_NECK], 2, p.neckShake);
        Turn(c, m, f, c.joint[J_SHOULDER_L], 0, p.lRaise);
        Turn(c, m, f, c.joint[J_SHOULDER_L], 2, p.lSwing);
        Turn(c, m, f, c.joint[J_SHOULDER_R], 0, p.rRaise);
        Turn(c, m, f, c.joint[J_SHOULDER_R], 2, p.rSwing);
        Turn(c, m, f, c.joint[J_ELBOW_L], 2, p.lElbow);
        Turn(c, m, f, c.joint[J_ELBOW_R], 2, p.rElbow);
        Turn(c, m, f, c.joint[J_HIP_L], 1, p.lKick);
        Turn(c, m, f, c.joint[J_HIP_L], 0, p.lSpread);
        Turn(c, m, f, c.joint[J_HIP_R], 1, p.rKick);
        Turn(c, m, f, c.joint[J_HIP_R], 0, p.rSpread);
        Turn(c, m, f, c.joint[J_KNEE_L], 1, p.lKnee);
        Turn(c, m, f, c.joint[J_KNEE_R], 1, p.rKnee);
    }

    static bool BoneReady(uintptr_t obj, int b)
    {
        const unsigned* have = (const unsigned*)(obj + O_HAVE_BITS);
        return (have[b >> 5] & (0x80000000u >> (b & 31))) != 0;          // the game's order: highest bit = first bone
    }

    // read the model's bone tree (body first, then attached models like the head)
    static bool BuildCache(uintptr_t obj, Cache& c)
    {
        c.obj = obj;
        c.numBones = *(unsigned char*)(obj + O_NUM_BONES);
        int numModels = *(unsigned char*)(obj + O_NUM_MODELS);
        uintptr_t* models = *(uintptr_t**)(obj + O_MODELS);
        if (!models || c.numBones <= 0 || numModels <= 0) return false;
        memset(c.parent, 0xFF, sizeof(c.parent));
        for (int j = 0; j < J_COUNT; ++j) c.joint[j] = -1;
        int spine4 = -1, body = 0, base = 0;
        for (int mi = 0; mi < numModels && base < c.numBones; ++mi)
        {
            uintptr_t xm = models[mi];
            if (!xm) return false;
            int nb = *(unsigned char*)(xm + X_NUM_BONES), nr = *(unsigned char*)(xm + X_NUM_ROOT);
            const unsigned char* parents = *(const unsigned char**)(xm + X_PARENTS);
            const unsigned short* names = *(const unsigned short**)(xm + X_NAMES);
            if (mi == 0) body = nb;
            for (int i = 0; i < nb && base + i < c.numBones; ++i)
            {
                int b = base + i;
                if (i >= nr && parents)
                {
                    int p = i - parents[i - nr];
                    c.parent[b] = (p >= 0 && p < i) ? (unsigned char)(base + p) : 0xFF;
                }
                unsigned name = names ? names[i] : 0;
                if (name && name == g_spine4Id && mi == 0) spine4 = b;
                // a name that exists twice (body AND head have j_neck): the later model is the one the game uses
                for (int j = 0; j < J_COUNT; ++j) if (name && name == g_jointIds[j]) c.joint[j] = b;
            }
            base += nb;
        }
        if (spine4 >= 0)
            for (int b = body; b < c.numBones; ++b)
                if (c.parent[b] == 0xFF) c.parent[b] = (unsigned char)spine4;      // the head hangs under the upper spine
        return true;
    }

    static void AfterSkel(uintptr_t obj)              // SEH only
    {
        __try
        {
            int n = g_count;
            for (int i = 0; i < n; ++i)
            {
                if (g_live[i].obj != obj || g_live[i].move <= 0) continue;
                InterlockedIncrement(&g_ours);
                Cache& c = g_cache[i];
                if (c.obj != obj && !BuildCache(obj, c)) return;
                int found = 0;
                for (int j = 0; j < J_COUNT; ++j) if (c.joint[j] >= 0) ++found;
                g_lastJoints = found;
                Mat* m = *(Mat**)(obj + O_MATS);
                if (!m) return;
                int probe = -1;
                for (int j = J_SHOULDER_L; j < J_COUNT && probe < 0; ++j) if (c.joint[j] >= 0 && BoneReady(obj, c.joint[j])) probe = c.joint[j];
                if (probe < 0) { InterlockedIncrement(&g_notReady); return; }
                if (memcmp(m[probe].q, g_lastWritten[i], sizeof(float) * 4) == 0) return;      // already done this frame

                // the dancer's own directions, from its tag_origin bone (bone 0)
                Frame f;
                static const float X[3] = { 1, 0, 0 }, Y[3] = { 0, 1, 0 }, Z[3] = { 0, 0, 1 };
                if (BoneReady(obj, 0)) { QRot(m[0].q, X, f.axis[0]); QRot(m[0].q, Y, f.axis[1]); QRot(m[0].q, Z, f.axis[2]); }
                else { memcpy(f.axis[0], X, 12); memcpy(f.axis[1], Y, 12); memcpy(f.axis[2], Z, 12); }

                float beats = (float)GetTickCount() * 0.001f * (float)(g_cfg.bpm < 30 ? 30 : g_cfg.bpm) / 60.f;
                float t = beats * g_live[i].speed + (g_cfg.sync ? 0.f : g_live[i].phase);
                Pose p = MakePose(g_live[i].move, t, (float)g_ampMilli / 1000.f);
                ApplyPose(c, m, f, p, (float)g_cfg.intensity / 100.f, g_cfg.mirror && g_live[i].mirror);
                memcpy(g_lastWritten[i], m[probe].q, sizeof(float) * 4);
                InterlockedIncrement(&g_applied);
                return;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }

    static void (*volatile g_skelCallback)(uintptr_t) = nullptr;
    void SetSkelCallback(void (*cb)(uintptr_t obj)) { g_skelCallback = cb; }

    static void __cdecl hkCalcSkel(uintptr_t obj, int* partBits)
    {
        oCalcSkel(obj, partBits);
        InterlockedIncrement(&g_calls);
        if (g_count > 0) AfterSkel(obj);
        if (void (*cb)(uintptr_t) = g_skelCallback) cb(obj);        // after the dance, so the effects see the final pose
    }

    // dancing enemies do not shoot (called from the bullet hook in trace.cpp)
    static bool FireFilter(uintptr_t attacker)
    {
        if (!g_cfg.enemies || !g_cfg.noShooting) return false;
        if (attacker < ENTITIES) return false;
        uintptr_t n = (attacker - ENTITIES) / ENT_SIZE;
        if (n >= (uintptr_t)MAX_ENTS || !g_enemyDancing[n]) return false;
        InterlockedIncrement(&g_shotsBlocked);
        return true;
    }

    static bool CheckBytes(uintptr_t addr, const uint8_t* b, int n)
    {
        for (int i = 0; i < n; ++i) if (Mem::Read<uint8_t>(addr + i, 0) != b[i]) return false;
        return true;
    }

    static bool RegisterNames()
    {
        __try
        {
            for (int j = 0; j < J_COUNT; ++j) g_jointIds[j] = SL_GetString(JOINT_NAMES[j]) & 0xFFFF;
            g_spine4Id = SL_GetString("j_spine4") & 0xFFFF;
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool Install()
    {
        if (g_state >= 0) return g_state == 1;
        g_state = 0;
        static const uint8_t SKEL[8] = { 0x83, 0xEC, 0x7C, 0x55, 0x8B, 0xAC, 0x24, 0x84 };
        static const uint8_t DOBJ[8] = { 0x8B, 0x44, 0x24, 0x04, 0x0F, 0xBF, 0x04, 0x45 };
        if (!CheckBytes(0x47BDE0, SKEL, 8) || !CheckBytes(0x421B20, DOBJ, 8))
        { g_status = "game version does not match"; Log::Write("[DANCE] %s", g_status.c_str()); return false; }
        if (!RegisterNames()) { g_status = "bone names could not be registered"; return false; }
        MH_STATUS s = MH_CreateHook((void*)0x47BDE0, (void*)&hkCalcSkel, (void**)&oCalcSkel);
        if (s == MH_OK) s = MH_EnableHook((void*)0x47BDE0);
        if (s != MH_OK) { g_status = std::string("hook failed: ") + MH_StatusToString(s); Log::Write("[DANCE] %s", g_status.c_str()); return false; }
        g_state = 1;
        Trace::SetFireFilter(&FireFilter);
        Log::Write("[DANCE] skeleton hook installed");
        return true;
    }

    static uintptr_t ObjFor(int ent)                  // SEH only
    {
        __try { return GetClientDObj(ent, 0); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }

    void SetDancers(const Slot* slots, int count)
    {
        if (count > MAX) count = MAX;
        memcpy(g_modelSlots, slots, sizeof(Slot) * (size_t)count);
        g_modelCount = count;
    }

    // ---- real enemies ----
    struct EnemyState { bool on; int move; float phase, mirrorRoll; float pos[3]; };
    static EnemyState g_enemy[MAX_ENTS];

    void Tick(bool inMatch)
    {
        if (!inMatch) g_modelCount = 0;
        Slot all[MAX];
        int n = 0;
        for (int i = 0; i < g_modelCount && n < MAX; ++i) all[n++] = g_modelSlots[i];

        // the real enemies
        static bool lastEnemies = false;
        int dancing = 0;
        if (g_cfg.enemies && inMatch)
        {
            if (g_cfg.noShooting) Trace::EnsureWeaponHook();          // the bullet hook that cancels their shots
            bool seen[MAX_ENTS] = {};
            for (int i = 0; i < Esp::TargetCount() && n < MAX; ++i)
            {
                const Esp::Target& t = Esp::GetTarget(i);
                if (t.ally || t.vehicle || t.object || t.hp <= 0 || t.entNum <= 0 || t.entNum >= MAX_ENTS) continue;
                EnemyState& e = g_enemy[t.entNum];
                if (!e.on)
                {
                    e.on = true;
                    e.move = g_cfg.enemyMove > 0 ? g_cfg.enemyMove : 1 + rand() % NumMoves();
                    e.phase = (float)(rand() % 1000) / 250.f;
                    e.mirrorRoll = (float)(rand() % 2);
                    e.pos[0] = t.feet.x; e.pos[1] = t.feet.y; e.pos[2] = t.feet.z;
                }
                else if (g_cfg.enemyMove > 0) e.move = g_cfg.enemyMove;
                seen[t.entNum] = true;
                g_enemyDancing[t.entNum] = true;
                if (g_cfg.enemyHold) BotCtl::Hold(t.entNum, e.pos);
                all[n++] = { t.entNum, e.move, e.phase, 1.f };
                ++dancing;
            }
            for (int k = 1; k < MAX_ENTS; ++k)
                if (!seen[k]) { g_enemy[k].on = false; g_enemyDancing[k] = false; }
        }
        else if (lastEnemies)
            for (int k = 0; k < MAX_ENTS; ++k) { g_enemy[k].on = false; g_enemyDancing[k] = false; }
        lastEnemies = g_cfg.enemies && inMatch;
        g_enemiesNow = dancing;

        if (n == 0 && g_count == 0) return;
        if (n > 0 && !Install()) return;
        if (g_state != 1) return;
        // fill the new list, then make it visible (the hook runs on other threads)
        InterlockedExchange(&g_count, 0);
        for (int i = 0; i < n; ++i)
        {
            uintptr_t obj = ObjFor(all[i].ent);
            g_live[i].obj = obj;
            g_live[i].ent = all[i].ent;
            g_live[i].move = all[i].move;
            g_live[i].phase = all[i].phase;
            g_live[i].speed = all[i].speed;
            g_live[i].mirror = ((all[i].ent * 7) & 2) != 0;            // about half of them mirrored
            if (g_cache[i].obj != obj) { g_cache[i].obj = 0; memset(g_lastWritten[i], 0, sizeof(g_lastWritten[i])); }
        }
        InterlockedExchange(&g_count, n);
    }

    // ---- log ----
    static void LogBonesSafe(uintptr_t obj)           // SEH only
    {
        __try
        {
            int numModels = *(unsigned char*)(obj + O_NUM_MODELS), numBones = *(unsigned char*)(obj + O_NUM_BONES);
            uintptr_t* models = *(uintptr_t**)(obj + O_MODELS);
            Log::Write("[DANCE] dobj %p: %d models, %d bones", (void*)obj, numModels, numBones);
            int base = 0;
            for (int mi = 0; mi < numModels; ++mi)
            {
                uintptr_t xm = models[mi];
                int nb = *(unsigned char*)(xm + X_NUM_BONES), nr = *(unsigned char*)(xm + X_NUM_ROOT);
                const unsigned short* names = *(const unsigned short**)(xm + X_NAMES);
                const unsigned char* parents = *(const unsigned char**)(xm + X_PARENTS);
                Log::Write("[DANCE]  model %d '%s': %d bones (%d roots)", mi, *(const char**)xm, nb, nr);
                Mat* m = *(Mat**)(obj + O_MATS);
                for (int i = 0; i < nb; ++i)
                {
                    const char* nm = names ? SL_ConvertToString(names[i]) : "?";
                    int p = (i >= nr && parents) ? i - parents[i - nr] : -1;
                    Log::Write("[DANCE]   %3d %-24s parent %3d %s pos %.1f %.1f %.1f", base + i, nm ? nm : "?", p,
                               BoneReady(obj, base + i) ? "ok" : "--", m ? m[base + i].t[0] : 0.f, m ? m[base + i].t[1] : 0.f, m ? m[base + i].t[2] : 0.f);
                }
                base += nb;
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log::Write("[DANCE] reading the bones failed"); }
    }

    void LogFirstDancer()
    {
        Log::Write("[DANCE] %s | calls %d, ours %d, not ready %d", Status().c_str(), (int)g_calls, (int)g_ours, (int)g_notReady);
        int n = g_count;
        if (n <= 0) { Log::Write("[DANCE] no dancer with arm / leg moves"); return; }
        if (!g_live[0].obj) { Log::Write("[DANCE] dancer 0 has no client model (entity %d)", g_live[0].ent); return; }
        LogBonesSafe(g_live[0].obj);
    }
}
