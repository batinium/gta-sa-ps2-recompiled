// See texture_swap.h.
#include "core/mods/texture_swap.h"

#include "core/rw/texture_host.h"
#include "rhi/rhi.h" // maxTextureSide
#include "runtime/gs/gs_hw_host.h"
#include "runtime/ps2_control.h"
#include "util/clock.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace core::texswap
{
    namespace
    {
        namespace teximage = rw::teximage;
        using sa_clock::nowMs;

        // gs_hw.h GSHwTexReplacement. The bit below keeps them apart from the keys of a game's own replacements (setOwn), which count from 1
        constexpr uint64_t kOfMods = 1ull << 40, kFullTag = (0xF2F4ull << 48) | kOfMods, kFitTag = (0xF2F5ull << 48) | kOfMods;
        constexpr uint32_t kFirstId = kOwnIds;                                   // of ours in the table
        constexpr uint32_t kKeep = 0xFFFFFFFFu;                                   // "the game's own picture stays"
        constexpr uint8_t kSeeThroughFrom = 2;                                    // per cent: fewer are specks
        constexpr int64_t kUnusedMs = 10000;

        struct Swap // a picture at the size of one of the disc's textures
        {
            uint32_t picture = 0;
            uint16_t width = 0, height = 0;
            bool full = false; // the disc's texture is not see-through anywhere: the picture's own alpha is left out
            bool holes = false; // it is see-through somewhere: so must the picture be
            uint64_t fullKey = 0, fitKey = 0, bytes = 0;
            int64_t lastDrawn = 0;
            enum State { Waiting, There, Failed } state = Waiting;
        };

        Game g_game; // these three: set before, or by the thread before any request
        std::vector<Picture> g_pictures;

        std::mutex g_mutex; // below here
        std::condition_variable g_wake;
        std::vector<Swap> g_swaps;
        std::deque<uint32_t> g_asked;
        uint64_t g_held = 0, g_drawn = 0;
        size_t g_there = 0, g_failed = 0;
        std::string g_state = "reading the disc's textures";

        // The game's own replacements (its button pictures): the renderer has room for one table, so both go into it.
        std::mutex g_tableMutex; // below here
        std::shared_ptr<const GSHwTexReplaceTable> g_modTable, g_ownTable;
        bool g_modsFirst = false;
        void handOver() // under g_tableMutex
        {
            if (!g_modTable || !g_ownTable)
                return gsHwSetTextureReplacements(g_modTable ? g_modTable : g_ownTable);
            auto both = std::make_shared<GSHwTexReplaceTable>(*g_modTable);
            for (const auto &[upload, list] : g_ownTable->byUpload)
            {
                std::vector<GSHwTexReplacement> &to = both->byUpload[upload];
                if (!g_modsFirst)
                {
                    to = list;
                    continue;
                }
                std::vector<GSHwTexReplacement> merged; // ours before "the game's own stays", behind a mod's picture
                for (const GSHwTexReplacement &r : list)
                    if (std::none_of(to.begin(), to.end(), [&](const GSHwTexReplacement &m) { return m.fullKey && (!m.clutHash || m.clutHash == r.clutHash); }))
                        merged.push_back(r);
                merged.insert(merged.end(), to.begin(), to.end());
                to = std::move(merged);
            }
            gsHwSetTextureReplacements(both);
        }
        std::atomic<bool> g_ownChanged{false}, g_running{false}; // g_running: install() was called, the thread is there

        void asked(uint32_t id) // the renderer's thread
        {
            if (id < kFirstId)
                return;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                g_asked.push_back(id - kFirstId);
            }
            g_wake.notify_one();
        }

        std::string variantOf(const std::string &dictionary) { return g_game.variant ? g_game.variant(dictionary) : std::string(); }

        void makeTable()
        {
            const int64_t start = nowMs();
            std::unordered_map<std::string, uint32_t> byName; // "dictionary|name"
            for (uint32_t i = 0; i < g_pictures.size(); ++i)
            {
                const Picture &p = g_pictures[i];
                byName[p.dictionary + "|" + p.name] = i;
                if (p.elsewhere)
                    byName["?" + variantOf(p.dictionary) + "|" + p.name] = i;
            }
            auto table = std::make_shared<GSHwTexReplaceTable>();
            std::map<std::tuple<uint32_t, uint16_t, uint16_t, bool>, uint32_t> swapOf;
            std::vector<Swap> swaps;
            struct Other
            {
                uint64_t pixels, palette;
            };
            std::vector<Other> others; // textures without a picture
            size_t dictionaries = 0, textures = 0, matched = 0;
            const auto add = [&](uint64_t pixels, uint64_t palette, uint32_t id) {
                std::vector<GSHwTexReplacement> &list = table->byUpload[pixels];
                // the same texture in several dictionaries: the renderer cannot tell them apart, the first one's picture is drawn
                if (std::none_of(list.begin(), list.end(), [&](const GSHwTexReplacement &r) { return r.clutHash == palette; }))
                    list.push_back({id == kKeep ? kKeep : kFirstId + id, id == kKeep ? 0 : swaps[id].fullKey, id == kKeep ? 0 : swaps[id].fitKey, palette});
            };
            g_game.dictionaries([&](const std::string &dictionary, const std::vector<uint8_t> &bytes) {
                std::vector<teximage::Ps2Texture> list;
                if (!teximage::listPs2Txd(bytes.data(), bytes.size(), list))
                    return;
                ++dictionaries;
                const std::string elsewhere = "?" + variantOf(dictionary) + "|";
                for (const teximage::Ps2Texture &t : list)
                {
                    ++textures;
                    if (!t.pixelBytes)
                        continue;
                    uint64_t pixels, chained, palette = 0, chainedPalette = 0;
                    gsHwUploadHashes(bytes.data() + t.pixelOffset, static_cast<uint32_t>(t.pixelBytes), pixels, chained);
                    if (t.clutBytes)
                        gsHwUploadHashes(bytes.data() + t.clutOffset, static_cast<uint32_t>(t.clutBytes), palette, chainedPalette);
                    auto p = byName.find(dictionary + "|" + t.name);
                    for (const std::string &anywhere : {std::string("|"), elsewhere})
                        if (p == byName.end())
                            p = byName.find(anywhere + t.name);
                    if (p == byName.end())
                    {
                        others.push_back({pixels, palette});
                        others.push_back({chained, chainedPalette});
                        continue;
                    }
                    ++matched;
                    const teximage::Alpha alpha = teximage::alphaRange(bytes.data(), t);
                    const auto [at, fresh] = swapOf.try_emplace({p->second, static_cast<uint16_t>(t.width), static_cast<uint16_t>(t.height), alpha.full}, static_cast<uint32_t>(swaps.size()));
                    if (fresh)
                    {
                        Swap s;
                        s.picture = p->second;
                        s.width = static_cast<uint16_t>(t.width), s.height = static_cast<uint16_t>(t.height);
                        s.full = alpha.full;
                        s.fullKey = kFullTag | (swaps.size() + 1), s.fitKey = kFitTag | (swaps.size() + 1);
                        s.holes = alpha.clearPercent > kSeeThroughFrom;
                        swaps.push_back(s);
                    }
                    add(pixels, palette, at->second);
                    add(chained, chainedPalette, at->second);
                }
            });
            // A texture without a picture can have the same pixels as one with, in other colours: it keeps its own by its palette
            for (const Other &o : others)
                if (table->byUpload.count(o.pixels))
                    add(o.pixels, o.palette, kKeep);
            for (auto &[pixels, list] : table->byUpload)
                if (list.size() == 1)
                    list.front().clutHash = 0; // nothing to tell apart
            char line[240];
            std::snprintf(line, sizeof line, "%zu of the disc's %zu textures (%zu dictionaries) have a picture, %zu pictures, %lld ms", matched, textures, dictionaries,
                          g_pictures.size(), static_cast<long long>(nowMs() - start));
            std::fprintf(stderr, "[%s] %s\n", g_game.tag, line);
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                g_swaps = std::move(swaps);
                g_state = line;
            }
            gsHwSetTextureReplaceRequest(&asked);
            const std::lock_guard<std::mutex> lock(g_tableMutex);
            g_modTable = table->byUpload.empty() ? nullptr : table;
            handOver();
        }

        // the picture for `s`, handed to the renderer; what it takes of the memory, 0: `why`
        uint64_t applyPicture(const Swap &s, std::string &why)
        {
            try
            {
                teximage::Image img;
                if (!g_pictures[s.picture].read(img, why))
                    return 0;
                if (!img.width || !img.height || img.rgba.size() != size_t{img.width} * img.height)
                    return why = "not a picture", 0;
                if (s.holes && !img.hasAlpha)
                    return why = "it is not see-through, and the game's texture is", 0;
                if (s.full)
                    for (uint32_t &c : img.rgba)
                        c |= 0xFF000000u;
                teximage::fitSide(img.width, img.height, img.rgba, rhi::maxTextureSide());
                const auto pixels = teximage::toPs2(img.rgba);
                const auto mips = std::make_shared<std::vector<uint32_t>>();
                gsHwBuildMipChain(*pixels, img.width, img.height, *mips);
                teximage::Image fit;
                teximage::resample(img, s.width, s.height, fit);
                const auto small = teximage::toPs2(fit.rgba);
                const uint64_t bytes = (pixels->size() + mips->size() + small->size()) * 4u;
                gsHwRegisterHostTextureMips(s.fullKey, img.width, img.height, pixels, mips, true);
                gsHwRegisterHostTextureReloadable(s.fitKey, s.width, s.height, small);
                return bytes;
            }
            catch (const std::exception &e) // no memory left, or a broken file
            {
                why = e.what();
                return 0;
            }
        }

        void answerUpload(uint32_t id)
        {
            Swap s;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                if (id >= g_swaps.size() || g_swaps[id].state == Swap::Failed ||
                    (g_swaps[id].state == Swap::There && !gsHwHostTextureLost(g_swaps[id].fullKey) && !gsHwHostTextureLost(g_swaps[id].fitKey)))
                    return;
                s = g_swaps[id];
            }
            std::string why;
            const bool again = s.state == Swap::There;
            const uint64_t bytes = applyPicture(s, why);
            std::lock_guard<std::mutex> lock(g_mutex);
            Swap &now = g_swaps[id];
            now.lastDrawn = nowMs();
            if (!bytes)
            {
                now.state = Swap::Failed;
                ++g_failed;
                std::fprintf(stderr, "[%s] %s, %s: %s (the game's own stays)\n", g_game.tag, g_pictures[s.picture].from.c_str(), g_pictures[s.picture].name.c_str(), why.c_str());
                return;
            }
            now.state = Swap::There;
            if (!again)
                g_held += bytes, ++g_there, now.bytes = bytes;
        }

        // once a second: what is drawn, and what goes when the memory gets tight
        void tidy()
        {
            uint64_t total = 0;
            auto hits = gsHwTextureReplaceHits(false, total); // counted from the start: the game looks at its own ones there
            std::erase_if(hits, [](auto &h) {
                static std::unordered_map<uint32_t, uint64_t> before;
                const uint64_t was = std::exchange(before[h.first], h.second);
                h.second -= std::min(was, h.second);
                return h.first < kFirstId || !h.second;
            });
            total = 0;
            for (auto &[id, n] : hits)
                id -= kFirstId, total += n;
            static const uint64_t most = teximage::deviceLimitBytes() / 4 * 3;
            std::vector<uint64_t> gone;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                const int64_t now = nowMs();
                g_drawn = total;
                for (const auto &[id, n] : hits)
                    if (id < g_swaps.size())
                        g_swaps[id].lastDrawn = now;
                if (g_held <= most)
                    return;
                std::vector<std::pair<int64_t, uint32_t>> old;
                for (uint32_t i = 0; i < g_swaps.size(); ++i)
                    if (g_swaps[i].state == Swap::There && now - g_swaps[i].lastDrawn > kUnusedMs)
                        old.push_back({g_swaps[i].lastDrawn, i});
                std::sort(old.begin(), old.end());
                for (const auto &[when, i] : old)
                {
                    if (g_held <= most / 4 * 3)
                        break;
                    Swap &s = g_swaps[i];
                    gone.insert(gone.end(), {s.fullKey, s.fitKey});
                    g_held -= s.bytes, --g_there;
                    s.state = Swap::Waiting;
                }
            }
            if (gone.empty())
                return;
            gsHwReleaseHost(gone, {});
            const std::lock_guard<std::mutex> lock(g_tableMutex);
            handOver(); // again: the renderer asks again for what it draws
        }

        void decodeWaiting()
        {
            g_pictures = g_game.pictures();
            if (g_pictures.empty())
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                g_state = "no pictures";
                return;
            }
            makeTable();
            for (int64_t tidied = nowMs();;)
            {
                std::deque<uint32_t> ids;
                {
                    std::unique_lock<std::mutex> lock(g_mutex);
                    g_wake.wait_for(lock, std::chrono::seconds(1), [] { return !g_asked.empty() || g_ownChanged; });
                    ids.swap(g_asked);
                }
                if (g_ownChanged.exchange(false))
                {
                    const std::lock_guard<std::mutex> lock(g_tableMutex);
                    handOver();
                }
                for (const uint32_t id : ids)
                    answerUpload(id);
                if (nowMs() - tidied >= 1000)
                    tidied = nowMs(), tidy();
            }
        }
    }

    void setOwn(std::shared_ptr<const GSHwTexReplaceTable> table, bool modsFirst)
    {
        {
            const std::lock_guard<std::mutex> lock(g_tableMutex);
            g_ownTable = std::move(table);
            g_modsFirst = modsFirst;
            if (!g_modTable || !g_running)
                return handOver();
        }
        { // thousands of entries to put together: not on the caller's time
            const std::lock_guard<std::mutex> lock(g_mutex);
            g_ownChanged = true;
        }
        g_wake.notify_one();
    }

    void setMods(std::shared_ptr<const GSHwTexReplaceTable> table)
    {
        const std::lock_guard<std::mutex> lock(g_tableMutex);
        g_modTable = std::move(table);
        handOver();
    }

    void install(Game game)
    {
        g_running = true;
        g_game = std::move(game);
        gsHwSetReplacementAnisotropy(g_game.anisotropy);
        gsHwSetBlockContentKeys(true); // the PS2 takes 4 and 8-bit textures as 16 and 32-bit ones of another size: known by their blocks only
        ps2control::addCommand("textures", [](const std::string &args, ps2control::Reply reply) {
            if (args == "on" || args == "off")
                gsHwSetTextureReplaceEnabled(args == "on");
            std::lock_guard<std::mutex> lock(g_mutex);
            reply("ok " + g_state + "; read " + std::to_string(g_there) + ", failed " + std::to_string(g_failed) + ", " + std::to_string(g_held >> 20) + " MB, drawn in the last second " + std::to_string(g_drawn));
        });
        std::thread(&decodeWaiting).detach();
    }
}
