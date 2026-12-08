// Plain C++ check of the unified menu's tab list, entry registry and navigation rules (src/ui/unified_nav.*).
#include "ui/unified_nav.h"

#include <cstdio>
#include <string>

static int g_fail = 0;
#define CHECK(c)                                                                                  \
    do                                                                                            \
    {                                                                                             \
        if (!(c))                                                                                 \
        {                                                                                         \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);                                     \
            ++g_fail;                                                                             \
        }                                                                                         \
    } while (0)

using namespace ui::unified;

int main()
{
    bool experimental = true, cleo = true;
    setTabs({
        {"player", "Player", "Game", "", "", TabKind::Page, nullptr},
        {"vehicle", "Vehicle", "Game", "", "", TabKind::Page, nullptr},
        {"experimental", "Experimental", "Game", "", "", TabKind::Page, [&] { return experimental; }},
        {"mods", "Mods", "Add-ons", "", "", TabKind::Page, nullptr},
        {"cleo", "CLEO", "Add-ons", "", "", TabKind::Page, [&] { return cleo; }},
        {"settings", "Settings", "More", "", "F2", TabKind::Link, nullptr},
    });
    CHECK(tabIndex("mods") == 3 && tabIndex("nope") == -1);
    CHECK(visibleTabs().size() == 6);
    experimental = false;
    CHECK(visibleTabs().size() == 5);

    Nav n;
    CHECK(!n.open());
    // F5: opens at the last page tab (player first)
    CHECK(n.toggle() == Nav::Result::Opened && n.open() && n.tab() == "player" && n.railFocus()); // F5: tab list focused, nothing entered
    CHECK(n.toggle() == Nav::Result::Closed && !n.open());
    // the next plain F5 returns to the last PAGE tab, not Mods / CLEO
    n.openAt("vehicle");
    n.close();
    n.openAt("mods"); // `trainer open mods`
    n.close();
    CHECK(n.toggle() == Nav::Result::Opened && n.tab() == "vehicle" && n.railFocus());
    // rail steps: skips the unavailable tab, wraps both ways
    n.close();
    n.openAt("vehicle", true);
    CHECK(n.railFocus());
    CHECK(n.step(1) == "mods"); // experimental is off
    CHECK(n.step(1) == "cleo");
    CHECK(n.step(1) == "settings");
    CHECK(n.step(1) == "player");
    CHECK(n.step(-1) == "settings");
    experimental = true;
    CHECK(n.step(-1) == "cleo" && n.step(-1) == "mods" && n.step(-1) == "experimental");
    // generation changes with the tab, not with a no-op select
    const unsigned g = n.generation();
    n.select("experimental");
    CHECK(n.generation() == g);
    n.select("player");
    CHECK(n.generation() != g);
    // back: content -> rail -> close
    n.focusContent();
    CHECK(n.backToRail() && n.railFocus());
    CHECK(!n.backToRail() && !n.open());
    // unknown tab falls back to player
    n.openAt("zzz");
    CHECK(n.tab() == "player");

    // registry
    addEntries({
        {"veh.spawn", "vehicle", "Spawn a vehicle", "Pick a car.", Widget::List, nullptr},
        {"mods.reload", "mods", "Reload mods", "", Widget::Action, nullptr},
        {"a.dup", "player", "Reload mods", "", Widget::Action, nullptr},
    });
    CHECK(findEntry("vehicle", "Spawn a vehicle") && findEntryById("mods.reload"));
    CHECK(!findEntry("vehicle", "nope"));
    CHECK(helpFor("vehicle", "Spawn a vehicle", "", Widget::Info) == "Pick a car.");
    CHECK(helpFor("vehicle", "Spawn a vehicle", "own", Widget::Info) == "own");
    CHECK(helpFor("mods", "Reload mods", "", Widget::Action) == genericHelp(Widget::Action));
    CHECK(helpFor("x", "y", "", Widget::Toggle) == genericHelp(Widget::Toggle));
    CHECK(duplicateTitles().size() == 1);

    // layout rule
    CHECK(layoutFor(1920.0f, 16.0f) == Layout::Full);
    CHECK(layoutFor(700.0f, 16.0f) == Layout::Medium);
    CHECK(layoutFor(390.0f, 16.0f) == Layout::Narrow);
    CHECK(layoutFor(1280.0f, 32.0f) == Layout::Medium);

    std::printf(g_fail ? "unified_check: %d FAILED\n" : "unified_check: all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
