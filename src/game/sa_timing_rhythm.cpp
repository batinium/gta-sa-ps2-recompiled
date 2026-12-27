// [sa] The rhythm games: dancing (script DANCE: Life's a Beach, the clubs) and the lowrider contests (script LOWGAME in main.scm: Cesar
// Vialpando, the challenge at Unity Station), at frame rates above 30 fps (SLUS_209.46 v1.03).
//
// Both read the beats with GET_BEAT_PROXIMITY (07B1): the time in ms to the beats around the place the sound chip plays at this moment (the
// IOP driver computes it for every frame's call), so arrows, windows, praise and the end of a song follow the song at every frame rate.
// What did not, below the 30 fps step (50/30):
// - BEAT: the time a script sees is one frame old and the button half a frame, so the middle of a window moved with the frame rate
//   (12 ms between 30 and 120 fps; "perfect" is 35 ms wide on each side). The times are moved by the missing half frames.
//   For one frame in nearly every 299 ms of the song (at 200 fps; at 30 in one block of 40) the driver's answer is a block back: the arrows
//   jumped and a hit judged in it was lost. Put right too (rhythm::SteadyBeats). SA_TIMING_BEAT=0: as is.
// - CHORD: a diagonal of the hopping contest made with two keys was judged by its first half (rhythm::HalfPress). SA_TIMING_CHORD=0: as is.
// - HYDRAULICS: CAutomobile::HydraulicControl counts frames until the raised car sinks back: 2 s at 30 fps, half a second at 120, with the
//   hiss every time; the next push on the stick then only wakes it up. SA_TIMING_HYDRAULICS=0: as is.
// DRAG: the contest is hopped with the right stick alone and shows a fixed camera, where the mouse and a finger already were the stick, but as
// a camera: up and down swapped, and weaker the more often the pad is read. Now a flick is a push that way (rhythm::Flick, used by
// sa_controls.cpp while the contest reads the stick). SA_HOP_DRAG=0: as is.
// DANCEKEYS: a dance names its steps with pictures of the four PlayStation buttons (sprites of LD_BEAT, no text the button prompts could
// change). For the keyboard and the pads without those symbols the arrows of the same texture set are drawn, in the direction the button has on
// the pad, and the arrow keys, the movement keys and the D-pad press it (sa_controls.cpp danceArrows). SA_DANCE_ARROWS=0: as is.
// The arrows' hit flash and the pull that holds the cars in their place are in sa_timing_scripts.cpp (script commands).
// Nothing changes at a step of 50/30 or more.
//
// Tests: `timing rhythm`: state and counters; `beat|chord|hydraulics|drag 0|1`: switch live; `delay MS`: the beats later by that much, at every
// frame rate (0; the sound is heard later than the chip plays it); `bot OFFSETS|off`: a player that presses every beat at beat + offset ms
// (comma separated, one after the other, again from the start), by the song's own clock; `log N`: note N rows, `dump FILE` write them;
// `start OFFSET [locals]`: a script of ScriptSpace.
#include "game/sa_timing.h"
#include "core/guest/hook.h"
#include "core/achievements/game.h"
#include "settings/settings.h"
#include "core/input/prompt_device.h"
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "game/sa_guest.h"
#include "game/sa_timing_engine_core.h"
#include "game/sa_timing_rhythm_core.h"
#include "util/clock.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "util/strfmt.h" // sa_str::fmt
#include "util/settings_rows.h" // settings::Rows

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_audio_out.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace gtasa::timing
{
    namespace
    {
        using sa_guest::rd16, sa_guest::rd32, sa_guest::rd8, sa_guest::rdf, sa_guest::wr16, sa_guest::wr32;
        namespace at = addr::rhythm;
        // CRunningScript
        constexpr uint32_t kName = 0x08u, kIp = 0x14u, kLocals = 0x3Cu;
        constexpr int kEntries = 20, kNext = 10; // beat times: -10 .. -1, 1 .. 10

        PS2Runtime::RecompiledFunction g_origBeat = nullptr, g_origService = nullptr, g_origPadCommand = nullptr, g_origHydraulics = nullptr;
        std::atomic<bool> g_beatOn{true}, g_chordOn{true}, g_hydraulicsOn{true}, g_dragOn{true};
        struct Seen // when a script last did something: on the clock, and in game frames for when the game itself stands still
        {
            std::atomic<int64_t> ns{0};
            std::atomic<uint32_t> frame{0};
            void now()
            {
                frame.store(rd32(addr::kFrameCounter), std::memory_order_relaxed);
                ns.store(sa_clock::nowNs(), std::memory_order_relaxed);
            }
            bool lately() const
            {
                const int64_t at = ns.load(std::memory_order_relaxed);
                return at && (sa_clock::nowNs() - at < 250000000 || rd32(addr::kFrameCounter) - frame.load(std::memory_order_relaxed) < 4u);
            }
        };
        Seen g_hopSeen, g_danceSeen; // the contest read the stick, a dance (or the arrows of one: in its "Are you sure?") the beats
        bool g_arrowsOfDance = false;
        Seen g_stepsSeen; // the dance itself read the beats: not in its question
        std::atomic<bool> g_danceArrows{true};
        std::atomic<int> g_delayMs{0};
        std::atomic<uint32_t> g_shifted{0}, g_mended{0}, g_hidden{0}, g_held{0};
        Ps2FrameTick g_tick;
        rhythm::HalfPress g_half;
        rhythm::SteadyBeats g_steady;
        int g_wanted = 0; // the button of the nearest beat, as the scripts read it last
        bool g_extendedBand = false; // the contest's current beat is in a newly widened scoring band
        int g_assistWanted = 0;
        uint32_t g_assistScript = 0;
        int32_t g_assistTime = 0;
        Seen g_assistSeen;

        // LOWGAME's second GET_BEAT_PROXIMITY supplies the time used by its scoring
        // comparisons. The handler has consumed its first operand when GetBeatInfo runs.
        // Check the instruction and output variables as well as the script name.
        bool lowriderJudgeRead(uint32_t script)
        {
            constexpr uint32_t kJudgeOffset = 109964u; // SLUS_209.46, main.scm
            const uint32_t ip = rd32(script + kIp) & PS2_RAM_MASK;
            return ip == addr::kScriptSpace + kJudgeOffset + 4u &&
                   rd16(ip - 4u) == 0x07B1u && rd8(ip - 2u) == 4u && rd8(ip - 1u) == 0u &&
                   rd8(ip) == 3u && rd16(ip + 1u) == 20u &&
                   rd8(ip + 3u) == 3u && rd16(ip + 4u) == 21u &&
                   rd8(ip + 6u) == 3u && rd16(ip + 7u) == 22u;
        }

        float framePart() { return ps2FramePart(rdf(addr::kTimerTimeStep)); } // of a 30 fps frame (1: nothing to correct)

        enum Game { kNone, kDance, kHop, kArrows };
        Game gameOf(uint32_t script)
        {
            char name[9] = {};
            for (uint32_t i = 0; i < 8u; ++i)
                name[i] = static_cast<char>(rd8(script + kName + i) & 0x7F);
            return !std::strcmp(name, "dance") || !std::strcmp(name, "DANCE") ? kDance
                   : !std::strcmp(name, "lowgame") || !std::strcmp(name, "LOWGAME") ? kHop
                   : !std::strcmp(name, "bdisply") || !std::strcmp(name, "BDISPLY") ? kArrows
                                                                                    : kNone;
        }

        // ---- tests: the player and the notes ----
        struct Beat
        {
            int64_t ns;
            int32_t index, button;
        };
        struct Row
        {
            int64_t ns, serviceNs;
            uint32_t gameMs, frame;
            int kind; // Game, or 10: pressed (index = the beat, time = the offset in ms), 11: the player's car (z)
            int32_t index, time, button, judged, result, score, other;
            float step, z, aheadMs, queuedMs;
        };
        std::mutex g_testMutex;
        std::vector<Row> g_rows; // from here on: g_testMutex
        size_t g_rowsWanted = 0;
        std::vector<int> g_offsets;
        Beat g_nextBeat[2]{}; // the nearest beat and the one after it, on the host's clock
        Game g_botGame = kNone;
        int32_t g_pressed = -1000000; // the last beat the bot pressed
        int64_t g_releaseNs = 0;
        int g_holding = 0;
        std::atomic<bool> g_testing{false};
        std::atomic<int64_t> g_serviceNs{0};
        struct Start
        {
            uint32_t offset = 0;
            std::vector<int32_t> locals;
        };
        std::vector<Start> g_starts;

        void keepTestRow(const Row &row)
        {
            if (g_rows.size() < g_rowsWanted)
                g_rows.push_back(row);
        }
        Row rowNow(int kind)
        {
            Row row{};
            row.kind = kind;
            row.ns = sa_clock::nowNs();
            row.serviceNs = g_serviceNs.load(std::memory_order_relaxed);
            row.gameMs = rd32(addr::kTimerMs);
            row.frame = rd32(addr::kFrameCounter);
            row.step = rdf(addr::kTimerTimeStep);
            row.aheadMs = static_cast<float>(ps2AudioProducedAheadMs());
            row.queuedMs = ps2AudioQueuedMs();
            return row;
        }

        // the beats as the driver gave them, on the host's clock: they were true when the frame before asked for them
        void watchBeats(uint32_t script, Game game, const int32_t (&raw)[kEntries * 2], int32_t next, int32_t shift)
        {
            std::lock_guard<std::mutex> lock(g_testMutex);
            const int32_t *prev = raw + (kNext - 1) * 2, *ahead = raw + kNext * 2;
            const bool past = prev[1] != 0 && (ahead[1] == 0 || std::abs(prev[0]) < std::abs(ahead[0]));
            const int32_t *closest = past ? prev : ahead, *after = past ? ahead : ahead + 2;
            const int32_t index = past ? next - 1 : next;
            const int64_t asked = g_serviceNs.load(std::memory_order_relaxed);
            if (game == kDance || game == kHop)
            {
                g_botGame = game;
                g_nextBeat[0] = {asked + closest[0] * 1000000ll, index, closest[1]};
                g_nextBeat[1] = {asked + after[0] * 1000000ll, index + 1, after[1]};
            }
            if (game != kNone && g_rowsWanted)
            {
                Row row = rowNow(game);
                const auto local = [&](uint32_t i) { return static_cast<int32_t>(rd32(script + kLocals + i * 4u)); };
                row.index = index;
                row.time = closest[0] + shift;
                row.button = closest[1];
                row.judged = game == kDance ? local(16) : game == kHop ? local(25) : local(24);
                row.result = game == kDance ? local(22) : game == kHop ? local(28) : local(23);
                row.score = static_cast<int32_t>(rd32(addr::kScriptSpace + (game == kDance ? at::kDanceScore : at::kHopScore)));
                row.other = game == kDance ? 0 : static_cast<int32_t>(rd32(addr::kScriptSpace + at::kHopOther));
                if (g_rows.empty() || g_rows.back().frame != row.frame || g_rows.back().kind != row.kind) // one of each a frame
                    keepTestRow(row);
            }
        }

        // 0x5814F0 CAudioEngine::GetBeatInfo(info) -> the 20 beats, a flag, the index of the next; only the script command calls it (script in $17)
        PS2_GUEST_CC void beatInfo(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t script = GPR_U32(ctx, 17) & PS2_RAM_MASK, ra = GPR_U32(ctx, 31);
            g_origBeat(rdram, ctx, runtime);
            if (ctx->pc != ra)
                return;
            const uint32_t info = GPR_U32(ctx, 2) & PS2_RAM_MASK;
            const Game game = gameOf(script);
            if (game == kDance || game == kHop)
                g_arrowsOfDance = game == kDance;
            if (game != kNone && g_arrowsOfDance)
                g_danceSeen.now();
            if (game == kDance)
                g_stepsSeen.now();
            if (game == kHop || script == g_assistScript)
                g_extendedBand = false; // a new read or a reused script slot invalidates the old input
            if (game == kNone || !rd32(info + at::kBeatLoaded))
                return;
            const float r = framePart();
            const int32_t shift = (g_beatOn.load(std::memory_order_relaxed) ? rhythm::beatShiftMs(r) : 0) + g_delayMs.load(std::memory_order_relaxed);
            int32_t raw[kEntries * 2];
            for (uint32_t i = 0; i < kEntries * 2; ++i)
                raw[i] = static_cast<int32_t>(rd32(info + i * 4u));
            // an answer that is a block of the song back (rhythm::SteadyBeats); at 30 fps as is
            int32_t next = static_cast<int32_t>(rd32(info + at::kBeatIndex));
            int32_t steady[kEntries * 2], steadyNext = next;
            std::copy(std::begin(raw), std::end(raw), steady);
            const bool mended = g_steady.mend(steady, steadyNext, g_serviceNs.load(std::memory_order_relaxed)) && r < 1.0f && g_beatOn.load(std::memory_order_relaxed);
            if (mended)
            {
                std::copy(std::begin(steady), std::end(steady), raw);
                next = steadyNext;
                wr32(info + at::kBeatIndex, static_cast<uint32_t>(next));
                g_mended.fetch_add(1, std::memory_order_relaxed);
            }
            if (g_testing.load(std::memory_order_relaxed))
                watchBeats(script, game, raw, next, shift);
            if (shift || mended)
            {
                for (int i = 0; i < kEntries; ++i)
                {
                    const int32_t native = rhythm::shiftedBeat(raw[i * 2], raw[i * 2 + 1], shift);
                    wr32(info + static_cast<uint32_t>(i) * 8u, static_cast<uint32_t>(native));
                    wr32(info + static_cast<uint32_t>(i) * 8u + 4u, static_cast<uint32_t>(raw[i * 2 + 1]));
                }
                g_shifted.fetch_add(1, std::memory_order_relaxed);
            }
            // [sa] DANCEKEYS: only the script that draws them sees arrows; the dance goes on asking for the four buttons
            if (game == kArrows && g_arrowsOfDance && danceShowsArrows())
                for (int i = 0; i < kEntries; ++i)
                    wr32(info + static_cast<uint32_t>(i) * 8u + 4u, static_cast<uint32_t>(rhythm::arrowOfButton(raw[i * 2 + 1])));
            if (game == kHop)
            {
                const int32_t *prev = raw + (kNext - 1) * 2, *ahead = raw + kNext * 2;
                const bool usePrev = prev[1] != 0 && (ahead[1] == 0 || std::abs(prev[0] + shift) < std::abs(ahead[0] + shift));
                const int32_t *nearest = usePrev ? prev : ahead;
                g_wanted = nearest[1];
                // Only this scoring read receives the eased current beat. The audio driver,
                // BDISPLY, other beat reads and the opponent's score retain their own values.
                if (settings::value("game.lowrider_timing") != 0 && lowriderJudgeRead(script) && ahead[1])
                {
                    const int32_t native = rhythm::shiftedBeat(ahead[0], ahead[1], shift);
                    const int32_t eased = rhythm::forgivingHopMs(native);
                    if (eased != native)
                        wr32(info + kNext * 8u, static_cast<uint32_t>(eased));
                    g_assistWanted = ahead[1];
                    g_extendedBand = rhythm::widenedHopBand(native, eased);
                    if (g_extendedBand)
                    {
                        g_assistScript = script;
                        g_assistTime = eased;
                        g_assistSeen.now();
                    }
                }
            }
        }

        // 0x3310A0 (script, id): the commands 1100 - 1199. 0494 GET_POSITION_OF_ANALOGUE_STICKS pad, 4 variables
        PS2_GUEST_CC void stickCommand(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31), script = GPR_U32(ctx, 4) & PS2_RAM_MASK;
            const float r = GPR_U32(ctx, 5) == 0x0494u && g_chordOn.load(std::memory_order_relaxed) ? framePart() : 1.0f;
            const bool hop = GPR_U32(ctx, 5) == 0x0494u && gameOf(script) == kHop;
            // A scoring read belongs to this script instance and its next stick
            // command only. Check the script's returned locals too, since script
            // slots can be reused after a mission is cancelled.
            const bool stick = GPR_U32(ctx, 5) == 0x0494u;
            const uint32_t assistIp = stick && g_extendedBand ? rd32(script + kIp) & PS2_RAM_MASK : 0;
            constexpr uint32_t kHopStickOffset = 119043u; // SLUS_209.46, main.scm
            const bool assist = hop && g_extendedBand && script == g_assistScript &&
                                assistIp == addr::kScriptSpace + kHopStickOffset + 2u &&
                                rd32(script + kLocals + 20u * 4u) == static_cast<uint32_t>(g_assistTime) &&
                                rd32(script + kLocals + 21u * 4u) == static_cast<uint32_t>(g_assistWanted) &&
                                rd32(addr::kFrameCounter) - g_assistSeen.frame.load(std::memory_order_relaxed) < 4u &&
                                sa_clock::nowNs() - g_assistSeen.ns.load(std::memory_order_relaxed) < 250000000 &&
                                settings::value("game.lowrider_timing") != 0;
            if (stick && g_extendedBand)
                g_extendedBand = false; // consume it even if the script or setting changed
            const bool look = hop && (r < 1.0f || assist);
            if (hop)
                g_hopSeen.now();
            const uint32_t ip = look ? rd32(script + kIp) : 0;
            g_origPadCommand(rdram, ctx, runtime);
            if (!look || ctx->pc != ra)
                return;
            // the operands: 04 pad, then four times 02 (a variable of main.scm) and its offset
            uint32_t to[4];
            for (uint32_t i = 0; i < 4u; ++i)
            {
                const uint32_t p = ip + 2u + i * 3u;
                if (rd8(p) != 2)
                    return;
                to[i] = addr::kScriptSpace + (static_cast<uint32_t>(rd8(p + 1u)) | static_cast<uint32_t>(rd8(p + 2u)) << 8);
            }
            const int dir = rhythm::direction(static_cast<int32_t>(rd32(to[2])), static_cast<int32_t>(rd32(to[3])));
            if (assist && dir != 0 && dir == g_assistWanted)
                core::achievements::ruleHit("lowrider-assist");
            if (r < 1.0f && g_half.hides(dir, g_wanted, r * rhythm::kRefMs))
            {
                wr32(to[2], 0u);
                wr32(to[3], 0u);
                g_hidden.fetch_add(1, std::memory_order_relaxed);
            }
        }

        // 0x142860 CAutomobile::HydraulicControl(car), only for cars with hydraulics
        PS2_GUEST_CC void hydraulics(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t car = GPR_U32(ctx, 4) & PS2_RAM_MASK, ra = GPR_U32(ctx, 31);
            const float r = g_hydraulicsOn.load(std::memory_order_relaxed) ? framePart() : 1.0f;
            const bool due = r >= 1.0f || g_tick.due(rd32(addr::kFrameCounter), r);
            const uint32_t count = rd16(car + at::kHydraulicCount), given = rhythm::HeldCounter::before(count, due);
            if (given != count)
                wr16(car + at::kHydraulicCount, static_cast<uint16_t>(given));
            g_origHydraulics(rdram, ctx, runtime);
            if (ctx->pc != ra)
                return;
            const uint32_t now = rd16(car + at::kHydraulicCount), keep = rhythm::HeldCounter::after(count, given, now, due);
            if (keep != now)
            {
                wr16(car + at::kHydraulicCount, static_cast<uint16_t>(keep));
                g_held.fetch_add(1, std::memory_order_relaxed);
            }
            if (g_testing.load(std::memory_order_relaxed))
            {
                std::lock_guard<std::mutex> lock(g_testMutex);
                const uint32_t ped = rd32(addr::kPlayersPed);
                if (g_rowsWanted && ped && rd32(ped + at::kPedVehicle) == car)
                {
                    Row row = rowNow(11);
                    const uint32_t m = rd32(car + 0x14u);
                    row.z = m ? rdf(m + 0x38u) : 0.0f;
                    row.index = static_cast<int32_t>(keep);
                    row.time = static_cast<int32_t>(rdf(m + 0x28u) * 10000.0f); // how upright, x 10000
                    keepTestRow(row);
                }
            }
        }

        // 0x5585B0 CAEAudioHardware::UpdateIOP: asks the sound driver, whose answer the scripts of the next frame read
        PS2_GUEST_CC void service(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ra = GPR_U32(ctx, 31);
            g_origService(rdram, ctx, runtime);
            g_serviceNs.store(sa_clock::nowNs(), std::memory_order_relaxed);
            if (ctx->pc != ra || !g_testing.load(std::memory_order_relaxed))
                return;
            std::vector<Start> starts;
            {
                std::lock_guard<std::mutex> lock(g_testMutex);
                starts.swap(g_starts);
            }
            for (const Start &s : starts) // CTheScripts::StartNewScript(ip) -> script
            {
                R5900Context call = *ctx;
                core::hook::CheckpointDefer defer(&runtime->eeScheduler());
                SET_GPR_U32(&call, 4, addr::kScriptSpace + s.offset);
                if (!core::hook::callGuest(runtime->lookupFunction(at::kFnStartNewScript), at::kFnStartNewScript, ra, rdram, &call, runtime))
                    continue;
                const uint32_t script = static_cast<uint32_t>(_mm_cvtsi128_si32(call.r[2])) & PS2_RAM_MASK;
                for (size_t i = 0; i < s.locals.size() && i < 16; ++i)
                    wr32(script + kLocals + static_cast<uint32_t>(i) * 4u, static_cast<uint32_t>(s.locals[i]));
            }
        }

        bool switched(const std::string &args, const char *name, std::atomic<bool> &on)
        {
            const size_t n = std::strlen(name);
            if (args.size() != n + 2 || args.compare(0, n, name) || args[n] != ' ')
                return false;
            on = args[n + 1] == '1';
            return true;
        }
    }

    bool hopWantsStick() { return g_dragOn.load(std::memory_order_relaxed) && g_hopSeen.lately(); }
    int64_t recentDanceEnd()
    {
        const int64_t at = g_stepsSeen.ns.load(std::memory_order_relaxed);
        const int64_t age = sa_clock::nowNs() - at;
        return at && age >= 2000000000ll && age < 90000000000ll ? at : 0;
    }
    bool danceRuns() { return g_danceSeen.lately(); }
    bool danceTakesArrows() { return g_danceArrows.load(std::memory_order_relaxed) && g_stepsSeen.lately(); }
    bool danceShowsArrows()
    {
        const core::prompts::Device d = core::prompts::active();
        return g_danceArrows.load(std::memory_order_relaxed) && d != core::prompts::Device::PlayStation && d != core::prompts::Device::Touch;
    }

    bool rhythmPad(uint32_t &buttons, float &x, float &y)
    {
        if (!g_testing.load(std::memory_order_relaxed))
            return false;
        std::lock_guard<std::mutex> lock(g_testMutex);
        if (g_offsets.empty())
            return false;
        const int64_t now = sa_clock::nowNs();
        if (g_holding && now >= g_releaseNs)
            g_holding = 0;
        for (const Beat &b : g_nextBeat)
        {
            if (g_holding || b.index <= g_pressed || b.button < 9 || b.button > 17)
                continue;
            const int offset = g_offsets[static_cast<size_t>(std::max(b.index, 0)) % g_offsets.size()];
            const int64_t due = b.ns + offset * 1000000ll;
            if (now < due || now - due > 100000000ll) // later than that: the beat was not known in time
                continue;
            g_pressed = b.index;
            g_holding = b.button;
            g_releaseNs = now + 90000000ll;
            Row row = rowNow(10);
            row.index = b.index;
            row.time = offset;
            row.button = b.button;
            row.other = static_cast<int32_t>((now - b.ns) / 1000); // when it really was, in microseconds
            if (g_rowsWanted)
                keepTestRow(row);
        }
        if (!g_holding)
            return false;
        buttons = 0;
        switch (g_holding)
        {
        case 14: g_botGame == kHop ? void(y = 1.0f) : void(buttons = 0x8000u); break;
        case 15: g_botGame == kHop ? void((x = -0.71f, y = -0.71f)) : void(buttons = 0x1000u); break;
        case 16: g_botGame == kHop ? void((x = 0.71f, y = 0.71f)) : void(buttons = 0x4000u); break;
        case 17: buttons = 0x2000u; break;
        case 9: x = -1.0f; break;
        case 10: x = 1.0f; break;
        case 11: x = 0.71f, y = -0.71f; break;
        case 12: x = -0.71f, y = 0.71f; break;
        case 13: y = -1.0f; break;
        default: return false;
        }
        return true;
    }

    std::string rhythmCommand(const std::string &args)
    {
        if (switched(args, "beat", g_beatOn) || switched(args, "chord", g_chordOn) || switched(args, "drag", g_dragOn) || switched(args, "hydraulics", g_hydraulicsOn))
            ;
        else if (args.rfind("delay ", 0) == 0)
            g_delayMs = std::clamp(std::atoi(args.c_str() + 6), -500, 500);
        else if (args.rfind("bot ", 0) == 0)
        {
            std::lock_guard<std::mutex> lock(g_testMutex);
            g_offsets.clear();
            for (const char *p = args.c_str() + 4; *p;)
            {
                char *end = nullptr;
                const long v = std::strtol(p, &end, 10);
                if (end == p)
                    break;
                g_offsets.push_back(static_cast<int>(v));
                p = *end == ',' ? end + 1 : end;
            }
            g_pressed = -1000000;
            g_holding = 0;
            g_nextBeat[0] = g_nextBeat[1] = {};
            g_testing = true;
        }
        else if (args.rfind("log ", 0) == 0)
        {
            std::lock_guard<std::mutex> lock(g_testMutex);
            g_rows.clear();
            g_rowsWanted = static_cast<size_t>(std::clamp(std::atoi(args.c_str() + 4), 0, 400000));
            g_testing = true;
        }
        else if (args.rfind("dump ", 0) == 0)
        {
            std::lock_guard<std::mutex> lock(g_testMutex);
            std::FILE *f = std::fopen(args.c_str() + 5, "w");
            if (!f)
                return "error cannot write the file";
            std::fprintf(f, "ns,service,gameMs,frame,kind,index,time,button,judged,result,score,other,step,z,ahead,queued\n");
            for (const Row &r : g_rows)
                std::fprintf(f, "%lld,%lld,%u,%u,%d,%d,%d,%d,%d,%d,%d,%d,%.5f,%.5f,%.3f,%.3f\n", static_cast<long long>(r.ns), static_cast<long long>(r.serviceNs),
                             r.gameMs, r.frame, r.kind, r.index, r.time, r.button, r.judged, r.result, r.score, r.other, r.step, r.z, r.aheadMs, r.queuedMs);
            std::fclose(f);
            return sa_str::fmt("ok rows=%zu", g_rows.size());
        }
        else if (args.rfind("start ", 0) == 0)
        {
            Start s;
            const char *p = args.c_str() + 6;
            char *end = nullptr;
            s.offset = static_cast<uint32_t>(std::strtoul(p, &end, 10));
            for (p = end; *p; p = end)
            {
                const long v = std::strtol(p, &end, 10);
                if (end == p)
                    break;
                s.locals.push_back(static_cast<int32_t>(v));
            }
            std::lock_guard<std::mutex> lock(g_testMutex);
            g_starts.push_back(s);
            g_testing = true;
        }
        else if (!args.empty())
            return "error usage: timing rhythm [beat|chord|hydraulics|drag 0|1 | delay MS | bot OFFSET,..|off | log N | dump FILE | start OFFSET [locals]]";
        std::lock_guard<std::mutex> lock(g_testMutex);
        return sa_str::fmt("ok beat=%d chord=%d drag=%d hopping=%d hydraulics=%d delay=%d hooked=%d%d%d%d shifted=%u mended=%u hidden=%u held=%u rows=%zu", g_beatOn.load() ? 1 : 0,
                           g_chordOn.load() ? 1 : 0, g_dragOn.load() ? 1 : 0, hopWantsStick() ? 1 : 0, g_hydraulicsOn.load() ? 1 : 0, g_delayMs.load(), g_origBeat ? 1 : 0, g_origService ? 1 : 0,
                           g_origPadCommand ? 1 : 0, g_origHydraulics ? 1 : 0, g_shifted.load(), g_mended.load(), g_hidden.load(), g_held.load(), g_rows.size());
    }

    void registerRhythmSettings()
    {
        settings::Rows{"Game", "Missions and saves"}.choice(
            "game.lowrider_timing", "Lowrider timing",
            "Original uses the game's timing. Forgiving widens the beat windows slightly in lowrider contests.",
            {{"Original", 0}, {"Forgiving", 1}}, 0);
    }

    void installRhythmFix(PS2Runtime &runtime)
    {
        g_beatOn = sa_env::defaultOn("SA_TIMING_BEAT");
        g_chordOn = sa_env::defaultOn("SA_TIMING_CHORD");
        g_hydraulicsOn = sa_env::defaultOn("SA_TIMING_HYDRAULICS");
        g_dragOn = sa_env::defaultOn("SA_HOP_DRAG");
        g_danceArrows = sa_env::defaultOn("SA_DANCE_ARROWS");
        const bool ok = hookIfFound(runtime, at::kFnGetBeatInfo, g_origBeat, &beatInfo) & hookIfFound(runtime, at::kFnUpdateIop, g_origService, &service) &
                        hookIfFound(runtime, at::kFnScriptCmdGroup11, g_origPadCommand, &stickCommand) &
                        hookIfFound(runtime, at::kFnHydraulicControl, g_origHydraulics, &hydraulics);
        std::fprintf(stderr, "[timing] rhythm games below the 30 fps step: beat %d, chord %d, hydraulics %d%s\n", g_beatOn.load() ? 1 : 0,
                     g_chordOn.load() ? 1 : 0, g_hydraulicsOn.load() ? 1 : 0, ok ? "" : " (a function was not found)");
    }
}
