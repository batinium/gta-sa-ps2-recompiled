#!/usr/bin/env python3
"""The launcher's Mobile page, checked without a phone, a window, Xcode or the Android tools.

The page is a guided walk, one step at a time for Android and for iPhone / iPad (screens/mobile.cpp), modelled on the first-run
pages; "Overview" is the older one-page checklist with a button that does the next missing step (launcher/model/mobile_flow.h).
This drives answers of the tools (what `phone.py status --json`, `android.py doctor --json` and `key-status --json`, `phone.py
devices --json` and `ios.py devices --json` print) through the launcher as a fixture file. The answers are the tools' REAL ones,
saved in tests/mobile_flow/ with serials, ids, user names and paths scrubbed; the other states are made from them by changing
one thing. It checks:

  * the order of the flow: tools -> app -> disc -> game pack -> phone -> install -> open (`GTASALauncher --mobile-flow`)
  * the wizard: the seven steps of each platform in their order, which are green in every state, which is the first still to
    do (it gets the ring), and that the page opens at step 1 whatever is done already (`--state` says where): nothing is skipped
  * a task started from the page returns to THAT page, at the step that started it, with its result (ok or failed) and the next step
    offered; from another page it returns to that page; started from nowhere, to nowhere (`--fake-task`, tests/mobile_flow/fake_task.py)
  * a picture of every step, both platforms, 900x600 and 1100x700, English and German; no two of them alike
  * the checklist's green / amber marks for every state, with and without the doctor's answer (an older tools folder)
  * a button that cannot act always says why, and names the step that clears it (never only grey)
  * every state draws the page offscreen (`--screenshot --mobile-fixture`) at 900x600 and 1100x700, in English and German,
    and different states look different
  * the fields the launcher reads are the fields the tools write (a renamed field fails here), and every error code the phone
    tools stop with has plain words in the launcher
  * the tools it calls by name exist where they should (phone.py select / selected / open, --serial)

Usage:  python3 tools/launcher_mobile_page_check.py [path/to/GTASALauncher] [--keep DIR] [--same-as OTHER_LAUNCHER]
        (--keep: leave the pictures in DIR; --same-as: the other pages' pictures are byte for byte those of OTHER_LAUNCHER, say the
        launcher before this page changed)
        python3 tools/launcher_mobile_page_check.py --self-test    (checks the checker's own fixtures, no launcher needed)
Exit code 0 when everything holds. Nothing is installed, no phone is touched, no window opens. Every launcher and tool run
uses a scratch data home and HOME in the run's temporary folder (tools/launcher_hits.py scratch_env), so the page does not
depend on (or write into) this computer's own data, settings or phone selection.
"""
import copy
import hashlib
import json
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
failures = []
sys.path.insert(0, os.path.join(ROOT, "tools"))
import launcher_hits  # noqa: E402  scratch_env: the launcher's data home and HOME in a scratch folder
SCRATCH = {"dir": None}  # main() sets the run's temporary folder; every run() takes its scratch env from there


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)


# ---- the fixtures: what the tools really answer ------------------------------------------------------------------------
# tests/mobile_flow/ holds the real, read-only answers of the tools on a Mac with an Android phone and an iPad attached
# (serials, ids, user names and paths scrubbed): phone.py status / devices / selected, android.py doctor / key-status,
# ios.py devices. The states below are made from them by changing one thing at a time, so a field the launcher reads that
# the tools do not write fails here.
FIXTURE_DIR = os.path.join(ROOT, "tests", "mobile_flow")


def real(name):
    with open(os.path.join(FIXTURE_DIR, name), encoding="utf-8") as f:
        return json.load(f)


REAL_STATUS, REAL_DOCTOR = real("phone-status.json"), real("android-doctor.json")
REAL_KEY, REAL_PHONES, REAL_IOS = real("android-key-status.json"), real("phone-devices.json"), real("ios-devices.json")
OUT = "/data/android/out"


def phone(serial="PHONESERIAL0001", state="device", model="PNM-N49", android="17", kind="physical", verdict=None, reason=""):
    d = {"serial": serial, "kind": kind, "state": state, "state_reason": reason, "model": model if state == "device" else "",
         "android": android if state == "device" else "", "sdk": 37, "abi": "arm64-v8a", "vulkan": 4210688, "gpu": ""}
    d["verdict"] = verdict or {"ok": state == "device", "text": reason or "Can run the app (the app's own device check has the last word)"}
    return d


def status(tools=True, apk=False, prebuilt=False, pack=False, match=None, devices=(), adb=True):
    st = copy.deepcopy(REAL_STATUS)
    if not tools:
        st.update(sdk="", sdkmanager="", ndk=False, cmake=False, java={"ok": False, "path": "", "version": ""}, missing=["jdk", "sdk"],
                  download_mb=900)
    if not adb:
        st["adb"] = ""
    st["apk"] = {"path": OUT + "/GTASARecompiled-debug.apk", "present": True, "size": 90_000_000, "abi": "ab12cd34", "time": 1700000000,
                 **({"prebuilt": True} if prebuilt else {})} if apk else {"path": OUT + "/GTASARecompiled-debug.apk", "present": False}
    st["pack"] = {"path": OUT + "/GTASARecompiled-pack.sapack", "present": True, "size": 213_000_000, "abi": "ab12cd34", "source": "0.1.0",
                  "time": 1700000000} if pack else {"path": OUT + "/GTASARecompiled-pack.sapack", "present": False}
    st["abi_match"] = match
    st["devices"] = list(devices)
    return st


def doctor(tools=True, devices=(), licences=None):
    """android.py doctor --json: ready (all needed items ok; the release key stays optional and absent), or as it was found on the
    real machine (the licences not accepted, the source libraries not fetched), or with the computer's tools missing."""
    d = copy.deepcopy(REAL_DOCTOR)
    if tools is True:
        for it in d["items"]:
            if not it.get("optional"):
                it.update(ok=True, fix=None, detail="installed" if it["detail"] in ("1 to accept", "0 of 6 fetched") else it["detail"])
        d.update(ok=True, missing=[], download_mb=0)
        d["licences"] = {"known": True, "accepted": True, "pending": []}
    elif tools == "found":
        pass  # the real machine as it was
    else:  # no JDK, no SDK: everything needed is missing
        for it in d["items"]:
            if not it.get("optional") and it["id"] != "git":
                it.update(ok=False, detail="not found", fix={"command": "python3 tools/android.py setup", "download_mb": 100, "needs_licence": True})
        d.update(ok=False, missing=[i["id"] for i in d["items"] if not i["ok"] and not i.get("optional")], download_mb=900, sdk="")
    if licences is not None:
        d["licences"] = licences
    d["phones"] = list(devices)
    return d


def doctor_licences_open(devices=()):
    d = doctor(devices=devices)
    for it in d["items"]:
        if it["id"] == "licences":
            it.update(ok=False, detail="1 to accept", fix={"command": "python3 tools/android.py accept-licences", "download_mb": 0, "needs_licence": False})
    d.update(ok=False, missing=["licences"], licences=copy.deepcopy(REAL_DOCTOR["licences"]))
    return d


def key_status(present=False):
    k = copy.deepcopy(REAL_KEY)
    if present:
        k.update(exists=True, password_available=True, password_store="keychain", fingerprint_sha256="AB:CD:12:34:56:78:9A:BC:DE:F0:11:22:33:44:55:66:77:88:99:AA:BB:CC:DD:EE:FF:00:11:22:33:44:55:66",
                 created="2026-11-20")
    return k


OK = phone()
OLD = phone("PHONESERIAL0002", model="Old Phone", android="9",
            verdict={"ok": False, "text": "Android 9 is too old: the app needs Android 10 (API 29) or newer"})
FIXTURES = {
    # name: (fixture, expected next step, expected marks tools/disc/app/pack/phone/installed, install blocked?, the fix for it)
    "fresh": (dict(status=status(tools=False, adb=False), doctor=doctor(tools=False), disc=False),
              "setup_tools", "------", True, "setup_tools"),
    # exactly what the tools said on the maker's Mac (tests/mobile_flow): licences to accept, libraries to fetch, a phone ready
    "real_machine": (dict(status=REAL_STATUS, doctor=REAL_DOCTOR, key=REAL_KEY, ios_devices=REAL_IOS, disc=True),
                     "setup_tools", "-+--+-", True, "setup_tools"),
    "real_machine_no_disc": (dict(status=REAL_STATUS, doctor=REAL_DOCTOR, key=REAL_KEY, ios_devices=REAL_IOS, disc=False),
                             "setup_tools", "----+-", True, "setup_tools"),
    # the tools ready, a phone connected, but the app and the pack were never made
    "user_machine": (dict(status=status(devices=[OK]), doctor=doctor(devices=[OK]), disc=True),
                     "build_app", "++--+-", True, "build_app"),
    "user_machine_no_doctor": (dict(status=status(devices=[OK]), doctor=None, disc=True),
                               "build_app", "++--+-", True, "build_app"),
    # only Google's licences are open (a person has to accept them: nothing else is missing)
    "licences_only": (dict(status=status(devices=[OK]), doctor=doctor_licences_open(devices=[OK]), disc=True),
                      "setup_tools", "-+--+-", True, "setup_tools"),
    "tools_missing_pack_needed": (dict(status=status(tools=False, apk=True, prebuilt=True, devices=[OK]), doctor=doctor(tools=False), disc=True),
                                  "setup_tools", "-+" "+-+-", True, "setup_tools"),
    "apk_chosen_no_disc": (dict(status=status(apk=True, prebuilt=True, devices=[OK]), doctor=doctor(devices=[OK]), disc=False),
                           "choose_disc", "+-+-+-", True, "choose_disc"),
    "disc_ready_no_pack": (dict(status=status(apk=True, devices=[OK]), doctor=doctor(devices=[OK]), disc=True),
                           "prepare_pack", "++" "+-+-", True, "prepare_pack"),
    "pack_mismatch": (dict(status=status(apk=True, pack=True, match=False, devices=[OK]), doctor=doctor(devices=[OK]), disc=True),
                      "prepare_pack", "+++-+-", True, "prepare_pack"),
    "no_phone": (dict(status=status(apk=True, pack=True, match=True), doctor=doctor(), disc=True),
                 "find_phone", "++++--", True, "find_phone"),
    "unauthorized": (dict(status=status(apk=True, pack=True, match=True, devices=[phone(state="unauthorized", reason="Not authorised")]),
                          doctor=doctor(devices=[phone(state="unauthorized", reason="Not authorised")]), disc=True),
                     "find_phone", "++++--", True, "find_phone"),
    "phone_too_old": (dict(status=status(apk=True, pack=True, match=True, devices=[OLD]), doctor=doctor(devices=[OLD]), disc=True),
                      "find_phone", "++++--", True, "find_phone"),
    "ready_to_install": (dict(status=status(apk=True, pack=True, match=True, devices=[OK]), doctor=doctor(devices=[OK]), disc=True),
                         "install", "+++++-", False, "install"),
    "installed": (dict(status=status(apk=True, pack=True, match=True, devices=[OK]), doctor=doctor(devices=[OK]), disc=True, installed=True),
                  "open_app", "++++++", False, "install"),
    "two_phones": (dict(status=status(apk=True, pack=True, match=True, devices=[OK, phone("PHONESERIAL0003", model="Galaxy S24")]),
                        doctor=doctor(), disc=True),
                   "find_phone", "++++--", True, "find_phone"),
    "two_phones_chosen": (dict(status=status(apk=True, pack=True, match=True, devices=[OK, phone("PHONESERIAL0003", model="Galaxy S24")]),
                               doctor=doctor(), disc=True, chosen="PHONESERIAL0003"),
                          "install", "+++++-", False, "install"),
    "emulator": (dict(status=status(apk=True, pack=True, match=True, devices=[phone("emulator-5554", model="sdk_gphone64", kind="emulator")]),
                      doctor=doctor(), disc=True),
                 "install", "+++++-", False, "install"),
    # the question panels and the folded parts, as the page shows them when opened
    "licence_panel": (dict(status=status(tools=False, adb=False), doctor=doctor(tools=False), disc=True, open="licence"),
                      "setup_tools", "-+----", True, "setup_tools"),
    "licence_panel_real": (dict(status=REAL_STATUS, doctor=REAL_DOCTOR, key=REAL_KEY, disc=True, open="licence"),
                           "setup_tools", "-+--+-", True, "setup_tools"),
    "install_panel": (dict(status=status(apk=True, pack=True, match=True, devices=[OK]), doctor=doctor(devices=[OK]), disc=True, open="install"),
                      "install", "+++++-", False, "install"),
    "details_open": (dict(status=status(devices=[OK]), doctor=doctor(devices=[OK]), disc=True, open="details"),
                     "build_app", "++--+-", True, "build_app"),
    "details_real": (dict(status=REAL_STATUS, doctor=REAL_DOCTOR, key=REAL_KEY, disc=True, open="details"),
                     "setup_tools", "-+--+-", True, "setup_tools"),
    "maintainer_no_key": (dict(status=status(apk=True, pack=True, match=True, devices=[OK]), doctor=doctor(devices=[OK]), key=key_status(False),
                               disc=True, open="maintainer"), "install", "+++++-", False, "install"),
    "maintainer_key": (dict(status=status(apk=True, pack=True, match=True, devices=[OK]), doctor=doctor(devices=[OK]), key=key_status(True),
                            disc=True, open="maintainer"), "install", "+++++-", False, "install"),
    "key_panel": (dict(status=status(apk=True, pack=True, match=True, devices=[OK]), doctor=doctor(devices=[OK]), key=key_status(False),
                       disc=True, open="maintainer key"), "install", "+++++-", False, "install"),
    # the Mobile page's iPhone / iPad part, on the real ios.py answer (the page only draws it on a Mac)
    "ios_real": (dict(status=status(apk=True, pack=True, match=True, devices=[OK]), doctor=doctor(devices=[OK]), ios_devices=REAL_IOS, disc=True,
                      open="details"), "install", "+++++-", False, "install"),
}
# (the marks strings above are tools, disc, app, pack, phone, installed: "+" green, "-" amber; spaces are ignored)
# these states are drawn on the Overview (the one-page checklist); the wizard's own states are below
for _name, _v in FIXTURES.items():
    _v[0]["open"] = ("overview " + _v[0].get("open", "")).strip()


# ---- the wizard: one step at a time, for Android and for iPhone / iPad ---------------------------------------------------
ANDROID_STEPS = ("computer", "disc", "app", "pack", "phone", "install", "ready")
IOS_STEPS = ("mac", "signing", "device", "build", "install", "disc", "ready")
IOS_TEAM = "TEAMID0000"
IOS_PROFILE_PROBLEM = ("no provisioning profile for io.example.sa.teamid0000 on team TEAMID0000 and this device: python3 tools/ios.py setup "
                       "--provision (or build any app for this device once in Xcode with automatic signing)")


def ios_setup(result="ok", problems=()):
    """ios.py setup --progress json's last event: {result: ok, team, ...} or {result: problems, problems: [...]}."""
    if result == "ok":
        return {"result": "ok", "team": IOS_TEAM, "bundle_id": "io.example.sa.teamid0000", "device": REAL_IOS[0]["id"]}
    return {"result": result, "problems": list(problems)}


IOS_LINES_OK = ["  Xcode 27.0", "  signing identity: Apple Development: Test (team TEAMID0000)", "  device: Test iPad, iPad Pro 13-inch (M4), iOS 26.6.2, paired",
                "  provisioning profile: iOS Team Provisioning Profile (explicit, until 2027-01-01)",
                "  NOTE: a free (Personal Team) profile: the app stops opening after 7 days; build and install again"]
IOS_LINES_NO_XCODE = ["[ios] Checking Xcode, signing and the device",
                      "Xcode not found: install it from the App Store, open it once, then: sudo xcode-select -s /Applications/Xcode.app"]


def second_ios_device():
    d = copy.deepcopy(REAL_IOS[0])
    d.update(id="00000000-0000000000000002", udid="00000000-0000000000000002", name="Test iPhone", model="iPhone 17 Pro", os="26.6.2")
    return d


def ios_fx(setup=None, lines=IOS_LINES_OK, devices=None, disc=True, **more):
    fx = dict(status=status(devices=[OK]), doctor=doctor(devices=[OK]), ios_devices=copy.deepcopy(REAL_IOS if devices is None else devices),
              ios_setup=setup or ios_setup(), ios_lines=list(lines), disc=disc)
    fx.update(more)
    return fx


def android_fx(tools=True, apk=False, pack=False, disc=True, devices=(OK,), **more):
    fx = dict(status=status(tools=tools, apk=apk, prebuilt=apk and not tools, pack=pack, match=True if (apk and pack) else None, devices=list(devices)),
              doctor=doctor(tools=tools, devices=list(devices)), disc=disc)
    fx.update(more)
    return fx


# name: (fixture, platform, marks of the seven steps, the first step that is not done)
WIZARD_STATES = {
    "a_fresh": (dict(status=status(tools=False, adb=False), doctor=doctor(tools=False), disc=False), "android", "-------", "computer"),
    "a_no_disc": (android_fx(disc=False), "android", "+---+--", "disc"),
    "a_no_app": (android_fx(disc=True), "android", "++--+--", "app"),
    "a_no_pack": (android_fx(apk=True), "android", "+++-+--", "pack"),
    "a_no_phone": (android_fx(apk=True, pack=True, devices=()), "android", "++++---", "phone"),
    "a_unauthorized": (android_fx(apk=True, pack=True, devices=(phone(state="unauthorized", reason="Not authorised"),)), "android", "++++---", "phone"),
    "a_ready_to_install": (android_fx(apk=True, pack=True), "android", "+++++--", "install"),
    # the app and the pack are in hand (a ready-made APK, a pack made earlier): the tools are not needed, so that step is skipped
    "a_prebuilt_no_tools": (android_fx(tools=False, apk=True, pack=True), "android", "+++++--", "install"),
    "a_installed": (android_fx(apk=True, pack=True, installed=True), "android", "+++++++", "ready"),
    "i_unchecked": (dict(status=status(devices=[OK]), doctor=doctor(devices=[OK]), disc=True), "ios", "-------", "mac"),
    "i_no_xcode": (ios_fx(setup=ios_setup("error"), lines=IOS_LINES_NO_XCODE), "ios", "--+----", "mac"),
    "i_no_profile": (ios_fx(setup=ios_setup("problems", [IOS_PROFILE_PROBLEM]), lines=IOS_LINES_OK[:3]), "ios", "+-+----", "signing"),
    "i_no_device": (ios_fx(devices=[]), "ios", "++-----", "device"),
    "i_unpaired": (ios_fx(devices=[dict(REAL_IOS[0], state="unpaired", paired=False, why="Not paired")]), "ios", "++-----", "device"),
    "i_two_devices": (ios_fx(devices=[REAL_IOS[0], second_ios_device()]), "ios", "++-----", "device"),
    "i_two_devices_chosen": (ios_fx(devices=[REAL_IOS[0], second_ios_device()], ios_chosen=second_ios_device()["id"]), "ios", "+++----", "build"),
    "i_simulator_only": (ios_fx(devices=[dict(REAL_IOS[0], kind="simulator", name="iPhone 17 Simulator")]), "ios", "++-----", "device"),
    "i_ready_to_build": (ios_fx(), "ios", "+++----", "build"),
    "i_code_missing": (ios_fx(setup=ios_setup("problems", ["no recompiled code (generated-sa/ee)"])), "ios", "+++----", "build"),
    "i_built": (ios_fx(ios_built=True), "ios", "++++---", "install"),
    "i_installed": (ios_fx(ios_built=True, ios_installed=True), "ios", "+++++--", "disc"),
    "i_all_done": (ios_fx(ios_built=True, ios_installed=True, ios_disc_done=True), "ios", "+++++++", "ready"),
}

# a picture of every step, both platforms: (fixture, the words of `open` that put the card on it)
STEP_SHOTS = {
    "a1-computer": (WIZARD_STATES["a_fresh"][0], "android step:computer"),
    "a1-computer-licence": (WIZARD_STATES["a_fresh"][0], "android step:computer confirm:licence"),
    "a2-disc": (WIZARD_STATES["a_no_disc"][0], "android step:disc"),
    "a3-app": (WIZARD_STATES["a_no_app"][0], "android step:app"),
    "a4-pack": (WIZARD_STATES["a_no_pack"][0], "android step:pack"),
    "a5-phone": (WIZARD_STATES["a_unauthorized"][0], "android step:phone"),
    "a6-install": (WIZARD_STATES["a_ready_to_install"][0], "android step:install"),
    "a6-install-ask": (WIZARD_STATES["a_ready_to_install"][0], "android step:install confirm:install"),
    "a7-ready": (WIZARD_STATES["a_installed"][0], "android step:ready"),
    "i1-mac": (WIZARD_STATES["i_no_xcode"][0], "ios step:mac"),
    "i2-signing": (WIZARD_STATES["i_no_profile"][0], "ios step:signing"),
    "i2-signing-ask": (WIZARD_STATES["i_no_profile"][0], "ios step:signing confirm:provision"),
    "i3-device": (WIZARD_STATES["i_two_devices"][0], "ios step:device"),
    "i4-build": (WIZARD_STATES["i_ready_to_build"][0], "ios step:build"),
    "i4-build-quick": (dict(WIZARD_STATES["i_ready_to_build"][0], ios_opt="quick"), "ios step:build"),
    "i5-install": (WIZARD_STATES["i_built"][0], "ios step:install"),
    "i6-disc": (WIZARD_STATES["i_installed"][0], "ios step:disc"),
    "i6-disc-advanced": (WIZARD_STATES["i_installed"][0], "ios step:disc advanced confirm:disc"),
    "i7-ready": (WIZARD_STATES["i_all_done"][0], "ios step:ready"),
    "i7-ready-details": (WIZARD_STATES["i_all_done"][0], "ios step:ready wdetails"),
}


def write_fixture(folder, name, fx):
    path = os.path.join(folder, name + ".json")
    with open(path, "w", encoding="utf-8") as f:
        json.dump(fx, f)
    return path


def sha(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


def run(cmd, timeout=120, env=None):
    if SCRATCH["dir"] is None:
        SCRATCH["dir"] = tempfile.mkdtemp(prefix="sa_mobile_")
    e = launcher_hits.scratch_env(os.path.join(SCRATCH["dir"], "env"))  # never the real data home / HOME
    e.update(env or {})
    return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout, env=e)


def flow_of(exe, path, lang="en"):
    r = run([exe, "--mobile-flow", path], env={"SA_LANG": lang})
    if r.returncode != 0:
        return None
    try:
        return json.loads(r.stdout)
    except ValueError:
        return None


def tool_error_codes():
    """The codes tools/phone.py, android.py, android_doctor.py and ios.py stop with (die / fail), and phone.py's device_<state>."""
    import ast
    import re
    found = set()
    for name in ("android", "phone", "ios", "android_doctor", "android_keys", "android_deps", "android_env"):
        with open(os.path.join(ROOT, "tools", name + ".py"), encoding="utf-8") as f:
            tree = ast.parse(f.read())
        for n in ast.walk(tree):
            if isinstance(n, ast.Call) and getattr(n.func, "id", getattr(n.func, "attr", "")) in ("die", "fail"):
                for a in n.args[1:] + [k.value for k in n.keywords]:
                    if isinstance(a, ast.Constant) and isinstance(a.value, str) and re.fullmatch(r"[a-z_]+", a.value) and a.value != "usage":
                        found.add(a.value)
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import phone as phone_tool
    found |= {"device_" + s.replace(" ", "_") for s in phone_tool.ADB_STATES}
    return found


def self_test():
    """The fixtures are well formed and every state has an expectation."""
    for name, (fx, nxt, marks, blocked, fix) in FIXTURES.items():
        m = marks.replace(" ", "")
        check(len(m) == 6 and set(m) <= {"+", "-"}, f"fixture {name}: six marks")
        check(isinstance(fx["status"], dict), f"fixture {name}: a status")
    check(len({v[1] for v in FIXTURES.values()}) == 7, "the fixtures reach all seven next steps")
    for name, (fx, platform, marks, first) in WIZARD_STATES.items():
        check(len(marks) == 7 and set(marks) <= {"+", "-"}, f"wizard state {name}: seven marks")
        steps = ANDROID_STEPS if platform == "android" else IOS_STEPS
        check(first in steps, f"wizard state {name}: its first step to do is one of its platform")
        check(first == steps[marks.index("-")] if "-" in marks else first == steps[-1], f"wizard state {name}: that is the first step that is not done")
    check({v[1] for v in WIZARD_STATES.values()} == {"android", "ios"}, "wizard states for both platforms")
    check({v[3] for v in WIZARD_STATES.values() if v[1] == "android"} == set(ANDROID_STEPS), "Android: every step is the first to do in some state")
    check({v[3] for v in WIZARD_STATES.values() if v[1] == "ios"} == set(IOS_STEPS), "iOS: every step is the first to do in some state")
    check(len({s.split("step:")[1].split()[0] for _, s in STEP_SHOTS.values() if "android" in s}) == 7, "a picture for each of the seven Android steps")
    check(len({s.split("step:")[1].split()[0] for _, s in STEP_SHOTS.values() if "ios" in s}) == 7, "a picture for each of the seven iPhone / iPad steps")
    return 0 if not failures else 1


def main():
    args = sys.argv[1:]
    if "--self-test" in args:
        return self_test()
    same_as = launcher_hits.pop_option(args, "--same-as")
    keep = launcher_hits.pop_option(args, "--keep")
    exe = args[0] if args else os.path.join(ROOT, "GTASALauncher.app", "Contents", "MacOS", "GTASALauncher")
    if not os.path.isfile(exe):
        exe = os.path.join(ROOT, "GTASALauncher.exe" if os.name == "nt" else "GTASALauncher")
    if not os.path.isfile(exe):
        print("no launcher at", exe, "(python3 tools/build.py --launcher)")
        return 2
    work = tempfile.mkdtemp(prefix="sa_mobile_")
    SCRATCH["dir"] = work
    pics = keep or work
    os.makedirs(pics, exist_ok=True)

    paths = {n: write_fixture(work, n, v[0]) for n, v in FIXTURES.items()}

    # ---- the flow's logic: order, marks, reasons ----
    for name, (fx, nxt, marks, blocked, fix) in FIXTURES.items():
        flow = flow_of(exe, paths[name])
        if flow is None:
            check(False, f"{name}: the flow is worked out")
            continue
        got = "".join("+" if i["ok"] else "-" for i in flow["items"])
        check(flow["next"] == nxt, f"{name}: the next step is {nxt} (got {flow['next']})")
        check(got == marks.replace(" ", ""), f"{name}: the checklist marks {marks} (got {got})")
        check(bool(flow["install_blocked"]) == blocked, f"{name}: the install button {'says why it cannot act' if blocked else 'can act'}")
        if blocked:
            check(flow["install_fix"] == fix, f"{name}: the install button's fix is {fix} (got {flow['install_fix']})")
        check(bool(flow["label"]) and bool(flow["why"]), f"{name}: the main button has a label and a reason")

    # ---- the wizard: order, marks, the first step that is not done ----
    wpaths = {n: write_fixture(work, n, v[0]) for n, v in WIZARD_STATES.items()}
    for name, (fx, platform, marks, first) in WIZARD_STATES.items():
        flow = flow_of(exe, wpaths[name])
        if flow is None:
            check(False, f"{name}: the wizard is worked out")
            continue
        wiz = flow[platform + "_wizard"]
        steps = ANDROID_STEPS if platform == "android" else IOS_STEPS
        check([s["id"] for s in wiz["steps"]] == list(steps), f"{name}: the {platform} steps come in their order")
        got = "".join("+" if s["ok"] else "-" for s in wiz["steps"])
        check(got == marks, f"{name}: the steps' marks {marks} (got {got})")
        check(wiz["first"] == first, f"{name}: the first step that is not done is {first} (got {wiz['first']})")
        check(all(s["title"] and s["detail"] for s in wiz["steps"]), f"{name}: every step has a name and says where it stands")
    ios_flow = lambda n: flow_of(exe, wpaths[n])["ios"]
    check(ios_flow("i_no_profile")["need_profile"], "iOS: a missing provisioning profile offers to create one")
    check(ios_flow("i_code_missing")["code_missing"], "iOS: the game's code not made from the disc yet is named (the build needs it)")
    check(ios_flow("i_ready_to_build")["devices_usable"] == 1 and ios_flow("i_simulator_only")["devices_usable"] == 0, "iOS: a simulator is never offered as a device")
    check(ios_flow("i_two_devices")["devices_usable"] == 2 and ios_flow("i_two_devices")["device"] == "" and
          ios_flow("i_two_devices_chosen")["device"] == "Test iPhone", "iOS: with two devices one has to be chosen")
    check(ios_flow("i_ready_to_build")["free_account"], "iOS: the free Apple ID's 7-day note is read from setup's output")
    wde = flow_of(exe, wpaths["a_no_app"], "de")
    wen = flow_of(exe, wpaths["a_no_app"])
    check(wde and wen and wde["android_wizard"]["steps"][0]["title"] != wen["android_wizard"]["steps"][0]["title"], "the steps' names follow the language")

    # the doctor's answer is optional: the same state with and without it gives the same flow
    a, b = flow_of(exe, paths["user_machine"]), flow_of(exe, paths["user_machine_no_doctor"])
    check(a and b and a["next"] == b["next"] and [i["ok"] for i in a["items"]] == [i["ok"] for i in b["items"]],
          "a missing doctor answer gives the same flow (tolerant parser)")
    # an empty, broken or alien doctor does not break it
    odd = write_fixture(work, "odd", {"status": FIXTURES["user_machine"][0]["status"], "doctor": {"items": "x", "phones": 3, "licences": [], "missing": 5}, "disc": True})
    o = flow_of(exe, odd)
    check(o is not None and o["next"] == "build_app", "an odd doctor answer is ignored")
    # the real answers: the launcher reads the fields the tools write (the checks below fail when a field is renamed)
    rm = flow_of(exe, paths["real_machine"])
    check(rm is not None and rm["licences_pending"] == len(REAL_DOCTOR["licences"]["pending"]) > 0,
          "real doctor: the licences still to accept are counted (%s)" % (rm or {}).get("licences_pending"))
    check(rm is not None and not rm["tools_ok"], "real doctor: licences and libraries missing, so the tools are not ready")
    check(rm is not None and rm["phone"] == REAL_PHONES[0]["serial"] and rm["phones_ready"] == 1, "real devices: the connected phone is ready")
    check(rm is not None and [i["ok"] for i in rm["items"]][4], "real devices: the Phone line is green (state device, verdict ok)")
    check(rm is not None and rm["download_mb"] == REAL_DOCTOR["download_mb"], "the doctor's download size is used (%s MB)" % REAL_DOCTOR["download_mb"])
    pt = flow_of(exe, paths["phone_too_old"])
    check(pt is not None and "too old" in pt["install_blocked"] and pt["hint"] == "", "a phone the tool's verdict refuses: its sentence is the reason, no USB steps")
    ua = flow_of(exe, paths["unauthorized"])
    check(ua is not None and "Allow" in ua["install_blocked"] and ua["hint"] == "usb", "an unauthorised phone: tap Allow, and the USB steps")
    # the user's case, in words
    um = flow_of(exe, paths["user_machine"])
    check(um is not None and "app" in um["install_blocked"] and "pack" in um["install_blocked"], "the greyed-out case names the app and the pack to make")
    de = flow_of(exe, paths["user_machine"], "de")
    check(um is not None and de is not None and de["label"] != um["label"], "the texts follow the language (German differs)")

    # ---- the page draws: every state, two sizes, two languages ----
    sizes = ("900x600", "1100x700", "1000x1800")  # the tall one shows the whole page (the folded parts are below the first screen)
    hashes = {}
    for lang in ("en", "de"):
        for size in sizes:
            for name in FIXTURES:
                out = os.path.join(pics, f"mobile-{name}-{lang}-{size}.png")
                r = run([exe, "--screenshot", out, "--screen", "sheet:mobile", "--mobile-fixture", paths[name], "--size", size,
                         "--wait", "1.5"], env={"SA_LANG": lang})
                ok = r.returncode == 0 and os.path.isfile(out) and os.path.getsize(out) > 5000
                if not ok:
                    check(False, f"{name} {lang} {size}: drawn ({r.returncode}) {r.stderr.strip()[:120]}")
                    continue
                with open(out, "rb") as f:
                    hashes[(name, lang, size)] = hashlib.sha256(f.read()).hexdigest()
    check(len(hashes) == len(FIXTURES) * 6, f"{len(hashes)} of {len(FIXTURES) * 6} pictures drawn")
    for lang in ("en", "de"):
        distinct = {hashes[k] for k in hashes if k[1] == lang and k[2] == "1000x1800" and k[0] != "user_machine_no_doctor"}
        check(len(distinct) == len(FIXTURES) - 1, f"{lang}: every state looks different ({len(distinct)} of {len(FIXTURES) - 1})")
        check(hashes.get(("user_machine", lang, "1100x700")) == hashes.get(("user_machine_no_doctor", lang, "1100x700")),
              f"{lang}: with and without the doctor's answer the page is the same")
    check(all(hashes.get((n, "en", "1100x700")) != hashes.get((n, "de", "1100x700")) for n in FIXTURES if (n, "de", "1100x700") in hashes),
          "German pictures differ from English ones")

    # ---- the wizard draws: the page opens at step 1, and every step has a picture ----
    for name, (fx, platform, marks, first) in WIZARD_STATES.items():
        out = os.path.join(pics, f"wizard-{name}-en-1100x700.png")
        # (the page opens on Android unless the fixture says "ios": the walk of each platform has its own step)
        fpath = write_fixture(work, "open-" + name, dict(fx, open="ios" if platform == "ios" else "android"))
        r = run([exe, "--screenshot", out, "--screen", "sheet:mobile", "--mobile-fixture", fpath, "--size", "1100x700", "--wait", "1.5", "--state"],
                env={"SA_LANG": "en"})
        want = 0 if platform == "android" else 100  # step 1, done or not
        if name == "i_unchecked":
            want = -1  # nothing is known yet: the card says it is checking, no step is shown
        check(f"sheet=mobile" in r.stdout and f"page={want} " in r.stdout, f"{name}: the page opens on step 1 ({platform}; state: {r.stdout.strip().splitlines()[-1] if r.stdout.strip() else r.stderr.strip()[:80]})")
    shot_hashes = {}
    spaths = {n: write_fixture(work, "step-" + n, dict(v[0], open=v[1])) for n, v in STEP_SHOTS.items()}
    for lang in ("en", "de"):
        for size in ("900x600", "1100x700"):
            for name in STEP_SHOTS:
                out = os.path.join(pics, f"step-{name}-{lang}-{size}.png")
                r = run([exe, "--screenshot", out, "--screen", "sheet:mobile", "--mobile-fixture", spaths[name], "--size", size, "--wait", "3"], env={"SA_LANG": lang})
                if r.returncode != 0 or not os.path.isfile(out) or os.path.getsize(out) < 5000:
                    check(False, f"step {name} {lang} {size}: drawn ({r.returncode}) {r.stderr.strip()[:100]}")
                    continue
                with open(out, "rb") as f:
                    shot_hashes[(name, lang, size)] = hashlib.sha256(f.read()).hexdigest()
    check(len(shot_hashes) == len(STEP_SHOTS) * 4, f"{len(shot_hashes)} of {len(STEP_SHOTS) * 4} step pictures drawn")
    for lang in ("en", "de"):
        for size in ("900x600", "1100x700"):
            distinct = {shot_hashes[k] for k in shot_hashes if k[1] == lang and k[2] == size}
            check(len(distinct) == len(STEP_SHOTS), f"{lang} {size}: every step looks different ({len(distinct)} of {len(STEP_SHOTS)})")
    check(all(shot_hashes.get((n, "en", "1100x700")) != shot_hashes.get((n, "de", "1100x700")) for n in STEP_SHOTS), "German step pictures differ from English ones")
    check(shot_hashes.get(("a1-computer", "en", "900x600")) != shot_hashes.get(("a1-computer", "en", "1100x700")), "the step page follows the window's size")

    # ---- a task started from the page comes back to that page, at that step, with its result ----
    fake = os.path.join(ROOT, "tests", "mobile_flow", "fake_task.py")
    home = os.path.join(work, "home")
    os.makedirs(home, exist_ok=True)

    def returns(fixture, screen, kind, error="", name="return"):
        out = os.path.join(pics, f"{name}.png")
        env = {"SA_LANG": "en", "SA_HOME": home}
        if error:
            env["SA_FAKE_ERROR"] = error
        cmd = [exe, "--screenshot", out, "--mobile-fixture", fixture, "--size", "1100x700", "--wait", "6", "--state", "--fake-task", fake, "--fake-kind", kind]
        if screen:
            cmd[3:3] = ["--screen", screen]
        r = run(cmd, env=env, timeout=180)
        line = next((l for l in r.stdout.splitlines() if l.startswith("state:")), "")
        return dict(kv.split("=", 1) for kv in line[6:].split()), out

    build_at = write_fixture(work, "ios-at-build", dict(WIZARD_STATES["i_ready_to_build"][0], open="ios step:build"))
    st, pic = returns(build_at, "sheet:mobile", "ios_build", name="return-ios-ok")
    check(st.get("sheet") == "mobile" and st.get("page") == "103", f"iOS build that went well: back on the Mobile page at the Build step ({st})")
    check(st.get("outcome") == "ok" and st.get("built") == "1", "iOS build that went well: its result is on the page and the app counts as built")
    st2, pic2 = returns(build_at, "sheet:mobile", "ios_build", error="ios_untrusted", name="return-ios-fail")
    check(st2.get("sheet") == "mobile" and st2.get("page") == "103" and st2.get("outcome") == "fail" and st2.get("built") == "0",
          f"iOS build that failed: back on the same step with the failure on it, not built ({st2})")
    check(sha(pic) != sha(pic2), "the page after a good build and after a failed one are not the same picture")
    pack_at = write_fixture(work, "android-at-pack", dict(WIZARD_STATES["a_no_pack"][0], open="android step:pack"))
    st3, _ = returns(pack_at, "sheet:mobile", "android_pack", error="no_space", name="return-android-fail")
    check(st3.get("sheet") == "mobile" and st3.get("page") == "3" and st3.get("outcome") == "fail", f"Android pack that failed: back on the Game pack step ({st3})")
    inst_at = write_fixture(work, "android-at-install", dict(WIZARD_STATES["a_ready_to_install"][0], open="android step:install"))
    st6, _ = returns(inst_at, "sheet:mobile", "phone_install", name="return-android-install-ok")
    check(st6.get("sheet") == "mobile" and st6.get("page") == "5",
          f"Android install that went well: stays on the Install step until Next ({st6})")
    ios_inst = write_fixture(work, "ios-at-install", dict(WIZARD_STATES["i_built"][0], open="ios step:install"))
    st8, _ = returns(ios_inst, "sheet:mobile", "ios_run", name="return-ios-install-ok")
    check(st8.get("sheet") == "mobile" and st8.get("page") == "104" and st8.get("outcome") == "ok",
          f"iOS install that went well: stays on the Install step, with the result, until Next ({st8})")
    st7, _ = returns(inst_at, "sheet:mobile", "phone_install", error="no_space", name="return-android-install-fail")
    check(st7.get("sheet") == "mobile" and st7.get("outcome") == "fail" and st7.get("page") == "5",
          f"Android install that failed: stays on the Install step with the failure on it ({st7})")
    st4, _ = returns(build_at, "sheet:settings", "ios_build", name="return-settings")
    check(st4.get("sheet") == "settings" and st4.get("page") == "-1" and st4.get("mode") != "task",
          f"a task started from another page comes back to that page, not to Home ({st4})")
    st5, _ = returns(build_at, "", "ios_build", name="return-nowhere")
    check(st5.get("sheet") == "none" and st5.get("mode") != "task", f"a task started from no page ends in the window it was in ({st5})")

    # ---- the contract: the real answers have the fields the launcher reads ----
    check(all({"serial", "kind", "state", "state_reason", "model", "android", "verdict"} <= set(d) for d in REAL_PHONES), "phone.py devices --json: serial, kind, state, state_reason, model, android, verdict")
    check(all({"id", "name", "model", "os", "kind", "state", "why", "paired"} <= set(d) for d in REAL_IOS), "ios.py devices --json: id, name, model, os, kind, state, why, paired")
    check({"ok", "items", "missing", "download_mb", "licences", "phones"} <= set(REAL_DOCTOR) and
          all({"id", "name", "ok", "detail", "fix"} <= set(i) for i in REAL_DOCTOR["items"]), "android.py doctor --json: ok, items, missing, download_mb, licences, phones")
    check({"exists", "password_available", "fingerprint_sha256", "keystore"} <= set(REAL_KEY), "android.py key-status --json: exists, password_available, fingerprint_sha256")
    check(all(m in {i["id"] for i in REAL_DOCTOR["items"]} for m in REAL_DOCTOR["missing"]), "doctor.missing names doctor items")
    check(any(i.get("optional") and not i["ok"] for i in REAL_DOCTOR["items"]), "the real doctor has an optional item that is not ok (the release key): it must not block")
    codes = tool_error_codes()
    src = open(os.path.join(ROOT, "launcher", "model", "tasks_core.cpp"), encoding="utf-8").read()
    unknown = sorted(c for c in codes if '{"%s",' % c not in src)
    check(not unknown, "every error code the phone tools die with has plain words in the launcher (missing: %s)" % ", ".join(unknown))

    # the words of ios.py's setup the launcher sorts its problems by, and the commands the iOS steps run
    ios_src = open(os.path.join(ROOT, "tools", "ios.py"), encoding="utf-8").read()
    for part in ("signing identity", "provisioning profile", "not paired", "no recompiled code", "Xcode not found", "a free (Personal Team)",
                 "wildcard profile has no increased memory", "--provision", "team id"):
        check(part in ios_src, f"ios.py still says '{part}' (the launcher reads it to put a problem on its step)")
    check('"--opt", choices=("quick", "lto")' in ios_src, "ios.py build / install take --opt quick|lto (the page's two choices)")
    check("def push_disc" in ios_src and "def run_app" in ios_src and '"push-disc"' in ios_src, "ios.py has push-disc and run")
    launcher_src = open(os.path.join(ROOT, "launcher", "model", "mobile_flow.cpp"), encoding="utf-8").read()
    check('"not paired"' in launcher_src and '"recompiled code"' in launcher_src, "the launcher sorts setup's problems by those words")

    # ---- the tools the page calls by name ----
    tools_ok = True
    for cmd in (["phone.py", "selected", "--json"], ["phone.py", "devices", "--json"]):
        r = run([sys.executable, "-I", os.path.join(ROOT, "tools", cmd[0])] + cmd[1:], env={"SA_HOME": os.path.join(work, "home")})
        try:
            json.loads(r.stdout)
        except ValueError:
            tools_ok = False
    check(tools_ok, "phone.py selected / devices print JSON")
    for sub in ("open", "select"):
        r = run([sys.executable, "-I", os.path.join(ROOT, "tools", "phone.py"), sub, "--help"])
        check(r.returncode == 0, f"phone.py {sub} exists")
    r = run([sys.executable, "-I", os.path.join(ROOT, "tools", "android.py"), "--help"])
    check("--serial" in r.stdout, "android.py has --serial")

    # ---- the other pages did not change: Home, Setup, the sheets, the Task screen, as the launcher before this page drew them ----
    if same_as:
        pages = [("home", "ready"), ("home", "stale"), ("setup:disc", ""), ("setup:tools", ""), ("sheet:settings", ""), ("sheet:saves", ""),
                 ("sheet:logs", ""), ("sheet:language", ""), ("mods", "mods"), ("task", "running"), ("task", "done"), ("task", "error"),
                 ("dialog:quit", ""), ("gallery", "")]
        same = skipped = 0
        for screen, demo in pages:
            for size in ("900x600", "1100x700"):
                got = []
                # the other launcher twice: a picture that is not the same twice by itself (a clock running in it) is not compared
                for n, who in enumerate((exe, same_as, same_as)):
                    out = os.path.join(work, "cmp-%s-%s-%s-%d.png" % (screen.replace(":", "_"), demo, size, n))
                    cmd = [who, "--screenshot", out, "--screen", screen, "--size", size, "--wait", "1.2", "--clock", "2"] + (["--demo", demo] if demo else [])
                    run(cmd, env={"SA_LANG": "en"})
                    got.append(sha(out) if os.path.isfile(out) else None)
                if got[1] != got[2]:
                    skipped += 1
                    print(f"note  {screen} {demo} {size}: not the same picture twice even from the other launcher (a live clock): not compared")
                    continue
                same += 1 if got[0] and got[0] == got[1] else 0
                check(got[0] is not None and got[0] == got[1], f"{screen} {demo} {size}: the same picture as the launcher before")
        print(f"unchanged pages: {same} of {len(pages) * 2} (not compared, they move by themselves: {skipped})")
    print(f"pictures: {pics}")
    print(("FAILED: %d" % len(failures)) if failures else "all ok")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
