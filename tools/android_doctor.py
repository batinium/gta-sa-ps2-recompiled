#!/usr/bin/env python3
"""What the Android build needs, what is missing and how to fix it: for people (text) and for the launcher (--json).

Run through tools/android.py:

    python3 tools/android.py doctor [--json]              every tool and package with its state, the exact command that fixes
                                                          each missing one, the phones that are connected (read-only adb)
    python3 tools/android.py licences [--json] [--all-licences]
                                                          the Android SDK licences our packages need and that are not accepted
                                                          yet: id, title and full text (--all-licences: every one the SDK knows)
    python3 tools/android.py accept-licences [--all-licences]
                                                          accept them: writes only those licences' hashes into <sdk>/licenses/
                                                          (call it only after the person has read and agreed)
    python3 tools/android.py setup [--json] [--progress json] [--accept-licenses] [--dry-run]
                                                          install everything missing, locally (JDK, SDK command-line tools,
                                                          the SDK packages, the pinned source dependencies, Gradle). Without
                                                          accepted licences it stops with `licences_pending` and installs no
                                                          SDK package. Safe to run again: it only does what is missing

Progress with --progress json: `@sa {...}` lines (stage / title, progress / total, result, error) on stdout, as everywhere in
tools/. The JDK and the SDK go to <android>/env (tools/android_env.py); nothing is installed system-wide.
"""
import glob
import hashlib
import html
import json
import os
import re
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import progress  # noqa: E402  the launcher's @sa progress lines (event / stage / die)
import android_deps  # noqa: E402
import android_env  # noqa: E402
import android_keys  # noqa: E402
import android_pins as pins  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = ".exe" if os.name == "nt" else ""


event = progress.event


def exe_path(name):
    return name + EXE


def java_state():
    home = os.environ.get("JAVA_HOME")
    java = os.path.join(home, "bin", exe_path("java")) if home else shutil.which("java")
    if not java and sys.platform == "darwin" and os.path.isfile("/usr/libexec/java_home"):
        r = subprocess.run(["/usr/libexec/java_home", "-v", "%d+" % pins.JDK_MAJOR], capture_output=True, text=True)
        if r.returncode == 0:
            cand = os.path.join(r.stdout.strip(), "bin", "java")
            java = cand if os.path.isfile(cand) else None
    if not java or not os.path.isfile(java):
        return False, "no Java found"
    r = subprocess.run([java, "-version"], capture_output=True, text=True)
    text = ((r.stderr or r.stdout).splitlines() or [""])[0]
    m = re.search(r'"(\d+)', text)
    major = int(m.group(1)) if m and not text.split('"')[1].startswith("1.") else 0
    return major >= pins.JDK_MAJOR, text.strip() or java


def sdk_package_present(sdk, package):
    if not sdk:
        return False
    kind, _, ver = package.partition(";")
    if kind == "platform-tools":
        return os.path.isfile(os.path.join(sdk, "platform-tools", exe_path("adb")))
    if kind == "platforms":
        return os.path.isfile(os.path.join(sdk, "platforms", ver, "android.jar"))
    if kind == "build-tools":
        return os.path.isfile(os.path.join(sdk, "build-tools", ver, exe_path("aapt2")))
    if kind == "ndk":
        return os.path.isfile(os.path.join(sdk, "ndk", ver, "source.properties"))
    if kind == "cmake":
        return os.path.isfile(os.path.join(sdk, "cmake", ver, "bin", exe_path("cmake")))
    return False


def gradle_state():
    """(ready, detail): a prefetched distribution, or one in Gradle's own cache, or it is downloaded (SHA-256 checked)."""
    if android_deps.gradle_zip(fetch=False):
        return True, "Gradle %s (prefetched, SHA-256 checked)" % pins.GRADLE_VERSION
    dists = glob.glob(os.path.join(os.path.expanduser("~"), ".gradle", "wrapper", "dists", "gradle-%s-bin" % pins.GRADLE_VERSION, "*", "gradle-*"))
    if dists:
        return True, "Gradle %s (in ~/.gradle)" % pins.GRADLE_VERSION
    return False, "Gradle %s is not downloaded yet (the build fetches it, SHA-256 checked, or tools/android.py setup)" % pins.GRADLE_VERSION


def _strip(text):
    """sdkmanager's progress bars use carriage returns: keep only the lines that were finished."""
    return "\n".join(line.split("\r")[-1] for line in text.replace("\r\n", "\n").split("\n"))


def package_xml(sdk, package):
    """The text of an installed package's package.xml (read-only), or None."""
    path = os.path.join(sdk or "", *package.split(";"), "package.xml")
    try:
        with open(path, encoding="utf-8") as f:
            return f.read()
    except OSError:
        return None


def needed_licence_ids(sdk=None):
    """The licence ids our pinned SDK packages are under: from each installed package's package.xml (`<uses-license ref>`),
    and for a package that is not installed yet from the table in android_pins.py."""
    ids = set()
    for package, _ in pins.SDK_PACKAGES:
        xml = package_xml(sdk, package)
        refs = re.findall(r'<uses-license\s+ref="([^"]+)"', xml) if xml else []
        ids.update(refs or [pins.SDK_LICENCES[package]])
    return sorted(ids)


def licence_text_from_packages(sdk, lid):
    """The exact text of a licence as an installed package carries it (the text whose SHA-1 the SDK tools check), or None."""
    for package, _ in pins.SDK_PACKAGES:
        xml = package_xml(sdk, package)
        m = re.search(r'<license\s+id="%s"[^>]*>(.*?)</license>' % re.escape(lid), xml or "", re.S)
        if m:
            return html.unescape(m.group(1)).strip()
    return None


def licence_hash(text):
    return hashlib.sha1(text.strip().encode("utf-8")).hexdigest()


def licence_entry(lid, text):
    text = text.strip()
    return {"id": lid, "title": (text.splitlines() or [""])[0].strip(), "length": len(text), "text": text}


def licences(sdk=None, all_licences=False):
    """{known, accepted, pending: [{id, title, length, text}]}: the licences OUR packages need (android_pins.SDK_LICENCES) that
    are not accepted yet; with all_licences every licence the SDK knows. Asks sdkmanager, answering every question about
    accepting with no, so nothing is accepted. The first question (are there any?) is answered no; only when there are, a
    second run answers yes to "review" and no to each licence, to read the texts."""
    manager = android_env.sdkmanager(sdk)
    if not manager:
        return {"known": False, "accepted": False, "pending": [], "reason": "the SDK command-line tools are not installed yet"}
    sdk = sdk or android_env.find_sdk()
    cmd = [manager, "--sdk_root=" + sdk, "--licenses"]
    r = subprocess.run(cmd, input="n\n" * 40, capture_output=True, text=True, timeout=240)
    out = _strip(r.stdout)
    if "All SDK package licenses accepted" in out:
        return {"known": True, "accepted": True, "pending": []}
    if "not accepted" not in out:
        # what it said on stderr too: the Java errors and the newer tools' "--licenses is no longer needed" go there
        said = " ".join((out.strip() + "\n" + _strip(r.stderr or "").strip()).split())
        return {"known": False, "accepted": False, "pending": [], "reason": "sdkmanager could not be asked (%s, exit code %d): %s"
                % (manager, r.returncode, said[-300:] or "it printed nothing")}
    out = _strip(subprocess.run(cmd, input="y\n" + "n\n" * 40, capture_output=True, text=True, timeout=240).stdout)
    needed = None if all_licences else set(needed_licence_ids(sdk))
    pending = []
    for m in re.finditer(r"License\s+([\w\-]+):\s*\n-{5,}\s*\n(.*?)\n-{5,}\s*\n+\s*Accept\?", out, re.S):
        if needed is None or m.group(1) in needed:
            pending.append(licence_entry(m.group(1), licence_text_from_packages(sdk, m.group(1)) or m.group(2)))
    return {"known": True, "accepted": not pending, "pending": pending}


def accept_licences(sdk=None, all_licences=False):
    """Writes the SHA-1 of each pending licence's text into <sdk>/licenses/<id> (what `sdkmanager --licenses` does for a
    licence you answer yes to): only the licences our packages need, or with all_licences every one the SDK knows. Others
    are never touched. True when nothing needed is pending afterwards."""
    manager = android_env.sdkmanager(sdk)
    if not manager:
        raise android_env.InstallError("the SDK command-line tools are not installed yet: tools/android.py setup")
    sdk = sdk or android_env.find_sdk()
    todo = licences(sdk, all_licences)
    if not todo["known"]:
        raise android_env.InstallError(todo.get("reason") or "the licences could not be read")
    folder = os.path.join(sdk, "licenses")
    os.makedirs(folder, exist_ok=True)
    for lic in todo["pending"]:
        path = os.path.join(folder, lic["id"])
        digest = licence_hash(lic["text"])
        old = ""
        if os.path.isfile(path):
            with open(path, encoding="utf-8") as f:
                old = f.read()
        if digest not in old.split():
            with open(path, "w", encoding="utf-8") as f:
                f.write((old.rstrip("\n") if old else "") + "\n" + digest)
    return licences(sdk, all_licences)["accepted"]


def public_licences(lic):
    """The licences as the doctor reports them: id, title and length, not the texts (`licences --json` has those)."""
    return dict(lic, pending=[{k: p[k] for k in ("id", "title", "length")} for p in lic["pending"]])


def item(item_id, name, ok, detail, fix=None, mb=0, needs_licence=False):
    return {"id": item_id, "name": name, "ok": bool(ok), "detail": detail,
            "fix": None if ok else {"command": fix or "", "download_mb": mb, "needs_licence": needs_licence}}


def report(with_phones=True, check_licences=True, all_licences=False):
    sdk = android_env.find_sdk()
    setup_cmd = "python3 tools/android.py setup"
    items = []
    j_ok, j_detail = java_state()
    items.append(item("jdk", "Java %d+ (JDK)" % pins.JDK_MAJOR, j_ok, j_detail, setup_cmd, pins.JDK_MB))
    has_manager = bool(android_env.sdkmanager(sdk))
    items.append(item("sdk", "Android SDK command-line tools", has_manager,
                      (sdk or "no SDK folder") + ("" if has_manager else ": sdkmanager not found"), setup_cmd, pins.CMDLINE_TOOLS_MB))
    for package, mb in pins.SDK_PACKAGES:
        present = sdk_package_present(sdk, package)
        items.append(item("sdk:" + package, package, present, "installed" if present else "not installed",
                          setup_cmd, mb, needs_licence=True))
    lic = licences(sdk, all_licences) if (check_licences and has_manager and j_ok) else {"known": False, "accepted": False, "pending": []}
    if check_licences:
        items.append(item("licences", "Android SDK licences", lic["accepted"],
                          "accepted" if lic["accepted"] else ("%d to accept" % len(lic["pending"]) if lic["known"] else
                                                              lic.get("reason") or "not checked: Java or the command-line tools are missing"),
                          "python3 tools/android.py licences  (read them), then python3 tools/android.py accept-licences"))
    g_ok, g_detail = gradle_state()
    items.append(item("gradle", "Gradle %s" % pins.GRADLE_VERSION, g_ok, g_detail, setup_cmd, 130))
    present = sum(1 for n, _, c in android_deps.all_items() if android_deps.find(n, c))
    total = len(android_deps.all_items())
    items.append(item("deps", "Source dependencies at their pinned commits", present == total,
                      "%d of %d fetched" % (present, total), setup_cmd, 40))
    items.append(item("git", "git", bool(shutil.which("git")), shutil.which("git") or "not found",
                      "install git (https://git-scm.com/downloads)"))
    sh_ok = bool(shutil.which("sh")) and bool(shutil.which("make"))
    items.append(item("sh_make", "POSIX sh and make (FFmpeg is built from source)", sh_ok,
                      "found" if sh_ok else "sh / make not found",
                      "on Windows install Git for Windows; on macOS run: xcode-select --install; on Linux: install build-essential"))
    items.append(item("cmake_host", "A C++ compiler and CMake on this computer (builds the shader compiler once)",
                      bool(shutil.which("cmake")) or bool(sdk and glob.glob(os.path.join(sdk, "cmake", "*", "bin", "cmake" + EXE))),
                      shutil.which("cmake") or "found in the SDK", "install CMake and a C++ compiler (macOS: xcode-select --install)"))
    key = android_keys.status()
    items.append({"id": "release_key", "name": "Release key (only for an APK to hand out)", "ok": key["exists"] and key["password_available"],
                  "optional": True, "detail": ("%s, certificate %s" % (key["keystore"], key["fingerprint_sha256"][:23] + "...")) if key["exists"]
                  else "none yet: only needed for `build --release`",
                  "fix": None if key["exists"] and key["password_available"] else {"command": "python3 tools/android.py keygen --auto", "download_mb": 0, "needs_licence": False}})
    adb = shutil.which("adb") or (os.path.join(sdk, "platform-tools", "adb" + EXE) if sdk else "")
    phones = []
    if with_phones and adb and os.path.isfile(adb):
        import phone
        phones = phone.devices()
    missing = [i["id"] for i in items if not i["ok"] and not i.get("optional")]
    mb = sum(i["fix"]["download_mb"] for i in items if i["fix"] and not i["ok"] and not i.get("optional"))
    return {"ok": not missing, "min_sdk": pins.MIN_SDK, "target_sdk": pins.TARGET_SDK, "items": items, "missing": missing,
            "download_mb": mb, "licences": public_licences(lic), "phones": phones, "sdk": sdk or "", "os": sys.platform,
            "fix_all": setup_cmd + (" --accept-licenses" if any(not i["ok"] and i["id"] == "licences" or (i["fix"] or {}).get("needs_licence")
                                                                   for i in items) else "")}


def print_report(r):
    for i in r["items"]:
        mark = "ok     " if i["ok"] else ("optional" if i.get("optional") else "MISSING")
        print("%-8s %-52s %s" % (mark, i["name"], i["detail"]))
        if not i["ok"] and i["fix"] and i["fix"]["command"]:
            print("         fix: " + i["fix"]["command"])
    for p in r["phones"]:
        print("phone    %s  %s  Android %s (API %s)  %s" % (p["serial"], p.get("model") or "?", p.get("android") or "?",
                                                           p.get("sdk") or "?", p.get("verdict", {}).get("text", "")))
    if r["ok"]:
        print("Everything the build needs is there.")
    else:
        print("About %d MB to download. One command: %s" % (r["download_mb"], r["fix_all"]))


def setup(accept=False, dry_run=False, all_licences=False):
    """Installs what `report` finds missing. Returns 0, or an exit code after an `error` event."""
    def fail(code, message, **extra):
        event(error=code, message=message, **extra)
        print("android.py setup: " + message, file=sys.stderr)
        return 1

    before = report(with_phones=False, check_licences=False)
    event(stage="plan", title="Checking what is missing", missing=before["missing"], download_mb=before["download_mb"])
    if dry_run:
        event(result="plan", missing=before["missing"], download_mb=before["download_mb"])
        print("Would install: %s (about %d MB)" % (", ".join(before["missing"]) or "nothing", before["download_mb"]))
        return 0
    try:
        if not java_state()[0]:
            android_env.install_jdk()
            android_env.apply_env()
        sdk = android_env.find_sdk() or android_env.SDK_DIR
        if not android_env.sdkmanager(sdk):
            sdk = android_env.install_sdk_tools(sdk if os.path.isdir(sdk) else None)
            android_env.apply_env()
        sdk = android_env.find_sdk() or sdk
        todo = [p for p, _ in pins.SDK_PACKAGES if not sdk_package_present(sdk, p)]
        if todo:
            lic = licences(sdk, all_licences)
            if not lic["accepted"]:
                if not accept:
                    return fail("licences_pending", "the Android SDK licences must be accepted first: python3 tools/android.py "
                                "licences shows them, then run setup again with --accept-licenses",
                                licences=[l["id"] for l in lic["pending"]])
                event(stage="licences", title="Accepting the Android SDK licences")
                if not accept_licences(sdk, all_licences):
                    return fail("licences_failed", "the licences could not be accepted: run `sdkmanager --licenses` by hand (it asks about licences our packages do not need too)")
            manager = android_env.sdkmanager(sdk)
            for n, package in enumerate(todo):
                event(stage="sdk_" + package, title="Installing " + package, progress=n, total=len(todo) + 2)
                print("[setup] sdkmanager %s" % package, flush=True)
                r = subprocess.run([manager, "--sdk_root=" + sdk, package], input="y\n" * 5, text=True)
                if r.returncode != 0 or not sdk_package_present(sdk, package):
                    return fail("sdk_package_failed", "sdkmanager could not install %s: run setup again, it continues" % package,
                                package=package)
        event(stage="deps", title="Fetching the source dependencies (pinned commits)", progress=len(todo), total=len(todo) + 2)
        android_deps.fetch_all(os.path.join(android_deps.OUT, "deps"))
    except android_env.InstallError as e:
        return fail("install_failed", str(e))
    except android_deps.DepError as e:
        return fail("dependency_failed", str(e))
    except subprocess.TimeoutExpired:
        return fail("timeout", "sdkmanager did not answer: run setup again")
    after = report(with_phones=False)
    event(result="ok" if after["ok"] else "incomplete", missing=after["missing"])
    print("Setup finished. " + ("Everything is there." if after["ok"] else "Still missing: " + ", ".join(after["missing"])))
    return 0 if after["ok"] else 1


def main_licences(as_json, all_licences=False):
    r = licences(all_licences=all_licences)
    if as_json:
        print(json.dumps(r))
    elif r["accepted"]:
        print("All Android SDK licences are accepted.")
    else:
        for l in r["pending"]:
            print("== %s ==\n%s\n" % (l["id"], l["text"]))
        print(r.get("reason") or "Accept them with: python3 tools/android.py accept-licences")
    return 0 if r["accepted"] else 1
