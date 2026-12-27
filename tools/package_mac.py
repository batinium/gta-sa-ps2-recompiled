#!/usr/bin/env python3
"""Packages a game’s macOS launcher with its source in a signed .dmg.

    python3 tools/package_mac.py [--out DIR] [--dry-run] [--skip-build] [--offline-deps] [--no-self-test]

What it does, in order (--dry-run prints these and changes nothing):
  1. build        python3 tools/build.py --launcher --bundle-source --no-docs (skipped with --skip-build: the app in the repo root)
  2. stage        the app is copied to DIR/stage/ - the copy is what gets signed, tested and shipped
  3. deps         with --offline-deps, tools/deps.py fetch puts the libraries the game's build downloads into the app's
                  source (Resources/source/deps), so the first build needs no git and no download of them
  4. sign         SA_CODESIGN_IDENTITY ("Developer ID Application: ...") signs with the hardened runtime and a secure
                  timestamp (SA_ENTITLEMENTS: an optional entitlements plist). Without it the app gets an ad hoc
                  signature and the dmg's name says so (-adhoc): fine for this Mac, but Gatekeeper stops it elsewhere
                  until the quarantine flag is cleared (docs/MACOS.md)
  5. self-test    GTASALauncher --self-test, run from the staged copy: the app must work away from the repository
  6. notarize     only when SA_NOTARY_PROFILE names a notarytool keychain profile (xcrun notarytool store-credentials)
                  and the app is Developer ID signed: submits the app, waits, staples the ticket
  7. dmg          DIR/GTASALauncher-<version>[-adhoc].dmg: the app and a link to /Applications (hdiutil); signed,
                  notarized and stapled too when the identity and profile are there
  8. checksum     the dmg's SHA-256 next to it (<dmg>.sha256, `shasum -a 256 -c` format)

Nothing here reads a credential: the identity and the profile come from the environment, the profile's secret stays in
the keychain. Nothing is uploaded or published. Python 3.9 compatible (macOS' own python3).
"""
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import toolchain as tc  # noqa: E402
import build  # noqa: E402
import cliargs  # noqa: E402
import games  # noqa: E402
import freshness  # noqa: E402

def run(cmd, dry, **kw):
    print("[package] $ " + " ".join(cmd))
    if dry:
        return subprocess.CompletedProcess(cmd, 0, "", "")
    r = subprocess.run(cmd, **kw)
    if r.returncode != 0:
        tc.fail("%s failed (exit %d)%s" % (cmd[0], r.returncode,
                                           (": " + (r.stderr or "").strip()) if getattr(r, "stderr", None) else ""),
                "package_failed")
    return r


def step(n, text):
    print("[package] %d. %s" % (n, text))


def main():
    ap = cliargs.parser(__doc__,
        ("--game", "game to package (default: the game in this source tree, or SA)"),
        ("--out", {"default": os.path.join(tc.ROOT, "build", "release"), "help": "where the dmg and its checksum go"}),
        ("--dry-run", {"action": "store_true", "help": "print the steps, change nothing"}),
        ("--skip-build", {"action": "store_true", "help": "use the app already in the repository root"}),
        ("--offline-deps", {"action": "store_true", "help": "put the build's libraries into the app's source"}),
        ("--no-self-test", {"action": "store_true"}))
    a = ap.parse_args()
    if not tc.IS_MACOS:
        tc.fail("package_mac.py runs on macOS", "unsupported")

    # A real package must come from one game's public tree or guarded export. A dry run writes nothing.
    game = games.load(a.game, tc.ROOT) if a.dry_run else games.only_game(a.game, tc.ROOT)
    program = game["launcher"]
    app = program + ".app"
    dry = a.dry_run
    identity = os.environ.get("SA_CODESIGN_IDENTITY", "")
    profile = os.environ.get("SA_NOTARY_PROFILE", "")
    out = os.path.abspath(a.out)
    stage = os.path.join(out, "stage")
    staged = os.path.join(stage, app)
    ver = game.version(tc.ROOT)
    label = "" if identity else "-adhoc"
    dmg = os.path.join(out, "%s-%s%s.dmg" % (program, ver, label))
    if profile and not identity:
        tc.fail("SA_NOTARY_PROFILE is set but SA_CODESIGN_IDENTITY is not: notarization needs a Developer ID signature",
                "package_failed")
    print("[package] version %s, signing: %s, notarization: %s%s" % (
        ver, identity or "ad hoc (SA_CODESIGN_IDENTITY not set)", ("profile " + profile) if profile else "off",
        " [dry run]" if dry else ""))

    step(1, "build the launcher with its source")
    if a.skip_build:
        print("[package] skipped: using %s" % os.path.join(tc.ROOT, app))
    else:
        command = game["launcher_command"]
        run([sys.executable, "-I", os.path.join(tc.ROOT, *command[0].split("/")), *command[1:],
             "--bundle-source", "--no-docs"], dry)
    built = os.path.join(tc.ROOT, app)
    if not dry:
        resources = os.path.join(built, "Contents", "Resources")
        source = os.path.join(resources, "source")
        if not os.path.isdir(source):
            tc.fail("%s has no Resources/source: build it with --launcher --bundle-source" % built, "package_failed")
        _, actual_program = build.app_identity(built)
        info = freshness.stamp_of(os.path.join(resources, "launcher_info.json"))
        expected = freshness.launcher_stamp_extra(game["id"], tc.ROOT)
        if (actual_program != program or not isinstance(info, dict) or info.get("kind") != "launcher"
                or info.get("inputs_hash") != freshness.tree_hash(tc.ROOT, freshness.LAUNCHER_INPUTS)
                or any(info.get(k) != v for k, v in expected.items())
                or freshness.launcher_stamp_extra(game["id"], source) != expected
                or freshness.tree_hash(source, freshness.LAUNCHER_INPUTS) != info["inputs_hash"]):
            tc.fail("the app or its bundled source does not match this game's launcher stamp; build it again", "package_failed")

    step(2, "stage a copy in %s" % stage)
    if not dry:
        shutil.rmtree(stage, ignore_errors=True)
        os.makedirs(stage)
        run(["ditto", built, staged], dry)  # ditto keeps the bundle's links and metadata as they are
    else:
        print("[package] $ ditto %s %s" % (built, staged))

    step(3, "offline libraries" if a.offline_deps else "offline libraries (not asked for: the first build downloads them)")
    if a.offline_deps:
        run([sys.executable, "-I", os.path.join(tc.ROOT, "tools", "deps.py"), "fetch",
             os.path.join(staged, "Contents", "Resources", "source", "deps"), "--platform", "macos"], dry)

    step(4, "sign (%s)" % ("Developer ID, hardened runtime" if identity else "ad hoc, clearly labelled"))
    if dry:
        print("[package] codesign --force --sign %s --identifier %s%s ..." % (
            identity or "-", "<bundle identifier from Info.plist>", " --options runtime --timestamp" if identity else ""))
        print("[package] codesign --verify --deep --strict")
    else:
        signed = build.sign_app(staged, identity)

    step(5, "self-test from the copy")
    if a.no_self_test:
        print("[package] skipped (--no-self-test)")
    else:
        exe = os.path.join(staged, "Contents", "MacOS", program)
        # a clean environment and a different working folder: nothing of this repository may be what makes it pass
        # (SA_HOME: the data home it copies its source to is a scratch folder, not the user's)
        home = os.path.join(stage, "selftest-home")
        data_var = game.get("data_folder", {}).get("variable", "SA_DATA_DIR")
        env = {"HOME": os.environ.get("HOME", ""), "PATH": "/usr/bin:/bin:/usr/sbin:/sbin",
               "SA_HOME": home, data_var: home}
        print("[package] $ %s --self-test" % exe)
        if not dry:
            r = subprocess.run([exe, "--self-test"], cwd=tempfile.gettempdir(), env=env, capture_output=True, text=True,
                               timeout=900)
            sys.stdout.write(r.stdout)
            if r.returncode != 0:
                tc.fail("self-test of the staged app failed (exit %d)\n%s" % (r.returncode, r.stderr.strip()),
                        "self_test_failed")

    step(6, "notarize and staple" if profile else "notarize (off: SA_NOTARY_PROFILE not set)")
    if profile:
        zip_path = os.path.join(stage, "notarize.zip")
        run(["ditto", "-c", "-k", "--keepParent", staged, zip_path], dry)
        run(["xcrun", "notarytool", "submit", zip_path, "--keychain-profile", profile, "--wait"], dry)
        run(["xcrun", "stapler", "staple", staged], dry)
        if not dry:
            os.remove(zip_path)

    step(7, "build %s" % dmg)
    folder = os.path.join(stage, "dmg-root")
    volname = game["product"]
    if not dry:
        os.makedirs(out, exist_ok=True)
        if os.path.exists(dmg):
            os.remove(dmg)
        shutil.rmtree(folder, ignore_errors=True)
        os.makedirs(folder)
        run(["ditto", staged, os.path.join(folder, app)], dry)
        os.symlink("/Applications", os.path.join(folder, "Applications"))
    else:
        print("[package] $ ditto %s <dmg-root>/%s; ln -s /Applications <dmg-root>/Applications" % (staged, app))
    run(["hdiutil", "create", "-volname", volname, "-srcfolder", folder, "-ov", "-format", "UDZO", dmg], dry,
        capture_output=True, text=True)
    if identity:
        run(["codesign", "--force", "--sign", identity, "--timestamp", dmg], dry, capture_output=True, text=True)
        if profile:
            run(["xcrun", "notarytool", "submit", dmg, "--keychain-profile", profile, "--wait"], dry)
            run(["xcrun", "stapler", "staple", dmg], dry)

    step(8, "checksum")
    if dry:
        print("[package] would write %s.sha256" % dmg)
    else:
        digest = hashlib.sha256()
        with open(dmg, "rb") as f:
            for block in iter(lambda: f.read(1 << 20), b""):
                digest.update(block)
        with open(dmg + ".sha256", "w", encoding="utf-8") as f:
            f.write("%s  %s\n" % (digest.hexdigest(), os.path.basename(dmg)))
        shutil.rmtree(folder, ignore_errors=True)
        print("[package] %s  %.1f MB\n[package] sha256 %s" % (dmg, os.path.getsize(dmg) / 1e6, digest.hexdigest()))
        print("[package] %s" % (signed if not identity else "Developer ID signed" + (", notarized" if profile else
                                                                                       ", NOT notarized")))
        if not identity:
            print("[package] this dmg is NOT signed with a Developer ID: on another Mac, see docs/MACOS.md (Gatekeeper)")


if __name__ == "__main__":
    main()
