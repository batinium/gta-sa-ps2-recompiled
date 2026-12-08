#!/usr/bin/env python3
"""No-game checks of the arithmetic in tools/mem_soak.py and tools/perf_check.py: python3 tests/soak/test_logic.py"""
import argparse, os, sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools"))
import mem_soak as soak, perf_check


def main():
    assert abs(soak.slope([0, 1, 2, 3], [5, 7, 9, 11]) - 2.0) < 1e-9
    assert soak.slope([0, 1, 2, 3], [5, 5, 5, 5]) == 0.0
    assert soak.slope([0, 1], [1, 2]) == 0.0  # too few points: no verdict
    assert soak.num(r" free=([\d.]+)MB", "ok heap=0x1 free=12.50MB largest=3MB") == 12.5
    a = argparse.Namespace(tolerance=0.15)
    base = {"game_fps": {"median": 100.0, "spread": 0.02}, "game_ms": {"median": 5.0, "spread": 0.02}, "worker_ms": {"median": 4.0, "spread": 0.02}}

    def cur(fps, gms, wms):
        return {"game_fps": {"median": fps}, "game_ms": {"median": gms}, "worker_ms": {"median": wms}}
    assert perf_check.regressions("s", cur(100, 5, 4), base, a) == []
    assert perf_check.regressions("s", cur(90, 5.5, 4.4), base, a) == []        # 10 % worse: inside 15 %
    assert len(perf_check.regressions("s", cur(80, 5, 4), base, a)) == 1         # fps -20 %
    assert len(perf_check.regressions("s", cur(100, 6, 5), base, a)) == 2        # ms +20 / +25 %
    assert perf_check.regressions("s", cur(130, 3, 2), base, a) == []            # faster is never a failure
    noisy = {k: dict(v, spread=0.2) for k, v in base.items()}                    # noisy baseline: tolerance 0.30 (cap 2 x 0.15)
    assert perf_check.regressions("s", cur(80, 5, 4), noisy, a) == []
    assert len(perf_check.regressions("s", cur(60, 5, 4), noisy, a)) == 1
    print("ok")


if __name__ == "__main__":
    main()
