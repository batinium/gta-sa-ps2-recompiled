// The host's world lent to a guest (games/bully/net_world_block.h) without the game: tools/net_world_check.py [FOLDER OF BLOCKS].
// Without a folder it works on a block made here; with BullyFile1..6 of a save (read only) also on real ones.
#include "../../games/bully/mission_opens.h"
#include "../../games/bully/net_passed.h"
#include "../../games/bully/net_world_block.h"
#include "../../games/bully/se_save.h"
#include "util/file_io.h"

#include <cstdio>
#include <filesystem>
#include <map>
#include <random>

using namespace bully::networld;

namespace
{
    int g_failed = 0;
    void check(bool ok, const char *what)
    {
        if (!ok)
            ++g_failed;
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    }
    std::string madeBlock(uint32_t seed)
    {
        std::string b(kBlockSize, '\0');
        std::mt19937 r(seed);
        detail::put(b, 4, kBlockVersion), detail::put(b, 8, kBlockSize);
        for (size_t i = 0xF8; i < 0x528; ++i) // the player's own things
            b[i] = static_cast<char>(r());
        b[kChapter] = static_cast<char>(seed % 5);
        detail::put(b, kDays, seed * 7);
        for (size_t i = 0; i < kRespects; ++i)
            detail::put(b, kRespect + 4 * i, r() % 101);
        for (size_t i = 0; i < 300; ++i)
            b[kMissions + 6 * i] = static_cast<char>(r() % 3), b[kMissions + 6 * i + 2] = static_cast<char>(r() % 2), b[kMissions + 6 * i + 4] = static_cast<char>(r() & 0x7E);
        for (uint32_t i = 0; i < 150; ++i)
            detail::put(b, kDoors + 8 * i, r()), b[kDoors + 8 * i + 4] = static_cast<char>(r() & 7);
        detail::put(b, kDoorCount, 150);
        detail::put(b, 0, blockSum(b));
        return b;
    }
    // everything outside the lent places is as in `own`
    bool restIsOwn(const std::string &b, const std::string &own)
    {
        const auto lent = [](size_t i) {
            const auto in = [&](size_t from, size_t n) { return i >= from && i < from + n; };
            return i < 4 || in(kPlace, 28) || i == kChapter || in(kDays, 4) || in(kRespect, 4 * kRespects) || in(kScriptWords, 4 * kLastPassed) || in(kErrands, 4 * kErrandCount) ||
                   in(kMissions, 6 * kMostMissions) || in(kDoors, 8 * kMostDoors) || in(kDoorCount, 4);
        };
        for (size_t i = 0; i < kBlockSize; ++i)
            if (b[i] != own[i] && !lent(i))
                return false;
        return b.size() == own.size();
    }
}

int main(int argc, char **argv)
{
    std::vector<std::string> blocks = {madeBlock(1), madeBlock(3)};
    for (int n = 1; argc > 1 && n <= 6; ++n)
        if (const std::string b = sa_util::readFile(std::filesystem::path(argv[1]) / ("BullyFile" + std::to_string(n))); !b.empty())
        {
            check(goodBlock(b), ("real block " + std::to_string(n) + ": the sum is the game's").c_str());
            blocks.push_back(b);
        }
    std::vector<uint32_t> names;
    for (uint32_t i = 0; i < 330; ++i)
        names.push_back(i % 40 == 7 ? 0u : i * 2654435761u); // some without a name of their own
    bool read = true, sent = true, small = true, put = true, rest = true, again = true;
    for (const std::string &host : blocks)
        for (const std::string &own : blocks)
        {
            World w, got, back;
            read = read && readWorld(host, names, w);
            const std::string bytes = encode(w);
            small = small && bytes.size() < 6000;
            // in pieces, in any order, some twice
            std::vector<size_t> order;
            for (size_t i = 0; i < pieceCount(bytes); ++i)
                order.push_back(i), order.push_back(i);
            std::shuffle(order.begin(), order.end(), std::mt19937(5));
            Pieces p;
            int whole = 0;
            for (size_t i : order)
            {
                uint32_t v[kPieceWords + 2];
                piece(bytes, 9, i, v);
                whole += p.take(v, kPieceWords + 2);
            }
            sent = sent && whole == 1 && p.data == bytes && decode(p.data, got) && got == w;
            const std::string b = putWorld(got, own, names);
            put = put && goodBlock(b) && readWorld(b, names, back) && back == w;
            rest = rest && restIsOwn(b, own);
            World mine;
            again = again && readWorld(own, names, mine) && goodBlock(own);
        }
    check(read, "read"), check(sent, "sent in pieces, any order"), check(small, "below 6000 bytes"), check(put, "put into another block, read back the same");
    check(rest, "nothing of the player's own is touched"), check(again, "the own block is as it was");

    // the pack's list is longer and in another order
    {
        World w;
        readWorld(blocks[0], names, w);
        std::vector<uint32_t> other(names.rbegin(), names.rend());
        other.insert(other.begin() + 10, 12345u);
        const std::string b = putWorld(w, blocks[1], other);
        World back;
        bool same = readWorld(b, other, back);
        const std::vector<int> places = placesOf(w.missions, other);
        for (size_t i = 0; i < places.size(); ++i)
            same = same && places[i] >= 0 && back.missions[static_cast<size_t>(places[i])] == w.missions[i];
        check(same, "another list of missions: each one found by its name");
        check(detail::get16(b, kMissions + 60) == detail::get16(blocks[1], kMissions + 60), "a mission only the guest has keeps his state");
    }
    // a host who means harm
    {
        World w, got;
        readWorld(blocks[0], names, w);
        const std::string bytes = encode(w);
        std::mt19937 r(7);
        int taken = 0;
        for (int i = 0; i < 200000; ++i)
        {
            std::string b = bytes;
            for (int k = 1 + static_cast<int>(r() % 4); k--;)
                b[4 + r() % (b.size() - 4)] = static_cast<char>(r());
            if (r() % 4 == 0)
                b.resize(4 + r() % b.size());
            if (b.size() >= 4)
                detail::put(b, 0, detail::sum(b, 4)); // he makes a right checksum
            if (decode(b, got))
            {
                ++taken;
                const std::string put = putWorld(got, blocks[1], names);
                World back;
                if (!goodBlock(put) || !readWorld(put, names, back) || !restIsOwn(put, blocks[1]))
                    check(false, "a changed world stays inside its places"), i = 200000;
            }
        }
        std::printf("     %d of 200000 changed worlds were still ones a game could have\n", taken);
        Pieces p;
        bool none = true;
        for (int i = 0; i < 200000; ++i)
        {
            uint32_t v[16];
            for (uint32_t &x : v)
                x = r();
            v[0] = r() % 4, v[1] = r() % 3 ? v[1] : (r() % 20000) << 16 | r() % 400;
            p.take(v, r() % 20 ? 16 : r() % 16);
            none = none && p.data.size() <= kMostBytes + kPieceBytes;
        }
        check(none, "pieces of any numbers: never more than the most");
        World many = w;
        many.doors.resize(kMostDoors + 1);
        check(!decode(encode(many), got) && putWorld(many, blocks[1], names).empty(), "too many doors: refused");
        many = w, many.chapter = 6;
        check(!decode(encode(many), got), "a chapter there is not: refused");
    }
    // his own story on disk
    {
        OwnState s, t;
        s.block = blocks.back(), s.at = "14 -491.60 310.30 31.40", s.heading = 76.5f, s.classes = "# levels\nlevel 3 2\nreward top x=y\n";
        s.earned = {{77u, 1, {{1, 0, 1500}, {3, 303, 5}}}, {4000000000u, 0, {}}};
        const std::string f = packOwn(s);
        check(unpackOwn(f, t) && t.block == s.block && t.at == s.at && t.classes == s.classes && t.heading == s.heading && t.earned.size() == 2 && t.earned[0].given.size() == 2 && t.earned[0].given[1].what == 303u &&
                  t.earned[1].mission == 4000000000u, "the own story: written and read the same");
        std::string bad = f;
        bad[f.size() - 100] ^= 1;
        check(!unpackOwn(bad, t) && !unpackOwn(f.substr(0, f.size() / 2), t) && !unpackOwn("", t), "a damaged one is refused");
    }
    // missions passed with friends, marked in his own story
    {
        using namespace bully::netcoop;
        PassBudget flood;
        int marked = 0;
        for (double now = 5e6; now < 5e6 + 3600e3; now += 100.0)
            marked += flood.take(now);
        check(marked == 35 || marked == 36, "a flood of passed missions: six, then one every two minutes");

        // nine that open one after the other, passed within a few minutes in a friend's world: the first was open, six are within the allowance
        std::map<uint32_t, Place> story;
        for (uint32_t m = 1; m <= 9; ++m)
            story[m] = m == 1 ? Place::Open : Place::Closed;
        const auto place = [&story](uint32_t m) { return story.count(m) ? story[m] : Place::Closed; };
        PassBudget budget;
        WaitingPasses all;
        double now = 5e6;
        for (uint32_t m = 1; m <= 9; ++m, now += 20e3)
            all.add({m, budget.take(now)});
        check(!all.add({3, true}) && !all.add({0, true}), "none twice, and none that is no mission");
        std::vector<uint32_t> order;
        bool changed = false;
        const auto walk = [&](double seconds) {
            for (const double end = now + seconds * 1000.0; now < end; now += 3000.0)
                if (WaitingPasses::One one; all.next(now, budget, place, one, changed))
                    order.push_back(one.hash), story[one.hash] = Place::Done, story.count(one.hash + 1) ? void(story[one.hash + 1] = Place::Open) : void();
        };
        walk(30);
        check(order.size() >= 6 && order.size() < 9, "those within the allowance at once");
        WaitingPasses again; // the game was closed meanwhile
        again.unpack(all.pack());
        check(again.pack() == all.pack() && !again.empty(), "what waits is written and read the same");
        all = again;
        walk(420);
        check(order == std::vector<uint32_t>{1, 2, 3, 4, 5, 6, 7, 8, 9} && all.empty(), "the others follow: none is lost, each once, in order");

        all.add({50, true}), all.add({51, false}), story[51] = Place::Done; // 50 never opens here, 51 he passed himself
        walk(9);
        check(!all.has(51) && all.has(50), "one he has passed himself waits no more");
        order.clear();
        walk(3600); // home at 12:28, it opens at 16:00
        check(all.has(50) && order.empty() && !changed, "one that opens only at another hour waits, an hour of walking about");
        for (int load = 0; load < 3; ++load) // saved, the game closed, loaded: each time as long again
        {
            WaitingPasses next;
            next.unpack(all.pack());
            all = next, now += 86400e3;
            walk(600);
        }
        check(all.has(50) && order.empty(), "it waits as long as the save does");
        story[50] = Place::Open; // 16:00
        walk(3);
        check(order == std::vector<uint32_t>{50} && all.empty(), "its hour comes: marked at the next look");
        walk(600);
        check(order.size() == 1, "and only once");
        for (uint32_t m = 100; m < 400; ++m)
            all.add({m, true});
        check(all.has(100 + WaitingPasses::kMost - 1) && !all.has(100 + WaitingPasses::kMost), "the list has an end");
        all.unpack({"7 1", "x", "", "7 0", "8"}), check(all.pack() == std::vector<std::string>{"7 1", "8 0"}, "a damaged list: as far as it is good");
    }
    // "the story is not that far" and "closed at this hour": a mission's conditions in the game's memory
    {
        using namespace bully::opens;
        std::map<uint32_t, uint32_t> memory;
        uint32_t end = 0x1000;
        const auto room = [&](uint32_t words) { return std::exchange(end, end + 4 * words); };
        const auto one = [&](uint32_t test, uint32_t value = 0) { // a condition and its class
            const uint32_t at = room(2), type = room(6);
            return memory[type + kTest] = test, memory[at] = type, memory[at + 4] = value, at;
        };
        const auto list = [&](const std::vector<uint32_t> &of) {
            const uint32_t at = room(4), others = room(16);
            memory[at + kCount] = static_cast<uint32_t>(of.size()), memory[at + kOthers] = others;
            for (size_t i = 0; i < of.size(); ++i)
                memory[i ? others + 4 * static_cast<uint32_t>(i - 1) : at] = of[i];
            return at;
        };
        const auto node = [&](const std::vector<uint32_t> &of) {
            const uint32_t at = room(4), type = room(24);
            return memory[type + kNodeTest] = kPlainNode, memory[at] = type, memory[at + kNodeConditions] = list(of), at;
        };
        const auto rd = [&](uint32_t at) { return memory.count(at) ? memory[at] : 0u; };
        const auto story = [](uint32_t name) { return name == 1 ? True : name == 2 ? False : Either; }; // 1 is passed, 2 is not, 3 is not in the list
        const auto may = [&](const std::vector<uint32_t> &of) { return Conditions(rd, story).mayOpen(node(of)); };
        constexpr uint32_t kTime = 0x0039E8F0u;
        const uint32_t done = one(kDone, 1), open = one(kPassed, 2), hour = one(kTime), no = one(kNot), either = one(kOr);
        check(may({}) && may({done}) && !may({open}), "a mission passed before, or not");
        check(may({done, hour}) && may({hour, done}) && !may({hour, open}) && !may({open, hour}), "the hour keeps a mission waiting, the story closes it");
        check(may({no, open}) && !may({no, done}) && may({no, hour}) && may({one(kPassed, 3)}), "not passed; nobody knows");
        check(may({open, either, done}) && !may({open, either, open}) && may({open, either, hour}) && may({done, either, open, hour}) && !may({done, either, done, open}) && may({open, either, no, open}) && !may({open, either, no, done}), "this or that");
        check(!may({done, one(kGroup, list({open, either, open}))}) && may({done, one(kGroup, list({open, either, hour}))}) && may({no, one(kGroup, list({hour, open}))}) && !may({no, one(kGroup, list({done, either, hour}))}) && may({one(kGroup)}), "one within the other");
        // true and false as the game itself has it, for every list of six: nothing is unknown here
        const auto game = [&](const std::vector<uint32_t> &of) { // 0x3441E0
            bool result = false, skip = false;
            uint32_t before = 0;
            for (size_t i = 0; i < of.size();)
            {
                const uint32_t kind = of[i] == no ? kNot : of[i] == either ? kOr : 0u;
                const bool is = of[i] != open;
                if (!skip)
                    before == kOr ? void(skip = true) : void(result = before == kNot ? !is : is);
                before = kind;
                if (skip && !kind)
                    skip = false;
                else if (!result)
                {
                    if (i + 1 >= of.size() || of[i + 1] != either)
                        return false;
                    ++i;
                }
                ++i;
            }
            return of.empty() || result;
        };
        bool same = true;
        const uint32_t kinds[] = {done, open, no, either};
        for (uint32_t code = 0; code < 4096; ++code)
        {
            std::vector<uint32_t> of;
            for (uint32_t i = 0; i < 6; ++i)
                of.push_back(kinds[code >> 2 * i & 3u]);
            if (of[0] != no && of[0] != either && of.back() != no && of.back() != either)
                same = same && may(of) == game(of);
        }
        check(same, "every list of six comes out as in the game");
        const uint32_t ring = one(kGroup), inner = list({ring, ring, ring});
        memory[ring + 4] = inner;
        check(may({ring}) && may(std::vector<uint32_t>(16, hour)) && Conditions(rd, story).mayOpen(0) && Conditions(rd, story).mayOpen(0xFFFFFFF0u), "nonsense in the memory: an end, and in doubt it waits");
    }
    // the own story's clock: 17:43 before the visit, the host has 12:28. A look every half second; the story is taken in the third, he is there in the sixth
    for (const bool lending : {true, false})
    {
        int clock = 17 * 60 + 43, own = -1;
        for (int look = 0; look < 12; ++look)
        {
            if (look == 3)
                own = clock;
            if (clockFollows(lending, look >= 6))
                clock = 12 * 60 + 28;
        }
        check(clock == 12 * 60 + 28 && (own == 17 * 60 + 43) == lending, lending ? "the own story keeps its clock, the visit has the host's" : "nothing is lent: one clock from the start");
    }
    // what waits in a story goes with its own block only
    {
        const bully::sesave::NextRecord own{"a.txt", "passed 1 0"};
        bully::sesave::NextRecord next = own;
        check(next.take("a.txt") == "passed 1 0" && next.take("a.txt").empty(), "the block put in gets its record, once");
        next = own;
        check(next.take("b.txt").empty() && next.take("a.txt").empty(), "a load given up: the next save does not get the record, nor does a later one");
    }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed != 0;
}
