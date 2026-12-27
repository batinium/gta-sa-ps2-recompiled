#!/usr/bin/env python3
"""The Android tools' own checks on a computer: no phone, no SDK download, no build (tools/android.py device-check covers the
Java side).

    python3 tools/android_tools_check.py

  * the numbers that must agree: android_pins.py against android/app/build.gradle's defaults, DeviceCheck.MIN_SDK and the
    Gradle wrapper's SHA-256
  * the release key in a scratch folder (SA_KEY_HOME, the 0600 password file): keygen --auto, key-status, key-backup (and its
    refusal of a repository), credentials(), the error when there is no key
  * the licence flow against a stand-in SDK that knows 6 licences while our packages need 1: exactly that one is pending and
    exactly that one is written on accept; android_pins.SDK_LICENCES against an installed SDK's package.xml files; --all-licences
  * push-pack against a stand-in adb: a phone that is not authorised, no phone, a phone without room, the pack copied under a
    .part name and renamed, the copy removed again
  * adb's messages in plain words (a signature mismatch, no space)
  * which command-line tools are used: the pinned version, never 23.0 or newer (sdkmanager no longer asks about licences)
"""
import hashlib
import json
import os
import re
import stat
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
failures = []


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        failures.append(what)


def tool(*args, env=None):
    e = dict(os.environ)
    e.update(env or {})
    return subprocess.run([sys.executable, os.path.join(ROOT, "tools", *args[:1])] + list(args[1:]), capture_output=True, text=True, env=e)


def read(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return f.read()


def numbers():
    import android_pins as pins
    gradle = read("android/app/build.gradle")
    check("findProperty('saMinSdk') ?: %d" % pins.MIN_SDK in gradle, "build.gradle's minSdk default is MIN_SDK (%d)" % pins.MIN_SDK)
    check("findProperty('saCompileSdk') ?: %d" % pins.COMPILE_SDK in gradle, "build.gradle's compileSdk default is COMPILE_SDK")
    check("?: '%s'" % pins.BUILD_TOOLS in gradle, "build.gradle's build-tools default is BUILD_TOOLS")
    check("targetSdk = %d" % pins.TARGET_SDK in gradle, "build.gradle's targetSdk is TARGET_SDK")
    check("ndkVersion = '%s'" % pins.NDK_VERSION in gradle, "build.gradle's ndkVersion is NDK_VERSION")
    check("static final int MIN_SDK = %d;" % pins.MIN_SDK in read("android/app/src/main/java/io/github/batinium/sarecomp/DeviceCheck.java"),
          "DeviceCheck.MIN_SDK is MIN_SDK")
    wrapper = read("android/gradle/wrapper/gradle-wrapper.properties")
    check("distributionSha256Sum=" + pins.GRADLE_SHA256 in wrapper and "gradle-%s-bin.zip" % pins.GRADLE_VERSION in wrapper,
          "the Gradle wrapper has the pinned version and SHA-256")
    check("version '%s'" % pins.AGP_VERSION in read("android/build.gradle"), "AGP is the pinned version")
    check(all(re.fullmatch(r"[0-9a-f]{40}", c) for _, _, c in pins.SOURCES.values()), "every source pin is a full commit id")
    check("SDL_TAG" not in read("tools/android.py") and "FREETYPE_TAG" not in read("tools/android.py"), "android.py holds no tag pins")


def keys(tmp):
    home = os.path.join(tmp, "keys")
    env = {"SA_KEY_HOME": home, "SA_KEY_STORE": "file", "SA_KEYSTORE": "", "SA_KEYSTORE_PASS": ""}
    env = {k: v for k, v in env.items() if v}  # an empty SA_KEYSTORE would count as set
    clean = dict(os.environ)
    for k in ("SA_KEYSTORE", "SA_KEYSTORE_PASS", "SA_KEY_ALIAS", "SA_KEY_PASS"):
        clean.pop(k, None)
    clean.update(env)
    run = lambda *a: subprocess.run([sys.executable, os.path.join(ROOT, "tools", "android.py")] + list(a), capture_output=True, text=True, env=clean)
    r = run("key-status", "--json")
    check(r.returncode == 1 and json.loads(r.stdout)["exists"] is False, "key-status: no key yet, non-zero exit")
    r = run("keygen", "--auto", "--json")
    info = json.loads(r.stdout) if r.returncode == 0 else {}
    check(r.returncode == 0 and info.get("alias") == "sarecomp" and re.fullmatch(r"([0-9A-F]{2}:){31}[0-9A-F]{2}", info.get("fingerprint_sha256", "")),
          "keygen --auto --json: keystore, alias, SHA-256 fingerprint\n" + r.stdout + r.stderr)
    ks = os.path.join(home, "release.jks")
    check(os.path.isfile(ks) and stat.S_IMODE(os.stat(ks).st_mode) == 0o600, "the keystore is 0600")
    check(stat.S_IMODE(os.stat(os.path.join(home, "release.pass")).st_mode) == 0o600 and info.get("password_store") == "file", "the password file is 0600")
    pw = open(os.path.join(home, "release.pass")).read().strip()
    check(len(pw) >= 30, "the password is long and random")
    check("-storepass" not in open(os.path.join(ROOT, "tools", "android_keys.py")).read().replace("-storepass:env", ""), "keytool never gets a password on its command line")
    r = run("keygen", "--auto")
    check(r.returncode != 0 and "exists already" in r.stderr, "keygen --auto refuses to overwrite a key")
    r = run("key-status", "--json")
    st = json.loads(r.stdout)
    check(r.returncode == 0 and st["password_available"] and st["fingerprint_sha256"] == info["fingerprint_sha256"], "key-status: present, password readable")
    r = run("key-backup", "--to", os.path.join(tmp, "backup"), "--json")
    files = json.loads(r.stdout)["files"] if r.returncode == 0 else []
    check(len(files) == 3 and not any(f.endswith("release.password") for f in files), "key-backup copies the key and a note, not the password")
    r = run("key-backup", "--to", os.path.join(tmp, "backup2"), "--with-password", "--json")
    check(r.returncode == 0 and os.path.isfile(os.path.join(tmp, "backup2", "release.password")), "key-backup --with-password writes it, privately")
    r = run("key-backup", "--to", os.path.join(ROOT, "build", "key-backup-must-not-exist"))
    check(r.returncode != 0 and "inside a repository" in r.stderr and not os.path.exists(os.path.join(ROOT, "build", "key-backup-must-not-exist")),
          "key-backup refuses a folder inside the repository")
    r = run("keygen", "--auto", "--keystore", os.path.join(ROOT, "build", "no.jks"))
    check(r.returncode != 0 and not os.path.exists(os.path.join(ROOT, "build", "no.jks")), "keygen --auto refuses a path inside the repository")
    # credentials(): the stored key is found without exports; without a key the build is told what to do
    code = ("import sys; sys.path.insert(0, %r); import android_keys as k\n"
            "try:\n  c = k.credentials(); print('ok', bool(c['SA_KEYSTORE_PASS']), c['SA_KEY_ALIAS'])\n"
            "except k.KeyError_ as e: print('err', e)\n") % os.path.join(ROOT, "tools")
    r = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True, env=clean)
    check(r.stdout.strip() == "ok True sarecomp", "credentials(): the stored key and password are found: " + r.stdout)
    clean2 = dict(clean, SA_KEY_HOME=os.path.join(tmp, "nokeys"))
    r = subprocess.run([sys.executable, "-c", code], capture_output=True, text=True, env=clean2)
    check(r.stdout.startswith("err there is no release key yet") and "keygen --auto" in r.stdout, "credentials(): no key -> the instruction, nothing created")
    check(not os.path.exists(os.path.join(tmp, "nokeys")), "credentials() created nothing")
    import android_keys as keys
    from unittest.mock import patch
    selected = {keys.ENV_STORE: "test-store", keys.ENV_PASS: "test-pass", keys.ENV_ALIAS: "test-alias"}
    with patch.object(keys, "credentials", return_value=selected):
        check(keys.gradle_credentials() == {"SA_KEYSTORE": "test-store", "SA_KEYSTORE_PASS": "test-pass", "SA_KEY_ALIAS": "test-alias"},
              "Gradle receives the selected game's signing credentials under its expected names")


LICENCE_IDS = ("android-sdk-license", "android-sdk-preview-license", "mips-android-sysimage-license",
               "android-googletv-license", "google-gdk-license", "intel-android-extra-license")

STUB = r'''#!/usr/bin/env python3
import sys, os, hashlib
sdk = [a.split("=", 1)[1] for a in sys.argv[1:] if a.startswith("--sdk_root=")][0]
ids = IDS_HERE
lines = sys.stdin.read().split("\n")
def hash_of(lid): return hashlib.sha1(("Terms for %s\nline two" % lid).encode()).hexdigest()
def accepted(lid):
    p = os.path.join(sdk, "licenses", lid)
    return os.path.isfile(p) and hash_of(lid) in open(p).read().split()
pending = [l for l in ids if not accepted(l)]
if not pending:
    print("All SDK package licenses accepted."); sys.exit(0)
print("Loading local repository...   [====] 25%\rComputing updates...   [====] 100%")
print("%d of %d SDK package licenses not accepted." % (len(pending), len(ids)))
print("Review licenses that have not been accepted (y/N)? ", end="")
if lines[0].strip() == "y":
    print()
    for n, lid in enumerate(pending):
        print("License %s:\n---------------------------------------\nTerms for %s\nline two\n---------------------------------------\n\nAccept? (y/N): " % (lid, lid))
        if lines[1 + n].strip() == "y":
            os.makedirs(os.path.join(sdk, "licenses"), exist_ok=True)
            open(os.path.join(sdk, "licenses", lid), "w").write("\n" + hash_of(lid))
'''


def licence_text(lid):
    return "Terms for %s\nline two" % lid


def stand_in_sdk(tmp):
    """A scratch SDK that knows 6 licences. Its sdkmanager lists the ones whose hash is not in <sdk>/licenses/<id> and
    accepts (writes the hash) only what is answered with y, as the real one does. Our 5 packages are 'installed' as
    package.xml files that need android-sdk-license only."""
    sdk = os.path.join(tmp, "sdk")
    bindir = os.path.join(sdk, "cmdline-tools", "latest", "bin")
    os.makedirs(bindir)
    stub = os.path.join(bindir, "sdkmanager")
    with open(stub, "w") as f:
        f.write(STUB.replace("IDS_HERE", repr(LICENCE_IDS)))
    os.chmod(stub, 0o755)
    import android_pins as pins
    for package, _ in pins.SDK_PACKAGES:
        d = os.path.join(sdk, *package.split(";"))
        os.makedirs(d, exist_ok=True)
        with open(os.path.join(d, "package.xml"), "w") as f:
            f.write('<?xml version="1.0"?><repository><license id="android-sdk-license" type="text">%s</license>'
                    '<localPackage path="%s"><uses-license ref="android-sdk-license"/></localPackage></repository>'
                    % (licence_text("android-sdk-license"), package))
    return sdk


def lic_files(sdk):
    d = os.path.join(sdk, "licenses")
    return sorted(os.listdir(d)) if os.path.isdir(d) else []


def licences(tmp):
    import android_pins as pins
    import android_doctor as doc
    # the table in android_pins.py is what each installed package of a real SDK says (read-only), when there is one here
    real = next((p for p in (os.environ.get("ANDROID_HOME"), os.environ.get("ANDROID_SDK_ROOT"),
                             os.path.expanduser("~/Library/Android/sdk"), os.path.expanduser("~/Android/Sdk")) if p and os.path.isdir(p)), None)
    seen = 0
    for package, _ in pins.SDK_PACKAGES:
        xml = doc.package_xml(real, package) if real else None
        if xml:
            seen += 1
            refs = sorted(set(re.findall(r'<uses-license\s+ref="([^"]+)"', xml)))
            check(refs == [pins.SDK_LICENCES[package]], "SDK_LICENCES[%s] is what the installed package.xml says (%s)" % (package, ", ".join(refs)))
    print("     (%d of %d packages read from %s)" % (seen, len(pins.SDK_PACKAGES), real or "no installed SDK"))
    check(set(pins.SDK_LICENCES) == {p for p, _ in pins.SDK_PACKAGES}, "SDK_LICENCES covers exactly the pinned packages")

    # a stand-in SDK knows 6 licences; our packages need 1: exactly that one is pending, and accepting writes exactly that one
    sdk = stand_in_sdk(tmp)
    env = {"ANDROID_HOME": sdk}
    check(doc.needed_licence_ids(sdk) == ["android-sdk-license"], "the packages need android-sdk-license only")
    check(doc.needed_licence_ids(os.path.join(tmp, "nothing-installed")) == ["android-sdk-license"], "a cold install: the table says the same")
    r = tool("android.py", "licences", "--json", env=env)
    d = json.loads(r.stdout)
    check(not d["accepted"] and [p["id"] for p in d["pending"]] == ["android-sdk-license"] and d["pending"][0]["text"] == licence_text("android-sdk-license")
          and d["pending"][0]["title"] == "Terms for android-sdk-license" and d["pending"][0]["length"] == len(licence_text("android-sdk-license")),
          "licences --json: 6 known, exactly 1 pending (id, title, length, text)")
    check(lic_files(sdk) == [], "asking accepted nothing")
    r = tool("android.py", "doctor", "--json", env=env)
    try:
        dd = json.loads(r.stdout)
        lp = dd["licences"]["pending"]
        check([p["id"] for p in lp] == ["android-sdk-license"] and all("text" not in p for p in lp) and "length" in lp[0],
              "doctor --json: the same 1 pending, without the text")
    except (ValueError, KeyError):
        check(False, "doctor --json answered: " + r.stdout[:200] + r.stderr[-200:])
    r = tool("android.py", "setup", "--json", "--progress", "json", env=dict(env, SA_PROGRESS="json"))
    check("licences_pending" in r.stdout or "licences_pending" in r.stderr or r.returncode != 0, "setup without --accept-licenses stops at the licences (or earlier)")
    check(lic_files(sdk) == [], "setup without --accept-licenses accepted nothing")
    r = tool("android.py", "accept-licences", env=env)
    check(r.returncode == 0 and lic_files(sdk) == ["android-sdk-license"], "accept-licences wrote exactly one licence file: " + ", ".join(lic_files(sdk)))
    with open(os.path.join(sdk, "licenses", "android-sdk-license")) as f:
        check(f.read().split() == [hashlib.sha1(licence_text("android-sdk-license").encode()).hexdigest()], "its hash is the SHA-1 of the licence text")
    d = json.loads(tool("android.py", "licences", "--json", env=env).stdout)
    check(d["accepted"] and not d["pending"], "licences --json: nothing pending afterwards")
    # the other five stay open for sdkmanager itself, and --all-licences is the explicit way to accept them
    d = json.loads(tool("android.py", "licences", "--all-licences", "--json", env=env).stdout)
    check(not d["accepted"] and [p["id"] for p in d["pending"]] == [l for l in LICENCE_IDS if l != "android-sdk-license"],
          "--all-licences lists the 5 others")
    r = tool("android.py", "accept-licences", "--all-licences", env=env)
    check(r.returncode == 0 and lic_files(sdk) == sorted(LICENCE_IDS), "--all-licences accepts every licence the SDK knows")


def phone(tmp):
    adb = os.path.join(tmp, "adb")
    with open(adb, "w") as f:
        f.write('''#!/usr/bin/env python3
import sys, os
a = sys.argv[1:]
mode = os.environ.get("FAKE_ADB_MODE", "ok")
open(os.environ["FAKE_ADB_LOG"], "a").write(" ".join(a) + "\\n")
if a[:1] == ["-s"]: a = a[2:]
if a[0] == "devices":
    print("List of devices attached")
    if mode == "unauth": print("ABC123\\tunauthorized usb:1-1 transport_id:1")
    elif mode != "none": print("ABC123\\tdevice usb:1-1 product:x model:Pixel_8 device:y transport_id:1")
    sys.exit(0)
if a[0] == "shell":
    c = a[1]
    if "getprop ro.product.model" in c: print("Pixel 8\\n14\\n34\\narm64-v8a\\nfeature:android.hardware.vulkan.version=4206592"); sys.exit(0)
    if c.startswith("df -k"):
        print("Filesystem 1K-blocks Used Available Use%% Mounted on\\n/dev/x 100000000 1000 %d 1%% /" % (1000 if mode == "full" else 50000000)); sys.exit(0)
    if c.startswith("mkdir -p"): print("ok"); sys.exit(0)
    if c.startswith("stat -c"): print(os.environ.get("FAKE_SIZE", "0")); sys.exit(0)
    sys.exit(0)
if a[0] == "push": print("1 file pushed"); sys.exit(0)
if a[0] == "install":
    if mode == "sig": print("adb: failed to install x.apk: Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE: x]"); sys.exit(1)
    print("Success"); sys.exit(0)
''')
    os.chmod(adb, 0o755)
    pack = os.path.join(tmp, "p.sapack")
    with open(pack, "wb") as f:
        f.write(b"x" * (3 << 20))
    log = os.path.join(tmp, "adb.log")
    base = {"SA_ADB": adb, "FAKE_ADB_LOG": log, "SA_HOME": os.path.join(tmp, "home")}

    def run(mode, *a, size=None):
        open(log, "w").close()
        env = dict(base, FAKE_ADB_MODE=mode, FAKE_SIZE=str(size if size is not None else os.path.getsize(pack)))
        r = tool("android.py", "push-pack", "--out", pack, *a, env=env)
        return r, open(log).read()

    r, _ = run("unauth")
    check(r.returncode != 0 and "Allow" in r.stderr, "an unauthorised phone: told to accept the prompt: " + r.stderr[-120:])
    r, _ = run("none")
    check(r.returncode != 0 and "no phone connected" in r.stderr, "no phone: said so")
    r, lg = run("full")
    check(r.returncode != 0 and "not enough room" in r.stderr and " push " not in lg, "no room on the phone: refused before pushing")
    r, lg = run("ok")
    check(r.returncode == 0 and ".sapack.part" in lg and "mv " in lg and "mkdir -p" in lg, "pushed to a .part name, renamed, folder made: " + r.stderr[-150:])
    r, lg = run("ok", size=5)
    check(r.returncode != 0 and "cut short" in r.stderr, "a short copy on the phone is reported")
    r, lg = run("ok", "--remove")
    check(r.returncode == 0 and "rm -f" in lg and " push " not in lg, "--remove deletes the copy on the phone")
    r, _ = run("ok", "--serial", "NOPE")
    check(r.returncode != 0 and "not connected" in r.stderr, "--serial of a phone that is not there")
    import phone as ph
    check("another key" in ph.human_adb_error("Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE: x]"), "a signature mismatch in plain words")
    check("out of storage" in ph.human_adb_error("write failed: No space left on device"), "no space in plain words")


def tools_version(tmp):
    """Which command-line tools are used: never 23.0 or newer (their sdkmanager no longer reads or accepts licences, issue
    #3), the pinned version first, tools that do not say their version as before."""
    import android_env
    import android_pins as pins
    name = "sdkmanager" + (".bat" if os.name == "nt" else "")

    def tools(sdk, folder, revision):
        b = os.path.join(sdk, "cmdline-tools", folder, "bin")
        os.makedirs(b)
        open(os.path.join(b, name), "w").close()
        if revision:
            with open(os.path.join(sdk, "cmdline-tools", folder, "source.properties"), "w") as f:
                f.write("Pkg.Revision=%s\nPkg.Path=cmdline-tools;%s\n" % (revision, revision))
        return os.path.join(b, name)

    old_path = os.environ.get("PATH", "")
    os.environ["PATH"] = ""  # a computer's own sdkmanager on PATH must not answer for the scratch SDKs
    try:
        sdk = os.path.join(tmp, "new")
        tools(sdk, "latest", "24.0")
        check(android_env.sdkmanager(sdk) is None, "command-line tools 24.0 are not used (setup installs %s)" % pins.CMDLINE_TOOLS_VERSION)
        pinned = tools(sdk, pins.CMDLINE_TOOLS_VERSION, pins.CMDLINE_TOOLS_VERSION)
        check(android_env.sdkmanager(sdk) == pinned, "the pinned command-line tools are used next to newer ones")
        sdk = os.path.join(tmp, "old")
        mine = tools(sdk, "latest", "19.0")
        check(android_env.sdkmanager(sdk) == mine, "a computer's own command-line tools 19.0 are used")
        sdk = os.path.join(tmp, "unknown")
        mine = tools(sdk, "latest", None)
        check(android_env.sdkmanager(sdk) == mine, "command-line tools that do not say their version are used")
        check(int(pins.CMDLINE_TOOLS_VERSION.split(".")[0]) <= pins.CMDLINE_TOOLS_MAX_MAJOR, "the pinned version is one that still asks")
    finally:
        os.environ["PATH"] = old_path


def freshness_descriptors(tmp):
    import freshness
    import games
    ids = games.ids()
    selected = "bully" if "bully" in ids else ids[0]
    game = games.load(selected)
    folder = os.path.join(tmp, "tools", "games")
    os.makedirs(folder)
    name = selected + ".json"
    descriptor = os.path.join(folder, name)
    with open(descriptor, "w", encoding="utf-8") as f:
        f.write(read("tools/games/" + name))
    isolated = games.load(selected, root=tmp)
    inputs = freshness.apk_inputs(isolated)
    check("tools/games/" + name in inputs and all(not p.startswith("tools/games/") or p == "tools/games/" + name for p in inputs),
          "APK inputs use only the selected game's descriptor")
    before = freshness.apk_hash(tmp, game)
    os.makedirs(os.path.join(tmp, "android", ".gradle"))
    with open(os.path.join(tmp, "android", ".gradle", "cache"), "w") as f:
        f.write("local cache")
    check(freshness.apk_hash(tmp, game) == before, "APK hash ignores local Gradle cache")
    with open(descriptor, "a", encoding="utf-8") as f:
        f.write("\n")
    check(freshness.apk_hash(tmp, game) != before, "APK hash includes the selected descriptor in a single-game tree")


def main():
    with tempfile.TemporaryDirectory() as tmp:
        numbers()
        freshness_descriptors(os.path.join(tmp, "freshness"))
        for name, fn in (("k", keys), ("l", licences), ("p", phone), ("t", tools_version)):
            os.makedirs(os.path.join(tmp, name))
            fn(os.path.join(tmp, name))
    print("android_tools_check: %s" % ("%d FAILED" % len(failures) if failures else "all passed"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
