// [sa] Experimental page of the trainer: "Start a mission" (replay mode). Included by sa_trainer.cpp inside its anonymous namespace
// (needs toast / fmt / post / postSteps / teleport / giveWeapon / readStatus). Documentation: docs/TRAINER.md, section "Experimental".
//
// How the game starts a story mission: the main script (MAIN.SCM, read from the disc into ScriptSpace 0x6B1FF0) sets its global
// ONMISSION flag, shows the title and runs command 0417 LOAD_AND_LAUNCH_MISSION_INTERNAL <index>; the game then reads the mission's
// script from MAIN.SCM into the mission block and starts it as a thread. The mission passes / fails by writing the main script's
// global variables itself. "Replay mode" therefore (1) refuses to start while ONMISSION is set, (2) backs up the memory card
// (deduplicated, capped), (3) snapshots the main script's global variable block and the player's money / health / weapons /
// position, (4) blocks memory card writes while the mission runs, (5) puts everything back when the mission thread ends or on
// "Abort mission & restore". Advance mode (keeping what the mission wrote) is not offered: see docs/TRAINER.md.
namespace quest
{
    constexpr uint32_t kScriptIsMission = 0xDCu;
    constexpr uint32_t kWeaponSlots = 13, kWeaponSize = 0x1Cu;

    bool enabled() { static const bool on = sa_env::defaultOn("SA_TRAINER_EXPERIMENTAL"); return on; }

    struct Mission
    {
        int idx;
        const char *title;
    };
    // The game's mission table index (the operand of 0417) and the title the game shows. Only story missions that start from the
    // plain trigger flow are listed; those started with parameters (races, side jobs with a vehicle) are not.
    const std::vector<Mission> kLosSantos = {
        {11, "Big Smoke"}, {12, "Ryder"}, {13, "Tagging up Turf"}, {14, "Cleaning the Hood"}, {15, "Drive-Thru"},
        {16, "Nines and AK's"}, {17, "Drive-By"}, {18, "Sweet's Girl"}, {19, "Cesar Vialpando"}, {20, "Los Sepulcros"},
        {21, "Doberman"}, {22, "Burning Desire"}, {23, "Gray Imports"}, {24, "Home Invasion"}, {25, "Catalyst"},
        {26, "Robbing Uncle Sam"}, {27, "OG Loc"}, {28, "Running Dog"}, {29, "Wrong Side of the Tracks"}, {30, "Just Business"},
        {31, "Life's a Beach"}, {32, "Madd Dogg's Rhymes"}, {33, "Management Issues"}, {34, "House Party"},
        {36, "High Stakes, Low-rider"}, {37, "Reuniting the Families"}, {38, "The Green Sabre"}};
    const std::vector<Mission> kBadlands = {{39, "Badlands"}, {45, "King in Exile"}, {46, "Body Harvest"}, {47, "Are you going to San Fierro?"}};
    const std::vector<Mission> kSanFierro = {
        {49, "Wear Flowers in your Hair"}, {50, "Deconstruction"}, {51, "555 WE TIP"}, {52, "Snail Trail"}, {53, "Mountain Cloud Boys"},
        {54, "Ran Fa Li"}, {55, "Lure"}, {56, "Amphibious Assault"}, {57, "The Da Nang Thang"}, {58, "Photo Opportunity"},
        {59, "Jizzy"}, {60, "Outrider"}, {61, "Ice Cold Killa"}, {62, "Toreno's Last Flight"}, {63, "Yay Ka-Boom-Boom"},
        {64, "Pier 69"}, {65, "T-Bone Mendez"}, {66, "Mike Toreno"}, {67, "Zeroing In"}, {68, "Test Drive"},
        {69, "Customs Fast Track"}, {70, "Puncture Wounds"}, {71, "Back to School"}};
    const std::vector<Mission> kDesert = {
        {72, "Air Raid"}, {73, "Supply Lines..."}, {74, "New Model Army"}, {75, "Monster"}, {76, "Highjack"}, {77, "Interdiction"},
        {78, "Verdant Meadows"}, {79, "N.O.E."}, {80, "Stowaway"}, {81, "Black Project"}, {82, "Green Goo"}, {83, "Learning to Fly"}};
    const std::vector<Mission> kVenturas = {
        {84, "Fender Ketchup"}, {85, "Explosive Situation"}, {86, "You've had your Chips"}, {87, "Fish in a Barrel"}, {88, "Don Peyote"},
        {89, "Intensive Care"}, {90, "The Meat Business"}, {91, "Freefall"}, {92, "Saint Mark's Bistro"}, {93, "Misappropriation"},
        {94, "High Noon"}, {96, "Architectural Espionage"}, {97, "Key to her Heart"}, {98, "Dam and Blast"}, {99, "Cop Wheels"},
        {100, "Up, Up and Away!"}, {101, "Breaking the Bank at Caligula's"}};
    const std::vector<Mission> kBackLs = {
        {95, "Madd Dogg"}, {102, "A Home In The Hills"}, {103, "Vertical Bird"}, {104, "Home Coming"}, {105, "Cut Throat Business"},
        {106, "Beat Down on B Dup"}, {107, "Grove 4 Life"}, {108, "Riot"}, {109, "Los Desperados"}, {110, "End Of The Line"}};
    const std::vector<Mission> kSide = {{117, "Trucking"}, {118, "Quarry"}, {128, "Blood Ring"}, {129, "Kickstart"}, {131, "Courier"}};
    struct Group
    {
        const char *name;
        const std::vector<Mission> *list;
    };
    const Group kGroups[] = {{"Los Santos", &kLosSantos}, {"Badlands", &kBadlands}, {"San Fierro", &kSanFierro},
                             {"Desert", &kDesert},        {"Las Venturas", &kVenturas}, {"Back to Los Santos", &kBackLs},
                             {"Side jobs (untested)", &kSide}};
    constexpr int kGroupCount = 7;
    const char *titleOf(int idx)
    {
        for (const Group &g : kGroups)
            for (const Mission &m : *g.list)
                if (m.idx == idx)
                    return m.title;
        return "?";
    }

    // ---- script image geometry (from the header of the main script, read at run time) ----
    struct Geom
    {
        uint32_t globalsEnd = 0, mainSize = 0, missions = 0, onMissionOfs = 0;
        bool ok = false;
    };
    uint32_t ru32(uint32_t a) // unaligned (the script header's operands are byte packed)
    {
        uint32_t v = 0;
        if (g_ram && inRam(a, 4))
            std::memcpy(&v, g_ram + a, 4);
        return v;
    }
    Geom geom()
    {
        Geom g;
        const uint32_t seg1 = ru32(addr::kScriptSpace + 3); // first command: GOTO <segment 1>; the variables lie between
        if (seg1 < 16 || seg1 > 0x20000 || rd8(addr::kScriptSpace) != 0x02)
            return g;
        const uint32_t seg2 = ru32(addr::kScriptSpace + seg1 + 3);
        if (seg2 < seg1 || seg2 > 1024u * 1024u) // a size (1 MB into ScriptSpace), not a guest address
            return g;
        g.globalsEnd = seg1;
        g.mainSize = ru32(addr::kScriptSpace + seg2 + 8);
        g.missions = ru32(addr::kScriptSpace + seg2 + 16);
        g.onMissionOfs = rdu(addr::kOnMissionOfsVar);
        g.ok = g.mainSize > 0 && g.mainSize < 0x30D40 && g.missions > 0 && g.missions < 400 && g.onMissionOfs > 8 && g.onMissionOfs + 4 <= seg1;
        return g;
    }
    bool onMissionNow(const Geom &g) { return ru32(addr::kScriptSpace + g.onMissionOfs) != 0; }
    // an active script that is a mission thread (bIsMission), 0 when there is none
    uint32_t missionScript()
    {
        uint32_t s = rdu(addr::kActiveScripts);
        for (int i = 0; i < 100 && inRam(s, 0xE0); ++i, s = rdu(s))
            if (rd8(s + kScriptIsMission))
                return s;
        return 0;
    }

    // ---- prerequisite hint: the main script's own trigger. Before 0417 <idx> it runs  IF $flow == N  /  $ONMISSION = 1 ; the same bytes
    // are read from the loaded script, nothing is stored here. Only a hint (a mismatch is a warning, never a refusal). ----
    struct Prereq
    {
        bool known = false;
        uint32_t var = 0;
        int32_t want = 0;
    };
    Prereq prereqOf(int idx)
    {
        static std::map<int, Prereq> cache;
        auto it = cache.find(idx);
        if (it != cache.end())
            return it->second;
        Prereq pr;
        const Geom g = geom();
        if (g.ok && g_ram)
        {
            const uint8_t *img = g_ram + addr::kScriptSpace;
            const uint32_t n = g.mainSize;
            const uint16_t onm = static_cast<uint16_t>(g.onMissionOfs);
            for (uint32_t h = g.globalsEnd + 8; h + 6 < n && !pr.known; ++h)
            {
                if (img[h] != 0x17 || img[h + 1] != 0x04)
                    continue;
                int v = -1;
                if (img[h + 2] == 0x04)
                    v = img[h + 3];
                else if (img[h + 2] == 0x05)
                    v = static_cast<int16_t>(img[h + 3] | img[h + 4] << 8);
                if (v != idx)
                    continue;
                for (uint32_t p = h >= 90 ? h - 90 : 0; p + 7 <= h; ++p)
                {
                    // 0004 $ONMISSION = 1
                    if (!(img[p] == 0x04 && img[p + 1] == 0x00 && img[p + 2] == 0x02 && img[p + 3] == (onm & 0xFF) && img[p + 4] == (onm >> 8) &&
                          img[p + 5] == 0x04 && img[p + 6] == 0x01))
                        continue;
                    if (p < 7 + 7 || img[p - 7] != 0x4D || img[p - 6] != 0x00 || img[p - 5] != 0x01) // 004D GOTO_IF_FALSE <int32>
                        continue;
                    const uint32_t c = p - 7;
                    // 0038 $var == small number (int8: 7 bytes, int16: 8 bytes)
                    for (uint32_t len : {7u, 8u})
                    {
                        if (c < len)
                            continue;
                        const uint8_t *q = img + c - len;
                        if (q[0] != 0x38 || q[1] != 0x00 || q[2] != 0x02)
                            continue;
                        if (len == 7 && q[5] == 0x04)
                            pr = {true, static_cast<uint32_t>(q[3] | q[4] << 8), static_cast<int8_t>(q[6])};
                        else if (len == 8 && q[5] == 0x05)
                            pr = {true, static_cast<uint32_t>(q[3] | q[4] << 8), static_cast<int16_t>(q[6] | q[7] << 8)};
                        if (pr.known)
                            break;
                    }
                    if (pr.known)
                        break;
                }
            }
        }
        cache[idx] = pr;
        return pr;
    }
    int32_t globalAt(uint32_t ofs) { return static_cast<int32_t>(ru32(addr::kScriptSpace + ofs)); }

    // ---- SHA-256 (backup deduplication): sa_util::Sha256 (util/sha256.h) ----
    using sa_util::Sha256;

    // ---- memory card backup: one folder <data>/backups/trainer-missions/<YYYYmmdd-HHMMSS>-<hash8>/mc0 (+ hash.txt) ----
    namespace fs = std::filesystem;
    constexpr size_t kBackupKeep = 5;                          // newest distinct backups kept
    constexpr uintmax_t kBackupMaxBytes = 512ull << 20;        // total size cap (the newest backup is always kept)
    fs::path cardRoot()
    {
        const PS2Runtime::IoPaths &p = PS2Runtime::getIoPaths();
        fs::path root = p.mcRoot;
        if (root.empty())
        {
            std::error_code ec;
            root = !p.elfDirectory.empty() ? p.elfDirectory / "mc0" : fs::current_path(ec) / "mc0";
        }
        return root.lexically_normal();
    }
    std::string hashCard(const fs::path &root, uintmax_t *bytes = nullptr)
    {
        std::vector<fs::path> files;
        std::error_code ec;
        for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
            if (it->is_regular_file(ec))
                files.push_back(it->path());
        std::sort(files.begin(), files.end());
        Sha256 sh;
        uintmax_t total = 0;
        for (const fs::path &f : files)
        {
            const std::string rel = fs::relative(f, root, ec).generic_string();
            sh.update(reinterpret_cast<const uint8_t *>(rel.data()), rel.size());
            const uint8_t z = 0;
            sh.update(&z, 1);
            std::ifstream in(f, std::ios::binary);
            char b[65536];
            while (in.read(b, sizeof b) || in.gcount() > 0)
            {
                sh.update(reinterpret_cast<const uint8_t *>(b), static_cast<size_t>(in.gcount()));
                total += static_cast<uintmax_t>(in.gcount());
            }
        }
        if (bytes)
            *bytes = total;
        return sh.hex();
    }
    std::string backupRootName() { return "trainer-missions"; }
    // returns a one-line result; `path` gets the backup folder name (new or reused); empty string in `error` on success
    struct BackupResult
    {
        bool ok = false, reused = false;
        std::string name, error;
    };
    BackupResult backupCard()
    {
        BackupResult r;
        try
        {
            const fs::path card = cardRoot();
            std::error_code ec;
            if (!fs::is_directory(card, ec))
            {
                r.ok = true; // no card folder: nothing to protect
                r.name = "(no memory card folder yet)";
                return r;
            }
            const fs::path dir = card.parent_path() / "backups" / backupRootName();
            fs::create_directories(dir, ec);
            uintmax_t bytes = 0;
            const std::string hash = hashCard(card, &bytes);
            // an existing backup with the same content is reused (newest first)
            std::vector<fs::path> existing;
            for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec))
                if (it->is_directory(ec) && fs::exists(it->path() / "hash.txt", ec))
                    existing.push_back(it->path());
            std::sort(existing.begin(), existing.end(), std::greater<fs::path>());
            for (const fs::path &b : existing)
            {
                std::ifstream in(b / "hash.txt");
                std::string h;
                in >> h;
                if (h == hash)
                {
                    r.ok = r.reused = true;
                    r.name = b.filename().string();
                    return r;
                }
            }
            char stamp[32];
            const std::time_t now = std::time(nullptr);
            std::tm tm{};
#if defined(_WIN32)
            localtime_s(&tm, &now);
#else
            localtime_r(&now, &tm);
#endif
            std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);
            r.name = std::string(stamp) + "-" + hash.substr(0, 8);
            const fs::path target = dir / r.name;
            fs::create_directories(target, ec);
            fs::copy(card, target / "mc0", fs::copy_options::recursive, ec);
            if (ec)
            {
                r.error = "copy failed: " + ec.message();
                fs::remove_all(target, ec);
                return r;
            }
            std::ofstream(target / "hash.txt") << hash << "\n";
            existing.insert(existing.begin(), target);
            // cap: the newest kBackupKeep, and a total size cap (the newest always stays)
            auto sizeOf = [&](const fs::path &p) {
                uintmax_t s = 0;
                std::error_code e;
                for (auto it = fs::recursive_directory_iterator(p, e); !e && it != fs::recursive_directory_iterator(); it.increment(e))
                    if (it->is_regular_file(e))
                        s += it->file_size(e);
                return s;
            };
            uintmax_t total = 0;
            for (const fs::path &p : existing)
                total += sizeOf(p);
            while (existing.size() > 1 && (existing.size() > kBackupKeep || total > kBackupMaxBytes))
            {
                total -= std::min(total, sizeOf(existing.back()));
                fs::remove_all(existing.back(), ec);
                existing.pop_back();
            }
            r.ok = true;
        }
        catch (const std::exception &e)
        {
            r.error = e.what();
        }
        return r;
    }
    std::string backupToast(const BackupResult &b)
    {
        if (!b.ok)
            return "Backup failed: " + b.error;
        if (b.reused)
            return "Backup unchanged, reused " + b.name;
        return "Backup: backups/trainer-missions/" + b.name;
    }

    // ---- state ----
    enum class St { Idle, Launching, Running, Finishing };
    std::atomic<int> g_state{0};
    std::atomic<int> g_idx{-1};
    std::atomic<bool> g_keepRewards{false}, g_returnPos{true};
    bool g_confirmed = false; // the Experimental warning, once per session (not saved)
    int g_pendingIdx = -1;    // a start that was warned about (story flag differs): Enter again starts it
    struct Snap
    {
        bool valid = false;
        std::vector<uint8_t> globals;
        int32_t money = 0;
        float health = 100, armour = 0, pos[3] = {}, heading = 0;
        int interior = 0, wanted = 0, hour = 12, minute = 0;
        uint8_t weapons[kWeaponSlots * kWeaponSize] = {};
        uint32_t globalsEnd = 0, onMissionOfs = 0;
    } g_snap;
    uint32_t g_startTick = 0, g_goneTicks = 0, g_endTick = 0;
    bool g_sawScript = false, g_abortRequested = false;
    std::atomic<uint32_t> g_lastBlockToast{0};
    int g_lastDiffBefore = -1, g_lastDiffAfter = -1;
    bool g_pollPending = false;
    int g_playingStreak = 0;
    const char *stateName()
    {
        switch (static_cast<St>(g_state.load()))
        {
        case St::Idle: return "idle";
        case St::Launching: return "starting";
        case St::Running: return "running";
        case St::Finishing: return "restoring";
        }
        return "?";
    }
    bool active() { return g_state.load() != static_cast<int>(St::Idle); }

    void onSaveBlocked() // memory card thread / game thread: the game tried to write the card
    {
        const uint32_t t = g_ticks.load();
        if (t - g_lastBlockToast.load() > 120)
        {
            g_lastBlockToast = t;
            toast("Saving is blocked while a trainer mission runs or its state is being restored", true);
        }
    }
    void setSaveBlock(bool on) { ps2_stubs::setMemoryCardWriteBlock(on, on ? &onSaveBlocked : nullptr); }

    uint32_t globalsHash()
    {
        const Geom g = geom();
        uint32_t h = 2166136261u;
        if (g.ok)
            for (uint32_t i = 8; i < g.globalsEnd; ++i)
                h = (h ^ rd8(addr::kScriptSpace + i)) * 16777619u;
        return h;
    }

    void takeSnapshot(const Geom &g)
    {
        g_snap.valid = true;
        g_snap.globalsEnd = g.globalsEnd;
        g_snap.onMissionOfs = g.onMissionOfs;
        g_snap.globals.assign(g_ram + addr::kScriptSpace, g_ram + addr::kScriptSpace + g.globalsEnd);
        const Status s = readStatus();
        g_snap.money = static_cast<int32_t>(rdu(addr::kPlayerMoney));
        g_snap.health = s.health, g_snap.armour = s.armour, g_snap.wanted = s.wanted;
        std::memcpy(g_snap.pos, s.pos, sizeof g_snap.pos);
        g_snap.heading = s.heading;
        g_snap.interior = static_cast<int>(rdu(addr::kCurrArea));
        g_snap.hour = static_cast<int>(rd8(addr::kClockHours)), g_snap.minute = static_cast<int>(rd8(addr::kClockMinutes));
        if (s.ped)
            std::memcpy(g_snap.weapons, g_ram + s.ped + kPedWeapons, sizeof g_snap.weapons);
    }

    // The script commands that put the screen / controls back after a mission that was cut short (each is its own queued command).
    void sendNative(uint16_t op, std::vector<gtasa::script::Arg> a)
    {
        gtasa::script::call(op, std::move(a), [](const gtasa::script::Result &) {});
    }
    void tidyScreen()
    {
        using gtasa::script::Arg;
        sendNative(0x01B4, {Arg::integer(0), Arg::integer(1)}); // SET_PLAYER_CONTROL on
        sendNative(0x02A3, {Arg::integer(0)});                  // widescreen off
        sendNative(0x015A, {});                                 // RESTORE_CAMERA_JUMPCUT
        sendNative(0x0373, {});                                 // camera behind the player
        sendNative(0x00BE, {});                                 // CLEAR_PRINTS
        sendNative(0x03E6, {});                                 // CLEAR_HELP
        sendNative(0x016A, {Arg::integer(300), Arg::integer(1)}); // FADE in
    }

    // The restore, on the game thread. calls: the guest calls that end the mission thread first (abort).
    void finish(bool abort, const std::string &why)
    {
        if (g_state.load() == static_cast<int>(St::Finishing))
            return;
        g_state = static_cast<int>(St::Finishing);
        const uint32_t ms = abort ? missionScript() : 0u;
        const bool keep = g_keepRewards.load(), back = g_returnPos.load();
        postSteps([ms, keep, back, why](Game &, uint32_t, int stage) {
            if (ms && stage == 0)
                return call(addr::kFnScriptCmdGroup2, ms, 0xD8u); // 00D8: the mission's cleanup list (entities it created)
            if (ms && stage == 1)
                return call(addr::kFnScriptCmdGroup0, ms, 0x4Eu); // 004E: the thread ends (a mission thread also clears the "mission loaded" flag)
            // memory: the global variables and the player's numbers
            std::string note;
            if (g_snap.valid)
            {
                const Geom g = geom();
                if (g.ok && g.globalsEnd == g_snap.globalsEnd && g.onMissionOfs == g_snap.onMissionOfs)
                {
                    auto diffs = [&] {
                        int n = 0;
                        for (uint32_t o = 8; o + 4 <= g_snap.globalsEnd; o += 4)
                            n += std::memcmp(g_ram + addr::kScriptSpace + o, g_snap.globals.data() + o, 4) != 0;
                        return n;
                    };
                    g_lastDiffBefore = diffs();
                    std::memcpy(g_ram + addr::kScriptSpace + 8, g_snap.globals.data() + 8, g_snap.globalsEnd - 8);
                    g_lastDiffAfter = diffs();
                    std::fprintf(stderr, "[quest] globals restored: %d variables differed from the snapshot, %d after\n", g_lastDiffBefore, g_lastDiffAfter);
                }
                else
                    note = " (script layout changed: globals NOT restored, reload your save)";
                wr8(addr::kClockHours, static_cast<uint8_t>(g_snap.hour)); // a mission and the hospital move the clock
                wr8(addr::kClockMinutes, static_cast<uint8_t>(g_snap.minute));
                const uint32_t ped = playerPed();
                if (ped)
                {
                    wrf(ped + kPedHealth, g_snap.health);
                    wrf(ped + kPedArmour, g_snap.armour);
                    if (!keep)
                    {
                        wr32(addr::kPlayerMoney, static_cast<uint32_t>(g_snap.money));
                        wr32(addr::kPlayerDisplayMoney, static_cast<uint32_t>(g_snap.money));
                        // weapons: only when they differ
                        uint8_t cur[kWeaponSlots * kWeaponSize];
                        std::memcpy(cur, g_ram + ped + kPedWeapons, sizeof cur);
                        if (std::memcmp(cur, g_snap.weapons, sizeof cur) != 0)
                        {
                            // remove everything first, THEN give the old set (each step waits for the one before)
                            auto weapons = std::make_shared<std::vector<std::pair<int, int>>>();
                            for (uint32_t sl = 0; sl < kWeaponSlots; ++sl)
                            {
                                uint32_t type, ammo;
                                std::memcpy(&type, g_snap.weapons + sl * kWeaponSize, 4);
                                std::memcpy(&ammo, g_snap.weapons + sl * kWeaponSize + 0xC, 4);
                                if (type >= 1 && type < 60 && ammo > 0)
                                    weapons->push_back({static_cast<int>(type), static_cast<int>(std::min<uint32_t>(ammo, 99999))});
                            }
                            gtasa::script::call(0x01F5, {gtasa::script::Arg::integer(0), gtasa::script::Arg::out()},
                                                [weapons](const gtasa::script::Result &r) {
                                                    if (!r.ok || r.out.empty())
                                                        return;
                                                    gtasa::script::call(0x048F, {gtasa::script::Arg::integer(r.out[0].asInt())},
                                                                        [weapons](const gtasa::script::Result &) {
                                                                            for (const auto &w : *weapons)
                                                                                giveWeapon(w.first, w.second);
                                                                        });
                                                });
                        }
                    }
                }
            }
            tidyScreen();
            setWanted(g_snap.wanted);
            if (back && g_snap.valid)
                teleport(g_snap.pos[0], g_snap.pos[1], g_snap.pos[2], nullptr, "back where the mission started", g_snap.interior);
            g_snap.valid = false;
            g_idx = -1;
            g_state = static_cast<int>(St::Idle);
            setSaveBlock(false);
            toast(std::string(why) + ": progress restored (replay mode)" + note, true);
            return done();
        });
    }

    void abortMission()
    {
        const St s = static_cast<St>(g_state.load());
        if (s == St::Idle)
            return toast("No trainer mission is running");
        if (s == St::Finishing)
            return toast("Already restoring");
        post([](Game &) {
            g_abortRequested = true;
            finish(true, "Mission aborted");
            return std::string("ok");
        });
    }

    void start(int idx, ps2control::Reply reply)
    {
        auto fail = [reply](const std::string &m) {
            toast(m, true);
            if (reply)
                reply("error " + m);
        };
        if (!enabled())
            return fail("Experimental tools are switched off");
        if (!g_installed || !playerReady())
            return fail("No player yet (loading or title screen)");
        post([idx, reply, fail](Game &) {
            if (g_state.load() != static_cast<int>(St::Idle))
            {
                fail("A trainer mission is already running");
                return std::string("error busy");
            }
            const Geom g = geom();
            if (!g.ok)
            {
                fail("The main script is not loaded as expected: not starting");
                return std::string("error geometry");
            }
            if (idx < 0 || static_cast<uint32_t>(idx) >= g.missions)
            {
                fail("No such mission");
                return std::string("error index");
            }
            if (onMissionNow(g) || missionScript())
            {
                fail("The game is already on a mission: finish it first");
                return std::string("error onmission");
            }
            const BackupResult b = backupCard();
            toast(backupToast(b), true);
            if (!b.ok)
            {
                fail("Not starting without a backup");
                return std::string("error backup");
            }
            takeSnapshot(g);
            setSaveBlock(true);
            g_state = static_cast<int>(St::Launching);
            g_idx = idx;
            g_sawScript = g_abortRequested = false;
            g_goneTicks = 0;
            g_playingStreak = 0;
            g_pollPending = false;
            g_startTick = g_ticks.load();
            wr32(addr::kScriptSpace + g.onMissionOfs, 1); // what the main script does before 0417
            const bool queued = gtasa::script::call(
                0x0417, {gtasa::script::Arg::integer(idx)},
                [idx, reply](const gtasa::script::Result &r) {
                    if (!r.ok)
                    {
                        toast("Mission did not start: " + r.error, true);
                        if (reply)
                            reply("error " + r.error);
                        finish(false, "Start failed");
                        return;
                    }
                    g_state = static_cast<int>(St::Running);
                    g_startTick = g_ticks.load();
                    toast(fmt<256>("Mission started: %s (replay mode: progress is restored afterwards)", titleOf(idx)), true);
                    if (reply)
                        reply(fmt<256>("ok started %d %s", idx, titleOf(idx)));
                },
                true);
            if (!queued)
            {
                setSaveBlock(false);
                g_state = static_cast<int>(St::Idle);
                fail("Script layer not available");
                return std::string("error script");
            }
            return std::string("ok");
        });
    }

    // every frame (tickPersistent), game thread
    void tick()
    {
        if (static_cast<St>(g_state.load()) != St::Running)
            return;
        const uint32_t now = g_ticks.load();
        if (missionScript())
        {
            g_sawScript = true;
            g_goneTicks = 0;
            return;
        }
        ++g_goneTicks;
        if (!g_sawScript)
        {
            if (now - g_startTick > 600)
                finish(false, "Mission did not start");
            return;
        }
        // the mission thread is gone (it ended itself: passed / failed / died). A death or arrest keeps going after that (the wasted
        // screen, the hospital respawn moves the player), so the restore waits until IS_PLAYER_PLAYING has answered yes three times
        // in a row (or a minute has passed).
        if (g_goneTicks > 90 && !g_pollPending && g_goneTicks % 20 == 0)
        {
            g_pollPending = true;
            gtasa::script::call(0x0256, {gtasa::script::Arg::integer(0)}, [](const gtasa::script::Result &r) {
                g_pollPending = false;
                g_playingStreak = r.ok && r.cond == 1 ? g_playingStreak + 1 : 0;
            });
        }
        if (g_playingStreak >= 3 || g_goneTicks > 3600)
            finish(false, "Mission ended");
    }

    // ---- panel pages (world::Row is the panel's row shape; Sub rows open Lv::Experimental pages) ----
    using Row = world::Row;
    enum Page { kHome = 0, kMissions = 1, kGroup = 2 /* + group index */ };
    const char *pageTitle(int page)
    {
        if (page == kHome)
            return "Experimental";
        if (page == kMissions)
            return "Missions (replay)";
        if (page - kGroup >= 0 && page - kGroup < kGroupCount)
            return kGroups[page - kGroup].name;
        return "Experimental";
    }
    Row info(std::string l, std::string v = "")
    {
        Row r;
        r.kind = Row::Info;
        r.label = std::move(l);
        r.value = std::move(v);
        return r;
    }
    Row sub(std::string l, int page)
    {
        Row r;
        r.kind = Row::Sub;
        r.label = std::move(l);
        r.page = page;
        return r;
    }
    void buildPage(int page, std::vector<Row> &rows)
    {
        if (page == kHome)
        {
            if (!g_confirmed)
            {
                rows.push_back(info("WARNING"));
                rows.push_back(info("These features can change or"));
                rows.push_back(info("break your save."));
                rows.push_back(info("Missions: replay mode restores"));
                rows.push_back(info("flags, but side effects may remain."));
                rows.push_back(info("A backup is made automatically."));
                Row c;
                c.label = "Press Enter to continue";
                c.enter = [] { g_confirmed = true; };
                rows.push_back(std::move(c));
                rows.push_back(info("Backspace to leave"));
                return;
            }
            rows.push_back(sub("Missions (replay mode)", kMissions));
            return;
        }
        if (!g_confirmed)
            return;
        if (page == kMissions)
        {
            const bool act = active();
            rows.push_back(info("State", act ? fmt<256>("%s: %s", stateName(), titleOf(g_idx.load())) : "idle"));
            rows.push_back(info("Mode", "Replay: no progress"));
            Row k;
            k.kind = Row::Toggle;
            k.label = "Keep rewards (money, weapons)";
            k.on = g_keepRewards.load();
            k.enter = k.left = k.right = [] { g_keepRewards = !g_keepRewards.load(); };
            rows.push_back(std::move(k));
            Row p;
            p.kind = Row::Toggle;
            p.label = "Return to my position after";
            p.on = g_returnPos.load();
            p.enter = p.left = p.right = [] { g_returnPos = !g_returnPos.load(); };
            rows.push_back(std::move(p));
            Row a;
            a.label = "Abort mission & restore";
            a.value = act ? "" : "(none running)";
            a.enter = [] { abortMission(); };
            rows.push_back(std::move(a));
            Row b;
            b.label = "Back up my saves now";
            b.enter = [] {
                post([](Game &) {
                    const BackupResult r = backupCard();
                    toast(backupToast(r), true);
                    return std::string(r.ok ? "ok" : "error");
                });
            };
            rows.push_back(std::move(b));
            for (int i = 0; i < kGroupCount; ++i)
                rows.push_back(sub(kGroups[i].name, kGroup + i));
            return;
        }
        const int gi = page - kGroup;
        if (gi < 0 || gi >= kGroupCount)
            return;
        for (const Mission &m : *kGroups[gi].list)
        {
            Row r;
            r.label = m.title;
            const Prereq pr = prereqOf(m.idx);
            const bool differs = pr.known && globalAt(pr.var) != pr.want;
            r.value = differs ? "flag differs" : "";
            const int idx = m.idx;
            r.enter = [idx, differs] {
                if (g_state.load() != static_cast<int>(St::Idle))
                    return toast("A trainer mission is already running", true);
                if (differs && g_pendingIdx != idx)
                {
                    g_pendingIdx = idx;
                    return toast("The story flag does not match this mission's trigger. Enter again to start anyway", true);
                }
                g_pendingIdx = -1;
                start(idx, nullptr);
            };
            rows.push_back(std::move(r));
        }
    }

    // control: trainer quest list | start N | abort | status | backup | hash | var OFS | prereq N | dryrun
    bool command(const char *verb, const char *r, const ps2control::Reply &reply)
    {
        if (std::strcmp(verb, "quest"))
            return false;
        char sub[16] = {};
        int n = -1;
        std::sscanf(r, "%15s %d", sub, &n);
        auto is = [&](const char *s) { return !std::strcmp(sub, s); };
        if (is("list"))
        {
            std::string o = "ok";
            for (const Group &g : kGroups)
                for (const Mission &m : *g.list)
                    o += fmt<256>(" %d:%s", m.idx, m.title);
            return reply(o), true;
        }
        if (is("start"))
            return start(n, reply), true;
        if (is("abort"))
            return abortMission(), reply("ok"), true;
        if (is("keep"))
            return g_keepRewards = n != 0, reply("ok"), true;
        if (is("backup"))
        {
            post([reply](Game &) {
                const BackupResult b = backupCard();
                reply(b.ok ? fmt<256>("ok %s %s", b.reused ? "reused" : "created", b.name.c_str()) : "error " + b.error);
                return std::string("ok");
            });
            return true;
        }
        if (is("status") || is("hash") || is("var") || is("prereq"))
        {
            const bool isVar = is("var"), isPre = is("prereq");
            post([=](Game &) {
                const Geom g = geom();
                if (isVar)
                    return reply(g.ok ? fmt<256>("ok %d", globalAt(static_cast<uint32_t>(n))) : "error"), std::string("ok");
                if (isPre)
                {
                    const Prereq pr = prereqOf(n);
                    return reply(pr.known ? fmt<256>("ok var=%u want=%d have=%d", pr.var, pr.want, globalAt(pr.var)) : "ok unknown"), std::string("ok");
                }
                reply(fmt<256>("ok lastdiff=%d/%d state=%s idx=%d geom=%d globalsEnd=%u mainSize=%u missions=%u onMissionOfs=%u onmission=%d missionScript=%x hash=%08x money=%d blocked=%d",
                          g_lastDiffBefore, g_lastDiffAfter, stateName(), g_idx.load(), g.ok ? 1 : 0, g.globalsEnd, g.mainSize, g.missions, g.onMissionOfs,
                          g.ok ? static_cast<int>(ru32(addr::kScriptSpace + g.onMissionOfs)) : -1, missionScript(), globalsHash(),
                          static_cast<int32_t>(rdu(addr::kPlayerMoney)), 0));
                return std::string("ok");
            });
            return true;
        }
        return reply("error usage: trainer quest list|start N|abort|keep 0/1|status|hash|var OFS|prereq N|backup"), true;
    }
} // namespace quest

void questTick() { quest::tick(); }
