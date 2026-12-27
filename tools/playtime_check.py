#!/usr/bin/env python3
"""Headless playtime and auto-start checks, using only a temporary data home."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import headless


def main():
    scratch = Path(headless.ROOT) / "build" / "scratch" / "playtime"
    scratch.mkdir(parents=True, exist_ok=True)
    exe = headless.build_test("playtime_check", ["tests/playtime/playtime_check.cpp", "src/core/session/play_time.cpp"],
                              includes=["launcher"], deps=["src/util/*.h", "src/core/session/play_time.h", "launcher/model/auto_start.h"],
                              libs=[] if os.name == "nt" else ["-pthread"])
    with tempfile.TemporaryDirectory(dir=scratch) as tmp:
        def data_for(game):
            data = os.path.join(tmp, "data", game)
            os.makedirs(data, exist_ok=True)
            return data

        data = data_for("sa")
        env = dict(os.environ, SA_HOME_DEFAULT=os.path.join(tmp, "home"))
        env.pop("SA_PLAYTIME", None)

        def run(*args):
            return subprocess.run([exe, *args], env=env, check=True, capture_output=True, text=True).stdout.strip()

        def total(game):
            return int(run("total", data_for(game), game))

        run("decisions", data, "sa")
        with open(os.path.join(data, "playtime.json"), "w", encoding="utf-8") as f:
            f.write('{"version":1,"seconds":1000}')
        assert total("sa") == 1000
        run("hidden", data, "sa")
        assert total("sa") == 1000
        jobs = [subprocess.Popen([exe, "session", data_for(game), game], env=env) for game in ("sa", "sa", "bully", "lcs", "vcs")]
        assert all(p.wait() == 0 for p in jobs)
        assert total("sa") == 1002
        assert all(total(g) == 1 for g in ("bully", "lcs", "vcs"))
        run("adopt", data, "sa", "1100")
        assert total("sa") == 1100
        run("adopt", data, "sa", "1100")
        assert total("sa") == 1100
        run("adopt", data, "sa", "900")
        assert total("sa") == 1100
        imports = [subprocess.Popen([exe, "adopt", data, "sa", str(n)], env=env) for n in (1200, 1400, 1300)]
        assert all(p.wait() == 0 for p in imports)
        assert total("sa") == 1400
    print("playtime and auto-start: OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
