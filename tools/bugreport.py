#!/usr/bin/env python3
"""A zip of the newest crash / freeze report or bug capture, the run log and sa.ini, for a bug report. Standard library
only; nothing is uploaded or sent anywhere: you attach the zip yourself (docs/REPORTING.md).

    python3 tools/bugreport.py                    newest crashes/crash-* or captures/* (whichever is newer)
    python3 tools/bugreport.py --report NAME      that folder (crash-20261122-101500, 20261122-101500, a path)
    python3 tools/bugreport.py --dir FOLDER       the folder holding sa.ini, logs/ and crashes/ (default: the build folder)
    python3 tools/bugreport.py --out FILE.zip     default: <dir>/reports/bugreport-<time>.zip
    python3 tools/bugreport.py --dry-run          list what would go in, write nothing

What goes in: the report folder's crash.txt / log.txt / state.txt / frames.txt and its frame PNGs, the run log it names
(or the newest one), the log before it, sa.ini, the newest camera trace (captures/camtrace-*.csv, SA_CAMTRACE=1),
and a list of the mods' files (names, sizes, SHA-256: never their
contents). Every text is scrubbed: your home folder becomes ~, your user name <user>, the disc image's path <disc image>;
sa.ini loses its iso= line. Never included: the disc image, the executable, memory card / save data, the cache, mod
file contents. The zip stays under 100 MB (--max-mb): frames are dropped first, then the log is cut from the front.
"""
import datetime
import getpass
import hashlib
import os
import re
import sys
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cliargs  # noqa: E402

MAX_MB = 100
TEXT_NAMES = ("crash.txt", "log.txt", "state.txt", "frames.txt")
# never in the zip, whatever a folder holds (disc, programs, saves, caches)
NEVER_EXT = {".iso", ".chd", ".bin", ".img", ".elf", ".exe", ".dll", ".so", ".dylib", ".mcd", ".ps2", ".sav", ".max", ".psu"}
NEVER_DIRS = {"mc0", "mc1", "cache", "saves", "memcard", "achievements"}  # achievements: the RetroAchievements token store and settings (src/core/achievements/store.h)
MOD_LIST_MAX = 20000


# ---- scrubbing ---------------------------------------------------------------------------------------------------
def home_dirs(home=None, user=None):
    """The spellings of the home folder that may appear in a log."""
    home = home if home is not None else os.path.expanduser("~")
    out = set()
    if home and home not in ("~", "/"):
        out.add(home.rstrip("/\\"))
        out.add(os.path.realpath(home).rstrip("/\\"))
        out.add(home.replace("\\", "/").rstrip("/"))
    return sorted((h for h in out if len(h) > 1), key=len, reverse=True)


_USER_PATHS = [
    re.compile(r"/Users/[^/\s\"']+"),          # macOS
    re.compile(r"/home/[^/\s\"']+"),           # Linux
    re.compile(r"[A-Za-z]:[\\/]+Users[\\/]+[^\\/\s\"']+", re.IGNORECASE),  # Windows
]


# The phone rules (the Android device report's, DeviceReport.java; src/debug/scrub.cpp has them too, the C++ bundle a
# phone makes by itself): file locations the app can see, document links, e-mail addresses.
_PHONE_RULES = [
    (re.compile(r"content://\S+"), "content://<file>"),
    (re.compile(r"/storage/[^\s:;,)]+"), "/storage/<file>"),
    (re.compile(r"/sdcard/[^\s:;,)]+"), "/sdcard/<file>"),
    (re.compile(r"/data/(?:user|data)/\d*/?[^\s/]+"), "<app>"),
    (re.compile(r"/data/app/[^\s:;,)]+"), "<apk>"),
]
# takes every word once and then looks for the "@...": a search for the whole address starts again at every letter (36 seconds for a
# line of 200000 letters)
_EMAIL = re.compile(r"[A-Za-z0-9._%+-]+(@[A-Za-z0-9.-]+\.[A-Za-z]{2,})?")


# token=..., "password": "...", passwd=...: the whole field (src/debug/scrub.cpp matchSecretField is the same rule)
_SECRET_FIELD = re.compile(r"(?i)\b(?:token|password|passwd)\b[\"']?\s*[:=]\s*[\"']?[^\s\"',;&]+")


def scrub_text(text, home=None, user=None, iso_paths=()):
    """`text` with the home folder as ~, the user name as <user>, the disc image's path as <disc image>, and the phone's
    file locations, document links and e-mail addresses replaced."""
    user = user if user is not None else _user()
    for iso in sorted((p for p in iso_paths if p), key=len, reverse=True):
        text = text.replace(iso, "<disc image>")
    # any other path to a disc image
    text = re.sub(r"(?:\b[A-Za-z]:)?[\\/][^\s\"'=]*?\.(?:iso|ISO|bin|BIN|chd|CHD)\b", "<disc image>", text)
    for h in home_dirs(home, user):
        text = text.replace(h, "~")
    for rx in _USER_PATHS:
        text = rx.sub("~", text)
    if user and len(user) >= 3:
        text = re.sub(r"(?<![A-Za-z0-9])" + re.escape(user) + r"(?![A-Za-z0-9])", "<user>", text)
    for rx, repl in _PHONE_RULES:
        text = rx.sub(repl, text)
    if "@" in text:
        text = _EMAIL.sub(lambda m: "<email>" if m.group(1) else m.group(), text)
    return _SECRET_FIELD.sub("<secret removed>", text)  # defence in depth: nothing logs a token or a password, but if one did, it is gone here


# multiplayer's join codes, addresses and names; new net.* keys too, until named here (src/debug/scrub.cpp privateNetLine)
_NET_LINE = re.compile(r"\s*net\.(?!(?:players|trainer|hurt|map|streets)\s*=)", re.IGNORECASE)


def scrub_ini(text, **kw):
    """sa.ini without the disc image's line and multiplayer's codes, addresses and names, scrubbed."""
    lines = [l for l in text.splitlines() if not re.match(r"\s*iso\s*=", l, re.IGNORECASE) and not _NET_LINE.match(l)]
    return scrub_text("\n".join(lines) + ("\n" if text.endswith("\n") else ""), **kw)


def _user():
    try:
        return getpass.getuser()
    except Exception:  # noqa: BLE001 - no user name: nothing to replace
        return ""


def iso_paths_from(text):
    """iso=<path> values of an ini."""
    return [m.group(1).strip().strip('"') for m in re.finditer(r"(?im)^\s*iso\s*=\s*(.+)$", text)]


def allowed(path):
    """False for anything that must never be in a report (disc, programs, saves, caches)."""
    parts = {p.lower() for p in re.split(r"[\\/]", path)}
    if parts & NEVER_DIRS or any(p.startswith("mc0_") for p in parts):  # mc0_*: free roam's card, a mod script's
        return False
    return os.path.splitext(path)[1].lower() not in NEVER_EXT


# ---- finding things ----------------------------------------------------------------------------------------------
def default_dir():
    """The folder sa.ini (and logs/, crashes/, captures/) is in: the build folder."""
    try:
        import toolchain as tc  # noqa: E402
        return tc.BUILD
    except Exception:  # noqa: BLE001 - outside the repository: the current folder
        return os.getcwd()


def subdirs(path):
    try:
        return sorted(os.path.join(path, d) for d in os.listdir(path) if os.path.isdir(os.path.join(path, d)))
    except OSError:
        return []


def newest_report(base, name=None):
    crashes = [d for d in subdirs(os.path.join(base, "crashes")) if os.path.basename(d).startswith("crash-")]
    captures = subdirs(os.path.join(base, "captures"))
    if name:
        if os.path.isdir(name):
            return os.path.abspath(name)
        for d in crashes + captures:
            if os.path.basename(d) == name:
                return d
        raise SystemExit("[bugreport] no report folder named %s in %s/crashes or captures" % (name, base))
    every = crashes + captures
    return max(every, key=os.path.getmtime) if every else None


def run_logs(base):
    try:
        logs = [os.path.join(base, "logs", f) for f in os.listdir(os.path.join(base, "logs"))
                if f.startswith("game-") and f.endswith(".log")]
    except OSError:
        return []
    return sorted(logs)  # game-<YYYYmmdd-HHMMSS>.log: by name is by start time


def log_of(report, logs):
    """The run log a crash.txt names, else the newest one older than the report."""
    if report:
        crash = os.path.join(report, "crash.txt")
        if os.path.isfile(crash):
            with open(crash, encoding="utf-8", errors="replace") as f:
                m = re.search(r"(?m)^run log: (.+)$", f.read())
            if m and os.path.isfile(m.group(1).strip()):
                return m.group(1).strip()
        # the newest log started before the report (the stamps in the names)
        stamp = re.search(r"(\d{8}-\d{6})", os.path.basename(report))
        if stamp:
            older = [l for l in logs if re.search(r"(\d{8}-\d{6})", os.path.basename(l)) and
                     re.search(r"(\d{8}-\d{6})", os.path.basename(l)).group(1) <= stamp.group(1)]
            return older[-1] if older else None  # that run's log is no longer kept
    return logs[-1] if logs else None


def mods_folder(log_text):
    m = re.search(r"(?m)^  \d+ on, \d+ off; folder (.+)$", log_text or "")
    return m.group(1).strip() if m else None


def mod_inventory(folder, limit=MOD_LIST_MAX):
    """Names, sizes and SHA-256 of a mods folder's files - never their contents."""
    rows = []
    for root, dirs, files in os.walk(folder):
        dirs.sort()
        for f in sorted(files):
            p = os.path.join(root, f)
            try:
                h = hashlib.sha256()
                with open(p, "rb") as fh:
                    for block in iter(lambda: fh.read(1 << 20), b""):
                        h.update(block)
                rows.append("%12d  %s  %s" % (os.path.getsize(p), h.hexdigest(), os.path.relpath(p, folder).replace(os.sep, "/")))
            except OSError as e:
                rows.append("%12s  %-64s  %s (%s)" % ("?", "unreadable", os.path.relpath(p, folder), e.strerror))
            if len(rows) >= limit:
                rows.append("... more files not listed (limit %d)" % limit)
                return rows
    return rows


def read_text(path):
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read()


# ---- the zip -----------------------------------------------------------------------------------------------------
def build(base, report, out, max_bytes, dry_run=False, home=None, user=None, settings="sa.ini", iso_paths=()):
    """Writes the zip (unless dry_run); returns (entries [(name, bytes)], notes). `settings`: the game's settings file in `base`."""
    entries, notes = [], []
    ini_path = os.path.join(base, settings)
    ini = read_text(ini_path) if os.path.isfile(ini_path) else ""
    isos = iso_paths_from(ini) + list(iso_paths)
    kw = {"home": home, "user": user, "iso_paths": isos}
    logs = run_logs(base)
    log = log_of(report, logs)
    texts = []  # (zip name, text): scrubbed before going in
    if report:
        for n in TEXT_NAMES:
            p = os.path.join(report, n)
            if os.path.isfile(p):
                texts.append(("report/" + n, read_text(p)))
    if not log and logs:
        notes.append("the run log of this report is no longer kept (only the newest 5 are)")
    if log:
        texts.append(("logs/" + os.path.basename(log), read_text(log)))
        before = [l for l in logs if l < log]
        if before:
            texts.append(("logs/" + os.path.basename(before[-1]), read_text(before[-1])))
    if ini:
        texts.append((settings, None))
    # the newest camera trace (SA_CAMTRACE=1, docs/REPORTING.md "Camera trace"), when there is one
    cap_dir = os.path.join(base, "captures")
    traces = sorted(f for f in os.listdir(cap_dir) if f.startswith("camtrace-") and f.endswith(".csv")) if os.path.isdir(cap_dir) else []
    if traces:
        texts.append(("camtrace/" + traces[-1], read_text(os.path.join(cap_dir, traces[-1]))))
    folder = mods_folder(read_text(log)[:65536]) if log else None
    if folder and os.path.isdir(folder):
        texts.append(("mods-files.txt", "# the mods folder's files: size, SHA-256, path (no contents)\n" + "\n".join(mod_inventory(folder)) + "\n"))
    elif folder:
        notes.append("mods folder %s not found: no file list" % folder)
    for name, text in texts:
        data = (scrub_ini(ini, **kw) if name == settings else scrub_text(text, **kw)).encode("utf-8")
        entries.append((name, data))
    # frames (binary, not scrubbed: pictures of the game) last, newest first, as long as they fit
    frames = []
    if report:
        frames = sorted((f for f in os.listdir(report) if f.lower().endswith(".png")), reverse=True)
    total = sum(len(d) for _, d in entries)
    if total > max_bytes:  # the logs alone are too big: cut the longest from the front
        name, data = max(entries, key=lambda e: len(e[1]))
        keep = max(0, len(data) - (total - max_bytes) - 4096)
        cut = data[len(data) - keep:]
        entries[entries.index((name, data))] = (name, b"[... %d bytes cut to fit the report ...]\n" % (len(data) - keep) + cut)
        notes.append("%s cut from the front to fit %d MB" % (name, max_bytes >> 20))
        total = sum(len(d) for _, d in entries)
    added = 0
    for f in frames:
        p = os.path.join(report, f)
        size = os.path.getsize(p)
        if total + size > max_bytes:
            notes.append("%d frames left out (size limit %d MB)" % (len(frames) - added, max_bytes >> 20))
            break
        with open(p, "rb") as fh:
            entries.append(("report/" + f, fh.read()))
        total += size
        added += 1
    manifest = ["bug report made %s by tools/bugreport.py (nothing uploaded)" % datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
                "report folder: %s" % (os.path.basename(report) if report else "(none found)"),
                "run log: %s" % (os.path.basename(log) if log else "(none found)"), ""]
    manifest += ["%10d  %s" % (len(d), n) for n, d in entries] + [""] + notes
    entries.insert(0, ("MANIFEST.txt", scrub_text("\n".join(manifest) + "\n", **kw).encode("utf-8")))
    for n, _ in entries:
        assert allowed(n), n
    if not dry_run:
        os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
        with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
            for n, d in entries:
                z.writestr(n, d, compress_type=zipfile.ZIP_STORED if n.endswith(".png") else zipfile.ZIP_DEFLATED)
    return entries, notes


def main(argv=None):
    ap = cliargs.parser(__doc__,
                        ("--dir", "the folder with sa.ini, logs/, crashes/, captures/ (default: the build folder)"),
                        ("--report", "a report folder's name or path (default: the newest)"),
                        ("--out", "the zip to write"),
                        ("--max-mb", {"type": int, "default": MAX_MB}),
                        ("--dry-run", {"action": "store_true"}))
    a = ap.parse_args(argv)
    base = os.path.abspath(a.dir or default_dir())
    report = newest_report(base, a.report)
    out = a.out or os.path.join(base, "reports", "bugreport-" + datetime.datetime.now().strftime("%Y%m%d-%H%M%S") + ".zip")
    entries, notes = build(base, report, out, a.max_mb << 20, a.dry_run)
    for n, d in entries:
        print("  %10d  %s" % (len(d), n))
    for n in notes:
        print("  note: " + n)
    if a.dry_run:
        print("[bugreport] dry run: nothing written")
    else:
        print("[bugreport] %s (%.1f MB): attach it to your bug report. Nothing was uploaded." % (out, os.path.getsize(out) / 1048576.0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
