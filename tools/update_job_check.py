#!/usr/bin/env python3
"""The launcher's self-update work (launcher/model/tasks_update_job.cpp), end to end, without the launcher and without the
network: a loopback HTTP server plays GitHub (SA_UPDATE_API), the work downloads a canned tarball, checks its SHA-256, unpacks
it, swaps it into a temp install and leaves the player's data alone.

    python3 tools/update_job_check.py

Needs a C++20 compiler, curl, tar and git (the git case uses a local repository, never a remote). macOS and Linux; on Windows
it says it skipped. Tests/update/job_driver.cpp is the program it runs.
"""
import argparse
import glob
import hashlib
import http.server
import io
import json
import os
import random
import shutil
import subprocess
import sys
import tarfile
import tempfile
import threading

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
REPO = "/repos/batinium/gta-sa-ps2-recompiled"
ROOT_FOLDER = "batinium-gta-sa-ps2-recompiled-1a2b3c4"
failures = []


def fail(text):
    print("FAIL " + text)
    failures.append(text)


def check(cond, text):
    if not cond:
        fail(text)


def make_tarball(version="0.2.0", extra=(), root_folder=ROOT_FOLDER, evil=False, omit=(), payload=b"",
                 project_repo="batinium/gta-sa-ps2-recompiled"):
    files = {
        "VERSION": version + "\n", "CMakeLists.txt": "new cmake", "start.sh": "new start", "tools/build.py": "new build",
        "tools/games/sa.json": json.dumps({"id": "sa", "repository": project_repo}),
        "launcher/CMakeLists.txt": "new launcher", "src/a.cpp": "new a", "src/new.cpp": "new", "README.md": "new readme",
    }
    for name in omit:
        files.pop(name, None)
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz", compresslevel=0 if payload else 9) as tar:
        for name, text in files.items():
            data = text.encode()
            info = tarfile.TarInfo(root_folder + "/" + name)
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
        for name in extra:
            data = b"x"
            info = tarfile.TarInfo(name)
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
        if payload:
            info = tarfile.TarInfo(root_folder + "/src/payload.txt")
            info.size = len(payload)
            tar.addfile(info, io.BytesIO(payload))
        if evil:
            data = b"pwned"
            info = tarfile.TarInfo(root_folder + "/../../evil.txt")
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
    return buf.getvalue()


class Server:
    def __init__(self):
        self.routes = {}
        self.log = []
        outer = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                outer.log.append(self.path)
                route = outer.routes.get(self.path)
                if route is None:
                    self.send_response(404)
                    self.end_headers()
                    return
                status, headers, body = route
                self.send_response(status)
                for k, v in headers.items():
                    self.send_header(k, v)
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)

            def log_message(self, *args):
                pass

        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.port = self.httpd.server_address[1]
        self.origin = "http://127.0.0.1:%d" % self.port
        threading.Thread(target=self.httpd.serve_forever, daemon=True).start()

    def serve_tarball(self, data, tag="v0.2.0"):
        self.routes[REPO + "/tarball/" + tag] = (302, {"Location": self.origin + "/codeload/" + tag}, b"")
        self.routes["/codeload/" + tag] = (200, {"Content-Type": "application/gzip"}, data)

    def stop(self):
        self.httpd.shutdown()


def release_json(notes, tag="v0.2.0", assets=()):
    return json.dumps({"tag_name": tag, "name": tag, "html_url": "https://github.com/batinium/gta-sa-ps2-recompiled/releases/tag/" + tag,
                       "draft": False, "prerelease": False, "body": notes, "assets": list(assets)})


def make_install(path):
    shutil.rmtree(path, ignore_errors=True)
    files = {"VERSION": "0.1.0\n", "CMakeLists.txt": "old cmake", "start.sh": "old start", "tools/build.py": "old build", "launcher/CMakeLists.txt": "old launcher",
             "src/a.cpp": "old a", "src/removed.cpp": "old removed", "build/sa.ini": "iso=/disc/x.iso", "build/sa": "game", "deps/x/y.h": "deps",
             "mods/m1/readme.txt": "mod", "GTASALauncher": "launcher", "launcher.ini": "language=de", "third_party/parallel-gs/p.cpp": "submodule",
             "disc.iso": "disc"}
    for name, text in files.items():
        full = os.path.join(path, name)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "w") as f:
            f.write(text)


def read(path):
    try:
        with open(path) as f:
            return f.read()
    except OSError:
        return None


def data_intact(install):
    return (read(os.path.join(install, "build/sa.ini")) == "iso=/disc/x.iso" and read(os.path.join(install, "deps/x/y.h")) == "deps" and
            read(os.path.join(install, "mods/m1/readme.txt")) == "mod" and read(os.path.join(install, "GTASALauncher")) == "launcher" and
            read(os.path.join(install, "launcher.ini")) == "language=de" and read(os.path.join(install, "disc.iso")) == "disc" and
            read(os.path.join(install, "third_party/parallel-gs/p.cpp")) == "submodule")


def untouched(install):
    return read(os.path.join(install, "VERSION")) == "0.1.0\n" and read(os.path.join(install, "src/a.cpp")) == "old a" and data_intact(install)


def run_driver(exe, server, install, release_file, *args, env=None):
    e = dict(os.environ, SA_UPDATE_API=server.origin)
    e.update(env or {})
    p = subprocess.run([exe, "--root", install, "--release-json", release_file, *args], capture_output=True, text=True, env=e, timeout=120)
    outcome = {}
    for line in p.stdout.splitlines():
        if line.startswith("OUTCOME "):
            outcome = json.loads(line[8:])
    return p, outcome


def player_data_checks(exe, server, base):
    home = os.path.join(base, "player-home")
    install = os.path.join(home, "source")
    release = os.path.join(base, "preservation-release.json")
    make_install(install)
    custom_data = os.path.join(install, "local", "my-data")
    custom_build = os.path.join(install, "local", "native-build")
    custom_mods = os.path.join(install, "add-ons")
    conflict_data = os.path.join(install, "buckets", "data")
    future_data = os.path.join(install, "local", "future-profile")
    alias_target = os.path.join(install, "nested", "override")
    layout_paths = {
        install: {"build/launcher.ini": b"library_list=1\nauto_start_sa=0\n",
                  "build/stories/lcs/vcs.ini": b"disc=liberty.iso\n",
                  "build/stories/vcs/vcs.ini": b"disc=vice.iso\n",
                  "build/achievements/journal.dat": b"offline\x00unlock"},
        home: {"launcher.ini": b"theme=dark\nlibrary_list=1\n",
               "sa.ini": b"disc=sa.iso\n",
               "data/mc0/card/save.dat": b"memory card\x00slot",
               "data/mods/active/mod.ini": b"enabled=1",
               "achievements/catalog/unlocks.json": b'[{"id":42}]',
               "metadata/playtime/sa/legacy.json": b'{"version":1,"seconds":19}',
               "metadata/playtime/lcs/sessions/123/time.json": b'{"version":1,"seconds":71}',
               "metadata/playtime/vcs/sessions/456/time.json": b'{"version":1,"seconds":83}'},
        custom_data: {"settings.json": b'{"camera":"modern"}',
                      "mc0/save.dat": b"custom memory card",
                      "achievements/journal.dat": b"custom queued progress",
                      "playtime.json": b'{"version":1,"seconds":8}'},
        custom_build: {"launcher.ini": b"auto_start_bully=0\n",
                       "achievements/catalog/unlocks.json": b'[{"id":3}]'},
        custom_mods: {"custom/mod.ini": b"custom player mod"},
        conflict_data: {"settings.json": b"player settings under a conflicting ancestor"},
        alias_target: {"settings.json": b"player settings reached through a symlink"},
    }
    for folder, files in layout_paths.items():
        for name, content in files.items():
            path = os.path.join(folder, name)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(content)
    external_alias = os.path.join(base, "data-link")
    os.symlink(alias_target, external_alias, target_is_directory=True)
    in_tree_alias = os.path.join(install, "home-link")
    os.symlink(home, in_tree_alias, target_is_directory=True)

    def intact_player_layouts(phase):
        for folder, files in layout_paths.items():
            for name, content in files.items():
                path = os.path.join(folder, name)
                try:
                    with open(path, "rb") as f:
                        found = f.read()
                except OSError:
                    found = None
                check(found == content, "%s changed player file %s" % (phase, os.path.relpath(path, base)))
        check(os.path.islink(in_tree_alias) and os.readlink(in_tree_alias) == home, phase + " replaced the player's in-tree data symlink")

    overlap = [
        "build/launcher.ini", "build/stories/lcs/vcs.ini", "local/my-data/settings.json",
        "local/my-data/achievements/journal.dat", "local/my-data/playtime.json",
        "local/native-build/launcher.ini", "add-ons/custom/mod.ini", "buckets",
        "nested/override/settings.json", "home-link", "local/future-profile/settings.json",
        "src/overlay/mc0/save.dat", "src/overlay/safe.cpp",
    ]
    data = make_tarball(extra=[ROOT_FOLDER + "/" + path for path in overlap])
    server.serve_tarball(data)
    with open(release, "w") as f:
        f.write(release_json("sha256: " + hashlib.sha256(data).hexdigest()))
    args = []
    for folder in (home, custom_data, custom_build, custom_mods, conflict_data, future_data, external_alias, in_tree_alias):
        args += ["--player-path", folder]
    _, outcome = run_driver(exe, server, install, release, *args)
    check(outcome.get("ok") and read(os.path.join(install, "VERSION")) == "0.2.0\n", "player data fixture source update failed: %r" % outcome)
    check(read(os.path.join(install, "src", "overlay", "safe.cpp")) == "x", "ordinary source next to protected staged content was skipped")
    check(not os.path.lexists(os.path.join(install, "src", "overlay", "mc0")), "protected staged-only memory card was installed with its parent")
    check(not os.path.lexists(future_data), "source archive populated a configured but absent player folder")
    intact_player_layouts("source activation")

    helper = os.path.join(ROOT, "tools", "update_handoff.py")
    result = subprocess.run([sys.executable, helper, "--rollback-only", "--root", install], stdout=subprocess.DEVNULL)
    check(result.returncode == 0 and untouched(install), "player data fixture rollback failed")
    intact_player_layouts("source rollback")

    _, outcome = run_driver(exe, server, install, release, "--player-path", install)
    check(outcome.get("code") == "update_swap" and untouched(install), "source swap accepted a player data root equal to the install")
    intact_player_layouts("refused root overlap")


def source_transfer_checks(exe, server, base):
    install = os.path.join(base, "install")
    release = os.path.join(base, "release.json")
    old_path = os.path.join(base, "prior.tar.gz")
    full_path = os.path.join(base, "next.tar.gz")
    patch_path = os.path.join(base, "next.zst")
    full_route = REPO + "/source.tar.gz"
    patch_route = REPO + "/source.zst"
    payload = random.Random(9).getrandbits(64 * 1024 * 8).to_bytes(64 * 1024, "little")
    check(subprocess.run([exe, "--root-only-check"], timeout=10).returncode == 0,
          "root-only install path created an update sibling")
    old = make_tarball(version="0.1.0", payload=payload)
    full = make_tarball(payload=payload)
    for path, data in ((old_path, old), (full_path, full)):
        with open(path, "wb") as f:
            f.write(data)
    subprocess.run(["zstd", "-q", "--patch-from=" + old_path, full_path, "-o", patch_path], check=True)
    with open(patch_path, "rb") as f:
        patch = f.read()
    with open(release, "w") as f:
        f.write(release_json("sha256: " + "0" * 64))

    def record(route, data, fingerprint=None):
        return [server.origin + route, fingerprint or hashlib.sha256(data).hexdigest(), str(len(data))]

    def run_case(full_body=full, patch_body=patch, base_hash=None, expected=full, staged_error=False, patch_record=patch):
        make_install(install)
        server.log.clear()
        server.routes[full_route] = (200, {}, full_body)
        server.routes[patch_route] = (200, {}, patch_body)
        _, outcome = run_driver(exe, server, install, release, "--approved-full", *record(full_route, expected),
                                "--approved-delta", *record(patch_route, patch_record), old_path,
                                base_hash or hashlib.sha256(old).hexdigest(), str(len(old)))
        check(not glob.glob(install + ".update-[0-9]*"), "approved transfer left staging behind")
        check(data_intact(install), "approved transfer changed user data")
        if outcome.get("ok"):
            check(read(os.path.join(install, "VERSION")) == "0.2.0\n", "approved source was not activated")
            helper = os.path.join(ROOT, "tools", "update_handoff.py")
            result = subprocess.run([sys.executable, helper, "--rollback-only", "--root", install], stdout=subprocess.DEVNULL)
            check(result.returncode == 0 and untouched(install), "approved transfer rollback failed")
        else:
            check(untouched(install), "rejected transfer modified the source install")
        if staged_error:
            check(outcome.get("code") == "update_unsafe", "wrong staged version was not refused")
        return outcome, list(server.log)

    check(len(patch) < len(full), "fixture does not contain a smaller patch")
    outcome, requests = run_case()
    check(outcome.get("ok") and requests == [patch_route], "usable delta did not avoid the full download")
    broken = bytes([patch[0] ^ 1]) + patch[1:]
    outcome, requests = run_case(patch_body=broken)
    check(outcome.get("ok") and requests == [patch_route, full_route], "patch checksum failure did not fall back")
    outcome, requests = run_case(patch_body=broken, patch_record=broken)
    check(outcome.get("ok") and requests == [patch_route, full_route], "decoder failure did not fall back")
    outcome, requests = run_case(base_hash="0" * 64)
    check(outcome.get("ok") and requests == [full_route], "unverified base triggered a patch request")
    outcome, requests = run_case(full_body=bytes([full[0] ^ 1]) + full[1:], patch_body=broken)
    check(outcome.get("code") == "update_hash_mismatch" and requests == [patch_route, full_route], "corrupt fallback was accepted")
    wrong_version = make_tarball(version="0.3.0", payload=payload)
    outcome, requests = run_case(full_body=wrong_version, expected=wrong_version, staged_error=True)
    check(requests == [patch_route, full_route], "wrong reconstruction hash did not request the full archive")

    # An interruption left a valid journal and an incomplete park of the old release.
    make_install(install)
    prev = install + ".prev"
    os.makedirs(prev)
    os.rename(os.path.join(install, "VERSION"), os.path.join(prev, "VERSION"))
    journal = os.path.join(prev, ".sa-update-journal.json")
    with open(journal, "w") as f:
        json.dump({"state": "swapping", "from": "0.1.0", "parked": ["VERSION"], "installed": ["VERSION"]}, f)
    server.log.clear()
    _, outcome = run_driver(exe, server, install, release, "--approved-full", *record(full_route, full))
    check(outcome.get("code") == "update_swap" and not server.log and os.path.isfile(journal),
          "an interrupted update was overwritten or a download started")
    result = subprocess.run([exe, "--root", install, "--restore-interrupted"])
    check(result.returncode == 0 and untouched(install), "interrupted update did not restore the prior version")


    # Exercise production selection without passing an approved descriptor.
    # Seed the cache by actually installing the prior verified tarball.
    make_install(install)
    source_cache = install + ".update-cache/source.tar.gz"
    provenance = source_cache + ".verified"
    for path in (source_cache, provenance):
        if os.path.exists(path):
            os.remove(path)
    server.serve_tarball(old, tag="v0.1.0")
    with open(release, "w") as f:
        f.write(release_json("sha256: " + hashlib.sha256(old).hexdigest(), tag="v0.1.0"))
    with open(source_cache, "w") as f:
        f.write("mine")
    _, seed_result = run_driver(exe, server, install, release, "--installed", "0.0.9")
    check(seed_result.get("ok") and read(source_cache) == "mine" and not os.path.exists(provenance),
          "an unowned regular cache file was overwritten")
    os.remove(source_cache)
    _, seed_result = run_driver(exe, server, install, release, "--installed", "0.0.9")
    check(seed_result.get("ok") and os.path.isfile(source_cache) and os.path.isfile(provenance),
          "a verified full source was not cached with provenance")
    server.serve_tarball(full)
    tag = "v0.2.0"
    full_hash = hashlib.sha256(full).hexdigest()
    asset_name = "source-%s-%s-%d.tar.gz.zst" % (hashlib.sha256(old).hexdigest(), full_hash, len(full))
    asset_route = REPO + "/releases/download/" + tag + "/" + asset_name
    asset = {"name": asset_name, "browser_download_url": server.origin + asset_route, "size": len(patch),
             "digest": "sha256:" + hashlib.sha256(patch).hexdigest()}
    server.routes[asset_route] = (200, {}, patch)
    with open(release, "w") as f:
        f.write(release_json("sha256: " + full_hash, assets=[asset]))
    base_hash = hashlib.sha256(old).hexdigest()
    index_name = "disctailor-" + base_hash + ".json"
    index_route = REPO + "/releases/download/" + tag + "/" + index_name
    index = {"schema": 1, "project": "sa", "repository": REPO[len("/repos/"):], "version": "0.2.0",
             "base": {"version": "0.1.0", "bytes": len(old), "sha256": base_hash},
             "full": {"name": "next.tar.gz", "bytes": len(full), "sha256": full_hash},
             "delta": {"algorithm": "zstd-patch-from", "name": asset_name, "bytes": len(patch),
                       "sha256": hashlib.sha256(patch).hexdigest()}}
    for project, expected in (("sa", [index_route, asset_route]),
                              ("bully", [index_route, REPO + "/tarball/" + tag, "/codeload/" + tag])):
        isolated = os.path.join(base, "index-" + project)
        make_install(isolated)
        cache = isolated + ".update-cache/source.tar.gz"
        os.makedirs(os.path.dirname(cache), exist_ok=True)
        shutil.copyfile(source_cache, cache)
        shutil.copyfile(provenance, cache + ".verified")
        published = json.dumps(dict(index, project=project)).encode()
        index_asset = {"name": index_name, "browser_download_url": server.origin + index_route, "size": len(published),
                       "digest": "sha256:" + hashlib.sha256(published).hexdigest()}
        server.routes[index_route] = (200, {}, published)
        with open(release, "w") as f:
            f.write(release_json("sha256: " + full_hash, assets=[asset, index_asset]))
        server.log.clear()
        _, indexed_outcome = run_driver(exe, server, isolated, release)
        check(indexed_outcome.get("ok") and server.log == expected and data_intact(isolated),
              "source index %s: %r, requests %r" % (project, indexed_outcome, server.log))
    with open(release, "w") as f:
        f.write(release_json("sha256: " + full_hash, assets=[asset]))

    unowned_staging = install + ".update"
    os.makedirs(unowned_staging)
    sentinel = os.path.join(unowned_staging, "keep.txt")
    with open(sentinel, "w") as f:
        f.write("mine")
    server.log.clear()
    _, outcome = run_driver(exe, server, install, release)
    check(outcome.get("ok") and server.log == [asset_route], "pinned release did not automatically use its eligible patch")
    with open(source_cache, "rb") as f:
        check(f.read() == full, "the cache did not retain the reconstructed verified archive")
    check(read(sentinel) == "mine" and not glob.glob(install + ".update-[0-9]*"), "staging clobbered an unowned path")
    check(data_intact(install), "automatic patch changed user data")

    # Wrong-base or unpinned assets must be inert; the expected source hash still
    # governs the traditional fall back. Keep the latest verified cache on failure.
    server.serve_tarball(bytes([full[0] ^ 1]) + full[1:])
    server.log.clear()
    asset["browser_download_url"] = server.origin + "/unexpected-asset.zst"
    with open(release, "w") as f:
        f.write(release_json("sha256: " + full_hash, assets=[asset]))
    _, outcome = run_driver(exe, server, install, release)
    check(outcome.get("code") == "update_hash_mismatch" and server.log == [REPO + "/tarball/" + tag, "/codeload/" + tag],
          "an unpinned asset was used or an invalid full fallback was accepted")
    with open(source_cache, "rb") as f:
        check(f.read() == full, "failed verification replaced the known archive")
    check(os.path.exists(os.path.join(prev, ".sa-update-journal.json")), "failed verification removed a previous backup")

    wrong_project = make_tarball(payload=payload, project_repo="batinium/bully-ps2-recompiled")
    server.serve_tarball(wrong_project)
    with open(release, "w") as f:
        f.write(release_json("sha256: " + hashlib.sha256(wrong_project).hexdigest()))
    _, outcome = run_driver(exe, server, install, release)
    check(outcome.get("code") == "update_unsafe" and data_intact(install),
          "a byte-verified source for a different project reached activation")
    with open(source_cache, "rb") as f:
        check(f.read() == full, "a source for the wrong project replaced the known archive")

    with open(os.path.join(prev, "keep.txt"), "w") as f:
        f.write("mine too")
    server.log.clear()
    _, outcome = run_driver(exe, server, install, release)
    check(outcome.get("code") == "update_swap" and not server.log and read(os.path.join(prev, "keep.txt")) == "mine too",
          "an unowned previous-version file was removed")

    os.remove(os.path.join(prev, "keep.txt"))
    nested = os.path.join(prev, "src", "a.cpp")
    with open(nested, "w") as f:
        f.write("player edit")
    server.log.clear()
    _, outcome = run_driver(exe, server, install, release)
    check(outcome.get("code") == "update_swap" and not server.log and read(nested) == "player edit",
          "an edited file inside a parked directory was removed")

    # Older journals still allow an explicit rollback, but cannot authorize
    # deletion of a backup whose contents were never inventoried.
    journal = os.path.join(prev, ".sa-update-journal.json")
    with open(journal) as f:
        old_journal = json.load(f)
    old_journal.pop("backup_sha256", None)
    with open(journal, "w") as f:
        json.dump(old_journal, f)
    _, outcome = run_driver(exe, server, install, release)
    check(outcome.get("code") == "update_swap" and read(nested) == "player edit",
          "a legacy journal authorized deleting an unverified backup")
    helper = os.path.join(ROOT, "tools", "update_handoff.py")
    restored = subprocess.run([sys.executable, helper, "--rollback-only", "--root", install], stdout=subprocess.DEVNULL)
    check(restored.returncode == 0 and read(os.path.join(install, "src", "a.cpp")) == "player edit",
          "legacy rollback lost the edited backup")

    # A fork can use its upstream descriptor. Even an unverified download
    # must still identify the launcher's project.
    make_install(install)
    shutil.rmtree(prev, ignore_errors=True)
    fork = "/repos/example/fork"
    server.routes[fork + "/tarball/v0.2.0"] = (200, {}, full)
    with open(release, "w") as f:
        f.write(release_json(""))
    _, outcome = run_driver(exe, server, install, release, "--allow-unverified", env={"SA_UPDATE_REPO": "example/fork"})
    check(outcome.get("ok") and data_intact(install), "matching fork source was rejected")
    make_install(install)
    shutil.rmtree(prev)
    server.routes[fork + "/tarball/v0.2.0"] = (200, {}, wrong_project)
    _, outcome = run_driver(exe, server, install, release, "--allow-unverified", env={"SA_UPDATE_REPO": "example/fork"})
    check(outcome.get("code") == "update_unsafe" and untouched(install),
          "unverified fork source for a different project was accepted")

    sha = "1a2b3c4" + "d" * 33
    with open(release, "w") as f:
        f.write(sha + "\n")
    server.routes[REPO + "/tarball/" + sha] = (200, {}, full)
    _, outcome = run_driver(exe, server, install, release, "--channel", "main", "--allow-unverified")
    check(outcome.get("ok") and data_intact(install), "matching Latest main source was rejected")
    make_install(install)
    shutil.rmtree(prev)
    server.routes[REPO + "/tarball/" + sha] = (200, {}, wrong_project)
    _, outcome = run_driver(exe, server, install, release, "--channel", "main", "--allow-unverified")
    check(outcome.get("code") == "update_unsafe" and untouched(install), "unrelated Latest main source was accepted")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--source-only", action="store_true", help="test approved source transfers only (requires zstd)")
    parser.add_argument("--scratch", help="place the driver and synthetic install under this directory")
    args = parser.parse_args()
    if os.name == "nt":
        print("update_job_check: skipped on Windows (the driver links the POSIX process code)")
        return 0
    cxx = next((c for c in (os.environ.get("CXX"), "c++", "clang++", "g++") if c and shutil.which(c)), None)
    for tool in ("curl", "tar", "zstd" if args.source_only else "git"):
        if not shutil.which(tool):
            print("update_job_check: skipped (%s not found)" % tool)
            return 77 if args.source_only else 0
    if not cxx:
        sys.exit("update_job_check: no C++ compiler (set CXX)")
    out = os.path.abspath(args.scratch) if args.scratch else os.path.join(ROOT, "build", "update_check")
    os.makedirs(out, exist_ok=True)
    exe = os.path.join(out, "job_driver")
    sources = ["tests/update/job_driver.cpp", "launcher/model/tasks_update_job.cpp", "launcher/model/process.cpp", "launcher/model/process_posix.cpp",
               "src/util/update_apply.cpp", "src/util/update_check.cpp", "src/platform/touch/touch_json.cpp"]
    cmd = [cxx, "-std=c++20", "-O1", "-Wall", "-I", os.path.join(ROOT, "src"), "-I", os.path.join(ROOT, "launcher"), *[os.path.join(ROOT, s) for s in sources],
           "-o", exe, "-lpthread"]
    if subprocess.run(cmd).returncode:
        sys.exit("update_job_check: build failed")

    server = Server()
    base = tempfile.mkdtemp(prefix="sa_job_", dir=out if args.scratch else None)
    try:
        if args.source_only:
            source_transfer_checks(exe, server, base)
            player_data_checks(exe, server, base)
            print("update_job_check: approved source transfer fixtures " + ("failed" if failures else "passed"))
            return 1 if failures else 0
        install = os.path.join(base, "install")
        rel = os.path.join(base, "release.json")

        def write_release(text):
            with open(rel, "w") as f:
                f.write(text)

        good = make_tarball()
        digest = hashlib.sha256(good).hexdigest()
        server.serve_tarball(good)

        # Even a caller bypassing the button must not replace a standalone game with the launcher.
        make_install(install)
        prefix = "https://github.com/batinium/DiscTailor/releases/"
        tag = "disctailor-v1.0.0"
        name = "DiscTailor-launcher-1.0.0-macos-arm64.zip"
        write_release(json.dumps([dict(tag_name=tag, draft=False, prerelease=False, html_url=prefix + "tag/" + tag,
                                       assets=[dict(name=name, size=123, browser_download_url=prefix + "download/" + tag + "/" + name)])]))
        for method in ("git", "tarball"):
            _, outcome = run_driver(exe, server, install, rel, "--method", method, env={"JOB_TRANSITION": "1"})
            check(outcome.get("code") == "update_blocked" and untouched(install), "migration modified " + method + " install")

        # 1. a good update: the notes list the hash
        write_release(release_json("## Notes\n- a change\n\nsha256: " + digest))
        p, o = run_driver(exe, server, install, rel, "--tag", "v0.2.0")
        check(p.returncode == 0 and o.get("ok") and o.get("handoff"), "good update did not succeed: %r %s" % (o, p.stderr[-300:]))
        check(read(os.path.join(install, "VERSION")) == "0.2.0\n" and read(os.path.join(install, "src/a.cpp")) == "new a", "the new source is not in place")
        check(read(os.path.join(install, ".sa-source-commit")) == "1a2b3c4\n", "the commit stamp was not written: %r" % read(os.path.join(install, ".sa-source-commit")))
        check(not os.path.exists(os.path.join(install, "src/removed.cpp")), "a file the new version dropped is still there")
        check(data_intact(install), "the player's data changed")
        prev = install + ".prev"
        check(read(os.path.join(prev, "src/a.cpp")) == "old a" and os.path.exists(os.path.join(prev, ".sa-update-journal.json")), "the old source was not kept")
        check(not os.path.exists(install + ".update"), "the staging folder was left behind")
        check(any(l.endswith("/tarball/v0.2.0") for l in server.log) and "/codeload/v0.2.0" in server.log, "the download did not follow the redirect")
        # ... and the helper puts it back
        helper = os.path.join(ROOT, "tools", "update_handoff.py")
        check(subprocess.run([sys.executable, helper, "--rollback-only", "--root", install], stdout=subprocess.DEVNULL).returncode == 0 and untouched(install),
              "rollback of a real update failed")

        # 2. a wrong hash: refused, nothing changes, nothing left over
        make_install(install)
        write_release(release_json("sha256: " + "0" * 64))
        p, o = run_driver(exe, server, install, rel, "--tag", "v0.2.0")
        check(p.returncode != 0 and o.get("code") == "update_hash_mismatch" and untouched(install), "a hash mismatch was not refused: %r" % o)
        check(not os.path.exists(install + ".update") and not os.path.exists(install + ".prev"), "a refused update left folders behind")

        # 3. no hash listed: refused until the player confirms; then it works
        make_install(install)
        write_release(release_json("no hash here"))
        server.log.clear()
        p, o = run_driver(exe, server, install, rel, "--tag", "v0.2.0")
        check(o.get("code") == "update_unverified" and untouched(install), "an unlisted hash was not stopped: %r" % o)
        check(not any("tarball" in l for l in server.log), "the tarball was downloaded before the player confirmed")
        p, o = run_driver(exe, server, install, rel, "--tag", "v0.2.0", "--allow-unverified")
        check(o.get("ok") and read(os.path.join(install, "VERSION")) == "0.2.0\n" and data_intact(install), "a confirmed unverified update did not install: %r" % o)

        # 4. the hash in a .sha256 asset
        make_install(install)
        server.routes[REPO + "/releases/download/v0.2.0/source.tar.gz.sha256"] = (200, {}, (digest + "  source.tar.gz\n").encode())
        asset = {"name": "source.tar.gz.sha256", "size": 90,
                 "browser_download_url": "https://github.com/batinium/gta-sa-ps2-recompiled/releases/download/v0.2.0/source.tar.gz.sha256"}
        # the asset URL of a real release is github.com; the test server answers for it through the override origin
        asset["browser_download_url"] = server.origin + REPO + "/releases/download/v0.2.0/source.tar.gz.sha256"
        write_release(release_json("no hash line", assets=[asset]))
        p, o = run_driver(exe, server, install, rel, "--tag", "v0.2.0")
        check(o.get("ok") and data_intact(install), "the .sha256 asset was not used: %r" % o)
        make_install(install)
        server.routes[REPO + "/releases/download/v0.2.0/source.tar.gz.sha256"] = (200, {}, ("f" * 64 + "  source.tar.gz\n").encode())
        p, o = run_driver(exe, server, install, rel, "--tag", "v0.2.0")
        check(o.get("code") == "update_hash_mismatch" and untouched(install), "a wrong .sha256 asset was accepted: %r" % o)

        # 5. a tarball that tries to leave its folder; two top folders; a wrong version; not this project
        write_release(release_json("sha256: " + "0" * 64))
        for name, data, code in (("../ entry", make_tarball(evil=True), "update_unsafe"),
                                 ("second folder", make_tarball(extra=["other-folder/x"]), "update_unsafe"),
                                 ("wrong version", make_tarball(version="0.3.0"), "update_unsafe"),
                                 ("not the project", make_tarball(omit=["tools/build.py"]), "update_unsafe")):
            make_install(install)
            server.serve_tarball(data)
            write_release(release_json("sha256: " + hashlib.sha256(data).hexdigest()))
            p, o = run_driver(exe, server, install, rel, "--tag", "v0.2.0")
            check(o.get("code") == code and untouched(install), "%s was not refused: %r" % (name, o))
            check(not os.path.exists(os.path.join(base, "evil.txt")) and not os.path.exists(os.path.join(os.path.dirname(base), "evil.txt")), "%s wrote outside" % name)
            check(not os.path.exists(install + ".update"), "%s left staging behind" % name)
        server.serve_tarball(good)

        # 6. the server has no archive / is rate limiting / redirects somewhere it should not
        make_install(install)
        write_release(release_json("sha256: " + digest, tag="v0.9.0"))
        p, o = run_driver(exe, server, install, rel, "--tag", "v0.9.0")
        check(o.get("code") == "update_download" and untouched(install), "a 404 was not reported as a download problem: %r" % o)
        server.routes[REPO + "/tarball/v0.9.0"] = (403, {}, b"{}")
        p, o = run_driver(exe, server, install, rel, "--tag", "v0.9.0")
        check(o.get("code") == "update_download" and "limit" in o.get("message", ""), "a rate limit was not reported: %r" % o)
        server.routes[REPO + "/tarball/v0.9.0"] = (302, {"Location": "https://evil.example/steal.tar.gz"}, b"")
        p, o = run_driver(exe, server, install, rel, "--tag", "v0.9.0")
        check(o.get("code") == "update_unsafe" and untouched(install), "a redirect to another host was followed: %r" % o)
        server.routes[REPO + "/tarball/v0.9.0"] = (302, {"Location": "http://codeload.github.com/x/y"}, b"")
        p, o = run_driver(exe, server, install, rel, "--tag", "v0.9.0")
        check(o.get("code") == "update_unsafe", "a redirect to plain http was followed: %r" % o)

        # 7. no compiler: stopped before any download
        make_install(install)
        write_release(release_json("sha256: " + digest))
        server.log.clear()
        p, o = run_driver(exe, server, install, rel, "--tag", "v0.2.0", env={"JOB_NO_TOOLCHAIN": "1"})
        check(o.get("code") == "update_no_toolchain" and not server.log and untouched(install), "a missing compiler was not caught first: %r" % o)

        # 8. Latest main: the tarball of the commit, no release needed
        make_install(install)
        sha = "1a2b3c4" + "d" * 33
        with open(rel, "w") as f:
            f.write(sha + "\n")
        server.routes[REPO + "/tarball/" + sha] = (302, {"Location": server.origin + "/codeload/main"}, b"")
        server.routes["/codeload/main"] = (200, {}, make_tarball(version="0.1.5"))
        p, o = run_driver(exe, server, install, rel, "--tag", sha, "--channel", "main", "--allow-unverified")
        check(o.get("ok") and read(os.path.join(install, "VERSION")) == "0.1.5\n" and read(os.path.join(install, ".sa-source-commit")) == "1a2b3c4\n" and
              data_intact(install), "Latest main did not install: %r" % o)
        make_install(install)
        p, o = run_driver(exe, server, install, rel, "--tag", sha, "--channel", "main")
        check(o.get("code") == "update_unverified" and untouched(install), "Latest main installed without the player's confirmation: %r" % o)

        # 9. git: the facts of a checkout, and the fast-forward against a local repository
        def sh(*a, cwd=None):
            return subprocess.run(["git", "-c", "user.email=t@t", "-c", "user.name=t", "-c", "commit.gpgsign=false", *a], cwd=cwd, capture_output=True, text=True)

        origin = os.path.join(base, "origin.git")
        work = os.path.join(base, "work")
        sh("init", "-q", "--bare", "-b", "main", origin)
        sh("clone", "-q", origin, work)
        for name in ("VERSION",):
            with open(os.path.join(work, name), "w") as f:
                f.write("0.1.0\n")
        sh("add", "-A", cwd=work)
        sh("commit", "-q", "-m", "one", cwd=work)
        sh("branch", "-M", "main", cwd=work)
        sh("push", "-q", "origin", "main", cwd=work)
        clone = os.path.join(base, "clone")
        sh("clone", "-q", origin, clone)
        with open(os.path.join(work, "VERSION"), "w") as f:
            f.write("0.2.0\n")
        sh("commit", "-q", "-am", "two", cwd=work)
        sh("tag", "v0.2.0", cwd=work)
        sh("push", "-q", "origin", "main", "--tags", cwd=work)
        write_release(release_json("x"))
        p = subprocess.run([exe, "--root", clone, "--facts", "--release-json", rel], capture_output=True, text=True)
        facts = p.stdout.strip().splitlines()[-1] if p.stdout.strip() else ""
        check("git=1" in facts and "available=1" in facts and "clean=1" in facts and "pinned=0" in facts and "method=2" in facts and "why=5" in facts,
              "a clone of another origin was not blocked as foreign: %s" % facts)
        with open(os.path.join(clone, "VERSION"), "a") as f:
            f.write("local edit\n")
        p = subprocess.run([exe, "--root", clone, "--facts", "--release-json", rel], capture_output=True, text=True)
        check("clean=0" in p.stdout, "local changes were not seen: %s" % p.stdout)
        sh("checkout", "--", "VERSION", cwd=clone)
        p, o = run_driver(exe, server, clone, rel, "--tag", "v0.2.0", "--method", "git")
        check(o.get("ok") and o.get("handoff") and read(os.path.join(clone, "VERSION")) == "0.2.0\n", "the git fast-forward failed: %r %s" % (o, p.stdout[-300:]))
        write_release(release_json("x", tag="v9.9.9"))
        p, o = run_driver(exe, server, clone, rel, "--tag", "v9.9.9", "--method", "git")
        check(o.get("code") == "update_git", "a git failure was not reported: %r" % o)
    finally:
        server.stop()
        shutil.rmtree(base, ignore_errors=True)
    if failures:
        print("update_job_check: %d failure(s)" % len(failures))
        return 1
    print("update_job_check: all passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
