// [sa] The hint lists of our menus (prompts_menus.h).
#include "ui/prompts_menus.h"

#include <atomic>

namespace ui::prompts
{
    namespace
    {
        Hint act(Act a, const std::string &label, const std::string &touch = "", const std::string &key = "")
        {
            Hint h;
            h.act = a;
            h.label = label;
            h.touch = touch;
            h.key = key;
            return h;
        }
        // a line for a finger only
        Hint finger(const std::string &touch)
        {
            Hint h;
            h.touch = touch;
            return h;
        }
        // a line for keyboard and pad, none for a finger
        Hint text(const std::string &label, const std::string &touch = "", const std::string &pad = "")
        {
            Hint h;
            h.label = label;
            h.touch = touch;
            h.pad = pad;
            return h;
        }
        // a keyboard shortcut only ("A  script access")
        Hint shortcut(const std::string &key, const std::string &label)
        {
            Hint h;
            h.key = key;
            h.label = label;
            return h;
        }
    }

    namespace
    {
        std::atomic<bool> g_trainerMenu{true};
    }
    bool trainerMenuOn() { return g_trainerMenu.load(std::memory_order_relaxed); }
    void setTrainerMenuOn(bool on) { g_trainerMenu.store(on, std::memory_order_relaxed); }

    std::string modsKeyName() { return trainerMenuOn() ? "F5 > Mods" : "the launcher"; }

    std::vector<Hint> settingsSearchFooter()
    {
        return {act(Act::Confirm, "open"), act(Act::Triangle, "type"), act(Act::Back, "back", "", "Esc"), finger("Tap a setting to go to it")};
    }

    std::vector<Hint> settingsFooter(int level, bool capturing, bool anyRestart, bool search)
    {
        if (capturing)
            return {text("press the new key"), act(Act::Back, "cancel")};
        if (anyRestart)
            return {text("* applies at the next start", "* applies at the next start")};
        if (level < 0)
        {
            std::vector<Hint> h{act(Act::Confirm, "open"), act(Act::Back, "close"), finger("Tap a page"), finger("drag to scroll")};
            if (search)
                h.insert(h.begin() + 1, act(Act::Square, "search", "", "F"));
            return h;
        }
        return {act(Act::Change, "change"), act(Act::Confirm, "run"), act(Act::Back, "back"), act(Act::Switch, "page"),
                finger("Tap < > or the switch to change"), finger("tap twice: run"), finger("drag: scroll")};
    }

    std::vector<Hint> trainerFooter(bool pick)
    {
        std::vector<Hint> h;
        h.push_back(act(Act::Confirm, pick ? "pick" : "ok"));
        if (pick)
            h.push_back(act(Act::Chip, "category", "", "Tab"));
        h.push_back(act(Act::Back, "back"));
        h.push_back(act(Act::Switch, "tab"));
        h.push_back(finger("Tap twice or Go: run"));
        h.push_back(finger("drag: scroll"));
        return h;
    }

    std::vector<Hint> modsTabFooter()
    {
        std::vector<Hint> h;
        h.push_back(act(Act::Confirm, "open"));
        h.push_back(text("< / >: on/off", "", "L / R: on / off")); // [sa] ui_audit 2026-11-30: shorter, the 390 px footer lost "Backspace back"
        h.push_back(act(Act::Triangle, "category", "", "T"));
        h.push_back(act(Act::Back, "back"));
        h.push_back(finger("Tap the switch: on / off"));
        h.push_back(finger("Tap a chip: category"));
        h.push_back(finger("drag: scroll"));
        return h;
    }

    std::vector<Hint> trainerKeys(const std::string &closeKey)
    {
        std::vector<Hint> h;
        h.push_back(act(Act::Move, "move"));
        h.push_back(act(Act::Confirm, "open"));
        h.push_back(act(Act::Back, "back", "", "Backspace"));
        h.push_back(act(Act::Switch, "tab"));
        h.push_back(text("\n"));
        h.push_back(text("Left: tab list", "", "D-pad left: tab list"));
        h.push_back(act(Act::Close, "close", "", closeKey));
        h.push_back(finger("Tap a tab or a row"));
        h.push_back(finger("drag to scroll"));
        return h;
    }

    std::vector<Hint> reportHeader(const std::string &menuKey)
    {
        // the report key and Escape on a keyboard; Start and Circle on a pad; the header's X is the finger's
        std::vector<Hint> h;
        if (!menuKey.empty()) // [sa] Tool keys: a new install has no report key (the page is F5 > Tools): Esc alone then
            h.push_back(act(Act::Close, "close", "", menuKey));
        h.push_back(act(Act::Back, "close", "", "Esc"));
        return h;
    }

    std::vector<Hint> editorHints()
    {
        std::vector<Hint> h;
        h.push_back(act(Act::Back, "done", "", "Esc"));
        return h;
    }

    std::vector<Hint> modBayHints(bool single, bool detail, bool canAllow)
    {
        // The pad's real mapping (sa_modmgr_ui.cpp Keys::begin): D-pad moves, Cross on / off, Circle back, Square reload,
        // Triangle type filter, L1 / R1 priority, Start closes, R3 (stick click) opens the "more actions" list
        // (search, edit info, script access, mods folder, install, type a path). The letters A, E, / and the views are keyboard shortcuts.
        std::vector<Hint> h;
        if (single && detail)
        {
            h.push_back(act(Act::Move, "scroll"));
            h.push_back(text("Left: back to the list", "", "D-pad left: back to the list"));
        }
        else if (single)
        {
            h.push_back(act(Act::Move, "move"));
            h.push_back(text("Right: open the mod's page", "", "D-pad right: open the mod's page"));
        }
        else
            h.push_back(text("Arrows: move", "", "D-pad: move"));
        h.push_back(act(Act::Confirm, "on / off"));
        h.push_back(act(Act::Tab, "load earlier / later", "", "[ ]"));
        h.push_back(act(Act::Square, "reload"));
        h.push_back(act(Act::Triangle, "category", "", "T"));
        if (!detail)
            h.push_back(shortcut("/", "search"));
        if (!single)
            h.push_back(shortcut("Tab / 1-6", "view"));
        h.push_back(shortcut("E", "edit info"));
        h.push_back(shortcut("G", "also touches"));
        if (canAllow && (!single || detail))
            h.push_back(shortcut("A", "script access"));
        if (!single || detail)
            h.push_back(shortcut("K", "keys"));
        if (!single)
            h.push_back(shortcut("PgUp / PgDn, Shift+Up / Down", "scroll details"));
        h.push_back(text("", "", "right stick, L2 / R2: scroll details"));
        h.push_back(text("", "", "R3: more actions"));
        h.push_back(act(Act::Back, "back", "", "Esc"));
        h.push_back(act(Act::Close, "close", "", "-")); // Start on a pad only: a keyboard closes with Esc, above
        return h;
    }

    std::vector<Hint> modBayMoreHints()
    {
        std::vector<Hint> h;
        h.push_back(act(Act::Move, "choose"));
        h.push_back(act(Act::Confirm, "do it"));
        h.push_back(act(Act::Back, "close the list"));
        return h;
    }

    std::vector<Hint> padTypeHints(bool pathPrompt)
    {
        // The pad's letter picker (sa_modmgr_ui.cpp): there is no keyboard to type on.
        std::vector<Hint> h;
        h.push_back(text("", "", "D-pad left / right: pick a character"));
        h.push_back(text("", "", "D-pad up / down: letters, capitals, digits, signs"));
        h.push_back(act(Act::Confirm, "add"));
        h.push_back(act(Act::Back, "erase"));
        h.push_back(act(Act::Square, "blank"));
        if (pathPrompt)
            h.push_back(act(Act::Triangle, "keep a pack together"));
        h.push_back(act(Act::Close, "done", "", "Enter"));
        h.push_back(text("", "", "Select: cancel"));
        return h;
    }

    std::string chipLabel(Device d, const std::string &key, const std::string &label)
    {
        return d == Device::Keyboard && !key.empty() ? key + "  " + label : label;
    }

    std::string keyOrWord(Device d, const std::string &key, const std::string &touchWord, const std::string &padWord)
    {
        return d == Device::Keyboard ? key : d == Device::Touch ? touchWord : padWord;
    }

    std::string reportPageWhere(Device d, const std::string &menuKey)
    {
        if (!trainerMenuOn()) // no Tools tab: the report key (Controls > Tool keys) is the only way
            return menuKey.empty() ? "the report key (F2 > Controls > Menu and tool keys)" : menuKey;
        return d == Device::Keyboard ? (menuKey.empty() ? "F5 > Tools" : menuKey) : "the menu's Tools tab";
    }

    std::vector<Named> everything()
    {
        std::vector<Named> v;
        v.push_back({"settings page list", settingsFooter(-1, false, false, true)});
        v.push_back({"settings search", settingsSearchFooter()});
        v.push_back({"settings page", settingsFooter(0, false, false)});
        v.push_back({"settings key capture", settingsFooter(0, true, false)});
        v.push_back({"settings restart note", settingsFooter(0, false, true)});
        v.push_back({"trainer footer", trainerFooter(false)});
        v.push_back({"trainer list footer", trainerFooter(true)});
        v.push_back({"mods tab footer", modsTabFooter()});
        v.push_back({"trainer keys", trainerKeys()});
        v.push_back({"report header", reportHeader("Ctrl+Shift+F10")});
        v.push_back({"layout editor", editorHints()});
        v.push_back({"mod bay wide", modBayHints(false, false, true)});
        v.push_back({"mod bay list", modBayHints(true, false, false)});
        v.push_back({"mod bay page", modBayHints(true, true, true)});
        v.push_back({"mod bay more", modBayMoreHints()});
        v.push_back({"mod bay type", padTypeHints(false)});
        v.push_back({"mod bay type path", padTypeHints(true)});
        return v;
    }
}
