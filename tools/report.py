#!/usr/bin/env python3
"""The launcher's report: one zip to attach to a bug report - the game's side (tools/bugreport.py: the newest crash /
freeze report or F9 bug capture, its run log and the one before, sa.ini, the mods' file list) and everything around
it: the newest run logs (their header has the settings that differ from the defaults, the environment, the plugins'
health, the mods), the game's output as the launcher started it (head and tail; repeated lines counted, not kept), the
build's logs, the newest 5 task logs of the launcher (logs/launcher/: what each build, setup or install printed), the
newest performance CSV, the checks (tools/doctor.py), the computer. Every text is scrubbed: your home folder becomes ~,
your user name <user>, the disc's path <disc image>, device serials and ids <device>, tokens and passwords <redacted>. Standard library only; nothing is uploaded.

    python3 tools/report.py [OUT.zip] [--with-saves] [--json]   default: <build folder>/reports/report-<date>.zip

What goes in can be chosen (the launcher's "Report a problem" panel passes these; the defaults are everything below):
    --no-logs --no-task-logs --no-crash --no-device --no-settings --no-mods     leave a group out
    --screenshot FILE (repeatable)   a picture (F8 screenshot): put in as it is
    --recording FILE                 one recording (.mp4...) from the recordings folder; --max-recording-mb 200 (a bigger one
                                     is left out and says so: share it by itself)
    --notes FILE                     the person's own words ("What happened?"), scrubbed, as notes.txt

Never in it: the disc or anything from it (executable, generated code, extracted files), mod file contents, the cache;
the memory card only with --with-saves (the launcher's "Include my saves" switch). At most 100 MB (--max-mb).
MANIFEST.txt in the zip lists what is in it and what is not.
"""
import argparse
import datetime
import glob
import hashlib
import json
import os
import platform
import re
import subprocess
import sys
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))


import toolchain as tc  # noqa: E402

KEEP = 2 << 20
TASK_LOGS = 5  # the launcher's task logs (logs/launcher/task-*.log) in a report: the newest
BUILD_LOGS = ["configure.log", "build.log", "build_recomp.log", "recomp.log", "configure_launcher.log",
              "build_launcher.log", "build_pgo_gen.log"]


_DEVICE_RX = [
    (re.compile(r"(--serial|--udid|--device|--id|-s)([ =])([^\s\"']+)"), r"\1\2<device>"),
    (re.compile(r"(\"(?:serial|udid|identifier|deviceid|device_id|ecid)\"\s*:\s*\")([^\"]+)(\")", re.IGNORECASE), r"\1<device>\3"),
    (re.compile(r"\b[0-9A-Fa-f]{8}-[0-9A-Fa-f]{16}\b"), "<device>"),
    (re.compile(r"\b[0-9a-f]{40}\b"), "<device>"),
    (re.compile(r"\b[0-9A-Fa-f]{8}(?:-[0-9A-Fa-f]{4}){3}-[0-9A-Fa-f]{12}\b"), "<device>"),
    (re.compile(r"^([A-Za-z0-9._:\-]{6,})(\s+)(device|unauthorized|offline|authorizing|no permissions)\b", re.MULTILINE), r"<device>\2\3"),
    (re.compile(r"((?:token|secret|password|passwd|passphrase|api[_-]?key|storepass|keypass|authorization)[\"']?\s*[:=]\s*[\"']?(?!Bearer\s))([^\s\"',]+)",
                re.IGNORECASE), r"\1<redacted>"),
    (re.compile(r"(Bearer\s+)\S+", re.IGNORECASE), r"\1<redacted>"),
    (re.compile(r"\bgh[pousr]_[A-Za-z0-9]{20,}\b"), "<redacted>"),
]


def scrub_task_log(text, **kw):
    """A task log of the launcher (logs/launcher/task-*.log): bugreport's scrubbing (home folder, user name, disc paths),
    then device serials and ids and anything that looks like a token or a password. The launcher's own "Copy log" does
    the same (launcher/model/tasklog.cpp)."""
    import bugreport as br
    text = br.scrub_text(text, **kw)
    for rx, sub in _DEVICE_RX:
        text = rx.sub(sub, text)
    return text


def task_logs(base):
    """The newest TASK_LOGS task logs of the launcher; none when the folder is not there (an older launcher, no task yet)."""
    paths = glob.glob(os.path.join(base, "logs", "launcher", "task-*.log"))
    return sorted(paths, key=lambda p: (os.path.getmtime(p), p))[-TASK_LOGS:]


def sha256_prefix(path, n=16):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()[:n]


def game_binary_line(base):
    """What the deployed game binary is: the game has no --version, so its size, modification time and the start of its
    SHA-256, next to what build_info.json says it was built from - the report once showed the build_info of an older build."""
    exe = tc.SA_EXE
    if not os.path.isfile(exe):
        return "game binary: not built (%s)" % os.path.basename(exe)
    st = os.stat(exe)
    line = "game binary: %s, %d bytes, modified %s, sha256 %s..." % (
        os.path.basename(exe), st.st_size, datetime.datetime.fromtimestamp(st.st_mtime).strftime("%Y-%m-%d %H:%M:%S"), sha256_prefix(exe))
    info = os.path.join(base, "build_info.json")
    try:
        with open(info, encoding="utf-8") as f:
            data = json.load(f)
    except (OSError, ValueError):
        return line + " | build_info.json: none"
    src = data.get("source") or {}
    built = data.get("time")
    line += " | build_info.json: source %s %s, written %s" % (
        src.get("version") or "?", (src.get("commit") or "?")[:10],
        datetime.datetime.fromtimestamp(built).strftime("%Y-%m-%d %H:%M:%S") if isinstance(built, (int, float)) else "?")
    if isinstance(built, (int, float)) and st.st_mtime > built + 300:
        line += " | NOTE: the binary is newer than build_info.json (by %d min): that file describes an earlier build" % ((st.st_mtime - built) // 60)
    return line


def tail_bytes(path):
    with open(path, "rb") as f:
        f.seek(0, os.SEEK_END)
        size = f.tell()
        f.seek(max(0, size - KEEP))
        data = f.read()
    return (b"[... %d bytes cut ...]\n" % (size - KEEP) if size > KEEP else b"") + data


def system_info():
    info = {"platform": platform.platform(), "machine": platform.machine(), "python": sys.version.split()[0],
            "processor": platform.processor(), "cpus": os.cpu_count()}
    if tc.IS_WINDOWS:
        ps = ("Get-CimInstance Win32_VideoController | Select-Object Name,DriverVersion | ConvertTo-Json -Compress; "
              "(Get-CimInstance Win32_Processor | Select-Object -First 1).Name")
        try:
            out = subprocess.run(["powershell", "-NoProfile", "-Command", ps], capture_output=True, text=True,
                                 timeout=60).stdout.strip().splitlines()
            if out:
                found = json.loads(out[0])  # one card: an object; several: a list of them
                info["gpus"] = ["%s (driver %s)" % (g.get("Name"), g.get("DriverVersion"))
                                for g in (found if isinstance(found, list) else [found])]
                info["cpu"] = out[-1] if len(out) > 1 else ""
        except (OSError, ValueError, subprocess.SubprocessError):
            pass
    elif tc.IS_MACOS:
        try:
            info["cpu"] = subprocess.run(["sysctl", "-n", "machdep.cpu.brand_string"], capture_output=True, text=True,
                                         timeout=30).stdout.strip()
            info["macos"] = platform.mac_ver()[0]
            out = subprocess.run(["system_profiler", "SPDisplaysDataType"], capture_output=True, text=True,
                                 timeout=60).stdout
            info["gpus"] = [l.split(":", 1)[1].strip() for l in out.splitlines() if "Chipset Model" in l]
        except (OSError, subprocess.SubprocessError):
            pass
    else:
        try:
            info["gpus"] = subprocess.run(["sh", "-c", "lspci | grep -i -E 'vga|3d|display'"], capture_output=True,
                                          text=True, timeout=30).stdout.strip()
        except (OSError, subprocess.SubprocessError):
            pass
    return info


IN_IT = ["the newest crash / freeze report or F9 bug capture (crash.txt, log.txt, state.txt, its frames)",
         "the newest run logs of the game (logs/game-*.log: settings that differ from the defaults, environment, "
         "plugins, mods, the last run's end)", "sa.ini (without the disc's path) and launcher.ini",
         "the mods' boot logs (mods-boot-logs/: what the launcher told the game to load and what it said, newest 5 starts)",
         "the game's output as the launcher started it (run/launcher_game.log: the first and last lines; repeated "
         "lines counted)", "the build's logs, build_info.json, the recompiled code's stamp (hashes only)",
         "the launcher's newest 5 task logs (logs/launcher/: the output of each build, setup, pack or install it ran, with how it "
         "ended; device ids and tokens removed)", "the newest performance CSV", "the mods folder's file list (names, sizes, SHA-256)",
         "the checks (doctor.json), the computer (system.json), the source version"]
NOT_IN_IT = ["your disc image, its executable or any file from it", "the recompiled code (generated*/)",
             "the game binary", "mod files themselves", "the cache folder",
             "your memory card (saves), unless you chose to include it",
             "your user name and home folder (replaced by <user> and ~ in every text)"]
RUN_LOGS = 3
OUTPUT_HEAD, OUTPUT_TAIL = 60, 200
PERF_MAX = 4 << 20


def summarise_output(text):
    """The game's stdout: its head and its last lines; runs of the same kind of line (the [sceDmaSend] debug lines...)
    become one line with a count."""
    lines = text.splitlines()

    def squash(block):
        out, last, count = [], None, 0
        for line in block:
            key = line.split("]", 1)[0] if line.startswith("[") else line
            if key == last:
                count += 1
                continue
            if count:
                out.append("    [... %d more %s lines]" % (count, last))
            out.append(line)
            last, count = key, 0
        if count:
            out.append("    [... %d more %s lines]" % (count, last))
        return out

    if len(lines) <= OUTPUT_HEAD + OUTPUT_TAIL:
        return "\n".join(squash(lines)) + "\n"
    cut = len(lines) - OUTPUT_HEAD - OUTPUT_TAIL
    return "\n".join(squash(lines[:OUTPUT_HEAD]) + ["", "[... %d lines left out ...]" % cut, ""] +
                     squash(lines[-OUTPUT_TAIL:])) + "\n"


def last_run_state(base):
    """What the game says about its last run: a .running marker left = it did not end normally."""
    marker = os.path.join(base, "logs", ".running")
    if not os.path.isfile(marker):
        return "ended normally"
    with open(marker, encoding="utf-8", errors="replace") as f:
        text = f.read()
    m = re.search(r"(?m)^crash=(.+)$", text)
    return "ended abnormally: " + (os.path.basename(m.group(1).strip()) if m else "no report written (killed, a hang, power)")


IMAGE_EXT = (".png", ".jpg", ".jpeg", ".bmp")
MOVIE_EXT = (".mp4", ".mov", ".mkv", ".webm")


class Choice:
    """What the person ticked (the launcher's panel); the defaults are the report as it always was."""

    def __init__(self, logs=True, task_logs=True, crash=True, device=True, settings=True, mods=True, screenshots=(),
                 recording=None, notes=None, max_recording_mb=200):
        self.logs, self.task_logs, self.crash, self.device, self.settings, self.mods = logs, task_logs, crash, device, settings, mods
        self.screenshots, self.recording, self.notes, self.max_recording_mb = list(screenshots), recording, notes, max_recording_mb


def make_report(out, with_saves=False, max_mb=100, data_dir=None, choice=None):
    import bugreport as br
    choice = choice or Choice()
    base = tc.BUILD
    max_bytes = max_mb << 20
    ini_path = os.path.join(base, "sa.ini")
    ini = br.read_text(ini_path) if os.path.isfile(ini_path) else ""
    kw = {"iso_paths": br.iso_paths_from(ini) + ([tc.find_iso(None)] if False else [])}
    # the game's side: bugreport's own selection (report folder, its log and the one before, sa.ini, mods list)
    report = br.newest_report(base) if choice.crash else None
    entries, notes = br.build(base, report, out, max_bytes // 2, dry_run=True)
    entries = [(n, d) for n, d in entries if n != "MANIFEST.txt"]
    # the game's side comes with its run logs, sa.ini and mods list: the groups the person left out are dropped from it
    drop = ()
    if not choice.logs:
        drop += ("logs/",)
    if not choice.settings:
        drop += ("sa.ini",)
    if not choice.mods:
        drop += ("mods-files.txt",)
    if not choice.crash:
        drop += ("camtrace/",)
    entries = [(n, d) for n, d in entries if not n.startswith(drop)] if drop else entries
    have = {n for n, _ in entries}
    for log in (br.run_logs(base)[-RUN_LOGS:] if choice.logs else []):
        name = "logs/" + os.path.basename(log)
        if name not in have:
            entries.append((name, br.scrub_text(br.read_text(log), **kw).encode("utf-8")))
    # the mods' boot logs the launcher wrote at each start (launcher/model/modlog.h): the newest few, scrubbed
    boot_logs = sorted(glob.glob(os.path.join(base, "logs", "mods", "boot-*.log")), key=os.path.getmtime)[-5:] if choice.mods else []
    for path in boot_logs:
        entries.append(("mods-boot-logs/" + os.path.basename(path), br.scrub_text(br.read_text(path), **kw).encode("utf-8")))
    # what the tasks of the launcher printed (launcher/model/tasklog.h), when there is a folder of them
    for path in (task_logs(base) if choice.task_logs else []):
        entries.append(("logs/launcher/" + os.path.basename(path), scrub_task_log(tail_bytes(path).decode("utf-8", "replace"), **kw).encode("utf-8")))
    for path, name in [(os.path.join(base, "launcher.ini"), "launcher.ini"), (os.path.join(base, "build_info.json"), "build_info.json")]:
        if os.path.isfile(path) and (choice.settings if name == "launcher.ini" else choice.device):
            entries.append((name, br.scrub_text(br.read_text(path), **kw).encode("utf-8")))
    for path in (sorted(glob.glob(os.path.join(base, "run", "*.log")), key=os.path.getmtime, reverse=True)[:2] if choice.logs else []):
        entries.append(("run/" + os.path.basename(path), br.scrub_text(summarise_output(br.read_text(path)), **kw).encode("utf-8")))
    for n in (BUILD_LOGS if choice.logs else []):
        path = os.path.join(base, n)
        if os.path.isfile(path):
            entries.append(("build/" + n, br.scrub_text(tail_bytes(path).decode("utf-8", "replace"), **kw).encode("utf-8")))
    import recompile
    stamp = os.path.join(recompile.generated_root(tc.GAME), "recompile_stamp.json")
    if choice.logs and os.path.isfile(stamp):
        entries.append(("build/recompile_stamp.json", br.scrub_text(br.read_text(stamp), **kw).encode("utf-8")))
    perf = sorted(glob.glob(os.path.join(base, "perf_*.csv")), key=os.path.getmtime) if choice.logs else []
    if perf:
        with open(perf[-1], "rb") as f:
            data = f.read()
        if len(data) > PERF_MAX:
            data = b"[... first %d bytes left out ...]\n" % (len(data) - PERF_MAX) + data[-PERF_MAX:]
        entries.append(("perf/" + os.path.basename(perf[-1]), data))
    system = {}
    if choice.device:
        doctor = subprocess.run(tc.PY + [tc.tool("doctor.py"), "--json"], capture_output=True, cwd=tc.ROOT,
                                encoding="utf-8", errors="replace")
        entries.append(("doctor.json", br.scrub_text(doctor.stdout or doctor.stderr, **kw).encode("utf-8")))
        system = system_info()
        entries.append(("system.json", br.scrub_text(json.dumps(system, indent=1), **kw).encode("utf-8")))
        device_json = os.path.join(base, "logs", "device.json")  # the game's device report, when it ran on this machine
        if os.path.isfile(device_json):
            entries.append(("device.json", br.scrub_text(br.read_text(device_json), **kw).encode("utf-8")))
    entries.append(("source.json", json.dumps(tc.source_version(), indent=1).encode("utf-8")))
    for n, _ in entries:
        assert br.allowed(n), n
    saves = []
    if with_saves:
        import backup
        card = os.path.join(data_dir or backup.data_dir(), "mc0")
        for d, _, names in os.walk(card):
            for f in sorted(names):
                p = os.path.join(d, f)
                with open(p, "rb") as fh:
                    saves.append(("your-memory-card/" + os.path.relpath(p, card).replace(os.sep, "/"), fh.read()))
    total = sum(len(d) for _, d in entries + saves)
    while total > max_bytes and entries:  # the biggest text is cut from the front
        i = max(range(len(entries)), key=lambda k: len(entries[k][1]))
        name, data = entries[i]
        keep = max(0, len(data) - (total - max_bytes) - 4096)
        entries[i] = (name, b"[... cut to fit the report ...]\n" + data[len(data) - keep:])
        notes.append("%s cut to fit %d MB" % (name, max_mb))
        total = sum(len(d) for _, d in entries + saves)
    state = last_run_state(base)
    src = tc.source_version()
    if choice.device:
        summary = ("GTA SA Recompiled %s%s | %s | CPU %s | GPU %s | last run: %s | report: %s" % (
            src.get("version") or "dev", " (%s)" % src["commit"][:10] if src.get("commit") else "",
            system.get("macos") and "macOS " + system["macos"] or system.get("platform", ""), system.get("cpu", "?"),
            ", ".join(system["gpus"]) if isinstance(system.get("gpus"), list) else system.get("gpus", "?"), state,
            os.path.basename(report) if report else "no crash or capture"))
    else:  # the person left the device out: the summary says no more than the version and the last run
        summary = "GTA SA Recompiled %s%s | last run: %s | report: %s" % (
            src.get("version") or "dev", " (%s)" % src["commit"][:10] if src.get("commit") else "", state,
            os.path.basename(report) if report else "no crash or capture")
    summary = br.scrub_text(summary, **kw)
    binary = br.scrub_text(game_binary_line(base), **kw) if choice.device else "game binary: left out (device not ticked)"
    # the person's own words, their pictures and one recording: ticked on purpose, put in as they are (the pictures and the
    # recording are not part of the size limit above; a recording over --max-recording-mb is left out and says so)
    in_it = list(IN_IT)
    if choice.notes:
        try:
            note_text = br.read_text(choice.notes).strip()
        except OSError:
            note_text = ""
        if note_text:
            entries.append(("notes.txt", br.scrub_text(note_text + "\n", **kw).encode("utf-8")))
            in_it.append("notes.txt: what you wrote under \"What happened?\"")
    files = []  # (zip name, path): copied from the disk, not held in memory
    seen = set()
    for shot in choice.screenshots:
        if not os.path.isfile(shot) or not shot.lower().endswith(IMAGE_EXT):
            notes.append("screenshot %s left out: not a picture file there" % os.path.basename(shot))
            continue
        name = "screenshots/" + os.path.basename(shot)
        if name in seen or not br.allowed(name):
            continue
        seen.add(name)
        files.append((name, shot))
    if files:
        in_it.append("screenshots/: the pictures you ticked (they show whatever was on the screen)")
    if choice.recording:
        rec = choice.recording
        if not os.path.isfile(rec) or not rec.lower().endswith(MOVIE_EXT):
            notes.append("recording %s left out: not a movie file there" % os.path.basename(rec))
        elif os.path.getsize(rec) > choice.max_recording_mb << 20:
            notes.append("recording %s left out: %.0f MB is over the %d MB limit; share it by itself" % (
                os.path.basename(rec), os.path.getsize(rec) / 1048576.0, choice.max_recording_mb))
        else:
            files.append(("recordings/" + os.path.basename(rec), rec))
            in_it.append("recordings/: the recording you chose")
    manifest = ["GTA San Andreas Recompiled - problem report, made %s (nothing was uploaded)" %
                datetime.datetime.now().strftime("%Y-%m-%d %H:%M"), summary, binary, "", "IN IT:"]
    manifest += ["  %10d  %s" % (len(d), n) for n, d in entries + saves]
    manifest += ["  %10d  %s" % (os.path.getsize(p), n) for n, p in files]
    manifest += ["", "WHAT THE FILES ARE:"] + ["  - " + t for t in in_it]
    manifest += ["", "NOT IN IT:"] + ["  - " + t for t in NOT_IN_IT if not (with_saves and "memory card" in t)]
    if with_saves:
        manifest.append("  (your memory card IS in it, as you chose: your-memory-card/)")
    manifest += [""] + notes
    entries.insert(0, ("MANIFEST.txt", br.scrub_text("\n".join(manifest) + "\n", **kw).encode("utf-8")))
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for n, d in entries + saves:
            z.writestr(n, d, compress_type=zipfile.ZIP_STORED if n.endswith(".png") else zipfile.ZIP_DEFLATED)
        for n, p in files:
            z.write(p, n, compress_type=zipfile.ZIP_STORED)
    contents = [n for n, _ in entries + saves] + [n for n, _ in files]
    sizes = [[n, len(d)] for n, d in entries + saves] + [[n, os.path.getsize(p)] for n, p in files]
    return {"path": os.path.abspath(out), "size": os.path.getsize(out), "files": len(contents),
            "contents": contents, "entries": sizes, "in_it": in_it, "not_in_it": NOT_IN_IT,
            "with_saves": with_saves, "summary": summary, "game_binary": binary, "last_run": state, "notes": notes,
            "native": False, "separate": []}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("out", nargs="?")
    ap.add_argument("--with-saves", action="store_true", help="also the memory card (mc0)")
    ap.add_argument("--max-mb", type=int, default=100)
    ap.add_argument("--json", action="store_true", help="print the result as JSON")
    ap.add_argument("--progress", choices=("text", "json"), default="text", help="json: events for the launcher")
    for group in ("logs", "task-logs", "crash", "device", "settings", "mods"):
        ap.add_argument("--no-" + group, action="store_true", help="leave out: " + group.replace("-", " "))
    ap.add_argument("--screenshot", action="append", default=[], help="a picture to put in (repeatable)")
    ap.add_argument("--recording", help="a recording (mp4...) to put in")
    ap.add_argument("--max-recording-mb", type=int, default=200)
    ap.add_argument("--notes", help="a text file with the person's own words")
    a = ap.parse_args()
    if a.progress == "json":
        tc.set_json_progress()
    tc.stage("collect", "Collecting the logs")
    out = a.out or os.path.join(tc.BUILD, "reports", "report-" + datetime.datetime.now().strftime("%Y%m%d-%H%M%S") + ".zip")
    choice = Choice(logs=not a.no_logs, task_logs=not a.no_task_logs, crash=not a.no_crash, device=not a.no_device,
                    settings=not a.no_settings, mods=not a.no_mods, screenshots=a.screenshot, recording=a.recording,
                    notes=a.notes, max_recording_mb=a.max_recording_mb)
    result = make_report(out, a.with_saves, a.max_mb, choice=choice)
    if a.json:
        print(json.dumps(result))
    print("[report] %s (%d files, %.1f MB): attach it to your bug report. Nothing was uploaded." % (
        result["path"], result["files"], result["size"] / 1048576.0))
    tc.event(result="ok", **result)


if __name__ == "__main__":
    main()
