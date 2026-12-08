// The overlay menus' button prompts (src/ui/prompts_core, prompts_menus) on every device: run by tools/ui_prompts_check.py.
// A touch screen must be told about no key and no button; a pad about no PC key; a keyboard gets key caps.
#include "ui/prompts_core.h"
#include "ui/prompts_menus.h"

#include <cstdio>

namespace
{
    using namespace ui::prompts;
    int g_checks = 0, g_fails = 0;
    void check(bool ok, const std::string &what)
    {
        ++g_checks;
        if (!ok)
        {
            ++g_fails;
            std::printf("FAIL %s\n", what.c_str());
        }
    }

    // the names game/sa_glyphs.cpp gives (its padName tables); the keyboard's come from the player's bindings, so the check
    // gives a stand-in
    std::string names(Button b, Device d)
    {
        const int i = static_cast<int>(b);
        static const char *const ps[] = {"Cross", "Circle", "Square", "Triangle", "Up", "Down", "Left", "Right", "L1", "L2", "L3", "R1", "R2", "R3", "Start", "Select"};
        static const char *const xb[] = {"A", "B", "X", "Y", "D-pad up", "D-pad down", "D-pad left", "D-pad right", "LB", "LT", "LS", "RB", "RT", "RS", "Menu", "View"};
        static const char *const nin[] = {"B", "A", "Y", "X", "D-pad up", "D-pad down", "D-pad left", "D-pad right", "L", "ZL", "LS", "R", "ZR", "RS", "+", "-"};
        switch (d)
        {
        case Device::Xbox: return xb[i];
        case Device::Nintendo: return nin[i];
        case Device::Touch: return "(SPRINT)"; // the word on an on-screen control
        case Device::Keyboard: return "Enter";
        default: return ps[i];
        }
    }

    Hint hint(Act a, const char *label, const char *key = "")
    {
        Hint h;
        h.act = a;
        h.label = label;
        h.key = key;
        return h;
    }
}

int main()
{
    const char *const devName[] = {"keyboard", "playstation", "xbox", "nintendo", "touch"};
    for (const Named &n : everything())
    {
        for (Device d : {Device::Keyboard, Device::PlayStation, Device::Xbox, Device::Nintendo, Device::Touch})
        {
            const std::vector<Item> items = resolve(n.hints, d, names);
            const std::string text = plain(items);
            const std::string tag = n.name + " / " + devName[static_cast<int>(d)] + " [" + text + "]";
            std::printf("%-22s %-12s %s\n", n.name.c_str(), devName[static_cast<int>(d)], text.c_str());
            if (d != Device::Keyboard)
                check(!namesPcKey(text), "no PC key name: " + tag);
            if (d == Device::Touch)
            {
                bool buttons = false;
                for (const Item &it : items)
                    buttons = buttons || it.look != Look::Plain || !it.cap.empty();
                check(!buttons, "touch shows no button or key badge: " + tag);
            }
            if (d == Device::Keyboard)
                for (const Item &it : items)
                    check(it.look == Look::Cap || it.look == Look::Plain, "keyboard: caps or text only: " + tag);
            if (d != Device::Keyboard && d != Device::Touch)
                for (const Item &it : items)
                    check(it.look != Look::Cap, "pad shows no key cap: " + tag);
        }
    }
    // the face buttons
    {
        const std::vector<Hint> h = {hint(Act::Confirm, "open"), hint(Act::Back, "close")};
        auto ps = resolve(h, Device::PlayStation, names);
        check(ps.size() == 2 && ps[0].look == Look::Face && ps[0].face == Button::Cross && ps[0].cap == "Cross" && ps[1].face == Button::Circle,
              "PlayStation: Cross confirms, Circle goes back (circled symbols)");
        auto xb = resolve(h, Device::Xbox, names);
        check(xb.size() == 2 && xb[0].cap == "A" && xb[1].cap == "B", "Xbox: A confirms, B goes back");
        auto nin = resolve(h, Device::Nintendo, names);
        check(nin.size() == 2 && nin[0].cap == "B" && nin[1].cap == "A", "Nintendo: the bottom button (B) confirms");
        auto kb = resolve(h, Device::Keyboard, names);
        check(kb.size() == 2 && kb[0].cap == "Enter" && kb[1].cap == "Backspace", "keyboard: Enter, Backspace");
        auto tc = resolve(h, Device::Touch, names);
        check(tc.empty(), "touch: hints with no finger wording are left out");
    }
    // a named key is the keyboard's; a pad gets Start
    {
        const Hint a = hint(Act::Close, "close", "F10");
        auto kb = resolve({a}, Device::Keyboard, names);
        check(kb.size() == 1 && kb[0].cap == "F10", "keyboard: the named key");
        auto ps = resolve({a}, Device::PlayStation, names);
        check(ps.size() == 1 && ps[0].cap == "Start" && ps[0].look == Look::Pill, "pad: Start closes (a pill)");
        check(reportPageWhere(Device::Touch, "F10").find("F10") == std::string::npos, "toast: touch is not sent to F10");
        check(reportPageWhere(Device::Xbox, "F10").find("F10") == std::string::npos, "toast: pad is not sent to F10");
        check(reportPageWhere(Device::Keyboard, "F10") == "F10", "toast: keyboard is sent to F10");
    }
    // the Mod Bay and the CLEO list
    {
        auto has = [](const std::string &text, const char *w) { return text.find(w) != std::string::npos; };
        for (bool single : {false, true})
            for (bool detail : {false, true})
            {
                if (detail && !single)
                    continue;
                const std::vector<Hint> h = modBayHints(single, detail, true);
                check(!has(plain(resolve(h, Device::Keyboard, names)), "F6"), "mod bay: no F6 (F5 is the one menu key)");
                const std::string tag = std::string("mod bay ") + (single ? (detail ? "page" : "list") : "wide");
                check(resolve(h, Device::Touch, names).empty(), tag + ": a finger gets no key hints");
                const std::string kb = plain(resolve(h, Device::Keyboard, names));
                check(has(kb, "Esc") && has(kb, "E edit info"), tag + ": the keyboard has Esc, E");
                check(!has(kb, "reload"), tag + ": the pad's Square is not shown on a keyboard");
                for (Device d : {Device::PlayStation, Device::Xbox, Device::Nintendo})
                {
                    const std::vector<Item> it = resolve(h, d, names);
                    const std::string t = plain(it);
                    bool start = false, confirm = false, back = false;
                    for (const Item &i : it)
                    {
                        start = start || (i.look == Look::Pill && i.cap == names(Button::Start, d) && i.label == "close");
                        confirm = confirm || (i.look == Look::Face && i.face == Button::Cross && i.label == "on / off");
                        back = back || (i.look == Look::Face && i.face == Button::Circle);
                    }
                    check(start && confirm && back, tag + ": a pad has Start close, Cross on / off, Circle back");
                    check(!has(t, "F6") && !has(t, "Esc") && !has(t, "edit info") && !has(t, "search") && !has(t, "script access"), tag + ": a pad is shown no PC-only shortcut: " + t);
                }
            }
        {
            const std::string l = plain(resolve(modBayHints(true, false, false), Device::Keyboard, names)), p = plain(resolve(modBayHints(true, false, false), Device::PlayStation, names));
            check(has(l, "Right: open") && has(p, "D-pad right: open"), "mod bay list: Right opens on a keyboard, the D-pad on a pad");
            check(!has(l, "script access"), "mod bay: no script-access hint when the mod wants none");
            check(has(plain(resolve(modBayHints(true, true, true), Device::Keyboard, names)), "A script access"), "mod bay page: A allows script access");
            check(has(plain(resolve(modBayHints(true, true, true), Device::Keyboard, names)), "Left: back"), "mod bay page: Left goes back");
        }
        // the pad's R3 list and letter picker: shown on a pad only, no PC key named
        {
            const std::string kb = plain(resolve(modBayHints(false, false, true), Device::Keyboard, names));
            check(!has(kb, "R3"), "mod bay: the keyboard is not told about R3");
            check(resolve(modBayHints(true, false, true), Device::Touch, names).empty(), "mod bay: a finger still gets no hints");
            for (Device d : {Device::PlayStation, Device::Xbox, Device::Nintendo})
            {
                check(has(plain(resolve(modBayHints(false, false, true), d, names)), "R3: more actions"), "mod bay: a pad is told R3 opens more actions");
                for (bool path : {false, true})
                {
                    const std::string t = plain(resolve(padTypeHints(path), d, names));
                    check(!namesPcKey(t) && has(t, "add") && has(t, "erase") && has(t, "done") && has(t, "cancel"), std::string("pad letter picker hints: ") + t);
                    check(has(t, "keep a pack together") == path, "pad letter picker: the pack toggle only for a path");
                }
                const std::string m = plain(resolve(modBayMoreHints(), d, names));
                check(!namesPcKey(m) && has(m, "do it") && has(m, "choose"), std::string("pad more list hints: ") + m);
            }
            check(resolve(padTypeHints(true), Device::Touch, names).empty() && resolve(modBayMoreHints(), Device::Touch, names).empty(), "picker and more list: nothing for a finger");
        }
        // labels and chips
        for (Device d : {Device::PlayStation, Device::Xbox, Device::Nintendo, Device::Touch})
        {
            check(!namesPcKey(chipLabel(d, "Enter", "On / off")) && !namesPcKey(chipLabel(d, "E", "Edit info")), "action chips name no key off the keyboard");
            check(keyOrWord(d, "press I", "tap", "use") != "press I", "sentence key off the keyboard");
        }
        check(chipLabel(Device::Keyboard, "E", "Edit info") == "E  Edit info" && keyOrWord(Device::Keyboard, "I", "tap", "use") == "I", "chips and sentences keep the key on a keyboard");
    }
    check(namesPcKey("Esc closes") && namesPcKey("press F10") && namesPcKey("Arrows / switch") && !namesPcKey("Tap a page") && !namesPcKey("Cross open"),
          "namesPcKey sanity");
    std::printf("ui_prompts_check: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
