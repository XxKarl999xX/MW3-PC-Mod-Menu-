// =====================================================================
//  Script variables - see scriptvars.h
//
//  Reversed from this iw5sp.exe (no ASLR, image base 0x400000):
//    0x60EFB0  child variable allocator
//              "exceeded maximum number of child0/child1 script variables"
//              -> array at 0x1A3BC80, 16 bytes per slot, 2 pools of 0xC800
//    0x60F8F0  object copy loop -> slot layout (value +0, type +6,
//              name +8, next field +C, previous field +E)
//    0x196FB00 pointer to the script string table (16 bytes per string,
//              text at +4) - same table the ESP uses for class names
// =====================================================================

#include "pch.h"
#include "scriptvars.h"
#include "memory.h"
#include "offsets.h"
#include "log.h"
#include <cctype>

namespace ScriptVars
{
    constexpr uintptr_t REL_VARS     = 0x1A3BC80 - 0x400000;   // variable array
    constexpr uintptr_t REL_STRINGS  = 0x196FB00 - 0x400000;   // -> string table
    constexpr int       POOL_SIZE    = 0xC800;                 // slots per pool
    constexpr int       SLOT_COUNT   = POOL_SIZE * 2;
    constexpr int       SLOT_BYTES   = 16;
    constexpr uint8_t   TYPE_INT     = 6;
    constexpr int       FINDER_MAX   = 20000;                  // max candidates kept

    // Code bytes that must match, so a different game version can't make
    // us read / write the wrong memory
    struct Check { uintptr_t rel; uint8_t bytes[6]; int len; };
    static const Check CHECKS[] = {
        { 0x60F04A - 0x400000, { 0x05, 0x80, 0xBC, 0xA3, 0x01 }, 5 },          // add eax, 0x1A3BC80
        { 0x60F028 - 0x400000, { 0x81, 0xFF, 0x00, 0xC8, 0x00, 0x00 }, 6 },    // cmp edi, 0xC800
        { 0x60FA21 - 0x400000, { 0x03, 0x0D, 0x00, 0xFB, 0x96, 0x01 }, 6 },    // add ecx, [0x196FB00]
    };

    struct Slot
    {
        int32_t  value;
        uint16_t unk4;
        uint8_t  type;
        uint8_t  unk7;
        uint16_t name;
        uint16_t unkA;
        uint16_t next;
        uint16_t prev;
    };
    static_assert(sizeof(Slot) == 16, "slot must be 16 bytes");

    static uintptr_t SlotAddr(int slot) { return Mem::Game(REL_VARS) + (uintptr_t)slot * SLOT_BYTES; }
    static int       PoolBase(int slot) { return slot < POOL_SIZE ? 0 : POOL_SIZE; }

    // ---- raw reads (SEH, no C++ objects in here) ----
    static bool ReadSlot(int slot, Slot& out)
    {
        if (slot < 0 || slot >= SLOT_COUNT) return false;
        __try { memcpy(&out, (const void*)SlotAddr(slot), sizeof(Slot)); return true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    // Name id -> text. Returns false for anything that doesn't look like a name.
    static bool NameText(uint16_t id, char* out, int outSize)
    {
        out[0] = 0;
        if (id == 0) return false;
        __try
        {
            uintptr_t table = (uintptr_t)*(const uint32_t*)Mem::Game(REL_STRINGS);
            if (!table) return false;
            const char* s = (const char*)(table + (uintptr_t)id * 16 + 4);
            int n = 0;
            for (; n < outSize - 1 && s[n]; ++n)
            {
                char c = s[n];
                if (c < 0x20 || c > 0x7E) { out[0] = 0; return false; }
                out[n] = c;
            }
            out[n] = 0;
            return n > 0 && s[n] == 0;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return false; }
    }

    // Field name as text. If the text can't be read, "#<id>" is used instead
    // (still unique per name, so the lookup keeps working).
    static unsigned NameId(const Slot& s) { return ((unsigned)s.name << 8) | s.unk7; }

    static std::string NameOf(const Slot& s)
    {
        char buf[64];
        (void)buf;
        // The name is a 24-bit field id: u16 at +8 (high part) and the byte at +7.
        // Seen live for money: D7 3E 00 -> id 0x3ED7. It is not a plain string
        // id, so it is kept as a number ("#16087").
        unsigned id = NameId(s);
        return id ? "#" + std::to_string(id) : std::string();
    }

    static bool ContainsAny(std::string text, const char* words)   // words: "money,credit"
    {
        for (char& c : text) c = (char)tolower((unsigned char)c);
        std::string w;
        for (const char* p = words; ; ++p)
        {
            if (*p == ',' || *p == 0)
            {
                if (!w.empty() && text.find(w) != std::string::npos) return true;
                w.clear();
                if (*p == 0) break;
            }
            else w += *p;
        }
        return false;
    }

    // ---- text keys --------------------------------------------------
    // Money and wave are FIELDS (self.money): their id is fixed by the game.
    // The shield is an ARRAY ELEMENT (something like self.armor["points"]):
    // its "name" is the id of a text, and text ids are handed out new in
    // every match - so the number that was right once ("#22560") is wrong
    // after a map change. For those we remember the TEXT instead ("@points")
    // plus the names of a few neighbours in the same array, and look the
    // current id of that text up in the game's text table each time.
    static bool PlainText(const char* t)
    {
        int n = 0;
        for (; t[n]; ++n)
        {
            char c = t[n];
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
        }
        return n >= 3 && n <= 40;
    }

    // Current id of a text, 0 if the game does not know it right now
    static unsigned FindStringId(const std::string& text)
    {
        if (text.empty()) return 0;
        char buf[64];
        for (unsigned id = 1; id < 0x10000; ++id)
            if (NameText((uint16_t)id, buf, sizeof(buf)) && text == buf) return id;
        return 0;
    }

    // Texts of the other elements in the same object (up to `max`)
    static void SiblingTexts(int slot, std::vector<std::string>& out, int max)
    {
        int base = slot < 0xC800 ? 0 : 0xC800, first = slot;
        Slot s;
        for (int guard = 0; guard < 4000 && ReadSlot(first, s) && s.prev; ++guard) first = base + s.prev;
        int cur = first;
        char buf[64];
        for (int guard = 0; guard < 4000 && ReadSlot(cur, s) && (int)out.size() < max; ++guard)
        {
            unsigned id = ((unsigned)s.name << 8) | s.unk7;
            if (cur != slot && id && id < 0x10000 && NameText((uint16_t)id, buf, sizeof(buf)) && PlainText(buf)) out.push_back(buf);
            if (!s.next) break;
            cur = base + s.next;
        }
    }

    // "@points|type,max" -> text + neighbours
    static void SplitTextKey(const std::string& name, std::string& text, std::vector<std::string>& siblings)
    {
        text.clear(); siblings.clear();
        if (name.size() < 2 || name[0] != '@') return;
        size_t bar = name.find('|');
        text = name.substr(1, bar == std::string::npos ? std::string::npos : bar - 1);
        if (bar == std::string::npos) return;
        std::string rest = name.substr(bar + 1), cur;
        for (char c : rest) { if (c == ',') { if (!cur.empty()) siblings.push_back(cur); cur.clear(); } else cur += c; }
        if (!cur.empty()) siblings.push_back(cur);
    }

    // Number of fields on the object that owns this slot (walks the field list)
    static int FieldCount(int slot)
    {
        int base = PoolBase(slot), count = 1;
        Slot s;
        for (int dir = 0; dir < 2; ++dir)
        {
            int cur = slot;
            for (int guard = 0; guard < 4000; ++guard)
            {
                if (!ReadSlot(cur, s)) break;
                int nxt = dir == 0 ? s.next : s.prev;
                if (nxt == 0) break;
                cur = base + nxt;
                if (cur == slot) break;
                ++count;
            }
        }
        return count;
    }

    // =================================================================
    //  Version check
    // =================================================================
    bool Ready()
    {
        static int state = -1;
        if (state >= 0) return state == 1;
        state = 1;
        for (const Check& c : CHECKS)
            for (int i = 0; i < c.len; ++i)
                if (Mem::Read<uint8_t>(Mem::Game(c.rel) + i, 0) != c.bytes[i]) state = 0;
        Log::Write(state ? "[VARS] script variable array verified (iw5sp.exe+%X)"
                         : "[VARS] code does not match - different game version? Money/Shield lookup OFF (iw5sp.exe+%X)",
                   (unsigned)REL_VARS);
        return state == 1;
    }

    // =================================================================
    //  Saved names (mw3menu_vars.txt next to the DLL)
    // =================================================================
    static std::string VarsFilePath()
    {
        std::string p = Log::g_path;                // ...\mw3menu_log.txt
        size_t slash = p.find_last_of('\\');
        p = (slash == std::string::npos) ? std::string() : p.substr(0, slash + 1);
        return p + "mw3menu_vars.txt";
    }

    static std::vector<std::pair<std::string, std::string>> g_saved;   // key -> name
    static bool g_loaded = false;

    void LoadNames()
    {
        if (g_loaded) return;
        g_loaded = true;
        FILE* f = nullptr;
        if (fopen_s(&f, VarsFilePath().c_str(), "r") != 0 || !f) return;
        char line[160];
        while (fgets(line, sizeof(line), f))
        {
            char* eq = strchr(line, '=');
            if (!eq) continue;
            *eq = 0;
            std::string key = line, val = eq + 1;
            while (!val.empty() && (val.back() == '\n' || val.back() == '\r' || val.back() == ' ')) val.pop_back();
            if (!key.empty() && !val.empty()) g_saved.push_back({ key, val });
        }
        fclose(f);
        Log::Write("[VARS] loaded %d saved name(s) from mw3menu_vars.txt", (int)g_saved.size());
    }

    static std::string SavedName(const char* key)
    {
        LoadNames();
        for (auto& kv : g_saved) if (kv.first == key) return kv.second;
        return std::string();
    }

    static void SaveName(const char* key, const std::string& name)
    {
        LoadNames();
        bool found = false;
        for (auto& kv : g_saved) if (kv.first == key) { kv.second = name; found = true; }
        if (!found) g_saved.push_back({ key, name });
        FILE* f = nullptr;
        if (fopen_s(&f, VarsFilePath().c_str(), "w") != 0 || !f) return;
        fprintf(f, "# learned script variable names - delete a line to learn it again\n");
        for (auto& kv : g_saved) fprintf(f, "%s=%s\n", kv.first.c_str(), kv.second.c_str());
        fclose(f);
    }

    // =================================================================
    //  Var
    // =================================================================
    Var::Var(const char* key, uintptr_t oldOffset, const char* hints, const char* defaultName, bool arrayElement)
        : m_key(key), m_hints(hints), m_default(defaultName), m_oldOffset(oldOffset), m_arrayElement(arrayElement) {}

    bool Var::Valid(int slot)
    {
        Slot s;
        if (!ReadSlot(slot, s) || s.type != TYPE_INT) return false;
        if (!m_name.empty() && m_name[0] == '>')
        {
            // still an element of the same array, and the player still points at that array?
            Slot f;
            if (m_byValue) return FieldCount(slot) <= 4;             // found by its value (see RescanChild)
            return s.unkA == m_parentId && ReadSlot(m_fieldSlot, f) && f.type == 1 &&
                   NameId(f) == m_fieldId && (unsigned)(f.value & 0xFFFF) == m_parentId;
        }
        if (!m_name.empty() && m_name[0] == '@') return m_textId != 0 && NameId(s) == m_textId;
        return NameOf(s) == m_name;
    }

    void Var::Learn(int slot, const char* how)
    {
        Slot s;
        if (!ReadSlot(slot, s)) return;
        std::string name = NameOf(s);
        if (name.empty())
        {
            Log::Write("[VARS] %s: slot %d has no name (byte7 %u) - not learned", m_key, slot, s.unk7);
            return;
        }
        m_name = name;
        m_slot = slot;
        UpgradeToText(slot);                    // array element -> remember its text instead of the number
        SaveName(m_key, m_name);
        Log::Write("[VARS] %s learned (%s): field \"%s\" (name id %u), slot %d = iw5sp.exe+%X, value %d, object has %d fields",
                   m_key, how, m_name.c_str(), NameId(s), slot, (unsigned)(SlotAddr(slot) - Mem::GameBase()),
                   s.value, FieldCount(slot));
    }

    // If this slot is an array element with a readable text as its name,
    // switch from the number to the text (see "text keys" above).
    void Var::UpgradeToText(int slot)
    {
        Slot s;
        if (!m_arrayElement || !ReadSlot(slot, s)) return;           // only for variables known to be array elements
        unsigned id = NameId(s);
        char buf[64];
        if (!id || id >= 0x10000 || !NameText((uint16_t)id, buf, sizeof(buf)) || !PlainText(buf)) return;
        std::vector<std::string> sib;
        SiblingTexts(slot, sib, 4);
        std::string name = std::string("@") + buf;
        for (size_t i = 0; i < sib.size(); ++i) name += (i == 0 ? "|" : ",") + sib[i];
        Log::Write("[VARS] %s: slot %d is an array element named \"%s\" - remembered by that text now (%s)",
                   m_key, slot, buf, name.c_str());
        m_name = name;
        m_textId = id;
    }

    // Text key: find the element whose name is the current id of our text.
    // If several arrays have an element with that text, the one whose
    // neighbours match the remembered ones wins.
    void Var::RescanText()
    {
        std::string text; std::vector<std::string> want;
        SplitTextKey(m_name, text, want);
        m_textId = FindStringId(text);
        m_matches = 0;
        int best = -1, bestScore = -1;
        if (m_textId)
        {
            Slot s;
            for (int i = 0; i < SLOT_COUNT; ++i)
            {
                if (!ReadSlot(i, s) || s.type != TYPE_INT || NameId(s) != m_textId) continue;
                ++m_matches;
                std::vector<std::string> have;
                SiblingTexts(i, have, 12);
                int score = 0;
                for (const std::string& w : want)
                    for (const std::string& h : have) if (w == h) { ++score; break; }
                if (want.empty() || score > bestScore) { if (score > bestScore) { bestScore = score; best = i; } }
            }
            if (!want.empty() && bestScore <= 0) best = -1;           // same text, but in some other array
        }
        if (best >= 0 && best != m_slot)
        {
            Slot s; ReadSlot(best, s);
            Log::Write("[VARS] %s: \"%s\" (text id %u) found in slot %d = iw5sp.exe+%X, value %d (%d with that text)",
                       m_key, text.c_str(), m_textId, best, (unsigned)(SlotAddr(best) - Mem::GameBase()), s.value, m_matches);
        }
        m_slot = best;
    }

    // "Element of an array that a player field points to" (name ">16150/16288"):
    //   player field #16150 holds an ARRAY (seen in the log: an object with 2
    //   elements, created together with the armor values). The real armor is
    //   the whole-number element of that array. The element's own name changes
    //   every match, but the way to it does not:
    //       player.#16150  ->  array  ->  its int element
    //   Every variable stores which object it belongs to (+0xA), so the
    //   elements are the variables whose owner is the array.
    //   #16288 is a copy on the player (what the HUD shows); it is only used
    //   to pick the right element when the array has more than one int.
    void Var::RescanChild()
    {
        unsigned field = (unsigned)strtoul(m_name.c_str() + 1, nullptr, 10), mirror = 0;
        size_t slash = m_name.find('/');
        if (slash != std::string::npos) mirror = (unsigned)strtoul(m_name.c_str() + slash + 1, nullptr, 10);

        Slot s;
        int fieldSlot = -1, fieldFields = -1, mirrorSlot = -1, mirrorFields = -1;
        for (int i = 0; i < SLOT_COUNT; ++i)
        {
            if (!ReadSlot(i, s)) continue;
            unsigned id = NameId(s);
            if (id == field && s.type == 1)                          // an object / array
            { int n = FieldCount(i); if (n > fieldFields) { fieldFields = n; fieldSlot = i; } }
            else if (mirror && id == mirror && s.type == TYPE_INT)
            { int n = FieldCount(i); if (n > mirrorFields) { mirrorFields = n; mirrorSlot = i; } }
        }
        m_matches = 0;
        int best = -1;
        if (fieldSlot >= 0 && fieldFields >= 20)                     // on the player (lots of fields)
        {
            ReadSlot(fieldSlot, s);
            unsigned parent = (unsigned)(s.value & 0xFFFF);
            int mirrorValue = 0; bool haveMirror = false;
            if (mirrorSlot >= 0 && ReadSlot(mirrorSlot, s)) { mirrorValue = s.value; haveMirror = true; }
            int firstInt = -1;
            if (parent)
                for (int i = 0; i < SLOT_COUNT; ++i)
                {
                    if (!ReadSlot(i, s) || s.type != TYPE_INT || s.unkA != parent || i == mirrorSlot) continue;
                    if (FieldCount(i) > 8) continue;                 // the owner number can repeat in the other pool
                    ++m_matches;
                    if (firstInt < 0) firstInt = i;
                    if (haveMirror && s.value == mirrorValue && best < 0) best = i;
                }
            if (best < 0 && m_matches == 1) best = firstInt;         // only one int in the array: that is it
            m_fieldSlot = fieldSlot; m_fieldId = field; m_parentId = parent;
            m_byValue = false;

            // Plan B, if the owner numbers do not work the way they were read:
            // the real armor always has the same value as the copy and sits
            // in a tiny object. Only used when exactly one variable fits.
            if (best < 0 && m_matches == 0 && haveMirror && mirrorValue > 0)
            {
                int hits = 0, hit = -1;
                for (int i = 0; i < SLOT_COUNT; ++i)
                    if (i != mirrorSlot && ReadSlot(i, s) && s.type == TYPE_INT && s.value == mirrorValue && FieldCount(i) <= 4)
                    { ++hits; hit = i; }
                if (hits == 1) { best = hit; m_byValue = true; }
            }
            if (best < 0 && !m_missLogged)
            {
                m_missLogged = true;                                 // once, not every second
                Log::Write("[VARS] %s: player field #%u -> array %u, %d int element(s), copy #%u = %s%d - no element picked",
                           m_key, field, parent, m_matches, mirror, haveMirror ? "" : "missing ", mirrorValue);
            }
        }
        if (best >= 0 && best != m_slot)
        {
            ReadSlot(best, s);
            Log::Write("[VARS] %s: found %s #%u (array %u, owner of the slot %u): slot %d = iw5sp.exe+%X, value %d, element name #%u",
                       m_key, m_byValue ? "BY VALUE, not through player field" : "through player field", field, m_parentId,
                       (unsigned)s.unkA, best, (unsigned)(SlotAddr(best) - Mem::GameBase()), s.value, NameId(s));
            m_missLogged = false;
        }
        m_slot = best;
    }

    // Find the slot with our name. If several objects have a field with that
    // name, the object with the most fields wins (the player has lots).
    void Var::Rescan()
    {
        DWORD now = GetTickCount();
        if (m_lastScan && now - m_lastScan < 1000) return;   // at most once a second
        m_lastScan = now ? now : 1;
        if (!m_name.empty() && m_name[0] == '>') { RescanChild(); return; }
        if (!m_name.empty() && m_name[0] == '@') { RescanText(); return; }

        // Map name ids -> "is our name" so each id's text is only read once
        unsigned wanted = m_name.size() > 1 && m_name[0] == '#' ? (unsigned)strtoul(m_name.c_str() + 1, nullptr, 10) : 0;
        if (!wanted) { m_slot = -1; return; }
        int best = -1, bestFields = -1;
        m_matches = 0;
        Slot s;
        for (int i = 0; i < SLOT_COUNT; ++i)
        {
            if (!ReadSlot(i, s) || s.type != TYPE_INT || NameId(s) != wanted) continue;
            ++m_matches;
            int fields = FieldCount(i);
            if (fields > bestFields) { bestFields = fields; best = i; }
        }
        if (best >= 0 && best != m_slot)
        {
            ReadSlot(best, s);
            Log::Write("[VARS] %s: \"%s\" found in slot %d = iw5sp.exe+%X, value %d (%d match%s, object has %d fields)",
                       m_key, m_name.c_str(), best, (unsigned)(SlotAddr(best) - Mem::GameBase()),
                       s.value, m_matches, m_matches == 1 ? "" : "es", bestFields);
        }
        m_slot = best;
        // found by its number: if it is an array element, remember the text from now on
        if (best >= 0 && m_arrayElement)
        {
            std::string before = m_name;
            UpgradeToText(best);
            if (m_name != before) SaveName(m_key, m_name);
        }
    }

    uintptr_t Var::Address()
    {
        if (!Ready()) return 0;

        if (m_name.empty())
        {
            m_name = SavedName(m_key);
            if (m_name.empty() || (m_name[0] != '#' && m_name[0] != '@')) m_name = m_default;   // built-in id (may be empty)
            if (m_default[0] == '>') m_name = m_default;      // "found through a player field" always wins over a saved name
            if (m_name.empty() && !m_triedOld)
            {
                // First time ever: the Cheat Engine offset may still point at the
                // variable in this session. Only trusted if it is an int with a name.
                m_triedOld = true;
                uintptr_t old = Mem::Game(m_oldOffset), arr = Mem::Game(REL_VARS);
                if (old >= arr && old < arr + (uintptr_t)SLOT_COUNT * SLOT_BYTES && (old - arr) % SLOT_BYTES == 0)
                {
                    int slot = (int)((old - arr) / SLOT_BYTES);
                    Slot s;
                    if (ReadSlot(slot, s) && s.type == TYPE_INT && !NameOf(s).empty())
                    {
                        if (ContainsAny(NameOf(s), m_hints))
                            Learn(slot, "old Cheat Engine address");
                        else
                            Log::Write("[VARS] %s: old address iw5sp.exe+%X now holds int field \"%s\" = %d - "
                                       "not trusted, use the Finder", m_key, (unsigned)m_oldOffset, NameOf(s).c_str(), s.value);
                    }
                }
            }
            if (m_name.empty()) return 0;          // not learned yet -> Finder
        }

        if (m_slot >= 0 && Valid(m_slot)) return SlotAddr(m_slot);
        m_slot = -1;
        Rescan();
        return m_slot >= 0 ? SlotAddr(m_slot) : 0;
    }

    std::string Var::Status()
    {
        if (!Ready()) return "game version mismatch";
        uintptr_t a = Address();
        if (m_name.empty()) return "not learned - use the Finder";
        if (!a) return "\"" + m_name + "\" not found (in a match?)";
        return "\"" + m_name + "\" slot " + std::to_string(m_slot) +
               (m_matches > 1 ? " (" + std::to_string(m_matches) + " matches)" : "");
    }

    // ---- Finder ----
    void Var::FinderReset()
    {
        m_finder.clear();
        m_finderActive = false;
        m_finderRounds = 0;
    }

    void Var::FinderEnter(int value)
    {
        if (!Ready()) return;
        Slot s;
        if (!m_finderActive)
        {
            m_finder.clear();
            for (int i = 0; i < SLOT_COUNT && (int)m_finder.size() < FINDER_MAX; ++i)
                if (ReadSlot(i, s) && s.type == TYPE_INT && s.value == value) m_finder.push_back(i);
            m_finderActive = true;
        }
        else
        {
            std::vector<int> keep;
            for (int i : m_finder)
                if (ReadSlot(i, s) && s.type == TYPE_INT && s.value == value) keep.push_back(i);
            m_finder.swap(keep);
        }
        ++m_finderRounds;
        Log::Write("[VARS] %s finder round %d: value %d -> %d candidate(s)", m_key, m_finderRounds, value, (int)m_finder.size());

        if (m_finder.size() <= 25)
            for (int i : m_finder)
                if (ReadSlot(i, s))
                    Log::Write("[VARS]   slot %d  iw5sp.exe+%X  field \"%s\"  value %d  (object has %d fields)",
                               i, (unsigned)(SlotAddr(i) - Mem::GameBase()), NameOf(s).c_str(), s.value, FieldCount(i));

        // All remaining candidates have the same name -> that's it
        if (!m_finder.empty() && m_finder.size() <= 25)
        {
            std::string first;
            bool same = true;
            for (int i : m_finder)
            {
                ReadSlot(i, s);
                std::string n = NameOf(s);
                if (first.empty()) first = n;
                if (n.empty() || n != first) same = false;
            }
            if (same && (m_finder.size() == 1 || m_finderRounds >= 2))
            {
                int best = m_finder[0], bestFields = -1;
                for (int i : m_finder) { int f = FieldCount(i); if (f > bestFields) { bestFields = f; best = i; } }
                Learn(best, "finder");
                FinderReset();
            }
        }
        if (m_finderActive && m_finder.empty())
        {
            Log::Write("[VARS] %s finder: nothing left - starting over next time", m_key);
            FinderReset();
        }
    }

    std::string Var::FinderStatus()
    {
        if (!m_finderActive) return m_name.empty() ? "type the value you see" : "done";
        return std::to_string(m_finder.size()) + " left - change it in game, type again";
    }

    // Log every field of the object this variable belongs to (the player).
    // Handy to find other values: wave, kills, XP, armor ...
    void Var::LogObject()
    {
        uintptr_t a = Address();
        if (!a) { Log::Write("[VARS] %s: not found - nothing to log", m_key); return; }
        int base = PoolBase(m_slot);

        // walk back to the first field, then forward over all of them
        int first = m_slot;
        Slot s;
        for (int guard = 0; guard < 4000 && ReadSlot(first, s) && s.prev; ++guard)
            first = base + s.prev;

        Log::Write("[VARS] ---- fields of the object that owns \"%s\" ----", m_name.c_str());
        static const char* TYPES[] = { "undefined", "object", "string", "istring", "vector", "float", "int" };
        int cur = first, n = 0;
        for (int guard = 0; guard < 4000 && ReadSlot(cur, s); ++guard)
        {
            std::string name = NameOf(s);
            const char* type = s.type < 7 ? TYPES[s.type] : "other";
            if (s.type == 5)
            {
                float f; memcpy(&f, &s.value, 4);
                Log::Write("[VARS]   %-28s %-8s %.3f   (slot %d, iw5sp.exe+%X)", name.empty() ? "?" : name.c_str(), type, f,
                           cur, (unsigned)(SlotAddr(cur) - Mem::GameBase()));
            }
            else
                Log::Write("[VARS]   %-28s %-8s %d   (slot %d, iw5sp.exe+%X)", name.empty() ? "?" : name.c_str(), type, s.value,
                           cur, (unsigned)(SlotAddr(cur) - Mem::GameBase()));
            ++n;
            if (!s.next) break;
            cur = base + s.next;
        }
        Log::Write("[VARS] ---- %d fields ----", n);
    }

    // When the lookup fails: show what the old fixed slot holds now, and every
    // slot that carries our id no matter which type it has.
    void Var::LogDebug()
    {
        unsigned wanted = m_name.size() > 1 && m_name[0] == '#' ? (unsigned)strtoul(m_name.c_str() + 1, nullptr, 10) : 0;
        uint8_t b[16] = {};
        for (int i = 0; i < 16; ++i) b[i] = Mem::Read<uint8_t>(Mem::Game(m_oldOffset) + i, 0);
        Log::Write("[VARS] %s debug: old slot iw5sp.exe+%X = %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X %02X",
                   m_key, (unsigned)m_oldOffset, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
        int shown = 0, total = 0;
        Slot s;
        for (int i = 0; i < SLOT_COUNT; ++i)
        {
            if (!ReadSlot(i, s) || s.type == 0 || NameId(s) != wanted) continue;
            ++total;
            if (shown++ < 12)
                Log::Write("[VARS]   id #%u in slot %d (iw5sp.exe+%X): type %u, value %d (0x%08X), parent? %u, object has %d fields",
                           wanted, i, (unsigned)(SlotAddr(i) - Mem::GameBase()), s.type, s.value, (unsigned)s.value, s.unkA, FieldCount(i));
        }
        Log::Write("[VARS] %s debug: %d slot(s) carry id #%u", m_key, total, wanted);
    }

    Var& Money()  { static Var v("money",  Offsets::Money,        "money,credit,cash", "#16087"); return v; }   // 0x3ED7, read live in Cheat Engine
    Var& Wave()   { static Var v("wave",   0,                     "wave", "#6134"); return v; }   // found with the Finder: the one on the big level object
    // Armor: an element of the array in player field #16150 (see RescanChild). #16288 is the
    // copy the HUD shows - writing that one changes the number but not the real armor.
    Var& Shield() { static Var v("shield", Offsets::ShieldHealth, "armor,shield", ">16150/16288"); return v; }
}
