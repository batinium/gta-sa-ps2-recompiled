// [sa] See sa_modprofiles.h.
#include "game/sa_modprofiles.h"

#include "../../launcher/model/mod_meta.h" // the same model as the launcher's Mods page (see the header)

#include <algorithm>

namespace gtasa::modprofiles
{
    namespace
    {
        namespace mm = launcher::modmeta;

        Outcome outcomeOf(const mm::Result &r)
        {
            Outcome o;
            o.ok = r.ok;
            o.message = r.message;
            o.snapshot = r.snapshot;
            o.missing = r.missing;
            for (const mm::Change &c : r.changes)
            {
                o.folders.push_back(c.folder);
                if (c.on && !c.wasOn)
                    ++o.turnOn;
                else if (!c.on && c.wasOn)
                    ++o.turnOff;
                else
                    ++o.moved;
            }
            return o;
        }
        // "2026-11-28T20:15:00..." -> "2026-11-28 20:15"
        std::string shortTime(const std::string &t)
        {
            std::string s = t.substr(0, 16);
            if (s.size() > 10 && s[10] == 'T')
                s[10] = ' ';
            return s;
        }
        bool openStore(mm::Store &s, Outcome &fail)
        {
            if (s.root().empty() || !std::filesystem::is_directory(s.root()))
            {
                fail.message = "There is no mods folder.";
                return false;
            }
            if (!s.load())
            {
                fail.message = s.warning().empty() ? "mods_meta.json cannot be changed (a newer version wrote it)." : s.warning();
                return false;
            }
            return true;
        }
    }

    Overview overview(const std::filesystem::path &root)
    {
        Overview v;
        std::error_code ec;
        if (root.empty() || !std::filesystem::is_directory(root, ec))
            return v;
        mm::Store s(root);
        v.usable = true;
        v.writable = s.load();
        v.warning = s.warning();
        v.active = s.active();
        for (const mm::Profile &p : s.profiles())
            v.profiles.push_back({p.name, shortTime(p.updated), p.active, p.enabled, static_cast<int>(p.missing.size())});
        std::vector<mm::Snapshot> snaps = s.snapshots();
        for (auto it = snaps.rbegin(); it != snaps.rend(); ++it)
            v.snapshots.push_back({it->id, shortTime(it->time), it->reason, it->enabled});
        return v;
    }

    Outcome preview(const std::filesystem::path &root, const std::string &profile)
    {
        Outcome fail;
        mm::Store s(root);
        if (!openStore(s, fail))
            return fail;
        return outcomeOf(s.profileSwitch(profile, true));
    }
    Outcome switchTo(const std::filesystem::path &root, const std::string &profile)
    {
        Outcome fail;
        mm::Store s(root);
        if (!openStore(s, fail))
            return fail;
        Outcome o = outcomeOf(s.profileSwitch(profile, false));
        if (o.ok)
            o.message = "Profile " + profile + ": " + changeText(o) + (o.missing.empty() ? "" : " (" + std::to_string(o.missing.size()) + " of its mods are not installed)");
        return o;
    }
    Outcome createFromCurrent(const std::filesystem::path &root, const std::string &name)
    {
        Outcome fail;
        mm::Store s(root);
        if (!openStore(s, fail))
            return fail;
        return outcomeOf(s.profileNew(name, false, true));
    }
    Outcome saveCurrent(const std::filesystem::path &root, const std::string &profile)
    {
        Outcome fail;
        mm::Store s(root);
        if (!openStore(s, fail))
            return fail;
        return outcomeOf(s.profileSave(profile));
    }
    Outcome renameProfile(const std::filesystem::path &root, const std::string &profile, const std::string &newName)
    {
        Outcome fail;
        mm::Store s(root);
        if (!openStore(s, fail))
            return fail;
        return outcomeOf(s.profileRename(profile, newName));
    }
    Outcome deleteProfile(const std::filesystem::path &root, const std::string &profile)
    {
        Outcome fail;
        mm::Store s(root);
        if (!openStore(s, fail))
            return fail;
        return outcomeOf(s.profileDelete(profile));
    }
    Outcome restoreSnapshot(const std::filesystem::path &root, const std::string &snapshotId, bool dry)
    {
        Outcome fail;
        mm::Store s(root);
        if (!openStore(s, fail))
            return fail;
        Outcome o = outcomeOf(s.snapshotRestore(snapshotId, false, dry));
        if (o.ok && !dry)
            o.message = "Restored the switches of " + snapshotId + ": " + changeText(o);
        return o;
    }

    std::string changeText(const Outcome &o)
    {
        std::string t;
        const auto add = [&](int n, const char *what) {
            if (n > 0)
                t += (t.empty() ? "" : ", ") + std::to_string(n) + " " + what;
        };
        add(o.turnOn, "on");
        add(o.turnOff, "off");
        add(o.moved, "move");
        return t.empty() ? "nothing changes" : t;
    }
}
