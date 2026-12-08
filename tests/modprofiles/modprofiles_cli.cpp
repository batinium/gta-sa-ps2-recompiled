// The game's profile layer (src/game/sa_modprofiles.cpp) as a command line, for tools/modprofiles_check.py: it runs these and
// tools/mods.py on the same scratch mods folder and compares what each wrote. One command a run; `key=value` lines on stdout.
//   modprofiles_cli ROOT overview | preview NAME | switch NAME | new NAME | save NAME | rename NAME NEW | delete NAME | restore ID [--dry-run]
#include "game/sa_modprofiles.h"

#include <cstdio>
#include <string>

namespace mp = gtasa::modprofiles;

int main(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    const std::filesystem::path root = argv[1];
    const std::string cmd = argv[2];
    const std::string a = argc > 3 ? argv[3] : "", b = argc > 4 ? argv[4] : "";
    if (cmd == "overview")
    {
        const mp::Overview v = mp::overview(root);
        std::printf("usable=%d writable=%d active=%s\n", v.usable, v.writable, v.active.c_str());
        for (const mp::ProfileInfo &p : v.profiles)
            std::printf("profile=%s active=%d mods=%d missing=%d\n", p.name.c_str(), p.active, p.mods, p.missing);
        for (const mp::SnapshotInfo &s : v.snapshots)
            std::printf("snapshot=%s mods=%d reason=%s\n", s.id.c_str(), s.mods, s.reason.c_str());
        return 0;
    }
    mp::Outcome o;
    if (cmd == "preview")
        o = mp::preview(root, a);
    else if (cmd == "switch")
        o = mp::switchTo(root, a);
    else if (cmd == "new")
        o = mp::createFromCurrent(root, a);
    else if (cmd == "save")
        o = mp::saveCurrent(root, a);
    else if (cmd == "rename")
        o = mp::renameProfile(root, a, b);
    else if (cmd == "delete")
        o = mp::deleteProfile(root, a);
    else if (cmd == "restore")
        o = mp::restoreSnapshot(root, a, b == "--dry-run");
    else
        return 2;
    std::printf("ok=%d on=%d off=%d moved=%d snapshot=%s\nmessage=%s\n", o.ok, o.turnOn, o.turnOff, o.moved, o.snapshot.c_str(), o.message.c_str());
    for (const std::string &f : o.folders)
        std::printf("folder=%s\n", f.c_str());
    return o.ok ? 0 : 1;
}
