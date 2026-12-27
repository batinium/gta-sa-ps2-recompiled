// [sa] See sa_wardrobe.h.
#include "game/sa_wardrobe.h"

#include "game/sa_addr.h"
#include "game/sa_guest.h"
#include "game/sa_mods.h"
#include "game/sa_script.h"
#include "game/sa_textmod.h"
#include "game/sa_trainer.h"
#include "ui/gametext.h"
#include "util/clock.h"
#include "util/crc32.h"
#include "util/env.h"
#include "util/str.h"
#include "util/strfmt.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>

namespace gt = ui::gametext;

namespace gtasa::trainer::wardrobe
{
    namespace
    {
        using world::Row;
        using sa_str::fmt;
        using Clock = std::chrono::steady_clock;

        constexpr int kParts = 18;
        // CPedClothesDesc (CPlayerPedData + 4): the texture keys follow the ten model keys
        constexpr uint32_t kPedPlayerData = 0x4B8u, kDataClothes = 4u, kDescTextures = 0x28u;
        constexpr uint32_t kPedFlags = 0x4A4u, kPedModel = 0x22u;
        constexpr uint16_t kOpGiveClothes = 0x0784, kOpBuildModel = 0x070D;
        constexpr int kOutfitSlots = 5;
        constexpr const char *kShopFile = "DATA/SHOPPING.DAT";

        const bool g_off = sa_env::off("SA_TRAINER_WARDROBE");

        // The pieces of one body part, as the price list has them. Body parts: 0 torso, 1 haircut, 2 legs, 3 shoes, 4 to 12 tattoos
        // (left upper arm, left lower arm, right upper arm, right lower arm, back, left chest, right chest, stomach, lower back),
        // 13 necklace, 14 watch, 15 glasses, 16 hat, 17 costume.
        struct Item
        {
            std::string texture, model, tag; // tag: the GXT key of the name
            int32_t texKey = 0, modelKey = 0;
        };
        struct ShopTable
        {
            std::array<std::vector<Item>, kParts> part;
            std::array<int, kParts> plain{}; // the piece CJ wears with nothing chosen (torso, haircut, legs, shoes), -1 none
            uint64_t generation = 0;
            bool ok = false;
        };

        int32_t clothesKey(const std::string &name)
        {
            const std::string u = sa_util::upper(name);
            return static_cast<int32_t>(~sa_util::crc32(reinterpret_cast<const uint8_t *>(u.data()), u.size()));
        }

        // the price list text -> Table (no game: pure)
        ShopTable parseShopping(const std::string &text)
        {
            ShopTable t;
            t.plain.fill(-1);
            std::string section;
            std::istringstream in(text);
            std::string line;
            while (std::getline(in, line))
            {
                line = line.substr(0, line.find('#'));
                std::istringstream ls(line);
                std::vector<std::string> w;
                for (std::string x; ls >> x;)
                    w.push_back(x);
                if (w.empty())
                    continue;
                if (w[0] == "section" && w.size() >= 2)
                {
                    section = w[1];
                    continue;
                }
                if (w[0] == "end" || w.size() < 5)
                    continue;
                int part = -1;
                Item it;
                it.texture = w[0];
                it.tag = w[1];
                if (section == "Clothes" || section == "Haircuts")
                {
                    it.model = w[2];
                    part = std::atoi(w[3].c_str());
                    if (w[3].empty() || !std::isdigit(static_cast<unsigned char>(w[3][0])))
                        continue;
                }
                else if (section == "Tattoos")
                {
                    it.model = w[0];
                    if (!std::isdigit(static_cast<unsigned char>(w[2][0])))
                        continue;
                    part = std::atoi(w[2].c_str());
                }
                else
                    continue;
                if (part < 0 || part >= kParts)
                    continue;
                it.texKey = clothesKey(it.texture);
                it.modelKey = clothesKey(it.model);
                t.part[static_cast<size_t>(part)].push_back(std::move(it));
            }
            static const char *const kPlain[4] = {"player_torso", "player_face", "player_legs", "foot"};
            for (int p = 0; p < 4; ++p)
                for (size_t i = 0; i < t.part[static_cast<size_t>(p)].size(); ++i)
                    if (sa_util::lower(t.part[static_cast<size_t>(p)][i].texture) == kPlain[p])
                        t.plain[static_cast<size_t>(p)] = static_cast<int>(i);
            for (const auto &v : t.part)
                if (!v.empty())
                    t.ok = true;
            return t;
        }

        std::mutex g_tableMx;
        std::shared_ptr<const ShopTable> g_table;
        // The list as the game reads it now (a mod's SHOPPING.DAT is merged into what the game reads); read again when the mods change.
        std::shared_ptr<const ShopTable> shopTable()
        {
            auto *disc = gtasa::mods::current();
            const uint64_t gen = disc ? disc->generation() : 0;
            std::lock_guard<std::mutex> lock(g_tableMx);
            if (g_table && (g_table->generation == gen || !disc))
                return g_table;
            ShopTable t;
            uint32_t lsn = 0, size = 0;
            if (disc && disc->locate(kShopFile, lsn, size) && size > 0 && size < (4u << 20))
            {
                std::vector<char> buf(size);
                if (disc->read(static_cast<uint64_t>(lsn) * 2048u, size, buf.data()))
                    t = parseShopping(std::string(buf.begin(), buf.end()));
            }
            t.generation = gen;
            g_table = std::make_shared<const ShopTable>(std::move(t));
            return g_table;
        }

        // ---- the game's state ----
        uint32_t wardrobePed()
        {
            const uint32_t ped = sa_guest::rd32(addr::kPlayersPed);
            return sa_guest::inRam(ped, 0x800) ? ped : 0u;
        }
        uint32_t clothesDesc()
        {
            const uint32_t ped = wardrobePed();
            if (!ped)
                return 0;
            const uint32_t data = sa_guest::rd32(ped + kPedPlayerData);
            if (!sa_guest::inRam(data, 8))
                return 0;
            const uint32_t desc = sa_guest::rd32(data + kDataClothes);
            return sa_guest::inRam(desc, 0x78) ? desc : 0u;
        }
        int32_t wornKey(int part)
        {
            const uint32_t d = clothesDesc();
            return d ? static_cast<int32_t>(sa_guest::rd32(d + kDescTextures + 4u * static_cast<uint32_t>(part))) : 0;
        }
        int skinNow()
        {
            const uint32_t ped = wardrobePed();
            return ped ? static_cast<int>(sa_guest::rd16(ped + kPedModel)) : -1;
        }
        bool pedInVehicle()
        {
            const uint32_t ped = wardrobePed();
            return ped && (sa_guest::rd32(ped + kPedFlags) & 0x100u) != 0;
        }
        bool cutsceneRunning() { return sa_guest::rd32(addr::kCutsceneLoadStatus) == 2u; }

        // ---- what the player picked a moment ago: shown at once while the game catches up ----
        struct Pending
        {
            int idx = -2; // -2 nothing pending
            Clock::time_point at{};
        };
        std::array<Pending, kParts> g_pend;
        std::mutex g_pendMx;

        // -1 nothing, -2 something that is not in the list (a mod's piece), else the index into the part's list
        int wornIndex(const ShopTable &t, int part, bool gameOnly = false) // gameOnly: what the game holds, not what was just picked
        {
            if (!gameOnly)
            {
                std::lock_guard<std::mutex> lock(g_pendMx);
                const Pending &p = g_pend[static_cast<size_t>(part)];
                if (p.idx != -2 && Clock::now() - p.at < std::chrono::milliseconds(2500))
                    return p.idx;
            }
            const int32_t k = wornKey(part);
            if (k == 0)
                return -1;
            const auto &v = t.part[static_cast<size_t>(part)];
            for (size_t i = 0; i < v.size(); ++i)
                if (v[i].texKey == k)
                    return static_cast<int>(i);
            return -2;
        }

        // ---- names: the game's own texts ----
        std::mutex g_nameMx;
        std::map<std::string, std::string> g_names;
        Clock::time_point g_namesAt{};
        std::string pieceName(const Item &it)
        {
            // bare skin is a piece too; the game calls it after the part ("Torso"), which says nothing in a list of shirts
            const std::string texture = sa_util::lower(it.texture);
            if (texture == "player_torso")
                return gt::tr("No shirt");
            if (texture == "player_legs")
                return gt::tr("No trousers");
            if (texture == "foot")
                return gt::tr("No shoes");
            std::lock_guard<std::mutex> lock(g_nameMx);
            if (Clock::now() - g_namesAt > std::chrono::seconds(3)) // the language or a text mod may have changed
            {
                g_names.clear();
                g_namesAt = Clock::now();
            }
            const auto f = g_names.find(it.tag);
            if (f != g_names.end())
                return f->second;
            std::string n;
            if (!sa::textmod::gameText(it.tag, n) || n.empty())
                n = it.tag;
            return g_names[it.tag] = n;
        }

        // ---- changes ----
        std::atomic<bool> g_wantRebuild{false}, g_building{false};
        std::atomic<int> g_calls{0}; // 0784 calls not finished yet
        std::atomic<int64_t> g_notBeforeMs{0};

        void wardrobeNotice(const std::string &t) { notify(t); }

        bool refused()
        {
            if (forbidden())
            {
                wardrobeNotice(gt::tr("The host turned the trainer off"));
                return true;
            }
            if (!playerReady())
            {
                wardrobeNotice(gt::tr("No player yet"));
                return true;
            }
            return false;
        }

        // The keys a choice stands for: a piece, or (idx -1) the plain piece of the part, or nothing at all
        void keysFor(const ShopTable &t, int part, int idx, int32_t &tex, int32_t &model)
        {
            const auto &v = t.part[static_cast<size_t>(part)];
            if (idx < 0 || idx >= static_cast<int>(v.size()))
                idx = t.plain[static_cast<size_t>(part)];
            if (idx >= 0 && idx < static_cast<int>(v.size()))
            {
                tex = v[static_cast<size_t>(idx)].texKey;
                model = v[static_cast<size_t>(idx)].modelKey;
            }
            else
                tex = model = 0;
        }

        // one piece on, no rebuild yet; done(ok, error) on the game thread
        bool giveClothes(int part, int32_t tex, int32_t model, std::function<void(bool, const std::string &)> done)
        {
            using script::Arg;
            ++g_calls;
            const bool queued = script::call(kOpGiveClothes, {Arg::integer(0), Arg::integer(tex), Arg::integer(model), Arg::integer(part)},
                                             [done](const script::Result &r) {
                                                 --g_calls;
                                                 if (done)
                                                     done(r.ok, r.error);
                                             });
            if (!queued)
                --g_calls;
            return queued;
        }

        void markChange()
        {
            g_notBeforeMs = sa_clock::nowMs() + 250; // more changes in a row make one rebuild
            g_wantRebuild = true;
        }

        // Puts choice idx (-1: the plain piece / nothing) of a part on; the rebuild follows by itself.
        void wear(int part, int idx, std::function<void(const std::string &)> reply = nullptr, bool trainers = true)
        {
            auto fail = [&](const std::string &why) {
                if (reply)
                    reply("error " + why);
            };
            if (part < 0 || part >= kParts)
                return fail("no such body part");
            if (trainers ? refused() : !playerReady())
                return fail("trainer is off or there is no player");
            const auto t = shopTable();
            if (!t->ok)
            {
                wardrobeNotice(gt::tr("The game's price list was not found"));
                return fail("no price list");
            }
            int32_t tex = 0, model = 0;
            keysFor(*t, part, idx, tex, model);
            {
                std::lock_guard<std::mutex> lock(g_pendMx);
                g_pend[static_cast<size_t>(part)] = {idx >= 0 ? idx : t->plain[static_cast<size_t>(part)], Clock::now()};
                if (idx < 0 && t->plain[static_cast<size_t>(part)] < 0)
                    g_pend[static_cast<size_t>(part)].idx = -1;
            }
            if (!giveClothes(part, tex, model, [reply](bool ok, const std::string &err) {
                    if (!ok)
                        wardrobeNotice("Clothes: " + err);
                    if (reply)
                        reply(ok ? "ok" : "error " + err);
                }))
                return fail("the game thread is not available");
            markChange();
            if (skinNow() > 0)
                wardrobeNotice(gt::tr("You are not CJ. The clothes show when you are CJ again."));
        }

        // Many pieces at once (an outfit): choice index per body part, -2 = leave that part as it is
        void wearAll(const std::array<int, kParts> &choice, std::function<void(const std::string &)> reply = nullptr)
        {
            if (refused())
                return reply ? reply("error trainer is off or there is no player") : void();
            const auto t = shopTable();
            if (!t->ok)
                return reply ? reply("error no price list") : void();
            auto left = std::make_shared<std::atomic<int>>(0);
            auto bad = std::make_shared<std::atomic<int>>(0);
            std::vector<std::array<int32_t, 3>> todo;
            for (int p = 0; p < kParts; ++p)
            {
                if (choice[static_cast<size_t>(p)] == -2)
                    continue;
                int32_t tex = 0, model = 0;
                keysFor(*t, p, choice[static_cast<size_t>(p)], tex, model);
                todo.push_back({p, tex, model});
                std::lock_guard<std::mutex> lock(g_pendMx);
                const int plain = t->plain[static_cast<size_t>(p)];
                g_pend[static_cast<size_t>(p)] = {choice[static_cast<size_t>(p)] >= 0 ? choice[static_cast<size_t>(p)] : (plain >= 0 ? plain : -1), Clock::now()};
            }
            left->store(static_cast<int>(todo.size()));
            for (const auto &c : todo)
                if (!giveClothes(c[0], c[1], c[2], [left, bad, reply](bool ok, const std::string &) {
                        if (!ok)
                            ++*bad;
                        if (--*left == 0 && reply)
                            reply(*bad ? "error some pieces failed" : "ok");
                    }))
                {
                    --*left;
                    ++*bad;
                }
            markChange();
        }

        std::array<int, kParts> allPlain()
        {
            std::array<int, kParts> c;
            c.fill(-1);
            return c;
        }

        // the frame step (game thread): CJ is built again once the changes have stopped, the commands are through, he is out of
        // vehicles and cutscenes, and he is CJ (another skin is not rebuilt: the trainer's skin code keeps it)
        void tick()
        {
            if (!g_wantRebuild.load() || g_building.load() || g_calls.load() > 0 || sa_clock::nowMs() < g_notBeforeMs.load())
                return;
            if (!wardrobePed())
                return;
            if (skinNow() != 0)
            {
                g_wantRebuild = false; // the game builds him from these clothes when he is CJ again
                return;
            }
            if (pedInVehicle() || cutsceneRunning())
                return; // kept: it is done when he is out / the scene is over
            g_wantRebuild = false;
            g_building = true;
            const bool queued = script::call(kOpBuildModel, {script::Arg::integer(0)}, [](const script::Result &r) {
                g_building = false;
                if (!r.ok)
                    wardrobeNotice("Clothes: could not build CJ (" + r.error + ")");
            });
            if (!queued)
                g_building = false;
        }

        // ---- outfits: kept in a small text file next to sa.ini ----
        std::string outfitPath() { return world::iniFolderFile("SA_TRAINER_OUTFITS", "outfits.ini"); }
        std::mutex g_fitMx;
        std::array<std::string, kOutfitSlots> g_fit; // "tex,tex,..." per slot, "-" = nothing
        bool g_fitLoaded = false;
        void loadOutfits()
        {
            if (g_fitLoaded)
                return;
            g_fitLoaded = true;
            std::ifstream in(outfitPath());
            for (std::string line; std::getline(in, line);)
            {
                const size_t eq = line.find('=');
                if (eq == std::string::npos)
                    continue;
                const int n = std::atoi(line.substr(0, eq).c_str());
                if (n >= 1 && n <= kOutfitSlots)
                    g_fit[static_cast<size_t>(n - 1)] = sa_util::trimEnds(line.substr(eq + 1), "\r\n \t", " \t");
            }
        }
        void saveOutfits()
        {
            std::ofstream out(outfitPath(), std::ios::trunc);
            for (int i = 0; i < kOutfitSlots; ++i)
                if (!g_fit[static_cast<size_t>(i)].empty())
                    out << (i + 1) << '=' << g_fit[static_cast<size_t>(i)] << '\n';
        }
        bool outfitSaved(int n)
        {
            std::lock_guard<std::mutex> lock(g_fitMx);
            loadOutfits();
            return !g_fit[static_cast<size_t>(n)].empty();
        }
        void saveLook(int n, std::function<void(const std::string &)> reply = nullptr)
        {
            if (!playerReady())
                return reply ? reply("error no player") : void();
            const auto t = shopTable();
            std::string s;
            for (int p = 0; p < kParts; ++p)
            {
                const int i = wornIndex(*t, p);
                s += (p ? "," : "");
                s += i >= 0 ? t->part[static_cast<size_t>(p)][static_cast<size_t>(i)].texture : std::string("-");
            }
            {
                std::lock_guard<std::mutex> lock(g_fitMx);
                loadOutfits();
                g_fit[static_cast<size_t>(n)] = s;
                saveOutfits();
            }
            wardrobeNotice(gt::tagged("Outfit {0} saved", {std::to_string(n + 1)}));
            if (reply)
                reply("ok " + s);
        }
        void wearOutfit(int n, std::function<void(const std::string &)> reply = nullptr)
        {
            std::string s;
            {
                std::lock_guard<std::mutex> lock(g_fitMx);
                loadOutfits();
                s = g_fit[static_cast<size_t>(n)];
            }
            if (s.empty())
            {
                wardrobeNotice(gt::tagged("Outfit {0} is empty", {std::to_string(n + 1)}));
                return reply ? reply("error empty") : void();
            }
            const auto t = shopTable();
            std::array<int, kParts> c = allPlain();
            std::istringstream in(s);
            int p = 0;
            for (std::string tok; p < kParts && std::getline(in, tok, ','); ++p)
            {
                const auto &v = t->part[static_cast<size_t>(p)];
                for (size_t i = 0; i < v.size(); ++i)
                    if (sa_util::lower(v[i].texture) == sa_util::lower(tok))
                        c[static_cast<size_t>(p)] = static_cast<int>(i);
            }
            wearAll(c, reply);
            wardrobeNotice(gt::tagged("Outfit {0} on", {std::to_string(n + 1)}));
        }

        // ---- the pages ----
        const char *const kPartName[kParts] = {
            TR_NOOP("Torso"),           TR_NOOP("Haircut"),          TR_NOOP("Legs"),
            TR_NOOP("Shoes"),           TR_NOOP("Left upper arm"),   TR_NOOP("Left lower arm"),
            TR_NOOP("Right upper arm"), TR_NOOP("Right lower arm"),  TR_NOOP("Upper back"),
            TR_NOOP("Left chest"),      TR_NOOP("Right chest"),      TR_NOOP("Stomach"),
            TR_NOOP("Lower back"),      TR_NOOP("Necklace"),         TR_NOOP("Watch"),
            TR_NOOP("Glasses and masks"), TR_NOOP("Hat"),            TR_NOOP("Costume")};
        const char *const kPartHelp[kParts] = {
            TR_NOOP("Shirts, jackets and tops. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("CJ's haircut. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("Trousers and shorts. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("Shoes and boots. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("A tattoo for this part of the body. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("A tattoo for this part of the body. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("A tattoo for this part of the body. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("A tattoo for this part of the body. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("A tattoo for this part of the body. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("A tattoo for this part of the body. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("A tattoo for this part of the body. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("A tattoo for this part of the body. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("A tattoo for this part of the body. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("Chains and necklaces. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("Watches. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("Glasses, shades and face masks. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("Caps, hats, helmets and bandanas. Left / Right try the next one, Enter opens the whole list."),
            TR_NOOP("Whole costumes, like the cop or the pimp suit. Left / Right try the next one, Enter opens the whole list.")};
        const int kMain[] = {1, 0, 2, 3, 16, 15, 13, 14, 17};
        const int kTattooParts[] = {4, 5, 6, 7, 8, 9, 10, 11, 12};

        std::string pieceNameWorn(const ShopTable &t, int part)
        {
            const int i = wornIndex(t, part);
            if (i >= 0)
                return pieceName(t.part[static_cast<size_t>(part)][static_cast<size_t>(i)]);
            return i == -1 ? gt::tr("Nothing") : gt::tr("Not in the list");
        }

        // Left / Right: the next piece. Parts with a plain piece never go to "nothing"; the others go through it.
        void stepPart(int part, int dir)
        {
            const auto t = shopTable();
            const int n = static_cast<int>(t->part[static_cast<size_t>(part)].size());
            if (n == 0)
                return;
            const int lo = t->plain[static_cast<size_t>(part)] >= 0 ? 0 : -1;
            int cur = wornIndex(*t, part);
            if (cur == -2)
                cur = dir > 0 ? lo - 1 : n;
            int next = cur + dir;
            if (next > n - 1)
                next = lo;
            if (next < lo)
                next = n - 1;
            wear(part, next);
        }

        void partRow(std::vector<Row> &rows, const ShopTable &t, int part)
        {
            Row r;
            r.kind = Row::Sub;
            r.label = kPartName[part];
            r.value = pieceNameWorn(t, part);
            r.help = kPartHelp[part];
            r.left = [part] { stepPart(part, -1); };
            r.right = [part] { stepPart(part, +1); };
            r.page = world::kWardrobeSlot; // the list of this part
            r.arg = part;
            rows.push_back(std::move(r));
        }
    } // namespace

    std::vector<ListedPiece> listedPieces()
    {
        std::vector<ListedPiece> all;
        const auto t = shopTable();
        for (int p = 0; p < kParts; ++p)
            for (size_t i = 0; i < t->part[static_cast<size_t>(p)].size(); ++i)
            {
                const Item &it = t->part[static_cast<size_t>(p)][i];
                const bool tattoo = p >= 4 && p <= 12;
                all.push_back({p, it.texture, tattoo ? std::string() : it.model, static_cast<uint32_t>(it.texKey), tattoo ? 0u : static_cast<uint32_t>(it.modelKey),
                               static_cast<int>(i) == t->plain[static_cast<size_t>(p)]});
            }
        return all;
    }

    bool wardrobeEnabled() { return !g_off; }

    bool pieceListRead()
    {
        const auto t = shopTable();
        return t && t->ok;
    }
    int piecesFor(int part) { return static_cast<int>(shopTable()->part[static_cast<size_t>(part)].size()); }
    int plainPiece(int part) { return shopTable()->plain[static_cast<size_t>(part)]; }
    int pieceWorn(int part) { return wornIndex(*shopTable(), part, true); }
    std::string pieceLabel(int part, int piece)
    {
        const auto t = shopTable();
        const auto &v = t->part[static_cast<size_t>(part)];
        return piece >= 0 && piece < static_cast<int>(v.size()) ? pieceName(v[static_cast<size_t>(piece)]) : gt::tr(piece == -1 ? "Nothing" : "Not in the list");
    }
    const char *bodyPartLabel(int part) { return kPartName[part]; }
    int32_t pieceKey(int part, int piece)
    {
        const auto t = shopTable();
        const auto &v = t->part[static_cast<size_t>(part)];
        return piece >= 0 && piece < static_cast<int>(v.size()) ? v[static_cast<size_t>(piece)].texKey : 0;
    }
    void putPieceOn(int part, int piece) { wear(part, piece, nullptr, false); }
    void buildAgain() { markChange(); }
    bool building() { return g_wantRebuild.load() || g_building.load() || g_calls.load() > 0; }

    const char *wardrobePageTitle(int page, int arg)
    {
        switch (page)
        {
        case kHome: return "Wardrobe";
        case kSlot: return arg >= 0 && arg < kParts ? kPartName[arg] : "Wardrobe";
        case kTattoos: return "Tattoos";
        case kOutfits: return "Outfits";
        }
        return "";
    }

    void buildWardrobePage(int page, int arg, std::vector<Row> &rows)
    {
        const auto t = shopTable();
        auto info = [&rows](const char *label, std::string value) {
            Row r;
            r.kind = Row::Info;
            r.label = label;
            r.value = std::move(value);
            rows.push_back(std::move(r));
        };
        auto action = [&rows](std::string label, std::function<void()> f, std::string value = "") -> Row & {
            Row r;
            r.label = std::move(label);
            r.value = std::move(value);
            r.enter = std::move(f);
            rows.push_back(std::move(r));
            return rows.back();
        };
        auto sub = [&rows](std::string label, int pg, int a = 0) -> Row & {
            Row r;
            r.kind = Row::Sub;
            r.label = std::move(label);
            r.page = pg;
            r.arg = a;
            rows.push_back(std::move(r));
            return rows.back();
        };
        if (!t->ok)
        {
            info("No price list", gt::tr("not found"));
            rows.back().help = "The game's shop price list could not be read, so there is nothing to choose from.";
            return;
        }
        switch (page)
        {
        case kHome:
        {
            if (playerReady() && skinNow() > 0)
            {
                info("You are not CJ", gt::tr("changes show later"));
                rows.back().help = "These clothes are CJ's. They show when you are CJ again (Player > Skin > Reset to CJ).";
            }
            for (int p : kMain)
                partRow(rows, *t, p);
            sub("Tattoos", world::kWardrobeTattoos).help = "A tattoo for each part of the body.";
            sub("Outfits", world::kWardrobeOutfits).help = "Keep how CJ looks now as an outfit and put it on again later.";
            action("Take everything off", [] {
                wearAll(allPlain());
                wardrobeNotice(gt::tr("Plain CJ"));
            }).help = "Back to plain CJ: no tattoos, hats, glasses, chains, watches or costume, and the plain haircut, torso, legs and shoes.";
            break;
        }
        case kTattoos:
            for (int p : kTattooParts)
                partRow(rows, *t, p);
            break;
        case kSlot:
        {
            if (arg < 0 || arg >= kParts)
                break;
            const auto &v = t->part[static_cast<size_t>(arg)];
            const int worn = wornIndex(*t, arg);
            if (t->plain[static_cast<size_t>(arg)] < 0) // a part that can be bare: the first row takes the piece off
                action("Take it off", [arg] { wear(arg, -1); }, worn == -1 ? gt::tr("now") : std::string()).help = "Takes this piece off. CJ is built again with it gone.";
            for (size_t i = 0; i < v.size(); ++i)
                action(pieceName(v[i]), [arg, i] { wear(arg, static_cast<int>(i)); }, worn == static_cast<int>(i) ? gt::tr("wearing") : std::string()).help =
                    "Puts it on CJ now. It stays in the game's save like clothes bought in a shop.";
            break;
        }
        case kOutfits:
            for (int i = 0; i < kOutfitSlots; ++i)
            {
                const std::string n = std::to_string(i + 1);
                action(gt::tagged("Put on outfit {0}", {n}), [i] { wearOutfit(i); }, outfitSaved(i) ? gt::tr("saved") : gt::tr("empty")).help =
                    "Puts on the clothes, haircut and tattoos kept in this outfit.";
                action(gt::tagged("Keep how CJ looks as outfit {0}", {n}), [i] { saveLook(i); }).help =
                    "Keeps what CJ wears now in this outfit. It replaces what was there and is kept between runs.";
            }
            break;
        }
    }

    void install()
    {
        addFrameCallback(tick); // also with the page switched off: free roam's "Create your CJ" builds him with it
    }

    bool command(const std::string &verb, const std::string &rest, const std::function<void(const std::string &)> &reply)
    {
        if (verb != "wardrobe")
            return false;
        if (g_off)
            return reply("error the wardrobe is off (SA_TRAINER_WARDROBE=0)"), true;
        std::istringstream in(rest);
        std::string sub, a, b;
        in >> sub >> a >> b;
        const auto t = shopTable();
        if (sub.empty() || sub == "state")
        {
            std::string out = fmt<320>("ok skin=%d cutscene=%d invehicle=%d lists=%d", skinNow(), cutsceneRunning() ? 1 : 0, pedInVehicle() ? 1 : 0, t->ok ? 1 : 0);
            for (int p = 0; p < kParts; ++p)
            {
                const int i = wornIndex(*t, p, true);
                out += fmt<320>(" %d=%s", p, i >= 0 ? t->part[static_cast<size_t>(p)][static_cast<size_t>(i)].texture.c_str() : (i == -1 ? "-" : "?"));
            }
            return reply(out), true;
        }
        if (sub == "items")
        {
            const int p = std::atoi(a.c_str());
            if (p < 0 || p >= kParts)
                return reply("error usage: trainer wardrobe items PART(0-17)"), true;
            std::string out = fmt<320>("ok %zu", t->part[static_cast<size_t>(p)].size());
            for (const Item &it : t->part[static_cast<size_t>(p)])
                out += " " + it.texture + "=" + pieceName(it);
            return reply(out), true;
        }
        if (sub == "wear" && !a.empty() && !b.empty())
        {
            const int p = std::atoi(a.c_str());
            if (p < 0 || p >= kParts)
                return reply("error body part 0-17"), true;
            int idx = -1;
            if (b != "none")
            {
                idx = -3;
                const auto &v = t->part[static_cast<size_t>(p)];
                for (size_t i = 0; i < v.size(); ++i)
                    if (sa_util::lower(v[i].texture) == sa_util::lower(b))
                        idx = static_cast<int>(i);
                if (idx == -3)
                    return reply("error no such piece for that body part"), true;
            }
            wear(p, idx, reply);
            return true;
        }
        if (sub == "cycle" && !a.empty())
        {
            const int p = std::atoi(a.c_str());
            if (p < 0 || p >= kParts)
                return reply("error body part 0-17"), true;
            stepPart(p, std::atoi(b.c_str()) < 0 ? -1 : 1);
            return reply("ok"), true;
        }
        if (sub == "strip")
            return wearAll(allPlain(), reply), true;
        if ((sub == "save" || sub == "outfit") && !a.empty())
        {
            const int n = std::atoi(a.c_str()) - 1;
            if (n < 0 || n >= kOutfitSlots)
                return reply("error outfit 1-5"), true;
            if (sub == "save")
                saveLook(n, reply);
            else
                wearOutfit(n, reply);
            return true;
        }
        if (sub == "rebuild")
        {
            markChange();
            return reply("ok"), true;
        }
        return reply("error usage: trainer wardrobe state|items PART|wear PART TEXTURE|none|cycle PART +1/-1|strip|save N|outfit N|rebuild"), true;
    }
}
