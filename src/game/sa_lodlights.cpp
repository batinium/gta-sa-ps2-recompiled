// [sa] Distant lights (SLUS_209.46 v1.03; $gp = 0x66B0F0): coronas further out, night lamps of far streets and
// buildings, glows of far cars. The idea of the PC's Project2DFX "LOD lights", done with the game's own corona code.
//
// How the game draws its lights (found in the ELF):
// - CCoronas::aCoronas (0x7BFAB0): 64 entries of 0x3C bytes (the PC's CRegisteredCorona: +0 position, +0x0C id
//   (0 = free), +0x10 texture, +0x14 size, +0x1C far clip, +0x20 near clip, +0x2C RGBA, +0x30 faded intensity,
//   +0x31 registered this frame, +0x32 flare type, +0x33 reflection, +0x34 flags (bit 0: no depth test), +0x36,
//   +0x38 attached entity). Textures at 0x7BFA80 (coronastar first), CCoronas::Init 0x299270.
// - CCoronas::RegisterCorona (0x2993F0: a0 id, a1 entity the position is relative to, a2/a3/t0/t1 RGBA, t2 position,
//   t3 texture, f12 size, f13 far clip, f15 near clip ...) ignores a corona whose horizontal distance from the camera
//   is above its far clip, and takes a free entry only while one of the 64 is left.
// - Callers: CEntity::ProcessLightsForEntity (0x29A040) for the 2D effects ("2dfx") of type light of every entity
//   PreRender sees, i.e. only entities in the render list (lamp posts, traffic lights, neon of buildings), far clip
//   from the effect (+0x14); the car code (CAutomobile 0x150DC0 via 0x299380) with 150 x TheCamera.LODDistMultiplier.
//   So a far street has no lamps: its lamp posts are not drawn, and the coronas of those that are end at the
//   effect's far clip (often 60-120 units).
// - CCoronas::Render (0x297040, once a frame from the render loop at 0x246EB8): every used entry -> a camera-facing
//   sprite in the world (CalcScreenCoors 0x11D0E0, sprite 0x3C44F0), size x (1/z), faded out between half its far
//   clip and the far clip.
// - 2D effects of a model: CBaseModelInfo +0x0D count, +0x0E first index into the effect store (0x7A6E70, 0x40 bytes
//   an entry, the effect at +4: +0 offset, +0x0C type (0 light), +0x10 RGBA, +0x14 corona far clip, +0x1C corona size,
//   +0x24 flags (0x20 day, 0x40 night), +0x26 flash type); a loaded atomic's own effects (the 2dfx plugin at
//   $gp+0x13AC of its geometry: a count, then the same 0x40-byte entries) come after the store's and are counted
//   only while the model is loaded (CBaseModelInfo::Get2dEffect 0x290530). On the PS2 disc the store holds 30
//   models' effects and no lights: the lamps all come with the model files, so they exist only while streamed in.
// - Night factor (0x299F10): 1 before 6:00, fades to 0 by 7:00, 0 until 20:00, 1 from 21:00 (clock hours / minutes at
//   $gp+0x6BC / 0x6C0).
//
// What this does:
// - Light distance %: a corona the game registers beyond its far clip but within far clip x the setting is kept on
//   the host as a distant glow instead of being dropped (so the game's 64 entries stay for the near lights, as on the
//   PS2).
// - Distant lights: a model's steady night lights are read while it is streamed in (ProcessLightsForEntity, the pool
//   scan) and kept per model (and in a cache file between runs). Every 60 frames the building, dummy and object pools
//   are scanned for entities of such models; those not handled by the game this frame (no ProcessLightsForEntity)
//   become glows up to the far clip of the view. Cars with their lights on that the game did not PreRender (too far to be drawn) get head /
//   tail glows from their collision box.
// - Drawing: CCoronas::Render runs as it is with the glows in the entries it does not use, then again for the rest
//   in batches of 64 with the game's entries put aside and back after. Glows are sorted nearest first and capped (a glow
//   drawn last frame keeps its place until a new one is clearly nearer, and the list's far end fades out, so glows at
//   the cut do not blink); a far glow keeps a minimum size on screen and fades out towards the far clip.
// - Hand-off: an entity the game processes (its lamp post is drawn) but whose lights get no corona from the game (beyond
//   the light distance) keeps its distant glow, so a lamp stays lit between the light distance and the post's own draw
//   distance instead of going dark there and blinking as the post enters and leaves the render list.
// - When the EE scheduler stops a Render in the middle (a checkpoint), the entries are put back at the next CCoronas
//   call (every CCoronas function that touches the table is hooked for that).
//
// - The points look (shapePoints, 0.1.3): lamps whose post is not drawn shrink to small points, all glows fade with the fog, thin
//   out instead of ending at a hard edge, and switch on one after the other at dusk.
//
// SA_LODLIGHTS=0: nothing hooked. SA_LIGHT_DIST (percent), SA_DISTANT_LIGHTS=0|1, SA_DISTANT_LIGHT_MAX (count) override
// the settings; SA_LODLIGHTS_STABLE=0 the plain nearest-first cut, SA_LODLIGHTS_HANDOFF=0 no hand-off,
// SA_LODLIGHTS_LOOK=old the glows before the points look. Control channel:
// `lodlights` (state, counters, host time), `lodlights reset`, `lodlights probe`, `lodlights stable|handoff|resume 0|1`, `lodlights look old|new`,
// `lodlights trace <frames> <file>` (per frame: the game's entries and the glows drawn).
#include "game/sa_pardraw.h"
#include "game/sa_ramview.h"
#include "game/sa_wideids.h" // [sa] wide ids: the model-info table's address
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/atomic_util.h" // [sa] storeZero / atomicMax (the counters of the state line)
#include "game/sa_lodlights.h"
#include "core/guest/hook.h" // [sa] core::hook::replace
#include "game/sa_moddraw.h" // [sa] ownsRearLamps (DOUBLELAMPS)
#include "game/sa_newids.h" // [sa] effectStore
#include "game/sa_addr.h" // [sa] game addresses (stage 4: the named constants of this file)
#include "game/sa_guest.h" // guest RAM readers (inRam / load / store)
#include "game/sa_diag.h" // [sa] plugin health (docs/REPORTING.md)

#include "runtime/ps2_big_angle.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/settings_rows.h" // settings::Rows
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace gtasa::lodlights
{
    namespace
    {
        using namespace ::gtasa::addr::worldrender::lodlights; // [sa] its game addresses: src/game/sa_addr.h

        constexpr int kNumCoronas = 64;
        constexpr int kWideCoronaCap = 4096; // [sa] D6: PC fastman92 target (64 guest + up to 4032 host overflow)
        constexpr uint32_t kCoronaSize = 0x3Cu;
        constexpr uint32_t kModelInfoPtrs = ::gtasa::wideids::kModelInfoPtrs;
        constexpr int kModelCount = ::gtasa::wideids::kModelSlots;
        constexpr uint32_t kRwPluginOffset = kGp + 0x13ACu;
        constexpr uint32_t kVehPoolPtr = kGp + 0x82Cu, kBuildingPoolPtr = kGp + 0x830u, kObjectPoolPtr = kGp + 0x834u,
                           kDummyPoolPtr = kGp + 0x838u;
        constexpr uint32_t kVehSize = ::gtasa::addr::kVehicleElementSize, kBuildingSize = ::gtasa::addr::kBuildingElementSize, kObjectSize = ::gtasa::addr::kObjectElementSize,
                           kDummySize = ::gtasa::addr::kBuildingElementSize;
        constexpr uint32_t kClockHours = kGp + 0x6BCu, kClockMinutes = kGp + 0x6C0u;
        constexpr uint32_t kOurId = 0xF1000000u; // ids of the glows (above any RAM address the game uses as an id)

        gtasa::RamPtr g_ram; // game/sa_ramview.h
        PS2Runtime::RecompiledFunction g_origRegister = nullptr, g_origRender = nullptr, g_origUpdate = nullptr,
                                       g_origReflections = nullptr, g_origSun = nullptr, g_origUpdateCoors = nullptr,
                                       g_origPair = nullptr, g_origInit = nullptr, g_origProcess = nullptr,
                                       g_origVehPre = nullptr;

        std::atomic<int> g_distPct{kDefaultLightDistance};
        std::atomic<bool> g_distant{false}; // off by default since 0.1.2: the old look was bright balls with no lamp post under them
        std::atomic<int> g_max{kDefaultMaxLights};
        // [sa] NIGHTFLICK: a Render pass cut short by an EE checkpoint resumes later and returns into renderHook, which then
        // draws the batches still to come. Before, the hook gave up: they were missing from that frame (about one night frame
        // in six downtown), so the distant lights and lamp glows blinked. SA_LODLIGHTS_RESUME=0 / `lodlights resume 0`: old.
        // (Deferring checkpoints instead froze the game: Render can wait for something only a checkpoint delivers.)
        std::atomic<bool> g_resume{true};
        std::atomic<uint64_t> g_resumed{0}, g_kept{0}; // passes resumed here / batches drawn after one

        // ---- guest memory --------------------------------------------------------------------------------------
        // this file's RDRAM pointer with sa_guest's bound (every n here is > 0: the same test as the old
        // `a >= 0x100000 && a + n <= PS2_RAM_SIZE`); reads KSEG-fold the address, writes use it as given
        using sa_guest::inRam;
        uint32_t rd32(uint32_t a) { return sa_guest::load<uint32_t>(g_ram, a & sa_guest::kKsegMask, inRam(a & sa_guest::kKsegMask, 4)); }
        uint8_t rd8(uint32_t a) { return sa_guest::load<uint8_t>(g_ram, a & sa_guest::kKsegMask, inRam(a & sa_guest::kKsegMask, 1)); }
        int16_t rd16s(uint32_t a) { return sa_guest::load<int16_t>(g_ram, a & sa_guest::kKsegMask, inRam(a & sa_guest::kKsegMask, 2)); }
        float rdf(uint32_t a)
        {
            const float f = sa_guest::asFloat(rd32(a));
            return std::isfinite(f) ? f : 0.0f;
        }
        void wr32(uint32_t a, uint32_t v) { sa_guest::store(g_ram, a, inRam(a, 4), v); }
        void wrf(uint32_t a, float f) { sa_guest::store(g_ram, a, inRam(a, 4), f); }

        // ---- counters (game thread writes, control thread reads) ------------------------------------------------
        std::atomic<uint64_t> g_frames{0}, g_redirected{0}, g_unwinds{0}, g_passes{0}, g_lateRestores{0};
        std::atomic<int> g_lastRedirect{0}, g_lastLod{0}, g_lastVeh{0}, g_lastDrawn{0}, g_lastWanted{0}, g_lastFree{0},
            g_lastCands{0}, g_learned{0}, g_maxDrawn{0}, g_lastGameUsed{0}, g_lastDeduped{0};
        std::atomic<int64_t> g_hostNs{0}, g_hostNsMax{0}, g_rebuildNs{0};
        std::atomic<uint64_t> g_hostNsSum{0}, g_hostFrames{0};
        std::atomic<double> g_renderUsEma{0.0}; // the whole Render (the game's pass and ours), smoothed
        std::atomic<float> g_night{0.0f};

        // ---- frame state (game thread) -----------------------------------------------------------------------------
        struct Glow
        {
            float p[3];
            uint8_t rgba[4];
            float size;
            float d;
            float rank = 0.0f; // the cap's order (distance, less for a glow drawn last frame)
            bool rest = false;  // points look: the part of a game corona that its own fade takes away
            bool post = false;  // points look: the game draws its lamp post (or car): the glow keeps its halo
        };
        // [sa] The points look: far lamps as small points that shrink, sink into the haze and thin out with the distance (see
        // pointLook()). Only with Distant lights on; SA_LODLIGHTS_LOOK=old / `lodlights look old`: the glows as before.
        std::atomic<bool> g_points{true};
        bool pointLook() { return g_points.load(std::memory_order_relaxed) && g_distant.load(std::memory_order_relaxed); }
        std::vector<Glow> g_frame;   // this frame's glows
        uint32_t g_frameNo = 0;
        std::unordered_map<uint32_t, uint32_t> g_seen; // entity -> frame its lights / PreRender ran (drawing only: buildFrame takes them from Lists::seenNow)
        // [sa] ProcessLightsForEntity running for an entity: its RegisterCorona calls that gave a corona (the game's entry or a
        // redirected glow). An entity drawn but with no corona from the game (beyond the light distance, the lamp post still
        // within its draw distance) keeps its distant glow; it was dropped before, so a lamp went dark between the two ranges and
        // blinked when the lamp post went in and out of the render list at its draw distance. SA_LODLIGHTS_HANDOFF=0: as before.
        std::atomic<bool> g_handoff{true};

        // a Render stopped by the scheduler: what to put back
        struct Pending
        {
            bool slots = false;          // our glows in free entries (clear those still ours)
            bool swapped = false;        // the whole table holds a batch of ours: copy the game's back
            uint8_t saved[kNumCoronas * kCoronaSize];
            uint8_t free[kNumCoronas * kCoronaSize]; // the table before our glows went into its free entries
        };

        // [sa] D6 wide coronas: host overflow beyond the 64 guest slots in kCoronas (0x7BFAB0)
        bool g_lodlightsOn = true;   // !(SA_LODLIGHTS=0)
        bool g_coronasWideOn = true; // !(SA_CORONAS_WIDE=0)
        std::atomic<int> g_wideUsed{0}, g_widePeak{0}, g_wideDropped{0};

        // an overflow entry (or a new corona) lent to guest slot 63, see beginSlot63
        struct Slot63
        {
            bool active = false;
            int64_t idx = -1; // overflow index, -1: a new corona
            uint8_t saved[kCoronaSize];
        };

        // one Render with its passes: where it is, and the caller's return
        struct RenderCont
        {
            enum class Stage { First, Lights, Wide };
            bool out = false;     // a pass is running or suspended
            bool aborted = false; // the table was taken back meanwhile: nothing more to draw, only return to the caller
            Stage stage = Stage::First;
            uint32_t sp = 0, ra = 0, tex = 0;
            size_t next = 0;                                              // the next glow of g_frame
            size_t wideK = 0, wideCount = 0, wideStart = 0, off = 0, n = 0; // the wide-corona batches
            int drawn = 0;
        };

        // What the tick (RegisterCorona, Update, ProcessLights, a car's PreRender) and the drawing (Render, RenderReflections) both use. With
        // Faster frames (game/sa_pardraw.cpp) the drawing runs beside the next tick, so each side has its own: handLightsOver() gives the drawing
        // what the tick collected, takeLightsBack() brings home what Render changed in the wide entries. Otherwise all is in g_game.
        struct Lists
        {
            std::vector<Glow> regs;        // redirected registrations since the last Render
            std::vector<uint32_t> seenNow; // entities whose lights / PreRender ran since the last Render
            uint32_t inProcess = 0;
            bool inProcessHasGlow = false; // its model has steady night lights (a distant glow)
            int processGlows = 0;
            Pending pending;
            Slot63 s63;
            RenderCont rc;
            std::vector<std::array<uint8_t, kCoronaSize>> wideOverflow;
            std::unordered_map<uint32_t, size_t> wideIndex;
            // a Render / Update / RenderReflections cut short by the scheduler goes on from where it stopped at the next frame (else the
            // entries behind the cut would never be reached when every frame is cut)
            size_t wideRenderBatch = 0, wideReflBatch = 0, wideUpdCursor = 0;
        } g_game, g_draw;
        std::vector<std::array<uint8_t, kCoronaSize>> g_wideGiven; // the wide entries as the drawing got them
        Lists &own() { return t_ramView ? g_draw : g_game; }       // t_ramView: the drawing thread (game/sa_ramview.h)
        void sawEntity(uint32_t ent)
        {
            if (std::vector<uint32_t> &now = own().seenNow; now.size() < 65536u)
                now.push_back(ent);
        }
        std::atomic<int> g_wideDrawn{0}; // overflow entries in the Render passes that ran to the end last frame
        std::atomic<int> g_burstCount{0}; // [sa] diagnostic: register N test coronas per frame via `lodlights burst <n>`

        int countGuestCoronas()
        {
            int used = 0;
            for (int i = 0; i < kNumCoronas; ++i)
            {
                const uint32_t id = rd32(kCoronas + kCoronaSize * static_cast<uint32_t>(i) + 0x0Cu);
                if (id != 0u && (id & 0xFF000000u) != kOurId)
                    ++used;
            }
            return used;
        }

        void updateWideCounters()
        {
            const int total = countGuestCoronas() + static_cast<int>(own().wideOverflow.size());
            g_wideUsed.store(total, std::memory_order_relaxed);
            int peak = g_widePeak.load(std::memory_order_relaxed);
            while (total > peak && !g_widePeak.compare_exchange_weak(peak, total, std::memory_order_relaxed))
            {
            }
        }

        void removeWideAt(size_t idx)
        {
            uint32_t id = 0;
            std::memcpy(&id, own().wideOverflow[idx].data() + 0x0Cu, 4);
            if (id != 0u)
                own().wideIndex.erase(id);
            const size_t last = own().wideOverflow.size() - 1u;
            if (idx != last)
            {
                own().wideOverflow[idx] = own().wideOverflow[last];
                uint32_t movedId = 0;
                std::memcpy(&movedId, own().wideOverflow[idx].data() + 0x0Cu, 4);
                if (movedId != 0u)
                    own().wideIndex[movedId] = idx;
            }
            own().wideOverflow.pop_back();
        }

        // [sa] D6: an overflow entry (or an empty one for a new corona) lent to guest slot 63 while a CCoronas function runs on it.
        // A scheduler checkpoint can cut that function short (g_checkpointUnwind): the entry then stays in the slot until the
        // next CCoronas call (restorePending -> finishSlot63), when the function has finished, and only then goes back.
        constexpr uint32_t kSlot63 = kCoronas + static_cast<uint32_t>(kNumCoronas - 1) * kCoronaSize;

        void beginSlot63(int64_t idx)
        {
            std::memcpy(own().s63.saved, g_ram + kSlot63, kCoronaSize);
            if (idx >= 0)
                std::memcpy(g_ram + kSlot63, own().wideOverflow[static_cast<size_t>(idx)].data(), kCoronaSize);
            else
                std::memset(g_ram + kSlot63, 0, kCoronaSize);
            own().s63.idx = idx;
            own().s63.active = true;
        }

        // takes the lent entry back (updated), puts the guest's slot 63 back; true: the overflow entry was freed (swap-removed)
        bool finishSlot63()
        {
            if (!own().s63.active)
                return false;
            own().s63.active = false;
            bool removed = false;
            const uint32_t id = rd32(kSlot63 + 0x0Cu);
            if (own().s63.idx >= 0)
            {
                const size_t i = static_cast<size_t>(own().s63.idx);
                if (i < own().wideOverflow.size())
                {
                    if (id == 0u)
                    {
                        removeWideAt(i);
                        removed = true;
                    }
                    else
                        std::memcpy(own().wideOverflow[i].data(), g_ram + kSlot63, kCoronaSize);
                }
            }
            else if (id != 0u && own().wideIndex.find(id) == own().wideIndex.end() &&
                     static_cast<int>(own().wideOverflow.size()) < kWideCoronaCap - kNumCoronas)
            {
                std::array<uint8_t, kCoronaSize> entry;
                std::memcpy(entry.data(), g_ram + kSlot63, kCoronaSize);
                own().wideIndex[id] = own().wideOverflow.size();
                own().wideOverflow.push_back(entry);
            }
            std::memcpy(g_ram + kSlot63, own().s63.saved, kCoronaSize);
            return removed;
        }

        float camPos(int i)
        {
            const uint32_t m = rd32(kCamMatrixPtr) & 0x1FFFFFFFu;
            return m ? rdf(m + 0x30u + 4u * i) : rdf(kCamPos + 4u * i);
        }

        // the entries holding our glows go free again (only those still carrying our id)
        void clearOurSlots()
        {
            for (int i = 0; i < kNumCoronas; ++i)
            {
                const uint32_t e = kCoronas + kCoronaSize * static_cast<uint32_t>(i);
                if ((rd32(e + 0x0Cu) & 0xFF000000u) != kOurId)
                    continue;
                if (t_ramView) // byte for byte: what stays different goes into the game's table, where the tick may have a corona in that entry by now
                    std::memcpy(g_ram + e, own().pending.free + kCoronaSize * static_cast<uint32_t>(i), kCoronaSize);
                else
                {
                    wr32(e + 0x0Cu, 0);
                    g_ram[e + 0x30u] = 0;
                    g_ram[e + 0x31u] = 0;
                }
            }
        }


        void restorePending()
        {
            if (own().rc.out)
                own().rc.aborted = true;
            finishSlot63();
            if (own().pending.swapped)
            {
                std::memcpy(g_ram + kCoronas, own().pending.saved, sizeof(own().pending.saved));
                own().pending.swapped = false;
                g_lateRestores.fetch_add(1, std::memory_order_relaxed);
            }
            if (own().pending.slots)
            {
                clearOurSlots();
                own().pending.slots = false;
                g_lateRestores.fetch_add(1, std::memory_order_relaxed);
            }
        }

        // one entry of the table as a plain glow (no flare, no reflection, depth tested, no fade by Render)
        void writeEntry(uint32_t e, const Glow &g, uint32_t id, uint32_t tex)
        {
            std::memset(g_ram + e, 0, kCoronaSize);
            wrf(e + 0x00u, g.p[0]);
            wrf(e + 0x04u, g.p[1]);
            wrf(e + 0x08u, g.p[2]);
            wr32(e + 0x0Cu, id);
            wr32(e + 0x10u, tex);
            wrf(e + 0x14u, g.size);
            wrf(e + 0x1Cu, 2.0f * g.d + 50.0f); // Render fades from half its far clip: never reached
            wrf(e + 0x28u, 15.0f);
            if (pointLook()) // a little towards the camera, out of the lamp or the wall (the far models are rough)
                wrf(e + 0x20u, 1.0f + 0.005f * g.d);
            std::memcpy(g_ram + e + 0x2Cu, g.rgba, 4);
            g_ram[e + 0x30u] = g.rgba[3];
            g_ram[e + 0x31u] = 1;
        }

        float nightFactor()
        {
            const float t = static_cast<float>(rd8(kClockHours)) * 60.0f + static_cast<float>(rd8(kClockMinutes));
            if (t < 360.0f)
                return 1.0f;
            if (t < 420.0f)
                return (420.0f - t) / 60.0f;
            if (t < 1200.0f)
                return 0.0f;
            if (t < 1260.0f)
                return (t - 1200.0f) / 60.0f;
            return 1.0f;
        }

        // ---- distant lamps: the pools' entities with night light effects ----------------------------------------
        struct Effect
        {
            float off[3];
            uint8_t rgba[4];
            float size, farClip;
        };
        struct ModelLights
        {
            std::atomic<bool> known{false}; // set last: fx does not change any more (the tick learns while the drawing reads)
            std::vector<Effect> fx;
        };
        std::vector<ModelLights> g_models; // per model id: its night lights from the effect store
        std::mutex g_learnMutex;
        std::atomic<bool> g_modelsReady{false};
        struct Cand
        {
            float p[3];
            uint8_t rgba[4];
            float size, farClip;
            uint32_t entity;
            float born = -10.0f, gone = 0.0f; // seconds (g_now): when it came into the pools; 0: still there
        };
        std::vector<Cand> g_cands;
        constexpr float kLampFade = 0.8f; // points look: seconds a lamp takes to come or go with its part of the map
        float g_now = 0.0f;
        uint32_t g_candFrame = 0;
        float g_candAt[3] = {1e9f, 1e9f, 1e9f};

        // ---- the learned lights, kept between runs (this machine's data folder; read from the user's own disc) ----
        std::string g_cachePath;
        std::atomic<bool> g_cacheDirty{false};
        std::chrono::steady_clock::time_point g_lastSave{};
        constexpr uint32_t kCacheMagic = 0x324C4C53u; // "SLL2"

        void loadCache()
        {
            if (g_cachePath.empty())
                return;
            FILE *f = std::fopen(g_cachePath.c_str(), "rb");
            if (!f)
                return;
            uint32_t magic = 0;
            int loaded = 0;
            if (std::fread(&magic, 4, 1, f) == 1 && magic == kCacheMagic)
            {
                int32_t hdr[2];
                while (std::fread(hdr, 4, 2, f) == 2)
                {
                    if (hdr[0] < 0 || hdr[0] >= kModelCount || hdr[1] < 0 || hdr[1] > 64)
                        break;
                    ModelLights &m = g_models[size_t(hdr[0])];
                    m.fx.resize(size_t(hdr[1]));
                    if (hdr[1] && std::fread(m.fx.data(), sizeof(Effect), size_t(hdr[1]), f) != size_t(hdr[1]))
                    {
                        m.fx.clear();
                        break;
                    }
                    m.known = true;
                    ++loaded;
                }
            }
            std::fclose(f);
            g_learned.store(loaded, std::memory_order_relaxed);
            std::fprintf(stderr, "[sa-lodlights] %d models with lights from %s\n", loaded, g_cachePath.c_str());
        }

        void saveCache()
        {
            if (g_cachePath.empty() || !g_cacheDirty)
                return;
            const auto now = std::chrono::steady_clock::now();
            if (now - g_lastSave < std::chrono::seconds(30))
                return;
            g_lastSave = now;
            g_cacheDirty = false;
            const std::string tmp = g_cachePath + ".tmp";
            FILE *f = std::fopen(tmp.c_str(), "wb");
            if (!f)
                return;
            bool ok = std::fwrite(&kCacheMagic, 4, 1, f) == 1;
            for (int id = 0; ok && id < kModelCount; ++id)
            {
                const ModelLights &m = g_models[size_t(id)];
                if (!m.known || m.fx.empty())
                    continue;
                const int32_t hdr[2] = {id, static_cast<int32_t>(m.fx.size())};
                ok = std::fwrite(hdr, 4, 2, f) == 2 && std::fwrite(m.fx.data(), sizeof(Effect), m.fx.size(), f) == m.fx.size();
            }
            ok = std::fclose(f) == 0 && ok;
            if (ok)
                std::rename(tmp.c_str(), g_cachePath.c_str());
            else
                std::remove(tmp.c_str());
        }

        // the night lights among `count` effects of 0x40 bytes from `first` (the effect at +4 of each)
        void readEffects(uint32_t first, int count, std::vector<Effect> &out)
        {
            for (int i = 0; i < count && i < 32; ++i)
            {
                const uint32_t e = first + static_cast<uint32_t>(i) * 0x40u + 4u;
                if (!inRam(e, 0x30) || rd8(e + 0x0Cu) != 0u)
                    continue; // not a light
                const uint16_t flags = static_cast<uint16_t>(rd8(e + 0x24u) | (rd8(e + 0x25u) << 8));
                if (!(flags & 0x40u))
                    continue; // not lit at night
                if (rd8(e + 0x26u) != 0u)
                    continue; // flashing / switching (traffic signals ...): only the game knows their state
                Effect f;
                for (int k = 0; k < 3; ++k)
                    f.off[k] = rdf(e + 4u * k);
                for (int k = 0; k < 4; ++k)
                    f.rgba[k] = rd8(e + 0x10u + k);
                f.farClip = rdf(e + 0x14u);
                f.size = rdf(e + 0x1Cu);
                if (!(f.size > 0.0f && f.size < 50.0f) || !(f.farClip > 0.0f && f.farClip < 2000.0f) ||
                    std::fabs(f.off[0]) > 200.0f || std::fabs(f.off[1]) > 200.0f || std::fabs(f.off[2]) > 200.0f)
                    continue;
                if (f.rgba[0] + f.rgba[1] + f.rgba[2] < 30)
                    continue;
                out.push_back(f);
            }
        }

        // A model's night lights. Most come with the model file (the atomic's 2dfx plugin), so they can be read only
        // while the model is streamed in: they are kept from then on (and in the cache file) for its far copies.
        const ModelLights &modelLights(int id)
        {
            static const ModelLights none;
            if (id < 0 || id >= kModelCount)
                return none;
            if (g_modelsReady.load(std::memory_order_acquire) && g_models[size_t(id)].known.load(std::memory_order_acquire))
                return g_models[size_t(id)];
            const std::lock_guard<std::mutex> lock(g_learnMutex);
            if (!g_modelsReady.load(std::memory_order_relaxed))
            {
                g_models = std::vector<ModelLights>(kModelCount);
                loadCache();
                g_modelsReady.store(true, std::memory_order_release);
            }
            ModelLights &m = g_models[size_t(id)];
            if (m.known)
                return m;
            const uint32_t mi = rd32(kModelInfoPtrs + 4u * static_cast<uint32_t>(id)) & 0x1FFFFFFFu;
            if (!mi || !inRam(mi, 0x20))
                return none;
            // the count includes the model file's own effects only while it is loaded
            const uint32_t rw = rd32(mi + 0x1Cu) & 0x1FFFFFFFu;
            if (!rw || !inRam(rw, 0x20))
                return none; // not streamed in: look again later
            const int count = rd8(mi + 0x0Du);
            if (count <= 0)
            {
                m.known = true; // loaded, and no effects at all
                return m;
            }
            if (rd8(rw) != 1u)
            {
                m.known = true; // a clump (cars, peds, animated objects): not handled
                return m;
            }
            const uint32_t geom = rd32(rw + 0x18u) & 0x1FFFFFFFu;
            const uint32_t plug = geom && inRam(geom, 4) ? rd32(geom + rd32(kRwPluginOffset)) & 0x1FFFFFFFu : 0u;
            const int rwCount = plug && inRam(plug, 4) ? static_cast<int>(rd32(plug)) : 0;
            const int first = rd16s(mi + 0x0Eu);
            if (first >= 0 && count - rwCount > 0)
                readEffects(gtasa::newids::effectStore() + static_cast<uint32_t>(first) * 0x40u, count - rwCount, m.fx);
            if (rwCount > 0 && rwCount <= 64)
                readEffects(plug, rwCount, m.fx);
            m.known = true;
            if (!m.fx.empty())
            {
                g_cacheDirty = true;
                g_learned.fetch_add(1, std::memory_order_relaxed);
            }
            return m;
        }

        // entity position of an offset: its matrix, else its position + heading
        void entityPoint(uint32_t ent, const float *off, float *out)
        {
            const uint32_t m = rd32(ent + 0x14u) & 0x1FFFFFFFu;
            if (m && inRam(m, 0x40))
            {
                for (int i = 0; i < 3; ++i)
                    out[i] = rdf(m + 4u * i) * off[0] + rdf(m + 0x10u + 4u * i) * off[1] + rdf(m + 0x20u + 4u * i) * off[2] +
                             rdf(m + 0x30u + 4u * i);
                return;
            }
            const float h = rdf(ent + 0x10u), c = ps2AngleCos(h), s = ps2AngleSin(h);
            out[0] = rdf(ent + 4u) + c * off[0] - s * off[1];
            out[1] = rdf(ent + 8u) + s * off[0] + c * off[1];
            out[2] = rdf(ent + 0xCu) + off[2];
        }

        void scanPool(uint32_t poolPtr, uint32_t stride)
        {
            const uint32_t pool = rd32(poolPtr) & 0x1FFFFFFFu;
            if (!pool || !inRam(pool, 0x10))
                return;
            const uint32_t objs = rd32(pool) & 0x1FFFFFFFu, flags = rd32(pool + 4u) & 0x1FFFFFFFu;
            const int n = static_cast<int>(rd32(pool + 8u));
            if (n <= 0 || n > 200000 || !inRam(flags, static_cast<uint32_t>(n)) || !inRam(objs, static_cast<uint32_t>(n) * stride))
                return;
            for (int i = 0; i < n; ++i)
            {
                if (g_ram[flags + static_cast<uint32_t>(i)] & 0x80u)
                    continue; // free
                const uint32_t ent = objs + static_cast<uint32_t>(i) * stride;
                const ModelLights &ml = modelLights(rd16s(ent + 0x22u));
                if (ml.fx.empty())
                    continue;
                if (!(g_ram[ent + 0x1Cu] & 0x80u) || (g_ram[ent + 0x1Du] & 0x02u))
                    continue; // not visible / drawn damaged (a broken lamp)
                for (const Effect &f : ml.fx)
                {
                    Cand c;
                    entityPoint(ent, f.off, c.p);
                    if (!(c.p[2] < 500.0f) || !(std::fabs(c.p[0]) < 4000.0f) || !(std::fabs(c.p[1]) < 4000.0f))
                        continue; // interiors are high above the map
                    std::memcpy(c.rgba, f.rgba, 4);
                    c.size = f.size;
                    c.farClip = f.farClip;
                    c.entity = ent;
                    g_cands.push_back(c);
                }
            }
        }

        // ---- dedupe: one glow per 2-unit cell ----------------------------------------------------------------------
        std::unordered_set<uint64_t> g_cells;
        uint64_t cellKey(const float *p)
        {
            const auto q = [](float v) { return static_cast<uint64_t>(static_cast<int64_t>(std::floor(v * 0.5f)) & 0x1FFFFF); };
            return q(p[0]) | (q(p[1]) << 21) | (q(p[2]) << 42);
        }

        void rebuildCandidates(const float *cam)
        {
            const auto t0 = std::chrono::steady_clock::now();
            std::vector<Cand> old;
            old.swap(g_cands);
            scanPool(kBuildingPoolPtr, kBuildingSize);
            scanPool(kDummyPoolPtr, kDummySize);
            scanPool(kObjectPoolPtr, kObjectSize);
            // the lamps that came since the last scan fade in, those that went fade out; not after a jump
            const float jx = cam[0] - g_candAt[0], jy = cam[1] - g_candAt[1];
            if (pointLook() && !old.empty() && jx * jx + jy * jy < 200.0f * 200.0f)
            {
                std::unordered_map<uint64_t, const Cand *> was;
                for (const Cand &c : old)
                    was.emplace(cellKey(c.p), &c);
                for (Cand &c : g_cands)
                {
                    const auto it = was.find(cellKey(c.p));
                    c.born = it != was.end() && it->second->gone == 0.0f ? it->second->born : g_now;
                    if (it != was.end())
                        was.erase(it);
                }
                for (const auto &[key, c] : was)
                    if (c->gone == 0.0f)
                    {
                        g_cands.push_back(*c);
                        g_cands.back().gone = g_now;
                    }
            }
            for (int i = 0; i < 3; ++i)
                g_candAt[i] = cam[i];
            g_candFrame = g_frameNo;
            saveCache();
            g_lastCands.store(static_cast<int>(g_cands.size()), std::memory_order_relaxed);
            g_rebuildNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count(),
                              std::memory_order_relaxed);
        }

        bool seenRecently(uint32_t ent)
        {
            const auto it = g_seen.find(ent);
            return it != g_seen.end() && g_frameNo - it->second <= 2u;
        }

        // ---- the cap (buildFrame): what was drawn last frame. SA_LODLIGHTS_STABLE=0: the plain nearest-first cut ----
        std::atomic<bool> g_stableCap{true};
        float g_capReach = 0.0f; // the capped list's farthest glow, smoothed
        std::unordered_set<uint64_t> g_capKept;

        // ---- far cars ----------------------------------------------------------------------------------------------
        void addVehicleGlows(const float *cam, const float *fwd, float range, float night)
        {
            const uint32_t pool = rd32(kVehPoolPtr) & 0x1FFFFFFFu;
            if (!pool || !inRam(pool, 0x10))
                return;
            const uint32_t objs = rd32(pool) & 0x1FFFFFFFu, flags = rd32(pool + 4u) & 0x1FFFFFFFu;
            const int n = static_cast<int>(rd32(pool + 8u));
            if (n <= 0 || n > 4096 || !inRam(flags, static_cast<uint32_t>(n)) || !inRam(objs, static_cast<uint32_t>(n) * kVehSize))
                return;
            int added = 0;
            for (int i = 0; i < n; ++i)
            {
                if (g_ram[flags + static_cast<uint32_t>(i)] & 0x80u)
                    continue;
                const uint32_t v = objs + static_cast<uint32_t>(i) * kVehSize;
                if (seenRecently(v) || !(g_ram[v + 0x430u] & 0x40u))
                    continue; // drawn by the game (its own lights), or lights off
                const uint32_t type = rd32(v + 0x5D0u);
                if (type > 2u && type != 9u && type != 10u && type != 11u)
                    continue; // cars, monster trucks, quads, bikes, trailers
                const uint32_t m = rd32(v + 0x14u) & 0x1FFFFFFFu;
                const int id = rd16s(v + 0x22u);
                if (!m || !inRam(m, 0x40) || id < 0 || id >= kModelCount)
                    continue;
                float P[3], R[3], F[3], U[3];
                for (int k = 0; k < 3; ++k)
                {
                    R[k] = rdf(m + 4u * k);
                    F[k] = rdf(m + 0x10u + 4u * k);
                    U[k] = rdf(m + 0x20u + 4u * k);
                    P[k] = rdf(m + 0x30u + 4u * k);
                }
                const float rel[3] = {P[0] - cam[0], P[1] - cam[1], P[2] - cam[2]};
                const float d = std::sqrt(rel[0] * rel[0] + rel[1] * rel[1] + rel[2] * rel[2]);
                if (d < 30.0f || d > range || rel[0] * fwd[0] + rel[1] * fwd[1] + rel[2] * fwd[2] < 0.25f * d)
                    continue;
                const uint32_t mi = rd32(kModelInfoPtrs + 4u * static_cast<uint32_t>(id)) & 0x1FFFFFFFu;
                const uint32_t col = mi && inRam(mi, 0x20) ? rd32(mi + 0x14u) & 0x1FFFFFFFu : 0u;
                float mn[3] = {-1.0f, -2.3f, -0.9f}, mx[3] = {1.0f, 2.3f, 0.9f};
                if (col && inRam(col, 0x18))
                    for (int k = 0; k < 3; ++k)
                    {
                        const float a = rdf(col + 4u * k), b = rdf(col + 0xCu + 4u * k);
                        if (a < b && b - a < 30.0f)
                        {
                            mn[k] = a;
                            mx[k] = b;
                        }
                    }
                // facing: head lamps toward the camera, tail lamps away
                const float face = -(F[0] * rel[0] + F[1] * rel[1] + F[2] * rel[2]) / std::max(d, 1.0f);
                const uint32_t dmg = rd32(v + 0x5F0u);
                const bool bike = type == 9u || type == 10u;
                const float z = mn[2] + 0.4f * (mx[2] - mn[2]);
                const float x = bike ? 0.0f : 0.7f * std::max(std::fabs(mn[0]), std::fabs(mx[0]));
                for (int side = 0; side < (bike ? 1 : 2); ++side)
                {
                    const float sx = side ? -x : x;
                    for (int rear = 0; rear < 2; ++rear)
                    {
                        const float k = rear ? -face : face;
                        if (k <= 0.05f)
                            continue;
                        const int lamp = rear ? (side ? 3 : 2) : (side ? 0 : 1);
                        if (!bike && ((dmg >> (2 * lamp)) & 3u))
                            continue; // broken lamp
                        const float off[3] = {sx, rear ? mn[1] + 0.15f : mx[1] - 0.15f, z};
                        Glow g;
                        for (int a = 0; a < 3; ++a)
                            g.p[a] = P[a] + R[a] * off[0] + F[a] * off[1] + U[a] * off[2];
                        g.d = d;
                        if (rear)
                        {
                            g.rgba[0] = 255; g.rgba[1] = 30; g.rgba[2] = 20;
                        }
                        else
                        {
                            g.rgba[0] = 255; g.rgba[1] = 250; g.rgba[2] = 225;
                        }
                        g.rgba[3] = static_cast<uint8_t>(std::clamp(255.0f * std::min(1.0f, k * 1.5f) * std::max(0.35f, night), 0.0f, 255.0f));
                        g.size = rear ? 0.35f : 0.5f;
                        const uint64_t key = cellKey(g.p);
                        if (g_cells.insert(key).second)
                        {
                            g_frame.push_back(g);
                            ++added;
                        }
                    }
                }
            }
            g_lastVeh.store(added, std::memory_order_relaxed);
        }

        // ---- the points look ---------------------------------------------------------------------------------------
        float g_reach = 0.0f; // glows rank up to here (smoothed over frames)
        struct Halo
        {
            float k, t; // 0 a point .. 1 its own size; when it was drawn last
        };
        std::unordered_map<uint64_t, Halo> g_halo; // per 2-unit cell
        // a light's own number, 0..1: when it switches on at dusk, and how far out it is still drawn when there are too many
        float lampNumber(const float *p)
        {
            uint64_t h = cellKey(p) * 0x9E3779B97F4A7C15ull;
            h ^= h >> 29;
            return static_cast<float>((h * 0xBF58476D1CE4E5B9ull) >> 48) / 65536.0f;
        }

        // Where the glow is in the picture, by the matrix of CSprite::CalcScreenCoors (0x11D0E0): x, y over the depth are 0..1 on the screen
        bool inPicture(const float *p, float &depth)
        {
            float v[3];
            for (uint32_t i = 0; i < 3; ++i)
            {
                const uint32_t m = ::gtasa::addr::eenative::kOccMatrix + 4u * i;
                v[i] = rdf(m) * p[0] + rdf(m + 0x10u) * p[1] + rdf(m + 0x20u) * p[2] + rdf(m + 0x30u);
            }
            depth = v[2];
            return v[2] > 1.0f && v[0] > -0.15f * v[2] && v[0] < 1.15f * v[2] && v[1] > -0.15f * v[2] && v[1] < 1.15f * v[2];
        }

        // Size: a lamp whose post the game draws keeps its halo (perspective alone makes it smaller); without the post a halo
        // looks like a ball in the air, so it shrinks to a point with the square of the distance, and goes over slowly when the
        // post comes or goes. Under about a pixel a glow keeps that size and loses brightness instead. Brightness: what the fog
        // leaves of the land at that depth, so no light stands beyond the last visible ground. Too many: they thin out with the
        // distance (each light by its own number) and fade at the end of the list, instead of a hard edge.
        void shapePoints(size_t cap, float range)
        {
            const float fogStart = std::min(rdf(kFogStart), range - 1.0f);
            size_t n = 0;
            for (Glow g : g_frame)
            {
                float depth;
                if (!inPicture(g.p, depth))
                    continue;
                float bright = std::clamp((range - depth) / (range - fogStart), 0.0f, 1.0f);
                Halo &halo = g_halo.try_emplace(cellKey(g.p), Halo{g.post ? 1.0f : 0.0f, g_now}).first->second;
                const float step = (g_now - halo.t) / kLampFade;
                halo.k = std::clamp(halo.k + (g.post ? step : -step), 0.0f, 1.0f);
                halo.t = g_now;
                const float point = std::clamp(2500.0f / (g.d * g.d), 0.3f, 1.0f); // 50 units: the game's own coronas start to fade there
                g.size *= point + (1.0f - point) * halo.k;
                const float least = 0.003f * g.d; // the texture is soft: a bright core of one or two pixels at 1080 lines
                if (g.size < least)
                {
                    bright *= g.size / least;
                    g.size = least;
                }
                const float a = g.rgba[3] * bright;
                if (a < 4.0f)
                    continue;
                g.rgba[3] = static_cast<uint8_t>(std::min(a, 255.0f));
                g.rank = g.rest ? 0.5f * g.d : g.d * (0.5f + lampNumber(g.p));
                g_frame[n++] = g;
            }
            g_frame.resize(n);
            g_lastWanted.store(static_cast<int>(n), std::memory_order_relaxed);
            float reach = 2.0f * range;
            const auto nearer = [](const Glow &a, const Glow &b) { return a.rank < b.rank; };
            if (n > cap)
            {
                std::nth_element(g_frame.begin(), g_frame.begin() + static_cast<long>(cap), g_frame.end(), nearer);
                reach = g_frame[cap].rank;
                g_frame.resize(cap);
            }
            g_reach = g_reach > 0.0f ? std::min(reach, g_reach * 0.95f + reach * 0.05f) : reach;
            for (Glow &g : g_frame)
                g.rgba[3] = static_cast<uint8_t>(g.rgba[3] * std::clamp((g_reach - g.rank) / (0.25f * g_reach + 1e-3f), 0.0f, 1.0f));
            g_frame.erase(std::remove_if(g_frame.begin(), g_frame.end(), [](const Glow &g) { return g.rgba[3] < 2; }), g_frame.end());
        }

        // ---- the frame's glows --------------------------------------------------------------------------------------
        void buildFrame()
        {
            g_frame.clear();
            g_cells.clear();
            for (const uint32_t ent : own().seenNow)
                g_seen[ent] = g_frameNo - 1u; // before this Render
            own().seenNow.clear();
            const bool points = pointLook();
            static const auto start = std::chrono::steady_clock::now();
            g_now = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count() + 1.0f;
            float cam[3], fwd[3];
            for (int i = 0; i < 3; ++i)
            {
                cam[i] = camPos(i);
                fwd[i] = rdf(kCamMatrix + 0x10u + 4u * i);
            }
            const float fl = std::sqrt(fwd[0] * fwd[0] + fwd[1] * fwd[1] + fwd[2] * fwd[2]);
            if (fl > 1e-4f)
                for (float &f : fwd)
                    f /= fl;
            float range = rdf(kFarClipPlane);
            if (!(range > 50.0f))
                range = 800.0f;
            range = std::min(range, 3000.0f);
            const float night = nightFactor();
            g_night.store(night, std::memory_order_relaxed);
            auto visible = [&](const float *p, float &d) {
                const float r[3] = {p[0] - cam[0], p[1] - cam[1], p[2] - cam[2]};
                d = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
                return d < range && r[0] * fwd[0] + r[1] * fwd[1] + r[2] * fwd[2] > 0.25f * d;
            };

            // the game's own entries first (they are drawn anyway), then the coronas kept from RegisterCorona
            int gameUsed = 0;
            for (int i = 0; i < kNumCoronas; ++i)
            {
                const uint32_t e = kCoronas + kCoronaSize * static_cast<uint32_t>(i);
                if (rd32(e + 0x0Cu) == 0u)
                    continue;
                ++gameUsed;
                const float p[3] = {rdf(e), rdf(e + 4u), rdf(e + 8u)};
                if (!rd32(e + 0x38u))
                    g_cells.insert(cellKey(p));
            }
            g_lastGameUsed.store(gameUsed, std::memory_order_relaxed);
            int redirected = 0, deduped = 0;
            for (Glow g : own().regs)
            {
                if (!visible(g.p, g.d))
                    continue;
                if (!g_cells.insert(cellKey(g.p)).second && !g.rest) // (the rest of a game corona: its cell is taken by that one)
                {
                    ++deduped;
                    continue;
                }
                g_frame.push_back(g);
                ++redirected;
            }
            own().regs.clear();
            g_lastRedirect.store(redirected, std::memory_order_relaxed);

            int lod = 0;
            if (g_distant.load(std::memory_order_relaxed))
            {
                // also by day: models streamed in now teach their lights for the night
                const float dx = cam[0] - g_candAt[0], dy = cam[1] - g_candAt[1];
                if (g_frameNo - g_candFrame >= 60u || dx * dx + dy * dy > 40.0f * 40.0f)
                    rebuildCandidates(cam);
            }
            if (g_distant.load(std::memory_order_relaxed) && night > 0.0f)
            {
                // the player inside: no city lights
                const uint32_t ped = rd32(kPlayerPed) & 0x1FFFFFFFu;
                const uint32_t pm = ped && inRam(ped, 0x20) ? rd32(ped + 0x14u) & 0x1FFFFFFFu : 0u;
                const bool inside = pm && inRam(pm, 0x40) && rdf(pm + 0x38u) > 500.0f;
                if (!inside)
                {
                    for (const Cand &c : g_cands)
                    {
                        float d;
                        if (!visible(c.p, d) || d < 25.0f || seenRecently(c.entity))
                            continue;
                        if (!g_cells.insert(cellKey(c.p)).second)
                        {
                            ++deduped;
                            continue;
                        }
                        Glow g;
                        std::memcpy(g.p, c.p, sizeof(g.p));
                        std::memcpy(g.rgba, c.rgba, 3);
                        float edge = std::clamp((range - d) / (0.2f * range), 0.0f, 1.0f);
                        if (points)
                        {
                            // on and off a little apart from each other at dusk and dawn; slowly in and out with its part of the map
                            edge = std::clamp((night - 0.6f * lampNumber(c.p)) / 0.4f, 0.0f, 1.0f) / night *
                                   std::clamp((g_now - c.born) / kLampFade, 0.0f, 1.0f) *
                                   (c.gone > 0.0f ? std::clamp(1.0f - (g_now - c.gone) / kLampFade, 0.0f, 1.0f) : 1.0f);
                        }
                        g.rgba[3] = static_cast<uint8_t>(std::clamp(255.0f * night * edge, 0.0f, 255.0f));
                        if (g.rgba[3] < 8)
                            continue;
                        g.size = c.size;
                        g.d = d;
                        g_frame.push_back(g);
                        ++lod;
                    }
                }
                addVehicleGlows(cam, fwd, std::min(range, 600.0f), night);
            }
            else
                g_lastVeh.store(0, std::memory_order_relaxed);
            g_lastLod.store(lod, std::memory_order_relaxed);
            g_lastDeduped.store(deduped, std::memory_order_relaxed);

            const size_t cap = static_cast<size_t>(std::clamp(g_max.load(std::memory_order_relaxed), 0, kMaxLightsCap));
            if (points)
            {
                shapePoints(cap, range);
                return;
            }
            g_reach = 0.0f;
            // nearest first, capped; far glows keep a minimum size on screen
            g_lastWanted.store(static_cast<int>(g_frame.size()), std::memory_order_relaxed);
            if (g_frame.size() > cap && g_stableCap)
            {
                // [sa] Measured (Grove Street at midnight, view and light distance 300 %, standing still): ~380 glows wanted, the
                // nearest 128 drawn, ending at ~228 units; the game's registrations change by a few every frame (146 - 156
                // redirected), so the glows around the 128th swapped in and out: 29 of 154 glow positions went on and off at
                // least twice in 60 frames. A glow drawn last frame now ranks at 80 % of its distance (it stays until a new one
                // is clearly nearer), and the glows fade out over the last 15 % of the list's reach (smoothed over frames).
                for (Glow &g : g_frame)
                    g.rank = g_capKept.count(cellKey(g.p)) ? g.d * 0.8f : g.d;
                std::nth_element(g_frame.begin(), g_frame.begin() + static_cast<long>(cap), g_frame.end(),
                                 [](const Glow &a, const Glow &b) { return a.rank < b.rank; });
                g_frame.resize(cap);
                // the list's reach, smoothed over frames; glows fade out over its last 15 % by distance (steady while the view is)
                float reach = 0.0f;
                for (const Glow &g : g_frame)
                    reach = std::max(reach, g.d);
                g_capReach = g_capReach > 0.0f ? g_capReach * 0.9f + reach * 0.1f : reach;
                const float band = 0.15f * g_capReach;
                for (Glow &g : g_frame)
                    g.rgba[3] = static_cast<uint8_t>(g.rgba[3] * std::clamp((g_capReach - g.d) / band, 0.0f, 1.0f));
            }
            else if (g_frame.size() > cap)
            {
                std::nth_element(g_frame.begin(), g_frame.begin() + static_cast<long>(cap), g_frame.end(),
                                 [](const Glow &a, const Glow &b) { return a.d < b.d; });
                g_frame.resize(cap);
            }
            else
                g_capReach = 0.0f;
            g_capKept.clear();
            for (const Glow &g : g_frame)
                g_capKept.insert(cellKey(g.p));
            for (Glow &g : g_frame)
                g.size = std::max(g.size, g.d * 0.0045f);
        }

        // ---- hooks ------------------------------------------------------------------------------------------------
        float lightScale() { return std::clamp(g_distPct.load(std::memory_order_relaxed), kMinLightDistance, kMaxLightDistance) / 100.0f; }

        PS2_GUEST_CC void registerHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            restorePending();
            const float k = g_lodlightsOn ? lightScale() : 1.0f;
            const uint32_t id = GPR_U32(ctx, 4);
            const float farClip = ctx->f[13];
            {
                // [sa] DOUBLELAMPS: a vehicle's rear corona pairs (ids vehicle + 8..11) are not registered for a PC model with rear lamps of
                // its own (sa_moddraw.cpp ownsRearLamps): its lit lamps and glow are the lamps, the corona sat at the disc car's lamp places
                const uint32_t ent = GPR_U32(ctx, 5) & 0x1FFFFFFFu;
                if (ent && id - ent >= 8u && id - ent <= 11u && inRam(ent, 0x40))
                {
                    const int mid = rd16s(ent + 0x22u);
                    const uint32_t mi = mid >= 0 && mid < kModelCount ? rd32(kModelInfoPtrs + 4u * static_cast<uint32_t>(mid)) & 0x1FFFFFFFu : 0u;
                    if (mi && inRam(mi, 0x20) && sa::moddraw::ownsRearLamps(rd32(mi + 4u)))
                    {
                        ctx->pc = GPR_U32(ctx, 31);
                        return;
                    }
                }
            }
            const bool counting = g_lodlightsOn && g_handoff && own().inProcess; // hand-off: does the entity being processed get a corona?
            if (g_lodlightsOn && (k > 1.0f || counting) && id >= ::gtasa::addr::kGuestRamLow && id < kOurId && farClip > 0.0f && GPR_U32(ctx, 9) != 0u &&
                own().regs.size() < 4096u)
            {
                // the corona's position as the game takes it (relative to the entity when there is one)
                float pos[3];
                const uint32_t pp = GPR_U32(ctx, 10) & 0x1FFFFFFFu;
                const float off[3] = {rdf(pp), rdf(pp + 4u), rdf(pp + 8u)};
                const uint32_t ent = GPR_U32(ctx, 5) & 0x1FFFFFFFu;
                if (ent && inRam(ent, 0x40))
                    entityPoint(ent, off, pos);
                else
                    std::memcpy(pos, off, sizeof(pos));
                const float dx = pos[0] - camPos(0), dy = pos[1] - camPos(1);
                const float d2 = dx * dx + dy * dy;
                if (k > 1.0f && d2 > farClip * farClip && d2 <= farClip * farClip * k * k)
                {
                    Glow g;
                    std::memcpy(g.p, pos, sizeof(pos));
                    g.rgba[0] = static_cast<uint8_t>(GPR_U32(ctx, 6));
                    g.rgba[1] = static_cast<uint8_t>(GPR_U32(ctx, 7));
                    g.rgba[2] = static_cast<uint8_t>(GPR_U32(ctx, 8));
                    // fade over the extended range's last quarter; not when the entity has a distant glow that takes over there
                    // (hand-off on, distant lights on)
                    const float d = std::sqrt(d2), far = farClip * k;
                    const bool fade = !(counting && own().inProcessHasGlow && g_distant.load(std::memory_order_relaxed));
                    const float edge = fade ? std::clamp((far - d) / (0.25f * (far - farClip) + 1e-3f), 0.0f, 1.0f) : 1.0f;
                    g.rgba[3] = static_cast<uint8_t>(static_cast<float>(GPR_U32(ctx, 9) & 0xFFu) * edge);
                    g.size = ctx->f[12];
                    g.d = d;
                    g.post = true;
                    if (g.rgba[3] >= 8)
                    {
                        own().regs.push_back(g);
                        ++own().processGlows;
                    }
                    g_redirected.fetch_add(1, std::memory_order_relaxed);
                    ctx->pc = GPR_U32(ctx, 31);
                    return;
                }
                if (d2 <= farClip * farClip)
                    ++own().processGlows; // the game's own corona
                const float d = std::sqrt(d2), h = 0.5f * farClip;
                if (k > 1.0f && d > h && d <= farClip && pointLook())
                {
                    // Render fades the game's corona out from half its far clip to the far clip, where the distant glow starts at full
                    // brightness (a dark ring between them): this glow gives what the fade takes
                    Glow g;
                    std::memcpy(g.p, pos, sizeof(pos));
                    for (int i = 0; i < 3; ++i)
                        g.rgba[i] = static_cast<uint8_t>(GPR_U32(ctx, 6 + i));
                    g.rgba[3] = static_cast<uint8_t>(static_cast<float>(GPR_U32(ctx, 9) & 0xFFu) * (d - h) / h);
                    g.size = ctx->f[12];
                    g.d = d;
                    g.rest = g.post = true;
                    if (g.rgba[3] >= 8)
                        own().regs.push_back(g);
                }
            }
            if (g_coronasWideOn && id != 0u)
            {
                auto it = own().wideIndex.find(id);
                if (it != own().wideIndex.end())
                {
                    beginSlot63(static_cast<int64_t>(it->second));
                    g_origRegister(rdram, ctx, runtime);
                    if (g_checkpointUnwind)
                        return; // finished at the next CCoronas call
                    finishSlot63();
                    updateWideCounters();
                    return;
                }
                bool hasSpaceOrMatch = false;
                for (int i = 0; i < kNumCoronas; ++i)
                {
                    const uint32_t gid = rd32(kCoronas + kCoronaSize * static_cast<uint32_t>(i) + 0x0Cu);
                    if (gid == 0u || gid == id)
                    {
                        hasSpaceOrMatch = true;
                        break;
                    }
                }
                if (!hasSpaceOrMatch)
                {
                    if (static_cast<int>(own().wideOverflow.size()) >= kWideCoronaCap - kNumCoronas)
                    {
                        g_wideDropped.fetch_add(1, std::memory_order_relaxed);
                        ctx->pc = GPR_U32(ctx, 31);
                        return;
                    }
                    beginSlot63(-1);
                    g_origRegister(rdram, ctx, runtime);
                    if (g_checkpointUnwind)
                        return;
                    finishSlot63();
                    updateWideCounters();
                    return;
                }
            }
            g_origRegister(rdram, ctx, runtime);
            updateWideCounters();
        }

        // `lodlights trace <frames> <file>`: per Render, the game's entries (G) and the glows added (D). Diagnostics.
        std::atomic<int> g_traceLeft{0};
        FILE *g_traceFile = nullptr;
        std::mutex g_traceMutex;
        void traceFrame()
        {
            std::lock_guard<std::mutex> lock(g_traceMutex);
            if (!g_traceFile)
                return;
            std::fprintf(g_traceFile, "F %u night=%.2f game=%d drawn=%d redirect=%d lod=%d veh=%d dedup=%d\n", g_frameNo, g_night.load(),
                         g_lastGameUsed.load(), static_cast<int>(g_frame.size()), g_lastRedirect.load(), g_lastLod.load(), g_lastVeh.load(),
                         g_lastDeduped.load());
            for (int i = 0; i < kNumCoronas; ++i)
            {
                const uint32_t e = kCoronas + kCoronaSize * static_cast<uint32_t>(i);
                const uint32_t id = rd32(e + 0x0Cu);
                if (!id || (id & 0xFF000000u) == kOurId)
                    continue;
                std::fprintf(g_traceFile, "G %u %d %08x %.2f %.2f %.2f rgba=%u,%u,%u,%u fade=%u reg=%u far=%.1f ent=%08x\n", g_frameNo, i, id, rdf(e),
                             rdf(e + 4u), rdf(e + 8u), rd8(e + 0x2Cu), rd8(e + 0x2Du), rd8(e + 0x2Eu), rd8(e + 0x2Fu), rd8(e + 0x30u), rd8(e + 0x31u),
                             rdf(e + 0x1Cu), rd32(e + 0x38u));
            }
            for (const Glow &g : g_frame)
                std::fprintf(g_traceFile, "D %u %.2f %.2f %.2f a=%u size=%.2f d=%.1f\n", g_frameNo, g.p[0], g.p[1], g.p[2], g.rgba[3], g.size, g.d);
            if (g_traceLeft.fetch_sub(1) <= 1)
            {
                std::fclose(g_traceFile);
                g_traceFile = nullptr;
            }
        }

        // [sa] D6 wide coronas: the overflow entries from off (at most kNumCoronas) copied into the guest's slots, the rest
        // cleared, for one Render / RenderReflections pass: how many; storeWideBatch copies them back (their state stays theirs)
        size_t loadWideBatch(size_t off)
        {
            std::memset(g_ram + kCoronas, 0, kNumCoronas * kCoronaSize);
            const size_t n = std::min<size_t>(kNumCoronas, own().wideOverflow.size() - off);
            for (size_t i = 0; i < n; ++i)
                std::memcpy(g_ram + kCoronas + i * kCoronaSize, own().wideOverflow[off + i].data(), kCoronaSize);
            return n;
        }
        void storeWideBatch(size_t off, size_t n)
        {
            for (size_t i = 0; i < n; ++i)
                std::memcpy(own().wideOverflow[off + i].data(), g_ram + kCoronas + i * kCoronaSize, kCoronaSize);
        }

        // one pass of the game's Render over the table as it is now, returning to Render's own entry (this hook): false when
        // an EE checkpoint cut it short (the hook returns at once; the pass's return enters the hook again)
        bool renderPass(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const bool resume = g_resume.load(std::memory_order_relaxed);
            ctx->pc = kFnRender;
            SET_GPR_U32(ctx, 31, resume ? kFnRender : own().rc.ra);
            own().rc.out = resume; // before the call: a blocking wait leaves it by an exception
            g_origRender(rdram, ctx, runtime);
            if (g_checkpointUnwind)
            {
                g_unwinds.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            own().rc.out = false;
            return true;
        }

        // what follows a finished pass, then the next batch; false: cut short
        bool renderPasses(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            for (;;)
            {
                if (own().rc.stage == RenderCont::Stage::First)
                {
                    if (own().pending.slots)
                    {
                        clearOurSlots();
                        own().pending.slots = false;
                    }
                    // more passes: the game's table put aside, 64 of ours at a time (and any wide-corona overflow entries)
                    if (own().rc.next >= g_frame.size() && !(g_coronasWideOn && !own().wideOverflow.empty()))
                        return true;
                    std::memcpy(own().pending.saved, g_ram + kCoronas, sizeof(own().pending.saved));
                    own().rc.stage = RenderCont::Stage::Lights;
                }
                else if (own().rc.stage == RenderCont::Stage::Wide)
                {
                    storeWideBatch(own().rc.off, own().rc.n); // Render's per-entry state (off screen, ...) stays with the entry
                    own().rc.drawn += static_cast<int>(own().rc.n);
                    ++own().rc.wideK;
                }
                if (own().rc.stage == RenderCont::Stage::Lights)
                {
                    if (own().rc.next < g_frame.size())
                    {
                        std::memset(g_ram + kCoronas, 0, kNumCoronas * kCoronaSize);
                        for (int i = 0; i < kNumCoronas && own().rc.next < g_frame.size(); ++i, ++own().rc.next)
                            writeEntry(kCoronas + kCoronaSize * static_cast<uint32_t>(i), g_frame[own().rc.next],
                                       kOurId | static_cast<uint32_t>(own().rc.next), own().rc.tex);
                        own().pending.swapped = true;
                        g_passes.fetch_add(1, std::memory_order_relaxed);
                        if (!renderPass(rdram, ctx, runtime))
                            return false;
                        continue;
                    }
                    own().rc.stage = RenderCont::Stage::Wide;
                    own().rc.wideCount = g_coronasWideOn ? (own().wideOverflow.size() + kNumCoronas - 1) / kNumCoronas : 0;
                    own().rc.wideStart = own().rc.wideCount ? own().wideRenderBatch % own().rc.wideCount : 0;
                    own().rc.wideK = 0;
                    own().rc.drawn = 0;
                }
                if (own().rc.wideK >= own().rc.wideCount)
                    break;
                const size_t b = (own().rc.wideStart + own().rc.wideK) % own().rc.wideCount;
                own().rc.off = b * kNumCoronas;
                own().rc.n = loadWideBatch(own().rc.off);
                own().pending.swapped = true;
                g_passes.fetch_add(1, std::memory_order_relaxed);
                own().wideRenderBatch = b + 1; // old path: a cut batch is finished by the scheduler, the next frame starts after it
                if (!renderPass(rdram, ctx, runtime))
                    return false;
            }
            own().wideRenderBatch = 0;
            if (g_coronasWideOn)
                g_wideDrawn.store(own().rc.drawn, std::memory_order_relaxed);
            std::memcpy(g_ram + kCoronas, own().pending.saved, sizeof(own().pending.saved));
            own().pending.swapped = false;
            return true;
        }

        PS2_GUEST_CC void renderHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            // the return of a pass an EE checkpoint had cut short (ra = this entry, same stack): go on where it was
            if (own().rc.out && GPR_U32(ctx, 31) == kFnRender && GPR_U32(ctx, 29) == own().rc.sp)
            {
                own().rc.out = false;
                g_resumed.fetch_add(1, std::memory_order_relaxed);
                if (!own().rc.aborted)
                {
                    const uint64_t before = g_passes.load(std::memory_order_relaxed);
                    const bool done = renderPasses(rdram, ctx, runtime);
                    g_kept.fetch_add(g_passes.load(std::memory_order_relaxed) - before, std::memory_order_relaxed);
                    if (!done)
                        return;
                }
                SET_GPR_U32(ctx, 31, own().rc.ra);
                ctx->pc = own().rc.ra;
                updateWideCounters();
                return;
            }
            own().rc.out = false;
            restorePending();
            ++g_frameNo;
            g_frames.fetch_add(1, std::memory_order_relaxed);
            const auto t0 = std::chrono::steady_clock::now();
            if (g_lodlightsOn)
                buildFrame();
            else
                g_frame.clear();
            if (g_traceLeft.load(std::memory_order_relaxed) > 0)
                traceFrame();
            const uint32_t tex = rd32(kCoronaTex);
            int64_t hostNs = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count();
            own().rc = RenderCont{};
            own().rc.sp = GPR_U32(ctx, 29);
            own().rc.ra = GPR_U32(ctx, 31);
            own().rc.tex = tex;
            size_t &next = own().rc.next;
            int free = 0;
            if (tex && !g_frame.empty())
            {
                // pass 1: the game's entries and ours in the free ones
                std::memcpy(own().pending.free, g_ram + kCoronas, sizeof(own().pending.free));
                for (int i = 0; i < kNumCoronas && next < g_frame.size(); ++i)
                {
                    const uint32_t e = kCoronas + kCoronaSize * static_cast<uint32_t>(i);
                    if (rd32(e + 0x0Cu) != 0u)
                        continue;
                    writeEntry(e, g_frame[next], kOurId | static_cast<uint32_t>(next), tex);
                    ++next;
                    ++free;
                }
                own().pending.slots = next > 0;
            }
            g_lastFree.store(free, std::memory_order_relaxed);
            g_lastDrawn.store(static_cast<int>(g_frame.size()), std::memory_order_relaxed);
            g_maxDrawn.store(std::max(g_maxDrawn.load(std::memory_order_relaxed), static_cast<int>(g_frame.size())), std::memory_order_relaxed);
            if (!tex)
                next = g_frame.size(); // no texture yet: none of ours this frame
            if (!renderPass(rdram, ctx, runtime) || !renderPasses(rdram, ctx, runtime))
                return;
            SET_GPR_U32(ctx, 31, own().rc.ra);
            ctx->pc = own().rc.ra;
            updateWideCounters();
            {
                const double us = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count() / 1000.0;
                g_renderUsEma.store(g_renderUsEma.load(std::memory_order_relaxed) * 0.97 + us * 0.03, std::memory_order_relaxed);
            }
            g_hostNs.store(hostNs, std::memory_order_relaxed);
            g_hostNsSum.fetch_add(static_cast<uint64_t>(hostNs), std::memory_order_relaxed);
            g_hostFrames.fetch_add(1, std::memory_order_relaxed);
            if (hostNs > g_hostNsMax.load(std::memory_order_relaxed))
                g_hostNsMax.store(hostNs, std::memory_order_relaxed);
            // forget entities not seen for a while
            if ((g_frameNo & 255u) == 0u)
                for (auto it = g_seen.begin(); it != g_seen.end();)
                    it = g_frameNo - it->second > 8u ? g_seen.erase(it) : std::next(it);
            if ((g_frameNo & 255u) == 0u)
                for (auto it = g_halo.begin(); it != g_halo.end();)
                    it = g_now - it->second.t > 1.0f ? g_halo.erase(it) : std::next(it);
        }

        PS2_GUEST_CC void processLightsHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            restorePending();
            const uint32_t ent = GPR_U32(ctx, 4) & 0x1FFFFFFFu;
            if (!g_handoff)
                sawEntity(ent);
            own().inProcessHasGlow = g_distant.load(std::memory_order_relaxed) && inRam(ent, 0x40) &&
                                 !modelLights(rd16s(ent + 0x22u)).fx.empty(); // streamed in right now: learn its lights
            own().inProcess = ent;
            own().processGlows = 0;
            g_origProcess(rdram, ctx, runtime);
            own().inProcess = 0;
            if (g_handoff && own().processGlows > 0 && !g_checkpointUnwind)
                sawEntity(ent); // the game drew its lights (or we did for it): no distant glow
            else if (g_handoff && g_checkpointUnwind)
                sawEntity(ent); // stopped in the middle: as before
        }

        PS2_GUEST_CC void vehPreRenderHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            sawEntity(GPR_U32(ctx, 4) & 0x1FFFFFFFu);
            g_origVehPre(rdram, ctx, runtime);
        }

        // the other CCoronas functions that use the table: put it back first
        PS2_GUEST_CC void updateHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            restorePending();
            g_origUpdate(rdram, ctx, runtime);
            if (g_checkpointUnwind)
                return; // cut short by the scheduler: the overflow entries wait for the next frame
            if (g_coronasWideOn && !own().wideOverflow.empty())
            {
                if (const auto updateOne = runtime->lookupFunction(kFnCoronaUpdateOne))
                {
                    const uint32_t ra = GPR_U32(ctx, 31);
                    // from the cursor to the end, then from the start to the cursor (see own().wideUpdCursor)
                    const size_t start = std::min(own().wideUpdCursor, own().wideOverflow.size());
                    for (int phase = 0; phase < 2; ++phase)
                    {
                        size_t i = phase == 0 ? start : 0;
                        while (i < (phase == 0 ? own().wideOverflow.size() : std::min(start, own().wideOverflow.size())))
                        {
                            beginSlot63(static_cast<int64_t>(i));
                            ctx->pc = kFnCoronaUpdateOne;
                            SET_GPR_U32(ctx, 4, kSlot63);
                            SET_GPR_U32(ctx, 31, ra);
                            updateOne(rdram, ctx, runtime);
                            if (g_checkpointUnwind)
                            {
                                own().wideUpdCursor = i + 1; // the entry stays lent to slot 63 until the next CCoronas call finishes it
                                return;
                            }
                            if (!finishSlot63())
                                ++i;
                        }
                    }
                    own().wideUpdCursor = 0;
                }
            }
            updateWideCounters();
            const int burst = g_burstCount.load(std::memory_order_relaxed);
            if (burst > 0 && !g_checkpointUnwind)
            {
                // diagnostic (`lodlights burst <n>`): n lit test coronas (ids 0x55000000+i) in the overflow table, a grid 65 m in
                // front of the camera, kept registered every frame. Built by hand (the entry format lodlights' own glows use):
                // calling RegisterCorona from here would leave $sp wrong when a scheduler checkpoint cuts the call short.
                const uint32_t m = rd32(kCamMatrixPtr) & 0x1FFFFFFFu;
                const float cx = camPos(0), cy = camPos(1), cz = camPos(2);
                const float fx = m ? rdf(m + 0x10u) : 0.0f, fy = m ? rdf(m + 0x14u) : 1.0f, fz = m ? rdf(m + 0x18u) : 0.0f;
                const float rx = m ? rdf(m + 0x00u) : 1.0f, ry = m ? rdf(m + 0x04u) : 0.0f, rz = m ? rdf(m + 0x08u) : 0.0f;
                // test corona i: row i / 40 of 40, 1.5 m apart, from 40 m ahead; 2.5 m apart sideways, 1.5 m up
                auto testGlow = [&](int i) {
                    const int col = i % 40 - 20, row = i / 40;
                    Glow g;
                    g.p[0] = cx + fx * (40.0f + row * 1.5f) + rx * (col * 2.5f);
                    g.p[1] = cy + fy * (40.0f + row * 1.5f) + ry * (col * 2.5f);
                    g.p[2] = cz + fz * (40.0f + row * 1.5f) + rz * (col * 2.5f) + 1.5f;
                    g.rgba[0] = 255, g.rgba[1] = 200, g.rgba[2] = 90, g.rgba[3] = 255;
                    g.size = 1.6f;
                    g.d = 300.0f;
                    return g;
                };
                const uint32_t tex = rd32(kCoronaTex);
                if (tex)
                {
                    uint8_t savedSlot[kCoronaSize];
                    std::memcpy(savedSlot, g_ram + kSlot63, kCoronaSize);
                    for (int i = 0; i < burst; ++i)
                    {
                        const uint32_t id = 0x55000000u + static_cast<uint32_t>(i);
                        if (!g_coronasWideOn) // SA_CORONAS_WIDE=0: the same test coronas in the free guest slots (64 at most)
                        {
                            int slot = -1;
                            for (int k = 0; k < kNumCoronas && slot < 0; ++k)
                                if (rd32(kCoronas + kCoronaSize * static_cast<uint32_t>(k) + 0x0Cu) == id)
                                    slot = k;
                            if (slot >= 0)
                            {
                                g_ram[kCoronas + kCoronaSize * static_cast<uint32_t>(slot) + 0x31u] = 1;
                                continue;
                            }
                            for (int k = 0; k < kNumCoronas && slot < 0; ++k)
                                if (rd32(kCoronas + kCoronaSize * static_cast<uint32_t>(k) + 0x0Cu) == 0u)
                                    slot = k;
                            if (slot < 0)
                            {
                                g_wideDropped.fetch_add(1, std::memory_order_relaxed);
                                break;
                            }
                            const Glow g = testGlow(i);
                            writeEntry(kCoronas + kCoronaSize * static_cast<uint32_t>(slot), g, id, tex);
                            continue;
                        }
                        auto it = own().wideIndex.find(id);
                        if (it == own().wideIndex.end())
                        {
                            if (static_cast<int>(own().wideOverflow.size()) >= kWideCoronaCap - kNumCoronas)
                                break;
                            const Glow g = testGlow(i);
                            writeEntry(kSlot63, g, id, tex);
                            std::array<uint8_t, kCoronaSize> entry;
                            std::memcpy(entry.data(), g_ram + kSlot63, kCoronaSize);
                            own().wideIndex[id] = own().wideOverflow.size();
                            own().wideOverflow.push_back(entry);
                        }
                        else
                            own().wideOverflow[it->second][0x31] = 1; // registered again this frame
                    }
                    std::memcpy(g_ram + kSlot63, savedSlot, kCoronaSize);
                }
            }
            if (g_checkpointUnwind)
                return;
        }

        PS2_GUEST_CC void reflectionsHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            restorePending();
            g_origReflections(rdram, ctx, runtime);
            if (g_coronasWideOn && !own().wideOverflow.empty() && !g_checkpointUnwind)
            {
                std::memcpy(own().pending.saved, g_ram + kCoronas, sizeof(own().pending.saved));
                const uint32_t ra = GPR_U32(ctx, 31);
                const size_t nb = (own().wideOverflow.size() + kNumCoronas - 1) / kNumCoronas;
                const size_t startB = nb ? own().wideReflBatch % nb : 0;
                for (size_t k = 0; k < nb; ++k)
                {
                    const size_t b = (startB + k) % nb;
                    const size_t off = b * kNumCoronas;
                    const size_t n = loadWideBatch(off);
                    own().pending.swapped = true;
                    ctx->pc = kFnReflections;
                    SET_GPR_U32(ctx, 31, ra);
                    g_origReflections(rdram, ctx, runtime);
                    if (g_checkpointUnwind)
                    {
                        own().wideReflBatch = b + 1;
                        return;
                    }
                    storeWideBatch(off, n);
                }
                own().wideReflBatch = 0;
                std::memcpy(g_ram + kCoronas, own().pending.saved, sizeof(own().pending.saved));
                own().pending.swapped = false;
            }
        }

        PS2_GUEST_CC void updateCoorsHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            restorePending();
            const uint32_t id = GPR_U32(ctx, 4);
            if (g_coronasWideOn && id != 0u)
            {
                auto it = own().wideIndex.find(id);
                if (it != own().wideIndex.end())
                {
                    beginSlot63(static_cast<int64_t>(it->second));
                    g_origUpdateCoors(rdram, ctx, runtime);
                    if (g_checkpointUnwind)
                        return;
                    finishSlot63();
                    return;
                }
            }
            g_origUpdateCoors(rdram, ctx, runtime);
        }

        PS2_GUEST_CC void initHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            restorePending();
            own().s63.active = false;
            own().wideOverflow.clear();
            own().wideIndex.clear();
            g_wideUsed.store(0, std::memory_order_relaxed);
            g_origInit(rdram, ctx, runtime);
        }

#define SA_LODLIGHTS_GUARD(name, orig)                                                        \
    PS2_GUEST_CC void name(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)            \
    {                                                                                         \
        restorePending();                                                                     \
        orig(rdram, ctx, runtime);                                                            \
    }
        SA_LODLIGHTS_GUARD(sunHook, g_origSun)
        SA_LODLIGHTS_GUARD(pairHook, g_origPair)
#undef SA_LODLIGHTS_GUARD

        bool hook(PS2Runtime &runtime, uint32_t addr, PS2Runtime::RecompiledFunction fn, PS2Runtime::RecompiledFunction &orig)
        {
            return core::hook::replace(runtime, addr, fn, orig, "lodlights", "lodlights");
        }

        std::string probe()
        {
            // a read from the control thread: the game may change things meanwhile (diagnostics only)
            std::string out = "ok coronas:";
            int used = 0;
            for (int i = 0; i < kNumCoronas; ++i)
            {
                const uint32_t e = kCoronas + kCoronaSize * static_cast<uint32_t>(i);
                if (rd32(e + 0x0Cu))
                    ++used;
            }
            char b[256];
            std::snprintf(b, sizeof(b), " used=%d", used);
            out += b;
            int shown = 0, models = 0, lights = 0, loadedFx = 0, shownRw = 0;
            for (int id = 0; id < kModelCount; ++id)
            {
                const uint32_t mi = rd32(kModelInfoPtrs + 4u * static_cast<uint32_t>(id)) & 0x1FFFFFFFu;
                if (!mi || !inRam(mi, 0x20) || rd8(mi + 0x0Du) == 0)
                    continue;
                const uint32_t rw = rd32(mi + 0x1Cu) & 0x1FFFFFFFu;
                if (rw && inRam(rw, 0x20) && rd8(rw) == 1u)
                {
                    const uint32_t geom = rd32(rw + 0x18u) & 0x1FFFFFFFu;
                    const uint32_t plug = geom ? rd32(geom + rd32(kRwPluginOffset)) & 0x1FFFFFFFu : 0u;
                    if (plug && inRam(plug, 0x48) && rd32(plug) > 0 && rd32(plug) < 64)
                    {
                        ++loadedFx;
                        const uint32_t e = plug + 4u;
                        if (rd8(e + 0x0Cu) == 0 && shownRw < 6)
                        {
                            ++shownRw;
                            std::snprintf(b, sizeof(b), " | rw id=%d n=%d/%u off=%.2f,%.2f,%.2f rgba=%u,%u,%u,%u far=%.1f range=%.1f size=%.2f flags=%x flash=%u",
                                          id, rd8(mi + 0x0Du), rd32(plug), rdf(e), rdf(e + 4u), rdf(e + 8u), rd8(e + 0x10u), rd8(e + 0x11u),
                                          rd8(e + 0x12u), rd8(e + 0x13u), rdf(e + 0x14u), rdf(e + 0x18u), rdf(e + 0x1Cu),
                                          rd8(e + 0x24u) | (rd8(e + 0x25u) << 8), rd8(e + 0x26u));
                            out += b;
                        }
                    }
                }
                if (rd16s(mi + 0x0Eu) < 0)
                    continue;
                ++models;
                const uint32_t e = gtasa::newids::effectStore() + static_cast<uint32_t>(rd16s(mi + 0x0Eu)) * 0x40u + 4u;
                if (rd8(e + 0x0Cu) == 0)
                    ++lights;
                if (shown < 6 && rd8(e + 0x0Cu) == 0)
                {
                    ++shown;
                    std::snprintf(b, sizeof(b), " | id=%d n=%d rw=%x off=%.2f,%.2f,%.2f rgba=%u,%u,%u,%u far=%.1f range=%.1f size=%.2f flags=%x flash=%u",
                                  id, rd8(mi + 0x0Du), rd32(mi + 0x1Cu), rdf(e), rdf(e + 4u), rdf(e + 8u), rd8(e + 0x10u), rd8(e + 0x11u),
                                  rd8(e + 0x12u), rd8(e + 0x13u), rdf(e + 0x14u), rdf(e + 0x18u), rdf(e + 0x1Cu),
                                  rd8(e + 0x24u) | (rd8(e + 0x25u) << 8), rd8(e + 0x26u));
                    out += b;
                }
            }
            std::snprintf(b, sizeof(b), " | store_models=%d first_is_light=%d loaded_with_rw_fx=%d", models, lights, loadedFx);
            out += b;
            out += " | learned:";
            for (int id = 0; id < static_cast<int>(g_models.size()); ++id)
                if (g_models[size_t(id)].known && !g_models[size_t(id)].fx.empty())
                {
                    int inPools[3] = {0, 0, 0};
                    const uint32_t ptrs[3] = {kBuildingPoolPtr, kDummyPoolPtr, kObjectPoolPtr}, strides[3] = {kBuildingSize, kDummySize, kObjectSize};
                    for (int k = 0; k < 3; ++k)
                    {
                        const uint32_t pool = rd32(ptrs[k]) & 0x1FFFFFFFu;
                        const uint32_t objs = rd32(pool) & 0x1FFFFFFFu, flags = rd32(pool + 4u) & 0x1FFFFFFFu;
                        const int n = static_cast<int>(rd32(pool + 8u));
                        for (int i = 0; i < n && i < 200000; ++i)
                            if (!(rd8(flags + static_cast<uint32_t>(i)) & 0x80u) && rd16s(objs + static_cast<uint32_t>(i) * strides[k] + 0x22u) == id)
                                ++inPools[k];
                    }
                    std::snprintf(b, sizeof(b), " %d(fx%zu b%d d%d o%d)", id, g_models[size_t(id)].fx.size(), inPools[0], inPools[1], inPools[2]);
                    out += b;
                }
            return out;
        }
    }

    void setLightDistancePercent(int percent) { g_distPct.store(std::clamp(percent, kMinLightDistance, kMaxLightDistance)); }
    void setDistantLights(bool on) { g_distant.store(on); }
    void setMaxDistantLights(int n) { g_max.store(std::clamp(n, 0, kMaxLightsCap)); }
    void setCacheFile(const std::string &path) { g_cachePath = path; }

    void handLightsOver()
    {
        if (!g_lodlightsOn && !g_coronasWideOn)
            return;
        restorePending(); // what a cut call left half done in the game's table
        g_draw.regs.swap(g_game.regs);
        g_game.regs.clear();
        g_draw.seenNow.insert(g_draw.seenNow.end(), g_game.seenNow.begin(), g_game.seenNow.end());
        g_game.seenNow.clear();
        g_draw.rc = RenderCont{};
        g_draw.pending.slots = g_draw.pending.swapped = false;
        g_draw.s63.active = false;
        g_draw.wideOverflow = g_game.wideOverflow;
        g_draw.wideIndex = g_game.wideIndex;
        g_wideGiven = g_game.wideOverflow;
    }

    void takeLightsBack()
    {
        for (size_t i = 0; i < g_wideGiven.size() && i < g_draw.wideOverflow.size(); ++i)
        {
            const auto &was = g_wideGiven[i], &drawn = g_draw.wideOverflow[i];
            uint32_t id = 0;
            std::memcpy(&id, was.data() + 0x0Cu, 4);
            const auto it = was != drawn ? g_game.wideIndex.find(id) : g_game.wideIndex.end();
            if (it == g_game.wideIndex.end())
                continue;
            auto &now = g_game.wideOverflow[it->second];
            for (size_t b = 0; b < now.size(); ++b)
                if (was[b] != drawn[b] && now[b] == was[b])
                    now[b] = drawn[b];
        }
        g_wideGiven.clear();
    }

    CoronaStats coronaStats()
    {
        CoronaStats s;
        s.used = g_wideUsed.load(std::memory_order_relaxed);
        s.peak = g_widePeak.load(std::memory_order_relaxed);
        s.cap = g_coronasWideOn ? kWideCoronaCap : kNumCoronas;
        s.overflow = static_cast<int>(g_game.wideOverflow.size());
        s.dropped = g_wideDropped.load(std::memory_order_relaxed);
        return s;
    }

    void install(PS2Runtime &runtime)
    {
        const std::string ahead = gtasa::pardraw::wanted();
        const bool sideDraw = ahead == "verify" || ahead == "sync"; // they compare the memory of two drawings: the lists here are used up by the first
        g_lodlightsOn = !sideDraw && sa_env::defaultOn("SA_LODLIGHTS");
        g_coronasWideOn = !sideDraw && sa_env::defaultOn("SA_CORONAS_WIDE");
        gtasa::diag::health::add("lodlights", "distant lights, corona range (SA_LODLIGHTS=0: off)", g_lodlightsOn);
        if (!g_lodlightsOn && !g_coronasWideOn)
        {
            std::fputs(sideDraw ? "[sa-lodlights] off (SA_PARDRAW=verify or sync)\n" : "[sa-lodlights] off (SA_LODLIGHTS=0, SA_CORONAS_WIDE=0)\n", stderr);
            return;
        }
        g_ram = runtime.memory().getRDRAM();
        if (sa_env::off("SA_LODLIGHTS_HANDOFF"))
            g_handoff = false;
        if (sa_env::off("SA_LODLIGHTS_RESUME"))
            g_resume = false;
        if (sa_env::off("SA_LODLIGHTS_STABLE"))
            g_stableCap = false;
        if (sa_env::strOr("SA_LODLIGHTS_LOOK", "") == "old")
            g_points = false;
        if (const auto e = sa_env::optInt("SA_LIGHT_DIST"))
            setLightDistancePercent(*e);
        if (const auto e = sa_env::opt("SA_DISTANT_LIGHTS"))
            setDistantLights(*e);
        if (const auto e = sa_env::optInt("SA_DISTANT_LIGHT_MAX"))
            setMaxDistantLights(*e);
        g_frame.reserve(kMaxLightsCap * 4);
        g_game.regs.reserve(1024);
        // the guards first: Render may then rely on every table user putting the table back
        bool ok = hook(runtime, kFnUpdate, &updateHook, g_origUpdate) && hook(runtime, kFnReflections, &reflectionsHook, g_origReflections) &&
                  hook(runtime, kFnSunRender, &sunHook, g_origSun) && hook(runtime, kFnUpdateCoors, &updateCoorsHook, g_origUpdateCoors) &&
                  hook(runtime, kFnCoronaPair, &pairHook, g_origPair) && hook(runtime, kFnInit, &initHook, g_origInit) &&
                  hook(runtime, kFnRegister, &registerHook, g_origRegister) && hook(runtime, kFnRender, &renderHook, g_origRender);
        if (ok && g_lodlightsOn)
            ok = hook(runtime, kFnProcessLights, &processLightsHook, g_origProcess) && hook(runtime, kFnVehPreRender, &vehPreRenderHook, g_origVehPre);
        if (!ok)
        {
            // a partial set would leave the table unguarded: undo what went in
            const std::pair<uint32_t, PS2Runtime::RecompiledFunction> all[] = {
                {kFnUpdate, g_origUpdate},       {kFnReflections, g_origReflections}, {kFnSunRender, g_origSun},
                {kFnUpdateCoors, g_origUpdateCoors}, {kFnCoronaPair, g_origPair},   {kFnInit, g_origInit},
                {kFnProcessLights, g_origProcess}, {kFnVehPreRender, g_origVehPre}, {kFnRegister, g_origRegister},
                {kFnRender, g_origRender}};
            for (const auto &[addr, fn] : all)
                if (fn)
                    runtime.replaceFunction(addr, fn);
            std::fprintf(stderr, "[sa-lodlights] not installed\n");
            gtasa::diag::health::setEnabled("lodlights", false);
            gtasa::diag::health::note("lodlights", "not installed");
            return;
        }
        std::fprintf(stderr, "[sa-lodlights] on: light distance %d%%, distant lights %s, at most %d\n", g_distPct.load(),
                     g_distant.load() ? "on" : "off", g_max.load());

        // lodlights [reset|probe] -> ok dist=<x> distant=<0|1> max=<n> night=<0..1> frame: drawn/wanted ...
        ps2control::addCommand("lodlights", [](const std::string &args, ps2control::Reply reply) {
            if (args.rfind("probe", 0) == 0)
            {
                reply(probe());
                return;
            }
            if (args.rfind("resume ", 0) == 0)
            {
                g_resume.store(args.back() != '0');
                reply("ok resumed=" + std::to_string(g_resumed.load()) + " kept=" + std::to_string(g_kept.load()));
                return;
            }
            // lodlights stable|handoff 0|1: the stable cap / the hand-off to the distant glow off / on (A/B in one run)
            if (args.rfind("stable ", 0) == 0 || args.rfind("handoff ", 0) == 0)
            {
                const bool on = args.back() != '0';
                (args[0] == 's' ? g_stableCap : g_handoff).store(on);
                return reply(on ? "ok 1" : "ok 0");
            }
            if (args.rfind("look ", 0) == 0) // the glows as points / as before
            {
                g_points.store(args.find("old") == std::string::npos);
                return reply(g_points ? "ok points" : "ok old");
            }
            if (args.rfind("trace ", 0) == 0)
            {
                int n = 0;
                char path[400] = {};
                if (std::sscanf(args.c_str() + 6, "%d %399s", &n, path) != 2 || n <= 0)
                    return reply("error usage: lodlights trace <frames> <file>");
                std::lock_guard<std::mutex> lock(g_traceMutex);
                if (g_traceFile)
                    std::fclose(g_traceFile);
                g_traceFile = std::fopen(path, "w");
                if (!g_traceFile)
                    return reply("error cannot write");
                g_traceLeft.store(n);
                return reply("ok");
            }
            if (args.rfind("burst ", 0) == 0)
            {
                const int n = std::clamp(std::atoi(args.c_str() + 6), 0, kWideCoronaCap);
                g_burstCount.store(n, std::memory_order_relaxed);
                return reply("ok burst=" + std::to_string(n));
            }
            if (args.rfind("reset", 0) == 0)
            {
                sa_atomic::storeZero(g_maxDrawn, g_hostNsMax, g_hostNsSum, g_hostFrames, g_redirected, g_unwinds, g_passes,
                                     g_lateRestores);
            }
            const uint64_t hf = g_hostFrames.load();
            const CoronaStats cs = coronaStats();
            char buf[768];
            std::snprintf(buf, sizeof(buf),
                          "ok dist=%.2f distant=%d max=%d night=%.2f drawn=%d/%d maxdrawn=%d redirect=%d lod=%d veh=%d deduped=%d "
                          "cands=%d learned=%d game_used=%d free_used=%d coronas=%d/%d/%d overflow=%d dropped=%d wide=%d wdrawn=%d "
                          "render_us=%.1f host_us=%.1f avg_us=%.1f max_us=%.1f rebuild_us=%.1f redirected=%llu "
                          "passes=%llu unwinds=%llu late_restores=%llu frames=%llu",
                          lightScale(), g_distant.load() ? 1 : 0, g_max.load(), g_night.load(), g_lastDrawn.load(), g_lastWanted.load(),
                          g_maxDrawn.load(), g_lastRedirect.load(), g_lastLod.load(), g_lastVeh.load(), g_lastDeduped.load(), g_lastCands.load(), g_learned.load(),
                          g_lastGameUsed.load(), g_lastFree.load(), cs.used, cs.peak, cs.cap, cs.overflow, cs.dropped, g_coronasWideOn ? 1 : 0, g_wideDrawn.load(),
                          g_renderUsEma.load(), g_hostNs.load() / 1000.0, hf ? g_hostNsSum.load() / 1000.0 / double(hf) : 0.0,
                          g_hostNsMax.load() / 1000.0, g_rebuildNs.load() / 1000.0, static_cast<unsigned long long>(g_redirected.load()),
                          static_cast<unsigned long long>(g_passes.load()), static_cast<unsigned long long>(g_unwinds.load()),
                          static_cast<unsigned long long>(g_lateRestores.load()), static_cast<unsigned long long>(g_frames.load()));
            reply(buf);
        });
    }

    void registerSettings()
    {
        const settings::Rows imageDistance{"Image", "Distance"}; // util/settings_rows.h
        imageDistance.lookRow("graphics.light_distance", "Light distance", "How far lamps and car lights stay lit.",
                              {{"100% (original)", 100}, {"150%", 150}, {"200%", 200}, {"300%", 300}, {"400%", 400}},
                              [](int v) { setLightDistancePercent(v); });

        imageDistance.lookRow("graphics.distant_lights", "Distant lights", "Far streets and cars glow at night.", {},
                              [](int v) { setDistantLights(v != 0); });

        imageDistance.choice("graphics.distant_light_count", "Distant light count",
                             "The most far lights drawn at once.",
                             {{"32", 32}, {"64", 64}, {"96", 96}, {"128", 128}, {"160", 160}, {"192", 192}},
                             kDefaultMaxLights, "SA_DISTANT_LIGHT_MAX", [](int v) { setMaxDistantLights(v); });
    }
}
