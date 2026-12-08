#!/usr/bin/env python3
"""Mod profiles: the player's own names, categories, tags, notes and load order of the mods, named profiles (sets of mods
that are on, with their load order) and snapshots, all in one file beside the mods folder. Standard library only.

The mod folders are never renamed, moved or created. A profile only flips the switches the game already honours
(modmanager.ini [enabled] / [priority], read by src/game/sa_mods.cpp), the same file `mods.py enable / disable / earlier /
later` and the in-game manager (F6) write. Run through tools/mods.py (`profile`, `meta`, `snapshot`, `export`, `import`);
docs/MOD_PROFILES.md has the format and the commands.

Files, next to the mods folder (for the default mods folder: the SA data folder, tools/backup.py data_dir):
    mods_meta.json        {"version": 1, "mods": {...}, "categories": [...], "profiles": [...], "active": ...}
    mods_snapshots/*.json the enabled set + load order (and a copy of mods_meta.json) before every profile switch, import
                          and restore; the newest 20 are kept
SA_MODS_META=<file> puts mods_meta.json (and mods_snapshots/ beside it) somewhere else.
"""
import datetime
import json
import os
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import toolchain as tc  # noqa: E402
import mods  # noqa: E402  (mods_root, read_state, write_state, mod_ini, truthy, find_mod, INBOX)

VERSION = 1
META_FILE = "mods_meta.json"
SNAP_DIR = "mods_snapshots"
KEEP_SNAPSHOTS = 20
EXPORT_FORMAT = "sa-mods-meta-export"
MAX_IMPORT = 8 << 20  # an export is a few KB; a bigger file is not one
SEED = os.path.join(os.path.dirname(os.path.abspath(__file__)), "mod_index_seed.json")

# The fixed categories, in display order. The mod index (tools/mod_index_seed.json) uses finer names; SEED_CATEGORY maps them.
CATEGORIES = ["cars", "peds/skins", "weapons", "scripts/cleo", "textures/hd", "audio", "maps", "misc"]
INDEX_CATEGORIES = (("cars", ("vehicle", "aircraft", "bike")), ("peds/skins", ("ped/skin", "player model")),
                    ("weapons", ("weapon",)), ("scripts/cleo", ("script (CLEO/.cs)",)),
                    ("textures/hd", ("timecycle/weather", "HUD/UI")), ("audio", ("sound",)), ("maps", ("map/interior",)),
                    ("misc", ("animation", "tool/misc", "junk")))
SEED_CATEGORY = {old: new for new, olds in INDEX_CATEGORIES for old in olds}


def now():
    return datetime.datetime.now().astimezone()


def stamp(t=None):
    return (t or now()).isoformat(timespec="seconds")


# ---- files ----------------------------------------------------------------------------------------------------------

def meta_path(root=None):
    if os.environ.get("SA_MODS_META"):
        return os.path.abspath(os.environ["SA_MODS_META"])
    return os.path.join(os.path.dirname(os.path.abspath(root or mods.mods_root())), META_FILE)


def snap_dir(root=None):
    return os.path.join(os.path.dirname(meta_path(root)), SNAP_DIR)


def write_json_atomic(path, obj):
    """`obj` as indented JSON in `path`: a temp file in the same folder, flushed, then renamed over it (a crash leaves the old
    file or the new one, never half of one)."""
    folder = os.path.dirname(os.path.abspath(path))
    os.makedirs(folder, exist_ok=True)
    fd, tmp = tempfile.mkstemp(prefix="." + os.path.basename(path) + ".", suffix=".tmp", dir=folder)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(obj, f, indent=1, ensure_ascii=False, sort_keys=False)
            f.write("\n")
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, path)
    except BaseException:
        try:
            os.remove(tmp)
        except OSError:
            pass
        raise


def empty_meta():
    return {"version": VERSION, "mods": {}, "categories": [], "profiles": [], "active": None}


def normalize(meta):
    """Known keys get their types back (a hand-edited file may hold anything); unknown keys stay as they are."""
    if not isinstance(meta.get("mods"), dict):
        meta["mods"] = {}
    for k in list(meta["mods"]):
        if not isinstance(meta["mods"][k], dict):
            del meta["mods"][k]
    if not isinstance(meta.get("categories"), list):
        meta["categories"] = []
    meta["categories"] = [c for c in meta["categories"] if isinstance(c, str) and c.strip()]
    if not isinstance(meta.get("profiles"), list):
        meta["profiles"] = []
    profiles = []
    for p in meta["profiles"]:
        if isinstance(p, dict) and isinstance(p.get("name"), str) and p["name"].strip():
            for key in ("enabled", "order"):
                p[key] = [x for x in p.get(key, []) if isinstance(x, str)] if isinstance(p.get(key), list) else []
            profiles.append(p)
    meta["profiles"] = profiles
    if not isinstance(meta.get("active"), str) or not find_profile(meta, meta["active"]):
        meta["active"] = None
    return meta


def load_meta(root=None, warn=True):
    """mods_meta.json, or an empty one when there is none. A file that does not parse is moved aside
    (mods_meta.json.corrupt-<time>) and an empty one is used: never a crash, never a silent overwrite of the bad copy."""
    path = meta_path(root)
    try:
        with open(path, encoding="utf-8") as f:
            meta = json.load(f)
        if not isinstance(meta, dict):
            raise ValueError("not a JSON object")
    except FileNotFoundError:
        return empty_meta()
    except (OSError, ValueError, UnicodeDecodeError) as e:
        aside = path + ".corrupt-" + now().strftime("%Y%m%d-%H%M%S")
        try:
            os.replace(path, aside)
        except OSError:
            aside = None
        if warn:
            print("[mods] %s could not be read (%s); %s, starting with an empty one" %
                  (path, e, "kept as " + aside if aside else "left in place"), file=sys.stderr)
        return empty_meta()
    v = meta.get("version", 1)
    if not isinstance(v, int) or v > VERSION:
        tc.fail("%s is version %r, newer than this tool (%d): update the tools, it is not changed" % (path, v, VERSION),
                "meta_version")
    meta["version"] = VERSION
    return normalize(meta)


def save_meta(meta, root=None):
    meta["version"] = VERSION
    write_json_atomic(meta_path(root), meta)


# ---- the mods folder as the game sees it ----------------------------------------------------------------------------

def mod_folders(root):
    """The mod folders in the mods root, by name (as tools/mods.py listing counts them)."""
    try:
        names = sorted(os.listdir(root), key=str.lower)
    except OSError:
        return []
    return [n for n in names if not n.startswith(".") and n != mods.INBOX and os.path.isdir(os.path.join(root, n))]


def live_state(root):
    """{folder: {"enabled": bool, "priority": int}} as the game reads it: modmanager.ini first, then the mod's mod.ini,
    then on / 50 (src/game/sa_mods.cpp; mods.ini order= and modloader.ini priorities are not looked at)."""
    st = mods.read_state(root)
    on = {k.lower(): mods.truthy(v) for k, v in st["enabled"]}
    prio = {k.lower(): v for k, v in st["priority"]}
    out = {}
    for n in mod_folders(root):
        ini = mods.mod_ini(os.path.join(root, n))
        enabled = on.get(n.lower(), ini.get("enabled", "1").strip().lower() not in ("0", "false", "no", "off"))
        try:
            p = int(prio.get(n.lower(), ini.get("priority", 50)))
        except ValueError:
            p = 50
        out[n] = {"enabled": enabled, "priority": p}
    return out


def load_order(state):
    """Folders in the order the game applies them (lower priority first, same priority by name): the last one wins."""
    return sorted(state, key=lambda n: (state[n]["priority"], n.lower()))


def spread_priorities(n):
    """n distinct priorities in 1..100, rising (one mod: 50). Over 100 mods some share one; the game then goes by name."""
    if n <= 1:
        return [50] * n
    return [1 + (i * 99) // (n - 1) for i in range(n)]


def on_disk(names, folders):
    """(the names that are mod folders, spelled as on disk; the ones that are not), case-insensitive, first wins."""
    by_lower = {f.lower(): f for f in folders}
    found, missing, seen = [], [], set()
    for n in names:
        f = by_lower.get(n.lower())
        if f is None:
            missing.append(n)
        elif f.lower() not in seen:
            seen.add(f.lower())
            found.append(f)
    return found, missing


def set_kv(pairs, name, value):
    for kv in pairs:
        if kv[0].lower() == name.lower():
            kv[1] = value
            return
    pairs.append([name, value])


def set_switches(root, state, on_set, new_prio, dry_run):
    """modmanager.ini with each folder of `state` on when its lower-case name is in `on_set`, and the `new_prio` priorities
    ({folder: n}); [allow] (the per-mod permissions) and lines of other names stay. Returns the changes
    [{folder, enabled: [old, new], priority: [old, new]}]; nothing is written with dry_run."""
    changes = []
    for f in state:
        want_on, want_p = f.lower() in on_set, new_prio.get(f, state[f]["priority"])
        if want_on != state[f]["enabled"] or want_p != state[f]["priority"]:
            changes.append({"folder": f, "enabled": [state[f]["enabled"], want_on], "priority": [state[f]["priority"], want_p]})
    if not dry_run:
        st = mods.read_state(root)
        for f in state:
            set_kv(st["enabled"], f, "1" if f.lower() in on_set else "0")
        for f, p in new_prio.items():
            set_kv(st["priority"], f, str(p))
        mods.write_state(root, st)
    return changes


def apply(root, enabled, order, dry_run=False):
    """Every mod folder on when it is in `enabled`, off when not; with an `order`, the priorities rewritten so that the
    folders in `order` load in that order after the ones it leaves out (those keep their order). Only modmanager.ini changes.
    Returns (changes, missing): [{folder, enabled: [old, new], priority: [old, new]}], names that are not folders."""
    state = live_state(root)
    folders = list(state)
    on, missing_on = on_disk(enabled, folders)
    ordered, missing_order = on_disk(order, folders)
    new_prio = {}
    if ordered:
        listed = {f.lower() for f in ordered}
        full = [f for f in load_order(state) if f.lower() not in listed] + ordered
        if full != load_order(state):  # already in that order: the priorities stay as they are
            new_prio = dict(zip(full, spread_priorities(len(full))))
    changes = set_switches(root, state, {f.lower() for f in on}, new_prio, dry_run)
    missing = sorted(set(missing_on + missing_order), key=str.lower)
    return changes, missing


def sync_order(meta, root):
    """A mod's `order` is the priority the tools last wrote for it: after a switch / restore rewrote the priorities, the
    mods that have one get the new value (the ones without stay without)."""
    state = live_state(root)
    for folder, entry in meta["mods"].items():
        if "order" in entry and folder in state:
            entry["order"] = state[folder]["priority"]


def current_profile_data(root):
    state = live_state(root)
    order = load_order(state)
    return {"enabled": [f for f in order if state[f]["enabled"]], "order": order}


# ---- names and categories -------------------------------------------------------------------------------------------

_seed = None


def index_seed():
    """tools/mod_index_seed.json (folder name -> display, category, ...), {} without it."""
    global _seed
    if _seed is None:
        try:
            with open(SEED, encoding="utf-8") as f:
                _seed = json.load(f)
            if not isinstance(_seed, dict):
                _seed = {}
        except (OSError, ValueError):
            _seed = {}
    return _seed


def seed_entry(folder):
    s = index_seed()
    if folder in s:
        return s[folder]
    low = folder.lower()
    return next((v for k, v in s.items() if k.lower() == low), None)


def categories(meta):
    return CATEGORIES + [c for c in meta["categories"] if c not in CATEGORIES]


def describe_mod(root, folder, meta, state=None):
    """One mod as the UI shows it: the player's values first, then mod.ini, then the mod index, then the folder name."""
    m = meta["mods"].get(folder) or {}
    ini = mods.mod_ini(os.path.join(root, folder))
    se = seed_entry(folder) or {}
    # mod.ini name=: the player's own when `edited=` names it (the Mod Bay, sa_modmgr_meta.h saveMeta), else the author's or
    # the installer's (a pack part's name, e.g. "Other shit"): that one comes after the cleaned name in the mod index
    ini_name = ini.get("name", "").strip().strip('"')
    edited = "name" in [e.strip().lower() for e in ini.get("edited", "").split(",")]
    index_name = se.get("display", "") if isinstance(se.get("display", ""), str) else ""
    name, source = m.get("display_name"), "meta"
    if not isinstance(name, str) or not name.strip():
        name, source = next(((v, s) for v, s in ((ini_name if edited else "", "mod.ini"), (index_name, "index"),
                                                  (ini_name, "mod.ini"), (folder, "folder")) if v.strip()), (folder, "folder"))
    cat, csource = m.get("category"), "meta"
    if not isinstance(cat, str) or not cat.strip():
        cat, csource = SEED_CATEGORY.get(se.get("category", ""), ""), "index"
        if not cat:
            cat, csource = "misc", "default"
    tags = [t for t in m.get("tags", []) if isinstance(t, str)] if isinstance(m.get("tags"), list) else []
    order = m.get("order") if isinstance(m.get("order"), int) and not isinstance(m.get("order"), bool) else None
    st = (state or live_state(root)).get(folder, {"enabled": False, "priority": 50})
    return {"folder": folder, "display_name": name.strip(), "display_source": source, "category": cat,
            "category_source": csource, "tags": tags, "note": m.get("note", "") if isinstance(m.get("note"), str) else "",
            "order": order, "enabled": st["enabled"], "priority": st["priority"], "indexed": bool(se),
            "status": se.get("status", "") if isinstance(se.get("status", ""), str) else ""}


def find_profile(meta, name):
    if not isinstance(name, str):
        return None
    return next((p for p in meta["profiles"] if p["name"] == name), None) or \
        next((p for p in meta["profiles"] if p["name"].lower() == name.lower()), None)


def need_profile(meta, name):
    p = find_profile(meta, name)
    if p is None:
        tc.fail("no profile called %s (profiles: %s)" % (name, ", ".join(x["name"] for x in meta["profiles"]) or "none"),
                "no_profile")
    return p


def clean_profile_name(name):
    name = (name or "").strip()
    if not name or len(name) > 80 or any(ord(c) < 32 for c in name):
        tc.fail("a profile name is 1 to 80 characters, no control characters", "bad_name")
    return name


# ---- snapshots ------------------------------------------------------------------------------------------------------

def take_snapshot(root, meta, reason):
    """The current enabled set + load order (+ mods_meta.json) into mods_snapshots/<time>.json; the newest 20 stay."""
    t = now()
    folder = snap_dir(root)
    os.makedirs(folder, exist_ok=True)
    sid = t.strftime("%Y%m%d-%H%M%S-%f")
    state = live_state(root)
    snap = {"version": VERSION, "id": sid, "time": stamp(t), "reason": reason, "root": os.path.abspath(root),
            "active": meta.get("active"), "enabled": [f for f in load_order(state) if state[f]["enabled"]],
            "order": load_order(state), "priority": {f: state[f]["priority"] for f in state}, "meta": meta}
    write_json_atomic(os.path.join(folder, sid + ".json"), snap)
    prune_snapshots(root)
    return sid


def snapshot_files(root):
    try:
        return sorted(n for n in os.listdir(snap_dir(root)) if n.endswith(".json") and not n.startswith("."))
    except OSError:
        return []


def prune_snapshots(root, keep=KEEP_SNAPSHOTS):
    for n in snapshot_files(root)[:-keep] if keep else []:
        try:
            os.remove(os.path.join(snap_dir(root), n))
        except OSError:
            pass


def read_snapshot(root, sid):
    path = os.path.join(snap_dir(root), os.path.basename(sid) + ("" if sid.endswith(".json") else ".json"))
    try:
        with open(path, encoding="utf-8") as f:
            snap = json.load(f)
        if not isinstance(snap, dict) or not isinstance(snap.get("enabled"), list):
            raise ValueError("not a snapshot")
        return snap
    except FileNotFoundError:
        tc.fail("no snapshot %s in %s" % (sid, snap_dir(root)), "no_snapshot")
    except (OSError, ValueError) as e:
        tc.fail("snapshot %s cannot be read: %s" % (sid, e), "bad_snapshot")


def apply_snapshot(root, snap, dry_run):
    """Back to the snapshot's switches and priorities (folders that are gone are reported, not created)."""
    prio = snap.get("priority") if isinstance(snap.get("priority"), dict) else {}
    enabled = [f for f in snap["enabled"] if isinstance(f, str)]
    state = live_state(root)
    by_lower = {f.lower(): f for f in state}
    want_p = {}
    for name, p in prio.items():
        f = by_lower.get(name.lower())
        if f and isinstance(p, int) and not isinstance(p, bool):
            want_p[f] = p
    gone = sorted({n for n in list(prio) + enabled if n.lower() not in by_lower}, key=str.lower)
    changes = set_switches(root, state, {f.lower() for f in enabled}, want_p, dry_run)
    return changes, gone


# ---- export / import ------------------------------------------------------------------------------------------------

def export_doc(meta):
    return {"format": EXPORT_FORMAT, "version": VERSION, "exported": stamp(), "meta": meta}


def read_export(path):
    """The meta in an export (.json, or a .zip holding mods_meta.json). Only that one member of a zip is read."""
    if not os.path.isfile(path):
        tc.fail("not found: " + path, "not_found")
    try:
        if zipfile.is_zipfile(path):
            with zipfile.ZipFile(path) as z:
                info = next((i for i in z.infolist() if i.filename == META_FILE), None)
                if info is None:
                    tc.fail("%s holds no %s" % (os.path.basename(path), META_FILE), "bad_export")
                if info.file_size > MAX_IMPORT:
                    tc.fail("%s in the zip is too big for an export" % META_FILE, "bad_export")
                text = z.read(info).decode("utf-8")
        else:
            if os.path.getsize(path) > MAX_IMPORT:
                tc.fail("%s is too big for an export" % os.path.basename(path), "bad_export")
            with open(path, encoding="utf-8") as f:
                text = f.read()
        doc = json.loads(text)
    except (OSError, ValueError, UnicodeDecodeError, zipfile.BadZipFile) as e:
        tc.fail("%s cannot be read: %s" % (os.path.basename(path), e), "bad_export")
    if isinstance(doc, dict) and doc.get("format") == EXPORT_FORMAT and isinstance(doc.get("meta"), dict):
        doc = doc["meta"]
    if not isinstance(doc, dict) or not ("mods" in doc or "profiles" in doc):
        tc.fail("%s is not a mods_meta export" % os.path.basename(path), "bad_export")
    v = doc.get("version", 1)
    if not isinstance(v, int) or v > VERSION:
        tc.fail("the export is version %r, newer than this tool (%d)" % (v, VERSION), "meta_version")
    return normalize(doc)


def merge(meta, other):
    """`other` merged into `meta`: per mod the imported fields win, categories are joined, a profile of the same name is
    replaced. The active profile and the switches do not change. Returns what changed."""
    mods_changed, profiles_added, profiles_replaced = [], [], []
    for folder, entry in other["mods"].items():
        cur = meta["mods"].setdefault(folder, {})
        before = dict(cur)
        cur.update(entry)
        if cur != before:
            mods_changed.append(folder)
    for c in other["categories"]:
        if c not in meta["categories"] and c not in CATEGORIES:
            meta["categories"].append(c)
    for p in other["profiles"]:
        old = find_profile(meta, p["name"])
        if old is None:
            meta["profiles"].append(p)
            profiles_added.append(p["name"])
        elif old != p:
            meta["profiles"][meta["profiles"].index(old)] = p
            profiles_replaced.append(p["name"])
    return {"mods": mods_changed, "profiles_added": profiles_added, "profiles_replaced": profiles_replaced}


def missing_folders(root, meta):
    folders = {f.lower() for f in mod_folders(root)}
    names = set(meta["mods"])
    for p in meta["profiles"]:
        names |= set(p["enabled"]) | set(p["order"])
    return sorted((n for n in names if n.lower() not in folders), key=str.lower)


# ---- commands (each returns the result document; mods.py prints it) ------------------------------------------------

def _root():
    root = mods.mods_root()
    if not os.path.isdir(root):
        tc.fail("the mods folder %s does not exist" % root, "no_root")
    return root


def _profile_summary(root, p, meta):
    found, missing = on_disk(p["enabled"], mod_folders(root))
    return {"name": p["name"], "active": p["name"] == meta.get("active"), "enabled": len(found), "missing": missing,
            "updated": p.get("updated", "")}


def cmd_profile(a):
    root = _root()
    meta = load_meta(root)
    verb = a.profile_cmd
    if verb == "list":
        out = [_profile_summary(root, p, meta) for p in meta["profiles"]]
        text = ["%s %-30s %d on%s" % ("*" if p["active"] else " ", p["name"], p["enabled"],
                                      (", %d missing" % len(p["missing"])) if p["missing"] else "") for p in out]
        return {"command": "profile list", "active": meta.get("active"), "profiles": out}, text or ["[mods] no profiles"]
    if verb == "show":
        p = need_profile(meta, a.name)
        state = live_state(root)
        found, missing = on_disk(p["enabled"], list(state))
        order, missing_order = on_disk(p["order"], list(state))
        on = {f.lower() for f in found}
        listed = order or load_order(state)
        rows = [{"folder": f, "display_name": describe_mod(root, f, meta, state)["display_name"], "enabled": f.lower() in on}
                for f in listed]
        rows += [{"folder": f, "display_name": describe_mod(root, f, meta, state)["display_name"], "enabled": True}
                 for f in found if f not in listed]
        doc = dict(p)
        doc.update({"command": "profile show", "active": p["name"] == meta.get("active"), "mods": rows,
                    "missing": sorted(set(missing + missing_order), key=str.lower)})
        text = ["%s %s" % ("on " if r["enabled"] else "off", r["display_name"]) for r in rows]
        text += ["missing %s" % m for m in doc["missing"]]
        return doc, text
    if verb in ("new", "save"):
        name = clean_profile_name(a.name if a.name else meta.get("active") or "")
        p = find_profile(meta, name)
        if verb == "new" and p is not None:
            tc.fail("there is already a profile called %s (save overwrites it)" % p["name"], "profile_exists")
        data = {"enabled": [], "order": []} if getattr(a, "empty", False) else current_profile_data(root)
        if p is None:
            p = {"name": name, "created": stamp()}
            meta["profiles"].append(p)
        p.update(data)
        p["updated"] = stamp()
        if verb == "save" or getattr(a, "activate", False):
            meta["active"] = p["name"]
        save_meta(meta, root)
        msg = "Profile %s %s: %d mods on" % (p["name"], "saved" if verb == "save" else "made", len(p["enabled"]))
        return {"command": "profile " + verb, "profile": p, "message": msg}, ["[mods] " + msg]
    if verb == "switch":
        p = need_profile(meta, a.name)
        sid = None if a.dry_run else take_snapshot(root, meta, "before switching to profile " + p["name"])
        changes, missing = apply(root, p["enabled"], p["order"], dry_run=a.dry_run)
        if not a.dry_run:
            meta["active"] = p["name"]
            sync_order(meta, root)
            save_meta(meta, root)
        msg = "%s profile %s: %d change%s%s" % ("Would switch to" if a.dry_run else "Switched to", p["name"], len(changes),
                                                "" if len(changes) == 1 else "s",
                                                ", applies at the next start" if not a.dry_run else "")
        text = ["%-40s %s -> %s, priority %d -> %d" % (c["folder"], "on" if c["enabled"][0] else "off",
                                                       "on" if c["enabled"][1] else "off", c["priority"][0], c["priority"][1])
                for c in changes] + ["missing %s (not created)" % m for m in missing] + ["[mods] " + msg]
        return {"command": "profile switch", "profile": p["name"], "dry_run": a.dry_run, "snapshot": sid,
                "changes": changes, "missing": missing, "message": msg}, text
    if verb == "delete":
        p = need_profile(meta, a.name)
        meta["profiles"].remove(p)
        if meta.get("active") == p["name"]:
            meta["active"] = None
        save_meta(meta, root)
        msg = "Profile %s deleted (the mods are not changed)" % p["name"]
        return {"command": "profile delete", "profile": p["name"], "message": msg}, ["[mods] " + msg]
    if verb == "rename":
        p = need_profile(meta, a.name)
        new = clean_profile_name(a.new_name)
        other = find_profile(meta, new)
        if other is not None and other is not p:
            tc.fail("there is already a profile called %s" % other["name"], "profile_exists")
        old = p["name"]
        p["name"] = new
        p["updated"] = stamp()
        if meta.get("active") == old:
            meta["active"] = new
        save_meta(meta, root)
        msg = "Profile %s is now %s" % (old, new)
        return {"command": "profile rename", "from": old, "to": new, "message": msg}, ["[mods] " + msg]
    raise AssertionError(verb)


def cmd_meta(a):
    root = _root()
    meta = load_meta(root)
    verb = a.meta_cmd
    if verb == "categories":
        cats = categories(meta)
        return {"command": "meta categories", "categories": cats, "default": CATEGORIES}, cats
    if verb == "list":
        state = live_state(root)
        rows = [describe_mod(root, f, meta, state) for f in load_order(state)]
        if a.category:
            rows = [r for r in rows if r["category"].lower() == a.category.lower()]
        if a.tag:
            rows = [r for r in rows if a.tag.lower() in (t.lower() for t in r["tags"])]
        text = ["%-3s %-12s %s%s" % ("on" if r["enabled"] else "off", r["category"], r["display_name"],
                                     "" if r["display_name"] == r["folder"] else "  [" + r["folder"] + "]") for r in rows]
        return {"command": "meta list", "root": root, "meta_file": meta_path(root), "active": meta.get("active"),
                "categories": categories(meta), "mods": rows, "missing": missing_folders(root, meta)}, text
    _, path = mods.find_mod(a.folder)
    folder = os.path.basename(path)
    if verb == "show":
        row = describe_mod(root, folder, meta)
        row["command"] = "meta show"
        return row, ["%s: %s" % (k, row[k]) for k in ("folder", "display_name", "display_source", "category",
                                                     "category_source", "tags", "note", "order", "enabled", "priority")]
    # set
    entry = meta["mods"].setdefault(folder, {})
    if a.name is not None:
        if a.name.strip():
            entry["display_name"] = a.name.strip()[:120]
        else:
            entry.pop("display_name", None)
    if a.category is not None:
        c = a.category.strip()
        if c:
            known = next((k for k in categories(meta) if k.lower() == c.lower()), None)
            if known is None:
                meta["categories"].append(c)
                known = c
            entry["category"] = known
        else:
            entry.pop("category", None)
    tags = [t for t in entry.get("tags", []) if isinstance(t, str)] if isinstance(entry.get("tags"), list) else []
    if a.clear_tags:
        tags = []
    for t in a.tag or []:
        t = t.strip()
        if t and t.lower() not in (x.lower() for x in tags):
            tags.append(t)
    for t in a.untag or []:
        tags = [x for x in tags if x.lower() != t.strip().lower()]
    if tags:
        entry["tags"] = tags
    else:
        entry.pop("tags", None)
    if a.note is not None:
        if a.note.strip():
            entry["note"] = a.note.strip()
        else:
            entry.pop("note", None)
    if a.order is not None:
        if a.order == 0:
            entry.pop("order", None)
        elif not 1 <= a.order <= 100:
            tc.fail("--order is the load-order priority, 1 to 100 (higher loads later and wins); 0 clears it", "bad_order")
        else:
            entry["order"] = a.order
            st = mods.read_state(root)
            set_kv(st["priority"], folder, str(a.order))
            mods.write_state(root, st)
    if not entry:
        del meta["mods"][folder]
    save_meta(meta, root)
    row = describe_mod(root, folder, meta)
    row["command"] = "meta set"
    row["message"] = "Saved %s (%s)" % (row["display_name"], folder)
    return row, ["[mods] " + row["message"]]


def cmd_snapshot(a):
    root = _root()
    verb = a.snapshot_cmd
    if verb == "list":
        rows = []
        for n in snapshot_files(root):
            try:
                with open(os.path.join(snap_dir(root), n), encoding="utf-8") as f:
                    s = json.load(f)
                rows.append({"id": n[:-5], "time": s.get("time", ""), "reason": s.get("reason", ""),
                             "enabled": len(s.get("enabled", [])), "active": s.get("active")})
            except (OSError, ValueError, AttributeError):
                rows.append({"id": n[:-5], "time": "", "reason": "unreadable", "enabled": 0, "active": None})
        text = ["%s  %3d on  %s" % (r["id"], r["enabled"], r["reason"]) for r in rows]
        return {"command": "snapshot list", "dir": snap_dir(root), "snapshots": rows}, text or ["[mods] no snapshots"]
    meta = load_meta(root)
    if verb == "take":
        sid = take_snapshot(root, meta, a.reason or "by hand")
        return {"command": "snapshot take", "snapshot": sid, "message": "Snapshot " + sid}, ["[mods] snapshot " + sid]
    # restore
    snap = read_snapshot(root, a.id)
    sid = None if a.dry_run else take_snapshot(root, meta, "before restoring snapshot " + snap.get("id", a.id))
    changes, gone = apply_snapshot(root, snap, a.dry_run)
    if not a.dry_run:
        restored = normalize(json.loads(json.dumps(snap["meta"]))) if a.with_meta and isinstance(snap.get("meta"), dict) \
            else meta
        sync_order(restored, root)
        save_meta(restored, root)
    msg = "%s snapshot %s: %d change%s" % ("Would restore" if a.dry_run else "Restored", snap.get("id", a.id), len(changes),
                                           "" if len(changes) == 1 else "s")
    text = ["%-40s %s -> %s, priority %d -> %d" % (c["folder"], "on" if c["enabled"][0] else "off",
                                                   "on" if c["enabled"][1] else "off", c["priority"][0], c["priority"][1])
            for c in changes] + ["missing %s (not created)" % m for m in gone] + ["[mods] " + msg]
    return {"command": "snapshot restore", "restored": snap.get("id", a.id), "snapshot": sid, "dry_run": a.dry_run,
            "with_meta": bool(a.with_meta), "changes": changes, "missing": gone, "message": msg}, text


def cmd_export(a):
    root = _root()
    meta = load_meta(root)
    path = os.path.abspath(a.file)
    doc = export_doc(meta)
    if path.lower().endswith(".zip"):
        folder = os.path.dirname(path)
        os.makedirs(folder, exist_ok=True)
        fd, tmp = tempfile.mkstemp(prefix=".export.", suffix=".zip", dir=folder)
        os.close(fd)
        try:
            with zipfile.ZipFile(tmp, "w", zipfile.ZIP_DEFLATED) as z:
                z.writestr(META_FILE, json.dumps(doc, indent=1, ensure_ascii=False) + "\n")
            os.replace(tmp, path)
        except BaseException:
            os.remove(tmp)
            raise
    else:
        write_json_atomic(path, doc)
    msg = "Exported %d mod entries and %d profiles to %s (no mod files)" % (len(meta["mods"]), len(meta["profiles"]), path)
    return {"command": "export", "file": path, "mods": len(meta["mods"]), "profiles": len(meta["profiles"]),
            "message": msg}, ["[mods] " + msg]


def cmd_import(a):
    root = _root()
    other = read_export(os.path.abspath(a.file))
    meta = load_meta(root)
    sid = None if a.dry_run else take_snapshot(root, meta, "before importing " + os.path.basename(a.file))
    merged = json.loads(json.dumps(meta))
    changed = merge(merged, other)
    missing = missing_folders(root, other)
    if not a.dry_run:
        save_meta(merged, root)
    msg = "%s %d mod entries, %d new and %d replaced profiles%s" % (
        "Would import" if a.dry_run else "Imported", len(changed["mods"]), len(changed["profiles_added"]),
        len(changed["profiles_replaced"]), (", %d folders not in the mods folder (not created)" % len(missing)) if missing else "")
    doc = {"command": "import", "file": os.path.abspath(a.file), "dry_run": a.dry_run, "snapshot": sid, "missing": missing,
           "message": msg}
    doc.update(changed)
    return doc, ["missing %s" % m for m in missing] + ["[mods] " + msg]


COMMANDS = {"profile": cmd_profile, "meta": cmd_meta, "snapshot": cmd_snapshot, "export": cmd_export, "import": cmd_import}


def add_parsers(sub, after):
    """The profile / meta / snapshot / export / import commands on tools/mods.py's sub-parsers."""
    p = sub.add_parser("profile", parents=[after], help="named sets of mods that are on, with their load order")
    ps = p.add_subparsers(dest="profile_cmd", required=True)
    ps.add_parser("list", parents=[after])
    ps.add_parser("show", parents=[after]).add_argument("name")
    n = ps.add_parser("new", parents=[after], help="a profile of the mods that are on now (--empty: none)")
    n.add_argument("name")
    n.add_argument("--empty", action="store_true")
    n.add_argument("--activate", action="store_true", help="mark it the active profile (nothing is switched)")
    ps.add_parser("save", parents=[after], help="the mods that are on now into the profile (default: the active one)") \
        .add_argument("name", nargs="?")
    s = ps.add_parser("switch", parents=[after], help="turn the profile's mods on, the rest off (snapshot first)")
    s.add_argument("name")
    s.add_argument("--dry-run", action="store_true")
    ps.add_parser("delete", parents=[after]).add_argument("name")
    r = ps.add_parser("rename", parents=[after])
    r.add_argument("name")
    r.add_argument("new_name")

    m = sub.add_parser("meta", parents=[after], help="display names, categories, tags, notes, load order")
    ms = m.add_subparsers(dest="meta_cmd", required=True)
    ml = ms.add_parser("list", parents=[after])
    ml.add_argument("--category")
    ml.add_argument("--tag")
    ms.add_parser("categories", parents=[after])
    ms.add_parser("show", parents=[after]).add_argument("folder")
    st = ms.add_parser("set", parents=[after], help="an empty value clears the field")
    st.add_argument("folder")
    st.add_argument("--name")
    st.add_argument("--category")
    st.add_argument("--tag", action="append", help="add a tag (repeatable)")
    st.add_argument("--untag", action="append", help="remove a tag (repeatable)")
    st.add_argument("--clear-tags", action="store_true")
    st.add_argument("--note")
    st.add_argument("--order", type=int, help="load-order priority 1..100 (higher loads later and wins), 0 clears")

    sn = sub.add_parser("snapshot", parents=[after], help="the enabled set + load order saved before each switch")
    sns = sn.add_subparsers(dest="snapshot_cmd", required=True)
    sns.add_parser("list", parents=[after])
    sns.add_parser("take", parents=[after]).add_argument("--reason")
    rs = sns.add_parser("restore", parents=[after])
    rs.add_argument("id")
    rs.add_argument("--dry-run", action="store_true")
    rs.add_argument("--with-meta", action="store_true", help="also put back the names, categories and profiles")

    sub.add_parser("export", parents=[after], help="mods_meta.json (names, profiles) to a .json or .zip; no mod files") \
        .add_argument("file")
    im = sub.add_parser("import", parents=[after], help="merge an export (snapshot first); folders are never created")
    im.add_argument("file")
    im.add_argument("--dry-run", action="store_true")


def run(a):
    doc, text = COMMANDS[a.cmd](a)
    doc = dict(doc)
    doc.setdefault("result", "ok")
    if getattr(a, "json", False):
        print(json.dumps(doc, indent=1, ensure_ascii=False))
    else:
        for line in text:
            print(line)
    tc.event(**doc)
    return doc
