#pragma once
#include "pch.h"

// =====================================================================
//  Script variables - money, shield, XP ...
//
//  WHY THE ADDRESS MOVES
//  In Survival, money / shield / XP are not stored in a fixed C struct.
//  They are GSC script variables (like  self.money = 500;  in the game's
//  scripts). The game keeps ALL script variables in one big static array
//  (16 bytes per variable). The array itself never moves:
//
//      iw5sp.exe+163BC80  (0x1A3BC80)   2 x 0xC800 variables
//
//  but every map load the scripts start again and each variable gets
//  whatever slot is free - so "money" lands in a different slot, and the
//  address Cheat Engine found is only right until the next restart.
//
//  THE PC "POINTER THAT ALWAYS FINDS MONEY"
//  Each slot also stores the variable's NAME (a script string id). So
//  instead of a fixed address we remember the name once, and after every
//  map load we look the name up in the array again. That is the same idea
//  as the Xbox pointer - a fixed starting point (the array) plus a lookup
//  that always leads to the live value.
//
//  One variable slot (16 bytes):
//    +0x0  int / float value
//    +0x6  type (6 = int, 5 = float, 1 = object ...)
//    +0x8  u16 name   (script string id -> text via the string table)
//    +0xC  u16 next field of the same object
//    +0xE  u16 previous field of the same object
//
//  Learning the name happens automatically if the old fixed address still
//  holds an int this session, otherwise with the "Finder" (type your
//  current money, change it in game, type it again -> 1 match left).
//  The learned name is saved to mw3menu_vars.txt next to the DLL, so it
//  only has to be done once.
// =====================================================================

namespace ScriptVars
{
    class Var
    {
    public:
        // key: name in mw3menu_vars.txt, oldOffset: the Cheat Engine offset
        // (iw5sp.exe + oldOffset) used to learn the name the first time.
        // hints: words the name probably contains ("money,credit"), used to
        // trust the old address automatically.
        // arrayElement: the variable is an element of a script array (its name is a
        // text whose id changes every match) - then it is remembered by that text.
        Var(const char* key, uintptr_t oldOffset, const char* hints, const char* defaultName, bool arrayElement = false);

        uintptr_t   Address();          // live address of the int, 0 if not found
        bool        Found() { return Address() != 0; }
        std::string Status();           // for the menu: "self.money (slot 1234)" / "not found"
        const std::string& Name() const { return m_name; }

        // ---- Finder: find the variable by its value ----
        void FinderEnter(int value);    // first call: scan, later calls: narrow down
        void FinderReset();
        std::string FinderStatus();

        void LogDebug();                // log what is in the old slot + every slot with our id (any type)
        void LogObject();               // log every field of the object this variable belongs to

    private:
        bool   Valid(int slot);
        void   Learn(int slot, const char* how);
        void   Rescan();
        void   RescanChild();           // name is ">field/copy": element of the array a player field points to
        void   RescanText();            // name is a text ("@points"): look its current id up first
        void   UpgradeToText(int slot); // array element found by number -> remember its text instead

        const char* m_key;
        const char* m_hints;
        const char* m_default;          // built-in name id ("#16087"), "" = none
        uintptr_t   m_oldOffset;
        std::string m_name;             // learned field name, e.g. "money"
        int         m_slot = -1;        // current slot, -1 = unknown
        bool        m_arrayElement = false;
        unsigned    m_parentId = 0, m_fieldId = 0;   // ">" names: the array's number, the player field's id
        int         m_fieldSlot = -1;
        bool        m_byValue = false, m_missLogged = false;
        unsigned    m_textId = 0;       // text keys: the id our text has in this match
        DWORD       m_lastScan = 0;
        int         m_matches = 0;      // how many slots had the name on the last scan
        bool        m_triedOld = false;
        std::vector<int> m_finder;      // candidate slots
        bool        m_finderActive = false;
        int         m_finderRounds = 0;
    };

    bool Ready();                       // array verified for this game version
    void LoadNames();                   // read mw3menu_vars.txt (called automatically)

    Var& Money();
    Var& Shield();
    Var& Wave();                        // survival wave number (no built-in id: learned with the Finder)
}
