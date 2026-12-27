"""How multiplayer feels, the part that knows no game (docs/MULTIPLAYER.md): reads what two hidden games wrote down every frame (`net trace`), says how
late and how evenly one shows what happens in the other, and makes a line between them that is as slow as a real one. Both games use this
computer's clock, so their times can be compared. San Andreas: tools/net_feel_check.py, Bully: games/bully/net_feel_check.py."""
import heapq
import math
import os
import random
import re
import select
import socket
import statistics
import subprocess
import sys
import threading
import time


def wrap(a):
    return math.remainder(a, 2 * math.pi)


def now_ms():
    """the games' clock (util/clock.h nowMsF), so that a key can be timed from outside"""
    if sys.platform == "darwin":
        return time.clock_gettime(time.CLOCK_MONOTONIC_RAW) * 1000.0
    return time.perf_counter() * 1000.0  # Windows: the same counter; Linux: CLOCK_MONOTONIC


def trace_rows(path):
    """A `net trace` file: one dict of number lists (and words) for every frame."""
    out = []
    with open(path, errors="replace") as f:
        for line in f:
            row = {}
            for k, v in re.findall(r"(\w+)=(\S+)", line):
                parts = v.split(",")
                try:
                    row[k] = [float(x) for x in parts]
                except ValueError:
                    row[k] = parts
            if "t" in row and line.endswith("\n"):
                out.append(row)
    return out


def first_seen(rows, start, has, seen):
    """ms at which `seen(before, row)` is first true after `start`; `before`: the last row until then that `has` what is looked at. None: never"""
    calm = [r for r in rows if r["t"][0] <= start and has(r)]
    base = calm[-1] if calm else None
    return next((r["t"][0] for r in rows if r["t"][0] > start and base and has(r) and seen(base, r)), None)


def nearest(way, k, x, y):
    """ms at which the way passes closest to x, y, between two of its rows; `k`: the row closest to it"""
    best = (math.dist(way[k][1:3], (x, y)), way[k][0])
    for a, b in ((way[j], way[j + 1]) for j in (k - 1, k) if 0 <= j < len(way) - 1):
        dx, dy = b[1] - a[1], b[2] - a[2]
        part = min(1.0, max(0.0, ((x - a[1]) * dx + (y - a[2]) * dy) / max(dx * dx + dy * dy, 1e-9)))
        best = min(best, (math.dist((a[1] + dx * part, a[2] + dy * part), (x, y)), a[0] + (b[0] - a[0]) * part))
    return best[1]


def how_late(way, shown, least=5.0):
    """`way`: (ms, x, y, speed) of the thing itself, `shown`: (ms, x, y) of its picture in the other game. How late each picture is (ms; only while
    it is faster than `least`, standing it is everywhere late) and how far each step differs from the steps around it (metres); both sorted"""
    late, at = [], 0
    for t, x, y in shown:  # the moment it really was there, at most half a second ago
        while at < len(way) - 1 and way[at][0] < t - 500:
            at += 1
        k = min((k for k in range(at, min(at + 90, len(way))) if way[k][0] <= t + 5), key=lambda k: math.dist(way[k][1:3], (x, y)), default=None)
        if k is not None and way[k][3] > least:
            late.append(t - nearest(way, k, x, y))
    speed = [math.dist(a[1:], b[1:]) / max(b[0] - a[0], 1.0) for a, b in zip(shown, shown[1:])]
    hops = [abs(math.dist(shown[k][1:], shown[k + 1][1:]) - statistics.median(speed[max(0, k - 15):k + 16]) * (shown[k + 1][0] - shown[k][0])) for k in range(len(speed))]
    return sorted(late), sorted(hops)


def carry(port, host, delay, jitter, burst, every, seconds):
    """the line itself, a process of its own (Line): one loop, nothing else to do. A line on stdin: a line about itself on stdout; stdin's end: over"""
    near, far = (socket.socket(socket.AF_INET, socket.SOCK_DGRAM) for _ in range(2))
    near.bind(("127.0.0.1", port)), far.bind(("127.0.0.1", 0))
    for s in (near, far):
        s.setblocking(False)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 19)
    print("ready", flush=True)
    asked = []
    threading.Thread(target=lambda: [asked.append(1) for _ in sys.stdin] + [asked.append(0)], daemon=True).start()
    held, guest, number, carried, worst, began = [], None, 0, 0, 0.0, time.perf_counter()
    second, said, most = -1, {}, {}  # datagrams of the guest within a second, by kind (the seventh byte, src/net/protocol.h): now, at the most
    while 0 not in asked:
        now = time.perf_counter()
        while held and held[0][0] <= now:
            at, _, up, data = heapq.heappop(held)
            worst, carried = max(worst, now - at), carried + 1
            try:
                far.sendto(data, ("127.0.0.1", host)) if up else near.sendto(data, guest)
            except OSError:
                pass
        if asked:
            asked.pop()
            print("%d carried, %d held, late by %.0f ms at most; the guest's within a second at the most: %s" %
                  (carried, len(held), worst * 1000.0, ", ".join("%d x kind %d" % (n, k) for k, n in sorted(most.items()))), flush=True)
            worst = 0.0
        for s in select.select([near, far], [], [], max(0.0, min(0.05, held[0][0] - time.perf_counter())) if held else 0.05)[0]:
            for _ in range(64):
                try:
                    data, at = s.recvfrom(2048)
                except OSError:
                    break
                guest, number, now = at if s is near else guest, number + 1, time.perf_counter()
                if s is near and len(data) > 6:
                    if int(now) != second:
                        second, said = int(now), {}
                    said[data[6]] = said.get(data[6], 0) + 1
                    most[data[6]] = max(most.get(data[6], 0), said[data[6]])
                extra = burst if burst and (now - began) % every > every - seconds else 0.0
                heapq.heappush(held, (now + (delay + extra + random.random() * jitter) / 1000.0, number, s is near, data))


class Line:
    """A line of its own between two games on this computer: the guest joins 127.0.0.1:`port`, this carries every datagram to the host's port and
    back, each way `delay` ms late and up to `jitter` more. bursts=(ms, every, seconds): for the last `seconds` of `every` seconds that much later still.
    Outside the games on purpose: what `net link` holds back leaves only when the game looks at it, a frame later. A process of its own, or the tool's
    own work (reading traces) held every datagram up, by seconds."""

    def __init__(self, port, host, delay=0.0, jitter=0.0, bursts=None):
        self.proc = subprocess.Popen([sys.executable, os.path.abspath(__file__), "line"] + [str(v) for v in (port, host, delay, jitter, *(bursts or (0, 1, 0)))],
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.proc.stdout.readline()  # it listens

    def told(self):
        """how many datagrams it carried and holds, and how much later than meant one left since the last time: a busy computer makes the line slower than asked"""
        try:
            self.proc.stdin.write("?\n"), self.proc.stdin.flush()
            return self.proc.stdout.readline().strip()
        except OSError:
            return "gone"

    def close(self):
        self.proc.stdin.close()
        self.proc.wait(5)


if __name__ == "__main__" and sys.argv[1:2] == ["line"]:
    carry(int(sys.argv[2]), int(sys.argv[3]), *(float(v) for v in sys.argv[4:9]))
