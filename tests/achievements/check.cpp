// [sa] The achievements core on a computer (src/core/achievements/client.*, sa_achievements_tables.h): made-up memory, made-up
// achievements loaded through the REAL rc_client, a fake server that answers canned JSON written here. No account, no network,
// no game data. The user name and token below are labels of the fake server's canned answer, not credentials.
// Run: python3 tools/achievements_check.py
#include "core/achievements/client.h"
#include "core/achievements/eligibility.h"
#include "game/sa_achievements_tables.h"
#include "../../games/stories/common/achievements_id.h"
#include "../../games/stories/common/stories_achievements_rules.h"

#include "rc_client.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>

using namespace gtasa::ach;

namespace
{
    int g_failed = 0, g_checks = 0;
    // dup-ok: a headless check's own assert, no shared test header
    void expect(bool ok, const char *what)
    {
        ++g_checks;
        if (!ok)
        {
            std::printf("FAIL: %s\n", what);
            ++g_failed;
        }
    }

    // ---- made-up memory ------------------------------------------------------------------------------------------------
    struct Mem
    {
        std::vector<uint8_t> ram, scratch;
        explicit Mem(uint32_t ramBytes = 0x02000000u) : ram(ramBytes, 0), scratch(kRaScratchBytes, 0) {}
        GuestMemory view() const { return {ram.data(), uint32_t(ram.size()), scratch.data(), uint32_t(scratch.size())}; }
        void w8(uint32_t a, uint8_t v) { ram[a] = v; }
        void w32(uint32_t a, uint32_t v) { std::memcpy(&ram[a], &v, 4); }
        uint32_t reads = 0;
    };

    // ---- the fake server: canned JSON ----------------------------------------------------------------------------------
    struct Ach
    {
        uint32_t id;
        std::string title, memaddr;
        uint32_t points = 5;
    };
    std::string field(const std::string &post, const char *key)
    {
        const std::string k = std::string(key) + "=";
        size_t p = post.find(k);
        if (p != 0 && p != std::string::npos && post[p - 1] != '&')
            p = post.find("&" + k) == std::string::npos ? std::string::npos : post.find("&" + k) + 1;
        if (p == std::string::npos)
            return "";
        const size_t b = p + k.size(), e = post.find('&', b);
        return post.substr(b, e == std::string::npos ? std::string::npos : e - b);
    }

    class FakeServer : public Server
    {
    public:
        std::vector<Ach> set;
        std::vector<Request> requests;
        std::map<std::string, int> counts;   // by r=
        int awardStatus = 200;               // kRetryableClientError: a lost connection
        std::string awardBody = "{\"Success\":true,\"Score\":5,\"SoftcoreScore\":5,\"AchievementID\":0,\"AchievementsRemaining\":0}";
        bool loginOk = true;

        void call(const Request &q, std::function<void(const Response &)> done) override
        {
            requests.push_back(q);
            const std::string r = field(q.postData, "r");
            ++counts[r];
            Response resp;
            resp.httpStatus = 200;
            if (r == "login2")
                resp.body = loginOk ? "{\"Success\":true,\"User\":\"FakeUser\",\"Token\":\"FakeToken\",\"Score\":0,\"SoftcoreScore\":0,\"Messages\":0}"
                                    : "{\"Success\":false,\"Error\":\"Invalid User/Password combination.\",\"Code\":\"invalid_credentials\"}";
            else if (r == "gameid")
                resp.body = "{\"Success\":true,\"GameID\":4242}";
            else if (r == "achievementsets")
                resp.body = setJson();
            else if (r == "startsession")
                resp.body = "{\"Success\":true,\"Unlocks\":[],\"HardcoreUnlocks\":[],\"ServerNow\":1700000000}";
            else if (r == "awardachievement")
            {
                resp.httpStatus = awardStatus;
                resp.body = awardBody;
            }
            else if (r == "ping")
                resp.body = "{\"Success\":true}";
            else
                resp.body = "{\"Success\":false,\"Error\":\"unknown request\"}";
            done(resp);
        }
        std::string setJson() const
        {
            std::string a;
            for (const Ach &x : set)
            {
                if (!a.empty())
                    a += ",";
                a += "{\"ID\":" + std::to_string(x.id) + ",\"Title\":\"" + x.title + "\",\"Description\":\"made up " + x.title +
                     "\",\"Flags\":3,\"Points\":" + std::to_string(x.points) + ",\"MemAddr\":\"" + x.memaddr +
                     "\",\"Author\":\"nobody\",\"BadgeName\":\"00001\",\"Created\":1,\"Modified\":1,\"Type\":\"\",\"Rarity\":50.0,\"RarityHardcore\":10.0}";
            }
            return "{\"Success\":true,\"GameId\":4242,\"Title\":\"Made Up Game\",\"ConsoleId\":21,\"ImageIconUrl\":\"http://fake.invalid/i/1.png\","
                   "\"RichPresenceGameId\":4242,\"RichPresencePatch\":\"\",\"Sets\":[{\"AchievementSetId\":1,\"GameId\":4242,\"Title\":\"Made Up Game\","
                   "\"Type\":\"core\",\"ImageIconUrl\":\"http://fake.invalid/i/1.png\",\"Achievements\":[" +
                   a + "],\"Leaderboards\":[]}]}";
        }
    };

    struct Events : Listener
    {
        std::vector<UnlockEvent> unlocks;
        std::vector<SetLoadedEvent> loaded;
        std::vector<ServerErrorEvent> errors;
        int disconnected = 0, reconnected = 0, progress = 0, challenge = 0;
        void onUnlock(const UnlockEvent &e) override { unlocks.push_back(e); }
        void onSetLoaded(const SetLoadedEvent &e) override { loaded.push_back(e); }
        void onServerError(const ServerErrorEvent &e) override { errors.push_back(e); }
        void onProgress(const ProgressEvent &) override { ++progress; }
        void onChallenge(const ChallengeEvent &) override { ++challenge; }
        void onDisconnected() override { ++disconnected; }
        void onReconnected() override { ++reconnected; }
    };

    // a Core over `mem` with the fake server, logged in, game loaded, activated by one frame
    struct Rig
    {
        Mem mem;
        FakeServer server;
        Events events;
        SessionLock lock;
        int64_t clock = 0;
        std::unique_ptr<Core> core;
        explicit Rig(std::vector<Ach> set, std::vector<MovedRange> ranges = {}, uint32_t ramBytes = 0x02000000u, bool processLock = false) : mem(ramBytes)
        {
            server.set = std::move(set);
            Config c;
            c.memory = MemoryMap([this] { return mem.view(); }, std::move(ranges));
            c.server = &server;
            c.listener = &events;
            c.lock = processLock ? nullptr : &lock; // nullptr: the process's own lock (what the game uses)
            c.userAgent = buildUserAgent("9.9.9", "Test OS 1.2");
            c.clockMs = [this] { return clock; };
            core.reset(new Core(std::move(c)));
        }
        bool open()
        {
            int login = -99, load = -99;
            core->loginWithToken("FakeUser", "FakeToken", [&](int r, const std::string &) { login = r; });
            core->loadGame("00000000000000000000000000000000", [&](int r, const std::string &) { load = r; });
            frames(3); // the game's addresses are checked and the set activated inside a frame; the first evaluation primes the triggers
            return login == 0 && load == 0 && core->gameLoaded();
        }
        void frames(int n = 3)
        {
            for (int i = 0; i < n; ++i)
                core->frame(false);
        }

    };

    uint32_t readN(const MemoryMap &m, uint32_t a, uint32_t n, uint8_t *buf)
    {
        return m.read(a, buf, n);
    }

    // ---- the checks ----------------------------------------------------------------------------------------------------------

    void userAgentAndOffline()
    {
        expect(buildUserAgent("0.1.1", "macOS 15.6") == "GTASARecompiled/0.1.1 (macOS 15.6)", "user agent format");
        expect(buildUserAgent(" 1.0\n", "Windows (11)") == "GTASARecompiled/1.0 (Windows 11)", "user agent drops control characters and brackets");
        expect(buildUserAgent("", "") == "GTASARecompiled/unknown (unknown)", "user agent without parts");

        // only implementation of the server interface in the game of this stage: offline
        Mem mem;
        SessionLock lock;
        Config c;
        c.memory = MemoryMap([&] { return mem.view(); });
        c.lock = &lock; // no server: the built-in offline one
        Core core(std::move(c));
        int result = 0;
        std::string msg;
        core.loginWithToken("FakeUser", "FakeToken", [&](int r, const std::string &m) { result = r; msg = m; });
        expect(result != 0, "the offline server fails a sign-in");
        expect(!core.userLoggedIn(), "offline: nobody signed in");
        OfflineServer off;
        Response got;
        off.call(Request{}, [&](const Response &r) { got = r; });
        expect(got.body == "offline" && got.httpStatus == kRetryableClientError, "OfflineServer answers offline");
    }

    void requestsCarryTheUserAgent()
    {
        Rig rig({{101, "T", "0xH000100=7"}});
        expect(rig.open(), "set loads over the fake server");
        bool all = !rig.server.requests.empty();
        for (const Request &q : rig.server.requests)
            all = all && q.userAgent.rfind("GTASARecompiled/9.9.9 (Test OS 1.2) rcheevos/", 0) == 0;
        expect(all, "every request carries our User-Agent then rcheevos' clause");
        expect(rig.core->userAgent() == "GTASARecompiled/9.9.9 (Test OS 1.2)", "userAgent() is the one we built");
        expect(rig.events.loaded.size() == 1 && rig.events.loaded[0].achievements == 1 && rig.events.loaded[0].unlocked == 0 &&
                   rig.events.loaded[0].gameId == 4242 && rig.events.loaded[0].title == "Made Up Game" && rig.events.loaded[0].points == 5,
               "set-loaded event: id, title, counts");
    }

    void hardcoreStaysOff()
    {
        Rig rig({{101, "T", "0xH000100=7"}});
        expect(!rig.core->hardcoreEnabled() && rc_client_get_hardcore_enabled(rig.core->client()) == 0, "hardcore is off at creation");
        expect(rig.open(), "open");
        expect(!rig.core->hardcoreEnabled(), "hardcore off after login and load");
        rig.mem.w8(0x100, 7);
        rig.frames();
        expect(!rig.core->hardcoreEnabled() && rig.events.unlocks.size() == 1, "hardcore off after an unlock");
        // the unlock goes out as a casual one: h=0
        bool casual = false;
        for (const Request &q : rig.server.requests)
            if (field(q.postData, "r") == "awardachievement")
                casual = field(q.postData, "h") == "0" && field(q.postData, "a") == "101";
        expect(casual, "the award request is casual (h=0) for achievement 101");
        // even if something turned it on behind our back, the next frame turns it off again
        rc_client_set_hardcore_enabled(rig.core->client(), 1);
        rig.core->frame(false);
        expect(!rig.core->hardcoreEnabled(), "a frame puts hardcore back off");
    }

    void unlockInEeRam()
    {
        Rig rig({{101, "Money", "0xX000100>=1000"}, {102, "Never", "0xH000200=9"}});
        expect(rig.open(), "open");
        rig.frames();
        expect(rig.events.unlocks.empty(), "nothing unlocked at the start");
        rig.mem.w32(0x100, 2500);
        rig.frames();
        expect(rig.events.unlocks.size() == 1 && rig.events.unlocks[0].id == 101 && rig.events.unlocks[0].title == "Money" &&
                   rig.events.unlocks[0].points == 5,
               "a 32-bit trigger in EE RAM unlocks, with its fields");
        expect(rig.server.counts["awardachievement"] == 1, "exactly one award request");
        rig.frames(10);
        expect(rig.events.unlocks.size() == 1, "it does not unlock twice");
        expect(rig.core->stats().doFrames > 0 && rig.core->stats().idles == 0, "frames ran do_frame, not idle");
    }

    void unlockInScratchpad()
    {
        Rig rig({{201, "Scratch", "0xH02000010=5"}});
        expect(rig.open(), "open");
        rig.mem.ram[0x10] = 5; // the same offset in EE RAM must not count
        rig.frames();
        expect(rig.events.unlocks.empty(), "RA 0x02000010 is not EE RAM 0x10");
        rig.mem.scratch[0x10] = 5;
        rig.frames();
        expect(rig.events.unlocks.size() == 1 && rig.events.unlocks[0].id == 201, "a trigger in the scratchpad (RA 0x02000010) unlocks");
    }

    void unlockAcrossAMovedTable()
    {
        // a made-up table: RA 0x00700000..0x007000FF now lives at 0x03000000 (above 32 MB)
        const uint32_t kNew = 0x03000000u;
        Rig rig({{301, "Moved", "0xX00700004=12345"}}, {{0x00700000u, 0x100u, kNew, "made-up"}}, 0x04000000u);
        expect(rig.open(), "open (the address is valid: it resolves into the moved table)");
        rig.mem.w32(0x00700004u, 12345); // the stale old place
        rig.frames();
        expect(rig.events.unlocks.empty(), "the stale old table is not read");
        rig.mem.w32(kNew + 4, 12345);
        rig.frames();
        expect(rig.events.unlocks.size() == 1 && rig.events.unlocks[0].id == 301, "a trigger on an original table address reads the moved table");
    }

    void realTablesTranslate()
    {
        const TableConfig cfg = TableConfig::relocatedDefaults();
        const std::vector<MovedRange> ranges = movedRanges(cfg);
        expect(!ranges.empty(), "the default relocation has moved ranges");
        bool sorted = true, noOverlap = true;
        const MemoryMap sortedMap(nullptr, ranges);
        expect(sortedMap.ranges().size() == ranges.size(), "the map drops no range as an overlap");
        const std::vector<MovedRange> &sr = sortedMap.ranges();
        for (size_t i = 1; i < sr.size(); ++i)
        {
            sorted = sorted && sr[i - 1].from <= sr[i].from;
            const bool ok = uint64_t(sr[i - 1].from) + sr[i - 1].length <= sr[i].from;
            if (!ok)
                std::printf("  overlap: %s 0x%x+0x%x vs %s 0x%x\n", sr[i - 1].name, sr[i - 1].from, sr[i - 1].length, sr[i].name, sr[i].from);
            noOverlap = noOverlap && ok;
        }
        expect(sorted && noOverlap, "the original table ranges do not overlap");
        for (const MovedRange &r : ranges)
            expect(uint64_t(r.to) + r.length <= 0x10000000ull, r.name);

        Mem mem(0x0A100000u);
        MemoryMap map([&] { return mem.view(); }, ranges);
        uint8_t b[4] = {};
        // car generators: element 5, field +4
        mem.w32(cfg.cargen + 5 * 0x20 + 4, 0xCAFE0001u);
        expect(readN(map, 0x007BC770u + 5 * 0x20 + 4, 4, b) == 4 && *reinterpret_cast<uint32_t *>(b) == 0xCAFE0001u, "car generator element moved: read at the new table");
        // model info pointers, id 7000
        mem.w32(cfg.modelPtrs + 7000 * 4, 0x00ABCDEFu);
        expect(readN(map, 0x007A8780u + 7000 * 4, 4, b) == 4 && *reinterpret_cast<uint32_t *>(b) == 0x00ABCDEFu, "model info pointer of id 7000 moved");
        // streaming info: id 100 (model kind: no shift) and a TXD id (kind shift)
        mem.w32(cfg.stream + 100 * 12 + 4, 0x11110000u);
        expect(readN(map, 0x007C3C70u + 100 * 12 + 4, 4, b) == 4 && *reinterpret_cast<uint32_t *>(b) == 0x11110000u, "streaming info, model id 100");
        const uint32_t txdOld = 0x3AE8u + 10, txdNew = txdOld + cfg.idExtra;
        mem.w32(cfg.stream + txdNew * 12 + 4, 0x22220000u);
        expect(readN(map, 0x007C3C70u + txdOld * 12 + 4, 4, b) == 4 && *reinterpret_cast<uint32_t *>(b) == 0x22220000u, "streaming info, the old TXD id reads the shifted entry");
        // ped groups (same stride, 64 groups now)
        mem.w32(cfg.pedgrp + 3 * 42, 0x33330000u);
        expect(readN(map, 0x006A1690u + 3 * 42, 4, b) == 4 && *reinterpret_cast<uint32_t *>(b) == 0x33330000u, "ped group 3 moved");
        // the scratchpad LOD list: RA 0x02000018 + 3 * 8 -> guest RAM
        mem.w32(cfg.scratchlod + 3 * 8, 0x44440000u);
        mem.scratch[0x18 + 24] = 0x77;
        expect(readN(map, 0x02000018u + 3 * 8, 4, b) == 4 && *reinterpret_cast<uint32_t *>(b) == 0x44440000u, "the scratchpad LOD list reads the moved copy");
        expect(readN(map, 0x02000000u, 4, b) == 4, "the rest of the scratchpad is read in place");
        // car groups are NOT translated (stride 46 -> 128): the PS2 address is read in place
        bool carGroupsListed = false;
        for (const MovedRange &r : ranges)
            carGroupsListed = carGroupsListed || std::strcmp(r.name, "car-groups") == 0;
        expect(!carGroupsListed, "car groups (changed stride) are not translated");
        for (const TableRow &row : tableRows(cfg))
            expect(row.translatable == (std::strcmp(row.name, "car-groups") != 0), row.name);
        // unrelocated build: no ranges at all, so nothing is read from anywhere else
        TableConfig same = TableConfig::fromBuild();
        (void)same;
        // a read across the end of a moved range: 2 bytes from the moved table, 2 from the next original byte
        const uint32_t from = 0x007BC770u + 400 * 0x20; // first byte after the original car generator array
        mem.ram[from] = 0xA1;
        mem.ram[from + 1] = 0xA2;
        mem.ram[cfg.cargen + 400 * 0x20 - 2] = 0x01;
        mem.ram[cfg.cargen + 400 * 0x20 - 1] = 0x02;
        expect(readN(map, from - 2, 4, b) == 4 && b[0] == 1 && b[1] == 2 && b[2] == 0xA1 && b[3] == 0xA2, "a read across the end of a moved table joins both places");
    }

    void readsPastTheEndAndOddSizes()
    {
        Mem mem(0x02000000u);
        mem.ram[0x01FFFFFFu] = 0x5A;
        mem.ram[0x100] = 1, mem.ram[0x101] = 2, mem.ram[0x102] = 3, mem.ram[0x103] = 4, mem.ram[0x104] = 5;
        MemoryMap map([&] { return mem.view(); });
        uint8_t b[0x10002] = {};
        expect(readN(map, 0x01FFFFFFu, 1, b) == 1 && b[0] == 0x5A, "the last RAM byte reads");
        expect(readN(map, 0x01FFFFFFu, 2, b) == 0, "RAM into the gap (read past the end) reads nothing");
        expect(readN(map, 0x01FFFFFEu, 4, b) == 0, "a 4-byte read across the end of EE RAM reads nothing");
        expect(readN(map, 0x02000000u - 2u, 4, b) == 0, "RAM into scratchpad is not one memory");
        expect(readN(map, 0x02003FFFu, 1, b) == 1, "the last scratchpad byte reads");
        expect(readN(map, 0x02003FFFu, 2, b) == 0, "past the scratchpad reads nothing");
        expect(readN(map, 0x02004000u, 1, b) == 0, "above the scratchpad reads nothing");
        expect(readN(map, 0xFFFFFFFFu, 4, b) == 0, "address wrap reads nothing");
        expect(readN(map, 0x70000000u, 4, b) == 0, "the EE's own scratchpad address is not an RA address");
        expect(readN(map, 0x100, 0, b) == 0, "zero bytes reads nothing");
        expect(readN(map, 0x101, 3, b) == 3 && b[0] == 2 && b[1] == 3 && b[2] == 4, "3 bytes at an odd address");
        expect(readN(map, 0x101, 4, b) == 4 && b[3] == 5, "4 bytes unaligned");
        expect(readN(map, 0x0, 0x10000, b) == 0x10000, "64 KB in one read");
        expect(readN(map, 0x0, 0x10001, b) == 0, "more than 64 KB is refused");
        expect(map.read(0x100, nullptr, 4) == 0, "no buffer");
        // memory smaller than the 32 MB the regions name: the part that is not there is unreadable, not an error
        Mem small(0x00200000u);
        MemoryMap m2([&] { return small.view(); });
        expect(readN(m2, 0x001FFFFCu, 4, b) == 4 && readN(m2, 0x001FFFFEu, 4, b) == 0 && readN(m2, 0x00300000u, 1, b) == 0, "RAM smaller than 32 MB");
        MemoryMap none; // no provider at all
        expect(readN(none, 0x100, 4, b) == 0, "no memory behind the map");

        // an achievement that reads past the end: its address is checked at load and the achievement is unsupported (never fires)
        Rig rig({{401, "Past", "0xH01FFFFFF=1_0xH00000100=0"}, {402, "Fine", "0xH000100=3"}}, {}, 0x01000000u);
        expect(rig.open(), "set with an unreadable address still loads");
        rig.mem.w8(0x100, 3);
        rig.frames();
        bool fine = false, past = false;
        for (const UnlockEvent &u : rig.events.unlocks)
            (u.id == 402 ? fine : past) = true;
        expect(fine && !past, "the achievement past the end of the memory never fires; the other one does");
        expect(rig.core->stats().readsFailed > 0, "the failed read was counted");
    }

    void lockStopsUnlocks()
    {
        Rig rig({{501, "A", "0xH000100=1"}, {502, "B", "0xH000101=1"}});
        expect(rig.open(), "open");
        expect(!rig.lock.locked() && rig.lock.reason().empty(), "not locked at the start");
        rig.frames();
        const uint64_t doFramesBefore = rig.core->stats().doFrames;
        rig.lock.cheatUsed("trainer: money");
        rig.lock.cheatUsed("second");
        expect(rig.lock.locked() && rig.lock.reason() == "trainer: money" && rig.lock.calls() == 2, "locked; the first reason is kept; calls counted");
        rig.mem.w8(0x100, 1);
        rig.frames(5);
        expect(rig.events.unlocks.empty() && rig.server.counts["awardachievement"] == 0, "after cheatUsed: nothing is unlocked and nothing is sent");
        expect(rig.core->stats().lockedFrames == 5 && rig.core->stats().doFrames == doFramesBefore, "locked frames do not run do_frame");
        // loading a save (unload + load the set again) does not lift it
        rig.core->unloadGame();
        int load = -9;
        rig.core->loadGame("00000000000000000000000000000000", [&](int r, const std::string &) { load = r; });
        rig.clock += 2000; // while locked a frame only runs idle (about once a second); idle finishes the load
        rig.core->frame(false);
        expect(load == 0 && rig.core->gameLoaded() && rig.lock.locked(), "a reload loads the set again and does not lift the lock");
        rig.mem.w8(0x101, 1);
        rig.frames(5);
        expect(rig.events.unlocks.empty() && rig.server.counts["awardachievement"] == 0, "still nothing after the reload");
    }

    void casualEligibilityAndLocalReset()
    {
        Rig rig({{701, "Casual", "0xH000100=1"}});
        rig.lock.setStrict(false);
        bool notified = false;
        rig.lock.setObserver([&](const std::string &) { notified = true; });
        expect(rig.open(), "casual: open");
        rig.frames();
        rig.lock.cheatUsed("a gameplay mod");
        rig.mem.w8(0x100, 1);
        rig.frames();
        expect(!rig.lock.locked() && rig.lock.reason() == "a gameplay mod" && !notified, "casual retains the reason without blocking or warning");
        expect(rig.events.unlocks.size() == 1 && rig.server.counts["awardachievement"] == 1, "casual evaluates and sends the real trigger to the fake server");

        namespace fs = std::filesystem;
        const fs::path dir = fs::temp_directory_path() / ("ach-eligibility-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::error_code ec;
        expect(!core::ach::strictEligibility(dir), "local eligibility defaults to casual");
        expect(core::ach::saveStrictEligibility(dir, true) && core::ach::strictEligibility(dir), "strict preference persists");
        fs::create_directories(dir / "catalog", ec);
        std::ofstream(dir / "journal.dat") << "pending";
        std::ofstream(dir / "catalog" / "unlocks.json") << "cached";
        std::ofstream(dir / "settings.ini") << "user=fake";
        fs::path backup;
        std::string error;
        expect(core::ach::backupAndClearProgress(dir, backup, error), "local reset makes a backup");
        expect(fs::exists(backup / "journal.dat") && fs::exists(backup / "catalog" / "unlocks.json") &&
               !fs::exists(dir / "journal.dat") && !fs::exists(dir / "catalog" / "unlocks.json"), "only backed-up progress is cleared");
        expect(fs::exists(dir / "settings.ini") && core::ach::strictEligibility(dir), "account settings and eligibility survive reset");
        fs::remove_all(dir, ec);
    }

    void lockRefusesAnAwardThatSlippedThrough()
    {
        // the lock comes in the middle of a frame: rc_client has already decided the unlock. Not shown, and the request never reaches the server.
        Rig rig({{601, "Slip", "0xH000100=1"}});
        expect(rig.open(), "open");
        rig.frames();
        rig.mem.w8(0x100, 1);
        rig.lock.cheatUsed("test: mid-frame");
        rc_client_do_frame(rig.core->client()); // not through Core::frame (which would skip the processing)
        rig.core->pump();
        expect(rig.events.unlocks.empty(), "an unlock that slipped through is not shown");
        expect(rig.server.counts["awardachievement"] == 0 && rig.core->stats().droppedUnlocks >= 1, "and its award request is refused before the server interface");
    }

    void processGlobalLock()
    {
        SessionLock &g = sessionLock();
        g.resetForTest();
        std::string seen;
        g.setObserver([&](const std::string &r) { seen = r; });
        expect(!g.locked(), "the process lock starts open");
        lockSession("first");
        lockSession("second");
        expect(g.locked() && g.reason() == "first" && seen == "first", "cheatUsed() locks the process; the observer hears the first reason once");
        g.resetForTest();
    }

    void offDoesNothing()
    {
        expect(running() == nullptr, "off by default: no Core");
        onVBlank(1);
        onVBlank(2);
        expect(running() == nullptr, "off: a VBlank creates nothing");
        // a Core exists only after enable(); disable() takes it away again and the frame call is a no-op
        Mem mem;
        uint32_t reads = 0;
        Config c;
        c.memory = MemoryMap([&] { ++reads; return mem.view(); });
        Core *core = enable(std::move(c));
        expect(core && running() == core && enable(Config{}) == core, "enable() creates the one Core");
        onVBlank(1);
        expect(core->stats().doFrames == 1, "on: a VBlank runs do_frame");
        disable();
        const uint32_t before = reads;
        onVBlank(2);
        expect(running() == nullptr && reads == before, "after disable(): no Core, no reads, nothing processed");
    }

    void haltedUsesIdle()
    {
        Rig rig({{701, "P", "0xH000100=1"}});
        expect(rig.open(), "open");
        const uint64_t doFrames = rig.core->stats().doFrames;
        rig.mem.w8(0x100, 1);
        for (int i = 0; i < 100; ++i) // 100 frames of a halted game within one fake second
        {
            rig.clock += 9;
            rig.core->frame(true);
        }
        expect(rig.core->stats().doFrames == doFrames, "halted: no rc_client_do_frame");
        expect(rig.events.unlocks.empty(), "halted: nothing is evaluated");
        const uint64_t idles = rig.core->stats().idles;
        expect(idles >= 1 && idles <= 2, "halted: idle at most about once a second");
        rig.clock += 5000;
        rig.core->frame(true);
        expect(rig.core->stats().idles == idles + 1, "halted: idle again after the interval");
        rig.core->frame(false);
        rig.core->frame(false);
        expect(rig.events.unlocks.size() == 1, "running again: the unlock comes");
    }

    // ---- the frame rule (docs/ACHIEVEMENTS.md "Frames") ----------------------------------------------------------------------
    // A save load as RetroAchievements sets see it: a guard byte "in game" (0x300: 1 while playing, 0 while loading), a money
    // value (0x100) that jumps from 0 to 5000 at some frame of the loading screen. The set's condition is the way real sets write
    // it: in game, money >= 1000 now, money < 1000 a frame ago.
    const char *kRichSet = "0xH000300=1_0xX000100>=1000_d0xX000100<1000";

    void everyFrameIsEvaluated()
    {
        // 1. the emulator's way: one evaluation per VBlank in every state, loading frames included
        {
            Rig rig({{901, "Rich", kRichSet}});
            expect(rig.open(), "open");
            uint64_t tick = 100;
            rig.mem.w8(0x300, 1);
            for (int i = 0; i < 20; ++i) // play
                rig.core->vblank(tick++);
            rig.mem.w8(0x300, 0); // the loading screen begins
            for (int i = 0; i < 10; ++i)
                rig.core->vblank(tick++);
            rig.mem.w32(0x100, 5000); // the save is written into memory while the screen is still up
            for (int i = 0; i < 10; ++i)
                rig.core->vblank(tick++);
            rig.mem.w8(0x300, 1); // play again
            for (int i = 0; i < 20; ++i)
                rig.core->vblank(tick++);
            expect(rig.events.unlocks.empty(), "a loaded save with a money jump does not unlock when every frame (loading too) is evaluated");
            expect(rig.core->stats().doFrames >= 60, "every VBlank was one do_frame, loading included");
            // and the real thing still unlocks: money crossing 1000 during play
            rig.mem.w32(0x100, 10);
            rig.core->vblank(tick++);
            rig.core->vblank(tick++);
            rig.mem.w32(0x100, 1500);
            rig.core->vblank(tick++);
            expect(rig.events.unlocks.size() == 1 && rig.events.unlocks[0].id == 901, "the same set unlocks when the money crosses 1000 in play");
        }
        // 2. the negative control: a host that skips the frames of the loading screen (what the first game side did: it idled
        // whenever there was no player) sees the jump inside play and unlocks wrongly
        {
            Rig rig({{902, "Rich", kRichSet}});
            expect(rig.open(), "open");
            rig.mem.w8(0x300, 1);
            rig.frames(20);
            rig.mem.w8(0x300, 0);
            for (int i = 0; i < 20; ++i)
                rig.core->frame(true); // loading: skipped (idle)
            rig.mem.w32(0x100, 5000);
            rig.mem.w8(0x300, 1);
            rig.frames(5);
            expect(rig.events.unlocks.size() == 1, "negative control: skipping the loading frames DOES unlock wrongly (why they are evaluated)");
        }
    }

    void vblankCountsFrames()
    {
        Rig rig({{911, "T", "0xH000100=77"}});
        expect(rig.open(), "open");
        const uint64_t base = rig.core->stats().doFrames;
        rig.core->vblank(1000);
        expect(rig.core->stats().doFrames == base + 1, "the first VBlank is one evaluation");
        rig.core->vblank(1000);
        expect(rig.core->stats().doFrames == base + 1, "the same VBlank twice is one evaluation");
        rig.core->vblank(1001);
        rig.core->vblank(1002);
        expect(rig.core->stats().doFrames == base + 3, "two VBlanks, two evaluations");
        rig.core->vblank(1005); // a frame that covered 3 VBlanks: 3 evaluations
        expect(rig.core->stats().doFrames == base + 6, "a call that covers n VBlanks evaluates n frames");
        rig.core->vblank(5);   // the counter went backwards (the emulator restarted): one
        expect(rig.core->stats().doFrames == base + 7, "a tick that went backwards is one evaluation");
        rig.core->vblank(5 + 500);
        expect(rig.core->stats().doFrames == base + 7 + 8 && rig.core->stats().catchUpCut == 1, "a huge jump is cut to the catch-up limit");
        // 60 VBlanks a second at any display / game rate: 120 VBlanks = 120 evaluations, called one by one or in pairs
        const uint64_t b2 = rig.core->stats().doFrames;
        uint64_t t = 506; // the tick after the one above
        for (int i = 0; i < 60; ++i)
            rig.core->vblank(t++);
        t -= 1; // the last tick called
        for (int i = 0; i < 30; ++i)
        {
            t += 2;
            rig.core->vblank(t);
        }
        expect(rig.core->stats().doFrames == b2 + 120, "a 30 fps game (2 VBlanks a frame) is evaluated as often as a 60 fps one");
    }

    void hostIdleOnlyWhenHalted()
    {
        Rig rig({{921, "T", "0xH000100=1"}});
        expect(rig.open(), "open");
        const uint64_t idles0 = rig.core->stats().idles;
        uint64_t tick = 1;
        for (int i = 0; i < 40; ++i) // the game runs: frames come between the host's looks
        {
            rig.core->vblank(tick++);
            rig.clock += 100;
            rig.core->hostIdle();
        }
        expect(rig.core->stats().idles == idles0, "while frames run, the host never idles the client");
        rig.core->hostIdle();
        rig.clock += 300;
        rig.core->hostIdle();
        expect(rig.core->stats().idles == idles0, "a short pause (under the halted limit) is not a halt");
        rig.clock += 300;
        rig.core->hostIdle();
        expect(rig.core->stats().idles == idles0 + 1, "no frame for over half a second: the game is halted, the client idles");
        rig.clock += 400;
        rig.core->hostIdle();
        expect(rig.core->stats().idles == idles0 + 1, "idle again only after the interval");
        rig.clock += 700;
        rig.core->hostIdle();
        expect(rig.core->stats().idles == idles0 + 2, "idle again after the interval");
        const uint64_t doFrames = rig.core->stats().doFrames;
        rig.core->vblank(tick++);
        expect(rig.core->stats().doFrames == doFrames + 1, "the game runs again: evaluated");
        rig.clock += 5000;
        rig.core->hostIdle(); // sees a new frame: only notes it
        expect(rig.core->stats().idles == idles0 + 2, "a halt is judged from a look to the next, never from the first look after frames");
    }

    void cheatBeforeTheCoreExists()
    {
        // a cheat used before achievements were switched on: the process lock was set with no Core; a Core made later stays locked
        sessionLock().resetForTest();
        lockSession("a game cheat code");
        expect(running() == nullptr && sessionLock().locked(), "the lock works with no Core");
        Rig rig({{931, "T", "0xH000100=1"}}, {}, 0x02000000u, true);
        expect(rig.open(), "open (the set loads; the session is locked)");
        rig.mem.w8(0x100, 1);
        uint64_t tick = 1;
        for (int i = 0; i < 10; ++i)
            rig.core->vblank(tick++);
        expect(rig.events.unlocks.empty() && rig.server.counts["awardachievement"] == 0, "a Core switched on after a cheat never unlocks and never sends");
        expect(sessionLock().reason() == "a game cheat code", "the reason is the first cheat's");
        sessionLock().resetForTest();
    }

    void serverErrorsAndConnection()
    {
        // a server that refuses the award for good: the server-error event, not a crash
        Rig a({{801, "E", "0xH000100=1"}});
        a.server.awardStatus = 200;
        a.server.awardBody = "{\"Success\":false,\"Error\":\"made-up refusal\",\"Code\":\"invalid_credentials\"}";
        expect(a.open(), "open");
        a.mem.w8(0x100, 1);
        a.frames();
        expect(!a.events.errors.empty() && a.events.errors[0].message.find("made-up refusal") != std::string::npos && a.events.errors[0].api == "award_achievement",
               "a refused award reaches the listener as a server error");
        // a lost connection: the unlock is kept and the listener hears "disconnected"
        Rig b({{802, "D", "0xH000100=1"}});
        b.server.awardStatus = kRetryableClientError;
        b.server.awardBody = "";
        expect(b.open(), "open");
        b.mem.w8(0x100, 1);
        b.frames();
        expect(b.events.unlocks.size() == 1 && b.events.disconnected >= 1, "a lost connection: the unlock is shown and 'disconnected' is reported");
    }

    void destroyedCoreIgnoresLateAnswers()
    {
        // the server holds an answer and delivers it after the Core is gone: nothing happens (no crash)
        struct Late : Server
        {
            std::function<void(const Response &)> held;
            void call(const Request &, std::function<void(const Response &)> done) override { held = std::move(done); }
        } late;
        Mem mem;
        SessionLock lock;
        {
            Config c;
            c.memory = MemoryMap([&] { return mem.view(); });
            c.server = &late;
            c.lock = &lock;
            Core core(std::move(c));
            core.loginWithToken("FakeUser", "FakeToken", nullptr);
            expect(static_cast<bool>(late.held), "the request reached the server interface");
        }
        Response r;
        r.httpStatus = 200;
        r.body = "{\"Success\":true,\"User\":\"FakeUser\",\"Token\":\"FakeToken\"}";
        late.held(r);
        expect(true, "a late answer after destruction is ignored");
    }

    // Liberty City Stories and Vice City Stories (games/stories/common): the discs' names, the rule table, the memory's end, the games' own codes
    void bothStoriesCities()
    {
        namespace st = stories::ach;
        const auto hashLike = [](const char *h) { return std::strlen(h) == 32 && std::strspn(h, "0123456789abcdef") == 32; };
        expect(hashLike(stories::kLibertyAchievements.hash) && hashLike(stories::kViceAchievements.hash), "each city has a hash as RetroAchievements writes it");
        expect(std::strcmp(stories::kLibertyAchievements.hash, stories::kViceAchievements.hash) != 0 &&
                   std::strcmp(stories::kLibertyAchievements.product, stories::kViceAchievements.product) != 0,
               "the cities are two games there, each with its own name and sign-in");
        std::vector<std::string> ids;
        bool rowsRight = true;
        for (const auto &r : st::kRules)
        {
            rowsRight = rowsRight && (r.counts == (*r.reason != 0)) && *r.what && std::find(ids.begin(), ids.end(), r.id) == ids.end();
            ids.push_back(r.id);
        }
        expect(rowsRight, "every row has its own id, and a reason exactly when it counts");
        for (const char *id : {"trainer-action", "trainer-switch", "button-cheat", "mod-gameplay-data", "multiplayer", "both-cities", "swimming", "driveby-rate"})
            expect(core::ach::rules::reasonOf(st::kRuleTable, id) != nullptr, "what changes the game counts");
        for (const char *id : {"free-camera", "save-anywhere", "visual-mods", "frame-rate", "display", "no-such-row"})
            expect(core::ach::rules::reasonOf(st::kRuleTable, id) == nullptr, "what does not change it does not");
        expect(st::onlyPresentation("ENGLISH.GXT") && st::onlyPresentation("cdrom0:\\MODELS\\hud.xtx;1") && !st::onlyPresentation("DATA/MAIN.SCM") &&
                   !st::onlyPresentation("GAME.DTZ") && !st::onlyPresentation("NONAME") && !st::onlyPresentation("X.GX"),
               "a replaced text or picture is no cheat, a replaced script is one");

        // a made-up code, written as the games write theirs: each letter raised by its place's number
        std::string ram(64, '\0');
        const std::string typed = "ABCDEFGH";
        for (size_t i = 0; i < typed.size(); ++i)
        {
            ram[i] = typed[i];
            ram[32 + i] = static_cast<char>(typed[i] + st::kCheatOffsets[i]);
        }
        const auto read = [&ram](uint32_t a) { return static_cast<uint8_t>(ram.at(a)); };
        expect(st::cheatCodeMatches(read, 0, 32), "a typed code is seen");
        ram[7] = 'X';
        expect(!st::cheatCodeMatches(read, 0, 32), "one wrong button: no code");
        expect(!st::cheatCodeMatches(read, 0, 60), "an empty code is none");

        // the cities' 32 MB: the last word of the memory is read, and no byte past it
        Rig rig({{951, "S", "0xX1fffffc=42"}}, {}, 32u << 20);
        expect(rig.open(), "open");
        rig.mem.w32(0x01FFFFFCu, 42);
        rig.frames();
        expect(rig.events.unlocks.size() == 1 && rig.events.unlocks[0].id == 951, "a trigger on the last word of 32 MB unlocks");
    }
}

int main()
{
    userAgentAndOffline();
    requestsCarryTheUserAgent();
    hardcoreStaysOff();
    unlockInEeRam();
    unlockInScratchpad();
    unlockAcrossAMovedTable();
    realTablesTranslate();
    readsPastTheEndAndOddSizes();
    lockStopsUnlocks();
    casualEligibilityAndLocalReset();
    lockRefusesAnAwardThatSlippedThrough();
    processGlobalLock();
    offDoesNothing();
    haltedUsesIdle();
    everyFrameIsEvaluated();
    vblankCountsFrames();
    hostIdleOnlyWhenHalted();
    cheatBeforeTheCoreExists();
    serverErrorsAndConnection();
    destroyedCoreIgnoresLateAnswers();
    bothStoriesCities();
    std::printf("achievements: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
