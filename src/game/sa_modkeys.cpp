// See sa_modkeys.h. Scan rules (what is exact, what is a guess): sa_modkeys_scan.h.
#include "game/sa_modkeys.h"
#include "core/mods/mod_keys_files.h" // [sa] which files are scanned and how keys are named (the launcher too)

#include "game/sa_modkeymap.h"
#include "ui/gametext.h"
#include "core/mods/mod_keys_scan.h"
#include "game/sa_modsettings_host.h"
#include "game/sa_mods.h"
#include "game/sa_padchord.h"
#include "game/sa_portkeys.h"
#include "core/input/tool_keys.h"
#include "game/sa_trainer.h"
#include "game/sa_trainer_world.h"
#include "core/input/vk.h"
#include "platform/platform.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/prompts_menus.h"
#include "ui/unified_nav.h"
#include "util/env.h"
#include "util/file_io.h"
#include "util/str.h"
#include "util/u8path.h" // u8 / pathOf: a path as UTF-8 text and back

#include <algorithm>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace gtasa::modkeys
{
    namespace
    {
        namespace fs = std::filesystem;
        using Row = trainer::world::Row;
        using sa_util::lower;


        struct Use
        {
            std::string mod, file; // file: inside the mod folder, '/' separators
            How how = How::ScriptKey;
            int key = 0;
            std::string text;
            bool scanned = false, seen = false;
            bool changed = false; // the player gave the script another key (sa_modkeymap.h): `key` is the new one, `origKey` what the script asks
            int origKey = 0;
        };

        // ---- the file scan ----
        struct Scan
        {
            std::mutex mu;
            bool done = false;
            std::vector<Use> uses;
            size_t files = 0;
        };

        void scanMod(const mods::ModDisc::ModEntry &m, std::vector<Use> &out, size_t &files)
        {
            std::vector<Use> ini;
            bool script = false;
            std::error_code ec;
            // [sa] a mod that names its keys itself (mod.ini `keys = F7:Open the garage menu`): exact, with or without a script
            if (const fs::path declared = m.dir / "mod.ini"; fs::is_regular_file(declared, ec))
                for (const Hit &h : scanDeclared(sa_util::readFile(declared), keyFromName))
                {
                    Use u;
                    u.mod = m.name, u.file = "mod.ini: " + h.text, u.how = h.how, u.key = h.key, u.text = h.text, u.seen = true;
                    out.push_back(std::move(u));
                }
            forEachKeyFile(m.dir, [&](const std::string &rel, bool isIni, bool isScript, const std::vector<Hit> &hits) {
                ++files;
                script = script || isScript;
                for (const Hit &h : hits)
                {
                    Use u;
                    u.mod = m.name, u.file = rel, u.how = h.how, u.key = h.key, u.text = h.text, u.scanned = true;
                    (isIni ? ini : out).push_back(std::move(u));
                }
            });
            // an ini of a mod without scripts belongs to a PC plug-in (.asi) or nothing: no key of it acts here
            if (script)
                out.insert(out.end(), ini.begin(), ini.end());
        }
        std::vector<Use> scanAll(const std::vector<mods::ModDisc::ModEntry> &mods, size_t &files)
        {
            std::vector<Use> out;
            for (const auto &m : mods)
                scanMod(m, out, files);
            return out;
        }

        std::mutex g_claimMu; // the keys that mods' settings claim (any thread)
        std::vector<Claim> g_claims;
        std::atomic<uint64_t> g_claimStamp{0};

        std::mutex g_mu; // the main thread's state below (the command and the page are both main thread; the scan thread hands over)
        std::vector<Use> g_scanned;
        size_t g_files = 0;
        bool g_have = false;
        uint64_t g_gen = ~0ull;
        std::string g_sig;
        std::shared_ptr<Scan> g_inflight;

        std::string enabledSig(const std::vector<mods::ModDisc::ModEntry> &v)
        {
            std::string s;
            for (const auto &m : v)
                s += m.name + '\n';
            return s;
        }
        uint64_t g_stamp = 0; // bumped when the scan result changes (the page's cached list)
        std::atomic<uint64_t> g_seenStamp{0}; // the same for the run-time log

        // a finished helper-thread scan becomes the list
        void takeDone()
        {
            if (!g_inflight)
                return;
            {
                std::lock_guard<std::mutex> l(g_inflight->mu);
                if (!g_inflight->done)
                    return;
                g_scanned = std::move(g_inflight->uses);
                g_files = g_inflight->files;
            }
            g_have = true;
            ++g_stamp;
            g_inflight.reset();
        }
        // starts a scan when none was made or the enabled mods changed (force: in any case); now: on this thread, at once
        void ensureScan(bool force = false, bool now = false)
        {
            takeDone();
            modsettings::host::syncEnabled(); // the enabled mods' key settings become claims (their files are read once per scan)
            mods::ModDisc *md = mods::current();
            if (!md)
            {
                if (!g_have)
                    g_scanned.clear(), g_have = true, ++g_stamp;
                return;
            }
            const std::vector<mods::ModDisc::ModEntry> en = md->enabledMods();
            const std::string sig = enabledSig(en);
            const uint64_t gen = md->generation();
            if (!force && g_have && gen == g_gen && sig == g_sig)
                return;
            if (now)
            {
                g_inflight.reset(); // a helper still running finishes into nothing
                size_t files = 0;
                g_scanned = scanAll(en, files);
                g_files = files;
                g_have = true;
                g_gen = gen, g_sig = sig;
                ++g_stamp;
                return;
            }
            if (g_inflight)
                return; // one at a time; the next call sees the change again
            g_gen = gen, g_sig = sig;
            auto scan = std::make_shared<Scan>();
            g_inflight = scan;
            std::thread([scan, en] {
                size_t files = 0;
                std::vector<Use> r = scanAll(en, files);
                std::lock_guard<std::mutex> l(scan->mu);
                scan->uses = std::move(r);
                scan->files = files;
                scan->done = true;
            }).detach();
        }

        // ---- the run-time log ----
        std::mutex g_seenMu;
        std::unordered_set<uint64_t> g_seenIds;
        std::vector<Use> g_seen;

        // ---- the game's own keys ----
        struct Reserved
        {
            int key = 0;
            std::string what, setting; // setting: the sa.ini key, "" for a fixed key
            bool control = false;      // a game control (controls.k_*): CJ reacts; else a menu / tool key of this port
        };
        std::vector<Reserved> rowsOfGameKeys()
        {
            std::vector<Reserved> r;
            // [sa] Tool keys: the port's keys come from one table (core/input/tool_keys.h): Esc, the settings menu key, F5 / Insert, and the tool
            // keys only where they are plain keys (SA_TOOL_KEYS=2); the controls and the other key settings are listed here
            for (const settings::Spec &s : settings::all())
            {
                if (s.type != settings::Type::Key || portkeys::isPortSetting(s.key))
                    continue;
                const int v = settings::value(s.key);
                if (v > 0)
                    r.push_back({sameKey(v), s.label + (s.hidden ? " (second key)" : ""), s.key, sa_util::startsWith(s.key, "controls.k_")});
            }
            for (const portkeys::Reserved &p : portkeys::reservedKeys())
                r.push_back({sameKey(p.key), p.what, p.setting, p.control});
            return r;
        }

        // ---- one list for the page and the command ----
        enum Tier { kClash = 0, kControl, kShared, kFree, kNoKey };
        struct Item
        {
            Use u;
            Tier tier = kFree;
            int res = -1;                    // the game's key it matches: index in View::res
            std::vector<std::string> others; // other mods with the same key
        };
        struct View
        {
            std::vector<Reserved> res;
            std::vector<Item> items;
            size_t clashes = 0, controls = 0, shared = 0, keys = 0;
            const Reserved *of(const Item &it) const { return it.res >= 0 ? &res[static_cast<size_t>(it.res)] : nullptr; }
        };
        View buildView()
        {
            View v;
            v.res = rowsOfGameKeys();
            std::vector<Use> all = g_scanned;
            {
                std::lock_guard<std::mutex> l(g_claimMu);
                for (const Claim &c : g_claims)
                {
                    Use u;
                    u.mod = c.mod, u.file = "Settings: " + c.label, u.how = How::Setting, u.key = c.key, u.text = c.label, u.seen = true;
                    all.push_back(std::move(u));
                }
            }
            {
                std::lock_guard<std::mutex> l(g_seenMu);
                for (const Use &s : g_seen)
                {
                    auto it = std::find_if(all.begin(), all.end(), [&](const Use &a) {
                        return a.key == s.key && lower(a.mod) == lower(s.mod) && lower(a.file) == lower(s.file) && a.how != How::Ini;
                    });
                    if (it != all.end())
                        it->seen = true;
                    else
                        all.push_back(s);
                }
            }
            if (modkeymap::keymapOn()) // [sa] a key the player changed counts as the key it is now (clashes, the keyboard map)
            {
                const modkeymap::Doc rules = modkeymap::doc();
                if (!rules.rules.empty())
                    for (Use &u : all)
                    {
                        const bool word = u.how == How::Cheat, lua = u.how == How::LuaKey;
                        if (!word && !lua && u.how != How::ScriptKey && u.how != How::PadDigit)
                            continue;
                        std::string ask = word ? u.text : std::string(platform::keyId(sameKey(u.key))); // the rules hold fixed names
                        if (word)
                            for (char &ch : ask)
                                ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                        const modkeymap::Rule *r = modkeymap::findRule(rules, u.mod, lua ? std::string() : u.file, word ? modkeymap::Kind::Word : lua ? modkeymap::Kind::Lua : modkeymap::Kind::Key, ask);
                        if (!r)
                            continue;
                        const modkeymap::Target t = modkeymap::targetOf(r->target);
                        u.changed = true, u.origKey = u.key, u.key = t.key; // a pad combination: no key
                    }
            }
            for (Use &u : all)
            {
                Item it;
                it.u = std::move(u);
                v.items.push_back(std::move(it));
            }
            for (Item &it : v.items)
            {
                if (!it.u.key)
                {
                    it.tier = kNoKey;
                    continue;
                }
                const int k = sameKey(it.u.key);
                for (size_t i = 0; i < v.res.size(); ++i) // a key of this port wins over a control: the stronger clash
                    if (v.res[i].key == k && (it.res < 0 || (v.of(it)->control && !v.res[i].control)))
                        it.res = static_cast<int>(i);
                for (const Item &o : v.items)
                    if (o.u.key && sameKey(o.u.key) == k && lower(o.u.mod) != lower(it.u.mod) &&
                        std::find(it.others.begin(), it.others.end(), o.u.mod) == it.others.end())
                        it.others.push_back(o.u.mod);
                it.tier = it.res >= 0 ? (v.of(it)->control ? kControl : kClash) : !it.others.empty() ? kShared : kFree;
            }
            std::stable_sort(v.items.begin(), v.items.end(), [](const Item &a, const Item &b) {
                if (a.tier != b.tier)
                    return a.tier < b.tier;
                if (a.u.key != b.u.key)
                    return std::string(platform::keyId(a.u.key)) < std::string(platform::keyId(b.u.key));
                return lower(a.u.mod) < lower(b.u.mod);
            });
            // the same key of the same mod from several files (or scan + run time): one row, the first file named
            std::vector<Item> merged;
            for (Item &it : v.items)
            {
                auto same = std::find_if(merged.begin(), merged.end(), [&](const Item &m) {
                    return m.u.key && m.u.key == it.u.key && lower(m.u.mod) == lower(it.u.mod) && m.u.how == it.u.how;
                });
                if (same != merged.end())
                {
                    same->u.seen = same->u.seen || it.u.seen;
                    continue;
                }
                merged.push_back(std::move(it));
            }
            v.items = std::move(merged);
            for (const Item &it : v.items)
            {
                v.keys += it.u.key ? 1u : 0u;
                v.clashes += it.tier == kClash ? 1u : 0u;
                v.controls += it.tier == kControl ? 1u : 0u;
                v.shared += it.tier == kShared ? 1u : 0u;
            }
            return v;
        }

        std::string useLabel(const Use &u)
        {
            switch (u.how)
            {
            case How::Cheat: return "Type " + u.text;
            case How::Dynamic: return "Key set at run time";
            case How::LuaAny: return "Any key";
            default: return u.key ? std::string(platform::keyName(u.key)) : "\"" + u.text + "\"";
            }
        }
        std::string foundText(const Use &u)
        {
            std::string t;
            switch (u.how)
            {
            case How::ScriptKey:
                t = u.scanned ? "Found in the script's bytes: the key test (0AB0) with this key. A guess: the script was not run, so the "
                                "match could be plain data."
                              : "";
                break;
            case How::PadDigit: t = "The script reads pad 3, a button 1-9 (CLEO for Android's touch zones): here that is this digit key."; break;
            case How::Cheat: t = "The script waits for this text to be typed (TEST_CHEAT), like the game's cheat codes."; break;
            case How::Dynamic: t = "The script tests a key kept in a variable (from its ini or its own menu): the key shows here once the script tests it while the game runs."; break;
            case How::LuaKey: t = u.key ? "The Lua script names this key (keys.on / keys.down)." : "The Lua script names a key this port does not know."; break;
            case How::LuaAny: t = "The Lua script listens to every key and chooses in its own code."; break;
            case How::Setting: t = "Set on the mod's Settings page (F5 > Mods > the mod > Settings): \"" + u.text + "\". Exact; change it there."; break;
            case How::Declared: t = "The mod's mod.ini claims this key (keys =): \"" + u.text + "\". Exact: the mod says so itself."; break;
            case How::Ini: t = "The ini setting " + u.text + " holds this key. Best-effort: its name says key and its value reads as one."; break;
            }
            if (u.seen)
                t += std::string(t.empty() ? "" : "\n") + "Seen while the game ran: the script tested this key (exact).";
            return t;
        }
        std::string clashText(const View &v, const Item &it)
        {
            std::string t;
            const std::string k = platform::keyName(it.u.key);
            const Reserved *res = v.of(it);
            if (it.tier == kClash && res)
                t = "Clash: " + k + " is also " + res->what + (res->setting.empty() ? " (a fixed key)" : " (" + res->setting + ")") +
                    ". Outside the menus both react. Change the game's key in Settings > Keyboard & mouse, or the mod's key in its ini.";
            else if (it.tier == kControl && res)
                t = "Also a game control: " + res->what + ". CJ reacts to it too (the mod may want that).";
            else if (it.tier == kFree)
            {
                t = "No clash with the game's keys.";
                if (core::toolkeys::toolMode() == core::toolkeys::Mode::Chord) // [sa] the tool keys are chords: the plain key is the mod's, the chord the port's
                    for (int i = 0; i < core::toolkeys::kToolCount; ++i)
                    {
                        const core::toolkeys::Tool tool = static_cast<core::toolkeys::Tool>(i);
                        if (it.u.key && !core::toolkeys::keylessScreen() && sameKey(core::toolkeys::toolKey(tool)) == sameKey(it.u.key))
                            t += "\nPlain " + k + " is the mod's. " + core::toolkeys::toolKeyLabel(tool) + " is the port's " + core::toolkeys::toolInfo(tool).label +
                                 ": the mod does not see " + k + " while that chord is held.";
                    }
            }
            if (!it.others.empty())
                t += std::string(t.empty() ? "" : "\n") + "Also used by: " + sa_util::join(it.others, ", ") + ".";
            return t;
        }
        // a row that only shows (Enter does nothing); sub: the dim second line
        Row plainRow(std::string label, std::string value, std::string help, std::string sub = "")
        {
            Row r;
            r.kind = Row::Info;
            r.label = std::move(label);
            r.value = std::move(value);
            r.help = std::move(help);
            r.sub = std::move(sub);
            r.wholeSub = true; // the mod and its file
            return r;
        }
        std::string keysText(const View &v)
        {
            const std::string keys = std::to_string(v.keys), clashes = std::to_string(v.clashes);
            if (!v.clashes) // [sa] patterns, so the menu language can word each count (ui/gametext.h)
                return ui::gametext::tagged(v.keys == 1 ? "{0} key" : "{0} keys", {keys});
            if (v.keys == 1)
                return ui::gametext::tagged(v.clashes == 1 ? "{0} key, {1} clash" : "{0} key, {1} clashes", {keys, clashes});
            return ui::gametext::tagged(v.clashes == 1 ? "{0} keys, {1} clash" : "{0} keys, {1} clashes", {keys, clashes});
        }
        // the command's line: key;mod;file;how;source;tier[;with]
        std::string itemLine(const View &v, const Item &it)
        {
            static const char *tiers[] = {"clash", "control", "shared", "free", "nokey"};
            std::string s = useLabel(it.u) + ";" + it.u.mod + ";" + it.u.file + ";" + howName(it.u.how) + ";" +
                            (it.u.scanned && it.u.seen ? "scan+seen" : it.u.seen ? "seen" : "scan") + ";" + tiers[it.tier];
            if (const Reserved *res = v.of(it))
                s += ";" + res->what;
            return s;
        }

        // the list as the page shows it: rebuilt when the scan or the run-time log changed, else at most twice a second (the
        // settings' key bindings may change); the rows are built every frame
        const View &currentView()
        {
            static View v;
            static uint64_t stamp = ~0ull, seen = ~0ull;
            static std::chrono::steady_clock::time_point at{};
            const auto now = std::chrono::steady_clock::now();
            static uint64_t claimed = ~0ull;
            if (stamp != g_stamp || seen != g_seenStamp.load() || claimed != g_claimStamp.load() || now - at > std::chrono::milliseconds(500))
            {
                v = buildView();
                stamp = g_stamp, seen = g_seenStamp.load(), claimed = g_claimStamp.load(), at = now;
            }
            return v;
        }
    } // namespace

    bool switchedOn()
    {
        static const bool on = sa_env::defaultOn("SA_MODKEYS");
        return on;
    }

    void noteScriptKey(const std::string &mod, const std::string &rel, uint32_t vk)
    {
        if (!switchedOn())
            return;
        const uint64_t id = (std::hash<std::string>{}(mod) * 1000003ull) ^ (std::hash<std::string>{}(rel) * 31ull) ^ vk;
        std::lock_guard<std::mutex> l(g_seenMu);
        if (!g_seenIds.insert(id).second || g_seen.size() >= 2048)
            return;
        Use u;
        u.mod = mod, u.file = rel, u.how = How::ScriptKey, u.key = core::vk::toKey(vk), u.seen = true;
        if (!u.key)
            return;
        g_seen.push_back(std::move(u));
        ++g_seenStamp;
        modkeymap::noteUse(mod, platform::keyName(core::vk::toKey(vk))); // [sa] the first time a mod with keys runs: "This mod uses F7. Change it in ..." (once per mod)
    }

    void noteLuaKey(const std::string &mod, int key)
    {
        if (!switchedOn() || key <= 0)
            return;
        const uint64_t id = (std::hash<std::string>{}(mod) * 1000003ull) ^ 0x4C75ull ^ static_cast<uint64_t>(key);
        std::lock_guard<std::mutex> l(g_seenMu);
        if (!g_seenIds.insert(id).second || g_seen.size() >= 2048)
            return;
        Use u;
        u.mod = mod, u.file = "scripts/main.lua", u.how = How::LuaKey, u.key = key, u.text = platform::keyId(key), u.seen = true;
        g_seen.push_back(std::move(u));
        ++g_seenStamp;
        modkeymap::noteUse(mod, platform::keyName(key));
    }

    std::vector<ModKey> modKeys(const std::string &mod)
    {
        std::vector<ModKey> out;
        if (!switchedOn())
            return out;
        std::lock_guard<std::mutex> l(g_mu);
        ensureScan();
        std::vector<Use> all = g_scanned;
        std::vector<Claim> claims;
        {
            std::lock_guard<std::mutex> l2(g_claimMu);
            claims = g_claims;
        }
        {
            std::lock_guard<std::mutex> l2(g_seenMu);
            all.insert(all.end(), g_seen.begin(), g_seen.end());
        }
        auto wanted = [&](const std::string &m) { return mod.empty() || lower(m) == lower(mod); };
        auto upperText = [](std::string t) {
            for (char &ch : t)
                ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
            return t;
        };
        auto add = [&](ModKey k, const Use &u) {
            auto same = std::find_if(out.begin(), out.end(), [&](const ModKey &o) {
                return o.type == k.type && o.kind == k.kind && lower(o.mod) == lower(k.mod) && o.file == k.file && o.ask == k.ask && o.settingKey == k.settingKey;
            });
            if (same != out.end())
            {
                same->seen = same->seen || u.seen;
                same->scanned = same->scanned || u.scanned;
                return;
            }
            k.seen = u.seen, k.scanned = u.scanned;
            out.push_back(std::move(k));
        };
        std::vector<const Use *> named; // the keys a mod only names (mod.ini, ini): notes for the script's key, or an info row when no script asks
        for (const Use &u : all)
        {
            if (!wanted(u.mod))
                continue;
            ModKey k;
            k.mod = u.mod, k.shownFile = u.file, k.key = sameKey(u.key);
            switch (u.how)
            {
            case How::ScriptKey:
            case How::PadDigit:
                if (!u.key)
                    continue;
                k.type = ModKey::Type::Script, k.kind = modkeymap::Kind::Key, k.file = u.file, k.ask = platform::keyName(sameKey(u.key)), k.label = k.ask;
                break;
            case How::Cheat:
                k.type = ModKey::Type::Word, k.kind = modkeymap::Kind::Word, k.file = u.file, k.ask = upperText(u.text), k.label = ui::gametext::tagged("Type {0}", {k.ask}), k.key = 0;
                break;
            case How::LuaKey:
                if (!u.key)
                    continue;
                k.type = ModKey::Type::Lua, k.kind = modkeymap::Kind::Lua, k.file = "", k.ask = platform::keyName(sameKey(u.key)), k.label = k.ask;
                break;
            case How::LuaAny:
                k.type = ModKey::Type::Info, k.label = ui::gametext::tagged("Any key", {}), k.note = ui::gametext::tagged("the script listens to every key and chooses in its own code", {});
                break;
            case How::Dynamic:
                continue; // shows once the script tests it (a ScriptKey entry)
            case How::Setting:
            case How::Declared:
            case How::Ini: named.push_back(&u); continue;
            }
            add(std::move(k), u);
        }
        for (const Claim &c : claims)
            if (wanted(c.mod) && c.key)
            {
                ModKey k;
                k.type = ModKey::Type::Setting, k.mod = c.mod, k.shownFile = "Settings", k.settingKey = c.setting, k.key = sameKey(c.key), k.ask = platform::keyName(sameKey(c.key)),
                     k.label = c.label, k.seen = true;
                out.push_back(std::move(k));
            }
        for (const Use *u : named)
        {
            const int key = sameKey(u->key);
            bool attached = false;
            for (ModKey &k : out)
                if (key && k.key == key && lower(k.mod) == lower(u->mod) && k.type != ModKey::Type::Setting && k.type != ModKey::Type::Info && k.note.empty())
                {
                    k.note = u->how == How::Declared ? u->text : "ini setting " + u->text;
                    attached = true;
                }
            if (attached || u->how == How::Setting)
                continue;
            ModKey k;
            k.type = ModKey::Type::Info, k.mod = u->mod, k.key = key, k.shownFile = u->file, k.label = key ? std::string(platform::keyName(key)) : u->text;
            k.note = u->how == How::Declared ? (u->text.empty() ? "named in mod.ini" : u->text) : "ini setting " + u->text;
            k.scanned = u->scanned, k.seen = false;
            out.push_back(std::move(k));
        }
        std::stable_sort(out.begin(), out.end(), [](const ModKey &a, const ModKey &b) {
            if (lower(a.mod) != lower(b.mod))
                return lower(a.mod) < lower(b.mod);
            if (a.type != b.type)
                return a.type < b.type;
            return a.label < b.label;
        });
        return out;
    }

    Clash clashOf(int key, const std::string &mod)
    {
        Clash c;
        if (!switchedOn() || key <= 0)
            return c;
        std::lock_guard<std::mutex> l(g_mu);
        ensureScan();
        const View &v = currentView();
        const int k = sameKey(key);
        std::vector<std::string> by;
        for (const Reserved &r : v.res)
            if (r.key == k)
            {
                by.push_back(r.what);
                c.tier = std::max(c.tier, r.control ? 1 : 2);
                if (!r.control)
                    c.tier = 2;
            }
        for (const Item &it : v.items)
            if (it.u.key && sameKey(it.u.key) == k && lower(it.u.mod) != lower(mod) && std::find(by.begin(), by.end(), it.u.mod) == by.end())
            {
                by.push_back(it.u.mod);
                if (c.tier == 0)
                    c.tier = 3;
            }
        c.alsoUsedBy = sa_util::join(by, ", ");
        c.names = std::move(by);
        return c;
    }

    std::string homeValue()
    {
        if (!switchedOn())
            return {};
        std::lock_guard<std::mutex> l(g_mu);
        ensureScan();
        return g_have ? keysText(currentView()) : std::string();
    }

    void keyRows(std::vector<Row> &rows, int reservedPage, bool withItems)
    {
        std::lock_guard<std::mutex> l(g_mu);
        ensureScan();
        const View &v = currentView();
        rows.push_back(plainRow("Mod keys", g_have ? keysText(v) : "scanning",
                               "The keys the enabled mods' scripts react to. Red: the same key as one of the game's own (Esc, F2, F5, and the tool keys F3 / F4 / F8 / F9 / F10 / F12 when Tool keys is Plain); "
                               "amber: a game control (CJ reacts too); purple: two mods share it.\n"
                               "Found two ways: the script files are scanned (CLEO keys are a best-effort guess, Lua key names exact), and every key a CLEO script "
                               "tests while the game runs is added (exact). Mod keys never act while a menu is open."));
        Row res;
        res.kind = Row::Sub;
        res.label = "The game's own keys";
        res.value = std::to_string(v.res.size());
        res.page = reservedPage;
        res.help = "The keys this port and the game use (menus, screenshot, capture, recording, the controls), to compare.";
        rows.push_back(std::move(res));
        Row again;
        again.kind = Row::Item;
        again.label = "Scan again";
        again.enter = [] {
            {
                std::lock_guard<std::mutex> l2(g_mu);
                ensureScan(true);
            }
            trainer::showToast("Scanning the mods' scripts for keys");
        };
        again.help = "Reads the enabled mods' script and ini files again (it also happens by itself when the mods change).";
        rows.push_back(std::move(again));
        if (!withItems)
            return;
        if (!g_have && v.items.empty())
        {
            rows.push_back(plainRow("Scanning the mods", "", "Reading the enabled mods' script files on a helper thread."));
            return;
        }
        if (v.items.empty())
            rows.push_back(plainRow("No mod keys", "", ui::gametext::tagged("No enabled mod has a script that tests a key ({0} script / ini files read).", {std::to_string(g_files)}) + " " +
                                                      ui::gametext::tr("A mod with only PC plug-ins (.asi) has no keys here: that code does not run.")));
        for (const Item &it : v.items)
        {
            Row r = plainRow(useLabel(it.u), "", "", it.u.mod + "  -  " + sa_util::leafName(it.u.file));
            if (it.tier == kClash)
                r.marks.push_back({"clash", 4}), r.stripe = 4;
            else if (it.tier == kControl)
                r.marks.push_back({"game key", 3}), r.stripe = 3;
            if (!it.others.empty())
                r.marks.push_back({ui::gametext::tagged("{0} mods", {std::to_string(it.others.size() + 1)}), 6});
            if (it.u.seen)
                r.marks.push_back({"seen", 1});
            else if (it.u.how == How::ScriptKey || it.u.how == How::Ini)
                r.marks.push_back({"guess", 0});
            r.help = useLabel(it.u) + " in " + it.u.mod + "\nFile: " + it.u.file + "\n\n" + foundText(it.u);
            const std::string c = it.u.key ? clashText(v, it) : "";
            if (!c.empty())
                r.help += "\n\n" + c;
            rows.push_back(std::move(r));
        }
    }

    void gameKeyRows(std::vector<Row> &rows)
    {
        std::lock_guard<std::mutex> l(g_mu);
        ensureScan();
        const View &v = currentView();
        for (const Reserved &r : v.res)
        {
            std::vector<std::string> by;
            for (const Item &it : v.items)
                if (it.u.key && sameKey(it.u.key) == r.key && std::find(by.begin(), by.end(), it.u.mod) == by.end())
                    by.push_back(it.u.mod);
            Row row = plainRow(platform::keyName(r.key), r.what,
                              (r.setting.empty() ? ui::gametext::tagged(r.control ? "{0}: a game control (fixed)." : "{0}: a key of this port (fixed).", {r.what})
                                                 : ui::gametext::tagged(r.control ? "{0}: a game control ({1}, F2 > Controls)." : "{0}: a key of this port ({1}, F2 > Controls).", {r.what, r.setting})) +
                                  (by.empty() ? "" : "\n\n" + ui::gametext::tagged("Also used by: {0}.", {sa_util::join(by, ", ")})));
            if (!by.empty())
                row.stripe = r.control ? 3 : 4;
            rows.push_back(std::move(row));
        }
        // [sa] the tool keys that are chords (Tool keys = Chord) are not keys a mod can bind: listed so the page shows every key of the port
        if (core::toolkeys::toolMode() == core::toolkeys::Mode::Chord)
            for (int i = 0; i < core::toolkeys::kToolCount; ++i)
            {
                const std::string label = core::toolkeys::toolKeyLabel(static_cast<core::toolkeys::Tool>(i));
                if (!label.empty())
                    rows.push_back(plainRow(label, core::toolkeys::toolInfo(static_cast<core::toolkeys::Tool>(i)).label,
                                            ui::gametext::tagged("{0}: a chord of this port. The plain key stays free for mods; a mod does not see it while the chord is held.",
                                                                 {core::toolkeys::toolInfo(static_cast<core::toolkeys::Tool>(i)).label})));
            }
        if (const std::string chord = padchord::chordText(); !chord.empty())
            rows.push_back(plainRow("Pad", "Open the menu", ui::gametext::tagged("Pad: {0} opens the F5 menu; Select + R3 is Capture now. The game does not see Select while the chord layer holds it; a mod that reads the pad's Select / Start itself still sees them, so avoid that pair in a mod.", {chord})));
    }

    void setClaims(std::vector<Claim> claims)
    {
        {
            std::lock_guard<std::mutex> l(g_claimMu);
            g_claims = std::move(claims);
        }
        ++g_claimStamp;
    }
    int keyOfName(const std::string &name) { return keyFromName(name); }

    std::vector<KeyUse> keyUses(bool scanNow)
    {
        std::vector<KeyUse> out;
        if (!switchedOn())
            return out;
        std::lock_guard<std::mutex> l(g_mu);
        ensureScan(false, scanNow);
        for (const Item &it : currentView().items)
            if (it.u.key)
                out.push_back({sameKey(it.u.key), it.u.mod, it.u.file, it.u.seen || it.u.how == How::LuaKey || it.u.how == How::Setting || it.u.how == How::Declared});
        return out;
    }

    void install()
    {
        static bool done = false;
        if (done || !switchedOn())
            return;
        done = true;
        ps2control::addCommand("modkeys", [](const std::string &args, ps2control::Reply reply) {
            std::string verb, rest;
            sa_util::splitVerb(args, verb, rest);
            std::lock_guard<std::mutex> l(g_mu);
            ensureScan(verb == "rescan", true); // a test command: the answer has the current files
            const View &v = currentView();
            std::string out;
            if (verb == "reserved")
            {
                out = "ok n=" + std::to_string(v.res.size());
                for (const Reserved &r : v.res)
                    out += " | " + std::string(platform::keyName(r.key)) + ";" + r.what + ";" + (r.setting.empty() ? "fixed" : r.setting) + ";" +
                           (r.control ? "control" : "port");
                return reply(out);
            }
            if (!verb.empty() && verb != "list" && verb != "rescan")
                return reply("error usage: modkeys [list | reserved | rescan]");
            out = "ok items=" + std::to_string(v.items.size()) + " keys=" + std::to_string(v.keys) + " clash=" + std::to_string(v.clashes) +
                  " control=" + std::to_string(v.controls) + " shared=" + std::to_string(v.shared) + " files=" + std::to_string(g_files);
            for (const Item &it : v.items)
                out += " | " + itemLine(v, it);
            reply(out);
        });
    }
}
