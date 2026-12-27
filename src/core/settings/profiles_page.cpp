// See profiles_page.h.
#include "core/settings/profiles_page.h"
#include "util/env.h" // environment switches: the one parser (docs/HELPERS.md)

#include "platform/touch/touch.h"
#include "runtime/ps2_control.h"
#include "settings/settings.h"
#include "ui/gametext.h"
#include "util/settings_rows.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <vector>

namespace core::profiles
{
    namespace P = settings::profiles;
    namespace fs = std::filesystem;

    namespace
    {
        P::Roots g_roots;
        std::string g_version;
        bool g_ready = false, g_readOnly = false;
        Hooks g_hooks;
        std::string g_message; // the last result, in the page's title bar
        std::vector<P::Info> g_list;

        bool mayWrite()
        {
            return g_ready && (!g_readOnly || sa_env::is1("SA_PROFILES_ALLOW"));
        }

        // a setting known to this build: absent from a profile it goes back to its default
        bool knownKey(const std::string &key)
        {
            const auto &all = settings::all();
            return std::any_of(all.begin(), all.end(), [&](const settings::Spec &s) { return s.key == key && s.type != settings::Type::Action; });
        }

        void refreshChoices()
        {
            if (!g_ready)
                return;
            g_list = P::list(g_roots);
            std::vector<settings::Choice> c = {{"(none)", 0}};
            for (size_t i = 0; i < g_list.size(); ++i)
                c.push_back({g_list[i].name + (g_list[i].isDefault ? "  (default)" : "") + (g_list[i].active ? "  *" : ""), (int)i + 1});
            const int keep = settings::value("profiles.selected");
            settings::setChoices("profiles.selected", c);
            if (keep > (int)g_list.size())
                settings::set("profiles.selected", 0);
        }

        // dup-ok: the profile chosen on the profiles page; theme.cpp selected() is a widget state
        std::string selected()
        {
            const int v = settings::value("profiles.selected");
            return v > 0 && v <= (int)g_list.size() ? g_list[v - 1].name : std::string();
        }

        void selectName(const std::string &name)
        {
            refreshChoices();
            for (size_t i = 0; i < g_list.size(); ++i)
                if (g_list[i].name == name)
                    settings::set("profiles.selected", (int)i + 1);
        }

        // the settings the files now hold, applied to the running game
        void applyFiles()
        {
            if (g_hooks.reloadSettings)
                g_hooks.reloadSettings();
            touch::reloadFile();
        }

        bool guard(std::string &msg)
        {
            if (mayWrite())
                return true;
            msg = g_ready ? "a test run does not change settings files" : "profiles are not available";
            return false;
        }

        // every operation answers "ok ..." or "error ..." (the control channel) and sets the page's message
        // the answer of an operation that ends by selecting `name` in the list ("ok <text>"), or "error <err>"
        std::string doneSelecting(bool ok, const std::string &err, const std::string &name, const std::string &text)
        {
            if (!ok)
                return "error " + err;
            selectName(name);
            return "ok " + text;
        }

        std::string doSave(const std::string &name)
        {
            std::string err;
            const bool ok = guard(err) && P::save(g_roots, name, g_version, err);
            return doneSelecting(ok, err, name, "saved " + name);
        }

        std::string doLoad(const std::string &name)
        {
            std::string err;
            if (!guard(err))
                return "error " + err;
            if (!P::load(g_roots, name, err, [](const std::string &key) { return knownKey(key) || (!key.empty() && key == g_hooks.versionLine); }))
                return "error " + err;
            applyFiles();
            refreshChoices();
            return "ok loaded " + name + " (a backup of the previous settings was made)";
        }

        std::string doDelete(const std::string &name)
        {
            std::string err;
            if (!guard(err) || !P::remove(g_roots, name, err))
                return "error " + err;
            refreshChoices();
            return "ok deleted " + name;
        }

        std::string doRename(const std::string &name, const std::string &to)
        {
            std::string err;
            if (!guard(err))
                return "error " + err;
            return doneSelecting(P::rename(g_roots, name, to, err), err, to, "renamed to " + to);
        }

        std::string doDefault(const std::string &name)
        {
            std::string err;
            if (!guard(err) || !P::setDefault(g_roots, name, err))
                return "error " + err;
            refreshChoices();
            return name.empty() ? "ok no default profile" : "ok default is " + name;
        }

        std::string doExport(const std::string &name, const std::string &fileArg)
        {
            std::string err;
            if (!guard(err))
                return "error " + err;
            const fs::path file = fileArg.empty() ? P::exportsDir(g_roots) / (P::slugFor(name) + ".json") : fs::path(fileArg);
            if (!P::exportTo(g_roots, name, file, err))
                return "error " + err;
            return "ok exported to " + file.string();
        }

        std::string doImport(const std::string &fileArg)
        {
            std::string err;
            if (!guard(err))
                return "error " + err;
            std::vector<fs::path> files;
            if (!fileArg.empty())
                files.push_back(fs::path(fileArg));
            else
            {
                std::error_code ec;
                for (const auto &e : fs::directory_iterator(P::importsDir(g_roots), ec))
                    if (e.is_regular_file(ec) && e.path().extension() == ".json")
                        files.push_back(e.path());
                std::sort(files.begin(), files.end());
                if (files.empty())
                    return "error no .json files in " + P::importsDir(g_roots).string();
            }
            std::string done, used;
            for (const fs::path &f : files)
            {
                if (!P::importFrom(g_roots, f, used, err))
                    return "error " + f.filename().string() + ": " + err;
                done += (done.empty() ? "" : ", ") + used;
            }
            refreshChoices();
            return "ok imported " + done;
        }

        std::string doRestore(const std::string &nameArg)
        {
            std::string err;
            if (!guard(err))
                return "error " + err;
            const std::vector<std::string> all = P::listBackups(g_roots);
            const std::string name = nameArg.empty() ? (all.empty() ? std::string() : all.front()) : nameArg;
            if (name.empty())
                return "error no backups yet";
            if (!P::restoreBackup(g_roots, name, err))
                return "error " + err;
            applyFiles();
            return "ok restored " + name;
        }

        // dup-ok: sets the profiles page message; prompts_menus act() runs a menu action
        void act(const std::string &result)
        {
            g_message = result.rfind("ok ", 0) == 0 ? result.substr(3) : result.rfind("error ", 0) == 0 ? result.substr(6) : result;
        }

        std::vector<std::string> quotedWords(const std::string &s)
        {
            std::vector<std::string> out;
            std::string cur;
            bool quoted = false, any = false;
            for (char c : s)
            {
                if (c == '"')
                {
                    quoted = !quoted;
                    any = true;
                }
                else if (c == ' ' && !quoted)
                {
                    if (any)
                        out.push_back(cur);
                    cur.clear();
                    any = false;
                }
                else
                {
                    cur += c;
                    any = true;
                }
            }
            if (any)
                out.push_back(cur);
            return out;
        }

        void addAction(const char *key, const char *label, const char *button, const char *help, bool confirm, std::function<void()> fn)
        {
            settings::Spec s = settings::Rows{"Profiles", "Profiles"}.spec(key, label, help, settings::Type::Action);
            s.button = button;
            s.confirm = confirm;
            if (std::string(key) == "profiles.default" && !g_hooks.noDefaultNote.empty()) // a game that does not fill from it at start
            {
                s.locked = [] { return true; };
                s.lockedNote = g_hooks.noDefaultNote;
            }
            s.onChange = [fn](int) { fn(); };
            settings::add(std::move(s));
        }
    }

    void registerSettings(Hooks hooks)
    {
        g_hooks = std::move(hooks);
        settings::Spec sel = settings::Rows{"Profiles", "Profiles"}.spec(
            "profiles.selected", "Profile",
            "The profile the buttons below use. Saves are not part of a profile.",
            settings::Type::Choice);
        sel.choices = {{"(none)", 0}};
        sel.transient = true;
        sel.onChange = [](int) { refreshChoices(); };
        settings::add(std::move(sel));
        addAction("profiles.load", "Load selected profile", "Load",
                  "Applies it now; the previous settings are backed up first.", true, [] {
                      const std::string n = selected();
                      act(n.empty() ? "error choose a profile first" : doLoad(n));
                  });
        addAction("profiles.save", "Save to selected profile", "Save",
                  "Replaces the selected profile.", true, [] {
                      const std::string n = selected();
                      act(n.empty() ? "error choose a profile first" : doSave(n));
                  });
        addAction("profiles.new", "Save as new profile", "New",
                  "Named Profile 1, 2, ...; rename it with the control channel or the launcher (Settings > Profiles).", false, [] {
                      refreshChoices();
                      std::string name;
                      for (int i = 1; i < 1000; ++i)
                      {
                          name = "Profile " + std::to_string(i);
                          if (std::none_of(g_list.begin(), g_list.end(), [&](const P::Info &p) { return p.slug == P::slugFor(name); }))
                              break;
                      }
                      act(doSave(name));
                  });
        addAction("profiles.default", "Make selected the default", "Default",
                  "The default profile refills the settings when sa.ini is missing (a clean reinstall).", false, [] {
                      const std::string n = selected();
                      act(n.empty() ? "error choose a profile first" : doDefault(n));
                  });
        addAction("profiles.delete", "Delete selected profile", "Delete", "Removes the profile file; the current settings stay.", true, [] {
            const std::string n = selected();
            act(n.empty() ? "error choose a profile first" : doDelete(n));
        });
        addAction("profiles.export", "Export selected profile", "Export",
                  "Writes the profile to a file you can copy to another device.", false, [] {
                      const std::string n = selected();
                      act(n.empty() ? "error choose a profile first" : doExport(n, ""));
                  });
        addAction("profiles.import", "Import profile files", "Import",
                  "Drop profile files into <data home>/profile-imports/, then press this.", false, [] { act(doImport("")); });
        addAction("profiles.restore", "Restore newest backup", "Restore",
                  "A backup is made before every update, migration and profile load (the last 10 are kept).", true, [] { act(doRestore("")); });
        settings::setPageNote("Profiles", [] {
            if (!g_ready)
                return std::string(TR_NOOP("not available"));
            if (!g_message.empty())
                return g_message;
            const std::string active = P::activeName(g_roots), def = P::defaultName(g_roots);
            return ui::gametext::tagged("Profiles: {0}, backups: {1}", {std::to_string(P::list(g_roots).size()), std::to_string(P::listBackups(g_roots).size())}) +
                   (active.empty() ? "" : ", " + ui::gametext::tagged("active: {0}", {active})) + (def.empty() ? "" : ", " + ui::gametext::tagged("default: {0}", {def}));
        });
    }

    // dup-ok: starts this module's own job (recording, profile page, touch editor); each is a different state machine
    P::Report start(const fs::path &settingsDir, const fs::path &dataDir, const std::string &version, bool readOnly, bool migrate)
    {
        g_roots = {settingsDir, dataDir};
        g_version = version;
        g_readOnly = readOnly;
        g_ready = !settingsDir.empty();
        P::Report rep;
        if (sa_env::off("SA_PROFILES")) // SA_PROFILES=0: the old behaviour (no migration, no backup, no page)
            g_ready = false;
        if (g_ready && migrate && (!readOnly || mayWrite())) // tests: SA_PROFILES_ALLOW=1 runs the start-up in a hidden run
            rep = P::startup(g_roots, version);
        for (const std::string &l : rep.log)
            std::fprintf(stderr, "[settings] %s\n", l.c_str());
        return rep;
    }

    void install()
    {
        refreshChoices();
        ps2control::addCommand("profile", [](const std::string &args, ps2control::Reply reply) {
            const std::vector<std::string> w = quotedWords(args);
            const std::string verb = w.empty() ? "list" : w[0];
            auto arg = [&](size_t i) { return i < w.size() ? w[i] : std::string(); };
            std::string out;
            if (!g_ready)
                return reply("error profiles are not available");
            if (verb == "list")
            {
                out = "ok";
                for (const P::Info &i : P::list(g_roots))
                    out += "; " + i.name + (i.isDefault ? " [default]" : "") + (i.active ? " [active]" : "");
            }
            else if (verb == "summary")
                out = "ok " + P::summary(g_roots);
            else if (verb == "save")
                out = doSave(arg(1));
            else if (verb == "load")
                out = doLoad(arg(1));
            else if (verb == "delete")
                out = doDelete(arg(1));
            else if (verb == "rename")
                out = doRename(arg(1), arg(2));
            else if (verb == "default")
                out = doDefault(arg(1));
            else if (verb == "export")
                out = doExport(arg(1), arg(2));
            else if (verb == "import")
                out = doImport(arg(1));
            else if (verb == "backups")
            {
                out = "ok";
                for (const std::string &b : P::listBackups(g_roots))
                    out += "; " + b;
            }
            else if (verb == "restore")
                out = doRestore(arg(1));
            else
                out = "error usage: profile list|summary|save N|load N|delete N|rename N M|default N|export N [FILE]|import [FILE]|backups|restore [NAME]";
            if (verb != "list" && verb != "summary" && verb != "backups")
                act(out);
            reply(out);
        });
    }
}
