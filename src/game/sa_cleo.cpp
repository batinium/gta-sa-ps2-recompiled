// [sa] CLEO scripts: see sa_cleo.h and docs/CLEO.md. Addresses: SLUS_209.46 v1.03 (script engine layout checked in the ELF).
#include "game/sa_wideids.h" // [sa] wide ids: the model-info table's address
#include "game/sa_guest.h" // guest RAM view (inRam / rd32 / load / store)
#include "util/str.h" // sa_util string helpers (trimChars, splitVerb)
#include "util/strfmt.h" // sa_str::fmt
#include "game/sa_addr.h" // game addresses (SLUS_209.46)
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)
#include "game/sa_cleo.h"
#include "game/sa_diag.h" // [sa] plugin health (docs/REPORTING.md)

#include "game/sa_cleo_arity.h"
#include "game/sa_cleo_audio.h"
#include "game/sa_cleo_memshim.h" // [sa] PC-memory compatibility (SA_CLEO_MEMSHIM)

#include "game/sa_modmgr.h"
#include "game/sa_modplaces.h"
#include "game/sa_mods.h"
#include "game/sa_modscript.h" // once, keysForGame (shared with the other script host)
#include "game/sa_modkeys.h" // [sa] the Mod keys page: keys scripts test at run time
#include "game/sa_vk.h"
#include "game/sa_script.h" // liveHandle
#include "game/sa_textmod.h"
#include "game/sa_trainer.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "runtime/ps2_disc_image.h" // [sa] ps2_disc::image(): what the game's CD file open finds (SA_CLEO_TXD_CHECK)
#include "runtime/ps2_memory.h" // PS2_RAM_SIZE

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace gtasa::cleo
{
    namespace
    {
        // ---- the opcode table ----
        enum Cls { Game, Host, Deny };
        struct Op
        {
            uint16_t id;
            const char *name;
            const char *sig;
            Cls cls;
        };
        const Op kOps[] = {
#define CLEO_OP(id, name, sig, cls) {id, name, sig, cls},
#include "game/sa_cleo_opcodes.inc"
#undef CLEO_OP
        };
        const Op *findOp(uint16_t id)
        {
            static const std::unordered_map<uint16_t, const Op *> byId = [] {
                std::unordered_map<uint16_t, const Op *> m;
                for (const Op &o : kOps)
                    m[o.id] = &o;
                return m;
            }();
            auto it = byId.find(id);
            return it == byId.end() ? nullptr : it->second;
        }
        std::string fmtId(uint16_t id)
        {
            char b[16];
            std::snprintf(b, sizeof b, "CMD_%04X", id);
            return b;
        }
        // game commands that are not in the table: operand lists read from the game's code (sa_cleo_arity.h)
        std::unordered_map<uint16_t, CommandInfo> g_cmds;
        bool g_cmdsReady = false;
        std::deque<std::string> g_derivedNames;
        std::unordered_map<uint16_t, Op> g_derived;
        // the derived entry of a command (nullptr: none, or `special` set: its handler reads the operands itself)
        const Op *derivedOp(uint16_t id, bool &special)
        {
            special = false;
            auto c = g_cmds.find(id);
            if (c == g_cmds.end())
                return nullptr;
            if (c->second.special || c->second.error)
            {
                special = true;
                return nullptr;
            }
            auto d = g_derived.find(id);
            if (d != g_derived.end())
                return &d->second;
            g_derivedNames.push_back(fmtId(id));
            const char *name = g_derivedNames.back().c_str();
            g_derivedNames.push_back(c->second.kinds);
            const char *sig = g_derivedNames.back().c_str();
            return &(g_derived[id] = Op{id, name, sig, Game});
        }

        // why a Deny command is refused (the comment of its table line, kept short here)
        const char *denyWhy(uint16_t id)
        {
            switch (id)
            {
            case 0x0A8C: case 0x0A8D: case 0x0A96: case 0x0A97: case 0x0A98: case 0x0A9F: case 0x0AC6: case 0x0AC7: case 0x0AC8:
            case 0x0AC9: case 0x0AEA: case 0x0AEB: case 0x0AEC:
                return "reads or writes PC game memory (addresses of the PC executable do not exist here)";
            case 0x0AA2: case 0x0AA3: case 0x0AA4: case 0x0AA5: case 0x0AA6: case 0x0AA7: case 0x0AA8:
                return "calls native PC code";
            case 0x004F: case 0x00D7: case 0x0417: case 0x00D8:
                return "starts game threads / missions";
            case 0x0459:
                return "terminates game threads";
            case 0x0871: case 0x0872:
                return "switch tables are not supported";
            default:
                return "not supported";
            }
        }

        // ---- guest addresses ----
        constexpr uint32_t kRamSize = PS2_RAM_SIZE; // [sa] the guest RAM size of this build (32 or 64 MB)
        constexpr uint32_t kGlobalLimit = 0x10000u;    // bytes of globals a script may address (the main.scm block is 43768 here)
        constexpr uint32_t kModelInfoPtrs = ::gtasa::wideids::kModelInfoPtrs, kModelCount = ::gtasa::wideids::kModelSlots;
        // CRunningScript (sizeof 0xE0)
        constexpr uint32_t kSize = 0xE0, kOffName = 0x08, kOffBaseIp = 0x10, kOffIp = 0x14, kOffStack = 0x18, kOffSp = 0x38,
                           kOffLocals = 0x3C, kOffActive = 0xC4, kOffCond = 0xC5, kOffWake = 0xCC, kOffLogicalOp = 0xD0, kOffNot = 0xD2;
        constexpr int kLocals = 34; // 32 + TIMERA / TIMERB
        constexpr int kStackDepth = 8;
        // the trainer job scratch (0x3F0 bytes): script copy + instruction window
        constexpr uint32_t kScratchScript = 0x120, kScratchCode = 0x200, kWindow = 0x1E0;

        uint8_t *ram() { return trainer::guestRam(); }
        using sa_guest::inRam; // game/sa_guest.h: the same bound (above 0x00100000, inside PS2_RAM_SIZE)
        // any alignment (sa_guest::rd32 / wr32 want 4-aligned addresses): sa_guest::load / store with inRam
        uint32_t r32(uint32_t a) { return sa_guest::load<uint32_t>(ram(), a, inRam(a, 4)); }
        void w32(uint32_t a, uint32_t v) { sa_guest::store(ram(), a, inRam(a, 4), v); }

        using sa_str::fmt; // printf into a std::string (util/strfmt.h); fmt<512>: this file's old buffer, longer text is cut as before
        using sa_util::lower; // util/str.h
        float asF(uint32_t v)
        {
            float f;
            std::memcpy(&f, &v, 4);
            return f;
        }
        uint32_t fromF(float f)
        {
            uint32_t v;
            std::memcpy(&v, &f, 4);
            return v;
        }

        // ---- settings ----
        int g_maxSteps = 4000;        // instructions per thread per frame (a loop without WAIT then yields: logged once)
        double g_frameBudgetMs = 4.0; // all CLEO threads together per frame
        bool g_allowGlobals = false;  // SA_CLEO_GLOBALS=1: every mod may write the game's global variables
        bool g_allowAny = false;      // SA_CLEO_ANY=1: game commands that are not in the table run unchecked (every mod)
        bool g_allowMemory = false;   // SA_CLEO_MEMORY=1: WRITE_MEM_ADDR (0DD9) allowed for every mod
        constexpr size_t kMaxFileBytes = 1u << 20, kMaxCallDepth = 32;
        // [sa] threads alive at once (ended ones do not count; SA_CLEO_MAX_THREADS). Scripts over the cap wait and start when
        // others end; scripts of mods without models / textures (CLEO packs) start before those bundled with model packs.
        size_t g_maxThreads = 64;
        // [sa] peds / vehicles / objects the CLEO scripts created (see entityCap): a cap for all of them together and a
        // reserve of free pool slots the game keeps; a script whose creation command would pass either stops instead (the
        // game's own creation code would use a NULL from the full pool). SA_CLEO_ENTITY_GUARD=0: off.
        bool g_entityGuard = true;
        int g_maxPeds = -1, g_maxVehicles = -1, g_maxObjects = -1; // -1: from the pool size (SA_CLEO_MAX_PEDS / _VEHICLES / _OBJECTS)
        // [sa] entities a script made are released (MARK_*_AS_NO_LONGER_NEEDED) when it ends, as a mission's cleanup does:
        // they stay in the world and the game removes them later like its own. SA_CLEO_RELEASE=0: kept for ever (old).
        bool g_releaseOnEnd = true;
        // [sa] pad numbers other than 0 / 1 (CLEO for Android: pad 3) do not exist on the console game: the game would read
        // memory past its two pads. IS_BUTTON_PRESSED is false for them; other pad commands stop. SA_CLEO_PAD_CHECK=0: off.
        bool g_padCheck = true;
        // [sa] CLEO for Android's "touch zone" pad (pad 3, buttons 1-9: the CALL PED scripts' "2+6") reads the digit keys 1-9 here;
        // SA_CLEO_PAD3_KEYS=0 leaves pad 3 false as before.
        bool g_pad3Keys = true;
        // [sa] LOAD_TXD_DICTIONARY (0390) of a dictionary that is not on the disc stops the script instead of hanging the game
        // (see discHasScriptTxd). SA_CLEO_TXD_CHECK=0: the command runs as before.
        bool g_txdCheck = true;
        // models\txd\<name>.txd as the game's CD file open looks it up (the disc image, with the mods' redirects): true when it
        // is there, or when there is no disc image (host files: the CD layer cannot be asked the same way, keep the old path)
        bool discHasScriptTxd(const std::string &name)
        {
            IPS2DiscImage *disc = ps2_disc::image();
            if (!disc)
                return true;
            uint32_t lsn = 0, size = 0;
            bool dir = false;
            return disc->findFile("\\MODELS\\TXD\\" + name + ".TXD;1", lsn, size, dir) && !dir;
        }
        // [sa] PC-memory compatibility (sa_cleo_memshim.h): READ_MEMORY / WRITE_MEMORY, the pointer commands and CLEO's entity
        // searches are translated through an explicit table instead of refused. SA_CLEO_MEMSHIM=0: refused as before.
        bool g_memshim = true;
        bool shimOp(uint16_t id)
        {
            switch (id)
            {
            case 0x0A8C: case 0x0A8D: case 0x0A96: case 0x0A97: case 0x0A98: case 0x0AEA: case 0x0AEB: case 0x0AEC:
            case 0x0AE1: case 0x0AE2: case 0x0AE3:
                return true;
            default:
                return false;
            }
        }
        // what the shim translated / refused (`cleo memshim`): description -> count
        std::map<std::string, uint64_t> g_shimHits, g_shimMisses;
        void shimCount(std::map<std::string, uint64_t> &m, const std::string &k)
        {
            if (m.size() < 256 || m.count(k))
                ++m[k];
            else
                ++m["(other)"];
        }

        // ---- log ----
        std::mutex g_logMutex;
        std::deque<std::string> g_log;
        void logLine(const std::string &who, const std::string &text)
        {
            const std::string l = who + ": " + text;
            std::fprintf(stderr, "[cleo] %s\n", l.c_str());
            std::lock_guard<std::mutex> lock(g_logMutex);
            g_log.push_back(l);
            while (g_log.size() > 300)
                g_log.pop_front();
        }

        // [sa] which CLEO flavour a file name stands for ("" for the plain .cs / .csa / .csi kinds)
        const char *flavourOf(const std::string &file)
        {
            const std::string e = lower(fs::path(file).extension().string());
            return e == ".cs3" ? "CLEO3 script" : e == ".cs4" ? "CLEO4 script" : e == ".cm" ? "CLEO custom mission" : "";
        }

        // ---- threads ----
        struct Script
        {
            std::string mod, rel; // rel: file inside the mod folder
            fs::path modDir, file;
            bool allowGlobals = false, allowAny = false, allowMemory = false;
            std::shared_ptr<const std::vector<uint8_t>> image;
            uint32_t ip = 0;
            uint8_t st[kSize] = {}; // the CRunningScript between commands; IP / base unused, stack entries hold offsets
            bool done = false, stopped = false;
            std::string why;
            uint64_t executed = 0, gameCalls = 0, overruns = 0;
            int steps = 0; // this frame
            struct Frame
            {
                uint32_t locals[32];
                uint32_t callIp;
            };
            std::vector<Frame> calls;
            std::map<int, std::shared_ptr<std::fstream>> files;
            int nextFile = 1;
            bool loggedD8 = false;
            bool loggedPad = false;
            std::vector<std::pair<char, uint32_t>> owned; // [sa] ('c' ped / 'v' vehicle / 'j' object, handle) it created
            bool mission = false; // [sa] started by 0A94 (a custom mission, one at a time)
            memshim::ScriptState shim;        // [sa] search cursors / matrices of the PC-memory shim
            std::set<std::string> shimLogged; // [sa] translations already logged for this script
            const char *flavour() const { return flavourOf(rel); }
            std::string who() const
            {
                char n[9] = {};
                std::memcpy(n, st + kOffName, 8);
                return mod + "/" + rel + (n[0] ? std::string(" '") + n + "'" : "");
            }
            uint32_t &local(int i) { return *reinterpret_cast<uint32_t *>(st + kOffLocals + 4 * i); }
        };
        std::vector<std::shared_ptr<Script>> g_scripts;
        std::map<std::string, std::string> g_modSig; // mod -> signature of its script files
        std::unordered_map<std::string, std::string> g_labels; // 0ADF text labels
        int32_t g_shared[1024] = {};
        int32_t g_mutex[1024] = {}; // 0DDC / 0DDD
        bool g_started = false;
        uint64_t g_frame = 0;
        uint64_t g_lastGen = 0;
        uint32_t g_lastTimer = 0;
        bool g_jobInFlight = false;
        bool g_reloadPending = false; // a load after the scripts started (the player ped went away, or the game clock jumped)
        uint32_t g_prevTimer = 0;     // the game clock at the last frame (a load puts the saved game's clock in its place)
        const char *g_reloadWhy = "";
        std::mutex g_runningMutex;
        std::vector<std::string> g_running; // "mod/file" of the threads alive, lower case (the CLEO tab)
        std::vector<std::string> g_stoppedByError; // "mod/file: reason" (stoppedScripts), same mutex
        std::chrono::steady_clock::time_point g_jobStart; // the frame budget counts from here
        uint64_t g_jobFrame = 0;
        size_t g_rr = 0; // round robin start

        // control commands run on the game thread
        std::mutex g_ctlMutex;
        std::deque<std::function<void()>> g_ctl;
        void onGame(std::function<void()> fn)
        {
            std::lock_guard<std::mutex> lock(g_ctlMutex);
            g_ctl.push_back(std::move(fn));
        }

        // [sa] entities of ended scripts waiting to be released by the next frame job (kind, handle)
        std::deque<std::pair<char, uint32_t>> g_release;
        uint64_t g_released = 0, g_refused = 0;
        std::atomic<bool> g_sessionOff{false}; // [sa] switched off after too many errors (sa_diag.h): every script stops

        void stop(Script &s, const std::string &why, bool error = true)
        {
            if (s.done)
                return;
            s.done = true;
            s.stopped = error;
            s.why = why;
            s.files.clear();
            audio::removeOwner(&s);
            if (g_releaseOnEnd)
                g_release.insert(g_release.end(), s.owned.begin(), s.owned.end());
            s.owned.clear();
            logLine(s.who(), (error ? "stopped: " : "ended: ") + why + fmt<512>(" (offset 0x%X, %llu instructions)", s.ip,
                                                                               static_cast<unsigned long long>(s.executed)));
            // [sa] health: an opcode this build does not run is a refusal; a script that went wrong is an error
            if (error && (why.find("refused") != std::string::npos || why.find("not supported") != std::string::npos ||
                          why.find("not handled") != std::string::npos || why.find("by command") != std::string::npos ||
                          // [sa] a script's own runtime fault (a stale handle, a bad array index, a global it may not write) stops that
                          // script only: it is not a fault of this layer and must not switch every script off (SA_CLEO_STRICT_HEALTH=1: as before)
                          (!sa_env::isSet("SA_CLEO_STRICT_HEALTH") && (why.find("not a live") != std::string::npos || why.find("outside the array") != std::string::npos ||
                                                                      why.find("writes global variable") != std::string::npos || why.find("is out of range") != std::string::npos))))
                diag::health::refusal("cleo", s.who() + ": " + why);
            else if (error)
                diag::health::error("cleo", s.who() + ": " + why);
        }

        bool scriptExt(const fs::path &p, bool startup)
        {
            const std::string e = lower(p.extension().string());
            // .cs / .csa start with the game (CLEO: .csa = San Andreas only); .cs3 / .cs4 are CLEO3 / CLEO4 scripts (the same
            // bytecode, the same loader); .csi only when another script starts it (0A92) and .cm (a custom mission) only
            // when a script launches it (0A94)
            return e == ".cs" || e == ".csa" || e == ".cs3" || e == ".cs4" || (!startup && (e == ".csi" || e == ".cm"));
        }

        // mod.ini: permissions=cleo_globals,cleo_any,cleo_memory
        bool modAllows(const fs::path &dir, const char *what)
        {
            std::ifstream in(dir / "mod.ini");
            std::string l;
            while (std::getline(in, l))
            {
                l = lower(l);
                if (l.rfind("permissions", 0) == 0 && l.find(what) != std::string::npos)
                    return true;
            }
            // [sa] granted in the manager (Mod Bay "Allow"): modmanager.ini [allow] <folder>=perm,perm in the mods folder
            // (SA_MODS_ALLOW=0: mod.ini only)
            static const bool viaManager = sa_env::defaultOn("SA_MODS_ALLOW");
            if (viaManager)
            {
                fs::path root = dir.parent_path();
                if (lower(root.filename().string()) == "modloader")
                    root = root.parent_path();
                std::ifstream mm(root / "modmanager.ini");
                bool in_allow = false;
                const std::string folder = lower(dir.filename().string());
                while (std::getline(mm, l))
                {
                    while (!l.empty() && (l.back() == '\r' || l.back() == ' '))
                        l.pop_back();
                    l = lower(l);
                    if (!l.empty() && l[0] == '[')
                    {
                        in_allow = l == "[allow]";
                        continue;
                    }
                    const size_t eq = l.find('=');
                    if (in_allow && eq != std::string::npos)
                    {
                        std::string k = l.substr(0, eq);
                        while (!k.empty() && k.back() == ' ')
                            k.pop_back();
                        if (k == folder && l.find(what, eq) != std::string::npos)
                            return true;
                    }
                }
            }
            return false;
        }
        bool modAllowsGlobals(const fs::path &dir) { return modAllows(dir, "cleo_globals"); }
        std::shared_ptr<Script> makeScript(const std::string &mod, const fs::path &modDir, const fs::path &file, bool allowGlobals,
                                           std::string &err)
        {
            std::error_code ec;
            const auto size = fs::file_size(file, ec);
            if (ec || size < 2 || size > kMaxFileBytes)
            {
                err = "unreadable or too large";
                return nullptr;
            }
            auto img = std::make_shared<std::vector<uint8_t>>(static_cast<size_t>(size));
            std::ifstream in(file, std::ios::binary);
            if (!in.read(reinterpret_cast<char *>(img->data()), static_cast<std::streamsize>(size)))
            {
                err = "read error";
                return nullptr;
            }
            auto s = std::make_shared<Script>();
            s->mod = mod;
            s->modDir = modDir;
            s->file = file;
            s->rel = fs::relative(file, modDir, ec).generic_string();
            s->allowGlobals = allowGlobals || g_allowGlobals;
            s->allowAny = g_allowAny || modAllows(modDir, "cleo_any");
            s->allowMemory = g_allowMemory || modAllows(modDir, "cleo_memory");
            s->image = img;
            std::string stem = file.stem().string();
            for (char &c : stem)
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            std::memcpy(s->st + kOffName, stem.c_str(), std::min<size_t>(7, stem.size()));
            s->st[kOffActive] = 1;
            return s;
        }


        // assets: set when the mod also has models / textures (a model pack that ships scripts: its scripts start last)
        std::vector<fs::path> modScriptFiles(const fs::path &dir, bool *assets = nullptr)
        {
            std::vector<fs::path> out;
            std::error_code ec;
            for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
            {
                if (assets && !*assets && it->is_regular_file(ec))
                {
                    const std::string e = lower(it->path().extension().string());
                    *assets = e == ".dff" || e == ".txd" || e == ".img";
                }
                if (it->is_regular_file(ec) && scriptExt(it->path(), true))
                {
                    const std::string rel = lower(fs::relative(it->path(), dir, ec).generic_string());
                    if (rel.rfind("save/", 0) != 0 && rel.rfind("_disabled/", 0) != 0)
                        out.push_back(it->path());
                }
            }
            std::sort(out.begin(), out.end());
            // a mod that ships one script twice (foo.cs for the PC, foo.csa for the mobile CLEO): only the .cs runs
            std::map<std::string, int> csStems;
            for (const auto &p : out)
                if (lower(p.extension().string()) == ".cs")
                    ++csStems[lower(p.stem().string())];
            out.erase(std::remove_if(out.begin(), out.end(),
                                     [&](const fs::path &p) { return lower(p.extension().string()) == ".csa" && csStems.count(lower(p.stem().string())); }),
                      out.end());
            // [sa] the same for foo.cs3 / foo.cs4 next to foo.cs (or each other): one copy runs, the newest flavour (.cs, .cs4, .cs3)
            std::map<std::string, int> cs4Stems;
            for (const auto &p : out)
                if (lower(p.extension().string()) == ".cs4")
                    ++cs4Stems[lower(p.stem().string())];
            out.erase(std::remove_if(out.begin(), out.end(),
                                     [&](const fs::path &p) {
                                         const std::string e = lower(p.extension().string()), st = lower(p.stem().string());
                                         return ((e == ".cs3" || e == ".cs4") && csStems.count(st)) || (e == ".cs3" && cs4Stems.count(st));
                                     }),
                      out.end());
            return out;
        }
        std::string signature(const std::vector<fs::path> &files)
        {
            std::string sig;
            std::error_code ec;
            for (const auto &f : files)
                sig += f.generic_string() + ":" + std::to_string(static_cast<unsigned long long>(fs::file_size(f, ec))) + ":" +
                       std::to_string(static_cast<long long>(fs::last_write_time(f, ec).time_since_epoch().count())) + ";";
            return sig;
        }

        // [sa] threads alive (ended / stopped ones do not count against g_maxThreads)
        size_t aliveCount()
        {
            return static_cast<size_t>(std::count_if(g_scripts.begin(), g_scripts.end(), [](const auto &s) { return !s->done; }));
        }
        // scripts that found no free thread: started when others end
        struct Deferred
        {
            std::string mod;
            fs::path dir, file;
            bool globals = false;
        };
        std::deque<Deferred> g_deferred;

        void unloadMod(const std::string &mod)
        {
            for (auto &s : g_scripts)
                if (s->mod == mod && !s->done)
                    stop(*s, "unloaded", false);
            g_scripts.erase(std::remove_if(g_scripts.begin(), g_scripts.end(), [&](const auto &s) { return s->mod == mod; }), g_scripts.end());
            g_deferred.erase(std::remove_if(g_deferred.begin(), g_deferred.end(), [&](const Deferred &d) { return d.mod == mod; }), g_deferred.end());
        }
        bool startFile(const std::string &mod, const fs::path &dir, const fs::path &f, bool globals, const char *how)
        {
            std::string err;
            auto s = makeScript(mod, dir, f, globals, err);
            if (!s)
            {
                logLine(mod, f.filename().string() + ": " + err);
                return false;
            }
            logLine(s->who(), fmt<512>("%s (%zu bytes)%s%s%s%s", how, s->image->size(), *s->flavour() ? (std::string(" [") + s->flavour() + "]").c_str() : "", s->allowGlobals ? " (may write globals)" : "",
                                  s->allowAny ? " (unchecked game commands)" : "", s->allowMemory ? " (may write memory)" : ""));
            g_scripts.push_back(s);
            return true;
        }
        void loadMod(const std::string &mod, const fs::path &dir, const std::vector<fs::path> &files)
        {
            const bool globals = modAllowsGlobals(dir);
            std::vector<std::string> waiting;
            for (const auto &f : files)
            {
                if (aliveCount() >= g_maxThreads)
                {
                    g_deferred.push_back({mod, dir, f, globals});
                    waiting.push_back(f.filename().string());
                    continue;
                }
                startFile(mod, dir, f, globals, "loaded");
            }
            if (!waiting.empty())
            {
                std::string names;
                for (size_t i = 0; i < waiting.size() && i < 8; ++i)
                    names += (i ? ", " : "") + waiting[i];
                if (waiting.size() > 8)
                    names += fmt<512>(" and %zu more", waiting.size() - 8);
                logLine(mod, fmt<512>("%zu CLEO scripts running at once (the cap, SA_CLEO_MAX_THREADS): %zu of this mod wait and start when others end: %s",
                                 g_maxThreads, waiting.size(), names.c_str()));
            }
        }
        // starts waiting scripts while threads are free (game thread)
        void startDeferred()
        {
            while (!g_deferred.empty() && aliveCount() < g_maxThreads)
            {
                Deferred d = std::move(g_deferred.front());
                g_deferred.pop_front();
                startFile(d.mod, d.dir, d.file, d.globals, "started (a thread became free)");
            }
        }

        // The script files of the enabled mods and their signatures: file-system calls only (any thread).
        struct ScannedMod
        {
            std::string name;
            fs::path dir;
            std::vector<fs::path> files;
            std::string sig;
            bool assets = false; // the mod has models / textures too
        };
        std::vector<ScannedMod> scanMods(const std::vector<mods::ModDisc::ModEntry> &enabled)
        {
            std::vector<ScannedMod> out;
            for (const auto &e : enabled)
            {
                bool assets = false;
                auto files = modScriptFiles(e.dir, &assets);
                if (files.empty())
                    continue;
                std::string sig = signature(files);
                out.push_back({e.name, e.dir, std::move(files), std::move(sig), assets});
            }
            // [sa] script mods (CLEO packs) take the threads first; scripts bundled with model packs come after them
            std::stable_partition(out.begin(), out.end(), [](const ScannedMod &m) { return !m.assets; });
            return out;
        }

        // [sa] The periodic hot-reload check (every 60 frames) walked every enabled mod's folder on the game thread: with
        // the HD vehicle pack ~1200 entries and an fs::relative (realpath) per file, a few ms of file-system calls in one
        // frame. It now runs on a helper thread; the game thread only compares the signatures when the walk is done.
        // Start, loads, `cleo reload` and a mod rescan still check at once. SA_CLEO_SCAN_ASYNC=0: on the game thread.
        bool scanAsync()
        {
            static const bool on = sa_env::defaultOn("SA_CLEO_SCAN_ASYNC");
            return on;
        }
        struct AsyncScan
        {
            std::mutex mutex;
            bool done = false;
            std::vector<ScannedMod> result;
        };
        std::shared_ptr<AsyncScan> g_scan; // the walk in flight (game thread owns the pointer)
        uint64_t g_scanEpoch = 0;          // bumped by every synchronous check: a walk started before it is dropped
        uint64_t g_scanStartEpoch = 0;

        void applyScan(const std::vector<ScannedMod> &scanned, const std::string &only, std::string *report)
        {
            std::map<std::string, std::string> seen;
            for (const auto &e : scanned)
            {
                seen[e.name] = e.sig;
                const auto it = g_modSig.find(e.name);
                const bool force = !only.empty() && lower(only) == lower(e.name);
                if (it != g_modSig.end() && it->second == e.sig && !force)
                    continue;
                if (it != g_modSig.end())
                {
                    unloadMod(e.name);
                    trainer::showToast("CLEO scripts reloaded: " + e.name);
                }
                loadMod(e.name, e.dir, e.files);
                if (report)
                    *report += " " + e.name;
            }
            for (auto it = g_modSig.begin(); it != g_modSig.end();)
                if (!seen.count(it->first))
                {
                    unloadMod(it->first);
                    it = g_modSig.erase(it);
                }
                else
                    ++it;
            for (auto &[k, v] : seen)
                g_modSig[k] = v;
        }

        // Loads new / changed mods, drops removed ones. only: reload this mod even if unchanged ("" = changed ones only).
        void sync(const std::string &only, std::string *report)
        {
            auto *md = mods::current();
            if (!md)
                return;
            ++g_scanEpoch;
            applyScan(scanMods(md->enabledMods()), only, report);
        }

        // The periodic check: starts a walk on a helper thread, applies a finished one (game thread).
        void pollScan()
        {
            auto *md = mods::current();
            if (!md)
                return;
            if (!g_scan)
            {
                g_scan = std::make_shared<AsyncScan>();
                g_scanStartEpoch = g_scanEpoch;
                std::thread([scan = g_scan, enabled = md->enabledMods()] {
                    auto r = scanMods(enabled);
                    std::lock_guard<std::mutex> lock(scan->mutex);
                    scan->result = std::move(r);
                    scan->done = true;
                }).detach();
            }
        }
        void takeScan()
        {
            if (!g_scan)
                return;
            std::vector<ScannedMod> r;
            {
                std::lock_guard<std::mutex> lock(g_scan->mutex);
                if (!g_scan->done)
                    return;
                r = std::move(g_scan->result);
            }
            g_scan.reset();
            if (g_scanStartEpoch == g_scanEpoch) // no synchronous check since it started
                applyScan(r, {}, nullptr);
        }

        // ---- operands ----
        struct Opd
        {
            char kind = 0;
            uint8_t type = 0;
            uint32_t pos = 0, len = 0; // pos: the type byte (or the first character of an untyped label)
            uint32_t raw = 0;          // immediate bits / variable index or byte offset
            uint16_t arrBase = 0, arrIdx = 0;
            uint8_t arrSize = 0, arrFlags = 0;
        };
        bool isGlobalType(uint8_t t) { return t == 2 || t == 7 || t == 0x0A || t == 0x0C || t == 0x10 || t == 0x12; }
        bool isVarType(uint8_t t) { return (t >= 2 && t <= 3) || (t >= 7 && t <= 8) || (t >= 0x0A && t <= 0x0D) || t >= 0x10; }
        bool isOut(char k) { return k == 'I' || k == 'F' || k == 'N' || k == 'C' || k == 'V' || k == 'J' || k == 'S' || k == 'w'; }

        // reads one operand at p; false: bad bytes (err set)
        bool readOpd(const std::vector<uint8_t> &d, uint32_t &p, char kind, Opd &o, std::string &err)
        {
            o = {};
            o.kind = kind;
            o.pos = p;
            if (p >= d.size())
                return err = "operand past the end of the file", false;
            const uint8_t t = d[p];
            auto need = [&](uint32_t n) {
                if (p + n > d.size())
                {
                    err = "operand past the end of the file";
                    return false;
                }
                return true;
            };
            uint32_t n = 0;
            switch (t)
            {
            case 1: case 6: n = 4; break;
            case 2: case 3: case 5: case 0x0A: case 0x0B: case 0x10: case 0x11: n = 2; break;
            case 4: n = 1; break;
            case 7: case 8: case 0x0C: case 0x0D: case 0x12: case 0x13: n = 6; break;
            case 9: n = 8; break;
            case 0x0F: n = 16; break;
            case 0x0E:
                if (!need(2))
                    return false;
                n = 1u + d[p + 1];
                break;
            default:
                if ((kind == 's' || kind == 'S') && t >= 0x20 && t < 0x7F) // an old-style label: 8 characters, no type byte
                {
                    if (!need(8))
                        return false;
                    o.type = 0x09;
                    o.len = 8;
                    p += 8;
                    o.pos = o.pos | 0x80000000u; // marks "untyped"
                    return true;
                }
                return err = fmt<512>("bad operand type 0x%02X", t), false;
            }
            if (t > 8 && t != 0x0E && kind != 's' && kind != 'S' && kind != '*' && kind != 'n' && kind != 'N' && kind != 'w')
                return err = fmt<512>("text operand (type 0x%02X) where a number is expected", t), false;
            if (!need(1 + n))
                return false;
            o.type = t;
            o.len = 1 + n;
            const uint8_t *b = d.data() + p + 1;
            switch (t)
            {
            case 1: case 6: std::memcpy(&o.raw, b, 4); break;
            case 4: o.raw = static_cast<uint32_t>(static_cast<int32_t>(static_cast<int8_t>(b[0]))); break;
            case 5: { int16_t v; std::memcpy(&v, b, 2); o.raw = static_cast<uint32_t>(static_cast<int32_t>(v)); break; }
            case 2: case 3: case 0x0A: case 0x0B: case 0x10: case 0x11: { uint16_t v; std::memcpy(&v, b, 2); o.raw = v; break; }
            case 7: case 8: case 0x0C: case 0x0D: case 0x12: case 0x13:
                std::memcpy(&o.arrBase, b, 2);
                std::memcpy(&o.arrIdx, b + 2, 2);
                o.arrSize = b[4];
                o.arrFlags = b[5];
                break;
            default: break;
            }
            p += o.len;
            return true;
        }

        // decodes the instruction at ip: operands per the table signature; false: err set
        bool decodeAt(const std::vector<uint8_t> &d, uint32_t ip, const Op &op, std::vector<Opd> &out, uint32_t &len, std::string &err)
        {
            out.clear();
            uint32_t p = ip + 2;
            for (const char *k = op.sig; *k; ++k)
            {
                if (*k == '*')
                {
                    for (int guard = 0;; ++guard)
                    {
                        if (p >= d.size() || guard > 64)
                            return err = "list of values without end", false;
                        if (d[p] == 0)
                        {
                            ++p;
                            break;
                        }
                        Opd o;
                        if (!readOpd(d, p, '*', o, err))
                            return false;
                        out.push_back(o);
                    }
                    continue;
                }
                Opd o;
                if (!readOpd(d, p, *k, o, err))
                    return false;
                out.push_back(o);
            }
            len = p - ip;
            return true;
        }

        // where a variable operand lives: local index or global byte offset, and its size in 32-bit words
        struct Loc
        {
            bool global = false;
            uint32_t at = 0;
            int words = 1;
        };
        bool locate(Script &s, const Opd &o, Loc &l, std::string &err)
        {
            const uint8_t t = o.type;
            l.words = (t == 0x0A || t == 0x0B || t == 0x0C || t == 0x0D) ? 2 : (t >= 0x10 ? 4 : 1);
            if (t == 2 || t == 0x0A || t == 0x10)
                l = {true, o.raw, l.words};
            else if (t == 3 || t == 0x0B || t == 0x11)
                l = {false, o.raw, l.words};
            else if (t == 7 || t == 8 || t == 0x0C || t == 0x0D || t == 0x12 || t == 0x13)
            {
                // index variable: global when bit 7 of the flags is set
                uint32_t idx;
                if (o.arrFlags & 0x80)
                {
                    if (o.arrIdx + 4u > kGlobalLimit)
                        return err = "array index variable out of range", false;
                    idx = r32(addr::kScriptSpace + o.arrIdx);
                }
                else
                {
                    if (o.arrIdx >= kLocals)
                        return err = "array index variable out of range", false;
                    idx = s.local(o.arrIdx);
                }
                if (o.arrSize && idx >= o.arrSize)
                    return err = fmt<512>("array index %u outside the array (size %u)", idx, o.arrSize), false;
                const bool global = (t == 7 || t == 0x0C || t == 0x12);
                l.global = global;
                l.at = global ? o.arrBase + idx * 4u * static_cast<uint32_t>(l.words) : o.arrBase + idx * static_cast<uint32_t>(l.words);
            }
            else
                return err = "not a variable", false;
            if (l.global ? (l.at + 4u * l.words > kGlobalLimit) : (l.at + l.words > kLocals))
                return err = l.global ? fmt<512>("global variable at byte %u is out of range", l.at) : fmt<512>("local variable %u is out of range (0-33)", l.at), false;
            return true;
        }
        bool readVar(Script &s, const Opd &o, uint32_t &v, std::string &err)
        {
            Loc l;
            if (!locate(s, o, l, err))
                return false;
            v = l.global ? r32(addr::kScriptSpace + l.at) : s.local(static_cast<int>(l.at));
            return true;
        }
        bool eval(Script &s, const Opd &o, uint32_t &v, std::string &err)
        {
            if (o.type == 1 || o.type == 4 || o.type == 5 || o.type == 6)
                return v = o.raw, true;
            if (isVarType(o.type))
                return readVar(s, o, v, err);
            return err = "a number was expected", false;
        }
        bool writeVar(Script &s, const Opd &o, uint32_t v, std::string &err)
        {
            Loc l;
            if (!locate(s, o, l, err))
                return false;
            if (l.global)
            {
                if (!s.allowGlobals)
                    return err = fmt<512>("writes global variable at byte %u (mod.ini permissions=cleo_globals allows it)", l.at), false;
                w32(addr::kScriptSpace + l.at, v);
            }
            else
                s.local(static_cast<int>(l.at)) = v;
            return true;
        }
        bool text(Script &s, const Opd &o, std::string &out, std::string &err)
        {
            const auto &d = *s.image;
            const uint32_t pos = o.pos & 0x7FFFFFFFu;
            auto fromBytes = [&](const uint8_t *b, size_t n) {
                out.assign(reinterpret_cast<const char *>(b), n);
                out.resize(std::strlen(out.c_str()));
            };
            if (o.pos & 0x80000000u)
                return fromBytes(d.data() + pos, 8), true;
            switch (o.type)
            {
            case 0x09: return fromBytes(d.data() + pos + 1, 8), true;
            case 0x0F: return fromBytes(d.data() + pos + 1, 16), true;
            case 0x0E: return fromBytes(d.data() + pos + 2, d[pos + 1]), true;
            default: break;
            }
            if (isVarType(o.type) && o.type >= 0x0A)
            {
                Loc l;
                if (!locate(s, o, l, err))
                    return false;
                uint8_t b[16] = {};
                for (int i = 0; i < l.words; ++i)
                {
                    const uint32_t w = l.global ? r32(addr::kScriptSpace + l.at + 4u * i) : s.local(static_cast<int>(l.at) + i);
                    std::memcpy(b + 4 * i, &w, 4);
                }
                fromBytes(b, static_cast<size_t>(4 * l.words));
                return true;
            }
            return err = "text expected (string pointers in number variables are not supported)", false;
        }
        bool writeText(Script &s, const Opd &o, const std::string &t, std::string &err)
        {
            if (!(o.type == 0x0B || o.type == 0x11 || o.type == 0x0A || o.type == 0x10 || o.type == 0x0C || o.type == 0x0D || o.type == 0x12 ||
                  o.type == 0x13))
                return err = "a string variable (@s / @v) was expected", false;
            Loc l;
            if (!locate(s, o, l, err))
                return false;
            if (l.global && !s.allowGlobals)
                return err = "writes a global string variable", false;
            uint8_t b[16] = {};
            std::memcpy(b, t.data(), std::min<size_t>(t.size(), static_cast<size_t>(4 * l.words - 1)));
            for (int i = 0; i < l.words; ++i)
            {
                uint32_t w;
                std::memcpy(&w, b + 4 * i, 4);
                if (l.global)
                    w32(addr::kScriptSpace + l.at + 4u * i, w);
                else
                    s.local(static_cast<int>(l.at) + i) = w;
            }
            return true;
        }

        // ---- checks of game operands ----
        using script::liveHandle; // a script handle still live in its pool (sa_script.h)
        bool validWeapon(int32_t w) { return w >= 0 && w <= 46 && !(w >= 19 && w <= 21); }

        // ---- [sa] entities the scripts create ----
        char createdKind(uint16_t id)
        {
            switch (id)
            {
            case 0x009A: case 0x0129: case 0x01C8: case 0x0376: case 0x0560: case 0x0561: // CREATE_CHAR, _INSIDE_CAR, _AS_PASSENGER, random chars
                return 'c';
            case 0x00A5: // CREATE_CAR
                return 'v';
            case 0x0107: case 0x029B: // CREATE_OBJECT, CREATE_OBJECT_NO_OFFSET
                return 'j';
            default:
                return 0;
            }
        }
        char releasedKind(uint16_t id) // DELETE_* and MARK_*_AS_NO_LONGER_NEEDED: the script gave it back itself
        {
            switch (id)
            {
            case 0x009B: case 0x01C2: return 'c';
            case 0x00A6: case 0x01C3: return 'v';
            case 0x0108: case 0x01C4: return 'j';
            default: return 0;
            }
        }
        uint32_t poolPtrOf(char k) { return k == 'c' ? addr::kPedPoolPtr : k == 'v' ? addr::kVehPoolPtr : addr::kObjPoolPtr; }
        const char *kindName(char k) { return k == 'c' ? "peds" : k == 'v' ? "vehicles" : "objects"; }
        struct PoolCount
        {
            uint32_t size = 0, free = 0;
        };
        PoolCount poolCount(char k)
        {
            PoolCount c;
            const uint32_t pool = r32(poolPtrOf(k)), flags = r32(pool + 4), size = r32(pool + 8);
            if (!pool || !flags || size > 0x10000u || !inRam(flags, size))
                return c;
            c.size = size;
            for (uint32_t i = 0; i < size; ++i)
                c.free += (ram()[flags + i] & 0x80) != 0;
            return c;
        }
        // all CLEO scripts together: about 2/7 of the ped pool (40 of 140), 1/7 of the vehicles (20 of 140), 1/6 of the objects
        int entityCap(char k, uint32_t size)
        {
            const int set = k == 'c' ? g_maxPeds : k == 'v' ? g_maxVehicles : g_maxObjects;
            if (set >= 0)
                return set;
            return static_cast<int>(k == 'c' ? size * 2 / 7 : k == 'v' ? size / 7 : size / 6);
        }
        // free slots left to the game (population, missions, the player's car): 20 of 140 peds, 10 vehicles, 60 objects
        uint32_t entityReserve(char k, uint32_t size)
        {
            return k == 'c' ? std::max<uint32_t>(8, size / 7) : k == 'v' ? std::max<uint32_t>(6, size / 14) : std::max<uint32_t>(16, size / 10);
        }
        void pruneOwned()
        {
            for (auto &sp : g_scripts)
                sp->owned.erase(std::remove_if(sp->owned.begin(), sp->owned.end(),
                                               [](const std::pair<char, uint32_t> &e) { return !liveHandle(poolPtrOf(e.first), e.second); }),
                                sp->owned.end());
        }
        size_t ownedCount(char k)
        {
            size_t n = 0;
            for (const auto &sp : g_scripts)
                n += static_cast<size_t>(std::count_if(sp->owned.begin(), sp->owned.end(), [k](const auto &e) { return e.first == k; }));
            return n;
        }

        // ---- condition flag (as CRunningScript::UpdateCompareFlag) ----
        void setCond(Script &s, bool v, bool notFlag)
        {
            if (notFlag)
                v = !v;
            uint16_t op;
            std::memcpy(&op, s.st + kOffLogicalOp, 2);
            uint8_t &cond = s.st[kOffCond];
            if (op == 0)
                cond = v;
            else if (op >= 1 && op <= 8)
            {
                cond = cond && v;
                op = op == 1 ? 0 : op - 1;
            }
            else if (op >= 21 && op <= 28)
            {
                cond = cond || v;
                op = op == 21 ? 0 : op - 1;
            }
            std::memcpy(s.st + kOffLogicalOp, &op, 2);
        }

        // ---- keys ----
        int vkToKey(uint32_t vk) { return vk::toKey(vk); } // game/sa_vk.h (the Mod keys page reads the same table)
        using modscript::keysForGame; // sa_modscript.h
        bool keyDown(uint32_t vk)
        {
            const int k = vkToKey(vk);
            if (!k || !keysForGame(k))
                return false;
            if (vk == 0x10)
                return ps2control::keyDown(platform::KEY_LEFT_SHIFT) || ps2control::keyDown(platform::KEY_RIGHT_SHIFT);
            if (vk == 0x11)
                return ps2control::keyDown(platform::KEY_LEFT_CONTROL) || ps2control::keyDown(platform::KEY_RIGHT_CONTROL);
            if (vk == 0x12)
                return ps2control::keyDown(platform::KEY_LEFT_ALT) || ps2control::keyDown(platform::KEY_RIGHT_ALT);
            return ps2control::keyDown(k);
        }
        // typed characters for TEST_CHEAT (letters and digits, newest last)
        std::string g_typed;
        std::vector<uint8_t> g_keyPrev;
        void pollTyped()
        {
            if (g_keyPrev.size() < 128)
                g_keyPrev.assign(128, 0);
            for (int c = '0'; c <= 'Z'; ++c)
            {
                if (c > '9' && c < 'A')
                    continue;
                const bool down = ps2control::keyDown(c) && keysForGame(c);
                if (down && !g_keyPrev[c])
                {
                    g_typed.push_back(static_cast<char>(c));
                    if (g_typed.size() > 32)
                        g_typed.erase(0, g_typed.size() - 32);
                }
                g_keyPrev[c] = down;
            }
        }

        // ---- text ----
        // printf-like formatting with the CLEO argument list (%d %i %u %x %X %o %c %f %e %g %s %%, flags / width / precision)
        bool format(Script &s, const std::string &f, const std::vector<Opd> &args, size_t first, std::string &out, std::string &err)
        {
            size_t ai = first;
            out.clear();
            for (size_t i = 0; i < f.size(); ++i)
            {
                if (f[i] != '%')
                {
                    out += f[i];
                    continue;
                }
                size_t j = i + 1;
                while (j < f.size() && std::strchr("-+ #0123456789.", f[j]))
                    ++j;
                if (j >= f.size())
                    break;
                const char conv = f[j];
                const std::string spec = f.substr(i, j - i);
                i = j;
                if (conv == '%')
                {
                    out += '%';
                    continue;
                }
                if (ai >= args.size())
                    return err = "format: fewer values than % fields", false;
                const Opd &a = args[ai++];
                char buf[128];
                if (conv == 's')
                {
                    std::string t;
                    if (!text(s, a, t, err))
                        return false;
                    std::snprintf(buf, sizeof buf, (spec + "s").c_str(), t.c_str());
                }
                else
                {
                    uint32_t v;
                    if (!eval(s, a, v, err))
                        return false;
                    if (std::strchr("fFeEgG", conv))
                        std::snprintf(buf, sizeof buf, (spec + conv).c_str(), static_cast<double>(asF(v)));
                    else if (std::strchr("diuxXoc", conv))
                        std::snprintf(buf, sizeof buf, (spec + conv).c_str(), static_cast<int>(v));
                    else
                        return err = fmt<512>("format: %%%c is not supported", conv), false;
                }
                out += buf;
            }
            return true;
        }
        // game text commands are not able to show text that is not in the game's text table: labels added by 0ADF show here
        void show(const std::string &t)
        {
            std::string x = t;
            for (char &c : x)
                if (c == '~') // colour / button tokens of the game's text (~r~, ~k~...) are dropped with their letter
                    c = ' ';
            trainer::showToast(x.size() > 200 ? x.substr(0, 200) : x);
        }

        // ---- files (inside the mod folder) ----
        bool safeRel(const std::string &rel)
        {
            if (rel.empty() || rel.size() > 200 || rel[0] == '/' || rel[0] == '\\' || rel.find(':') != std::string::npos)
                return false;
            std::string r = rel;
            std::replace(r.begin(), r.end(), '\\', '/');
            for (const auto &part : fs::path(r))
                if (part == "..")
                    return false;
            return true;
        }
        fs::path modPath(Script &s, const std::string &rel)
        {
            std::string r = rel;
            std::replace(r.begin(), r.end(), '\\', '/');
            const fs::path local = s.file.parent_path() / r;
            std::error_code ec;
            if (fs::exists(local, ec))
                return local;
            return s.modDir / r;
        }

        // a file a script names (CLEO paths are relative to the game folder: "CLEO\\x.mp3"): looked up, ignoring case, next
        // to the script, in the mod folder, and without a leading "cleo\\"; it must stay inside the mod folder
        bool findModFile(Script &s, const std::string &name, fs::path &out)
        {
            std::string r = name;
            std::replace(r.begin(), r.end(), '\\', '/');
            while (!r.empty() && r[0] == '/')
                r.erase(0, 1);
            if (!safeRel(r))
                return false;
            auto lookup = [&](const fs::path &base, const std::string &rel) {
                fs::path cur = base;
                std::error_code ec;
                for (const auto &part : fs::path(rel))
                {
                    const std::string want = lower(part.string());
                    bool found = false;
                    for (fs::directory_iterator it(cur, ec), end; !ec && it != end; it.increment(ec))
                        if (lower(it->path().filename().string()) == want)
                        {
                            cur = it->path();
                            found = true;
                            break;
                        }
                    if (!found)
                        return false;
                }
                if (!fs::is_regular_file(cur, ec))
                    return false;
                const fs::path canon = fs::weakly_canonical(cur, ec), root = fs::weakly_canonical(s.modDir, ec);
                const std::string c = canon.generic_string(), rt = root.generic_string();
                if (c.compare(0, rt.size(), rt) != 0)
                    return false;
                out = canon;
                return true;
            };
            const std::string lr = lower(r);
            const std::string noCleo = lr.rfind("cleo/", 0) == 0 ? r.substr(5) : r;
            return lookup(s.file.parent_path(), r) || lookup(s.modDir, r) || lookup(s.file.parent_path(), noCleo) || lookup(s.modDir, noCleo) ||
                   lookup(s.modDir / "cleo", noCleo);
        }

        // entity address from a handle (pool objects + slot * size), 0 when not live
        uint32_t entityPtr(int kind, uint32_t h)
        {
            const uint32_t poolPtr = kind == 'c' ? addr::kPedPoolPtr : kind == 'v' ? addr::kVehPoolPtr : addr::kObjPoolPtr;
            const uint32_t size = kind == 'c' ? 0x810u : kind == 'v' ? 0xA80u : 0x19Cu;
            if (!liveHandle(poolPtr, h))
                return 0;
            return r32(r32(poolPtr)) + (h >> 8) * size;
        }
        bool entityPos(uint32_t ent, float p[3])
        {
            if (!ent)
                return false;
            const uint32_t m = r32(ent + 0x14);
            const uint32_t a = inRam(m, 0x40) ? m + 0x30u : ent + 4u;
            for (int i = 0; i < 3; ++i)
                p[i] = asF(r32(a + 4u * i));
            return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
        }
        // 3D audio streams: distance to the player -> gain (full within 5 m, silent at 100 m)
        void update3dAudio()
        {
            struct Ctx
            {
                float lp[3];
                bool ok;
            } ctx{};
            ctx.ok = entityPos(entityPtr('c', r32(addr::kScriptSpace + 12)), ctx.lp);
            audio::forEach3d(
                [](const audio::Source &src, void *c) {
                    const Ctx &x = *static_cast<const Ctx *>(c);
                    float p[3] = {src.x, src.y, src.z};
                    if (src.kind && !entityPos(entityPtr(src.kind, src.entity), p))
                    {
                        audio::setDistanceGain(src.handle, 0.0f); // the entity is gone
                        return;
                    }
                    if (!x.ok)
                        return;
                    const float dx = p[0] - x.lp[0], dy = p[1] - x.lp[1], dz = p[2] - x.lp[2];
                    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
                    audio::setDistanceGain(src.handle, d <= 5.0f ? 1.0f : d >= 100.0f ? 0.0f : 5.0f / d * (1.0f - (d - 5.0f) / 95.0f));
                },
                &ctx);
        }

        // ---- running ----
        enum class Step { Next, Yield, CallGame };

        struct Pending
        {
            Script *s = nullptr;
            uint32_t ip = 0, len = 0, base = 0;
            uint16_t id = 0;
            bool jump = false;
            uint8_t sp = 0;
            char created = 0, released = 0; // [sa] a creation command (its output operand: out) / a release of relHandle
            Opd out;
            uint32_t relHandle = 0;
        } g_pending;
        bool g_releaseInFlight = false; // [sa] the job's game call is a release of an ended script's entity

        uint32_t jumpTarget(uint32_t raw) { const int32_t v = static_cast<int32_t>(raw); return static_cast<uint32_t>(v < 0 ? -v : v); }

        // runs host commands of s until one needs the game (CallGame, the scratch is prepared), it yields, or it ends
        Step run(Script &s, uint32_t scratch)
        {
            const auto &d = *s.image;
            std::vector<Opd> a;
            std::string err;
            for (;;)
            {
                if (s.done)
                    return Step::Yield;
                if ((s.steps & 31) == 31 &&
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_jobStart).count() > g_frameBudgetMs)
                {
                    if (!s.overruns++)
                        logLine(s.who(), fmt<512>("used the CLEO time of a frame (%.1f ms) without WAIT: continued next frame (logged once)", g_frameBudgetMs));
                    return Step::Yield;
                }
                if (s.steps >= g_maxSteps)
                {
                    if (!s.overruns++)
                        logLine(s.who(), fmt<512>("ran %d instructions in one frame without WAIT: continued next frame (logged once)", g_maxSteps));
                    return Step::Yield;
                }
                if (s.ip + 2 > d.size())
                {
                    stop(s, "ran past the end of the file");
                    return Step::Yield;
                }
                uint16_t raw;
                std::memcpy(&raw, d.data() + s.ip, 2);
                const uint16_t id = raw & 0x7FFF;
                const bool notFlag = raw & 0x8000;
                const Op *op = findOp(id);
                bool special = false;
                if (!op && id <= 0x0A49)
                    op = derivedOp(id, special);
                if (!op && s.allowAny && id <= 0x0A49)
                {
                    // not in the table: the game reads the operands itself; nothing is checked (permissions=cleo_any)
                    ++s.steps;
                    ++s.executed;
                    const uint32_t code = scratch + kScratchCode, script = scratch + kScratchScript;
                    if (!inRam(scratch, 0x3F0))
                    {
                        stop(s, fmt<512>("the job scratch 0x%X is outside guest RAM", scratch));
                        return Step::Yield;
                    }
                    const uint32_t n = std::min<uint32_t>(kWindow, static_cast<uint32_t>(d.size()) - s.ip);
                    std::memset(ram() + code, 0, kWindow);
                    std::memcpy(ram() + code, d.data() + s.ip, n);
                    const uint32_t base = code - s.ip;
                    std::memcpy(ram() + script, s.st, kSize);
                    w32(script + kOffBaseIp, base);
                    w32(script + kOffIp, code);
                    for (int i = 0; i < kStackDepth; ++i)
                    {
                        uint32_t off;
                        std::memcpy(&off, s.st + kOffStack + 4 * i, 4);
                        w32(script + kOffStack + 4u * i, base + off);
                    }
                    g_pending = {&s, s.ip, 0, base, id, true, s.st[kOffSp]};
                    ++s.gameCalls;
                    return Step::CallGame;
                }
                if (!op)
                {
                    stop(s, special ? fmt<512>("opcode %04X reads its operands itself (a list or a jump): not supported", id)
                                    : id <= 0x0A49 && g_cmdsReady && !g_cmds.empty() ? fmt<512>("opcode %04X is not a command of this game", id)
                                    : id >= 0x0A8C && id <= 0x0B3F
                                        ? fmt<512>("opcode %04X is a CLEO command this build does not have (CLEO3 / CLEO4 / CLEO5 additions such as file "
                                              "search, string files and memory helpers are not all implemented): not supported", id)
                                        : fmt<512>("opcode %04X is not supported", id));
                    return Step::Yield;
                }
                if (op->cls == Deny && !(g_memshim && shimOp(id)))
                {
                    stop(s, fmt<512>("opcode %04X %s refused: %s", id, op->name, denyWhy(id)));
                    return Step::Yield;
                }
                uint32_t len = 0;
                if (!decodeAt(d, s.ip, *op, a, len, err))
                {
                    stop(s, fmt<512>("opcode %04X %s: %s", id, op->name, err.c_str()));
                    return Step::Yield;
                }
                ++s.steps;
                ++s.executed;
                const uint32_t next = s.ip + len;
                auto fail = [&](const std::string &e) {
                    stop(s, fmt<512>("opcode %04X %s: %s", id, op->name, e.c_str()));
                    return Step::Yield;
                };
                auto val = [&](size_t i, uint32_t &v) { return i < a.size() && eval(s, a[i], v, err); };

                if (op->cls == Game)
                {
                    // checks the game's handler does not make
                    for (const Opd &o : a)
                    {
                        if (o.kind == 'l')
                        {
                            const uint32_t t = jumpTarget(o.raw);
                            if (t >= d.size())
                                return fail(fmt<512>("jump to 0x%X outside the script", t));
                            continue;
                        }
                        if (isVarType(o.type))
                        {
                            Loc l;
                            if (!locate(s, o, l, err))
                                return fail(err);
                            if (l.global && isOut(o.kind) && !s.allowGlobals)
                                return fail(fmt<512>("writes global variable at byte %u (mod.ini permissions=cleo_globals allows it)", l.at));
                        }
                        if (isOut(o.kind) && !isVarType(o.type))
                            return fail("an output operand is not a variable");
                        uint32_t v = 0;
                        const bool num = o.type <= 8;
                        if (!num)
                            continue;
                        if (!eval(s, o, v, err))
                            return fail(err);
                        if (o.kind == 'c' || o.kind == 'v' || o.kind == 'j')
                        {
                            const uint32_t pp = o.kind == 'c' ? addr::kPedPoolPtr : o.kind == 'v' ? addr::kVehPoolPtr : addr::kObjPoolPtr;
                            if (!liveHandle(pp, v))
                            {
                                // the game's handler checks the lookup for null (found in its code at start-up): a stale
                                // handle inside the pool's range is passed on, as on the PC
                                const auto ci = g_cmds.find(id);
                                const bool inRange = (v >> 8) < r32(r32(pp) + 8);
                                if (!(ci != g_cmds.end() && ci->second.nullSafe && inRange))
                                    return fail(fmt<512>("%s handle 0x%X is not a live %s", o.kind == 'c' ? "ped" : o.kind == 'v' ? "vehicle" : "object", v,
                                                    o.kind == 'c' ? "ped" : o.kind == 'v' ? "vehicle" : "object"));
                            }
                        }
                        if (o.kind == 'm' && (v >= kModelCount || !r32(kModelInfoPtrs + 4 * v)))
                            return fail(fmt<512>("model %d does not exist", static_cast<int32_t>(v)));
                        if (o.kind == 'p' && v > 1)
                            return fail(fmt<512>("player number %d", static_cast<int32_t>(v)));
                    }
                    // [sa] pad 2 / 3 do not exist here (the game reads past its two pads): see g_padCheck
                    if (g_padCheck && (id == 0x00E1 || id == 0x00E2 || id == 0x0494) && !a.empty())
                    {
                        uint32_t pad = 0;
                        if (val(0, pad) && pad > 1)
                        {
                            uint32_t btn = 0;
                            if (g_pad3Keys && pad == 3 && id == 0x00E1 && val(1, btn) && btn >= 1 && btn <= 9)
                            {
                                if (!s.loggedPad)
                                {
                                    s.loggedPad = true;
                                    logLine(s.who(), fmt<512>("pad 3 (CLEO for Android's touch zones) reads the digit keys 1-9 here (SA_CLEO_PAD3_KEYS=0: always false)"));
                                }
                                modkeys::noteScriptKey(s.mod, s.rel, 0x30u + btn); // [sa] SA_MODKEYS
                                setCond(s, keyDown(0x30u + btn), notFlag);
                                s.ip = next;
                                continue;
                            }
                            if (!s.loggedPad)
                            {
                                s.loggedPad = true;
                                logLine(s.who(), fmt<512>("pad %d does not exist on the console game (it has pads 0 and 1; CLEO for Android uses pad 3 "
                                                     "for touch zones): %s %s (logged once)",
                                                     static_cast<int32_t>(pad), op->name, id == 0x00E1 ? "is false" : "stops the thread"));
                            }
                            if (id != 0x00E1)
                                return fail(fmt<512>("pad %d does not exist", static_cast<int32_t>(pad)));
                            setCond(s, false, notFlag);
                            s.ip = next;
                            continue;
                        }
                    }
                    // [sa] the entity guard: refuse a creation that would pass the CLEO cap or eat the game's reserve of free slots
                    const char created = g_entityGuard ? createdKind(id) : 0;
                    if (created)
                    {
                        pruneOwned();
                        const PoolCount pc = poolCount(created);
                        const size_t mine = ownedCount(created);
                        const int cap = entityCap(created, pc.size);
                        const uint32_t reserve = entityReserve(created, pc.size);
                        if (pc.size && (static_cast<int64_t>(mine) >= cap || pc.free <= reserve))
                        {
                            if (!g_refused++)
                                trainer::showToast(std::string("CLEO: too many ") + kindName(created) + ", a script was stopped");
                            return fail(fmt<512>("refused: CLEO scripts have %zu %s (cap %d) and the game's pool has %u of %u slots free (%u kept "
                                            "for the game); the thread stops and what it created is released",
                                            mine, kindName(created), cap, pc.free, pc.size, reserve));
                        }
                    }
                    // [sa] Mod places (sa_modplaces.h): note what the script creates and where (CREATE_CHAR 009A, CREATE_CAR 00A5, CREATE_OBJECT 0107 / 029B)
                    if ((id == 0x009A || id == 0x00A5 || id == 0x0107 || id == 0x029B) && a.size() >= (id == 0x009A ? 5u : 4u))
                    {
                        const size_t m = id == 0x009A ? 1 : 0;
                        uint32_t mdl = 0, bx = 0, by = 0, bz = 0;
                        if (val(m, mdl) && val(m + 1, bx) && val(m + 2, by) && val(m + 3, bz))
                        {
                            float fx, fy, fz;
                            std::memcpy(&fx, &bx, 4);
                            std::memcpy(&fy, &by, 4);
                            std::memcpy(&fz, &bz, 4);
                            modplaces::recordSpawn(s.who(), id == 0x009A ? 'c' : id == 0x00A5 ? 'v' : 'j', static_cast<int>(mdl), fx, fy, fz);
                        }
                    }
                    if (id == 0x01B2 && a.size() > 1)
                    {
                        uint32_t w = 0;
                        val(1, w);
                        if (!validWeapon(static_cast<int32_t>(w)))
                        {
                            logLine(s.who(), fmt<512>("weapon type %d does not exist: GIVE_WEAPON_TO_CHAR skipped", static_cast<int32_t>(w)));
                            s.ip = next;
                            continue;
                        }
                    }
                    if (id == 0x023C && a.size() > 1) // a special character the game does not have would stall its streaming
                    {
                        std::string name;
                        std::vector<uint8_t> tmp;
                        auto *md = mods::current();
                        if (!text(s, a[1], name, err))
                            return fail(err);
                        if (!md || !md->discImgEntry(lower(name) + ".dff", tmp))
                            return fail("special character '" + name + "' is not a model of this game (custom ped skins of PC mods are not supported)");
                    }
                    // [sa] LOAD_TXD_DICTIONARY of a dictionary the disc does not have: the game's CD file open waits for it for
                    // ever (a disc-swap retry: DelayThread 1 s, search again), so the game hangs on its first frame. SA_CLEO_TXD_CHECK=0: run it (old).
                    if (id == 0x0390 && g_txdCheck && !a.empty())
                    {
                        std::string name;
                        if (!text(s, a[0], name, err))
                            return fail(err);
                        if (!discHasScriptTxd(name))
                            return fail("texture dictionary models\\txd\\" + name + ".txd is not on the disc: the game would wait for it for "
                                        "ever (LOAD_TXD_DICTIONARY; the .txd files of PC CLEO mods are not supported)");
                    }
                    if (id == 0x0050 && s.st[kOffSp] >= kStackDepth)
                        return fail("GOSUB stack full (8)");
                    if (id == 0x0051 && s.st[kOffSp] == 0)
                        return fail("RETURN without GOSUB");
                    // text labels added by the script itself: shown by the host (the game's text table does not have them)
                    if ((id == 0x00BA || id == 0x00BB || id == 0x00BC || id == 0x03E5) && !a.empty())
                    {
                        std::string key;
                        if (text(s, a[0], key, err))
                        {
                            auto it = g_labels.find(lower(key));
                            if (it != g_labels.end())
                            {
                                show(it->second);
                                s.ip = next;
                                continue;
                            }
                        }
                    }
                    if (len > kWindow)
                        return fail("instruction longer than the copy window");
                    // the scratch: this instruction and what follows, then the script with IP on it
                    const uint32_t code = scratch + kScratchCode, script = scratch + kScratchScript;
                    if (!inRam(scratch, 0x3F0)) // a scratch the checked writes below would skip: never run the command then
                        return fail(fmt<512>("the job scratch 0x%X is outside guest RAM", scratch));
                    const uint32_t n = std::min<uint32_t>(kWindow, static_cast<uint32_t>(d.size()) - s.ip);
                    std::memset(ram() + code, 0, kWindow);
                    std::memcpy(ram() + code, d.data() + s.ip, n);
                    // a positive jump operand would go into main.scm: CLEO files mean "from the start of the file"
                    for (const Opd &o : a)
                        if (o.kind == 'l' && static_cast<int32_t>(o.raw) > 0)
                        {
                            const int32_t neg = -static_cast<int32_t>(o.raw);
                            const uint32_t at = code + (o.pos - s.ip) + 1;
                            if (o.type == 1)
                                w32(at, static_cast<uint32_t>(neg));
                            else if (o.type == 5 && neg >= -32768)
                            {
                                const int16_t v = static_cast<int16_t>(neg);
                                std::memcpy(ram() + at, &v, 2);
                            }
                            else if (o.type == 4 && neg >= -128)
                                ram()[at] = static_cast<uint8_t>(static_cast<int8_t>(neg));
                            else
                                return fail("jump operand cannot be rewritten");
                        }
                    const uint32_t base = code - s.ip;
                    std::memcpy(ram() + script, s.st, kSize);
                    w32(script + kOffBaseIp, base);
                    w32(script + kOffIp, code);
                    for (int i = 0; i < kStackDepth; ++i)
                        {
                        uint32_t off;
                        std::memcpy(&off, s.st + kOffStack + 4 * i, 4);
                        w32(script + kOffStack + 4u * i, base + off);
                    }
                    g_pending = {&s, s.ip, len, base, id, std::strchr(op->sig, 'l') != nullptr || id == 0x0051, s.st[kOffSp]};
                    if (created && !a.empty() && isOut(a.back().kind) && isVarType(a.back().type))
                    {
                        g_pending.created = created;
                        g_pending.out = a.back();
                    }
                    if (const char rk = releasedKind(id); rk && !a.empty() && val(0, g_pending.relHandle))
                        g_pending.released = rk;
                    ++s.gameCalls;
                    return Step::CallGame;
                }

                // ---- host commands ----
                uint32_t x = 0, y = 0;
                switch (id)
                {
                case 0x004E:
                case 0x0A93:
                    stop(s, "the script ended itself", false);
                    return Step::Yield;
                case 0x0A95:
                case 0x0A99:
                    break;
                case 0x0A8E: case 0x0A8F: case 0x0A90: case 0x0A91:
                case 0x0B10: case 0x0B11: case 0x0B12: case 0x0B14: case 0x0B15: case 0x0B16:
                {
                    if (!val(0, x) || !val(1, y))
                        return fail(err);
                    const int32_t sx = static_cast<int32_t>(x), sy = static_cast<int32_t>(y);
                    int32_t r = 0;
                    switch (id)
                    {
                    case 0x0A8E: r = static_cast<int32_t>(x + y); break;
                    case 0x0A8F: r = static_cast<int32_t>(x - y); break;
                    case 0x0A90: r = static_cast<int32_t>(x * y); break;
                    case 0x0A91: r = sy == 0 ? 0 : (sx == INT32_MIN && sy == -1 ? sx : sx / sy); break;
                    case 0x0B10: r = static_cast<int32_t>(x & y); break;
                    case 0x0B11: r = static_cast<int32_t>(x | y); break;
                    case 0x0B12: r = static_cast<int32_t>(x ^ y); break;
                    case 0x0B14: r = sy == 0 ? 0 : (sy == -1 ? 0 : sx % sy); break;
                    case 0x0B15: r = static_cast<int32_t>(y >= 32 ? 0 : x >> y); break;
                    case 0x0B16: r = static_cast<int32_t>(y >= 32 ? 0 : x << y); break;
                    }
                    if (!writeVar(s, a[2], static_cast<uint32_t>(r), err))
                        return fail(err);
                    break;
                }
                case 0x0B13:
                    if (!val(0, x) || !writeVar(s, a[1], ~x, err))
                        return fail(err);
                    break;
                case 0x0B17: case 0x0B18: case 0x0B19: case 0x0B1B: case 0x0B1C: case 0x0B1D:
                {
                    if (!val(0, x) || !val(1, y))
                        return fail(err);
                    const int32_t sx = static_cast<int32_t>(x), sy = static_cast<int32_t>(y);
                    uint32_t r = 0;
                    switch (id)
                    {
                    case 0x0B17: r = x & y; break;
                    case 0x0B18: r = x | y; break;
                    case 0x0B19: r = x ^ y; break;
                    case 0x0B1B: r = static_cast<uint32_t>(sy == 0 || sy == -1 ? 0 : sx % sy); break;
                    case 0x0B1C: r = y >= 32 ? 0 : x >> y; break;
                    case 0x0B1D: r = y >= 32 ? 0 : x << y; break;
                    }
                    if (!writeVar(s, a[0], r, err))
                        return fail(err);
                    break;
                }
                case 0x0B1A:
                    if (!val(0, x) || !writeVar(s, a[0], ~x, err))
                        return fail(err);
                    break;
                case 0x0AEE: case 0x0AEF:
                {
                    if (!val(0, x) || !val(1, y))
                        return fail(err);
                    const float r = id == 0x0AEE ? std::pow(asF(x), asF(y)) : std::log(asF(x)) / std::log(asF(y));
                    if (!writeVar(s, a[2], fromF(std::isfinite(r) ? r : 0.0f), err))
                        return fail(err);
                    break;
                }
                case 0x0AA9:
                    setCond(s, true, notFlag);
                    break;
                case 0x0AB0:
                    if (!val(0, x))
                        return fail(err);
                    modkeys::noteScriptKey(s.mod, s.rel, x); // [sa] SA_MODKEYS
                    setCond(s, keyDown(x), notFlag);
                    break;
                case 0x0ADC:
                {
                    std::string t;
                    if (!text(s, a[0], t, err))
                        return fail(err);
                    std::string up = t;
                    for (char &c : up)
                        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                    const bool hit = !up.empty() && g_typed.size() >= up.size() && g_typed.compare(g_typed.size() - up.size(), up.size(), up) == 0;
                    if (hit)
                        g_typed.clear();
                    setCond(s, hit, notFlag);
                    break;
                }
                case 0x0AAB:
                {
                    std::string t;
                    if (!text(s, a[0], t, err))
                        return fail(err);
                    std::error_code ec;
                    setCond(s, safeRel(t) && fs::is_regular_file(modPath(s, t), ec), notFlag);
                    break;
                }
                case 0x0AB3: // shared variables: set a0 = a1 / get a1 = [a0]
                case 0x0AB4:
                case 0x0DDC: // mutex variables (the same two forms)
                case 0x0DDD:
                {
                    const bool mutex = id == 0x0DDC || id == 0x0DDD, set = id == 0x0AB3 || id == 0x0DDC;
                    int32_t *table = mutex ? g_mutex : g_shared;
                    if (!val(0, x) || (set && !val(1, y)))
                        return fail(err);
                    if (x >= 1024)
                        return fail(mutex ? "mutex variable index above 1023" : "shared variable index above 1023");
                    if (set)
                        table[x] = static_cast<int32_t>(y);
                    else if (!writeVar(s, a[1], static_cast<uint32_t>(table[x]), err))
                        return fail(err);
                    break;
                }
                case 0x0AA0: // GOSUB_IF_FALSE
                    if (!s.st[kOffCond])
                    {
                        if (s.st[kOffSp] >= kStackDepth)
                            return fail("GOSUB stack full (8)");
                        const uint32_t t = jumpTarget(a[0].raw);
                        if (t >= d.size())
                            return fail("jump outside the script");
                        reinterpret_cast<uint32_t *>(s.st + kOffStack)[s.st[kOffSp]++] = next;
                        s.ip = t;
                        continue;
                    }
                    break;
                case 0x0AA1: // RETURN_IF_FALSE
                    if (!s.st[kOffCond])
                    {
                        if (s.st[kOffSp] == 0)
                            return fail("RETURN without GOSUB");
                        s.ip = reinterpret_cast<uint32_t *>(s.st + kOffStack)[--s.st[kOffSp]];
                        continue;
                    }
                    break;
                case 0x0AB1: // CLEO_CALL label nParams values... returnVars... 00
                {
                    uint32_t nParams = 0;
                    if (a.size() > 1 && !val(1, nParams))
                        return fail(err);
                    if (nParams > 32 || 2 + nParams > a.size() + (a.size() < 2 ? 2 : 0))
                        return fail("bad parameter count");
                    if (s.calls.size() >= kMaxCallDepth)
                        return fail("CLEO_CALL nested too deep (32)");
                    uint32_t args[32] = {};
                    for (uint32_t i = 0; i < nParams; ++i)
                    {
                        if (a[2 + i].type > 8)
                            return fail("text arguments are not supported in CLEO_CALL");
                        if (!val(2 + i, args[i]))
                            return fail(err);
                    }
                    const uint32_t t = jumpTarget(a[0].raw);
                    if (t >= d.size())
                        return fail("jump outside the script");
                    Script::Frame f;
                    for (int i = 0; i < 32; ++i)
                        f.locals[i] = s.local(i);
                    f.callIp = s.ip;
                    s.calls.push_back(f);
                    for (int i = 0; i < 32; ++i)
                        s.local(i) = i < static_cast<int>(nParams) ? args[i] : 0;
                    s.ip = t;
                    continue;
                }
                case 0x0AB2: // CLEO_RETURN nValues values...
                {
                    if (s.calls.empty())
                        return fail("CLEO_RETURN without CLEO_CALL");
                    uint32_t nRet = 0;
                    if (!a.empty() && !val(0, nRet))
                        return fail(err);
                    if (nRet > 32 || nRet + 1 > a.size() + (a.empty() ? 1 : 0))
                        return fail("bad value count");
                    uint32_t ret[32] = {};
                    for (uint32_t i = 0; i < nRet; ++i)
                        if (!val(1 + i, ret[i]))
                            return fail(err);
                    const Script::Frame f = s.calls.back();
                    s.calls.pop_back();
                    for (int i = 0; i < 32; ++i)
                        s.local(i) = f.locals[i];
                    // the return variables follow the arguments of the CLEO_CALL
                    std::vector<Opd> ca;
                    uint32_t clen = 0;
                    if (!decodeAt(d, f.callIp, *findOp(0x0AB1), ca, clen, err))
                        return fail(err);
                    uint32_t nParams = 0;
                    if (ca.size() > 1)
                        eval(s, ca[1], nParams, err);
                    for (uint32_t i = 0; i < nRet && 2 + nParams + i < ca.size(); ++i)
                        if (!writeVar(s, ca[2 + nParams + i], ret[i], err))
                            return fail(err);
                    s.ip = f.callIp + clen;
                    continue;
                }
                case 0x0A92: // STREAM_CUSTOM_SCRIPT "file" args...
                {
                    std::string t;
                    if (!text(s, a[0], t, err))
                        return fail(err);
                    if (!safeRel(t))
                        return fail("bad script file name '" + t + "'");
                    const fs::path p = modPath(s, t);
                    std::string e2;
                    if (aliveCount() >= g_maxThreads)
                        return fail(fmt<512>("too many CLEO scripts running (%zu, SA_CLEO_MAX_THREADS)", g_maxThreads));
                    auto ns = makeScript(s.mod, s.modDir, p, s.allowGlobals, e2);
                    if (!ns)
                        return fail("cannot start '" + t + "': " + e2);
                    for (size_t i = 1; i < a.size() && i <= 32; ++i)
                        if (!val(i, ns->local(static_cast<int>(i - 1))))
                            return fail(err);
                    logLine(ns->who(), "started by " + s.rel);
                    g_scripts.push_back(ns);
                    break;
                }
                case 0x0A94: // LOAD_AND_LAUNCH_CUSTOM_MISSION "name" | number, args...: a .cm file as a thread of its own
                {
                    // [sa] custom missions: the .cm (CLEO's mission script, the same bytecode) runs as one more host thread, one at a
                    // time; its own commands decide what a mission does (00D8 ends nothing here, 0A93 / 004E end it). It is NOT a game
                    // mission: the game's mission state ($ONMISSION, cleanup, save) is not touched unless the script writes it
                    // (mod.ini permissions=cleo_globals). Started from a main.scm (a script of the game itself) it is not reachable:
                    // the game's own engine does not know 0A94 (needs a main.scm hook: not supported).
                    std::string t;
                    if (a[0].type == 1 || a[0].type == 4 || a[0].type == 5)
                        t = std::to_string(static_cast<int32_t>(a[0].raw));
                    else if (!text(s, a[0], t, err))
                        return fail(err);
                    if (!safeRel(t))
                        return fail("bad mission file name '" + t + "'");
                    const std::string base = lower(fs::path(t).extension().string()) == ".cm" ? t : t + ".cm";
                    fs::path p;
                    bool found = findModFile(s, base, p) || findModFile(s, "cleo_missions/" + base, p);
                    if (!found)
                    {
                        std::error_code ec2;
                        const std::string want = lower(fs::path(base).filename().string());
                        for (fs::recursive_directory_iterator it(s.modDir, fs::directory_options::skip_permission_denied, ec2), end;
                             !ec2 && it != end; it.increment(ec2))
                            if (it->is_regular_file(ec2) && lower(it->path().filename().string()) == want)
                            {
                                p = it->path();
                                found = true;
                                break;
                            }
                    }
                    if (!found)
                        return fail("custom mission '" + base + "' not found in the mod (CLEO_Missions/" + base + ")");
                    bool busy = false;
                    for (const auto &o : g_scripts)
                        if (o->mission && !o->done)
                        {
                            logLine(s.who(), "0A94: custom mission " + o->rel + " is still running: '" + base + "' not started");
                            busy = true;
                            break;
                        }
                    if (busy)
                        break;
                    if (aliveCount() >= g_maxThreads)
                        return fail(fmt<512>("too many CLEO scripts running (%zu, SA_CLEO_MAX_THREADS)", g_maxThreads));
                    std::string e2;
                    auto ns = makeScript(s.mod, s.modDir, p, s.allowGlobals, e2);
                    if (!ns)
                        return fail("cannot start mission '" + base + "': " + e2);
                    ns->mission = true;
                    for (size_t i = 1; i < a.size() && i <= 32; ++i)
                        if (!val(i, ns->local(static_cast<int>(i - 1))))
                            return fail(err);
                    logLine(ns->who(), "started as a custom mission by " + s.rel);
                    g_scripts.push_back(ns);
                    break;
                }
                case 0x0ABA:
                {
                    std::string t;
                    if (!text(s, a[0], t, err))
                        return fail(err);
                    for (auto &o : g_scripts)
                    {
                        char n[9] = {};
                        std::memcpy(n, o->st + kOffName, 8);
                        if (lower(n) == lower(t) && !o->done)
                            stop(*o, "ended by " + s.rel, false);
                    }
                    if (s.done)
                        return Step::Yield;
                    break;
                }
                case 0x0ACA: case 0x0ACB: case 0x0ACC: case 0x0ACD:
                {
                    std::string t;
                    if (!text(s, a[0], t, err))
                        return fail(err);
                    if (t.find(' ') == std::string::npos && t.find('~') == std::string::npos) // [sa] a key of a text mod (.fxt, sa_textmod.h)
                        if (std::string v; sa::textmod::lookup(t, v))
                            t = v;
                    show(t);
                    break;
                }
                case 0x0ACE: case 0x0ACF: case 0x0AD0: case 0x0AD1:
                {
                    std::string f, out;
                    if (!text(s, a[0], f, err))
                        return fail(err);
                    const size_t first = id == 0x0ACE ? 1 : id == 0x0ACF ? 3 : 2;
                    if (!format(s, f, a, first, out, err))
                        return fail(err);
                    show(out);
                    break;
                }
                case 0x0AD3:
                {
                    std::string f, out;
                    if (!text(s, a[1], f, err) || !format(s, f, a, 2, out, err) || !writeText(s, a[0], out, err))
                        return fail(err);
                    break;
                }
                case 0x0ADF:
                {
                    std::string k, t;
                    if (!text(s, a[0], k, err) || !text(s, a[1], t, err))
                        return fail(err);
                    if (g_labels.size() < 4096)
                        g_labels[lower(k)] = t;
                    break;
                }
                case 0x0AE0:
                {
                    std::string k;
                    if (!text(s, a[0], k, err))
                        return fail(err);
                    g_labels.erase(lower(k));
                    break;
                }
                case 0x0A9A: // OPEN_FILE path mode -> handle (condition: opened)
                {
                    std::string t, mode;
                    if (!text(s, a[0], t, err))
                        return fail(err);
                    if (a[1].type > 8)
                    {
                        if (!text(s, a[1], mode, err))
                            return fail(err);
                    }
                    else
                    {
                        uint32_t m = 0;
                        val(1, m);
                        for (int i = 0; i < 4 && (m >> (8 * i)) & 0xFF; ++i)
                            mode += static_cast<char>((m >> (8 * i)) & 0xFF);
                    }
                    bool ok = false;
                    int h = 0;
                    if (safeRel(t) && s.files.size() < 16)
                    {
                        const bool write = mode.find('w') != std::string::npos || mode.find('a') != std::string::npos;
                        const fs::path p = write ? s.modDir / t : modPath(s, t);
                        std::ios::openmode om = std::ios::binary;
                        om |= write ? std::ios::out : std::ios::in;
                        if (mode.find('a') != std::string::npos)
                            om |= std::ios::app;
                        if (mode.find('+') != std::string::npos)
                            om |= std::ios::in | std::ios::out;
                        auto f = std::make_shared<std::fstream>(p, om);
                        if (f->is_open())
                        {
                            h = s.nextFile++;
                            s.files[h] = f;
                            ok = true;
                        }
                    }
                    if (!writeVar(s, a[2], static_cast<uint32_t>(h), err))
                        return fail(err);
                    setCond(s, ok, notFlag);
                    break;
                }
                case 0x0A9B:
                    if (!val(0, x))
                        return fail(err);
                    s.files.erase(static_cast<int>(x));
                    break;
                case 0x00D8: // MISSION_HAS_FINISHED: a CLEO thread is no mission; the game's mission cleanup is not run for it
                    if (!s.loggedD8)
                    {
                        s.loggedD8 = true;
                        logLine(s.who(), "00D8 MISSION_HAS_FINISHED: no effect on a CLEO script (logged once)");
                    }
                    break;
                case 0x0AAC: case 0x0AC1: // LOAD_AUDIO_STREAM / LOAD_3D_AUDIO_STREAM file -> handle (condition: loaded)
                {
                    std::string t, e2;
                    if (!text(s, a[0], t, err))
                        return fail(err);
                    fs::path p;
                    int h = 0;
                    if (findModFile(s, t, p))
                        h = audio::load(p, id == 0x0AC1, &s, e2);
                    else
                        e2 = "no such file in the mod folder";
                    if (!h)
                        logLine(s.who(), "audio stream '" + t + "': " + e2);
                    if (!writeVar(s, a[1], static_cast<uint32_t>(h), err))
                        return fail(err);
                    setCond(s, h != 0, notFlag);
                    break;
                }
                case 0x0AAD: // SET_AUDIO_STREAM_STATE handle state
                    if (!val(0, x) || !val(1, y))
                        return fail(err);
                    audio::setState(static_cast<int>(x), static_cast<int>(y));
                    break;
                case 0x0AAE:
                    if (!val(0, x))
                        return fail(err);
                    audio::remove(static_cast<int>(x));
                    break;
                case 0x0AAF: case 0x0AB9: case 0x0ABB:
                {
                    if (!val(0, x))
                        return fail(err);
                    const int h = static_cast<int>(x);
                    const uint32_t r = id == 0x0AAF ? static_cast<uint32_t>(static_cast<int32_t>(audio::lengthSeconds(h)))
                                       : id == 0x0AB9 ? static_cast<uint32_t>(audio::state(h))
                                                      : fromF(audio::volume(h));
                    if (!writeVar(s, a[1], r, err))
                        return fail(err);
                    break;
                }
                case 0x0ABC:
                    if (!val(0, x) || !val(1, y))
                        return fail(err);
                    audio::setVolume(static_cast<int>(x), asF(y));
                    break;
                case 0x0AC0:
                    if (!val(0, x) || !val(1, y))
                        return fail(err);
                    audio::setLooped(static_cast<int>(x), y != 0);
                    break;
                case 0x0AC2: // at coordinates
                {
                    uint32_t px = 0, py = 0, pz = 0;
                    if (!val(0, x) || !val(1, px) || !val(2, py) || !val(3, pz))
                        return fail(err);
                    audio::setSource(static_cast<int>(x), 0, 0, asF(px), asF(py), asF(pz));
                    break;
                }
                case 0x0AC3: case 0x0AC4: case 0x0AC5: // at an object / ped / vehicle
                    if (!val(0, x) || !val(1, y))
                        return fail(err);
                    audio::setSource(static_cast<int>(x), id == 0x0AC3 ? 'j' : id == 0x0AC4 ? 'c' : 'v', y, 0, 0, 0);
                    break;
                // ---- [sa] PC-memory compatibility (sa_cleo_memshim.h) ----
                case 0x0A8D: // READ_MEMORY addr size virtual_protect -> value
                case 0x0A8C: // WRITE_MEMORY addr size value virtual_protect
                {
                    uint32_t addr = 0, size = 0, v = 0;
                    const bool rd = id == 0x0A8D;
                    if (!val(0, addr) || !val(1, size) || (!rd && !val(2, v)))
                        return fail(err);
                    const memshim::Guest g{ram(), kRamSize};
                    std::string what;
                    const memshim::Res r = rd ? memshim::read(g, s.shim, addr, size, v, what) : memshim::write(g, addr, size, v, what);
                    if (r != memshim::Res::Ok)
                    {
                        shimCount(g_shimMisses, fmt<512>("%s 0x%X (%u): ", rd ? "read" : "write", addr, size) + what);
                        stop(s, fmt<512>("opcode %04X %s refused: %s 0x%X (%u bytes): %s (PC memory compatibility table, docs/CLEO.md)", id, op->name,
                                    rd ? "read of" : "write to", addr, size, what.c_str()));
                        return Step::Yield;
                    }
                    shimCount(g_shimHits, (rd ? "read " : "write ") + what);
                    if (s.shimLogged.size() < 64 && s.shimLogged.insert((rd ? "r" : "w") + what).second)
                        logLine(s.who(), fmt<512>("memshim: %s 0x%X (%u bytes) = %s", rd ? "read" : "write", addr, size, what.c_str()));
                    if (rd && !writeVar(s, a[3], v, err))
                        return fail(err);
                    break;
                }
                case 0x0A96: case 0x0A97: case 0x0A98: // GET_PED / VEHICLE / OBJECT_POINTER handle -> pointer (the console's own)
                {
                    if (!val(0, x))
                        return fail(err);
                    const char k = id == 0x0A96 ? 'c' : id == 0x0A97 ? 'v' : 'j';
                    const uint32_t p = memshim::pointerOf({ram(), kRamSize}, k, x);
                    if (!p && s.shimLogged.insert(fmt<512>("ptr%c", k)).second)
                        logLine(s.who(), fmt<512>("memshim: %s: handle 0x%X is not a live %s, pointer 0 (logged once)", op->name, x,
                                             k == 'c' ? "ped" : k == 'v' ? "vehicle" : "object"));
                    shimCount(g_shimHits, std::string(op->name) + (p ? "" : " (not live: 0)"));
                    if (!writeVar(s, a[1], p, err))
                        return fail(err);
                    break;
                }
                case 0x0AEA: case 0x0AEB: case 0x0AEC: // GET_PED / VEHICLE / OBJECT_REF pointer -> handle (-1: not an entity)
                {
                    if (!val(0, x))
                        return fail(err);
                    const char k = id == 0x0AEA ? 'c' : id == 0x0AEB ? 'v' : 'j';
                    uint32_t h = 0xFFFFFFFFu;
                    const bool ok = memshim::handleOf({ram(), kRamSize}, k, x, h);
                    shimCount(g_shimHits, std::string(op->name) + (ok ? "" : " (not an entity: -1)"));
                    if (!writeVar(s, a[1], ok ? h : 0xFFFFFFFFu, err))
                        return fail(err);
                    break;
                }
                case 0x0AE1: case 0x0AE2: case 0x0AE3: // GET_RANDOM_CHAR / CAR / OBJECT_IN_SPHERE_NO_SAVE_RECURSIVE
                {
                    uint32_t px = 0, py = 0, pz = 0, pr = 0, nx = 0, dead = 0;
                    if (!val(0, px) || !val(1, py) || !val(2, pz) || !val(3, pr) || !val(4, nx) || (id != 0x0AE3 && !val(5, dead)))
                        return fail(err);
                    const char k = id == 0x0AE1 ? 'c' : id == 0x0AE2 ? 'v' : 'j';
                    uint32_t h = 0xFFFFFFFFu;
                    const bool found = memshim::randomInSphere({ram(), kRamSize}, s.shim, k, asF(px), asF(py), asF(pz), asF(pr), nx != 0,
                                                               dead != 0, h);
                    shimCount(g_shimHits, std::string(op->name) + (found ? " (found)" : " (none)"));
                    if (!writeVar(s, a.back(), found ? h : 0xFFFFFFFFu, err))
                        return fail(err);
                    setCond(s, found, notFlag);
                    break;
                }
                case 0x0DD5: case 0x0DD6: case 0x0DD7:
                    if (!writeVar(s, a[0], id == 0x0DD5 ? 2u : 0u, err))
                        return fail(err);
                    break;
                case 0x0DD8: case 0x0DD9:
                {
                    // READ_MEM_ADDR result addr size add_ib | WRITE_MEM_ADDR addr value size add_ib protect
                    uint32_t addr = 0, size = 0, v = 0;
                    const bool rd = id == 0x0DD8;
                    if (!val(rd ? 1 : 0, addr) || !val(2, size) || (!rd && !val(1, v)))
                        return fail(err);
                    if (size != 1 && size != 2 && size != 4)
                        return fail(fmt<512>("memory access of %u bytes", size));
                    if (!inRam(addr, size) || addr % size)
                        return fail(fmt<512>("address 0x%X is outside the game's memory", addr));
                    if (rd)
                    {
                        uint32_t r = 0;
                        std::memcpy(&r, ram() + addr, size);
                        if (!writeVar(s, a[0], r, err))
                            return fail(err);
                    }
                    else
                    {
                        if (!s.allowMemory)
                            return fail("memory writes need permissions=cleo_memory in mod.ini");
                        std::memcpy(ram() + addr, &v, size);
                    }
                    break;
                }
                case 0x0A9C: case 0x0A9D: case 0x0A9E:
                {
                    if (!val(0, x))
                        return fail(err);
                    auto it = s.files.find(static_cast<int>(x));
                    if (it == s.files.end())
                        return fail("file handle not open");
                    std::fstream &f = *it->second;
                    if (id == 0x0A9C)
                    {
                        const auto cur = f.tellg();
                        f.seekg(0, std::ios::end);
                        const auto size = f.tellg();
                        f.seekg(cur);
                        if (!writeVar(s, a[1], static_cast<uint32_t>(size < 0 ? 0 : static_cast<uint32_t>(size)), err))
                            return fail(err);
                    }
                    else if (id == 0x0A9D)
                    {
                        if (!val(1, y))
                            return fail(err);
                        uint32_t v = 0;
                        f.read(reinterpret_cast<char *>(&v), std::min<uint32_t>(y, 4));
                        f.clear();
                        if (!writeVar(s, a[2], v, err))
                            return fail(err);
                    }
                    else
                    {
                        uint32_t v = 0;
                        if (!val(1, y) || !val(2, v))
                            return fail(err);
                        const auto pos = f.tellp();
                        if (pos >= 0 && static_cast<size_t>(pos) + 4 > kMaxFileBytes)
                            return fail("file larger than 1 MB");
                        f.write(reinterpret_cast<const char *>(&v), std::min<uint32_t>(y, 4));
                        f.flush();
                    }
                    break;
                }
                default:
                    return fail("host command not implemented");
                }
                s.ip = next;
            }
        }

        // after ProcessOneCommand: the copy back into the host thread
        bool finishGame(uint32_t scratch, uint32_t v0)
        {
            Script &s = *g_pending.s;
            const uint32_t script = scratch + kScratchScript, base = g_pending.base;
            const int ret = static_cast<int8_t>(v0 & 0xFF);
            const Op *op = findOp(g_pending.id);
            if (ret == -1)
            {
                stop(s, fmt<512>("opcode %04X %s is not handled by this game", g_pending.id, op ? op->name : "?"));
                return false;
            }
            const uint32_t ipAbs = r32(script + kOffIp);
            std::memcpy(s.st, ram() + script, kSize);
            const int64_t newIp = static_cast<int64_t>(ipAbs) - static_cast<int64_t>(base);
            const int64_t size = static_cast<int64_t>(s.image->size());
            if (!g_pending.jump && newIp != static_cast<int64_t>(g_pending.ip + g_pending.len))
            {
                stop(s, fmt<512>("opcode %04X %s: the game read %lld operand bytes, the table says %u (table error: thread stopped)", g_pending.id,
                            op ? op->name : "?", static_cast<long long>(newIp - g_pending.ip), g_pending.len));
                return false;
            }
            if (g_pending.len == 0 && newIp < static_cast<int64_t>(g_pending.ip) + 2 && newIp >= 0 && op == nullptr)
            {
                stop(s, fmt<512>("opcode %04X (not in the table) did not advance", g_pending.id));
                return false;
            }
            if (newIp < 0 || newIp >= size)
            {
                stop(s, fmt<512>("opcode %04X: jump outside the script", g_pending.id));
                return false;
            }
            s.ip = static_cast<uint32_t>(newIp);
            const uint8_t sp = s.st[kOffSp];
            if (sp > kStackDepth)
            {
                stop(s, "GOSUB stack broken");
                return false;
            }
            for (int i = 0; i < kStackDepth; ++i)
            {
                uint32_t e;
                std::memcpy(&e, s.st + kOffStack + 4 * i, 4);
                const uint32_t off = i < sp ? e - base : 0;
                if (i < sp && off >= s.image->size())
                {
                    stop(s, "GOSUB return address outside the script");
                    return false;
                }
                std::memcpy(s.st + kOffStack + 4 * i, &off, 4);
            }
            // [sa] what the script owns now (the entity guard; released when it ends)
            if (g_pending.created)
            {
                uint32_t h = 0;
                std::string e;
                if (eval(s, g_pending.out, h, e) && liveHandle(poolPtrOf(g_pending.created), h))
                    s.owned.push_back({g_pending.created, h});
            }
            if (g_pending.released)
            {
                const std::pair<char, uint32_t> e{g_pending.released, g_pending.relHandle};
                s.owned.erase(std::remove(s.owned.begin(), s.owned.end(), e), s.owned.end());
            }
            return ret == 0; // non-zero: the command asked the thread to wait (WAIT sets the wake time)
        }

        bool runnable(Script &s, uint32_t now)
        {
            uint32_t wake;
            std::memcpy(&wake, s.st + kOffWake, 4);
            return !s.done && static_cast<int32_t>(now - wake) >= 0;
        }

        // one job per frame: every runnable thread in turn
        void postFrameJob()
        {
            struct State
            {
                size_t i = 0, n = 0, start = 0;
                std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
                std::vector<std::shared_ptr<Script>> list;
            };
            auto st = std::make_shared<State>();
            g_jobStart = st->t0;
            st->list = g_scripts;
            st->n = st->list.size();
            st->start = g_rr++ % std::max<size_t>(1, st->n);
            g_jobInFlight = true;
            g_jobFrame = g_frame;
            const bool posted = trainer::postGuest([st](uint32_t scratch, uint32_t v0, int stage) {
                trainer::GuestStep gs;
                if (stage > 0 && g_releaseInFlight)
                    g_releaseInFlight = false;
                else if (stage > 0 && g_pending.s)
                {
                    const bool cont = finishGame(scratch, v0);
                    g_pending.s = nullptr;
                    if (!cont)
                        ++st->i; // yielded or stopped: next thread
                }
                // [sa] entities of ended scripts: MARK_*_AS_NO_LONGER_NEEDED through the game's own handler, on a blank thread
                while (!g_release.empty() && inRam(scratch, 0x3F0))
                {
                    const auto [kind, h] = g_release.front();
                    g_release.pop_front();
                    if (!liveHandle(poolPtrOf(kind), h))
                        continue;
                    const uint16_t opc = kind == 'c' ? 0x01C2 : kind == 'v' ? 0x01C3 : 0x01C4;
                    const uint32_t code = scratch + kScratchCode, script = scratch + kScratchScript;
                    std::memset(ram() + code, 0, kWindow);
                    std::memcpy(ram() + code, &opc, 2);
                    ram()[code + 2] = 0x01; // a 32-bit number
                    std::memcpy(ram() + code + 3, &h, 4);
                    std::memset(ram() + script, 0, kSize);
                    std::memcpy(ram() + script + kOffName, "cleorel", 7);
                    ram()[script + kOffActive] = 1;
                    w32(script + kOffBaseIp, code);
                    w32(script + kOffIp, code);
                    ++g_released;
                    g_releaseInFlight = true;
                    gs.done = false;
                    gs.addr = addr::kFnProcessOneCommand;
                    gs.a[0] = script;
                    return gs;
                }
                const uint32_t now = r32(addr::kTimerMs);
                for (; st->i < st->n; ++st->i)
                {
                    if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - st->t0).count() > g_frameBudgetMs)
                        break;
                    Script &s = *st->list[(st->start + st->i) % st->n];
                    if (!runnable(s, now))
                        continue;
                    const Step r = run(s, scratch);
                    if (r == Step::CallGame)
                    {
                        gs.done = false;
                        gs.addr = addr::kFnProcessOneCommand;
                        gs.a[0] = scratch + kScratchScript;
                        return gs;
                    }
                }
                g_jobInFlight = false;
                return gs;
            });
            if (!posted)
                g_jobInFlight = false;
        }

        // ---- once per game frame (game thread) ----
        void tick()
        {
            ++g_frame;
            // [sa] A load from the pause menu runs no frame in between and the player ped can come back at the same address, so
            // the missing ped is not a reliable sign. The game clock is: a frame moves it by at most 300 ms, a load sets the
            // clock of the saved game (backwards, or forwards by more than a frame). SA_CLEO_RESTART_ON_LOAD=0: no restart.
            {
                const uint32_t t = r32(addr::kTimerMs);
                if (g_started && !g_reloadPending && (t < g_prevTimer || t - g_prevTimer > 2000u))
                {
                    g_reloadPending = true;
                    g_reloadWhy = "the game clock jumped";
                }
                g_prevTimer = t;
            }
            {
                std::deque<std::function<void()>> ctl;
                {
                    std::lock_guard<std::mutex> lock(g_ctlMutex);
                    ctl.swap(g_ctl);
                }
                for (auto &f : ctl)
                    f();
            }
            if (g_sessionOff.load()) // [sa] switched off for this session (sa_diag.h)
            {
                if (!g_scripts.empty())
                {
                    for (auto &s : g_scripts)
                        if (!s->done)
                            stop(*s, "CLEO switched off for this session after too many errors", false);
                    g_scripts.clear();
                    audio::removeAll();
                    g_jobInFlight = false;
                }
                return;
            }
            if (!trainer::playerReady() || !r32(addr::kActiveScripts))
            {
                // the player ped is gone (a saved game or a new game is loading): the scripts start again afterwards
                if (g_started && !g_reloadPending)
                {
                    g_reloadPending = true;
                    g_reloadWhy = "the player ped went away";
                }
                return;
            }
            if (g_reloadPending)
            {
                g_reloadPending = false;
                if (sa_env::defaultOn("SA_CLEO_RESTART_ON_LOAD"))
                {
                    for (auto &s : g_scripts)
                        if (!s->done)
                            stop(*s, "the game was loaded again", false);
                    g_scripts.clear();
                    g_deferred.clear();
                    g_release.clear(); // the loaded game has its own peds and vehicles: the old handles mean nothing now
                    g_modSig.clear();
                    audio::removeAll();
                    g_jobInFlight = false;
                    logLine("game", std::string("a game was loaded (") + g_reloadWhy + "): CLEO scripts start again");
                    sync({}, nullptr);
                }
            }
            auto *md = mods::current();
            if (!g_started)
            {
                if (!g_cmdsReady)
                {
                    g_cmdsReady = true;
                    if (sa_env::defaultOn("SA_CLEO_ARITY"))
                    {
                        const auto t0 = std::chrono::steady_clock::now();
                        g_cmds = analyseCommands(ram());
                        size_t special = 0, nullSafe = 0;
                        for (const auto &[id, c] : g_cmds)
                        {
                            special += c.special || c.error;
                            nullSafe += c.nullSafe;
                        }
                        logLine("game", fmt<512>("operand lists of %zu script commands read from the game's code in %.0f ms (%zu read their operands themselves, %zu cope with stale handles)",
                                            g_cmds.size(), std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), special, nullSafe));
                    }
                }
                g_started = true;
                g_lastTimer = r32(addr::kTimerMs);
                g_lastGen = md ? md->generation() : 0;
                sync({}, nullptr);
            }
            else if (md && md->generation() != g_lastGen)
            {
                g_lastGen = md->generation();
                sync({}, nullptr);
            }
            else if (g_frame % 60 == 0)
            {
                if (scanAsync())
                    pollScan();
                else
                    sync({}, nullptr);
            }
            if (scanAsync())
                takeScan();
            pollTyped();
            // TIMERA / TIMERB advance with the game clock
            const uint32_t now = r32(addr::kTimerMs);
            uint32_t dt = now - g_lastTimer;
            g_lastTimer = now;
            if (dt > 1000)
                dt = 0;
            for (auto &s : g_scripts)
            {
                s->local(32) += dt;
                s->local(33) += dt;
                s->steps = 0;
            }
            // drop threads that ended long ago (kept a while for `cleo list`)
            if (g_scripts.size() > g_maxThreads / 2)
                g_scripts.erase(std::remove_if(g_scripts.begin(), g_scripts.end(), [](const auto &s) { return s->done && !s->stopped; }),
                                g_scripts.end());
            if (audio::count())
                update3dAudio();
            {
                std::lock_guard<std::mutex> lock(g_runningMutex);
                g_running.clear();
                g_stoppedByError.clear();
                for (const auto &s : g_scripts)
                    if (!s->done)
                        g_running.push_back(lower(s->mod + "/" + s->rel));
                    else if (s->stopped)
                        g_stoppedByError.push_back(lower(s->mod + "/" + s->rel) + ": " + s->why);
            }
            if (g_jobInFlight && g_frame - g_jobFrame > 1200)
                g_jobInFlight = false; // the trainer watchdog dropped it
            if (!g_deferred.empty())
                startDeferred();
            if (!g_jobInFlight && (!g_release.empty() || std::any_of(g_scripts.begin(), g_scripts.end(), [](const auto &s) { return !s->done; })))
                postFrameJob();
        }

        using modscript::once; // sa_modscript.h
    } // namespace

    std::vector<MenuItem> menuItems()
    {
        std::vector<MenuItem> out;
        auto *md = mods::current();
        if (!md)
            return out;
        std::vector<std::string> running;
        {
            std::lock_guard<std::mutex> lock(g_runningMutex);
            running = g_running;
        }
        std::error_code ec;
        for (const auto &e : md->enabledMods())
            for (fs::recursive_directory_iterator it(e.dir, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec))
            {
                if (!it->is_regular_file(ec) || lower(it->path().extension().string()) != ".csi")
                    continue;
                MenuItem m;
                m.mod = e.name;
                m.rel = fs::relative(it->path(), e.dir, ec).generic_string();
                std::string t = it->path().stem().string();
                for (const char *pre : {"sa_", "gtasa_", "sa.", "gtasa."})
                    if (lower(t).rfind(pre, 0) == 0 && t.size() > std::strlen(pre))
                        t = t.substr(std::strlen(pre));
                for (char &c : t)
                    if (c == '_' || c == '.')
                        c = ' ';
                m.title = t;
                m.running = std::find(running.begin(), running.end(), lower(m.mod + "/" + m.rel)) != running.end();
                out.push_back(std::move(m));
                if (out.size() >= 256)
                    return out;
            }
        std::sort(out.begin(), out.end(), [](const MenuItem &a, const MenuItem &b) { return lower(a.title) < lower(b.title); });
        return out;
    }

    void requestStart(const std::string &mod, const std::string &rel)
    {
        onGame([mod, rel] {
            auto *md = mods::current();
            if (!md || !safeRel(rel))
                return;
            if (aliveCount() >= g_maxThreads)
            {
                trainer::showToast(fmt<512>("CLEO: %zu scripts already running", g_maxThreads));
                return;
            }
            for (const auto &e : md->enabledMods())
                if (e.name == mod)
                {
                    std::string err;
                    auto s = makeScript(e.name, e.dir, e.dir / rel, modAllowsGlobals(e.dir), err);
                    if (!s)
                        return logLine(mod, rel + ": " + err);
                    logLine(s->who(), "started from the list");
                    trainer::showToast("CLEO: " + fs::path(rel).stem().string() + " started");
                    g_scripts.push_back(s);
                    return;
                }
        });
    }
    void requestStop(const std::string &mod, const std::string &rel)
    {
        onGame([mod, rel] {
            for (auto &s : g_scripts)
                if (!s->done && s->mod == mod && lower(s->rel) == lower(rel))
                {
                    stop(*s, "stopped from the list", false);
                    trainer::showToast("CLEO: " + fs::path(rel).stem().string() + " stopped");
                }
        });
    }

    // [sa] the unified menu's CLEO tab (sa_menu_tabs.cpp): reload every script, stop every running one, who is running
    void requestReload()
    {
        onGame([] {
            for (auto &s : g_scripts)
                if (!s->done)
                    stop(*s, "reload", false);
            g_scripts.clear();
            g_deferred.clear();
            g_modSig.clear();
            g_started = true;
            std::string rep;
            sync("", &rep);
            trainer::showToast("CLEO scripts reloaded");
        });
    }
    void requestStopAll()
    {
        onGame([] {
            int n = 0;
            for (auto &s : g_scripts)
                if (!s->done)
                {
                    stop(*s, "stopped from the menu", false);
                    ++n;
                }
            trainer::showToast(n ? fmt<512>("CLEO: %d scripts stopped", n) : std::string("CLEO: nothing was running"));
        });
    }
    std::vector<std::string> runningScripts()
    {
        std::lock_guard<std::mutex> lock(g_runningMutex);
        return g_running;
    }
    std::vector<std::string> stoppedScripts()
    {
        std::lock_guard<std::mutex> lock(g_runningMutex);
        return g_stoppedByError;
    }

    bool enabled()
    {
        return sa_env::defaultOn("SA_CLEO");
    }

    void install()
    {
        diag::health::add("cleo", "CLEO .cs / .csa scripts (SA_CLEO=0: off)", enabled() && trainer::guestAvailable() && mods::current(),
                          [] { g_sessionOff = true; });
        if (!enabled() || !trainer::guestAvailable() || !mods::current())
            return;
        if (sa_env::isSet("SA_CLEO_STEPS"))
            g_maxSteps = std::max(10, sa_env::intOr("SA_CLEO_STEPS", 0));
        if (sa_env::isSet("SA_CLEO_FRAME_MS"))
            g_frameBudgetMs = std::max(0.5, sa_env::doubleOr("SA_CLEO_FRAME_MS", 0.0));
        if (sa_env::isSet("SA_CLEO_GLOBALS"))
            g_allowGlobals = sa_env::is1("SA_CLEO_GLOBALS");
        if (sa_env::isSet("SA_CLEO_ANY"))
            g_allowAny = sa_env::is1("SA_CLEO_ANY");
        if (sa_env::isSet("SA_CLEO_MEMORY"))
            g_allowMemory = sa_env::is1("SA_CLEO_MEMORY");
        if (const int e = sa_env::intOr("SA_CLEO_MAX_THREADS", 0); e > 0)
            g_maxThreads = static_cast<size_t>(std::min(1024, e));
        if (const auto v = sa_env::optSet("SA_CLEO_ENTITY_GUARD"))
            g_entityGuard = *v;
        if (sa_env::isSet("SA_CLEO_MAX_PEDS"))
            g_maxPeds = sa_env::intOr("SA_CLEO_MAX_PEDS", 0);
        if (sa_env::isSet("SA_CLEO_MAX_VEHICLES"))
            g_maxVehicles = sa_env::intOr("SA_CLEO_MAX_VEHICLES", 0);
        if (sa_env::isSet("SA_CLEO_MAX_OBJECTS"))
            g_maxObjects = sa_env::intOr("SA_CLEO_MAX_OBJECTS", 0);
        if (const auto v = sa_env::optSet("SA_CLEO_RELEASE"))
            g_releaseOnEnd = *v;
        if (const auto v = sa_env::optSet("SA_CLEO_PAD3_KEYS"))
            g_pad3Keys = *v;
        if (const auto v = sa_env::optSet("SA_CLEO_PAD_CHECK"))
            g_padCheck = *v;
        if (const auto v = sa_env::optSet("SA_CLEO_MEMSHIM"))
            g_memshim = *v;
        g_txdCheck = sa_env::defaultOn("SA_CLEO_TXD_CHECK");
        trainer::addFrameCallback(tick);
        ps2control::addCommand("cleo", [](const std::string &args, ps2control::Reply reply) {
            std::string verb, rest;
            sa_util::splitVerb(args, verb, rest);
            if (verb == "log")
            {
                const size_t n = rest.empty() ? 40 : static_cast<size_t>(std::max(1, std::atoi(rest.c_str())));
                std::lock_guard<std::mutex> lock(g_logMutex);
                std::string out = "ok";
                for (size_t i = g_log.size() > n ? g_log.size() - n : 0; i < g_log.size(); ++i)
                    out += " ;; " + g_log[i];
                return reply(out);
            }
            auto r = once(reply, 8000);
            if (verb == "list")
                return onGame([r] {
                    pruneOwned();
                    std::string out = fmt<512>("ok started=%d threads=%zu alive=%zu/%zu waiting=%zu owned_peds=%zu owned_vehicles=%zu owned_objects=%zu released=%llu refused=%llu",
                                          g_started ? 1 : 0, g_scripts.size(), aliveCount(), g_maxThreads, g_deferred.size(), ownedCount('c'),
                                          ownedCount('v'), ownedCount('j'), static_cast<unsigned long long>(g_released),
                                          static_cast<unsigned long long>(g_refused));
                    const uint32_t now = r32(addr::kTimerMs);
                    for (const auto &s : g_scripts)
                    {
                        uint32_t wake;
                        std::memcpy(&wake, s->st + kOffWake, 4);
                        out += fmt<512>(" ;; %s %s ip=0x%X executed=%llu game=%llu overruns=%llu", s->who().c_str(),
                                   s->done ? (s->stopped ? "stopped" : "ended") : (static_cast<int32_t>(now - wake) < 0 ? "waiting" : "running"), s->ip,
                                   static_cast<unsigned long long>(s->executed), static_cast<unsigned long long>(s->gameCalls),
                                   static_cast<unsigned long long>(s->overruns));
                        if (*s->flavour())
                            out += std::string(" kind=") + (s->mission ? "custom_mission" : s->flavour());
                        if (!s->why.empty())
                            out += " why=" + s->why;
                    }
                    r(out);
                });
            if (verb == "reload")
                return onGame([r, rest] {
                    std::string rep;
                    if (rest.empty())
                    {
                        for (auto &s : g_scripts)
                            if (!s->done)
                                stop(*s, "reload", false);
                        g_scripts.clear();
                        g_deferred.clear();
                        g_modSig.clear();
                    }
                    g_started = true;
                    sync(rest, &rep);
                    r("ok reloaded" + (rep.empty() ? std::string(" nothing") : rep));
                });
            if (verb == "stop")
                return onGame([r, rest] {
                    int n = 0;
                    for (auto &s : g_scripts)
                    {
                        const std::string full = lower(s->mod + "/" + s->rel);
                        if (!s->done && (lower(s->mod) == lower(rest) || full == lower(rest)))
                        {
                            stop(*s, "stopped by command");
                            ++n;
                        }
                    }
                    r(fmt<512>("ok stopped %d", n));
                });
            if (verb == "start")
                return onGame([r, rest] {
                    const size_t sl = rest.find('/');
                    auto *md = mods::current();
                    if (sl == std::string::npos || !md)
                        return r("error usage: cleo start MOD/FILE");
                    const std::string mod = rest.substr(0, sl), rel = rest.substr(sl + 1);
                    if (!safeRel(rel))
                        return r("error bad file name");
                    for (const auto &e : md->enabledMods())
                        if (lower(e.name) == lower(mod))
                        {
                            std::string err;
                            const fs::path p = e.dir / rel;
                            if (!scriptExt(p, false))
                                return r("error not a CLEO script (.cs / .csa / .cs3 / .cs4 / .csi / .cm)");
                            if (aliveCount() >= g_maxThreads)
                                return r(fmt<512>("error too many CLEO scripts running (%zu)", g_maxThreads));
                            auto s = makeScript(e.name, e.dir, p, modAllowsGlobals(e.dir), err);
                            if (!s)
                                return r("error " + err);
                            if (lower(p.extension().string()) == ".cm")
                                s->mission = true;
                            logLine(s->who(), "started by command");
                            g_scripts.push_back(s);
                            return r("ok started " + s->who());
                        }
                    r("error no enabled mod " + mod);
                });
            if (verb == "shared")
                return onGame([r] {
                    std::string out = "ok";
                    for (int i = 0; i < 1024; ++i)
                        if (g_shared[i])
                            out += fmt<512>(" %d=%d", i, g_shared[i]);
                    r(out);
                });
            if (verb == "memshim") // [sa] what the PC-memory shim translated and refused; `memshim table`: the table
                return onGame([r, rest] {
                    if (rest == "table")
                        return r("ok" + memshim::tableText());
                    uint64_t hits = 0, misses = 0;
                    for (const auto &[k, n] : g_shimHits)
                        hits += n;
                    for (const auto &[k, n] : g_shimMisses)
                        misses += n;
                    std::string out = fmt<512>("ok on=%d translated=%llu refused=%llu", g_memshim ? 1 : 0, static_cast<unsigned long long>(hits),
                                          static_cast<unsigned long long>(misses));
                    for (const auto &[k, n] : g_shimHits)
                        out += fmt<512>(" ;; ok %llu x ", static_cast<unsigned long long>(n)) + k;
                    for (const auto &[k, n] : g_shimMisses)
                        out += fmt<512>(" ;; refused %llu x ", static_cast<unsigned long long>(n)) + k;
                    r(out);
                });
            r("error usage: cleo list | reload [MOD] | start MOD/FILE | stop MOD[/FILE] | log [N] | shared | memshim [table]");
        });
    }
}
