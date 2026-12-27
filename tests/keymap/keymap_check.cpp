// Plain C++ check of the keyboard map's rules (src/game/sa_keymap_core.*, docs/CONTROLS.md "Keyboard map"): who owns each key under
// the three Tool keys modes, how mods clash or do not, the keyboard picture's layout and the step from key to key. No game, no SDL,
// no settings: the inputs are written here (platform::keyName is the game's, so this check has its own small name function).
#include "game/sa_keymap_core.h"
#include "core/mods/control_keys.h"
#include "platform/platform.h"

#include <cstdio>
#include <set>
#include <string>

static int g_fail = 0;
#define CHECK(c)                                                          \
    do                                                                    \
    {                                                                     \
        if (!(c))                                                         \
        {                                                                 \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);              \
            ++g_fail;                                                     \
        }                                                                 \
    } while (0)

using namespace gtasa::keymap;
using platform::Key;

static std::string nm(int k)
{
    if (k >= platform::KEY_F1 && k <= platform::KEY_F12)
        return "F" + std::to_string(k - platform::KEY_F1 + 1);
    if (k == platform::KEY_LEFT_SHIFT) return "Left Shift";
    if (k == platform::KEY_RIGHT_SHIFT) return "Right Shift";
    if (k == platform::KEY_LEFT_CONTROL) return "Left Ctrl";
    if (k == platform::KEY_RIGHT_CONTROL) return "Right Ctrl";
    if (k >= platform::KEY_A && k <= platform::KEY_Z) return std::string(1, static_cast<char>(k));
    return "key" + std::to_string(k);
}
static Binding bind(int key, Owner o, const char *what, const char *setting, bool follows)
{
    Binding b;
    b.key = key, b.owner = o, b.what = what, b.setting = setting, b.followsMode = follows;
    return b;
}
static Inputs base(ToolMode mode)
{
    Inputs in;
    in.mode = mode;
    in.chordKeys = {platform::KEY_LEFT_CONTROL, platform::KEY_RIGHT_CONTROL, platform::KEY_LEFT_SHIFT, platform::KEY_RIGHT_SHIFT};
    in.bindings = {
        bind(platform::KEY_F2, Owner::Menu, "Settings menu", "controls.menu_key", false),
        bind(platform::KEY_F8, Owner::Tool, "Screenshot", "controls.screenshot_key", true),
        bind(platform::KEY_F9, Owner::Tool, "Bug capture", "controls.bugshot_key", true),
        bind(platform::KEY_F12, Owner::Tool, "Record video", "controls.record_key", true),
        bind(platform::KEY_F3, Owner::Tool, "Debug overlay", "controls.dbg_key", true), // every tool key of the dispatcher follows the mode, F3 / F4 too
        bind(platform::KEY_F4, Owner::Tool, "Performance log (CSV)", "controls.perf_key", true),
        bind(platform::KEY_W, Owner::Game, "Forward / accelerate", "controls.k_forward", false),
        bind(platform::KEY_LEFT_SHIFT, Owner::Game, "Sprint", "controls.k_sprint", false),
        bind(platform::KEY_F10, Owner::Tool, "Report page", "controls.report_key", true),
    };
    return in;
}
static const KeyInfo *entryOf(const std::vector<KeyInfo> &v, int key)
{
    for (const KeyInfo &k : v)
        if (k.key == key)
            return &k;
    return nullptr;
}
static bool anyUse(const KeyInfo *k, Owner o, bool chord)
{
    if (!k)
        return false;
    for (const Use &u : k->uses)
        if (u.owner == o && u.chord == chord)
            return true;
    return false;
}

static void testModernBindings()
{
    using namespace core::controlkeys;
    struct Expected { const char *id; int modern, legacy; };
    const Expected keys[] = {
        {"cam_up", platform::KEY_I, platform::KEY_I}, {"cam_left", platform::KEY_J, platform::KEY_J},
        {"cam_down", platform::KEY_K, platform::KEY_K}, {"cam_right", platform::KEY_L, platform::KEY_L},
        {"lean_forward", platform::KEY_UP, platform::KEY_W}, {"lean_back", platform::KEY_DOWN, platform::KEY_S},
        {"air_primary", platform::KEY_NULL, platform::KEY_NULL}, {"air_secondary", platform::KEY_NULL, platform::KEY_NULL},
    };
    for (const auto &want : keys)
    {
        int found = -1;
        for (int i = 0; i < kControlCount; ++i)
            if (std::string(kControlBindings[i].id) == want.id)
            {
                CHECK(found == -1);
                found = i;
            }
        CHECK(found >= 0);
        if (found >= 0)
        {
            CHECK(kControlBindings[found].def == want.modern);
            CHECK(legacyKeyOf(found) == want.legacy);
        }
    }
}

int main()
{
    testModernBindings();
    CHECK(aircraftWeapon(true, false, false, false, true));  // either free stock alias
    CHECK(!aircraftWeapon(true, false, false, false, false)); // release or conflict
    CHECK(aircraftWeapon(true, false, false, true, false));   // inherited custom binding
    CHECK(!aircraftWeapon(true, true, false, true, true));    // explicit override wins
    CHECK(aircraftWeapon(true, true, true, false, false));    // explicit key held
    CHECK(!aircraftWeapon(false, true, true, false, true));   // outside aircraft
    CHECK(aircraftWeapon(false, false, false, true, false));  // usual weapon still works
    const NameFn name = nm;

    // ---- plain F-keys: the tool keys are the plain keys, a mod on one of them clashes ----
    {
        Inputs in = base(ToolMode::Plain);
        in.mods.push_back({platform::KEY_F9, "Garage", "main.cs", true});
        in.mods.push_back({platform::KEY_F11, "Garage", "main.cs", false});
        const auto v = resolveOwners(in);
        const KeyInfo *f9 = entryOf(v, platform::KEY_F9);
        CHECK(f9 && f9->tint == Owner::Tool);
        CHECK(f9 && f9->clash);
        CHECK(anyUse(f9, Owner::Tool, false) && !anyUse(f9, Owner::Tool, true));
        const KeyInfo *f11 = entryOf(v, platform::KEY_F11);
        CHECK(f11 && f11->tint == Owner::Mod && !f11->clash);
        CHECK(!entryOf(v, platform::KEY_F6)); // F6 / F7 are free: no entry
        CHECK(entryOf(v, platform::KEY_F2) && entryOf(v, platform::KEY_F2)->tint == Owner::Menu);
        CHECK(!anyUse(entryOf(v, platform::KEY_RIGHT_CONTROL), Owner::Tool, true)); // no chord modifiers in Plain
        for (int k : {platform::KEY_F3, platform::KEY_F4, platform::KEY_F8, platform::KEY_F12}) // Plain: every tool key is the same solid look
            CHECK(entryOf(v, k) && entryOf(v, k)->tint == Owner::Tool && anyUse(entryOf(v, k), Owner::Tool, false) && !anyUse(entryOf(v, k), Owner::Tool, true));
    }

    // ---- chord: the chord tools on F8 / F9 / F12 / F10, the plain keys are free for mods, F3 / F4 are chords too ----
    {
        Inputs in = base(ToolMode::Chord);
        in.mods.push_back({platform::KEY_F9, "Garage", "main.cs", true});
        const auto v = resolveOwners(in);
        const KeyInfo *f9 = entryOf(v, platform::KEY_F9);
        CHECK(anyUse(f9, Owner::Tool, true));
        CHECK(f9 && !f9->clash); // a plain F9 reaches the mod only
        CHECK(f9 && f9->tint == Owner::Mod);
        const KeyInfo *f8 = entryOf(v, platform::KEY_F8);
        CHECK(f8 && f8->tint == Owner::Tool && anyUse(f8, Owner::Tool, true));
        CHECK(entryOf(v, platform::KEY_F12) && entryOf(v, platform::KEY_F12)->tint == Owner::Tool);
        // a tool key in Chord mode looks the same for every tool: chord uses only, the same tint (the picture draws the faint, outlined cell)
        for (int k : {platform::KEY_F3, platform::KEY_F4, platform::KEY_F8, platform::KEY_F10, platform::KEY_F12}) // (F9 has a mod on it here)
        {
            const KeyInfo *e = entryOf(v, k);
            CHECK(e && e->tint == Owner::Tool && anyUse(e, Owner::Tool, true) && !anyUse(e, Owner::Tool, false));
        }
        CHECK(anyUse(entryOf(v, platform::KEY_RIGHT_CONTROL), Owner::Tool, true)); // the chord's modifiers
        const KeyInfo *ls = entryOf(v, platform::KEY_LEFT_SHIFT);
        CHECK(ls && ls->tint == Owner::Game && ls->uses.size() == 2); // sprint, and a chord modifier
        CHECK(entryOf(v, platform::KEY_RIGHT_SHIFT) && entryOf(v, platform::KEY_RIGHT_SHIFT)->tint == Owner::Tool);
        CHECK(in.chord == "Ctrl+Shift");
        CHECK(detailText(*f8, in, name).find("Ctrl+Shift+F8") != std::string::npos);
        CHECK(detailText(*f9, in, name).find("Ctrl+Shift+F9") != std::string::npos);
        CHECK(detailText(*f9, in, name).find("Garage") != std::string::npos);
    }

    // ---- off: no direct tool keys, the F-keys are free (F3 / F4 too) ----
    {
        const auto v = resolveOwners(base(ToolMode::Off));
        CHECK(!entryOf(v, platform::KEY_F8) && !entryOf(v, platform::KEY_F9) && !entryOf(v, platform::KEY_F12) && !entryOf(v, platform::KEY_F10));
        CHECK(!entryOf(v, platform::KEY_F3) && !entryOf(v, platform::KEY_F4));
        CHECK(!anyUse(entryOf(v, platform::KEY_RIGHT_CONTROL), Owner::Tool, true));
        CHECK(entryOf(v, platform::KEY_F2) && entryOf(v, platform::KEY_W));
    }

    // ---- mods: either side of a modifier, a game control, two mods ----
    {
        Inputs in = base(ToolMode::Plain);
        in.mods.push_back({platform::KEY_LEFT_SHIFT, "Boost", "boost.lua", true});
        in.mods.push_back({platform::KEY_W, "Boost", "boost.lua", false});
        in.mods.push_back({platform::KEY_W, "Other", "o.cs", false});
        in.mods.push_back({platform::KEY_ENTER, "Menu mod", "m.cs", true});
        in.mods.push_back({0, "Dynamic", "d.cs", false}); // a key the scan could not name: left out
        const auto v = resolveOwners(in);
        CHECK(entryOf(v, platform::KEY_RIGHT_SHIFT) && entryOf(v, platform::KEY_RIGHT_SHIFT)->uses.size() == 1);
        const KeyInfo *w = entryOf(v, platform::KEY_W);
        CHECK(w && w->shared && w->game && !w->clash && w->tint == Owner::Game);
        CHECK(entryOf(v, platform::KEY_KP_ENTER) && entryOf(v, platform::KEY_ENTER));
        CHECK(!entryOf(v, 0));
        const KeyInfo *ls = entryOf(v, platform::KEY_LEFT_SHIFT);
        CHECK(ls && ls->game && !ls->clash);
    }

    // ---- unbound and unknown ----
    {
        Inputs in;
        in.bindings.push_back(bind(0, Owner::Game, "Unbound", "controls.k_horn", false));
        CHECK(resolveOwners(in).empty());
        const KeyInfo none;
        CHECK(tintOf(none.uses) == Owner::Free);
        KeyInfo k;
        k.key = platform::KEY_F6;
        CHECK(detailText(k, in, name).find("Free") != std::string::npos);
        CHECK(std::string(ownerName(Owner::Mod)) == "mod" && std::string(toolModeName(ToolMode::Chord)) == "chord");
    }

    // ---- the command's line ----
    {
        Inputs in = base(ToolMode::Chord);
        in.mods.push_back({platform::KEY_F9, "Gar;age", "main.cs", true});
        const auto v = resolveOwners(in);
        const std::string line = keyLine(*entryOf(v, platform::KEY_F9), name);
        CHECK(line == "F9;mod;-;tool/chord:Bug capture,mod:Gar age");
    }

    // ---- the picture ----
    {
        const std::vector<Cell> &L = pictureLayout();
        std::set<int> seen;
        for (const Cell &c : L)
        {
            CHECK(seen.insert(c.key).second); // one cell per key
            CHECK(c.x >= 0 && c.y >= 0 && c.x + c.w <= layoutWidth() + 0.001f && c.y + c.h <= layoutHeight() + 0.001f);
        }
        CHECK(cellOf(platform::KEY_F9) && cellOf(platform::KEY_F8) && cellOf(platform::KEY_F12) && cellOf(platform::KEY_F6));
        CHECK(cellOf(platform::KEY_MOUSE_LEFT) && cellOf(platform::KEY_KP_ENTER) && !cellOf(platform::KEY_NULL));
        for (const Cell &a : L) // no two keys overlap
            for (const Cell &b : L)
                if (&a != &b)
                    CHECK(!(a.x < b.x + b.w - 0.01f && b.x < a.x + a.w - 0.01f && a.y < b.y + b.h - 0.01f && b.y < a.y + a.h - 0.01f));
        CHECK(neighbour(platform::KEY_F9, Dir::Right) == platform::KEY_F10);
        CHECK(neighbour(platform::KEY_F10, Dir::Left) == platform::KEY_F9);
        CHECK(neighbour(platform::KEY_F9, Dir::Down) == platform::KEY_MINUS);
        CHECK(neighbour(platform::KEY_W, Dir::Left) == platform::KEY_Q);
        CHECK(neighbour(platform::KEY_W, Dir::Down) == platform::KEY_S || neighbour(platform::KEY_W, Dir::Down) == platform::KEY_D);
        CHECK(neighbour(platform::KEY_ESCAPE, Dir::Left) == platform::KEY_ESCAPE); // an edge stays
        CHECK(neighbour(platform::KEY_ESCAPE, Dir::Right) == platform::KEY_F1);
        CHECK(neighbour(platform::KEY_SPACE, Dir::Up) != platform::KEY_SPACE);
        CHECK(neighbour(platform::KEY_RIGHT, Dir::Right) == platform::KEY_KP_0 || neighbour(platform::KEY_RIGHT, Dir::Right) == platform::KEY_KP_1 ||
              neighbour(platform::KEY_RIGHT, Dir::Right) == platform::KEY_KP_2);
        CHECK(neighbour(platform::KEY_NULL, Dir::Up) == platform::KEY_NULL);
        // every key can be reached from Escape with the four directions (a pad user can select any key)
        std::set<int> reach{platform::KEY_ESCAPE};
        std::vector<int> todo{platform::KEY_ESCAPE};
        while (!todo.empty())
        {
            const int k = todo.back();
            todo.pop_back();
            for (Dir d : {Dir::Left, Dir::Right, Dir::Up, Dir::Down})
            {
                const int n = neighbour(k, d);
                if (reach.insert(n).second)
                    todo.push_back(n);
            }
        }
        for (const Cell &c : L)
            if (!reach.count(c.key))
                std::printf("unreachable: %d (%s)\n", c.key, c.label);
        CHECK(reach.size() == L.size());
    }

    // the Controls page's views: Tab / Square step through the ones on offer, the picture is skipped when it does not fit, the
    // rebinding views when the off switch is set
    {
        CHECK(stepView(View::Picture, 1, true, true) == View::List);
        CHECK(stepView(View::List, 1, true, true) == View::Actions);
        CHECK(stepView(View::Actions, 1, true, true) == View::Pad);
        CHECK(stepView(View::Pad, 1, true, true) == View::Picture); // wraps
        CHECK(stepView(View::Picture, -1, true, true) == View::Pad);
        CHECK(stepView(View::Pad, 1, false, true) == View::List); // no picture on a phone upright
        CHECK(stepView(View::List, -1, false, true) == View::Pad);
        CHECK(stepView(View::Picture, 1, false, true) == View::Picture || stepView(View::Picture, 1, false, true) == View::List); // not offered: a valid one
        CHECK(stepView(View::Picture, 1, true, false) == View::List);
        CHECK(stepView(View::List, 1, true, false) == View::Picture); // the map alone: the old two-way switch
        CHECK(stepView(View::Actions, 1, true, false) == View::Picture);
        CHECK(effectiveView(View::Picture, false, true) == View::List);
        CHECK(effectiveView(View::Actions, false, true) == View::Actions); // a list view needs no picture
        CHECK(effectiveView(View::Pad, true, false) == View::Picture);
        CHECK(effectiveView(View::Pad, false, false) == View::List);
        View v = View::Picture;
        CHECK(viewFromName("actions", v) && v == View::Actions);
        CHECK(viewFromName("pad", v) && v == View::Pad);
        CHECK(!viewFromName("keys", v) && v == View::Pad);
        for (View w : {View::Picture, View::List, View::Actions, View::Pad})
        {
            View back = View::Pad;
            CHECK(viewFromName(viewName(w), back) && back == w);
        }
        CHECK(stepIndex(0, -1, 18) == 17 && stepIndex(17, 1, 18) == 0 && stepIndex(5, 1, 18) == 6 && stepIndex(0, 1, 0) == 0);
    }

    std::printf(g_fail ? "keymap-check: %d FAILED\n" : "keymap-check: all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
