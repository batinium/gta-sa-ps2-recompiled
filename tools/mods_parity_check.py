#!/usr/bin/env python3
"""The launcher's native mods code against tools/mods.py: the same commands on identical scratch folders, the answers and
the resulting folder trees compared. Standard library and a C++ compiler (with zlib) only; nothing outside the scratch folder
is written.

    python3 tools/mods_parity_check.py [--real DIR] [--keep]

--real DIR   real mod archives to try too (default ~/Desktop/gta_sa_mods; read only, skipped when missing). Their .7z / .rar
             go to the inbox in both paths; a .zip is installed by both.
Builds tests/mods_native/mods_native_cli.cpp (launcher/model/mods_native.cpp + src/game/sa_mod_install.cpp) and runs it beside
`python3 tools/mods.py`, both on SA_MODS_DIR = a scratch folder. Exits non-zero on a difference.

Known, intended differences (the phone installer's safety rules, src/game/sa_mod_install.h): it also writes `name=` into a new
mod.ini, never writes PC programs / plug-ins (.asi .dll .exe .cleo) or unknown file types, so an install is compared as: the
same mod folders, the same files except those it skips, the same keys in mod.ini apart from name=. It also drops the number
download sites put before a name ("1154533987_Peugeot" becomes "Peugeot") and files a finished inbox item under mods/.installed
(python: mods/_install/.installed); the check ignores those three. The native installers also write readme_modbay.txt and description= / description_source=
(src/game/sa_modmgr_meta.h, once, at install); tools/mods.py leaves them for the Mod Bay's first view of the mod: ignored too.
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import headless  # noqa: E402
import rar_fixture  # noqa: E402
# json.cpp: jsonQuote / jsonList, which mods_native.cpp uses since cleanup6 (d79e96fe)
SOURCES = ["tests/mods_native/mods_native_cli.cpp", "launcher/model/mods_native.cpp", "launcher/model/json.cpp",
           "src/game/sa_mod_install.cpp"]
SKIPPED = {".url", ".asi", ".dll", ".exe", ".cleo", ".bat", ".cmd", ".msi", ".lnk", ".ps1", ".vbs", ".sh", ".com", ".scr", ".reg"}
# JSON keys that legitimately differ between two runs on two folders
VOLATILE = {"added", "path", "root", "moved_to"}
failures = []


def fail(what):
    failures.append(what)
    print("FAIL:", what)


def compiler():
    return headless.compiler() or sys.exit("mods_parity_check: no C++ compiler (set CXX)")


def build(out_dir):
    os.makedirs(out_dir, exist_ok=True)
    exe = os.path.join(out_dir, "mods_native_cli")
    paths = [os.path.join(ROOT, s) for s in SOURCES + ["launcher/model/mods_native.h", "src/game/sa_mod_install.h"]]
    if os.path.exists(exe) and os.path.getmtime(exe) >= max(os.path.getmtime(p) for p in paths):
        return exe
    cmd = [compiler(), "-std=c++20", "-O1", "-Wall", "-Wextra", "-Wno-deprecated-declarations", "-DSA_MODS_ZLIB", "-I",
           os.path.join(ROOT, "src"), "-I", os.path.join(ROOT, "launcher"), *[os.path.join(ROOT, s) for s in SOURCES],
           "-lz", "-o", exe]
    print("[mods-parity] building the native side")
    if subprocess.run(cmd).returncode:
        sys.exit("mods_parity_check: the native side does not build")
    return exe


def run_python(root, args, external=False):
    # external unpackers off by default: the native launcher side queues a .7z / .rar for the game, so python must queue too
    env = dict(os.environ, SA_MODS_DIR=root, PYTHONUTF8="1", SA_MODS_EXTERNAL="1" if external else "0")
    p = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "mods.py"), "--progress", "json", *args],
                       capture_output=True, text=True, env=env)
    result = None
    for line in p.stdout.splitlines():
        if line.startswith("@sa "):
            ev = json.loads(line[4:])
            if "result" in ev or "error" in ev:
                result = ev
    if p.returncode and (result is None or "error" not in result):
        result = {"error": "error", "message": p.stderr.strip()}
    return result or {}


def run_native(exe, root, args):
    p = subprocess.run([exe, root, *args], capture_output=True, text=True)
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
    ta = {unstamp(k): v for k, v in ta.items()}
    tb = {unstamp(k): v for k, v in tb.items()}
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
    """the phone's own steps (no tools/mods.py side): a file the game could not install is listed with why, can be removed,
    and adding it again gives it another try"""
    def run(*args):
        return json.loads(subprocess.run([exe, root, *args], capture_output=True, text=True).stdout)

    rar = os.path.join(src, "tiny.rar")
    queued = run("install", rar)
    ok = queued.get("queued") == ["tiny.rar"]
    waiting = os.path.join(root, "_install", "tiny.rar")
    ok = ok and "error" not in run("list")["inbox"][0]
    why = "this RAR uses a compression filter the built-in unpacker cannot read (a.dff)"
    run("mark-failed", "tiny.rar", why)
    item = run("list")["inbox"][0]
    ok = ok and item.get("error") == why and item.get("cannot_unpack") is True
    ok = ok and "could not unpack" in run("install-inbox").get("message", "")
    run("install", rar)  # added again: another try
    ok = ok and "error" not in run("list")["inbox"][0]
    run("mark-failed", "tiny.rar", why)
    ok = ok and run("remove-inbox", "../x").get("error") == "not_found"
    removed = run("remove-inbox", "tiny.rar")
    ok = ok and removed.get("result") == "ok" and not os.path.exists(waiting) and run("list")["inbox"] == []
    ok = ok and os.path.exists(os.path.join(os.path.dirname(root), "mods-removed", "tiny.rar"))
    run("install", rar)
    ok = ok and "error" not in run("list")["inbox"][0]  # the removal took the record with it
    if not ok:
        fail("native inbox: queue / list / remove-inbox: %s %s" % (queued, removed))
    print("[mods-parity] %-34s %s" % ("native: remove-inbox", "ok" if ok else "FAILED"))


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
    make_zip(os.path.join(d, "slip.zip"), {"../evil.dff": blob})
    make_zip(os.path.join(d, "empty.zip"), {"notes.txt": b"nothing useful"})
    open(os.path.join(d, "broken.zip"), "wb").write(b"not a zip at all")
    open(os.path.join(d, "single.dff"), "wb").write(blob)
    open(os.path.join(d, "archive.7z"), "wb").write(b"7z\xbc\xaf\x27\x1c" + blob)
    open(os.path.join(d, "tiny.rar"), "wb").write(rar_fixture.tiny_car())  # a real (stored) RAR5, no filters
    os.makedirs(os.path.join(d, "folder_mod", "models"), exist_ok=True)
    open(os.path.join(d, "folder_mod", "models", "f.dff"), "wb").write(blob)
    open(os.path.join(d, "folder_mod", "models", "f.txd"), "wb").write(blob)
    open(os.path.join(d, "unknown.xyz"), "wb").write(blob)
    return d


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--real", default=os.path.expanduser("~/Desktop/gta_sa_mods"))
    ap.add_argument("--keep", action="store_true", help="keep the scratch folder")
    ap.add_argument("--build-dir", default=os.path.join(ROOT, "build", "mods_native_check"))
    a = ap.parse_args()
    exe = build(a.build_dir)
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
            compare(step, run_python(fa, args), run_native(exe, fb, args), fa, fb, loose=True)

        both("list (no folder)", ["list"])
        sources = ["wrapped.zip", "bigpack.zip", "modloader_one.zip", "script.zip", "single.dff", "folder_mod", "archive.7z",
                   "slip.zip", "empty.zip", "broken.zip", "unknown.xyz", "missing.zip", "tiny.rar"]
        for name in sources:
            fresh("install " + name, ["install", os.path.join(src, name)])
        # the python installer with external unpackers on: a real RAR is installed when unar / 7z / bsdtar ... is here, else queued
        ext_root = os.path.join(scratch, "ext", "mods")
        os.makedirs(ext_root)
        r_ext = run_python(ext_root, ["install", os.path.join(src, "tiny.rar")], external=True)
        tools_here = any(shutil.which(t) for t in ("unar", "7zz", "7z", "7za", "unrar", "bsdtar"))
        if tools_here and r_ext.get("mods") != ["Tiny Car"]:
            fail("python install of a RAR with an unpacker on PATH: %s" % r_ext)
        elif not tools_here and r_ext.get("queued") != ["tiny.rar"]:
            fail("python install of a RAR without an unpacker should queue it: %s" % r_ext)
        else:
            print("[mods-parity] python RAR install with external unpackers: ok (%s)" % ("installed" if tools_here else "queued"))
        fresh("install bigpack.zip --one", ["install", os.path.join(src, "bigpack.zip"), "--one"])
        fresh("install two at once", ["install", os.path.join(src, "wrapped.zip"), os.path.join(src, "single.dff")])

        def inbox(r):
            os.makedirs(os.path.join(r, "_install"))
            shutil.copy2(os.path.join(src, "script.zip"), os.path.join(r, "_install", "inbox_script.zip"))
        fresh("install-inbox", ["install-inbox"], inbox)
        # real archives: the first .zip files, and some .7z / .rar to the inbox
        real = []
        if os.path.isdir(a.real):
            names = sorted(os.listdir(a.real))
            real = [os.path.join(a.real, n) for n in names if n.lower().endswith(".zip")][:4]
            real += [os.path.join(a.real, n) for n in names if n.lower().endswith((".7z", ".rar"))][:2]
        else:
            print("[mods-parity] no real mods folder (%s): synthetic ones only" % a.real)
        for r in real:
            fresh("install real " + os.path.basename(r)[:30], ["install", r])
        # the folders for the rest: what python installed, copied to the native side, so the lists compare sizes too
        for name in ("wrapped.zip", "bigpack.zip", "script.zip", "single.dff", "folder_mod", "archive.7z"):
            run_python(py, ["install", os.path.join(src, name)])
        for r in real:
            run_python(py, ["install", r])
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
        both("later " + first, ["later", first])
        both("later " + first + " again", ["later", first])
        both("earlier " + third, ["earlier", third])
        both("earlier (already first)", ["earlier", sorted(names, key=str.lower)[0]])
        both("list after order", ["list"])
        both("enable unknown", ["enable", "no-such-mod"])
        both("enable ../x", ["enable", "../x"])
        both("remove " + second, ["remove", second])
        both("list after remove", ["list"])
        both("remove unknown", ["remove", "no-such-mod"])
        # the inbox: a zip waiting in _install, a duplicate, and a .7z left for the game
        for root in (py, nat):
            os.makedirs(os.path.join(root, "_install"), exist_ok=True)
            shutil.copy2(os.path.join(src, "script.zip"), os.path.join(root, "_install", "inbox_script.zip"))
            shutil.copytree(os.path.join(src, "folder_mod"), os.path.join(root, "_install", "inbox_folder_mod"))  # a folder in the inbox
        both("list with inbox", ["list"])
        both("install-inbox", ["install-inbox"], loose=True)
        both("install-inbox (empty)", ["install-inbox"], loose=True)
        native_inbox(exe, os.path.join(scratch, "phone", "mods"), src)
    finally:
        if a.keep:
            print("[mods-parity] kept", scratch)
        else:
            shutil.rmtree(scratch, ignore_errors=True)
    print("[mods-parity] %s" % ("PASS" if not failures else "%d difference(s)" % len(failures)))
    sys.exit(1 if failures else 0)


if __name__ == "__main__":
    main()
