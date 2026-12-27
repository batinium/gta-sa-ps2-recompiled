// Player settings (docs/SETTINGS.md): a registry of typed settings, their values (sa.ini next to
// sa.exe), and change notifications. The settings menu (ui/settings_menu.h) is generated from the registry: a new
// setting is one add() plus its apply callback.
//
// Order at start-up: add() everything, load(ini), applyAll(). Values are ints (toggles, choices, integers, keys;
// actions have none).
// Threads: add / load / applyAll / set from the main thread (menu); value() from any thread.
#pragma once

#include <filesystem>
#include <functional>
#include <iosfwd>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace settings
{
    enum class Type
    {
        Toggle,  // 0 / 1
        Choice,  // one of `choices` (their values)
        Integer, // min..max
        Key,     // a platform::Key, mouse buttons and wheel included (the menu offers the keys it knows)
        Action,  // a button: onChange(0) when pressed (presets, reset); no value, nothing in sa.ini
    };

    enum class Apply
    {
        Live,    // onChange runs at once
        Restart, // takes effect at the next start
    };

    struct Choice
    {
        std::string label;
        int value = 0;
    };

    struct Spec
    {
        std::string key;     // sa.ini key, e.g. "display.aspect"
        std::string alias;   // an older sa.ini key, read when `key` is absent (e.g. "scale")
        std::string page;    // menu page (a tab), e.g. "Display"; independent of `key`, so settings can move pages
        std::string section; // heading inside the page, e.g. "Screen" (rows of one section are registered together)
        std::string label;   // "Aspect ratio"
        std::string help;    // one line, shown for the selected setting
        Type type = Type::Toggle;
        int defaultValue = 0;
        // [sa] The value that stays for players who already have an sa.ini (from before this default changed) and have not
        // chosen one: written into their file at the first save. -1: the default never changed.
        int legacyDefault = -1;
        // [sa] the defaults.version in which this default changed: an sa.ini from before it gets legacyDefault (2: the first set of
        // first-install defaults, 3: the desktop / phone graphics set)
        int changedIn = 2;
        // [sa] An old default that sa.ini files may hold as an explicit line (the settings menu wrote it, or an older build did):
        // a file from before defaults.version `staleIn` that has exactly this value is treated as "never chosen" and the line is
        // dropped (backed up as sa.ini.bak first), so the new default applies. Only when it differs from the current default.
        // -1: none.
        int staleDefault = -1;
        int staleIn = 4;
        int min = 0, max = 1;          // Integer
        std::string format = "%d";     // Integer, as shown
        std::vector<Choice> choices;   // Choice
        Apply apply = Apply::Live;
        std::string env;               // an environment variable that overrides it (testing), shown as such
        // [sa] Optional: the value from its text in the file or in `env`, for a setting whose text is not a plain number (Bully's
        // BULLY_FPS=unlimited, a share "67%"); nothing: the text is refused. Without it: the number (atoi), as always.
        std::function<std::optional<int>(const std::string &)> parse;
        std::function<void(int)> onChange; // the new value; also called once by applyAll()
        std::function<int()> read;     // optional: the live value, when something else changes it too (a hotkey)
        // Optional: another setting decides this one for now (e.g. the cutscene bars at 4:3). The menu greys the row
        // out, shows `lockedValue` and adds `lockedNote` to its help; the saved value stays and applies again once
        // unlocked. Whatever applies it decides the locked effect itself (value() still returns the saved value).
        std::function<bool()> locked;
        int lockedValue = 0;
        // [sa] Choice: live text the menu shows as the value instead of the choice's label (empty: the label). V-sync with frame
        // generation: "Off (frame generation)" while the saved choice is held off. The saved value is not changed.
        std::function<std::string(int)> displayValue;
        std::function<int()> lockedValueFn; // [uipolish2] when set, what a locked row shows (a binding: the key the layout really uses)
        std::string lockedNote;

        // Key: 0 (unbound) is a valid value. A control binding; the menu clears one with a right click.
        bool optional = false;
        // [sa] Key, optional: a binding added after players made their sa.ini. When the file has no line for it and another key
        // setting (not one of `sharesWith`) already holds its default key, it starts unbound instead of doubling that key.
        bool yieldsDefault = false;
        std::vector<std::string> sharesWith;
        // Key: keys of one group are exclusive - binding a key another setting of the group has takes it from that
        // setting when that one is optional, and is refused otherwise (e.g. the menu key).
        std::string group;
        // Key: a second binding of the same action, drawn in this row beside the first (its own Spec, `hidden`).
        std::string partner;
        bool hidden = false; // no row of its own (a partner); still saved, reset with its page
        std::function<bool()> shown; // [sa] optional: the row is there only while this says so (the second screen's: a display is there)
        bool rowShown() const { return !hidden && (!shown || shown()); }
        // Action: the button's text, and whether it asks for a second click first.
        std::string button;
        bool confirm = false;
        // [sa] Optional: live text the menu adds to `help` (a folder chosen at run time, a recording's state).
        std::function<std::string()> helpExtra;
        // [sa] A read-only row (Type::Action, nothing saved, no button): `readout` is the text shown as its value, `readoutLevel` its
        // colour (0 normal, 1 amber: nearly full, 2 red: full). F2 Game > Limits "Capacity in use".
        std::function<std::string()> readout;
        std::function<int()> readoutLevel;
        // [sa] A value that lives in the menu only (the Profiles page's selected profile): never read from or written to
        // sa.ini, and not part of a page's reset.
        bool transient = false;
        // [sa] A row that stands for other settings (graphics.look; set `transient` too): its value is worked out from theirs each
        // time it is asked for, and choosing one calls onChange, which sets them. Nothing is stored and nothing runs at start-up.
        std::function<int()> derived;
        // A row that does nothing in this run (its feature is not in what runs): writeJson() marks it "otherGame", so a launcher
        // that shows two games' rows together can leave it out. The menu greys it out only when `locked` says so too.
        bool inert = false;
    };

    void add(Spec spec);
    const std::vector<Spec> &all();
    const Spec *byKey(const std::string &key); // [sa] the setting with this sa.ini key; nullptr when there is none
    // Changes a registered row before load(): another default, range, help or lock for this run (a game with two editions of one
    // feature). The value follows a changed default. The key itself stays. False when there is no such setting.
    bool changeSpec(const std::string &key, const std::function<void(Spec &)> &edit);
    // [sa] Keys an older build saved and this one has no setting for any more. load() ignores such a line, says so once and drops it
    // at the next write (droppedKeys(), sa.ini.bak keeps the file as it was). Before load().
    void retireKeys(std::vector<std::string> keys);
    std::vector<std::string> pages(); // in registration order
    // [sa] A line the menu shows in a page's title bar: live state (e.g. the controller mode on Controls). Main thread.
    void setPageNote(const std::string &page, std::function<std::string()> note);
    std::string pageNote(const std::string &page); // "" without one

    int value(const std::string &key);         // the default for unknown keys / before load
    bool set(const std::string &key, int v);   // validates, saves sa.ini, calls onChange (Live); false if refused
    // A derived row can record an explicit choice even when it equals the current value. Main thread, after add().
    void setWriteOnEqual(const std::string &key, bool enabled = true);
    // A row backed by its own storage may need to remove an override even when its value already equals the default.
    void setResetHandler(const std::string &key, std::function<void()> handler);
    void reset(const std::string &key);
    bool overridden(const std::string &key);   // set by its environment variable at load (the menu shows it read-only)
    bool changedSinceStart(const std::string &key); // Restart settings: "applies after restart"

    void load(const std::filesystem::path &ini);
    std::filesystem::path iniPath(); // the file load() was given (empty before load)
    // [sa] The keys load() dropped from the file in this run: they held an old default (Spec::staleDefault) or were retired (retireKeys()).
    std::vector<std::string> droppedKeys();
    // [sa] Writes the migration now (sa.ini.bak, the version mark, the dropped lines gone) unless keepFile() was called. Main thread,
    // after keepFile() was decided; without it the first change in the menu writes it.
    void commitMigration();
    bool hadOldFile(); // [sa] after load: the original file shows signs of an existing install
    void keepFile(); // after load: changes last for this run only, sa.ini is never rewritten (hidden test runs)
    // A game that keeps the values in a file of its own (Bully's settings.json): called after a change instead of writing sa.ini. It
    // reads them with all() / value() / overridden() and gives them back at the start with set().
    void setSaver(std::function<void()> save);
    void applyAll();
    // [sa] Reads sa.ini again after a settings profile was loaded: every setting goes back to its default first, then the
    // file's values apply (Live settings call onChange, Restart ones keep their start-up value for "applies after
    // restart"). Environment overrides stay. Main thread.
    void reload();
    // [sa] Replaces a Choice setting's choices (a list that changes while the game runs: the profiles). Main thread.
    void setChoices(const std::string &key, std::vector<Choice> choices);
    void setLabel(const std::string &key, const std::string &label); // [sa] a row named after something that changes. Main thread.
    void refresh(); // takes the live values of settings with `read` (the menu calls it when it opens)

    // Saved state that is not a setting (no menu entry, no validation): text values in sa.ini, e.g. the window
    // placement (window.*). Main thread, after load().
    std::string state(const std::string &key); // "" when absent
    void setState(const std::vector<std::pair<std::string, std::string>> &values); // one rewrite of sa.ini
    // A game that keeps its values in a file of its own (setSaver) gives a state line it saved back at the start: state(key) then
    // answers `text` until setState changes it. After load() (which forgets the lines), main thread. Nothing is written.
    void seedState(const std::string &key, const std::string &text);

    // The registry as JSON (settings_json.cpp): {<header>..., "settings": [{otherGame, key, page, section, label, help, type,
    // default, value, min, max, format, apply, env, overridden, hidden, locked, lockedValue, lockedNote, button,
    // choices}]}. sa.exe --dump-settings-json. After load().
    void writeJson(std::ostream &out, const std::vector<std::pair<std::string, std::string>> &header);
}
