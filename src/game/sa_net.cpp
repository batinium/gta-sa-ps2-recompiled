// [sa] See sa_net.h. The game part runs on the game thread, once a game frame; the page's calls and the control command only touch the
// session, under g_mutex.
//
// A remote player is a "ghost": an ordinary person made with the game's own script commands. Its position, heading and (in a car) the
// car's matrix are written every frame from the interpolated State; the game's walk, run and jump tasks only give it its
// animation. Nothing that came over the network reaches the game unless sa_net::decodeMessage() passed it.
//
// What a save must never hold (a player's dot on the radar, the mission lock) is taken out of the game's memory before the game writes one
// (beforeSave), and put back with the next frame.
#include "game/sa_net.h"

#include "game/sa_achievements.h"
#include "game/sa_controls.h"
#include "game/sa_lua.h"
#include "game/sa_mapmods.h"
#include "game/sa_mods.h"
#include "core/guest/hook.h"
#include "game/sa_net_boom.h"
#include "game/sa_net_crowd.h"
#include "game/sa_net_create.h"
#include "game/sa_net_legs.h"
#include "game/sa_net_look.h"
#include "game/sa_net_map.h"
#include "game/sa_net_fight.h"
#include "game/sa_net_keep.h"
#include "game/sa_net_freeroam.h"
#include "game/sa_net_radio.h"
#include "game/sa_net_shots.h"
#include "game/sa_net_stats.h"
#include "game/sa_net_watch.h"
#include "game/sa_net_world.h"
#include "platform/platform.h"
#include "platform/share.h"
#include "game/sa_newids.h"
#include "game/sa_overlaysync.h"
#include "game/sa_radar.h"
#include "game/sa_trainer.h"
#include "game/sa_wideids.h"
#include "net/finder.h"
#include "net/invite.h"
#include "ui/ask_card.h"
#include "net/meet_address.h"
#include "render/presenter.h"
#include "runtime/gs/gs_hw.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/gametext.h"
#include "core/net/multiplayer_page.h"
#include "core/net/name_tags.h"
#include "ui/theme.h"
#include "util/clock.h"
#include "util/crc32.h"
#include "util/env.h"
#include "util/file_io.h"
#include "util/str.h"
#include "util/strfmt.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <ctime>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>
#include <numeric>
#include <random>
#include <thread>
#include <utility>

namespace gtasa::net
{
    namespace
    {
        using namespace world;
        using sa_net::PlayerState;
        using sa_str::fmt;

        constexpr float kOverHead = 0.42f; // metres from the head's joint to the name
        constexpr float kShowWithin = 200.0f, kHideBeyond = 230.0f; // metres: further away this game has no ground loaded
        using core::net::kPlayerColours; // (a number past the list is a colour itself)
        std::atomic<int32_t> g_teamColour[sa_net::kMaxPlayers]{}; // setNameColour: 0xRRGGBB + 1, 0: the player's own
        std::array<uint8_t, 3> colourOf(int p)
        {
            const size_t k = static_cast<size_t>(p) % std::size(kPlayerColours);
            if (const int32_t t = g_teamColour[k].load(std::memory_order_relaxed))
                return {static_cast<uint8_t>((t - 1) >> 16), static_cast<uint8_t>((t - 1) >> 8), static_cast<uint8_t>(t - 1)};
            return {kPlayerColours[k][0], kPlayerColours[k][1], kPlayerColours[k][2]};
        }
        using shots::kFirstGun, shots::kLastGun;
        constexpr float kAimAhead = 22.0f; // metres: the game drops a drive-by at something beyond the weapon's range
        constexpr float kRideWithin = 6.0f; // metres from the car's middle

        enum class Body { None, Foot, Car, Ride }; // Ride: a passenger, in this player's car or another ghost's
        struct Ghost
        {
            Body body = Body::None;
            bool busy = false; // being made: the game's answers are still to come
            int32_t ped = 0, car = 0; // Ride: the car it sits in, which is not its own
            uint16_t model = 0;                  // the car's
            int skin = 0;                        // the person's model
            uint32_t wears = 0;                  // CJ: which look (look::wanted), 0: this player's own CJ
            double dressAgain = 0;
            uint8_t colour[2] = {}, weapon = 0;
            int weaponWanted = -1;               // its model is being loaded
            Gait gait;
            double nextTry = 0, nextShot = 0, armAgain = 0, aimNext = 0, aimAgain = 0;
            bool aims = false; // it holds the gun up, or leans out with it
            float shotAt[2] = {};                // the aim of the last shooting task
            legs::Stride stride;                 // its steps with the gun up
            double firedAt = 0;
            bool leaning = false;
            float facing = 9.0f; // the way its picture shows (9: not known)
            double turnAgain = 0;
            bool inAir = false, dead = false, crouched = false;
            double crouchAgain = 0; // not before: getting up or down takes a moment
            bool thin = false; // nothing touches it: the own player stands inside it
            bool unseen = false; // and is before the camera of "Create your CJ": not drawn
            bool wreck = false; // its car has exploded
            bool through = true; // nothing between it and this player touches or hurts: one of them has finished a race, or they were in one another when that ended (or it was made)
            // "players can hurt each other": what it loses here goes to its own game (hurtGhost)
            bool open = false;                   // it can be hurt
            float wrote[2] = {}, lost[2] = {};   // the person, the car
            bool asking[2] = {};
            double nextHit = 0, downAt = 0;
            double satAt = 0; // Ride: when it was put into its seat
            touch::Soft soft;
            touch::Passing passing;
            float drawn[3] = {}; // where it stood when the last picture was made: after the game's own physics moved it
        };
        struct Blip
        {
            int32_t handle = -1;
            bool busy = false;
            uint32_t colour = 0; // as the game has it
        };

        // the session and what San Andreas shares with the shared part (core/net/play.h)
        ::core::net::Shared &g_shared = ::core::net::shared();
        std::mutex &g_mutex = g_shared.mutex; // the session, the finder and the copies below: the game thread, the main thread and the control command
        std::atomic<bool> &g_on = g_shared.on;
        std::atomic<double> &g_lastLoop = g_shared.lastLoop;   // when one of the game's two loops last served the session
        std::atomic<double> &g_awayUntil = g_shared.awayUntil; // tests (`net away`): until then both loops stand, as on a phone with another app in front
        std::atomic<double> &g_lastFrame = g_shared.lastFrame; // when the game last made a frame: none come in the pause menu and while it loads
        uint32_t &g_modSum = g_shared.modSum; // modSum() as this session began (under g_mutex)
        std::atomic<bool> &g_waiting = g_shared.waiting;
        std::atomic<double> &g_lastGameFrame = g_shared.lastGameFrame; // while it waits
        std::unique_ptr<sa_net::Session> &g_session = g_shared.session;
        struct Condition // how another player really is: the health of their copy here is not theirs (hurtGhost)
        {
            uint32_t ped = 0; // the copy, 0: none
            float health = 0, full = 0, armour = 0;
        };
        std::mutex g_conditionMutex; // held for a moment only: the overlays ask for every person they look at
        Condition g_conditions[sa_net::kMaxPlayers];
        FILE *&g_trace = g_shared.trace; // tests (`net trace FILE`): every frame's g_report (under g_mutex)
        std::string &g_report = g_shared.report; // `net`'s answer: this player and the ghosts, made once a frame
        struct Tag // a name over a head
        {
            bool on = false;
            uint32_t entity = 0; // the person, or the car it sits in
            float at[3] = {}, up = 0, away = 0;
            bool riding = false, foot = false;
        };
        Tag g_tags[sa_net::kMaxPlayers];
        bool g_tagNames = true;

        // game thread only
        std::vector<sa_net::ModEvent> g_pushes; // to send this frame
        double g_answerMs[sa_net::kMaxPlayers] = {}, g_lateMs[sa_net::kMaxPlayers] = {}; // there and back; how far in the past they are shown
        Ghost g_ghosts[sa_net::kMaxPlayers];
        sa_net::things::Budget g_shotsOf[sa_net::kMaxPlayers], g_noticesOf[sa_net::kMaxPlayers]; // a changed game sends any number of them
        Blip g_blips[sa_net::kMaxPlayers];
        PlayerView g_views[sa_net::kMaxPlayers];
        uint32_t g_world = 0; // +1 when a game ends or another is loaded: what is asked for before is not ours any more
        std::atomic<bool> &g_hadPlayer = g_shared.hadPlayer;
        PlayerState &g_lastMe = g_shared.lastMe; // what the others were told last, for the time in the pause menu (under g_mutex)
        bool &g_lastMeGood = g_shared.lastMeGood;
        bool g_triangle = false;
        int32_t g_rideCar = 0;                 // this player sits in this ghost's car
        int g_seatTries = 0, g_seatWanted = -1; // -1: any
        double g_seatAgain = 0, g_outAt = 0, g_letBeAgain = 0;
        unsigned g_calledOff = 0;               // how often letBe has called off the game's own way into another player's car (`net`)
        double g_overfullSince = 0;             // more people say they sit in this car than it has seats
        PlayerState g_told[sa_net::kMaxPlayers]; // the others, as of this frame
        bool g_toldGood[sa_net::kMaxPlayers] = {};
        // Somebody is being put into a seat: the game has been asked and has not done it yet. One at a time for each car. By player, the last one: this player
        struct Seating
        {
            int32_t car = 0;
            double until = 0;
        };
        Seating g_seating[sa_net::kMaxPlayers + 1];
        constexpr int kMe = sa_net::kMaxPlayers;
        double g_leanUntil = 0, g_leanAgain = 0; // it leans out of it with a gun
        bool g_leanAimed = false;                // with the aim button
        bool g_mapOpen = false;                  // the host's "Whole map open"
        uint8_t g_rules = 0;                     // what the host has chosen, as of this frame
        int g_hitBy = -1;                        // who hurt this player last
        double g_hitAt = 0;
        double g_hurtAt = -1e9;                  // the last time this player hurt another one or was hurt by one
        bool g_wasDead = false;
        double g_quietUntil = 0; // this player is just back from the pause menu
        std::atomic<bool> g_missionLock{false}; // ONMISSION is ours (read by startSession on other threads)


        // ---- this player ----
        uint32_t ownPed()
        {
            const uint32_t ped = trainer::playerReady() ? rd32(a::kPlayersPed) : 0;
            return sa_guest::inRam(ped, n::kPedPoolStride) ? ped : 0;
        }
        // which seats of this player's own car the game's people have (a friend from the street, a pedestrian): bit n = passenger seat n + 1
        uint8_t takenSeats(uint32_t car)
        {
            uint8_t taken = 0;
            for (uint32_t k = 0; k < std::min(8u, static_cast<uint32_t>(sa_guest::rd8(car + n::kVehMaxPassengers))); ++k)
                if (const uint32_t who = rd32(car + n::kVehPassengers + 4 * k); who && std::none_of(std::begin(g_ghosts), std::end(g_ghosts), [who](const Ghost &g) { return pedOf(g.ped) == who; }))
                    taken = static_cast<uint8_t>(taken | 1u << k);
            return taken;
        }
        bool localPlayer(PlayerState &s)
        {
            const uint32_t ped = ownPed();
            if (!ped)
                return false;
            s = {};
            s.area = static_cast<uint8_t>(rd32(a::kCurrArea));
            const float health = rdf(ped + n::kPedHealth), armour = rdf(ped + n::kPedArmour);
            if (const int skin = static_cast<int>(sa_guest::rd16(ped + a::kEntModelIndex)); knownPerson(skin))
                s.skin = static_cast<uint16_t>(skin); // a mod's new person: the others may not have it, they see CJ
            s.health = static_cast<uint8_t>(std::fmax(0.0f, std::fmin(255.0f, std::ceil(health))));
            s.armour = static_cast<uint8_t>(std::fmax(0.0f, std::fmin(255.0f, armour)));
            s.fullHealth = static_cast<uint8_t>(std::fmax(0.0f, std::fmin(255.0f, rdf(ped + n::kPedMaxHealth))));
            const uint32_t flags = rd32(ped + n::kPedFlags), slot = static_cast<uint32_t>(sa_guest::rd8(ped + n::kPedWeaponSlot));
            const uint32_t held = ped + n::kPedWeapons + slot * n::kWeaponStride;
            const uint32_t weapon = slot < n::kWeaponSlots ? rd32(held) : 0;
            s.weapon = weapon <= sa_net::kLastWeapon ? static_cast<uint8_t>(weapon) : 0;
            {
                static uint32_t lastAmmo = 0; // a shot: one less than the frame before; shown for a moment, so a State carries it
                static double until = 0;
                const uint32_t ammo = s.weapon ? rd32(held + n::kWeaponAmmo) : 0;
                const double now = sa_clock::nowMsF();
                if (s.weapon && (ammo + 1 == lastAmmo || rd32(held + n::kWeaponState) == n::kWeaponFiring))
                    until = now + 250.0;
                lastAmmo = ammo;
                if (s.weapon && now < until)
                    s.flags |= PlayerState::Firing;
                if (controls::driveByRunning() || (!vehicleOf(ped) && s.weapon >= kFirstGun && s.weapon <= kLastGun && taskOf(ped, a::kUseGunVtbl)))
                    s.flags |= PlayerState::Aiming;
            }
            // the way up takes a moment, and the game says "crouched" until it is done: the others' copy of this player begins with the button
            static double upUntil = 0;
            static bool stick = false;
            const bool stickNow = sa_guest::rd16(a::kPad0 + n::kPadL3) != 0;
            if (stickNow && !stick && flags & n::kPedCrouched)
                upUntil = sa_clock::nowMsF() + 600.0;
            stick = stickNow;
            if (flags & n::kPedCrouched && sa_clock::nowMsF() > upUntil)
                s.flags |= PlayerState::Crouched;
            if (!(health > 0.0f))
                s.flags |= PlayerState::Dead;
            s.heading = facingOf(ped);
            {
                // where it points a weapon: the way the camera looks
                const camview::View v = camview::readView();
                if (v.ok)
                {
                    s.aim[0] = std::atan2(-v.fwd[0], v.fwd[1]);
                    s.aim[1] = std::asin(std::fmax(-1.0f, std::fmin(1.0f, v.fwd[2])));
                }
            }
            uint32_t of = ped;
            if (const uint32_t car = vehicleOf(ped))
            {
                int model = static_cast<int>(sa_guest::rd16(car + a::kEntModelIndex));
                if (model > sa_net::kLastVehicle) // a mod's new car: the others may not have it, they see the disc's car it is made from
                    model = newids::vehicleDonor(model);
                if (!plainVehicle(model))
                    return false; // a train: the others do not see this player meanwhile
                of = car;
                s.flags |= PlayerState::InVehicle;
                s.model = static_cast<uint16_t>(model);
                s.carHealth = static_cast<uint16_t>(std::fmax(0.0f, std::fmin(2000.0f, rdf(car + n::kVehHealth))));
                s.colour[0] = static_cast<uint8_t>(sa_guest::rd8(car + a::kVehColours));
                s.colour[1] = static_cast<uint8_t>(sa_guest::rd8(car + a::kVehColours + 1));
                if (rd32(car + n::kVehDriver) == ped)
                    s.radio = radio::station(), s.taken = takenSeats(car);
                float pos[3];
                readPose(car, pos, s.quat);
                if (g_rideCar && carOf(g_rideCar) == car)
                    for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                        if (g_ghosts[p].body == Body::Car && g_ghosts[p].car == g_rideCar)
                        {
                            s.seat = 1, s.ride = static_cast<uint8_t>(p);
                            for (uint32_t k = 0; k < 8; ++k)
                                if (rd32(car + n::kVehPassengers + 4 * k) == ped)
                                    s.seat = static_cast<uint8_t>(k + 1);
                        }
            }
            else if (!(flags & n::kPedOnGround))
                s.flags |= PlayerState::InAir;
            entityPosition(of, s.pos);
            readVec(of + n::kMoveSpeed, s.vel);
            for (float &v : s.vel)
                v *= kSpeedUnit;
            return true;
        }

        // a passenger seat nobody sits in. The game's command takes a car without one as well (a tank, a bicycle), and crashes when the passenger gets out.
        bool seatFree(uint32_t car)
        {
            const uint32_t seats = car ? std::min(8, sa_guest::rd8(car + n::kVehMaxPassengers)) : 0;
            for (uint32_t k = 0; k < seats; ++k)
                if (!rd32(car + n::kVehPassengers + 4 * k))
                    return true;
            return false;
        }
        // The seats of player `driver`'s car that are taken, as everybody's own game tells it, this player left out. `count`: how many sit there, two can name the same seat for a moment.
        uint8_t saidTaken(int driver, int &count)
        {
            uint8_t taken = g_told[driver].taken;
            count = 0;
            for (int k = 0; k < 8; ++k)
                count += taken >> k & 1;
            for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                if (const PlayerState &s = g_told[p]; g_toldGood[p] && p != driver && s.flags & PlayerState::InVehicle && s.seat && s.ride == driver)
                    taken = static_cast<uint8_t>(taken | 1u << (s.seat - 1)), ++count;
            return taken;
        }
        // the free seat of player `driver`'s car to sit down in (0..7), -1: full. The copies can be a moment behind what the others say: both must agree.
        int freeSeat(int driver, int wanted = -1)
        {
            const uint32_t car = g_ghosts[driver].body == Body::Car ? carOf(g_ghosts[driver].car) : 0;
            const int seats = car ? std::min(8, sa_guest::rd8(car + n::kVehMaxPassengers)) : 0;
            int count = 0, empty = -1;
            const uint8_t taken = saidTaken(driver, count);
            if (count >= seats)
                return -1;
            for (int k = seats - 1; k >= 0; --k)
                if (!rd32(car + n::kVehPassengers + 4u * static_cast<uint32_t>(k)))
                    if (empty < 0 || k == wanted || (empty != wanted && !(taken >> k & 1)))
                        empty = k;
            return empty;
        }
        bool seatingAnother(int who, int32_t car)
        {
            for (int p = 0; p <= kMe; ++p)
                if (p != who && g_seating[p].car == car && sa_clock::nowMsF() < g_seating[p].until)
                    return true;
            return false;
        }
        void tellFull()
        {
            netLog("the car is full");
            trainer::showToast(ui::gametext::trs("This car is full"));
        }
        int placeIn(uint32_t car, int seat) // the command's number of the player's own place (1..8) when it is free, else -1: any
        {
            return seat >= 1 && seat <= sa_guest::rd8(car + n::kVehMaxPassengers) && !rd32(car + n::kVehPassengers + 4u * static_cast<uint32_t>(seat - 1)) ? seat - 1 : -1;
        }

        // ---- the others ----
        // one step of making ghost `p`: `next` runs with the answer, unless the world was left meanwhile. An error ends the attempt.
        void makeStep(int p, uint16_t op, std::vector<Arg> args, std::function<void(Ghost &, const script::Result &)> next)
        {
            const uint32_t world = g_world;
            g_ghosts[p].busy = true; // before the call: a refused one answers at once
            const bool queued = script::call(op, std::move(args), [p, op, world, next](const script::Result &r) {
                if (world != g_world)
                    return;
                g_ghosts[p].busy = false;
                if (!r.ok)
                    return netLog(fmt<256>("player %d: command %04X: %s", p, op, r.error.c_str()));
                next(g_ghosts[p], r);
            });
            if (!queued)
                g_ghosts[p].busy = false;
        }

        // this player out of the car it rides in, onto the street beside it
        void getOut()
        {
            const uint32_t ped = ownPed(), car = carOf(g_rideCar);
            if (ped && car && vehicleOf(ped) == car)
                putBeside(ped, car);
            g_rideCar = 0;
        }

        // takes the ghost out of the world; it is still there afterwards when that has to wait for the next frame
        void removeGhost(Ghost &g)
        {
            if (g.body == Body::Car && g.car)
            {
                // this player is just being put into it (takeSeat): the game does that after this, and a deleted car takes whoever sits in it along
                static const bool waits = sa_env::defaultOn("SA_NET_SEAT_FIRST"); // 0: as before
                if (const uint32_t ped = ownPed(); waits && ped && !vehicleOf(ped) && g_seating[kMe].car == g.car && sa_clock::nowMsF() < g_seating[kMe].until)
                    return;
                if (const uint32_t ped = ownPed(), in = ped ? vehicleOf(ped) : 0; g.car == g_rideCar || (in && in == carOf(g.car)))
                    g_rideCar = g.car, getOut();
                for (Ghost &o : g_ghosts) // whoever rides in it goes first
                    if (o.body == Body::Ride && o.car == g.car)
                        removeGhost(o);
            }
            if (pedOf(g.ped) && !tryRun(kDeleteChar, {i(g.ped)})) // the command list is full: a person nobody knows of any more would stay for good
                return;
            if (g.body != Body::Ride && carOf(g.car) && !tryRun(kDeleteCar, {i(g.car)}))
                return;
            g = {};
        }

        int skinOf(const PlayerState &s) { return knownPerson(s.skin) ? s.skin : 0; }
        // What a hit costs is measured on this copy (hurtGhost), so every skin has CJ's line of pedstats.dat: with its own one a bullet cost 2.5
        // times as much (a gang member) and up to 7.5 times (an old woman)
        void keepStats(int32_t ped)
        {
            if (const uint32_t at = trainer::skinKeepsStats() ? pedOf(ped) : 0, stats = rd32(n::kStatsPtr); at && stats)
                sa_guest::wr32(at + n::kPedStats, stats), wrf(at + n::kPedTurnRate, rdf(stats + n::kStatsTurnRate));
        }
        // Else it runs on the spot, away from shots and fire, or ducks and shoots back. The game's function that changes a person's model, which
        // dressing calls, gives the ordinary behaviour back, as it does the stats: a copy that had ducked stayed down, and bullets went over it
        void keepCalm(int32_t ped) { run(kBehaviour, {i(ped), i(kReactsToNothing)}); }
        // CJ's clothes, hair and build of this player instead of our own CJ's; nothing to do: at once
        void dressGhost(int p, Ghost &g, double now)
        {
            if (look::lookWanted(p, now) == g.wears || now < g.dressAgain)
                return;
            g.dressAgain = now + 500.0, g.busy = true;
            const bool queued = look::dress(p, g.ped, [p, world = g_world, ped = g.ped](uint32_t wears) {
                Ghost &g2 = g_ghosts[p];
                if (world != g_world || g2.ped != ped)
                    return;
                g2.busy = false;
                if (wears == ~0u)
                    return;
                g2.wears = wears, g2.dressAgain = 0, keepStats(ped);
                static const bool calm = sa_env::defaultOn("SA_NET_CALM"); // 0: as before
                if (calm)
                    keepCalm(ped);
            });
            if (!queued)
                g.busy = false;
        }
        void made(int p, Ghost &g, int32_t ped, Body body, int skin)
        {
            g.ped = ped;
            g.body = body;
            g.skin = skin;
            // nothing here may hurt or move it: its health, its car and its ways are its own game's business
            run(kCharProofs, {i(ped), i(1), i(1), i(1), i(1), i(1)});
            keepCalm(ped);
            run(kAccuracy, {i(ped), i(100)}); // its bullets end where the player's did
            keepStats(ped);
            if (skin == 0)
                dressGhost(p, g, sa_clock::nowMsF());
            modelUsed(skin);
        }
        void makeGhost(int p, Ghost &g, const PlayerState &s, int32_t rideIn, double now)
        {
            const bool car = s.flags & PlayerState::InVehicle;
            if (g.busy || now < g.nextTry || s.flags & PlayerState::Dead || (car && !plainVehicle(s.model)) || (rideIn && !seatFree(carOf(rideIn))))
                return;
            const int body = skinOf(s);
            if (body == 0 && look::coming(p, now))
                return;
            g.nextTry = now + 100.0;
            if (!askForModel(body) || (car && !rideIn && !askForModel(s.model)))
                return;
            // "is it loaded" is the command's condition; not yet: the next try asks again
            makeStep(p, kModelLoaded, {i(body)}, [p, s, car, body, rideIn](Ghost &, const script::Result &r) {
                if (r.cond != 1)
                    return;
                if (rideIn)
                {
                    const uint32_t to = carOf(rideIn);
                    if (!seatFree(to) || seatingAnother(p, rideIn)) // since the frame that began this; the next try looks again
                        return;
                    g_seating[p] = {rideIn, sa_clock::nowMsF() + 700.0};
                    return makeStep(p, kCreatePassenger, {i(rideIn), i(kPedTypeCivilian), i(body), i(placeIn(to, s.seat)), Arg::out()}, [p, body, rideIn](Ghost &g2, const script::Result &r2) {
                        g_seating[p] = {};
                        made(p, g2, r2.out[0].asInt(), Body::Ride, body);
                        g2.car = rideIn, g2.satAt = sa_clock::nowMsF();
                    });
                }
                if (!car)
                    return makeStep(p, kCreateChar, {i(kPedTypeCivilian), i(body), f(s.pos[0]), f(s.pos[1]), f(s.pos[2]), Arg::out()},
                                    [p, body](Ghost &g2, const script::Result &r2) { made(p, g2, r2.out[0].asInt(), Body::Foot, body); });
                makeStep(p, kModelLoaded, {i(s.model)}, [p, s, body](Ghost &, const script::Result &r2) {
                    if (r2.cond != 1)
                        return;
                    makeStep(p, kCreateCar, {i(s.model), f(s.pos[0]), f(s.pos[1]), f(s.pos[2]), Arg::out()}, [p, s, body](Ghost &g3, const script::Result &r3) {
                        g3.car = r3.out[0].asInt();
                        g3.model = s.model;
                        g3.colour[0] = s.colour[0], g3.colour[1] = s.colour[1];
                        run(kCarProofs, {i(g3.car), i(1), i(1), i(1), i(1), i(1)});
                        run(kLockDoors, {i(g3.car), i(2)});
                        run(kCarColour, {i(g3.car), paintOf(s.colour[0]), paintOf(s.colour[1])});
                        modelUsed(s.model);
                        makeStep(p, kCreateCharInCar, {i(g3.car), i(kPedTypeCivilian), i(body), Arg::out()},
                             [p, body](Ghost &g4, const script::Result &r4) { made(p, g4, r4.out[0].asInt(), Body::Car, body); });
                    });
                });
            });
        }

        // the walk, run, sprint, stand or jump that fits how the player moves: only for the looks, the position is written anyway
        void animateGhost(Ghost &g, const PlayerState &s, double now)
        {
            const bool air = s.flags & PlayerState::InAir;
            if (air && !g.inAir && s.vel[2] > 1.0f)
            {
                run(kJump, {i(g.ped), i(1)});
                g.gait.now = -1; // whatever comes after the landing is a new task
                g.gait.until = now + 500.0;
            }
            g.inAir = air;
            if (!air && (g.gait.now >= 0 || now >= g.gait.until))
                g.gait.fit(g.ped, s.pos, s.vel, now);
        }

        // Down and up with its player; again when the game has ended it by itself, as the gun tasks and their end do
        void crouchGhost(Ghost &g, uint32_t ped, const PlayerState &s, double now)
        {
            static const bool keeps = sa_env::defaultOn("SA_NET_CROUCH"); // 0: only when its player's news change, as before
            const uint32_t flags = rd32(ped + n::kPedFlags);
            const bool low = s.flags & PlayerState::Crouched, isLow = flags & n::kPedCrouched;
            const bool can = keeps && now >= g.crouchAgain && flags & n::kPedOnGround && !(flags & n::kPedInVehicle) && !(s.flags & PlayerState::InAir);
            if (low == g.crouched && (low == isLow || !can))
                return;
            if (keeps && low && g.aims) // to begin to crouch with the gun up ends both a moment later; the other way round both last
            {
                run(kClearTasks, {i(g.ped)});
                g.aims = false, g.aimNext = g.nextShot = now + 150.0;
            }
            g.crouched = low, g.crouchAgain = now + (low ? 300.0 : 700.0);
            run(kCrouch, {i(g.ped), i(low)});
        }

        void holdWeapon(int p, Ghost &g, const PlayerState &s, double now)
        {
            const int model = trainer::modelOfWeapon(s.weapon); // 0: fist, and the few that are not held
            const uint8_t want = model ? s.weapon : 0;
            if (g.busy)
                return;
            if (want == g.weapon)
            {
                // back in its seat the game can leave it with empty hands: its next shots would be nobody's
                const uint32_t ped = pedOf(g.ped), slot = static_cast<uint32_t>(sa_guest::rd8(ped + n::kPedWeaponSlot));
                const uint32_t has = slot < n::kWeaponSlots ? rd32(ped + n::kPedWeapons + slot * n::kWeaponStride) : 0;
                if (want && has != want && now >= g.armAgain)
                    g.armAgain = now + 250.0, run(kSetWeapon, {i(g.ped), i(want)});
                return;
            }
            if (!want)
            {
                g.weapon = 0;
                return run(kSetWeapon, {i(g.ped), i(0)});
            }
            if (!(g.weaponWanted == want && g_modelsWanted.has(model) ? g_modelsWanted.want(model) : askForModel(model)))
                return;
            g.weaponWanted = want;
            makeStep(p, kModelLoaded, {i(model)}, [want, model](Ghost &g2, const script::Result &r) {
                if (r.cond != 1)
                    return;
                g2.weapon = want;
                run(kGiveWeapon, {i(g2.ped), i(want), i(30000)});
                run(kSetWeapon, {i(g2.ped), i(want)});
                modelUsed(model);
            });
        }

        // Hidden: said in every frame, the game shows a person again by itself soon after (seen: within a second).
        void showGhost(Ghost &g, bool shown)
        {
            if (const uint32_t ped = pedOf(g.ped); ped && (!shown || g.unseen))
                setEntityFlag(ped, n::kEntVisible, shown);
            g.unseen = !shown;
        }

        // A door, a hospital and a save put every player at the same spot. Inside each other neither could move: this picture is thin until they are apart.
        void letOut(Ghost &g, const PlayerState &s)
        {
            const uint32_t me = ownPed();
            if (!me)
                return;
            float at[3];
            entityPosition(me, at);
            const float apart = std::fabs(s.pos[2] - at[2]) < 1.5f ? std::hypot(s.pos[0] - at[0], s.pos[1] - at[1]) : kBodiesApart;
            if (const bool thin = g.through || apart < (g.thin ? kBodiesApart : kBodiesMeet); thin != g.thin)
                g.thin = thin, run(kCharCollision, {i(g.ped), i(!thin)});
            // Two players who begin together make their CJ at the same spot: one's clothes flickered through the other's. 0: as before
            static const bool alone = sa_env::defaultOn("SA_NET_CREATE_ALONE");
            showGhost(g, !(alone && create::creating() && apart < (g.unseen ? kBodiesApart : kBodiesMeet)));
        }

        // where a person aims, a little way off
        void aimPoint(uint32_t ped, const PlayerState &s, float point[3])
        {
            float at[3];
            entityPosition(ped, at);
            const float flat = std::cos(s.aim[1]) * kAimAhead;
            point[0] = at[0] - std::sin(s.aim[0]) * flat, point[1] = at[1] + std::cos(s.aim[0]) * flat, point[2] = at[2] + 0.6f + std::sin(s.aim[1]) * kAimAhead;
        }
        // The shots are seen and heard here, whom they hit is for the shooter's own game to say (sa_net_shots.h).
        void shootGhost(Ghost &g, const PlayerState &s, Body body, double now)
        {
            const bool gun = g.weapon >= kFirstGun && g.weapon <= kLastGun, fires = gun && s.flags & PlayerState::Firing;
            const uint32_t ped = pedOf(g.ped);
            float point[3];
            aimPoint(ped, s, point);
            if (body == Body::Foot)
            {
                const bool turned = std::fabs(sa_net::Interpolator::wrapAngle(s.aim[0] - g.shotAt[0])) + std::fabs(s.aim[1] - g.shotAt[1]) > 0.3f;
                if (!fires && g.aims && !(gun && s.flags & PlayerState::Aiming))
                {
                    g.aims = false, g.gait.now = -1, g.gait.until = 0, g.crouchAgain = 0;
                    return run(kClearTasks, {i(g.ped)}); // that ends its crouching too
                }
                if (!fires && gun && s.flags & PlayerState::Aiming && now >= g.aimNext && (turned || !g.aims || now >= g.aimAgain))
                {
                    g.aims = true, g.aimAgain = now + 1000.0, g.aimNext = now + 100.0;
                    g.shotAt[0] = s.aim[0], g.shotAt[1] = s.aim[1];
                    run(kAimAt, {i(g.ped), f(point[0]), f(point[1]), f(point[2]), i(1500)});
                    g.gait.now = -1, g.gait.until = now + 1200.0;
                }
                if (!fires || now < g.nextShot || (g.leaning && !turned)) // the task goes on shooting by itself
                    return;
                g.aims = true;
                g.nextShot = now + 500.0;
                g.shotAt[0] = s.aim[0], g.shotAt[1] = s.aim[1];
                run(kShootAt, {i(g.ped), f(point[0]), f(point[1]), f(point[2]), i(700)});
                g.gait.now = -1, g.gait.until = now + 800.0;
                return;
            }
            // out of a car: one task for as long as the player leans out, its aim follows every frame
            const bool out = s.flags & PlayerState::Aiming;
            if (gun && (out || (fires && !g.aims)))
                g.firedAt = now, g.aims = g.aims || out;
            else if (g.leaning && now - g.firedAt > (g.aims ? 50.0 : 300.0)) // "leans out" ends with the player's own; shots alone have gaps
            {
                g.leaning = g.aims = false;
                return run(kClearTasks, {i(g.ped)});
            }
            else if (!g.leaning)
                return;
            if (const uint32_t task = taskOf(ped, a::kDriveByVtbl))
            {
                writeVec(task + n::kDriveByPoint, point);
                if (!fires) // aims only
                    sa_guest::wr16(task + n::kDriveByPause, 400), sa_guest::wr8(task + n::kDriveByBurst, 0);
                else if (sa_guest::rd16s(task + n::kDriveByPause) > 250) // longer than the game's own between two bursts
                    sa_guest::wr16(task + n::kDriveByPause, 0);
            }
            else if (now >= g.nextShot)
            {
                g.nextShot = now + 900.0; // it begins with the game's next frames
                g.leaning = true;
                run(kDriveBy, {i(g.ped), i(-1), i(-1), f(point[0]), f(point[1]), f(point[2]), f(300.0f), i(8), i(body == Body::Ride), i(100)});
            }
        }

        // for playerCondition(), once a frame
        void noteConditions(const bool (&seen)[sa_net::kMaxPlayers], const PlayerState (&others)[sa_net::kMaxPlayers])
        {
            std::lock_guard<std::mutex> lock(g_conditionMutex);
            for (int p = 0; p < sa_net::kMaxPlayers; ++p)
            {
                const PlayerState &s = others[p];
                g_conditions[p] = {seen[p] ? pedOf(g_ghosts[p].ped) : 0, s.flags & PlayerState::Dead ? 0.0f : static_cast<float>(s.health),
                                   s.fullHealth ? static_cast<float>(s.fullHealth) : fight::kFullHealth, static_cast<float>(s.armour)};
            }
        }

        // the marker over a locked target: green to red by its health, which for another player is not their copy's
        PS2Runtime::RecompiledFunction g_markTarget = nullptr;
        PS2_GUEST_CC void markTargetHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            float health = 0, full = 0, armour = 0;
            if (const uint32_t by = GPR_U32(ctx, 17); GPR_U32(ctx, 31) == n::kMarkedByPlayer && sa_guest::inRam(by, n::kPedPoolStride) && playerCondition(rd32(by + n::kPedLockTarget), health, full, armour))
            {
                const float left = std::clamp(health / full, 0.0f, 1.0f);
                SET_GPR_U32(ctx, 6, health > 0.0f ? static_cast<uint32_t>(255.0f * (1.0f - left)) : 0u); // black: dead, as the game has it
                SET_GPR_U32(ctx, 7, static_cast<uint32_t>(255.0f * left));
            }
            g_markTarget(rdram, ctx, runtime);
        }

        // ---- players who hurt each other ----
        // Who shoots, hits or runs over a friend's copy does it in this game: the copy stands open to it and gets back its health every frame;
        // what was missing is told to the friend's own game, which decides what it costs (takeHit). Only what this player did counts: the
        // game itself is asked who it was, so this world's traffic, police and falls hurt nobody else.
        constexpr float kOpenHealth = 1000.0f; // more than any one hit takes: the copy must not die before its player does
        struct Blows // tests (`net trace`): how far a hit came. Here: the copy lost health, the game was asked, it was this player, it was sent; from there: heard, refused and why
        {
            uint32_t low = 0, asked = 0, mine = 0, sent = 0, heard = 0, refused = 0, why = 0;
        };
        Blows g_blows[sa_net::kMaxPlayers];
        void askWhoDidIt(int p, int part)
        {
            Ghost &g = g_ghosts[p];
            const int32_t me = scriptHandleOf(a::kPedPoolPtr, n::kPedPoolStride, ownPed()), it = part ? g.car : g.ped;
            if (g.asking[part] || !me)
                return;
            const uint32_t world = g_world, amount = static_cast<uint32_t>(std::lround(std::fmin(g.lost[part], static_cast<float>(crowd::kCarGone))));
            g.lost[part] = 0, g.asking[part] = true;
            ++g_blows[p].asked;
            if (!script::call(part ? kCarHurtBy : kCharHurtBy, {i(it), i(me)}, [p, part, it, amount, world](const script::Result &r) {
                    if (world != g_world)
                        return;
                    g_ghosts[p].asking[part] = false;
                    if (!r.ok)
                        return netLog(fmt<256>("who hurt player %d: %s", p, r.error.c_str()));
                    if (r.cond != 1)
                        return;
                    ++g_blows[p].mine;
                    run(part ? kCarHurtForget : kCharHurtForget, {i(it)});
                    fight::attacked(); // also with fists
                    g_hurtAt = sa_clock::nowMsF();
                    sa_net::ModEvent e;
                    e.to = static_cast<uint8_t>(p), e.id = crowd::kEventHit, e.count = 2, e.whole = 3;
                    e.value[part] = amount;
                    std::lock_guard<std::mutex> lock(g_mutex);
                    if (g_session && g_session->sendEvent(e))
                        ++g_blows[p].sent;
                }))
                g.asking[part] = false;
        }
        // before its health is written again; false: it lies dead here although its player lives, nothing is written meanwhile
        bool hurtGhost(int p, Ghost &g, Body body, uint32_t ped, uint32_t car, double now)
        {
            const bool open = (fight::fighting() ? fight::against(p) && !fight::shielded(p) : (g_rules & sa_net::PlayersHurt) != 0) && !g.through;
            if (g.open != open)
            {
                const int safe = open ? 0 : 1;
                g.open = open;
                g.wrote[0] = g.wrote[1] = g.lost[0] = g.lost[1] = 0;
                run(kCharProofs, {i(g.ped), i(safe), i(safe), i(safe), i(safe), i(safe)}); // bullets, fire, explosions, collisions, blows
                run(kHeadShots, {i(g.ped), i(safe)}); // off: a head shot would kill the copy at once
                if (body == Body::Car) // never collisions: its place is written every frame, so every touch looks like a crash
                    run(kCarProofs, {i(g.car), i(safe), i(safe), i(safe), i(1), i(safe)});
            }
            if (!open)
                return true;
            const uint32_t healthAt[2] = {ped + n::kPedHealth, body == Body::Car ? car + n::kVehHealth : 0};
            for (int part = 0; part < 2; ++part)
                if (healthAt[part] && g.wrote[part] > 0)
                {
                    const float health = std::fmax(0.0f, rdf(healthAt[part]));
                    if (health < g.wrote[part] - 0.5f)
                    {
                        ++g_blows[p].low;
                        g.lost[part] = part && health <= 0.0f ? static_cast<float>(crowd::kCarGone) : g.lost[part] + g.wrote[part] - health;
                        g.gait.now = -1, g.gait.until = now + 400.0; // the game's own flinch or fall, then a new walking task
                    }
                }
            if (now >= g.nextHit && (g.lost[0] >= 1.0f || g.lost[1] >= 1.0f))
            {
                g.nextHit = now + 100.0;
                for (int part = 0; part < 2; ++part)
                    if (g.lost[part] >= 1.0f)
                        askWhoDidIt(p, part);
            }
            if (healthAt[1] && g.wrote[1] > 0 && rdf(healthAt[1]) <= 0.0f)
                g.wreck = true; // it has blown up here: its player's game hears of it and says the same
            if (g.wrote[0] > 0 && rdf(healthAt[0]) <= 0.0f)
            {
                if (!g.downAt)
                    g.downAt = now;
                else if (now - g.downAt > 2000.0)
                    removeGhost(g); // its player lives: a new one
                return false;
            }
            g.downAt = 0;
            return !g.wreck;
        }
        bool mayHurtMe(int p) { return (fight::fighting() ? fight::against(p) : (g_rules & sa_net::PlayersHurt) != 0) && !g_ghosts[p].through; }
        // another player's game says it hit this player
        void takeHit(const sa_net::ModEvent &e, const PlayerState &me, const PlayerState &from, double now)
        {
            const uint32_t ped = ownPed();
            Blows &count = g_blows[e.from];
            const auto refuse = [&count](uint32_t why) { ++count.refused, count.why = why; };
            ++count.heard;
            const bool late = keeping::isLate(e, now); // it came during this player's pause: only that the car blew up still counts, and where the other one is by now does not
            const bool fights = fight::fighting(); // then only with those who fight too, and whatever the host's rule says
            if (!mayHurtMe(e.from) || !ped || e.count != 2 || e.whole != 3 || !(rdf(ped + n::kPedHealth) > 0.0f) || (late && !keeping::saysBlownUp(e)))
                return refuse(1);
            if (!late && (from.area != me.area || std::hypot(from.pos[0] - me.pos[0], from.pos[1] - me.pos[1], from.pos[2] - me.pos[2]) > 300.0f))
                return refuse(2);
            const uint32_t body = std::min(e.value[0], 1000u), metal = std::min(e.value[1], crowd::kCarGone);
            if (late)
            {
                if (const uint32_t car = me.seat || (!fights && (sa_guest::rd8(ped + a::kPhysProofs) & a::kPhysProofsAll) == a::kPhysProofsAll) ? 0 : vehicleOf(ped))
                    boom::wreckQuietly(scriptHandleOf(a::kVehPoolPtr, a::kVehPoolStride, car), now);
                return;
            }
            if (fights && !fight::countHit(e.from, metal >= crowd::kCarGone ? 1000u : body, now) && !metal) // the fight keeps the health itself
                return refuse(3);
            if (!fights && (sa_guest::rd8(ped + a::kPhysProofs) & a::kPhysProofsAll) == a::kPhysProofsAll) // god mode, or the game protects the player now
                return refuse(4);
            g_hitBy = e.from, g_hitAt = g_hurtAt = now;
            if (body && !fights)
                run(kDamageChar, {i(scriptHandleOf(a::kPedPoolPtr, n::kPedPoolStride, ped)), i(static_cast<int32_t>(body)), i(1)}); // 1: the armour first
            const uint32_t car = metal ? vehicleOf(ped) : 0;
            if (!car || me.seat) // a passenger's car is the driver's business
                return;
            if (metal >= crowd::kCarGone)
                run(kExplodeCar, {i(scriptHandleOf(a::kVehPoolPtr, a::kVehPoolStride, car))});
            else // below 250 the game sets it on fire by itself
                wrf(car + n::kVehHealth, std::fmax(1.0f, rdf(car + n::kVehHealth) - static_cast<float>(metal)));
        }
        // another player drove into this one's car
        void takePush(const sa_net::ModEvent &e, const PlayerState &me, double now)
        {
            const uint32_t ped = ownPed(), car = ped && !me.seat ? vehicleOf(ped) : 0;
            Ghost &g = g_ghosts[e.from];
            touch::Push push;
            if (car && g.body != Body::None && !g.through && std::hypot(g.drawn[0] - me.pos[0], g.drawn[1] - me.pos[1]) < 60.0f && touch::readPush(e, push) && touch::give(car, push, true, now))
                g.passing.until = now + crowd::kPassMs;
        }
        // tells everybody when a hit was the last one
        void tellDeath(bool dead, double now)
        {
            if (dead && !g_wasDead && g_hitBy >= 0 && now - g_hitAt < 8000.0)
            {
                sa_net::ModEvent e;
                e.id = crowd::kEventKilled, e.count = 1, e.whole = 1, e.value[0] = static_cast<uint32_t>(g_hitBy);
                std::lock_guard<std::mutex> lock(g_mutex);
                g_session->sendEvent(e);
                trainer::showToast(ui::gametext::trf("{0} got you", {playerName(g_hitBy)}));
            }
            if (dead)
                g_hitBy = -1;
            g_wasDead = dead;
        }

        // the car of player `p` as this game has it: this player's own, or a ghost's; 0: not (yet) here
        int32_t carOfPlayer(int p, int own)
        {
            if (p != own)
                return g_ghosts[p].body == Body::Car && carOf(g_ghosts[p].car) ? g_ghosts[p].car : 0;
            const uint32_t ped = ownPed(), car = ped && !g_rideCar ? vehicleOf(ped) : 0;
            return scriptHandleOf(a::kVehPoolPtr, a::kVehPoolStride, car);
        }

        // what a satchel sticks to: a player's car or body, or a car or person of the streets
        const boom::Names &stuckNames()
        {
            using sa_net::things::Stuck;
            using sa_net::things::Thing;
            static const auto body = [](int p) { return p == g_session->id() ? ownPed() : pedOf(g_ghosts[p].ped); };
            static const auto car = [](int p) {
                if (p != g_session->id())
                    return g_ghosts[p].body == Body::Car ? carOf(g_ghosts[p].car) : 0u;
                const uint32_t ped = ownPed();
                return ped && !g_rideCar ? vehicleOf(ped) : 0u;
            };
            static const boom::Names names{
                [](uint32_t entity, Thing &t) {
                    if (!g_session || g_session->id() < 0)
                        return false;
                    for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                        for (const Stuck on : {Stuck::PlayersCar, Stuck::Player})
                            if (entity == (on == Stuck::Player ? body(p) : car(p)))
                                return t.what = static_cast<uint32_t>(on), t.which = static_cast<uint32_t>(p) << 16, true;
                    t.what = static_cast<uint32_t>(Stuck::Crowd);
                    return crowd::sharedName(entity, g_session->id(), t.which);
                },
                [](const Thing &t) {
                    const int p = static_cast<int>(t.which >> 16);
                    if (!g_session || g_session->id() < 0 || p >= sa_net::kMaxPlayers)
                        return 0u;
                    return t.what == static_cast<uint32_t>(Stuck::Player) ? body(p) : t.what == static_cast<uint32_t>(Stuck::PlayersCar) ? car(p) : crowd::entityNamed(t.which, g_session->id());
                }};
            return names;
        }

        // its own seat was not free when it was put into this car, and is now
        bool wrongSeat(uint32_t car, uint32_t ped, int seat)
        {
            return car && placeIn(car, seat) >= 0 && rd32(car + n::kVehPassengers + 4u * static_cast<uint32_t>(seat - 1)) != ped;
        }

        // one remote player, one frame; `s` null: not here
        void update(int p, const PlayerState *s, const PlayerState &me, int own, double now)
        {
            Ghost &g = g_ghosts[p];
            if (g.busy) // being made: it is looked at again when the game has answered
                return;
            const float away = s ? std::hypot(s->pos[0] - me.pos[0], s->pos[1] - me.pos[1], s->pos[2] - me.pos[2]) : 0.0f;
            const bool rides = s && s->flags & PlayerState::InVehicle && s->seat > 0;
            const int32_t rideIn = rides ? carOfPlayer(s->ride, own) : 0;
            const Body want = !s || s->flags & PlayerState::Through || s->area != me.area || away > (g.body == Body::None ? kShowWithin : kHideBeyond) || (rides && !rideIn) ? Body::None
                              : rides                                                                                                    ? Body::Ride
                              : s->flags & PlayerState::InVehicle                                                                        ? Body::Car
                                                                                                                                         : Body::Foot;
            const uint32_t ped = pedOf(g.ped), car = carOf(g.car);
            const bool burnt = want == Body::Car && s->carHealth == 0;
            if (g.wreck && !burnt && g.body == Body::Car && want == Body::Car && car && g.model == s->model)
            {
                // blown up by this player a moment ago: the driver's game has not said so yet
                if (!g.downAt)
                    g.downAt = now;
                if (now - g.downAt < 2000.0)
                    return;
            }
            if (g.wreck && burnt && car && g.model == s->model)
                return; // it lies where it blew up until its driver is somewhere else
            const bool right = g.body == want && (want == Body::None || ped) && (want != Body::Car || (car && g.model == s->model)) && (want != Body::Ride || g.car == rideIn) && (want == Body::None || g.skin == skinOf(*s)) &&
                               (want != Body::Ride || now - g.satAt < 2000.0 || !wrongSeat(car, ped, s->seat));
            if (!right || g.wreck || (g.dead && s && !(s->flags & PlayerState::Dead)))
            {
                removeGhost(g);
                if (g.body != Body::None) // not yet
                    return;
            }
            if (want == Body::None)
                return;
            if (g.body == Body::None)
                return burnt ? void() : makeGhost(p, g, *s, rideIn, now);
            const bool person = want != Body::Car;
            if (watch::ghosting())
                g.through = true;
            else if (g.through && (want == Body::Ride || !touch::inMe(person ? ped : car, person)))
                g.through = false;
            if (burnt && g.through) // an explosion would hurt this player, a ghost
                return removeGhost(g);
            if (burnt && !g.wreck) // whoever rides along gets it as well
            {
                g.wreck = true;
                if (boom::tooMany(p, now))
                    return removeGhost(g);
                if (const bool quiet = now < g_quietUntil; quiet || (crowd::guards() && !mayHurtMe(p)))
                {
                    if (g_rideCar == g.car)
                        g_rideCar = 0;
                    return quiet ? boom::wreckQuietly(g.car, now) : boom::blowUpHarmlessly(g.car, now);
                }
                run(kCarProofs, {i(g.car), i(0), i(0), i(0), i(0), i(0)});
                return run(kExplodeCar, {i(g.car)});
            }
            if (s->flags & PlayerState::Dead)
            {
                if (!g.dead)
                    killPerson(g.ped);
                g.dead = true;
                return; // the game's own fall
            }
            if (g.skin == 0)
                dressGhost(p, g, now);
            if (g.busy)
                return;
            entityPosition(want == Body::Foot ? ped : car, g.drawn);
            if (!hurtGhost(p, g, want, ped, car, now))
                return;
            g.wrote[0] = g.open ? kOpenHealth : std::fmax(1.0f, s->health);
            wrf(ped + n::kPedHealth, g.wrote[0]);
            wrf(ped + n::kPedArmour, g.open ? 0.0f : s->armour);
            holdWeapon(p, g, *s, now);
            shootGhost(g, *s, want, now);
            if (want != Body::Foot)
                showGhost(g, true);
            if (want == Body::Ride)
                return;
            if (want == Body::Car)
            {
                PlayerState to = *s;
                touch::Push push;
                bool told = false;
                touch::noteGhost(car, now);
                if (!touch::guide(g.soft, car, to, now, g_answerMs[p] + g_lateMs[p] + sa_net::Session::kStateEveryMs + 50.0, false, push, told))
                    placeCar(car, to.pos, to.vel, to.quat), touch::wasPlaced(g.soft, car);
                if (told && !g.through)
                    g_pushes.push_back(touch::message(static_cast<uint8_t>(p), crowd::kPlayersCar, push));
                touch::pass(g.passing, car, now, g.through);
                g.wrote[1] = std::fmax(kCarHealthFloor, s->carHealth);
                wrf(car + n::kVehHealth, g.wrote[1]);
                if (g.colour[0] != s->colour[0] || g.colour[1] != s->colour[1])
                {
                    g.colour[0] = s->colour[0], g.colour[1] = s->colour[1];
                    run(kCarColour, {i(g.car), paintOf(s->colour[0]), paintOf(s->colour[1])});
                }
                return;
            }
            PlayerState to = *s;
            touch::Push push;
            bool told = false;
            if (touch::guide(g.soft, ped, to, now, 0.0, true, push, told)) // run over here: the game's own fall first
                return;
            turnPerson(ped, s->heading);
            placeEntity(ped, to.pos, to.vel), touch::wasPlaced(g.soft, ped);
            letOut(g, *s);
            if (std::hypot(s->vel[0], s->vel[1]) > 0.5f)
                g.facing = s->heading;
            else if (std::fabs(sa_net::Interpolator::wrapAngle(s->heading - g.facing)) > 0.03f && now >= g.turnAgain)
            {
                g.facing = s->heading, g.turnAgain = now + 80.0;
                run(kSetHeading, {i(g.ped), f(s->heading * 180.0f / sa_net::kPi)});
            }
            crouchGhost(g, ped, *s, now);
            animateGhost(g, *s, now);
            if (g.aims && !(s->flags & (PlayerState::Crouched | PlayerState::InAir)))
            {
                float point[3];
                aimPoint(ped, *s, point);
                legs::stepWithGun(p, ped, s->vel, s->heading, point, g.stride);
            }
            else
                legs::gunDown(ped, g.stride);
        }

        // ---- riding along ----
        // whose car it is; -1: nobody's any more
        int driverOf(int32_t car)
        {
            for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                if (car && g_ghosts[p].body == Body::Car && g_ghosts[p].car == car)
                    return p;
            return -1;
        }
        // into the nearest other player's car as a passenger; "" or why not
        std::string getIn(int seat = -1)
        {
            const uint32_t ped = ownPed();
            if (!ped || vehicleOf(ped))
                return "not on foot";
            float at[3], best = kRideWithin;
            entityPosition(ped, at);
            int32_t to = 0;
            for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                if (const Ghost &g = g_ghosts[p]; g.body == Body::Car && !g.busy && !g.wreck && !g.through && freeSeat(p) >= 0)
                {
                    const uint32_t car = carOf(g.car);
                    float c[3];
                    entityPosition(car, c);
                    const float d = std::hypot(c[0] - at[0], c[1] - at[1], c[2] - at[2]);
                    if (d < best)
                        best = d, to = g.car;
                }
            if (!to)
                return "no player's car with a free seat is near";
            g_rideCar = to;
            g_seatTries = 6, g_seatAgain = 0, g_seatWanted = seat;
            return {};
        }
        // The button also starts the game's own way to a door, which can undo the seat: again until it holds
        void takeSeat(double now)
        {
            const uint32_t ped = ownPed();
            if (!g_seatTries || !g_rideCar || !ped || now < g_seatAgain || g_triangle) // still held, it would open the door again
                return;
            if (vehicleOf(ped))
            {
                g_seatTries = 0, g_seating[kMe] = {};
                return;
            }
            if (seatingAnother(kMe, g_rideCar))
                return;
            const int driver = driverOf(g_rideCar), seat = driver < 0 ? -1 : freeSeat(driver, g_seatWanted);
            if (seat < 0) // somebody else was faster, or the car is gone
            {
                g_rideCar = 0, g_seatTries = 0;
                return driver < 0 ? void() : tellFull();
            }
            const int32_t me = scriptHandleOf(a::kPedPoolPtr, n::kPedPoolStride, ped);
            g_seatAgain = now + 350.0;
            if (--g_seatTries == 0)
            {
                g_rideCar = 0;
                return;
            }
            run(kClearTasks, {i(me)});
            g_seating[kMe] = {g_rideCar, now + 700.0};
            run(kWarpPassenger, {i(me), i(g_rideCar), i(seat)});
        }
        // Two players can take the last seat before either hears of the other, or one of the driver's own people was faster. Everybody's game comes to
        // the same answer: the highest number gets out.
        void leaveOverfull(double now)
        {
            const uint32_t ped = ownPed(), car = g_rideCar ? carOf(g_rideCar) : 0;
            const int driver = driverOf(g_rideCar);
            int others = 0;
            if (driver >= 0)
                saidTaken(driver, others);
            bool me = ped && car && driver >= 0 && vehicleOf(ped) == car && others >= std::min(8, sa_guest::rd8(car + n::kVehMaxPassengers));
            for (int p = g_session->id() + 1; me && p < sa_net::kMaxPlayers; ++p)
                me = !(g_toldGood[p] && g_told[p].flags & PlayerState::InVehicle && g_told[p].seat && g_told[p].ride == driver);
            if (!me)
                g_overfullSince = 0;
            else if (!g_overfullSince)
                g_overfullSince = now;
            else if (now - g_overfullSince > 400.0)
                g_overfullSince = 0, getOut(), tellFull();
        }
        // The nearest vehicle is another player's and has no seat for a passenger (a bicycle, a tank, a full car).
        bool nextToFullCar()
        {
            const uint32_t ped = ownPed();
            if (!ped || vehicleOf(ped))
                return false;
            float at[3], best = kRideWithin;
            entityPosition(ped, at);
            uint32_t nearest = 0;
            eachOf(a::kVehPoolPtr, a::kVehPoolStride, [&](uint32_t car, int32_t) {
                float c[3];
                entityPosition(car, c);
                if (const float d = std::hypot(c[0] - at[0], c[1] - at[1], c[2] - at[2]); d < best)
                    best = d, nearest = car;
            });
            for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                if (nearest && g_ghosts[p].body == Body::Car && carOf(g_ghosts[p].car) == nearest && freeSeat(p) < 0)
                {
                    if (sa_guest::rd8(nearest + n::kVehMaxPassengers))
                        tellFull();
                    return true;
                }
            return false;
        }
        // The game's own way into another player's car pulls that player's picture off and puts this player on a thing the other game steers; on
        // a bicycle no lock stops it. The game takes the car it likes within ten metres, not always the nearest: whenever it goes to one, it is called off.
        void letBe(double now)
        {
            const uint32_t ped = ownPed();
            if (const uint32_t in = ped ? vehicleOf(ped) : 0)
            {
                // On it all the same: the first time, the game still loads the movement and is not called off. Off again, and the picture made anew
                if (rd32(in + n::kVehDriver) == ped)
                    for (Ghost &g : g_ghosts)
                        if (g.body == Body::Car && !g.busy && carOf(g.car) == in)
                            return removeGhost(g);
                return;
            }
            // [sa] not while takeSeat's own command is on its way: clearing the tasks after it would undo the seat
            if (!ped || now < g_letBeAgain || now < g_seating[kMe].until)
                return;
            uint32_t task = taskOf(ped, n::kEnterAsDriverVtbl);
            if (!task)
                task = taskOf(ped, n::kEnterAsPassengerVtbl);
            const uint32_t to = task ? rd32(task + n::kEnterVehicle) : 0;
            if (!to || std::none_of(std::begin(g_ghosts), std::end(g_ghosts), [to](const Ghost &g) { return g.body == Body::Car && carOf(g.car) == to; }))
                return;
            g_letBeAgain = now + 100.0, ++g_calledOff;
            run(kClearTasks, {i(scriptHandleOf(a::kPedPoolPtr, n::kPedPoolStride, ped))});
        }
        // Fire or aim in the passenger seat: the task the missions give for it. From there the game does the rest: the sight, the aim, the shots.
        void leanOut(double now)
        {
            const uint32_t ped = ownPed();
            if (!g_rideCar || !ped || vehicleOf(ped) != carOf(g_rideCar))
            {
                g_leanUntil = 0, g_leanAimed = false;
                return;
            }
            const auto held = [](uint32_t button) { return sa_guest::rd16(a::kPad0 + button) != 0; };
            const uint32_t slot = static_cast<uint32_t>(sa_guest::rd8(ped + n::kPedWeaponSlot)), weapon = slot < n::kWeaponSlots ? rd32(ped + n::kPedWeapons + slot * n::kWeaponStride) : 0;
            const int32_t me = scriptHandleOf(a::kPedPoolPtr, n::kPedPoolStride, ped);
            const bool aims = controls::driveByHeld() || held(n::kPadL1) || held(n::kPadR1);
            if (weapon >= kFirstGun && weapon <= kLastGun && (aims || held(n::kPadCircle)))
            {
                if (!controls::driveByRunning() && now >= g_leanAgain)
                {
                    g_leanAgain = now + 600.0;
                    // no point in the world: then, and only then, the game sends the player's bullets where the camera looks
                    run(kDriveBy, {i(me), i(-1), i(-1), f(0.0f), f(0.0f), f(0.0f), f(300.0f), i(8), i(1), i(100)});
                }
                // the aim button let go: back into the seat and behind the car at once; single shots without it keep the arm out
                g_leanAimed = g_leanAimed || aims;
                g_leanUntil = now + (g_leanAimed ? 150.0 : 1500.0);
            }
            else if (g_leanUntil > 0 && now > g_leanUntil)
            {
                g_leanUntil = 0, g_leanAimed = false;
                if (controls::driveByRunning())
                    run(kClearTasks, {i(me)});
            }
        }
        // the game's "enter a car" button: next to another player's car it takes a passenger seat, in one it gets out
        // the press that does neither is the streets' (sa_net_crowd.cpp: a copy of a car becomes this game's own)
        bool rideButton(double now)
        {
            const bool down = sa_guest::rd16(a::kPad0 + n::kPadTriangle) != 0;
            const bool pressed = down && !g_triangle;
            g_triangle = down;
            const uint32_t ped = ownPed();
            if (g_rideCar && ped && vehicleOf(ped) && vehicleOf(ped) != carOf(g_rideCar))
                g_rideCar = 0; // in a car of its own again
            if (g_outAt > 0 && (now > g_outAt || !ped || !vehicleOf(ped)))
            {
                if (g_rideCar && ped && vehicleOf(ped))
                    getOut();
                g_rideCar = 0, g_outAt = 0;
            }
            if (!pressed || !ped)
                return false;
            if (g_rideCar && vehicleOf(ped)) // the game's own way out; a car that does not stop for it is left all the same
                return g_outAt = now + 2500.0, false;
            if (vehicleOf(ped) || getIn().empty())
                return false;
            return !nextToFullCar();
        }

        // ---- the radar and the map ----
        uint32_t traceOf(const Blip &b) { return radar::traceByHandle(b.handle); } // game/sa_radar.h
        void showBlip(uint32_t trace, bool on) { radar::showTrace(trace, on); }
        void updateBlip(int p, const PlayerState *s, const PlayerState &me)
        {
            Blip &b = g_blips[p];
            if (b.busy)
                return;
            const uint32_t trace = traceOf(b);
            if (!s)
            {
                if (trace)
                {
                    showBlip(trace, true); // a hidden one cannot be removed
                    run(kRemoveBlip, {i(b.handle)});
                }
                b = {};
                return;
            }
            if (!trace)
            {
                b.busy = true;
                const uint32_t world = g_world;
                const bool queued = script::call(kBlipForCoord, {f(s->pos[0]), f(s->pos[1]), f(s->pos[2]), Arg::out()}, [p, world](const script::Result &r) {
                    if (world != g_world)
                        return;
                    g_blips[p].busy = false;
                    if (!r.ok)
                        return;
                    g_blips[p].handle = r.out[0].asInt();
                    g_blips[p].colour = playerColour(p);
                    run(kBlipColour, {i(g_blips[p].handle), i(static_cast<int32_t>(g_blips[p].colour << 8 | 0xFFu))});
                    run(kBlipDisplay, {i(g_blips[p].handle), i(2)}); // on the radar, no marker in the street
                });
                if (!queued)
                    b.busy = false;
                return;
            }
            if (b.colour != playerColour(p))
                b.colour = playerColour(p), run(kBlipColour, {i(b.handle), i(static_cast<int32_t>(b.colour << 8 | 0xFFu))});
            writeVec(trace + n::kTracePos, s->pos);
            showBlip(trace, s->area == me.area);
        }

        // ---- no missions while connected ----
        // The game's own switch: while ONMISSION is set the main script starts none and takes its markers off the map.
        uint32_t onMissionVar()
        {
            const uint32_t ofs = rd32(a::kOnMissionOfsVar);
            return ofs >= 8u ? a::kScriptSpace + ofs : 0;
        }
        void lockMissions(bool on)
        {
            const uint32_t var = onMissionVar();
            if (!var)
                return;
            if (on && rd32(var) == 0)
                sa_guest::wr32(var, 1), g_missionLock = true;
            else if (!on && g_missionLock)
                sa_guest::wr32(var, 0), g_missionLock = false;
        }
        // ---- the host's time and weather ----
        void shareClock(bool host, double now)
        {
            static double next = 0;
            static sa_net::Clock c;
            if (now < next)
            {
                if (!host && c.set) // the game picks new weather by itself now and then
                    sa_guest::wr16(a::kOldWeather, c.weather), sa_guest::wr16(a::kNewWeather, c.nextWeather);
                return;
            }
            next = now + 500.0;
            c = {};
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                if (!g_session)
                    return;
                if (host)
                {
                    const int forced = sa_guest::rd16s(a::kForcedWeather);
                    c.set = 1;
                    c.hour = static_cast<uint8_t>(std::min(23, sa_guest::rd8(a::kClockHours)));
                    c.minute = static_cast<uint8_t>(std::min(59, sa_guest::rd8(a::kClockMinutes)));
                    c.weather = static_cast<uint8_t>(std::clamp(forced >= 0 ? forced : sa_guest::rd16s(a::kOldWeather), 0, int{sa_net::kLastWeather}));
                    c.nextWeather = static_cast<uint8_t>(std::clamp(forced >= 0 ? forced : sa_guest::rd16s(a::kNewWeather), 0, int{sa_net::kLastWeather}));
                    return g_session->setClock(c);
                }
                c = g_session->clock();
            }
            if (!c.set)
                return;
            const int here = sa_guest::rd8(a::kClockHours) * 60 + sa_guest::rd8(a::kClockMinutes), there = c.hour * 60 + c.minute;
            const int apart = std::abs(here - there);
            if (std::min(apart, 1440 - apart) > 1)
                run(kSetTime, {i(c.hour), i(c.minute)});
            sa_guest::wr16(a::kOldWeather, c.weather);
            sa_guest::wr16(a::kNewWeather, c.nextWeather);
        }

        void forgetWorld()
        {
            ++g_world;
            for (Ghost &g : g_ghosts)
                g = {}; // they went with the world they stood in
            for (Blip &b : g_blips)
                b = {};
            g_rideCar = 0;
            std::fill(std::begin(g_seating), std::end(g_seating), Seating{});
            g_missionLock = false;
            crowd::worldGone(), boom::forgetThings();
        }

        // what a person or car really does in this game: crouches 1, off the ground 2, leans out of a car with a gun 4, holds one up on foot 8; the weapon in the hand,
        // the way the body (the car) points, metres a second
        std::string doing(int p, uint32_t ped, uint32_t car)
        {
            if (!ped)
                return {};
            const uint32_t flags = rd32(ped + n::kPedFlags), slot = static_cast<uint32_t>(sa_guest::rd8(ped + n::kPedWeaponSlot));
            float vel[3], fwd[3], at[3];
            readVec((car ? car : ped) + n::kMoveSpeed, vel);
            readVec(rd32((car ? car : ped) + n::kEntMatrix) + 0x10u, fwd);
            entityPosition(car ? car : ped, at);
            return fmt<192>(" is%d=%d,%d,%.4f,%.3f,%.3f,%.3f,%.3f", p, (flags & n::kPedCrouched ? 1 : 0) + (flags & n::kPedOnGround ? 0 : 2) + (taskOf(ped, a::kDriveByVtbl) ? 4 : 0) + (taskOf(ped, a::kUseGunVtbl) ? 8 : 0),
                            slot < n::kWeaponSlots ? static_cast<int>(rd32(ped + n::kPedWeapons + slot * n::kWeaponStride)) : 0, std::atan2(-fwd[0], fwd[1]),
                            std::hypot(vel[0], vel[1], vel[2]) * kSpeedUnit, at[0], at[1], at[2]);
        }

        // what `net` answers: the clock is the computer's, so two games on one computer can be compared
        std::string report(double now, const PlayerState *me, const bool seen[], const PlayerState others[])
        {
            std::string t = fmt<256>(" t=%.1f", now);
            if (me)
                t += fmt<256>(" me=%s,%.3f,%.3f,%.3f,%.3f,%.2f seat=%d", me->seat ? "ride" : me->flags & PlayerState::InVehicle ? "car" : "foot", me->pos[0], me->pos[1], me->pos[2], me->heading,
                              std::hypot(me->vel[0], me->vel[1], me->vel[2]), me->seat);
            for (int p = 0; p < sa_net::kMaxPlayers; ++p)
            {
                if (!seen[p])
                    continue;
                const Ghost &g = g_ghosts[p];
                const uint32_t e = g.body == Body::Car ? carOf(g.car) : pedOf(g.ped);
                const float(&at)[3] = g.drawn;
                t += fmt<256>(" p%d=%s,%.3f,%.3f,%.3f,%d,%d,%d", p, !e ? "away" : g.body == Body::Car ? "car" : g.body == Body::Ride ? "ride" : "foot", at[0], at[1], at[2], g.gait.now,
                              others[p].weapon, others[p].health);
                t += fmt<128>(" g%d=%d,%d,%d,%d", p, g.ped, g.car, g.weapon, (others[p].flags & PlayerState::Firing ? 1 : 0) + (others[p].flags & PlayerState::Aiming ? 2 : 0));
                // how the copy is led: being made, let go after a touch, gliding back; where the owner's news have it
                t += fmt<128>(" s%d=%d,%d,%d,%.3f,%.3f,%.3f,%.4f", p, g.busy ? 1 : 0, g.soft.loose ? 1 : 0, g.soft.blendFor > 0 ? 1 : 0, others[p].pos[0], others[p].pos[1], others[p].pos[2], others[p].heading);
            }
            const uint32_t ped = ownPed();
            if (g_session && g_session->id() >= 0)
                t += doing(g_session->id(), ped, ped ? vehicleOf(ped) : 0);
            if (g_trace) // everybody's animations, as this game has them
                for (int p = 0; g_session && p < sa_net::kMaxPlayers; ++p)
                    if (const uint32_t who = p == g_session->id() ? ped : pedOf(g_ghosts[p].ped))
                        t += " anims" + std::to_string(p) + "=" + legs::animations(who);
            for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                if (seen[p])
                    t += doing(p, pedOf(g_ghosts[p].ped), g_ghosts[p].body == Body::Foot ? 0 : carOf(g_ghosts[p].car));
            for (int p = 0; p < sa_net::kMaxPlayers; ++p) // the last bullet of everybody as this game has it
                if (const shots::Shot &b = shots::last(p); b.count)
                    t += fmt<224>(" shot%d=%u,%.1f,%.2f,%.2f,%.2f,%.2f,%.2f,%.2f,%u,%u", p, b.count, b.at, b.from[0], b.from[1], b.from[2], b.to[0], b.to[1], b.to[2],
                                  b.victim ? sa_guest::rd8(b.victim + n::kEntType) & n::kEntTypeMask : 0u, b.victim);
            for (int p = 0; g_trace && g_session && p < sa_net::kMaxPlayers; ++p) // each player's copy: can it be hurt (as we want it, thin, proofs, flags, health), Blows, its behaviour
                if (const uint32_t who = p == g_session->id() ? 0 : pedOf(g_ghosts[p].ped))
                {
                    const Ghost &g = g_ghosts[p];
                    const Blows &b = g_blows[p];
                    t += fmt<224>(" blow%d=%d,%d,%u,%u,%.0f,%u,%u,%u,%u,%u,%u,%u,%d", p, g.open ? 1 : 0, g.thin ? 1 : 0, sa_guest::rd8(who + a::kPhysProofs) & a::kPhysProofsAll,
                                  sa_guest::rd8(who + n::kEntFlags), rdf(who + n::kPedHealth), b.low, b.asked, b.mine, b.sent, b.heard, b.refused, b.why, static_cast<int32_t>(rd32(rd32(who + a::kPedIntelligence) + n::kIntelDecisions)));
                }
            if (g_trace)
                t += boom::report();
            if (g_trace && ped) // tests: the car and the person next to this player that are no player's, whoever looks after them
            {
                float mine[3];
                entityPosition(vehicleOf(ped) ? vehicleOf(ped) : ped, mine);
                const auto nearest = [&](const char *name, uint32_t pool, uint32_t stride, uint32_t health, auto &&counts) {
                    uint32_t best = 0;
                    float within = 60.0f;
                    eachOf(pool, stride, [&](uint32_t e, int32_t) {
                        float at[3];
                        if (!counts(e) || !sa_guest::inRam(rd32(e + n::kEntMatrix), 0x40u))
                            return;
                        entityPosition(e, at);
                        if (const float d = std::hypot(at[0] - mine[0], at[1] - mine[1], at[2] - mine[2]); d < within)
                            within = d, best = e;
                    });
                    if (!best)
                        return;
                    float at[3], vel[3];
                    entityPosition(best, at), readVec(best + n::kMoveSpeed, vel);
                    t += fmt<192>(" %s=%u,%.3f,%.3f,%.3f,%.2f,%.2f,%.2f,%.0f", name, best, at[0], at[1], at[2], vel[0] * kSpeedUnit, vel[1] * kSpeedUnit, vel[2] * kSpeedUnit, rdf(best + health));
                };
                nearest("car", a::kVehPoolPtr, a::kVehPoolStride, n::kVehHealth, [&](uint32_t e) {
                    return e != vehicleOf(ped) && std::none_of(std::begin(g_ghosts), std::end(g_ghosts), [&](const Ghost &g) { return g.body == Body::Car && carOf(g.car) == e; });
                });
                nearest("man", a::kPedPoolPtr, n::kPedPoolStride, n::kPedHealth, [&](uint32_t e) {
                    return e != ped && !vehicleOf(e) && std::none_of(std::begin(g_ghosts), std::end(g_ghosts), [&](const Ghost &g) { return pedOf(g.ped) == e; });
                });
            }
            if (const camview::View v = camview::readView(); v.ok)
                t += fmt<192>(" cam=%d,%.3f,%.3f,%.3f,%.4f,%.4f,%.4f", v.mode, v.pos[0], v.pos[1], v.pos[2], v.fwd[0], v.fwd[1], v.fwd[2]);
            {
                float eye[3];
                readVec(a::kCameraMatrix + n::kMatrixPos, eye);
                t += fmt<96>(" eye=%.3f,%.3f,%.3f", eye[0], eye[1], eye[2]);
            }
            t += fmt<64>(" rules=%d radio=%d", g_rules, ped && vehicleOf(ped) ? radio::station() : 0);
            t += fmt<128>(" time=%02d:%02d weather=%d,%d locked=%d", sa_guest::rd8(a::kClockHours), sa_guest::rd8(a::kClockMinutes), sa_guest::rd16s(a::kOldWeather),
                          sa_guest::rd16s(a::kNewWeather), g_missionLock ? 1 : 0);
            {
                // the game's own way into a car: 0 none, 1 as the driver, 2 as a passenger; how often it was called off; the car's model, and is it another player's
                const uint32_t driver = taskOf(ped, n::kEnterAsDriverVtbl), task = driver ? driver : taskOf(ped, n::kEnterAsPassengerVtbl), to = task ? rd32(task + n::kEnterVehicle) : 0;
                const bool theirs = to && std::any_of(std::begin(g_ghosts), std::end(g_ghosts), [to](const Ghost &g) { return g.body == Body::Car && carOf(g.car) == to; });
                t += fmt<64>(" enter=%d,%u,%d,%d", driver ? 1 : task ? 2 : 0, g_calledOff, to ? sa_guest::rd16(to + a::kEntModelIndex) : 0, theirs ? 1 : 0);
            }
            t += watch::report();
            for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                if (seen[p])
                    t += fmt<32>(" w%d=%d,%d", p, (others[p].flags & PlayerState::Through ? 1 : 0) + (others[p].flags & PlayerState::Watching ? 2 : 0), g_ghosts[p].through ? 1 : 0);
            return t + look::report() + crowd::report();
        }

        // A number for the enabled mods that change the game, the same for the same ones in any order; 0: none. The scripts (Lua, CLEO) and
        // the game's own data files as the mods left them. Looks do not count (models, textures, sounds, colours, text), the map has its
        // own (mapmods::mapSum), and a mod's settings are not looked at.
        // dup-ok: the number itself; the host function of the same name hands it on
        uint32_t modSum()
        {
            static constexpr const char *kData[] = {"DATA/HANDLING.CFG", "DATA/VEHICLES.IDE", "DATA/WEAPON.DAT", "DATA/MELEE.DAT", "DATA/PED.DAT", "DATA/PEDSTATS.DAT", "DATA/PEDS.IDE",
                                                    "DATA/CARGRP.DAT", "DATA/PEDGRP.DAT", "DATA/POPCYCLE.DAT", "DATA/SURFACE.DAT", "DATA/WATER.DAT", "DATA/SCRIPT/MAIN.SCM"};
            const mods::ModDisc *m = mods::current();
            if (!m)
                return 0;
            uint32_t sum = 0;
            const auto add = [&sum](const std::string &s) { sum += sa_util::crc32(reinterpret_cast<const uint8_t *>(s.data()), s.size()); };
            for (const char *file : kData)
                if (const std::string f = m->looseFingerprint(file); !f.empty())
                    add(file + f);
            for (const mods::ModDisc::ModReport &r : m->reports())
                for (const mods::ModDisc::FileReport &f : r.entries)
                    if (r.enabled && f.status == mods::ModDisc::FileStatus::Script)
                        if (const std::vector<uint8_t> b = sa_util::readBytes(r.dir / sa_util::pathOf(f.rel)); !b.empty())
                            sum += sa_util::crc32(b.data(), b.size());
            return sum;
        }
        // who came has other mods: one notice
        void compareMods(const sa_net::ModEvent &e)
        {
            if (e.count != 2 || e.whole != 3)
                return;
            const bool map = e.value[0] != mapmods::mapSum(), rest = e.value[1] != g_modSum;
            if (!map && !rest)
                return;
            netLog(fmt<256>("player %d has other mods:%s%s", e.from, map ? " map" : "", rest ? " scripts or data" : ""));
            const std::string who = playerName(e.from);
            trainer::showToast(map && rest ? ui::gametext::trf("{0} has other mods: houses, roads, cars and scripts can differ", {who})
                               : map       ? ui::gametext::trf("{0} has other map mods: houses and roads can differ", {who})
                                           : ui::gametext::trf("{0} has other script or car mods: things can differ", {who}),
                               8.0f);
        }

        // how high a vehicle is above its middle; the people on a bike, in an open car or behind a low roof count as well
        float roofOf(uint32_t car)
        {
            const uint32_t model = car ? sa_guest::rd16(car + a::kEntModelIndex) : 0, info = model < wideids::kModelSlots ? rd32(wideids::kModelInfoPtrs + 4u * model) : 0;
            const uint32_t box = sa_guest::inRam(info, 0x20) ? rd32(info + 0x14u) : 0; // its collision model: the box's corners at 0 and +0xC
            const float top = sa_guest::inRam(box, 0x18) ? rdf(box + 0x14u) : 0.0f;
            return std::isfinite(top) ? std::clamp(top, 1.15f, 6.0f) : 1.15f;
        }

        // game thread, once a frame
        void frame()
        {
            if (sa_clock::nowMsF() < g_awayUntil)
                return;
            if (g_waiting.load(std::memory_order_relaxed))
                g_lastGameFrame = sa_clock::nowMsF();
            const bool here = trainer::playerReady();
            if (!g_on.load(std::memory_order_relaxed))
                return radio::hearDriver(0, sa_clock::nowMsF()), wholemap::frame(false, here, sa_clock::nowMsF()), stats::frame(here ? ownPed() : 0, false, false, -1);
            if (!here && g_hadPlayer)
                forgetWorld();
            g_hadPlayer = here;
            fight::frame(ownPed(), g_world);

            const double now = sa_clock::nowMsF();
            if (now - g_lastFrame > keeping::kLateMs) // after a pause: what is found blown up now did so long ago
                g_quietUntil = now + 1500.0;
            g_lastFrame = g_lastLoop = now;
            PlayerState me, others[sa_net::kMaxPlayers];
            bool seen[sa_net::kMaxPlayers] = {}, busy = false, enter = false;
            const bool sendable = localPlayer(me);
            watch::markOwn(me);
            fight::markFallen(me);
            int own = -1;
            bool in = false, lost = false;
            uint8_t players = 0;
            std::vector<sa_net::CrowdPart> parts;
            std::vector<sa_net::ModEvent> events, hits, shown, thrown, looks;
            uint32_t connection = 0;
            bool over = false;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                if (!g_session)
                    return;
                g_session->hold(here && sa_guest::onMission() && !g_missionLock && !freeroam::noStory()); // nobody gets in during a mission
                for (shots::Fired b; shots::takeOwn(b);) // before poll(): it leaves at once
                {
                    sa_net::ModEvent e;
                    e.id = crowd::kEventShot, e.count = 4, e.whole = 1, e.value[0] = b.weapon;
                    std::memcpy(&e.value[1], b.to, sizeof b.to);
                    g_session->sendEvent(e);
                    fight::attacked();
                }
                for (const sa_net::ModEvent &e : boom::newsOfOwn(ownPed(), stuckNames(), now))
                {
                    g_session->sendEvent(e);
                    if (e.id == crowd::kEventThrown)
                        fight::attacked();
                }
                if (sa_net::ModEvent e; stats::takeStatsNews(e) && g_session->phase() == sa_net::Phase::Hosting)
                    g_session->sendEvent(e);
                g_session->poll(now, sendable ? &me : nullptr);
                ::core::net::served(now);
                g_lastMe = me, g_lastMeGood = sendable;
                logChanges();
                own = g_session->id();
                players = g_session->players();
                in = g_session->phase() == sa_net::Phase::Hosting || g_session->phase() == sa_net::Phase::Joined;
                over = g_session->phase() == sa_net::Phase::Off || g_session->phase() == sa_net::Phase::Ended;
                connection = g_session->connection();
                g_rules = in ? g_session->rules() : uint8_t{0};
                lost = g_session->lost();
                if (!lost) // a lost line changes nothing about the map while the game looks for the host
                    g_mapOpen = g_rules & sa_net::WholeMap;
                for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                {
                    seen[p] = g_session->remote(p, now, others[p]);
                    g_answerMs[p] = g_session->answerMs(p), g_lateMs[p] = g_session->shownLateMs(p);
                    PlayerView &v = g_views[p];
                    v.here = in && (players >> p & 1), v.self = p == own;
                    v.name = v.here ? playerName(p) : std::string();
                }
                for (sa_net::CrowdPart c; g_session->takeCrowd(c);)
                    parts.push_back(std::move(c));
                size_t forScripts = 0; // after a pause thousands may wait: the list of news has room for 512, the rest comes in the next frames
                for (sa_net::ModEvent e; forScripts < 256 && g_session->takeEvent(e);)
                    if (e.id == crowd::kEventMap)
                    {
                        if (g_noticesOf[e.from].take(now, 4, 0.5))
                            compareMods(e);
                    }
                    else if (e.id == crowd::kEventStats)
                    {
                        if (g_noticesOf[e.from].take(now, 4, 0.5))
                            stats::heard(e);
                    }
                    else if (e.id == crowd::kEventLook || e.id == crowd::kEventLookAsk)
                        looks.push_back(e);
                    else if (e.id == crowd::kEventHit)
                        hits.push_back(e);
                    else if (e.id == crowd::kEventShot)
                        shown.push_back(e);
                    else if (e.id >= crowd::kEventThrown && e.id <= crowd::kEventGone)
                        thrown.push_back(e);
                    else if (e.id == crowd::kEventKilled)
                    {
                        if (e.count == 1 && e.value[0] < static_cast<uint32_t>(sa_net::kMaxPlayers) && g_noticesOf[e.from].take(now, 4, 0.5))
                        {
                            const int by = static_cast<int>(e.value[0]);
                            trainer::showToast(by == own ? ui::gametext::trf("You got {0}", {playerName(e.from)})
                                                         : ui::gametext::trf("{0} got {1}", {playerName(by), playerName(e.from)}));
                        }
                    }
                    else if (e.id == crowd::kEventPush && e.value[0] == crowd::kPlayersCar)
                        hits.push_back(e);
                    else if (e.id < crowd::kOwnEvents)
                        events.push_back(e);
                    else
                        ++forScripts, addNews(News::Event, e.from, e);
            }
            const auto takeWord = [&](const sa_net::ModEvent &e) {
                if (e.id == crowd::kEventPush)
                    takePush(e, me, now);
                else if (sendable && seen[e.from])
                    takeHit(e, me, others[e.from], now);
            };

            look::frame(in, over, players, own, connection, here, now);
            for (const sa_net::ModEvent &e : looks)
                look::receive(e, now);
            trainer::setForbidden(g_rules & sa_net::NoTrainer || fight::fighting());
            stats::frame(here ? ownPed() : 0, in, lost, own);
            wholemap::frame(g_mapOpen && (g_missionLock || !sa_guest::onMission()), here, now); // looking for the host, a mission may run: it wants its own map
            if (here)
            {
                touch::lookAtPlayer(now);
                std::for_each(hits.begin(), hits.end(), takeWord);
                tellDeath(sendable && me.flags & PlayerState::Dead, now);
                if (!sendable) // in a train: the others are still shown around this player
                    entityPosition(rd32(a::kPlayersPed), me.pos), me.area = static_cast<uint8_t>(rd32(a::kCurrArea));
                std::copy(std::begin(others), std::end(others), g_told);
                std::copy(std::begin(seen), std::end(seen), g_toldGood);
                if (in)
                    enter = rideButton(now), takeSeat(now), letBe(now), leaveOverfull(now), leanOut(now);
                const int driver = g_rideCar && in && me.seat ? driverOf(g_rideCar) : -1;
                radio::hearDriver(driver >= 0 && g_toldGood[driver] ? g_told[driver].radio : uint8_t{0}, now);
                for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                {
                    const PlayerState *s = seen[p] ? &others[p] : nullptr;
                    update(p, s, me, own, now);
                    updateBlip(p, s && !(s->flags & PlayerState::Through) ? s : nullptr, me); // who has finished a race is not there for the others
                    busy = busy || g_ghosts[p].busy || g_ghosts[p].body != Body::None || g_blips[p].busy;
                }
                for (const sa_net::ModEvent &e : shown)
                {
                    const Ghost &g = g_ghosts[e.from];
                    const shots::Fired b{static_cast<uint8_t>(std::min(e.value[0], 255u)), {e.real(1), e.real(2), e.real(3)}};
                    if (e.count == 4 && e.whole == 1 && shots::isGun(e.value[0]) && g_shotsOf[e.from].take(now, 30, 40) && g.ped && !g.busy && !g.dead && g.body != Body::None && std::hypot(b.to[0] - g.drawn[0], b.to[1] - g.drawn[1], b.to[2] - g.drawn[2]) < 500.0f)
                        shots::fireCopy(g.ped, b, g.body != Body::Foot);
                }
                {
                    uint32_t peds[sa_net::kMaxPlayers];
                    for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                        peds[p] = p == own ? ownPed() : pedOf(g_ghosts[p].ped);
                    shots::watch(peds, own);
                    boom::Thrower from[sa_net::kMaxPlayers];
                    for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                        if (p != own && seen[p] && !(others[p].flags & PlayerState::Through) && others[p].area == me.area)
                            from[p] = {true, peds[p] && !g_ghosts[p].busy && !g_ghosts[p].dead ? g_ghosts[p].ped : 0, {others[p].pos[0], others[p].pos[1], others[p].pos[2]}};
                    boom::showTheirs(from, thrown, stuckNames(), me.pos, now);
                }
                {
                    if (watch::wants() && g_rideCar)
                        getOut();
                    uint32_t shown[sa_net::kMaxPlayers] = {};
                    for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                        if (const Ghost &g = g_ghosts[p]; g.body != Body::None && !g.busy)
                            shown[p] = g.body == Body::Foot ? pedOf(g.ped) : carOf(g.car);
                    const bool free = sendable && me.area == 0 && me.health > 0 && !g_rideCar && (g_missionLock || !sa_guest::onMission() || freeroam::noStory());
                    watch::frame({in, free, seen, others, shown, g_world, now});
                }
                lockMissions(in && (!freeroam::noStory() || fight::fighting())); // a fight: the save disks of free roam are away as well
                if (in)
                    shareClock(own == 0, now);
            }
            for (int p = 0; p < sa_net::kMaxPlayers; ++p)
            {
                PlayerView &v = g_views[p];
                v.known = v.self ? sendable : seen[p];
                v.state = v.self ? me : others[p];
                const Ghost &g = g_ghosts[p];
                v.ped = pedOf(g.ped) && !g.dead ? g.ped : 0;
                v.vehicle = carOf(g.car) ? g.car : 0;
                if (v.self)
                {
                    const uint32_t ped = ownPed();
                    v.ped = scriptHandleOf(a::kPedPoolPtr, n::kPedPoolStride, ped);
                    v.vehicle = ped ? scriptHandleOf(a::kVehPoolPtr, a::kVehPoolStride, vehicleOf(ped)) : 0;
                }
            }
            noteConditions(seen, others);
            std::vector<sa_net::CrowdOne> mine;
            if (here)
            {
                int32_t taken[sa_net::kMaxPlayers * 2];
                for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                    taken[2 * p] = g_ghosts[p].ped, taken[2 * p + 1] = g_ghosts[p].body == Body::Car ? g_ghosts[p].car : 0; // a rider may sit in a car of ours
                touch::Passing passing[sa_net::kMaxPlayers];
                for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                    passing[p] = g_ghosts[p].passing;
                crowd::Around around{own, in, me, seen, others, taken, sizeof taken / sizeof *taken, passing, g_answerMs, enter, now < g_quietUntil, now};
                bool spares[sa_net::kMaxPlayers];
                for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                    spares[p] = crowd::guards() && !mayHurtMe(p);
                hits.clear(), around.aboutMyCar = &hits, around.spares = spares;
                events = crowd::update(around, parts, events, mine);
                g_modelsWanted.frame([](int model) { return tryRun(kModelDone, {i(model)}); });
                for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                    g_ghosts[p].passing = passing[p];
                std::for_each(hits.begin(), hits.end(), takeWord); // also at once
                events.insert(events.end(), g_pushes.begin(), g_pushes.end());
                g_pushes.clear();
            }
            std::lock_guard<std::mutex> lock(g_mutex);
            if (!mine.empty())
                g_session->sendCrowd(mine, now);
            if (here)
                for (const sa_net::ModEvent &e : events)
                    g_session->sendEvent(e);
            look::sendLook(now, [](const sa_net::ModEvent &e) { return g_session->sendEvent(e); });
            for (int p = 0; p < sa_net::kMaxPlayers; ++p)
            {
                Tag &t = g_tags[p];
                const Ghost &g = g_ghosts[p];
                t = {};
                if (!seen[p] || others[p].area != me.area)
                    continue;
                const int from = watch::watched(); // a watcher counts from the one watched
                const PlayerState &here = from >= 0 && seen[from] ? others[from] : me;
                t.away = std::hypot(others[p].pos[0] - here.pos[0], others[p].pos[1] - here.pos[1], others[p].pos[2] - here.pos[2]);
                t.riding = g.body == Body::Ride ? g.car == carOfPlayer(own, own) : g_rideCar && g.car == g_rideCar;
                t.entity = g.body == Body::Foot ? pedOf(g.ped) : carOf(g.car);
                t.on = t.entity != 0 && !(g.body == Body::Ride && t.riding);
                t.foot = g.body == Body::Foot;
                t.up = t.foot ? 1.1f : roofOf(t.entity) + (g.body == Body::Ride ? 0.95f : 0.45f);
                for (int k = 0; k < 3; ++k)
                    t.at[k] = g.drawn[k];
            }
            g_report = report(now, sendable ? &me : nullptr, seen, others);
            if (g_trace)
                std::fprintf(g_trace, "%s\n", g_report.c_str());
            const sa_net::Phase phase = g_session->phase();
            if (!busy && !watch::away() && !fight::fighting() && !crowd::copiesLeft() && !g_modelsWanted.size() && !boom::anyCopies() && !look::left() && (phase == sa_net::Phase::Off || phase == sa_net::Phase::Ended))
            {
                boom::forgetThings();
                g_on = false; // the ghosts are gone: back to one atomic read a frame
                for (PlayerView &v : g_views)
                    v = {};
            }
        }

        // San Andreas' own verbs of `net` (core/net/play.h has the rest)
        bool gameCommand(const std::string &verb, const std::string &rest, ps2control::Reply reply)
        {
            if (verb == "map")
                return reply(wholemap::report()), true;
            if (verb == "stats")
                return reply(stats::command(rest)), true;
            if (verb == "clothes")
                return trainer::postGuest([rest, reply](uint32_t, uint32_t, int) { return reply(look::command(rest)), trainer::GuestStep(); }) || (reply("error the game thread is not there"), true);
            if (verb != "ride" && verb != "out")
                return false;
            const bool in = verb == "ride";
            const int seat = rest.empty() ? -1 : std::atoi(rest.c_str()); // tests: 0 the front one, 1 and 2 the back ones
            trainer::postGuest([in, seat, reply](uint32_t, uint32_t, int) {
                const trainer::GuestStep done;
                if (!in)
                    return getOut(), reply("ok"), done;
                const std::string why = getIn(seat);
                reply(why.empty() ? "ok" : "error " + why);
                return done;
            });
            return true;
        }
    }

    void install(PS2Runtime &runtime, const std::string &version)
    {
        wholemap::install(runtime);
        shots::install(runtime);
        boom::install(runtime);
        radio::install(runtime);
        legs::install(runtime);
        stats::install(runtime);
        look::install(runtime);
        core::hook::replace(runtime, n::kFnMarkTarget, &markTargetHook, g_markTarget, "net");
        trainer::addFrameCallback(frame);
        static_assert(keeping::kHurt == crowd::kEventHurt && keeping::kTaken == crowd::kEventTaken && keeping::kMap == crowd::kEventMap && keeping::kHit == crowd::kEventHit && keeping::kKilled == crowd::kEventKilled && keeping::kStats == crowd::kEventStats &&
                          keeping::kShot == crowd::kEventShot && keeping::kPush == crowd::kEventPush && keeping::kThrown == crowd::kEventThrown && keeping::kBoom == crowd::kEventBoom && keeping::kPath == crowd::kEventPath &&
                          keeping::kStuck == crowd::kEventStuck && keeping::kGone == crowd::kEventGone && keeping::kLook == crowd::kEventLook && keeping::kLookAsk == crowd::kEventLookAsk && keeping::kBlownUp == crowd::kCarGone && keeping::kSatchelKind == sa_net::things::kSatchel,
                      "sa_net_keep.h has the numbers of sa_net_crowd.h");
        static constexpr sa_net::Limits kLimits = [] {
            sa_net::Limits l; // San Andreas' own
            l.keep = keeping::keepAs;
            return l;
        }();
        ::core::net::start(version, kLimits); // its version number as before
    }


    void beforeSave()
    {
        stats::giveBackForSave();
        if (!g_on.load(std::memory_order_relaxed))
            return;
        lockMissions(false);
        for (const Blip &b : g_blips)
            if (const uint32_t t = traceOf(b))
                showBlip(t, false);
    }


    namespace
    {
        // The pause menu's zoomed map: every player's name at their mark, and a line above the map with everybody, for those outside
        // the part it shows. The game makes no frames in the menu, so the marks stand where keepAlive() put them last.
        void drawMapNames()
        {
            namespace mm = ::gtasa::addr::byfile::mapmenu;
            if (!sa_guest::rd8(a::kMenuActive) || rd32(mm::kMapActive) != 1u)
                return;
            struct Mark
            {
                std::string name;
                float at[2];
                int player;
                bool onMap;
            };
            std::vector<Mark> marks;
            {
                std::lock_guard<std::mutex> lock(g_mutex);
                if (!g_session || !g_lastMeGood)
                    return;
                const bool outside = g_lastMe.area == 0; // the place of a room has nothing to do with the map
                for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                    if (p == g_session->id())
                        marks.push_back({g_session->name(p), {g_lastMe.pos[0], g_lastMe.pos[1]}, p, outside});
                    else if (const uint32_t t = g_session->players() >> p & 1 ? traceOf(g_blips[p]) : 0)
                        marks.push_back({playerName(p), {rdf(t + n::kTracePos), rdf(t + n::kTracePos + 4)}, p,
                                         outside && (sa_guest::rd8(t + n::kTraceFlags) & n::kTraceInUse) != 0});
            }
            const ImGuiViewport *vp = ImGui::GetMainViewport();
            float x0 = 0, y0 = 0, w = 0, h = 0;
            present::fitRect(present::displayAspect(false), present::displayAspect(true), vp->Size.x, vp->Size.y, x0, y0, w, h);
            if (w < 8.0f || marks.size() < 2)
                return;
            constexpr float kFrame[4] = {58.0f, 61.0f, 584.0f, 389.0f}; // the map's frame in the game's 640 x 448 picture
            const ui::theme::Metrics &m = ui::theme::metrics();
            ImFont *font = ui::theme::font();
            ImDrawList *dl = ImGui::GetBackgroundDrawList();
            const float px = w / 640.0f, py = h / 448.0f, size = ui::theme::snap(m.small * 1.8f), scale = rdf(mm::kMapZoom) / 3000.0f;
            const auto wide = [&](const std::string &s) { return font->CalcTextSizeA(size, 1e9f, 0.0f, s.c_str()).x; };
            const auto write = [&](float x, float y, const Mark &k, float size) {
                const auto c = colourOf(k.player);
                const ImVec2 to(ui::theme::snap(vp->Pos.x + x), ui::theme::snap(vp->Pos.y + y));
                for (const ImVec2 d : {ImVec2(-1, 0), ImVec2(1, 0), ImVec2(0, -1), ImVec2(0, 1), ImVec2(1, 1)})
                    dl->AddText(font, size, ImVec2(to.x + d.x * 1.5f * m.px, to.y + d.y * 1.5f * m.px), IM_COL32(0, 0, 0, 235), k.name.c_str());
                dl->AddText(font, size, to, IM_COL32(c[0], c[1], c[2], 255), k.name.c_str());
            };
            const float dot = std::fmax(3.0f, size * 0.27f);
            const auto point = [&](float x, float y, const Mark &k) {
                const auto c = colourOf(k.player);
                const ImVec2 at(vp->Pos.x + x, vp->Pos.y + y);
                dl->AddCircleFilled(at, dot + 2.0f * m.px, IM_COL32(0, 0, 0, 255), 24);
                dl->AddCircleFilled(at, dot, IM_COL32(c[0], c[1], c[2], 255), 24);
            };
            // everybody above the map: one line, or two when the names are long or many, and smaller when two do not hold them
            std::vector<float> widths;
            for (const Mark &k : marks)
                widths.push_back(wide(k.name) + 2.0f * size);
            const float all = std::accumulate(widths.begin(), widths.end(), 0.0f), room = w * 0.96f;
            const size_t lines = all > room ? 2 : 1, inLine = (marks.size() + lines - 1) / lines;
            float widest = 0;
            for (size_t first = 0; first < marks.size(); first += inLine)
                widest = std::max(widest, std::accumulate(widths.begin() + static_cast<std::ptrdiff_t>(first), widths.begin() + static_cast<std::ptrdiff_t>(std::min(marks.size(), first + inLine)), 0.0f));
            const float fit = std::min(1.0f, room / widest), above = size * fit;
            for (size_t k = 0; k < marks.size(); ++k)
            {
                const size_t first = k / inLine * inLine, last = std::min(marks.size(), first + inLine);
                const auto sum = [&](size_t from, size_t to) { return fit * std::accumulate(widths.begin() + static_cast<std::ptrdiff_t>(from), widths.begin() + static_cast<std::ptrdiff_t>(to), 0.0f); };
                const float x = x0 + (w - sum(first, last) + above) * 0.5f + sum(first, k);
                const float y = y0 + kFrame[1] * py - size * 0.5f - above * (1.0f + 1.25f * static_cast<float>(lines - 1 - k / inLine));
                point(x + above * 0.5f, y + above * 0.55f, marks[k]);
                write(x + above, y, marks[k], above);
            }
            // the game's own marks and its crosshair stand a little right of and below origin + world * zoom / 3000 (measured)
            constexpr float kMarkX = 2.0f, kMarkY = 3.0f;
            std::vector<ImVec4> used; // left, top, right, bottom: the dots first, then the names
            std::vector<std::pair<const Mark *, ImVec2>> shown;
            for (const Mark &k : marks)
            {
                const float gx = rdf(mm::kMapOriginX) + k.at[0] * scale + kMarkX, gy = rdf(mm::kMapOriginY) - k.at[1] * scale + kMarkY;
                if (!k.onMap || !(gx > kFrame[0] && gx < kFrame[2] && gy > kFrame[1] && gy < kFrame[3]))
                    continue;
                const ImVec2 at(x0 + gx * px, y0 + gy * py);
                point(at.x, at.y, k);
                used.push_back(ImVec4(at.x - dot, at.y - dot, at.x + dot, at.y + dot));
                shown.push_back({&k, at});
            }
            for (const auto &[k, at] : shown)
            {
                const float beside = dot + size * 0.4f, width = wide(k->name);
                float x = at.x + beside, y = at.y - size * 0.5f;
                if (x + width > x0 + kFrame[2] * px)
                    x = at.x - beside - width;
                for (size_t again = 0; again < used.size(); ++again) // who stands together: one name under the other
                    for (const ImVec4 &u : used)
                        if (x < u.z && x + width > u.x && y < u.w && y + size > u.y)
                            y = u.w + 1.0f;
                used.push_back(ImVec4(x, y, x + width, y + size));
                write(x, y, *k, size);
            }
        }
    }

    void drawNames()
    {
        core::net::nametags::begin();
        if (!g_on.load(std::memory_order_relaxed))
            return;
        drawMapNames();
        if (sa_clock::nowMsF() - g_lastFrame > 250.0)
            return;
        Tag tags[sa_net::kMaxPlayers];
        std::string names[sa_net::kMaxPlayers];
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            for (int p = 0; p < sa_net::kMaxPlayers; ++p)
                if ((tags[p] = g_tags[p]).on)
                    names[p] = playerName(p);
        }
        const camview::View view = overlaysync::shownView();
        if (!view.ok)
            return;
        for (int p = 0; p < sa_net::kMaxPlayers; ++p)
        {
            const Tag &t = tags[p];
            if (!t.on)
                continue;
            float at[3], sx = 0, sy = 0;
            if (t.foot && overlaysync::shownHead(t.entity, at))
                at[2] += kOverHead;
            else if (overlaysync::shownPosition(t.entity, at))
                at[2] += t.up;
            else
                std::copy(t.at, t.at + 3, at), at[2] += t.up;
            if (!camview::project(view, at, sx, sy))
                continue;
            const auto c = colourOf(p);
            const bool guarded = fight::shielded(p); // grey, blinking, with a shield
            const float fade = std::clamp((kShowWithin - t.away) / 60.0f, 0.35f, 1.0f) * (guarded && std::fmod(sa_clock::nowMsF(), 400.0) > 250.0 ? 0.45f : 1.0f);
            core::net::nametags::draw({p, names[p], sx, sy, t.away, fade, {c[0], c[1], c[2]}, guarded});
        }
    }

    bool playerCondition(uint32_t ped, float &health, float &full, float &armour)
    {
        if (!ped || !g_on.load(std::memory_order_relaxed))
            return false;
        std::lock_guard<std::mutex> lock(g_conditionMutex);
        for (const Condition &c : g_conditions)
            if (c.ped == ped)
                return health = c.health, full = c.full, armour = c.armour, true;
        return false;
    }
    // ---- mods ----
    const PlayerView &playerView(int player)
    {
        static const PlayerView none;
        return player >= 0 && player < sa_net::kMaxPlayers ? g_views[player] : none;
    }
    uint32_t playerColour(int player)
    {
        const auto c = colourOf(player);
        return static_cast<uint32_t>(c[0]) << 16 | static_cast<uint32_t>(c[1]) << 8 | c[2];
    }
    void setNameColour(int player, int32_t rgb)
    {
        if (player >= 0 && player < sa_net::kMaxPlayers)
            g_teamColour[player] = rgb < 0 ? 0 : (rgb & ((1 << 24) - 1)) + 1;
    }
    bool connected() { return ownId() >= 0; }
    bool withOthers()
    {
        if (connected())
            return true;
        if (!g_on.load(std::memory_order_relaxed))
            return false;
        std::lock_guard<std::mutex> lock(g_mutex);
        return g_session && g_session->phase() == sa_net::Phase::Joining && g_session->lost();
    }
    bool missionsHeld() { return g_missionLock; }
    bool canBeHurt() { return connected() && (g_rules & sa_net::PlayersHurt) != 0; }
    double sinceHurt() { return sa_clock::nowMsF() - g_hurtAt; }
    bool hitUnderWay()
    {
        for (const Ghost &g : g_ghosts)
            for (int part = 0; part < 2; ++part)
                if (g.open && (g.asking[part] || g.lost[part] >= 1.0f))
                    return true;
        return false;
    }
    int ownId()
    {
        for (int p = 0; p < sa_net::kMaxPlayers; ++p)
            if (g_views[p].here && g_views[p].self)
                return p;
        return -1;
    }
    bool sendModEvent(const sa_net::ModEvent &e, std::string &why)
    {
        static double room = 60, at = 0; // 30 a second, 60 at once
        const double now = sa_clock::nowMsF();
        room = std::min(60.0, room + (now - at) * 0.03), at = now;
        if (!connected())
            return why = "not connected", false;
        if (room < 1.0)
            return why = "too many messages: 30 a second at most", false;
        room -= 1.0;
        std::lock_guard<std::mutex> lock(g_mutex);
        if (!g_session || !g_session->sendEvent(e))
            return why = "that player is not here, or a number cannot be sent", false;
        return true;
    }
}

// ---- San Andreas' answers to the shared part (core/net/play.h, core/net/multiplayer_page.h) ----
namespace core::host::net
{
    namespace sa = ::gtasa::net;
    // dup-ok: a host function of core/net/play.h, each game has its own
    bool available(std::string &why)
    {
        if (::gtasa::trainer::guestAvailable())
            return true;
        why = "Multiplayer needs the trainer hook (SA_TRAINER=0 switches it off).";
        return false;
    }
    bool playerHere() { return ::gtasa::trainer::playerReady(); }
    // dup-ok: a host function of core/net/play.h, each game has its own
    bool missionRuns() { return sa_guest::onMission() && !sa::g_missionLock; }
    bool storyAway() { return sa::freeroam::noStory(); }
    bool settling() { return sa_guest::rd8(::gtasa::addr::kMenuActive) != 0 || sa_guest::rd8(::gtasa::addr::kFadeValue) > 0; }
    // dup-ok: a host function of core/net/play.h, each game has its own
    uint32_t modSum() { return sa::modSum(); }
    void started(bool) { ::gtasa::achievements::cheatUsed("multiplayer"); }
    // dup-ok: a host function of core/net/play.h, each game has its own
    void say(const std::string &text, float seconds) { seconds > 0.0f ? ::gtasa::trainer::showToast(text, seconds) : ::gtasa::trainer::showToast(text); }
    void chime() { ::gtasa::trainer::playFrontendSound(1); } // the trainer's "on"
    // dup-ok: a host function of core/net/play.h that each game defines once
    // shared-ok: both games hand the question to the shared card (ui/ask_card.h showLead)
    void ask(Question q) { ui::askcard::showLead(std::move(q.title), q.text, q.textPad, q.textTouch, std::move(q.onYes)); }
    void askGone() { ui::askcard::hideCard(); }
    // dup-ok: a host function of core/net/play.h, each game has its own
    bool askUp() { return ui::askcard::cardUp(); }
    // dup-ok: a host function of core/net/play.h, each game has its own
    void greet(sa_net::Session &s, int p)
    {
        sa_net::ModEvent map; // does it have the same streets and houses?
        map.to = static_cast<uint8_t>(p), map.id = sa::crowd::kEventMap, map.count = 2, map.whole = 3;
        map.value[0] = ::gtasa::mapmods::mapSum(), map.value[1] = sa::g_modSum;
        s.sendEvent(map);
        if (sa_net::ModEvent choice; sa::stats::statsChoiceOn())
            sa::stats::greeting(choice, static_cast<uint8_t>(p)), s.sendEvent(choice);
    }
    // dup-ok: a host function of core/net/play.h, each game has its own
    void standing(sa_net::Session &s, double now, bool here)
    {
        if (here)
            for (int p = 0; p < sa_net::kMaxPlayers; ++p) // the dots on the pause menu's map go on
                if (sa_net::PlayerState st; const uint32_t t = s.remote(p, now, st) ? sa::traceOf(sa::g_blips[p]) : 0)
                    sa::writeVec(t + sa::n::kTracePos, st.pos);
    }
    // dup-ok: a host function of core/net/play.h, each game has its own
    void personSeen(int p, float &away, bool &riding)
    {
        away = sa::g_tags[p].away > 0.0f ? sa::g_tags[p].away : -1.0f;
        riding = sa::g_tags[p].riding;
    }
    // dup-ok: a host function of core/net/play.h, each game has its own
    uint8_t rules() { return sa_net::AllRules; }
    bool command(const std::string &verb, const std::string &rest, ps2control::Reply reply) { return sa::gameCommand(verb, rest, std::move(reply)); }
    const char *commandHelp() { return " | ride [SEAT] | out | map | stats [own | same] | clothes [on | off | builds]"; }
}

namespace ui::host::mppage
{
    // the race, the fight, the games of modes/ and of the player's mods (game/sa_lua_modes.h)
    std::vector<GameRow> games()
    {
        namespace lua = ::gtasa::lua;
        using ui::gametext::tagged;
        std::vector<GameRow> r;
        if (lua::racesHere())
            r.push_back({TR_NOOP("Race each other"), "", TR_NOOP("Opens the race menu: ready-made tracks, your map marker, or a track of your own. The others get an invitation."), [] { lua::openRaceMenu(); }});
        if (lua::fightsHere())
            r.push_back({TR_NOOP("Fight each other"), "", TR_NOOP("Opens the fight menu: how many kills, which weapons, which place. The others get an invitation. Weapons, money and place are as before afterwards."),
                         [] { lua::openFightMenu(); }});
        for (const lua::ModeRow &m : lua::modes())
            r.push_back({m.name, m.least == m.most ? tagged("{0} players", {std::to_string(m.most)}) : tagged("{0} to {1} players", {std::to_string(m.least), std::to_string(m.most)}),
                         m.author.empty() ? m.about : tagged("{0} Made by {1}.", {m.about, m.author}), [id = m.id] { lua::openModeMenu(id); }});
        return r;
    }
    std::vector<GameRow> rowsAbout(int) { return {}; }
    // how the others look (sa_net_look.h); free roam: whose stats count (sa_net_stats.h)
    std::vector<GameRow> ownRows()
    {
        namespace stats = ::gtasa::net::stats;
        namespace look = ::gtasa::net::look;
        std::vector<GameRow> rows = {{TR_NOOP("How the others look"), look::theirLooksShown() ? TR_NOOP("Their own CJ") : TR_NOOP("Like your CJ"),
                 TR_NOOP("Their own clothes, hair, tattoos and build, or everybody as your CJ. A skin from F5 is always seen."), [] { look::showTheirLooks(!look::theirLooksShown()); }}};
        if (!stats::statsChoiceOn() || !::gtasa::net::freeroam::freeroamChosen())
            return rows;
        const bool host = ::gtasa::net::ownId() == 0, same = host ? stats::hostWantsSame() : stats::statsAreSame();
        rows.push_back({TR_NOOP("Stats"), same ? TR_NOOP("Same for everyone") : TR_NOOP("Own stats"),
                 host ? TR_NOOP("Same for everyone: equal health, stamina, muscle, driving and weapon skill while you play together. Everyone's own stats come back afterwards.")
                      : TR_NOOP("The host chooses this. Your own stats come back when you leave."),
                 [host, same] {
                     if (host)
                         stats::chooseStats(!same);
                 }});
        return rows;
    }
    std::string whereabouts(int) { return {}; }
    const char *joinHelp() { return TR_NOOP("Joins this game. Your own world stays, the others appear in it."); }
    bool missionsHeld() { return true; }
}

