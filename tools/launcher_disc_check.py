#!/usr/bin/env python3
"""The launcher says plainly that a disc image is cut off, and deletes it only from the app's own folder
(launcher/model/disc_check.cpp; docs/LAUNCHER.md "A cut-off disc image").

A copy that did not finish (a transfer to a tablet that stopped at 1.9 GB of 4.5 GB) still starts like the real disc - the
executable is at the front - and the game then stops with "error reading disk". The disc's own header, the primary volume
descriptor, says how long the image should be; a file shorter than that is cut off. This builds small fixtures (a minimal ISO
9660 header, the rest of the file sparse: nothing is stored, no game data is in them) and checks, with the launcher's
`--check-disc` / `--delete-disc` commands:

  * a cut-off image is code "truncated" and the text names both sizes ("1.9 GB of 4.5 GB"); the same image at its full length is not
  * a header that fits no disc (a text file) is still "not_iso"
  * `--delete-disc F --within DIR` removes a file inside DIR, and refuses (leaving it) a file outside DIR, a file that is not an .iso,
    and a path that escapes DIR with ".."
  * the Disc step draws offscreen at phone and tablet sizes, in English and German, with the explanation and the "Delete this
    file" button where the file is the app's own (SA_HOME) and the other explanation where it is not; the pictures differ

Usage:  python3 tools/launcher_disc_check.py [path/to/GTASALauncher] [--keep DIR]
Exit code 0 when everything holds. Nothing is installed, no window opens, nothing outside a temporary folder is touched.
"""
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
failures = []
SECTOR = 2048
FULL_SECTORS = 2197152  # the real image: 4,499,767,296 bytes


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)


def both32(v):
    return struct.pack("<I", v) + struct.pack(">I", v)


def dir_record(name, lba, size, flags):
    ident = name
    rec = bytearray(33 + len(ident))
    rec[0] = len(rec) + (len(rec) & 1)
    rec[2:10] = both32(lba)
    rec[10:18] = both32(size)
    rec[25] = flags
    rec[32] = len(ident)
    rec[33:] = ident
    rec = bytes(rec) + (b"\0" if len(rec) & 1 else b"")
    return rec


def make_iso(path, have_bytes, sectors=FULL_SECTORS):
    """A minimal ISO 9660 image that names SLUS_209.46 as its boot file, `have_bytes` long (the rest sparse)."""
    image = bytearray(have_bytes if have_bytes < 40 * SECTOR else 40 * SECTOR)
    cnf = b"BOOT2 = cdrom0:\\SLUS_209.46;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"
    elf = b"\x7fELF" + b"\0" * 252
    root_lba, cnf_lba, elf_lba = 18, 19, 20
    root = dir_record(b"\0", root_lba, SECTOR, 2) + dir_record(b"\1", root_lba, SECTOR, 2)
    root += dir_record(b"SYSTEM.CNF;1", cnf_lba, len(cnf), 0) + dir_record(b"SLUS_209.46;1", elf_lba, len(elf), 0)
    pvd = bytearray(SECTOR)
    pvd[0] = 1
    pvd[1:6] = b"CD001"
    pvd[6] = 1
    pvd[80:88] = both32(sectors)
    pvd[156:156 + 34] = dir_record(b"\0", root_lba, SECTOR, 2)[:34]
    for lba, data in ((16, bytes(pvd)), (18, root), (19, cnf), (20, elf)):
        image[lba * SECTOR:lba * SECTOR + len(data)] = data
    with open(path, "wb") as f:
        f.write(bytes(image))
        f.truncate(have_bytes)  # sparse: a 4.5 GB file costs nothing


def run(launcher, *args, env=None):
    e = dict(os.environ)
    e.update(env or {})
    return subprocess.run([launcher, *args], capture_output=True, text=True, env=e, timeout=120)


def result(launcher, *args, env=None):
    r = run(launcher, *args, env=env)
    try:
        return json.loads(r.stdout.strip().splitlines()[-1])
    except (ValueError, IndexError):
        print(r.stdout, r.stderr)
        return {}


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    keep = None
    if "--keep" in sys.argv:
        keep = sys.argv[sys.argv.index("--keep") + 1]
        args = [a for a in args if a != keep]
    launcher = args[0] if args else None
    if not launcher or not os.path.exists(launcher):
        for cand in (os.path.join(ROOT, "GTASALauncher.app", "Contents", "MacOS", "GTASALauncher"), os.path.join(ROOT, "GTASALauncher")):
            if os.path.exists(cand):
                launcher = cand
                break
    if not launcher:
        print("no launcher binary: give its path (python3 tools/build.py --launcher builds it)")
        return 2
    tmp = tempfile.mkdtemp(prefix="disc_check_")
    try:
        home = os.path.join(tmp, "home")
        outside = os.path.join(tmp, "elsewhere")
        os.makedirs(home)
        os.makedirs(outside)
        cut = os.path.join(home, "sa_usa_v103.iso")
        make_iso(cut, 1_900_000_000)
        r = result(launcher, "--check-disc", cut)
        check(r.get("code") == "truncated" and not r.get("ok"), "a cut-off image is 'truncated' (%s)" % r.get("code"))
        check("1.9 GB of 4.5 GB" in r.get("message", ""), "the text names both sizes: %s" % r.get("message", "")[:90])
        check(r.get("have") == 1_900_000_000 and r.get("want") == FULL_SECTORS * SECTOR, "the sizes are the file's and the header's")
        full = os.path.join(outside, "full.iso")
        make_iso(full, FULL_SECTORS * SECTOR)
        r = result(launcher, "--check-disc", full)
        check(r.get("code") != "truncated", "the same image at its full length is not cut off (%s)" % r.get("code"))
        text = os.path.join(outside, "notes.iso")
        with open(text, "w") as f:
            f.write("not a disc\n" * 4000)
        r = result(launcher, "--check-disc", text)
        check(r.get("code") == "not_iso", "a text file called .iso is still 'not_iso' (%s)" % r.get("code"))
        short = os.path.join(outside, "short.iso")
        make_iso(short, 1_900_000_000, sectors=1_000_000)  # the header says 2.0 GB: this one is whole enough? 1.9 < 2.05 GB -> cut off
        r = result(launcher, "--check-disc", short)
        check(r.get("code") == "truncated" and "1.9 GB of 2.0 GB" in r.get("message", ""), "a smaller disc's own length is used (%s)" % r.get("message", "")[:70])

        # deleting: only a .iso inside the folder named
        d = result(launcher, "--delete-disc", full, "--within", home)
        check(d.get("deleted") is False and os.path.exists(full), "a file outside the app's folder is not deleted (%s)" % d.get("error"))
        sneaky = os.path.join(home, "..", "elsewhere", "full.iso")
        d = result(launcher, "--delete-disc", sneaky, "--within", home)
        check(d.get("deleted") is False and os.path.exists(full), "a path that climbs out with '..' is not deleted")
        keepme = os.path.join(home, "settings.ini")
        with open(keepme, "w") as f:
            f.write("x")
        d = result(launcher, "--delete-disc", keepme, "--within", home)
        check(d.get("deleted") is False and os.path.exists(keepme), "a file that is not a disc image is not deleted")
        # a symlink inside the folder to a file outside: its target is outside
        link = os.path.join(home, "link.iso")
        try:
            os.symlink(full, link)
            d = result(launcher, "--delete-disc", link, "--within", home)
            check(os.path.exists(full), "a link to a file outside is not followed into a delete")
            if os.path.lexists(link):
                os.remove(link)
        except OSError:
            pass

        # the Disc step, drawn: phone and tablet sizes, English and German; the app's own file and a file elsewhere
        shots = keep or os.path.join(tmp, "shots")
        os.makedirs(shots, exist_ok=True)
        sizes = {"phone": "390x844", "phone-wide": "844x390", "tablet": "1024x768", "tablet-tall": "820x1180"}
        pictures = {}
        for where, iso, env in (("own", cut, {"SA_HOME": home, "SA_APP_DIR": home}), ("outside", short, {"SA_HOME": home, "SA_APP_DIR": home})):
            for label, size in sizes.items():
                for lang in ("en", "de"):
                    out = os.path.join(shots, "disc_%s_%s_%s.png" % (where, label, lang))
                    p = run(launcher, "--caps", "ios", "--touch", "--screenshot", out, "--screen", "setup:disc", "--iso", iso, "--viewport", size,
                            "--wait", "1", env=dict(env, SA_LANG=lang))
                    ok = p.returncode == 0 and os.path.exists(out) and os.path.getsize(out) > 2000
                    check(ok, "the Disc step draws (%s file, %s %s, %s)" % (where, label, size, lang))
                    if ok:
                        with open(out, "rb") as f:
                            pictures[(where, label, lang)] = f.read()
        check(all(pictures[(w, z, "en")] != pictures[(w, z, "de")] for w in ("own", "outside") for z in sizes if (w, z, "en") in pictures),
              "German differs from English at every size")
        check(all(pictures[("own", z, "en")] != pictures[("outside", z, "en")] for z in ("tablet", "tablet-tall") if ("own", z, "en") in pictures),
              "the app's own file (Delete this file) differs from a file elsewhere where the page shows both (tablets; a landscape phone scrolls)")
        if keep:
            print("pictures kept in " + keep)
    finally:
        if not keep:
            shutil.rmtree(tmp, ignore_errors=True)
    print("\n%d failure(s)" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
