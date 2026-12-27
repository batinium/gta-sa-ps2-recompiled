// [sa] Mission scenes that wait for a spoken line: see sa_missionwait.h.
//
// A mission plays a line in four steps: 03CF load it into a slot, loop until 03D0 says it is loaded, 03D1 play, loop until 03D2 says
// it has ended. The load is asked for once. If it is dropped, if the disc image has no good data there, or if the sound's end is
// never reported, the loop never ends: in the scene of the first mission where Sweet rides off (INTRO1, the loop at 10462) CJ, Big
// Smoke and Ryder then sit on their bikes for ever. The original has the same loop.
//
// - 03D0: after kLoadMs of asking, the answer is "loaded". 03D1 looks for itself and plays nothing then, 03D2 says "ended".
// - 03D2: the sound is given up when its play time has stood still for kStillMs, or when it has run kStillMs past its own length.
//   The slot is cleared with the game's own function (as 040D does), the answer is "ended". A looped sound is left alone.
// Only time in which the script asks counts (kMostStepMs per ask at most; the radio asks as well and is not heard), so a pause or a
// slow frame gives nothing up.
// - A mission script that polls at one WAIT for kSceneMs with the black bars on is named in the log, once for each place.
#include "game/sa_missionwait.h"

#include "game/sa_addr.h"
#include "game/sa_diag.h"
#include "game/sa_guest.h"
#include "game/sa_sceneskip.h"
#include "core/guest/hook.h"
#include "util/clock.h"
#include "util/env.h"
#include "util/strfmt.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_control.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>

namespace gtasa::missionwait
{
    namespace
    {
        using namespace ::gtasa::addr::byfile::missionwait;
        using ::gtasa::addr::byfile::audio3d::kSoundManager;
        using sa_guest::rd16, sa_guest::rd32, sa_guest::rd8, sa_guest::inRam;
        constexpr double kLoadMs = 10000.0, kStillMs = 10000.0, kSceneMs = 30000.0, kMostStepMs = 100.0;
        constexpr uint32_t kSlots = 4u, kSounds = 200u;

        bool g_on = false;
        PS2Runtime::RecompiledFunction g_preload = nullptr, g_status = nullptr, g_play = nullptr, g_ended = nullptr, g_clear = nullptr;
        std::atomic<uint32_t> g_fastEnds{0}, g_loads{0}, g_ends{0}, g_scenes{0}; // given up / named

        // time spent asking; a gap counts as one step
        struct Asked
        {
            double last = 0.0, ms = 0.0;
            double step()
            {
                const double now = sa_clock::nowMsF(), d = last > 0.0 ? std::clamp(now - last, 0.0, kMostStepMs) : 0.0;
                last = now;
                ms += d;
                return d;
            }
        };
        struct Slot
        {
            Asked load, end;
            double still = 0.0; // how long the play time has stood
            int time = -2;
            double extra = 0.0; // a fast scene (sa_sceneskip.h): how much further the game's clock has come than the real one
            uint32_t gameMs = 0;
            double realMs = 0.0;
            bool loadGivenUp = false;
        } g_slot[kSlots]; // game thread
        uint32_t g_entity = 0; // CAEScriptAudioEntity, from the last of its functions called

        int16_t s16(uint32_t at) { return static_cast<int16_t>(rd16(at)); }
        // the slot's sound in the sound manager's list, 0: none
        uint32_t soundOf(uint32_t slot, uint32_t &index)
        {
            for (index = 0; index < kSounds; ++index)
                if (const uint32_t s = kSoundManager + kFirstSound + index * kSoundSize; rd16(s + kSoundActive) && s16(s + kSoundSlot) == static_cast<int16_t>(kFirstMissionSlot + slot))
                    return s;
            return 0;
        }
        std::string slotText(uint32_t entity, uint32_t slot)
        {
            const uint32_t e = entity + slot * kEntityStep;
            uint32_t i = 0;
            const uint32_t s = soundOf(slot, i);
            return sa_str::fmt<160>("slot %u: bank %d sound %d, %s", slot + 1u, static_cast<int>(rd32(e + kEntityBank)), static_cast<int>(rd32(e + kEntitySound)),
                                    s ? sa_str::fmt<96>("playing at %d of %d ms%s", s16(s + kSoundTime), s16(s + kSoundLength), rd16(s + kSoundOnChannel) ? "" : ", no free channel").c_str() : "not playing");
        }
        std::string missionText()
        {
            uint32_t s = rd32(addr::kActiveScripts);
            for (int i = 0; i < 100 && inRam(s, 0xE0u); ++i, s = rd32(s))
                if (rd8(s + kScriptIsMission))
                {
                    char name[9] = {};
                    for (uint32_t c = 0; c < 8; ++c)
                        name[c] = static_cast<char>(rd8(s + kScriptName + c));
                    return sa_str::fmt<64>("mission \"%s\" at %d", name, static_cast<int>(rd32(s + kScriptIp) - rd32(s + kScriptBase)));
                }
            return "no mission";
        }
        void nameWait(std::atomic<uint32_t> &count, const std::string &text)
        {
            if (count.fetch_add(1) >= 32)
                return;
            std::fprintf(stderr, "[sa-missionwait] %s\n", text.c_str());
            gtasa::diag::health::note("missionwait", text);
        }

        template <PS2Runtime::RecompiledFunction *Orig>
        PS2_GUEST_CC void newLineHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime) // load, play, clear: the waits start anew
        {
            if (const uint32_t slot = GPR_U32(ctx, 5) & 0xFFu; slot < kSlots)
                g_slot[slot] = {};
            (*Orig)(rdram, ctx, runtime);
        }

        PS2_GUEST_CC void statusHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t entry = ctx->pc, entity = GPR_U32(ctx, 4) + kEntity, slot = GPR_U32(ctx, 5) & 0xFFu, ra = GPR_U32(ctx, 31);
            g_status(rdram, ctx, runtime);
            if (entry != kFnStatus || ctx->pc != ra || slot >= kSlots || (GPR_U32(ctx, 2) & 0xFFu) == 1u)
                return;
            g_entity = entity;
            Slot &s = g_slot[slot];
            s.load.step();
            if (s.load.ms < kLoadMs)
                return;
            if (!s.loadGivenUp)
                nameWait(g_loads, missionText() + " waited 10 s for a line that does not load, it goes on without it. " + slotText(entity, slot));
            s.loadGivenUp = true;
            SET_GPR_U32(ctx, 2, 1u);
        }

        PS2_GUEST_CC void endedHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t entry = ctx->pc, engine = GPR_U32(ctx, 4), entity = engine + kEntity, slot = GPR_U32(ctx, 5) & 0xFFu, ra = GPR_U32(ctx, 31);
            g_ended(rdram, ctx, runtime);
            if (entry != kFnEnded || ctx->pc != ra || slot >= kSlots || (GPR_U32(ctx, 2) & 0xFFu) || (ra >= kFnRadioVolumes && ra < kFnRadioVolumesEnd))
                return;
            g_entity = entity;
            uint32_t index = 0;
            const uint32_t sound = soundOf(slot, index);
            if (!sound || s16(kSoundManager + kLoopStarts + 2u * index) != -1)
                return;
            Slot &s = g_slot[slot];
            const double d = s.end.step();
            const int time = s16(sound + kSoundTime), length = s16(sound + kSoundLength);
            s.still = time == s.time ? s.still + d : 0.0;
            s.time = time;
            const float speed = sa_guest::rdf(sound + kSoundSpeed);
            const bool over = length > 0 && speed > 0.1f && s.end.ms > length / speed + kStillMs;
            const uint32_t gameMs = rd32(addr::kTimerMs);
            const double realMs = sa_clock::nowMsF();
            if (sceneskip::fast() && s.gameMs)
                s.extra += std::max(0.0, static_cast<double>(gameMs - s.gameMs) - (realMs - s.realMs));
            s.gameMs = gameMs, s.realMs = realMs;
            const bool fastOver = sceneskip::fast() && sceneskip::lineOver(time, s.extra, length, speed);
            if (s.still < kStillMs && !over && !fastOver)
                return;
            if (fastOver)
                g_fastEnds.fetch_add(1, std::memory_order_relaxed);
            else
                nameWait(g_ends, missionText() + " waited for the end of a line that does not end, it goes on without it. " + slotText(entity, slot));
            const R5900Context kept = *ctx;
            const core::hook::CheckpointDefer defer(&runtime->eeScheduler());
            SET_GPR_U32(ctx, 4, engine);
            SET_GPR_U32(ctx, 5, slot);
            (void)(core::hook::callGuest(g_clear, kFnClear, ra, rdram, ctx, runtime) || core::hook::finishGuestCall(ra, rdram, ctx, runtime));
            *ctx = kept;
            g_slot[slot] = {};
            SET_GPR_U32(ctx, 2, 1u);
        }
    }

    void atWait(uint32_t script, uint32_t ip)
    {
        static uint32_t place = 0;
        static Asked asked;
        static bool named = false;
        if (!g_on || !rd8(script + kScriptIsMission))
            return;
        if (ip != place || !rd8(addr::kTheCamera + kCameraBars))
        {
            place = ip;
            asked = {};
            named = false;
            return;
        }
        asked.step();
        if (named || asked.ms < kSceneMs)
            return;
        named = true;
        nameWait(g_scenes, missionText() + " stands still in a scene for 30 s. " + (g_entity ? slotText(g_entity, 0) + "; " + slotText(g_entity, 1) : "No line was played yet"));
    }

    void install(PS2Runtime &runtime)
    {
        g_on = sa_env::defaultOn("SA_MISSION_WAIT");
        gtasa::diag::health::add("missionwait", "a mission goes on when a spoken line never loads or never ends (SA_MISSION_WAIT=0: off)", g_on);
        if (g_on)
            g_on = core::hook::replace(runtime, kFnClear, &newLineHook<&g_clear>, g_clear, "missionwait", "missionwait") &&
                   core::hook::replace(runtime, kFnPreload, &newLineHook<&g_preload>, g_preload, "missionwait", "missionwait") &&
                   core::hook::replace(runtime, kFnPlay, &newLineHook<&g_play>, g_play, "missionwait", "missionwait") &&
                   core::hook::replace(runtime, kFnStatus, &statusHook, g_status, "missionwait", "missionwait") &&
                   core::hook::replace(runtime, kFnEnded, &endedHook, g_ended, "missionwait", "missionwait");
        // missionwait -> counters
        ps2control::addCommand("missionwait", [](const std::string &, ps2control::Reply reply) {
            reply(sa_str::fmt<96>("ok on=%d loads=%u ends=%u scenes=%u fast=%u", g_on ? 1 : 0, g_loads.load(), g_ends.load(), g_scenes.load(), g_fastEnds.load()));
        });
    }
}
