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
    constexpr uint32_t kScriptIsMission = 0xDCu, kScriptBaseIp = 0x10u, kScriptIp = 0x14u, kScriptSp = 0x38u, kScriptWake = 0xCCu;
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
        {69, "Customs Fast Track"}, {70, "Puncture Wounds"}, {71, "Back to School"},
        {72, "Air Raid"}, {73, "Supply Lines..."}, {74, "New Model Army"}};
    const std::vector<Mission> kDesert = {
        {75, "Monster"}, {76, "Highjack"}, {77, "Interdiction"},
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
    // ---- where the mission begins: the same trigger first asks whether the player stands on the mission's marker (00FF / 00FE
    // LOCATE_CHAR_ON_FOOT / ANY_MEANS_3D <player> <x y z> ...), with the place as numbers or in the main script's global variables
    // (written once, at the start of a new game). "High Stakes, Low-rider" also wants the player in a car that is a lowrider
    // (00DF, 096E): its first command moves that car, and without one the game goes on with a vehicle that does not exist.
    // Read from the loaded script, nothing is stored here. ----
    struct Place
    {
        bool known = false, lowrider = false;
        float pos[3] = {};
        int interior = 0;
    };
    // the interior a marker up there is in, by the nearest interior of the teleport list; -1: not known
    int interiorAt(const float *p)
    {
        if (p[2] < 900.0f)
            return 0;
        int best = -1;
        float bestD = 150.0f;
        auto look = [&](float x, float y, float z, int interior) {
            const float d = std::hypot(std::hypot(p[0] - x, p[1] - y), p[2] - z);
            if (interior > 0 && d < bestD)
                bestD = d, best = interior;
        };
        look(places::drivingSchoolInterior().x, places::drivingSchoolInterior().y, places::drivingSchoolInterior().z, places::drivingSchoolInterior().interior); // the driving school
        for (const places::Place &pl : places::all())
            look(pl.x, pl.y, pl.z, pl.interior);
        return best;
    }
    Place startPlaceOf(int idx)
    {
        Place r;
        const Geom g = geom();
        if (!g.ok || !g_ram)
            return r;
        const uint8_t *img = g_ram + addr::kScriptSpace;
        auto at = [&](uint32_t o, std::initializer_list<int> bytes) {
            for (int b : bytes)
                if (img[o++] != b)
                    return false;
            return true;
        };
        constexpr uint32_t kBack = 600u; // the longest way from a marker's question to a launch is 445 bytes
        for (uint32_t h = g.globalsEnd + kBack; h + 6 < g.mainSize; ++h)
        {
            if (!(idx < 128 ? at(h, {0x17, 0x04, 0x04, idx}) : at(h, {0x17, 0x04, 0x05, idx & 0xFF, idx >> 8})))
                continue;
            bool car = false, lowrider = false;
            for (uint32_t p = h - 6; p > h - kBack && !at(p, {0xA4, 0x03, 0x09}); --p) // 03A4: the name at the start of the thread
            {
                car = car || at(p, {0xDF, 0x00, 0x02});
                lowrider = lowrider || at(p, {0x6E, 0x09, 0x02});
                if (!(at(p, {0xFF, 0x00, 0x02}) || at(p, {0xFE, 0x00, 0x02})))
                    continue;
                uint32_t o = p + 5;
                bool ok = true;
                for (float &v : r.pos)
                {
                    const bool var = img[o] == 0x02, number = img[o] == 0x06;
                    ok = ok && (var || number);
                    const uint32_t raw = var ? ru32(addr::kScriptSpace + (img[o + 1] | img[o + 2] << 8)) : ru32(addr::kScriptSpace + o + 1);
                    std::memcpy(&v, &raw, 4);
                    ok = ok && std::isfinite(v) && std::fabs(v) < 4000.0f;
                    o += var ? 3u : 5u;
                }
                if (!ok) // the same bytes inside something else
                    continue;
                if (r.pos[0] == 0.0f && r.pos[1] == 0.0f) // a place this save has not set
                    return r;
                r.interior = interiorAt(r.pos);
                r.lowrider = car && lowrider;
                r.known = r.interior >= 0;
                return r;
            }
        }
        return r;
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
    // the way to the mission's start place, before the launch (game thread)
    enum class Way { None, Moving, Settling, GettingCar, InCar };
    Way g_way = Way::None;
    Place g_place;
    uint32_t g_wayTick = 0;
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

    void endMission(const std::string &why);
    void restoreProgress(uint32_t ms, const std::string &why);

    // A region the story has not opened yet gives the player four stars at once. A trainer mission may start there (the story
    // would have opened it by then), so this rule rests while one runs, and until the player is back.
    PS2Runtime::RecompiledFunction g_origForbidden = nullptr;
    std::atomic<uint32_t> g_allowedUntil{0};
    PS2_GUEST_CC void forbiddenHook(uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        if (ctx->pc == addr::kFnForbiddenTerritories && (active() || g_ticks.load() < g_allowedUntil.load()))
        {
            ctx->pc = getRegU32(ctx, 31);
            return;
        }
        g_origForbidden(rdram, ctx, runtime);
    }

    // The player still stands in the mission's start marker when its progress is put back, and the game would start the mission by
    // itself (Quarry did). The address of ONMISSION while it is held at 1 (before every script command), 0: not held.
    std::atomic<uint32_t> g_heldOnMission{0};
    std::atomic<bool> g_arrived{false};
    uint32_t g_backTick = 0; // the way back began (0: none)
    void finished()
    {
        if (const uint32_t a = g_heldOnMission.exchange(0))
            wr32(a, 0);
        g_backTick = 0;
        g_snap.valid = false;
        g_idx = -1;
        g_state = static_cast<int>(St::Idle);
        setSaveBlock(false);
    }

    // `go` once the player is out of the vehicle he sits in (at once when he walks)
    void onFoot(std::function<void()> go)
    {
        const uint32_t ped = playerPed(), h = ped ? plPedHandle(ped) : 0u;
        uint32_t veh = 0;
        if (h && inVehicle(ped, veh))
        {
            const uint32_t p = posAddr(veh);
            using gtasa::script::Arg;
            if (gtasa::script::call(kOpWarpFromCar, {Arg::integer(static_cast<int32_t>(h)), Arg::real(rdf(p)), Arg::real(rdf(p + 4)), Arg::real(rdf(p + 8) + 2.0f)},
                                    [go](const gtasa::script::Result &) { go(); }))
                return;
        }
        go();
    }

    // The restore, on the game thread. calls: the guest calls that end the mission thread first (abort).
    void finish(bool abort, const std::string &why)
    {
        if (g_state.load() == static_cast<int>(St::Finishing))
            return;
        g_state = static_cast<int>(St::Finishing);
        if (!abort)
            return restoreProgress(0u, why);
        // a cutscene cut short is taken down first, as the mission's own script does at its end: left behind, its actors were gone
        // with the mission, and the next cutscene's end called a method of one of them (a dead game). Only when one is loaded, the
        // game's own test (0x27DD80): the code is in an overlay, and at other times CLOTHES.NM is at that place (Home Invasion died).
        if (rdu(addr::kCutsceneLoadStatus) != 2u || !gtasa::script::call(0x02EA, {}, [why](const gtasa::script::Result &) { endMission(why); })) // CLEAR_CUTSCENE
            endMission(why);
    }
    // Every mission begins  GOSUB <its story> / IF HAS_DEATHARREST_BEEN_EXECUTED / GOSUB <failed> / GOSUB <cleanup> / TERMINATE:  an
    // aborted one is sent to its own cleanup, as after a death (it ends the remote control, takes the counters off the screen, gives
    // the models back). 0: the mission begins in another way.
    uint32_t cleanupOf(uint32_t ms)
    {
        const uint32_t base = rdu(ms + kScriptBaseIp);
        if (!inRam(base, 0x80))
            return 0;
        const uint8_t *b = g_ram + base;
        for (uint32_t o = 0; o < 0x50; ++o)
            if (b[o] == 0x12 && b[o + 1] == 0x01 && b[o + 2] == 0x4D && b[o + 3] == 0x00 && b[o + 9] == 0x50 && b[o + 10] == 0x00 &&
                b[o + 16] == 0x50 && b[o + 17] == 0x00 && (b[o + 23] == 0x4E || b[o + 23] == 0xD8) && b[o + 24] == 0x00)
                return base + o + 16;
        return 0;
    }
    uint32_t g_cleanUntil = 0; // the mission's cleanup runs; tick() goes on when its thread is gone, or then
    std::string g_endWhy;
    void endMission(const std::string &why)
    {
        const uint32_t ms = missionScript(), cleanup = ms ? cleanupOf(ms) : 0u;
        if (!cleanup)
            return restoreProgress(ms, why);
        wr32(ms + kScriptIp, cleanup);
        wr8(ms + kScriptSp, 0);
        wr8(ms + kScriptSp + 1, 0);
        wr32(ms + kScriptWake, 0);
        g_heldOnMission = addr::kScriptSpace + g_snap.onMissionOfs;
        g_endWhy = why;
        g_cleanUntil = g_ticks.load() + 240u;
    }
    void restoreProgress(uint32_t ms, const std::string &why)
    {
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
            g_allowedUntil = g_ticks.load() + 180u;
            toast(std::string(why) + ": progress restored (replay mode)" + note, true);
            if (back && g_snap.valid)
            {
                g_heldOnMission = addr::kScriptSpace + g_snap.onMissionOfs;
                g_backTick = g_ticks.load();
                g_arrived = false;
                // without the mission's car: in a room it killed him (Blood Ring)
                onFoot([] { teleport(g_snap.pos[0], g_snap.pos[1], g_snap.pos[2], [](const std::string &) { g_arrived = true; }, "back where the mission started", g_snap.interior); });
            }
            else
                finished();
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

    // the launch proper: 0417, on the game thread, with the player at the start place
    ps2control::Reply g_launchReply;
    void failStart(const std::string &why)
    {
        std::fprintf(stderr, "[quest] mission %d not started: %s\n", g_idx.load(), why.c_str());
        g_way = Way::None;
        if (g_launchReply)
            g_launchReply("error " + why);
        g_launchReply = nullptr;
        finish(false, "Start failed");
    }
    bool launching() { return g_state.load() == static_cast<int>(St::Launching); }
    void launchMission()
    {
        g_way = Way::None;
        const int idx = g_idx.load();
        const bool queued = gtasa::script::call(
            0x0417, {gtasa::script::Arg::integer(idx)},
            [idx](const gtasa::script::Result &r) {
                if (!r.ok)
                {
                    toast("Mission did not start: " + r.error, true);
                    return failStart(r.error);
                }
                g_state = static_cast<int>(St::Running);
                g_startTick = g_ticks.load();
                toast(gt::tagged("Mission started: {0} (replay mode: progress is restored afterwards)", {std::string(titleOf(idx))}), true);
                if (g_launchReply)
                    g_launchReply(fmt<256>("ok started %d %s", idx, titleOf(idx)));
                g_launchReply = nullptr;
            },
            true);
        if (!queued)
            failStart("script layer not available");
    }

    // The player to the mission's own marker, as if they had walked there: the mission's script counts on it (the map and its
    // collision are loaded around the player only: far away, what it puts down falls through the ground; some missions never
    // move the player at all). tick() goes on when the ground is there.
    void goToPlace()
    {
        g_way = Way::Moving;
        g_wayTick = g_ticks.load();
        auto go = [] {
            if (!launching())
                return;
            teleport(g_place.pos[0], g_place.pos[1], g_place.pos[2] + 1.0f,
                     [](const std::string &m) {
                         if (!launching() || g_way != Way::Moving)
                             return;
                         if (m.rfind("ok", 0) != 0)
                             return failStart(m);
                         g_way = Way::Settling;
                         g_wayTick = g_ticks.load();
                     },
                     titleOf(g_idx.load()), g_place.interior);
        };
        onFoot(go); // these markers are for a player on foot (the one that wants a car gets its own below)
    }
    void wayTick(uint32_t now)
    {
        constexpr int kBlade = 536; // a lowrider the mission loads itself
        const uint32_t waited = now - g_wayTick;
        uint32_t veh = 0;
        const uint32_t ped = playerPed();
        if (waited > 1800) // half a minute: something is in the way
            return failStart("the player did not get to the start place");
        if (g_way == Way::Settling && waited > 20 && !g_tpHold.active)
        {
            if (!g_place.lowrider)
                return launchMission();
            g_way = Way::GettingCar;
            g_wayTick = now;
            spawnVehicle(kBlade, [](const std::string &m) {
                if (!launching() || g_way != Way::GettingCar)
                    return;
                if (m.rfind("ok", 0) != 0)
                    return failStart(m);
                g_way = Way::InCar;
                g_wayTick = g_ticks.load();
            }, true);
        }
        else if (g_way == Way::InCar && waited > 20)
            ped && inVehicle(ped, veh) ? launchMission() : failStart("the player is not in the car the mission needs");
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
            if (!(readStatus().health > 0.0f))
            {
                fail("CJ is down: wait until he is back"); // a start in the middle of WASTED left a script running through garbage
                return std::string("error down");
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
            g_launchReply = reply;
            g_way = Way::None;
            wr32(addr::kScriptSpace + g.onMissionOfs, 1); // what the main script does before 0417 (and its own markers stay quiet)
            static const bool here = sa_env::off("SA_TRAINER_QUEST_PLACE");
            g_place = here ? Place{} : startPlaceOf(idx);
            if (g_place.known)
                goToPlace();
            else
                launchMission();
            return std::string("ok");
        });
    }

    // every frame (tickPersistent), game thread
    void tick()
    {
        const uint32_t now = g_ticks.load();
        if (launching() && g_way != Way::None)
            return wayTick(now);
        if (g_cleanUntil && (!missionScript() || now > g_cleanUntil))
        {
            g_cleanUntil = 0;
            return restoreProgress(missionScript(), g_endWhy);
        }
        if (g_backTick && ((g_arrived && !g_tpHold.active) || now - g_backTick > 600u))
            finished();
        if (static_cast<St>(g_state.load()) != St::Running)
            return;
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
                }, nullptr, false); // [sa] a backup of the saves is no cheat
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

    // control: trainer quest list | start N | abort | status | backup | hash | var OFS | prereq N | place N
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
            }, nullptr, false); // [sa] a backup of the saves is no cheat
            return true;
        }
        if (is("status") || is("hash") || is("var") || is("prereq") || is("place"))
        {
            const bool isVar = is("var"), isPre = is("prereq"), isPlace = is("place");
            post([=](Game &) {
                const Geom g = geom();
                if (isVar)
                    return reply(g.ok ? fmt<256>("ok %d", globalAt(static_cast<uint32_t>(n))) : "error"), std::string("ok");
                if (isPre)
                {
                    const Prereq pr = prereqOf(n);
                    return reply(pr.known ? fmt<256>("ok var=%u want=%d have=%d", pr.var, pr.want, globalAt(pr.var)) : "ok unknown"), std::string("ok");
                }
                if (isPlace)
                {
                    const Place pl = startPlaceOf(n);
                    return reply(pl.known ? fmt<256>("ok %.1f %.1f %.1f interior=%d lowrider=%d", pl.pos[0], pl.pos[1], pl.pos[2], pl.interior, pl.lowrider ? 1 : 0) : "ok unknown"),
                           std::string("ok");
                }
                reply(fmt<256>("ok lastdiff=%d/%d state=%s idx=%d geom=%d globalsEnd=%u mainSize=%u missions=%u onMissionOfs=%u onmission=%d missionScript=%x hash=%08x money=%d blocked=%d",
                          g_lastDiffBefore, g_lastDiffAfter, stateName(), g_idx.load(), g.ok ? 1 : 0, g.globalsEnd, g.mainSize, g.missions, g.onMissionOfs,
                          g.ok ? static_cast<int>(ru32(addr::kScriptSpace + g.onMissionOfs)) : -1, missionScript(), globalsHash(),
                          static_cast<int32_t>(rdu(addr::kPlayerMoney)), 0));
                return std::string("ok");
            }, nullptr, false); // [sa] reads only: no cheat
            return true;
        }
        return reply("error usage: trainer quest list|start N|abort|keep 0/1|status|hash|var OFS|prereq N|place N|backup"), true;
    }
} // namespace quest

void questTick() { quest::tick(); }
void questInstall(PS2Runtime &runtime)
{
    if (quest::enabled())
        core::hook::replace(runtime, addr::kFnForbiddenTerritories, &quest::forbiddenHook, quest::g_origForbidden, "trainer");
}
