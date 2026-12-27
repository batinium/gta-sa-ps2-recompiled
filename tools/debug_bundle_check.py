#!/usr/bin/env python3
"""The in-game debug bundle's C++ held to tools/bugreport.py (docs/DEBUGGING.md), on this computer, no game and no phone.

Builds tools/tests/bundle_test.cpp (src/debug/scrub.cpp and bundle.cpp, standard library + zlib) in a scratch folder and:

  * scrubs the same sample texts with the C++ and with bugreport.scrub_text / scrub_ini and compares the bytes: home folders
    in the three spellings, the user name, the disc image's path (settings value and any other), Windows / macOS / Linux
    user folders, the phone's file locations, document links, e-mail addresses, texts with nothing to scrub
  * makes a bundle from a sample capture folder (log, state, device.json, sa.ini, a picture, plus things that must never go
    in: a disc image, a memory card folder) and reads the zip back with Python's zipfile: CRCs, names, every text equal to
    the Python scrub of its source, the never-list respected, the manifest first, no source text left in clear
  * the size limit: pictures are left out first, texts are cut from the front, the zip still opens

Usage:  python3 tools/debug_bundle_check.py [--keep]
Exit code 0 when everything holds (2: no C++ compiler).
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import bugreport as br  # noqa: E402
import headless  # noqa: E402

failures = []


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)
    return ok


HOME, USER, ISO = "/Users/sampleuser", "sampleuser", "/Volumes/Games/GTA SA/gtasa.iso"

SAMPLES = {
    "home": "loaded /Users/sampleuser/Library/Application Support/sa/sa.ini and /Users/sampleuser/x/y.png\n",
    "user_word": "user sampleuser logged; sampleuserx stays; Xsampleuser stays; (sampleuser) and sampleuser.\n",
    "linux": "/home/someoneelse/.config/sa and /home/a/b /home/ alone\n",
    "windows": r"C:\Users\Someone Else\AppData\x and d:/users/bob/file.txt and E:\\Users\\\\Bob\\y" + "\n",
    "iso_setting": "disc " + ISO + " mounted, again " + ISO + "\n",
    "iso_any": "opening /mnt/other/game.iso now; D:\\games\\sa.BIN; /x/y/image.bin, '/quoted/a.iso' \"/q/b.ISO\" x=/p/c.iso end\n",
    "iso_not": "/path/to/file.isobar and /path/a.binary and not.iso without slash\n",
    "phone": ("opened content://com.android.providers.media/document/1234 ok\n"
              "at /storage/emulated/0/Android/data/io.github.x/files/logs/game.log: cut\n"
              "from /sdcard/Download/sa.iso,next /sdcard/a)b\n"
              "/data/user/0/io.github.x/files/pack /data/data/io.github.x /data/user/0/ /data/data/\n"
              "base /data/app/~~abc==/io.github.x-xyz==/base.apk; done\n"),
    # the RetroAchievements secrets (made-up values): a field with a token or a password is cut whole, in either spelling
    "secrets": 'token=FAKE0TOKEN7c1d0e and "Password": "fake-pass-9f3k" PASSWD:x; the token store (no value) and tokens: none; Token = a&b; mytoken=keep; xpassword=keep\n',
    "email": "mail me at Some.One+tag@example.co.uk, or a@b.c (too short) and x@y.zz; x@.com y@a..com\n",
    "plain": "[rhi] graphics cards: Adreno (TM) 830 [1]; using Adreno (TM) 830\nVulkan 1.3.284 driver 512.800\n",
    "mixed": "~ /Users/sampleuser/a.iso \"/Users/sampleuser/b\" '/home/q/r' content://x/y /sdcard/z a@bc.de\n",
    "crlf": "line one\r\nline two /Users/sampleuser/x\r\n",
}


def build(tmp):
    exe = os.path.join(tmp, "bundle_test")
    cxx = shutil.which("clang++") or shutil.which("g++") or shutil.which("c++")
    if not cxx:
        print("no C++ compiler")
        sys.exit(2)
    zflags, zlibs = headless.zlib_args("debug_bundle_check")
    cmd = [cxx, "-std=c++20", "-O1", "-Wall", "-Wextra", "-I", os.path.join(ROOT, "src"), *zflags,
           os.path.join(ROOT, "tools", "tests", "bundle_test.cpp"), os.path.join(ROOT, "src", "debug", "scrub.cpp"),
           os.path.join(ROOT, "src", "debug", "bundle.cpp"), *zlibs, "-o", exe]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        print(r.stdout + r.stderr)
        sys.exit(2)
    if r.stderr.strip():
        print(r.stderr)
    return exe


def cpp_scrub(exe, mode, text, home=HOME, user=USER, iso=ISO):
    r = subprocess.run([exe, mode, home, user, iso], input=text.encode(), capture_output=True)
    return r.stdout.decode()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--keep", action="store_true")
    a = ap.parse_args()
    tmp = tempfile.mkdtemp(prefix="bundle-check-")
    try:
        exe = build(tmp)
        # --- parity of the scrubbers
        kw = dict(home=HOME, user=USER, iso_paths=[ISO])
        for name, text in SAMPLES.items():
            want = br.scrub_text(text, **kw)
            got = cpp_scrub(exe, "scrub", text)
            if not check(got == want, "scrub parity: " + name):
                print("   python:", repr(want))
                print("   c++   :", repr(got))
        ini = "[main]\niso = " + ISO + "\nwindow.x=10\nIso=/other/place/b.iso\npath=/Users/sampleuser/x\n"
        want = br.scrub_ini(ini, **kw)
        got = cpp_scrub(exe, "ini", ini)
        check(got == want and "iso" not in got.lower().replace("window", ""), "ini parity: iso= lines dropped")
        net = ("net.code=ABCD2345\nnet.joincode = EFGH6789\n Net.Address=203.0.113.7:7777\nnet.name=pickle16\nnet.codes=ABCD2345\n"
               "net.playersx=ABCD2345\nnet.players=3\nnet.trainer = 0\nnet.hurt=1\nnet.map=0\nnet.streets=1\ndisplay.scale=2\n")
        got = cpp_scrub(exe, "ini", net)
        check(got == br.scrub_ini(net, **kw) == "net.players=3\nnet.trainer = 0\nnet.hurt=1\nnet.map=0\nnet.streets=1\ndisplay.scale=2\n",
              "ini parity: multiplayer's codes, addresses and names dropped")
        no_nl = "a=1\niso=/x.iso\nb=/Users/sampleuser/q"
        check(cpp_scrub(exe, "ini", no_nl) == br.scrub_ini(no_nl, **kw), "ini parity: no final newline")
        # a log of a few MB: speed and equality
        big = "".join("%d [rhi] frame /Users/sampleuser/a/%d.png content://x/%d a@b.cd\n" % (i, i, i) for i in range(60000))
        check(cpp_scrub(exe, "scrub", big) == br.scrub_text(big, **kw), "scrub parity: a %.1f MB log" % (len(big) / 1048576.0))
        names = ["a/b.txt", "x.ISO", "mc0/slot.txt", "captures/cache/x.png", "lib/libx.so", "SAVES/x.txt", "ok/state.txt", "n.MCD"]
        got = subprocess.run([exe, "allowed"], input="\n".join(names).encode(), capture_output=True).stdout.decode().split()
        check(got == ["1" if br.allowed(n) else "0" for n in names], "never-list parity: " + " ".join(got))

        # --- a bundle from a capture folder
        cap = os.path.join(tmp, "capture")
        os.makedirs(os.path.join(cap, "mc0"))
        files = {
            "state.txt": "state of /Users/sampleuser/game, sampleuser at " + ISO + "\nposition 1 2 3\n",
            "log.txt": "".join("%d line /home/zed/q mail zed@example.org\n" % i for i in range(3000)),
            "device.json": '{"app":{"path":"/storage/emulated/0/Android/data/io.github.x/files"},"gpu":"Adreno"}\n',
            "frames.txt": "frame_000.png before -10 ms\n",
            "sa.ini": "iso=" + ISO + "\nwindow.x=1\n",
            "disc.iso": "not text, must not go in",
            "notes.dat": "unknown kind, left out",
        }
        for n, t in files.items():
            with open(os.path.join(cap, n), "w") as f:
                f.write(t)
        with open(os.path.join(cap, "mc0", "slot.txt"), "w") as f:
            f.write("save data")
        png = bytes.fromhex("89504e470d0a1a0a0000000d49484452000000010000000108060000001f15c4890000000d49444154789c6360000002000001"
                            "e221bc330000000049454e44ae426082")
        for i in range(3):
            with open(os.path.join(cap, "frame_%03d.png" % i), "wb") as f:
                f.write(png + bytes([i]) * 200000)
        out = os.path.join(tmp, "bundle.zip")
        r = subprocess.run([exe, "zip", cap, out, HOME, USER, ISO], capture_output=True, text=True)
        check(r.returncode == 0 and r.stdout.startswith("ok"), "bundle written: " + r.stdout.splitlines()[0])
        with zipfile.ZipFile(out) as z:
            check(z.testzip() is None, "zip opens, every CRC right")
            names = z.namelist()
            check(names[0] == "MANIFEST.txt", "the manifest is first")
            check("disc.iso" not in names and not any(n.startswith("mc0") for n in names) and "notes.dat" not in names,
                  "disc image, memory card folder and unknown files are not in it: " + ", ".join(names))
            check(all(("frame_%03d.png" % i) in names for i in range(3)) and "device.json" in names and "sa.ini" in names, "the capture's files are in it")
            for n in ("state.txt", "log.txt", "device.json", "sa.ini"):
                src = open(os.path.join(cap, n)).read()
                want = br.scrub_ini(src, **kw) if n == "sa.ini" else br.scrub_text(src, **kw)
                check(z.read(n).decode() == want, "%s equals the Python scrub of its source" % n)
            blob = b"".join(z.read(n) for n in names if not n.endswith(".png"))
            check(b"sampleuser" not in blob and b"gtasa.iso" not in blob and b"/home/zed" not in blob and b"zed@" not in blob,
                  "no user name, disc path, home or e-mail left in any text")
            check(z.read("frame_001.png")[-1:] == bytes([1]), "a picture is stored as it is")
            check(any(i.compress_type == zipfile.ZIP_DEFLATED for i in z.infolist()), "texts are deflated")
        # --- the size limit
        out2 = os.path.join(tmp, "small.zip")
        r = subprocess.run([exe, "zip", cap, out2, HOME, USER, ISO, "0.05"], capture_output=True, text=True)
        with zipfile.ZipFile(out2) as z:
            n2 = z.namelist()
            check(z.testzip() is None and not any(n.endswith(".png") for n in n2), "over the limit: the pictures go first")
            check("cut to fit" in z.read("MANIFEST.txt").decode() or "left out" in z.read("MANIFEST.txt").decode(), "the manifest says what was cut")
            check(sum(i.file_size for i in z.infolist()) <= int(0.05 * 1048576) + 8192, "the content is within the limit")
        if a.keep:
            print("kept", tmp)
            return 1 if failures else 0
    finally:
        if not a.keep:
            shutil.rmtree(tmp, ignore_errors=True)
    print("\n%s" % ("all ok" if not failures else "%d FAILED" % len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
