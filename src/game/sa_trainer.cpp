// [sa] See sa_trainer.h.
#include "game/sa_ramview.h"
#include "game/sa_wideids.h" // [sa] wide ids: the model-info table's address
#include "game/sa_guest.h" // guest RAM accessors
#include "core/guest/hook.h" // [sa] core::hook::tryReplace / replace
#include "util/clock.h"
#include "util/strfmt.h" // sa_str::fmt
#include "util/str.h" // sa_util::lower (the .inc parts)
#include "util/sha256.h" // the mission backup hash (sa_trainer_quest.inc)
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include <deque>
#include "game/sa_trainer.h"
#include "ui/achievement_card_core.h" // sanitizeText: a text cut between letters
#include "game/sa_modkeymap.h" // [sa] "Choose another key" waits for the next key in the menu (captureGlue)
#include "game/sa_achievements.h" // [sa] achievements: cheatUsed (the session lock)
#include "core/input/noclip.h"
#include "core/input/pad_lock.h" // [sa] ui.menu_locks_input: the pad filter
#include "platform/second_screen.h" // [sa] the menu on a second screen
#include "game/sa_screen2.h"
#include "ui/overlay_exit.h" // touchOwned
#include "platform/input_router.h" // the touch controls' trainer button

#include "game/sa_controls.h"
#include "game/sa_coop.h" // [sa] Two players page
#include "game/sa_net_create.h" // [sa] free roam: the camera of "Create your CJ"
#include "game/sa_net_watch.h" // [sa] multiplayer: the camera of who watches
#include "core/input/prompt_device.h"
#include "game/sa_script.h"
#include "game/sa_lua.h"
#include "game/sa_lua_hud.h" // [sa] messages keep clear of a script's boxes
#include "game/sa_cleo.h"
#include "game/sa_mods.h"
#include "game/sa_newids.h"
#include "game/sa_newweapons.h"
#include "game/sa_modmgr.h"
#include "game/sa_diag.h"      // [sa] unified menu: the Tools tab opens the report page
#include "game/sa_padchord.h"  // [sa] a menu opened by the pad owns the whole pad
#include "core/input/tool_keys.h"  // [sa] unified menu: the Tools tab's key labels
#include "game/sa_keymap.h" // [sa] CONTROLS PAGE: controlsPageOn()
#include "game/sa_keymap_view.h" // [sa] F5 > Settings > Controls
#include "game/sa_menu_tabs.h" // [sa] unified menu: Mods / CLEO pages, the entry registry
#include "game/sa_trainer_lists.h"
#include "game/sa_modplaces.h"
#include "game/sa_trainer_places.h"
#include "game/sa_trainer_world.h" // [sa] saved places, clear area, weather lock, People, ammo set
#include "game/sa_wardrobe.h" // [sa] Player > Wardrobe
#include "game/sa_trainer_vehicle.h" // [sa] Tuning garage / Vehicle tools pages
#include "game/sa_tuning.h"
#include "game/sa_carlogic_ctl.h"
#include "game/sa_framefix.h" // [sa] CARS9: `framefix dump ID`
#include "platform/platform.h"
#include "ps2_runtime.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/settings_rows.h"
#include "core/achievements/page.h" // [sa] F5 > Achievements opens the page
#include "core/net/multiplayer_page.h" // [sa] F5 > Multiplayer opens the page
#include "ui/saves_page.h" // [sa] F5 > Saves opens the page
#include "ui/help_card.h"  // [sa] the help line's "more" and the help card (shared with F2)
#include "ui/toast.h"
#include "ui/tab_menu.h" // the trainer's window, rows and keys (sa_trainer_menu.inc)
#include "ui/overlay_exit.h"
#include "ui/pad_nav.h"   // [sa] the shared pad acts (the injected ones reach this menu too)
#include "ui/text_form.h"
#include "ui/prompts.h"       // [sa] button prompts that follow the device in use
#include "ui/prompts_menus.h"
#include "ui/menu_touch.h" // [sa] touch in the panel: arrows, switches, Go, drag scroll
#include "ui/theme.h"      // [uipolish] the shared look and text sizes
#include "ui/settings_menu.h"
#include "ui/ask_card.h" // [sa] F5 > Settings > Quit the game asks first
#include "ui/unified_menu.h" // [sa] unified menu: rail, description panel
#include "ui/menu_fit.h"     // [sa] fitted width, bottom sheet,  (docs/UX_MENUS.md)
#include "ui/gametext.h"    // [sa] the menus' language: the English text is looked up where it is drawn

#include "imgui.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace ps2_stubs
{
    void setMemoryCardWriteBlock(bool block, void (*onBlocked)()); // [sa] third_party/PS2Recomp MemoryCard.cpp (trainer missions)
}

namespace gt = ui::gametext; // [sa] tr(), trs(), tagged(): the English text is the key (ui/gametext.h)

namespace gtasa::trainer
{
    namespace
    {
        constexpr uint32_t kRamSize = PS2_RAM_SIZE;
        // CCheat's pad poll (reads the pad history for the cheat codes): called once per game frame on the game thread.
        // an address inside the padding between two functions: where a guest function we called returns to

        uint8_t *g_ram = nullptr;
        PS2Runtime *g_rt = nullptr;
        PS2Runtime::RecompiledFunction g_origFrame = nullptr;
        std::atomic<uint32_t> g_ticks{0};
        bool g_installed = false;

        // ---- guest RAM (host side; bounds-checked, like sa_controls) ----
        using sa_guest::inRam; // the guest RAM bound: sa_guest.h
        bool rd32(uint32_t a, uint32_t &v) { return sa_guest::readIn<uint32_t>(g_ram, a, v); }
        uint32_t rdu(uint32_t a)
        {
            uint32_t v = 0;
            rd32(a, v);
            return v;
        }
        bool wr32(uint32_t a, uint32_t v) { return sa_guest::writeIn<uint32_t>(g_ram, a, v); }
        float rdf(uint32_t a)
        {
            const uint32_t v = rdu(a);
            float f;
            std::memcpy(&f, &v, 4);
            return f;
        }
        bool wrf(uint32_t a, float f)
        {
            uint32_t v;
            std::memcpy(&v, &f, 4);
            return wr32(a, v);
        }
        bool wr8(uint32_t a, uint8_t v) { return sa_guest::writeIn<uint8_t>(g_ram, a, v); }
        bool wr16(uint32_t a, uint16_t v) { return sa_guest::writeIn<uint16_t>(g_ram, a, v); }
        uint32_t rd8(uint32_t a) { return g_ram && inRam(a, 1) ? g_ram[a] : 0u; }
        uint32_t rd16(uint32_t a) { return g_ram && inRam(a, 2) && !(a & 1u) ? uint32_t(g_ram[a]) | uint32_t(g_ram[a + 1]) << 8 : 0u; }

        // ---- the game's state (SLUS_209.46 v1.03; every address checked in a hidden run) ----
        constexpr uint32_t kPedFlags = 0x4A4u, kPedHealth = 0x580u, kPedMaxHealth = 0x584u, kPedArmour = 0x588u,
                           kPedVehicle = 0x5CCu, kPedHeading = 0x558u, kPedWeapons = 0x5E0u, kPedPlayerData = 0x4B8u;
        // [sa] Interior id ("area code"): CGame::currArea (int, $gp 0x66B0F0 + 0x778) is what the renderer / streaming compare every
        // entity's area byte (+0x2F, 13 = visible everywhere) against; 0 = outside. Script opcode 04BB SELECT_INTERIOR stores it and calls
        // CStreaming::RemoveBuildingsNotInArea(area) (0x2C4D20). Teleporting without it left the old interior selected (empty world).
        constexpr uint32_t kEntityArea = 0x2Fu;
        // [sa] model reload (trainer modreload): RemoveModel(id) evicts a loaded model (no reference check: the caller despawns first)
        constexpr uint32_t kModelInfoPtrs = ::gtasa::wideids::kModelInfoPtrs;  // CModelInfo::ms_modelInfoPtrs, id * 4; u16 refs at +8, s16 txd slot at +0xA
        constexpr uint32_t kStreamingInfo = ::gtasa::wideids::kStreamingInfo; // 12 bytes per id: flags (load state = flags & 7) at +6, size << 20 | sector offset at +8
        constexpr uint32_t kFirstTxdId = ::gtasa::wideids::kTxdBase;         // streaming id of txd slot n = kFirstTxdId + n


        // ---- [sa] toasts: short messages at the right edge for trainer actions; fade out. SA_TRAINER_TOASTS=0 = off (old behaviour) ----
        std::atomic<bool> g_toastsOn{sa_env::defaultOn("SA_TRAINER_TOASTS")}; // also a menu setting
        using ui::toast::kSeconds;
        void beepForText(const std::string &text); // [sa] below: the game's own frontend sound for a trainer action
        // [sa] SKINHEAP: every trainer message also goes to the run log (SA_TRAINER_LOG=0: not), so a crash report shows the skin
        // changes, spawns and teleports that came before it (the heap-exhausted crash of 2026-12-03 had none of them in its log)
        const bool g_toastLog = sa_env::defaultOn("SA_TRAINER_LOG");
        void toast(const std::string &text, bool force = false, float seconds = kSeconds)
        {
            const std::string english = gt::plainText(text); // [sa] a text with values (gt::tagged) is English here: the log, the beep's choice
            if (g_toastLog)
                std::fprintf(stderr, "[trainer] %s\n", english.c_str());
            if (!g_toastsOn.load() && !force)
                return;
            beepForText(english);
            ui::toast::show(text, seconds);
        }
        const char *itemName(const std::vector<lists::Item> &items, int id)
        {
            for (const lists::Item &it : items)
                if (it.id == id)
                    return it.name;
            return nullptr;
        }

        // ---- the game thread: jobs made of steps; a step is host code or one guest function call ----
        struct Game
        {
            uint32_t scratch; // guest stack the steps may use for call arguments (CVectors...)
        };
        struct Step
        {
            bool done = true;
            std::string msg = "ok";
            uint32_t addr = 0, a[4] = {};
            bool hasF = false; // [sa] f12 / f13 are set for the call (float arguments of the o32 / EE ABI)
            float f12 = 0, f13 = 0, f14 = 0;
            int wait = 0; // [sa] not done and no call: the job rests this many game frames, then its next step runs (no v0 change)
            uint32_t t[4] = {}; // [sa] arguments five to eight, then the stack's (GuestStep)
            uint64_t stack[4] = {};
            uint32_t sp = 0;
        };
        Step done(std::string m = "ok") { return Step{true, std::move(m), 0, {}, false, 0, 0, 0}; }
        Step waitFrames(int n)
        {
            Step s;
            s.done = false;
            s.wait = n;
            return s;
        }
        Step call(uint32_t addr, uint32_t a0 = 0, uint32_t a1 = 0, uint32_t a2 = 0, uint32_t a3 = 0)
        {
            Step s;
            s.done = false;
            s.addr = addr;
            s.a[0] = a0;
            s.a[1] = a1;
            s.a[2] = a2;
            s.a[3] = a3;
            return s;
        }
        Step callF(uint32_t addr, uint32_t a0, uint32_t a1, float f12, float f13)
        {
            Step s = call(addr, a0, a1);
            s.hasF = true;
            s.f12 = f12;
            s.f13 = f13;
            return s;
        }
        using StepFn = std::function<Step(Game &, uint32_t v0, int stage)>; // v0: result of the call the last step asked for
        struct Job
        {
            StepFn step;
            ps2control::Reply reply;
            bool reported = false; // watchdog already answered
            bool changes = true;   // [sa] achievements: the job changes the game (a cheat): the session lock. False: a sound, a read, a mod reload, a backup
        };
        uint32_t g_lastSpawned = 0, g_swapFrom = 0, g_prevVeh = 0; // g_prevVeh: the vehicle ridden when the spawn began (before the task clear); g_swapFrom: the vehicle the player left for a newly spawned one
        bool g_driveIn = true; // spawn a vehicle and sit in it (UI checkbox / `trainer drivein`); on by default, the choice is kept in sa.ini (trainer.drive_in)
        void setDriveIn(bool on)
        {
            g_driveIn = on;
            settings::setState({{"trainer.drive_in", on ? "1" : "0"}});
        }
        std::mutex g_mutex;
        std::deque<Job> g_jobs;
        constexpr size_t kMostJobs = 192; // a frame runs them all. Seven other players who appear at once ask for some ninety (sa_net.cpp); what does not fit is lost
        std::atomic<bool> g_forbidden{false}; // setForbidden()
        std::atomic<bool> g_shield{false};    // setShield()
        const char *const kForbidden = "error the host has switched the trainer off";
        // an action that may not be: says so once in a while; `reply` gets the reason
        void refuseAction(const ps2control::Reply &reply)
        {
            static std::atomic<double> quiet{0.0};
            if (const double now = sa_clock::nowMsF(); now >= quiet.load())
            {
                quiet = now + 1500.0;
                toast(TR_NOOP("The host has switched the trainer off"), true);
            }
            if (reply)
                reply(kForbidden);
        }

        void postSteps(StepFn f, ps2control::Reply reply = nullptr, bool changes = true)
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_jobs.size() < kMostJobs)
                g_jobs.push_back({std::move(f), std::move(reply), false, changes});
            else if (reply)
                reply("error trainer queue full");
        }
        void post(std::function<std::string(Game &)> f, ps2control::Reply reply = nullptr, bool changes = true)
        {
            postSteps([f](Game &g, uint32_t, int) { return done(f(g)); }, std::move(reply), changes);
        }

        // ---- [sa] trainer beep: the game's own frontend sound (the menu's), through the game's audio engine ----
        // CAudioEngine::ReportFrontendAudioEvent(engine 0x899C80, event, volume change 0.0, speed 1.0) is a thunk to
        // CAEFrontendAudioEntity::AddAudioEvent(entity = engine + 0xB4, event, f12 volume change, f13 speed) 0x559D50: the
        // pause menu calls it (events found at its call sites). It runs on the game thread as a job step, so the audio engine's
        // own state is not touched from another thread; it sends the sound to IOPAudio like any other. Not during loading /
        // on the title screen (no player ped: the engine may be half initialised). SA_TRAINER_BEEP=0 = off (old behaviour);
        // setting audio.trainer_beep (F2 Sound page, F5 settings).
        // frontend events seen in the pause menu in a hidden run: 0 pause open / close, 1 select (Cross), 2 back (Triangle), 3 move; 4 is the
        // fourth sound of the same menu bank (not heard in the menu run: used for errors, a guess by position), 5 = slider tick
        constexpr int kBeepOn = 1, kBeepOff = 2, kBeepError = 4;
        std::atomic<uint32_t> g_feCount{0}, g_feLast{0}, g_beepSent{0}, g_beepSkipped{0};
        PS2Runtime::RecompiledFunction g_origFrontend = nullptr;
        PS2Runtime::RecompiledFunction g_origFrontendThunk = nullptr;
        bool g_audioLog = sa_env::isSet("SA_AUDIO_LOG");
        PS2_GUEST_CC void frontendHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_feCount.fetch_add(1, std::memory_order_relaxed);
            g_feLast.store(getRegU32(ctx, 5), std::memory_order_relaxed);
            if (g_audioLog)
                std::fprintf(stderr, "[sa-audio] frontend event %u (vol %.2f speed %.2f) #%u\n", getRegU32(ctx, 5), ctx->f[12], ctx->f[13], g_feCount.load());
            g_origFrontend(rdram, ctx, runtime);
        }
        // CAudioEngine::ReportFrontendAudioEvent (0x580D70) is a tail call into AddAudioEvent made inside the generated code (not through
        // the function table), so the menu's own sounds are counted here, ours at 0x559D50
        PS2_GUEST_CC void frontendThunkHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_feCount.fetch_add(1, std::memory_order_relaxed);
            g_feLast.store(getRegU32(ctx, 5), std::memory_order_relaxed);
            if (g_audioLog)
                std::fprintf(stderr, "[sa-audio] frontend event %u (game) #%u\n", getRegU32(ctx, 5), g_feCount.load());
            g_origFrontendThunk(rdram, ctx, runtime);
        }
        uint32_t playerPed();
        bool beepEnabled()
        {
            if (sa_env::off("SA_TRAINER_BEEP"))
                return false;
            return settings::value("audio.trainer_beep") != 0;
        }
        void postBeep(int event)
        {
            if (!g_installed || !g_origFrontend)
                return;
            if (playerPed() == 0)
            {
                g_beepSkipped.fetch_add(1);
                return;
            }
            postSteps([event](Game &, uint32_t, int stage) {
                if (stage == 0)
                    return callF(addr::kFnFrontendAudioEvent, addr::kFrontendAudioEntity, static_cast<uint32_t>(event), 0.0f, 1.0f);
                g_beepSent.fetch_add(1);
                return done();
            }, nullptr, false); // a sound: no cheat
        }
        // classifies a toast text: "... off" / "... disabled" = off, "did not" / "cannot" / "failed" / "error" = error, else on
        void beepForText(const std::string &text)
        {
            if (!beepEnabled())
                return;
            std::string t = text;
            for (char &c : t)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            auto has = [&](const char *w) { return t.find(w) != std::string::npos; };
            const bool ends = [&](const char *w) { const size_t n = std::strlen(w); return t.size() >= n && t.compare(t.size() - n, n, w) == 0; }(" off");
            if (has("did not") || has("cannot") || has("failed") || has("error") || has("not found") || has("unknown"))
                postBeep(kBeepError);
            else if (ends || has(": off") || has("normal cycle") || has("unfroze") || has("unfrozen"))
                postBeep(kBeepOff);
            else
                postBeep(kBeepOn);
        }

        // The job running right now. A guest call can run into the EE scheduler's checkpoint, which unwinds the whole guest
        // call chain to the scheduler and resumes it later at ctx->pc (generated code is resumable that way). A call we made
        // from the frame hook then comes back to kReturnPad (its return address), where `continuation` carries on with the
        // saved context and finally runs the hooked function as if nothing had happened.
        constexpr int kJobTimeoutS = 20;
        struct Running
        {
            bool active = false;
            R5900Context saved;
            Job job;
            bool hasJob = false;
            int stage = 0;
            uint32_t v0 = 0, scratch = 0;
            int wait = 0; // [sa] game frames the job still rests (Step::wait)
            std::chrono::steady_clock::time_point started; // [sa] when the current job began (trainer watchdog)
        } g_run;

        // Runs steps until the queue is empty. false: a guest call was unwound; return from the hook at once.
        bool advance(R5900Context *ctx)
        {
            for (;;)
            {
                // [sa] trainer watchdog: a job that is still unfinished after kJobTimeoutS (a streaming wait that never ends, a guest call
                // that never returns to the pad) is dropped with an error so the queue goes on and the trainer never stays busy.
                // SA_TRAINER_WATCHDOG=0 disables it.
                static const bool wdOn = sa_env::defaultOn("SA_TRAINER_WATCHDOG");
                if (wdOn && g_run.hasJob && std::chrono::steady_clock::now() - g_run.started > std::chrono::seconds(kJobTimeoutS))
                {
                    std::fprintf(stderr, "[trainer] watchdog: job dropped at stage %d after %d s\n", g_run.stage, kJobTimeoutS);
                    toast("Trainer: action timed out");
                    if (g_run.job.reply)
                        g_run.job.reply("error timed out (trainer watchdog)");
                    g_run.job = Job{};
                    g_run.hasJob = false;
                }
                if (!g_run.hasJob)
                {
                    std::unique_lock<std::mutex> lock(g_mutex);
                    if (g_jobs.empty())
                        return true;
                    g_run.job = std::move(g_jobs.front());
                    g_jobs.pop_front();
                    if (g_run.job.changes && g_forbidden.load(std::memory_order_relaxed))
                    {
                        const ps2control::Reply reply = std::move(g_run.job.reply);
                        g_run.job = Job{};
                        lock.unlock(); // the message's beep is a job too
                        refuseAction(reply);
                        continue;
                    }
                    if (g_run.job.changes) // [sa] achievements: the one place a trainer action reaches the game (docs/ACHIEVEMENTS.md "The session lock")
                        gtasa::achievements::ruleHit("trainer-action");
                    g_run.hasJob = true;
                    g_run.started = std::chrono::steady_clock::now();
                    g_run.stage = 0;
                    g_run.v0 = 0;
                    g_run.wait = 0;
                }
                if (g_run.wait > 0) // [sa] a step asked to rest: one frame less, and the frame goes on without it
                {
                    --g_run.wait;
                    return true;
                }
                Game game{g_run.scratch};
                const Step s = g_run.job.step(game, g_run.v0, g_run.stage++);
                if (!s.done && s.wait > 0)
                {
                    g_run.wait = s.wait;
                    return true;
                }
                if (s.done)
                {
                    if (g_run.job.reply)
                        g_run.job.reply(s.msg);
                    g_run.job = Job{};
                    g_run.hasJob = false;
                    continue;
                }
                const PS2Runtime::RecompiledFunction fn = g_rt->lookupFunction(s.addr);
                if (!fn)
                {
                    g_run.v0 = 0;
                    continue;
                }
                auto set = [&](int r, uint32_t v) { ctx->r[r] = _mm_set_epi64x(0, static_cast<int64_t>(static_cast<int32_t>(v))); };
                set(4, s.a[0]);
                set(5, s.a[1]);
                set(6, s.a[2]);
                set(7, s.a[3]);
                if (s.hasF)
                {
                    ctx->f[12] = s.f12;
                    ctx->f[13] = s.f13;
                    ctx->f[14] = s.f14;
                }
                for (int i = 0; i < 4; ++i)
                    set(8 + i, s.t[i]);
                set(29, g_run.scratch - 0x10u);
                if (s.sp && s.sp + 0x20u <= PS2_RAM_SIZE) // [sa] the stack's arguments, 8 bytes each (GuestStep)
                {
                    for (uint32_t i = 0; i < 4; ++i)
                        std::memcpy(g_ram + s.sp + 8u * i, &s.stack[i], 8);
                    set(29, s.sp);
                }
                set(31, addr::kTrainerReturnPad);
                ctx->pc = s.addr;
                fn(g_ram, ctx, g_rt);
                if (g_checkpointUnwind || ctx->pc != addr::kTrainerReturnPad)
                    return false; // unwound: the scheduler resumes the callee, then kReturnPad
                g_run.v0 = getRegU32(ctx, 2);
            }
        }

        // ---- host state kept every frame ----
        struct Persistent
        {
            std::atomic<bool> god{false}, freezeClock{false};
            std::atomic<int> fh{12}, fm{0};
            std::atomic<bool> noclip{false};
            std::atomic<bool> freecam{false};
        } g_p;
        // [sa] free camera: input of the last pad poll, and the camera it holds (see camHook)
        struct FreecamIn
        {
            std::atomic<float> fwd{0}, side{0}, vert{0}, yaw{0}, pitch{0}, mdx{0}, mdy{0};
            std::atomic<bool> fast{false};
        } g_fcIn;
        struct FreecamState
        {
            bool have = false;
            float pos[3] = {};
            float yaw = 0, pitch = 0; // yaw: 0 = north, counter-clockwise (as the no-clip heading); pitch > 0 looks up
            std::chrono::steady_clock::time_point last;
        } g_fc;
        PS2Runtime::RecompiledFunction g_origCam = nullptr;
        std::atomic<uint32_t> g_fcSkipped{0}, g_fcApplied{0};
        constexpr uint32_t kCamArray = 0x174u, kCamStride = 0x238u;
        constexpr uint32_t kCamSource = 0x19Cu, kCamFront = 0x190u, kCamUp = 0x1B4u;
        // no-clip input of the last pad poll (game thread) and the position it holds
        struct NoclipIn
        {
            std::atomic<float> fwd{0}, side{0}, vert{0}, turn{0};
            std::atomic<bool> fast{false};
        } g_nc;
        struct NoclipState
        {
            bool have = false;
            float pos[3] = {};
            float heading = 0;
            uint32_t ent = 0;
            std::chrono::steady_clock::time_point last;
        } g_ncs;
        bool g_ncPending = false;

        uint32_t playerPed()
        {
            const uint32_t ped = rdu(addr::kPlayersPed);
            return inRam(ped, 0x800) ? ped : 0u;
        }
        bool inVehicle(uint32_t ped, uint32_t &veh)
        {
            veh = 0;
            if (!(rdu(ped + kPedFlags) & 0x100u))
                return false;
            const uint32_t v = rdu(ped + kPedVehicle);
            if (!inRam(v, 0x700))
                return false;
            veh = v;
            return true;
        }
        uint32_t posAddr(uint32_t ent)
        {
            const uint32_t m = rdu(ent + 0x14);
            return inRam(m, 0x40) ? m + 0x30u : ent + 4u;
        }

        // heading (radians, 0 = north, counter-clockwise) from the entity's forward vector (matrix +0x10)
        float entityHeading(uint32_t ent)
        {
            const uint32_t m = rdu(ent + 0x14);
            if (!inRam(m, 0x40))
                return 0.0f;
            return std::atan2(-rdf(m + 0x10), rdf(m + 0x14));
        }


        // [sa] Free camera. CCamera::Process runs CCam::Process of the active camera and then builds the view from that camera's
        // source / front / up. This wraps CCam::Process: the original runs (so the game's camera state machine stays consistent) and
        // afterwards the active camera's vectors are replaced by the free camera's. Off: nothing is written and the follow camera
        // continues from its own angles. SA_TRAINER_FREECAM=0 disables the feature (the entry is then not offered).
        PS2_GUEST_CC void camHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t cam = getRegU32(ctx, 4);
            g_origCam(rdram, ctx, runtime);
            if (!g_p.freecam.load())
            {
                g_fc.have = false;
                if (float src[3], front[3], up[3]; !g_checkpointUnwind && cam == addr::kTheCamera + kCamArray + kCamStride * rd8(addr::kTheCamera + 0x59u) &&
                                                   (gtasa::net::watch::camera(src, front, up) || gtasa::net::create::createCamera(src, front, up))) // [sa] multiplayer: another player is watched, CJ is dressed
                    for (int i = 0; i < 3; ++i)
                    {
                        wrf(cam + kCamSource + 4u * i, src[i]);
                        wrf(cam + kCamFront + 4u * i, front[i]);
                        wrf(cam + kCamUp + 4u * i, up[i]);
                    }
                // [sa] tuning garage: its orbit camera replaces the active camera's view the same way (sa_tuning.h)
                if (gtasa::tuning::inputActive() && !g_checkpointUnwind &&
                    cam == addr::kTheCamera + kCamArray + kCamStride * rd8(addr::kTheCamera + 0x59u))
                {
                    float src[3], front[3], up[3];
                    if (gtasa::tuning::cameraOverride(src, front, up))
                        for (int i = 0; i < 3; ++i)
                        {
                            wrf(cam + kCamSource + 4u * i, src[i]);
                            wrf(cam + kCamFront + 4u * i, front[i]);
                            wrf(cam + kCamUp + 4u * i, up[i]);
                        }
                }
                return;
            }
            if (g_checkpointUnwind) // the scheduler took over mid-call; this frame keeps the game's camera
            {
                ++g_fcSkipped;
                return;
            }
            ++g_fcApplied;
            const uint32_t active = addr::kTheCamera + kCamArray + kCamStride * rd8(addr::kTheCamera + 0x59u);
            if (cam != active)
                return;
            const auto now = std::chrono::steady_clock::now();
            float dt = std::chrono::duration<float>(now - g_fc.last).count();
            g_fc.last = now;
            dt = std::clamp(dt, 0.001f, 0.1f);
            if (!g_fc.have)
            {
                // start where the game's own camera is, looking where it looks
                float fx = rdf(cam + kCamFront), fy = rdf(cam + kCamFront + 4), fz = rdf(cam + kCamFront + 8);
                for (int i = 0; i < 3; ++i)
                    g_fc.pos[i] = rdf(cam + kCamSource + 4u * i);
                g_fc.yaw = std::atan2(-fx, fy);
                g_fc.pitch = std::asin(std::clamp(fz, -1.0f, 1.0f));
                g_fc.have = true;
            }
            const float mdx = g_fcIn.mdx.exchange(0.0f), mdy = g_fcIn.mdy.exchange(0.0f);
            g_fc.yaw -= mdx * 0.0025f + g_fcIn.yaw.load() * 1.8f * dt;
            g_fc.pitch = std::clamp(g_fc.pitch + mdy * 0.0025f + g_fcIn.pitch.load() * 1.4f * dt, -1.5f, 1.5f);
            const float speed = g_fcIn.fast.load() ? 60.0f : 10.0f;
            const float cy = std::cos(g_fc.yaw), sy = std::sin(g_fc.yaw), cp = std::cos(g_fc.pitch), sp = std::sin(g_fc.pitch);
            const float front[3] = {-sy * cp, cy * cp, sp};
            const float f = g_fcIn.fwd.load() * speed * dt, sd = g_fcIn.side.load() * speed * dt, v = g_fcIn.vert.load() * speed * dt;
            g_fc.pos[0] += front[0] * f + cy * sd;
            g_fc.pos[1] += front[1] * f + sy * sd;
            g_fc.pos[2] += front[2] * f + v;
            // up = right x front with right = (cos, sin, 0)
            const float right[3] = {cy, sy, 0.0f};
            const float up[3] = {right[1] * front[2] - right[2] * front[1], right[2] * front[0] - right[0] * front[2],
                                 right[0] * front[1] - right[1] * front[0]};
            for (int i = 0; i < 3; ++i)
            {
                wrf(cam + kCamSource + 4u * i, g_fc.pos[i]);
                wrf(cam + kCamFront + 4u * i, front[i]);
                wrf(cam + kCamUp + 4u * i, up[i]);
            }
        }

        void noclipTick();
        void setNoclip(bool on);
        void plForbidden(); // [sa] "never wanted" gives the game its wanted level back
        void plTick(); // [sa] player options, sa_trainer_player.inc
        void rcTick(); // [sa] the player in an RC vehicle, sa_trainer_rc.inc
        void plTeleportMarker(ps2control::Reply reply = nullptr); // [sa] the Teleport page row; defined in sa_trainer_player.inc
        void questTick(); // [sa] Experimental > Missions, sa_trainer_quest.inc
        void modEvictTick(); // [sa] live model refresh after a mod rescan (defined below modReload)
        void tpSettleTick(); // [sa] after a teleport: held at rest until the ground is there (below teleport())

        // [sa] God mode also sets the player's physical proofs (bullet, fire, explosion, collision, melee: what the script command
        // SET_CHAR_PROOFS sets). The top-up alone comes once per frame, at the pad poll: a hit that takes the health to 0 within one
        // frame (a car blowing up with CJ inside, a big fall or blast) had already started the death by then, and CJ lay dead or
        // went through WASTED with his health shown full. The bits CJ had before are put back when god mode goes off, or onto a
        // new ped. SA_TRAINER_GOD_PROOFS=0: the top-up only, as before.
        uint32_t g_godPed = 0;   // the ped whose proofs god mode set (0: none)
        uint8_t g_godSaved = 0;  // its proof bits before
        void godTick(uint32_t ped)
        {
            static const bool proofs = sa_env::defaultOn("SA_TRAINER_GOD_PROOFS");
            const bool on = ped && g_p.god.load() && !g_forbidden.load();
            if (g_godPed && (!on || g_godPed != ped))
            {
                if (g_godPed == ped) // god mode off: CJ's own bits back (a new player ped keeps its own)
                    wr8(g_godPed + addr::kPhysProofs, static_cast<uint8_t>((rd8(g_godPed + addr::kPhysProofs) & ~addr::kPhysProofsAll) | g_godSaved));
                g_godPed = 0;
            }
            if (!on)
                return;
            if (proofs)
            {
                const uint8_t cur = static_cast<uint8_t>(rd8(ped + addr::kPhysProofs));
                if (!g_godPed)
                    g_godPed = ped, g_godSaved = cur & addr::kPhysProofsAll;
                if ((cur & addr::kPhysProofsAll) != addr::kPhysProofsAll)
                    wr8(ped + addr::kPhysProofs, cur | addr::kPhysProofsAll);
            }
            const float maxHp = rdf(ped + kPedMaxHealth);
            if (maxHp > 0.0f && rdf(ped + kPedHealth) < maxHp)
                wrf(ped + kPedHealth, maxHp);
        }

        // [sa] God mode also skips the two kills that ignore the proofs and come between two top-ups: the death event a
        // vehicle blowing up gives everyone inside (its response zeroes the health and starts the die task) and the script
        // command SET_CHAR_HEALTH 0 (a die task added as a script event). For the player only, while god mode is on; the
        // event is simply not acted on (nothing of it was applied yet). SA_TRAINER_GOD_KILLS=0: as before (he dies).
        PS2Runtime::RecompiledFunction g_origDeathResponse = nullptr, g_origEventAdd = nullptr;
        std::atomic<uint32_t> g_godKillsSkipped{0};
        bool godShields(uint32_t ped) { return ped && ped == playerPed() && (g_shield.load() || (g_p.god.load() && !g_forbidden.load())); }
        void skipCall(R5900Context *ctx)
        {
            setReturnU32(ctx, 0);
            ctx->pc = getRegU32(ctx, 31);
        }
        PS2_GUEST_CC void deathResponseHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (godShields(rdu(getRegU32(ctx, 4))))
            {
                g_godKillsSkipped.fetch_add(1, std::memory_order_relaxed);
                return skipCall(ctx);
            }
            g_origDeathResponse(rdram, ctx, runtime);
        }
        PS2_GUEST_CC void eventAddHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (getRegU32(ctx, 31) == addr::kSetHealthZeroAddRa)
            {
                const uint32_t ped = playerPed();
                if (godShields(ped) && getRegU32(ctx, 4) == rdu(ped + addr::kPedIntelligence) + addr::kIntelEventGroup)
                {
                    g_godKillsSkipped.fetch_add(1, std::memory_order_relaxed);
                    return skipCall(ctx); // the caller's event (and the die task it holds) is destroyed right after
                }
            }
            g_origEventAdd(rdram, ctx, runtime);
        }

        void tickPersistent()
        {
            // [sa] achievements: a switch that keeps changing the game (god mode, no-clip, the frozen clock, never wanted, infinite armour,
            // regeneration; also when sa.ini restored it at start) locks the session. Free camera and the menu itself do not count.
            const bool allowed = !g_forbidden.load();
            if (allowed && (g_p.god.load() || g_p.noclip.load() || g_p.freezeClock.load())) // the player page's switches lock in plTick
                gtasa::achievements::ruleHit("trainer-switch");
            godTick(playerPed());
            if (g_p.noclip.load() && !g_ncPending)
            {
                g_ncPending = true;
                noclipTick();
            }
            if (allowed && g_p.freezeClock.load())
            {
                wr8(addr::kClockHours, static_cast<uint8_t>(g_p.fh.load()));
                wr8(addr::kClockMinutes, static_cast<uint8_t>(g_p.fm.load()));
            }
            plTick();
            rcTick();
            questTick();
            tpSettleTick();
            modEvictTick();
        }

        std::vector<std::function<void()>> g_frameCallbacks; // [sa] M3: set at install, game thread only afterwards

        PS2_GUEST_CC void frameHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_ticks.fetch_add(1, std::memory_order_relaxed);
            if (!g_run.active)
            {
                for (const auto &fn : g_frameCallbacks)
                    fn();
                g_run.saved = *ctx;
                g_run.active = true;
                g_run.scratch = (getRegU32(ctx, 29) & ~15u) - 0x400u;
                if (!advance(ctx))
                    return;
                g_run.active = false;
                *ctx = g_run.saved;
            }
            else if (g_run.hasJob && !g_run.job.reported &&
                     std::chrono::steady_clock::now() - g_run.started > std::chrono::seconds(kJobTimeoutS))
            {
                // [sa] watchdog, second half: a guest call we started is still unwound (never came back to the return pad). The game
                // thread keeps running (this branch is the proof), only the trainer job is stuck: report it once.
                g_run.job.reported = true;
                std::fprintf(stderr, "[trainer] watchdog: guest call of job stage %d has not returned after %d s\n", g_run.stage, kJobTimeoutS);
                toast("Trainer: action timed out");
                if (g_run.job.reply)
                    g_run.job.reply("error timed out (trainer watchdog, guest call did not return)");
                g_run.job.reply = nullptr;
            }
            tickPersistent();
            g_origFrame(rdram, ctx, runtime);
        }

        // reached when a guest function we called from frameHook finally returns after an unwind
        PS2_GUEST_CC void continuation(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            g_run.v0 = getRegU32(ctx, 2);
            if (!advance(ctx))
                return;
            g_run.active = false;
            *ctx = g_run.saved;
            tickPersistent();
            g_origFrame(rdram, ctx, runtime);
        }

        // ---- features (each builds a job) ----
        using sa_str::fmt; // printf into a std::string (util/strfmt.h); fmt<256>: this file's old buffer, longer text is cut as before

        const char *kNoPed = "error no player ped (loading?)";

        void setHealth(float v)
        {
            post([v](Game &) {
                const uint32_t ped = playerPed();
                if (!ped)
                    return std::string(kNoPed);
                wrf(ped + kPedHealth, v);
                toast(gt::tagged("Health set: {0}", {fmt<48>("%.0f", v)}));
                return std::string("ok");
            });
        }
        void setArmour(float v)
        {
            post([v](Game &) {
                const uint32_t ped = playerPed();
                if (!ped)
                    return std::string(kNoPed);
                wrf(ped + kPedArmour, v);
                toast(gt::tagged("Armour set: {0}", {fmt<48>("%.0f", v)}));
                return std::string("ok");
            });
        }
        void setMoney(int32_t v, bool add)
        {
            post([v, add](Game &) {
                const int32_t cur = static_cast<int32_t>(rdu(addr::kPlayerMoney));
                const int32_t now = add ? cur + v : v;
                wr32(addr::kPlayerMoney, static_cast<uint32_t>(now));
                wr32(addr::kPlayerDisplayMoney, static_cast<uint32_t>(now));
                toast(gt::tagged("Money: {0}", {fmt<48>("%d", now)}));
                return fmt<256>("ok %d", now);
            });
        }
        void setWanted(int level, ps2control::Reply reply = nullptr)
        {
            postSteps([level](Game &, uint32_t, int stage) {
                const uint32_t ped = playerPed();
                if (!ped)
                    return done(kNoPed);
                if (stage == 0)
                    return call(addr::kFnSetWantedLevel, ped, static_cast<uint32_t>(std::clamp(level, 0, 6)));
                toast(gt::tagged("Wanted level: {0}", {fmt<48>("%d", std::clamp(level, 0, 6))}));
                return done();
            }, std::move(reply));
        }
        void setTime(int h, int m, bool freeze)
        {
            g_p.fh = std::clamp(h, 0, 23);
            g_p.fm = std::clamp(m, 0, 59);
            g_p.freezeClock = freeze;
            world::onClockSet(h, m, freeze); // [sa] the frozen clock is kept in sa.ini (trainer.lock_time)
            post([](Game &) {
                wr8(addr::kClockHours, static_cast<uint8_t>(g_p.fh.load()));
                wr8(addr::kClockMinutes, static_cast<uint8_t>(g_p.fm.load()));
                wr16(addr::kClockSeconds, 0);
                toast(gt::tagged("Time set: {0}:{1}", {fmt<48>("%02d", g_p.fh.load()), fmt<48>("%02d", g_p.fm.load())}));
                return std::string("ok");
            });
        }
        void setWeather(int id, ps2control::Reply reply = nullptr)
        {
            if (id < 0)
            {
                post([](Game &) {
                    wr16(addr::kForcedWeather, 0xFFFFu); // back to the normal cycle
                    toast("Weather: normal cycle");
                    return std::string("ok");
                }, std::move(reply));
                return;
            }
            postSteps([id](Game &, uint32_t, int stage) {
                if (stage == 0)
                    return call(addr::kFnForceWeatherNow, static_cast<uint32_t>(id));
                const char *wn = itemName(lists::weather(), id);
                toast(gt::tagged("Weather: {0}", {std::string(wn ? wn : "?")}));
                return done();
            }, std::move(reply));
        }
        // the teleport before the safe one below (SA_TRAINER_TP_SAFE=0)
        // [sa] Leaving an interior for the outside: the game's own exit turns the interior's extra colour set off (CTimeCycle::StopExtraColour(0)
        // = flag 0, blend 0.0, nothing else). A trainer jump skipped that, so the whole outside kept the interior's dim grey light and a
        // sky fading to black. Only when the area really goes from an interior to 0: outside-to-outside keeps whatever the story set.
        // SA_TRAINER_TP_EXTRACOLOUR=0 = the old behaviour (left on).
        void leaveInteriorLight(uint32_t oldArea, int newArea)
        {
            static const bool on = sa_env::defaultOn("SA_TRAINER_TP_EXTRACOLOUR");
            if (!on || oldArea == 0 || newArea != 0)
                return;
            wr32(addr::kExtraColourOn, 0u);
            wr32(addr::kExtraColourInter, 0u);
        }

        void teleportOld(float x, float y, float z, ps2control::Reply reply, const char *label, int interior)
        {
            const std::string what = label ? fmt<256>("Teleport: %s", label) : fmt<256>("Teleported: %.0f, %.0f, %.0f", x, y, z);
            static const bool keepInterior = sa_env::off("SA_TRAINER_TP_INTERIOR");
            if (keepInterior)
                interior = -1;
            postSteps([x, y, z, what, interior](Game &g, uint32_t, int stage) {
                const uint32_t ped = playerPed();
                if (!ped)
                    return done(kNoPed);
                uint32_t veh = 0;
                const bool driving = inVehicle(ped, veh);
                // [sa] stage 0: select the target interior (what SELECT_INTERIOR + SET_CHAR_AREA_VISIBLE do), then the move proper
                if (interior >= 0)
                {
                    if (stage == 0)
                    {
                        leaveInteriorLight(rdu(addr::kCurrArea), interior);
                        wr32(addr::kCurrArea, static_cast<uint32_t>(interior));
                        wr8(ped + kEntityArea, static_cast<uint8_t>(interior));
                        if (driving)
                            wr8(veh + kEntityArea, static_cast<uint8_t>(interior));
                        return call(addr::kFnRemoveBuildingsNotInArea, static_cast<uint32_t>(interior));
                    }
                    --stage;
                }
                // [sa] A vehicle is moved like no-clip does: out of the world, matrix position written, back in. (0x501610, which
                // the research doc called CVehicle::Teleport, is not that: it crashed the game thread; its SA_TRAINER_VEHTP_OLD
                // comparison path was removed 2026-11-29.)
                if (driving)
                {
                    if (stage == 0)
                        return call(addr::kFnWorldRemove, veh);
                    if (stage == 1)
                    {
                        const uint32_t m = rdu(veh + 0x14);
                        if (inRam(m, 0x40))
                        {
                            wrf(m + 0x30, x);
                            wrf(m + 0x34, y);
                            wrf(m + 0x38, z);
                        }
                        for (uint32_t off : {0x44u, 0x48u, 0x4Cu, 0x50u, 0x54u, 0x58u}) // move / turn speed
                            wrf(veh + off, 0.0f);
                        return call(addr::kFnWorldAdd, veh);
                    }
                    stage -= 2; // 2: load scene
                    if (stage == 0)
                    {
                        wrf(g.scratch + 0, x);
                        wrf(g.scratch + 4, y);
                        wrf(g.scratch + 8, z);
                        return call(addr::kFnLoadScene, g.scratch);
                    }
                    toast(what);
                    return done();
                }
                if (stage == 0)
                {
                    wrf(g.scratch + 0, x);
                    wrf(g.scratch + 4, y);
                    wrf(g.scratch + 8, z);
                    return call(addr::kFnPedTeleport, ped, g.scratch);
                }
                if (stage == 1)
                    return call(addr::kFnLoadScene, g.scratch); // streams the map around the new spot
                toast(what);
                return done();
            }, std::move(reply));
        }
        // [sa] Safe teleport. Every trainer teleport comes here (coordinates, places, saved places, the map marker, the mod-script
        // and saved-places hooks). Before, a burst of teleports with a car (the menu's Enter held, saved places clicked in a row)
        // moved the car into a spot whose collision was not streamed in yet: it fell through the floor, met the ground once it
        // loaded and was thrown off at a huge speed; a speed that ends up not a number makes the game thread hang in the collision
        // code (sa_physguard.h). Now:
        // - rapid repeats collapse: a teleport still queued when a newer one is asked for is dropped, only the newest runs;
        // - leaving an interior for the outside (or entering one) selects the target's area first; the buildings of the old area
        //   are dropped only when the area really changes;
        // - a vehicle is moved out of the world, placed flat (its heading kept, upright), at rest, and put back; on foot the
        //   game's CPed::Teleport; then CStreaming::LoadScene and REQUEST_COLLISION around the target;
        // - afterwards the player (or the vehicle) is held at rest at the target, every frame, until the game finds the ground
        //   there (GET_GROUND_Z_FOR_3D_COORD from just above the target: the collision has arrived); one inside the ground is put
        //   on top of it. 4 s at most.
        // SA_TRAINER_TP_SAFE=0: the old teleport (no hold, no collapsing, the area always reset).
        constexpr uint16_t kOpRequestCollision = 0x04E4, kOpTpGroundZ = 0x02CE;
        struct TpHold
        {
            bool active = false;
            uint32_t ent = 0;      // the player ped or the vehicle it drives
            bool veh = false;
            float x = 0, y = 0, z = 0;
            int frames = 0;
            bool probeBusy = false;
            uint32_t seq = 0;
            std::chrono::steady_clock::time_point started;
        } g_tpHold; // game thread only
        std::atomic<uint32_t> g_tpSeq{0}, g_tpDropped{0}, g_tpHeld{0}, g_tpGround{0}, g_tpLifted{0}, g_tpTimeouts{0};
        const bool g_tpSafe = sa_env::defaultOn("SA_TRAINER_TP_SAFE");

        void tpRest(uint32_t ent)
        {
            for (uint32_t off : {0x44u, 0x48u, 0x4Cu, 0x50u, 0x54u, 0x58u}) // move / turn speed
                wrf(ent + off, 0.0f);
        }
        void tpPlace(uint32_t ent, float x, float y, float z)
        {
            const uint32_t m = rdu(ent + 0x14);
            if (!inRam(m, 0x40))
                return;
            wrf(m + 0x30, x);
            wrf(m + 0x34, y);
            wrf(m + 0x38, z);
        }
        // the vehicle flat and upright, facing where it faced (north when that is not a number)
        void tpUpright(uint32_t veh)
        {
            const uint32_t m = rdu(veh + 0x14);
            if (!inRam(m, 0x40))
                return;
            float fx = rdf(m + 0x10), fy = rdf(m + 0x14);
            float len = std::sqrt(fx * fx + fy * fy);
            if (!std::isfinite(len) || len < 0.01f)
                fx = 0.0f, fy = 1.0f, len = 1.0f;
            fx /= len;
            fy /= len;
            writeUprightRows(m, fx, fy, wrf);
        }

        // game thread, every frame (tickPersistent)
        void tpSettleTick()
        {
            TpHold &h = g_tpHold;
            if (!h.active)
                return;
            const uint32_t ped = playerPed();
            uint32_t veh = 0;
            const bool driving = ped && inVehicle(ped, veh);
            const uint32_t ent = driving ? veh : ped;
            if (!ped || ent != h.ent) // the player left / changed the vehicle, died, a load: nothing to hold
            {
                h.active = false;
                return;
            }
            ++h.frames;
            // at rest where we put it: a fall through ground that has no collision yet never starts
            tpRest(ent);
            const uint32_t m = rdu(ent + 0x14);
            if (inRam(m, 0x40) && rdf(m + 0x38) < h.z - 0.25f)
                tpPlace(ent, h.x, h.y, h.z);
            if (std::chrono::steady_clock::now() - h.started > std::chrono::seconds(4))
            {
                ++g_tpTimeouts;
                std::fprintf(stderr, "[trainer] teleport: no ground found at %.1f, %.1f, %.1f after %d frames: let go\n", h.x, h.y, h.z, h.frames);
                h.active = false;
                return;
            }
            if (h.probeBusy || h.frames % 4 != 1)
                return;
            h.probeBusy = true;
            const uint32_t seq = h.seq;
            const float x = h.x, y = h.y, z = h.z;
            // inside a building 3 m up is the floor above: CJ came back on top of the room (Johnson house)
            const float from = z + (rdu(addr::kCurrArea) ? 0.5f : 3.0f);
            const bool queued = script::call(kOpTpGroundZ, {script::Arg::real(x), script::Arg::real(y), script::Arg::real(from), script::Arg::out()},
                                             [seq, x, y, z](const script::Result &r) {
                TpHold &hh = g_tpHold;
                if (!hh.active || hh.seq != seq)
                    return;
                hh.probeBusy = false;
                const float gz = r.ok && !r.out.empty() ? r.out[0].asFloat() : 0.0f;
                // 0 = nothing hit (no collision loaded); a ground far below is another floor / the map under an interior
                if (!(std::isfinite(gz) && gz != 0.0f && gz > z - 40.0f && gz < z + 3.5f))
                    return;
                const float clear = hh.veh ? 1.2f : 1.0f;
                ++g_tpGround;
                if (gz + clear > z)
                {
                    ++g_tpLifted;
                    tpPlace(hh.ent, x, y, gz + clear);
                }
                tpRest(hh.ent);
                hh.active = false;
            });
            if (!queued)
                h.probeBusy = false;
        }

        // interior: 0 = outside, N = that interior id; -1 = leave the current one alone (SA_TRAINER_TP_INTERIOR=0 behaves like -1 always)
        void teleport(float x, float y, float z, ps2control::Reply reply = nullptr, const char *label = nullptr, int interior = 0)
        {
            if (!g_tpSafe)
                return teleportOld(x, y, z, std::move(reply), label, interior);
            if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || std::fabs(x) > 6000.0f || std::fabs(y) > 6000.0f || z < -200.0f || z > 3000.0f)
            {
                if (reply)
                    reply("error teleport target outside the map");
                return;
            }
            const std::string what = label ? fmt<256>("Teleport: %s", label) : fmt<256>("Teleported: %.0f, %.0f, %.0f", x, y, z);
            static const bool keepInterior = sa_env::off("SA_TRAINER_TP_INTERIOR");
            if (keepInterior)
                interior = -1;
            const uint32_t seq = ++g_tpSeq;
            auto shift = std::make_shared<int>(0); // 1 when stage 0 needed no guest call (the area did not change)
            postSteps([x, y, z, what, interior, seq, shift](Game &g, uint32_t, int stage) {
                if (seq != g_tpSeq.load()) // a newer teleport is queued: only that one runs
                {
                    ++g_tpDropped;
                    return done("ok skipped (a newer teleport follows)");
                }
                const uint32_t ped = playerPed();
                if (!ped)
                    return done(kNoPed);
                uint32_t veh = 0;
                const bool driving = inVehicle(ped, veh);
                if (stage == 0)
                {
                    g_tpHold.active = false; // the previous one's hold ends here
                    bool changed = false;
                    if (interior >= 0)
                    {
                        changed = rdu(addr::kCurrArea) != static_cast<uint32_t>(interior);
                        leaveInteriorLight(rdu(addr::kCurrArea), interior);
                        wr32(addr::kCurrArea, static_cast<uint32_t>(interior));
                        wr8(ped + kEntityArea, static_cast<uint8_t>(interior));
                        if (driving)
                            wr8(veh + kEntityArea, static_cast<uint8_t>(interior));
                    }
                    if (changed)
                        return call(addr::kFnRemoveBuildingsNotInArea, static_cast<uint32_t>(interior));
                    *shift = 1;
                }
                const int st = stage + *shift; // 1.. : the move
                if (driving)
                {
                    if (st == 1)
                    {
                        tpRest(veh);
                        return call(addr::kFnWorldRemove, veh);
                    }
                    if (st == 2)
                    {
                        tpUpright(veh);
                        tpPlace(veh, x, y, z);
                        tpRest(veh);
                        return call(addr::kFnWorldAdd, veh);
                    }
                }
                else if (st == 1)
                {
                    tpRest(ped);
                    wrf(g.scratch + 0, x);
                    wrf(g.scratch + 4, y);
                    wrf(g.scratch + 8, z);
                    return call(addr::kFnPedTeleport, ped, g.scratch);
                }
                if (st == (driving ? 3 : 2))
                {
                    wrf(g.scratch + 0, x);
                    wrf(g.scratch + 4, y);
                    wrf(g.scratch + 8, z);
                    return call(addr::kFnLoadScene, g.scratch); // streams the map around the new spot
                }
                // the collision around the target, then hold until the ground is there (tpSettleTick)
                script::call(kOpRequestCollision, {script::Arg::real(x), script::Arg::real(y)}, [](const script::Result &) {});
                tpRest(driving ? veh : ped);
                TpHold &h = g_tpHold;
                h.active = true;
                h.ent = driving ? veh : ped;
                h.veh = driving;
                h.x = x, h.y = y, h.z = z;
                h.frames = 0;
                h.probeBusy = false;
                h.seq = seq;
                h.started = std::chrono::steady_clock::now();
                ++g_tpHeld;
                toast(what);
                return done();
            }, std::move(reply));
        }
        void teleportPlace(const places::Place &p, ps2control::Reply reply = nullptr)
        {
            teleport(p.x, p.y, p.z, std::move(reply), p.name, p.interior);
        }
        // [sa] The weapon's model has to be resident before CPed::GiveWeapon, otherwise the HUD icon and the held model never draw
        // (the cheat weapon sets request the models first). SA_TRAINER_WEAPON_NOLOAD=1 gives the weapon without it (old behaviour).
        // SA_TRAINER_WEAPON_NOEQUIP=1 does not switch to the weapon afterwards (GiveWeapon itself never equips).
        int weaponModel(int type)
        {
            static const int kModel[47] = {0,   331, 333, 334, 335, 336, 337, 338, 339, 341, 321, 322, 323, 0,   325, 326,
                                           342, 343, 344, 0,   0,   0,   346, 347, 348, 349, 350, 351, 352, 353, 355, 356,
                                           372, 357, 358, 359, 360, 361, 362, 363, 364, 365, 366, 367, 368, 369, 371};
            return type > 0 && type < 47 ? kModel[type] : 0;
        }
        // A model asked for the way the game's cheats do it, flag 8: it stays in memory for good until the flag is taken back, which the cheats do
        // when the thing is made. Whatever was made holds it from then on. SA_TRAINER_MODEL_FREE=0: it stays, as before
        struct HeldModel
        {
            uint32_t model = 0;
            int left = 0; // calls still to make
            static bool frees()
            {
                static const bool on = sa_env::defaultOn("SA_TRAINER_MODEL_FREE");
                return on;
            }
            static bool heldNow(uint32_t id) { return rd8(kStreamingInfo + 12u * id + 6u) & 8u; } // the game itself wants it always
            Step request(int id)
            {
                model = static_cast<uint32_t>(id);
                left = frees() && !heldNow(model) ? 2 : 0;
                return call(addr::kFnRequestModel, model, 8u);
            }
            bool giveBack(Step &s) // false: nothing left to call
            {
                if (left <= 0)
                    return false;
                s = call(left-- == 2 ? addr::kFnSetModelIsDeletable : addr::kFnSetModelTxdIsDeletable, model);
                return true;
            }
        };
        void giveWeapon(int type, int ammo, ps2control::Reply reply = nullptr)
        {
            static const bool noLoad = sa_env::is1("SA_TRAINER_WEAPON_NOLOAD");
            static const bool noEquip = sa_env::is1("SA_TRAINER_WEAPON_NOEQUIP");
            int model = newweapons::heldModelOf(type); // [sa] weapon.dat's: a mod can give a disc weapon another model
            if (noLoad || !model)
                model = noLoad ? 0 : weaponModel(type);
            const int item = type, variant = type - newweapons::kFirstTrainerId; // [sa] a mod's new weapon: its disc type, with its own model
            if (variant >= 0 && !newweapons::typeAt(variant, type, model))
            {
                if (reply)
                    reply("error no such weapon");
                return;
            }
            postSteps([type, ammo, model, item, variant, held = std::make_shared<HeldModel>()](Game &, uint32_t, int stage) {
                const uint32_t ped = playerPed();
                if (!ped)
                    return done(kNoPed);
                if (model)
                {
                    if (stage == 0)
                        return held->request(model);
                    if (stage == 1)
                        return call(addr::kFnLoadAllRequestedModels, 0u);
                    stage -= 2;
                }
                if (stage == 0 && variant >= 0)
                    newweapons::giveNext(variant);
                if (stage == 0)
                    return call(addr::kFnGiveWeapon, ped, static_cast<uint32_t>(type), static_cast<uint32_t>(std::clamp(ammo, 1, 99999)), 1u);
                if (stage == 1 && !noEquip)
                    return call(addr::kFnSetCurrentWeapon, ped, static_cast<uint32_t>(type));
                if (Step s; held->giveBack(s)) // the weapon he carries keeps its model by itself
                    return s;
                const char *wn = itemName(lists::weapons(), item);
                toast(gt::tagged("Weapon given: {0}", {std::string(wn ? wn : "?")}));
                return done();
            }, std::move(reply));
        }
        void applyCheat(int index, ps2control::Reply reply = nullptr)
        {
            postSteps([index](Game &, uint32_t, int stage) {
                const uint32_t fn = rdu(addr::kCheatTable + 4u * static_cast<uint32_t>(std::clamp(index, 0, 91)));
                if (fn < addr::kGuestRamLow || fn >= addr::kCheatFnLimit)
                    return done("error no such cheat");
                if (stage == 0)
                    return call(fn);
                const char *cn = itemName(lists::cheats(), index);
                toast(gt::tagged("Cheat activated: {0}", {std::string(cn ? cn : "?")}));
                return done();
            }, std::move(reply));
        }
        uint32_t plPedHandle(uint32_t ped); // sa_trainer_player.inc
        constexpr uint16_t kOpClearTasksNow = 0x0792; // CLEAR_CHAR_TASKS_IMMEDIATELY
        constexpr uint16_t kOpWarpFromCar = 0x0362; // WARP_CHAR_FROM_CAR_TO_COORD
        void spawnVehicleSteps(int model, ps2control::Reply reply, bool drive);

        // [sa] drive = true: afterwards the player is warped into the driver's seat (the game's own CTaskSimpleCarSetPedInAsDriver::ProcessPed
        // called on a task block built in scratch memory: vehicle at +0x10, warp flag at +0x18). SA_TRAINER_DRIVE_IN=0 never does it.
        void spawnVehicle(int model, ps2control::Reply reply = nullptr, bool drive = false)
        {
            static const bool noDrive = sa_env::off("SA_TRAINER_DRIVE_IN");
            if (noDrive)
                drive = false;
            // [sa] not a vehicle model: no CModelInfo, the guest call through its NULL vtable kills the main thread. A mod's new
            // vehicle (sa_newids.h) has one.
            if ((model < 400 || model > 611) && gtasa::newids::vehicleDonor(model) < 0)
            {
                toast(gt::tagged("Vehicle {0} does not exist", {fmt<48>("%d", model)}));
                if (reply)
                    reply(fmt<256>("error model %d is not a vehicle model (400-611, or a mod's new vehicle: newids cars)", model));
                return;
            }
            if (!rdu(kModelInfoPtrs + 4u * static_cast<uint32_t>(model))) // its vehicles.ide line did not reach the game: the same end
            {
                toast(gt::tagged("Vehicle {0} does not exist", {fmt<48>("%d", model)}));
                if (reply)
                    reply(fmt<256>("error vehicle %d has no model info (mods report: its vehicles.ide line)", model));
                return;
            }
            // [sa] Whatever CJ is doing (getting in or out, a jump from a moving car, a fall) is cleared before he is seated: the
            // seat call replaces only the default task, so the old one kept running in the new car (dragging him out of it or
            // back to the old one, or never ending, which also kept him from getting out). SA_TRAINER_DRIVE_CLEAR=0: not cleared.
            static const bool noClear = sa_env::off("SA_TRAINER_DRIVE_CLEAR");
            if (!drive || noClear)
            {
                g_prevVeh = 0; // [sa] no stale vehicle from an earlier spawn that ended early (the clear path notes it fresh)
                return spawnVehicleSteps(model, std::move(reply), drive);
            }
            post([model, reply](Game &) {
                const uint32_t ped = playerPed(), h = ped ? plPedHandle(ped) : 0u;
                // [sa] the vehicle CJ rides now, noted BEFORE the tasks are cleared: clearing a rider's tasks (a bicycle / bike most of
                // all) can drop the "in vehicle" state, and the swap below then no longer knew which vehicle the camera followed.
                static const bool noCam = sa_env::off("SA_TRAINER_DRIVE_CAM");
                uint32_t old = 0;
                g_prevVeh = 0;
                if (ped && !noCam && inVehicle(ped, old))
                    g_prevVeh = old;
                if (!h || !gtasa::script::call(kOpClearTasksNow, {gtasa::script::Arg::integer(static_cast<int32_t>(h))},
                                               [model, reply](const gtasa::script::Result &) { spawnVehicleSteps(model, reply, true); }))
                    spawnVehicleSteps(model, reply, true);
                return std::string("ok");
            });
        }

        void spawnVehicleSteps(int model, ps2control::Reply reply, bool drive)
        {
            // [sa] SETTLE (public issue 56): a bike spawned and seated in the same frame never ran one frame of its own before the
            // player sat on it: its +0xAC (centre of mass height) kept the constructor's 0.1 instead of the handling's value (-0.09 on the
            // Sanchez, set by the first physics frame of a bike nobody rides) and its front wheel lifted about 40 % more, in the
            // acceleration and under braking, until CJ got off and on again. The seat of a car, bike or bicycle waits kSettle game frames
            // (SA_TRAINER_SPAWN_SETTLE=0: seated at once, the old behaviour).
            static const int kSettle = sa_env::intClamped("SA_TRAINER_SPAWN_SETTLE", 3, 0, 30);
            struct Flow
            {
                int fin = 2;          // the stage at which the seat call has returned
                bool placed = false;  // the car is turned, noted and owned (done once, the wait comes after it)
            };
            auto flow = std::make_shared<Flow>();
            postSteps([model, drive, flow](Game &g, uint32_t v0, int stage) {
                if (stage >= flow->fin)
                {
                    // stage 2: the warp call has returned
                    const uint32_t ped = playerPed();
                    uint32_t veh = 0;
                    if (ped && inVehicle(ped, veh))
                    {
                        toast("Driving the new vehicle");
                        // the camera still follows the vehicle the player left: point it at the new one
                        const uint32_t froms[2] = {g_swapFrom, g_prevVeh == g_swapFrom ? 0u : g_prevVeh};
                        bool restored = false;
                        for (uint32_t from : froms)
                            if (from && from != veh)
                            {
                                const uint32_t slots[] = {addr::kTheCamera + 0x14u, addr::kTheCamera + kCamArray + 0x21Cu, addr::kTheCamera + kCamArray + kCamStride + 0x21Cu,
                                                          addr::kTheCamera + kCamArray + 2u * kCamStride + 0x21Cu};
                                for (uint32_t a : slots)
                                    if (rdu(a) == from)
                                        wr32(a, veh);
                                // [sa] the follow camera of a bicycle / bike keeps its own mode and angles: the game's own restore (jump cut)
                                // and "behind the player" make it build the new vehicle's camera. SA_TRAINER_DRIVE_CAM=0: pointer rewrite only.
                                static const bool noCam = sa_env::off("SA_TRAINER_DRIVE_CAM");
                                if (!noCam && !restored)
                                {
                                    restored = true;
                                    gtasa::script::call(0x02EBu, {}, [](const gtasa::script::Result &) {}); // RESTORE_CAMERA_JUMPCUT
                                    gtasa::script::call(0x0373u, {}, [](const gtasa::script::Result &) {}); // SET_CAMERA_BEHIND_PLAYER
                                }
                            }
                    }
                    g_swapFrom = 0;
                    g_prevVeh = 0;
                    return done(fmt<256>("ok vehicle %08x driving=%d", g_lastSpawned, ped && veh ? 1 : 0));
                }
                if (!playerPed())
                    return done(kNoPed);
                if (stage == 0)
                    return call(addr::kFnVehicleCheat, static_cast<uint32_t>(model));
                if (!v0)
                {
                    toast(gt::tagged("Vehicle {0} did not spawn", {fmt<48>("%d", model)}));
                    return done(fmt<256>("error model %d did not spawn", model));
                }
                if (!flow->placed)
                {
                    const char *vn = itemName(lists::vehicles(), model);
                    toast(gt::tagged("Car spawned: {0}", {std::string(vn ? vn : "?")}));
                }
                // the game places it across the player's heading; turn it to face the same way (flat, upright, at rest)
                const uint32_t ped = playerPed(), m = rdu(v0 + 0x14), pm = rdu(ped + 0x14);
                if (!flow->placed && inRam(m, 0x40) && inRam(pm, 0x40))
                {
                    float fx = rdf(pm + 0x10), fy = rdf(pm + 0x14);
                    const float len = std::sqrt(fx * fx + fy * fy);
                    if (len > 0.01f)
                    {
                        fx /= len;
                        fy /= len;
                        writeUprightRows(m, fx, fy, wrf);
                        for (uint32_t off : {0x44u, 0x48u, 0x4Cu, 0x50u, 0x54u, 0x58u}) // move / turn speed
                            wrf(v0 + off, 0.0f);
                    }
                }
                g_lastSpawned = v0;
                // [sa] the spawned car is the player's own: without this bit the game's seat code takes CJ sitting in it as car theft
                // and raises the wanted level (public issue 55). SA_TRAINER_SPAWN_OWNED=0 = old behaviour.
                static const bool owned = sa_env::defaultOn("SA_TRAINER_SPAWN_OWNED");
                if (owned)
                    wr8(v0 + addr::kVehFlags432, static_cast<uint8_t>(rd8(v0 + addr::kVehFlags432) | addr::kVehFlag432Taken));
                // helicopters, planes and boats showed no such difference (checked +0xAC of seated-at-once and parked ones); they are
                // seated at once, as before (type byte +0x5D0, eVehicleType: 3 heli, 4 plane, 5 boat, 7 / 8 the fixed-wing / rotor stand-ins FHELI / FPLANE)
                const uint8_t vtype = rd8(v0 + 0x5D0u);
                const bool afloatOrAir = vtype == 3 || vtype == 4 || vtype == 5 || vtype == 7 || vtype == 8;
                // Out of another vehicle every kind waits: the old one's sound code notices only in its own next frame that the driver is gone, and
                // clears the one "who drives" ($gp+0x18C0) of all vehicles. Seated before that, the new engine never heard the gas and brake (#56).
                uint32_t left = g_prevVeh;
                const bool swaps = left || inVehicle(playerPed(), left);
                if (drive && kSettle > 0 && (!afloatOrAir || swaps) && !flow->placed)
                {
                    flow->placed = true;
                    flow->fin = 3; // the seat is the next stage's call, the finish the one after
                    return waitFrames(kSettle);
                }
                uint32_t cur = 0;
                // [sa] Already driving another vehicle (the usual case when spawning several in a row): leave it first, the way the
                // game's own seat code leaves things (driver slot empty, ped not "in vehicle"), then sit in the new one. Before this the
                // spawn was skipped silently while in a vehicle and the player stayed in the old one. SA_TRAINER_DRIVE_SWAP=0 = old behaviour.
                static const bool noSwap = sa_env::off("SA_TRAINER_DRIVE_SWAP");
                if (drive && !noSwap && inVehicle(playerPed(), cur) && cur != v0)
                {
                    const uint32_t me = playerPed();
                    for (uint32_t slot = 0x468u; slot <= 0x474u; slot += 4u) // driver and passenger slots
                        if (rdu(cur + slot) == me)
                            wr32(cur + slot, 0);
                    wr32(me + kPedVehicle, 0);
                    wr32(me + kPedFlags, rdu(me + kPedFlags) & ~0x100u);
                    g_swapFrom = cur;
                    cur = 0;
                }
                if (drive && !noSwap && g_prevVeh && g_prevVeh != v0)
                {
                    // the task clear already took CJ off the old vehicle (bicycle / bike): make sure no seat of it still names him
                    const uint32_t me = playerPed();
                    for (uint32_t slot = 0x468u; slot <= 0x474u; slot += 4u)
                        if (me && rdu(g_prevVeh + slot) == me)
                            wr32(g_prevVeh + slot, 0);
                    if (!g_swapFrom)
                        g_swapFrom = g_prevVeh;
                }
                if (drive && !inVehicle(playerPed(), cur))
                {
                    for (uint32_t off = 0; off < 0x40; off += 4)
                        wr32(g.scratch + 0x100 + off, 0);
                    wr32(g.scratch + 0x110, v0);
                    wr8(g.scratch + 0x118, 1); // warp
                    return call(addr::kFnSetPedInAsDriver, g.scratch + 0x100, playerPed());
                }
                return done(fmt<256>("ok vehicle %08x", v0));
            }, std::move(reply));
        }

        // [sa] trainer modreload NAME|ID: after a file in the mods folder changed, evicts the model (a vehicle or a weapon) and its
        // texture dictionary and streams them in again, so the new files show without a restart. Vehicles: the instances this
        // trainer spawned or the player is not in are despawned first (RemoveModel does not look at references), the model's
        // reference count must then be 0, and one car is respawned in front of the player. Weapons: unequipped, reloaded, equipped.
        // The txd is evicted only if a mod ever replaced its archive entry (it may be shared). `mods reload` first rescans the folder.
        struct ModTarget
        {
            int model = 0;   // streaming id (= model id)
            int weapon = 0;  // eWeaponType, 0 = a vehicle
            std::string name;
        };
        bool resolveModTarget(const std::string &arg, ModTarget &t)
        {
            auto norm = [](std::string s) {
                std::string o;
                for (char c : s)
                    if (std::isalnum(static_cast<unsigned char>(c)))
                        o += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                return o;
            };
            const std::string want = norm(arg);
            if (want.empty())
                return false;
            auto number = [&](int &v) {
                char *end = nullptr;
                v = static_cast<int>(std::strtol(arg.c_str(), &end, 0));
                return end && *end == 0 && end != arg.c_str();
            };
            int n = 0;
            if (number(n))
            {
                if (n >= 400 && n <= 611)
                    return t = ModTarget{n, 0, itemName(lists::vehicles(), n) ? itemName(lists::vehicles(), n) : "vehicle"}, true;
                for (const lists::Item &w : lists::weapons())
                    if (weaponModel(w.id) == n)
                        return t = ModTarget{n, w.id, w.name}, true;
                return false;
            }
            for (const lists::Item &v : lists::vehicles())
                if (norm(v.name) == want)
                    return t = ModTarget{v.id, 0, v.name}, true;
            for (const lists::Item &w : lists::weapons())
                if (weaponModel(w.id) && norm(w.name) == want)
                    return t = ModTarget{weaponModel(w.id), w.id, w.name}, true;
            return false;
        }
        void modReload(const ModTarget &t, ps2control::Reply reply)
        {
            struct Plan
            {
                std::vector<Step> calls;
                size_t pos = 0;
                int phase = 0; // 0 build, 1 first calls, 2 check + second calls, 3 done
                bool respawn = false, owned = false; // owned: the player has the weapon (slot table at ped + 0x5E0, 0x1C bytes each, type first)
                std::string msg;
            };
            auto plan = std::make_shared<Plan>();
            static const bool trace = sa_env::isSet("SA_MODS_TRACE");
            postSteps([t, plan](Game &, uint32_t, int) -> Step {
                auto next = [&](size_t &pos) {
                    const Step &c = plan->calls[pos++];
                    if (trace)
                        std::fprintf(stderr, "[sa-mods] modreload %s: call %08x(%x, %x)\n", t.name.c_str(), c.addr, c.a[0], c.a[1]);
                    return c;
                };
                const uint32_t id = static_cast<uint32_t>(t.model);
                const uint32_t info = rdu(kModelInfoPtrs + 4u * id);
                auto refs = [&] { return rd16(info + 8); };
                for (;;)
                {
                    if (plan->phase == 0)
                    {
                        const uint32_t ped = playerPed();
                        if (!ped)
                            return done(kNoPed);
                        if (!inRam(info, 0x20))
                            return done("error model has no model info");
                        if (t.weapon)
                        {
                            for (uint32_t slot = 0; slot < 13; ++slot)
                                if (rdu(ped + kPedWeapons + 0x1Cu * slot) == static_cast<uint32_t>(t.weapon))
                                    plan->owned = true;
                            if (plan->owned)
                                plan->calls.push_back(call(addr::kFnSetCurrentWeapon, ped, 0u)); // unarmed: the held model goes
                        }
                        else
                        {
                            uint32_t pv = 0;
                            inVehicle(ped, pv);
                            std::vector<uint32_t> cars;
                            for (uint32_t v : {g_lastSpawned, pv})
                                if (v && inRam(v, 0x700) && rd16(v + 0x22) == id && std::find(cars.begin(), cars.end(), v) == cars.end())
                                    cars.push_back(v);
                            if (refs() > 0 && !cars.empty() && cars.front() == pv)
                                return done("error leave the vehicle first");
                            if (refs() > 0)
                                for (uint32_t v : cars)
                                {
                                    const uint32_t dtor = rdu(rdu(v) + 8u); // vtable slot 2: the deleting destructor
                                    if (!inRam(dtor, 4))
                                        continue;
                                    plan->calls.push_back(call(addr::kFnWorldRemove, v));
                                    plan->calls.push_back(call(dtor, v, 1u));
                                    plan->respawn = true;
                                }
                        }
                        plan->phase = 1;
                        plan->pos = 0;
                    }
                    if (plan->phase == 1)
                    {
                        if (plan->pos < plan->calls.size())
                            return next(plan->pos);
                        // everything that used the model is gone: its references must be 0 (a weapon keeps one that nobody
                        // released: the spike's weapon reload worked with it)
                        if (!t.weapon && refs() != 0)
                            return done(fmt<256>("error %u instance(s) of %s remain (traffic or parked cars are not despawned); model kept", refs(), t.name.c_str()));
                        plan->calls.clear();
                        auto *mods = gtasa::mods::current();
                        const uint32_t txdId = kFirstTxdId + rd16(info + 0xA);
                        std::string what = "model";
                        bool evictTxd = false;
                        if (mods && rd16(info + 0xA) < 0x7FFFu)
                        {
                            const std::string txdName = mods->imgEntryAt(rdu(kStreamingInfo + 12u * txdId + 8u) & 0xFFFFFu);
                            evictTxd = !txdName.empty() && mods->touchedImg(txdName);
                            if (evictTxd)
                                what += " + " + txdName;
                        }
                        plan->msg = fmt<256>("ok reloaded %s (%s)", t.name.c_str(), what.c_str());
                        if (rdu(kStreamingInfo + 12u * id + 4u) >> 16 & 7u) // loaded / requested (byte +6)
                            plan->calls.push_back(call(addr::kFnRemoveModel, id));
                        if (evictTxd)
                            plan->calls.push_back(call(addr::kFnRemoveModel, txdId));
                        const bool free = HeldModel::frees() && !HeldModel::heldNow(id);
                        plan->calls.push_back(call(addr::kFnRequestModel, id, 8u));
                        plan->calls.push_back(call(addr::kFnLoadAllRequestedModels, 0u));
                        if (t.weapon && plan->owned)
                            plan->calls.push_back(call(addr::kFnSetCurrentWeapon, playerPed(), static_cast<uint32_t>(t.weapon)));
                        for (const uint32_t fn : {addr::kFnSetModelIsDeletable, addr::kFnSetModelTxdIsDeletable})
                            if (free)
                                plan->calls.push_back(call(fn, id));
                        plan->phase = 2;
                        plan->pos = 0;
                    }
                    if (plan->phase == 2)
                    {
                        if (plan->pos < plan->calls.size())
                            return next(plan->pos);
                        plan->phase = 3;
                        toast(gt::tagged("Reloaded: {0}", {std::string(t.name.c_str())}));
                        if (plan->respawn)
                            spawnVehicle(t.model);
                        return done(plan->msg);
                    }
                }
            }, std::move(reply), false); // [sa] a mod reload (visual mods are no cheat)
        }


        // [sa] live model refresh after a mod switch (SA_MODS_EVICT=1 runs it after every rescan; `trainer modevict` runs it by hand; default off, see docs/MODS.md).
        // A model the game already holds keeps the files it was loaded with until it streams out. After a rescan this evicts the resident
        // models whose archive entry a mod ever replaced, as `trainer modreload` does for one car: only when no instance uses the model
        // (reference count 0, the game's own condition when it streams a model out) and not the player's own. The game streams them in
        // again when it needs them, and reads the new file then. Texture dictionaries stay (other models share them), and models
        // with live instances (map buildings in view, cars on the road) keep the old files until they stream out.
        std::atomic<uint32_t> g_evictSeenGen{0};
        std::atomic<int> g_evictSettle{0};
        void modEvict(ps2control::Reply reply)
        {
            postSteps([](Game &, uint32_t, int stage) -> Step {
                static std::vector<uint32_t> ids;
                static size_t pos = 0;
                auto *mods = gtasa::mods::current();
                if (stage == 0)
                {
                    ids.clear();
                    pos = 0;
                    const uint32_t ped = playerPed();
                    if (!mods || !ped)
                        return done("error no player or mods are off");
                    const uint32_t own = rd16(ped + 0x22);
                    for (uint32_t id = 1; id < kFirstTxdId && ids.size() < 160; ++id)
                    {
                        const uint32_t info = rdu(kModelInfoPtrs + 4u * id);
                        if (id == own || !inRam(info, 0x20) || rd16(info + 8) != 0)
                            continue;
                        const uint32_t si = kStreamingInfo + 12u * id;
                        if ((rdu(si + 4u) >> 16 & 7u) != 1u) // 1 = loaded (not requested / being read)
                            continue;
                        const std::string entry = mods->imgEntryAt(rdu(si + 8u) & 0xFFFFFu);
                        if (!entry.empty() && mods->touchedImg(entry))
                            ids.push_back(id);
                    }
                }
                if (pos < ids.size())
                    return call(addr::kFnRemoveModel, ids[pos++]);
                return done(fmt<256>("ok evicted %u model(s) of changed mod files", static_cast<unsigned>(ids.size())));
            }, std::move(reply), false); // [sa] a mod reload (visual mods are no cheat)
        }
        void modEvictTick() // game thread, every frame: a rescan happened -> evict once the game has been still for ~1 s
        {
            static const bool on = sa_env::is1("SA_MODS_EVICT"); // off until a run with a replaced model confirms it
            auto *mods = gtasa::mods::current();
            if (!on || !mods)
                return;
            const uint32_t gen = static_cast<uint32_t>(mods->generation());
            if (g_evictSeenGen.load() == 0)
                g_evictSeenGen = gen; // the boot scan: nothing is loaded yet
            if (gen != g_evictSeenGen.load())
            {
                g_evictSeenGen = gen;
                g_evictSettle = 30;
            }
            if (g_evictSettle.load() > 0 && g_evictSettle.fetch_sub(1) == 1 && playerPed())
                modEvict(nullptr);
        }

        // [sa] new IDs (sa_newids.h): a ped model a mod adds without an IDE line (a special character such as Misterix's xmyth1) has
        // no model id; it is loaded into one of the special-character slots 295..299 by name, as script command 023C does
        // (CStreaming::RequestSpecialModel(slot model, name, flags) 0x2C7EB0), then spawned as that slot's model. The slots go round,
        // so a sixth new ped replaces the first one's model (the game removes peds of a slot it reloads).
        std::atomic<int> g_newPedSlot{0};
        void spawnNewPed(const std::string &name, ps2control::Reply reply)
        {
            const int slotModel = 295 + (g_newPedSlot.fetch_add(1) % 5);
            postSteps([name, slotModel](Game &g, uint32_t v0, int stage) {
                const uint32_t ped = playerPed();
                if (!ped)
                    return done(kNoPed);
                const uint32_t nameAt = g.scratch + 0x40u;
                switch (stage)
                {
                case 0:
                    for (size_t i = 0; i <= name.size() && i < 24; ++i)
                        wr8(nameAt + static_cast<uint32_t>(i), i < name.size() ? static_cast<uint8_t>(name[i]) : 0u);
                    wr8(nameAt + 23u, 0u);
                    return call(addr::kFnRequestSpecialModel, static_cast<uint32_t>(slotModel), nameAt, 8u);
                case 1: return call(addr::kFnLoadAllRequestedModels, 0u);
                case 2:
                {
                    const uint32_t m = rdu(ped + 0x14);
                    if (!inRam(m, 0x40))
                        return done("error player has no matrix");
                    wrf(g.scratch + 0, rdf(m + 0x30) + 3.0f * rdf(m + 0x10));
                    wrf(g.scratch + 4, rdf(m + 0x34) + 3.0f * rdf(m + 0x14));
                    wrf(g.scratch + 8, rdf(m + 0x38));
                    return call(addr::kFnAddPed, 4u, static_cast<uint32_t>(slotModel), g.scratch, 1u); // a civilian (PED_TYPE_CIVMALE)
                }
                default:
                    if (!v0)
                    {
                        toast(gt::tagged("Ped {0} did not spawn", {std::string(name.c_str())}));
                        return done(fmt<256>("error %s did not spawn (slot %d)", name.c_str(), slotModel));
                    }
                    toast(gt::tagged("Ped spawned: {0}", {std::string(name.c_str())}));
                    return done(fmt<256>("ok ped %08x %s slot %d", v0, name.c_str(), slotModel));
                }
            }, std::move(reply));
        }

        void spawnPed(int model, ps2control::Reply reply = nullptr)
        {
            if (model >= gtasa::newids::kFirstVirtualPed) // [sa] new IDs: a mod's new ped (trainer id from `newids`)
            {
                const std::string name = gtasa::newids::virtualPedName(model);
                if (name.empty())
                {
                    toast(gt::tagged("Ped {0} does not exist", {fmt<48>("%d", model)}));
                    if (reply)
                        reply(fmt<256>("error model %d is not a new ped (newids lists them)", model));
                    return;
                }
                return spawnNewPed(name, std::move(reply));
            }
            // [sa] ids 290-299 are the special-character slots (special01..special10): they have no streaming entry until the game
            // requests a model by name (CStreaming::RequestSpecialModel), so RequestModel + LoadAllRequestedModels waits forever inside one
            // guest call and the game thread never returns (hidden sweep: the game froze on every one of them). Refused with a message.
            // SA_TRAINER_PED_SPECIAL=1 = old behaviour.
            static const bool allowSpecial = sa_env::isSet("SA_TRAINER_PED_SPECIAL");
            // [sa] an id without a ped model (raw id box, `trainer ped N`) has no CModelInfo: RequestModel/AddPed then call through a NULL
            // vtable (JALR 0x0 at 0x2C16A4, main thread dormant = frozen game). Only the ids of the ped list are accepted.
            if (!allowSpecial && !(model >= 290 && model <= 299) && !itemName(lists::peds(), model) && gtasa::newids::idePedName(model).empty())
            {
                toast(gt::tagged("Ped {0} does not exist", {fmt<48>("%d", model)}));
                if (reply)
                    reply(fmt<256>("error model %d is not a ped model", model));
                return;
            }
            if (model >= 290 && model <= 299 && !allowSpecial)
            {
                toast(gt::tagged("Ped {0} is a special-character slot (needs a model name)", {fmt<48>("%d", model)}));
                if (reply)
                    reply(fmt<256>("error model %d is a special-character slot, not spawnable by id", model));
                return;
            }
            postSteps([model, held = std::make_shared<HeldModel>(), said = std::make_shared<std::string>()](Game &g, uint32_t v0, int stage) {
                const auto finish = [&](std::string m) {
                    if (said->empty())
                        *said = std::move(m);
                    Step s;
                    return held->giveBack(s) ? s : done(*said);
                };
                if (!said->empty())
                    return finish({});
                const uint32_t ped = playerPed();
                if (!ped)
                    return finish(kNoPed);
                switch (stage)
                {
                case 0: return held->request(model); // as the game's own cheats do
                case 1: return call(addr::kFnLoadAllRequestedModels, 0u);                              // streams it in (may take a while)
                case 2:
                {
                    const uint32_t m = rdu(ped + 0x14);
                    if (!inRam(m, 0x40))
                        return finish("error player has no matrix");
                    // three metres ahead of the player, same height
                    wrf(g.scratch + 0, rdf(m + 0x30) + 3.0f * rdf(m + 0x10));
                    wrf(g.scratch + 4, rdf(m + 0x34) + 3.0f * rdf(m + 0x14));
                    wrf(g.scratch + 8, rdf(m + 0x38));
                    // [sa] CPopulation::AddPed has no case for ePedType 0 (PLAYER1, the CJ model): it returns NULL and the caller then runs
                    // CWorld::Add(NULL), a virtual call through the zero page (JALR 0x41558000) that killed the main thread (game frozen,
                    // audio carried on until it ran dry). The CJ model is spawned as a civilian. SA_TRAINER_PED_PLAYER1=1 = old behaviour.
                    int type = lists::pedType(model);
                    static const bool keepPlayer1 = sa_env::isSet("SA_TRAINER_PED_PLAYER1");
                    if (type == 0 && !keepPlayer1)
                        type = 4;
                    return call(addr::kFnAddPed, static_cast<uint32_t>(type), static_cast<uint32_t>(model), g.scratch, 1u);
                }
                default:
                {
                    if (!v0)
                    {
                        toast(gt::tagged("Ped {0} did not spawn", {fmt<48>("%d", model)}));
                        return finish(fmt<256>("error model %d did not spawn", model));
                    }
                    {
                        const char *pn = itemName(lists::peds(), model);
                        toast(gt::tagged("Ped spawned: {0}", {std::string(pn ? pn : "?")}));
                    }
                    // face the player
                    const uint32_t m = rdu(ped + 0x14), pm = rdu(v0 + 0x14);
                    if (inRam(m, 0x40) && inRam(pm, 0x40))
                    {
                        const float fx = -rdf(m + 0x10), fy = -rdf(m + 0x14);
                        writeUprightRows(pm, fx, fy, wrf);
                        const float h = std::atan2(-fx, fy);
                        wrf(v0 + kPedHeading, h);
                        wrf(v0 + kPedHeading + 4u, h);
                    }
                    return finish(fmt<256>("ok ped %08x", v0));
                }
                }
            }, std::move(reply));
        }

        // [sa] Skin selector: the player's model (trainer skin ID|NAME|cj, the Player > Skin page). The game's own script commands do the
        // work, so streaming, the animation group and the ped's stats follow: REQUEST_MODEL + LOAD_ALL_MODELS_NOW, then SET_PLAYER_MODEL
        // (09C7); CJ (model 0) is rebuilt from his clothes (BUILD_PLAYER_MODEL 070D). A mod ped without a model
        // id goes through a special-character slot first (LOAD_SPECIAL_CHARACTER 023C, slots 6-10 = models 295-299). Not in a vehicle.
        // SA_TRAINER_SKIN=0 hides the page and refuses the command.
        constexpr uint16_t kOpSetPlayerModel = 0x09C7, kOpBuildPlayerModel = 0x070D, kOpLoadSpecial = 0x023C;
        std::atomic<bool> g_skinBusy{false};
        std::atomic<int> g_skinSlot{0};
        bool skinEnabled()
        {
            static const bool on = sa_env::defaultOn("SA_TRAINER_SKIN");
            return on;
        }
        int playerSkinNow()
        {
            const uint32_t ped = playerPed();
            return ped ? static_cast<int>(rd16(ped + 0x22)) : -1;
        }
        // CJ's clothes, fat or muscles changed while another skin is worn: the game would build CJ into that skin's model, which stays a
        // body lying in the air until the game is started again. Left out; going back to CJ builds him with whatever he wears by then.
        // SA_TRAINER_SKIN_CLOTHES=0: as the game does it.
        PS2Runtime::RecompiledFunction g_origRebuildPlayer = nullptr;
        PS2_GUEST_CC void rebuildPlayerHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t ped = getRegU32(ctx, 4);
            if (ctx->pc == addr::byfile::rwcheck::kFnRebuildPlayer && ped && ped == playerPed() && itemName(lists::peds(), rd16(ped + 0x22)) && rd16(ped + 0x22) != 0)
            {
                ctx->pc = getRegU32(ctx, 31);
                return;
            }
            g_origRebuildPlayer(rdram, ctx, runtime);
        }
        // With the skin the game gives CJ the new model's line of pedstats.dat: he turns slower, and his temper is written into the line all people
        // of that kind share. He keeps his own (line 0); the looks and the walk are the skin's.
        PS2Runtime::RecompiledFunction g_origSetPedStats = nullptr;
        PS2_GUEST_CC void setPedStatsHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (sa_guest::rd32(getRegU32(ctx, 4) + addr::net::kPedType) < 2u)
                SET_GPR_U32(ctx, 5, 0u);
            g_origSetPedStats(rdram, ctx, runtime);
        }
        void changeSkin(int model, ps2control::Reply reply = nullptr)
        {
            using gtasa::script::Arg;
            auto fail = [reply](const std::string &why) {
                toast(why);
                if (reply)
                    reply("error " + why);
            };
            if (!skinEnabled())
                return fail("The skin selector is off");
            const uint32_t ped = playerPed();
            if (!ped)
                return fail("No player ped yet");
            uint32_t veh = 0;
            if (inVehicle(ped, veh))
                return fail("Get out of the vehicle first");
            std::string special;
            if (model >= gtasa::newids::kFirstVirtualPed)
            {
                special = gtasa::newids::virtualPedName(model);
                if (special.empty() || special.size() > 8)
                    return fail(fmt<256>("Ped %d does not exist (or its name is over 8 letters)", model));
            }
            else if (model != 0 && (model >= 290 && model <= 299 ? true : !itemName(lists::peds(), model) && gtasa::newids::idePedName(model).empty()))
                return fail(fmt<256>("Model %d is not a ped skin", model));
            if (g_skinBusy.exchange(true))
                return fail("A skin change is still running");
            struct Op
            {
                uint16_t id;
                std::vector<Arg> args;
            };
            auto ops = std::make_shared<std::vector<Op>>();
            int target = model;
            if (!special.empty())
            {
                const int slot = 6 + (g_skinSlot.fetch_add(1) % 5); // 023C slot n = model 289 + n
                target = 289 + slot;
                ops->push_back({kOpLoadSpecial, {Arg::integer(slot), Arg::text(special.substr(0, 8))}});
            }
            else
                ops->push_back({0x0247, {Arg::integer(model)}});
            ops->push_back({0x038B, {}});
            ops->push_back({kOpSetPlayerModel, {Arg::integer(0), Arg::integer(target)}});
            if (model == 0)
                ops->push_back({kOpBuildPlayerModel, {Arg::integer(0)}});
            else
                ops->push_back({0x0249, {Arg::integer(target)}}); // the player's ped now holds the model
            auto step = std::make_shared<std::function<void(size_t)>>();
            *step = [ops, step, reply, model, target](size_t i) {
                if (i >= ops->size())
                {
                    g_skinBusy = false;
                    const char *pn = model == 0 ? "CJ" : itemName(lists::peds(), model);
                    toast(gt::tagged("Skin: {0}", {pn ? std::string(pn) : model >= gtasa::newids::kFirstVirtualPed ? gtasa::newids::virtualPedName(model) : gtasa::newids::idePedName(model)}));
                    if (reply)
                        reply(fmt<256>("ok skin %d (model now %d)", model, playerSkinNow()));
                    return;
                }
                const Op &op = (*ops)[i];
                const bool queued = gtasa::script::call(op.id, op.args, [ops, step, reply, i](const gtasa::script::Result &res) {
                    if (!res.ok)
                    {
                        g_skinBusy = false;
                        toast("Skin change failed: " + res.error);
                        if (reply)
                            reply(fmt<256>("error step %zu (%04X) failed: %s", i, (*ops)[i].id, res.error.c_str()));
                        return;
                    }
                    (*step)(i + 1);
                });
                if (!queued)
                {
                    g_skinBusy = false;
                    if (reply)
                        reply("error the game thread is not available");
                }
            };
            (*step)(0);
        }

        // One no-clip step: re-registers the entity in the world at the held position (Remove, move, Add) so it is
        // drawn and collides there; the position and heading integrate the last pad poll's keys.
        void noclipTick()
        {
            postSteps([](Game &, uint32_t, int stage) {
                const uint32_t ped = playerPed();
                if (!ped)
                {
                    g_ncPending = false;
                    return done();
                }
                uint32_t veh = 0;
                const uint32_t ent = inVehicle(ped, veh) ? veh : ped;
                const uint32_t m = rdu(ent + 0x14);
                if (!inRam(m, 0x40))
                {
                    g_ncPending = false;
                    return done();
                }
                if (stage == 0)
                {
                    const auto now = std::chrono::steady_clock::now();
                    float dt = std::chrono::duration<float>(now - g_ncs.last).count();
                    g_ncs.last = now;
                    dt = std::clamp(dt, 0.005f, 0.1f);
                    if (!g_ncs.have || g_ncs.ent != ent)
                    {
                        for (int i = 0; i < 3; ++i)
                            g_ncs.pos[i] = rdf(m + 0x30u + 4u * i);
                        g_ncs.heading = std::atan2(-rdf(m + 0x10), rdf(m + 0x14));
                        g_ncs.have = true;
                        g_ncs.ent = ent;
                    }
                    g_ncs.heading -= g_nc.turn.load() * 2.4f * dt;
                    core::noclip::flyStep(g_ncs.pos, g_ncs.heading, {g_nc.fwd.load(), g_nc.side.load(), g_nc.vert.load(), g_nc.fast.load()}, dt);
                    return call(addr::kFnWorldRemove, ent);
                }
                if (stage == 1)
                {
                    const float h = g_ncs.heading, fx = -std::sin(h), fy = std::cos(h);
                    writeUprightRows(m, fx, fy, wrf);
                    for (int i = 0; i < 3; ++i)
                        wrf(m + 0x30u + 4u * i, g_ncs.pos[i]);
                    for (uint32_t off : {0x44u, 0x48u, 0x4Cu, 0x50u, 0x54u, 0x58u}) // move / turn speed
                        wrf(ent + off, 0.0f);
                    if (ent == ped)
                    {
                        wrf(ped + kPedHeading, h);
                        wrf(ped + kPedHeading + 4u, h);
                    }
                    return call(addr::kFnWorldAdd, ent);
                }
                g_ncPending = false;
                return done();
            });
        }

        void setFreecam(bool on)
        {
            if (on && g_forbidden.load())
                return refuseAction(nullptr);
            if (on)
                setNoclip(false);
            g_fc.have = false;
            g_fcIn.fwd = g_fcIn.side = g_fcIn.vert = g_fcIn.yaw = g_fcIn.pitch = g_fcIn.mdx = g_fcIn.mdy = 0.0f;
            g_fcIn.fast = false;
            g_p.freecam = on && g_origCam != nullptr;
            toast(g_p.freecam.load() ? "Free camera on" : "Free camera off");
        }

        void setNoclip(bool on)
        {
            if (on && g_forbidden.load())
                return refuseAction(nullptr);
            if (on)
                g_p.freecam = false;
            g_ncs.have = false;
            g_p.noclip = on;
            toast(on ? "No-clip on" : "No-clip off");
            if (!on)
            {
                g_nc.fwd = g_nc.side = g_nc.vert = g_nc.turn = 0.0f;
                g_nc.fast = false;
            }
        }

        // ---- read-only status (the UI thread and the control channel read guest RAM; nothing is written) ----
        struct Status
        {
            uint32_t ped = 0, veh = 0;
            int pedModel = -1, vehModel = -1;
            float pos[3] = {}, heading = 0, speedKmh = 0, health = 0, armour = 0;
            int wanted = 0;
            int32_t money = 0;
            int hh = 0, mm = 0;
        };
        Status readStatus()
        {
            Status s;
            s.ped = playerPed();
            if (!s.ped)
                return s;
            s.pedModel = static_cast<int16_t>(rd16(s.ped + 0x22));
            inVehicle(s.ped, s.veh);
            const uint32_t ent = s.veh ? s.veh : s.ped;
            const uint32_t p = posAddr(ent);
            for (int i = 0; i < 3; ++i)
                s.pos[i] = rdf(p + 4u * i);
            s.heading = entityHeading(s.ped);
            s.health = rdf(s.ped + kPedHealth);
            s.armour = rdf(s.ped + kPedArmour);
            if (s.veh)
            {
                s.vehModel = static_cast<int16_t>(rd16(s.veh + 0x22));
                const float vx = rdf(s.veh + 0x44), vy = rdf(s.veh + 0x48), vz = rdf(s.veh + 0x4C);
                s.speedKmh = std::sqrt(vx * vx + vy * vy + vz * vz) * 180.0f; // units per 1/50 s -> km/h
            }
            const uint32_t pd = rdu(s.ped + kPedPlayerData), w = inRam(pd, 4) ? rdu(pd) : 0u;
            s.wanted = inRam(w, 0x40) ? static_cast<int>(rdu(w + 0x2C)) : 0;
            s.money = static_cast<int32_t>(rdu(addr::kPlayerMoney));
            s.hh = static_cast<int>(rd8(addr::kClockHours));
            s.mm = static_cast<int>(rd8(addr::kClockMinutes));
            return s;
        }

        float g_fcTmp[2] = {};
        int g_ammo = 250; // the weapon list's ammo (UI)

#include "game/sa_trainer_pick.inc"

        // what a click / Enter / "trainer pick" on a row of a list does
        bool pickAction(const std::string &list, int id, ps2control::Reply reply = nullptr)
        {
            if (list == "vehicles")
                spawnVehicle(id, std::move(reply), g_driveIn);
            else if (list == "peds")
                spawnPed(id, std::move(reply));
            else if (list == "weapons")
                giveWeapon(id, g_ammo, std::move(reply));
            else if (list == "weather")
                setWeather(id, std::move(reply));
            else if (list == "cheats")
                applyCheat(id, std::move(reply));
            else
                return false;
            return true;
        }
        const std::vector<lists::Item> *listByName(const std::string &n)
        {
            if (n == "vehicles")
                return &lists::vehicles();
            if (n == "peds")
                return &lists::peds();
            if (n == "weapons")
                return &lists::weapons();
            if (n == "weather")
                return &lists::weather();
            if (n == "cheats")
                return &lists::cheats();
            return nullptr;
        }

        // ---- the overlay ----
        bool g_open = false;

        // the Teleport page's "Mark this spot" / "Return to the marked spot"
        struct Ui
        {
            float saved[3] = {0, 0, 0};
            int savedInterior = 0;
            bool haveSaved = false;
        } g_ui;

        void drawToasts()
        {
            // below what a script drew there (the score list)
            ui::toast::draw(&luahud::belowScriptBoxes);
        }
        using ui::tabmenu::Row; // [sa] the Player page's options (sa_trainer_player.inc, after the menu)
        void plRowsTop(std::vector<Row> &rows, const Status &s);
        void plRowsBottom(std::vector<Row> &rows, const Status &s);
#include "game/sa_trainer_quest.inc" // [sa] Experimental page: Start a mission (replay mode)
#include "game/sa_trainer_menu.inc"
#include "game/sa_trainer_player.inc"
#include "game/sa_trainer_rc.inc"
    }

    void install(PS2Runtime &runtime)
    {
        if (sa_env::off("SA_TRAINER"))
            return;
        g_ram = runtime.memory().getRDRAM();
        g_rt = &runtime;
        g_origFrame = runtime.lookupFunction(addr::kFnCheatPadPoll);
        if (!g_origFrame || runtime.hasFunction(addr::kTrainerReturnPad) || !runtime.replaceFunction(addr::kFnCheatPadPoll, &frameHook) ||
            !runtime.registerFunction(addr::kTrainerReturnPad, &continuation))
        {
            std::fprintf(stderr, "[sa-trainer] cannot hook the frame function; trainer off\n");
            return;
        }
        g_installed = true;
        plInit();
        if (g_plStars)
            core::hook::replace(runtime, addr::kFnWantedStatics, &wantedStaticsHook, g_origWantedStatics, "trainer");
        g_driveIn = settings::state("trainer.drive_in") != "0"; // a missing key means on
        questInstall(runtime); // [sa] Experimental > Missions
        if (!core::hook::tryReplace(runtime, addr::kFnFrontendAudioEvent, &frontendHook, g_origFrontend))
            std::fprintf(stderr, "[sa-trainer] cannot hook the frontend audio event; trainer beep off\n");
        core::hook::tryReplace(runtime, addr::kFnFrontendAudioThunk, &frontendThunkHook, g_origFrontendThunk);
        if (sa_env::defaultOn("SA_TRAINER_SKIN_CLOTHES"))
            core::hook::replace(runtime, addr::byfile::rwcheck::kFnRebuildPlayer, &rebuildPlayerHook, g_origRebuildPlayer, "trainer");
        if (skinKeepsStats())
            core::hook::replace(runtime, addr::net::kFnSetPedStats, &setPedStatsHook, g_origSetPedStats, "trainer");
        if (sa_env::defaultOn("SA_TRAINER_GOD_KILLS") && (!core::hook::tryReplace(runtime, addr::kFnDeathEventResponse, &deathResponseHook, g_origDeathResponse) ||
                                                          !core::hook::tryReplace(runtime, addr::kFnEventGroupAdd, &eventAddHook, g_origEventAdd)))
            std::fprintf(stderr, "[sa-trainer] cannot hook the death response / event add; god mode does not stop vehicle-explosion and script kills\n");
        if (sa_env::defaultOn("SA_TRAINER_FREECAM"))
        {
            if (!core::hook::tryReplace(runtime, addr::kFnCamProcess, &camHook, g_origCam))
                std::fprintf(stderr, "[sa-trainer] cannot hook CCam::Process; free camera off\n");
        }
        // [exit] every overlay screen, for the audit (ui/overlay_exit.h; tools/overlay_exits_check.py, tools/overlay_exits_live.py)
        ui::overlay::install();
        ui::overlay::declare({"trainer", [] { return g_open; }, [] { g_open = true; }, [] { g_open = false; }, nullptr});
        ui::overlay::declare({"modbay", [] { return modmgr::isOpen(); }, [] { modmgr::setOpen(true); }, [] { modmgr::setOpen(false); }, nullptr});
        ui::textform::declareOverlay(); // [exit] the text form of the Mods pages (rename, find, install path)
        ps2control::addCommand("trainer", [](const std::string &args, ps2control::Reply reply) {
            char verb[32] = {};
            std::sscanf(args.c_str(), "%31s", verb);
            const std::string rest = args.size() > std::strlen(verb) ? args.substr(std::strlen(verb)) : "";
            const char *r = rest.c_str();
            auto is = [&](const char *v) { return !std::strcmp(verb, v); };
            // the argument text without its leading / trailing blanks
            auto trimmedRest = [&] {
                std::string n = r;
                while (!n.empty() && std::isspace(static_cast<unsigned char>(n.back())))
                    n.pop_back();
                while (!n.empty() && std::isspace(static_cast<unsigned char>(n.front())))
                    n.erase(n.begin());
                return n;
            };
            if (quest::command(verb, r, reply)) // [sa] trainer quest ... (Experimental > Missions)
                return;
            if (plCommand(verb, r, reply)) // [sa] player options (wanted, never wanted, unstick, eject ...)
                return;
            if (is("ticks"))
                return reply("ok " + std::to_string(g_ticks.load()));
            if (is("audio")) // frontend audio events the game reported (our beeps and the menu's own), beeps sent / skipped
                return reply(fmt<256>("ok events=%u last=%u beeps=%u skipped=%u enabled=%d", g_feCount.load(), g_feLast.load(), g_beepSent.load(),
                                 g_beepSkipped.load(), beepEnabled() ? 1 : 0));
            if (is("beep")) // trainer beep N: report frontend event N (bypasses the setting, needs the player ped)
            {
                int ev = 0;
                if (std::sscanf(r, "%d", &ev) != 1 || ev < 0 || ev > 0x7F)
                    return reply("error usage: trainer beep EVENT");
                if (!playerPed())
                    return reply("error no player ped");
                return postSteps([ev](Game &, uint32_t, int stage) {
                    return stage == 0 ? callF(addr::kFnFrontendAudioEvent, addr::kFrontendAudioEntity, static_cast<uint32_t>(ev), 0.0f, 1.0f) : done();
                }, reply, false);
            }
            if (is("goto")) // [uipolish2] trainer goto A/B: open the pages by name from the main page ("/" = the main page)
            {
                std::string path(r);
                while (!path.empty() && path.front() == ' ')
                    path.erase(path.begin());
                {
                    std::lock_guard<std::mutex> lk(g_gotoMx);
                    g_gotoPath = path.empty() ? "/" : path;
                }
                g_open = true;
                return reply("ok");
            }
            if (is("rows")) // [uipolish2] the visible page's rows: kind TAB label TAB value TAB help length (S sub, T toggle, A number, N info, I item)
            {
                g_audit = true;
                std::string out = "ok " + std::to_string(g_stack.empty() ? 0 : static_cast<int>(g_stack.size())) + " " +
                                  (g_stack.empty() ? std::string("?") : std::string(levelTitle(g_stack.back()))) + "\x1e" + g_auditDump;
                return reply(out);
            }
            if (is("help")) // [uipolish2] the help line drawn for the highlighted row
                return reply("ok " + ui::tabmenu::panelHelp());
            if (is("open") || is("close"))
            {
                g_open = is("open");
                if (g_open) // [sa] `trainer open [TAB]`: the unified menu at a tab (player, vehicle, mods, cleo ...)
                {
                    char tab[32] = {};
                    std::sscanf(r, "%31s", tab);
                    cmdNav(tab[0] ? tab : "-", "");
                }
                return reply("ok");
            }
            // trainer tab ID | rail | content | next | prev: the unified menu's tab and focus (tests)
            if (is("tab"))
            {
                char w[32] = {};
                std::sscanf(r, "%31s", w);
                const std::string word = w;
                if (word == "rail" || word == "content" || word == "next" || word == "prev")
                    cmdNav("", word);
                else if (!word.empty() && word.find_first_not_of("abcdefghijklmnopqrstuvwxyz") == std::string::npos)
                {
                    cmdNav(word, "");
                    g_open = true;
                }
                else
                    return reply("error usage: trainer tab TAB|rail|content|next|prev");
                return reply("ok (applied at the next frame; `trainer menu` shows the tab)");
            }
            if (is("menu"))
            {
                std::string out = fmt<256>("ok open=%d take=%d", g_open ? 1 : 0, g_takeKeys.load() ? 1 : 0);
                out += " unified=1 tab=" + g_nav.tab() + (g_nav.railFocus() ? " focus=rail " : " focus=page ") + menu::stateText();
                for (const Level &l : g_stack)
                    out += fmt<256>(" /%s:%d", levelTitle(l), l.sel);
                if (!g_stack.empty() && chipKindOf(g_stack.back()) >= 0)
                {
                    const int k = chipKindOf(g_stack.back());
                    out += " chip=" + gt::plainText(chipName(k, currentChip(k)));
                    if (k == PK_Tune) // [sa] the garage's categories (tools/menu_ux_live.py)
                    {
                        out += " chips=";
                        for (int c = 0; c < chipCount(k); ++c)
                            out += (c ? "," : "") + gt::plainText(chipName(k, c));
                    }
                }
                return reply(out + " " + ui::theme::describe() + (g_open ? ui::tabmenu::shellInfo() + ui::tabmenu::panelInfo() : std::string()));
            }
            // trainer pad up|down|left|right|south|east|north|west|l1|r1|l2|r2|start|select|none ...: injected pad buttons for the panel (tests; held until "none")
            if (is("pad"))
            {
                static const char *names[] = {"up", "down", "left", "right", "south", "east", "north", "l1", "r1", "start", "west", "l2", "r2", "select"};
                unsigned m = 0;
                std::string rr = r;
                size_t pos = 0;
                while (pos < rr.size())
                {
                    while (pos < rr.size() && rr[pos] == ' ')
                        ++pos;
                    size_t e = rr.find(' ', pos);
                    if (e == std::string::npos)
                        e = rr.size();
                    const std::string w = rr.substr(pos, e - pos);
                    for (unsigned i = 0; i < 14; ++i)
                        if (w == names[i])
                            m |= 1u << i;
                    pos = e;
                }
                g_padInject = m;
                return reply("ok");
            }
            // trainer items LIST [CHIP]: the names (alphabetical) of the list's chip, e.g. `trainer items vehicles Lowriders`; without
            // CHIP, the chips and their sizes. LIST: vehicles | peds | weapons
            if (is("items"))
            {
                char list[24] = {};
                char chipArg[64] = {};
                const int n = std::sscanf(r, "%23s %63[^\n]", list, chipArg);
                const int k = n >= 1 ? pkKindByName(list) : -1;
                if (k < 0)
                    return reply("error usage: trainer items vehicles|peds|weapons [CHIP]");
                std::string out = "ok";
                if (n < 2)
                {
                    for (int c = kChipAll; c < chipCount(k); ++c)
                        out += fmt<256>(" %s=%d;", gt::plainText(chipName(k, c)).c_str(), static_cast<int>(pkRows(k, c).size()));
                    return reply(out);
                }
                int chip = -1;
                for (int c = 0; c < chipCount(k); ++c)
                    if (lower(gt::plainText(chipName(k, c))) == lower(chipArg))
                        chip = c;
                if (chip < 0)
                    return reply("error unknown chip");
                for (int i : pkRows(k, chip))
                    out += fmt<256>(" %d:%s;", pkItems(k)[static_cast<size_t>(i)].id, pkItems(k)[static_cast<size_t>(i)].name);
                return reply(out);
            }
            if (is("status"))
            {
                const Status s = readStatus();
                return reply(fmt<256>("ok ped=%08x pmodel=%d veh=%08x vmodel=%d pos=%.1f,%.1f,%.1f hdg=%.2f spd=%.0f hp=%.0f ar=%.0f wanted=%d money=%d time=%02d:%02d",
                                 s.ped, s.pedModel, s.veh, s.vehModel, s.pos[0], s.pos[1], s.pos[2], s.heading, s.speedKmh, s.health,
                                 s.armour, s.wanted, s.money, s.hh, s.mm));
            }
            int i1 = 0, i2 = 0;
            float f1 = 0, f2 = 0, f3 = 0;
            if (is("god"))
            {
                if (trimmedRest().empty()) // `trainer god`: the state and the kills it skipped (tests)
                    return reply(sa_str::fmt("ok god=%d kills_skipped=%u", g_p.god.load() ? 1 : 0, g_godKillsSkipped.load()));
                g_p.god = std::atoi(r) != 0;
                toast(g_p.god.load() ? "God mode on" : "God mode off");
                return reply("ok");
            }
            if (is("health") && std::sscanf(r, "%f", &f1) == 1)
                return setHealth(f1), reply("ok");
            if (is("armour") && std::sscanf(r, "%f", &f1) == 1)
                return setArmour(f1), reply("ok");
            if (is("money") && std::sscanf(r, " set %d", &i1) == 1)
                return setMoney(i1, false), reply("ok");
            if (is("money") && std::sscanf(r, " add %d", &i1) == 1)
                return setMoney(i1, true), reply("ok");
            if (is("time") && std::sscanf(r, "%d %d", &i1, &i2) == 2)
                return setTime(i1, i2, std::strstr(r, "freeze") != nullptr), reply("ok");
            if (is("unfreeze"))
                return g_p.freezeClock = false, world::onClockSet(0, 0, false), reply("ok");
            if (is("weather") && std::sscanf(r, "%d", &i1) == 1)
                return setWeather(i1), reply("ok");
            if (is("tp") && std::sscanf(r, "%f %f %f", &f1, &f2, &f3) == 3)
            {
                const int n = std::sscanf(r, "%f %f %f %d", &f1, &f2, &f3, &i1);
                return teleport(f1, f2, f3, reply, nullptr, n >= 4 ? i1 : 0); // optional 4th: interior id
            }
            if (is("tpstat")) // [sa] safe teleport counters: dropped = collapsed repeats, held, ground found, lifted onto it, timeouts
                return reply(fmt<256>("ok safe=%d dropped=%u held=%u ground=%u lifted=%u timeouts=%u holding=%d", g_tpSafe ? 1 : 0, g_tpDropped.load(),
                                 g_tpHeld.load(), g_tpGround.load(), g_tpLifted.load(), g_tpTimeouts.load(), g_tpHold.active ? 1 : 0));
            if (is("area"))
                return reply(fmt<256>("ok currArea %u ped %u", rdu(addr::kCurrArea), playerPed() ? rd8(playerPed() + kEntityArea) : 0u));
            if (is("weapon") && std::sscanf(r, "%d %d", &i1, &i2) == 2)
                return giveWeapon(i1, i2, reply);
            if (char name[32]; is("weapon") && std::sscanf(r, "%31s %d", name, &(i2 = 100)) >= 1) // [sa] a mod's new weapon by its name in weapon.dat
            {
                const std::vector<newweapons::Type> types = newweapons::types();
                for (size_t i = 0; i < types.size(); ++i)
                    if (lower(types[i].name) == lower(name))
                        return giveWeapon(newweapons::kFirstTrainerId + static_cast<int>(i), i2, reply);
                return reply("error no weapon of that name (newids weapons lists them)");
            }
            if (is("cheat") && std::sscanf(r, "%d", &i1) == 1)
                return applyCheat(i1, reply);
            if (is("veh") && std::sscanf(r, "%d", &i1) == 1)
                return spawnVehicle(i1, reply, std::strstr(r, "drive") != nullptr || g_driveIn);
            if (is("drivein") && std::sscanf(r, "%d", &i1) == 1)
                return setDriveIn(i1 != 0), reply("ok");
            if (is("newveh")) // [sa] new vehicles: a mod's new vehicle by model name (sa_newids.h)
            {
                std::string n = trimmedRest();
                bool drive = false;
                if (n.size() > 6 && n.compare(n.size() - 6, 6, " drive") == 0)
                    drive = true, n.resize(n.size() - 6);
                n = lower(n);
                for (const gtasa::newids::NewModel &m : gtasa::newids::models())
                    if (m.kind == "vehicle" && m.name == n && m.ideId >= 0)
                        return spawnVehicle(m.ideId, reply, drive || g_driveIn);
                return reply("error no new vehicle '" + n + "' (newids cars lists them)");
            }
            if (is("newped")) // [sa] new IDs: a mod's new ped by model name (sa_newids.h)
            {
                std::string n = trimmedRest();
                if (n.empty() || n.size() > 23)
                    return reply("error usage: trainer newped NAME");
                for (const gtasa::newids::NewModel &m : gtasa::newids::models()) // [sa] one with a model id of its own is a ped as the game's
                    if (m.kind == "ped" && m.ideId >= 0 && m.name == lower(n))
                        return spawnPed(m.ideId, reply);
                return spawnNewPed(n, reply);
            }
            if (is("ped") && std::sscanf(r, "%d", &i1) == 1)
                return spawnPed(i1, reply);
            if (is("skin")) // [sa] the player's model: trainer skin ID | NAME | cj
            {
                std::string n = trimmedRest();
                n = lower(n);
                if (n.empty() || n == "now")
                    return reply(fmt<256>("ok skin %d", playerSkinNow()));
                if (n == "cj" || n == "reset")
                    return changeSkin(0, reply);
                char *end = nullptr;
                const long id = std::strtol(n.c_str(), &end, 10);
                if (end && !*end)
                    return changeSkin(static_cast<int>(id), reply);
                for (const lists::Item &it : lists::peds())
                    if (it.id != 0 && lower(it.name) == n)
                        return changeSkin(it.id, reply);
                for (const gtasa::newids::NewModel &m : gtasa::newids::models())
                    if (m.kind == "ped" && m.name == n)
                        return changeSkin(m.ideId >= 0 ? m.ideId : m.virtualId, reply);
                return reply("error no ped named '" + n + "' (use a model id, a name of the ped list, cj, or a new ped's name)");
            }
            if (is("modreload"))
            {
                std::string a = trimmedRest();
                ModTarget t;
                if (!gtasa::mods::current())
                    return reply("error mods are off (SA_MODS=0)");
                if (!resolveModTarget(a, t))
                    return reply("error usage: trainer modreload VEHICLE_NAME|WEAPON_NAME|MODEL_ID (vehicle 400-611 or a weapon's model id)");
                return modReload(t, reply);
            }
            if (is("modevict"))
                return gtasa::mods::current() ? modEvict(reply) : reply("error mods are off (SA_MODS=0)");
            if (is("noclip") && std::sscanf(r, "%d", &i1) == 1)
                return setNoclip(i1 != 0), reply("ok");
            if (is("freecam") && std::sscanf(r, "%d", &i1) == 1)
                return setFreecam(i1 != 0), reply(g_p.freecam.load() == (i1 != 0) ? "ok" : "error free camera unavailable");
            if (is("fcin"))
            {
                // test: fcin fwd side vert yaw pitch fast (held until the next call; yaw / pitch are rates -1..1)
                int fa = 0;
                if (std::sscanf(r, "%f %f %f %f %f %d", &f1, &f2, &f3, &g_fcTmp[0], &g_fcTmp[1], &fa) >= 5)
                {
                    g_fcIn.fwd = f1;
                    g_fcIn.side = f2;
                    g_fcIn.vert = f3;
                    g_fcIn.yaw = g_fcTmp[0];
                    g_fcIn.pitch = g_fcTmp[1];
                    g_fcIn.fast = fa != 0;
                    return reply("ok");
                }
            }
            if (is("place"))
            {
                // place NAME-PART | place #INDEX | place list
                std::string q = rest.size() > 1 ? rest.substr(1) : "";
                const auto &pl = places::all();
                if (q == "list")
                {
                    std::string out = "ok";
                    for (size_t k = 0; k < pl.size(); ++k)
                        out += fmt<256>(" [%zu %s]", k, pl[k].name);
                    return reply(out);
                }
                int idx = -1;
                if (!q.empty() && q[0] == '#')
                    idx = std::atoi(q.c_str() + 1);
                else
                {
                    for (char &c : q)
                        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    for (size_t k = 0; k < pl.size() && idx < 0; ++k)
                    {
                        std::string n = pl[k].name;
                        for (char &c : n)
                            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                        if (n.find(q) != std::string::npos)
                            idx = static_cast<int>(k);
                    }
                }
                if (idx < 0 || idx >= static_cast<int>(pl.size()))
                    return reply("error no such place");
                return teleportPlace(pl[idx], reply);
            }
            if (is("toast"))
                return toast(rest.size() > 1 ? rest.substr(1) : "test"), reply("ok");
            if (is("fcpos"))
                return reply(fmt<256>("ok on=%d pos=%.1f,%.1f,%.1f yaw=%.2f pitch=%.2f applied=%u skipped=%u", g_p.freecam.load() ? 1 : 0, g_fc.pos[0], g_fc.pos[1], g_fc.pos[2], g_fc.yaw, g_fc.pitch, g_fcApplied.load(), g_fcSkipped.load()));
            if (is("ncin"))
            {
                // test: ncin fwd side vert turn fast (hidden runs without keys): held until the next call
                int fa = 0;
                float turn = 0.0f; // [sa] bugs3: a float like the others (was %f into the int i1, then i1 / 100: the float's bits)
                if (std::sscanf(r, "%f %f %f %f %d", &f1, &f2, &f3, &turn, &fa) >= 4)
                {
                    g_nc.fwd = f1;
                    g_nc.side = f2;
                    g_nc.vert = f3;
                    g_nc.turn = std::clamp(turn, -1.0f, 1.0f); // [sa] bugs3: the rate -1..1 noclipInput gives (turn * 2.4 rad/s)
                    g_nc.fast = fa != 0;
                    return reply("ok");
                }
            }
            // pick LIST QUERY: what a click on the first row matching QUERY (id or part of the name) in LIST does
            if (is("pick"))
            {
                char list[24] = {};
                char q[64] = {};
                if (std::sscanf(r, "%23s %63[^\n]", list, q) == 2)
                {
                    const auto *items = listByName(list);
                    if (!items)
                        return reply("error unknown list (vehicles peds weapons weather cheats)");
                    std::string low = q;
                    for (char &c : low)
                        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                    for (const lists::Item &it : *items)
                    {
                        std::string n = it.name;
                        for (char &c : n)
                            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                        if (n.find(low) != std::string::npos || std::to_string(it.id) == low)
                        {
                            const std::string label = fmt<256>("%d %s", it.id, it.name);
                            return pickAction(list, it.id, [reply, label](const std::string &m) { reply(m + " [" + label + "]"); }), void();
                        }
                    }
                    return reply("error nothing matches");
                }
            }
            // debug (SA_TRAINER_DEBUG=1): peek ADDR [N words], poke ADDR VAL (word, game thread)
            if (sa_env::isSet("SA_TRAINER_DEBUG") && is("peek"))
            {
                unsigned a = 0, n = 1;
                if (std::sscanf(r, "%x %u", &a, &n) < 1)
                    return reply("error usage: trainer peek ADDR [N]");
                std::string out = "ok";
                for (unsigned k = 0; k < n && k < 256; ++k)
                {
                    uint32_t v = 0;
                    if (!rd32(a + 4 * k, v))
                        return reply(out + " bad");
                    out += fmt<256>(" %08x", v);
                }
                return reply(out);
            }
            if (sa_env::isSet("SA_TRAINER_DEBUG") && is("poke"))
            {
                unsigned a = 0, v = 0;
                if (std::sscanf(r, "%x %x", &a, &v) != 2)
                    return reply("error usage: trainer poke ADDR VAL");
                return post([a, v](Game &) { return wr32(a, v) ? std::string("ok") : std::string("error bad address"); }, reply);
            }
            if (world::command(verb, rest, reply)) // [sa] places, saveplace, goplace, delplace, clear, near, lockweather, people, ammoset ...
                return;
            reply("error usage: trainer ticks|open|close|status|god 0/1|health N|armour N|money set N|money add N|wanted N|neverwanted 0/1|player|infarmour 0/1|regen 0/1|unstick|eject|stop|boost|marker|nearveh [pass]|time H M [freeze]|unfreeze|weather N|tp X Y Z|weapon ID AMMO|cheat INDEX|veh MODEL|modreload NAME|ID");
        });
        world::Hooks wh; // [sa] sa_trainer_world.h
        wh.teleport = [](float x, float y, float z, int interior, const std::string &label, ps2control::Reply reply) {
            teleport(x, y, z, std::move(reply), label.c_str(), interior);
        };
        wh.toast = [](const std::string &t) { toast(t); };
        wh.setTime = [](int h, int m, bool freeze) {
            g_mv.hour = h, g_mv.minute = m, g_mv.freeze = freeze;
            setTime(h, m, freeze);
        };
        world::install(runtime, std::move(wh));
        modplaces::Hooks mh; // [sa] sa_modplaces.h: the Teleport > Mod places page
        mh.teleport = [](float x, float y, float z, int interior, const std::string &label, ps2control::Reply reply) {
            teleport(x, y, z, std::move(reply), label.c_str(), interior);
        };
        mh.toast = [](const std::string &t) { toast(t); };
        modplaces::install(std::move(mh));
        gtasa::script::install(); // [sa] M2: `native OPCODE ARG...` (SA_SCRIPT=0 off)
        gtasa::lua::install();    // [sa] M3: Lua mod scripts (SA_LUA=0 off)
        gtasa::cleo::install();   // [sa] CLEO .cs scripts in mods (SA_CLEO=0 off)
        gtasa::tuning::install(); // [sa] tuning garage (SA_TUNING=0 off)
        sa::carlogic::install();  // [sa] CARLOGIC: `carlogic` / `carlogic dump NAME` (SA_CARLOGIC=0: the disc's vehicle data)
        sa::framefix::install(); // [sa] CARS9: `framefix dump ID` (the frame fix runs from sa_moddraw)
    }

    bool guestAvailable() { return g_installed; }
    uint32_t heldOnMission() { return quest::g_heldOnMission.load(std::memory_order_relaxed); }
    void addFrameCallback(std::function<void()> fn) { g_frameCallbacks.push_back(std::move(fn)); }
    void showToast(const std::string &text) { toast(text, true); }
    void showToast(const std::string &text, float seconds) { toast(text, true, seconds); }
    int modelOfWeapon(int type) { return weaponModel(type); }
    bool skinKeepsStats()
    {
        static const bool on = sa_env::defaultOn("SA_SKIN_STATS"); // 0: as the game does it
        return on;
    }
    bool playerReady() { return g_installed && playerPed() != 0; }
    bool missionReplay() { return quest::active(); }
    bool playFrontendSound(int event)
    {
        if (!g_installed || !g_origFrontend || playerPed() == 0)
            return false;
        postBeep(event);
        return true;
    }
    bool pictureCovered()
    {
        if (!g_installed || !g_ram)
            return false;
        return g_ram[addr::kMenuActive] != 0 || playerPed() == 0 || g_ram[addr::kFadeValue] > 200; // [sa] pause menu / loading / title / a fade to black
    }
    bool toastRect(float &l, float &t, float &r, float &b)
    {
        return ui::toast::rect(l, t, r, b);
    }
    bool forbidden() { return g_forbidden.load(std::memory_order_relaxed); }
    void setShield(bool on) { g_shield = on; }
    void setForbidden(bool on)
    {
        if (g_forbidden.exchange(on) == on || !on)
            return;
        if (g_p.noclip.load())
            setNoclip(false);
        if (g_p.freecam.load())
            setFreecam(false);
        plForbidden();
    }
    void starsBeforeSave() { plHideStars(); }
    void starsAfterLoad() { plForgetStars(); }
    uint8_t *guestRam() { return t_ramView ? t_ramView : g_installed ? g_ram : nullptr; } // t_ramView: game/sa_ramview.h
    bool postGuest(GuestStepFn step, bool changesGame)
    {
        if (!g_installed)
            return false;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_jobs.size() >= kMostJobs)
                return false;
        }
        postSteps([step = std::move(step)](Game &g, uint32_t v0, int stage) {
            const GuestStep gs = step(g.scratch, v0, stage);
            Step s;
            s.done = gs.done;
            s.msg = gs.msg;
            s.addr = gs.addr;
            std::copy(gs.a, gs.a + 4, s.a);
            s.wait = gs.wait;
            std::copy(gs.t, gs.t + 4, s.t);
            std::copy(gs.stack, gs.stack + 4, s.stack);
            s.sp = gs.sp;
            s.hasF = gs.hasF, s.f12 = gs.f[0], s.f13 = gs.f[1], s.f14 = gs.f[2];
            return s;
        }, nullptr, changesGame);
        return true;
    }

    void draw()
    {
        if (!g_installed)
            return;
        const int key = settings::value("controls.trainer_key");
        bool toggle = platform::keyPressed(key) || ps2control::keyPressed(key);
        toggle = input::takeRequest(input::Request::Trainer) || toggle; // the touch controls' trainer button (no F5 on a phone)
        bool ins = platform::keyPressed(platform::KEY_INSERT) || ps2control::keyPressed(platform::KEY_INSERT);
        // [sa] ui.trainer_menu off: THE gate for the player's ways in (the key, Insert, the pad chord, the touch button all end
        // here as `toggle`). The requests above are still taken so none waits for the setting to come back on. The control channel
        // (`trainer open`, tests) is not a player and sets g_open itself.
        if (!ui::prompts::trainerMenuOn())
            toggle = ins = false;
        drawToasts();
        platform::second::Scope there(screen2::menusThere()); // [sa] on the second screen, when there is one; the toasts are not
        menuFrame(toggle || ins);
    }

    void notify(const std::string &text, float seconds) { toast(text, false, seconds > 0.0f ? seconds : kSeconds); }

    bool openTab(const std::string &tab)
    {
        if (!g_installed || !ui::prompts::trainerMenuOn()) // [sa] ui.trainer_menu off: the pages that return here (keymap, text form) stay shut
            return false;
        cmdNav(tab, "");
        g_open = true;
        return true;
    }

    bool openModsPage(int page)
    {
        if (!openTab("mods"))
            return false;
        g_pendingModsPage = page;
        return true;
    }

    void registerSettings()
    {
        menu::registerSettings();   // [sa] the Menu layout settings
        world::registerSettings();  // [sa] trainer.* keys of the world tools (hidden)
        settings::Rows{"Sound", "Trainer"}.toggle(
            "audio.trainer_beep", "Trainer beep",
            "A short sound when a menu action is done.",
            1, "SA_TRAINER_BEEP");
        // [sa] ui.trainer_menu (SA_TRAINER_MENU=0: off): the player cannot open the trainer menu. Only the menu is gated: the hook, the toasts,
        // the mod scripts and the job queue stay (SA_TRAINER=0 removes those too). Switching it off closes an open menu.
        settings::Rows{"Keyboard & mouse", "Menus"}.toggle(
            "ui.trainer_menu", "Trainer menu (F5)",
            "Lets you open the trainer menu. Off: the menu and its Mods, CLEO and Tools pages "
            "are closed, so manage mods and CLEO scripts from the launcher. The settings, scripts and toasts keep working. Ends no-clip and free camera; other cheats stay on.",
            1, "SA_TRAINER_MENU", [](int on) {
                ui::prompts::setTrainerMenuOn(on != 0);
                if (!on && g_installed && g_open) // closes cleanly: the next menuFrame() releases the game's input
                {
                    g_open = false;
                    g_takeUntil = 0.0;
                }
                if (!on) // these two take the game's controls and only the menu ends them: the player would be stuck in them
                {
                    if (freecamActive())
                        setFreecam(false);
                    if (noclipActive())
                        setNoclip(false);
                }
            });
        // [sa] Menus lock the game's controls (docs/UX_MENUS.md): F2 and the F5 menu take the keyboard, the mouse and the pad
        settings::Rows{"Keyboard & mouse", "Menus"}.toggle(
            "ui.menu_locks_input", "Menus lock the game's controls",
            "While a menu is open, the game gets no input.",
            1, "SA_MENU_LOCKS_INPUT");
    }
    bool panelOpen() { return g_installed && g_open && g_takeKeys.load(); }
    bool menuTakesKey(int key)
    {
        if (!g_installed || !g_takeKeys.load())
            return false;
        if (key == platform::KEY_UP || key == platform::KEY_DOWN || key == platform::KEY_LEFT || key == platform::KEY_RIGHT ||
            key == platform::KEY_ENTER || key == platform::KEY_KP_ENTER || key == platform::KEY_BACKSPACE || key == platform::KEY_ESCAPE || key == platform::KEY_TAB ||
            key == platform::KEY_WHEEL_UP || key == platform::KEY_WHEEL_DOWN) // the wheel scrolls the list
            return true;
        if (ui::isNumpadNavKey(key)) // [sa] the keypad moves in the menu too (ui/key_repeat.h)
            return true;
        return false;
    }

    // [sa] The pad mapping passes the pad's buttons (active low, as the game reads them) before the keyboard layer: while the panel is
    // open the D-pad, Cross, Circle, Triangle, L1 and R1 belong to the panel (recorded for it, hidden from the game).
    bool locksGame() { return g_installed && g_takeKeys.load() && settings::value("ui.menu_locks_input") != 0; }

    void padFilter(uint16_t &btns, float &lx, float &ly, float &rx, float &ry)
    {
        if (!g_installed || !g_takeKeys.load())
        {
            g_padHeld = 0;
            return;
        }
        // [exit] Start closes the menu: the game must not pause behind it (core::padlock::kStart is in the mask)
        g_padHeld = core::padlock::filter(btns, lx, ly, rx, ry, settings::value("ui.menu_locks_input") != 0 || padchord::openedByChord()); // [sa] a menu the pad opened owns the whole pad
    }

    bool noclipActive() { return g_installed && g_p.noclip.load(); }
    bool freecamActive() { return g_installed && g_p.freecam.load(); }
    void freecamInput(bool fwd, bool back, bool left, bool right, bool up, bool down, bool fast, float yaw, float pitch)
    {
        g_fcIn.fwd = (fwd ? 1.0f : 0.0f) - (back ? 1.0f : 0.0f);
        g_fcIn.side = (right ? 1.0f : 0.0f) - (left ? 1.0f : 0.0f);
        g_fcIn.vert = (up ? 1.0f : 0.0f) - (down ? 1.0f : 0.0f);
        g_fcIn.fast = fast;
        g_fcIn.yaw = std::clamp(yaw, -1.0f, 1.0f);
        g_fcIn.pitch = std::clamp(pitch, -1.0f, 1.0f);
    }
    void freecamMouse(float dx, float dyUp)
    {
        g_fcIn.mdx = g_fcIn.mdx.load() + dx;
        g_fcIn.mdy = g_fcIn.mdy.load() + dyUp;
    }
    void noclipInput(bool fwd, bool back, bool left, bool right, bool up, bool down, bool fast, float turn)
    {
        g_nc.fwd = (fwd ? 1.0f : 0.0f) - (back ? 1.0f : 0.0f);
        g_nc.side = (right ? 1.0f : 0.0f) - (left ? 1.0f : 0.0f);
        g_nc.vert = (up ? 1.0f : 0.0f) - (down ? 1.0f : 0.0f);
        g_nc.fast = fast;
        g_nc.turn = std::clamp(turn, -1.0f, 1.0f);
    }
}
