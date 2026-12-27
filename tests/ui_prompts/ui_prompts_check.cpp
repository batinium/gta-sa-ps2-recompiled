// The overlay menus' button prompts (src/ui/prompts_core, prompts_menus) on every device: run by tools/ui_prompts_check.py.
// A touch screen must be told about no key and no button; a pad about no PC key; a keyboard gets key caps.
#include "core/input/button_art.h"
#include "core/input/prompt_device.h"
#include "platform/platform.h"
#include "ui/prompts_core.h"
#include "ui/prompts_menus.h"

#include <cstdio>
#include <set>
#include <vector>

platform::GamepadFamily platform::gamepadFamily() { return GamepadFamily::Xbox; } // no pad here; prompt_names.cpp asks for it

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

    // the names the game shows (core/input/prompt_names.cpp); the keyboard's come from the player's bindings, so the check gives a stand-in
    std::string names(Button b, Device d)
    {
        return d == Device::Touch ? "(SPRINT)" /* the word on an on-screen control */ : d == Device::Keyboard ? "Enter" : core::prompts::padName(b, d);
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
    // the drawn buttons (core/input/button_art): each button of a maker looks like no other of its, nothing is cut off at the edge
    {
        const auto draw = [](const std::string &spec) {
            constexpr int h = 48;
            const int w = static_cast<int>(core::buttonart::width(spec) * h + 0.5f);
            std::vector<uint32_t> px(static_cast<size_t>(w) * h);
            core::buttonart::render(spec, w, h, px.data(), w);
            bool cut = false, drawn = false;
            for (int i = 0; i < w * h; ++i)
            {
                const uint32_t a = px[i] >> 24;
                drawn = drawn || a > 250;
                cut = cut || (a > 16 && (i % w == 0 || i % w == w - 1 || i < w || i >= w * (h - 1)));
            }
            check(drawn && !cut, spec + ": drawn whole");
            return px;
        };
        const char *const buttons[] = {"south", "east", "west", "north", "back", "start", "lb", "rb", "lt", "rt", "ls", "rs", "dpad_u", "dpad_d", "dpad_l", "dpad_r", "lstick", "rstick"};
        for (const char *family : {"ps", "xbox", "nintendo"})
        {
            std::set<std::vector<uint32_t>> all;
            for (const char *b : buttons)
                all.insert(draw(std::string("pad:") + family + ":" + b));
            check(all.size() == std::size(buttons), std::string(family) + ": every button has a picture of its own");
            all.clear();
            const char *const small[] = {"south", "east", "west", "north", "lb", "rb", "lt", "rt", "ls", "rs", "dpad_u", "dpad_d", "dpad_l", "dpad_r"};
            for (const char *b : small) // San Andreas' texts (sa_padicons.cpp)
                all.insert(draw(std::string("small:") + family + ":" + b));
            check(all.size() == std::size(small), std::string(family) + ", for small texts: every button has a picture of its own");
        }
        for (const char *b : {"south", "east", "west", "north", "back", "start", "lb", "rb", "lt", "rt"})
        {
            const std::string s = std::string(":") + b;
            check(draw("pad:nintendo" + s) != draw("pad:xbox" + s) && draw("pad:nintendo" + s) != draw("pad:ps" + s), "Nintendo's own picture: " + s);
        }
        // by place: Nintendo's bottom button has the letter of Xbox' right one, and so on. The letters' shape, whatever their colour
        const auto letter = [&](const std::string &spec) {
            std::vector<uint32_t> px = draw(spec);
            const int w = static_cast<int>(px.size()) / 48;
            std::vector<bool> ink;
            for (int y = 12; y < 36; ++y) // inside the disc, whose own colours are darker
                for (int x = w / 4; x < w * 3 / 4; ++x)
                {
                    const uint32_t p = px[static_cast<size_t>(y) * w + x];
                    ink.push_back(std::max({p & 255u, p >> 8 & 255u, p >> 16 & 255u}) > 150);
                }
            return ink;
        };
        const auto apart = [](const std::vector<bool> &a, const std::vector<bool> &b) {
            int n = 0;
            for (size_t i = 0; i < a.size(); ++i)
                n += a[i] != b[i];
            return n;
        };
        for (const auto &[nintendo, xbox] : {std::pair{"south", "east"}, std::pair{"east", "south"}, std::pair{"west", "north"}, std::pair{"north", "west"}})
        {
            const auto own = letter(std::string("pad:nintendo:") + nintendo);
            const int same = apart(own, letter(std::string("pad:xbox:") + xbox)), place = apart(own, letter(std::string("pad:xbox:") + nintendo));
            check(same * 4 < place, std::string("Nintendo's ") + nintendo + " is the letter of Xbox' " + xbox + ": " + std::to_string(same) + " pixels off, " + std::to_string(place) + " from its own place");
        }
    }
    check(namesPcKey("Esc closes") && namesPcKey("press F10") && namesPcKey("Arrows / switch") && !namesPcKey("Tap a page") && !namesPcKey("Cross open"),
          "namesPcKey sanity");
    std::printf("ui_prompts_check: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
