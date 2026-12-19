// =====================================================================
//  mustache.cpp - see mustache.h
//
//  The shape: one half of the mustache is a curved centre line from under
//  the nose (t = 0) to the tip (t = 1) with a thickness; the other half is
//  its mirror. Each piece of it becomes two triangles. All points are in
//  the head's own directions (forward / right / up), so they follow the
//  head bone, and are only turned into screen points at the very end.
// =====================================================================
#include "pch.h"
#include "mustache.h"
#include "esp.h"
#include "bones.h"
#include "trace.h"
#include "memory.h"
#include "menu.h"
#include "log.h"
#include "bighead.h"
#include <cmath>
#include <cstring>

namespace Mustache
{
    static Settings g_cfg;
    Settings& Config() { return g_cfg; }

    const std::vector<std::string> STYLE_NAMES = { "Handlebar", "Villain (curly)", "Walrus", "Fu Manchu", "Pencil", "Chevron" };
    const std::vector<std::string> COLOR_NAMES = { "Black", "Dark Brown", "Ginger", "Grey", "Blonde", "Rainbow" };

    struct V3 { float x, y, z; };
    static V3 operator+(V3 a, V3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
    static V3 operator-(V3 a, V3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
    static V3 operator*(V3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }
    static float Dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    static V3 Cross(V3 a, V3 b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
    static V3 Norm(V3 a) { float l = sqrtf(Dot(a, a)); return l > 1e-6f ? a * (1.f / l) : V3{ 0, 0, 1 }; }

    static int g_drawn = 0;
    static std::string g_status = "off";

    // ---- the shape of one half: centre line (x right, y up) and thickness, all in "half widths" ----
    struct P { float x, y, w; };
    static int Shape(int style, float curl, P* out)
    {
        const int N = 14;
        for (int i = 0; i <= N; ++i)
        {
            float t = (float)i / N, x = 0, y = 0, w = 0;
            switch (style)
            {
            default:
            case 0:                                                          // Handlebar: thick, tips curl up
            {
                x = t;
                y = -0.18f * sinf(3.14159f * fminf(t / 0.8f, 1.f));
                float c = t > 0.7f ? (t - 0.7f) / 0.3f : 0.f;
                y += c * c * (0.55f + curl);
                x -= c * c * c * 0.12f;
                w = 0.2f * powf(1.f - t, 0.6f) + 0.03f;
                break;
            }
            case 1:                                                          // Villain: thin, long, a curl at the end
            {
                float a = t < 0.6f ? 0.f : (t - 0.6f) / 0.4f * (4.2f + curl * 3.f);   // angle of the curl
                if (t < 0.6f) { x = t * 1.5f; y = -0.05f * sinf(t / 0.6f * 3.14159f); }
                else
                {
                    float r = 0.2f * (1.f - (t - 0.6f) * 1.4f);              // spiral: gets tighter
                    x = 0.9f + sinf(a) * r;
                    y = r - cosf(a) * r;
                }
                w = 0.1f * (1.f - t * 0.7f) + 0.015f;
                break;
            }
            case 2:                                                          // Walrus: big and droopy
                x = t * 0.9f;
                y = -0.55f * powf(t, 1.6f) + 0.05f;
                w = 0.32f * (1.f - t * 0.55f);
                break;
            case 3:                                                          // Fu Manchu: out, then hanging down
                if (t < 0.3f) { x = t * 2.f; y = -0.05f; }
                else { x = 0.6f + (t - 0.3f) * 0.12f; y = -0.05f - (t - 0.3f) * 2.6f; }
                y += sinf(t * 6.f) * curl * 0.08f;
                w = 0.09f * (1.f - t * 0.6f) + 0.02f;
                break;
            case 4:                                                          // Pencil: very thin and straight
                x = t * 0.85f;
                y = 0.02f * t;
                w = 0.045f + 0.01f * (1.f - t);
                break;
            case 5:                                                          // Chevron: wide and bushy
                x = t * 0.8f;
                y = -0.25f * t;
                w = 0.34f * (1.f - t * 0.4f) + 0.04f;
                break;
            }
            out[i] = { x, y, w };
        }
        return N + 1;
    }

    static D3DCOLOR Colour(int i, float shade, float alpha, int ent)
    {
        static const int C[5][3] = { { 18, 16, 15 }, { 60, 36, 22 }, { 175, 82, 30 }, { 150, 150, 152 }, { 214, 178, 100 } };
        int r, g, b;
        if (i == 5)                                                          // rainbow
        {
            float h = fmodf((float)GetTickCount() / 2000.f + ent * 0.13f, 1.f) * 6.f;
            float x = 1.f - fabsf(fmodf(h, 2.f) - 1.f);
            float rr = 0, gg = 0, bb = 0;
            if (h < 1) { rr = 1; gg = x; } else if (h < 2) { rr = x; gg = 1; } else if (h < 3) { gg = 1; bb = x; }
            else if (h < 4) { gg = x; bb = 1; } else if (h < 5) { rr = x; bb = 1; } else { rr = 1; bb = x; }
            r = (int)(rr * 230); g = (int)(gg * 230); b = (int)(bb * 230);
        }
        else { int k = i < 0 || i > 4 ? 0 : i; r = C[k][0]; g = C[k][1]; b = C[k][2]; }
        auto cl = [](float v) { return (int)(v < 0 ? 0 : v > 255 ? 255 : v); };
        return D3DCOLOR_ARGB(cl(alpha * 255.f), cl(r * shade), cl(g * shade), cl(b * shade));
    }

    // the head's directions from the bone rotation. Which row (or column) of it is "up" and which
    // is "forward" is the same for every human model, but not known beforehand: it is learned by a
    // vote - in each frame the layout that best matches the neck -> head direction and the way the
    // NPC faces gets a vote (heads mostly look where the body faces). After enough votes the winner
    // is used from then on, so a head turned far to the side is still right.
    struct Layout { int cols, ui, us, fi, fs; };
    static int  g_votes[2][3][2][3][2];
    static int  g_voteCount = 0;
    static bool g_locked = false;
    static Layout g_layout = { 0, 2, 1, 0, 1 };

    static bool AxesOf(const float rot[9], int cols, V3 ax[3])
    {
        for (int i = 0; i < 3; ++i)
            ax[i] = cols == 0 ? V3{ rot[i * 3], rot[i * 3 + 1], rot[i * 3 + 2] } : V3{ rot[i], rot[3 + i], rot[6 + i] };
        for (int i = 0; i < 3; ++i) { float l = Dot(ax[i], ax[i]); if (l < 0.8f || l > 1.2f) return false; }
        return true;
    }

    static void HeadAxes(const float rot[9], bool haveRot, V3 upGuess, V3 fwdGuess, V3& f, V3& r, V3& u)
    {
        u = upGuess; f = fwdGuess;
        if (haveRot)
        {
            if (!g_locked)
            {
                float best = -1e9f; Layout bl{};
                for (int cols = 0; cols < 2; ++cols)
                {
                    V3 ax[3];
                    if (!AxesOf(rot, cols, ax)) continue;
                    for (int ui = 0; ui < 3; ++ui) for (int us = 0; us < 2; ++us)
                        for (int fi = 0; fi < 3; ++fi) for (int fs = 0; fs < 2; ++fs)
                        {
                            if (fi == ui) continue;
                            float score = Dot(ax[ui] * (us ? 1.f : -1.f), upGuess) + Dot(ax[fi] * (fs ? 1.f : -1.f), fwdGuess);
                            if (score > best) { best = score; bl = { cols, ui, us, fi, fs }; }
                        }
                }
                if (best > 1.6f)                                         // a clear match: one vote
                {
                    int& v = g_votes[bl.cols][bl.ui][bl.us][bl.fi][bl.fs];
                    ++v; ++g_voteCount;
                    if (v >= 120 && v * 10 >= g_voteCount * 7)          // 120 votes and 70 % agree
                    {
                        g_layout = bl; g_locked = true;
                        Log::Write("[MUSTACHE] head bone directions found (%s %d = up, %d = forward)", bl.cols ? "column" : "row", bl.ui, bl.fi);
                    }
                    else g_layout = bl;                                  // meanwhile: this frame's best
                }
            }
            V3 ax[3];
            if (AxesOf(rot, g_layout.cols, ax))
            {
                V3 uu = ax[g_layout.ui] * (g_layout.us ? 1.f : -1.f), ff = ax[g_layout.fi] * (g_layout.fs ? 1.f : -1.f);
                if (Dot(uu, upGuess) > 0.3f) { u = uu; f = ff; }          // sanity: never upside down
            }
        }
        f = Norm(f - u * Dot(f, u));                                      // exactly at right angles
        u = Norm(u);
        r = Cross(f, u);
    }

    void Draw()
    {
        g_drawn = 0;
        if (!Esp::InMatch()) { g_status = "not in a match"; return; }
        if (!Esp::Update()) { g_status = "waiting for the game"; return; }
        if (!Bones::Available()) { g_status = "head bones not available in this game version"; return; }
        Esp::Vec3 cam = Esp::CameraPos();
        V3 eye = { cam.x, cam.y, cam.z };
        float S0 = 1.5f * (float)(g_cfg.size < 20 ? 20 : g_cfg.size > 400 ? 400 : g_cfg.size) / 100.f;   // half width in game units
        bool canTrace = Trace::Available();
        DWORD now = GetTickCount();

        for (int i = 0; i < Esp::TargetCount(); ++i)
        {
            const Esp::Target& t = Esp::GetTarget(i);
            if (t.vehicle || t.object || t.hp <= 0) continue;
            if (t.ally && !g_cfg.allies) continue;
            bool dog = strstr(t.className, "dog") != nullptr;
            if (dog && !g_cfg.dogs) continue;
            if (t.meters > 60.f) continue;

            float feet[3] = { t.feet.x, t.feet.y, t.feet.z };
            float hp[3], np[3], rot[9];
            bool haveRot = Bones::GetFrame(t.entNum, Bones::Head, feet, hp, rot);
            if (!haveRot && !Bones::Get(t.entNum, Bones::Head, feet, hp)) continue;
            V3 head = { hp[0], hp[1], hp[2] };
            V3 upGuess = { 0, 0, 1 };
            bool haveNeck = Bones::Get(t.entNum, Bones::Neck, feet, np);
            if (!haveNeck) { np[0] = hp[0]; np[1] = hp[1]; np[2] = hp[2] - 4.f; }
            if (haveNeck)
            {
                V3 d = head - V3{ np[0], np[1], np[2] };
                if (Dot(d, d) > 0.5f) upGuess = Norm(d);
            }
            float yaw = 0.f;
            uintptr_t ea = Esp::EntityAddress(t.entNum);
            if (ea) yaw = Mem::Read<float>(ea + 0xF8 + 4, 0.f) * 3.14159265f / 180.f;   // currentAngles yaw
            V3 fwdGuess = { cosf(yaw), sinf(yaw), 0.f };
            V3 f, r, u;
            HeadAxes(rot, haveRot, upGuess, fwdGuess, f, r, u);

            // where it sits: in front of and above the head bone
            V3 base = head + f * (g_cfg.forward / 10.f) + u * (g_cfg.height / 10.f) + r * (g_cfg.side / 10.f);
            if (dog) base = head + f * 6.5f + u * 0.5f;
            // big heads / long necks / big bodies (bighead.cpp): the mustache moves and grows with the head
            float bp[3] = { base.x, base.y, base.z };
            float S = S0 * BigHead::HeadTransform(feet, np, hp, bp);
            base = { bp[0], bp[1], bp[2] };

            // the back of the head is towards you / something is in between: hidden
            V3 toEye = Norm(eye - base);
            if (Dot(toEye, f) < -0.25f) continue;
            if (canTrace)
            {
                V3 front = base + f * 0.8f;
                float a[3] = { eye.x, eye.y, eye.z }, b[3] = { front.x, front.y, front.z };
                if (!Trace::Visible(a, b)) continue;
            }

            // twitching tips: now and then, for a moment
            float curl = 0.f;
            if (g_cfg.twirl)
            {
                float ph = fmodf((float)(now % 100000) / 1000.f + t.entNum * 1.37f, 4.f);
                if (ph < 0.6f) curl = sinf(ph / 0.6f * 3.14159f * 3.f) * 0.25f;
            }

            P pts[32];
            int n = Shape(g_cfg.style, curl, pts);
            float shade = 0.55f + 0.45f * fabsf(Dot(toEye, f));             // a bit darker from the side
            D3DCOLOR fill = Colour(g_cfg.color, shade, 1.f, t.entNum);
            D3DCOLOR edge = Colour(g_cfg.color, shade * 0.35f, 0.85f, t.entNum);
            D3DCOLOR shine = Colour(g_cfg.color, 1.9f, 0.55f, t.entNum);
            bool any = false;

            for (int side = -1; side <= 1; side += 2)
            {
                // screen points of the outline of this half (top edge and bottom edge)
                float tx[32], ty[32], bx[32], by[32], ox[32], oy[32], obx[32], oby[32], cx[32], cy[32];
                bool ok = true;
                for (int k = 0; k < n && ok; ++k)
                {
                    int a = k > 0 ? k - 1 : 0, b = k < n - 1 ? k + 1 : n - 1;
                    float dx = pts[b].x - pts[a].x, dy = pts[b].y - pts[a].y, dl = sqrtf(dx * dx + dy * dy);
                    if (dl < 1e-5f) { dx = 1; dy = 0; dl = 1; }
                    float nx = -dy / dl, ny = dx / dl;                           // across the line
                    auto place = [&](float x, float y) -> V3
                    {
                        float wrap = -0.75f * x * x;                             // bends around the face
                        return base + r * (x * S * (float)side) + u * (y * S) + f * (wrap * S);
                    };
                    float w = pts[k].w, wo = pts[k].w + 0.05f;
                    V3 pt = place(pts[k].x + nx * w, pts[k].y + ny * w), pb = place(pts[k].x - nx * w, pts[k].y - ny * w);
                    V3 qt = place(pts[k].x + nx * wo, pts[k].y + ny * wo), qb = place(pts[k].x - nx * wo, pts[k].y - ny * wo);
                    V3 pc = place(pts[k].x + nx * w * 0.45f, pts[k].y + ny * w * 0.45f);
                    ok = Esp::WorldToScreen({ pt.x, pt.y, pt.z }, tx[k], ty[k]) && Esp::WorldToScreen({ pb.x, pb.y, pb.z }, bx[k], by[k]) &&
                         Esp::WorldToScreen({ qt.x, qt.y, qt.z }, ox[k], oy[k]) && Esp::WorldToScreen({ qb.x, qb.y, qb.z }, obx[k], oby[k]) &&
                         Esp::WorldToScreen({ pc.x, pc.y, pc.z }, cx[k], cy[k]);
                }
                if (!ok) continue;
                // dark edge first (a little bigger), then the hair, then a little shine on top
                for (int k = 0; k + 1 < n; ++k)
                {
                    Menu::DrawTriangle(ox[k], oy[k], obx[k], oby[k], ox[k + 1], oy[k + 1], edge);
                    Menu::DrawTriangle(obx[k], oby[k], obx[k + 1], oby[k + 1], ox[k + 1], oy[k + 1], edge);
                }
                for (int k = 0; k + 1 < n; ++k)
                {
                    Menu::DrawTriangle(tx[k], ty[k], bx[k], by[k], tx[k + 1], ty[k + 1], fill);
                    Menu::DrawTriangle(bx[k], by[k], bx[k + 1], by[k + 1], tx[k + 1], ty[k + 1], fill);
                }
                float px = fabsf(cx[n / 2] - cx[0]);
                if (px > 12.f)                                                  // close enough to see a shine
                    for (int k = 1; k + 2 < n; ++k) Menu::DrawLine(cx[k], cy[k], cx[k + 1], cy[k + 1], 1.f, shine);
                any = true;
            }
            if (any) ++g_drawn;
        }
        g_status = std::to_string(g_drawn) + (g_drawn == 1 ? " mustache" : " mustaches") + " on screen";
    }

    std::string Status() { return g_status; }
}
