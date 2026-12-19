// =====================================================================
//  Basic aimbot - see aimbot.h
//
//  View angles: two floats at iw5sp.exe + Offsets::ViewAngles
//  (from cragson's mw3-surviv0r). Normally [0] = pitch (up/down,
//  positive = looking down) and [1] = yaw (left/right). The order is
//  checked against the camera the first time the aimbot runs.
//
//  Aiming uses the DIFFERENCE between where the camera looks now and
//  where it should look, added to the view angles. That way it does
//  not matter if the game stores the angles with an extra offset.
// =====================================================================

#include "pch.h"
#include "aimbot.h"
#include "esp.h"
#include "menu.h"
#include "memory.h"
#include "offsets.h"
#include "log.h"
#include "trace.h"
#include <cmath>

namespace Aimbot
{
    static Settings g_cfg;
    Settings& Config() { return g_cfg; }

    static const float RAD2DEG = 57.2957795f;

    static int  g_pitchIdx = 0, g_yawIdx = 1;   // which float is which
    static bool g_orderChecked = false;
    static std::string g_status = "off";
    static int g_blocked = 0;
    static bool g_pendingThroughWall = false, g_targetThroughWall = false;   // autowall: current target is behind cover
    static int   g_lastTargetEnt = -1;   // entity we were on last frame (sticky target / switch delay)
    static DWORD g_switchTick = 0;       // when we changed to a new target
    static bool g_hitCheckWorks = true;
    static int  g_hitChecks = 0, g_hitCheckHits = 0, g_hitCheckDoubts = 0;       // bots in the FOV skipped because they are behind walls

    static float Wrap180(float a)
    {
        while (a > 180.f)  a -= 360.f;
        while (a < -180.f) a += 360.f;
        return a;
    }

    static bool KeyHeld()
    {
        static const int keys[] = { VK_RBUTTON, VK_LBUTTON, VK_LMENU, VK_LSHIFT, VK_XBUTTON1, VK_XBUTTON2 };
        if (g_cfg.key < 0 || g_cfg.key >= 6) return true;          // "Always on"
        return (GetAsyncKeyState(keys[g_cfg.key]) & 0x8000) != 0;
    }

    static uintptr_t AnglesAddr() { return Mem::Game(Offsets::ViewAngles); }

    static bool ReadAngles(float v[2])
    {
        v[0] = Mem::Read<float>(AnglesAddr(), NAN);
        v[1] = Mem::Read<float>(AnglesAddr() + 4, NAN);
        return v[0] == v[0] && v[1] == v[1] && fabsf(v[0]) < 100000.f && fabsf(v[1]) < 100000.f;
    }

    // Figure out which of the two floats is pitch and which is yaw
    static void CheckOrder()
    {
        float v[2], camPitch, camYaw;
        if (!ReadAngles(v) || !Esp::CameraAngles(camPitch, camYaw)) return;
        g_orderChecked = true;
        bool normal  = fabsf(Wrap180(v[0] - camPitch)) < 5.f && fabsf(Wrap180(v[1] - camYaw)) < 5.f;
        bool swapped = fabsf(Wrap180(v[1] - camPitch)) < 5.f && fabsf(Wrap180(v[0] - camYaw)) < 5.f;
        if (swapped && !normal) { g_pitchIdx = 1; g_yawIdx = 0; }
        Log::Write("[AIM] view angles %.1f %.1f | camera pitch %.1f yaw %.1f -> using [%d]=pitch [%d]=yaw%s",
                   v[0], v[1], camPitch, camYaw, g_pitchIdx, g_yawIdx,
                   (normal || swapped) ? "" : " (no exact match, using the default order)");
    }

    // Best target. Normal mode: inside the FOV circle on screen. 360 mode:
    // anywhere around you. `angle` = degrees between your crosshair and the
    // target, `onScreen` = sx/sy are valid.
    static bool FindTarget(Esp::Vec3& aimPoint, float& sxOut, float& syOut, bool& onScreen, float& angle, int& bestIndex)
    {
        static const Esp::Bone bones[] = { Esp::Bone::Head, Esp::Bone::Neck, Esp::Bone::Chest, Esp::Bone::Stomach, Esp::Bone::Pelvis };
        bool autoBone = g_cfg.bone == 4;
        int  firstBone = (g_cfg.bone < 0 || g_cfg.bone > 3) ? 0 : g_cfg.bone;
        int  boneCount = autoBone ? 5 : 1;
        Esp::Bone bone = bones[firstBone];

        float cx, cy;
        Esp::ScreenCenter(cx, cy);
        float bestScore = 1e30f;
        bool found = false;
        Esp::Vec3 cam = Esp::CameraPos();
        float from[3] = { cam.x, cam.y, cam.z };
        g_blocked = 0;

        // where the crosshair points
        float camPitch = 0.f, camYaw = 0.f;
        Esp::CameraAngles(camPitch, camYaw);
        float cp = cosf(camPitch / RAD2DEG), sp = sinf(camPitch / RAD2DEG);
        float fwd[3] = { cp * cosf(camYaw / RAD2DEG), cp * sinf(camYaw / RAD2DEG), -sp };

        for (int i = 0; i < Esp::TargetCount(); ++i)
        {
            const Esp::Target& t = Esp::GetTarget(i);
            g_pendingThroughWall = false;
            if (t.ally) continue;
            if (t.vehicle && !g_cfg.helicopters) continue;
            if (t.object && !g_cfg.explosives) continue;
            if (g_cfg.ignoreDowned && t.downed) continue;
            if (g_cfg.maxDistance > 0 && t.meters > (float)g_cfg.maxDistance) continue;

            Esp::Vec3 p = Esp::BonePos(t, bone);
            float dx = p.x - cam.x, dy = p.y - cam.y, dz = p.z - cam.z;
            float len = sqrtf(dx * dx + dy * dy + dz * dz);
            if (len < 1.f) continue;
            float dot = (dx * fwd[0] + dy * fwd[1] + dz * fwd[2]) / len;
            float ang = acosf(dot > 1.f ? 1.f : (dot < -1.f ? -1.f : dot)) * RAD2DEG;

            float sx = 0.f, sy = 0.f;
            bool vis = Esp::WorldToScreen(p, sx, sy);
            float score;
            if (g_cfg.fullCircle)
                score = (g_cfg.priority == 0) ? ang : (g_cfg.priority == 1 ? t.meters : (float)t.hp);
            else
            {
                if (!vis) continue;
                float d = sqrtf((sx - cx) * (sx - cx) + (sy - cy) * (sy - cy));
                if (d > (float)g_cfg.fov) continue;
                score = (g_cfg.priority == 0) ? d : (g_cfg.priority == 1 ? t.meters : (float)t.hp);
            }
            // Sticky target: the bot we are already on always wins, as long as
            // it still passes every check below
            if (g_cfg.sticky && t.entNum == g_lastTargetEnt) score = -1e9f;
            if (score >= bestScore) continue;                       // can't beat the current best

            // Can we hit it? (only checked for bots that could become the target)
            // Auto bone: try head, neck, chest, stomach, pelvis and take the
            // first one that works.
            if ((g_cfg.visibleOnly || g_cfg.hitCheck || autoBone) && Trace::Init())
            {
                bool ok = false, throughWall = false;
                for (int b = 0; b < boneCount && !ok; ++b)
                {
                    Esp::Vec3 q = autoBone ? Esp::BonePos(t, bones[b]) : p;
                    float to[3] = { q.x, q.y, q.z };
                    if (g_cfg.hitCheck && g_hitCheckWorks)
                    {
                        int r = Trace::WouldHit(from, to, t.entNum);
                        ++g_hitChecks;
                        if (r == 1) { ok = true; ++g_hitCheckHits; }
                        else if (r >= 0 && (t.vehicle || t.object)) ok = Trace::Visible(from, to);   // vehicles / objects: a clear line is enough
                        else if (r < 0) g_hitCheckWorks = false;
                        else if (g_hitCheckHits == 0 && Trace::Visible(from, to)) ++g_hitCheckDoubts;   // in plain sight, yet "no hit"
                    }
                    else
                        ok = !g_cfg.visibleOnly || Trace::Visible(from, to);
                    if (ok) p = q;
                }
                // Autowall: nothing hittable in the open - is the cover thin
                // enough to shoot through? Only when a WALL is in the way (a
                // teammate standing in the line does not count as cover).
                if (!ok && g_cfg.autowall)
                {
                    // at most 2 body points per bot: the penetration check costs several traces
                    for (int b = 0; b < boneCount && b < 2 && !ok; ++b)
                    {
                        Esp::Vec3 q = autoBone ? Esp::BonePos(t, bones[b == 0 ? 0 : 2]) : p;   // head, then chest
                        float to[3] = { q.x, q.y, q.z };
                        // only when a wall really is in the way
                        if (Trace::Visible(from, to)) continue;
                        // the game's own penetration for your weapon; if that is not
                        // available (no shot fired yet), fall back to cover thickness
                        int pen = Trace::CanPenetrate(from, to, t.entNum);
                        if (pen < 0)
                        {
                            float wall = Trace::WallThickness(from, to);
                            pen = (wall > 0.f && wall <= (float)g_cfg.autowallMax) ? 1 : 0;
                        }
                        if (pen == 1) { ok = true; throughWall = true; p = q; }
                    }
                }
                // Safety: if the hit check has never once said "hit", it does not
                // work on this game version - fall back to the plain wall check.
                if (g_hitCheckWorks && g_hitCheckDoubts > 300 && g_hitCheckHits == 0)
                {
                    g_hitCheckWorks = false;
                    Log::Write("[AIM] hit check never confirmed a hit - switched back to the wall check");
                }
                if (!ok) { ++g_blocked; continue; }
                g_pendingThroughWall = throughWall;
                // the chosen bone may differ from the one used for ranking
                dx = p.x - cam.x; dy = p.y - cam.y; dz = p.z - cam.z;
                len = sqrtf(dx * dx + dy * dy + dz * dz);
                if (len < 1.f) continue;
                dot = (dx * fwd[0] + dy * fwd[1] + dz * fwd[2]) / len;
                ang = acosf(dot > 1.f ? 1.f : (dot < -1.f ? -1.f : dot)) * RAD2DEG;
                vis = Esp::WorldToScreen(p, sx, sy);
            }
            bestIndex = i;
            g_targetThroughWall = g_pendingThroughWall;
            bestScore = score; aimPoint = p; sxOut = sx; syOut = sy; onScreen = vis; angle = ang; found = true;
        }
        return found;
    }

    // ---- Auto shoot: presses / releases the left mouse button for you ----
    static bool  g_fireDown = false;
    static DWORD g_fireT = 0;

    static bool GameHasFocus()
    {
        DWORD pid = 0;
        HWND w = GetForegroundWindow();
        if (!w) return false;
        GetWindowThreadProcessId(w, &pid);
        return pid == GetCurrentProcessId();
    }

    static void AutoFire(bool want)
    {
        DWORD now = GetTickCount();
        if (want && !GameHasFocus()) want = false;          // never click into other windows
        // Tap mode: short presses, one per shot. Each press is a fresh decision,
        // so a full-auto weapon can't keep spraying after the target is gone
        // (holding the button always costs a round or two, because the game
        // only notices the release on its next input update).
        // Hold mode: keep it down, let go briefly every 120 ms for single-shot
        // weapons.
        DWORD tap  = (DWORD)(g_cfg.tapMs < 10 ? 10 : (g_cfg.tapMs > 200 ? 200 : g_cfg.tapMs));
        DWORD down = g_cfg.fireMode == 0 ? tap : 120;
        DWORD up   = g_cfg.fireMode == 0 ? tap : 30;
        if (g_fireDown)
        {
            if (!want || now - g_fireT >= down) { mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0); g_fireDown = false; g_fireT = now; }
        }
        else if (want && now - g_fireT >= up)
        {
            mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0); g_fireDown = true; g_fireT = now;
        }
    }

    void Stop()
    {
        if (g_fireDown) { mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0); g_fireDown = false; }
        Trace::ClearBulletTarget();
        Esp::Config().aimObjects = false;
    }

    static void DrawFovCircle()
    {
        float cx, cy;
        Esp::ScreenCenter(cx, cy);
        const int N = 64;
        float r = (float)g_cfg.fov;
        for (int i = 0; i < N; ++i)
        {
            float a1 = i * 6.2831853f / N, a2 = (i + 1) * 6.2831853f / N;
            Menu::DrawLine(cx + cosf(a1) * r, cy + sinf(a1) * r, cx + cosf(a2) * r, cy + sinf(a2) * r,
                           1.f, D3DCOLOR_ARGB(160, 255, 255, 255));
        }
    }

    void Tick()
    {
        Esp::Config().aimObjects = g_cfg.explosives;      // ask the entity scan to list enemy claymores / gas too
        if (!Esp::Update()) { g_status = "not in a match"; Stop(); return; }
        if (!g_orderChecked) CheckOrder();
        if (g_cfg.drawFov && !g_cfg.fullCircle) DrawFovCircle();

        Esp::Vec3 p; float sx = 0.f, sy = 0.f, angle = 180.f; bool onScreen = false;
        int targetIndex = -1;
        bool have = FindTarget(p, sx, sy, onScreen, angle, targetIndex);
        g_status = have ? (g_targetThroughWall ? "target behind cover (autowall)" : "target found")
                        : (g_blocked ? std::to_string(g_blocked) + " behind walls" : "no target");

        // Remember who we are on; note the moment we change to someone else
        {
            int ent = have ? Esp::GetTarget(targetIndex).entNum : -1;
            if (ent != g_lastTargetEnt) { if (ent >= 0) g_switchTick = GetTickCount(); g_lastTargetEnt = ent; }
        }
        bool settled = GetTickCount() - g_switchTick >= (DWORD)(g_cfg.switchDelay < 0 ? 0 : g_cfg.switchDelay);

        // Silent aim: tell the bullet hook where to send your bullets
        bool silent = g_cfg.silent && Trace::InstallBulletHook();
        if (silent && have)
        {
            Esp::Vec3 e = Esp::CameraPos();
            float tgt[3] = { p.x, p.y, p.z }, eye[3] = { e.x, e.y, e.z };
            const Esp::Target& t = Esp::GetTarget(targetIndex);
            float feet[3] = { t.feet.x, t.feet.y, t.feet.z };
            Trace::SetBulletTarget(tgt, eye, Esp::LiveFeet(t.entNum), feet);
            if (g_cfg.hitCheck && g_hitCheckWorks)
            {
                // other body points of the same bot, for the check at the moment of the shot
                static const Esp::Bone order[] = { Esp::Bone::Chest, Esp::Bone::Stomach, Esp::Bone::Neck, Esp::Bone::Head, Esp::Bone::Pelvis };
                float alts[5][3];
                for (int b = 0; b < 5; ++b) { Esp::Vec3 q = Esp::BonePos(t, order[b]); alts[b][0] = q.x; alts[b][1] = q.y; alts[b][2] = q.z; }
                Trace::SetBulletBackups(t.entNum, alts, 5);
            }
            int shots = 0, onTarget = 0;
            Trace::ShotStats(shots, onTarget);
            g_status = g_targetThroughWall ? "silent: locked (through cover)" : "silent: locked";
            if (shots > 0) g_status += " | " + std::to_string(onTarget) + "/" + std::to_string(shots) + " shots on target (" +
                                       std::to_string(onTarget * 100 / shots) + "%)";
        }
        else
        {
            Trace::ClearBulletTarget();
            if (g_cfg.silent && !silent) g_status = "silent aim not available (see log)";
        }

        // Auto shoot: silent aim hits from anywhere, normal aim needs the crosshair on target
        if (g_cfg.autoShoot) AutoFire(have && settled && (silent || angle < 2.0f));
        else if (g_fireDown) AutoFire(false);

        if (have && onScreen && g_cfg.showTarget)
        {
            Menu::DrawRect(sx - 3.f, sy - 3.f, 6.f, 6.f, D3DCOLOR_ARGB(255, 255, 255, 255));
            Menu::DrawOutline(sx - 4.f, sy - 4.f, 8.f, 8.f, 1.f, D3DCOLOR_ARGB(255, 0, 0, 0));
        }
        if (!have || silent || !KeyHeld()) return;      // silent aim never moves your view

        // Where we look now and where we want to look (degrees)
        float camPitch, camYaw;
        if (!Esp::CameraAngles(camPitch, camYaw)) return;
        Esp::Vec3 c = Esp::CameraPos();
        float dx = p.x - c.x, dy = p.y - c.y, dz = p.z - c.z;
        float wantYaw   = atan2f(dy, dx) * RAD2DEG;
        float wantPitch = -atan2f(dz, sqrtf(dx * dx + dy * dy)) * RAD2DEG;   // down = positive

        float dYaw   = Wrap180(wantYaw - camYaw);
        float dPitch = wantPitch - camPitch;

        float s = (float)(g_cfg.smooth < 1 ? 1 : g_cfg.smooth);
        dYaw /= s; dPitch /= s;
        if (dYaw   >  30.f) dYaw   =  30.f;  if (dYaw   < -30.f) dYaw   = -30.f;   // safety
        if (dPitch >  30.f) dPitch =  30.f;  if (dPitch < -30.f) dPitch = -30.f;

        float v[2];
        if (!ReadAngles(v)) return;
        v[g_yawIdx]   += dYaw;
        v[g_pitchIdx] += dPitch;
        Mem::Write<float>(AnglesAddr(),     v[0]);
        Mem::Write<float>(AnglesAddr() + 4, v[1]);
        g_status = "aiming";
    }

    void LogInfo()
    {
        Trace::LogBulletDiagnostics();
        { int shots = 0, onTarget = 0; Trace::ShotStats(shots, onTarget);
          Log::Write("[AIM] silent aim shots: %d, of which the check at fire time said 'lands': %d", shots, onTarget); }
        Log::Write("[AIM] autowall: %s | real penetration: %s", g_cfg.autowall ? "on" : "off", Trace::PenetrationStatus().c_str());
        Log::Write("[AIM] hit check: %s, %d checks, %d said 'hit'", g_hitCheckWorks ? "working" : "OFF (fallback to wall check)", g_hitChecks, g_hitCheckHits);
        Log::Write("[AIM] visibility check: %s (%s)", g_cfg.visibleOnly ? "ON" : "off", Trace::Init() ? "ready" : Trace::Status().c_str());
        float v[2]; bool ok = ReadAngles(v);
        Esp::Update();
        float camPitch = 0.f, camYaw = 0.f;
        bool cam = Esp::CameraAngles(camPitch, camYaw);
        Log::Write("[AIM] view angles at iw5sp.exe+%X: %s %.2f %.2f | camera %s pitch %.2f yaw %.2f | order [%d]=pitch [%d]=yaw",
                   (unsigned)Offsets::ViewAngles, ok ? "ok" : "UNREADABLE", ok ? v[0] : 0.f, ok ? v[1] : 0.f,
                   cam ? "ok" : "n/a", camPitch, camYaw, g_pitchIdx, g_yawIdx);
    }

    std::string StatusText() { return g_status; }
}
