// [sa] CARS10 live entry moves: see sa_imgmove.h.
#include "game/sa_imgmove.h"

#include "game/sa_addr.h"
#include "game/sa_guest.h"   // the guest RAM view: rd32 / wr32 / inRam
#include "game/sa_trainer.h" // guestAvailable / addFrameCallback: the game thread
#include "game/sa_wideids.h" // CStreamingInfo and the archive table: where this build keeps them
#include "util/env.h"        // environment switches: the one parser (docs/HELPERS.md)
#include "util/str.h"        // sa_util::lower
#include "core/guest/game_function.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <atomic>
#include <cstdio>
#include <iterator>
#include <mutex>

namespace sa::imgmove
{
    namespace
    {
        using sa_guest::inRam;
        using sa_guest::rd32;
        using sa_guest::wr32;
        namespace wid = ::gtasa::wideids;

        constexpr uint32_t kInfoStride = 12u, kInfoFlags = 6u, kInfoArchive = 7u, kInfoPos = 8u; // CStreamingInfo
        constexpr uint32_t kLoadMask = 7u, kStateReading = 3u, kStateFinishing = 4u;            // load state (flags & 7)

        std::mutex g_mutex;
        std::vector<std::vector<Move>> g_pending; // guarded by g_mutex: one group per mods scan
        std::atomic<uint64_t> g_queued{0}, g_done{0}, g_patched{0}, g_missing{0}, g_waits{0};
        std::atomic<bool> g_installed{false};

        // [sa] IMGCHAIN: CStreaming::RequestModelStream (0x2C3460) reads up to 16 requested entries in ONE read: from the first one's
        // place, the sizes added up, following each entry's "next on the disc" (CStreamingInfo +4, int16) that the game made at boot
        // from the archive directory's order. It never checks that the next entry really starts where this one ends. An entry a mod
        // made bigger is served behind the archive (boot: the directory is patched; later: the live moves above), so the read that
        // reached it through its neighbour got other bytes: with Proper Fixes' stream IPLs, law_stream2 and law_stream4 made none of
        // their buildings and the Verona Beach houses showed only their far versions. Every link whose next entry is not
        // right behind this one (other archive, other sector) is cut before the game streams: such entries are read on their own.
        // SA_IMG_CHAIN=0: the game's links as they are.
        using ::gtasa::addr::worldrender::limits::kFnRequestModelStream;
        bool g_chainDirty = true;   // game thread only: positions changed since the last pass
        uint32_t g_chainCalls = 0;  // game thread only
        std::atomic<uint32_t> g_chainCut{0};

        void fixChains()
        {
            uint32_t cut = 0;
            for (uint32_t id = 0; id < wid::kStreamIds; ++id)
            {
                const uint32_t info = wid::kStreamingInfo + kInfoStride * id;
                const int next = sa_guest::rd16s(info + 4u);
                if (next < 0 || static_cast<uint32_t>(next) >= wid::kStreamIds)
                    continue;
                const uint32_t ninfo = wid::kStreamingInfo + kInfoStride * static_cast<uint32_t>(next);
                const uint32_t a = rd32(info + kInfoPos), b = rd32(ninfo + kInfoPos);
                const bool follows = sa_guest::rd8(info + kInfoArchive) == sa_guest::rd8(ninfo + kInfoArchive) && (a & 0xFFFFFu) + (a >> 20) == (b & 0xFFFFFu);
                if (follows || !a || !b)
                    continue; // (an entry without a place yet: the directory is still being read)
                sa_guest::wr16(info + 4u, 0xFFFFu);
                ++cut;
            }
            if (cut)
            {
                g_chainCut += cut;
                std::fprintf(stderr, "[sa-mods] imgchain: %u streaming link(s) to an entry that is not right behind cut (SA_IMG_CHAIN)\n", cut);
            }
        }

        PS2_GUEST_CC void requestModelStreamHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == kFnRequestModelStream && (g_chainDirty || g_chainCalls < 256u)) // the first calls: archives' directories may still come in
            {
                ++g_chainCalls;
                g_chainDirty = false;
                fixChains();
            }
            ps2GameFunction<kFnRequestModelStream>(rdram, ctx, runtime);
        }

        // archives of the game's table whose name is gta3.img or its second-layer copy gta3_1.img (bit per index)
        uint32_t gta3Archives()
        {
            uint32_t mask = 0;
            for (uint32_t i = 0; i < wid::kImageCapacity && i < 32u; ++i)
            {
                const uint32_t at = wid::kImageTable + i * wid::kImageStride;
                if (!inRam(at, 0x20u))
                    break;
                std::string name;
                for (uint32_t k = 0; k < 0x20u; ++k)
                {
                    const char c = static_cast<char>(sa_guest::rd8(at + k));
                    if (!c)
                        break;
                    name.push_back(c);
                }
                if (sa_util::lower(name).find("gta3") != std::string::npos)
                    mask |= 1u << i;
            }
            return mask;
        }

        // one group: every streaming id whose position word is a `from` gets its `to`; false = an id is being read, try later
        bool apply(const std::vector<Move> &group)
        {
            const uint32_t archives = gta3Archives();
            std::vector<std::pair<uint32_t, uint32_t>> hits; // info address, new word
            std::vector<int> found(group.size(), 0);
            for (uint32_t id = 0; id < wid::kStreamIds; ++id)
            {
                const uint32_t info = wid::kStreamingInfo + kInfoStride * id;
                const uint32_t pos = rd32(info + kInfoPos);
                for (size_t m = 0; m < group.size(); ++m)
                {
                    if (pos != group[m].from)
                        continue;
                    const uint32_t word4 = rd32(info + 4u); // bytes 4..7: +6 flags, +7 archive
                    const uint32_t archive = word4 >> (8u * (kInfoArchive - 4u)) & 0xFFu;
                    if (archives && (archive >= 32u || !(archives >> archive & 1u)))
                        continue; // the same place in another archive
                    const uint32_t state = word4 >> (8u * (kInfoFlags - 4u)) & kLoadMask;
                    if (state == kStateReading || state == kStateFinishing)
                        return false;
                    hits.emplace_back(info + kInfoPos, group[m].to);
                    ++found[m];
                }
            }
            for (const auto &[at, word] : hits)
                wr32(at, word);
            for (size_t m = 0; m < group.size(); ++m)
            {
                std::fprintf(stderr, "[sa-mods] livemove %s: streaming info %u sectors at %u -> %u sectors at %u (%d id%s)\n", group[m].name.c_str(), group[m].from >> 20,
                             group[m].from & 0xFFFFFu, group[m].to >> 20, group[m].to & 0xFFFFFu, found[m], found[m] == 1 ? "" : "s");
                if (!found[m])
                    ++g_missing;
            }
            g_patched += hits.size();
            ++g_done;
            g_chainDirty = true; // (the game thread: the next stream request cuts the links that no longer hold)
            return true;
        }

        void frame()
        {
            std::vector<std::vector<Move>> todo;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                todo.swap(g_pending);
            }
            // in scan order: a later scan's move of an entry starts where the earlier one put it, so the first group that
            // has to wait keeps every group behind it waiting too
            size_t k = 0;
            while (k < todo.size() && apply(todo[k]))
                ++k;
            if (k < todo.size())
            {
                ++g_waits;
                std::vector<std::vector<Move>> later(std::make_move_iterator(todo.begin() + static_cast<long>(k)), std::make_move_iterator(todo.end()));
                std::lock_guard<std::mutex> lock(g_mutex);
                for (std::vector<Move> &g : g_pending)
                    later.push_back(std::move(g));
                g_pending.swap(later);
            }
        }
    }

    bool liveMoveOn()
    {
        static const bool on = sa_env::defaultOn("SA_MODS_LIVEMOVE");
        return on;
    }

    bool canRetarget() { return liveMoveOn() && g_installed.load() && ::gtasa::trainer::guestAvailable() && bufferSectors() > 0; }

    uint32_t bufferSectors()
    {
        if (!::gtasa::trainer::guestRam())
            return 0;
        // after the init the variable holds HALF the buffer (the game splits it in two channels; one entry may use both)
        const uint32_t half = rd32(::gtasa::addr::kStreamingBufferHalf);
        return half > 0 && half < 0x1000u ? 2u * half : 0u;
    }

    void queueMoves(std::vector<Move> moves)
    {
        if (moves.empty())
            return;
        ++g_queued;
        std::lock_guard<std::mutex> lock(g_mutex);
        g_pending.push_back(std::move(moves));
    }

    std::string statusFields()
    {
        size_t waiting = 0;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            waiting = g_pending.size();
        }
        return std::string(" livemove=") + (liveMoveOn() ? "on" : "off") + " livemove_buffer=" + std::to_string(bufferSectors()) + " livemove_queued=" + std::to_string(g_queued.load()) +
               " livemove_done=" + std::to_string(g_done.load()) + " livemove_waiting=" + std::to_string(waiting) + " livemove_infos=" + std::to_string(g_patched.load()) +
               " livemove_missing=" + std::to_string(g_missing.load()) + " imgchain_cut=" + std::to_string(g_chainCut.load());
    }

    void installChains(PS2Runtime &runtime)
    {
        if (sa_env::defaultOn("SA_IMG_CHAIN"))
            runtime.replaceFunction(kFnRequestModelStream, &requestModelStreamHook);
    }

    void install()
    {
        if (!liveMoveOn() || g_installed.exchange(true))
            return;
        ::gtasa::trainer::addFrameCallback(frame);
    }
}
