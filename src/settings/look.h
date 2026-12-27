// [sa] The "Look" choice (F2 Graphics > Look, the launcher's Settings > LOOK; docs/SETTINGS.md "Look"): PS2, PC-like or the
// player's own values. ONE table and one set of rules for the game and the launcher: this file is plain C++ over a map of
// setting values (no registry, no SDL, no game), so both build it and tests/look checks it headless. look_registry.h joins
// it to the game's settings registry; fromIni / writeIni below are the launcher's side (the sa.ini text).
//
// There is no hidden layer: a look is the values of ordinary settings, and which look is shown is worked out from those
// values. What is kept in sa.ini besides them is the player's own values (look.own), so trying a look loses nothing.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace settings
{
    struct Spec;
}

namespace settings::look
{
    enum Look : int
    {
        kOwn = 0,    // none of the two: the player's own values
        kPs2 = 1,    // the console's screen effects and distances
        kPcLike = 2, // effects off, sharper textures, longer distances (not an exact copy of the PC version)
    };

    // THE look a new install starts with. kOwn: the first-install defaults of the settings themselves (docs/SETTINGS.md),
    // which match neither look. Players who have an sa.ini are never changed by it.
    inline constexpr Look kDefaultLook = kOwn;

    inline constexpr const char *kKey = "graphics.look";  // the menu's row; not a line in sa.ini (it follows from the others)
    inline constexpr const char *kOwnLine = "look.own";   // sa.ini: the player's own values, "key:value,key:value"
    inline constexpr const char *kCardLine = "look.card"; // sa.ini: 1 when the look was chosen for a separate graphics card

#if defined(__ANDROID__) || defined(SA_IOS)
    inline constexpr bool kPhone = true;
#else
    inline constexpr bool kPhone = false;
#endif

    // The settings a look touches, with their first-install defaults (the registry takes them from here: setDefaults)
    struct Setting
    {
        const char *key;
        const char *env;    // the environment variable that locks it for a run
        int def;            // a computer's default
        int phoneDef;       // a phone's or tablet's
        int legacy = -1;    // Spec::legacyDefault of a computer (a phone's default never changed)
        int changedIn = 2;  // Spec::changedIn
    };
    const std::vector<Setting> &lookTable();
    bool partOfLook(const std::string &key); // a look sets this setting
    void setDefaults(Spec &s);        // defaultValue, legacyDefault, changedIn and env of the row with s.key

    struct Machine
    {
        bool phone = kPhone;
        bool card = false; // a computer with a separate graphics card: PC-like adds edge smoothing there
    };
    bool separateCard(const std::string &gpuName); // from the driver's name of the card; false when unsure

    struct Rule
    {
        const char *key;
        int value;
        bool atLeast; // a higher value of the player's own stays
    };
    // What a look sets. A setting of lookTable() without a rule keeps the player's own value. kOwn: none.
    std::vector<Rule> rules(Look look, const Machine &m);

    // [bully] A game with looks of its own: its table, its rules and the row's words, in place of San Andreas' (the default). Once,
    // before the game's rows and registerRow; the launcher's sa.ini side (fromIni, writeIni) stays San Andreas'. The rules are asked
    // whenever the row is shown or chosen, so they may depend on the machine as it is then (the render scale picked for the screen).
    struct GameLooks
    {
        std::vector<Setting> table;
        std::function<std::vector<Rule>(Look, const Machine &)> rules;
        std::string own = "My own", ps2 = "PS2", pcLike = "PC-like"; // the row's choices
        std::string help;                                              // the row's help; empty: San Andreas'
    };
    void useGameLooks(GameLooks looks);
    const GameLooks *gameLooks(); // nullptr: San Andreas' table

    using Values = std::map<std::string, int>; // key -> value
    using Locked = std::function<bool(const std::string &)>; // set by its environment variable: not judged, not changed

    // Which look these values are
    Look lookOf(const Values &now, const Machine &m, const Locked &locked = Locked());

    struct Change
    {
        Values set; // the settings to write (only those that differ from now)
        Values own; // the player's own values from now on (look.own)
    };
    // The player picks `to`. `own`: the saved own values, empty when there are none yet.
    Change changesFor(Look to, const Values &now, const Values &own, const Machine &m, const Locked &locked = Locked());

    std::string ownText(const Values &own);
    Values parseOwn(const std::string &text); // unknown keys and broken parts are left out

    // ---- an sa.ini text (the launcher) ----
    struct IniState
    {
        Values now;
        Values own;
        Machine machine;
        Look look = kOwn;
    };
    // The values the game would start with (its defaults for the missing lines, the old ones for an old file). `card`: what
    // the caller knows about the graphics card; the file's look.card wins.
    IniState fromIni(const std::string &text, bool card, const Locked &locked = Locked());
    // The text with `to` chosen; every other line stays as it is
    std::string writeIni(const std::string &text, Look to, bool card, const Locked &locked = Locked());
    Locked envLocked(); // the table's environment variables
}
