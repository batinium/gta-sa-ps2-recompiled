// [sa] See sa_net_freeroam.h. Everything but freeroamChosen() and cardPrefix() runs on the game thread.
#include "game/sa_net_freeroam.h"

#include "game/sa_achievements.h"
#include "game/sa_addr.h"
#include "core/guest/hook.h"
#include "game/sa_loading.h" // secondsSinceStart
#include "game/sa_net.h"
#include "game/sa_net_create.h"
#include "game/sa_net_world.h"
#include "game/sa_trainer.h"
#include "runtime/ps2_control.h"
#include "ui/gametext.h"
#include "util/clock.h"
#include "util/env.h"
#include "util/strfmt.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>

namespace gtasa::net::freeroam
{
    namespace
    {
        using namespace world;
        using sa_str::fmt;

        // ---- the main script ----
        // Its start-up ends with   $tutorial = 0 / start mission 2 (the opening) / $x = 1   and then goes round its loop for ever. The
        // bytes are looked for, not their place, so a mod's main.scm works when it still has them.
        constexpr uint32_t kMainSize = 200000u; // what the game reads of main.scm into the script space
        constexpr uint32_t kTutorialAt = 3, kLaunchAt = 7, kPatternSize = 18;
        struct Place
        {
            uint32_t launch = 0;   // the command that starts the opening mission
            uint32_t tutorial = 0; // the variable set to 0 before it. The opening mission sets it to 1 at its end and nothing else does
        };
        Place findPlace()
        {
            uint8_t b[kPatternSize];
            for (uint32_t at = a::kScriptSpace; at + kPatternSize <= a::kScriptSpace + kMainSize; ++at)
            {
                if (sa_guest::rd8(at + kLaunchAt + 2) != 0x04 || sa_guest::rd8(at) != 0x04)
                    continue;
                for (uint32_t k = 0; k < kPatternSize; ++k)
                    b[k] = static_cast<uint8_t>(sa_guest::rd8(at + k));
                const bool zero = b[1] == 0x00 && b[2] == 0x02 && b[5] == 0x04 && b[6] == 0x00;                        // SET_VAR_INT $ 0
                const bool launch = b[7] == 0x17 && b[8] == 0x04 && b[10] == 0x02, waits = b[7] == 0x01 && b[8] == 0x00 && b[10] == 0x00;
                const bool one = b[11] == 0x04 && b[12] == 0x00 && b[13] == 0x02 && b[16] == 0x04 && b[17] == 0x01;    // SET_VAR_INT $ 1
                if (zero && (launch || waits) && one)
                    return {at + kLaunchAt, a::kScriptSpace + (b[kTutorialAt] | uint32_t{b[kTutorialAt + 1]} << 8)};
            }
            return {};
        }

        // ---- state ----
        enum class Step { None, Waiting, Ready }; // Waiting: a new world, the player is not in it yet
        Step g_step = Step::None;
        bool g_patched = false; // the main script that runs was found and changed (or a save of it was loaded)
        Place g_place;
        double g_readyAt = 0; // seconds since the program started
        double g_quietUntil = 0;
        bool g_tell = false; // a new world: that it has its own saves is still to be said
        bool g_toHost = false; // a guest still has to go to the host
        double g_toHostUntil = 0, g_toHostAgain = 0;
        std::string g_went = "no";

        void freeroamLog(const std::string &text) { std::fprintf(stderr, "[freeroam] %s\n", text.c_str()); }

        PS2Runtime::RecompiledFunction g_startMain = nullptr;
        // CTheScripts::StartTestScript: main.scm has been read, its first thread starts. Only for a new game: a save brings its own threads.
        PS2_GUEST_CC void startMain(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == a::freeroam::kFnStartMainScript)
            {
                g_place = findPlace();
                g_patched = g_place.launch != 0;
                g_step = g_patched ? Step::Waiting : Step::None;
                if (g_patched)
                {
                    static constexpr uint8_t kWait0[4] = {0x01, 0x00, 0x04, 0x00};
                    for (uint32_t k = 0; k < sizeof kWait0; ++k)
                        sa_guest::writeIn(rdram, g_place.launch + k, kWait0[k]);
                    freeroamLog("new game: without the opening mission");
                }
                else
                    freeroamLog("this main.scm has another start: the game begins with its own opening");
            }
            g_startMain(rdram, ctx, runtime);
        }

        // ---- the first moments in a new world ----
        void giveGun(int type, int ammo)
        {
            const int model = trainer::modelOfWeapon(type);
            if (!model)
                return;
            run(kRequestModel, {i(model)});
            run(0x038B, {}); // LOAD_ALL_MODELS_NOW
            script::call(0x01F5, {i(0), Arg::out()}, [type, ammo, model](const script::Result &r) { // GET_PLAYER_CHAR
                if (r.ok)
                    run(kGiveWeapon, {i(r.out[0].asInt()), i(type), i(ammo)});
                run(kModelDone, {i(model)});
            });
        }
        void settleIn()
        {
            constexpr int kStatCities = 181, kPistol = 22, kMicroSmg = 28, kMoney = 5000, kGrove = 1;
            run(0x0629, {i(kStatCities), i(3)}); // SET_INT_STAT: every city is open, and the script opens the save houses and shops of all three
            run(0x076C, {Arg::text("GAN1"), i(kGrove), i(10)}); // SET_ZONE_GANG_STRENGTH: Grove Street's own people, as the opening mission does
            run(0x076C, {Arg::text("GAN2"), i(kGrove), i(10)});
            run(0x09BA, {i(1)});                 // DISPLAY_ZONE_NAMES
            run(0x0109, {i(0), i(kMoney)});      // ADD_SCORE
            giveGun(kPistol, 170);
            giveGun(kMicroSmg, 300);
            run(0x02A3, {i(0)});                 // SWITCH_WIDESCREEN off
            run(0x01B4, {i(0), i(1)});           // SET_PLAYER_CONTROL on
            run(0x0373, {});                     // SET_CAMERA_BEHIND_PLAYER
            run(0x016A, {i(800), i(1)});         // DO_FADE in: the opening mission would have
            g_quietUntil = sa_clock::nowMsF() + 2500.0;
        }

        // ---- a guest goes to the host ----
        // Once, when it has just come in: not while the host is indoors, in the air or at sea (no path near), and not when the guest has
        // gone somewhere by itself.
        void goToHost(double now)
        {
            constexpr double kTryMs = 30000.0;
            constexpr float kNear = 60.0f, kPathAway = 60.0f;
            if (!connected() || ownId() <= 0 || now < g_toHostAgain)
                return;
            if (!g_toHostUntil)
                g_toHostUntil = now + kTryMs;
            if (now > g_toHostUntil)
            {
                g_toHost = false, g_went = "gave up";
                return;
            }
            const PlayerView &host = playerView(0), &me = playerView(ownId());
            if (!host.known || !me.known || !me.ped)
                return;
            g_toHostAgain = now + 1000.0;
            if (me.state.area || me.state.flags & sa_net::PlayerState::InVehicle || host.state.area)
                return;
            const float *h = host.state.pos;
            if (std::hypot(h[0] - me.state.pos[0], h[1] - me.state.pos[1]) < kNear)
            {
                g_toHost = false, g_went = "near already";
                // everybody begins on the same spot in Grove Street: not inside each other, but side by side (they face along x there)
                for (int32_t o = 0; o < sa_net::kMaxPlayers; ++o)
                    if (const PlayerView &v = playerView(o); o != ownId() && v.known && std::hypot(v.state.pos[0] - me.state.pos[0], v.state.pos[1] - me.state.pos[1]) < 1.0f)
                    {
                        constexpr float kAside[] = {0.0f, 1.6f, -1.6f, 3.2f}; // the fifth and later: a second row
                        run(a::freeroam::kOpSetCharCoordinates, {i(me.ped), f(me.state.pos[0] + (ownId() > 3 ? 1.8f : 0.0f)), f(me.state.pos[1] + kAside[ownId() & 3]), f(me.state.pos[2] - 1.0f)});
                        break;
                    }
                return;
            }
            g_toHostAgain = now + 5000.0;
            const float x = h[0], y = h[1], z = h[2];
            const int32_t ped = me.ped;
            run(0x04E4, {f(x), f(y)});       // REQUEST_COLLISION
            run(0x03CB, {f(x), f(y), f(z)}); // LOAD_SCENE
            script::call(0x02C0, {f(x + 3.0f), f(y + 3.0f), f(z), Arg::out(), Arg::out(), Arg::out()}, [=](const script::Result &r) { // GET_CLOSEST_CHAR_NODE
                if (!r.ok)
                    return freeroamLog("no path to the host: " + r.error);
                const float to[3] = {r.out[0].asFloat(), r.out[1].asFloat(), r.out[2].asFloat()};
                if (std::hypot(to[0] - x, to[1] - y) > kPathAway || std::fabs(to[2] - z) > 25.0f)
                    return freeroamLog(fmt<128>("the next path is %.0f m from the host", std::hypot(to[0] - x, to[1] - y)));
                run(a::freeroam::kOpSetCharCoordinates, {i(ped), f(to[0]), f(to[1]), f(to[2])});
                run(0x0373, {});
                g_toHost = false, g_went = "yes";
                freeroamLog("the guest goes to the host");
            });
        }

        void frame()
        {
            if (!trainer::playerReady())
                return;
            const double now = sa_clock::nowMsF();
            if (g_step == Step::Waiting)
            {
                // the script sets this variable to 1 in the command after the one that was changed
                const uint32_t passed = a::kScriptSpace + (sa_guest::rd8(g_place.launch + 7) | static_cast<uint32_t>(sa_guest::rd8(g_place.launch + 8)) << 8);
                if (rd32(passed) == 0)
                    return;
                g_step = Step::Ready;
                g_readyAt = loading::secondsSinceStart();
                freeroamLog(fmt<128>("in the world after %.1f s", g_readyAt));
                settleIn();
                create::newWorld();
                g_tell = true;
            }
            if (g_tell && !create::creating())
            {
                g_tell = false;
                trainer::showToast(ui::gametext::trs("Free roam has its own saves. Save in a house, such as CJ's in Grove Street, and go on from there next time."), 12.0f);
            }
            if (now < g_quietUntil)
                run(0x03E6, {}); // CLEAR_HELP: the game's hint about respect, set off by the numbers a new game begins with
            if (g_toHost && !create::creating())
                goToHost(now);
        }
    }

    bool freeroamChosen()
    {
        static const bool on = sa_env::is1("SA_NET_FREEROAM");
        return on;
    }
    const char *cardPrefix() { return freeroamChosen() ? "mc0_freeroam" : "mc0"; }

    void install(PS2Runtime &runtime)
    {
        if (!freeroamChosen())
            return;
        if (!trainer::guestAvailable() || !core::hook::replace(runtime, a::freeroam::kFnStartMainScript, &startMain, g_startMain, "freeroam"))
            return freeroamLog("off: the game starts as always, with the free roam saves");
        g_toHost = true;
        trainer::addFrameCallback(frame);
        achievements::cheatUsed("multiplayer"); // also while nobody has joined yet: this is not the game they were made for
        ps2control::addCommand("freeroam", [](const std::string &, ps2control::Reply reply) {
            static const char *const kStep[] = {"none", "waiting", "ready"};
            reply(fmt<256>("ok step=%s patched=%d seconds=%.1f nostory=%d tohost=%s", kStep[static_cast<int>(g_step)], g_patched ? 1 : 0, g_readyAt, noStory() ? 1 : 0, g_went.c_str()));
        });
    }

    void saveLoaded()
    {
        if (!freeroamChosen())
            return;
        g_place = findPlace();
        g_patched = g_place.launch != 0;
        g_step = Step::None;
        freeroamLog(noStory() ? "a free roam save goes on" : "this save has the story in it: missions are held back while connected");
    }

    bool noStory() { return freeroamChosen() && g_patched && rd32(g_place.tutorial) == 0; }
}
