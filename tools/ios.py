#!/usr/bin/env python3
"""Builds the iOS / iPadOS app (docs/IOS.md) on a Mac, signs it with your own Apple ID, installs and runs it.

    python3 tools/ios.py setup                    checks Xcode, your signing identity, a provisioning profile and the
                                                  connected device, says how to fix what is missing, and writes the
                                                  local settings (build/ios/local.json: team, bundle id, device)
    python3 tools/ios.py setup --provision        also lets Xcode create this app's provisioning profile (it registers
                                                  the app id and the device with your team; asks for nothing else)
    python3 tools/ios.py build                    the app for a device, with the pack of your recompiled game
                                                  (generated-sa/) in its Frameworks/, signed -> build/ios/out/GTASARecompiled.app
    python3 tools/ios.py build --simulator        the same for the iOS Simulator (arm64), not signed for a device
    python3 tools/ios.py build --opt quick        the build without LTO, for trying changes: a much shorter link, a little slower game (--opt lto is
                                                  the default; --no-lto is the same as --opt quick)
    python3 tools/ios.py build --no-lto           the old build without LTO (ThinLTO is the default; this one builds in build/ios/device-nolto -> out-nolto)
    python3 tools/ios.py build --legacy-launcher  the app with the old UIKit launcher (retired) instead of the shared C++ one
    python3 tools/ios.py ipa [--out FILE]         the app without a signature as build/ios/out/<app>-personal.ipa, for a sideload tool
                                                  that signs it. It holds the game: for your own devices only
    python3 tools/ios.py shell [--out FILE]       the app without any game code as an unsigned .ipa; refused when something of a game
                                                  is found inside (docs/IOS.md "The game pack")
    python3 tools/ios.py pack [--out FOLDER]      your game's pack alone (.iospack), built with Xcode's compiler, to put into the shell
                                                  (tools/ios_pack.py builds one without Xcode, on any computer)
    python3 tools/ios.py insert --shell FILE.ipa [--pack FILE.iospack] [DISC]  puts your game's pack into that shell and writes a new, unsigned .ipa. Windows, Linux or
                                                  a Mac, no Xcode (tools/ios_pack.py)
    python3 tools/ios.py install                  installs the signed app on the device (devicectl)
    python3 tools/ios.py run [--console]          starts it on the device (--console: its output here until it ends)
    python3 tools/ios.py run --simulator          installs and starts the simulator build in the booted simulator
    python3 tools/ios.py log [--follow]           copies Documents/logs/game.log off the device and prints it
    python3 tools/ios.py push-disc ISO            copies a disc image into the app's Documents (instead of choosing
                                                  it in the app; about a minute over USB-C for 4.5 GB)
    python3 tools/ios.py icons [--out DIR]        writes the app icon at every size iOS asks for (default build/ios/icons;
                                                  needs no Xcode, no device): a check of what build puts in the app
    python3 tools/ios.py devices                  the devices Xcode sees (paired, connected)

    --game bully           Bully's app instead of San Andreas' (build/bully/ios/)
    --device <udid|name>   the device (default: the one in build/ios/local.json, else the only one connected)
    --generated DIR        the recompiled code (default generated-sa/ee)
    --progress json        progress and result events for the launcher, one '@sa {...}' line each

The app contains the code recompiled from YOUR disc: iOS only runs code signed together with the app, so the game's
library is inside the app. Build it on your own Mac, install it on your own device, never share the .app or the
personal .ipa: the game is inside, so nobody else may have it (docs/SIDELOAD.md and docs/IOS.md say how someone else
builds their own). Nothing here uploads anything. Needs Xcode (27 or newer tested) with an Apple ID signed in (Xcode > Settings >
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
SDL_TAG = "release-3.4.18"  # src/platform/CMakeLists.txt
MIN_IOS = "16.0"
import ios_ipa  # noqa: E402  the pack and the .ipa files
from app_ids import IOS_BUNDLE_PREFIX as DEFAULT_BUNDLE, IOS_EXECUTABLE as EXECUTABLE  # noqa: E402  + ".<your team id>" (an app id is unique across all teams)
APP_NAME = EXECUTABLE + ".app"
# The game(s) of the app: San Andreas; use_game() for another one, and a tool of a game's own (games/stories/tools/ios.py) sets its own.
GAMES = {"sa": {"name": "San Andreas"}}
SPECS = {}      # their ios_pack.json (use_game)
GENERATED = {}  # game: its recompiled code in another folder (--generated)
RECOMPILE = "python3 tools/build.py --game sa --recompile /path/to/sa.iso"
SDL_DIR = os.path.join(OUT, "deps", "SDL-" + SDL_TAG)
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


def run_on_device(cmd):
    """`run` for devicectl: a locked iPhone / iPad gets a plain error, not a bare exit status."""
    print("+ " + " ".join(cmd), flush=True)
    r = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    said = []
    for line in r.stdout:  # as it comes: `run --console` goes on until the game ends
        print(line, end="", flush=True)
        said = said[-50:] + [line]
    if r.wait() != 0:
        if "locked" in "".join(said).lower():
            die("the device is locked: unlock it (and keep it awake), then run this again", "ios_locked")
        die("failed (%d): %s" % (r.returncode, " ".join(cmd[:4])))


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

def setup_code(_a):
    """The recompiled code's line of setup: (what is missing, more fields for the ok event)."""
    missing = [g for g in GAMES if not generated_dir(g, required=False)]
    print("  recompiled code: %s" % ("MISSING - " + RECOMPILE if missing else ", ".join(generated_dir(g) for g in GAMES)))
    return ["no recompiled code (%s)" % SPECS[g]["generated"] for g in missing], {}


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
    missing, fields = setup_code(a)
    problems += missing
    if problems:
        print("\nTo fix:")
        for p in problems:
            print("  - " + p)
        event(result="problems", problems=problems)
        sys.exit(1)
    print("\nReady: python3 tools/ios.py build && python3 tools/ios.py install")
    event(result="ok", team=team, bundle_id=bundle, device=dev["udid"] if dev else None, **fields)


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
        if dev and "needs to be unlocked" in r.stdout:  # a locked device is no destination: a profile for every device of the team
            print("[ios] the device is locked (unlock it for a profile that lists it for sure): retrying for any iOS device")
            cmd[cmd.index("-destination") + 1] = "generic/platform=iOS"
            r = run(cmd, check=False, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if r.returncode != 0 and ("increased-memory-limit" in r.stdout or "extended-virtual-addressing" in r.stdout):
            print("[ios] the team can't have the memory entitlements (a free Personal Team can't): retrying without")
            with open(os.path.join(work, "app.entitlements"), "wb") as f:
                plistlib.dump({}, f)
            r = run(cmd, check=False, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if r.returncode != 0:
            die("Xcode could not create the profile: is your Apple ID signed in (Xcode > Settings > Accounts) and the "
                "device registered? (output above)", "provision_failed")
    print("[ios] profile ready")


# --- build ---------------------------------------------------------------------------------------------------------

def generated_dir(game, required=True):
    """The recompiled EE code of a game (--generated: another folder)"""
    given = GENERATED.get(game)
    home = os.path.join(ROOT, SPECS[game]["generated"])
    for d in [given] if given else [home] + ([os.path.join(ROOT, "generated")] if game == "sa" else []):  # shared-ok: San Andreas' older folder name
        for ee in (os.path.join(d, "ee"), d):
            if os.path.isfile(os.path.join(ee, "register_functions.cpp")):
                return os.path.abspath(ee)
    if required:
        die("no recompiled code for %s (%s): %s first" % (GAMES[game]["name"], given or SPECS[game]["generated"], RECOMPILE), "no_generated_code")
    return None


def game_defines(tree, game, tables=None):
    """The CMake settings of the app's own tree (game None) or of a game's pack. `tables`: the converted code the app is for, whose
    places for the game's tables the host code must be compiled with (a standard conversion's without it)"""
    import ios_pack
    ours = game or next(iter(GAMES))
    spec = SPECS[ours]
    generated = generated_dir(game) if game else os.path.join(OUT, "no-generated", "ee")
    defines = {"SA_GAME": ours, "SA_GENERATED_DIR": generated, "RECOMP_PACK_LAYOUT": ""}
    if spec.get("legacy_launcher"):
        defines["SA_IOS_LEGACY_LAUNCHER"] = "ON" if LEGACY_LAUNCHER else "OFF"
    if game:
        tables = os.path.dirname(generated)
        ios_pack.prepare_generated(spec, tables)
    if spec.get("layout"):
        import table_layout
        defines.update(table_layout.cmake_table_defines(tree, tables))
        defines["RECOMP_PACK_LAYOUT"] = ios_pack.layout_id(spec, tables)
    if game and spec.get("elf_sha1"):
        defines["SA_PACK_ELF_SHA1"] = spec["elf_sha1"]
    return defines


def check_app_tree(tree, game, tables=None):
    """After CMake: the app's code really has the converted code's numbers"""
    if game or not SPECS[next(iter(GAMES))].get("layout"):
        return
    import table_layout
    want = table_layout.generated_layout(tables) if tables else table_layout.standard_layout()
    try:
        if want:  # "": code recompiled with SA_RELOCATE_IDS=0
            table_layout.require_tree(tree, want)
    except table_layout.LayoutError as e:
        die(str(e), "table_layout")


def sdl_sources():
    """SDL at the pinned tag (the same as the desktop's and Android's): the macOS package's copy, or cloned once into build/ios/deps."""
    import bundled
    import toolchain as tc
    item = bundled.library_item("SDL3", SDL_TAG)
    if item and bundled.archive(item["id"]):
        path = bundled.library_source(item, tc.LIBS_DIR)
        if path:
            return path
    path = SDL_DIR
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


def variant(simulator):
    return "sim" if simulator else ("device" if LTO else "device-nolto")


def common_defines(simulator, bundle):
    """The CMake settings of every game's iOS build."""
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
        "SA_GLSLANG": shaders["glslang"],
        "SA_SPIRV_CROSS": shaders["spirv_cross"],
        "SA_IOS_BUNDLE_ID": bundle,
        "FETCHCONTENT_SOURCE_DIR_SDL3": sdl_sources(),
        "Python3_EXECUTABLE": sys.executable,
    }
    if os.environ.get("SA_JOBS"):
        defines["SA_COMPILE_JOBS"] = os.environ["SA_JOBS"]
    return defines


def run_cmake(tree, defines, log):
    import source_times
    source_times.date_files()  # an updated source: only what changed is compiled
    import bundled
    import toolchain as tc
    tools = programs()
    defines = dict(defines, CMAKE_MAKE_PROGRAM=tools["ninja"])
    tc.drop_foreign_cache(tree, ROOT)  # the source folder was renamed; `defines` holds every setting
    cmd = [tools["cmake"], "-S", ROOT, "-B", tree, "-G", "Ninja"] + ["-D%s=%s" % kv for kv in defines.items()]
    cmd += [d for d in bundled.library_defines(tree, tc.LIBS_DIR, tc.DEPS_DIR) if "_SDL3=" not in d]  # what the macOS package carries
    print("+ " + " ".join(cmd), flush=True)
    os.makedirs(OUT, exist_ok=True)
    with open(log, "w", encoding="utf-8") as f:
        if subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT).returncode != 0:
            die("setting up the iOS build failed (log: %s)" % os.path.relpath(log, ROOT), "configure_failed", log)


def configure(simulator, bundle, game=None, tables=None):
    """The app's tree (no game code), or a game's own tree for its pack library: a tree has one game's converted code."""
    tree = os.path.join(OUT, game, "lib-" + variant(simulator)) if game else os.path.join(OUT, "runtime", variant(simulator))
    run_cmake(tree, dict(common_defines(simulator, bundle), **game_defines(tree, game, tables)),
              os.path.join(OUT, "%s-%s-configure.log" % (game or "runtime", variant(simulator))))
    check_app_tree(tree, game, tables)
    return tree


def build_library(game, simulator, bundle):
    stage("configure-game", "Setting up %s's game pack" % GAMES[game]["name"])
    tree = configure(simulator, bundle, game)
    stage("build-game", "Compiling %s's game code (recompiled from your disc)" % GAMES[game]["name"])
    ninja(tree, os.path.join(OUT, "%s-lib-%s-build.log" % (game, variant(simulator))), "ps2GameLibrary")
    lib = os.path.join(tree, "lib", ios_ipa.framework_name(game))
    if not os.path.isfile(lib):
        die("the build made no %s" % os.path.relpath(lib, ROOT), "build_failed")
    return lib


def build_app(simulator, bundle, tables=None):
    """The app without game code; its CMake tree."""
    stage("configure", "Setting up the %s build of the app" % ("simulator" if simulator else "device"))
    tree = configure(simulator, bundle, tables=tables)
    stage("build", "Compiling the app (the first build compiles SDL, FFmpeg and the renderer too, so it takes longer than later ones)")
    ninja(tree, os.path.join(OUT, "runtime-%s-build.log" % variant(simulator)))
    return tree


def ninja(tree, log, target="ps2EntryRunner"):
    import toolchain as tc
    jobs = os.environ.get("SA_JOBS")
    cmd = ["nice", "-n", "10", programs()["ninja"], "-C", tree] + (["-j", jobs] if jobs else []) + [target]
    ok, progress = tc.ninja_logged(cmd, log, "[ios] build")
    if not ok:
        die("the iOS build failed (log: %s)" % os.path.relpath(log, ROOT), tc.build_failure(log), log)
    print(progress.summary())


# (file name, pixels): iPhone @2x / @3x, iPad @2x, Spotlight, Settings and the 1024 marketing icon (the App Store's; it
# costs nothing here and Xcode's icon checks ask for it). The first five are what Info.plist names.
ICON_SIZES = (("AppIcon60x60@2x", 120), ("AppIcon60x60@3x", 180), ("AppIcon76x76@2x~ipad", 152),
              ("AppIcon83.5x83.5@2x~ipad", 167), ("AppIcon40x40@2x", 80), ("AppIcon40x40@3x", 120),
              ("AppIcon29x29@2x", 58), ("AppIcon29x29@3x", 87), ("AppIcon-marketing", 1024))


ICON_SCENE = None  # a game's own drawing: a function giving launcher/make_icon.py's shapes; None: the launcher's picture


def flat_icon(size):
    """Opaque application artwork. iOS applies its own corner mask."""
    import make_icon
    px = make_icon.render(size, pixels_only=True, shapes=ICON_SCENE() if ICON_SCENE else None)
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
    for lib in sorted(glob.glob(os.path.join(app, "Frameworks", "*.framework"))):  # game frameworks first, signed by the same identity as the app
        run(["codesign", "--force", "--sign", ident, "--timestamp=none", lib])
    run(["codesign", "--force", "--sign", ident, "--entitlements", ent_path, "--timestamp=none",
         "--generate-entitlement-der", app])
    print("[ios] signed with %s (%s); entitlements: %s" % (profile.get("Name"), profile["ExpirationDate"].date(),
                                                         ", ".join(sorted(ents))))
    return profile


def app_folder(simulator):
    return os.path.join(OUT, "out-sim" if simulator else ("out" if LTO else "out-nolto"), APP_NAME)


def add_licences(app):
    """The licence texts, part of the bundle (before signing)."""
    os.makedirs(os.path.join(app, "licenses"), exist_ok=True)
    for name in ("LICENSE", "THIRD_PARTY_NOTICES.md"):
        shutil.copyfile(os.path.join(ROOT, name), os.path.join(app, "licenses", name))


def copy_app(tree, app):
    """The built bundle from the CMake tree to `app`, with the licence texts."""
    stage("package", "Packaging " + os.path.relpath(app, ROOT))
    shutil.rmtree(app, ignore_errors=True)
    os.makedirs(os.path.dirname(app), exist_ok=True)
    shutil.copytree(os.path.join(tree, "app", APP_NAME), app, symlinks=True)
    add_licences(app)


def sign_finished_app(app, a, cfg, started):
    """Signs the finished app (not with --no-sign) and says what it is."""
    if a.simulator:  # the simulator takes an ad-hoc signature
        for path in sorted(glob.glob(os.path.join(app, "Frameworks", "*.framework"))) + [app]:
            run(["codesign", "--force", "--sign", "-", "--timestamp=none", path])
    elif not a.no_sign:
        stage("sign", "Signing")
        sign(app, cfg, cfg.get("device"))
    size = sum(os.path.getsize(os.path.join(d, f)) for d, _, fs in os.walk(app) for f in fs)
    import toolchain as tc
    print("[ios] %s: %.0f MB, %s" % (os.path.relpath(app, ROOT), size / 1e6, tc._duration(time.time() - started)))
    return size


def ipa(a, make_app=None):
    """The app with the game, without a signature, as an .ipa for the player's own sideload tool."""
    a.no_sign, a.simulator = True, False
    (make_app or build)(a)
    out = a.out or os.path.join(OUT, "out", EXECUTABLE + "-personal.ipa")
    stage("ipa", "Writing " + os.path.basename(out))
    ask_for_memory(app_folder(False))
    size = ios_ipa.write_ipa(app_folder(False), out)
    print("[ios] %s: %.0f MB, unsigned. It holds code recompiled from your own disc: sign and install it on your own devices, "
          "never share it." % (out, size / 1e6))
    event(result="ok", path=out.replace(os.sep, "/"), size=size)


def ask_for_memory(app):
    """An ad-hoc signature (no identity, no key) on the app's program alone, with the memory right in it: sideload tools read there what
    the app wants (docs/IOS.md "The game pack"). The program is signed outside the bundle, so the app itself stays unsigned."""
    program = os.path.join(app, EXECUTABLE)
    with open(os.path.join(app, "Info.plist"), "rb") as f:
        bundle = plistlib.load(f)["CFBundleIdentifier"]
    with tempfile.TemporaryDirectory(prefix="ios_program_") as d:
        entitlements, copy = os.path.join(d, "program.entitlements"), os.path.join(d, EXECUTABLE)
        with open(entitlements, "wb") as f:
            plistlib.dump({ios_ipa.MEMORY: True}, f)
        shutil.copy2(program, copy)
        run(["codesign", "--force", "--sign", "-", "--identifier", bundle, "--entitlements", entitlements, "--generate-entitlement-der",
             "--timestamp=none", copy])
        shutil.copy2(copy, program)


def write_shell(app, out):
    """`app` (no signature) as an .ipa, only when it is a clean shell."""
    import ios_arch_check
    if ios_arch_check.report([os.path.join(app, EXECUTABLE)]):  # before strip: the names tell which code asks the chip first
        die("the app has instructions an older iPhone or iPad does not have (above), so no file was written", "cpu_too_new")
    # the debug map names this computer's folders; the exported symbols, which a game pack is loaded against, stay
    run(["xcrun", "strip", "-S", "-x", os.path.join(app, EXECUTABLE)])
    ask_for_memory(app)
    problems = ios_ipa.shell_problems(app)
    if problems:
        die("this app is not a shell, so no file was written: " + "; ".join(problems[:8]), "not_a_shell")
    size = ios_ipa.write_ipa(app, out)
    print("[ios] %s: %.0f MB, unsigned, no game code inside" % (out, size / 1e6))
    event(result="ok", path=out.replace(os.sep, "/"), size=size)


def make_app(a, games, bundle):
    """The app with the packs of `games` in its Frameworks/, signed (not with --no-sign)."""
    cfg, started = load_local(), time.time()
    first = generated_dir(games[0])
    tree = build_app(a.simulator, bundle, os.path.dirname(first))
    libraries = [build_library(g, a.simulator, bundle) for g in games]
    app = app_folder(a.simulator)
    copy_app(tree, app)
    app_icons(app)
    os.makedirs(os.path.join(app, "Frameworks"))
    for lib in libraries:
        game = os.path.basename(lib)[len("RecompGame_"):]
        with open(lib, "rb") as f:
            ios_ipa.write_framework(os.path.join(app, "Frameworks"), game, f.read(), MIN_IOS, a.simulator)
    size = sign_finished_app(app, a, cfg, started)
    print("It holds code recompiled from your own disc: for your own devices only, never share it.")
    event(result="ok", path=app.replace(os.sep, "/"), size=size, games=sorted(games))


def app_bundle(a):
    cfg = load_local()
    return a.bundle_id or cfg.get("bundle_id") or (DEFAULT_BUNDLE + "." + cfg["team"].lower() if cfg.get("team") else DEFAULT_BUNDLE)


def build(a):
    if a.iso:
        refresh_disc_code(next(iter(GAMES)), a.iso)
    make_app(a, list(GAMES), app_bundle(a))


def shell(a):
    app = os.path.join(OUT, "shell", APP_NAME)
    copy_app(build_app(False, DEFAULT_BUNDLE), app)
    app_icons(app)
    write_shell(app, a.out or os.path.join(OUT, "shell", EXECUTABLE + "-shell.ipa"))


def write_game_pack(a, game):
    """One game's library, built with Xcode, as an .iospack."""
    out = os.path.join(a.out or os.path.join(OUT, "out"), "%s-%s%s" % (EXECUTABLE, game, ios_ipa.PACK_SUFFIX))
    if not a.overwrite:
        out = ios_ipa.unused_output(out)
    info = ios_ipa.write_ios_pack(build_library(game, False, DEFAULT_BUNDLE), out, MIN_IOS, a.overwrite)
    print("[ios] %s: %s, interface %d. It holds code recompiled from your own disc: never share it." % (out, GAMES[game]["name"], info["abi"]))
    event(result="ok", path=out.replace(os.sep, "/"), size=os.path.getsize(out), game=game)


def compose_ios(a, packs, from_disc=False):
    """Insert already compiled packs without a disc, generated code or Xcode."""
    import ios_pack
    if not a.shell or not os.path.isfile(a.shell):
        die("choose the app without a game first (--shell FILE.ipa)", "no_app_file")
    if a.iso and not from_disc:
        die("choose either a disc or --pack, not both", "app_file")
    stage("validate", "Checking the app and game packs")
    last_percent = [-1]

    def progress_copy(done, total):
        percent = int(100 * done / max(total, 1))
        if percent != last_percent[0]:
            last_percent[0] = percent
            event(progress=done, total=total)

    try:
        out = a.out or ios_ipa.unused_output(os.path.join(OUT, "out", EXECUTABLE + "-personal.ipa"))
        out = ios_pack.insert(a.shell, packs, out,
                              overwrite=a.overwrite, on_stage=lambda: stage("ipa", "Putting your game into the app"),
                              on_progress=progress_copy)
    except (ios_pack.PackError, OSError, ValueError) as e:
        die(str(e), "app_file")
    event(result="ok", path=out.replace(os.sep, "/"), size=os.path.getsize(out))


def refresh_disc_code(game, iso):
    """Validate the selected disc, then reuse its current conversion when possible."""
    iso = os.path.abspath(iso)
    if not os.path.isfile(iso):
        die("the disc image was not found: " + iso, "disc_not_found")
    if game == "sa":
        script = os.path.join(ROOT, "tools", "recompile.py")
        disc_tool = os.path.join(ROOT, "tools", "sa_disc.py")
        generated = generated_dir(game, required=False)
        out = os.path.dirname(generated) if generated else GENERATED.get(game) or os.path.join(ROOT, SPECS[game]["generated"])
        if os.path.basename(os.path.normpath(out)) == "ee":
            out = os.path.dirname(out)
        args = ["--out", out]
    elif game == "bully":
        script = os.path.join(ROOT, "games", "bully", "tools", "recompile.py")
        disc_tool = os.path.join(ROOT, "games", "bully", "tools", "bully_disc.py")
        if GENERATED.get(game):
            die("Bully's disc conversion uses generated-bully; omit --generated when giving a disc", "app_file")
        args = []
    else:
        die("no disc converter for " + game, "app_file")
    # Check the supported executable first, then tie the generated code to the entire selected disc.
    checked = subprocess.run([sys.executable, "-X", "utf8", disc_tool, "check", iso, "--json"],
                             capture_output=True, text=True, encoding="utf-8", errors="replace")
    try:
        disc = json.loads(checked.stdout)
    except ValueError:
        die("could not check the disc: " + (checked.stderr.strip() or "unreadable image"), "wrong_disc")
    if checked.returncode or not disc.get("ok") or disc.get("game") != game:
        die(disc.get("message") or "the disc is not for " + GAMES[game]["name"], "wrong_disc")
    current = subprocess.run([sys.executable, "-X", "utf8", script, "--check", *args, iso],
                             capture_output=True, text=True, encoding="utf-8", errors="replace")
    if current.returncode == 0:
        print("[ios] %s: the recompiled code is current" % GAMES[game]["name"], flush=True)
        return
    stage("recompile", "Recompiling %s from your disc" % GAMES[game]["name"])
    if subprocess.run([sys.executable, "-X", "utf8", script, *args, iso], cwd=ROOT).returncode:
        die("recompiling %s failed (see the output above)" % GAMES[game]["name"], "recompiler_failed")


def insert_games(a, choose=None):
    """The shell with the player's own packs, without Xcode (tools/ios_pack.py). `choose(takes)`: the games to put in, their converted
    code made; every game of the app without it."""
    import ios_pack
    if a.pack:
        return compose_ios(a, a.pack)
    if not a.shell or not os.path.isfile(a.shell):
        die("choose the app without a game first (--shell FILE.ipa)", "no_app_file")
    try:
        takes = ios_pack.shell_takes(a.shell)
        packs = []
        if not choose:
            for g in GAMES:
                check_app_takes(takes, g)
                if a.iso:
                    refresh_disc_code(g, a.iso if isinstance(a.iso, str) else a.iso[0])
        for g in choose(takes) if choose else list(GAMES):
            check_app_takes(takes, g)
            stage("pack-" + g, "Compiling %s for iPhone and iPad" % GAMES[g]["name"])
            packs.append(ios_pack.build_ios_pack(g, os.path.dirname(generated_dir(g)), on_progress=lambda n, of: event(progress=n, total=of)))
        compose_ios(a, packs, from_disc=True)
        return
    except ios_pack.PackError as e:
        die(str(e), "app_file")


def check_app_takes(takes, game):
    import ios_pack
    if game not in takes["games"]:
        die("this app does not run %s" % GAMES[game]["name"], "app_file")
    if ios_pack.interface(ios_pack.game_spec(game))[0] != takes["abi"]:
        die("this app and this version of the PC program do not belong together: take both from the same release", "app_file")


def pack(a):
    for game in GAMES:
        if a.iso:
            refresh_disc_code(game, a.iso)
        write_game_pack(a, game)


# --- device / simulator actions --------------------------------------------------------------------------------------

def bundle_id(cfg):
    b = cfg.get("bundle_id")
    if not b:
        die("not set up: python3 tools/ios.py setup", "not_set_up")
    return b


def install(a):
    cfg = load_local()
    app = app_folder(False)
    if not os.path.isdir(app):
        die("no app at %s: python3 tools/ios.py build" % os.path.relpath(app, ROOT), "no_app")
    dev = pick_device(a.device, cfg)
    stage("install", "Installing on %s" % dev["name"])
    run_on_device(["xcrun", "devicectl", "device", "install", "app", "--device", dev["udid"], app])
    print("Installed. First start: Settings > General > VPN & Device Management > trust your developer certificate "
          "(once per certificate); Developer Mode must be on.")
    event(result="ok", device=dev["udid"])


def simulator_run(cfg):
    app = app_folder(True)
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
    run_on_device(cmd + [bundle_id(cfg)])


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


def use_game(game):
    """The app of `game`: its ios_pack.json, whose "app" is what differs from San Andreas' app."""
    global OUT, LOCAL, EXECUTABLE, APP_NAME, DEFAULT_BUNDLE, GAMES, RECOMPILE
    import ios_pack
    try:
        SPECS[game] = ios_pack.game_spec(game)
    except ios_ipa.PackError as e:
        die(str(e), "no_game")
    app = SPECS[game].get("app")
    if app:
        OUT, EXECUTABLE, DEFAULT_BUNDLE = os.path.join(ROOT, *app["out"].split("/")), app["executable"], app["bundle"]
        LOCAL, APP_NAME = os.path.join(OUT, "local.json"), EXECUTABLE + ".app"
        GAMES, RECOMPILE = {game: {"name": app["name"]}}, app["recompile"]


def ios_parser(description, more=(), discs="?"):
    # "resolve": a game's tool may give an option of its own in place of one of these
    ap = argparse.ArgumentParser(description=description, formatter_class=argparse.RawDescriptionHelpFormatter, conflict_handler="resolve")
    ap.add_argument("command", choices=["setup", "build", "ipa", "shell", "insert", "install", "run", "log", "push-disc", "devices", "icons", "pack", *more])
    ap.add_argument("--out", help="icons: the folder for the icon files; ipa / shell / insert: the .ipa to write")
    ap.add_argument("--shell", metavar="FILE.ipa", help="insert: the app without game code")
    ap.add_argument("--pack", action="append", metavar="FILE.iospack", help="insert: an existing pack (repeat for multiple games)")
    ap.add_argument("--overwrite", action="store_true", help="insert: replace an existing output file")
    ap.add_argument("iso", nargs=discs, help="build / ipa / insert / pack / push-disc: your disc image" if discs == "?" else "build / ipa: your disc images, one a game; push-disc: the disc image")
    ap.add_argument("--device", help="the device: its id (UDID) or name")
    ap.add_argument("--json", action="store_true", help="devices: a JSON list (the launcher)")
    ap.add_argument("--simulators", action="store_true", help="devices: also this Mac's simulators (hidden by default)")
    ap.add_argument("--simulator", action="store_true", help="build / run: the iOS Simulator (arm64)")
    ap.add_argument("--generated", help="the recompiled code in another folder (its ee/, or the folder above)")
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
    return ap


def run_command(a, commands):
    """Runs a.command; `commands`: a game's own ones instead of these."""
    if sys.platform != "darwin" and a.command not in ("icons", "insert"):
        die("the iOS app is built on a Mac (Xcode)", "not_macos")
    global LTO, LEGACY_LAUNCHER
    LTO = not (a.no_lto or a.opt == "quick" or os.environ.get("SA_IOS_LTO") == "0")
    if a.opt == "lto":
        LTO = True
    LEGACY_LAUNCHER = a.legacy_launcher or os.environ.get("SA_IOS_LEGACY_LAUNCHER") == "1"
    if a.progress == "json":
        os.environ["SA_PROGRESS"] = "json"
    {"setup": setup, "build": build, "ipa": ipa, "shell": shell, "insert": insert_games, "pack": pack, "install": install, "run": run_app, "log": log, "push-disc": push_disc,
     "devices": list_devices, "icons": icons, **commands}[a.command](a)


def main():
    ap = ios_parser(__doc__)
    ap.add_argument("--game", default="sa", help="the app of another game: bully (default: San Andreas)")
    a = ap.parse_args()
    use_game(a.game)
    if a.generated:
        GENERATED[a.game] = a.generated
    run_command(a, {})


if __name__ == "__main__":
    main()
