#!/usr/bin/env python3
"""Builds the iOS / iPadOS app (docs/IOS.md) on a Mac, signs it with your own Apple ID, installs and runs it.

    python3 tools/ios.py setup                    checks Xcode, your signing identity, a provisioning profile and the
                                                  connected device, says how to fix what is missing, and writes the
                                                  local settings (build/ios/local.json: team, bundle id, device)
    python3 tools/ios.py setup --provision        also lets Xcode create this app's provisioning profile (it registers
                                                  the app id and the device with your team; asks for nothing else)
    python3 tools/ios.py build                    the app for a device: the recompiled game (generated-sa/) inside,
                                                  signed -> build/ios/out/GTASARecompiled.app
    python3 tools/ios.py build --simulator        the same for the iOS Simulator (arm64), not signed for a device
    python3 tools/ios.py build --opt quick        the build without LTO, for trying changes: a much shorter link, a little slower game (--opt lto is
                                                  the default; --no-lto is the same as --opt quick)
    python3 tools/ios.py build --no-lto           the old build without LTO (ThinLTO is the default; this one builds in build/ios/device-nolto -> out-nolto)
    python3 tools/ios.py build --legacy-launcher  the app with the old UIKit launcher (retired) instead of the shared C++ one
    python3 tools/ios.py install                  installs the signed app on the device (devicectl)
    python3 tools/ios.py run [--console]          starts it on the device (--console: its output here until it ends)
    python3 tools/ios.py run --simulator          installs and starts the simulator build in the booted simulator
    python3 tools/ios.py log [--follow]           copies Documents/logs/game.log off the device and prints it
    python3 tools/ios.py push-disc ISO            copies a disc image into the app's Documents (instead of choosing
                                                  it in the app; about a minute over USB-C for 4.5 GB)
    python3 tools/ios.py icons [--out DIR]        writes the app icon at every size iOS asks for (default build/ios/icons;
                                                  needs no Xcode, no device): a check of what build puts in the app
    python3 tools/ios.py devices                  the devices Xcode sees (paired, connected)

    --device <udid|name>   the device (default: the one in build/ios/local.json, else the only one connected)
    --generated DIR        the recompiled code (default generated-sa/ee)
    --progress json        progress and result events for the launcher, one '@sa {...}' line each

The app contains the code recompiled from YOUR disc: iOS only runs code signed together with the app, so the game is
linked into the app itself (no separate pack). Build it on your own Mac, install it on your own device, never share
the .app, and there is no .ipa export: the game is inside the app, so nobody else may have it (docs/SIDELOAD.md and
docs/IOS.md say how someone else builds their own). Needs Xcode (27 or newer tested) with an Apple ID signed in (Xcode > Settings >
Accounts), CMake 3.21+, Ninja and Python 3. Nothing here stores your team, certificate or device in the repository:
build/ios/local.json is this machine's only.
"""
import argparse
import glob
import json
import os
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import progress  # noqa: E402  the launcher's @sa progress lines (event / stage / die)
import pngio  # noqa: E402  PNG writer (tools/pngio.py)
OUT = os.path.join(ROOT, "build", "ios")
LOCAL = os.path.join(OUT, "local.json")
APP_NAME = "GTASARecompiled.app"
EXECUTABLE = "GTASARecompiled"
SDL_TAG = "release-3.4.18"  # src/platform/CMakeLists.txt
MIN_IOS = "16.0"
from app_ids import IOS_BUNDLE_PREFIX as DEFAULT_BUNDLE  # noqa: E402  + ".<your team id>" (an app id is unique across all teams)
PROFILE_DIRS = ("~/Library/Developer/Xcode/UserData/Provisioning Profiles", "~/Library/MobileDevice/Provisioning Profiles")
# what the app asks for beyond the basics, when the profile allows it (docs/IOS.md "Memory")
WANTED_ENTITLEMENTS = ("com.apple.developer.kernel.increased-memory-limit",
                       "com.apple.developer.kernel.extended-virtual-addressing")



# --- output -------------------------------------------------------------------------------------------------------

def die(msg, code="ios_failed", log=None):
    progress.die("ios.py", msg, code, log)


event = progress.event


def stage(stage_id, title):
    progress.stage("ios", stage_id, title)


def run(cmd, check=True, **kw):
    print("+ " + " ".join(cmd), flush=True)
    r = subprocess.run(cmd, **kw)
    if check and r.returncode != 0:
        die("failed (%d): %s" % (r.returncode, " ".join(cmd[:3])))
    return r


def capture(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    return r.returncode, r.stdout, r.stderr


def programs(download=True):
    """{"cmake": path, "ninja": path} as the desktop build picks them (tools/toolchain.py build_tools): by full path,
    because an app started from Finder (and a plain Terminal without Homebrew) has neither on PATH."""
    import toolchain as tc
    return tc.build_tools(dict(os.environ), download=download)


# --- local settings (never in git) --------------------------------------------------------------------------------

def load_local():
    try:
        with open(LOCAL, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def save_local(cfg):
    os.makedirs(OUT, exist_ok=True)
    with open(LOCAL, "w", encoding="utf-8") as f:
        json.dump(cfg, f, indent=2)


# --- Xcode, identities, profiles, devices --------------------------------------------------------------------------

def xcode_version():
    code, out, _ = capture(["xcodebuild", "-version"])
    if code != 0:
        return None
    m = re.search(r"Xcode (\d+(?:\.\d+)*)", out)
    return m.group(1) if m else None


def identities():
    """[(sha1, name, team)] for the Apple Development identities in the keychain (team: the certificate's OU)."""
    code, out, _ = capture(["security", "find-identity", "-v", "-p", "codesigning"])
    found = []
    for sha1, name in re.findall(r'\d+\) ([0-9A-F]{40}) "([^"]+)"', out):
        if not name.startswith(("Apple Development", "iPhone Developer")):
            continue
        team = None
        code, pem, _ = capture(["security", "find-certificate", "-c", name, "-Z", "-p"])
        for block in pem.split("SHA-1 hash: ")[1:]:
            if block.startswith(sha1):
                cert = block[block.index("-----BEGIN"):]
                r = subprocess.run(["openssl", "x509", "-noout", "-subject"], input=cert, capture_output=True, text=True)
                m = re.search(r"OU\s*=\s*([A-Z0-9]{10})", r.stdout)
                team = m.group(1) if m else None
                break
        found.append((sha1, name, team))
    return found


def read_profile(path):
    code, out, _ = capture(["security", "cms", "-D", "-i", path])
    if code != 0:
        return None
    try:
        p = plistlib.loads(out.encode("utf-8"))
    except Exception:
        return None
    p["_path"] = path
    return p


def profiles():
    found = []
    for d in PROFILE_DIRS:
        for path in glob.glob(os.path.join(os.path.expanduser(d), "*.mobileprovision")):
            p = read_profile(path)
            if p:
                found.append(p)
    return found


def cert_sha1s(profile):
    import hashlib
    return {hashlib.sha1(c).hexdigest().upper() for c in profile.get("DeveloperCertificates", [])}


def pick_profile(team, bundle, identity_sha1, udid):
    """The best profile for the app: an explicit one for this bundle id first (it can carry the memory entitlements),
    else the team's wildcard; valid, holding the identity's certificate and (when known) the device."""
    now = time.time()
    best = None
    for p in profiles():
        if team not in p.get("TeamIdentifier", []) or p["ExpirationDate"].timestamp() < now:
            continue
        if identity_sha1 and identity_sha1 not in cert_sha1s(p):
            continue
        if udid and not p.get("ProvisionsAllDevices") and udid not in p.get("ProvisionedDevices", []):
            continue
        app_id = p.get("Entitlements", {}).get("application-identifier", "")
        if app_id == "%s.%s" % (team, bundle):
            rank = 2
        elif app_id == team + ".*":
            rank = 1
        else:
            continue
        if not best or rank > best[0] or (rank == best[0] and p["ExpirationDate"] > best[1]["ExpirationDate"]):
            best = (rank, p)
    return best[1] if best else None


def _state(conn, props, kind):
    """(state, why): what a person sees. States: ready, available, locked, unpaired, offline."""
    if kind == "simulator":
        return ("ready" if props.get("bootState") == "booted" else "available",
                "Runs on this Mac; it starts when the app is launched" if props.get("bootState") != "booted" else "")
    if conn.get("pairingState") != "paired":
        return "unpaired", "Not paired: connect it with a cable, unlock it and tap Trust on the device"
    if props.get("developerModeStatus") not in (None, "enabled"):
        return "offline", "Developer Mode is off: Settings > Privacy & Security > Developer Mode, then restart the device"
    tunnel = conn.get("tunnelState") or ""
    if tunnel == "connected":
        return "ready", ""
    if tunnel == "unavailable":
        return "offline", "Not reachable: connect it with a cable (or put it on the same Wi-Fi) and unlock it"
    return "available", "Known to this Mac; connect it with a cable and unlock it if an action does not find it"


def devices(simulators=False):
    """[{id, udid, name, model, os, kind, state, why, paired}] from devicectl. kind: physical | simulator (this Mac's own;
    only with simulators=True). `udid` is `id`, kept for the callers that were written first."""
    with tempfile.NamedTemporaryFile(suffix=".json", delete=False) as f:
        path = f.name
    try:
        code, _, err = capture(["xcrun", "devicectl", "list", "devices", "--json-output", path, "--quiet"])
        if code != 0:
            return []
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
    finally:
        os.unlink(path)
    found = []
    for d in data.get("result", {}).get("devices", []):
        hw = d.get("hardwareProperties", {})
        props = d.get("deviceProperties", {})
        conn = d.get("connectionProperties", {})
        if hw.get("platform") not in ("iOS", "iPadOS"):
            continue
        kind = "simulator" if (conn.get("transportType") == "sameMachine" or "CoreSimulator" in (props.get("provider") or "")) else "physical"
        if kind == "simulator" and not simulators:
            continue
        state, why = _state(conn, props, kind)
        found.append({"id": hw.get("udid"), "udid": hw.get("udid"), "name": props.get("name"),
                      "model": hw.get("marketingName") or hw.get("productType"), "os": props.get("osVersionNumber"),
                      "kind": kind, "state": state, "why": why, "paired": kind == "simulator" or conn.get("pairingState") == "paired"})
    found.sort(key=lambda d: (d["kind"] != "physical", d["name"] or ""))
    return found


def remembered_device():
    """The iOS device chosen with `tools/phone.py select` (or None)."""
    try:
        import phone
        return (phone.selected().get("ios") or {}).get("id")
    except Exception:
        return None


def pick_device(arg, cfg, required=True):
    found = devices(simulators=True)
    want = arg or remembered_device() or cfg.get("device")
    if want:
        for d in found:
            if want in (d["id"], d["name"]):
                return d
        if arg or required:
            die("no device '%s' (python3 tools/ios.py devices lists them)" % want, "no_device")
    real = [d for d in found if d["kind"] == "physical"]
    if len(real) == 1:
        return real[0]
    if not required:
        return None
    if not real:
        die("no iPhone / iPad known to Xcode: connect it with a cable, unlock it, trust this Mac, and turn on Developer "
            "Mode (Settings > Privacy & Security > Developer Mode)", "no_device")
    die("more than one device: choose one (--device <id|name>, or the launcher's device list)", "many_devices")


# --- setup ---------------------------------------------------------------------------------------------------------

def setup(a):
    cfg = load_local()
    problems = []
    stage("setup", "Checking Xcode, signing and the device")
    v = xcode_version()
    if not v:
        die("Xcode not found: install it from the App Store, open it once, then: sudo xcode-select -s "
            "/Applications/Xcode.app", "no_xcode")
    print("  Xcode %s" % v)
    code, sdk, _ = capture(["xcrun", "--sdk", "iphoneos", "--show-sdk-path"])
    if code != 0:
        die("Xcode has no iOS SDK: Xcode > Settings > Components, install iOS", "no_ios_sdk")
    for tool, path in sorted(programs(download=False).items()):
        if not tool.endswith("_version"):
            print("  %s: %s" % (tool, path or "none found: the build downloads it"))

    ids = identities()
    ident = None
    if cfg.get("identity"):
        ident = next((i for i in ids if i[0] == cfg["identity"]), None)
    if not ident and ids:
        ident = ids[0]
    if not ident:
        problems.append("no Apple Development signing identity in the keychain: open Xcode > Settings > Accounts, add "
                        "your Apple ID, select the team, Manage Certificates > + > Apple Development")
    else:
        print("  signing identity: %s (team %s)" % (ident[1], ident[2] or "?"))
        if len(ids) > 1:
            print("  (%d identities: the one used is \"identity\" in %s)" % (len(ids), os.path.relpath(LOCAL, ROOT)))
    team = a.team or cfg.get("team") or (ident[2] if ident else None)
    if ident and not team:
        problems.append("the team id could not be read from the certificate: --team <TEAMID> (Xcode > Settings > Accounts)")
    bundle = a.bundle_id or cfg.get("bundle_id") or (DEFAULT_BUNDLE + "." + team.lower() if team else None)

    dev = pick_device(a.device, cfg, required=False)
    if dev:
        print("  device: %s, %s (%s), iOS %s, %s" % (dev["name"], dev["model"], dev["udid"], dev["os"],
                                                    "paired" if dev["paired"] else "NOT paired"))
        if not dev["paired"]:
            problems.append("the device is not paired: connect it, unlock it and tap Trust")
    else:
        print("  device: none connected (the simulator build needs none)")

    if a.provision and team and bundle:
        provision(team, bundle, dev)

    profile = pick_profile(team, bundle, ident[0] if ident else None, dev["udid"] if dev else None) if team and bundle else None
    if profile:
        kind = "explicit" if profile["Entitlements"]["application-identifier"].endswith(bundle) else "wildcard"
        ents = profile.get("Entitlements", {})
        print("  provisioning profile: %s (%s, until %s)" % (profile.get("Name"), kind, profile["ExpirationDate"].date()))
        for e in WANTED_ENTITLEMENTS:
            print("    %s: %s" % (e.rsplit(".", 1)[1], "yes" if ents.get(e) else "no"))
        if kind == "wildcard":
            print("  (the wildcard profile has no increased memory limit: python3 tools/ios.py setup --provision makes "
                  "an explicit one with it)")
        if (profile["ExpirationDate"] - profile["CreationDate"]).days <= 7:
            print("  NOTE: a free (Personal Team) profile: the app stops opening after 7 days; build and install again")
    elif team:
        problems.append("no provisioning profile for %s on team %s%s: python3 tools/ios.py setup --provision (or build "
                        "any app for this device once in Xcode with automatic signing)" %
                        (bundle, team, " and this device" if dev else ""))

    cfg.update({k: v for k, v in (("identity", ident[0] if ident else None), ("team", team), ("bundle_id", bundle),
                                  ("device", dev["udid"] if dev else cfg.get("device"))) if v})
    save_local(cfg)
    print("  local settings: %s (this machine only)" % os.path.relpath(LOCAL, ROOT))
    gen = generated_dir(a.generated, required=False)
    print("  recompiled code: %s" % (gen or "MISSING - python3 tools/build.py --game sa --recompile /path/to/sa.iso"))
    if not gen:
        problems.append("no recompiled code (generated-sa/ee)")
    if problems:
        print("\nTo fix:")
        for p in problems:
            print("  - " + p)
        event(result="problems", problems=problems)
        sys.exit(1)
    print("\nReady: python3 tools/ios.py build && python3 tools/ios.py install")
    event(result="ok", team=team, bundle_id=bundle, device=dev["udid"] if dev else None)


def provision(team, bundle, dev):
    """Lets Xcode's automatic signing create (or renew) the explicit profile for `bundle`, with the memory
    entitlements: a one-file stub app generated with CMake's Xcode generator, built once with
    -allowProvisioningUpdates. Xcode registers the app id (and the device) with the team; nothing is installed."""
    stage("provision", "Creating the provisioning profile for %s (Xcode automatic signing)" % bundle)
    work = os.path.join(OUT, "provision")
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    with open(os.path.join(work, "main.m"), "w") as f:
        f.write("int main(void) { return 0; }\n")
    ents = {"com.apple.developer.kernel.increased-memory-limit": True,
            "com.apple.developer.kernel.extended-virtual-addressing": True}
    with open(os.path.join(work, "app.entitlements"), "wb") as f:
        plistlib.dump(ents, f)
    with open(os.path.join(work, "CMakeLists.txt"), "w") as f:
        f.write("""cmake_minimum_required(VERSION 3.21)
project(SAProvision LANGUAGES C)
add_executable(SAProvision MACOSX_BUNDLE main.m)
set_target_properties(SAProvision PROPERTIES
    MACOSX_BUNDLE_GUI_IDENTIFIER "%(bundle)s"
    XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "%(bundle)s"
    XCODE_ATTRIBUTE_DEVELOPMENT_TEAM "%(team)s"
    XCODE_ATTRIBUTE_CODE_SIGN_STYLE "Automatic"
    XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "Apple Development"
    XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS "${CMAKE_SOURCE_DIR}/app.entitlements"
    XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2")
""" % {"bundle": bundle, "team": team})
    run([programs()["cmake"], "-S", work, "-B", os.path.join(work, "xcode"), "-G", "Xcode", "-DCMAKE_SYSTEM_NAME=iOS",
         "-DCMAKE_OSX_DEPLOYMENT_TARGET=" + MIN_IOS], stdout=subprocess.DEVNULL)
    cmd = ["xcodebuild", "-project", os.path.join(work, "xcode", "SAProvision.xcodeproj"), "-scheme", "SAProvision",
           "-configuration", "Debug", "-allowProvisioningUpdates", "-allowProvisioningDeviceRegistration",
           "-destination", ("id=" + dev["udid"]) if dev else "generic/platform=iOS",
           "-derivedDataPath", os.path.join(work, "dd"), "build"]
    r = run(cmd, check=False, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode != 0:
        tail = "\n".join(l for l in r.stdout.splitlines() if "error" in l.lower())[-1500:]
        print(tail)
        if "increased-memory-limit" in r.stdout or "extended-virtual-addressing" in r.stdout:
            print("[ios] the team can't have the memory entitlements (a free Personal Team can't): retrying without")
            with open(os.path.join(work, "app.entitlements"), "wb") as f:
                plistlib.dump({}, f)
            r = run(cmd, check=False, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if r.returncode != 0:
            die("Xcode could not create the profile: is your Apple ID signed in (Xcode > Settings > Accounts) and the "
                "device registered? (output above)", "provision_failed")
    print("[ios] profile ready")


# --- build ---------------------------------------------------------------------------------------------------------

def generated_dir(arg, required=True):
    for d in ([arg] if arg else [os.path.join(ROOT, "generated-sa", "ee"), os.path.join(ROOT, "generated", "ee")]):
        if d and os.path.isfile(os.path.join(d, "ee", "register_functions.cpp")):
            d = os.path.join(d, "ee")
        if d and os.path.isfile(os.path.join(d, "register_functions.cpp")):
            return os.path.abspath(d)
    if required:
        die("no recompiled code (generated-sa/ee): python3 tools/build.py --game sa --recompile /path/to/sa.iso first",
            "no_generated_code")
    return None


def sdl_sources():
    """SDL at the pinned tag (the same as the desktop's and Android's), cloned once into build/ios/deps."""
    path = os.path.join(OUT, "deps", "SDL-" + SDL_TAG)
    if not os.path.isfile(os.path.join(path, "CMakeLists.txt")):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        run(["git", "clone", "--depth", "1", "--branch", SDL_TAG, "https://github.com/libsdl-org/SDL.git", path])
    return path


def shader_programs():
    import shader_tools
    import toolchain as tc
    return shader_tools.ensure(dict(os.environ) if os.environ.get("SA_GLSLANG") else tc.build_env())


# The device build is ThinLTO (about 6% more frames on the iPad Pro M4, 8.5 min to build here);
# --no-lto / SA_IOS_LTO=0 is the old build without LTO, in its own tree (device-nolto, out-nolto). The simulator never uses LTO.
LTO = True
# The launcher in the app is the shared C++ one (launcher/, docs/LAUNCHER.md "In an app"); --legacy-launcher builds the old UIKit
# one (src/ios/ios_launcher_legacy.mm, RETIRED) in the same tree, until the new one is verified on a device.
LEGACY_LAUNCHER = False


def tree_dir(simulator):
    return os.path.join(OUT, "sim" if simulator else ("device" if LTO else "device-nolto"))


def configure(simulator, generated, bundle):
    tree = tree_dir(simulator)
    shaders = shader_programs()
    defines = {
        "CMAKE_SYSTEM_NAME": "iOS",
        "CMAKE_OSX_SYSROOT": "iphonesimulator" if simulator else "iphoneos",
        "CMAKE_OSX_ARCHITECTURES": "arm64",
        "CMAKE_OSX_DEPLOYMENT_TARGET": MIN_IOS,
        "CMAKE_SYSTEM_PROCESSOR": "arm64",
        "CMAKE_BUILD_TYPE": "Release",  # the game is unplayable without optimisation
        "PS2X_LTO": "THIN" if LTO and not simulator else "OFF",
        "PS2X_CPU": "ARM64",
        "PS2X_ENABLE_AGRESSIVE_LOGS": "OFF",
        "SA_GENERATED_DIR": generated,
        "SA_GLSLANG": shaders["glslang"],
        "SA_SPIRV_CROSS": shaders["spirv_cross"],
        "SA_IOS_BUNDLE_ID": bundle,
        "SA_IOS_LEGACY_LAUNCHER": "ON" if LEGACY_LAUNCHER else "OFF",
        "FETCHCONTENT_SOURCE_DIR_SDL3": sdl_sources(),
        "Python3_EXECUTABLE": sys.executable,
    }
    if os.environ.get("SA_JOBS"):
        defines["SA_COMPILE_JOBS"] = os.environ["SA_JOBS"]
    log = os.path.join(OUT, os.path.basename(tree) + "-configure.log")
    tools = programs()
    defines["CMAKE_MAKE_PROGRAM"] = tools["ninja"]
    cmd = [tools["cmake"], "-S", ROOT, "-B", tree, "-G", "Ninja"] + ["-D%s=%s" % kv for kv in defines.items()]
    print("+ " + " ".join(cmd), flush=True)
    os.makedirs(OUT, exist_ok=True)
    with open(log, "w", encoding="utf-8") as f:
        if subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT).returncode != 0:
            die("setting up the iOS build failed (log: %s)" % os.path.relpath(log, ROOT), "configure_failed", log)
    return tree


def ninja(tree, log):
    import toolchain as tc
    jobs = os.environ.get("SA_JOBS")
    cmd = ["nice", "-n", "10", programs()["ninja"], "-C", tree] + (["-j", jobs] if jobs else []) + ["ps2EntryRunner"]
    ok, progress = tc.ninja_logged(cmd, log, "[ios] build")
    if not ok:
        die("the iOS build failed (log: %s)" % os.path.relpath(log, ROOT), tc.build_failure(log), log)
    print(progress.summary())


# (file name, pixels): iPhone @2x / @3x, iPad @2x, Spotlight, Settings and the 1024 marketing icon (the App Store's; it
# costs nothing here and Xcode's icon checks ask for it). The first five are what Info.plist names.
ICON_SIZES = (("AppIcon60x60@2x", 120), ("AppIcon60x60@3x", 180), ("AppIcon76x76@2x~ipad", 152),
              ("AppIcon83.5x83.5@2x~ipad", 167), ("AppIcon40x40@2x", 80), ("AppIcon40x40@3x", 120),
              ("AppIcon29x29@2x", 58), ("AppIcon29x29@3x", 87), ("AppIcon-marketing", 1024))


def flat_icon(size):
    """The launcher's icon (launcher/make_icon.py draws it, our own art) as an opaque PNG: iOS rounds the corners
    itself and refuses transparency."""
    made = os.path.join(ROOT, "build", "icon", "icon_1024.png")  # tools/make_icon.py: the player's own disc's picture
    if os.path.isfile(made):
        try:
            import io
            from PIL import Image
            buf = io.BytesIO()
            Image.open(made).convert("RGB").resize((size, size), Image.LANCZOS).save(buf, "PNG")
            return buf.getvalue()
        except ImportError:
            pass
    import make_icon
    px = make_icon.render(size, pixels_only=True)
    o = (size // 10 * size + size // 2) * 4
    bg = px[o:o + 3] if px[o + 3] else b"\x10\x14\x20"
    rows = bytearray()
    for y in range(size):
        rows.append(0)
        for x in range(size):
            r, g, b, a = px[(y * size + x) * 4:(y * size + x) * 4 + 4]
            rows += bytes(((r * a + bg[0] * (255 - a)) // 255, (g * a + bg[1] * (255 - a)) // 255,
                           (b * a + bg[2] * (255 - a)) // 255))
    return pngio.encode(size, size, rows, colour=2)


def write_icons(folder):
    """Every size of ICON_SIZES into `folder`; the file bases (no @2x) Info.plist lists, iPhone first."""
    sys.path.insert(0, os.path.join(ROOT, "launcher"))
    os.makedirs(folder, exist_ok=True)
    cache, bases = {}, []
    for name, size in ICON_SIZES:
        if size not in cache:
            cache[size] = flat_icon(size)
        with open(os.path.join(folder, name + ".png"), "wb") as f:
            f.write(cache[size])
        base = name.split("@")[0]
        if base not in bases and base != "AppIcon-marketing":
            bases.append(base)
    return bases


def app_icons(app):
    """The icon at the sizes iOS asks for, named in Info.plist."""
    try:
        bases = write_icons(app)
    except ImportError:
        return
    info_path = os.path.join(app, "Info.plist")
    with open(info_path, "rb") as f:
        info = plistlib.load(f)
    phone = [b for b in bases if b in ("AppIcon60x60", "AppIcon40x40", "AppIcon29x29")]
    info["CFBundleIcons"] = {"CFBundlePrimaryIcon": {"CFBundleIconFiles": phone}}
    info["CFBundleIcons~ipad"] = {"CFBundlePrimaryIcon": {"CFBundleIconFiles": bases}}
    with open(info_path, "wb") as f:
        plistlib.dump(info, f)


def icons(a):
    folder = a.out or os.path.join(OUT, "icons")
    bases = write_icons(folder)
    for name, size in ICON_SIZES:
        print("%-28s %4d px" % (name + ".png", size))
    print("written to %s (Info.plist names: %s)" % (folder, ", ".join(bases)))


def sign(app, cfg, udid):
    """codesign with the identity and the profile pick_profile finds; the entitlements are the profile's own that
    this app needs (its app id, team, debugging, the memory limits when the profile has them)."""
    team, bundle, ident = cfg.get("team"), cfg.get("bundle_id"), cfg.get("identity")
    if not (team and bundle and ident):
        die("not set up for signing: python3 tools/ios.py setup", "not_set_up")
    profile = pick_profile(team, bundle, ident, udid)
    if not profile:
        die("no provisioning profile for %s on team %s (and this device): python3 tools/ios.py setup --provision" %
            (bundle, team), "no_profile")
    allowed = profile.get("Entitlements", {})
    ents = {"application-identifier": "%s.%s" % (team, bundle), "com.apple.developer.team-identifier": team,
            "get-task-allow": bool(allowed.get("get-task-allow", True))}
    for e in WANTED_ENTITLEMENTS:
        if allowed.get(e):
            ents[e] = True
    shutil.copyfile(profile["_path"], os.path.join(app, "embedded.mobileprovision"))
    ent_path = os.path.join(OUT, "app.entitlements")
    with open(ent_path, "wb") as f:
        plistlib.dump(ents, f)
    run(["codesign", "--force", "--sign", ident, "--entitlements", ent_path, "--timestamp=none",
         "--generate-entitlement-der", app])
    print("[ios] signed with %s (%s); entitlements: %s" % (profile.get("Name"), profile["ExpirationDate"].date(),
                                                         ", ".join(sorted(ents))))
    return profile


def build(a):
    cfg = load_local()
    simulator = a.simulator
    generated = generated_dir(a.generated)
    bundle = cfg.get("bundle_id") or (DEFAULT_BUNDLE + "." + cfg["team"].lower() if cfg.get("team") else DEFAULT_BUNDLE)
    started = time.time()
    stage("configure", "Setting up the %s build" % ("simulator" if simulator else "device"))
    tree = configure(simulator, generated, bundle)
    stage("build", "Compiling (the first build compiles the whole game for arm64, so it takes longer than later ones)")
    ninja(tree, os.path.join(OUT, os.path.basename(tree) + "-build.log"))
    built = os.path.join(tree, "app", APP_NAME)
    out_dir = os.path.join(OUT, "out-sim" if simulator else ("out" if LTO else "out-nolto"))
    app = os.path.join(out_dir, APP_NAME)
    stage("package", "Packaging " + os.path.relpath(app, ROOT))
    shutil.rmtree(app, ignore_errors=True)
    os.makedirs(out_dir, exist_ok=True)
    shutil.copytree(built, app, symlinks=True)
    subprocess.run([sys.executable, os.path.join(ROOT, "tools", "make_icon.py")], check=False)  # the player's own disc's picture, when there is a disc
    app_icons(app)
    os.makedirs(os.path.join(app, "licenses"), exist_ok=True)  # before signing: they are part of the bundle
    for name in ("LICENSE", "THIRD_PARTY_NOTICES.md"):
        shutil.copyfile(os.path.join(ROOT, name), os.path.join(app, "licenses", name))
    if simulator:
        run(["codesign", "--force", "--sign", "-", "--timestamp=none", app])  # the simulator takes an ad-hoc signature
    elif not a.no_sign:
        stage("sign", "Signing")
        sign(app, cfg, cfg.get("device"))
    size = sum(os.path.getsize(os.path.join(d, f)) for d, _, fs in os.walk(app) for f in fs)
    import toolchain as tc
    print("[ios] %s: %.0f MB, %s" % (os.path.relpath(app, ROOT), size / 1e6, tc._duration(time.time() - started)))
    print("It holds code recompiled from your own disc: for your own devices only, never share it.")
    event(result="ok", path=app.replace(os.sep, "/"), size=size)


# --- device / simulator actions --------------------------------------------------------------------------------------

def bundle_id(cfg):
    b = cfg.get("bundle_id")
    if not b:
        die("not set up: python3 tools/ios.py setup", "not_set_up")
    return b


def install(a):
    cfg = load_local()
    app = os.path.join(OUT, "out" if LTO else "out-nolto", APP_NAME)
    if not os.path.isdir(app):
        die("no app at %s: python3 tools/ios.py build" % os.path.relpath(app, ROOT), "no_app")
    dev = pick_device(a.device, cfg)
    stage("install", "Installing on %s" % dev["name"])
    run(["xcrun", "devicectl", "device", "install", "app", "--device", dev["udid"], app])
    print("Installed. First start: Settings > General > VPN & Device Management > trust your developer certificate "
          "(once per certificate); Developer Mode must be on.")
    event(result="ok", device=dev["udid"])


def simulator_run(cfg):
    app = os.path.join(OUT, "out-sim", APP_NAME)
    if not os.path.isdir(app):
        die("no simulator app: python3 tools/ios.py build --simulator", "no_app")
    with open(os.path.join(app, "Info.plist"), "rb") as f:
        bid = plistlib.load(f)["CFBundleIdentifier"]
    run(["xcrun", "simctl", "install", "booted", app])
    run(["xcrun", "simctl", "launch", "booted", bid])


def run_app(a):
    cfg = load_local()
    if a.simulator:
        simulator_run(cfg)
        return
    dev = pick_device(a.device, cfg)
    cmd = ["xcrun", "devicectl", "device", "process", "launch", "--device", dev["udid"], "--terminate-existing"]
    if a.console:
        cmd.append("--console")
    run(cmd + [bundle_id(cfg)])


def log(a):
    cfg = load_local()
    dev = pick_device(a.device, cfg)
    local = os.path.join(OUT, "logs")
    os.makedirs(local, exist_ok=True)
    seen = 0
    while True:
        dest = os.path.join(local, "game.log")
        r = run(["xcrun", "devicectl", "device", "copy", "from", "--device", dev["udid"], "--domain-type",
                 "appDataContainer", "--domain-identifier", bundle_id(cfg), "--source", "Documents/logs/game.log",
                 "--destination", dest, "--quiet"], check=False, stdout=subprocess.DEVNULL)
        if r.returncode == 0 and os.path.isfile(dest):
            with open(dest, encoding="utf-8", errors="replace") as f:
                text = f.read()
            sys.stdout.write(text[seen:] if len(text) >= seen else text)
            sys.stdout.flush()
            seen = len(text)
        elif not a.follow:
            die("no log on the device yet (start the app once)")
        if not a.follow:
            break
        time.sleep(3)


def push_disc(a):
    cfg = load_local()
    if not a.iso or not os.path.isfile(a.iso):
        die("push-disc needs your disc image: python3 tools/ios.py push-disc /path/to/sa.iso")
    dev = pick_device(a.device, cfg)
    stage("push", "Copying %s to %s (%.1f GB)" % (os.path.basename(a.iso), dev["name"], os.path.getsize(a.iso) / 1e9))
    run(["xcrun", "devicectl", "device", "copy", "to", "--device", dev["udid"], "--domain-type", "appDataContainer",
         "--domain-identifier", bundle_id(cfg), "--source", a.iso, "--destination", "Documents/" + os.path.basename(a.iso)])
    print("Copied. The app's launcher finds it in Documents (when no other disc was chosen).")


def list_devices(a):
    found = devices(simulators=a.simulators)
    if a.json:
        print(json.dumps(found))
        event(result="ok", devices=found)
        return
    if not found:
        print("No iPhone / iPad known to Xcode." + ("" if a.simulators else " (--simulators also lists this Mac's simulators)"))
    for d in found:
        print("%-38s %-24s %-22s %s %s  %s%s" % (d["id"], d["model"], d["name"], "iOS" if d["kind"] == "physical" else "Simulator", d["os"],
                                              d["state"], " - " + d["why"] if d["why"] else ""))
    event(result="ok", devices=found)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=["setup", "build", "install", "run", "log", "push-disc", "devices", "icons"])
    ap.add_argument("--out", help="icons: the folder for the icon files")
    ap.add_argument("iso", nargs="?", help="push-disc: your disc image")
    ap.add_argument("--device", help="the device: its id (UDID) or name")
    ap.add_argument("--json", action="store_true", help="devices: a JSON list (the launcher)")
    ap.add_argument("--simulators", action="store_true", help="devices: also this Mac's simulators (hidden by default)")
    ap.add_argument("--simulator", action="store_true", help="build / run: the iOS Simulator (arm64)")
    ap.add_argument("--generated", help="the recompiled code's folder (generated-sa, or its ee/)")
    ap.add_argument("--no-lto", action="store_true", help="build / install: the build without LTO (own tree, build/ios/out-nolto; ~6%% fewer frames)")
    ap.add_argument("--opt", choices=("quick", "lto"), help="build / install: lto (default) = ThinLTO, quick = no LTO (same as --no-lto)")
    ap.add_argument("--legacy-launcher", action="store_true", help="build: the old UIKit launcher instead of the shared C++ one (retired; same tree, rebuilds a few files)")
    ap.add_argument("--no-sign", action="store_true", help="build: leave the device app unsigned")
    ap.add_argument("--provision", action="store_true", help="setup: let Xcode create the app's provisioning profile")
    ap.add_argument("--team", help="setup: your team id (default: read from the signing certificate)")
    ap.add_argument("--bundle-id", help="setup: the app's bundle id (default %s.<team id>)" % DEFAULT_BUNDLE)
    ap.add_argument("--console", action="store_true", help="run: stay attached and show the app's output")
    ap.add_argument("--follow", action="store_true", help="log: keep copying the log every few seconds")
    ap.add_argument("--progress", choices=("text", "json"), default="text", help="json: progress events (the launcher)")
    a = ap.parse_args()
    if sys.platform != "darwin" and a.command != "icons":
        die("the iOS app is built on a Mac (Xcode)", "not_macos")
    global LTO, LEGACY_LAUNCHER
    LTO = not (a.no_lto or a.opt == "quick" or os.environ.get("SA_IOS_LTO") == "0")
    if a.opt == "lto":
        LTO = True
    LEGACY_LAUNCHER = a.legacy_launcher or os.environ.get("SA_IOS_LEGACY_LAUNCHER") == "1"
    if a.progress == "json":
        os.environ["SA_PROGRESS"] = "json"
    {"setup": setup, "build": build, "install": install, "run": run_app, "log": log, "push-disc": push_disc,
     "devices": list_devices, "icons": icons}[a.command](a)


if __name__ == "__main__":
    main()
