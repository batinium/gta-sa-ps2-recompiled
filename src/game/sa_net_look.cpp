// [sa] See sa_net_look.h. The addresses: sa_addr.h `look`.
#include "game/sa_net_look.h"

#include "core/guest/hook.h"
#include "core/limits/limits.h"
#include "game/sa_clothes_colors.h"
#include "game/sa_mods.h"
#include "game/sa_net_look_parts.h"
#include "game/sa_net_look_wire.h"
#include "game/sa_net_world.h"
#include "game/sa_overlay_swap.h"
#include "game/sa_trainer.h"
#include "game/sa_wardrobe.h"
#include "game/sa_wideids.h"
#include "settings/settings.h"
#include "util/bytes.h"
#include "util/clock.h"
#include "util/env.h"
#include "util/str.h"
#include "util/strfmt.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <random>
#include <set>
#include <utility>

namespace gtasa::net::look
{
    namespace
    {
        using namespace world;
        using namespace lookwire;
        namespace l = ::gtasa::addr::look;
        using ::gtasa::addr::worldrender::drawdist::kTxdPoolPtr;
        using ::gtasa::addr::worldrender::limits::kFnAddTxdSlot;
        using ::gtasa::addr::worldrender::newids::kFnOperatorNew;
        using sa_str::fmt;
        using trainer::GuestStep;

        const bool g_can = sa_env::defaultOn("SA_NET_LOOKS");
        std::atomic<bool> g_shown{true};
        bool g_hooked = false, g_broken = false; // broken: a build never came back
        void lookLog(const std::string &t) { std::fprintf(stderr, "[sa-look] %s\n", t.c_str()); }

        constexpr int kStands = sa_net::kMaxPlayers;    // one more than there are others: a new look is built while the old one is worn
        constexpr double kKeepMs = 20000.0;             // a stand nobody needs stays so long (they come back, or walk past)
        constexpr double kBetweenMs = 250.0;            // between two builds; how often for one player: Pace
        constexpr double kComingMs = 4000.0;
        constexpr double kPartMs = 8.0;       // a build goes on in the next frame at the first place after so long
        constexpr double kAloneMs = 2.0;       // and before a long call after so little
        constexpr double kSlowMs = 60.0;      // a frame this long with a part in it says in the log what took the time
        constexpr double kStoppedMs = 1000.0; // no frame for so long: the game was loading or in its menu, a build begins again
        constexpr uint32_t kRoomFree = 3u << 20, kRoomPiece = 512u << 10; // the heap a build must find
        constexpr uint32_t kStandBytes = 0x80u, kNameAt = 0x50u;

        struct Stand
        {
            uint32_t info = 0; // its CPedModelInfo
            int txd = -1, model = -1;
            bool built = false;
            Look look;
            uint32_t made = 0; // number of the build, what lookWanted() answers
            double freeSince = 0;
        };
        struct Player
        {
            int stand = -1;
            double neededAt = -1e9, waitsSince = 0, builtAt = -1e9;
            Look failed;
            bool hasFailed = false;
            Pace pace; // stays through a leaving and coming back
            double saidAt = -1e9;
        };
        Book g_book;
        Stand g_stands[kStands];
        Player g_players[sa_net::kMaxPlayers];
        uint32_t g_block = 0; // the stands' guest memory
        uint32_t g_builds = 0, g_fails = 0, g_dressed = 0;
        int g_spinOf = -1;   // the player whose look `net clothes spin` changes
        bool g_paced = true; // `net clothes pace off`: tests build as often as they like
        bool g_split = sa_env::nonZero("SA_NET_LOOK_PARTS"); // `net clothes parts on|off`: a look over several frames. Off: a game stands still with it (MP_LOOK.md)
        bool g_sums = false;                                   // `net clothes sums on`: compares the two ways
        std::vector<std::string> g_times; // `net clothes builds`: ms, KB, frames, the longest part, ms from the first to the last, where the longest ended, sums of what was asked and of the body, the pictures
        double g_lastMs = 0, g_worstMs = 0, g_sumMs = 0, g_nextBuild = 0;
        double g_lastFrameAt = 0;
        uint32_t g_connection = 0;
        bool g_over = false; // the session has ended: nothing is kept
        PS2Runtime *g_runtime = nullptr;
        OverlaySwap g_clothes;
        bool g_working = false; // a job of ours is on the game thread's list
        double g_workSince = 0;
        float g_muscle = -1.0f; // while a build runs: the muscle the builder is to see
        std::string g_waits = "-";

        // ---- jobs: one guest call after another ----
        // Call: `s` has the next call; its answer goes to the next step, or (Again) to this one. Next: go on with the next step (answer 0)
        enum Then
        {
            Next,
            Call,
            Again
        };
        using Step = std::function<int(uint32_t scratch, uint32_t v0, GuestStep &s)>;
        bool runLookSteps(std::vector<Step> steps)
        {
            const auto at = std::make_shared<size_t>(0);
            return trainer::postGuest([steps = std::move(steps), at](uint32_t scratch, uint32_t v0, int) {
                GuestStep s;
                for (; *at < steps.size(); v0 = 0)
                {
                    s.done = false;
                    const int then = steps[*at](scratch, v0, s);
                    *at += then != Again;
                    if (then != Next)
                        return s;
                }
                return GuestStep{};
            });
        }
        bool guestStep(GuestStep &s, uint32_t fn, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0)
        {
            s.addr = fn, s.a[0] = a0, s.a[1] = a1, s.a[2] = a2, s.a[3] = a3;
            return fn != 0;
        }
        uint32_t virtualFnOf(uint32_t object, uint32_t slot) { return rd32(rd32(object) + slot); }

        PS2Runtime::RecompiledFunction g_origGetStat = nullptr;
        PS2_GUEST_CC void getStatHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (g_muscle >= 0.0f && getRegU32(ctx, 31) == l::kRaMuscle && (getRegU32(ctx, 4) & 0xFFFFu) == l::kStatMuscle)
            {
                ctx->f[0] = g_muscle;
                ctx->pc = l::kRaMuscle;
                return;
            }
            g_origGetStat(rdram, ctx, runtime);
        }

        // ---- the pieces this game has ----
        Shelf g_shelf;
        uint64_t g_shelfOf = ~0ull;
        size_t g_shelfPieces = 0;
        std::set<std::string> filesOfPlayerImg()
        {
            std::set<std::string> names;
            auto *disc = mods::current();
            uint32_t lsn = 0, size = 0;
            uint8_t head[8];
            if (!disc || !disc->locate("MODELS/PLAYER.IMG", lsn, size) || size < 2048 || !disc->read(static_cast<uint64_t>(lsn) * 2048u, sizeof head, head) || std::memcmp(head, "VER2", 4) != 0)
                return names;
            const uint32_t count = std::min(sa_util::le32(head + 4), 4096u);
            std::vector<uint8_t> dir(count * 32u);
            if (dir.empty() || dir.size() + sizeof head > size || !disc->read(static_cast<uint64_t>(lsn) * 2048u + sizeof head, dir.size(), dir.data()))
                return names;
            for (uint32_t k = 0; k < count; ++k)
            {
                const char *n = reinterpret_cast<const char *>(&dir[k * 32u + 8u]);
                names.insert(sa_util::lower(std::string(n, strnlen(n, 24))));
            }
            return names;
        }
        const Shelf &shelf()
        {
            auto *disc = mods::current();
            const uint64_t now = disc ? disc->generation() : 0;
            if (now == g_shelfOf)
                return g_shelf;
            g_shelfOf = now, g_shelf = {}, g_shelfPieces = 0;
            const std::set<std::string> files = filesOfPlayerImg();
            size_t missing = 0;
            for (const trainer::wardrobe::ListedPiece &p : trainer::wardrobe::listedPieces())
            {
                const bool has = files.count(sa_util::lower(p.texture) + ".txd") && (p.shape.empty() || files.count(sa_util::lower(p.shape) + ".dff"));
                has ? (void)++g_shelfPieces : (void)++missing;
                if (has)
                    g_shelf.add(p.part, p.textureKey, p.shapeKey, p.plain);
            }
            lookLog(fmt<128>("%zu pieces of clothing, %zu without a file%s", g_shelfPieces, missing, g_shelf.usable() ? "" : ": the others look like this CJ"));
            return g_shelf;
        }

        // how this player's CJ was built last
        bool ownLook(Look &out)
        {
            uint32_t w[l::kDescSize / 4];
            for (uint32_t k = 0; k < std::size(w); ++k)
                w[k] = rd32(l::kBuilt + 4 * k);
            const uint32_t *texture = &w[l::kDescTextures / 4];
            if (!texture[0] || !texture[1]) // not built yet
                return false;
            const auto stat = [](float v) { return static_cast<uint16_t>(std::isfinite(v) ? std::clamp(v, 0.0f, static_cast<float>(kMostBuild)) : 0.0f); };
            out = {};
            out.fat = stat(rdf(l::kBuilt + l::kDescFat)), out.muscle = stat(rdf(l::kBuilt + l::kDescMuscle));
            for (int p = 0; p < kParts; ++p)
                out.piece[static_cast<size_t>(p)] = pieceCode(texture[p], kShapeOf[p] < 0 ? 0 : w[kShapeOf[p]]);
            return true;
        }

        // ---- the stands ----
        uint32_t infoAt(int model) { return model >= 0 && model < static_cast<int>(wideids::kModelSlots) ? rd32(wideids::kModelInfoPtrs + 4u * static_cast<uint32_t>(model)) : 0; }
        uint32_t cjClump()
        {
            const uint32_t info = infoAt(0);
            return sa_guest::inRam(info, l::kInfoSize) ? rd32(info + l::kInfoClump) : 0;
        }
        uint32_t txdEntry(int slot) { return rd32(rd32(kTxdPoolPtr)) + 12u * static_cast<uint32_t>(slot); }
        bool txdRoom()
        {
            const uint32_t pool = rd32(kTxdPoolPtr), flags = rd32(pool + 4u), size = std::min(rd32(pool + 8u), 20000u);
            for (uint32_t k = 0; k < size; ++k)
                if (sa_guest::rd8(flags + k) & 0x80)
                    return true;
            return false;
        }
        bool standIsOurs(const Stand &s) { return s.info && s.model >= 0 && infoAt(s.model) == s.info; }
        int refsOf(const Stand &s) { return standIsOurs(s) ? sa_guest::rd16s(s.info + l::kInfoRefs) : 0; }
        // A model number nobody has: no entry in the model table, no file. Below 800 as long as there is one, the game counts deaths by model there
        int freeModel()
        {
            const auto isFree = [](int id) {
                const uint32_t stream = wideids::kStreamingInfo + 12u * static_cast<uint32_t>(id);
                return !infoAt(id) && !rd32(stream + 8u) && !(sa_guest::rd8(stream + 6u) & 7);
            };
            for (int id = 799; id > sa_net::kLastVehicle; --id)
                if (isFree(id))
                    return id;
            for (int id = sa_net::kFirstVehicle - 1; id > 0; --id)
                if ((id < 290 || id > 319) && isFree(id)) // the story's people and things are loaded into those
                    return id;
            return -1;
        }
        std::string notNow()
        {
            if (!trainer::playerReady())
                return "no player";
            if (rd32(a::kCutsceneLoadStatus))
                return "a cutscene";
            if (!cjClump())
                return "CJ's model";
            uint32_t room = 0, piece = 0;
            if (!core::limits::heapFreeNow(room, piece) || room < kRoomFree || piece < kRoomPiece)
                return "memory";
            return {};
        }

        double processorMs() // of this thread: what is missing to the clock's time, it stood waiting (the disc, a lock, a busy computer). Windows counts in 15.6 ms steps: not used
        {
#ifdef _WIN32
            return 0;
#else
            timespec t{};
            clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
            return static_cast<double>(t.tv_sec) * 1000.0 + static_cast<double>(t.tv_nsec) / 1e6;
#endif
        }
        enum class Did
        {
            Read, // pieces from the disc, unpacked
            Mix,  // pixels
            Join, // the shapes become one body, packed
            Else, // the overlay in and out, names, lists
            Kinds
        };
        Did lookWorkOf(const GuestStep &s)
        {
            switch (s.addr)
            {
            case l::kFnLoadAll:
            case l::kFnReadShapes:
            case l::kFnDirectoryRead: return Did::Read;
            case l::kFnLayPicture: return s.a[2] ? Did::Read : Did::Mix;
            case l::kFnCopyPicture:
            case l::kFnMixTwo:
            case l::kFnMixThree:
            case l::kFnMixTattoo: return Did::Mix;
            case l::kFnBuild: return Did::Join;
            default: return Did::Else;
            }
        }
        struct PartTimes // one part, then the rest of its frame
        {
            double did[static_cast<int>(Did::Kinds)] = {}, processor = 0, all = 0;
        };
        struct Build
        {
            PartTimes part;
            Did kind = Did::Else;
            double calledAt = 0, processorAt = 0, partBegan = 0;
            Look look;
            int stand = 0, player = 0;
            double t0 = 0, partAt = 0, worked = 0, longest = 0;
            uint32_t roomBefore = 0;
            int frames = 0;
            bool stopped = false; // for no fault of the look: it is tried again
            size_t at = 0, longestAt = 0; // the next of `ops`; the one after the longest part
            std::vector<parts::Op> ops; // empty until the first frame
            parts::Work work;
        };
        std::shared_ptr<Build> g_build, g_ended; // under way; the one whose last part this frame had
        uint32_t heapRoom()
        {
            uint32_t room = 0, piece = 0;
            return core::limits::heapFreeNow(room, piece) ? room : 0;
        }
        uint32_t g_lastBytes = 0;
        void standBuilt(const Build &b)
        {
            const double now = sa_clock::nowMsF(), ms = b.worked;
            Stand &s = g_stands[b.stand];
            Player &p = g_players[b.player];
            g_nextBuild = now + kBetweenMs, p.builtAt = now;
            if (g_paced && b.player != g_spinOf)
                p.pace.built(now);
            if (!b.work.bad.empty())
            {
                ++g_fails, p.hasFailed = true, p.failed = b.look;
                if (now - p.saidAt >= 60000.0)
                    p.saidAt = now, lookLog(fmt<160>("player %d: not built: %s (%u in all)", b.player, b.work.bad.c_str(), g_fails));
                return;
            }
            ++g_builds, g_lastMs = ms, g_sumMs += ms, g_worstMs = std::fmax(g_worstMs, ms);
            const uint32_t room = heapRoom();
            g_lastBytes = b.roomBefore > room ? b.roomBefore - room : 0;
            s.built = true, s.look = b.look, s.made = g_builds, s.freeSince = now;
            if (g_times.size() < 100)
            {
                const parts::Sums sums = g_sums ? parts::lookSum(b.work) : parts::Sums();
                g_times.push_back(fmt<128>("%.1f,%u,%d,%.1f,%.1f,%u,%u,%u,", ms, g_lastBytes >> 10, b.frames, b.longest, now - b.t0, static_cast<unsigned>(b.longestAt), static_cast<uint32_t>(sums.asked),
                                           static_cast<uint32_t>(sums.body)) + sums.pictures);
            }
            if (g_builds <= 20 || g_builds % 50 == 0)
                lookLog(fmt<160>("player %d: built in %.1f ms, %d frames, the longest part %.1f ms, %u KB, model %d", b.player, ms, b.frames, b.longest, g_lastBytes >> 10, s.model));
        }
        // the model number, the texture slot and the dictionary of a stand, the first time
        void prepareStand(const std::shared_ptr<Build> &b, std::vector<Step> &steps)
        {
            const auto step = [&steps, b](std::function<bool(Stand &, uint32_t v0, GuestStep &)> fn) { // left out once something went wrong
                steps.push_back([b, fn = std::move(fn)](uint32_t, uint32_t v0, GuestStep &s) { return b->work.bad.empty() && fn(g_stands[b->stand], v0, s) ? Call : Next; });
            };
            step([](Stand &, uint32_t, GuestStep &s) { return !g_block && guestStep(s, kFnOperatorNew, kStandBytes * kStands); });
            step([b](Stand &st, uint32_t v0, GuestStep &s) {
                uint8_t *ram = trainer::guestRam();
                if (!g_block)
                {
                    if (!sa_guest::inRam(v0, kStandBytes * kStands))
                        return b->work.bad = "no memory", false;
                    std::memset(ram + (v0 & 0x1FFFFFFFu), 0, kStandBytes * kStands);
                    g_block = v0;
                }
                if (!standIsOurs(st))
                {
                    const uint32_t from = infoAt(0), at = g_block + kStandBytes * static_cast<uint32_t>(b->stand);
                    const int id = freeModel();
                    if (id < 0)
                        return b->work.bad = "no free model number", false;
                    std::memcpy(ram + (at & 0x1FFFFFFFu), ram + (from & 0x1FFFFFFFu), l::kInfoSize);
                    sa_guest::wr32(at + l::kInfoKey, 0x4C4F4F00u + static_cast<uint32_t>(b->stand));
                    sa_guest::wr16(at + l::kInfoRefs, 0);
                    sa_guest::wr16(at + l::kInfoFlags, static_cast<uint16_t>(sa_guest::rd16(at + l::kInfoFlags) & ~l::kInfoOwnsCol));
                    ram[(at + l::kInfoAlpha) & 0x1FFFFFFFu] = 0;
                    sa_guest::wr32(at + l::kInfoClump, 0), sa_guest::wr32(at + l::kInfoHitCol, 0);
                    st.info = at, st.model = id;
                    sa_guest::wr32(wideids::kModelInfoPtrs + 4u * static_cast<uint32_t>(id), at);
                }
                if (st.txd >= 0)
                    return false;
                if (!txdRoom())
                    return b->work.bad = "no free texture slot", false;
                const uint32_t name = st.info + kNameAt;
                std::snprintf(reinterpret_cast<char *>(ram + (name & 0x1FFFFFFFu)), 16, "netlook%d", b->stand);
                return guestStep(s, kFnAddTxdSlot, name);
            });
            step([](Stand &st, uint32_t v0, GuestStep &s) {
                if (st.txd >= 0)
                    return false;
                st.txd = static_cast<int>(v0);
                return guestStep(s, l::kFnTxdAddRef, v0); // ours for good: at 0 references the game would throw it out
            });
            step([](Stand &st, uint32_t, GuestStep &s) {
                sa_guest::wr16(st.info + l::kInfoTxd, static_cast<uint16_t>(st.txd));
                return !rd32(txdEntry(st.txd)) && guestStep(s, l::kFnTxdCreate, static_cast<uint32_t>(st.txd));
            });
        }
        // the frame that began with the last part ends now
        void tellSlowFrame(const Build &b, double now)
        {
            const double frame = now - b.partBegan;
            if (b.frames < 1 || frame < kSlowMs)
                return;
            const PartTimes &t = b.part;
            lookLog(fmt<256>("a frame of %.0f ms with part %d of a look: the part %.0f (read %.0f, pixels %.0f, body %.0f, else %.0f; %.0f of them on the processor), the rest of the frame %.0f", frame, b.frames, t.all,
                             t.did[0], t.did[1], t.did[2], t.did[3], t.processor, frame - t.all));
        }
        // One frame's share of a build. The clothes overlay lies over its place only meanwhile, the clock stands still, and what is allocated counts as clothes
        bool buildOn(const std::shared_ptr<Build> &b)
        {
            std::vector<Step> steps;
            steps.push_back([b](uint32_t, uint32_t, GuestStep &) {
                const double now = sa_clock::nowMsF();
                const std::string why = notNow();
                tellSlowFrame(*b, now);
                b->part = {}, b->partBegan = now, b->processorAt = processorMs();
                if (b->frames++ == 0)
                    b->t0 = now, b->roomBefore = heapRoom();
                else if (now - b->partAt > kStoppedMs)
                    b->stopped = true;
                b->partAt = now;
                if (!why.empty())
                    b->stopped = true, b->work.bad = why;
                else if (b->stopped)
                    b->work.bad = "the game stood still";
                return Next;
            });
            if (b->ops.empty())
                prepareStand(b, steps);
            steps.push_back([b](uint32_t, uint32_t, GuestStep &s) {
                if (!b->work.bad.empty() || !g_clothes.in("clothes.nm", b->work.bad))
                    return Next;
                clothescolors::clothesOverlayLoaded(*g_runtime, "clothes.nm");
                if (g_split)
                    parts::clothesLoaded(*g_runtime);
                b->work.base = cjClump(); // (this player's own CJ may have been built anew since the last frame)
                return guestStep(s, l::kFnTimerStop), Call;
            });
            steps.push_back([b](uint32_t, uint32_t, GuestStep &s) {
                if (!g_clothes.active() || !b->ops.empty())
                    return Next;
                uint32_t shapes[kModelKeys], textures[kParts];
                shelf().keys(b->look, shapes, textures);
                static_assert(kModelKeys == parts::kShapes && kModelKeys + kParts + 2 == parts::kWords);
                parts::Work &w = b->work;
                std::copy(std::begin(textures), std::end(textures), std::copy(std::begin(shapes), std::end(shapes), w.desc));
                const float fat = b->look.fat;
                w.muscle = b->look.muscle, w.dictionary = rd32(txdEntry(g_stands[b->stand].txd));
                std::memcpy(&w.desc[parts::kWords - 2], &fat, 4), std::memcpy(&w.desc[parts::kWords - 1], &w.muscle, 4);
                b->ops = g_split && parts::canSplit() ? parts::inParts(g_muscle) : parts::inOneGo(g_muscle);
                return guestStep(s, l::kFnOverlayInit, l::kOverlayInits, l::kOverlayInitsEnd), Call;
            });
            steps.push_back([](uint32_t, uint32_t, GuestStep &s) { return g_clothes.active() && guestStep(s, a::kFnPushMemId, l::kMemIdClothes) ? Call : Next; });
            steps.push_back([b](uint32_t scratch, uint32_t v0, GuestStep &s) {
                const double back = sa_clock::nowMsF();
                if (b->calledAt > 0)
                    b->part.did[static_cast<int>(b->kind)] += back - b->calledAt;
                b->calledAt = 0;
                for (; b->at < b->ops.size() && b->work.bad.empty(); v0 = 0)
                {
                    const parts::Op &op = b->ops[b->at++];
                    if (!op)
                    {
                        if (std::exchange(b->work.loose, false))
                            continue;
                        const double spent = sa_clock::nowMsF() - b->partAt;
                        if (spent >= (std::exchange(b->work.alone, false) ? kAloneMs : kPartMs))
                            return Next;
                    }
                    else if (op(b->work, scratch, v0, s))
                        return b->kind = lookWorkOf(s), b->calledAt = sa_clock::nowMsF(), Again;
                }
                if (b->work.bad.empty() && b->work.clump)
                {
                    const uint32_t info = g_stands[b->stand].info, clump = b->work.clump;
                    b->work.clump = 0;
                    return guestStep(s, virtualFnOf(info, l::kVtInfoSetClump), info, clump) ? Again : Next;
                }
                return Next;
            });
            steps.push_back([](uint32_t, uint32_t, GuestStep &s) { return g_clothes.active() && guestStep(s, a::kFnPopMemId) ? Call : Next; });
            steps.push_back([b](uint32_t, uint32_t, GuestStep &s) {
                if (!g_clothes.active())
                    return Next;
                const bool more = b->work.bad.empty() && b->at < b->ops.size();
                return g_clothes.out(more), guestStep(s, l::kFnTimerGo), Call;
            });
            steps.push_back([b, away = parts::releaseLookParts(), k = size_t{0}](uint32_t scratch, uint32_t v0, GuestStep &s) mutable { // ended early: nothing of it stays
                while (!b->work.bad.empty() && k < away.size())
                    if (away[k++](b->work, scratch, v0, s))
                        return Again;
                return Next;
            });
            steps.push_back([b](uint32_t, uint32_t, GuestStep &s) {
                const Stand &st = g_stands[b->stand];
                return !b->work.bad.empty() && st.txd >= 0 && rd32(txdEntry(st.txd)) && guestStep(s, l::kFnTxdRemove, static_cast<uint32_t>(st.txd)) ? Call : Next;
            });
            steps.push_back([b](uint32_t, uint32_t, GuestStep &) {
                g_working = false, g_muscle = -1.0f;
                const double now = sa_clock::nowMsF(), ms = now - b->partAt;
                b->worked += ms, b->partAt = now;
                double named = 0;
                for (int k = 0; k < static_cast<int>(Did::Else); ++k)
                    named += b->part.did[k];
                b->part.all = ms, b->part.did[static_cast<int>(Did::Else)] = ms - named, b->part.processor = processorMs() - b->processorAt;
                if (ms > b->longest)
                    b->longest = ms, b->longestAt = b->at;
                if (b->work.bad.empty() && b->at < b->ops.size())
                    return Next;
                g_ended = std::exchange(g_build, nullptr), g_clothes.forget();
                if (b->stopped)
                    g_nextBuild = now + 300.0;
                else
                    standBuilt(*b);
                return Next;
            });
            return runLookSteps(std::move(steps));
        }
        bool buildStand(int player, int stand, const Look &look)
        {
            g_build = std::make_shared<Build>();
            g_build->look = look, g_build->stand = stand, g_build->player = player;
            return buildOn(g_build);
        }
        // the model's clump and the textures go; the model number, the slot and their memory stay for the next look
        bool emptyStand(int stand)
        {
            return runLookSteps({[stand](uint32_t, uint32_t, GuestStep &s) {
                                 const Stand &st = g_stands[stand];
                                 return standIsOurs(st) && rd32(st.info + l::kInfoClump) && guestStep(s, virtualFnOf(st.info, l::kVtInfoDelete), st.info) ? Call : Next;
                             },
                             [stand](uint32_t, uint32_t, GuestStep &s) {
                                 const Stand &st = g_stands[stand];
                                 return st.txd >= 0 && rd32(txdEntry(st.txd)) && guestStep(s, l::kFnTxdRemove, static_cast<uint32_t>(st.txd)) ? Call : Next;
                             },
                             [stand](uint32_t, uint32_t, GuestStep &) { return g_stands[stand].built = false, g_working = false, Next; }});
        }

        // ---- tests: `net clothes spin` ----
        int g_spinLeft = 0;
        Look g_spin;
        std::mt19937 g_dice(4711);
        Look anyLook()
        {
            Look x;
            const auto below = [](size_t n) { return static_cast<size_t>(g_dice() % n); };
            x.fat = static_cast<uint16_t>(below(kMostBuild + 1)), x.muscle = static_cast<uint16_t>(below(kMostBuild + 1));
            for (int p = 0; p < kParts; ++p)
                if (const auto &all = shelf().part[static_cast<size_t>(p)]; !all.empty() && (alwaysWorn(p) || below(3) == 0) && (p != 17 || below(8) == 0))
                    x.piece[static_cast<size_t>(p)] = all[below(all.size())].code;
            return x;
        }

        bool lookFor(int p, Look &out)
        {
            if (!g_can || g_broken || !g_hooked || !g_shown.load(std::memory_order_relaxed) || p < 0 || p >= sa_net::kMaxPlayers)
                return false;
            const Look *said = p == g_spinOf ? &g_spin : g_book.of(p);
            if (!said || !shelf().usable())
                return false;
            return out = shelf().known(*said), true;
        }
        bool readyFor(int p, const Look &want)
        {
            const int s = g_players[p].stand;
            return s >= 0 && g_stands[s].built && g_stands[s].look == want;
        }

        void workOnStands(double now)
        {
            if (g_working)
            {
                if (now - g_workSince < 25000.0)
                    return;
                g_working = false, g_broken = true, g_muscle = -1.0f, g_clothes.out(), parts::dropShapes(), g_build.reset();
                return lookLog("a build did not come back: the others look like this CJ until the next start");
            }
            if (const auto ended = std::exchange(g_ended, nullptr))
                tellSlowFrame(*ended, sa_clock::nowMsF());
            if (g_build)
            {
                g_workSince = now, g_working = buildOn(g_build);
                return;
            }
            int next = -1;
            for (int p = 0; p < sa_net::kMaxPlayers; ++p)
            {
                Player &one = g_players[p];
                Look want;
                const bool has = lookFor(p, want), needed = now - one.neededAt < 1000.0;
                if (!has || now - one.neededAt > kKeepMs)
                    one.stand = -1;
                if (has && p == g_spinOf && one.hasFailed && one.failed == want)
                    g_spin = anyLook();
                if (!has || readyFor(p, want) || (one.hasFailed && one.failed == want))
                    continue;
                for (int k = 0; k < kStands; ++k)
                    if (g_stands[k].built && g_stands[k].look == want && needed)
                    {
                        if (one.stand >= 0)
                            g_stands[one.stand].freeSince = -1e9;
                        one.stand = k;
                    }
                one.pace.wants(want, now);
                if (needed && !readyFor(p, want) && (one.pace.may(now) || p == g_spinOf || !g_paced) && (next < 0 || one.builtAt < g_players[next].builtAt))
                    next = p;
            }
            int room = -1;
            for (int k = 0; k < kStands; ++k)
            {
                Stand &s = g_stands[k];
                const bool used = std::any_of(std::begin(g_players), std::end(g_players), [k](const Player &p) { return p.stand == k; });
                if (used)
                    s.freeSince = now;
                else if (s.built && (g_over || now - s.freeSince > kKeepMs) && refsOf(s) <= 0)
                {
                    g_working = emptyStand(k), g_workSince = now;
                    return;
                }
                if (!s.built && !used)
                    room = k;
            }
            if (next < 0 || room < 0 || (now < g_nextBuild && next != g_spinOf))
                return;
            if (!cjClump())
                askForModel(0); // this player wears another skin: CJ is not in memory
            g_waits = notNow();
            if (!g_waits.empty())
                return void(g_nextBuild = now + 300.0);
            Look want;
            lookFor(next, want);
            g_working = buildStand(next, room, want), g_workSince = now;
        }

        std::string written(const Look &x)
        {
            std::string t = fmt<32>("%u/%u", x.fat, x.muscle);
            for (const uint32_t piece : x.piece)
                t += fmt<16>(",%x", piece);
            return t;
        }
        void theirChoice()
        {
            static const bool once = [] { return g_shown = settings::state("net.looks") != "0", true; }();
            (void)once;
        }
    }

    void install(PS2Runtime &runtime)
    {
        g_runtime = &runtime;
        if (g_can)
        {
            g_hooked = core::hook::replace(runtime, l::kFnGetStat, &getStatHook, g_origGetStat, "look");
            if (g_split)
                parts::install(runtime);
        }
    }
    bool theirLooksShown() { return theirChoice(), g_shown.load(std::memory_order_relaxed); }
    void showTheirLooks(bool their)
    {
        theirChoice();
        g_shown = their;
        settings::setState({{"net.looks", their ? "1" : "0"}});
    }

    void frame(bool in, bool over, uint8_t players, int own, uint32_t connection, bool here, double now)
    {
        g_over = over;
        if (!g_can)
            return;
        theirChoice();
        if (connection != g_connection)
        {
            g_connection = connection;
            g_book.begin(static_cast<uint16_t>(std::random_device{}()));
            for (Player &p : g_players)
                p.hasFailed = false;
        }
        if (now - g_lastFrameAt > 3000.0) // the pause menu, or the game was loading
            g_book.unsure(now);
        g_lastFrameAt = now;
        g_book.players(in ? players : uint8_t{0}, own, now);
        if (Look mine; here && ownLook(mine))
            g_book.mine(mine, now);
        if (g_spinOf >= 0 && !in)
            g_spinOf = -1;
        if (here)
            workOnStands(now);
    }
    bool receive(const sa_net::ModEvent &e, double now) { return e.id == kEventLook || e.id == kEventLookAsk ? (g_book.receive(e, now), true) : false; }
    void sendLook(double now, const std::function<bool(const sa_net::ModEvent &)> &to)
    {
        if (g_can)
            g_book.send(now, to);
    }

    bool coming(int p, double now)
    {
        Look want;
        if (!lookFor(p, want))
            return false;
        Player &one = g_players[p];
        if (now - one.neededAt > 1000.0)
            one.waitsSince = now;
        one.neededAt = now;
        return !readyFor(p, want) && one.stand < 0 && !(one.hasFailed && one.failed == want) && now - one.waitsSince < kComingMs;
    }
    uint32_t lookWanted(int p, double now)
    {
        Player &one = g_players[p];
        one.neededAt = now;
        const uint32_t made = one.stand >= 0 && g_stands[one.stand].built ? g_stands[one.stand].made : 0;
        if (p == g_spinOf && made && readyFor(p, shelf().known(g_spin)))
        {
            static uint32_t shownFor = 0;
            if (shownFor == made && now - one.builtAt > 60.0) // it has been on for a few pictures
                --g_spinLeft > 0 ? (void)(g_spin = anyLook()) : (void)(g_spinOf = -1);
            shownFor = made;
        }
        return made;
    }

    bool dress(int p, int32_t handle, std::function<void(uint32_t)> done)
    {
        const int stand = g_players[p].stand;
        const uint32_t made = stand >= 0 && g_stands[stand].built ? g_stands[stand].made : 0;
        if (!made && !cjClump())
            return askForModel(0), false;
        struct Work
        {
            uint32_t ped = 0, anims = 0;
            int model = 0;
        };
        const auto w = std::make_shared<Work>();
        const auto step = [w](std::function<bool(uint32_t v0, GuestStep &)> fn) -> Step {
            return [w, fn = std::move(fn)](uint32_t, uint32_t v0, GuestStep &s) { return w->ped && fn(v0, s) ? Call : Next; };
        };
        std::vector<Step> steps;
        steps.push_back([w, handle, stand, made](uint32_t, uint32_t, GuestStep &s) {
            const bool still = !made || (g_stands[stand].built && g_stands[stand].made == made && standIsOurs(g_stands[stand]));
            const uint32_t ped = pedOf(handle), clump = ped ? rd32(ped + l::kPedClump) : 0;
            w->model = made ? g_stands[stand].model : 0;
            if (!still || !clump || (!made && !cjClump()))
                return Next;
            w->ped = ped;
            const uint32_t list = rd32(clump + rd32(a::kGp + n::kClumpAnimsOfs));
            return rd32(list) && guestStep(s, l::kFnTakeAnims, clump) ? Call : Next;
        });
        steps.push_back(step([w](uint32_t v0, GuestStep &s) {
            w->anims = v0;
            const uint32_t task = rd32(rd32(w->ped + a::kPedIntelligence) + n::kIntelTasks + 4u * l::kPartialAnimTask);
            return task && guestStep(s, virtualFnOf(task, l::kVtTaskAbort), task, w->ped, 2, 0);
        }));
        steps.push_back(step([w](uint32_t, GuestStep &s) { return guestStep(s, virtualFnOf(w->ped, l::kVtPedDelete), w->ped); }));
        steps.push_back(step([w](uint32_t, GuestStep &s) {
            sa_guest::wr16(w->ped + l::kPedModel, 0xFFFFu); // as CPed::Dress does
            return guestStep(s, virtualFnOf(w->ped, l::kVtPedSetModel), w->ped, static_cast<uint32_t>(w->model));
        }));
        steps.push_back(step([w](uint32_t, GuestStep &s) { return w->anims && guestStep(s, l::kFnGiveAnims, rd32(w->ped + l::kPedClump), w->anims); }));
        steps.push_back([w, made, done](uint32_t, uint32_t, GuestStep &) {
            g_dressed += w->ped ? 1u : 0u;
            return done(w->ped ? made : ~0u), Next;
        });
        return runLookSteps(std::move(steps));
    }

    std::string report()
    {
        std::string t = fmt<160>(" look=%d,%zu,%u,%u,%u,%.1f,%.1f,%d", g_can && !g_broken ? theirLooksShown() ? 2 : 1 : 0, g_shelfPieces, g_builds, g_fails, g_dressed, g_lastMs, g_worstMs, g_spinLeft);
        for (int p = 0; p < sa_net::kMaxPlayers; ++p)
            if (const int s = g_players[p].stand; s >= 0 && g_stands[s].built)
                t += fmt<48>(" look%d=%d,%u", p, g_stands[s].model, g_stands[s].made);
        return t;
    }
    std::string command(const std::string &rest)
    {
        const std::vector<std::string> w = sa_util::splitWords(rest);
        if (!w.empty() && w[0] == "spin")
        {
            g_spinLeft = w.size() > 1 ? std::atoi(w[1].c_str()) : 100;
            if (w.size() > 2) // the same looks again
                g_dice.seed(static_cast<uint32_t>(std::atoi(w[2].c_str())));
            for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                if (g_players[p].stand >= 0)
                    return g_spinOf = p, g_spin = anyLook(), "ok player " + std::to_string(p);
            return "error nobody is shown with a look of their own";
        }
        if (!w.empty() && w[0] == "builds") // since the last time it was asked
        {
            std::string t = "ok " + clothescolors::coloursReport();
            for (const std::string &one : g_times)
                t += " build=" + one;
            return g_times.clear(), t;
        }
        if (w.size() == 2 && w[0] == "pace" && (w[1] == "on" || w[1] == "off"))
            return g_paced = w[1] == "on", "ok";
        if (w.size() == 2 && w[0] == "colours" && (w[1] == "on" || w[1] == "off" || w[1] == "check"))
            return clothescolors::setColourWay(w[1] == "on" ? clothescolors::Way::Ours : w[1] == "off" ? clothescolors::Way::Game : clothescolors::Way::Check), "ok";
        if (w.size() == 2 && (w[0] == "parts" || w[0] == "sums") && (w[1] == "on" || w[1] == "off"))
        {
            if (w[0] == "parts" && w[1] == "on" && !g_split && g_runtime)
                parts::install(*g_runtime);
            return (w[0] == "parts" ? g_split : g_sums) = w[1] == "on", "ok";
        }
        if (!w.empty() && (w[0] == "on" || w[0] == "off"))
            return showTheirLooks(w[0] == "on"), "ok";
        int stands = 0;
        for (const Stand &s : g_stands)
            stands += s.built;
        std::string t = fmt<224>("ok shown=%d builds=%u fails=%u last=%.1f worst=%.1f mean=%.1f bytes=%u stands=%d room=%u waits=%s", theirLooksShown() ? 1 : 0, g_builds, g_fails, g_lastMs, g_worstMs,
                                 g_builds ? g_sumMs / g_builds : 0.0, g_lastBytes, stands, heapRoom(), g_waits.empty() ? "-" : g_waits.c_str());
        if (const Look *mine = g_book.own())
            t += " own=" + written(*mine);
        for (int p = 0; p < sa_net::kMaxPlayers; ++p)
            if (const Look *theirs = g_book.of(p))
                t += fmt<16>(" p%d=", p) + written(*theirs);
        for (const Stand &s : g_stands)
            if (s.model >= 0)
                t += fmt<96>(" stand=%d,%d,%d,%d,%08x", s.model, s.txd, s.built ? 1 : 0, refsOf(s), rd32(s.info + l::kInfoCol));
        return t;
    }
    bool left()
    {
        return g_working || g_build || std::any_of(std::begin(g_stands), std::end(g_stands), [](const Stand &s) { return s.built; });
    }
}
