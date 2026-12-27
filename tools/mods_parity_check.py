#!/usr/bin/env python3
"""The launcher's native mods code against tools/mods.py: the same commands on identical scratch folders, the answers and
the resulting folder trees compared. Standard library and a C++ compiler (with zlib) only; nothing outside the scratch folder
is written.

    python3 tools/mods_parity_check.py [--real DIR] [--keep]

--real DIR   real mod archives to try too (default ~/Desktop/gta_sa_mods; read only, skipped when missing). Their .7z / .rar
             go to the inbox in both paths; a .zip is installed by both.
Builds tests/mods_native/mods_native_cli.cpp (launcher/model/mods_native.cpp + src/core/mods/mod_install.cpp) and runs it beside
`python3 tools/mods.py`, both on SA_MODS_DIR = a scratch folder. Exits non-zero on a difference.

Known, intended differences (the phone installer's safety rules, src/core/mods/mod_install.h): it also writes `name=` into a new
mod.ini, never writes PC programs / plug-ins (.asi .dll .exe .cleo) or unknown file types, so an install is compared as: the
same mod folders, the same files except those it skips, the same keys in mod.ini apart from name=. It also drops the number
download sites put before a name ("1154533987_Peugeot" becomes "Peugeot") and files a finished inbox item under mods/.installed
(python: mods/_install/.installed); the check ignores those three. The native installers also write readme_modbay.txt and description= / description_source=
(src/core/mods/mod_meta.h, once, at install); tools/mods.py leaves them for the Mod Bay's first view of the mod: ignored too.
"""
import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import unicodedata
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import headless  # noqa: E402
import rar_fixture  # noqa: E402
# json.cpp: jsonQuote / jsonList, which mods_native.cpp uses since cleanup6 (d79e96fe)
SOURCES = ["tests/mods_native/mods_native_cli.cpp", "launcher/model/mods_native.cpp", "launcher/model/json.cpp",
           *headless.MOD_INSTALLER]
SKIPPED = {".url", ".asi", ".dll", ".exe", ".cleo", ".bat", ".cmd", ".msi", ".lnk", ".ps1", ".vbs", ".sh", ".com", ".scr", ".reg",
           ".ggm"}  # a model editor's file: no type the game uses
# JSON keys that legitimately differ between two runs on two folders
VOLATILE = {"added", "path", "root", "moved_to"}
failures = []


def fail(what):
    failures.append(what)
    print("FAIL:", what)


def compiler():
    return headless.compiler() or sys.exit("mods_parity_check: no C++ compiler (set CXX)")


def build(out_dir, phone=False):
    """phone: the same code with SA_MODEXT_RUNS=0, as on Android / iOS (no unpacker is run, only the built-in reader)"""
    os.makedirs(out_dir, exist_ok=True)
    exe = os.path.join(out_dir, "mods_native_cli" + ("_phone" if phone else ""))
    paths = [os.path.join(ROOT, s) for s in SOURCES + ["launcher/model/mods_native.h", "src/core/mods/mod_install.h", "src/core/mods/mod_external.h",
                                                             "src/core/mods/mod_limits.h", "src/core/mods/mod_rank.h", "src/core/mods/mod_status.h", "src/util/zip.h", "src/util/zlib_util.h",
                                                             *("src/util/unarc%s.h" % n for n in ("", "_io", "_codecs", "_ppmd", "_rar"))]]
    if os.path.exists(exe) and os.path.getmtime(exe) >= max(os.path.getmtime(p) for p in paths):
        return exe
    zflags, zlibs = headless.zlib_args("mods_parity_check")
    cmd = [compiler(), "-std=c++20", "-O1", "-Wall", "-Wextra", "-Wno-deprecated-declarations", "-DSA_MODS_ZLIB", *(["-DSA_MODEXT_RUNS=0"] if phone else []), "-I",
           os.path.join(ROOT, "src"), "-I", os.path.join(ROOT, "launcher"), *zflags, *[os.path.join(ROOT, s) for s in SOURCES],
           *zlibs, "-o", exe]
    if os.name == "nt":  # the launcher's manifest: without it the arguments and names are in the computer's code page
        res = os.path.join(out_dir, "utf8.o")
        subprocess.run(["windres", "win_utf8.rc", "-o", res], cwd=os.path.join(ROOT, "src", "util"), check=True)
        cmd.append(res)
    print("[mods-parity] building the native side")
    if subprocess.run(cmd).returncode:
        sys.exit("mods_parity_check: the native side does not build")
    return exe


def run_python(root, args, external=False):
    # external unpackers off by default: the native launcher side queues a .7z / .rar for the game, so python must queue too
    env = dict(os.environ, SA_MODS_DIR=root, PYTHONUTF8="1", SA_MODS_EXTERNAL="1" if external else "0")
    p = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "mods.py"), "--progress", "json", *args],
                       capture_output=True, encoding="utf-8", errors="replace", env=env)
    result = None
    for line in p.stdout.splitlines():
        if line.startswith("@sa "):
            ev = json.loads(line[4:])
            if "result" in ev or "error" in ev:
                result = ev
    if p.returncode and (result is None or "error" not in result):
        result = {"error": "error", "message": p.stderr.strip()}
    return result or {}


def installed_files(run, scratch, side, src, name):
    """install src/name with one side into a mods folder of its own: the files it wrote, relative to their mod folder"""
    root = os.path.join(scratch, side + name, "mods")
    os.makedirs(root)
    run(root, ["install", os.path.join(src, name)])
    return {os.path.relpath(os.path.join(d, f), root).replace(os.sep, "/").split("/", 1)[-1] for d, _, fs in os.walk(root) for f in fs}


def run_native(exe, root, args, external=False):
    # external unpackers off by default, like run_python: a .7z / .rar stays in the inbox on both sides
    env = dict(os.environ, SA_MODS_EXTERNAL="1" if external else "0")
    p = subprocess.run([exe, root, *args], capture_output=True, encoding="utf-8", errors="replace", env=env)
    return json.loads(p.stdout.strip().splitlines()[-1]) if p.stdout.strip() else {"error": "error", "message": p.stderr}


def scrub(v, drop=()):
    if isinstance(v, dict):
        return {k: scrub(x, drop) for k, x in v.items() if k not in VOLATILE and k not in drop}
    if isinstance(v, list):
        return [scrub(x, drop) for x in v]
    return v


def tree(root, ini_name=False):
    """relative file path -> text content for the small control files, size for the rest"""
    out = {}
    for d, dirs, files in os.walk(root):
        dirs.sort()
        for f in files:
            p = os.path.join(d, f)
            rel = os.path.relpath(p, root).replace(os.sep, "/")
            if f == "readme_modbay.txt":
                continue  # the native installers write the Mod Bay's description file at install; python describes on first view
            if f in ("modmanager.ini", "mod.ini"):
                text = open(p, encoding="utf-8", errors="replace").read()
                if f == "mod.ini" and not ini_name:
                    text = "".join(l for l in text.splitlines(True) if not l.startswith("name="))
                text = "".join(l for l in text.splitlines(True) if not l.startswith(("description=", "description_source=")))
                out[rel] = text
            else:
                out[rel] = os.path.getsize(p)
        for dn in dirs:
            if not os.listdir(os.path.join(d, dn)):
                out[os.path.relpath(os.path.join(d, dn), root).replace(os.sep, "/") + "/"] = None
    return out


def unstamp(name):
    """a removal's time stamp, and the number the download sites put before a name (the phone installer drops it)"""
    return re.sub(r"(^|/)\d{6,}_", r"\1", re.sub(r"-\d{8}-\d{6}", "-STAMP", name))


def unstamp_tree(files):
    """tree() with the set-aside folders named by their order: NAME-DATE-TIME, or NAME-DATE-TIME-2 for a second one in the same
    second, becomes NAME-STAMP#1, #2 (which of the two names a run gets depends on when its second ends)"""
    pat = re.compile(r"^(mods-removed/.*?)-(\d{8}-\d{6})(?:-(\d+))?(?=/)")
    stamps = {}
    for k in files:
        m = pat.match(k)
        if m:
            stamps.setdefault(m.group(1), set()).add((m.group(2), int(m.group(3) or 1)))
    order = {name: sorted(s) for name, s in stamps.items()}

    def rename(m):
        return "%s-STAMP#%d" % (m.group(1), order[m.group(1)].index((m.group(2), int(m.group(3) or 1))) + 1)
    return {unstamp(pat.sub(rename, k)): v for k, v in files.items()}


def compare(step, a, b, root_a, root_b, loose=False):
    """a: python's answer, b: native's. loose: an install (see the module doc)."""
    drop = {"size"} if loose else set()
    ja, jb = scrub(a, drop), scrub(b, drop)
    for j in (ja, jb):
        if isinstance(j, dict) and "message" in j:
            j["message"] = unstamp(re.sub(r"\(moved to .*\)", "(moved)", j["message"]))
    if "error" in ja or "error" in jb:  # a failure: both fail; the code is the contract, the wording is not
        if ("error" in ja) != ("error" in jb) or (not loose and ja.get("error") != jb.get("error")):
            fail("%s: python %s / native %s" % (step, ja.get("error") or "ok", jb.get("error") or "ok"))
    elif loose:
        for key in ("mods", "queued"):
            if sorted(map(unstamp, ja.get(key, []))) != sorted(map(unstamp, jb.get(key, []))):
                fail("%s: %s differ: %s / %s" % (step, key, ja.get(key), jb.get(key)))
    elif ja != jb:
        for k in sorted(set(ja) | set(jb)):
            if ja.get(k) != jb.get(k):
                fail("%s: '%s' differs:\n  python: %s\n  native: %s" % (step, k, json.dumps(ja.get(k))[:600], json.dumps(jb.get(k))[:600]))
    ta, tb = tree(os.path.dirname(root_a)), tree(os.path.dirname(root_b))  # the mods folder and mods-removed beside it
    ta, tb = unstamp_tree(ta), unstamp_tree(tb)
    if loose:  # the native side skips what the game's installer skips
        # where a finished inbox item goes is the one place they differ: the game's (mods/.installed, with a hash list that keeps
        # the same archive from installing twice) against python's (mods/_install/.installed)
        ta = {k: v for k, v in ta.items() if os.path.splitext(k)[1].lower() not in SKIPPED and ".installed" not in k}
        tb = {k: v for k, v in tb.items() if os.path.splitext(k)[1].lower() not in SKIPPED and ".installed" not in k}
        ta = {k: v for k, v in ta.items() if not k.endswith("/") and "/preview.png" not in k or k in tb}
    for k in sorted(set(ta) | set(tb)):
        if ta.get(k) != tb.get(k):
            if k in ta and k in tb:
                fail("%s: %s differs (python %r / native %r)" % (step, k, str(ta[k])[:200], str(tb[k])[:200]))
            elif loose and k in ta and ta[k] is not None and os.path.splitext(k)[1].lower() not in SKIPPED and k not in tb:
                fail("%s: %s only in python's tree" % (step, k))
            elif k not in ta or k not in tb:
                fail("%s: %s only in %s's tree" % (step, k, "native" if k in tb else "python"))
    print("[mods-parity] %-34s %s" % (step, "ok" if not any(f.startswith(step + ":") for f in failures) else "DIFFERS"))


def native_inbox(exe, root, src):
    """the phone's own steps (no tools/mods.py side; `exe` is the build with SA_MODEXT_RUNS=0): a .rar is installed with the built-in
    reader, at once and from the inbox; one that nothing can open stays in the inbox, is listed with why, and can be removed"""
    def run(*args):
        return json.loads(subprocess.run([exe, root, *args], capture_output=True, encoding="utf-8", errors="replace").stdout)

    def entries():
        return run("list")["inbox"]

    rar, inbox = os.path.join(src, "tiny.rar"), os.path.join(root, "_install")
    out = [run("install", rar)]
    ok = out[0].get("mods") == ["Tiny Car"] and out[0].get("queued") == [] and entries() == []
    out.append(run("remove", "Tiny Car"))
    os.makedirs(inbox, exist_ok=True)
    shutil.copy2(rar, os.path.join(inbox, "tiny.rar"))
    locked, given = os.path.join(inbox, "locked.rar"), os.path.join(os.path.dirname(root), "given.rar")
    open(locked, "wb").write(rar_fixture.locked())
    ok = ok and len(entries()) == 2 and not any("error" in e for e in entries())
    out.append(run("install-inbox"))
    ok = ok and out[-1].get("mods") == ["Tiny Car"] and "protected with a password" in out[-1].get("message", "")
    left = entries()
    ok = ok and [e["name"] for e in left] == ["locked.rar"] and "without a password on a computer" in left[0].get("error", "")
    open(given, "wb").write(rar_fixture.locked())
    out.append(run("install", given))
    ok = ok and "protected with a password" in out[-1].get("message", "") and "error" in out[-1]
    ok = ok and run("remove-inbox", "../x").get("error") == "not_found"
    out.append(run("remove-inbox", "locked.rar"))
    ok = ok and out[-1].get("result") == "ok" and not os.path.exists(locked) and entries() == []
    ok = ok and os.path.exists(os.path.join(os.path.dirname(root), "mods-removed", "locked.rar"))
    open(locked, "wb").write(rar_fixture.locked())
    ok = ok and "error" not in entries()[0]  # the removal took the record with it
    if not ok:
        fail("native inbox: install / list / remove-inbox: %s %s" % (out, left))
    print("[mods-parity] %-34s %s" % ("native: the phone's inbox", "ok" if ok else "FAILED"))


def unpacker_inbox(exe, scratch, src):
    """a .rar / .7z in the inbox (and directly in the mods folder) is unpacked by the launcher itself when an unpacker is
    installed (src/core/mods/mod_external.h, tools/mods.py unpack_external), on both sides; with none (SA_MODS_EXTERNAL=0) the
    native side uses its own reader and python keeps it in the inbox with the install hint, never 'Nothing to install'."""
    import mods  # tools/mods.py (the lookup list is its own)
    tools = mods.external_tools()
    writers = [t for t in tools if t[0] in ("7zz", "7z", "7za")]
    base = os.path.join(scratch, "unpacker")
    shutil.rmtree(base, ignore_errors=True)
    n = [0]

    def folder():
        n[0] += 1
        root = os.path.join(base, str(n[0]), "mods")
        os.makedirs(os.path.join(root, "_install"))
        return root

    def check(step, ok, detail):
        if not ok:
            fail("%s: %s" % (step, detail))
        print("[mods-parity] %-34s %s" % (step, "ok" if ok else "FAILED"))

    sides = [("native", lambda r, *a: run_native(exe, r, list(a), external=True)), ("python", lambda r, *a: run_python(r, list(a), external=True))]
    if not tools:
        print("[mods-parity] SKIP unpacker installs: no unar / 7z / unrar / bsdtar on this computer (nothing to unpack with)")
    for side, call in sides if tools else []:
        # A: a real RAR in the inbox, Install all
        r = folder()
        shutil.copy2(os.path.join(src, "tiny.rar"), os.path.join(r, "_install", "tiny.rar"))
        out = call(r, "install-inbox")
        gone = not os.path.exists(os.path.join(r, "_install", "tiny.rar"))
        check("%s: rar in the inbox" % side, out.get("mods") == ["Tiny Car"] and gone and "Nothing to install" not in out.get("message", ""), out)
        # C: the same file installed directly (a single file / a drop)
        r = folder()
        out = call(r, "install", os.path.join(src, "tiny.rar"))
        check("%s: rar installed directly" % side, out.get("mods") == ["Tiny Car"] and not out.get("queued"), out)
        # B: a .7z lying directly in the mods folder (needs a tool that can write .7z to make it)
        if writers:
            r = folder()
            pack = os.path.join(base, "pack%d" % n[0], "snowfx4")
            os.makedirs(os.path.join(pack, "models"))
            for f, data in (("snow.dff", b"d" * 400), ("snow.txd", b"t" * 400)):
                open(os.path.join(pack, "models", f), "wb").write(data)
            arc = os.path.join(r, "1544308980_snowfx4.7z")
            made7 = subprocess.run([writers[0][1], "a", "-bso0", "-bsp0", arc, os.path.join(pack, "models")], cwd=pack).returncode == 0
            out = call(r, "install-inbox") if made7 else {}
            check("%s: 7z in the mods folder" % side, made7 and len(out.get("mods", [])) == 1 and not os.path.exists(arc), (made7, out))
        else:
            print("[mods-parity] SKIP %s 7z in the mods folder: no 7zz / 7z / 7za to make a .7z with" % side)
    # D: no unpacker (SA_MODS_EXTERNAL=0): the native side has a reader of its own; python keeps it in the inbox, with the hint
    for step, where in (("Install all", "_install"), ("install", "")):
        r = folder()
        given = shutil.copy2(os.path.join(src, "tiny.rar"), os.path.join(r, where) if where else os.path.dirname(r))
        out = run_native(exe, r, ["install-inbox"] if where else ["install", given])
        check("native: no unpacker, %s" % step, out.get("mods") == ["Tiny Car"] and (not where or not os.path.exists(given)), out)
        r = folder()
        given = shutil.copy2(os.path.join(src, "tiny.rar"), os.path.join(r, where) if where else os.path.dirname(r))
        out = run_python(r, ["install-inbox"] if where else ["install", given])
        check("python: no unpacker, %s" % step, (out.get("error") if where else out.get("queued") == ["tiny.rar"]) and
              "winget install 7zip.7zip" in out.get("message", "") and os.path.exists(os.path.join(r, "_install", "tiny.rar")), out)


def chips(exe, scratch):
    """the chip of each mod ("does it work", src/core/mods/mod_status.h, tools/mod_status.py): made-up mods and the file the game would
    have written, with the answer each must give, the same from both sides"""
    import mod_status
    root = os.path.join(scratch, "chips", "mods")
    # name: (files, what the game wrote or None, chip and why expected)
    cases = {
        "only asi": (["a.asi", "a.ini"], None, "not_supported plugin_only"),
        "asi and models": (["a.asi", "a.dff", "a.txd"], None, "not_tried first_start"),
        "asi and models played": (["a.asi", "a.dff"], "chip=works\nwhy=plugin_left\nn=1\nname=a.asi\n", "works plugin_left"),
        "sounds": (["audio/a.wav", "b.mp3"], None, "not_tried first_start"),
        "sounds played": (["audio/a.wav"], "chip=works\nwhy=all_used\n", "works all_used"),
        "sounds unknown format": (["a.flac", "b.opus", "readme.txt"], None, "not_supported unknown_format"),
        "script stops": (["cleo/a.cs"], "chip=not_supported\nwhy=scripts_cannot\nn=1\nname=a.cs\nscripts=1\n", "not_supported scripts_cannot"),
        "script stops, access given since": (["cleo/a.cs"], "chip=not_supported\nwhy=scripts_cannot\nscripts=1\naccess=0\n", "not_tried changed"),
        "script waits for access": (["cleo/a.cs"], "chip=needs_access\nwhy=needs_access\nn=1\nname=a.cs\nscripts=1\n", "needs_access needs_access"),
        "access given": (["a.cs"], "chip=needs_access\nwhy=needs_access\nscripts=1\n", "not_tried changed"),
        "script works, access given since": (["a.cs"], "chip=works\nwhy=all_used\nscripts=1\n", "works all_used"),
        "script not started": (["a.cs"], "chip=not_tried\nwhy=scripts_wait\nscripts=1\naccess=1\n", "not_tried scripts_wait"),
        "all replaced": (["a.dff"], "chip=replaced\nwhy=all_replaced\nn=1\nname=sounds\n", "replaced all_replaced"),
        "all replaced by a mod that is off": (["a.dff"], "chip=replaced\nwhy=all_replaced\nn=1\nname=Off\n", "not_tried changed"),
        "some replaced": (["a.dff", "b.dff"], "chip=works\nwhy=some_replaced\nn=1\nname=sounds\n", "works some_replaced"),
        "needs a mod": (["a.dff"], "chip=partly\nwhy=needs_mod\nn=1\nname=Base\n", "partly needs_mod"),
        "needs a mod that came": (["a.dff"], "chip=partly\nwhy=needs_mod\nn=1\nname=SOUNDS\n", "not_tried changed"),
        "readme only": (["Readme.TXT", "leiame.txt", "shot.jpg"], None, "no_files no_files"),
        "packed": (["b.rar", "a.zip"], None, "not_supported packed"),
        "settings page": (["settings.json", "x.ini"], None, "not_tried first_start"),
        "changed": (["a.dff"], "files=1-1-00000000\nchip=works\nwhy=all_used\n", "not_tried changed"),
        "readme added": (["a.dff", "a.ini", "notes.txt", "_unpacked_x/b.dff"], "files=%s\nchip=works\nwhy=all_used\n", "works all_used"),
        "Off": (["a.dff"], "chip=works\nwhy=all_used\n", "off off"),
        "Na\u00efve \u00c4": (["\u00c4b/C.DFF"], "chip=partly\nwhy=files_left\nn=3\nname=q.dff\n", "partly files_left"),
        "newer game": (["a.dff"], "chip=shiny\nwhy=all_used\n", "not_tried all_used"),
    }
    text, want = "; a note\n", {}
    for name, (files, record, expect) in cases.items():
        for f in files:
            path = os.path.join(root, name, *f.split("/"))
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as o:
                o.write(b"x" * (len(f) + 7))
            os.utime(path, (1700000000.75, 1600000000 + len(name) + 0.999))
        want[name] = expect
        if record:
            folder = mod_status.Folder()
            for f in files if name != "readme added" else files[:1]:
                folder.add(f, os.path.join(root, name, *f.split("/")))
            record = record % folder.print() if "%s" in record else record if record.startswith("files=") else "files=%s\n" % folder.print() + record
            text += "[%s]\n%s" % (name, record)
    with open(os.path.join(root, mod_status.RESULTS), "w", encoding="utf-8", newline="\n") as o:
        o.write(text)
    with open(os.path.join(root, "modmanager.ini"), "w", encoding="utf-8") as o:
        # access is on by default: the two records written without it need a revoke to stay as the game left them
        o.write("[enabled]\nOff=0\n[allow]\n" + "".join("%s=cleo_globals\n" % n for n in cases if "access given" in n)
                + "script stops=no_globals\nscript waits for access=no_globals\n")
    answers = {"python": run_python(root, ["list"]), "native": run_native(exe, root, ["list"])}
    for side, answer in answers.items():
        got = {unicodedata.normalize("NFC", m["name"]): "%s %s" % (m["chip"], m["why"]) for m in answer.get("mods", [])}
        for name in want:
            if got.get(name) != want[name]:
                fail("chips: %s: '%s' is '%s', should be '%s'" % (side, name, got.get(name), want[name]))
    if scrub(answers["python"]) != scrub(answers["native"]):
        fail("chips: the two lists differ")
    print("[mods-parity] %-34s %s" % ("chips (%d mods)" % len(cases), "ok" if not any(f.startswith("chips") for f in failures) else "DIFFERS"))


def make_zip(path, entries):
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in entries.items():
            z.writestr(name, data)


def fixtures(d):
    os.makedirs(d, exist_ok=True)
    blob = b"x" * 300
    make_zip(os.path.join(d, "wrapped.zip"), {"GTA San Andreas/models/car.dff": blob, "GTA San Andreas/models/car.txd": blob,
                                             "GTA San Andreas/data/handling.cfg": blob, "readme.txt": b"hi"})
    make_zip(os.path.join(d, "bigpack.zip"), {"Big Pack/Car A/a.dff": blob, "Big Pack/Car A/a.txd": blob,
                                             "Big Pack/Car B/b.dff": blob, "Big Pack/Car C/c.ifp": blob})
    make_zip(os.path.join(d, "modloader_one.zip"), {"modloader/Cool Mod/cool.dff": blob, "modloader/Cool Mod/cool.txd": blob})
    make_zip(os.path.join(d, "script.zip"), {"Fast Script/cleo/fast.cs": blob, "Fast Script/lua/run.lua": blob,
                                            "Fast Script/mod.ini": b"author=someone\nversion=2\n"})
    # a whole PC game folder (docs/MODS.md "A whole PC game folder"): the same vectors as tools/mods_gamefolder_check.py
    gf = {"GTA San Andreas/gta_sa.exe": blob, "GTA San Andreas/models/x.dff": blob, "GTA San Andreas/data/a.dat": blob,
          "GTA San Andreas/audio/s.txt": blob, "GTA San Andreas/vorbisFile.dll": blob,
          "GTA San Andreas/modloader/Cool Car/c.dff": blob, "GTA San Andreas/modloader/Cool Car/c.txd": blob,
          "GTA San Andreas/modloader/Cool Car/hook.asi": blob, "GTA San Andreas/modloader/Plain Car/p.dff": blob,
          "GTA San Andreas/modloader/.data/plugin.dll": blob, "GTA San Andreas/CLEO/a.cs": blob,
          "GTA San Andreas/modloader/modloader.ini": b"[Folder.Config]\nProfile = Default\n[Profiles.Default.Priority]\nCool Car = 80\n"}
    make_zip(os.path.join(d, "gamefolder.zip"), gf)
    gf2 = dict(gf)
    gf2["GTA San Andreas/modloader/Cool Car/c2.dff"] = blob
    make_zip(os.path.join(d, "gamefolder2.zip"), gf2)
    # names that are not ASCII: code page 437 (old Windows tools), and UTF-8 that does not say so
    for name, raw in (("name437.zip", b"licen\x87a"), ("nameutf8.zip", "licen\u00e7a".encode())):
        path = os.path.join(d, name)
        make_zip(path, {"Named Car/%s.txt" % ("#" * len(raw)): b"read me", "Named Car/car.dff": blob})
        data = open(path, "rb").read()
        open(path, "wb").write(data.replace(b"#" * len(raw), raw))
    make_zip(os.path.join(d, "alphabets.zip"), {"Мой мод/car.dff": blob, "日本の車/машина.dff": blob})  # two mods, no Latin letter
    import mods_gamefolder_check  # the script sets in CLEO/ (tools/mods.py cleo_parts, core/mods/mod_install.cpp cleoParts)
    make_zip(os.path.join(d, "cleosets.zip"), {"Fake Game/" + k: v for k, v in mods_gamefolder_check.CLEO_SETS.items()
                                               if not k.endswith(".sav")})  # an unknown file type: the native side never writes it
    make_zip(os.path.join(d, "slip.zip"), {"../evil.dff": blob})
    # a copy with a password: the "encrypted" bit (bit 0 of the general purpose flags) set in the local and the central headers; both
    # sides refuse it before they read a byte of data (code mod_password: the computer's launcher turns it into its password box)
    path = os.path.join(d, "locked.zip")
    make_zip(path, {"Locked Car/car.dff": blob, "Locked Car/car.txd": blob})
    raw = bytearray(open(path, "rb").read())
    for sig, at in ((b"PK\x03\x04", 6), (b"PK\x01\x02", 8)):
        i = raw.find(sig)
        while i >= 0:
            raw[i + at] |= 1
            i = raw.find(sig, i + 4)
    open(path, "wb").write(bytes(raw))
    make_zip(os.path.join(d, "empty.zip"), {"notes.txt": b"nothing useful"})
    open(os.path.join(d, "broken.zip"), "wb").write(b"not a zip at all")
    open(os.path.join(d, "single.dff"), "wb").write(blob)
    open(os.path.join(d, "tiny.rar"), "wb").write(rar_fixture.tiny_car())  # a real (stored) RAR5, no filters
    os.makedirs(os.path.join(d, "folder_mod", "models"), exist_ok=True)
    open(os.path.join(d, "folder_mod", "models", "f.dff"), "wb").write(blob)
    open(os.path.join(d, "folder_mod", "models", "f.txd"), "wb").write(blob)
    open(os.path.join(d, "unknown.xyz"), "wb").write(blob)
    return d


def game_archives(exe, scratch):
    """a mod's whole gta3.img against single files of other mods (src/core/mods/mod_rank.h): the list, the choice, the lines it writes"""
    def img(names, count=None):
        table = b"".join(struct.pack("<IHH", 1, 1, 0) + n.encode().ljust(24, b"\0") for n in names)
        return b"VER2" + struct.pack("<I", len(names) if count is None else count) + table

    many = ["m%d.dff" % i for i in range(2001)]
    files = {"Fixes/models/GTA3.IMG": img(["Cheetah.dff", "cheetah.txd", "nebula.dff", "walk.ifp"]), "Fixes/own.dff": b"d",
             "A Car/cheetah.dff": b"d", "A Car/cheetah.txd": b"t", "Z Car/nebula.dff": b"d", "Z Car/own.dff": b"d",
             "Walk/walk.ifp": b"i", "Small/extra.img": img(["cheetah.dff"]), "Whole/gta3.img": img(many), "Full/gta3.img": img(many),
             "Full/mod.ini": b"img_full=1\n", "Many/m7.dff": b"d", "Cut/player.img": img(["cheetah.dff"], 9), "Other Fixes/gta3.img": img(["nebula.dff"])}
    roots = [os.path.join(scratch, "archives", side, "mods") for side in ("py", "nat")]
    for root in roots:
        for rel, data in files.items():
            os.makedirs(os.path.dirname(os.path.join(root, rel)), exist_ok=True)
            with open(os.path.join(root, rel), "wb") as f:
                f.write(data)

    def both(step, *args):
        ra, rb = run_python(roots[0], list(args)), run_native(exe, roots[1], list(args))
        compare("game archives: " + step, ra, rb, *roots)
        return {m["name"]: m for m in ra.get("mods", [])}

    def wants(step, got, want):
        if got != want:
            fail("game archives: %s: %s, expected %s" % (step, got, want))

    def ini():
        with open(os.path.join(roots[0], "modmanager.ini"), encoding="utf-8") as f:
            return f.read()

    m = both("list", "list")
    wants("Fixes' conflicts", m["Fixes"]["conflicts"], ["A Car", "Other Fixes", "Z Car"])
    wants("by order", m["Fixes"]["by_order"], ["Other Fixes", "Z Car"])
    wants("who wins over Fixes", [n for n in sorted(m) if "Fixes" in m[n]["wins_over"]], ["A Car", "Z Car"])
    wants("a whole copy is not used", (m["Whole"]["conflicts"], m["Many"]["conflicts"]), ([], ["Full"]))
    order = ["A Car", "Fixes", "Z Car"]
    both("order without a choice", "order", *order)
    wants("no [wins] without a choice", "[wins]" in ini(), False)
    both("Fixes chosen", "order", *order, "--wins", "Fixes", "A Car")
    m = both("list after the choice", "list")
    wants("Fixes over A Car", (m["Fixes"]["wins_over"], m["A Car"]["wins_over"]), (["A Car"], []))
    both("a second choice", "order", *order, "--wins", "Fixes", "Z Car")
    both("A Car chosen again", "order", *order, "--wins", "a car", "Fixes")  # a name in the wrong case: the same answer on both sides
    both("turned round", "order", *order, "--wins", "A Car", "Fixes")
    wants("the lines", ini().split("[wins]\n")[1], "Fixes=Z Car\nA Car=Fixes\n")
    both("off keeps the choice", "disable", "Z Car")
    both("remove", "remove", "Z Car")
    wants("the lines of a removed mod", ini().split("[wins]\n")[1], "A Car=Fixes\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--real", default=os.path.expanduser("~/Desktop/gta_sa_mods"))
    ap.add_argument("--keep", action="store_true", help="keep the scratch folder")
    ap.add_argument("--build-dir", default=os.path.join(ROOT, "build", "mods_native_check"))
    a = ap.parse_args()
    exe = build(a.build_dir)
    phone_exe = build(a.build_dir, phone=True)
    scratch = tempfile.mkdtemp(prefix="mods_parity_")
    try:
        src = fixtures(os.path.join(scratch, "src"))
        py, nat = os.path.join(scratch, "py", "mods"), os.path.join(scratch, "nat", "mods")

        def both(step, args, loose=False):
            ra, rb = run_python(py, args), run_native(exe, nat, args)
            compare(step, ra, rb, py, nat, loose)
            return ra

        def fresh(step, args, prepare=None):
            """one install on two new empty mods folders (an install is compared on its own: see the module doc)"""
            base = os.path.join(scratch, "one")
            shutil.rmtree(base, ignore_errors=True)
            fa, fb = os.path.join(base, "py", "mods"), os.path.join(base, "nat", "mods")
            for r in (fa, fb):
                os.makedirs(r)
                if prepare:
                    prepare(r)
            packed = any(x.lower().endswith((".7z", ".rar")) for x in args)  # python needs an unpacker for these
            compare(step, run_python(fa, args, packed), run_native(exe, fb, args, packed), fa, fb, loose=True)

        import mods  # its list of unpackers is its own (PATH, and Program Files\\7-Zip on Windows)
        both("list (no folder)", ["list"])
        chips(exe, scratch)
        game_archives(exe, scratch)
        sources = ["wrapped.zip", "bigpack.zip", "modloader_one.zip", "script.zip", "single.dff", "folder_mod", "slip.zip", "locked.zip", "empty.zip", "broken.zip", "name437.zip", "nameutf8.zip", "alphabets.zip", "unknown.xyz", "missing.zip"]
        if not mods.external_tools():
            print("[mods-parity] SKIP the .7z / .rar sources: no unpacker for the python side")
        else:
            sources.append("tiny.rar")
        for name in sources:
            fresh("install " + name, ["install", os.path.join(src, name)])
        # a zip of bank sounds inside the download, beside the game folder: unpacked into the mod; other zips stay shut
        def inner(entries):
            path = os.path.join(scratch, "inner.zip")
            make_zip(path, dict(entries))
            with open(path, "rb") as f:
                return f.read()

        sounds = inner([("Bank_076/sound_001.wav", b"RIFF1"), ("x/GENRL/Bank_109/sound_002.wav", b"RIFF2"), ("how.txt", b"use a tool")])
        other = inner([("Bank_076/sound_001.wav", b"RIFF1"), ("models/a.dff", b"d")])
        cases = {"sndmod.zip": [("Pack/GTA San Andreas/models/a.dff", b"d"), ("Pack/SoundFX.zip", sounds), ("Pack/extra.zip", other)],
                 "sndonly.zip": [("Only/SoundFX.zip", sounds), ("Only/read.txt", b"r")]}
        make_zip(os.path.join(src, "leave.zip"), {"Mod/a.dff": b"d", "Mod/Bad.TXD": b"t", "Mod/cleo/bad.cs": b"c"})
        fresh("leave-out", ["install", os.path.join(src, "leave.zip"), "--leave-out", "bad.txd", "--leave-out", "bad.cs"])
        # the whole_archive step: img_full=1 in the part's mod.ini, the same in both installers
        fresh("whole-archive", ["install", os.path.join(src, "leave.zip"), "--whole-archive"])
        for side, run in (("python", run_python), ("native", lambda r, a: run_native(exe, r, a))):
            root = os.path.join(scratch, side + "whole", "mods")
            os.makedirs(root)
            run(root, ["install", os.path.join(src, "leave.zip"), "--whole-archive"])
            inis = [os.path.join(d, f) for d, _, fs in os.walk(root) for f in fs if f.lower() == "mod.ini"]
            if not inis or not all("img_full=1" in open(i, encoding="utf-8", errors="replace").read() for i in inis):
                fail("%s: a whole_archive step does not write img_full=1 into the mod.ini" % side)
        # the same step for one part of a pack: the other part keeps its archive rule
        make_zip(os.path.join(src, "two.zip"), {"modloader/Fixes/a.dff": b"d", "modloader/Textures/b.dff": b"d"})
        fresh("archive-of", ["install", os.path.join(src, "two.zip"), "--archive-of", "fixes"])
        for side, run in (("python", run_python), ("native", lambda r, a: run_native(exe, r, a))):
            root = os.path.join(scratch, side + "archiveof", "mods")
            os.makedirs(root)
            run(root, ["install", os.path.join(src, "two.zip"), "--archive-of", "fixes"])
            full = {os.path.basename(d): "img_full=1" in open(os.path.join(d, f), encoding="utf-8", errors="replace").read() for d, _, fs in os.walk(root) for f in fs if f.lower() == "mod.ini"}
            if len(full) != 2 or any(on != ("Fixes" in name) for name, on in full.items()):
                fail("%s: whole_archive with a part: img_full=1 belongs into that part's mod.ini alone (%s)" % (side, full))
        for side, run in (("python", run_python), ("native", lambda r, a: run_native(exe, r, a))):
            root = os.path.join(scratch, side + "leave", "mods")
            os.makedirs(root)
            run(root, ["install", os.path.join(src, "leave.zip"), "--leave-out", "bad.txd", "--leave-out", "bad.cs"])
            left = sorted(f.lower() for _, _, fs in os.walk(root) for f in fs)
            if "a.dff" not in left or "bad.txd" in left or "bad.cs" in left:
                fail("%s: the files a leave_out step names are still there (%s)" % (side, left))
        for name, entries in cases.items():
            make_zip(os.path.join(src, name), dict(entries))
            fresh("install " + name, ["install", os.path.join(src, name)])
            for side, run in (("python", lambda r, a: run_python(r, a)), ("native", lambda r, a: run_native(exe, r, a))):
                found = installed_files(run, scratch, side, src, name)
                if not {"Bank_076/sound_001.wav", "GENRL/Bank_109/sound_002.wav"} <= found or "SoundFX.zip" in found:
                    fail("%s %s: the sounds are not unpacked (%s)" % (side, name, sorted(found)))
        # PC-only folder shapes: an MPACK mission pack, and numbered saved-mission files in a folder of their own
        shapes = {"mpack.zip": ([("MPACK/MPACK1/scr.scm", b"s"), ("MPACK/MPACK1/script.img", b"i"), ("MPACK/MPACK1/text.gxt", b"t")],
                                {"data/script/main.scm", "data/script/script.img", "text/american.gxt"}),
                  "missions.zip": ([("Missions/DYOM1.dat", b"1"), ("Missions/DYOM2.dat", b"2"), ("SD/ABCDE/1.mp3", b"m")],
                                   {"DYOM1.dat", "DYOM2.dat", "SD/ABCDE/1.mp3"})}
        for name, (entries, want) in shapes.items():
            make_zip(os.path.join(src, name), dict(entries))
            fresh("install " + name, ["install", os.path.join(src, name)])
            for side, run in (("python", run_python), ("native", lambda r, a: run_native(exe, r, a))):
                found = installed_files(run, scratch, side, src, name)
                if not want <= found:
                    fail("%s %s: not laid out as a mod folder (%s)" % (side, name, sorted(found)))
        for name in ("name437.zip", "nameutf8.zip"):
            root = os.path.join(scratch, name, "mods")
            os.makedirs(root)
            run_native(exe, root, ["install", os.path.join(src, name)])
            found = [unicodedata.normalize("NFC", f) for _, _, fs in os.walk(root) for f in fs]
            if "licen\u00e7a.txt" not in found:
                fail("%s: the name is not read (%s)" % (name, ascii(found)))
        root = os.path.join(scratch, "alphabets", "mods")
        os.makedirs(root)
        run_native(exe, root, ["install", os.path.join(src, "alphabets.zip")])
        if not {"Мой мод", "日本の車"} <= {unicodedata.normalize("NFC", n).split(" - ")[-1] for n in os.listdir(root)}:
            fail("alphabets.zip: the mods lost their names (%s)" % ascii(os.listdir(root)))
        # the python installer with external unpackers on: a real RAR is installed when unar / 7z / bsdtar ... is here, else queued
        ext_root = os.path.join(scratch, "ext", "mods")
        os.makedirs(ext_root)
        r_ext = run_python(ext_root, ["install", os.path.join(src, "tiny.rar")], external=True)
        tools_here = bool(mods.external_tools())
        if tools_here and r_ext.get("mods") != ["Tiny Car"]:
            fail("python install of a RAR with an unpacker on PATH: %s" % r_ext)
        elif not tools_here and r_ext.get("queued") != ["tiny.rar"]:
            fail("python install of a RAR without an unpacker should queue it: %s" % r_ext)
        else:
            print("[mods-parity] python RAR install with external unpackers: ok (%s)" % ("installed" if tools_here else "queued"))
        fresh("install gamefolder.zip", ["install", os.path.join(src, "gamefolder.zip")])
        pack_args = ["--pack-id", "my-pack", "--pack-name", "My Pack", "--pack-version", "1.0", "--leave-off", "Plain Car", "--priority", "Cool Car=70"]
        fresh("install cleosets.zip", ["install", os.path.join(src, "cleosets.zip")])
        fresh("install cleosets.zip + recipe", ["install", os.path.join(src, "cleosets.zip"), "--pack-id", "town-pack", "--pack-name", "Town Pack",
                                                "--pack-version", "1", "--leave-off", "own lif"])
        fresh("install gamefolder.zip + recipe", ["install", os.path.join(src, "gamefolder.zip")] + pack_args)
        fresh("install a folder as a pack", ["install", os.path.join(src, "folder_mod"), "--pack-id", "fm", "--pack-name", "FM", "--pack-version", "2"])
        # the answers of a game-folder install: what was left out, what was switched off (the same numbers on both sides)
        gfa = ["install", os.path.join(src, "gamefolder.zip")] + pack_args
        ra = run_python(os.path.join(scratch, "pa", "mods"), gfa)
        rb = run_native(exe, os.path.join(scratch, "pb", "mods"), gfa)
        for key in ("left", "left_off", "pack", "pack_id", "pack_version", "replaced"):
            if ra.get(key) != rb.get(key):
                fail("install gamefolder.zip answers: '%s' differs:\n  python: %s\n  native: %s" % (key, json.dumps(ra.get(key)), json.dumps(rb.get(key))))
        print("[mods-parity] game-folder answers (left, left_off, pack)  ok" if not any("answers" in f for f in failures) else "DIFFERS")
        # again: install twice, then an update, then the whole pack removed (the same trees on both sides)
        for step, args in (("pack install twice", gfa),
                           ("pack update", ["install", os.path.join(src, "gamefolder2.zip")] + pack_args[:4] + ["--pack-version", "2.0"] + pack_args[6:]),
                           ("pack off", None), ("pack on again", None),
                           ("remove-pack", ["remove-pack", "my-pack"])):
            if step == "pack off":  # the whole pack: the part the recipe left off is remembered (src/core/mods/mod_pack.h)
                root = os.path.join(scratch, "pa", "mods")
                parts = sorted(n for n in os.listdir(root) if os.path.isdir(os.path.join(root, n)) and n[0] not in "._")
                args = ["disable"] + parts
            elif step == "pack on again":
                texts, marked = [], []
                for side, run in (("pa", run_python), ("pb", lambda r, a: run_native(exe, r, a))):
                    root = os.path.join(scratch, side, "mods")
                    with open(os.path.join(root, "modpacks.ini"), encoding="utf-8") as f:
                        texts.append(f.read())
                    marked.append(sorted(m["name"] for m in run(root, ["list"])["mods"] if m["left_off"]))
                if texts[0] != texts[1] or marked != [["Plain Car"]] * 2:
                    fail("pack off: the parts that stay off differ: %s / %s" % (texts, marked))
                args = ["enable"] + [n for n in parts if n != "Plain Car"]
            ra = run_python(os.path.join(scratch, "pa", "mods"), args)
            rb = run_native(exe, os.path.join(scratch, "pb", "mods"), args)
            compare(step, ra, rb, os.path.join(scratch, "pa", "mods"), os.path.join(scratch, "pb", "mods"), loose=True)
        fresh("install bigpack.zip --one", ["install", os.path.join(src, "bigpack.zip"), "--one"])
        fresh("install two at once", ["install", os.path.join(src, "wrapped.zip"), os.path.join(src, "single.dff")])

        def inbox(r):
            os.makedirs(os.path.join(r, "_install"))
            shutil.copy2(os.path.join(src, "script.zip"), os.path.join(r, "_install", "inbox_script.zip"))
        fresh("install-inbox", ["install-inbox"], inbox)
        # real archives: the first .zip files, and some .7z / .rar
        real = []
        if os.path.isdir(a.real):
            names = sorted(os.listdir(a.real))
            real = [os.path.join(a.real, n) for n in names if n.lower().endswith(".zip")][:4]
            real += [os.path.join(a.real, n) for n in names if n.lower().endswith((".7z", ".rar"))][:2 if mods.external_tools() else 0]
        else:
            print("[mods-parity] no real mods folder (%s): synthetic ones only" % a.real)
        for r in real:
            fresh("install real " + os.path.basename(r)[:30], ["install", r])
        # the folders for the rest: what python installed, copied to the native side, so the lists compare sizes too
        for name in ("wrapped.zip", "bigpack.zip", "script.zip", "single.dff", "folder_mod"):
            run_python(py, ["install", os.path.join(src, name)])
        for r in real:
            run_python(py, ["install", r], external=True)
        # from here the folders are made identical (copies of the python side), so list sizes compare too
        shutil.rmtree(os.path.dirname(nat), ignore_errors=True)
        shutil.copytree(py, nat, copy_function=shutil.copy2)
        both("list", ["list"])
        names = [m["name"] for m in run_python(py, ["list"]).get("mods", [])]
        if len(names) < 3:
            fail("fewer than 3 mods installed (%s)" % names)
            return
        first, second, third = sorted(names, key=str.lower)[:3]
        both("disable " + first, ["disable", first])
        both("list after disable", ["list"])
        both("enable-all", ["enable-all"])
        both("disable-all", ["disable-all"])
        both("enable " + second, ["enable", second])
        both("enable two (a pack's switch)", ["enable", first, third])
        both("disable two, one unknown", ["disable", first, "no-such-mod"])
        both("list after the pack switch", ["list"])
        both("allow " + first, ["allow", first])
        both("allow " + first + " again", ["allow", first])
        both("list after allow", ["list"])
        both("revoke " + first, ["revoke", first])
        both("list after revoke", ["list"])
        both("allow unknown", ["allow", "no-such-mod"])
        both("later " + first, ["later", first])
        both("later " + first + " again", ["later", first])
        both("earlier " + third, ["earlier", third])
        both("earlier (already first)", ["earlier", sorted(names, key=str.lower)[0]])
        both("list after order", ["list"])
        both("order, all turned round", ["order"] + sorted(names, key=str.lower, reverse=True))
        both("list after order NAME...", ["list"])
        both("order, two change places", ["order", first, third])
        both("list after two changed places", ["list"])
        both("order, one unknown", ["order", first, "no-such-mod"])
        both("enable unknown", ["enable", "no-such-mod"])
        both("enable ../x", ["enable", "../x"])
        both("remove " + second, ["remove", second])
        both("list after remove", ["list"])
        both("remove unknown", ["remove", "no-such-mod"])
        # the inbox: a zip waiting in _install, a duplicate, and a folder
        for root in (py, nat):
            os.makedirs(os.path.join(root, "_install"), exist_ok=True)
            shutil.copy2(os.path.join(src, "script.zip"), os.path.join(root, "_install", "inbox_script.zip"))
            shutil.copytree(os.path.join(src, "folder_mod"), os.path.join(root, "_install", "inbox_folder_mod"))  # a folder in the inbox
        both("list with inbox", ["list"])
        both("install-inbox", ["install-inbox"], loose=True)
        both("install-inbox (empty)", ["install-inbox"], loose=True)
        native_inbox(phone_exe, os.path.join(scratch, "phone", "mods"), src)
        unpacker_inbox(exe, scratch, src)
        import mods_bigzip_check  # zips with .img files of gigabytes, zip64, sizes that lie, a cancel and a full disk (both sides)
        failures.extend(mods_bigzip_check.bigzip_cases(exe, phone_exe, os.path.join(scratch, "bigzip")))
    finally:
        if a.keep:
            print("[mods-parity] kept", scratch)
        else:
            shutil.rmtree(scratch, ignore_errors=True)
    for f in failures[:12]:  # again at the end: a gate shows only the last lines
        print("[mods-parity] " + f[:300])
    print("[mods-parity] %s" % ("PASS" if not failures else "%d difference(s)" % len(failures)))
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
