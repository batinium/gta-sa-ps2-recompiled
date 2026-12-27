// [sa] The trainer's player options (Field Kit > Player): wanted level and "never wanted", infinite armour, health / armour
// regeneration, unstick (clear tasks), eject from the vehicle, instant stop / speed-up, nearest
// vehicle as driver / passenger. Included by sa_trainer.cpp inside its anonymous namespace (after the menu, sa_trainer_menu.inc):
// it uses the trainer's job queue and helpers directly. Wanted level, tasks, seats and the ground height go through the game's
// own script commands (gtasa::script::call: CRunningScript::ProcessOneCommand on the game thread), so they behave as if a
// mission script had run them.
//
// Hooks into the rest of the trainer: plTick() (tickPersistent, game thread, every frame), plRowsTop() / plRowsBottom() (the
// Player page), plCommand() (the `trainer` control command), plInit() (install). SA_TRAINER_PLAYER=0 hides the new rows and
// commands (the wanted rows stay) and never runs plTick: the old behaviour.

        const bool g_plOff = sa_env::off("SA_TRAINER_PLAYER");

        // ---- the game's state used here (SLUS_209.46 v1.03, checked in hidden runs) ----
        constexpr uint32_t kPlWantedLevel = 0x2Cu, kPlChaos = 0x00u; // CWanted (player data +0 -> CWanted *)
        constexpr uint32_t kPlPedSize = 0x810u, kPlVehSize = 0xA80u;
        constexpr uint32_t kPlVehType = 0x5D0u, kPlVehDriver = 0x468u; // eVehicleType (6 train, 11 trailer); driver CPed *
        // CRadar::ms_RadarTrace: 175 tRadarTrace of 0x28 bytes (PC layout: position at +8, blip sprite u8 at +0x24, flags at
        // +0x25 with bit 1 = in use). The map screen's marker is a coordinate blip with sprite 41 (radar_waypoint).
        constexpr uint32_t kPlTraceSize = 0x28u, kPlTraceCount = 175u, kPlTracePos = 0x08u, kPlTraceSprite = 0x24u, kPlTraceFlags = 0x25u;
        constexpr int kPlSpriteWaypoint = 41;
        // script commands
        constexpr uint16_t kOpAlterWanted = 0x010D, kOpClearWanted = 0x0110, kOpSetMaxWanted = 0x01F0, kOpGetMaxWanted = 0x050F;
        constexpr uint16_t kOpWarpIntoCar = 0x036A, kOpWarpAsPassenger = 0x0430; // kOpWarpFromCar: sa_trainer.cpp
        constexpr uint16_t kOpGroundZ = 0x02CE; // kOpClearTasksNow: sa_trainer.cpp

        struct PlayerOpts
        {
            std::atomic<bool> neverWanted{false}, infArmour{false}, regen{false};
            std::atomic<bool> clearBusy{false};
            std::chrono::steady_clock::time_point lastClear, lastRegen;
            uint32_t clears = 0;                // wanted levels cleared by "never wanted" (status)
            // marker teleport without the ground height: frames since arrival (0 = idle), the spot, the last probe's result
            std::atomic<int> probeFrames{0};
            float probeX = 0, probeY = 0, probeGround = 0;
            std::atomic<bool> probeBusy{false};
        } g_pl;
        constexpr float kPlRegenHealth = 4.0f, kPlRegenArmour = 2.0f; // points per second
        constexpr float kPlBoost = 0.3f, kPlBoostMax = 1.6f;          // move speed units (1/50 s): 0.3 = +54 km/h, cap 288 km/h

        uint32_t plWanted(uint32_t ped)
        {
            const uint32_t pd = rdu(ped + kPedPlayerData), w = inRam(pd, 4) ? rdu(pd) : 0u;
            return inRam(w, 0x40) ? w : 0u;
        }
        // a script handle (pool slot << 8 | flags byte), as CPool::GetRef makes it; 0 when the entity is not in the pool
        uint32_t plHandle(uint32_t poolPtr, uint32_t size, uint32_t ent)
        {
            const uint32_t pool = rdu(poolPtr), objs = rdu(pool), flags = rdu(pool + 4), n = rdu(pool + 8);
            if (!inRam(pool, 0x10) || !objs || ent < objs || (ent - objs) % size || n > 0x10000u)
                return 0;
            const uint32_t slot = (ent - objs) / size;
            if (slot >= n || (rd8(flags + slot) & 0x80u))
                return 0;
            return slot << 8 | rd8(flags + slot);
        }
        uint32_t plPedHandle(uint32_t ped) { return plHandle(addr::kPedPoolPtr, kPlPedSize, ped); }
        uint32_t plVehHandle(uint32_t veh) { return plHandle(addr::kVehPoolPtr, kPlVehSize, veh); }
        using script::Arg;

        void plSaveState()
        {
            settings::setState({{"trainer.never_wanted", g_pl.neverWanted.load() ? "1" : "0"},
                                {"trainer.infinite_armour", g_pl.infArmour.load() ? "1" : "0"},
                                {"trainer.regen", g_pl.regen.load() ? "1" : "0"}});
        }
        void plInit()
        {
            g_pl.neverWanted = settings::state("trainer.never_wanted") == "1";
            g_pl.infArmour = settings::state("trainer.infinite_armour") == "1";
            g_pl.regen = settings::state("trainer.regen") == "1";
        }

        // ---- wanted level ----
        // Never wanted: the game's maximum wanted level is 0 (plTickNever) and any level that still appears is cleared
        // (CLEAR_WANTED_LEVEL), so no star stays on the HUD and no police are sent. Off: the story's maximum again.
        void plSetNeverWanted(bool on, bool quiet = false)
        {
            if (g_pl.neverWanted.load() == on)
                return;
            g_pl.neverWanted = on;
            plSaveState();
            if (!quiet)
                toast(on ? "Never wanted on" : "Never wanted off");
        }
        // More stars than the story allows so far (public issue 72): the game's maximum is raised only while they are there. It is the
        // story's again when the stars are down to it (time, a spray shop, death, arrest), in every save, when the trainer may not work,
        // and at once when a script or a cheat sets another one, which then stays. SA_TRAINER_STARS=0: as before, stops at the maximum.
        const bool g_plStars = !g_plOff && sa_env::defaultOn("SA_TRAINER_STARS");
        struct MaxStars
        {
            uint32_t stars = 0, chaos = 0;
            static MaxStars now() { return {rdu(addr::kMaxWantedStars), rdu(addr::kMaxWantedChaos)}; }
            void put() const
            {
                wr32(addr::kMaxWantedStars, stars);
                wr32(addr::kMaxWantedChaos, chaos);
            }
            bool operator==(const MaxStars &o) const { return stars == o.stars && chaos == o.chaos; }
        };
        constexpr MaxStars kMostStars{6u, 0x1AF4u};
        struct // the game thread's
        {
            bool on = false, given = false, hidden = false; // given: the stars have been set; hidden: a save is being written
            MaxStars story, raised;
        } g_stars;
        // "Never wanted": the maximum is 0 while it is on, what the game had or a script sets meanwhile is kept for the time after it and
        // for every save (a save with 0 in it leaves the player without police for good)
        struct // the game thread's
        {
            bool zero = false; // the 0 is there
            MaxStars story;    // 0 stars: not known, the save itself had a 0
        } g_never;
        void plHideStars()
        {
            if (g_never.zero && g_never.story.stars && !MaxStars::now().stars)
                g_never.story.put(); // plTickNever takes it back once the save is written
            if (!g_stars.on || g_stars.hidden || !(MaxStars::now() == g_stars.raised))
                return;
            g_stars.story.put();
            g_stars.hidden = true;
        }
        void plDropStars() // the story's maximum again, unless the game has set one of its own since
        {
            if (g_stars.on && !g_stars.hidden && MaxStars::now() == g_stars.raised)
                g_stars.story.put();
            g_stars = {};
        }
        void plTickStars(uint32_t ped)
        {
            if (!g_stars.on)
                return;
            if (g_stars.hidden && MaxStars::now() == g_stars.story) // the save is written
                g_stars.raised.put();
            g_stars.hidden = false;
            const uint32_t w = plWanted(ped);
            if (!(MaxStars::now() == g_stars.raised))
                g_stars = {};
            else if (g_stars.given && w && rdu(w + kPlWantedLevel) <= g_stars.story.stars)
                plDropStars();
        }
        void plGiveMax() // "never wanted" is off or may not work
        {
            if (g_never.zero && !MaxStars::now().stars)
                (g_never.story.stars ? g_never.story : kMostStars).put();
            g_never = {};
        }
        void plTickNever()
        {
            if (!g_pl.neverWanted.load())
                return plGiveMax();
            plDropStars();
            if (const MaxStars m = MaxStars::now(); m.stars)
            {
                g_never.story = m;
                MaxStars{}.put();
            }
            g_never.zero = true;
        }
        void plForgetStars() { g_stars = {}, g_never = {}; }
        // a new game begins with its own maximum (a load: starsAfterLoad)
        PS2Runtime::RecompiledFunction g_origWantedStatics = nullptr;
        PS2_GUEST_CC void wantedStaticsHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (ctx->pc == addr::kFnWantedStatics)
                plForgetStars();
            g_origWantedStatics(rdram, ctx, runtime);
        }
        void plTickWanted(uint32_t ped)
        {
            const auto now = std::chrono::steady_clock::now();
            const uint32_t w = plWanted(ped);
            if (!w || (rdu(w + kPlWantedLevel) == 0 && rdu(w + kPlChaos) == 0))
                return;
            if (now - g_pl.lastClear < std::chrono::milliseconds(200) || g_pl.clearBusy.exchange(true))
                return;
            g_pl.lastClear = now;
            ++g_pl.clears;
            if (!script::call(kOpClearWanted, {Arg::integer(0)}, [](const script::Result &) { g_pl.clearBusy = false; }))
                g_pl.clearBusy = false;
        }
        void plForbidden()
        {
            plDropStars();
            plGiveMax(); // the switch stays on: the 0 comes back when the trainer may work
        }
        // level 0 clears it; above 0 "never wanted" goes off first (its maximum of 0 would cap the new level)
        void plSetWanted(int level, ps2control::Reply reply = nullptr)
        {
            if (g_forbidden.load())
                return refuseAction(reply);
            level = std::clamp(level, 0, 6);
            auto finish = [level, reply](const script::Result &r) {
                const uint32_t ped = playerPed(), w = ped ? plWanted(ped) : 0u;
                const int now = w ? static_cast<int>(rdu(w + kPlWantedLevel)) : -1;
                if (!r.ok)
                {
                    toast("Wanted level: failed (" + r.error + ")");
                    if (reply)
                        reply("error " + r.error);
                    return;
                }
                toast(level ? fmt<256>("Wanted level: %d", now) : std::string("Wanted level cleared"));
                if (reply)
                    reply(fmt<256>("ok wanted=%d", now));
            };
            if (!playerPed())
            {
                if (reply)
                    reply(kNoPed);
                return;
            }
            bool queued;
            if (level == 0)
                queued = script::call(kOpClearWanted, {Arg::integer(0)}, finish);
            else
            {
                plSetNeverWanted(false);
                auto give = [level, finish] {
                    return script::call(kOpAlterWanted, {Arg::integer(0), Arg::integer(level)}, [finish](const script::Result &r) {
                        g_stars.given = true;
                        finish(r);
                    });
                };
                // the maximum is read on the game thread
                queued = script::call(kOpGetMaxWanted, {Arg::out()}, [level, give, finish](const script::Result &) {
                    plGiveMax();
                    if (!g_plStars)
                        return void(give());
                    plDropStars();
                    const MaxStars story = MaxStars::now();
                    if (static_cast<uint32_t>(level) <= story.stars)
                        return void(give());
                    script::call(kOpSetMaxWanted, {Arg::integer(level)}, [story, give, finish](const script::Result &r) {
                        if (!r.ok)
                            return finish(r);
                        g_stars.story = story;
                        g_stars.raised = MaxStars::now();
                        g_stars.on = true;
                        give();
                    });
                });
            }
            if (!queued && reply)
                reply("error script layer unavailable");
        }

        void mkTick(); // the marker teleport's per-frame step (below)

        // after a marker teleport at a guessed height: every 10 frames GET_GROUND_Z_FOR_3D_COORD until it answers (3 s at most); a
        // character below that ground (inside a hill) is put on top of it, one that is above it simply falls
        void plTickProbe(uint32_t ped)
        {
            const int f = g_pl.probeFrames.fetch_add(1);
            if (f > 180)
            {
                g_pl.probeFrames = 0;
                return;
            }
            if (f % 10 || g_pl.probeBusy.exchange(true))
                return;
            const float x = g_pl.probeX, y = g_pl.probeY;
            const bool q = script::call(kOpGroundZ, {Arg::real(x), Arg::real(y), Arg::real(1000.0f), Arg::out()}, [x, y](const script::Result &r) {
                g_pl.probeBusy = false;
                const float gz = r.ok && !r.out.empty() ? r.out[0].asFloat() : 0.0f;
                if (!(gz > -100.0f && gz < 1500.0f && gz != 0.0f) || !g_pl.probeFrames.load())
                    return;
                g_pl.probeFrames = 0;
                g_pl.probeGround = gz;
                const uint32_t p = playerPed();
                if (p && rdf(posAddr(p) + 8) < gz - 0.5f)
                    teleport(x, y, gz + 1.0f, nullptr, "map marker");
            });
            if (!q)
                g_pl.probeBusy = false;
            (void)ped;
        }

        // ---- health / armour (game thread, every frame) ----
        void plTick()
        {
            if (g_plOff || g_forbidden.load())
                return;
            if (g_pl.neverWanted.load() || g_pl.infArmour.load() || g_pl.regen.load()) // [sa] achievements: a switch that keeps changing the game
                gtasa::achievements::cheatUsed("trainer switch on");
            const uint32_t ped = playerPed();
            if (!ped)
                return;
            plTickNever();
            plTickStars(ped);
            const float hp = rdf(ped + kPedHealth);
            const auto now = std::chrono::steady_clock::now();
            const float dt = std::clamp(std::chrono::duration<float>(now - g_pl.lastRegen).count(), 0.0f, 0.1f);
            g_pl.lastRegen = now;
            if (hp > 0.0f) // never brings a dead player back
            {
                if (g_pl.infArmour.load() && rdf(ped + kPedArmour) < 100.0f)
                    wrf(ped + kPedArmour, 100.0f);
                if (g_pl.regen.load())
                {
                    const float maxHp = rdf(ped + kPedMaxHealth), ar = rdf(ped + kPedArmour);
                    if (maxHp > 0.0f && hp < maxHp)
                        wrf(ped + kPedHealth, std::min(maxHp, hp + kPlRegenHealth * dt));
                    if (ar < 100.0f)
                        wrf(ped + kPedArmour, std::min(100.0f, ar + kPlRegenArmour * dt));
                }
            }
            if (g_pl.neverWanted.load())
                plTickWanted(ped);
            if (g_pl.probeFrames.load() > 0)
                plTickProbe(ped);
            mkTick();
        }

        // ---- actions (jobs on the game thread) ----
        void plReply(const ps2control::Reply &reply, const std::string &m, const std::string &toastText = "")
        {
            if (!toastText.empty())
                toast(toastText);
            if (reply)
                reply(m);
        }
        // CLEAR_CHAR_TASKS_IMMEDIATELY on the player: stops whatever animation / task holds the character (stuck in a fall, an
        // entry animation, a mission pose)
        void plUnstick(ps2control::Reply reply = nullptr)
        {
            post([reply](Game &) {
                const uint32_t ped = playerPed(), h = ped ? plPedHandle(ped) : 0u;
                if (!h)
                    return plReply(reply, kNoPed), std::string("ok");
                if (!script::call(kOpClearTasksNow, {Arg::integer(static_cast<int32_t>(h))}, [reply](const script::Result &r) {
                        plReply(reply, r.ok ? "ok" : "error " + r.error, r.ok ? "Player unstuck (tasks cleared)" : "Unstick failed");
                    }))
                    plReply(reply, "error script layer unavailable");
                return std::string("ok");
            });
        }
        // WARP_CHAR_FROM_CAR_TO_COORD: out of the vehicle at once, 2.5 m to its left (the driver's side), a little above the ground
        void plEject(ps2control::Reply reply = nullptr, const char *said = "Ejected from the vehicle")
        {
            post([reply, said](Game &) {
                const uint32_t ped = playerPed();
                uint32_t veh = 0;
                if (!ped || !inVehicle(ped, veh))
                    return plReply(reply, "error not in a vehicle", "Not in a vehicle"), std::string("ok");
                const uint32_t m = rdu(veh + 0x14), h = plPedHandle(ped);
                if (!inRam(m, 0x40) || !h)
                    return plReply(reply, "error vehicle has no matrix"), std::string("ok");
                const float x = rdf(m + 0x30) - 2.5f * rdf(m + 0x00), y = rdf(m + 0x34) - 2.5f * rdf(m + 0x04), z = rdf(m + 0x38) + 0.5f;
                if (!script::call(kOpWarpFromCar, {Arg::integer(static_cast<int32_t>(h)), Arg::real(x), Arg::real(y), Arg::real(z)},
                                  [reply, said](const script::Result &r) {
                                      plReply(reply, r.ok ? "ok" : "error " + r.error, r.ok ? said : "Eject failed");
                                  }))
                    plReply(reply, "error script layer unavailable");
                return std::string("ok");
            });
        }
        // instant stop: the vehicle's (or the character's) move and turn speed to zero; speed-up: +54 km/h along its heading
        void plSpeed(bool boost, ps2control::Reply reply = nullptr)
        {
            post([boost, reply](Game &) {
                const uint32_t ped = playerPed();
                uint32_t veh = 0;
                if (!ped)
                    return std::string(kNoPed);
                const bool driving = inVehicle(ped, veh);
                if (!boost)
                {
                    for (uint32_t off : {0x44u, 0x48u, 0x4Cu, 0x50u, 0x54u, 0x58u})
                        wrf((driving ? veh : ped) + off, 0.0f);
                    toast("Instant stop");
                    return std::string("ok");
                }
                if (!driving)
                    return toast("Not in a vehicle"), std::string("error not in a vehicle");
                const uint32_t m = rdu(veh + 0x14);
                if (!inRam(m, 0x40))
                    return std::string("error vehicle has no matrix");
                const float f[3] = {rdf(m + 0x10), rdf(m + 0x14), rdf(m + 0x18)};
                const float along = rdf(veh + 0x44) * f[0] + rdf(veh + 0x48) * f[1] + rdf(veh + 0x4C) * f[2];
                const float s = std::min(kPlBoostMax, std::max(0.0f, along) + kPlBoost);
                for (int i = 0; i < 3; ++i)
                    wrf(veh + 0x44u + 4u * i, f[i] * s);
                toast(gt::tagged("Speed-up: {0} km/h", {fmt<48>("%.0f", s * 180.0f)}));
                return fmt<256>("ok speed=%.0f", s * 180.0f);
            }, std::move(reply));
        }

        // ---- map marker ----
        bool plMarker(float &x, float &y, float &z)
        {
            if (!addr::kRadarTrace)
                return false;
            for (uint32_t i = 0; i < kPlTraceCount; ++i)
            {
                const uint32_t t = addr::kRadarTrace + i * kPlTraceSize;
                if ((rd8(t + kPlTraceFlags) & 0x02u) && rd8(t + kPlTraceSprite) == static_cast<uint32_t>(kPlSpriteWaypoint))
                {
                    x = rdf(t + kPlTracePos), y = rdf(t + kPlTracePos + 4), z = rdf(t + kPlTracePos + 8);
                    return std::isfinite(x) && std::isfinite(y) && std::fabs(x) < 4000.0f && std::fabs(y) < 4000.0f;
                }
            }
            return false;
        }
        // [sa] Teleport to the map marker, with a ground height that does not depend on guessing. The marker is only x, y; the
        // collision around it is usually not streamed in yet, and then GET_GROUND_Z_FOR_3D_COORD answers 0 (or -100): a teleport at
        // a guessed height dropped the player through the hill or from 100 m. Now:
        //   1. the area around the marker is streamed in (CStreaming::LoadScene) and the player (or the vehicle) is taken to
        //      kMkHold (700 m, above every hill and roof) over it, where it is held at rest every frame (no fall, no physics);
        //   2. every 8 frames REQUEST_COLLISION (04E4) and GET_GROUND_Z_FOR_3D_COORD (02CE) from 1000 m ask the game for the ground
        //      below, a roof or a hilltop included (the highest solid surface);
        //   3. the answer counts when 3 asks in a row agree within 0.6 (a half-streamed area gives a lower floor first); then the
        //      player is put 1 m above it (a vehicle 1.5 m), at rest, and let go;
        //      An answer below -1 is the seabed (over the sea the query returns the bed): the water surface is at 0, so the player goes
        //      to z 2 and swims (an inland lake with a bed above -1 is treated as ground: CJ stands on its bed, 1 m under the surface).
        //   4. no answer within 7 s: nothing to hit: the sea surface (z 2) and the old after-check (plTickProbe) lifts the player
        //      onto the ground if one appears within 3 s after all.
        // Refused while the player is inside an interior (the map marker is outdoors). SA_TRAINER_MARKER_OLD=1: the earlier
        // version (LoadScene at 20 m, one ground query, arrival at 20 m when it failed).
        constexpr float kMkHold = 700.0f, kMkSeabed = -1.0f, kMkSeaZ = 2.0f;
        struct MarkerTp
        {
            bool active = false, veh = false, busy = false;
            float x = 0, y = 0, lastGz = 0;
            uint32_t ent = 0, seq = 0;
            int frames = 0, stable = 0, answers = 0, invalid = 0;
            std::chrono::steady_clock::time_point started;
            ps2control::Reply reply;
        } g_mk; // game thread only
        std::atomic<uint32_t> g_mkDone{0}, g_mkSea{0};
        float g_mkLastGround = 0.0f;
        std::string g_mkLast = "none";

        void mkFinish(const std::string &msg, bool ok)
        {
            g_mk.active = false;
            g_mkLast = msg;
            if (g_mk.reply)
                g_mk.reply(ok ? "ok " + msg : "error " + msg);
            g_mk.reply = nullptr;
        }
        // game thread, every frame (plTick)
        void mkTick()
        {
            MarkerTp &m = g_mk;
            if (!m.active)
                return;
            const uint32_t ped = playerPed();
            uint32_t veh = 0;
            const bool driving = ped && inVehicle(ped, veh);
            const uint32_t ent = driving ? veh : ped;
            if (!ped || ent != m.ent)
                return mkFinish("player changed vehicle or died during the marker teleport", false);
            ++m.frames;
            tpRest(ent);
            const uint32_t mx = rdu(ent + 0x14);
            if (inRam(mx, 0x40) && rdf(mx + 0x38) < kMkHold - 0.5f)
                tpPlace(ent, m.x, m.y, kMkHold);
            const bool timeout = std::chrono::steady_clock::now() - m.started > std::chrono::seconds(7);
            if (timeout)
            {
                // nothing to stand on: the open sea (or a collision that never came): the surface, then the old after-check
                ++g_mkSea;
                const float tx = m.x, ty = m.y;
                g_pl.probeX = tx, g_pl.probeY = ty;
                g_pl.probeFrames = 1;
                const int frames = m.frames;
                mkFinish(fmt<256>("no ground at %.0f, %.0f after %d frames: sea level (z 2)", tx, ty, frames), true);
                teleport(tx, ty, kMkSeaZ, nullptr, "map marker"); // the safe teleport puts the player / vehicle there
                return;
            }
            if (m.busy || m.frames % 8 != 2)
                return;
            m.busy = true;
            const uint32_t seq = m.seq;
            const float x = m.x, y = m.y;
            script::call(kOpRequestCollision, {Arg::real(x), Arg::real(y)}, [](const script::Result &) {});
            const bool queued = script::call(kOpGroundZ, {Arg::real(x), Arg::real(y), Arg::real(1000.0f), Arg::out()}, [seq, x, y](const script::Result &r) {
                MarkerTp &mm = g_mk;
                if (!mm.active || mm.seq != seq)
                    return;
                mm.busy = false;
                ++mm.answers;
                const float gz = r.ok && !r.out.empty() ? r.out[0].asFloat() : 0.0f;
                if (!(std::isfinite(gz) && gz != 0.0f && gz > -99.0f && gz < 900.0f))
                {
                    ++mm.invalid;
                    mm.stable = 0;
                    return;
                }
                mm.stable = std::fabs(gz - mm.lastGz) < 0.6f && mm.stable > 0 ? mm.stable + 1 : 1;
                mm.lastGz = gz;
                if (mm.stable < 3)
                    return;
                // below sea level it is the seabed (the game's ground query answers with it over the sea, -20 .. -90): the water
                // surface is at 0 there, so go to 2 m above it and swim, never to the bed (drowning)
                const bool sea = gz < kMkSeabed;
                const float clear = mm.veh ? 1.5f : 1.0f;
                g_mkLastGround = gz;
                ++(sea ? g_mkSea : g_mkDone);
                const std::string msg = fmt<256>("map marker %.0f, %.0f %s=%.1f frames=%d", x, y, sea ? "seabed" : "ground", gz, mm.frames);
                mkFinish(msg, true); // the hold ends here; the safe teleport (area, vehicle, collision, its own hold) does the move
                teleport(x, y, sea ? kMkSeaZ : gz + clear, nullptr, "map marker");
            });
            if (!queued)
            {
                m.busy = false;
                mkFinish("script layer unavailable", false);
            }
        }

        // the earlier version (SA_TRAINER_MARKER_OLD=1): streams the map around the marker (CStreaming::LoadScene), asks the game
        // for the ground height there (GET_GROUND_Z_FOR_3D_COORD from high up), then the normal teleport (outside, vehicle included)
        void plTeleportMarkerOld(ps2control::Reply reply, float x, float y)
        {
            postSteps([x, y, reply](Game &g, uint32_t, int stage) {
                if (!playerPed())
                    return done(kNoPed);
                if (stage == 0)
                {
                    wrf(g.scratch + 0, x);
                    wrf(g.scratch + 4, y);
                    wrf(g.scratch + 8, 20.0f);
                    return call(addr::kFnLoadScene, g.scratch);
                }
                if (!script::call(kOpGroundZ, {Arg::real(x), Arg::real(y), Arg::real(1000.0f), Arg::out()}, [x, y, reply](const script::Result &r) {
                        float gz = r.ok && !r.out.empty() ? r.out[0].asFloat() : 0.0f;
                        const bool found = r.ok && gz > -100.0f && gz < 1500.0f && gz != 0.0f;
                        if (found)
                        {
                            teleport(x, y, gz + 1.0f, [reply, gz](const std::string &m) {
                                if (reply)
                                    reply(m + fmt<256>(" ground=%.1f", gz));
                            }, "map marker");
                            return;
                        }
                        teleport(x, y, 20.0f, [x, y, reply](const std::string &m) {
                            if (m.rfind("ok", 0) == 0)
                            {
                                g_pl.probeX = x, g_pl.probeY = y;
                                g_pl.probeFrames = 1;
                            }
                            plReply(reply, m + " ground=pending");
                        }, "map marker");
                    }))
                    plReply(reply, "error script layer unavailable");
                return done();
            });
        }
        void plTeleportMarker(ps2control::Reply reply)
        {
            float x = 0, y = 0, z = 0;
            if (!plMarker(x, y, z))
                return plReply(reply, addr::kRadarTrace ? "error no marker on the map" : "error marker unavailable on this build",
                               addr::kRadarTrace ? "No marker on the map: set one on the pause menu map (Circle)" : "Map marker: unavailable");
            static const bool old = sa_env::is1("SA_TRAINER_MARKER_OLD");
            if (old)
                return plTeleportMarkerOld(std::move(reply), x, y);
            if (rdu(addr::kCurrArea) != 0u)
                return plReply(reply, "error inside an interior: leave it first (the map marker is outdoors)", "Leave the interior first: the map marker is outdoors");
            if (g_mk.active)
                return plReply(reply, "error a marker teleport is running", "");
            // the area around the marker (LoadScene) and the move to the hold height are the safe teleport's job (CPed::Teleport /
            // the vehicle's remove-place-add, area and streaming); when it has run, mkTick takes over the holding and asking
            teleport(x, y, kMkHold, [x, y, reply](const std::string &m) {
                if (m.rfind("ok", 0) != 0)
                {
                    if (reply)
                        reply(m);
                    return;
                }
                post([x, y, reply](Game &) {
                    const uint32_t ped = playerPed();
                    if (!ped)
                    {
                        if (reply)
                            reply(kNoPed);
                        return std::string("ok");
                    }
                    uint32_t veh = 0;
                    const bool driving = inVehicle(ped, veh);
                    MarkerTp &mk = g_mk;
                    mk = MarkerTp{};
                    mk.active = true;
                    mk.x = x, mk.y = y;
                    mk.ent = driving ? veh : ped;
                    mk.veh = driving;
                    mk.seq = ++g_tpSeq;
                    mk.started = std::chrono::steady_clock::now();
                    mk.reply = reply;
                    return std::string("ok");
                });
            }, "map marker: finding the ground");
        }

        // ---- nearest vehicle ----
        // The nearest vehicle within 150 m that is not the player's own, not a train or trailer, and (driver) has nobody at the
        // wheel. Driver: WARP_CHAR_INTO_CAR; passenger: WARP_CHAR_INTO_CAR_AS_PASSENGER (first free seat). Already in a vehicle: out
        // of it first (WARP_CHAR_FROM_CAR_TO_COORD).
        uint32_t plNearestVehicle(uint32_t ped, bool driver)
        {
            const uint32_t pool = rdu(addr::kVehPoolPtr), objs = rdu(pool), flags = rdu(pool + 4), n = rdu(pool + 8);
            if (!inRam(pool, 0x10) || !inRam(objs, 4) || n > 0x1000u)
                return 0;
            uint32_t cur = 0;
            inVehicle(ped, cur);
            const uint32_t pp = posAddr(ped);
            const float px = rdf(pp), py = rdf(pp + 4), pz = rdf(pp + 8);
            uint32_t best = 0;
            float bestD = 150.0f * 150.0f;
            for (uint32_t i = 0; i < n; ++i)
            {
                if (rd8(flags + i) & 0x80u)
                    continue;
                const uint32_t v = objs + i * kPlVehSize;
                if (v == cur || !inRam(v, kPlVehSize))
                    continue;
                const uint32_t type = rdu(v + kPlVehType);
                if (type == 6u || type == 11u || type > 11u)
                    continue;
                if (driver && rdu(v + kPlVehDriver))
                    continue;
                const uint32_t m = rdu(v + 0x14);
                if (!inRam(m, 0x40))
                    continue;
                const float dx = rdf(m + 0x30) - px, dy = rdf(m + 0x34) - py, dz = rdf(m + 0x38) - pz;
                const float d = dx * dx + dy * dy + dz * dz;
                if (d < bestD)
                    bestD = d, best = v;
            }
            return best;
        }
        void plEnterNearest(bool driver, ps2control::Reply reply = nullptr)
        {
            post([driver, reply](Game &) {
                const uint32_t ped = playerPed(), ph = ped ? plPedHandle(ped) : 0u;
                if (!ph)
                    return plReply(reply, kNoPed), std::string("ok");
                const uint32_t v = plNearestVehicle(ped, driver), vh = v ? plVehHandle(v) : 0u;
                if (!vh)
                    return plReply(reply, "error no vehicle within 150 m", "No vehicle nearby"), std::string("ok");
                const int model = static_cast<int16_t>(rd16(v + 0x22));
                const char *vn = itemName(lists::vehicles(), model);
                const std::string name = vn ? vn : fmt<256>("model %d", model);
                auto enter = [driver, ph, vh, reply, name] {
                    auto fin = [reply, name, driver](const script::Result &r) {
                        const uint32_t p = playerPed();
                        uint32_t now = 0;
                        const bool in = p && inVehicle(p, now);
                        if (!r.ok || !in)
                            return plReply(reply, "error " + (r.ok ? std::string("not seated") : r.error), "Could not enter " + name);
                        plReply(reply, fmt<256>("ok vehicle %08x %s", now, driver ? "driver" : "passenger"),
                                (driver ? "Driving: " : "Passenger: ") + name);
                    };
                    const bool q = driver ? script::call(kOpWarpIntoCar, {Arg::integer(static_cast<int32_t>(ph)), Arg::integer(static_cast<int32_t>(vh))}, fin)
                                          : script::call(kOpWarpAsPassenger,
                                                         {Arg::integer(static_cast<int32_t>(ph)), Arg::integer(static_cast<int32_t>(vh)), Arg::integer(-1)}, fin);
                    if (!q)
                        plReply(reply, "error script layer unavailable");
                };
                uint32_t cur = 0;
                if (inVehicle(ped, cur))
                {
                    const uint32_t pp = posAddr(ped);
                    if (!script::call(kOpWarpFromCar, {Arg::integer(static_cast<int32_t>(ph)), Arg::real(rdf(pp)), Arg::real(rdf(pp + 4)), Arg::real(rdf(pp + 8) + 1.0f)},
                                      [enter](const script::Result &) { enter(); }))
                        plReply(reply, "error script layer unavailable");
                }
                else
                    enter();
                return std::string("ok");
            });
        }

        // ---- the Player page ----
        void plRowsTop(std::vector<Row> &rows, const Status &s)
        {
            (void)s;
            if (g_plOff)
                return;
            rows.push_back(toggle("Infinite armour", g_pl.infArmour.load(), [] {
                g_pl.infArmour = !g_pl.infArmour.load();
                plSaveState();
                toast(g_pl.infArmour.load() ? "Infinite armour on" : "Infinite armour off");
            }));
            rows.push_back(toggle("Health and armour regen", g_pl.regen.load(), [] {
                g_pl.regen = !g_pl.regen.load();
                plSaveState();
                toast(g_pl.regen.load() ? "Regeneration on" : "Regeneration off");
            }));
        }
        void plRowsBottom(std::vector<Row> &rows, const Status &s)
        {
            if (!g_plOff)
                rows.push_back(toggle("Never wanted", g_pl.neverWanted.load(), [] { plSetNeverWanted(!g_pl.neverWanted.load()); }));
            rows.push_back(info("Wanted level now", std::to_string(s.wanted)));
            rows.push_back(number("Set the wanted level", g_mv.wanted, 1, 0, 6, [] { plSetWanted(g_mv.wanted); }));
            rows.push_back(action("Clear the wanted level", [] { plSetWanted(0); }));
            if (g_plOff)
                return;
            rows.push_back(action("Unstick (clear tasks)", [] { plUnstick(); }));
            rows.push_back(action("Eject from the vehicle", [] { plEject(); }));
            rows.push_back(action("Instant stop", [] { plSpeed(false); }));
            rows.push_back(action("Instant speed-up", [] { plSpeed(true); }));
            rows.push_back(action("Nearest vehicle: drive it", [] { plEnterNearest(true); }));
            rows.push_back(action("Nearest vehicle: as passenger", [] { plEnterNearest(false); }));
        }

        // ---- `trainer` control command verbs; true when handled ----
        bool plCommand(const std::string &verb, const char *r, const ps2control::Reply &reply)
        {
            int i1 = 0;
            if (verb == "wanted" && std::sscanf(r, "%d", &i1) == 1)
                return plSetWanted(i1, reply), true;
            if (verb == "neverwanted" && std::sscanf(r, "%d", &i1) == 1)
                return plSetNeverWanted(i1 != 0), reply("ok"), true;
            if (g_plOff)
                return false;
            if (verb == "player") // state of the player options
            {
                const uint32_t ped = playerPed(), w = ped ? plWanted(ped) : 0u;
                float x = 0, y = 0, z = 0;
                const bool mk = plMarker(x, y, z);
                reply(fmt<256>("ok neverwanted=%d maxapplied=%d prevmax=%d clears=%u wanted=%d chaos=%d infarmour=%d regen=%d probe=%d ground=%.1f marker=%s mk=%s done=%u sea=%u active=%d",
                          g_pl.neverWanted.load() ? 1 : 0, g_never.zero ? 1 : 0, g_never.story.stars ? static_cast<int>(g_never.story.stars) : -1, g_pl.clears,
                          w ? static_cast<int>(rdu(w + kPlWantedLevel)) : -1, w ? static_cast<int>(rdu(w + kPlChaos)) : -1,
                          g_pl.infArmour.load() ? 1 : 0, g_pl.regen.load() ? 1 : 0, g_pl.probeFrames.load(), g_pl.probeGround, mk ? fmt<256>("%.1f,%.1f,%.1f", x, y, z).c_str() : "none", g_mkLast.c_str(), g_mkDone.load(), g_mkSea.load(), g_mk.active ? 1 : 0));
                return true;
            }
            if (verb == "infarmour" && std::sscanf(r, "%d", &i1) == 1)
                return g_pl.infArmour = i1 != 0, plSaveState(), reply("ok"), true;
            if (verb == "regen" && std::sscanf(r, "%d", &i1) == 1)
                return g_pl.regen = i1 != 0, plSaveState(), reply("ok"), true;
            if (verb == "unstick")
                return plUnstick(reply), true;
            if (verb == "eject")
                return plEject(reply), true;
            if (verb == "stop")
                return plSpeed(false, reply), true;
            if (verb == "boost")
                return plSpeed(true, reply), true;
            if (verb == "marker")
                return plTeleportMarker(reply), true;
            if (verb == "nearveh")
                return plEnterNearest(std::strstr(r, "pass") == nullptr, reply), true;
            // debug (SA_TRAINER_DEBUG=1): findf X Y: guest addresses where the float X is followed by the float Y (first 16)
            if (verb == "findf" && sa_env::isSet("SA_TRAINER_DEBUG"))
            {
                float a = 0, b = 0;
                if (std::sscanf(r, "%f %f", &a, &b) != 2)
                    return reply("error usage: trainer findf X Y"), true;
                std::string out = "ok";
                int found = 0;
                for (uint32_t p = addr::kGuestRamLow; p + 8 <= kRamSize && found < 16; p += 4)
                    if (std::fabs(rdf(p) - a) < 0.01f && std::fabs(rdf(p + 4) - b) < 0.01f)
                        out += fmt<256>(" %08x", p), ++found;
                return reply(out), true;
            }
            return false;
        }
