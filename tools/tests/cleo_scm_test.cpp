// Headless check of src/game/sa_cleo_scm_core.h (tools/cleo_scm_check.py): script memory, typed keys, the entry-loop test.
#include "game/sa_cleo_lines.h"
#include "game/sa_cleo_scm_core.h"

#include <cstdio>

using namespace gtasa::cleoscm;

static int g_checks = 0, g_failed = 0;
#define CHECK(x) (++g_checks, (x) ? void() : (++g_failed, void(std::printf("FAIL line %d: %s\n", __LINE__, #x))))

int main()
{
    // memory: guest regions, the host heap, GXT key tokens
    Memory m;
    uint8_t guest[64] = {};
    const std::vector<Region> regions{{0x1000u, sizeof guest, guest}};
    CHECK(m.at(regions, 0x1000u, 4) == guest);
    CHECK(m.at(regions, 0x103Cu, 4) == guest + 60);
    CHECK(!m.at(regions, 0x103Du, 4));
    CHECK(!m.at(regions, 0x0FFFu, 1));
    CHECK(!m.at(regions, 0xFFFFFFFFu, 4));
    const uint32_t a = m.alloc(300), b = m.alloc(10000);
    CHECK(a == kHeapBase && b > a + 299);
    CHECK(m.at(regions, b, 10000) && !m.at(regions, b + 1, 10000));
    CHECK(m.alloc(0) == 0 && m.alloc(kHeapLimit) == 0);
    std::string s;
    CHECK(m.write(regions, a, "hello") && m.read(regions, a, s) && s == "hello");
    CHECK(!m.write(regions, 0x1000u + 60, "too long"));
    const uint32_t t = m.token("DYOMTXT");
    CHECK(t == m.token("DYOMTXT") && m.keyOf(t) && *m.keyOf(t) == "DYOMTXT");
    CHECK(!m.keyOf(t + 1) && !m.keyOf(a) && !m.at(regions, t, 1));

    // characters to keys
    Key k;
    CHECK(scmKeyFor('a', k) && k.vk == 'A' && !k.shift);
    CHECK(scmKeyFor('A', k) && k.vk == 'A' && k.shift);
    CHECK(scmKeyFor('!', k) && k.vk == '1' && k.shift);
    CHECK(scmKeyFor('.', k) && k.vk == 190);
    CHECK(!scmKeyFor('-', k) && !scmKeyFor('\t', k));
    const auto q = typedKeys(2, "Ab-");
    CHECK(q.size() == 5 && q[0].vk == kVkBack && q[2].vk == 'A' && q[2].shift && !q[3].shift && q[4].vk == kVkEnter);

    // each key: down once, up at the next test; Shift only while a capital is down
    VirtualKeys v;
    v.set(typedKeys(0, "Ab"), 100);
    CHECK(!v.test('B', 100));
    CHECK(!v.test(kVkShift, 100)); // not reported down yet
    CHECK(v.test('A', 101));
    CHECK(v.test(kVkShift, 101));
    CHECK(!v.test('A', 102));
    CHECK(v.test('B', 103) && !v.test(kVkShift, 103) && !v.test('B', 104));
    CHECK(v.test(kVkEnter, 105) && !v.test(kVkEnter, 106) && !v.busy());
    // a key the script never tests is dropped
    v.set(typedKeys(0, "a1"), 200);
    CHECK(!v.test('1', 210));
    CHECK(v.test('1', 200 + VirtualKeys::kStale + 1));

    // an entry loop polls Backspace, the digits (and letters) and Enter in one frame; a menu does not
    EntryWatch w;
    CHECK(w.saw(kVkEnter, 1) == EntryWatch::None);
    for (int c = '0'; c <= '9'; ++c)
        w.saw(static_cast<uint32_t>(c), 2);
    w.saw(kVkBack, 2);
    CHECK(w.saw(kVkEnter, 2) == EntryWatch::Number);
    for (int c = 'A'; c <= 'Z'; ++c)
        w.saw(static_cast<uint32_t>(c), 3);
    w.saw(kVkBack, 3);
    CHECK(w.saw(kVkEnter, 3) == EntryWatch::Text);
    w.saw(kVkBack, 4);
    CHECK(w.saw(kVkEnter, 5) == EntryWatch::None);

    // a made-up script that walks its list of people: "is he there?", then "where is he?". Between two frames the game removes one.
    // With whole turns it never asks about somebody who went after its own check; with the old cut it does.
    const auto walk = [](bool whole, int perFrame) {
        std::vector<bool> there(30, true);
        int at = 0, gone = 0, cuts = 0;
        bool checked = false;
        for (int frame = 0, step = 0; frame < 200; ++frame, step = 0)
        {
            bool cut = false;
            for (;;)
            {
                if (step >= turnSteps(perFrame, whole ? cuts : kPatientCuts))
                {
                    cut = true;
                    break;
                }
                ++step;
                if (at == 30) // WAIT 0, then from the start
                {
                    at = 0;
                    break;
                }
                if (!checked)
                    checked = there[at], at += !checked;
                else
                    gone += !there[at], checked = false, ++at;
            }
            cuts = cut ? cuts + 1 : 0;
            there.assign(30, true);
            there[static_cast<size_t>(at % 30)] = false; // the one it was at
        }
        return gone;
    };
    CHECK(walk(true, 11) == 0);
    CHECK(walk(false, 11) > 0);
    // one that never waits is cut hard after a few frames, one that waits gets its long turn back
    CHECK(turnSteps(4000, 0) == 40000 && turnSteps(4000, kPatientCuts) == 4000);
    CHECK(turnMs(4.0, 0) == kTurnMs && turnMs(4.0, kPatientCuts) == 4.0 && turnMs(60.0, 0) == 60.0);
    CHECK(turnMayBegin(1.0, 4.0, 0) && !turnMayBegin(5.0, 4.0, 0) && turnMayBegin(5.0, 4.0, 1));
    // spoken lines: the beach party's (Life's a Beach says the same ones), below 2000 nothing changes, an unknown one is 0
    using gtasa::cleolines::consoleLine;
    CHECK(consoleLine(21420) == 42617 && consoleLine(21410) == 42608 && consoleLine(21417) == 42614 && consoleLine(3400) == 22600 && consoleLine(3401) == 22601);
    CHECK(consoleLine(25285) == 4646 && consoleLine(25286) == 4686 && consoleLine(25287) == 4647); // a phone call: its lines are set beside their subtitles
    CHECK(consoleLine(1052) == 1052 && consoleLine(0) == 0 && consoleLine(3402) == 0 && consoleLine(2000) == 0 && consoleLine(0xFFFFFFFFu) == 0xFFFFFFFFu);
    CHECK(gtasa::cleolines::lineOperands(0x03CF) == 2u && gtasa::cleolines::lineOperands(0x0A18) == 0x38u && gtasa::cleolines::lineOperands(0x0001) == 0u);
    // whose numbers a main.scm has: a PC's 03CF (slot 1, line written out in 2 or 4 bytes) against the console's own; without any, the console's
    using gtasa::cleolines::pcNumbers;
    const auto loads = [](std::initializer_list<uint32_t> lines) {
        std::vector<uint8_t> d{0xD6, 0x00, 0x04, 0x00};
        for (uint32_t v : lines)
            for (uint32_t b : {0xCFu, 0x03u, 0x04u, 0x01u, 0x01u, v & 255u, v >> 8 & 255u, 0u, 0u})
                d.push_back(static_cast<uint8_t>(b));
        d.insert(d.end(), {0xCF, 0x03, 0x02, 0x10, 0x00, 0x05, 0x48, 0x0D, 0x4E, 0x00, 0x00, 0x00}); // 3400 in 2 bytes, the slot a variable
        return d;
    };
    const auto pcOnes = loads({21420, 21410, 21417}), ourOnes = loads({22600, 42617, 42608}), none = std::vector<uint8_t>{0xCF, 0x03, 0x04};
    CHECK(pcNumbers(pcOnes.data(), pcOnes.size()) && !pcNumbers(ourOnes.data(), ourOnes.size()) && !pcNumbers(none.data(), none.size()) && !pcNumbers(nullptr, 0));
    using gtasa::cleolines::consoleReply;
    CHECK(consoleReply(0u - 21420u) == 0u - 42617u && consoleReply(0) == 0 && consoleReply(21420) == 21420 && consoleReply(0u - 3402u) == 0);
    // a number that was a person once: in the pool, a sensible count byte; 0, -1 and rubbish never were
    CHECK(wasHandle(0x3801, 140) && !wasHandle(0, 140) && !wasHandle(0xFFFFFFFFu, 140) && !wasHandle(0x9001, 140) && !wasHandle(0x3880, 140));
    CHECK(goneOut('F') == GoneOut::Keep && goneOut('I') == GoneOut::Zero && goneOut('V') == GoneOut::None && goneOut('w') == GoneOut::Unsafe && goneOut('S') == GoneOut::Unsafe);

    std::printf("cleo-scm-check: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
