// [sa] Vehicle features for host-drawn PC cars: see sa_vehfeat.h.
//
// The game state (SLUS_209.46 v1.03; CVehicle, pool item 0xA80 bytes, CPool at *0x66B91C; read from a live game):
//   +0x14 matrix pointer (RwMatrix: right, forward, up, position), +0x22 model index, +0x44 move speed (units per 1/50 s)
//   +0x430 vehicle flags (8 bytes, the PC game's bit order): byte 0 bit 5 handbrake, bit 6 lights on; byte 5 bit 7
//          siren / alarm on (SWITCH_CAR_SIREN 0397 sets it)
//   +0x468 driver ped, +0x49C front wheel angle (rad, + left), +0x4A4 gas pedal (-1 reversing .. 1), +0x4A8 brake
//   pedal (0..1), +0x4BC gear (byte; 0 = reverse / neutral), +0x5D0 vehicle type (0 car, 1 monster truck, 2 quad,
//   3 heli, 4 plane, 5 boat, 6 train, 9 bike, 10 BMX, 11 trailer)
//   automobiles (types 0-4, 7, 8, 11): CDamageManager at +0x5E0 (as the PC game's at +0x5A0): +0x05 wheels, +0x09 doors
//   (bytes), +0x10 light status (2 bits per light: front left, front right, rear right, rear left; non-zero = broken;
//   crashes also set bit 8, meaning unknown), +0x14 panels (4 bits each); +0x8C4 bit 0: taxi light on (SET_TAXI_LIGHTS
//   0216 toggles it).
//   CCamera matrix at 0x6FEEB0 (right, forward, up, position); Players[0].m_pPed at 0x7095D0.
#include "game/sa_vehfeat.h"
#include "game/sa_guest.h" // guest RAM bounds
#include "util/clock.h" // sa_clock::nowNs
#include "game/sa_addr.h" // [sa] game addresses (cleanup F1: the named constants of this file)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_diag.h" // [sa] plugin health (docs/REPORTING.md)

#include "game/sa_paintjobs.h"
#include "game/sa_trainer.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "util/settings_rows.h" // settings::Rows
#include "ps2_runtime.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace sa::vehfeat
{
    namespace
    {
        using ::gtasa::addr::kVehPoolPtr;                                              // src/game/sa_addr.h
        constexpr uint32_t kVehSize = 0xA80u;
        using ::gtasa::addr::worldrender::world::kCamMatrix, ::gtasa::addr::worldrender::world::kPlayerPed; // TheCamera's matrix, Players[0].m_pPed
        constexpr uint32_t kFlags = 0x430u, kDriver = 0x468u, kSteer = 0x49Cu, kGas = 0x4A4u, kBrake = 0x4A8u, kGear = 0x4BCu,
                           kType = 0x5D0u, kDamageLights = 0x5F0u, kAutoFlags = 0x8C4u;

        bool g_master = true; // SA_VEHFEAT=0: nothing
        std::atomic<bool> g_on[F_COUNT] = {true, true, true, true, true, false};
        const char *kNames[F_COUNT] = {"steer", "lights", "indicators", "sirens", "glow", "fog"};

        int64_t nowUs() { return sa_clock::nowNs() / 1000; } // util/clock.h (steady_clock ns, truncated to us as before)

        // ---- guest reads (game thread: vehicleFrame) -----------------------------------------------------------------
        const uint8_t *g_ram = nullptr;
        using sa_guest::inRamMasked; // the bound of reads at a & PS2_RAM_MASK: sa_guest.h
        uint32_t ru32(uint32_t a)
        {
            uint32_t v = 0;
            if (inRamMasked(a, 4))
                std::memcpy(&v, g_ram + (a & PS2_RAM_MASK), 4);
            return v;
        }
        float rf(uint32_t a)
        {
            float v = 0.0f;
            if (inRamMasked(a, 4))
                std::memcpy(&v, g_ram + (a & PS2_RAM_MASK), 4);
            return std::isfinite(v) ? v : 0.0f;
        }
        uint8_t ru8(uint32_t a) { return inRamMasked(a, 1) ? g_ram[a & PS2_RAM_MASK] : 0; }

        // ---- the vehicle pool, once a chain (vehicleFrame) -----------------------------------------------------
        struct Snap
        {
            uint32_t addr = 0;
            int16_t model = -1;
            float R[3], F[3], U[3], P[3], vel[3];
            float steer = 0, gas = 0, brake = 0;
            uint8_t gear = 0, type = 0, flags[8] = {};
            uint32_t driver = 0, lights = 0;
            bool taxi = false;
            int signal = 0, paintjob = 0; // Ind::mode; paintjobs::indexOf
        };
    }
    struct Frame
    {
        std::vector<Snap> cars;
        float camF[3] = {0, 1, 0}, camP[3] = {0, 0, 0};
        uint32_t player = 0;
        int64_t us = 0;
        uint64_t number = 0; // which capture
    };
    namespace
    {
        int64_t g_signalsUs = 0; // game thread: when the turn signals were last looked after

        // turn signals: per vehicle (auto for traffic), the player's from the keys / the command
        struct Ind
        {
            int mode = 0;          // 0 off, 1 left, 2 right, 3 hazard
            bool autoSet = false;  // set by the steering (traffic): cleared once the wheel is straight for a while
            float peak = 0.0f;     // the player's: the steering's furthest point since the signal went on
            int64_t straightSince = 0;
            int64_t seen = 0;
        };
        std::unordered_map<uint32_t, Ind> g_ind;
        std::atomic<int> g_playerMode{0}; // set by keys / command; the refresh applies it to the player's car
        std::atomic<int> g_cmdMode{-1};   // `vehfeat ind ...` (a press), -1 none
        bool g_keyPrev[3] = {false, false, false};

        // diagnostics
        std::atomic<uint64_t> g_asked{0}, g_matched{0}, g_missed{0}, g_modelRejects{0};
        // [sa] The proof that a chain's vehicles are those it was drawn from: a car whose matrix in another Frame is the one
        // it was drawn with, and not in its own chain's (the last kRecent frames are kept for this with SA_VEHFEAT_FRAMECHECK=1). A part
        // that leans on its own (a bike, the suspension) is off in every frame and is not counted. [offset + kRecent / 2]
        constexpr int kRecent = 8;
        constexpr double kExactAxis = 0.002, kExactDepth = 0.02; // of the same frame
        const std::vector<Snap> kNone;
        std::mutex g_recentMutex;
        std::shared_ptr<const Frame> g_recentFrames[kRecent];
        std::atomic<uint64_t> g_offFrame{0}, g_inexact{0}, g_offBy[kRecent]{};
        std::atomic<float> g_worstAxis{0.0f}, g_worstDepth{0.0f};
        bool frameCheck()
        {
            static const bool on = sa_env::is1("SA_VEHFEAT_FRAMECHECK");
            return on;
        }
        std::mutex g_diagMutex;
        std::string g_lastMatch = "none";
        std::unordered_map<uint32_t, std::pair<int64_t, Car>> g_recent; // `vehfeat cars`: what the drawer got lately

        int keySetting(int i)
        {
            static const char *keys[3] = {"controls.k_signal_left", "controls.k_signal_right", "controls.k_hazard"};
            return settings::value(keys[i]);
        }

        void pollKeys()
        {
            const int cmd = g_cmdMode.exchange(-1);
            if (cmd >= 0)
                g_playerMode = cmd;
            const bool blocked = ps2control::gameInputBlocked() || gtasa::trainer::locksGame(); // [sa] + the F5 menu's lock
            for (int i = 0; i < 3; ++i)
            {
                const int k = keySetting(i);
                // (not while a menu has the keys: the trainer's text search types them)
                const bool down = !blocked && k != 0 && !gtasa::trainer::menuTakesKey(k) && ps2control::keyDown(k);
                if (down && !g_keyPrev[i])
                {
                    const int want = i + 1; // 1 left, 2 right, 3 hazard
                    g_playerMode = g_playerMode.load() == want ? 0 : want;
                }
                g_keyPrev[i] = down;
            }
        }

        // turn signals of the cars seen; the player's signal goes off when he leaves the car
        void stepSignals(const Frame &f, int64_t now)
        {
            pollKeys();
            bool playerDriving = false;
            for (const Snap &s : f.cars)
                playerDriving |= s.driver && s.driver == f.player;
            if (!playerDriving)
                g_playerMode = 0;
            for (const Snap &s : f.cars)
            {
                Ind &in = g_ind[s.addr];
                in.seen = now;
                const bool player = s.driver && s.driver == f.player;
                const float st = s.steer;
                if (player)
                {
                    const int want = g_playerMode.load();
                    if (want != in.mode || in.autoSet)
                    {
                        in.mode = want;
                        in.autoSet = false;
                        in.peak = 0.0f;
                    }
                    // a left / right signal cancels itself once the wheel has turned that way and come back
                    if (in.mode == 1 || in.mode == 2)
                    {
                        const float along = in.mode == 1 ? st : -st;
                        in.peak = std::max(in.peak, along);
                        if (in.peak > 0.25f && along < 0.05f)
                        {
                            in.mode = 0;
                            g_playerMode = 0;
                        }
                    }
                    continue;
                }
                if (!s.driver)
                {
                    if (in.autoSet)
                        in.mode = 0;
                    continue;
                }
                // traffic: on while the wheels are turned into a corner, off a second after they are straight again
                if (std::fabs(st) > 0.18f)
                {
                    in.mode = st > 0 ? 1 : 2;
                    in.autoSet = true;
                    in.straightSince = 0;
                }
                else if (in.autoSet && in.mode)
                {
                    if (std::fabs(st) < 0.08f)
                    {
                        if (!in.straightSince)
                            in.straightSince = now;
                        else if (now - in.straightSince > 1200000)
                        {
                            in.mode = 0;
                            in.autoSet = false;
                        }
                    }
                    else
                        in.straightSince = 0;
                }
            }
            if (g_ind.size() > 512)
                for (auto it = g_ind.begin(); it != g_ind.end();)
                    it = now - it->second.seen > 5000000 ? g_ind.erase(it) : std::next(it);
        }

        void readVehicles(Frame &out)
        {
            for (int i = 0; i < 3; ++i)
            {
                out.camF[i] = rf(kCamMatrix + 0x10u + 4u * i);
                out.camP[i] = rf(kCamMatrix + 0x30u + 4u * i);
            }
            out.player = ru32(kPlayerPed);
            const uint32_t pool = ru32(kVehPoolPtr);
            if (!inRamMasked(pool, 20))
                return;
            const uint32_t objs = ru32(pool), map = ru32(pool + 4);
            const int32_t size = static_cast<int32_t>(ru32(pool + 8));
            if (size <= 0 || size > 4096 || !inRamMasked(objs, uint32_t(size) * kVehSize) || !inRamMasked(map, uint32_t(size)))
                return;
            for (int32_t i = 0; i < size; ++i)
            {
                if (ru8(map + uint32_t(i)) & 0x80u)
                    continue;
                const uint32_t v = objs + uint32_t(i) * kVehSize;
                const uint32_t mat = ru32(v + 0x14u);
                if (!inRamMasked(mat, 0x40))
                    continue;
                Snap s;
                s.addr = v;
                s.model = static_cast<int16_t>(ru32(v + 0x20u) >> 16);
                for (int k = 0; k < 3; ++k)
                {
                    s.R[k] = rf(mat + 4u * k);
                    s.F[k] = rf(mat + 0x10u + 4u * k);
                    s.U[k] = rf(mat + 0x20u + 4u * k);
                    s.P[k] = rf(mat + 0x30u + 4u * k);
                    s.vel[k] = rf(v + 0x44u + 4u * k);
                }
                for (int k = 0; k < 8; ++k)
                    s.flags[k] = ru8(v + kFlags + uint32_t(k));
                s.driver = ru32(v + kDriver);
                s.steer = rf(v + kSteer);
                s.gas = rf(v + kGas);
                s.brake = rf(v + kBrake);
                s.gear = ru8(v + kGear);
                s.type = ru8(v + kType);
                const bool automobile = s.type <= 4 || s.type == 7 || s.type == 8 || s.type == 11;
                s.lights = automobile ? ru32(v + kDamageLights) : 0u;
                s.taxi = automobile && (ru8(v + kAutoFlags) & 1u) != 0;
                s.paintjob = sa::paintjobs::indexOf(g_ram, v);
                out.cars.push_back(s);
            }
        }

        // the turn signals' state machine (every 8 ms at most), and each car's signal
        void signals(Frame &out)
        {
            const int64_t now = out.us;
            const bool due = now - g_signalsUs >= 8000;
            if (due)
            {
                g_signalsUs = now;
                stepSignals(out, now);
            }
            for (Snap &s : out.cars)
                if (const auto it = g_ind.find(s.addr); it != g_ind.end())
                    s.signal = it->second.mode;
        }
        float dot3(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

        void fill(const Frame &f, const Snap &s, Car &out)
        {
            const int64_t now = f.us; // (one time for all parts of the car)
            out.addr = s.addr;
            out.model = s.model;
            out.steer = s.steer;
            out.player = s.driver && s.driver == f.player;
            out.paintjob = s.paintjob;
            const float fwdSpeed = dot3(s.vel, s.F) * 50.0f; // m/s along the car
            const bool handbrake = (s.flags[0] & 0x20u) != 0;
            // [sa] BRAKELAMPS: the brake lamps as the game lights its own cars (CVehicle::DoVehicleLights 0x17D660 and
            // DoTailLightEffect 0x17D210 test the same three things): brake pedal above 0, handbrake off and a driver in the
            // seat. A parked car without a driver stays dark. SA_VEHFEAT_BRAKE_OLD=1: the pedal
            // above 0.1 or the handbrake with a driver, as before (lit on empty parked cars)
            static const bool brakeOld = sa_env::is1("SA_VEHFEAT_BRAKE_OLD");
            out.brake = brakeOld ? (s.brake > 0.1f || (handbrake && s.driver)) : (s.brake > 0.0f && !handbrake && s.driver);
            out.reverse = s.driver && (s.gas < -0.05f || (s.gear == 0 && fwdSpeed < -0.5f));
            out.lights = (s.flags[0] & 0x40u) != 0;
            out.siren = (s.flags[5] & 0x80u) != 0;
            out.taxiLight = s.taxi;
            for (int i = 0; i < 4; ++i)
                out.lightBroken[i] = ((s.lights >> (2 * i)) & 3u) != 0;
            out.sirenTime = static_cast<float>(double(now % 100000000) / 1e6);
            out.blinkLeft = out.blinkRight = false;
            out.signal = 0;
            if (s.signal)
            {
                const bool lit = (now % 700000) < 380000;
                const int m = s.signal;
                out.signal = m;
                out.blinkLeft = lit && (m == 1 || m == 3);
                out.blinkRight = lit && (m == 2 || m == 3);
            }
        }
    }

    bool on(Feature f) { return g_master && f >= 0 && f < F_COUNT && g_on[f].load(std::memory_order_relaxed); }

    uint64_t modelRejects() { return g_modelRejects.load(); }

    std::shared_ptr<const Frame> vehicleFrame(const uint8_t *ram)
    {
        if (!g_master || !ram)
            return nullptr;
        g_ram = ram;
        auto f = std::make_shared<Frame>();
        f->us = nowUs();
        readVehicles(*f);
        signals(*f);
        static uint64_t number = 0;
        f->number = ++number;
        if (frameCheck())
        {
            std::lock_guard<std::mutex> lock(g_recentMutex);
            g_recentFrames[number % kRecent] = f;
        }
        return f;
    }

    namespace
    {
        struct MatchError
        {
            double axis, depth, at; // at: the vehicle's depth in the frame
        };
        MatchError matchError(const Frame &f, const Snap &s, const double a[3], double d)
        {
            const float rel[3] = {s.P[0] - f.camP[0], s.P[1] - f.camP[1], s.P[2] - f.camP[2]};
            const double pd = dot3(f.camF, rel);
            return {std::fabs(a[0] - dot3(f.camF, s.R)) + std::fabs(a[1] - dot3(f.camF, s.F)) + std::fabs(a[2] - dot3(f.camF, s.U)), std::fabs(d - pd), pd};
        }
        void noteInexact(const Frame &own, const Snap &car, const double a[3], double d, double score)
        {
            ++g_inexact;
            int64_t offset = 0;
            std::lock_guard<std::mutex> lock(g_recentMutex);
            for (const auto &f : g_recentFrames)
                for (const Snap &s : f ? f->cars : kNone)
                    if (s.addr == car.addr)
                        if (const MatchError e = matchError(*f, s, a, d); e.axis <= kExactAxis && e.depth <= kExactDepth && e.axis * 10.0 + e.depth < score)
                        {
                            score = e.axis * 10.0 + e.depth;
                            offset = int64_t(f->number) - int64_t(own.number);
                        }
            if (offset == 0)
                return;
            ++g_offFrame;
            ++g_offBy[std::clamp<int64_t>(offset + kRecent / 2, 0, kRecent - 1)];
        }
    }

    bool carFor(const Frame *drawn, const Frame *queued, const double wrow[4], Car &out, int wantModel)
    {
        static const bool modelCheck = sa_env::defaultOn("SA_VEHFEAT_MODELCHECK");
        if (!g_master || (!drawn && !queued))
            return false;
        ++g_asked;
        const double k = std::sqrt(wrow[0] * wrow[0] + wrow[1] * wrow[1] + wrow[2] * wrow[2]);
        if (!(k > 1e-6) || !std::isfinite(wrow[3]))
        {
            ++g_missed;
            return false;
        }
        const double a[3] = {wrow[0] / k, wrow[1] / k, wrow[2] / k}, d = wrow[3] / k;
        const Snap *best = nullptr;
        const Frame *from = nullptr;
        double bestScore = 1e30, bestAxis = 0, bestDepth = 0;
        for (const Frame *f : {drawn, queued})
            for (const Snap &s : f ? f->cars : kNone)
            {
                const auto [axis, depth, pd] = matchError(*f, s, a, d);
                const double speed = std::sqrt(dot3(s.vel, s.vel)) * 50.0;
                if (axis > 0.15 || depth > 2.0 + 0.05 * std::fabs(pd) + 0.1 * speed)
                    continue;
                if (modelCheck && wantModel >= 0 && s.model != wantModel)
                {
                    g_modelRejects.fetch_add(1, std::memory_order_relaxed);
                    continue; // [sa] a vehicle of another model at about the same place
                }
                const double score = axis * 10.0 + depth;
                if (score < bestScore)
                {
                    bestScore = score;
                    best = &s;
                    from = f;
                    bestAxis = axis;
                    bestDepth = depth;
                }
            }
        if (!best)
        {
            ++g_missed;
            return false;
        }
        ++g_matched;
        fill(*from, *best, out);
        if (frameCheck() && (bestAxis > kExactAxis || bestDepth > kExactDepth))
            noteInexact(*from, *best, a, d, bestScore);
        g_worstAxis = std::max(g_worstAxis.load(), float(bestAxis));
        g_worstDepth = std::max(g_worstDepth.load(), float(bestDepth));
        {
            std::lock_guard<std::mutex> lock(g_diagMutex);
            if (g_recent.size() < 256 || g_recent.count(out.addr))
                g_recent[out.addr] = {nowUs(), out};
        }
        if (out.player)
        {
            char t[200];
            std::snprintf(t, sizeof(t), "player car %08x model %d: scale %.3f axis err %.4f depth err %.3f (depth %.2f)", best->addr, best->model, k,
                          bestAxis, bestDepth, d);
            std::lock_guard<std::mutex> lock(g_diagMutex);
            g_lastMatch = t;
        }
        return true;
    }

    void registerSettings()
    {
        using settings::Type;
        struct Row
        {
            Feature f;
            const char *key, *label, *help, *env;
        };
        const Row rows[] = {
            {F_STEER, "vehicles.steering_wheel", "Steering wheel", "PC cars that have a steering wheel part (movsteer) turn it with the front wheels.", "SA_VEHFEAT_STEER"},
            {F_LIGHTS, "vehicles.lights", "Brake, reverse and tail lights",
             "Brake, reverse and head lamps work on PC car models.", "SA_VEHFEAT_LIGHTS"},
            {F_INDICATORS, "vehicles.indicators", "Turn signals",
             "Turn signals, on PC car models from mods only.", "SA_VEHFEAT_INDICATORS"},
            {F_SIRENS, "vehicles.sirens", "Emergency light bars", "Police, ambulance and fire PC models flash their light bars while the siren is on.",
             "SA_VEHFEAT_SIRENS"},
            {F_GLOW, "vehicles.light_glow", "Light glow", "A soft glow around lit brake, reverse, turn signal and emergency lamps.", "SA_VEHFEAT_GLOW"},
            {F_FOG, "vehicles.fog_lights", "Fog lights", "Fog lamps (where a PC model has them) come on with the headlights.", "SA_VEHFEAT_FOG"},
        };
        const settings::Rows features{"Game", "Vehicle features"}; // util/settings_rows.h
        for (const Row &r : rows)
        {
            const Feature f = r.f;
            features.toggle(r.key, r.label, r.help, r.f == F_FOG ? 0 : 1, r.env, [f](int v) { g_on[f] = v != 0; });
        }
        struct KeyRow
        {
            const char *key, *label, *help;
            int def;
        };
        const KeyRow keys[] = {
            {"controls.k_signal_left", "Turn signal left", "In a car: left turn signal on / off (cancels itself after the turn).", platform::KEY_COMMA},
            {"controls.k_signal_right", "Turn signal right", "In a car: right turn signal on / off (cancels itself after the turn).", platform::KEY_PERIOD},
            {"controls.k_hazard", "Hazard lights", "In a car: all turn signals on / off.", platform::KEY_SLASH},
        };
        const settings::Rows signals{"Keyboard & mouse", "Turn signals"};
        for (const KeyRow &k : keys)
        {
            settings::Spec s = signals.spec(k.key, k.label, k.help, Type::Key, k.def);
            s.optional = true;
            settings::add(s);
        }
    }

    void install(PS2Runtime &)
    {
        if (sa_env::off("SA_VEHFEAT"))
            g_master = false;
        gtasa::diag::health::add("vehfeat", "PC car lamps, turn signals, steering wheel (SA_VEHFEAT=0: off)", g_master,
                                 [] { g_master = false; });
        // vehfeat [status | clear | cars | FEATURE on|off | ind left|right|hazard|off]
        ps2control::addCommand("vehfeat", [](const std::string &args, ps2control::Reply reply) {
            for (int f = 0; f < F_COUNT; ++f)
            {
                const std::string n = kNames[f];
                if (args == n + " on" || args == n + " off")
                {
                    g_on[f] = args == n + " on";
                    return reply("ok");
                }
            }
            if (args == "clear") // the counters, for a test
            {
                g_asked = g_matched = g_missed = g_modelRejects = g_offFrame = g_inexact = 0;
                for (auto &n : g_offBy)
                    n = 0;
                g_worstAxis = g_worstDepth = 0.0f;
                return reply("ok");
            }
            if (args.rfind("ind ", 0) == 0)
            {
                const std::string m = args.substr(4);
                const int v = m == "left" ? 1 : m == "right" ? 2 : m == "hazard" ? 3 : m == "off" ? 0 : -1;
                if (v < 0)
                    return reply("error usage: vehfeat ind left|right|hazard|off");
                g_cmdMode = v;
                return reply("ok");
            }
            if (args == "cars") // the vehicles drawn in the last second, with what the drawer used
            {
                std::string out = "ok";
                const int64_t now = nowUs();
                std::lock_guard<std::mutex> lock(g_diagMutex);
                for (auto it = g_recent.begin(); it != g_recent.end();)
                {
                    if (now - it->second.first > 1000000)
                    {
                        it = g_recent.erase(it);
                        continue;
                    }
                    const Car &c = it->second.second;
                    char b[200];
                    std::snprintf(b, sizeof(b), " ;; %08x model %d%s steer %.2f brake %d reverse %d lights %d siren %d taxi %d signal %s broken %d%d%d%d", c.addr, c.model,
                                  c.player ? " (player)" : "", c.steer, c.brake, c.reverse, c.lights, c.siren, c.taxiLight,
                                  c.signal == 1 ? "left" : c.signal == 2 ? "right" : c.signal == 3 ? "hazard" : "off",
                                  c.lightBroken[0], c.lightBroken[1], c.lightBroken[2], c.lightBroken[3]);
                    out += b;
                    ++it;
                }
                return reply(out);
            }
            std::string out = std::string("ok ") + (g_master ? "on" : "off (SA_VEHFEAT=0)");
            for (int f = 0; f < F_COUNT; ++f)
                out += std::string(" ") + kNames[f] + "=" + (g_on[f] ? "1" : "0");
            char b[160];
            std::snprintf(b, sizeof(b), " asked=%llu matched=%llu missed=%llu player_signal=%d", (unsigned long long)g_asked.load(),
                          (unsigned long long)g_matched.load(), (unsigned long long)g_missed.load(), g_playerMode.load());
            out += b;
            std::snprintf(b, sizeof(b), " off_frame=%llu inexact=%llu worst_axis=%.4f worst_depth=%.3f", (unsigned long long)g_offFrame.load(), (unsigned long long)g_inexact.load(), g_worstAxis.load(), g_worstDepth.load());
            out += b;
            for (int i = 0; i < kRecent; ++i)
                if (g_offBy[i])
                    out += " by" + std::to_string(i - kRecent / 2) + "=" + std::to_string(g_offBy[i].load());
            {
                std::lock_guard<std::mutex> lock(g_diagMutex);
                out += " ;; " + g_lastMatch;
            }
            reply(out);
        });
    }
}
