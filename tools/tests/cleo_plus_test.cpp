// [sa] Unit test of the CLEO+ commands (src/game/sa_cleo_plus.cpp) over a fake Env: no game, no disc.
// Built and run by tools/cleo_plus_check.py.
#include "game/sa_addr.h"
#include "game/sa_cleo_holds.h"
#include "game/sa_cleo_plus.h"
#include "game/sa_cleo_render.h"
#include "game/sa_cleo_urbanize.h"
#include "game/sa_keygen.h"
#include "game/sa_wideids.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>

using namespace gtasa::cleo::plus;
namespace fs = std::filesystem;

// the things on bones need the game's memory: the test leaves them out (the render commands answer as if they were switched off)
namespace gtasa::cleo::render
{
    bool renderOn() { return false; } // dup-ok: the test has no game memory to draw in
    void stageRender(const Spec &) {} // dup-ok: the test has no game memory to draw in
    bool isRenderObject(uint32_t) { return false; } // dup-ok: the test has no game memory to draw in
    void dropRender(uint32_t) {} // dup-ok: the test has no game memory to draw in
    void setObjectVisible(uint32_t, bool) {} // dup-ok: the test has no game memory to draw in
    void setObjectScale(uint32_t, float, float, float) {} // dup-ok: the test has no game memory to draw in
    void forgetRender() {} // dup-ok: the test has no game memory to draw in
}

namespace
{
    int g_fails = 0, g_checks = 0;
    void check(bool ok, const char *what, const std::string &detail = {})
    {
        ++g_checks;
        std::printf("%s %s%s%s\n", ok ? "ok  " : "FAIL", what, detail.empty() ? "" : ": ", detail.c_str());
        if (!ok)
            ++g_fails;
    }
    uint32_t floatBits(float f) { uint32_t v; std::memcpy(&v, &f, 4); return v; }
    float flt(uint32_t v) { float f; std::memcpy(&f, &v, 4); return f; }

    // operands are plain values: numbers go in `in`, outputs land in `out`; texts in `txt`
    struct Fake : Env
    {
        std::vector<uint32_t> in;
        std::vector<std::string> txt;
        std::map<size_t, uint32_t> out;
        std::map<size_t, std::string> outTxt;
        std::map<uint32_t, uint32_t> mem;
        std::map<std::pair<char, uint32_t>, std::array<float, 3>> ents;
        std::vector<uint32_t> labels;
        std::map<uint32_t, std::vector<uint32_t>> tail; // offset -> SWITCH_CONTINUED operand values
        fs::path dir;
        bool condSet = false, condVal = false, down = false, pad = false;
        int64_t jumpedTo = -1;
        uint32_t nextOff = 100;
        uint64_t fr = 1;
        size_t count() const override { return in.size(); }
        bool num(size_t i, uint32_t &v) override { if (i >= in.size()) return err = "no operand", false; v = in[i]; return true; }
        bool text(size_t i, std::string &t) override { if (i >= txt.size()) return err = "no text", false; t = txt[i]; return true; }
        bool store(size_t i, uint32_t v) override { out[i] = v; return true; }
        bool storeText(size_t i, const std::string &t) override { outTxt[i] = t; return true; }
        uint32_t label(size_t i) override { return i < labels.size() ? labels[i] : 0; }
        void cond(bool r) override { condSet = true; condVal = r; }
        bool jump(uint32_t off) override { jumpedTo = off; return true; }
        uint32_t next() const override { return nextOff; }
        bool operandsAt(uint32_t off, uint16_t, std::vector<uint32_t> &vals, uint32_t &len) override
        {
            auto it = tail.find(off);
            if (it == tail.end())
                return false;
            vals = it->second;
            len = 50;
            return true;
        }
        bool resolve(const std::string &rel, bool, fs::path &o) override { if (rel.find("..") != std::string::npos) return false; o = dir / rel; return true; }
        bool keyDown(uint32_t) override { return down; }
        bool padInUse() override { return pad; }
        uint64_t frame() const override { return fr; }
        bool entityPos(char k, uint32_t h, float p[3]) override
        {
            auto it = ents.find({k, h});
            if (it == ents.end())
                return false;
            for (int i = 0; i < 3; ++i)
                p[i] = it->second[i];
            return true;
        }
        uint32_t rd32(uint32_t a) override { auto it = mem.find(a); return it == mem.end() ? 0 : it->second; }
        struct Open // [sa] 0AD5-0ADA: a file the test opened
        {
            std::fstream io;
            bool eof = false, text = true;
        };
        std::map<uint32_t, std::unique_ptr<Open>> files;
        bool file(uint32_t h, File &o) override
        {
            auto it = files.find(h);
            if (it == files.end())
                return err = "file handle not open", false;
            o = {&it->second->io, &it->second->eof, it->second->text, dir};
            return true;
        }
        bool format(const std::string &fm, size_t first, std::string &out) override // one %d at most is enough here
        {
            char b[256];
            std::snprintf(b, sizeof b, fm.c_str(), first < in.size() ? static_cast<int>(in[first]) : 0);
            out = b;
            return true;
        }
        bool resolveDir(const std::string &rel, fs::path &o) override
        {
            if (rel.find("..") != std::string::npos)
                return false;
            o = rel.empty() ? dir : dir / rel;
            return fs::is_directory(o);
        }
        void reset() { in.clear(); txt.clear(); out.clear(); outTxt.clear(); labels.clear(); condSet = false; condVal = false; jumpedTo = -1; err.clear(); }
    };

    // a game memory with one person, one object, a task, a model: the commands of sa_cleo_ext.cpp and the stand-in of sa_cleo_urbanize.cpp
    void testExt()
    {
        namespace ad = gtasa::addr;
        namespace ax = gtasa::addr::byfile::cleoext;
        struct World : Fake
        {
            std::vector<uint8_t> bytes = std::vector<uint8_t>(0x0A000000u);
            gtasa::cleo::memshim::Guest guest() override { return {bytes.data(), static_cast<uint32_t>(bytes.size())}; }
            void w(uint32_t a, uint32_t v) { std::memcpy(bytes.data() + a, &v, 4); }
        };
        auto fp = std::make_unique<World>();
        World &f = *fp;
        constexpr uint32_t kPool = 0x01000000u, kFlags = 0x01001000u, kPeds = 0x01010000u, kObjs = 0x01200000u, kPed = kPeds + 0x810u, kObj = kObjs;
        f.w(ad::kPedPoolPtr, kPool), f.w(kPool, kPeds), f.w(kPool + 4, kFlags), f.w(kPool + 8, 4);
        f.w(ad::kObjPoolPtr, kPool + 0x40), f.w(kPool + 0x40, kObjs), f.w(kPool + 0x44, kFlags + 0x10), f.w(kPool + 0x48, 2);
        std::memset(f.bytes.data() + kFlags, 0x80, 0x20);
        f.bytes[kFlags + 1] = 5; // person 0x105
        f.bytes[kFlags + 0x10] = 2; // object 0x002
        f.bytes[kPed + ax::kPedCreatedBy] = 1;
        constexpr uint32_t kStats = 0x01300000u, kBrain = 0x01301000u, kTask = 0x01302000u, kTable = 0x01303000u, kCode = 0x01304000u, kInfo = 0x01305000u;
        f.w(ax::kStatsPtr, kStats), f.w(kPed + ad::net::kPedStats, kStats + 26 * ax::kStatsBytes);
        f.w(kPed + ax::kPedIntelligence, kBrain), f.w(kBrain + ax::kTaskSlots + 4 * 3, kTask), f.w(kTask, kTable);
        f.w(kTable + ax::kTaskGetType, kCode), f.w(kCode, 0x03E00008u), f.w(kCode + 4, 0x24020191u); // jr ra; addiu v0, zero, 401
        f.w(kTable + ax::kTaskGetSub, kCode + 0x20), f.w(kCode + 0x20, 0x03E00008u);
        f.w(gtasa::wideids::kModelInfoPtrs + 4 * 1280, kInfo), f.w(kInfo + 4, gtasa::keygen::uppercaseKey("parkbench1"));
        std::memcpy(f.bytes.data() + kObj + 0x22, "\x00\x05", 2); // model 1280
        State a, b;
        b.lists = a.lists;
        b.owner = 2;
        const auto go = [&](State &st, uint16_t id, std::vector<uint32_t> in, std::vector<std::string> txt = {}) { f.reset(); f.in = std::move(in); f.txt = std::move(txt); return run(f, st, id); };

        go(a, 0x0E72, {0, 0});
        const uint32_t list = f.out[1];
        check(go(b, 0x0E74, {list, 9}) == Res::Ok && go(a, 0x0E77, {list, 0}) == Res::Ok && f.out[1] == 1, "ext: a list is shared with another script");
        a.lists->release(1);
        check(go(b, 0x0E74, {list, 9}) == Res::Fail, "ext: the lists of a script that ended are gone");

        check(go(a, 0x0E14, {0x105, 0, 10}, {"", "URBA"}) == Res::Ok && f.condVal, "ext: numbers for a person: made");
        go(a, 0x0E15, {0x105, 0, 3, 77}, {"", "urba"});
        go(b, 0x0E16, {0x105, 0, 3, 0}, {"", "URBA"});
        check(f.condVal && f.out[3] == 77, "ext: ... another script reads them");
        go(a, 0x0E16, {0x106, 0, 3, 0}, {"", "URBA"});
        check(!f.condVal, "ext: ... somebody else has none");
        go(a, 0x0EB1, {0x105, 0});
        check(f.out[1] == 26, "ext: kind of person", std::to_string(f.out[1]));
        go(a, 0x0E42, {0x105, 401});
        const bool doing = f.condVal;
        go(a, 0x0E42, {0x105, 400});
        check(doing && !f.condVal, "ext: the task's number is read from its class");
        go(a, 0x0E4C, {0x105, 0});
        const bool withoutAnims = f.condVal;
        go(a, 0x0E4C, {0x105, 3});
        check(!withoutAnims && f.condVal, "ext: a script's animation counts as a task when it is asked for");
        go(a, 0x0EA7, {0, 0, 0});
        const uint32_t at = f.out[1];
        check(f.condVal && f.out[2] == 0x105, "ext: the people one by one");
        go(a, 0x0EA7, {at, 0, 0});
        check(!f.condVal && f.out[1] == 0, "ext: ... and the end");
        go(a, 0x0E9C, {0, 0}, {"PARKBENCH1"});
        check(f.condVal && f.out[1] == 1280, "ext: a model by its name");
        check(go(a, 0x0E01, {1280, 0, 0, 0, 1, 0, 0}) == Res::Call && f.forward.id == 0x0107 && f.forward.args.size() == 4 && f.forward.out == 6, "ext: an object is made by the game's own command");
        check(go(a, 0x0E0B, {0x105}) == Res::Call && f.forward.fn == ax::kFnPedCreatedBy, "ext: a person becomes the script's");
        go(a, 0x0E27, {floatBits(0), floatBits(0), floatBits(-1), floatBits(0), 0});
        check(std::fabs(flt(f.out[4]) - 90.0f) < 0.01f, "ext: west is 90 degrees", std::to_string(flt(f.out[4])));
        go(a, 0x0E1F, {floatBits(0.5f), 0, 0, 0});
        check(std::fabs(flt(f.out[3]) - 0.25f) < 0.001f, "ext: an easing curve");
        {
            namespace zn = gtasa::addr::worldrender::quicksave;
            const uint16_t n = 3;
            std::memcpy(f.bytes.data() + zn::kZoneCount, &n, 2);
            const int16_t big[6] = {-100, -100, -100, 100, 100, 100}, small[6] = {-10, -10, -10, 10, 10, 10};
            std::memcpy(f.bytes.data() + zn::kZones + zn::kZoneSize + zn::kZoneBox, big, 12);
            std::memcpy(f.bytes.data() + zn::kZones + 2 * zn::kZoneSize + zn::kZoneBox, small, 12);
            f.bytes[zn::kZones + 2 * zn::kZoneSize + ax::kZoneInfoIndex] = 4;
            f.bytes[ax::kZoneInfo + 4 * ax::kZoneInfoBytes + 1] = 30;
            const float p[3] = {1, 2, 3};
            uint8_t v[17];
            gangStrengths(f.guest(), p, v);
            check(v[1] == 30, "ext: the gangs of the smallest zone around a point");
        }
        go(a, 0x0EF7, {static_cast<uint32_t>(-5), 1, 100, 0});
        check(f.out[3] == 1, "ext: clamp");

        // [sa] 0ABD / 0ABF
        constexpr uint32_t kVehs = 0x01400000u, kVeh = kVehs + 0xA80u;
        f.w(ad::kVehPoolPtr, kPool + 0x80), f.w(kPool + 0x80, kVehs), f.w(kPool + 0x84, kFlags + 0x20), f.w(kPool + 0x88, 2);
        f.bytes[kFlags + 0x20] = 0x80, f.bytes[kFlags + 0x21] = 3; // car 0x103
        go(a, 0x0ABD, {0x103});
        const bool quiet = f.condVal;
        f.bytes[kVeh + ax::kVehSirenByte] = static_cast<uint8_t>(ax::kVehSirenBit);
        go(a, 0x0ABD, {0x103});
        check(!quiet && f.condVal, "ext: 0ABD reads the siren flag");
        go(a, 0x0ABD, {0x203});
        check(!f.condVal, "ext: 0ABD of a car that is gone: false");
        check(go(a, 0x0ABF, {0x103, 5}) == Res::Call && f.forward.id == 0x0918 && f.forward.args == std::vector<uint32_t>{0x103, 1}, "ext: 0ABF is the game's SET_CAR_ENGINE_ON");
        check(go(a, 0x0ABF, {0x203, 1}) == Res::Ok, "ext: 0ABF of a car that is gone does nothing");

        // ---- the stand-in: made-up lists, the format of the mod's
        namespace ur = gtasa::cleo::urbanize;
        const fs::path dir = fs::temp_directory_path() / "cleo_urbanize_test", home = dir / "CLEO" / "Urbanize";
        fs::remove_all(dir);
        for (const char *d : {"LS", "OBJ", "PED", "IN", "_Models"})
            fs::create_directories(home / d);
        const auto put = [&](const fs::path &p, const std::string &s) { std::ofstream(p, std::ios::binary) << s; };
        put(home / "Urbanize.dat", "# text\nEXCLUSION\n500.0 0.0 0.0 20.0 2 # shut\nEnd\nLS\nAAAA 10.0 0.0 0.0 50.0 3 1.5\nBBBB 505.0 0.0 0.0 50.0\nEnd\nIN\nROOM 0.0 30.0 0.0 50.0 7 8\nEnd\n"
                                   "OBJ\nSEAT parkbench1 100\nEnd\nPED\nBEG 0x30000 0x8 100\nEnd\n");
        put(home / "_Models" / "_Default Peds.dat", "# words\n# 0\nVendor\nAAA\nEnd\n\n# 5\nWorker\nparkbench1\nEnd\n");
        for (const char *s : {"LS/AAAA", "LS/BBBB", "OBJ/SEAT", "PED/BEG", "IN/ROOM", "Root"})
            put(home / (std::string(s) + ".cs"), "xx");
        check(ur::isPart(home / "LS" / "AAAA.cs", dir) && !ur::isPart(home / "Root.cs", dir), "urbanize: the scripts of places wait, the root starts");
        {
            ur::Lists nl;
            ur::readLists("NODE\nCHAT1 0x0 0x8 7\nSWEEP 0x5FF15 0x41 3\nEnd\n", nl);
            check(nl.nodes.size() == 2 && nl.nodes[0].script == "CHAT1" && nl.nodes[0].all == 8 && nl.nodes[0].chance == 7 && nl.nodes[1].any == 0x5FF15 && nl.places.empty(),
                  "urbanize: the street scenes (NODE) are read, not taken for places");
            ur::Now here;
            const bool unknown = ur::nodeFits(nl.nodes[1], here), chat = ur::nodeFits(nl.nodes[0], here);
            here.zone = 0; // business
            const bool offices = ur::nodeFits(nl.nodes[1], here);
            here.rain = true;
            const bool wet = ur::nodeFits(nl.nodes[1], here);
            here.rain = false, here.zone = 6; // residential, poor
            check(chat && !unknown && offices && !wet && !ur::nodeFits(nl.nodes[1], here), "urbanize: the sweeper comes in the zones of its list, not in the rain");
        }
        ur::Director d;
        check(d.open(dir) && d.lists().places.size() == 3 && d.lists().zones.size() == 1 && d.lists().peds.at(5).size() == 1, "urbanize: the lists are read");
        ur::Now now;
        now.guest = f.guest(), now.root = 0x60000000u, now.ms = 1000;
        auto s = d.poll(now, 9);
        const auto has = [&](const char *key) { return std::find_if(s.begin(), s.end(), [&](const ur::Start &x) { return x.key == key; }); };
        check(s.size() == 3 && has("LS:0") != s.end() && has("OBJ:2") != s.end() && has("PED:261") != s.end(), "urbanize: near the place, the bench and the tramp", std::to_string(s.size()));
        check(has("LS:0")->locals.size() == 7 && flt(has("LS:0")->locals[5]) == 3.0f && flt(has("LS:0")->locals[6]) == 1.5f && has("OBJ:2")->locals[0] == 2, "urbanize: what the scripts are given");
        check(d.poll(now, 9).empty(), "urbanize: each one once");
        d.ended("LS:0", false, now.ms, 500);
        check(d.poll(now, 9).empty(), "urbanize: a place rests after a fault");
        now.ms = 2000;
        check(d.poll(now, 9).size() == 1, "urbanize: ... and comes back");
        d.ended("LS:0", false), d.done("LS:0");
        const bool waits = d.poll(now, 9).empty();
        now.camera[0] = 400.0f, d.poll(now, 9), now.camera[0] = 0;
        check(waits && d.poll(now, 9).size() == 1, "urbanize: a scene that is over comes back when the player left and returns");
        d.ended("LS:0", false);
        d.call("Ext_SetMessedPlace", {floatBits(0), floatBits(0), floatBits(10)}, now.guest, now.ms, {});
        check(d.poll(now, 9).empty(), "urbanize: a place that was shot up stays empty");
        now.area = 7;
        s = d.poll(now, 9);
        check(s.size() == 1 && s[0].locals[5] == 7 && flt(s[0].locals[6]) == 8.0f, "urbanize: a room");
        now.area = 0, now.camera[0] = 500.0f;
        check(d.poll(now, 9).empty(), "urbanize: nothing in an exclusion zone");
        const uint32_t none = static_cast<uint32_t>(-1);
        check(d.has("Ext_GetCharModel") && !d.has("ForcePedHelmet"), "urbanize: which functions there are");
        check(d.call("Ext_GetCharModel", {none, none, 0}, now.guest, 0, {}) == 7 && d.call("Ext_GetCharModelByStyleUsingIndex", {0, 5}, now.guest, 0, {}) == 1280, "urbanize: a person by style, last argument first");
        check(d.call("Ext_GetCharModelByStyleUsingIndex", {3, 5}, now.guest, 0, {}) == 1280 && d.call("Ext_GetCharModelByStyleUsingIndex", {0, 77}, now.guest, 0, {}) == static_cast<uint32_t>(-1),
              "urbanize: the index goes round in a short list, an unknown style has nobody");
        // the numbers a CPedModelInfo of the console game holds, read in the running game: person 7 (type 4, stat 16), gang member 102 (7, 4)
        f.w(gtasa::wideids::kModelInfoPtrs + 4 * 9, kInfo + 0x100), f.w(gtasa::wideids::kModelInfoPtrs + 4 * 102, kInfo + 0x200);
        f.w(kInfo + 0x124, 118), f.w(kInfo + 0x128, 4), f.w(kInfo + 0x12C, 16);
        f.w(kInfo + 0x224, 121), f.w(kInfo + 0x228, 7), f.w(kInfo + 0x22C, 4);
        check(d.call("Ext_GetCharModel", {none, none, none}, now.guest, 0, {}) == 9 && d.call("Ext_GetCharModel", {none, 4, none}, now.guest, 0, {}) == 102,
              "urbanize: anybody is an everyday person, a stat finds its person");
        check(d.call("Ext_GetObjectModelChances", {1280}, now.guest, 0, {}) == 100, "urbanize: an object's chance");
        fs::remove_all(dir);
    }

    // what a stopped script gives back (src/game/sa_cleo_holds.h)
    void testHolds()
    {
        using namespace gtasa::cleo::holds;
        constexpr uint32_t kPlayer = 1, kNone = ~0u;
        const auto ids = [](Held h) {
            std::string t;
            for (const Undo &u : h.release())
            {
                char b[16];
                std::snprintf(b, sizeof b, "%04X", u.id);
                t += (t.empty() ? "" : " ") + std::string(b);
                for (uint32_t a : u.args)
                    t += "," + std::to_string(static_cast<int32_t>(a));
            }
            return t;
        };
        const auto did = [&](Held &h, uint16_t id, std::vector<uint32_t> v, uint32_t out = kNone) { h.note(changeOf(id, v, out, kPlayer)); };
        Held h;
        did(h, 0x08D4, {0, 0, 0, 1, 1, 1, 1}, 1);
        did(h, 0x01B4, {0, 0});
        check(ids(h) == "01B4,0,1 08DA,1", "an open menu and locked controls are given back, the newest first", ids(h));
        did(h, 0x08DA, {1});
        did(h, 0x01B4, {0, 1});
        check(ids(h).empty(), "what the script gave back itself is not undone again", ids(h));
        did(h, 0x04D7, {kPlayer, 1});
        did(h, 0x04D7, {9, 1});
        check(ids(h) == "04D7,1,0", "a frozen player is freed, another ped is left as it is", ids(h));
        did(h, 0x0575, {kPlayer, 0});
        check(ids(h).empty(), "the other form of the command frees the same player", ids(h));
        did(h, 0x02A3, {1});
        did(h, 0x016A, {500, 0});
        did(h, 0x015D, {0});
        did(h, 0x015F, {0, 0, 0, 0, 0, 0});
        did(h, 0x0160, {0, 0, 0, 2});
        check(ids(h) == "02EB 015D,1065353216 016A,500,1 02A3,0", "camera (once), stopped time, faded screen, black bars", ids(h));
        did(h, 0x015A, {});
        did(h, 0x015D, {floatBits(0.5f)});
        did(h, 0x016A, {0, 1});
        did(h, 0x02A3, {0});
        check(ids(h).empty(), "restored camera, slow motion, faded in: nothing held", ids(h));
        did(h, 0x08D4, {}, kNone);
        check(ids(h).empty(), "a menu that was not made is not held", ids(h));
        did(h, 0x01B4, {0, 0});
        h.givenBack(changeOf(0x01B4, {0, 1}, kNone, kPlayer)); // another script
        check(ids(h).empty(), "controls another script gave back are not held any more", ids(h));
        // red markers and on-screen timers: the handle / the global variable the command was given
        did(h, 0x03BC, {0, 0, 0, floatBits(2.0f)}, 65539);
        did(h, 0x03BC, {0, 0, 0, floatBits(2.0f)}, 65540);
        did(h, 0x03BD, {65539});
        did(h, 0x014E, {400, 1});
        did(h, 0x04F7, {404, 0, 1});
        {
            const std::vector<Undo> u = Held(h).release();
            check(u.size() == 3 && u[0].id == 0x0151 && u[0].global && u[0].args == std::vector<uint32_t>{404} && u[1].id == 0x014F && u[1].global && !u[2].global,
                  "a counter and a timer are cleared by their variable");
        }
        check(ids(h) == "0151,404 014F,400 03BD,65540", "the marker that is left is removed", ids(h));
        did(h, 0x014F, {400});
        did(h, 0x0151, {404});
        did(h, 0x03BD, {65540});
        did(h, 0x03BC, {0, 0, 0, 0}, kNone);
        check(ids(h).empty(), "cleared and removed by the script itself: nothing held", ids(h));
        check(!about(0x00E1) && about(0x08D4), "a button test is no such command");
    }
}

// [sa] CLEO 4's text files (0AD5-0ADA), file search (0AE6-0AE8), float text (0AED), moves and folder copies (0B02 / 0B03 / 0B05)
void testFiles(Fake &f, State &st)
{
    const auto go = [&](uint16_t id, std::vector<uint32_t> in, std::vector<std::string> txt = {}) { f.reset(); f.in = std::move(in); f.txt = std::move(txt); f.txt.resize(f.in.size()); return run(f, st, id); };
    { std::ofstream(f.dir / "lines.txt", std::ios::binary) << "first line\r\nsecond\n12 3.5 car\nlast"; }
    auto &h = f.files[1] = std::make_unique<Fake::Open>();
    h->io.open(f.dir / "lines.txt", std::ios::in | std::ios::out | std::ios::binary);
    check(go(0x0AD7, {1, 0, 64}) == Res::Ok && f.condVal && f.outTxt[1] == "first line\n", "0AD7 reads one line with its end (\\r\\n reads as \\n in text mode)", f.outTxt[1]);
    check(go(0x0AD7, {1, 0, 4}) == Res::Ok && f.outTxt[1] == "sec", "0AD7 reads size - 1 characters at most");
    go(0x0AD7, {1, 0, 64});
    check(f.outTxt[1] == "ond\n", "0AD7 ... and the rest of the line next time");
    check(go(0x0ADA, {1, 0, 0, 0, 0, 0}, {"", "%d %f %s"}) == Res::Ok && f.out[2] == 3 && f.out[3] == 12 && flt(f.out[4]) == 3.5f && f.outTxt[5] == "car" && f.condVal, "0ADA scans the file from its place");
    go(0x0AD6, {1});
    const bool early = f.condVal;
    go(0x0AD7, {1, 0, 64});
    check(f.outTxt[1] == "\n", "0ADA leaves the place after what it read");
    go(0x0AD7, {1, 0, 64});
    const bool lastOk = f.condVal && f.outTxt[1] == "last";
    go(0x0AD6, {1});
    check(!early && lastOk && f.condVal, "0AD6: the end is seen after a read met it (as feof)");
    check(go(0x0AD7, {1, 0, 64}) == Res::Ok && !f.condVal, "0AD7 at the end: false");
    check(go(0x0AD5, {1, 6, 0}) == Res::Ok && f.condVal && go(0x0AD6, {1}) == Res::Ok && !f.condVal, "0AD5 moves the place and clears the end");
    go(0x0AD7, {1, 0, 64});
    check(f.outTxt[1] == "line\n", "0AD5 from the start");
    check(go(0x0AD5, {1, static_cast<uint32_t>(-4), 2}) == Res::Ok && f.condVal && go(0x0AD7, {1, 0, 64}) == Res::Ok && f.outTxt[1] == "last", "0AD5 from the end");
    check(go(0x0AD5, {1, static_cast<uint32_t>(-100), 0}) == Res::Ok && !f.condVal, "0AD5 before the start: false");
    check(go(0x0AD5, {1, 0, 2}) == Res::Ok && go(0x0AD8, {1, 0}, {"", "\nadded"}) == Res::Ok && f.condVal, "0AD8 writes text");
    check(go(0x0AD9, {1, 0, 42}, {"", " n=%d"}) == Res::Ok, "0AD9 writes formatted text");
    go(0x0AD5, {1, static_cast<uint32_t>(-5), 2});
    check(go(0x0AD7, {1, 0, 64}) == Res::Ok && f.outTxt[1] == " n=42", "0AD8 / 0AD9: the text is in the file", f.outTxt[1]);
    check(go(0x0AD7, {9, 0, 64}) == Res::Fail && go(0x0AD6, {9}) == Res::Ok && f.condVal, "a handle that is not open: the read stops the script, 0AD6 is true");
    f.files.clear();

    fs::create_directories(f.dir / "saves" / "sub");
    for (const char *n : {"b.sav", "A.SAV", "c.txt"})
        std::ofstream(f.dir / "saves" / n) << "x";
    check(go(0x0AE6, {0, 0, 0}, {"saves\\*.sav"}) == Res::Ok && f.condVal && f.out[1] != 0 && f.outTxt[2] == "A.SAV", "0AE6 finds the first file (any case, \\ as a separator)", f.outTxt[2]);
    const uint32_t search = f.out[1];
    check(go(0x0AE7, {search, 0}) == Res::Ok && f.condVal && f.outTxt[1] == "b.sav" && go(0x0AE7, {search, 0}) == Res::Ok && !f.condVal, "0AE7 the next one, then false");
    check(go(0x0AE8, {search}) == Res::Ok && go(0x0AE7, {search, 0}) == Res::Ok && !f.condVal, "0AE8 closes the search");
    go(0x0AE6, {0, 0, 0}, {"saves/*.*"});
    int n = f.condVal ? 1 : 0;
    const uint32_t all = f.out[1];
    while (go(0x0AE7, {all, 0}) == Res::Ok && f.condVal)
        ++n;
    go(0x0AE8, {all});
    check(n == 4, "0AE6 *.* is every name, folders too, without . and ..", std::to_string(n));
    check(go(0x0AE6, {0, 0, 0}, {"../*"}) == Res::Ok && !f.condVal && f.out[1] == 0 && go(0x0AE6, {0, 0, 0}, {"none/*.x"}) == Res::Ok && !f.condVal, "0AE6 outside the mod or in no folder: false, handle 0");

    check(go(0x0AED, {floatBits(3.14159f), 0, 0}, {"", "%.2f", ""}) == Res::Ok && f.outTxt[2] == "3.14", "0AED formats a float");
    check(go(0x0AED, {floatBits(1.5f), 0, 0}, {"", "%s", ""}) == Res::Fail && go(0x0AED, {floatBits(1.5f), 0, 0}, {"", "%f %f", ""}) == Res::Fail, "0AED refuses other fields and two fields");

    check(go(0x0B02, {0, 0}, {"saves/c.txt", "saves/d.txt"}) == Res::Ok && f.condVal && fs::exists(f.dir / "saves/d.txt") && !fs::exists(f.dir / "saves/c.txt"), "0B02 moves a file");
    check(go(0x0B02, {0, 0}, {"saves/d.txt", "saves/b.sav"}) == Res::Ok && !f.condVal, "0B02 never over a file that is there");
    check(go(0x0B05, {0, 0}, {"saves", "copy"}) == Res::Ok && f.condVal && fs::exists(f.dir / "copy/b.sav") && fs::is_directory(f.dir / "copy/sub"), "0B05 copies a folder");
    check(go(0x0B05, {0, 0}, {"saves", "saves/sub/x"}) == Res::Ok && !f.condVal, "0B05 never into itself");
    check(go(0x0B03, {0, 0}, {"copy", "moved"}) == Res::Ok && f.condVal && fs::exists(f.dir / "moved/b.sav") && !fs::exists(f.dir / "copy"), "0B03 moves a folder");
    check(go(0x0B03, {0, 0}, {"", "elsewhere"}) == Res::Ok && !f.condVal && go(0x0B03, {0, 0}, {"moved", "saves"}) == Res::Ok && !f.condVal, "0B03 never the mod folder, never over a folder");
}

int main()
{
    Fake f;
    State st;
    f.dir = fs::temp_directory_path() / "cleo_plus_test";
    fs::remove_all(f.dir);
    fs::create_directories(f.dir);

    // ---- folders and copies inside the mod folder (FOG's DYOM#.cs: AUTOBACKUP, mission packs)
    {
        auto op = [&](uint16_t id, std::vector<std::string> t, std::vector<uint32_t> n = {}) {
            f.reset();
            f.txt = t;
            f.in = n;
            f.in.resize(t.size() + n.size());
            if (!n.empty())
                f.in[t.size()] = n[0];
            const Res r = run(f, st, id);
            return r == Res::Ok && f.condSet && f.condVal;
        };
        { std::ofstream(f.dir / "DYOM1.dat") << "mission"; }
        check(!op(0x0AE4, {"AUTOBACKUP"}) && op(0x0AE5, {"AUTOBACKUP"}) && op(0x0AE4, {"AUTOBACKUP"}), "0AE5 makes a folder, 0AE4 sees it");
        check(op(0x0B04, {"DYOM1.dat", "AUTOBACKUP/DYOM1.dat"}) && fs::file_size(f.dir / "AUTOBACKUP/DYOM1.dat") == 7, "0B04 copies a file");
        check(!op(0x0B04, {"none.dat", "AUTOBACKUP/x.dat"}), "0B04 of a missing file is false");
        check(op(0x0B00, {"AUTOBACKUP/DYOM1.dat"}) && !fs::exists(f.dir / "AUTOBACKUP/DYOM1.dat"), "0B00 deletes a file");
        check(!op(0x0B01, {"."}, {1}) && fs::exists(f.dir / "DYOM1.dat"), "0B01 never deletes the mod folder itself");
        check(op(0x0B01, {"AUTOBACKUP"}, {1}) && !fs::exists(f.dir / "AUTOBACKUP"), "0B01 deletes a folder");
    }

    // ---- switch: 3 cases in the first line, 9 in a continuation, 75 maximum
    auto sw = [&](int32_t value, uint32_t count, bool def) {
        f.reset();
        f.in = {static_cast<uint32_t>(value), count, def ? 1u : 0u, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
        f.labels.assign(18, 0);
        f.labels[3] = 900; // default
        const uint32_t cv[] = {10, 20, 30, 40, 50, 60, 70};
        for (int k = 0; k < 7; ++k)
        {
            f.in[4 + 2 * k] = k < static_cast<int>(count) ? cv[k] : static_cast<uint32_t>(-1);
            f.labels[5 + 2 * k] = 1000 + 10 * k;
        }
        f.tail.clear();
        std::vector<uint32_t> t;
        for (int k = 0; k < 9; ++k) { t.push_back(100 + 10 * k); t.push_back(static_cast<uint32_t>(-(2000 + 10 * k))); }
        f.tail[100] = t;
        f.nextOff = 100;
        return run(f, st, 0x0871);
    };
    check(sw(20, 3, true) == Res::Jumped && f.jumpedTo == 1010, "switch: second case", std::to_string(f.jumpedTo));
    check(sw(99, 3, true) == Res::Jumped && f.jumpedTo == 900, "switch: default label", std::to_string(f.jumpedTo));
    check(sw(99, 3, false) == Res::Jumped && f.jumpedTo == 100, "switch: no match, no default: after the table", std::to_string(f.jumpedTo));
    check(sw(120, 12, true) == Res::Jumped && f.jumpedTo == 2020, "switch: case in the SWITCH_CONTINUED line (negative label)", std::to_string(f.jumpedTo));
    check(sw(99, 12, false) == Res::Jumped && f.jumpedTo == 150, "switch: no match skips the continuation line", std::to_string(f.jumpedTo));
    check(sw(0, 76, true) == Res::Fail, "switch: 76 cases refused");
    check(sw(0, 12, true) == Res::Jumped, "switch: reads one continuation");
    f.tail.clear();
    check(sw(1, 3, true) == Res::Jumped, "switch: 3 cases need no continuation");
    f.reset();
    f.tail.clear();
    f.in.assign(18, 0); f.in[1] = 12; f.labels.assign(18, 0);
    check(run(f, st, 0x0871) == Res::Fail, "switch: continuation missing: stops", f.err);

    // ---- ini
    auto rd = [&](uint16_t id, const std::string &path, const std::string &sec, const std::string &key) {
        f.reset();
        f.txt = {path, sec, key};
        return run(f, st, id);
    };
    auto wr = [&](uint16_t id, uint32_t v, const std::string &path, const std::string &sec, const std::string &key, const std::string &sv = "") {
        f.reset();
        f.in = {v};
        f.txt = {sv, path, sec, key};
        if (id != 0x0AF5)
            f.txt = {"", path, sec, key};
        else
            f.txt = {sv, path, sec, key};
        return run(f, st, id);
    };
    check(wr(0x0AF1, 77, "a.ini", "Menu", "Speed") == Res::Ok && f.condVal, "ini: write int creates the file");
    check(rd(0x0AF0, "a.ini", "menu", "speed") == Res::Ok && f.condVal && f.out[3] == 77, "ini: read int back (section / key any case)");
    check(wr(0x0AF3, floatBits(2.5f), "a.ini", "Menu", "Scale") == Res::Ok, "ini: write float");
    check(rd(0x0AF2, "a.ini", "Menu", "Scale") == Res::Ok && flt(f.out[3]) == 2.5f, "ini: read float");
    check(wr(0x0AF5, 0, "a.ini", "Other", "Name", "hello") == Res::Ok, "ini: write string in a new section");
    check(rd(0x0AF4, "a.ini", "Other", "Name") == Res::Ok && f.outTxt[3] == "hello" && f.condVal, "ini: read string");
    check(wr(0x0AF1, 5, "a.ini", "Menu", "Speed") == Res::Ok && rd(0x0AF0, "a.ini", "Menu", "Speed") == Res::Ok && f.out[3] == 5, "ini: overwrite");
    {
        std::ifstream in(f.dir / "a.ini");
        std::stringstream ss;
        ss << in.rdbuf();
        check(ss.str().find("[Menu]") != std::string::npos && ss.str().find("[Other]") != std::string::npos && ss.str().find("Speed=5") != std::string::npos,
              "ini: file text keeps both sections", ss.str());
    }
    check(rd(0x0AF0, "a.ini", "Menu", "Nope") == Res::Ok && !f.condVal && f.out[3] == 0, "ini: missing key: false, value 0");
    check(rd(0x0AF0, "missing.ini", "Menu", "Speed") == Res::Ok && !f.condVal, "ini: missing file: false");
    check(rd(0x0AF0, "../x.ini", "Menu", "Speed") == Res::Ok && !f.condVal, "ini: path outside the folder: false");

    // ---- lists
    f.reset(); f.in = {0, 0};
    check(run(f, st, 0x0E72) == Res::Ok && f.out[1] == 1, "list: create gives handle 1");
    const uint32_t H = 1;
    for (uint32_t v : {5u, 6u, 7u, 6u})
    {
        f.reset(); f.in = {H, v};
        run(f, st, 0x0E74);
    }
    f.reset(); f.in = {H, 0};
    run(f, st, 0x0E77);
    check(f.out[1] == 4, "list: size 4");
    f.reset(); f.in = {H, 2, 0};
    run(f, st, 0x0E78);
    check(f.out[2] == 7, "list: value by index");
    f.reset(); f.in = {H, 4, 0};
    f.out[2] = 99;
    check(run(f, st, 0x0E78) == Res::Ok && f.out[2] == 0, "list: index past the end answers 0");
    f.reset(); f.in = {H, 6};
    run(f, st, 0x0E75);
    f.reset(); f.in = {H, 0};
    run(f, st, 0x0E77);
    check(f.out[1] == 2, "list: remove value removes every copy", std::to_string(f.out[1]));
    f.reset(); f.in = {H, 0};
    check(run(f, st, 0x0E76) == Res::Ok, "list: remove index");
    f.reset(); f.in = {H};
    run(f, st, 0x0E79);
    f.reset(); f.in = {H, 0};
    run(f, st, 0x0E77);
    check(f.out[1] == 0, "list: reset empties it");
    f.reset(); f.in = {H}; f.txt = {"", "abc"};
    run(f, st, 0x0E7B);
    f.reset(); f.in = {H, 0}; run(f, st, 0x0E7A);
    check(f.outTxt[2] == "abc", "list: string entry");
    f.reset(); f.in = {H};
    run(f, st, 0x0E73);
    f.reset(); f.in = {H, 0};
    check(run(f, st, 0x0E77) == Res::Fail, "list: deleted handle is refused");
    f.reset(); f.in = {99, 0};
    check(run(f, st, 0x0E77) == Res::Fail, "list: unknown handle is refused");
    for (int i = 0; i < 70; ++i)
    {
        f.reset(); f.in = {0, 0};
        if (run(f, st, 0x0E72) == Res::Fail)
        {
            check(i == 64, "list: 64 lists at most", std::to_string(i));
            break;
        }
    }

    // ---- distances
    f.ents[{'c', 1}] = {0, 0, 0};
    f.ents[{'v', 2}] = {3, 4, 0};
    f.ents[{'j', 3}] = {0, 0, 10};
    auto loc = [&](uint16_t id, std::vector<uint32_t> in) { f.reset(); f.in = in; run(f, st, id); return f.condVal; };
    check(loc(0x0EEA, {1, floatBits(3), floatBits(4), floatBits(0), floatBits(5)}), "locate char to coords: inside (5.0 <= 5.0)");
    check(!loc(0x0EEA, {1, floatBits(3), floatBits(4), floatBits(0), floatBits(4.9f)}), "locate char to coords: outside");
    check(!loc(0x0EEA, {7, 0, 0, 0, floatBits(50)}), "locate char to coords: not a live ped is false");
    check(loc(0x0EEB, {2, floatBits(3), floatBits(4), floatBits(1), floatBits(1.5f)}), "locate car to coords");
    check(loc(0x0EE5, {1, 2, floatBits(5)}), "locate char to car");
    check(!loc(0x0EE5, {1, 2, floatBits(4.9f)}), "locate char to car outside");
    check(loc(0x0EE6, {1, 3, floatBits(10)}), "locate char to object");
    check(loc(0x0EE7, {2, 3, floatBits(11.7f)}) && !loc(0x0EE7, {2, 3, floatBits(11.0f)}), "locate car to object");
    check(loc(0x0EE9, {3, 3, floatBits(0)}), "locate object to object (itself)");
    check(!loc(0x0EE4, {1, 9, floatBits(100)}), "locate char to char: second not live");
    for (int i = 0; i < 3; ++i)
        f.mem[gtasa::addr::kCameraMatrix + 0x30u + 4u * i] = floatBits(i == 0 ? 10.0f : 0.0f);
    check(loc(0x0EBE, {floatBits(10), floatBits(0), floatBits(0), floatBits(1)}) && !loc(0x0EBE, {floatBits(20), floatBits(0), floatBits(0), floatBits(1)}), "locate camera");

    // ---- state reads
    f.mem[gtasa::addr::kClockHours] = 0x1234u;
    f.reset(); f.in = {0}; run(f, st, 0x0E40);
    check(f.out[0] == 0x34, "current hour is the clock byte", std::to_string(f.out[0]));
    f.mem[gtasa::addr::kOnMissionOfsVar] = 0x40;
    f.mem[gtasa::addr::kScriptSpace + 0x40] = 0;
    check(!loc(0x0E1D, {}), "is on mission: 0 is false");
    f.mem[gtasa::addr::kScriptSpace + 0x40] = 1;
    check(loc(0x0E1D, {}), "is on mission: 1 is true");
    check(!loc(0x0E25, {}) && !loc(0x0EB7, {}), "cutscene tests answer false");
    f.pad = false;
    check(!loc(0x0A4B, {}), "using a joypad: false after the keyboard / mouse");
    f.pad = true;
    check(loc(0x0A4B, {}), "using a joypad: true after the gamepad");
    f.reset(); f.in = {0, 77}; f.txt = {"SomePlugin.asi", ""}; run(f, st, 0x0EFE);
    check(!f.condVal && f.out[1] == 0, "a loaded PC library: none, false and 0");
    testHolds();
    testExt();
    testFiles(f, st);
    int hits = 0;
    for (int i = 0; i < 2000; ++i)
        hits += loc(0x0E4D, {30}) ? 1 : 0;
    check(hits > 450 && hits < 750, "random percent 30 hits about 30 %", std::to_string(hits));
    int first = 0;
    for (int i = 0; i < 2000; ++i)
    {
        State other; // a new script
        f.reset(); f.in = {30};
        run(f, other, 0x0E4D);
        first += f.condVal ? 1 : 0;
    }
    check(first > 450 && first < 750, "random percent: new scripts do not all begin with the same roll", std::to_string(first));
    check(!loc(0x0E4D, {0}) && loc(0x0E4D, {100}), "random percent 0 never, 100 always");
    f.reset(); f.in = {7, 10, 20, 0}; run(f, st, 0x0EBC);
    const uint32_t r1 = f.out[3];
    f.reset(); f.in = {7, 10, 20, 0}; run(f, st, 0x0EBC);
    check(f.out[3] == r1 && r1 >= 10 && r1 < 20, "random with seed: same seed, same value, inside the range", std::to_string(r1));

    // ---- SCAN_STRING: text, format, how many, the variables
    auto scan = [&](const std::string &t, const std::string &how, size_t vars) { f.reset(); f.in.assign(3 + vars, 0); f.txt = {t, how}; return run(f, st, 0x0AD4); };
    check(scan("car 411 at -2.5", "car %d at %f", 2) == Res::Ok && f.out[2] == 2 && f.out[3] == 411 && flt(f.out[4]) == -2.5f && f.condVal, "scan: numbers");
    check(scan("x=1F;Grove Street", "x=%x;%[^;]", 2) == Res::Ok && f.out[3] == 0x1F && f.outTxt[4] == "Grove Street", "scan: hex and a set");
    check(scan("5 car", "%d %d", 2) == Res::Ok && f.out[2] == 1 && f.out[3] == 5 && !f.out.count(4) && !f.condVal, "scan: stops where the text does not fit, the rest is left alone");
    check(scan("12345", "%2d%*1d%hd", 2) == Res::Ok && f.out[3] == 12 && f.out[4] == 45, "scan: width, a dropped field");
    check(scan(std::string(5000, 'a'), "%s", 1) == Res::Ok && f.outTxt[3].size() == 255 && scan(std::string(5000, 'a'), "%99999999999s", 1) == Res::Ok && f.outTxt[3].size() == 255, "scan: an endless word is cut");
    check(scan("1", "%d%n", 2) == Res::Fail && scan("1", "%p", 1) == Res::Fail && scan("1", "%", 1) == Res::Fail && scan("1", "%[a", 1) == Res::Fail && scan("1 2", "%d %d", 1) == Res::Fail, "scan: bad formats stop the script");

    // ---- key edge: a key held over frames is "just pressed" once
    f.down = false; f.fr = 10;
    check(!loc(0x0E3D, {0x41}), "key: up");
    f.down = true; f.fr = 11;
    check(loc(0x0E3D, {0x41}), "key: pressed this frame");
    check(loc(0x0E3D, {0x41}), "key: same frame, same answer");
    f.fr = 12;
    check(!loc(0x0E3D, {0x41}), "key: still held next frame is not new");
    f.down = false; f.fr = 13; loc(0x0E3D, {0x41});
    f.down = true; f.fr = 14;
    check(loc(0x0E3D, {0x41}), "key: pressed again");
    f.reset();
    check(run(f, st, 0x0FFF) == Res::NotMine, "unknown id is not mine");

    fs::remove_all(f.dir);
    std::printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
