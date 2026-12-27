#!/usr/bin/env python3
"""The phone, from this computer: what the Android build needs, the app and the game pack, the connected phone, and
installing both onto it (the launcher's Mobile page runs this).

    python3 tools/phone.py status [--json]          Android SDK / NDK / CMake / JDK / glslang / adb, the APK and the pack
                                                    (with their pack interface ids: they must match), the phones
    python3 tools/phone.py devices [--json]         connected phones: serial, model, Android version, GPU
    python3 tools/phone.py setup-sdk [--accept-licenses] [--dry-run]
                                                    install the SDK packages the build needs with sdkmanager (NDK
                                                    28.2.13676358, CMake 3.31.5, platform-tools, platform 35, build-tools). Without
                                                    --accept-licenses it only prints the plan and the licence step
    python3 tools/phone.py install [--serial S] [--apk-only | --pack-only] [--dry-run]
                                                    adb install -r the APK and adb push the pack to the app's folder;
                                                    refused when their interface ids differ
    python3 tools/phone.py open [--serial S]        start the app on the phone (adb shell monkey; read-only otherwise)
    python3 tools/phone.py select --platform android|ios --id ID [--name N] | --clear
                                                    remember the device the actions use; `selected [--json]` shows it
    python3 tools/phone.py copy-to DIR              copy the APK and the pack to a folder (a cloud drive, a USB stick)
    python3 tools/phone.py log [--serial S]         adb logcat for the game's lines

SA_ADB replaces adb (tests use a stand-in). Nothing here builds: tools/android.py build (the app) and pack (the pack).
A phone can't compile the game: the pack is always made on a computer, from your disc, and is for your phone only.
"""
import argparse
import glob
import json
import os
import re
import shutil
import subprocess
import sys
import time
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import progress  # noqa: E402  the launcher's @sa progress lines (event / stage / die)
import games  # noqa: E402
games.of_script()  # --game / RECOMP_GAME: its own tools and folders
import sa_paths  # noqa: E402
import android_env  # noqa: E402  where the JDK / SDK are, and installing the missing ones locally

android_env.apply_env()  # a JDK / SDK installed by this project (env/) when the computer's own are not set

import android_pins as pins  # noqa: E402  one list of versions (NDK, CMake, API levels)
NDK_VERSION = pins.NDK_VERSION
CMAKE_VERSION = pins.CMAKE_VERSION
API_LEVEL = pins.COMPILE_SDK  # the SDK platform Gradle compiles against (the lowest installable Android is pins.MIN_SDK)
from app_ids import ANDROID_APP_ID as APP_ID, APK_DEBUG as APK_NAME, APK_RELEASE, PACK_NAME  # noqa: E402
OUT = sa_paths.PATHS["android"]
# approximate downloads (2026), said before anything is installed
SIZES_MB = {"ndk": 700, "cmake": 30, "platform-tools": 15, "platform": 65, "cmdline-tools": pins.CMDLINE_TOOLS_MB, "jdk": pins.JDK_MB}


event = progress.event


def die(msg, code="android_failed"):
    progress.die("phone.py", msg, code, with_log=False)


def sdk_dir():
    return android_env.find_sdk()


def exe(name):
    return name + (".exe" if os.name == "nt" else "")


def sdkmanager(sdk):
    return android_env.sdkmanager(sdk)


def adb_path(sdk=None):
    if os.environ.get("SA_ADB"):
        return os.environ["SA_ADB"]
    sdk = sdk or sdk_dir()
    if sdk and os.path.isfile(os.path.join(sdk, "platform-tools", exe("adb"))):
        return os.path.join(sdk, "platform-tools", exe("adb"))
    return shutil.which("adb")


def java_ok():
    home = os.environ.get("JAVA_HOME")
    java = os.path.join(home, "bin", exe("java")) if home else shutil.which("java")
    if not java or not os.path.isfile(java):
        if sys.platform == "darwin" and os.path.isfile("/usr/libexec/java_home"):
            r = subprocess.run(["/usr/libexec/java_home", "-v", "17+"], capture_output=True, text=True, errors="replace")
            if r.returncode == 0:
                return {"ok": True, "path": r.stdout.strip()}
        return {"ok": False, "path": ""}
    r = subprocess.run([java, "-version"], capture_output=True, text=True, errors="replace")
    text = (r.stderr or r.stdout).splitlines()[0] if (r.stderr or r.stdout) else ""
    ok = '"1.' not in text and any(('"%d' % v) in text for v in range(17, 40))
    return {"ok": ok, "path": java, "version": text}


def glslang():
    """The Vulkan shader compiler the pack build needs: SA_GLSLANG, the one tools/shader_tools.py built for this
    project (macOS), or the system's glslangValidator."""
    if os.environ.get("SA_GLSLANG"):
        return os.environ["SA_GLSLANG"]
    built = os.path.join(sa_paths.PATHS["build"], "build-tools", "shader-tools", "build", "bin", exe("glslang"))
    if os.path.isfile(built):
        return built
    return shutil.which("glslangValidator") or shutil.which("glslang") or ""


def read_abi_file():
    try:
        with open(os.path.join(OUT, "cxx-runtime", "sa_pack_abi.txt"), encoding="utf-8") as f:
            return f.read().strip()
    except OSError:
        return ""


_HEX16 = re.compile(rb"\x10([0-9a-f]{16})\x00")  # a 16-hex-digit string in a dex string table (length byte, text, NUL)


def apk_embedded_abi(path, hint=""):
    """The pack interface id an APK really carries (BuildConfig.SA_PACK_ABI in classes*.dex), "" when it has none.
    The dex has no name next to the value, so the 16-hex strings are collected: the hint (the id of the pack it is to
    be used with) wins when present, else the only one."""
    found = set()
    try:
        with zipfile.ZipFile(path) as z:
            for n in z.namelist():
                if n.startswith("classes") and n.endswith(".dex"):
                    found.update(m.decode() for m in _HEX16.findall(z.read(n)))
    except (OSError, zipfile.BadZipFile):
        return ""
    if hint and hint in found:
        return hint
    return next(iter(found)) if len(found) == 1 else ""


def apk_info(given=None):
    """The app: one chosen (a prebuilt APK from a release: no game code in it) or the one built here."""
    if given:
        if not os.path.isfile(given):
            return {"path": given, "present": False, "prebuilt": True}
        return {"path": os.path.abspath(given), "present": True, "size": os.path.getsize(given),
                "abi": apk_embedded_abi(given, pack_abi_hint()), "prebuilt": True, "time": int(os.path.getmtime(given))}
    # the newest of the release and the debug APK tools/android.py built
    found = [p for p in (os.path.join(OUT, "out", n) for n in (APK_RELEASE, APK_NAME)) if os.path.isfile(p)]
    path = max(found, key=os.path.getmtime) if found else os.path.join(OUT, "out", APK_NAME)
    if not os.path.isfile(path):
        return {"path": path, "present": False}
    # the interface id the APK carries (read from the APK itself: the abi file of the tree next to it can be from another
    # build, which made a matching APK + pack read "DIFFERENT"); the tree's file only when the APK cannot be read
    abi = apk_embedded_abi(path, pack_abi_hint())
    abi_file = os.path.join(OUT, "cxx-runtime", "sa_pack_abi.txt")
    if not abi and os.path.isfile(abi_file) and os.path.getmtime(abi_file) <= os.path.getmtime(path) + 5:
        abi = read_abi_file()
    return {"path": path, "present": True, "size": os.path.getsize(path), "abi": abi, "time": int(os.path.getmtime(path))}


def pack_abi_hint():
    try:
        with zipfile.ZipFile(os.path.join(OUT, "out", PACK_NAME)) as z:
            return json.loads(z.read("pack.json")).get("abi", "")
    except (OSError, KeyError, ValueError, zipfile.BadZipFile):
        return ""


def pack_info():
    path = os.path.join(OUT, "out", PACK_NAME)
    if not os.path.isfile(path):
        return {"path": path, "present": False}
    info = {}
    try:
        with zipfile.ZipFile(path) as z:
            info = json.loads(z.read("pack.json"))
    except (OSError, KeyError, ValueError, zipfile.BadZipFile):
        pass
    return {"path": path, "present": True, "size": os.path.getsize(path), "abi": info.get("abi", ""),
            "source": info.get("source", ""), "time": int(os.path.getmtime(path))}


def _adb(args, serial=None, timeout=20):
    adb = adb_path()
    if not adb:
        return None
    cmd = [adb] + (["-s", serial] if serial else []) + args
    try:
        return subprocess.run(cmd, capture_output=True, text=True, errors="replace", timeout=timeout)
    except (OSError, subprocess.TimeoutExpired):
        return None


ADB_STATES = {
    "unauthorized": "Not authorised: unlock the phone and tap Allow on the USB debugging prompt (tick 'Always allow')",
    "offline": "Offline: unplug the cable and plug it in again; if that does not help, turn USB debugging off and on",
    "no permissions": "This computer may not use the phone (Linux: a udev rule is missing; see developer.android.com/studio/run/device)",
    "recovery": "The phone is in recovery mode: restart it normally",
    "bootloader": "The phone is in its bootloader: restart it normally",
    "authorizing": "Waiting for you to accept the prompt on the phone",
    "connecting": "Still connecting: wait a moment",
}


def _verdict(d):
    """Can this phone run the app, as far as adb can tell (the app's device check decides for real, on the phone)?"""
    if d["state"] != "device":
        return {"ok": False, "text": d["state_reason"]}
    if d.get("sdk") and d["sdk"] < pins.MIN_SDK:
        return {"ok": False, "text": "Android %s is too old: the app needs Android %s (API %d) or newer" % (d["android"], pins.MIN_ANDROID, pins.MIN_SDK)}
    if d.get("abi") and d["abi"] != "arm64-v8a":
        return {"ok": False, "text": "This phone is %s: the game needs a 64-bit ARM (arm64) phone" % d["abi"]}
    if d.get("vulkan") and d["vulkan"] < 0x403000:
        if "adreno" in (d.get("gpu") or "").lower():  # a custom driver (Mesa Turnip) is judged by its own version, in the app
            return {"ok": True, "text": "Installs, but this phone's own Vulkan is %d.%d: the game starts only with a custom GPU driver that has Vulkan 1.3"
                    % (d["vulkan"] >> 22, (d["vulkan"] >> 12) & 0x3ff)}
        return {"ok": False, "text": "The phone's Vulkan is %d.%d: the game needs Vulkan 1.3" % (d["vulkan"] >> 22, (d["vulkan"] >> 12) & 0x3ff)}
    if d.get("sdk") and d["sdk"] < 33:
        return {"ok": True, "text": "Installs, but Android %s usually has no Vulkan 1.3: the app's device check decides" % d["android"]}
    gpu = d.get("gpu") or ""
    if any(f in gpu.lower() for f in ("mali", "immortalis", "xclipse", "powervr")):  # core/display/gpu_pick.cpp isUntestedPhoneGpu
        return {"ok": True, "text": "Installs, but this phone's chip (%s) is not tested: only Snapdragon phones are. The game may be very slow or not start" % gpu}
    return {"ok": True, "text": "Can run the app (the app's own device check has the last word)"}


def devices():
    """[{serial, kind, state, state_reason, model, android, sdk, abi, vulkan, gpu, verdict}] - read-only questions to each phone
    (getprop, pm list features, SurfaceFlinger's GLES line). `kind`: physical | emulator."""
    r = _adb(["devices", "-l"])
    if not r or r.returncode != 0:
        return []
    out = []
    for line in r.stdout.splitlines()[1:]:
        parts = line.split()
        if len(parts) < 2:
            continue
        state = " ".join(p for p in parts[1:] if ":" not in p) or parts[1]
        d = {"serial": parts[0], "kind": "emulator" if parts[0].startswith("emulator-") else "physical", "state": state,
             "state_reason": ADB_STATES.get(state, ""), "model": "", "android": "", "sdk": 0, "abi": "", "vulkan": 0, "gpu": ""}
        for token in parts[1:]:
            if token.startswith("model:") and not d["model"]:
                d["model"] = token[6:].replace("_", " ")
        if d["state"] == "device":
            q = _adb(["shell", "getprop ro.product.model; getprop ro.build.version.release; getprop ro.build.version.sdk; "
                               "getprop ro.product.cpu.abi; pm list features | grep -i vulkan.version"], d["serial"])
            if q and q.returncode == 0:
                lines = [x.strip() for x in q.stdout.splitlines()]
                lines += [""] * 4
                d["model"] = lines[0] or d["model"]
                d["android"] = lines[1]
                d["sdk"] = int(lines[2]) if lines[2].isdecimal() else 0
                d["abi"] = lines[3]
                for extra in lines[4:]:
                    if "vulkan.version=" in extra:
                        try:
                            d["vulkan"] = max(d["vulkan"], int(extra.split("=")[1]))
                        except ValueError:
                            pass
            g = _adb(["shell", "dumpsys SurfaceFlinger | grep -m1 GLES"], d["serial"])
            if g and g.returncode == 0 and "GLES:" in g.stdout:
                # "GLES: Qualcomm, Adreno (TM) 740, OpenGL ES 3.2 ..." -> the vendor and renderer only
                fields = [x.strip() for x in g.stdout.split("GLES:", 1)[1].split(",")]
                d["gpu"] = ", ".join(fields[:2])
        d["verdict"] = _verdict(d)
        out.append(d)
    return out


# ---- the device each platform's actions use ------------------------------------------------------------------------------

def selection_file():
    return os.path.join(sa_paths.PATHS["home"], "device-selection.json")


def selected():
    """{android: {id, name} | None, ios: {id, name} | None}: the devices chosen with `select`."""
    try:
        with open(selection_file(), encoding="utf-8") as f:
            data = json.load(f)
    except (OSError, ValueError):
        data = {}
    return {"android": data.get("android"), "ios": data.get("ios")}


def select(platform, device_id, name=""):
    cur = selected()
    cur[platform] = {"id": device_id, "name": name or device_id} if device_id else None
    os.makedirs(os.path.dirname(selection_file()), exist_ok=True)
    with open(selection_file(), "w", encoding="utf-8") as f:
        json.dump(cur, f, indent=1)
    return cur


def pick_device(serial=None, required=True):
    """The phone an action targets: --serial, else ANDROID_SERIAL, else the remembered one when it is connected, else the
    only one. Dies with a plain message when there is none or the choice is open."""
    serial = serial or os.environ.get("ANDROID_SERIAL")
    found = devices()
    if serial:
        for d in found:
            if d["serial"] == serial:
                if d["state"] != "device":
                    die("%s (%s): %s" % (d["model"] or serial, serial, d["state_reason"] or d["state"]), "device_" + d["state"].replace(" ", "_"))
                return d
        die("the phone %s is not connected (python3 tools/phone.py devices lists them)" % serial, "no_device")
    ready = [d for d in found if d["state"] == "device" and d["kind"] == "physical"] or [d for d in found if d["state"] == "device"]
    mine = (selected().get("android") or {}).get("id")
    if mine:
        for d in ready:
            if d["serial"] == mine:
                return d
    if len(ready) == 1:
        return ready[0]
    if not required:
        return None
    sick = [d for d in found if d["state"] != "device"]
    if not ready and sick:
        d = sick[0]
        die("%s: %s" % (d["model"] or d["serial"], d["state_reason"] or d["state"]), "device_" + d["state"].replace(" ", "_"))
    if not ready:
        die("no phone connected: plug it in with a cable, turn on USB debugging (Settings > About phone > tap Build number "
            "seven times > Developer options) and accept the prompt on the phone", "no_device")
    die("%d phones connected: choose one (--serial %s)" % (len(ready), " or --serial ".join(d["serial"] for d in ready)), "many_devices")


# ---- adb, in plain words ------------------------------------------------------------------------------------------------------

ADB_ERRORS = [
    ("INSTALL_FAILED_UPDATE_INCOMPATIBLE", "The installed app was signed with another key, so it cannot be replaced. Uninstall it on the phone first "
     "(that deletes its saves and settings), or install an APK signed with the same key"),
    ("INSTALL_FAILED_VERSION_DOWNGRADE", "The phone has a newer version of the app. Uninstall it first (that deletes its saves), or build the newer source"),
    ("INSTALL_FAILED_INSUFFICIENT_STORAGE", "The phone is out of storage: free some space (the app needs about 100 MB, the game pack 250 MB more)"),
    ("INSTALL_FAILED_OLDER_SDK", "This Android version is too old for the app (it needs Android " + pins.MIN_ANDROID + " or newer)"),
    ("INSTALL_FAILED_MISSING_FEATURE", "This phone lacks something the app requires (Vulkan 1.3): it cannot run the game"),
    ("INSTALL_FAILED_NO_MATCHING_ABIS", "This phone's processor is not arm64: the game cannot run on it"),
    ("INSTALL_FAILED_USER_RESTRICTED", "The phone refused the install: turn on 'Install via USB' in Developer options and accept any prompt on the screen"),
    ("INSTALL_FAILED_ABORTED", "The install was cancelled on the phone (an Install prompt was declined)"),
    ("INSTALL_FAILED_VERIFICATION", "Play Protect or the phone's verifier stopped the install: choose Install anyway if it asks"),
    ("no devices/emulators found", "No phone is connected: plug it in and turn on USB debugging"),
    ("unauthorized", "The phone has not allowed this computer: unlock it and tap Allow on the USB debugging prompt"),
    ("more than one device", "More than one phone is connected: choose one (--serial)"),
    ("device offline", "The phone is offline: unplug the cable and plug it in again"),
    ("No space left on device", "The phone is out of storage space: free some (the game pack is about 250 MB; the app's own copy needs the same again)"),
    ("Read-only file system", "The phone's storage is read-only right now: restart the phone"),
    ("Permission denied", "The phone does not let adb write there: open the app once on the phone (it creates its folder), then try again"),
    ("No such file or directory", "The app's folder on the phone does not exist yet: open the app once, then try again"),
]


def human_adb_error(text):
    for needle, message in ADB_ERRORS:
        if needle.lower() in (text or "").lower():
            return message
    return ""


def adb_run(cmd, what):
    """Runs an adb command, showing its output; dies with a plain-words message (and adb's last line) on failure."""
    print("[phone] " + " ".join(cmd), flush=True)
    r = subprocess.run(cmd, capture_output=True, text=True, errors="replace")
    text = (r.stdout or "") + (r.stderr or "")
    if text.strip():
        print(text.rstrip(), flush=True)
    if r.returncode != 0 or "Failure [" in text:
        die("%s failed. %s" % (what, human_adb_error(text) or "adb said: " + (text.strip().splitlines() or ["nothing"])[-1]), "adb_failed")
    return text


def free_kb(serial, path):
    """Free kilobytes on the phone's storage that holds `path` (None when df gives nothing readable)."""
    r = _adb(["shell", "df -k %s" % path], serial)
    if not r or r.returncode != 0:
        return None
    rows = [l.split() for l in r.stdout.strip().splitlines() if l.strip()]
    for cols in rows[1:]:
        if len(cols) > 3 and cols[3].isdecimal():
            return int(cols[3])
    return None


def app_files_dir():
    return "/sdcard/Android/data/%s/files" % APP_ID


def ensure_files_dir(serial):
    """Makes the app's folder on the phone when adb may (the app has not been opened yet); True when it is there."""
    folder = app_files_dir()
    adb = adb_path()
    for attempt in range(2):
        r = _adb(["shell", "mkdir -p %s && echo ok" % folder], serial)
        if r and "ok" in (r.stdout or ""):
            return True
        # adb may not write to Android/data (some Android 13+ builds): start the app once, it makes the folder itself
        if attempt == 0 and adb:
            print("[phone] the app's folder is not there yet: starting the app once so it creates it", flush=True)
            subprocess.run([adb, "-s", serial, "shell", "am", "start", "-n", "%s/io.github.batinium.sarecomp.LauncherActivity" % APP_ID],
                           capture_output=True, text=True, errors="replace")
            time.sleep(4)
    return False


def push_pack_to(d, src, remove=False):
    """The pack to the phone, with the checks a person needs: the folder exists, there is room (the copy here, and the
    app's own copy inside), the push is complete before the app can see it. `remove`: delete the copy from the phone's
    storage instead (after the app has imported it: the app keeps its own)."""
    adb, serial = adb_path(), d["serial"]
    if not adb:
        die("adb not found: %s installs it" % games.android_command("setup"), "no_adb")
    dst = "%s/%s" % (app_files_dir(), PACK_NAME)
    if remove:
        adb_run([adb, "-s", serial, "shell", "rm -f %s %s.part" % (dst, dst)], "Removing the pack copy")
        print("[phone] removed the pack copy from the phone's storage (the app keeps its own, imported copy)")
        return
    size = os.path.getsize(src)
    need_kb = int(size * 1.1) // 1024
    sd, data = free_kb(serial, "/sdcard"), free_kb(serial, "/data")
    if sd is not None and sd < need_kb:
        die("not enough room on the phone: %d MB free in its storage, the pack needs %d MB. Free some space and try again"
            % (sd // 1024, need_kb // 1024), "no_space")
    if data is not None and data < need_kb * 1.3:  # the app's own copy: the library plus a temporary one while importing
        die("not enough room for the app's own copy of the pack: %d MB free, about %d MB needed. Free some space and try again"
            % (data // 1024, int(need_kb * 1.3) // 1024), "no_space")
    if not ensure_files_dir(serial):
        die("the app's folder on the phone does not exist and adb could not make it: open the app on the phone once, then run "
            "this again (or copy the pack to the phone by hand and pick it in the app)", "no_app_folder")
    adb_run([adb, "-s", serial, "push", src, dst + ".part"], "Copying the pack")
    adb_run([adb, "-s", serial, "shell", "mv %s.part %s" % (dst, dst)], "Finishing the copy")
    r = _adb(["shell", "stat -c %%s %s" % dst], serial)
    got = (r.stdout.strip() if r and r.returncode == 0 else "")
    if got.isdecimal() and int(got) != size:
        die("the copy on the phone is %s bytes, the pack is %d: the transfer was cut short, try again" % (got, size), "push_incomplete")
    print("[phone] pushed. Open the app: its launcher imports the pack when it starts. Afterwards the copy on the phone's "
          "storage can go: " + games.android_command("push-pack --remove"))


def status(apk_path=None):
    sdk = sdk_dir()
    ndk = bool(sdk) and os.path.isdir(os.path.join(sdk, "ndk", NDK_VERSION))
    cmake = bool(sdk) and os.path.isfile(os.path.join(sdk, "cmake", CMAKE_VERSION, "bin", exe("cmake")))
    apk, pack = apk_info(apk_path), pack_info()
    match = None
    if apk.get("abi") and pack.get("abi"):
        match = apk["abi"] == pack["abi"]
    missing = []
    java = java_ok()
    if not java["ok"]:
        missing.append("jdk")
    if not sdk:
        missing.append("sdk")
    else:
        if not ndk:
            missing.append("ndk")
        if not cmake:
            missing.append("cmake")
    gl = glslang()  # not "missing" when absent: tools/android.py builds it for this project the first time (about a minute)
    return {"sdk": sdk or "", "sdkmanager": sdkmanager(sdk) or "", "ndk": ndk, "cmake": cmake, "java": java,
            "glslang": gl, "glslang_auto": not gl, "adb": adb_path(sdk) or "", "apk": apk, "pack": pack, "abi_match": match,
            "missing": missing, "download_mb": sum(SIZES_MB.get(m, 0) for m in missing if m != "sdk")
            + (SIZES_MB["cmdline-tools"] + SIZES_MB["ndk"] + SIZES_MB["cmake"] + SIZES_MB["platform-tools"]
               + SIZES_MB["platform"] if "sdk" in missing else 0),
            "out": OUT, "devices": devices(), "ios": {"available": False, "reason": IOS_REASON}}


IOS_REASON = ("iPhone / iPad apps are built on a Mac with Xcode by tools/ios.py (the launcher's Mobile page); see docs/IOS.md.")


def setup_sdk(accept, dry_run):
    """The launcher's Mobile page setup: the plan without --accept-licenses, the install with it (tools/android_doctor.py)."""
    import android_doctor
    return android_doctor.setup(accept, dry_run or not accept)


def install(serial, apk_only, pack_only, dry_run, apk_path=None):
    apk, pack = apk_info(apk_path), pack_info()
    want_apk, want_pack = not pack_only, not apk_only
    if want_apk and not apk["present"]:
        die("no app yet (%s): build it first (%s)" % (apk["path"], games.android_command("build")), "no_apk")
    if want_pack and not pack["present"]:
        die("no game pack yet (%s): prepare it first (%s)" % (pack["path"], games.android_command("pack")), "no_pack")
    if want_apk and want_pack and apk.get("abi") and pack.get("abi") and apk["abi"] != pack["abi"]:
        die("the app (interface %s) and the pack (interface %s) are from different versions: prepare the pack again "
            "with this source" % (apk["abi"], pack["abi"]), "pack_mismatch")
    d = pick_device(serial)
    adb = adb_path()
    if not adb:
        die("adb not found: %s installs it" % games.android_command("setup"), "no_adb")
    verdict = d.get("verdict") or {}
    print("[phone] %s (Android %s%s): %s" % (d["model"] or d["serial"], d["android"] or "?", ", " + d["gpu"] if d["gpu"] else "",
                                         verdict.get("text", "")))
    if want_apk and verdict and not verdict.get("ok") and d["state"] == "device":
        die("this phone cannot run the app: " + verdict["text"], "device_unsupported")
    cmds = []
    if want_apk:
        cmds.append([adb, "-s", d["serial"], "install", "-r", "--user", "0", apk["path"]])  # never into a work or cloned profile
    if want_pack:
        cmds.append(["push-pack", pack["path"]])
    if dry_run:
        for c in cmds:
            print("[phone] would run: " + " ".join(c))
        event(result="dry_run", device=d, commands=cmds)
        return 0
    if want_apk:
        adb_run(cmds[0], "Installing the app")
    if want_pack:
        push_pack_to(d, pack["path"])
    event(result="ok", device=d, commands=cmds)
    print("[phone] done: open the app on the phone; it imports the pack when it starts")
    return 0


def copy_to(folder):
    os.makedirs(folder, exist_ok=True)
    copied = []
    for info in (apk_info(), pack_info()):
        if info["present"]:
            dst = os.path.join(folder, os.path.basename(info["path"]))
            shutil.copy2(info["path"], dst)
            copied.append(dst)
    if not copied:
        die("nothing to copy yet: build the app or prepare the pack first", "no_pack")
    for c in copied:
        print("[phone] copied " + c)
    print("[phone] the pack is made from your disc: keep that folder private")
    event(result="ok", copied=copied)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game", help="before the command: sa (San Andreas, the default), bully or stories")
    ap.add_argument("--title", help="before the command: stories: which city's pack, vcs or lcs")
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("status")
    s.add_argument("--json", action="store_true")
    s.add_argument("--apk", help="a prebuilt APK (default: the one built here)")
    d = sub.add_parser("devices")
    d.add_argument("--json", action="store_true")
    k = sub.add_parser("setup-sdk")
    k.add_argument("--accept-licenses", action="store_true")
    k.add_argument("--dry-run", action="store_true")
    i = sub.add_parser("install")
    i.add_argument("--serial")
    i.add_argument("--apk-only", action="store_true")
    i.add_argument("--pack-only", action="store_true")
    i.add_argument("--dry-run", action="store_true")
    i.add_argument("--apk", help="a prebuilt APK (default: the one built here)")
    c = sub.add_parser("copy-to")
    c.add_argument("folder")
    lg = sub.add_parser("log")
    lg.add_argument("--serial")
    op = sub.add_parser("open", help="start the app on the phone")
    op.add_argument("--serial")
    sl = sub.add_parser("select", help="remember the device the Mobile page's actions use")
    sl.add_argument("--platform", choices=("android", "ios"), required=True)
    sl.add_argument("--id", help="the phone's adb serial / the iPhone's id (UDID)")
    sl.add_argument("--name", default="")
    sl.add_argument("--clear", action="store_true")
    sl.add_argument("--json", action="store_true")
    se = sub.add_parser("selected", help="the remembered devices")
    se.add_argument("--platform", choices=("android", "ios"))
    se.add_argument("--json", action="store_true")
    a = ap.parse_args(argv)
    if a.cmd == "open":
        d = pick_device(a.serial)
        r = _adb(["shell", "monkey", "--pct-syskeys", "0", "-p", APP_ID, "-c", "android.intent.category.LAUNCHER", "1"], d["serial"], timeout=30)
        if not r or r.returncode != 0 or "No activities found" in (r.stdout + r.stderr):
            die("the app is not on the phone yet: install it first", "no_app")
        print("[phone] started the app on %s" % (d["model"] or d["serial"]))
        event(result="ok", device=d)
        return
    if a.cmd == "select":
        if not a.clear and not a.id:
            die("select needs --id (or --clear)", "usage")
        cur = select(a.platform, None if a.clear else a.id, a.name)
        event(result="ok", selected=cur)
        print(json.dumps(cur) if a.json else "%s: %s" % (a.platform, (cur[a.platform] or {}).get("name", "none")))
        return
    if a.cmd == "selected":
        cur = selected()
        # still there? (the launcher greys a remembered device that is not connected)
        if cur.get("android"):
            cur["android"]["present"] = any(x["serial"] == cur["android"]["id"] and x["state"] == "device" for x in devices())
        if a.platform:
            cur = {a.platform: cur.get(a.platform)}
        print(json.dumps(cur) if a.json else "\n".join("%s: %s" % (k, (v or {}).get("name", "none")) for k, v in cur.items()))
        return
    if a.cmd == "status":
        st = status(a.apk)
        event(result="ok", **st)
        if a.json:
            print(json.dumps(st))
        else:
            print("sdk        %s (NDK %s, CMake %s)" % (st["sdk"] or "missing", "ok" if st["ndk"] else "missing",
                                                       "ok" if st["cmake"] else "missing"))
            print("jdk        %s" % ("ok" if st["java"]["ok"] else "missing (17+)"))
            print("glslang    %s" % (st["glslang"] or "missing"))
            print("apk        %s" % (st["apk"]["path"] if st["apk"]["present"] else "not built"))
            print("pack       %s" % (st["pack"]["path"] if st["pack"]["present"] else "not prepared"))
            print("interface  %s" % {True: "match", False: "DIFFERENT", None: "unknown"}[st["abi_match"]])
            for dv in st["devices"]:
                print("phone      %s %s Android %s %s" % (dv["serial"], dv["model"], dv["android"], dv["gpu"]))
            print("ios        not available: " + IOS_REASON)
    elif a.cmd == "devices":
        ds = devices()
        print(json.dumps(ds) if a.json else "\n".join("%s %s %s" % (x["serial"], x["model"], x["state"]) for x in ds) or "none")
    elif a.cmd == "setup-sdk":
        sys.exit(setup_sdk(a.accept_licenses, a.dry_run))
    elif a.cmd == "install":
        sys.exit(install(a.serial, a.apk_only, a.pack_only, a.dry_run, a.apk))
    elif a.cmd == "copy-to":
        copy_to(a.folder)
    elif a.cmd == "log":
        adb = adb_path() or die("adb not found", "no_adb")
        subprocess.run([adb, "-s", pick_device(a.serial)["serial"]] + ["logcat", "-s", "sa", "SDL", "SDL/APP", "AndroidRuntime", "DEBUG"])


if __name__ == "__main__":
    main()
