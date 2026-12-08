#!/usr/bin/env python3
"""The launcher's self-update work (launcher/model/tasks_update_job.cpp), end to end, without the launcher and without the
network: a loopback HTTP server plays GitHub (SA_UPDATE_API), the work downloads a canned tarball, checks its SHA-256, unpacks
it, swaps it into a temp install and leaves the player's data alone.

    python3 tools/update_job_check.py

Needs a C++20 compiler, curl, tar and git (the git case uses a local repository, never a remote). macOS and Linux; on Windows
it says it skipped. Tests/update/job_driver.cpp is the program it runs.
"""
import hashlib
import http.server
import io
import json
import os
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


def make_tarball(version="0.2.0", extra=(), root_folder=ROOT_FOLDER, evil=False, omit=()):
    files = {
        "VERSION": version + "\n", "CMakeLists.txt": "new cmake", "start.sh": "new start", "tools/build.py": "new build",
        "launcher/CMakeLists.txt": "new launcher", "src/a.cpp": "new a", "src/new.cpp": "new", "README.md": "new readme",
    }
    for name in omit:
        files.pop(name, None)
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w:gz") as tar:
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


def main():
    if os.name == "nt":
        print("update_job_check: skipped on Windows (the driver links the POSIX process code)")
        return 0
    cxx = next((c for c in (os.environ.get("CXX"), "c++", "clang++", "g++") if c and shutil.which(c)), None)
    for tool in ("curl", "tar", "git"):
        if not shutil.which(tool):
            print("update_job_check: skipped (%s not found)" % tool)
            return 0
    if not cxx:
        sys.exit("update_job_check: no C++ compiler (set CXX)")
    out = os.path.join(ROOT, "build", "update_check")
    os.makedirs(out, exist_ok=True)
    exe = os.path.join(out, "job_driver")
    sources = ["tests/update/job_driver.cpp", "launcher/model/tasks_update_job.cpp", "launcher/model/process.cpp", "launcher/model/process_posix.cpp",
               "src/util/update_apply.cpp", "src/util/update_check.cpp", "src/platform/touch/touch_json.cpp"]
    cmd = [cxx, "-std=c++20", "-O1", "-Wall", "-I", os.path.join(ROOT, "src"), "-I", os.path.join(ROOT, "launcher"), *[os.path.join(ROOT, s) for s in sources],
           "-o", exe, "-lpthread"]
    if subprocess.run(cmd, stderr=subprocess.DEVNULL).returncode:
        sys.exit("update_job_check: build failed")

    server = Server()
    base = tempfile.mkdtemp(prefix="sa_job_")
    try:
        install = os.path.join(base, "install")
        rel = os.path.join(base, "release.json")

        def write_release(text):
            with open(rel, "w") as f:
                f.write(text)

        good = make_tarball()
        digest = hashlib.sha256(good).hexdigest()
        server.serve_tarball(good)

        # 1. a good update: the notes list the hash
        make_install(install)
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
