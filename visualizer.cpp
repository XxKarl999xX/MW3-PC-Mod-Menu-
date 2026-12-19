// =====================================================================
//  visualizer.cpp - see visualizer.h
// =====================================================================
#include "pch.h"
#include "visualizer.h"
#include "music.h"
#include "menu.h"
#include "esp.h"
#include <cmath>

namespace Visualizer
{
    static Settings g_cfg;
    Settings& Config() { return g_cfg; }

    const std::vector<std::string> STYLE_NAMES = {
        "Off", "Side Bars", "Bottom Bars", "Top + Bottom Bars", "Edge Glow", "Wave Line",
        "Side Waves", "Circle", "Beat Rings", "Corner Fans"
    };

    static std::vector<std::string> MakeColorNames()
    {
        std::vector<std::string> v(Esp::COLOR_NAMES, Esp::COLOR_NAMES + Esp::NUM_COLORS);
        v.push_back("Rainbow");
        v.push_back("Spectrum");
        return v;
    }
    const std::vector<std::string> COLOR_NAMES = MakeColorNames();

    constexpr int   N  = Music::VIS_BANDS;
    constexpr float PI = 3.14159265f;

    static float g_bar[N];              // smoothed bands (jump up fast, fall slowly)
    static float g_peak[N];             // little "peak" marks that fall even slower
    static float g_wave[Music::VIS_WAVE];
    static float g_level = 0.f, g_bass = 0.f, g_bassAvg = 0.f, g_beat = 0.f;
    static DWORD g_last = 0;

    struct Ring { float r, life; };
    static Ring g_rings[8];
    static int  g_nextRing = 0;

    static D3DCOLOR Hsv(float h, float a)
    {
        h = (h - floorf(h)) * 6.f;
        float x = 1.f - fabsf(fmodf(h, 2.f) - 1.f);
        float r = 0.f, g = 0.f, b = 0.f;
        if      (h < 1.f) { r = 1.f; g = x; }
        else if (h < 2.f) { r = x; g = 1.f; }
        else if (h < 3.f) { g = 1.f; b = x; }
        else if (h < 4.f) { g = x; b = 1.f; }
        else if (h < 5.f) { r = x; b = 1.f; }
        else              { r = 1.f; b = x; }
        if (a < 0.f) a = 0.f;
        if (a > 1.f) a = 1.f;
        return D3DCOLOR_ARGB((int)(a * 255.f), (int)(r * 255.f), (int)(g * 255.f), (int)(b * 255.f));
    }

    // colour for a position 0..1 along the visualizer (band number), alpha 0..1
    static D3DCOLOR Col(float where, float alpha)
    {
        alpha *= (float)g_cfg.opacity / 100.f;
        float t = (float)(GetTickCount() % 100000) * 0.0001f;                // one turn in 10 s
        if (g_cfg.color == Esp::NUM_COLORS)     return Hsv(t, alpha);                         // Rainbow: everything together
        if (g_cfg.color >  Esp::NUM_COLORS)     return Hsv(where * 0.8f + t, alpha);          // Spectrum: a colour per band
        D3DCOLOR c = Esp::PaletteColor(g_cfg.color < 0 ? 0 : g_cfg.color);
        if (alpha < 0.f) alpha = 0.f;
        if (alpha > 1.f) alpha = 1.f;
        return (c & 0x00FFFFFF) | ((D3DCOLOR)(int)(alpha * 255.f) << 24);
    }

    // Take the newest data and smooth it. false = nothing to draw.
    static bool Update()
    {
        float bands[N], level = 0.f;
        bool live = Music::GetVisData(bands, g_wave, &level);
        DWORD now = GetTickCount();
        float dt = g_last ? (float)(now - g_last) * 0.001f : 0.016f;
        g_last = now;
        if (dt > 0.1f) dt = 0.1f;

        float most = 0.f;
        for (int i = 0; i < N; ++i)
        {
            if (bands[i] > g_bar[i]) g_bar[i] += (bands[i] - g_bar[i]) * (dt * 30.f > 1.f ? 1.f : dt * 30.f);
            else                     g_bar[i] -= dt * 1.6f;
            if (g_bar[i] < 0.f) g_bar[i] = 0.f;
            if (g_bar[i] > g_peak[i]) g_peak[i] = g_bar[i]; else g_peak[i] -= dt * 0.45f;
            if (g_peak[i] < 0.f) g_peak[i] = 0.f;
            if (g_bar[i] > most) most = g_bar[i];
        }
        g_level += (level - g_level) * (dt * 12.f > 1.f ? 1.f : dt * 12.f);

        // a "beat" = the bass suddenly louder than it was on average lately
        float bass = (bands[1] + bands[2] + bands[3] + bands[4]) * 0.25f;
        g_bass += (bass - g_bass) * (dt * 25.f > 1.f ? 1.f : dt * 25.f);
        g_bassAvg += (bass - g_bassAvg) * dt * 1.5f;
        g_beat -= dt * 3.5f;
        if (g_beat < 0.f) g_beat = 0.f;
        if (live && bass > g_bassAvg * 1.18f + 0.04f && bass > 0.3f && g_beat < 0.45f)
        {
            g_beat = 1.f;
            g_rings[g_nextRing] = { 0.f, 1.f };
            g_nextRing = (g_nextRing + 1) % 8;
        }
        for (Ring& r : g_rings) if (r.life > 0.f) { r.life -= dt * 0.9f; r.r += dt * (0.55f + g_level * 0.5f); }

        return live || most > 0.01f || g_beat > 0.01f;
    }

    // a soft strip: 'steps' rectangles on top of each other, fading away from the edge
    static void GlowStrip(int side, float depth, float alpha, float where, float W, float H)
    {
        const int steps = 10;
        for (int s = 0; s < steps; ++s)
        {
            float d = depth * (float)(s + 1) / steps;
            D3DCOLOR c = Col(where, alpha * 0.22f);
            if      (side == 0) Menu::DrawRect(0, 0, d, H, c);               // left
            else if (side == 1) Menu::DrawRect(W - d, 0, d, H, c);           // right
            else if (side == 2) Menu::DrawRect(0, 0, W, d, c);               // top
            else                Menu::DrawRect(0, H - d, W, d, c);           // bottom
        }
    }

    void Draw(bool inMatch)
    {
        if (g_cfg.style <= 0 && !g_cfg.beatFlash) { g_last = 0; return; }
        if (g_cfg.show == 1 && inMatch) return;
        if (g_cfg.show == 2 && !inMatch) return;
        if (!Update()) return;

        float W = (float)Menu::ScreenWidth(), H = (float)Menu::ScreenHeight();
        if (W < 16.f || H < 16.f) return;
        float size = (float)g_cfg.size / 100.f;
        if (size < 0.25f) size = 0.25f;
        float u = H / 720.f;                                                 // so it looks the same at any resolution

        switch (g_cfg.style)
        {
        case 1:     // Side Bars: bass at the bottom, treble at the top, growing in from both sides
        {
            float rowH = H / N, maxLen = W * 0.16f * size;
            for (int i = 0; i < N; ++i)
            {
                float y = H - (i + 1) * rowH, len = g_bar[i] * maxLen, where = (float)i / N;
                D3DCOLOR c = Col(where, 0.55f + g_bar[i] * 0.45f);
                Menu::DrawRect(0, y + 1, len, rowH - 2, c);
                Menu::DrawRect(W - len, y + 1, len, rowH - 2, c);
                float p = g_peak[i] * maxLen;
                Menu::DrawRect(p, y + 1, 3 * u, rowH - 2, Col(where, 0.9f));
                Menu::DrawRect(W - p - 3 * u, y + 1, 3 * u, rowH - 2, Col(where, 0.9f));
            }
            break;
        }
        case 2:     // Bottom Bars
        case 3:     // Top + Bottom Bars
        {
            float colW = W / N, maxLen = H * 0.28f * size;
            for (int i = 0; i < N; ++i)
            {
                float x = i * colW, len = g_bar[i] * maxLen, where = (float)i / N;
                D3DCOLOR c = Col(where, 0.55f + g_bar[i] * 0.45f);
                Menu::DrawRect(x + 1, H - len, colW - 2, len, c);
                Menu::DrawRect(x + 1, H - g_peak[i] * maxLen - 3 * u, colW - 2, 3 * u, Col(where, 0.9f));
                if (g_cfg.style == 3)
                {
                    float x2 = W - (i + 1) * colW;                           // mirrored, so the bass is on opposite sides
                    Menu::DrawRect(x2 + 1, 0, colW - 2, len, c);
                    Menu::DrawRect(x2 + 1, g_peak[i] * maxLen, colW - 2, 3 * u, Col(where, 0.9f));
                }
            }
            break;
        }
        case 4:     // Edge Glow: the screen border glows - sides with the bass, top and bottom with the treble
        {
            float low = g_bass, mid = 0.f, high = 0.f;
            for (int i = 10; i < 20; ++i) mid += g_bar[i] * 0.1f;
            for (int i = 20; i < 30; ++i) high += g_bar[i] * 0.1f;
            float d = 150.f * u * size;
            GlowStrip(0, d * (0.25f + low), 0.35f + low * 0.65f, 0.0f, W, H);
            GlowStrip(1, d * (0.25f + low), 0.35f + low * 0.65f, 0.0f, W, H);
            GlowStrip(3, d * (0.20f + mid), 0.30f + mid * 0.70f, 0.4f, W, H);
            GlowStrip(2, d * (0.20f + high), 0.30f + high * 0.70f, 0.8f, W, H);
            break;
        }
        case 5:     // Wave Line: the sound wave itself, across the lower part of the screen
        {
            float cy = H * 0.82f, amp = H * 0.16f * size, thick = 2.5f * u;
            const int pts = Music::VIS_WAVE;
            for (int i = 0; i + 1 < pts; ++i)
            {
                float x1 = W * i / (pts - 1), x2 = W * (i + 1) / (pts - 1);
                Menu::DrawLine(x1, cy + g_wave[i] * amp, x2, cy + g_wave[i + 1] * amp, thick, Col((float)i / pts, 0.95f));
            }
            break;
        }
        case 6:     // Side Waves: the sound wave running down both sides
        {
            float amp = W * 0.07f * size, off = W * 0.05f * size + 6 * u, thick = 2.5f * u;
            const int pts = Music::VIS_WAVE;
            for (int i = 0; i + 1 < pts; ++i)
            {
                float y1 = H * i / (pts - 1), y2 = H * (i + 1) / (pts - 1);
                D3DCOLOR c = Col((float)i / pts, 0.95f);
                Menu::DrawLine(off + g_wave[i] * amp, y1, off + g_wave[i + 1] * amp, y2, thick, c);
                Menu::DrawLine(W - off - g_wave[i] * amp, y1, W - off - g_wave[i + 1] * amp, y2, thick, c);
            }
            break;
        }
        case 7:     // Circle: bars around a ring in the middle that pumps with the bass
        {
            float cx = W * 0.5f, cy = H * 0.5f;
            float r0 = H * 0.13f * size * (1.f + g_bass * 0.25f), maxLen = H * 0.20f * size;
            const int spokes = N * 2;
            for (int s = 0; s < spokes; ++s)
            {
                int i = s < N ? s : spokes - 1 - s;                          // mirrored left / right
                float a = -PI * 0.5f + 2.f * PI * ((float)s + 0.5f) / spokes;
                float len = 3 * u + g_bar[i] * maxLen;
                float dx = cosf(a), dy = sinf(a);
                Menu::DrawLine(cx + dx * r0, cy + dy * r0, cx + dx * (r0 + len), cy + dy * (r0 + len),
                               (2.f * PI * r0 / spokes) * 0.6f + 1.f, Col((float)i / N, 0.55f + g_bar[i] * 0.45f));
            }
            break;
        }
        case 8:     // Beat Rings: every bass hit sends a ring out from the middle
        {
            float cx = W * 0.5f, cy = H * 0.5f, maxR = H * 0.75f * size;
            const int seg = 48;
            for (int k = 0; k < 8; ++k)
            {
                const Ring& rg = g_rings[k];
                if (rg.life <= 0.f) continue;
                float r = 20 * u + rg.r * maxR;
                D3DCOLOR c = Col((float)k / 8.f, rg.life * 0.9f);
                for (int s = 0; s < seg; ++s)
                {
                    float a1 = 2.f * PI * s / seg, a2 = 2.f * PI * (s + 1) / seg;
                    Menu::DrawLine(cx + cosf(a1) * r, cy + sinf(a1) * r, cx + cosf(a2) * r, cy + sinf(a2) * r, (2.f + rg.life * 5.f) * u, c);
                }
            }
            break;
        }
        case 9:     // Corner Fans: the bands fan out from the two bottom corners
        {
            float maxLen = H * 0.45f * size;
            for (int i = 0; i < N; ++i)
            {
                float a = (PI * 0.5f) * ((float)i + 0.5f) / N;                 // 0 = along the bottom, 90 = up the side
                float len = 6 * u + g_bar[i] * maxLen;
                D3DCOLOR c = Col((float)i / N, 0.55f + g_bar[i] * 0.45f);
                float dx = cosf(a) * len, dy = sinf(a) * len, thick = 5.f * u * size + 1.f;
                Menu::DrawLine(0, H, dx, H - dy, thick, c);
                Menu::DrawLine(W, H, W - dx, H - dy, thick, c);
            }
            break;
        }
        default: break;
        }

        if (g_cfg.beatFlash && g_beat > 0.02f)
        {
            float d = 70.f * u * size * (0.4f + g_beat);
            for (int side = 0; side < 4; ++side) GlowStrip(side, d, g_beat * 0.8f, 0.f, W, H);
        }
    }
}
