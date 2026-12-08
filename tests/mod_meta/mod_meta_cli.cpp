// The launcher's mod profiles model (launcher/model/mod_meta.h) as a command line, for tools/mod_meta_check.py: it runs
// these and tools/mods.py on the same scratch mods folder and compares what each wrote and reads. One command a run, the
// answer as one JSON document on stdout; exit 1 with the result's code and message on a failure.
//
//   mod_meta_cli ROOT SEED list | profiles | snapshots | categories | missing | file
//   mod_meta_cli ROOT SEED new NAME [--empty] [--activate] | save [NAME] | switch NAME [--dry-run] | rename NAME NEW | delete NAME
//   mod_meta_cli ROOT SEED set FOLDER [--name N] [--category C] [--tags a,b] [--note T] [--order N]
//   mod_meta_cli ROOT SEED take REASON | restore ID [--with-meta] [--dry-run] | export FILE | import FILE [--dry-run]
#include "model/mod_meta.h"

#include "game/sa_modmgr_meta.h" // splitCommas
#include "util/u8path.h"

#include <cstdio>
#include <string>
#include <vector>

namespace mm = launcher::modmeta;
using touch::json::Value;

namespace
{
    Value texts(const std::vector<std::string> &v)
    {
        Value a = Value::makeArray();
        for (const std::string &s : v)
            a.arr.push_back(Value::makeString(s));
        return a;
    }

    // dup-ok: one field a line, the model's structs as the JSON tools/mods.py prints (only the names differ line to line)
    Value modJson(const mm::Mod &m)
    {
        Value o = Value::makeObject();
        o.set("folder", Value::makeString(m.folder));
        o.set("display_name", Value::makeString(m.displayName));
        o.set("display_source", Value::makeString(m.displaySource));
        o.set("category", Value::makeString(m.category));
        o.set("category_source", Value::makeString(m.categorySource));
        o.set("tags", texts(m.tags));
        o.set("note", Value::makeString(m.note));
        o.set("order", m.order ? Value::makeNumber(m.order) : Value{});
        o.set("enabled", Value::makeBool(m.enabled));
        o.set("priority", Value::makeNumber(m.priority));
        o.set("indexed", Value::makeBool(m.indexed));
        o.set("status", Value::makeString(m.status));
        return o;
    }

    // dup-ok: one field a line, as modJson
    Value resultDoc(const mm::Result &r)
    {
        Value o = Value::makeObject();
        o.set("result", Value::makeString(r.ok ? "ok" : "error"));
        o.set("message", Value::makeString(r.message));
        o.set("snapshot", r.snapshot.empty() ? Value{} : Value::makeString(r.snapshot));
        Value changes = Value::makeArray();
        for (const mm::Change &c : r.changes)
        {
            Value x = Value::makeObject();
            x.set("folder", Value::makeString(c.folder));
            Value e = Value::makeArray(), p = Value::makeArray();
            e.arr = {Value::makeBool(c.wasOn), Value::makeBool(c.on)};
            p.arr = {Value::makeNumber(c.oldPriority), Value::makeNumber(c.newPriority)};
            x.set("enabled", e);
            x.set("priority", p);
            changes.arr.push_back(x);
        }
        o.set("changes", changes);
        o.set("missing", texts(r.missing));
        o.set("mods", Value::makeNumber(r.mods));
        o.set("profiles_added", Value::makeNumber(r.profilesAdded));
        o.set("profiles_replaced", Value::makeNumber(r.profilesReplaced));
        return o;
    }

    bool hasFlag(const std::vector<std::string> &a, const char *name)
    {
        for (const std::string &x : a)
            if (x == name)
                return true;
        return false;
    }
    const std::string *option(const std::vector<std::string> &a, const char *name)
    {
        for (size_t i = 0; i + 1 < a.size(); ++i)
            if (a[i] == name)
                return &a[i + 1];
        return nullptr;
    }
}

int main(int argc, char **argv)
{
    if (argc < 4)
    {
        std::fprintf(stderr, "usage: mod_meta_cli ROOT SEED COMMAND [ARGS]\n");
        return 2;
    }
    mm::Store store(sa_util::pathOf(argv[1]), sa_util::pathOf(argv[2]));
    const bool loaded = store.load();
    const std::string cmd = argv[3];
    const std::vector<std::string> a(argv + 4, argv + argc);
    const std::string arg0 = a.empty() ? "" : a[0], arg1 = a.size() > 1 ? a[1] : "";
    Value out = Value::makeObject();
    mm::Result r;
    r.ok = true;
    bool isResult = true;
    if (cmd == "list" || cmd == "profiles" || cmd == "snapshots" || cmd == "categories" || cmd == "missing" || cmd == "file")
    {
        isResult = false;
        out.set("loaded", Value::makeBool(loaded));
        out.set("writable", Value::makeBool(store.writable()));
        out.set("warning", Value::makeString(store.warning()));
        out.set("active", store.active().empty() ? Value{} : Value::makeString(store.active()));
        out.set("meta_file", Value::makeString(sa_util::u8(store.metaFile())));
        if (cmd == "list")
        {
            Value mods = Value::makeArray();
            for (const mm::Mod &m : store.mods())
                mods.arr.push_back(modJson(m));
            out.set("mods", mods);
            out.set("categories", texts(store.categories()));
            out.set("missing", texts(store.missing()));
        }
        else if (cmd == "profiles")
        {
            Value ps = Value::makeArray();
            for (const mm::Profile &p : store.profiles())
            { // dup-ok: one field a line, as modJson
                Value o = Value::makeObject();
                o.set("name", Value::makeString(p.name));
                o.set("active", Value::makeBool(p.active));
                o.set("enabled", Value::makeNumber(p.enabled));
                o.set("missing", texts(p.missing));
                o.set("updated", Value::makeString(p.updated));
                ps.arr.push_back(o);
            }
            out.set("profiles", ps);
        }
        else if (cmd == "snapshots")
        {
            Value ss = Value::makeArray();
            for (const mm::Snapshot &s : store.snapshots())
            { // dup-ok: one field a line, as modJson
                Value o = Value::makeObject();
                o.set("id", Value::makeString(s.id));
                o.set("time", Value::makeString(s.time));
                o.set("reason", Value::makeString(s.reason));
                o.set("enabled", Value::makeNumber(s.enabled));
                o.set("active", s.active.empty() ? Value{} : Value::makeString(s.active));
                ss.arr.push_back(o);
            }
            out.set("snapshots", ss);
        }
        else if (cmd == "categories")
            out.set("categories", texts(store.categories()));
        else if (cmd == "missing")
            out.set("missing", texts(store.missing()));
        else
            out.set("document", store.document());
    }
    else if (cmd == "new")
        r = store.profileNew(arg0, hasFlag(a, "--empty"), hasFlag(a, "--activate"));
    else if (cmd == "save")
        r = store.profileSave(arg0);
    else if (cmd == "switch")
        r = store.profileSwitch(arg0, hasFlag(a, "--dry-run"));
    else if (cmd == "rename")
        r = store.profileRename(arg0, arg1);
    else if (cmd == "delete")
        r = store.profileDelete(arg0);
    else if (cmd == "set")
    {
        mm::Edit e;
        if (const std::string *v = option(a, "--name"))
            e.name = *v;
        if (const std::string *v = option(a, "--category"))
            e.category = *v;
        if (const std::string *v = option(a, "--note"))
            e.note = *v;
        if (const std::string *v = option(a, "--tags"))
            e.tags = gtasa::modmgr::meta::splitCommas(*v);
        if (const std::string *v = option(a, "--order"))
            e.order = std::stoi(*v);
        r = store.setMeta(arg0, e);
    }
    else if (cmd == "take")
        r = store.snapshotTake(arg0);
    else if (cmd == "restore")
        r = store.snapshotRestore(arg0, hasFlag(a, "--with-meta"), hasFlag(a, "--dry-run"));
    else if (cmd == "export")
        r = store.exportTo(sa_util::pathOf(arg0));
    else if (cmd == "import")
        r = store.importFrom(sa_util::pathOf(arg0), hasFlag(a, "--dry-run"));
    else
    {
        std::fprintf(stderr, "unknown command %s\n", cmd.c_str());
        return 2;
    }
    if (isResult)
    {
        if (!r.ok)
        {
            std::fprintf(stderr, "error %s: %s\n", r.code.c_str(), r.message.c_str());
            return 1;
        }
        out = resultDoc(r);
    }
    std::fputs(touch::json::write(out).c_str(), stdout);
    return 0;
}
