// [sa] See sa_coop.h. Addresses: SLUS_209.46 v1.03.
#include "game/sa_coop.h"
#include "game/sa_guest.h" // [sa] bugs3: inSpan / load
#include "core/input/pad_choice.h" // [sa] PADASSIGN: which controller plays which player (rows, `pads`)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "game/sa_script.h"
#include "game/sa_trainer.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_memory.h" // PS2_RAM_SIZE
#include "settings/settings.h"
#include "ui/gametext.h"
#include "ui/settings_menu.h"
#include "util/settings_rows.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace gtasa::coop
{
    namespace
    {
        // CWorld::Players[n].m_pPed (CPlayerInfo is 0x1BC bytes)
        using ::gtasa::addr::kPlayer2Ped;
        using ::gtasa::addr::kPlayersPed; // Players[0]
        // CPickups::aPickUps (0x20 bytes each; read by the pickups' update loop at 0x2D9628): +0x10 position (int16 x / y / z,
        // eighths of a metre), +0x1C type (21: the two-player marker, handled at 0x2DBD88), +0x1D flags (bit 3: in use)
        using ::gtasa::addr::byfile::coop::kPickups; // src/game/sa_addr.h
        constexpr uint32_t kPickupSize = 0x20u, kPickupCount = 620u;
        constexpr uint8_t kPickupTwoPlayer = 21u;
        using ::gtasa::addr::kCurrArea; // CGame::currArea: 0 outside
        // Ends the two-player game: removes player 2's ped from the world, deletes it, clears Players[1].m_pPed and puts
        // player 1 back alone (CGameLogic calls it when the second player dies, leaves or is too far away)
        using ::gtasa::addr::byfile::coop::kFnRemovePlayer2;

        // [android] the on-screen controls are player 1's where a computer has the keyboard and mouse, and a pad is only
        // counted once it has pressed a button (padassign::phoneOptions)
#if defined(__ANDROID__)
        constexpr bool kPhone = true;
#else
        constexpr bool kPhone = false;
#endif

        enum Mode
        {
            kShared = 0,     // the first pad plays player 1 with the keyboard; a second pad is player 2
            kTwoPlayers = 1, // the keyboard / mouse are player 1, the (first) pad player 2
            kSwapped = 2,    // two pads: the second is player 1, the first player 2
            kAuto = 3,       // see sa_coop.h
        };
        std::atomic<int> g_mode{kAuto};
        std::atomic<int> g_effective{kShared}; // what platform::setGamepadRoles got last
        std::atomic<bool> g_enabled{true};      // SA_COOP_UI=0: none of this (Controller mode as the setting says, no prompts)
        bool g_latch = false;                   // Auto: the pad went to player 2 on entering a marker (main thread)
        bool g_wasAtMarker = false, g_wasP2 = false;
        int g_lastEffective = -1;
        std::vector<platform::GamepadChange> g_pendingChanges; // waiting for the game (main thread)
        std::atomic<int64_t> g_injectedKeyNs{0};                // a control-channel key: the keyboard counts as used (tests)

        const uint8_t *ram() { return gtasa::trainer::guestRam(); }
        uint32_t r32(uint32_t a)
        {
            // [sa] the guest RAM of this build (the heap may reach 256 MB); bugs3: inSpan (`a + 4 <= SIZE` wrapped for a >= 0xFFFFFFFC)
            return sa_guest::load<uint32_t>(ram(), a, sa_guest::inSpan(a, 4));
        }
        float rf(uint32_t a) { return sa_guest::asFloat(r32(a)); }
        bool inRam(uint32_t a) { return a >= ::gtasa::addr::kGuestRamLow && a < PS2_RAM_SIZE - 0x100u; }

        using sa_guest::onMission;
        bool p1Pos(float &x, float &y, float &z)
        {
            const uint32_t ped = r32(kPlayersPed);
            if (!inRam(ped))
                return false;
            const uint32_t m = r32(ped + 0x14u);
            const uint32_t p = inRam(m) ? m + 0x30u : ped + 4u;
            x = rf(p);
            y = rf(p + 4);
            z = rf(p + 8);
            return std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
        }

        struct Marker
        {
            float x, y, z;
        };
        std::vector<Marker> markers()
        {
            std::vector<Marker> out;
            if (!ram())
                return out;
            for (uint32_t i = 0; i < kPickupCount; ++i)
            {
                const uint32_t p = kPickups + i * kPickupSize;
                if (ram()[p + 0x1C] != kPickupTwoPlayer || !(ram()[p + 0x1D] & 0x08))
                    continue;
                int16_t c[3];
                std::memcpy(c, ram() + p + 0x10, 6);
                out.push_back({c[0] / 8.0f, c[1] / 8.0f, c[2] / 8.0f});
            }
            return out;
        }
        // the nearest marker's distance (flat) and height difference; false without a player or markers
        bool nearestMarker(float &dist, float &dz, Marker *where = nullptr)
        {
            float x, y, z;
            if (!p1Pos(x, y, z))
                return false;
            bool any = false;
            for (const Marker &m : markers())
            {
                const float d = std::hypot(m.x - x, m.y - y);
                if (!any || d < dist)
                {
                    dist = d;
                    dz = z - m.z;
                    if (where)
                        *where = m;
                    any = true;
                }
            }
            return any;
        }
        bool atMarker()
        {
            float d = 0, dz = 0;
            return nearestMarker(d, dz) && d < 1.6f && std::fabs(dz) < 2.5f;
        }

        const char *modeName(int m)
        {
            switch (m)
            {
            case kShared: return "Shared";
            case kTwoPlayers: return "Two players";
            case kSwapped: return "Swapped";
            default: return "Auto";
            }
        }
        std::string padName(int i)
        {
            std::string n = platform::gamepadNameAt(i);
            return n.empty() ? std::string("the gamepad") : n;
        }
        const char *startButton()
        {
            switch (platform::gamepadFamily())
            {
            case platform::GamepadFamily::PlayStation: return "Options";
            case platform::GamepadFamily::Nintendo: return "+";
            case platform::GamepadFamily::Xbox: return "Menu";
            default: return "Start";
            }
        }
        void say(const std::string &text, float seconds = 7.0f)
        {
            std::fprintf(stderr, "[coop] %s\n", text.c_str());
            gtasa::trainer::showToast(text, seconds);
        }

        bool keyboardDrivesPlayer1()
        {
            const int64_t kb = std::max({platform::lastKeyboardMouseNs(), g_injectedKeyNs.load(), platform::lastTouchPadNs()});
            return kb > platform::lastGamepadUseNs();
        }

        // what the pads do this frame (Auto decides here)
        int decide(int mode, int pads, bool p2, bool marker)
        {
            if (mode != kAuto)
                return mode;
            // a phone: a two-player game on two pads stays so when one of them drops out
            if (kPhone && p2 && g_wasP2 && g_lastEffective == kShared)
                return kShared;
            if (pads >= 2)
                return kShared; // the first pad (+ keyboard) player 1, the second player 2
            if (pads == 1 || kPhone) // a phone with no pad seated yet: the first to press in a marker joins
            {
                if (p2)
                    return kTwoPlayers;
                const bool none = kPhone && pads == 0;
                if (marker && (!g_wasAtMarker || none))
                    g_latch = none || keyboardDrivesPlayer1(); // entering a marker: the pad joins as player 2 if the keyboard plays
                if (!marker)
                    g_latch = false;
                return g_latch ? kTwoPlayers : kShared;
            }
            return kShared;
        }

        std::string connectText(const platform::GamepadChange &c, int pads, int mode)
        {
            if (!c.added)
                return "Controller disconnected: " + c.name + (playerTwoActive() && pads == 0 ? ". Player 2 has no controller now." : ".");
            if (pads >= 2)
                return "Controller 2 connected: " + c.name + ". It plays player 2. Start two players: stand in a red two-player "
                       "marker and press a button on it, or F2 > Controls > Players > Start co-op now.";
            switch (mode)
            {
            case kShared:
                return "Controller connected: " + c.name + ". It plays player 1 with the keyboard (Controller mode: Shared). For "
                       "two players choose Auto or Two players in F2 > Controls > Players.";
            case kTwoPlayers:
                return "Controller connected: " + c.name + ". It plays player 2, the keyboard player 1. Start two players: stand in "
                       "a red two-player marker and press a button on it, or F2 > Controls > Players > Start co-op now.";
            case kSwapped:
                return "Controller connected: " + c.name + ". Controller mode Swapped needs two controllers.";
            default:
                return "Controller connected: " + c.name + ". It plays player 1 with the keyboard. Player 2? Play player 1 on the "
                       "keyboard, stand in a red two-player marker (Los Santos: Idlewood, Commerce) and press a button on it, or "
                       "F2 > Controls > Players > Start co-op now.";
            }
        }

        // [android] the marker's text on a phone, naming the pad that is player 2 under the mode in effect
        std::string phoneMarkerText(int pads, int effective)
        {
            const std::string head = "Two-player marker: ";
            if (pads == 0)
                return head + "press a button on a controller to join as player 2 (the on-screen controls stay player 1).";
            for (const platform::GamepadDevice &d : platform::gamepadDevices())
                if (d.player == 2)
                    return head + "press any button on " + d.name + " to start player 2.";
            if (effective == kShared && g_mode.load() == kAuto)
                return head + "press a button on a second controller, or walk in with the on-screen controls and press one on " +
                       padName(0) + ".";
            return head + "press a button on a second controller to start player 2.";
        }

        std::string markerText(int pads, int effective)
        {
            if (kPhone)
                return phoneMarkerText(pads, effective);
            if (pads == 0)
                return "Two-player marker: connect a gamepad for player 2 (the keyboard stays player 1), then press a button on it here.";
            if (pads >= 2 || effective == kTwoPlayers || effective == kSwapped)
                return "Two-player marker: press any button on " + padName(pads >= 2 ? 1 : 0) + " to start player 2.";
            return "Two-player marker: " + padName(0) + " is playing player 1. For two players play player 1 on the keyboard and "
                   "press a button on " + padName(0) + ", or connect a second controller.";
        }

        // the two-player mode is possible now? empty: yes, else why not
        std::string refusal(bool starting)
        {
            if (!gtasa::trainer::playerReady())
                return "not in the game yet";
            if (starting && playerTwoActive())
                return "player 2 is already playing";
            if (!starting && !playerTwoActive())
                return "no player 2";
            if (starting && onMission()) // (the two-player game itself runs as a mission: ending it is fine)
                return "not during a mission (the game can lose player 2 there)";
            if (starting && r32(kCurrArea) != 0)
                return "only outside (not in an interior)";
            if (starting && platform::gamepadCount() == 0)
                return kPhone ? "press a button on a gamepad first (it becomes player 2)" : "connect a gamepad for player 2 first";
            return {};
        }
    } // namespace

    bool playerTwoActive() { return r32(kPlayer2Ped) != 0; }

    std::string modeText()
    {
        const int mode = g_mode.load();
        const int pads = platform::gamepadCount();
        const char *how = "";
        if (mode == kAuto)
            how = pads >= 2 ? TR_NOOP("pad 2 = player 2") : g_effective.load() == kTwoPlayers ? TR_NOOP("pad = player 2") : pads == 1 ? (kPhone ? TR_NOOP("pad + touch = player 1") : TR_NOOP("pad + keyboard = player 1")) : TR_NOOP("no pad");
        else if (kPhone && mode == kTwoPlayers)
            how = pads >= 2 ? TR_NOOP("one pad each") : TR_NOOP("touch = player 1, pad = player 2");
        return *how ? ui::gametext::tagged("Controller mode: {0} ({1})", {modeName(mode), how}) : ui::gametext::tagged("Controller mode: {0}", {modeName(mode)});
    }

    std::string modeShort()
    {
        const int mode = g_mode.load(), pads = platform::gamepadCount();
        if (mode != kAuto)
            return modeName(mode);
        return pads >= 2 ? TR_NOOP("Auto: pad 2 = P2") : g_effective.load() == kTwoPlayers ? TR_NOOP("Auto: pad = P2") : pads == 1 ? TR_NOOP("Auto: pad = P1") : "Auto";
    }

    std::string padsText()
    {
        const int pads = platform::gamepadCount();
        if (pads == 0)
            return "none";
        return platform::gamepadNameAt(0) + (pads > 1 ? ", " + platform::gamepadNameAt(1) : std::string());
    }

    std::string statusText()
    {
        const int pads = platform::gamepadCount();
        std::string s = std::to_string(pads) + (pads == 1 ? " pad" : " pads");
        if (pads > 0)
            s += ": " + platform::gamepadNameAt(0) + (pads > 1 ? ", " + platform::gamepadNameAt(1) : std::string());
        s += playerTwoActive() ? " | player 2 playing" : " | player 2: none";
        return s;
    }

    void startNow(std::function<void(const std::string &)> done)
    {
        if (const std::string why = refusal(true); !why.empty())
            return done("Two players: " + why + ".");
        const std::string pad = g_mode.load() == kShared && platform::gamepadCount() < 2
                                    ? std::string(" Controller mode is Shared: player 2 has no controller (choose Auto or Two players).")
                                    : std::string();
        // CJ's ped, inside a vehicle?, a spot 2 m (3.5 m from a vehicle) to his right, the ground there, then the game's own
        // CREATE_PLAYER 1 (what the two-player markers' scripts do)
        auto fail = [done](const script::Result &r) { done("Two players: " + (r.ok ? std::string("unexpected result") : r.error)); };
        const bool queued = script::call(0x01F5, {script::Arg::integer(0), script::Arg::out()}, [=](const script::Result &r0) {
            if (!r0.ok || r0.out.empty())
                return fail(r0);
            const int32_t cj = r0.out[0].asInt();
            script::call(0x00DF, {script::Arg::integer(cj)}, [=](const script::Result &r1) {
                const float side = r1.ok && r1.cond == 1 ? 3.5f : 2.0f;
                script::call(0x04C4, {script::Arg::integer(cj), script::Arg::real(side), script::Arg::real(0.0f), script::Arg::real(0.0f)},
                             [=](const script::Result &r2) {
                                 if (!r2.ok || r2.out.size() < 3)
                                     return fail(r2);
                                 const float x = r2.out[0].asFloat(), y = r2.out[1].asFloat(), z = r2.out[2].asFloat();
                                 script::call(0x02CE, {script::Arg::real(x), script::Arg::real(y), script::Arg::real(z + 1.0f)},
                                              [=](const script::Result &r3) {
                                                  float gz = r3.ok && !r3.out.empty() ? r3.out[0].asFloat() : z - 1.0f;
                                                  if (!(gz > z - 5.0f && gz < z + 3.0f))
                                                      gz = z - 1.0f; // no ground found (bridge, water): CJ's height
                                                  script::call(0x0053, {script::Arg::integer(1), script::Arg::real(x), script::Arg::real(y),
                                                                        script::Arg::real(gz), script::Arg::out()},
                                                               [=](const script::Result &r4) {
                                                                   if (!r4.ok)
                                                                       return fail(r4);
                                                                   done(playerTwoActive() ? "Player 2 joined beside CJ." + pad
                                                                                          : "Two players: the game did not create player 2.");
                                                               });
                                              });
                             });
            });
        });
        if (!queued)
            done("Two players: the game is not ready (trainer hook off).");
    }

    void endNow(std::function<void(const std::string &)> done)
    {
        if (const std::string why = refusal(false); !why.empty())
            return done("Two players: " + why + ".");
        const bool queued = gtasa::trainer::postGuest([done](uint32_t, uint32_t, int stage) {
            gtasa::trainer::GuestStep gs;
            if (stage == 0)
            {
                if (!playerTwoActive())
                {
                    done("Two players: no player 2.");
                    return gs;
                }
                gs.done = false;
                gs.addr = kFnRemovePlayer2;
                return gs;
            }
            done(playerTwoActive() ? "Two players: player 2 is still there." : "Two-player game ended.");
            return gs;
        });
        if (!queued)
            done("Two players: the game is not ready (trainer hook off).");
    }

    void registerSettings()
    {
        if (sa_env::off("SA_COOP_UI"))
            g_enabled = false;
        using settings::Type;
        const char *page = "Controllers";
        const settings::Rows rows{page, "Two players"};
        // the old "Gamepad plays" (0 / 1 / 2 keep their meaning)
        settings::Spec s = rows.spec("controls.pad_roles", "Controller mode",
                                     "Which controller plays player 1 and player 2.",
                                     Type::Choice, kAuto, "SA_PAD_ROLES");
        s.choices = {{"Auto", kAuto},
                     {kPhone ? "Shared: touch + pad = player 1" : "Shared: keyboard + pad = player 1", kShared},
                     {kPhone ? "Two players: a single pad = player 2, two pads = one each" : "Two players: pad = player 2", kTwoPlayers},
                     {"Swapped: pad 2 = player 1", kSwapped}};
        s.onChange = [](int v) {
            g_mode = v;
            if (!g_enabled.load() || v != kAuto) // Auto: frame() decides
            {
                g_effective = v == kAuto ? kShared : v;
                platform::setGamepadRoles(g_effective.load());
            }
        };
        s.helpExtra = [] {
            return ui::gametext::tagged("Now: {0}.", {modeText()}) + " " + ui::gametext::tagged("Pads: {0}.", {padsText()}) + " " +
                   ui::gametext::tr(playerTwoActive() ? "Player 2 is playing." : "Player 2 is not playing.");
        };
        settings::add(s);

        s = rows.spec("coop.start", "Start co-op now",
                      "Adds player 2 beside CJ. Not during missions or indoors.",
                      Type::Action);
        s.button = "Start";
        s.onChange = [](int) { startNow([](const std::string &t) { say(t, 5.0f); }); };
        settings::add(s);

        s = rows.spec("coop.end", "End co-op",
                      "Removes player 2 (as the game does when the second player leaves); player 1 plays on alone.",
                      Type::Action);
        s.button = "End";
        s.onChange = [](int) { endNow([](const std::string &t) { say(t, 5.0f); }); };
        settings::add(s);

        settings::setPageNote(page, [] { return modeText(); });
        settings::setPageNote("Keyboard & mouse", [] { return modeText(); });
        core::padchoice::registerSettings(); // [sa] PADASSIGN: the "Which controller" rows after these
    }

    void frame()
    {
        core::padchoice::frame(); // [sa] PADASSIGN
        const int mode = g_mode.load();
        const int pads = platform::gamepadCount();
        const bool ready = gtasa::trainer::playerReady();
        const bool p2 = ready && playerTwoActive();
        const bool marker = ready && !p2 && !onMission() && atMarker();
        platform::setGamepadSeatHold(p2 || marker, ui::settingsMenuBlocksInput() || gtasa::trainer::panelOpen());
        if (!g_enabled.load())
        {
            g_wasAtMarker = marker;
            return;
        }
        const int eff = decide(mode, pads, p2, marker);
        g_effective = eff;
        if (eff != g_lastEffective)
        {
            platform::setGamepadRoles(eff);
            if (mode == kAuto && g_lastEffective >= 0 && pads == 1)
            {
                if (eff == kTwoPlayers && p2)
                    say(padName(0) + (kPhone ? " plays player 2 now; the on-screen controls play player 1."
                                             : " plays player 2 now; the keyboard and mouse play player 1."), 5.0f);
                else if (eff == kShared && g_wasP2)
                    say("Two-player game over: " + padName(0) + (kPhone ? " plays player 1 again." : " plays player 1 with the keyboard again."), 5.0f);
            }
            g_lastEffective = eff;
        }
        // pads plugged in / out: one prompt per connection, once the game is being played
        for (platform::GamepadChange &c : platform::takeGamepadChanges())
            g_pendingChanges.push_back(std::move(c));
        if (ready && !g_pendingChanges.empty())
        {
            for (const platform::GamepadChange &c : g_pendingChanges)
                say(connectText(c, pads, mode), c.added ? 12.0f : 5.0f);
            g_pendingChanges.clear();
        }
        // standing in a two-player marker: what to press, on which controller
        static auto p2EndedAt = std::chrono::steady_clock::time_point{};
        if (g_wasP2 && !p2)
            p2EndedAt = std::chrono::steady_clock::now();
        const bool justEnded = std::chrono::steady_clock::now() - p2EndedAt < std::chrono::seconds(15);
        if (marker && !g_wasAtMarker && !justEnded) // (a game just over leaves both players in the marker)
            say(markerText(pads, eff), 8.0f);
        g_wasAtMarker = marker;
        g_wasP2 = p2;
    }

    void install()
    {
        // coop -> ok mode=<n> eff=<n> pads=<n> p2=<0|1> mission=<0|1> markers=<n> nearest=<m> at=<0|1>
        // coop start | end | mode N | kb (the keyboard counts as just used)
        ps2control::addCommand("coop", [](const std::string &args, ps2control::Reply reply) {
            char verb[16] = {};
            int n = 0;
            std::sscanf(args.c_str(), "%15s %d", verb, &n);
            if (!std::strcmp(verb, "start"))
                return startNow([reply](const std::string &t) {
                    say(t, 5.0f);
                    reply("ok " + t);
                });
            if (!std::strcmp(verb, "end"))
                return endNow([reply](const std::string &t) {
                    say(t, 5.0f);
                    reply("ok " + t);
                });
            if (!std::strcmp(verb, "kb"))
            {
                g_injectedKeyNs = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
                return reply("ok");
            }
            if (!std::strcmp(verb, "mode"))
            {
                g_mode = n; // this run only (sa.ini untouched)
                if (n != kAuto)
                    platform::setGamepadRoles(n);
                g_lastEffective = -1;
                return reply("ok");
            }
            float d = -1, dz = 0;
            Marker m{};
            const bool any = nearestMarker(d, dz, &m);
            char out[256];
            std::snprintf(out, sizeof out, "ok mode=%d eff=%d pads=%d p2=%d mission=%d area=%u markers=%zu nearest=%.1f (%.1f,%.1f,%.1f) at=%d kb=%d",
                          g_mode.load(), g_effective.load(), platform::gamepadCount(), playerTwoActive() ? 1 : 0, onMission() ? 1 : 0,
                          r32(kCurrArea), markers().size(), any ? d : -1.0f, m.x, m.y, m.z, atMarker() ? 1 : 0, keyboardDrivesPlayer1() ? 1 : 0);
            reply(out);
        });
        // pad2 on [NAME] | off | hold HEXBUTTONS | stick LX LY [RX RY] | trigger L R (0..1): a stand-in gamepad (hidden runs see no real one). Buttons are
        // platform::GamepadButton bits: 1 South, 2 East, 4 West, 8 North, 0x10 Back, 0x20 Start, ...
        core::padchoice::install(); // [sa] PADASSIGN: `pads`
        ps2control::addCommand("pad2", [](const std::string &args, ps2control::Reply reply) {
            static std::mutex mu;
            static uint32_t buttons = 0;
            static float axes[platform::AXIS_COUNT] = {};
            static std::string name = "Test controller";
            std::lock_guard<std::mutex> lock(mu);
            char verb[16] = {};
            char rest[96] = {};
            std::sscanf(args.c_str(), "%15s %95[^\n]", verb, rest);
            if (!std::strcmp(verb, "on"))
            {
                if (rest[0])
                    name = rest;
                platform::setTestGamepad(true, name, buttons, axes);
            }
            else if (!std::strcmp(verb, "off"))
            {
                buttons = 0;
                for (float &a : axes)
                    a = 0.0f;
                platform::setTestGamepad(false, name, 0, nullptr);
            }
            else if (!std::strcmp(verb, "hold"))
            {
                buttons = static_cast<uint32_t>(std::strtoul(rest, nullptr, 16));
                platform::setTestGamepad(true, name, buttons, axes);
            }
            else if (!std::strcmp(verb, "stick"))
            {
                std::sscanf(rest, "%f %f %f %f", &axes[platform::AXIS_LEFT_X], &axes[platform::AXIS_LEFT_Y], &axes[platform::AXIS_RIGHT_X], &axes[platform::AXIS_RIGHT_Y]);
                platform::setTestGamepad(true, name, buttons, axes);
            }
            else if (!std::strcmp(verb, "trigger"))
            {
                std::sscanf(rest, "%f %f", &axes[platform::AXIS_LEFT_TRIGGER], &axes[platform::AXIS_RIGHT_TRIGGER]);
                platform::setTestGamepad(true, name, buttons, axes);
            }
            else
                return reply("error usage: pad2 on [NAME] | off | hold HEXBUTTONS | stick LX LY [RX RY] | trigger L R");
            reply("ok");
        });
    }
}
