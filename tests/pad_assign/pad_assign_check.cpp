// A desktop check of the controller assignment (src/platform/pad_assign.h): stable ids, the saved choices' text, and who
// plays player 1 / player 2 for device lists as phones and computers report them. No SDL, no game:
//
//   python3 tools/pad_assign_check.py
#include "platform/pad_assign.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace padassign;

namespace
{
    int g_checks = 0, g_failures = 0;

    void check(bool ok, const std::string &what)
    {
        ++g_checks;
        if (!ok && g_failures++ < 40)
            std::printf("FAIL %s\n", what.c_str());
    }

    Device dev(uint32_t inst, const char *name, uint16_t v, uint16_t p, uint64_t added, uint64_t input = 0, bool usable = true)
    {
        Device d;
        d.instance = inst;
        d.name = name;
        d.vendor = v;
        d.product = p;
        d.addedNs = added;
        d.inputNs = input;
        d.usable = usable;
        return d;
    }
}

int main()
{
    // ids: vendor:product and the name; a second identical pad gets #2 by connection order; separators replaced
    {
        check(baseId("Xbox Wireless Controller", 0x045e, 0x02ea) == "045e:02ea Xbox Wireless Controller", "baseId");
        check(baseId(" a;b=c\t", 1, 2) == "0001:0002 a_b_c", "baseId: separators and spaces");
        check(baseId("", 0, 0) == "0000:0000 Controller", "baseId: no name");
        std::vector<Device> d = {dev(9, "Pad", 1, 2, 300), dev(4, "Pad", 1, 2, 100), dev(7, "Other", 1, 3, 200)};
        fillIds(d);
        check(d[1].id == "0001:0002 Pad" && d[0].id == "0001:0002 Pad#2" && d[2].id == "0001:0003 Other", "fillIds: twins by connection order");
    }
    // the saved text: round trip, versions, bad entries
    {
        Rules r;
        r.set("045e:02ea Xbox", Role::Player1);
        r.set("0000:0000 Virtual", Role::Ignore);
        r.set("054c:09cc DS4", Role::Player2);
        const std::string text = r.format();
        check(text == "1;045e:02ea Xbox=p1;0000:0000 Virtual=ignore;054c:09cc DS4=p2", "format: " + text);
        Rules back;
        std::string error;
        check(Rules::parse(text, back, error) && back.format() == text, "parse: round trip (" + error + ")");
        r.set("054c:09cc DS4", Role::Player1); // player 1 moves: the old player 1 is Auto again
        check(r.roleOf("045e:02ea Xbox") == Role::Auto && r.roleOf("054c:09cc DS4") == Role::Player1, "set: one player 1");
        r.set("0000:0000 Virtual", Role::Auto);
        check(r.roleOf("0000:0000 Virtual") == Role::Auto && r.items.size() == 1, "set Auto: forgotten");
        check(Rules::parse("", back, error) && back.empty(), "parse: empty is no choice");
        check(!Rules::parse("2;x=p1", back, error) && back.empty(), "parse: a newer version is refused (" + error + ")");
        check(!Rules::parse("1;x=boss", back, error), "parse: an unknown role is refused (" + error + ")");
        check(!Rules::parse("1;novalue", back, error), "parse: an entry without = is refused");
        Role role;
        check(roleFrom("Player2", role) && role == Role::Player2 && roleFrom(" none ", role) && role == Role::Auto && !roleFrom("x", role),
              "roleFrom");
    }
    Options desk; // desktop: first connected plays player 1, the next player 2
    // a phone that lists a virtual "digital controller" first, then the real pad
    {
        std::vector<Device> d = {dev(1, "Virtual Digital Controller", 0, 0, 100), dev(2, "Gamepad X1", 0x2dc8, 0x6001, 200)};
        fillIds(d);
        Rules none;
        Result r = assign(d, none, desk);
        check(r.p1 == 0 && r.p2 == 1, "no choice, desktop rule: the virtual one plays player 1 (the reported problem)");
        Rules pin;
        pin.set(d[1].id, Role::Player1);
        r = assign(d, pin, desk);
        check(r.p1 == 1 && r.p2 == 0, "the real pad chosen as player 1: it plays player 1, the virtual one is left player 2");
        pin.set(d[0].id, Role::Ignore);
        r = assign(d, pin, desk);
        check(r.p1 == 1 && r.p2 == -1 && r.applied[0] == Role::Ignore, "the virtual one ignored: no player 2");
        Rules ign;
        ign.set(d[0].id, Role::Ignore);
        r = assign(d, ign, desk);
        check(r.p1 == 1 && r.p2 == -1, "only ignoring the virtual one is enough");
        // reconnected: new instance ids, same stable ids, the choice holds
        std::vector<Device> again = {dev(17, "Gamepad X1", 0x2dc8, 0x6001, 900), dev(18, "Virtual Digital Controller", 0, 0, 950)};
        fillIds(again);
        r = assign(again, pin, desk);
        check(r.p1 == 0 && r.p2 == -1, "reconnected in another order with other instance ids: the choice holds");
    }
    // a chosen player 1 that is not connected: Auto decides; an unusable device is never chosen
    {
        std::vector<Device> d = {dev(1, "Pad A", 1, 1, 100, 0, false), dev(2, "Pad B", 1, 2, 200), dev(3, "Pad C", 1, 3, 300)};
        fillIds(d);
        Rules r;
        r.set("0009:0009 Gone", Role::Player1);
        Result a = assign(d, r, desk);
        check(a.p1 == 1 && a.p2 == 2, "missing player 1 pad: Auto; unusable skipped");
        r.set(d[2].id, Role::Player2);
        a = assign(d, r, desk);
        check(a.p1 == 1 && a.p2 == 2, "a chosen player 2 is not taken for player 1");
        r.set(d[1].id, Role::Player2); // player 2 moves to B: C is Auto again
        a = assign(d, r, desk);
        check(a.p1 == 2 && a.p2 == 1, "player 2 moved: the Auto pad plays player 1");
        r.set(d[1].id, Role::Ignore);
        r.set(d[2].id, Role::Ignore);
        a = assign(d, r, desk);
        check(a.p1 == -1 && a.p2 == -1, "everything ignored: no pad (touch / keyboard only)");
        check(describeAssignment(d, r, a).find("1 - ignore 0001:0002 Pad B") != std::string::npos, "describe: " + describeAssignment(d, r, a));
        check(assign({}, r, desk).p1 == -1, "no devices");
    }
    // ---- a phone (phoneOptions): seats come from button presses ----
    enum { kA = 0, kB = 1, kStart = 6 };
    // the app's loop: presses counted, then the seats from the ones held before (times in milliseconds)
    struct Phone
    {
        std::vector<Device> d;
        Presses presses;
        Rules rules;
        bool frozen = false;
        uint32_t p1 = 0, p2 = 0; // instances
        bool press(uint32_t inst, int button, uint64_t at) { return presses.press(inst, button, at * 1000000ull, frozen); }
        Phone &seat()
        {
            std::vector<Device> now = d;
            for (Device &x : now)
                presses.fill(x);
            fillIds(now);
            const Result r = assign(now, rules, phoneOptions(frozen, p1, p2));
            p1 = r.p1 >= 0 ? now[r.p1].instance : 0;
            p2 = r.p2 >= 0 ? now[r.p2].instance : 0;
            return *this;
        }
        Phone &tap(uint32_t inst, int button, uint64_t at) { press(inst, button, at); return seat(); }
        Phone &unplug(uint32_t inst)
        {
            for (size_t i = 0; i < d.size(); ++i)
                if (d[i].instance == inst)
                    d.erase(d.begin() + static_cast<long>(i--));
            presses.remove(inst);
            return seat();
        }
        bool is(uint32_t a, uint32_t b) const { return p1 == a && p2 == b; }
    };
    const std::vector<Device> twins = {dev(1, "Pad", 1, 2, 1), dev(2, "Pad", 1, 2, 2)};
    // an idle virtual pad connected first never gets a seat
    {
        Phone f;
        f.d = {dev(1, "Virtual Digital Controller", 0, 0, 1), dev(2, "Pro Controller", 0x057e, 0x2009, 2),
               dev(3, "Xbox One S Controller", 0x045e, 0x0b20, 3)};
        check(f.seat().is(0, 0), "idle virtual first: nothing seated before a press");
        check(f.tap(2, kA, 1000).is(2, 0), "idle virtual first: the pad that pressed is player 1, no player 2 yet");
        check(f.tap(3, kA, 2000).is(3, 2), "the pad pressed last is player 1, the other player 2");
        check(f.tap(2, kB, 3000).is(2, 3), "picking the first one up again swaps them");
        check(f.unplug(2).is(3, 0), "player 1's pad gone: the other takes over, the idle one still nothing");
    }
    // one pad reported twice: the copy never becomes a second player, whichever copy arrives first
    {
        Phone f;
        f.d = twins;
        check(f.press(1, kA, 1000) && !f.press(2, kA, 1003), "mirrored twin: the second copy does not count");
        check(f.seat().is(1, 0), "mirrored twin: one player");
        f.press(2, kB, 2000); // the copy first this time: it gets a first press...
        check(f.tap(1, kB, 2002).is(1, 0), "mirrored twin, copy first: the pad that was here takes it back");
        f.press(1, kA, 3000);
        check(f.tap(2, kA, 3040).is(1, 0), "mirrored twin, 40 ms late: still one player");
    }
    // two identical real pads: different buttons, or the same one further apart than the window
    {
        Phone f;
        f.d = twins;
        f.press(1, kA, 1000);
        check(f.tap(2, kB, 1005).is(2, 1), "identical pads, different buttons at once: two players");
        Phone g;
        g.d = twins;
        g.press(1, kA, 1000);
        check(g.tap(2, kA, 1020).is(1, 0), "identical pads, same button within 50 ms: the second waits");
        check(g.tap(2, kA, 1200).is(2, 1), "identical pads: the next press seats it");
        g.press(1, kA, 2000);
        check(g.tap(2, kA, 2010).is(1, 2), "two seated pads pressing together both keep a seat");
    }
    // frozen seats (two-player game, marker, menu)
    {
        Phone f;
        f.d = {dev(1, "Pro", 1, 1, 1), dev(2, "Xbox", 2, 2, 2), dev(3, "Third", 3, 3, 3)};
        f.tap(1, kA, 1000);
        f.frozen = true;
        check(f.tap(2, kA, 2000).is(1, 2), "frozen: a new pad takes the empty seat, player 1 stays");
        f.press(2, kStart, 3000);
        check(f.tap(3, kA, 3100).is(1, 2), "frozen: presses on other pads move nobody");
        f.frozen = false;
        check(f.seat().p1 == 1, "unfrozen: player 1 does not jump to what was pressed during the freeze");
        check(f.tap(2, kA, 4000).is(2, 1), "unfrozen: the next press counts again");
        f.frozen = true;
        check(f.seat().unplug(2).is(3, 1), "frozen, player 1's pad gone: player 2's does not move over");
        check(f.unplug(3).is(0, 1), "frozen, only player 2's pad left: player 1 has none");
    }
    // the player's choice wins over presses and over frozen seats
    {
        Phone f;
        f.d = {dev(1, "Pro", 1, 1, 1), dev(2, "Xbox", 2, 2, 2)};
        f.rules.set("0002:0002 Xbox", Role::Player2);
        check(f.seat().is(0, 2), "chosen player 2 needs no press");
        check(f.tap(2, kA, 1000).is(0, 2), "the chosen player 2 never becomes player 1 by pressing");
        check(f.tap(1, kA, 2000).is(1, 2), "the other pad is player 1");
        f.frozen = true; // the menu is open: the choice is changed there
        f.rules = Rules{};
        f.rules.set("0002:0002 Xbox", Role::Player1);
        check(f.seat().is(2, 1), "choice changed in the menu: applied at once, the other pad moves to player 2");
        f.rules.set("0001:0001 Pro", Role::Ignore);
        check(f.seat().is(2, 0), "ignored: never seated, frozen or not");
    }
    // Controller mode: which seat each player reads
    {
        int p1 = 0, p2 = 0;
        route(0, true, true, false, false, p1, p2);
        check(p1 == 0 && p2 == 1, "shared");
        route(1, true, true, false, false, p1, p2);
        check(p1 == -1 && p2 == 0, "two players: the pad is player 2");
        route(1, false, true, false, false, p1, p2);
        check(p1 == -1 && p2 == 1, "two players: only the second seat");
        route(2, true, true, false, false, p1, p2);
        check(p1 == 1 && p2 == 0, "swapped");
        route(1, true, true, false, false, p1, p2, true);
        check(p1 == 0 && p2 == 1, "phone, two players with two pads: one each");
        route(1, true, false, false, false, p1, p2, true);
        check(p1 == -1 && p2 == 0, "phone, two players with a single pad: it is player 2");
        route(2, true, true, false, false, p1, p2, true);
        check(p1 == 1 && p2 == 0, "phone: swapped is unchanged");
        route(1, true, true, false, true, p1, p2);
        check(p1 == 0 && p2 == 1, "a pad chosen as player 2 is not moved by the mode");
        route(2, true, false, true, false, p1, p2);
        check(p1 == 0 && p2 == -1, "a pad chosen as player 1 is not moved by the mode");
    }
    std::printf("%s: %d of %d checks passed\n", g_failures == 0 ? "ok" : "FAILED", g_checks - g_failures, g_checks);
    return g_failures == 0 ? 0 : 1;
}
