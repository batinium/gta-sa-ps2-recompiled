"""tools/game_backup.py: the compiled game into one file and back, for the three games. Made-up programs in scratch build folders: no disc,
no game. A restore changes only the program and build_info.json (saves and settings byte for byte as before), takes the game to "nothing to
build" (doctor.py), and refuses every other file with its reason and without touching anything."""
import json
import os
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
# each game here: its build folder's variable, a title's folder in it, its settings file
GAMES = {"sa": ("SA_BUILD_DIR", {"": ""}, "sa.ini"), "bully": ("BULLY_BUILD_DIR", {"": ""}, "launcher.ini"),
         "stories": ("VCS_BUILD_DIR", {"vcs": "", "lcs": "lcs"}, "vcs.ini")}
HERE = [g for g in GAMES if os.path.isfile(os.path.join(ROOT, "tools", "games", g + ".json"))]


def scratch_files(folder):
    out = {}
    for d, _, names in os.walk(folder):
        for n in names:
            if not n.startswith("inputs_hash_"):
                with open(os.path.join(d, n), "rb") as f:
                    out[os.path.relpath(os.path.join(d, n), folder)] = f.read()
    return out


def windows_program(*names):
    """The smallest file with a Windows program's import table that asks for `names`."""
    head, optional = b"MZ".ljust(0x3C, b"\0") + struct.pack("<I", 0x40), 240
    table, texts = b"", b""
    first = 0x200 + 20 * (len(names) + 1)
    for n in names:
        table += struct.pack("<5I", 0, 0, 0, first + len(texts), 0)
        texts += n.encode() + b"\0"
    body = table + bytes(20) + texts
    pe = b"PE\0\0" + struct.pack("<HHIIIHH", 0x8664, 1, 0, 0, 0, optional, 0)
    pe += (struct.pack("<H", 0x20B).ljust(112, b"\0") + struct.pack("<4I", 0, 0, 0x200, len(body))).ljust(optional, b"\0")
    pe += b".idata\0\0" + struct.pack("<4I", len(body), 0x200, len(body), 0x200) + bytes(16)
    return (head + pe).ljust(0x200, b"\0") + body


class Place:
    """One computer's folders for a game: its build folder (with a space and letters of other alphabets in its name)."""

    def __init__(self, work, game, name):
        self.game, (variable, self.titles, self.settings) = game, GAMES[game]
        self.root = os.path.join(work, name + " Übung 游戏")
        self.build, self.home, self.source = os.path.join(self.root, "build"), os.path.join(self.root, "home"), ROOT
        if len(self.titles) > 1:  # its variable names one title's folder: a small copy of the source, whose own build folder is used
            self.source = os.path.join(work, name + " source")
            for part in ("tools", "games/stories/tools", "games/stories/VERSION"):
                src, dst = os.path.join(ROOT, *part.split("/")), os.path.join(self.source, *part.split("/"))
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copytree(src, dst, ignore=shutil.ignore_patterns("__pycache__")) if os.path.isdir(src) else shutil.copy(src, dst)
            self.build = os.path.join(self.root, "build")
            os.makedirs(self.build)
            with open(os.path.join(self.source, "games", "stories", ".vcs-build-dir"), "w", encoding="utf-8") as f:
                f.write(self.build)
        os.makedirs(self.build, exist_ok=True), os.makedirs(self.home)
        self.env = {k: v for k, v in os.environ.items() if not k.startswith(("SA_", "VCS_", "BULLY_", "LCS_", "RECOMP_"))}
        self.env.update({} if len(self.titles) > 1 else {variable: self.build})
        self.env.update({"RECOMP_GAME": game, "HOME": self.home, "SA_PROGRESS": "json", "SA_HOME": os.path.join(self.root, "sa"),
                         "VCS_PROGRESS": "json"})
        self.env.update({"VCS_DATA_DIR" if game == "stories" else "BULLY_DATA_DIR" if game == "bully" else "SA_DATA_DIR": os.path.join(self.root, "data")})

        if os.name != "nt":  # a game somebody plays on this computer is not this test's
            tools = os.path.join(self.root, "bin")
            os.makedirs(tools)
            with open(os.path.join(tools, "pgrep"), "w", encoding="utf-8") as f:
                f.write("#!/bin/sh\nexit ${GAME_RUNS:-1}\n")
            os.chmod(os.path.join(tools, "pgrep"), 0o755)
            self.env["PATH"] = tools + os.pathsep + self.env.get("PATH", "")

    def run(self, *args, **env):
        done = subprocess.run([sys.executable, "-B", "-I", "-X", "utf8", os.path.join(self.source, "tools", "game_backup.py")] + list(args), env=dict(self.env, **env), stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, cwd=self.source)
        text = done.stdout.decode("utf-8", "replace")
        events = {}
        for line in text.splitlines():
            if line.startswith("@") and "{" in line:
                events.update(json.loads(line[line.index("{"):]))
        return done.returncode, events, text

    def here(self, title):
        env = {"VCS_TOOLS_GAME": title} if title else {}
        return json.loads(self.run("describe", **env)[2].splitlines()[-1])

    def built(self, title, body=b"\xcf\xfa\xed\xfe the program " * 5000):
        """A program and its build_info.json as a build leaves them."""
        h = self.here(title)
        os.makedirs(h["folder"], exist_ok=True)
        with open(os.path.join(h["folder"], h["program"]), "wb") as f:
            f.write(title.encode() + body)
        with open(os.path.join(h["folder"], "build_info.json"), "w", encoding="utf-8") as f:
            json.dump({"source": {"version": h["version"]}, "inputs_hash": h["inputs_hash"], "generated_inputs": h["generated_inputs"], "generated_revision": 10 ** 6,
                       "cpu": h["cpu"], "iso": "/secret/disc.iso", "generated": "/secret/generated", "time": 5}, f)
        return h

    def player_files(self):
        """Settings beside the program, saves in the data folder and mods: none of it is a restore's business."""
        for rel in [os.path.join("build", sub, self.settings) for sub in self.titles.values()] + \
                [os.path.join("build", "launcher.ini"), "data/mc0/SAVE/one", "data/VCS/mc0/s", "data/LCS/mc0/s", "data/SA/mc0/s", "sa/data/mc0/s", "data/mods/m/x"]:
            path = os.path.join(self.root, rel)
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "wb") as f:
                f.write(b"the player's " + rel.encode())


class GameBackup(unittest.TestCase):
    def setUp(self):
        self.work = tempfile.mkdtemp(prefix="game_backup_")
        self.addCleanup(shutil.rmtree, self.work, True)

    def backup(self, game, titles=None):
        a = Place(self.work, game, "a")
        for t in a.titles if titles is None else titles:
            a.built(t)
        out = os.path.join(a.root, "out")
        os.makedirs(out, exist_ok=True)
        code, events, text = a.run("make", out)
        self.assertEqual(code, 0, text)
        self.assertEqual(os.listdir(out), [os.path.basename(events["path"])])
        return a, events["path"]

    def refused(self, place, path, code, *args, **env):
        before = scratch_files(place.root)
        got, events, text = place.run(*args, "restore", path, **env)
        self.assertNotEqual(got, 0, text)
        self.assertEqual(events.get("error"), code, text)
        self.assertEqual(scratch_files(place.root), before, "a refused restore changed something")
        return events["message"]

    def test_there_and_back(self):
        for game in HERE:
            with self.subTest(game=game):
                a, path = self.backup(game)
                if os.name == "nt" and a.here(next(iter(a.titles)))["running"]:  # no stand-in for tasklist: somebody plays it there now
                    shutil.rmtree(a.root), shutil.rmtree(os.path.join(self.work, "a source"), True)
                    self.skipTest("the game is running on this computer")
                with zipfile.ZipFile(path) as z:
                    names, manifest = z.namelist(), z.read("backup.json").decode("utf-8")
                self.assertEqual(len(names), 1 + len(a.titles))
                self.assertNotIn("secret", manifest)  # no path of this computer
                self.assertNotIn(a.root, manifest)
                b = Place(self.work, game, "b")
                b.player_files()
                before = scratch_files(b.root)
                code, events, text = b.run("restore", path)
                self.assertEqual(code, 0, text)
                after = scratch_files(b.root)
                self.assertEqual({k: v for k, v in after.items() if k in before}, before, "a restore touched the player's files")
                new = sorted(set(after) - set(before))
                self.assertEqual(len(new), 2 * len(a.titles), new)  # the program and build_info.json of each, no rest
                for t in a.titles:
                    h, was = b.here(t), a.here(t)
                    with open(os.path.join(h["folder"], h["program"]), "rb") as f, open(os.path.join(was["folder"], was["program"]), "rb") as g:
                        self.assertEqual(f.read(), g.read())
                    self.assertTrue(h["current"])
                    if os.name != "nt":
                        self.assertTrue(os.stat(os.path.join(h["folder"], h["program"])).st_mode & stat.S_IXUSR)
                    self.nothing_to_build(b, t, "")
                shutil.rmtree(a.root), shutil.rmtree(b.root)

    def nothing_to_build(self, place, title, why):
        """doctor.py: the restored game is current although the converted code is not on this computer."""
        own = {"sa": "tools", "bully": "tools", "stories": "games/stories/tools"}[place.game]
        code = ("import sys; sys.path[:0] = [%r, %r]\nimport games; games.use_tools()\nimport doctor, json, toolchain as tc\n"
                "import recompile\nrecompile.generated_root = lambda *a, **k: %r\n"
                "r = doctor.check_build(tc.cpu_level()); print(json.dumps([r['current'], r['reasons']]))" % (
                    os.path.join(place.source, *own.split("/")), os.path.join(place.source, "tools"), os.path.join(place.root, "none")))
        env = dict(place.env, **({"VCS_TOOLS_GAME": title} if title else {}))
        done = subprocess.run([sys.executable, "-B", "-X", "utf8", "-c", code], env=env, stdout=subprocess.PIPE, cwd=place.source)
        current, reasons = json.loads(done.stdout.decode("utf-8").splitlines()[-1])
        self.assertEqual((current, reasons), (True, []) if not why else (False, reasons))

    def test_one_title(self):
        if "stories" not in HERE:
            self.skipTest("one game")
        a, path = self.backup("stories", ["lcs"])
        self.assertIn("-lcs-", os.path.basename(path))
        b = Place(self.work, "stories", "b")
        b.built("vcs")
        self.assertIn("Liberty City", self.refused(b, path, "backup_other_game", "--game", "vcs"))
        code, _, text = b.run("--game", "lcs", "restore", path)
        self.assertEqual(code, 0, text)
        self.assertTrue(b.here("lcs")["current"])

    def test_other_games_backup(self):
        if len(HERE) < 2:
            self.skipTest("one game")
        _, path = self.backup(HERE[0])
        b = Place(self.work, HERE[1], "b")
        b.player_files()
        self.refused(b, path, "backup_other_game")

    def changed(self, path, name, manifest=None, extra=(), body=None, link=False, without=""):
        """A copy of a backup with something else in it."""
        out = os.path.join(self.work, name + ".zip")
        with zipfile.ZipFile(path) as z, zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as w:
            for i in z.infolist():
                data = z.read(i)
                if i.filename == without:
                    continue
                if i.filename == "backup.json" and manifest:
                    m = json.loads(data.decode("utf-8"))
                    manifest(m)
                    data = json.dumps(m)
                elif i.filename != "backup.json":
                    data = body(data) if body else data
                    if link:
                        i.external_attr = (stat.S_IFLNK | 0o777) << 16
                w.writestr(i, data)
            for n in extra:
                w.writestr(n, b"not wanted")
        return out

    def test_refusals(self):
        a, path = self.backup(HERE[0])
        b = Place(self.work, HERE[0], "b")
        b.player_files()
        h = b.built("" if "" in b.titles else "vcs", b"the old game")
        title = lambda **k: lambda m: m["titles"][0].update(k)  # noqa: E731
        info = lambda **k: lambda m: m["titles"][0]["info"].update(k)  # noqa: E731
        whole = lambda **k: lambda m: m.update(k)  # noqa: E731
        damaged = {
            "up": {"extra": ["../evil"]}, "root": {"extra": ["/tmp/evil"]}, "win": {"extra": ["C:\\evil"]}, "more": {"extra": ["%s/sa.ini" % h["title"]]},
            "twice": {"extra": ["backup.json"]}, "link": {"link": True}, "bytes": {"body": lambda d: b"X" + d[1:]}, "short": {"body": lambda d: d[:-1]},
            "long": {"body": lambda d: d + b"more"}, "path": {"manifest": title(program="../../evil")}, "size": {"manifest": title(size=10)},
            "sha": {"manifest": title(sha256="0" * 64)}, "none": {"manifest": whole(titles=[])}, "kind": {"manifest": whole(kind="saves")}}
        for name, how in damaged.items():
            with self.subTest(name):
                self.refused(b, self.changed(path, name, **how), "backup_damaged")
        old = self.changed(path, "old", manifest=lambda m: (m.update(version="0.0.1"), m["titles"][0]["info"].update(inputs_hash="00")))
        self.assertIn("0.0.1", self.refused(b, old, "backup_version"))
        self.refused(b, self.changed(path, "later", manifest=whole(format=2)), "backup_version")
        self.refused(b, self.changed(path, "system", manifest=whole(system="Plan 9")), "backup_other_system")
        self.refused(b, self.changed(path, "machine", manifest=whole(machine="vax")), "backup_other_system")
        self.refused(b, self.changed(path, "cpu", manifest=info(cpu="AVX512")), "backup_other_system")
        self.refused(b, os.path.join(self.work, "nothing.zip"), "no_backup")
        with open(path, "rb") as f:
            whole_file = f.read()
        for name, data in (("cut", whole_file[:len(whole_file) // 2]), ("text", b"hello"), ("empty", b"")):
            with open(os.path.join(self.work, name + ".zip"), "wb") as f:
                f.write(data)
            self.refused(b, os.path.join(self.work, name + ".zip"), "backup_damaged")

    def call(self, place, body):
        """The tool as a module, with parts of the system changed: (exit text, events' text)."""
        code = ("import sys; sys.path.insert(0, %r)\nimport game_backup as g, games\ng.GAME = games.use_tools()\nimport toolchain as tc\ng.tc = tc\n%s" % (
            os.path.join(place.source, "tools"), body))
        # Bytecode caches belong to Python, not the backup operation being checked below.
        done = subprocess.run([sys.executable, "-B", "-X", "utf8", "-c", code], env=place.env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=place.source)
        return done.returncode, done.stdout.decode("utf-8", "replace")

    def test_space_and_a_locked_place(self):
        a, path = self.backup(HERE[0])
        b = Place(self.work, HERE[0], "b")
        b.player_files()
        for t in b.titles:
            b.built(t, b"the old game")
        before = scratch_files(b.root)
        restore = "g.restore_backup(%r, g.titles_here())" % path
        for body, says in (("import collections\ng.shutil.disk_usage = lambda p: collections.namedtuple('U', 'free')(5)\n" + restore, "no_space"),
                           # the second of the files to change over can't be moved: the first comes back
                           ("real, n = g.os.replace, []\ndef once(x, y):\n    n.append(1)\n    if len(n) == 4: raise PermissionError(13, 'locked')\n"
                            "    return real(x, y)\ng.os.replace = once\n" + restore, "file_locked")):
            code, text = self.call(b, body)
            self.assertNotEqual(code, 0, text)
            self.assertIn(says, text)
            self.assertEqual(scratch_files(b.root), before, says)

    def test_killed_in_the_middle(self):
        """The restore ends without a word at each step that moves or removes a file. The next look (describe, doctor.py) has the whole old game
        or the whole new one, of both cities the same one, and nothing beside it; never while the copy at work is still there."""
        for game in [g for g in HERE if g != "bully"]:
            a, path = self.backup(game)
            b = Place(self.work, game, "b")
            b.player_files()
            old, new = {}, {}
            for t in b.titles:
                h = b.built(t, b"the old game")
                old[t] = scratch_files(h["folder"])[h["program"]]
                new[t] = scratch_files(a.here(t)["folder"])[h["program"]]
            start, whole = scratch_files(b.root), {}
            for step in range(1, 60):
                body = ("import os\nn = []\ndef cut(real):\n    def f(*a):\n        n.append(1)\n        if len(n) == %d: %s\n        return real(*a)\n    return f\n"
                        "os.replace, os.remove = cut(os.replace), cut(os.remove)\ng.restore_backup(%r, g.titles_here())")
                code, text = self.call(b, body % (step, "os._exit(9)", path))
                if code == 0:
                    break
                self.assertEqual(code, 9, text)
                for t in b.titles:
                    self.assertTrue(b.here(t)["current"], "step %d" % step)
                after = scratch_files(b.root)
                self.assertEqual(sorted(after), sorted(start), "step %d left something" % step)
                programs = [scratch_files(b.here(t)["folder"])[b.here(t)["program"]] for t in b.titles]
                self.assertIn(programs, [list(old.values()), list(new.values())], "step %d" % step)
                whole[step] = programs == list(new.values())
                restored = [json.loads(v).get("restored") for k, v in after.items() if k.endswith("build_info.json")]
                self.assertEqual(set(map(bool, restored)), {whole[step]}, "step %d: a program with the other one's note" % step)
                for t in b.titles:
                    b.built(t, b"the old game")
            self.assertEqual((code, whole[1], whole[max(whole)]), (0, False, True), whole)
            self.assertEqual(list(whole.values()), sorted(whole.values()))
            for t in b.titles:  # the copy at work is still there: nobody touches its files
                b.built(t, b"the old game")
            ask = "import subprocess, sys; print(subprocess.run([sys.executable, '-B', '-I', g.os.path.abspath(g.__file__), 'describe'], stdout=-1).stdout.decode())"
            body = ("real, n = g.os.replace, []\ndef look(x, y):\n    n.append(1)\n    if len(n) == %d:\n        before = sorted(g.os.listdir(tc.BUILD)); " + ask +
                    "\n        assert before == sorted(g.os.listdir(tc.BUILD)); print('LOOKED')\n    return real(x, y)\ng.os.replace = look\ng.restore_backup(%r, g.titles_here())")
            code, text = self.call(b, body % (len(b.titles) + 2, path))
            self.assertEqual((code, "LOOKED" in text), (0, True), text)
            shutil.rmtree(a.root), shutil.rmtree(b.root), shutil.rmtree(os.path.join(self.work, "a source"), True), shutil.rmtree(os.path.join(self.work, "b source"), True)

    def test_two_at_once(self):
        _, path = self.backup(HERE[0])
        b = Place(self.work, HERE[0], "b")
        h = b.here(next(iter(b.titles)))
        code, text = self.call(b, "import subprocess, sys\nwith g.file_swap.Lock([%r]):\n    print(subprocess.run([sys.executable, '-B', '-I', g.os.path.abspath(g.__file__), 'restore', %r], "
                               "stdout=-1).stdout.decode())" % (h["folder"], path))
        self.assertIn("file_locked", text)
        self.assertEqual(b.run("restore", path)[0], 0)

    def test_libraries_of_a_windows_game(self):
        """A Windows game does not start without the libraries beside it: those it asks for go along, no others, and nothing else gets in."""
        a = Place(self.work, HERE[0], "a")
        h = a.here(next(iter(a.titles)))
        if not h["program"].endswith(".exe"):  # the tools name the program as this computer does
            exe = "import toolchain as tc\ntc.SA_EXE += '.exe'\n"
        else:
            exe = ""
        lib = {"avcodec-61.dll": windows_program("KERNEL32.dll", "avutil-59.dll", "zlib1.dll"), "avutil-59.dll": windows_program("KERNEL32.dll"),
               "zlib1.dll": windows_program(), "SDL2.dll": b"copied by the build, asked for by nobody"}
        program = windows_program("KERNEL32.dll", "AVCODEC-61.dll", "avutil-59.dll")
        lines = ("import json\ndef described(t):\n    h = json.loads(%r); h['folder'] = tc.BUILD; h['program'] += '' if h['program'].endswith('.exe') else '.exe'\n"
                 "    h['built'] = g.os.path.isfile(g.os.path.join(tc.BUILD, h['program'])); return h\ng.ask = described\n")
        a.built(h["title"], b"")
        described = json.dumps(a.here(h["title"]))
        exe = lines % described
        name = h["program"] + ("" if h["program"].endswith(".exe") else ".exe")

        def put(place, files):
            for n, data in files.items():
                os.makedirs(place.build, exist_ok=True)
                with open(os.path.join(place.build, n), "wb") as f:
                    f.write(data)

        put(a, {name: program, **lib})
        out = os.path.join(self.work, "out")
        os.makedirs(out)
        code, text = self.call(a, exe + "g.make_backup(%r, g.titles_here()[:1])" % out)
        self.assertEqual(code, 0, text)
        path = os.path.join(out, os.listdir(out)[0])
        with zipfile.ZipFile(path) as z:
            self.assertEqual(sorted(n.split("/")[-1] for n in z.namelist()), sorted([name, "backup.json", "avcodec-61.dll", "avutil-59.dll", "zlib1.dll"]))
        b = Place(self.work, HERE[0], "b")
        put(b, {"zlib1.dll": b"an older one"})
        restore = exe + "g.restore_backup(%r, g.titles_here()[:1])"
        code, text = self.call(b, restore % path)
        self.assertEqual(code, 0, text)
        got = scratch_files(b.build)
        self.assertEqual({n: got[n] for n in got if n != "build_info.json"}, {name: program, **{n: lib[n] for n in lib if n != "SDL2.dll"}})
        before = scratch_files(b.root)
        first = lambda f: lambda m: f(m["titles"][0])  # noqa: E731
        for what, how in {"missing": first(lambda t: t["libraries"].pop()), "odd": first(lambda t: t["libraries"][0].update(name="version.dll")),
                          "path": first(lambda t: t["libraries"][0].update(name="../avcodec-61.dll")), "sha": first(lambda t: t["libraries"][0].update(sha256="0" * 64))}.items():
            code, text = self.call(b, restore % self.changed(path, what, manifest=how))
            self.assertIn("backup_damaged", text, what)
            self.assertEqual(scratch_files(b.root), before, what)
        with zipfile.ZipFile(path) as z:  # a list that is right in itself, but the program needs one more
            title = json.loads(z.read("backup.json").decode())["titles"][0]["title"]
        less = self.changed(path, "less", manifest=first(lambda t: t["libraries"].pop()), without="%s/zlib1.dll" % title)
        self.assertIn("a library the game needs", self.call(b, restore % less)[1])
        self.assertEqual(scratch_files(b.root), before)
        for files, says in (({name: windows_program("SDL2.dll")}, "sdl2.dll"), ({name: windows_program("swscale-8.dll")}, "swscale-8.dll")):
            put(a, files)  # one that no backup may hold, one that is gone: no backup that would not start
            code, text = self.call(a, exe + "g.make_backup(%r, g.titles_here()[:1])" % out)
            self.assertNotEqual(code, 0)
            self.assertIn(says, text)
            self.assertEqual(len(os.listdir(out)), 1)

    def test_other_code(self):
        """Built by hand from another folder's converted code: no backup that says it is this version's game."""
        a = Place(self.work, HERE[0], "a")
        h = a.built(next(iter(a.titles)))
        with open(os.path.join(h["folder"], "build_info.json"), encoding="utf-8") as f:
            self.assertEqual(json.load(f)["inputs_hash"], h["inputs_hash"])
        code, text = self.call(a, "tc.cached_value = lambda *_: '/somewhere/else/ee'\nprint(g.describe_title()['current'], g.describe_title()['other_code'])")
        self.assertIn("False True", text)

    @unittest.skipIf(os.name == "nt", "asks tasklist")
    def test_running(self):
        _, path = self.backup(HERE[-1])
        self.refused(Place(self.work, HERE[-1], "b"), path, "game_running", GAME_RUNS="0")

    def test_nothing_to_back_up(self):
        a = Place(self.work, HERE[0], "a")
        self.assertEqual(a.run("make", self.work)[1].get("error"), "backup_not_built")
        h = a.built(next(iter(a.titles)))
        with open(os.path.join(h["folder"], "build_info.json"), "w", encoding="utf-8") as f:
            json.dump({"inputs_hash": "old", "cpu": h["cpu"]}, f)
        self.assertEqual(a.run("make", self.work)[1].get("error"), "backup_not_built")
        self.assertEqual(a.run("make", os.path.join(self.work, "no folder"))[1].get("error"), "backup_folder")


if __name__ == "__main__":
    unittest.main()
