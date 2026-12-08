// [sa] Collision for map mods' placements: see sa_mapcol.h.
#include "game/sa_wideids.h" // [sa] wide ids: the model-info table's address
#include "util/clock.h" // sa_clock: the one steady clock
#include "util/bytes.h" // sa_util::le32
#include "game/sa_addr.h" // [sa] game addresses (cleanup F1: the named constants of this file)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_mapcol.h"

#include "game/game_functions.h"
#include "game/sa_diag.h"
#include "game/sa_mapmods.h"
#include "game/sa_mods.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_control.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace gtasa::mapcol
{
    namespace
    {
        // CColStore (the PS2 build): the slot pool object is at gp + 0x1224 ({ColDef *data; u8 *flags (bit 7 = free); ...}); a ColDef is
        // 0x2C bytes, slots 1..(kColSlots - 1): +0 rectangle {minX, maxY, maxX, minY}, +0x26 reference count (s16), +0x28 loaded, +0x29 required this
        // frame, +0x2A always loaded (procedural). CColStore::LoadCollision 0x39F7E0 (pos, flag) runs once a frame (and for teleports):
        // it asks the quad tree of rectangles which slots hold `pos`, then for every slot that is required, always loaded or has a
        // reference count above 0 it requests the collision file (stream id kColBase + slot) and for the others that are loaded it
        // removes it. A model info's collision model (+0x14) holds the model's slot at +0x28 (the level's collision accelerator
        // fills it for every model at boot).
        // The slot rectangles and the quad tree are made once while the level loads (0x3A03B0) and cannot be changed afterwards
        // from outside that function: it does not run to its end in one go (the runtime's scheduler unwinds the call chain in the
        // middle of it), so code after a call to it never sees a finished table. A reference count is a plain field instead: while the
        // player is near a mod's placements the slots of their models get one more reference.
        using ::gtasa::addr::kGp;                                      // src/game/sa_addr.h
        using ::gtasa::addr::worldrender::mapcol::kFnLoadCollision;   // CColStore::LoadCollision
        constexpr uint32_t kPoolPtr = kGp + 0x1224u, kModelInfoPtrs = ::gtasa::wideids::kModelInfoPtrs;
        constexpr int kModelSlots = ::gtasa::wideids::kModelSlots;
        constexpr float kCell = 250.0f;   // placements of one slot are grouped by 250 m cells (one rectangle per group)
        constexpr float kMargin = 150.0f; // a group's rectangle is widened by this much (the game's own: 120 + its point test's 110)
        constexpr float kHold = 120.0f;   // a reference is taken when the position is within this much of the rectangle ...
        constexpr float kDrop = 260.0f;   // ... and given back only when it is farther than this for kDropSeconds
        constexpr double kDropSeconds = 4.0;

        struct Group
        {
            uint32_t slot = 0;
            float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
            int count = 0;
            bool held = false;     // we added a reference
            double lastNear = 0.0; // seconds (steady clock) of the last call within kHold
        };

        std::mutex g_mutex; // the `mapcol` command reads from another thread
        std::vector<Group> g_groups;
        uint32_t g_dataPtr = 0; // the ColDef array the groups were made for (a new one = the store was rebuilt)
        int g_tries = 0, g_callsSinceTry = 0;
        bool g_ready = false;
        std::atomic<int> g_placements{0}, g_noModel{0}, g_noCol{0}, g_always{0}, g_adds{0}, g_drops{0}, g_held{0}, g_calls{0};

        using sa_util::le32; // little endian at p (util/bytes.h; was a file-local rd32)
        float rdf(const uint8_t *p)
        {
            const uint32_t v = le32(p);
            float f;
            std::memcpy(&f, &v, 4);
            return f;
        }
        uint32_t phys(uint32_t a) { return a & 0x1FFFFFFFu; }
        using sa_clock::nowSeconds; // util/clock.h

        // Groups of the enabled mods' placements by (slot, 250 m cell). false: not possible yet (store or models not made).
        bool buildGroups(uint8_t *rdram, uint32_t data, uint32_t flags)
        {
            mods::ModDisc *md = mods::current();
            if (!md)
                return false;
            g_groups.clear();
            g_placements = 0;
            g_noModel = 0;
            g_noCol = 0;
            g_always = 0;
            std::map<std::pair<uint32_t, int64_t>, Group> cells;
            for (const auto &[mod, p] : md->placements())
            {
                if (p.ids.size() != p.pts.size())
                    continue;
                for (size_t i = 0; i < p.pts.size(); ++i)
                {
                    const int id = p.ids[i];
                    if (id < 0 || id >= kModelSlots)
                        continue;
                    g_placements.fetch_add(1);
                    const uint32_t mi = phys(le32(rdram + phys(kModelInfoPtrs) + 4u * static_cast<uint32_t>(id)));
                    if (!mi)
                    {
                        g_noModel.fetch_add(1);
                        continue;
                    }
                    const uint32_t col = phys(le32(rdram + mi + 0x14));
                    if (!col)
                    {
                        g_noCol.fetch_add(1);
                        continue;
                    }
                    const uint32_t slot = (::gtasa::wideids::kColExtra > 0)
                                              ? static_cast<uint32_t>(rdram[col + 0x2A] | (rdram[col + 0x2B] << 8))
                                              : static_cast<uint32_t>(rdram[col + 0x28]);
                    if (slot < 1 || slot >= ::gtasa::wideids::kColSlots || (rdram[flags + slot] & 0x80))
                    {
                        g_noCol.fetch_add(1);
                        continue;
                    }
                    if (rdram[data + slot * 0x2Cu + 0x2A]) // loaded for good (the always-loaded generic files)
                    {
                        g_always.fetch_add(1);
                        continue;
                    }
                    const float x = p.pts[i][0], y = p.pts[i][1];
                    const int64_t cell = static_cast<int64_t>(std::floor(x / kCell)) * 100000 + static_cast<int64_t>(std::floor(y / kCell));
                    Group &g = cells[{slot, cell}];
                    g.slot = slot;
                    g.minX = std::min(g.minX, x - kMargin);
                    g.maxX = std::max(g.maxX, x + kMargin);
                    g.minY = std::min(g.minY, y - kMargin);
                    g.maxY = std::max(g.maxY, y + kMargin);
                    ++g.count;
                }
            }
            for (auto &kv : cells)
                g_groups.push_back(kv.second);
            return g_placements.load() > 0 && g_noCol.load() * 2 < g_placements.load();
        }

        void adjust(uint8_t *rdram, uint32_t data, uint32_t slot, int delta)
        {
            uint8_t *rc = rdram + data + slot * 0x2Cu + 0x26;
            int16_t v = static_cast<int16_t>(rc[0] | rc[1] << 8);
            if (delta < 0 && v <= 0) // (0: the game reset it itself)
                return;
            v = static_cast<int16_t>(v + delta);
            rc[0] = uint8_t(v & 0xFF);
            rc[1] = uint8_t((v >> 8) & 0xFF);
        }

        // before every CColStore::LoadCollision(pos): the slots of the mods' placements near `pos` get a reference
        void update(uint8_t *rdram, float x, float y)
        {
            g_calls.fetch_add(1);
            const uint32_t pool = phys(le32(rdram + phys(kPoolPtr)));
            if (!pool)
                return;
            const uint32_t data = phys(le32(rdram + pool)), flags = phys(le32(rdram + pool + 4));
            if (!data || !flags)
                return;
            std::lock_guard<std::mutex> lock(g_mutex);
            if (data != g_dataPtr) // first call, or the store was made again (a new game): the references went with it
            {
                g_dataPtr = data;
                g_groups.clear();
                g_ready = false;
                g_tries = 0;
                g_callsSinceTry = 1 << 20;
            }
            if (!g_ready)
            {
                if (g_tries >= 12 || ++g_callsSinceTry < 240) // (the models' collision slots are known a little after the store)
                    return;
                g_callsSinceTry = 0;
                ++g_tries;
                g_ready = buildGroups(rdram, data, flags);
                if (g_placements.load() > 0) // (no map mod: nothing to say)
                    std::fprintf(stderr, "[sa-mapcol] try %d: %zu group(s) for %d placement(s) of the mods (no model %d, no collision slot %d, always loaded %d)%s\n", g_tries,
                             g_groups.size(), g_placements.load(), g_noModel.load(), g_noCol.load(), g_always.load(), g_ready ? "" : ", not ready");
                if (!g_ready)
                    return;
            }
            const double now = nowSeconds();
            int held = 0;
            for (Group &g : g_groups)
            {
                const float dx = x < g.minX ? g.minX - x : (x > g.maxX ? x - g.maxX : 0.0f), dy = y < g.minY ? g.minY - y : (y > g.maxY ? y - g.maxY : 0.0f);
                const float d = std::sqrt(dx * dx + dy * dy);
                if (d <= kHold)
                {
                    g.lastNear = now;
                    if (!g.held)
                    {
                        adjust(rdram, data, g.slot, +1);
                        g.held = true;
                        g_adds.fetch_add(1);
                        if (g_adds.load() <= 40)
                            std::fprintf(stderr, "[sa-mapcol] slot %u kept loaded near %.0f,%.0f .. %.0f,%.0f (%d placements)\n", g.slot, g.minX, g.minY, g.maxX, g.maxY, g.count);
                    }
                }
                else if (g.held && d > kDrop && now - g.lastNear > kDropSeconds)
                {
                    adjust(rdram, data, g.slot, -1);
                    g.held = false;
                    g_drops.fetch_add(1);
                }
                held += g.held ? 1 : 0;
            }
            g_held.store(held);
        }

        // CColStore::LoadCollision (pos ptr in a0): our references first, then the original as a tail call (it can be unwound midway)
        PS2_GUEST_CC void loadCollisionHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t pos = phys(GPR_U32(ctx, 4));
            if (pos && pos + 12 <= PS2_RAM_SIZE)
                update(rdram, rdf(rdram + pos), rdf(rdram + pos + 4));
            ps2GameFunction<kFnLoadCollision>(rdram, ctx, runtime);
        }
    }

    bool enabled()
    {
        return sa_env::defaultOn("SA_MAPCOL");
    }

    void install(PS2Runtime &runtime)
    {
        gtasa::diag::health::add("mapcol", "collision files kept loaded near the map mods' placements (SA_MAPCOL=0: off)", enabled());
        if (!enabled())
            return;
        runtime.replaceFunction(kFnLoadCollision, &loadCollisionHook);
        ps2control::addCommand("mapcol", [](const std::string &, ps2control::Reply reply) {
            std::lock_guard<std::mutex> lock(g_mutex);
            std::string out = "ok ready=" + std::to_string(g_ready ? 1 : 0) + " calls=" + std::to_string(g_calls.load()) + " placements=" + std::to_string(g_placements.load()) +
                              " no_model=" + std::to_string(g_noModel.load()) + " no_col=" + std::to_string(g_noCol.load()) + " always=" + std::to_string(g_always.load()) +
                              " groups=" + std::to_string(g_groups.size()) + " held=" + std::to_string(g_held.load()) + " adds=" + std::to_string(g_adds.load()) +
                              " drops=" + std::to_string(g_drops.load());
            for (const Group &g : g_groups)
            {
                char b[160];
                std::snprintf(b, sizeof(b), " ;; slot %u %s %d placements %.0f,%.0f .. %.0f,%.0f", g.slot, g.held ? "held" : "-", g.count, g.minX, g.minY, g.maxX, g.maxY);
                out += b;
            }
            return reply(out);
        });
    }
}
