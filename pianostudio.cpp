// =====================================================================
//  pianostudio.cpp - the Studio window (F9), see pianostudio.h
//
//  Looks like a little Teenage Engineering box: light grey body, a black
//  screen, four colour knobs (blue, green, white, orange like the OP-1),
//  four mode keys, PLAY / REC, and 16 step keys like a Pocket Operator.
//
//    SYNTH    knobs: sound (every sound: your sampled piano, SoundFont, all
//             voices), character A / B, reverb. Steps edit the track.
//    DRUMS    knobs: BPM, swing, pattern, chain. Steps = the PO grid.
//    TONIC    PO-32 Tonic style: pitch / decay / colour / level of each drum,
//             six kits (808, 909, Pocket Lo-Fi, Electro FM, Acoustic, Trap 808).
//    TOMBOLA  piano keys drop balls into a turning shape; every bounce
//             plays the ball's note (OP-1 Tombola sequencer).
//    PUNCH    the 16 step keys are the punch-in effects: hold one.
//    SAMPLE   PO-33 K.O. sampler: GRAB the last seconds of your mic / line in
//             or of what you hear (game sounds too) and play it on the keys.
//
//  Mouse: click / drag / wheel. Right click on a step: accent, ratchet x2-x4,
//  50 % chance (OP-Z style). PC keys: SPACE play / stop, R record,
//  TAB next mode, LEFT / RIGHT pattern. F9 opens / closes the window.
// =====================================================================
#include "pch.h"
#include "piano.h"
#include "pianostudio.h"
#include "pianodaw.h"
#include "menu.h"
#include "log.h"
#include <cmath>

namespace Piano
{
namespace Studio
{
    // ---- colours (OP-1-ish) ----
    static D3DCOLOR Col(int r, int g, int b, int a = 255) { return D3DCOLOR_ARGB(a, r, g, b); }
    static const D3DCOLOR BODY = Col(216, 216, 211, 248), BODY_DARK = Col(184, 184, 178), INK = Col(32, 32, 34), INK_SOFT = Col(110, 110, 108);
    static const D3DCOLOR SCREEN = Col(8, 8, 10), KEY = Col(236, 236, 232), KEY_DOWN = Col(198, 198, 192);
    static const D3DCOLOR BLUE = Col(43, 123, 224), GREEN = Col(47, 179, 90), WHITE = Col(244, 244, 240), ORANGE = Col(242, 122, 26), RED = Col(230, 50, 40);
    static const D3DCOLOR KNOB_COL[4] = { BLUE, GREEN, WHITE, ORANGE };
    static const char* NOTE[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    enum { M_SYNTH, M_DRUMS, M_TONIC, M_TOMBOLA, M_PUNCH, M_SAMPLE, NUM_MODES };
    static const char* MODE_NAMES[NUM_MODES] = { "SYNTH", "DRUMS", "TONIC", "TOMBOLA", "PUNCH", "SAMPLE" };
    static const D3DCOLOR MODE_COL[NUM_MODES] = { BLUE, ORANGE, Col(250, 200, 40), GREEN, RED, Col(160, 90, 230) };
    static const char* TRACK_NAMES[8] = { "KICK", "SNARE", "HAT", "OPEN", "CLAP", "TOM", "BELL", "NOTE" };

    static D3DCOLOR Alpha(D3DCOLOR c, float a) { if (a < 0) a = 0; if (a > 1) a = 1; return (c & 0x00FFFFFF) | ((D3DCOLOR)(int)(a * ((c >> 24) & 0xFF)) << 24); }
    static D3DCOLOR Hue(float h, float a = 1.f)
    {
        h = (h - floorf(h)) * 6.f;
        float x = 1.f - fabsf(fmodf(h, 2.f) - 1.f), r = 0, g = 0, b = 0;
        if (h < 1) { r = 1; g = x; } else if (h < 2) { r = x; g = 1; } else if (h < 3) { g = 1; b = x; }
        else if (h < 4) { g = x; b = 1; } else if (h < 5) { r = x; b = 1; } else { r = 1; b = x; }
        return D3DCOLOR_ARGB((int)(a * 255), (int)(60 + r * 195), (int)(60 + g * 195), (int)(60 + b * 195));
    }

    struct Box
    {
        float x = 0, y = 0, w = 0, h = 0;
        bool In(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
    };

    static void Fill(const Box& b, D3DCOLOR c) { Menu::DrawRect(b.x, b.y, b.w, b.h, c); }
    static void Circle(float cx, float cy, float r, D3DCOLOR c, int seg = 22)
    {
        for (int i = 0; i < seg; ++i)
        {
            float a0 = 6.2831853f * i / seg, a1 = 6.2831853f * (i + 1) / seg;
            Menu::DrawTriangle(cx, cy, cx + cosf(a0) * r, cy + sinf(a0) * r, cx + cosf(a1) * r, cy + sinf(a1) * r, c);
        }
    }
    static void TextC(const std::string& t, float cx, float y, D3DCOLOR c) { Menu::DrawString(t, cx - Menu::TextWidth(t) * 0.5f, y, c); }
    static std::string NoteName(int k) { return k > 0 ? std::string(NOTE[k % 12]) + std::to_string(k / 12 - 1) : std::string("-"); }

    // ---- knobs: what the four colour knobs change in each mode ----
    struct Knob { std::string name, value; int* v = nullptr; int lo = 0, hi = 100, step = 1; };

    static int g_soundSel = 0;                                        // the SOUND knob's place in the list of every sound

    static void ModeKnobs(Knob k[4])
    {
        Settings& c = Config();
        auto set = [](Knob& kb, const char* n, int* v, int lo, int hi, int step) { kb.name = n; kb.v = v; kb.lo = lo; kb.hi = hi; kb.step = step; kb.value = std::to_string(*v); };
        int track = c.track < 0 || c.track >= DRUMS ? 0 : c.track;
        switch (c.studioMode)
        {
        default:
        case M_SYNTH:
        {
            g_soundSel = CurrentSound();
            set(k[0], "SOUND", &g_soundSel, 0, SoundCount() - 1, 1);
            k[0].value = SoundListName(g_soundSel);
            bool te = c.engine == 1 && c.voice >= VOICE_TE_FIRST && c.voice <= VOICE_KO;
            int eng = c.voice - VOICE_TE_FIRST;
            if (te) { set(k[1], PianoDaw::TeParamName(eng, 0), eng == 4 ? &c.koStart : &c.teA, 0, 100, 2); set(k[2], PianoDaw::TeParamName(eng, 1), &c.teB, 0, 100, 2); }
            else if (c.engine == 4) { set(k[1], "RELEASE", &c.release, 10, 400, 10); set(k[2], "FILTER", &c.fx.cutoff, 0, 100, 2); k[1].value += "%"; }
            else if (c.engine == 6)                                    // the modeled grand: FP-10 style controls
            {
                set(k[1], "PIANO", &c.model.model, 0, PianoModel::NUM_MODELS - 1, 1); k[1].value = PianoModel::ModelName(c.model.model);
                set(k[2], "BRILLIANCE", &c.model.brilliance, 0, 100, 2);
                set(k[3], "AMBIENCE", &c.model.ambience, 0, 100, 2);
            }
            else    { set(k[1], "FILTER", &c.fx.cutoff, 0, 100, 2); set(k[2], "DRIVE", &c.fx.drive, 0, 100, 2); }
            if (c.engine != 6) set(k[3], "REVERB", &c.fx.reverbMix, 0, 100, 2);
            break;
        }
        case M_DRUMS:
            set(k[0], "BPM", &c.bpm, 30, 300, 1);
            set(k[1], "SWING", &c.swing, 0, 100, 2);
            set(k[2], "PATTERN", &c.pattern, 1, 16, 1);
            set(k[3], "CHAIN TO", &c.chainTo, 1, 16, 1);
            k[2].value = "P" + std::to_string(c.pattern);
            k[3].value = c.chainTo > c.pattern ? "P" + std::to_string(c.pattern) + "-" + std::to_string(c.chainTo) : std::string("off");
            break;
        case M_TONIC:                                                  // PO-32: shape the drum that is selected
            set(k[0], "PITCH", &c.drumTone[track][0], 0, 100, 2);
            set(k[1], "DECAY", &c.drumTone[track][1], 0, 100, 2);
            set(k[2], "COLOR", &c.drumTone[track][2], 0, 100, 2);
            set(k[3], "LEVEL", &c.drumTone[track][3], 0, 100, 2);
            {
                char b[32];
                sprintf_s(b, "%+.1f st", ((float)c.drumTone[track][0] - 50.f) / 50.f * 18.f); k[0].value = b;
                sprintf_s(b, "x%.2f", powf(4.f, ((float)c.drumTone[track][1] - 50.f) / 50.f)); k[1].value = b;
            }
            break;
        case M_TOMBOLA:
            set(k[0], "GRAVITY", &c.tombGravity, 0, 100, 2);
            set(k[1], "SPIN", &c.tombSpin, 0, 100, 2);
            set(k[2], "SHAPE", &c.tombSides, 3, 8, 1);
            set(k[3], "BOUNCES", &c.tombLife, 2, 40, 1);
            { static const char* shapes[6] = { "triangle", "square", "pentagon", "hexagon", "heptagon", "octagon" }; k[2].value = shapes[(c.tombSides < 3 ? 3 : c.tombSides > 8 ? 8 : c.tombSides) - 3]; }
            break;
        case M_PUNCH:
            set(k[0], "BPM", &c.bpm, 30, 300, 1);
            set(k[1], "ECHO", &c.fx.delayMix, 0, 100, 2);
            set(k[2], "REVERB", &c.fx.reverbMix, 0, 100, 2);
            set(k[3], "VOLUME", &c.volume, 0, 200, 2);
            break;
        case M_SAMPLE:                                                 // PO-33 K.O.
        {
            set(k[0], "SOURCE", &c.koSource, 0, 1, 1);
            k[0].value = c.koSource ? "what you hear" : "mic / line in";
            set(k[1], "LENGTH", &c.koLength, 2, 60, 1);
            char b[32];
            sprintf_s(b, "%.1f s", (float)c.koLength / 10.f); k[1].value = b;
            set(k[2], "START", &c.koStart, 0, 100, 2);
            k[2].value += "%";
            set(k[3], "TUNE", &c.teB, 0, 100, 2);
            sprintf_s(b, "%+d st", (int)floorf(((float)c.teB - 50.f) * 0.24f + 0.5f)); k[3].value = b;
            break;
        }
        }
        if (c.fx.delayMix > 0 && c.fx.delayMs == 0) c.fx.delayMs = 300;   // echo knob turned up: give it a time
    }

    static void KnobSet(Knob& k, int v)
    {
        if (!k.v) return;
        if (v < k.lo) v = k.lo;
        if (v > k.hi) v = k.hi;
        int old = *k.v;
        *k.v = v;
        Settings& c = Config();
        if (k.v == &g_soundSel) SetSound(v);                           // the sound you hear really changes (also from your sampled piano)
        if (c.studioMode == M_TONIC && v != old)                       // hear the drum while shaping it
        {
            static DWORD last = 0;
            DWORD now = GetTickCount();
            if (now - last > 110) { last = now; PreviewDrum(c.track < 0 || c.track >= DRUMS ? 0 : c.track, 100); }
        }
    }

    // ---- Tombola ----
    struct Ball { float x, y, vx, vy; int key, vel, hits; float age, flash; };
    static std::vector<Ball> g_balls;
    static float g_angle = 0.f;
    struct PendingOff { int key; DWORD at; };
    static std::vector<PendingOff> g_offs;

    static void TombolaStep(float dt)
    {
        Settings& c = Config();
        int sides = c.tombSides < 3 ? 3 : c.tombSides > 8 ? 8 : c.tombSides;
        float grav = 0.4f + 3.6f * (float)c.tombGravity / 100.f;
        float spin = 2.4f * (float)c.tombSpin / 100.f;
        const float R = 1.f, rad = 0.06f, bounce = 0.86f;
        int life = c.tombLife < 2 ? 2 : c.tombLife;
        const int SUB = 4;
        float h = dt / SUB;
        DWORD now = GetTickCount();
        for (int s = 0; s < SUB; ++s)
        {
            g_angle += spin * h;
            for (Ball& b : g_balls)
            {
                b.vy += grav * h;
                b.x += b.vx * h; b.y += b.vy * h;
                for (int i = 0; i < sides; ++i)
                {
                    float a0 = g_angle + 6.2831853f * i / sides, a1 = g_angle + 6.2831853f * (i + 1) / sides;
                    float x0 = cosf(a0) * R, y0 = sinf(a0) * R, x1 = cosf(a1) * R, y1 = sinf(a1) * R;
                    float mx = (x0 + x1) * 0.5f, my = (y0 + y1) * 0.5f, ml = sqrtf(mx * mx + my * my);
                    float nx = -mx / ml, ny = -my / ml;                         // points into the shape
                    float d = (b.x - x0) * nx + (b.y - y0) * ny;
                    if (d >= rad) continue;
                    float wvx = -spin * b.y, wvy = spin * b.x;                  // the wall moves (it turns)
                    float rvx = b.vx - wvx, rvy = b.vy - wvy;
                    float vn = rvx * nx + rvy * ny;
                    b.x += (rad - d) * nx; b.y += (rad - d) * ny;
                    if (vn >= 0.f) continue;
                    b.vx -= (1.f + bounce) * vn * nx; b.vy -= (1.f + bounce) * vn * ny;
                    b.vx += wvx * 0.15f; b.vy += wvy * 0.15f;                   // a little push from the turning wall
                    float impact = -vn;
                    if (impact > 0.12f)
                    {
                        int vel = (int)((float)b.vel * (0.35f + 0.65f * (impact > 2.5f ? 1.f : impact / 2.5f)));
                        vel = vel < 8 ? 8 : vel > 127 ? 127 : vel;
                        PlayNote(b.key, vel, true);
                        g_offs.push_back({ b.key, now + 220 });
                        b.flash = 1.f;
                        ++b.hits;
                    }
                }
            }
        }
        for (Ball& b : g_balls) { b.age += dt; b.flash *= 0.85f; }
        for (size_t i = 0; i < g_balls.size();)
            if (g_balls[i].hits >= life || g_balls[i].age > 40.f) g_balls.erase(g_balls.begin() + (long)i); else ++i;
    }

    static void DropBall(int key, int vel, float x = 0.f)
    {
        if (g_balls.size() >= 24) g_balls.erase(g_balls.begin());
        float r = (float)((key * 7919) % 100) / 100.f - 0.5f;
        g_balls.push_back({ x + r * 0.2f, -0.35f, r * 0.6f, 0.f, key, vel, 0, 0.f, 0.f });
    }

    static void NotesOffDue()
    {
        DWORD now = GetTickCount();
        for (size_t i = 0; i < g_offs.size();)
            if ((int)(now - g_offs[i].at) >= 0) { PlayNote(g_offs[i].key, 0, false); g_offs.erase(g_offs.begin() + (long)i); }
            else ++i;
    }

    // ---- interaction state ----
    static int   g_knobDrag = -1, g_knobStart = 0;
    static float g_knobY = 0.f;
    static bool  g_panelDrag = false;
    static float g_dragDX = 0.f, g_dragDY = 0.f;
    static int   g_padHeld = -1;
    static bool  g_keyWas[256];
    static bool  KeyHit(int vk) { bool d = (GetAsyncKeyState(vk) & 0x8000) != 0; bool hit = d && !g_keyWas[vk]; g_keyWas[vk] = d; return hit; }
    static DWORD g_lastFrame = 0;
    static DWORD g_koOffAt = 0;                                         // the PLAY button's note ends

    void Tick(bool inMatch)
    {
        (void)inMatch;
        Settings& c = Config();
        if (KeyHit(VK_F9)) { if(LoopGui::IsOpen()) LoopGui::Close(); ToggleStudio(); }
        NotesOffDue();
        if (g_koOffAt && (int)(GetTickCount() - g_koOffAt) >= 0) { KoPlay(60, false); g_koOffAt = 0; }
        if (c.studioMode < 0 || c.studioMode >= NUM_MODES) c.studioMode = 0;
        c.tombola = c.studio && c.studioMode == M_TOMBOLA;
        KoCapture(c.studio && c.studioMode == M_SAMPLE);
        Menu::SetOverlayMouse(c.studio || LoopGui::IsOpen());
        DWORD now = GetTickCount();
        float dt = g_lastFrame ? (float)(now - g_lastFrame) / 1000.f : 0.016f;
        if (dt > 0.05f) dt = 0.05f;
        g_lastFrame = now;
        if (!c.studio)
        {
            if (g_padHeld >= 0) { SetPunch(-1); g_padHeld = -1; }
            if (!g_balls.empty()) g_balls.clear();
            g_knobDrag = -1; g_panelDrag = false;
            return;
        }

        // PC keys (not while the mod menu is open - it uses the keyboard itself)
        if (!Menu::IsOpen())
        {
            if (KeyHit(VK_SPACE)) SeqPlay(!c.seqPlay);
            if (KeyHit('R')) c.seqRec = !c.seqRec;
            if (KeyHit(VK_TAB)) c.studioMode = (c.studioMode + 1) % NUM_MODES;
            if (KeyHit(VK_LEFT) && c.pattern > 1) { --c.pattern; if (c.chainTo < c.pattern) c.chainTo = c.pattern; }
            if (KeyHit(VK_RIGHT) && c.pattern < 16) { ++c.pattern; if (c.chainTo < c.pattern) c.chainTo = c.pattern; }
        }

        // Tombola: piano keys become balls
        int bk, bv;
        while (TakeBall(bk, bv)) DropBall(bk, bv);
        if (c.studioMode == M_TOMBOLA) TombolaStep(dt); else if (!g_balls.empty()) g_balls.clear();

        // ---- layout ----
        float W = (float)Menu::ScreenWidth(), H = (float)Menu::ScreenHeight();
        float u = H / 720.f * (float)(c.studioSize < 50 ? 50 : c.studioSize > 200 ? 200 : c.studioSize) / 100.f;
        float PW = 780.f * u, PH = 352.f * u;
        float px = c.studioX >= 0 ? (float)c.studioX : (W - PW) * 0.5f;
        float py = c.studioY >= 0 ? (float)c.studioY : H - PH - 170.f * u;
        if (px > W - 60.f) px = W - 60.f;
        if (py > H - 40.f) py = H - 40.f;
        if (px < 0) px = 0;
        if (py < 0) py = 0;
        auto B = [&](float x, float y, float w, float h) -> Box { Box b; b.x = px + x * u; b.y = py + y * u; b.w = w * u; b.h = h * u; return b; };
        Box panel = B(0, 0, 780, 352), header = B(0, 0, 780, 26), closeB = B(752, 4, 20, 18);
        Box screen = B(14, 36, 300, 170);
        Box knobB[4]; float kcx[4], kcy = py + 92.f * u, kr = 30.f * u;
        for (int i = 0; i < 4; ++i) { kcx[i] = px + (380.f + i * 86.f) * u; knobB[i] = B(340 + i * 86, 54, 80, 112); }
        Box modeB[NUM_MODES];
        for (int i = 0; i < NUM_MODES; ++i) modeB[i] = B(334 + i * 57.4f, 176, 54, 28);
        Box playB = B(696, 36, 70, 40), recB = B(696, 82, 70, 40), clrB = B(696, 128, 70, 22), copyB = B(696, 154, 70, 22), saveB = B(696, 180, 70, 22);
        Box trackB[8];
        for (int i = 0; i < 8; ++i) trackB[i] = B(14 + i * 92, 216, 86, 22);
        Box stepB[16];
        for (int i = 0; i < 16; ++i) stepB[i] = B(14 + i * 47.f, 248, 41, 72);

        Knob knobs[4];
        ModeKnobs(knobs);
        Transport t = GetTransport();
        int pat = (c.seqPlay ? t.seqPattern : c.pattern) - 1;
        if (pat < 0) pat = 0;
        if (pat > 15) pat = 15;
        int editPat = (c.pattern < 1 ? 1 : c.pattern > 16 ? 16 : c.pattern) - 1;
        if (c.studioMode == M_TONIC && c.track >= DRUMS) c.track = 0;          // TONIC shapes drums only
        int track = c.track < 0 ? 0 : c.track > 7 ? 7 : c.track;
        bool sampleKeys = c.studioMode == M_SAMPLE, padKeys = c.studioMode == M_PUNCH;
        static int s_koHeld = -1;                                      // SAMPLE: the step key held down (plays the sample)

        // ---- mouse ----
        Menu::MouseState m = Menu::Mouse();
        bool mouse = m.active && !m.overMenu;
        if (g_panelDrag)
        {
            if (m.down) { c.studioX = (int)(m.x - g_dragDX); c.studioY = (int)(m.y - g_dragDY); }
            else g_panelDrag = false;
        }
        if (g_knobDrag >= 0)
        {
            if (m.down && knobs[g_knobDrag].v)
            {
                Knob& k = knobs[g_knobDrag];
                float range = (float)(k.hi - k.lo);
                int v = g_knobStart + (int)floorf((g_knobY - m.y) / (180.f * u) * range + 0.5f);
                KnobSet(k, v);
            }
            else g_knobDrag = -1;
        }
        if (g_padHeld >= 0 && !m.down) { SetPunch(-1); g_padHeld = -1; }
        if (s_koHeld >= 0 && !m.down) { KoPlay(60 + s_koHeld, false); s_koHeld = -1; }
        if (mouse && m.wheel && panel.In(m.x, m.y))
        {
            int notches = m.wheel / 120; if (!notches) notches = m.wheel > 0 ? 1 : -1;
            for (int i = 0; i < 4; ++i)
                if (knobB[i].In(m.x, m.y) && knobs[i].v) KnobSet(knobs[i], *knobs[i].v + notches * knobs[i].step);
            for (int i = 0; i < 16; ++i)
                if (stepB[i].In(m.x, m.y) && track == NOTE_TRACK && !padKeys && !sampleKeys)
                {
                    uint8_t* keys = NoteKeys(editPat);
                    int k = keys[i] ? keys[i] + notches : 60;
                    keys[i] = (uint8_t)(k < 1 ? 1 : k > 127 ? 127 : k);
                    if (!NoteVels(editPat)[i]) NoteVels(editPat)[i] = 100;
                    PlayNote(keys[i], 90, true); g_offs.push_back({ keys[i], GetTickCount() + 200 });
                }
        }
        if (mouse && m.pressed && panel.In(m.x, m.y))
        {
            if (closeB.In(m.x, m.y)) { ToggleStudio(); return; }
            else if (header.In(m.x, m.y)) { g_panelDrag = true; g_dragDX = m.x - px; g_dragDY = m.y - py; }
            for (int i = 0; i < 4; ++i)
                if (knobB[i].In(m.x, m.y) && knobs[i].v)
                {
                    g_knobDrag = i; g_knobStart = *knobs[i].v; g_knobY = m.y;
                    if (knobs[i].v == &c.koSource) KnobSet(knobs[i], c.koSource ? 0 : 1);        // a click flips the source
                }
            for (int i = 0; i < NUM_MODES; ++i) if (modeB[i].In(m.x, m.y)) c.studioMode = i;
            if (playB.In(m.x, m.y)) SeqPlay(!c.seqPlay);
            if (recB.In(m.x, m.y)) c.seqRec = !c.seqRec;
            if (clrB.In(m.x, m.y)) ClearPattern(editPat);
            if (copyB.In(m.x, m.y) && editPat < 15) { CopyPattern(editPat, editPat + 1); c.pattern = editPat + 2; if (c.chainTo < c.pattern) c.chainTo = c.pattern; }
            if (saveB.In(m.x, m.y)) SavePatterns();
            for (int i = 0; i < 8; ++i)
            {
                if (!trackB[i].In(m.x, m.y)) continue;
                if (sampleKeys)                                                         // SAMPLE: the buttons of the sampler
                {
                    if (i == 0) KoGrab();
                    else if (i == 1) { KoPlay(60, true); g_koOffAt = GetTickCount() + 600; }
                    else if (i == 2) KoLoadNext();
                    else if (i == 3) SetSound(SOUND_FIRST_VOICE + VOICE_KO);
                }
                else if (c.studioMode == M_TONIC && i == DRUMS) { c.drumKit = (c.drumKit + 1) % PianoDaw::NUM_KITS; PreviewDrum(track, 100); SavePatterns(); }   // TONIC: next kit
                else if (!padKeys && !(c.studioMode == M_TONIC && i >= DRUMS)) { c.track = i; track = i; if (i < DRUMS) PreviewDrum(i, 100); }
            }
            for (int i = 0; i < 16; ++i)
            {
                if (!stepB[i].In(m.x, m.y)) continue;
                if (padKeys) { g_padHeld = i; SetPunch(i); }                              // punch-in pad: held
                else if (sampleKeys) { s_koHeld = i; KoPlay(60 + i, true); }               // the sample, C4 .. D#5
                else if (track < DRUMS)
                {
                    uint8_t& s = DrumSteps(editPat, track)[i];
                    s = (s & S_ON) ? 0 : S_ON;
                    if (s) PreviewDrum(track, 90);
                }
                else
                {
                    uint8_t* keys = NoteKeys(editPat);
                    if (keys[i]) keys[i] = 0;
                    else { keys[i] = 60; NoteVels(editPat)[i] = 100; PlayNote(60, 90, true); g_offs.push_back({ 60, GetTickCount() + 200 }); }
                }
            }
            if (c.studioMode == M_TOMBOLA && screen.In(m.x, m.y))                             // Tombola: click = a ball with a random pentatonic note
            {
                static const int penta[5] = { 0, 2, 4, 7, 9 };
                static unsigned seed = 1234;
                seed = seed * 1664525u + 1013904223u;
                int key = 60 + penta[(seed >> 16) % 5] + 12 * (int)((seed >> 20) % 2);
                float rel = ((m.x - screen.x) / screen.w - 0.5f) * 1.2f;
                DropBall(key, 100, rel);
            }
        }
        if (mouse && m.rpressed && c.studioMode == M_TONIC && trackB[DRUMS].In(m.x, m.y))       // TONIC: right click = previous kit
        { c.drumKit = (c.drumKit + PianoDaw::NUM_KITS - 1) % PianoDaw::NUM_KITS; PreviewDrum(track, 100); SavePatterns(); }
        if (mouse && m.rpressed && !padKeys && !sampleKeys)
            for (int i = 0; i < 16; ++i)
            {
                if (!stepB[i].In(m.x, m.y)) continue;
                if (track < DRUMS)
                {
                    // right click: accent -> ratchet x2 -> x3 -> x4 -> 50 % chance -> plain
                    uint8_t& s = DrumSteps(editPat, track)[i];
                    int stage = !(s & S_ON) ? -1 : (s & S_CHANCE) ? 5 : ((s >> 2) & 3) ? 1 + ((s >> 2) & 3) : (s & S_ACCENT) ? 1 : 0;
                    stage = stage < 0 ? 1 : (stage + 1) % 6;
                    s = S_ON;
                    if (stage == 1) s |= S_ACCENT;
                    if (stage >= 2 && stage <= 4) s |= (uint8_t)((stage - 1) << 2);
                    if (stage == 5) s |= S_CHANCE;
                }
                else NoteKeys(editPat)[i] = 0;
            }

        // ---- draw ----
        Menu::DrawRect(panel.x + 6 * u, panel.y + 8 * u, panel.w, panel.h, D3DCOLOR_ARGB(70, 0, 0, 0));   // shadow
        Fill(panel, BODY);
        Fill(header, BODY_DARK);
        Menu::DrawString("MW3 STUDIO", header.x + 12 * u, header.y + 6 * u, INK);
        std::string sub = std::string(MODE_NAMES[c.studioMode]) + "   " + std::to_string(c.bpm) + " BPM   F9 = close   SPACE play   R rec   TAB mode";
        Menu::DrawString(sub, header.x + 130 * u, header.y + 6 * u, INK_SOFT);
        Fill(closeB, closeB.In(m.x, m.y) && mouse ? RED : Col(150, 150, 146));
        TextC("x", closeB.x + closeB.w * 0.5f, closeB.y + 3 * u, WHITE);

        // screen
        Fill(B(10, 32, 308, 178), Col(40, 40, 42));
        Fill(screen, SCREEN);
        float sx = screen.x, sy = screen.y, sw = screen.w, sh = screen.h;
        switch (c.studioMode)
        {
        default:
        case M_SYNTH:                                                                 // SYNTH: name + live wave
        {
            Menu::DrawString(knobs[0].value, sx + 10 * u, sy + 8 * u, BLUE);
            float wave[256];
            GetScope(wave, 256);
            float mid = sy + sh * 0.55f, amp = sh * 0.35f;
            for (int i = 1; i < 256; ++i)
            {
                float a = wave[i - 1] * 2.5f, b = wave[i] * 2.5f;
                a = a > 1 ? 1 : a < -1 ? -1 : a; b = b > 1 ? 1 : b < -1 ? -1 : b;
                Menu::DrawLine(sx + sw * (i - 1) / 255.f, mid - a * amp, sx + sw * i / 255.f, mid - b * amp, 1.5f * u, Hue(0.55f + i / 1024.f));
            }
            Menu::DrawString(knobs[1].name + " " + knobs[1].value + "   " + knobs[2].name + " " + knobs[2].value, sx + 10 * u, sy + sh - 20 * u, Col(170, 170, 170));
            break;
        }
        case M_DRUMS:                                                                 // DRUMS: the whole pattern
        {
            char hdr[96];
            sprintf_s(hdr, "P%02d%s  %s", pat + 1, c.chainTo > c.pattern ? " (chain)" : "", c.seqRec ? "REC" : c.seqPlay ? "PLAY" : "");
            Menu::DrawString(hdr, sx + 10 * u, sy + 6 * u, c.seqRec ? RED : ORANGE);
            float gx = sx + 52 * u, gy = sy + 30 * u, cw = (sw - 62 * u) / 16.f, ch = (sh - 40 * u) / 8.f;
            for (int r = 0; r < 8; ++r)
            {
                Menu::DrawString(std::string(TRACK_NAMES[r]).substr(0, 4), sx + 8 * u, gy + r * ch, r == track ? WHITE : Col(120, 120, 120));
                for (int s = 0; s < 16; ++s)
                {
                    bool on = r < DRUMS ? (DrumSteps(pat, r)[s] & S_ON) != 0 : NoteKeys(pat)[s] != 0;
                    D3DCOLOR col = on ? (r == track ? ORANGE : Col(200, 200, 200)) : Col(40, 40, 44);
                    if (c.seqPlay && s == t.seqStep) col = on ? WHITE : Col(90, 30, 30);
                    Menu::DrawRect(gx + s * cw + 1, gy + r * ch + 2, cw - 2, ch - 4, col);
                }
            }
            break;
        }
        case M_TONIC:                                                                 // TONIC: the drum's real sound
        {
            int d = track < DRUMS ? track : 0;
            int kit = c.drumKit < 0 ? 0 : c.drumKit >= PianoDaw::NUM_KITS ? PianoDaw::NUM_KITS - 1 : c.drumKit;
            Menu::DrawString(std::string(PianoDaw::KitDrumName(kit, d)) + "   kit: " + PianoDaw::KitName(kit), sx + 10 * u, sy + 8 * u, MODE_COL[M_TONIC]);
            // the drum is rendered here exactly like it will sound (again only when a knob / the kit changed)
            static float s_peaks[200], s_len = 1.f;
            static int s_key[6] = { -1, -1, -1, -1, -1, -1 };
            int key[6] = { kit, d, c.drumTone[d][0], c.drumTone[d][1], c.drumTone[d][2], c.drumTone[d][3] };
            if (memcmp(key, s_key, sizeof(key)) != 0)
            {
                memcpy(s_key, key, sizeof(key));
                static PianoDaw::Drums preview;
                const int RATE_P = 22050;
                preview.Init((float)RATE_P);
                preview.SetKit(kit);
                preview.SetTone(d, key[2], key[3], key[4], key[5]);
                preview.Hit(d, 1.f);
                static std::vector<float> buf;
                buf.assign((size_t)RATE_P * 2 * 2, 0.f);                               // 2 seconds
                for (int o = 0; o < RATE_P * 2; o += 256) preview.Render(buf.data() + (size_t)o * 2, 256 < RATE_P * 2 - o ? 256 : RATE_P * 2 - o, 1.f);
                int last = 1;
                for (int i = 0; i < RATE_P * 2; ++i) if (fabsf(buf[(size_t)i * 2]) > 0.002f) last = i;
                int shown = last + RATE_P / 50 < RATE_P * 2 ? last + RATE_P / 50 : RATE_P * 2;
                s_len = (float)shown / (float)RATE_P;
                for (int p = 0; p < 200; ++p)
                {
                    int i0 = shown * p / 200, i1 = shown * (p + 1) / 200;
                    float pk = 0.f;
                    for (int i = i0; i < i1; ++i) { float v = fabsf(buf[(size_t)i * 2]); if (v > pk) pk = v; }
                    s_peaks[p] = pk;
                }
            }
            float mid = sy + sh * 0.54f, amp = sh * 0.36f;
            float bw = sw / 200.f;
            for (int p = 0; p < 200; ++p)
            {
                float h = s_peaks[p] * amp; if (h > amp) h = amp;
                if (h < 0.5f * u) h = 0.5f * u;
                Menu::DrawRect(sx + p * bw, mid - h, bw > 1.f ? bw - 0.5f : bw, h * 2.f, Alpha(MODE_COL[M_TONIC], 0.55f + 0.45f * (1.f - (float)p / 200.f)));
            }
            char lenTxt[64];
            sprintf_s(lenTxt, "%.0f ms   KIT > : next kit (right click: back)", s_len * 1000.f);
            Menu::DrawString(lenTxt, sx + 10 * u, sy + sh - 20 * u, Col(130, 130, 130));
            break;
        }
        case M_SAMPLE:                                                                // SAMPLE: what you hear + the sample
        {
            float live[150], smp[150];
            KoRingPeaks(live, 150);
            KoSamplePeaks(smp, 150);
            Menu::DrawString(c.koSource ? "WHAT YOU HEAR" : "MIC / LINE IN", sx + 10 * u, sy + 6 * u, MODE_COL[M_SAMPLE]);
            float bw = sw / 150.f;
            float liveMid = sy + sh * 0.3f, smpMid = sy + sh * 0.72f;
            for (int i = 0; i < 150; ++i)
            {
                float h1 = live[i] * sh * 0.17f, h2 = smp[i] * sh * 0.2f;
                Menu::DrawRect(sx + i * bw, liveMid - h1, bw, h1 * 2 + 1, Col(110, 110, 120));
                Menu::DrawRect(sx + i * bw, smpMid - h2, bw, h2 * 2 + 1, Col(160, 90, 230));
            }
            float startX = sx + sw * (float)c.koStart / 100.f * 0.9f;
            Menu::DrawRect(startX, smpMid - sh * 0.22f, 2 * u, sh * 0.44f, WHITE);
            std::string st = KoStatus();
            if (st.size() > 44) st = st.substr(0, 44);
            Menu::DrawString(st, sx + 10 * u, sy + sh - 18 * u, Col(150, 150, 150));
            if (!KoHasSample()) TextC("GRAB = the grey part becomes your sample", sx + sw * 0.5f, smpMid - 6 * u, Col(120, 120, 120));
            break;
        }
        case M_TOMBOLA:                                                               // TOMBOLA
        {
            int sides = c.tombSides < 3 ? 3 : c.tombSides > 8 ? 8 : c.tombSides;
            float cx = sx + sw * 0.5f, cy = sy + sh * 0.53f, sc = sh * 0.44f;
            for (int i = 0; i < sides; ++i)
            {
                float a0 = g_angle + 6.2831853f * i / sides, a1 = g_angle + 6.2831853f * (i + 1) / sides;
                Menu::DrawLine(cx + cosf(a0) * sc, cy + sinf(a0) * sc, cx + cosf(a1) * sc, cy + sinf(a1) * sc, 2.5f * u, GREEN);
            }
            for (const Ball& b : g_balls)
            {
                D3DCOLOR col = Hue((float)(b.key % 12) / 12.f);
                if (b.flash > 0.3f) col = WHITE;
                Circle(cx + b.x * sc, cy + b.y * sc, 0.06f * sc, col, 12);
            }
            if (g_balls.empty()) TextC("play keys / click here", cx, cy - 6 * u, Col(110, 110, 110));
            break;
        }
        case M_PUNCH:                                                                 // PUNCH
        {
            int fx = t.punch;
            TextC(fx >= 0 ? PianoDaw::PunchNames()[fx] : "hold a key below", sx + sw * 0.5f, sy + 12 * u, fx >= 0 ? RED : Col(130, 130, 130));
            if (c.punchKeys) TextC("or the 16 highest piano keys", sx + sw * 0.5f, sy + 30 * u, Col(90, 90, 90));
            float wave[256];
            GetScope(wave, 256);
            float mid = sy + sh * 0.62f, amp = sh * 0.3f;
            for (int i = 1; i < 256; ++i)
            {
                float a = wave[i - 1] * 2.5f, b = wave[i] * 2.5f;
                a = a > 1 ? 1 : a < -1 ? -1 : a; b = b > 1 ? 1 : b < -1 ? -1 : b;
                Menu::DrawLine(sx + sw * (i - 1) / 255.f, mid - a * amp, sx + sw * i / 255.f, mid - b * amp, 1.5f * u, fx >= 0 ? RED : Col(200, 200, 200));
            }
            break;
        }
        }

        // knobs
        for (int i = 0; i < 4; ++i)
        {
            Knob& k = knobs[i];
            bool hot = mouse && knobB[i].In(m.x, m.y);
            Circle(kcx[i], kcy, kr + 4 * u, hot ? INK : Col(150, 150, 146));
            Circle(kcx[i], kcy, kr, KNOB_COL[i]);
            if (k.v)
            {
                float f = k.hi > k.lo ? (float)(*k.v - k.lo) / (float)(k.hi - k.lo) : 0.f;
                float a = (-135.f + 270.f * f) * 3.14159265f / 180.f;
                D3DCOLOR line = i == 2 ? INK : WHITE;
                Menu::DrawLine(kcx[i], kcy, kcx[i] + sinf(a) * kr * 0.85f, kcy - cosf(a) * kr * 0.85f, 3.f * u, line);
            }
            TextC(k.name, kcx[i], kcy + kr + 10 * u, INK);
            std::string val = k.value.size() > 14 ? k.value.substr(0, 14) : k.value;
            TextC(val, kcx[i], kcy + kr + 26 * u, INK_SOFT);
        }

        // mode keys
        for (int i = 0; i < NUM_MODES; ++i)
        {
            bool sel = c.studioMode == i;
            Fill(modeB[i], sel ? INK : KEY);
            Menu::DrawRect(modeB[i].x, modeB[i].y + modeB[i].h - 4 * u, modeB[i].w, 4 * u, MODE_COL[i]);
            TextC(MODE_NAMES[i], modeB[i].x + modeB[i].w * 0.5f, modeB[i].y + 6 * u, sel ? WHITE : INK);
        }

        // transport
        bool beatFlash = c.seqPlay && (t.beat - floor(t.beat)) < 0.15;
        Fill(playB, c.seqPlay ? (beatFlash ? Col(120, 220, 120) : GREEN) : KEY);
        Menu::DrawTriangle(playB.x + 26 * u, playB.y + 10 * u, playB.x + 26 * u, playB.y + 30 * u, playB.x + 44 * u, playB.y + 20 * u, c.seqPlay ? WHITE : INK);
        Fill(recB, c.seqRec ? RED : KEY);
        Circle(recB.x + recB.w * 0.5f, recB.y + recB.h * 0.5f, 9 * u, c.seqRec ? WHITE : RED);
        Fill(clrB, KEY); TextC("CLEAR", clrB.x + clrB.w * 0.5f, clrB.y + 3 * u, INK);
        Fill(copyB, KEY); TextC("COPY >", copyB.x + copyB.w * 0.5f, copyB.y + 3 * u, INK);
        Fill(saveB, KEY); TextC("SAVE", saveB.x + saveB.w * 0.5f, saveB.y + 3 * u, INK);

        // track keys (in PUNCH mode: a hint instead)
        if (padKeys)
            Menu::DrawString("PUNCH-IN: hold a step key - it changes everything you hear while held (like a Pocket Operator)", trackB[0].x, trackB[0].y + 4 * u, INK);
        else if (sampleKeys)
        {
            static const char* koButtons[4] = { "GRAB", "PLAY", "NEXT FILE", "USE AS SOUND" };
            for (int i = 0; i < 4; ++i)
            {
                bool hot = mouse && trackB[i].In(m.x, m.y);
                Fill(trackB[i], i == 0 ? (hot ? Col(190, 120, 250) : MODE_COL[M_SAMPLE]) : (hot ? KEY_DOWN : KEY));
                TextC(koButtons[i], trackB[i].x + trackB[i].w * 0.5f, trackB[i].y + 4 * u, i == 0 ? WHITE : INK);
            }
        }
        else
            for (int i = 0; i < 8; ++i)
            {
                if (c.studioMode == M_TONIC && i >= DRUMS)
                {
                    bool hot = mouse && trackB[i].In(m.x, m.y);
                    Fill(trackB[i], hot ? Col(255, 150, 70) : MODE_COL[M_TONIC]);
                    TextC("KIT >", trackB[i].x + trackB[i].w * 0.5f, trackB[i].y + 4 * u, WHITE);
                    continue;
                }
                bool sel = track == i;
                Fill(trackB[i], sel ? INK : KEY);
                TextC(TRACK_NAMES[i], trackB[i].x + trackB[i].w * 0.5f, trackB[i].y + 4 * u, sel ? (i < DRUMS ? ORANGE : BLUE) : INK);
            }

        // the 16 step keys
        for (int i = 0; i < 16; ++i)
        {
            const Box& b = stepB[i];
            bool playing = c.seqPlay && t.seqStep == i && pat == editPat;
            if (sampleKeys)
            {
                bool held = s_koHeld == i;
                bool black = ((60 + i) % 12 == 1) || ((60 + i) % 12 == 3) || ((60 + i) % 12 == 6) || ((60 + i) % 12 == 8) || ((60 + i) % 12 == 10);
                Fill(b, held ? MODE_COL[M_SAMPLE] : black ? Col(70, 70, 72) : KEY);
                TextC(NoteName(60 + i), b.x + b.w * 0.5f, b.y + b.h * 0.5f - 7 * u, held || black ? WHITE : INK);
                continue;
            }
            if (padKeys)
            {
                bool held = t.punch == i;
                Fill(b, held ? RED : (mouse && b.In(m.x, m.y) ? KEY_DOWN : KEY));
                const char* name = PianoDaw::PunchNames()[i];
                std::string n = name, l1 = n, l2;
                size_t sp = n.find(' ');
                if (sp != std::string::npos) { l1 = n.substr(0, sp); l2 = n.substr(sp + 1); }
                TextC(std::to_string(i + 1), b.x + b.w * 0.5f, b.y + 6 * u, held ? WHITE : INK_SOFT);
                TextC(l1, b.x + b.w * 0.5f, b.y + 28 * u, held ? WHITE : INK);
                if (!l2.empty()) TextC(l2, b.x + b.w * 0.5f, b.y + 44 * u, held ? WHITE : INK);
                continue;
            }
            Fill(b, (i / 4) % 2 ? KEY : Col(226, 226, 222));
            Box led; led.x = b.x + b.w * 0.5f - 5 * u; led.y = b.y + 6 * u; led.w = 10 * u; led.h = 6 * u;
            Fill(led, playing ? RED : Col(150, 150, 146));
            if (track < DRUMS)
            {
                uint8_t s = DrumSteps(editPat, track)[i];
                if (s & S_ON)
                {
                    Box pad; pad.x = b.x + 6 * u; pad.y = b.y + 18 * u; pad.w = b.w - 12 * u; pad.h = b.h - 30 * u;
                    Fill(pad, (s & S_ACCENT) ? RED : (s & S_SOFT) ? Alpha(ORANGE, 0.5f) : ORANGE);
                    int hits = 1 + ((s >> 2) & 3);
                    for (int k = 1; k < hits; ++k) Menu::DrawRect(pad.x + 3 * u + (k - 1) * 8 * u, pad.y + pad.h - 9 * u, 5 * u, 5 * u, WHITE);
                    if (s & S_CHANCE) TextC("?", pad.x + pad.w * 0.5f, pad.y + 6 * u, WHITE);
                }
            }
            else
            {
                int k = NoteKeys(editPat)[i];
                if (k)
                {
                    Box pad; pad.x = b.x + 6 * u; pad.y = b.y + 18 * u; pad.w = b.w - 12 * u; pad.h = b.h - 30 * u;
                    Fill(pad, BLUE);
                    TextC(NoteName(k), pad.x + pad.w * 0.5f, pad.y + pad.h * 0.5f - 7 * u, WHITE);
                }
            }
            TextC(std::to_string(i + 1), b.x + b.w * 0.5f, b.y + b.h - 13 * u, INK_SOFT);
        }

        // hint line
        const char* hint = padKeys ? "hold a key: punch-in effect   (piano: the 16 highest keys)"
                         : sampleKeys ? "make a sound (or let the game make one), then GRAB   keys: play it   USE AS SOUND: on the piano"
                         : c.studioMode == M_TONIC ? "pick a drum, turn the knobs - you hear it as you turn   KIT >: 6 drum kits   steps: like DRUMS"
                         : c.studioMode == M_TOMBOLA ? "piano keys drop balls - every bounce plays the note   click the screen for a random one"
                         : track == NOTE_TRACK ? "click: note on / off   wheel: pitch   right click: clear   REC + play: your piano writes notes"
                         : "click: step on / off   right click: accent, x2, x3, x4, 50%   REC + play: drum pads (7 lowest white keys) write";
        Menu::DrawString(hint, panel.x + 14 * u, panel.y + 328 * u, INK_SOFT);
    }
}
}
