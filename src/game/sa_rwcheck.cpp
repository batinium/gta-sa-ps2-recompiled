// [sa] RenderWare instance guard: see sa_rwcheck.h.
//
// The game state (SLUS_209.46 v1.03, read from the EE code and a live game):
// - CEntity: +0x14 matrix (0: position at +4), +0x18 RwObject (RpAtomic type 1 / RpClump type 2), +0x1C flags (byte 0x1C
//   bit 7 visible), +0x1D (bit 2 / bit 5: not to be deleted by the streaming), +0x22 model index, +0x28 its link in the
//   streaming's instance list.
// - CStreaming::ms_rwObjectInstances (CLinkList<CEntity*> at 0x7FE970: +0 used head, +0xC used tail, +0x18 free head,
//   +0x24 free tail; links {entity, prev, next}): 1000 links on the PS2. CStreaming::AddEntity (0x2C56F0) inserts an
//   entity that got an RwObject; when no link is free it walks the used list from the oldest end and deletes the RwObject
//   of the first entity not marked (entity->DeleteRwObject, vtable +0x28), then inserts again.
// - CEntity::AttachToRwObject (0x22EAF0) stores the RwObject first, then calls AddEntity. The two callers that hand an
//   RwObject from one entity to another attach it before the old owner lets go: CDummyObject::UpdateFromObject (0x1B0970:
//   dummy attaches the object's atomic, then CEntity::DetachFromRwObject 0x22EC70 on the object) and the dummy -> object
//   conversion. With a full instance list the oldest entity can be the old owner itself: its DeleteRwObject destroys the
//   atomic and its frame that the new owner now holds. The new owner keeps a dangling pointer; the freed atomic / frame are
//   handed out again to other entities, two owners update the same frame, and a frame gets linked twice into RenderWare's
//   dirty frame list (RwFrameUpdateObjects adds the root when its private flags say it is not listed). The list becomes a
//   loop and _rwFrameSyncDirty (0x344090 -> 0x343EB0) never returns: the game froze for good.
//   With the PS2's distances the list is rarely full; with a longer detail distance it is full most of the time.
// Guard (SA_RW_SHARED_GUARD=0 off): during AddEntity on a full list, entities that hold the same RwObject as the one
// being added are marked as not to be deleted (byte 0x1D bit 5, restored after the call): the game evicts another one.
// Last line of defence (SA_RW_LOOP_GUARD=0 off): before each dirty-list walk the list is checked; a loop is logged and
// spliced back into a list that holds each frame once.
// SA_RW_CHECK=1: after every RpAtomicDestroy / RpClumpDestroy, the vehicle / building / object / dummy pools are searched
// for another entity still holding it (a dangling RwObject); logged with the deleter and the guest callers. Slow.
// SA_RW_DEBUG=1: one line per guarded AddEntity (where the sharing entity and the game's victim are in the list).
// Clothes texture guard (SA_TXD_GUARD=0 off): the builder can look up a layer in a dictionary that is not loaded, and the
// search then never ends. At that call the dictionary is checked; a broken one is logged and replaced by the dictionary the
// builder is filling, so that one body part gets a copy of an already built texture. SA_TXD_GUARD_TEST=1 takes that path on
// every such call.
// SA_TXD_CHECK=1: before every RwTexDictionaryFindNamedTexture the dictionary's texture list is checked; a broken one (the
// search would never end) is logged with the streaming state. `txdscan` control command: the same check on every TXD slot.
#include "game/sa_rwcheck.h"
#include "game/sa_hook.h" // [sa] sa_hook::replace
#include "game/sa_guest.h" // [sa] bugs3: inSpan / load / store
#include "game/sa_wideids.h" // kStreamingInfo, kTxdBase
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_control.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_set>
#include <vector>

namespace gtasa::rwcheck
{
    namespace
    {
        using ::gtasa::addr::kGp;
        using ::gtasa::addr::kFrameCounter; // CTimer::m_FrameCounter
        using ::gtasa::addr::worldrender::world::kRwInstances; // CStreaming::ms_rwObjectInstances
        // src/game/sa_addr.h: kDirtyFrames (RenderWare's dirty frame list, RwLLLink sentinel: next, prev), kFnFrameSyncDirty
        // (_rwFrameSyncDirty: walks that list, then empties it), kFnAddEntity (CStreaming::AddEntity(entity) -> link or
        // NULL), kFnAtomicDestroy / kFnClumpDestroy (RpAtomicDestroy / RpClumpDestroy), kRaEntityDeleteAtomic / Clump (in
        // CEntity::DeleteRwObject 0x22EDB0, entity in $s0)
        using namespace ::gtasa::addr::byfile::rwcheck;
        constexpr uint8_t kKeepBit = 0x20u; // entity byte 0x1D: AddEntity does not delete this one

        struct Pool
        {
            const char *name;
            uint32_t gpOffset; // CPool* at $gp + this: +0 objects, +4 flag bytes (0x80 free), +8 size
            uint32_t stride;
        };
        constexpr Pool kPools[] = {
            {"vehicle", 0x82Cu, 0xA80u}, {"building", 0x830u, 0x38u}, {"object", 0x834u, 0x19Cu}, {"dummy", 0x838u, 0x38u},
        };

        uint8_t *g_ram = nullptr;
        bool g_sharedGuard = true, g_loopGuard = true, g_check = false, g_debug = false;
        PS2Runtime::RecompiledFunction g_origSync = nullptr, g_origAdd = nullptr, g_origAtomic = nullptr, g_origClump = nullptr;
        std::atomic<uint32_t> g_kept{0}, g_saved{0}, g_full{0}, g_loops{0}, g_stale{0}, g_destroys{0};
        int g_keptLog = 5, g_staleLog = 40;

        // [sa] bugs3: the folded address is bounded too (a & PS2_RAM_MASK in the last 3 bytes copied past the RAM block); no RAM: 0
        uint32_t r32(uint32_t a) { return sa_guest::load<uint32_t>(g_ram, a & PS2_RAM_MASK, sa_guest::inSpan(a & PS2_RAM_MASK, 4)); }
        void w32(uint32_t a, uint32_t v) { sa_guest::store(g_ram, a & PS2_RAM_MASK, sa_guest::inSpan(a & PS2_RAM_MASK, 4), v); }
        float f32(uint32_t a) { return sa_guest::load<float>(g_ram, a & PS2_RAM_MASK, sa_guest::inSpan(a & PS2_RAM_MASK, 4)); }
        uint8_t &u8(uint32_t a) { return g_ram[a & PS2_RAM_MASK]; }

        // words above sp that look like return addresses into the game's code: the callers (and some stale words)
        std::string callers(const R5900Context *ctx)
        {
            std::string out;
            const uint32_t sp = GPR_U32(ctx, 29) & PS2_RAM_MASK;
            int found = 0;
            for (uint32_t off = 0; off < 0x300u && sp + off + 4u <= PS2_RAM_SIZE && found < 12; off += 4u)
            {
                const uint32_t w = r32(sp + off);
                if (w >= ::gtasa::addr::kGuestRamLow && w < ::gtasa::addr::kRaScanEnd && (w & 3u) == 0u)
                {
                    char buf[24];
                    std::snprintf(buf, sizeof(buf), " %x", w);
                    out += buf;
                    ++found;
                }
            }
            return out;
        }

        std::string describe(uint32_t e)
        {
            if (!e)
                return "none";
            const char *pool = "?";
            int index = -1;
            for (const Pool &p : kPools)
            {
                const uint32_t cp = r32(kGp + p.gpOffset);
                const uint32_t base = r32(cp), size = r32(cp + 8);
                if (cp && e >= base && e < base + size * p.stride && (e - base) % p.stride == 0)
                {
                    pool = p.name;
                    index = static_cast<int>((e - base) / p.stride);
                }
            }
            const uint32_t m = r32(e + 0x14);
            const uint32_t pos = m ? m + 0x30 : e + 4;
            char buf[200];
            std::snprintf(buf, sizeof(buf), "%s #%d (0x%x) model %d at %.1f %.1f %.1f flags %08x", pool, index, e,
                          static_cast<int16_t>(r32(e + 0x20) >> 16), f32(pos), f32(pos + 4), f32(pos + 8), r32(e + 0x1C));
            return buf;
        }

        // ---- the fix: AddEntity on a full list must not delete the RwObject being attached
        PS2_GUEST_CC void addEntityHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t entity = GPR_U32(ctx, 4);
            uint32_t kept[8], victim = 0;
            int nKept = 0;
            const bool full = r32(kRwInstances + 0x20) == kRwInstances + 0x24; // free list empty
            if (full)
            {
                g_full.fetch_add(1, std::memory_order_relaxed);
                const uint32_t obj = r32(entity + 0x18);
                if (g_sharedGuard && obj)
                {
                    // the same walk as the game's: used tail -> head (link +0 entity, +4 prev); the game deletes the
                    // first entity without byte 0x1D bit 2 / bit 5
                    uint32_t link = r32(kRwInstances + 0xC + 4);
                    bool first = true;
                    int firstAt = -1, keptAt = -1;
                    uint32_t firstE = 0;
                    for (int i = 0; link && link != kRwInstances && i < 100000 && nKept < 8; ++i, link = r32(link + 4))
                    {
                        const uint32_t other = r32(link);
                        const bool deletable = other && !(u8(other + 0x1D) & (kKeepBit | 0x04u));
                        if (other && other != entity && r32(other + 0x18) == obj && deletable)
                        {
                            u8(other + 0x1D) |= kKeepBit;
                            kept[nKept++] = other;
                            keptAt = i;
                            if (first)
                                victim = other; // without the guard: this one's DeleteRwObject frees `obj`
                        }
                        if (deletable && first)
                        {
                            first = false;
                            firstAt = i;
                            firstE = other;
                        }
                    }
                    if (g_debug && nKept)
                        std::fprintf(stderr, "[sa-rwguard] debug: kept at %d, first deletable at %d (%s%s), entity %s, ra %x\n", keptAt, firstAt,
                                     describe(firstE).c_str(), firstE == entity ? " = the entity" : "", describe(entity).c_str(), GPR_U32(ctx, 31));
                }
            }
            g_origAdd(rdram, ctx, runtime);
            for (int i = 0; i < nKept; ++i)
                u8(kept[i] + 0x1D) &= static_cast<uint8_t>(~kKeepBit);
            if (nKept)
                g_kept.fetch_add(1, std::memory_order_relaxed);
            if (victim)
            {
                g_saved.fetch_add(1, std::memory_order_relaxed);
                if (g_keptLog > 0)
                {
                    --g_keptLog;
                    std::fprintf(stderr, "[sa-rwguard] frame %u: instance list full, the game would have deleted the RwObject 0x%x that %s takes over from %s: kept\n",
                                 r32(kFrameCounter), r32(entity + 0x18), describe(entity).c_str(), describe(victim).c_str());
                }
            }
        }

        // ---- last line of defence: a dirty frame list that loops
        PS2_GUEST_CC void syncHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_loopGuard)
            {
                uint32_t slow = r32(kDirtyFrames), fast = slow;
                bool loop = false;
                for (int i = 0; i < 1000000; ++i)
                {
                    if (fast == kDirtyFrames || r32(fast) == kDirtyFrames)
                        break;
                    fast = r32(r32(fast));
                    slow = r32(slow);
                    if (fast == slow)
                    {
                        loop = true;
                        break;
                    }
                }
                if (loop)
                {
                    // forward: the last new link P before the walk comes back to X (linked twice; its second insertion
                    // overwrote its links). Backward from the tail: the frames X preceded at its first insertion still
                    // point back to it; N0 = the one right after X there. P -> N0 keeps every frame once.
                    std::unordered_set<uint32_t> seen;
                    uint32_t p = kDirtyFrames, x = r32(kDirtyFrames);
                    while (x != kDirtyFrames && seen.insert(x).second && seen.size() < 200000)
                    {
                        p = x;
                        x = r32(x);
                    }
                    uint32_t n0 = kDirtyFrames, b = r32(kDirtyFrames + 4);
                    for (int i = 0; b != x && b != kDirtyFrames && i < 200000; ++i)
                    {
                        n0 = b;
                        b = r32(b + 4);
                    }
                    if (b != x)
                        n0 = kDirtyFrames;
                    w32(p, n0);
                    w32(n0 + 4, p);
                    g_loops.fetch_add(1);
                    const uint32_t f = x - 8u;
                    std::fprintf(stderr, "[sa-rwguard] frame %u: RenderWare's dirty frame list looped (frame 0x%x linked twice, its first atomic 0x%x): "
                                         "repaired - an RwObject was freed while an entity still used it\n",
                                 r32(kFrameCounter), f, r32(f + 0x90) == f + 0x90 ? 0u : r32(f + 0x90) - 8u);
                }
            }
            g_origSync(rdram, ctx, runtime);
        }

        // ---- SA_RW_CHECK=1: dangling RwObjects
        int findUsers(uint32_t obj, uint32_t except, uint32_t *out, int max)
        {
            int n = 0;
            for (const Pool &p : kPools)
            {
                const uint32_t cp = r32(kGp + p.gpOffset);
                if (!cp)
                    continue;
                const uint32_t base = r32(cp), flags = r32(cp + 4), size = r32(cp + 8);
                for (uint32_t i = 0; i < size && n < max; ++i)
                {
                    const uint32_t e = base + i * p.stride;
                    if (!(u8(flags + i) & 0x80u) && e != except && r32(e + 0x18) == obj)
                        out[n++] = e;
                }
            }
            return n;
        }

        void afterDestroy(const char *what, uint32_t obj, uint32_t deleter, const std::string &who, uint32_t ra)
        {
            g_destroys.fetch_add(1, std::memory_order_relaxed);
            uint32_t users[4];
            const int n = findUsers(obj, deleter, users, 4);
            if (n == 0)
                return;
            g_stale.fetch_add(1);
            if (g_staleLog <= 0)
                return;
            --g_staleLog;
            std::fprintf(stderr, "[sa-rwcheck] frame %u: %s 0x%x destroyed (ra %x, callers%s) by %s, still used by:\n", r32(kFrameCounter), what, obj,
                         ra, who.c_str(), describe(deleter).c_str());
            for (int i = 0; i < n; ++i)
                std::fprintf(stderr, "[sa-rwcheck]   %s\n", describe(users[i]).c_str());
        }

        PS2_GUEST_CC void atomicDestroyHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t atomic = GPR_U32(ctx, 4), ra = GPR_U32(ctx, 31);
            const uint32_t deleter = ra == kRaEntityDeleteAtomic ? GPR_U32(ctx, 16) : 0u;
            const std::string who = callers(ctx);
            g_origAtomic(rdram, ctx, runtime);
            afterDestroy("atomic", atomic, deleter, who, ra);
        }

        PS2_GUEST_CC void clumpDestroyHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t clump = GPR_U32(ctx, 4), ra = GPR_U32(ctx, 31);
            const uint32_t deleter = ra == kRaEntityDeleteClump ? GPR_U32(ctx, 16) : 0u;
            const std::string who = callers(ctx);
            g_origClump(rdram, ctx, runtime);
            afterDestroy("clump", clump, deleter, who, ra);
        }

        // ---- SA_TXD_CHECK=1 / txdscan: texture dictionaries
        PS2Runtime::RecompiledFunction g_origTexFind = nullptr;
        std::atomic<uint32_t> g_txdBad{0}, g_txdChecked{0}, g_txdGuarded{0};
        bool g_txdCheck = false, g_txdGuard = true, g_txdGuardTest = false;
        uint32_t txdPool() { return r32(::gtasa::addr::worldrender::drawdist::kTxdPoolPtr); }

        // nullptr: the list ends; else what is wrong with it
        const char *txdProblem(uint32_t dict)
        {
            if (!dict)
                return "null dictionary";
            if ((dict & 3u) || !sa_guest::inSpan(dict & PS2_RAM_MASK, 0x10))
                return "dictionary outside RAM";
            if (u8(dict) != 6u) // rwTEXDICTIONARY
                return "not a texture dictionary";
            const uint32_t head = dict + 8u;
            uint32_t prev = head, l = r32(head);
            for (int n = 0; n < 20000; ++n)
            {
                if (l == head)
                    return nullptr;
                if (!l || (l & 3u) || !sa_guest::inSpan(l & PS2_RAM_MASK, 0x20))
                    return "broken link";
                if (r32(l + 4u) != prev)
                    return "back link does not match";
                prev = l;
                l = r32(l);
            }
            return "list does not end";
        }

        void txdSlotLine(const char *what, int slot)
        {
            const uint32_t pool = txdPool(), size = r32(pool + 8u);
            if (slot < 0 || static_cast<uint32_t>(slot) >= size)
            {
                std::fprintf(stderr, "[sa-txd]   %s slot %d (outside the pool of %u)\n", what, slot, size);
                return;
            }
            const uint32_t def = r32(pool) + 12u * static_cast<uint32_t>(slot);
            const uint32_t info = ::gtasa::wideids::kStreamingInfo + 12u * (::gtasa::wideids::kTxdBase + static_cast<uint32_t>(slot));
            std::fprintf(stderr, "[sa-txd]   %s slot %d: pool flag %02x dict %08x refs/parent %08x, streaming info %08x %08x %08x\n", what, slot,
                         u8(r32(pool + 4u) + static_cast<uint32_t>(slot)), r32(def), r32(def + 4u), r32(info), r32(info + 4u), r32(info + 8u));
        }

        void reportBadFind(R5900Context *ctx, uint32_t dict, const char *why)
        {
            const uint32_t name = GPR_U32(ctx, 5), sp = GPR_U32(ctx, 29);
            char text[33] = {};
            for (int i = 0; i < 32; ++i)
                text[i] = static_cast<char>(u8(name + i));
            std::fprintf(stderr, "[sa-txd] frame %u: %s: find \"%s\" in %08x, ra %x, callers%s\n", r32(kFrameCounter), why, text, dict,
                         GPR_U32(ctx, 31), callers(ctx).c_str());
            std::fprintf(stderr, "[sa-txd]   requested %u priority %u big %u loading_all %u; clothes slot in turn %u\n", r32(kNumRequested),
                         r32(kNumPriority), u8(kLoadingBig), u8(kLoadingAll), r32(kClothesTxdNext));
            for (uint32_t i = 0; i < 4u; ++i)
                txdSlotLine("clothes", static_cast<int16_t>(r32(kClothesTxdSlots + 2u * i) & 0xFFFFu));
            // the clothes builder keeps the slot it is about to read in its frame
            for (uint32_t off = 0xA8u; off <= 0xBCu; off += 4u)
                std::fprintf(stderr, "[sa-txd]   sp+%x = %d\n", off, static_cast<int32_t>(r32(sp + off)));
            for (uint32_t c = 0; c < 2u; ++c)
            {
                const uint32_t ch = kStreamChannels + c * kStreamChannelStride;
                std::string ids;
                for (uint32_t i = 0; i < 16u; ++i)
                    ids += " " + std::to_string(static_cast<int32_t>(r32(ch + 4u * i)));
                std::fprintf(stderr, "[sa-txd]   channel %u state %u ids%s\n", c, r32(ch + kStreamChannelState), ids.c_str());
            }
        }

        PS2_GUEST_CC void texFindHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t dict = GPR_U32(ctx, 4);
            const bool clothes = g_txdGuard && GPR_U32(ctx, 31) == kRaClothesLayerFind;
            if (g_txdCheck || clothes)
            {
                g_txdChecked.fetch_add(1, std::memory_order_relaxed);
                const char *why = txdProblem(dict);
                if (!why && clothes && g_txdGuardTest)
                    why = "test (SA_TXD_GUARD_TEST)";
                if (why && g_txdBad.fetch_add(1) < 12u)
                    reportBadFind(ctx, dict, why);
                // the builder's own output dictionary: it holds the textures built so far, never empty here
                if (const uint32_t out = GPR_U32(ctx, 20); why && clothes && !txdProblem(out) && r32(out + 8u) != out + 8u)
                {
                    if (g_txdGuarded.fetch_add(1) < 12u)
                        std::fprintf(stderr, "[sa-txd] clothes texture not loaded: using an already built one\n");
                    SET_GPR_U32(ctx, 4, out);
                    SET_GPR_U32(ctx, 17, out); // the builder takes the dictionary's first texture when the name is not in it
                }
            }
            g_origTexFind(rdram, ctx, runtime);
        }

        std::string txdScan()
        {
            const uint32_t pool = txdPool();
            if (!pool)
                return "error no TXD pool yet";
            const uint32_t base = r32(pool), flags = r32(pool + 4u), size = r32(pool + 8u);
            uint32_t loaded = 0, bad = 0;
            std::string first;
            for (uint32_t i = 0; i < size && i < ::gtasa::wideids::kTxdSlots; ++i)
            {
                const uint32_t dict = (u8(flags + i) & 0x80u) ? 0u : r32(base + 12u * i);
                if (!dict)
                    continue;
                ++loaded;
                if (const char *why = txdProblem(dict); why && ++bad <= 6u)
                    first += " [slot " + std::to_string(i) + ": " + why + "]";
            }
            return "ok loaded=" + std::to_string(loaded) + " bad=" + std::to_string(bad) + " finds_checked=" + std::to_string(g_txdChecked.load()) +
                   " finds_bad=" + std::to_string(g_txdBad.load()) + first;
        }

        // "[sa-rwguard] cannot hook 0x..." on a failure (game/sa_hook.h)
        bool hook(PS2Runtime &runtime, uint32_t addr, PS2Runtime::RecompiledFunction fn, PS2Runtime::RecompiledFunction &orig)
        {
            return sa_hook::replace(runtime, addr, fn, orig, "rwguard");
        }
    }

    void install(PS2Runtime &runtime)
    {
        g_ram = runtime.memory().getRDRAM();
        g_sharedGuard = !sa_env::off("SA_RW_SHARED_GUARD");
        g_loopGuard = !sa_env::off("SA_RW_LOOP_GUARD");
        g_check = sa_env::is1("SA_RW_CHECK");
        g_debug = sa_env::isSet("SA_RW_DEBUG");
        bool ok = true;
        if (g_sharedGuard)
            ok = hook(runtime, kFnAddEntity, &addEntityHook, g_origAdd) && ok;
        if (g_loopGuard)
            ok = hook(runtime, kFnFrameSyncDirty, &syncHook, g_origSync) && ok;
        if (g_check)
            ok = hook(runtime, kFnAtomicDestroy, &atomicDestroyHook, g_origAtomic) && hook(runtime, kFnClumpDestroy, &clumpDestroyHook, g_origClump) && ok;
        g_txdCheck = sa_env::is1("SA_TXD_CHECK");
        g_txdGuard = sa_env::defaultOn("SA_TXD_GUARD");
        g_txdGuardTest = sa_env::is1("SA_TXD_GUARD_TEST");
        if (g_txdCheck || g_txdGuard)
            ok = hook(runtime, kFnTexDictFindNamed, &texFindHook, g_origTexFind) && ok;
        ps2control::addCommand("txdscan", [](const std::string &, ps2control::Reply reply) { reply(txdScan()); });
        std::fprintf(stderr, "[sa-rwguard] shared RwObject guard %s, dirty frame list guard %s%s%s\n", g_sharedGuard ? "on" : "off (SA_RW_SHARED_GUARD=0)",
                     g_loopGuard ? "on" : "off (SA_RW_LOOP_GUARD=0)", g_check ? ", dangling RwObject check on (SA_RW_CHECK=1)" : "",
                     ok ? "" : " (a hook failed)");
        // rwguard -> ok full=<AddEntity calls on a full instance list> kept=<calls with an RwObject shared> saved=<of them, the game
        // would have deleted it> loops=<repaired lists> stale=<dangling RwObjects (SA_RW_CHECK=1)> destroys=<checked>
        ps2control::addCommand("rwguard", [](const std::string &, ps2control::Reply reply) {
            char buf[200];
            std::snprintf(buf, sizeof(buf), "ok full=%u kept=%u saved=%u loops=%u stale=%u destroys=%u", g_full.load(), g_kept.load(), g_saved.load(),
                          g_loops.load(), g_stale.load(), g_destroys.load());
            reply(buf);
        });
    }
}
