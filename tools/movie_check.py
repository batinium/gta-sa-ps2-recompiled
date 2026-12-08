#!/usr/bin/env python3
"""Boot movies check: a hidden run with the movies on, sound to SDL's dummy driver (nothing is heard).

    python tools/movie_check.py [--iso ISO] [--skip] [--stall N] [--port 50931]

Passes when
  - the Rockstar logos (VCNTSC.PSS) show their picture: a screenshot between 6 and 14 s is not black (>= 1% lit at some moment);
  - the intro (OPEN1.PSS) shows its picture between 25 and 34 s (it has dark moments: the best of a few);
  - --skip: Start (Escape) at ~35 s ends the intro; otherwise the intro ends by itself (about 90 s);
  - afterwards the game draws (the intro cutscene), and each movie started and ended exactly once
    ("[MPEG] movie start" / "[MPEG] movie end" in the log, no "[sa] movie: no new picture" watchdog line).
  --stall N: a stalled decoder (SA_MOVIE_STALL_TEST=N: no picture after the first N): the watchdog ends both movies and the
    game must go on all the same (MOVIEHANG): two "left it (SA_MOVIE_FORCE_END)" lines, INIT.NM loaded, the game draws.
The log and the screenshots are kept in build/run/movie_check/. Exit code 0 = pass.
"""
import argparse
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl  # noqa: E402
import toolchain as tc  # noqa: E402


def lit_share(path):
    """Percent of the picture (sampled) brighter than near-black: movies fade, so not the mean."""
    _, _, rows = tc.read_png(path)
    lit = count = 0
    for row in rows[::8]:
        for x in range(0, len(row) - 2, 3 * 8):
            lit += (row[x] * 3 + row[x + 1] * 6 + row[x + 2]) / 10 > 25
            count += 1
    return 100.0 * lit / max(count, 1)


def perf_value(port, name):
    for item in gamectl.send("perf", port).split():
        if item.startswith(name + "="):
            return float(item.split("=", 1)[1])
    return 0.0


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--iso")
    ap.add_argument("--skip", action="store_true", help="press Start during the intro instead of waiting for its end")
    ap.add_argument("--stall", type=int, default=-1, help="SA_MOVIE_STALL_TEST: the decoder stalls after this many pictures")
    ap.add_argument("--port", type=int, default=50931)
    a = ap.parse_args()

    iso = tc.find_iso(a.iso)
    out = os.path.join(tc.BUILD, "run", "movie_check")
    os.makedirs(os.path.join(out, "data"), exist_ok=True)
    env = dict(os.environ)
    tc.test_window(env)
    env.update(SA_SKIP_MOVIES="0", SDL_AUDIODRIVER="dummy", PS2X_CONTROL_PORT=str(a.port),
               PS2X_CAPTURE_SIZE="960x672", SA_DATA_DIR=os.path.join(out, "data"))
    if a.stall >= 0:
        env["SA_MOVIE_STALL_TEST"] = str(a.stall)
    log_path = os.path.join(out, "log.txt")
    failures = []
    with open(log_path, "w", encoding="utf-8") as log:
        proc = subprocess.Popen([tc.SA_EXE, iso], cwd=out, stdout=log, stderr=subprocess.STDOUT, env=env)
        try:
            if not gamectl.wait(a.port, 90.0):
                failures.append("the game did not answer on the control channel")
                raise RuntimeError
            t0 = time.time()

            def at(seconds):
                time.sleep(max(0.0, t0 + seconds - time.time()))

            if a.stall >= 0:  # a stalled movie is left by the watchdog (10 s) and its forced end (2 s): two of them
                while time.time() - t0 < 90 and "load init.nm" not in open(log_path, errors="replace").read():
                    time.sleep(1)
                at(time.time() - t0 + 10)
                draws = perf_value(a.port, "draws")
                print(f"after the stalled movies: draws {draws:.0f}")
                if draws <= 0:
                    failures.append("the game draws nothing after the stalled movies")
                raise StopIteration

            # the logos animate (a mark fades in on black): the share lit at one moment can be tiny, so look at a few moments
            # between 6 and 14 s and take the best; the intro has dark shots too (black at 25 s in 2 of 3 runs, 2026-12-04)
            for whens, what in (((6, 8, 10, 12, 14), "logos"), ((25, 28, 31, 34), "intro")):
                value = 0.0
                for when in whens:
                    at(when)
                    shot = os.path.join(out, f"{what}.png")
                    gamectl.send("screenshot " + shot, a.port)
                    value = max(value, lit_share(shot))
                print(f"{what} at {'/'.join(str(w) for w in whens)} s: best {value:.1f}% of the picture lit")
                if value < 1.0:
                    failures.append(f"{what}: black picture ({value:.1f}% lit)")
            if a.skip:
                gamectl.send("press Escape 200", a.port)
                at(48)
            else:
                at(125)
            draws = perf_value(a.port, "draws")
            gamectl.send("screenshot " + os.path.join(out, "after.png"), a.port)
            print(f"after the movies: draws {draws:.0f}")
            if draws <= 0:
                failures.append("the game draws nothing after the movies")
        except StopIteration:
            pass
        except (OSError, RuntimeError):
            if not failures:
                failures.append("control channel error")
        finally:
            proc.kill()
            proc.wait()
    text = open(log_path, encoding="utf-8", errors="replace").read()
    if a.stall >= 0:
        forced = text.count("left it (SA_MOVIE_FORCE_END)")
        print(f"forced movie ends {forced}, INIT.NM loaded: {'load init.nm' in text}")
        if forced != 2:
            failures.append(f"{forced} forced movie ends (2 expected)")
        if "load init.nm" not in text:
            failures.append("the game never left the movies (no INIT.NM)")
        for f in failures:
            print("FAIL:", f)
        print("PASS" if not failures else "FAILED", "-", out)
        return 0 if not failures else 1
    starts, ends = text.count("[MPEG] movie start"), text.count("[MPEG] movie end")
    print(f"movie starts {starts}, ends {ends}")
    if starts != 2:
        failures.append(f"{starts} movie starts (2 expected)")
    if not a.skip and ends != 2:
        failures.append(f"{ends} movie ends (2 expected)")
    if "[sa] movie: no new picture" in text:
        failures.append("the movie watchdog ended a movie")
    for f in failures:
        print("FAIL:", f)
    print("PASS" if not failures else "FAILED", "-", out)
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
