#!/usr/bin/env python3
"""Hidden-run effects perf check: a car burnout, a donut, weather and explosions, one second of `perf` at a time.

    python3 tools/fx_perf.py EXE ISO DATA_DIR SCENARIO [PORT] [K=V ...]

SCENARIO: burnout | donut | drivetest | fx | gpu | sample.  K=V pairs: VEH=<model>, TP="x y z", NOWX=1 (keep the clock / weather
alone), or any environment variable for the game (PS2X_RHI_GPU_TIMING=1 ...).  The data dir is copied (mods, cache and
recordings left out), the game runs hidden with `PS2X_PERF_LOG` (per frame CSV in the work folder) and
`PS2X_HIDDEN_WINDOW` 3600x2086 at scale 2 + MSAA; the work folder (game.log, perf.csv, screenshots) is printed at the end.
Needs the control channel (tools/gamectl.py); never touches a running game (own port)."""
import os, sys, subprocess, time, re
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import gamectl
exe_src, iso, data_src, scen = sys.argv[1:5]
port = int(sys.argv[5]) if len(sys.argv) > 5 and sys.argv[5].isdigit() else 47941
extra = dict(a.split("=", 1) for a in sys.argv[5:] if "=" in a)
veh = extra.pop("VEH", "477"); extra_tp = extra.pop("TP", "2488.5 -1666.0 13.3")
g = gamectl.HiddenGame(exe_src, iso, data_src, port, keep=True, prefix="fx_%s_" % scen, skip=("mods*", "recordings", "cache"),
                       ini=extra.pop("INI", None) or None, start=False, stop="kill", quit_timeout=30.0, kept_note=None)
work = g.work
g.env.update(gamectl.PERF_ENV, **gamectl.DRAW_STATS_ENV)
g.env.update(PS2X_HW_SCALE="2", PS2X_HW_MSAA="1", PS2X_HIDDEN_WINDOW="3600x2086", PS2X_RHI_STATS="1", PS2X_PERF_LOG=work + "/perf.csv")
if scen == "lightab": g.env["SA_NATIVE_VEHICLES_MAXDIR_FILE"] = work + "/lights_off.flag"
g.env.update({k:v for k,v in extra.items() if k not in ("NOWX", "SAMPLE", "SPOTS", "FREEZE", "SPOT")})
proc = g.start()
logf = g.log
cmd = g.send
perf = g.perf
def show(label, n=6):
    for i in range(n):
        p = perf()
        print("%-10s %s" % (label, " ".join("%s=%s" % (k, p.get(k)) for k in
              ("game_fps","frame_ms","game_ms","render_ms","worker_ms","gs_ms","wait_ms","draws","verts","vu1_programs","gs_draws","native_draws"))), flush=True)
        time.sleep(1)
with g:
    assert g.wait(120.0)
    g.skip_intro()
    cmd("trainer god 1")
    if not extra.get("NOWX"): cmd("trainer time 12 0 freeze"); cmd("trainer weather 1")
    else: cmd("trainer time 14 52 freeze")
    cmd("timing cap 0")
    cmd("trainer tp " + extra_tp); time.sleep(8)
    cmd("trainer veh %s drive" % veh); time.sleep(5)
    print(cmd("ctx"))
    show("idle", 4)
    def pos(): return re.search(r"pos=\S+", cmd("timing")).group(0)
    if scen == "drivetest":
        print(pos()); cmd("key W down"); time.sleep(4); print(pos(), cmd("pad")); show("drive", 3); cmd("key W up")
    if scen == "sample":
        subprocess.call(["sample", str(proc.pid), "6", "-file", work + "/idle.sample"], stdout=subprocess.DEVNULL)
        cmd("key W down"); cmd("key S down"); cmd("key Space down"); time.sleep(2.5)
        subprocess.call(["sample", str(proc.pid), "6", "-file", work + "/burn.sample"], stdout=subprocess.DEVNULL)
        show("burn", 2)
        cmd("key W up"); cmd("key S up"); cmd("key Space up")
    if scen == "gpu":
        for ph, keys, dur in (("idle",[],11),("burn",["W","S","Space"],16),("idle2",[],11)):
            for k in keys: cmd("key %s down" % k)
            print("PHASE", ph, time.time(), flush=True); logf.write("\n@@PHASE %s\n" % ph); logf.flush()
            time.sleep(dur)
            for k in keys: cmd("key %s up" % k)
    if scen == "fx":
        def meas(label, n=8, setup=None, tick=None):
            ps=[]
            for i in range(n):
                if tick: tick(i)
                p=perf(); ps.append(p); time.sleep(1)
            def avg(k): return sum(float(p[k]) for p in ps)/len(ps)
            print("FX %-12s fps=%.1f game_ms=%.2f worker_ms=%.2f gs_ms=%.2f draws=%.0f verts=%.0f vu1=%.0f" % (label, avg("game_fps"), avg("game_ms"), avg("worker_ms"), avg("gs_ms"), avg("draws"), avg("verts"), avg("vu1_programs")), flush=True)
        cmd("trainer weather 1"); time.sleep(4); meas("clear")
        cmd("trainer weather 8"); time.sleep(6); meas("rain")
        cmd("trainer weather 19"); time.sleep(6); meas("sandstorm")
        cmd("trainer weather 9"); time.sleep(6); meas("fog")
        cmd("trainer weather 1"); time.sleep(5); meas("clear2")
        def expl(i):
            for j in range(2): print(cmd("native 020C 2490f -1672f 13f 4")[:60] if i==0 and j==0 else cmd("native 020C 2490f -1672f 13f 4")[:0], end="")
        meas("explosion", 8, tick=expl)
        meas("after_expl", 4)
        print(cmd("native 02CF 2490f -1668f 13f 3 3 $")); time.sleep(1); print(cmd("native 02CF 2486f -1668f 13f 3 3 $"))
        meas("fire", 8)
    if scen == "spots":  # SPOTS="x,y,z,hh:mm;x,y,z,hh:mm"; per spot: teleport, 12 s settle, 6 one-second readings
        for sp in extra.get("SPOTS", "2213,-1727,14,21:32").split(";"):
            x, y, z, hm = sp.split(","); h, m = hm.split(":")
            cmd("trainer tp %s %s %s" % (x, y, z)); cmd("trainer time %s %s freeze" % (h, m)); time.sleep(12)
            ps = []
            smp = subprocess.Popen(["sample", str(proc.pid), "5", "-file", "%s/spot_%s_%s.sample" % (work, x, hm.replace(":", ""))], stdout=subprocess.DEVNULL) if extra.get("SAMPLE") else None
            for i in range(6): ps.append(perf()); time.sleep(1)
            if smp: smp.wait()
            av = lambda k: sum(float(p[k]) for p in ps) / len(ps)
            print("SPOT %-26s fps=%.1f game_ms=%.1f worker_ms=%.1f gs_ms=%.1f draws=%.0f verts=%.0f gs_draws=%.0f gs_verts=%.0f" % (sp, av("game_fps"), av("game_ms"), av("worker_ms"), av("gs_ms"), av("draws"), av("verts"), av("gs_draws"), av("gs_verts")), flush=True)
    if scen == "lightab":  # up to 8 / 4 directional lights per vehicle batch (flag file) at one spot, 3 rounds; screenshots in the work folder
        flag = work + "/lights_off.flag"
        x, y, z, hm = extra.get("SPOT", "2213,-1727,14,21:32").split(","); h, m = hm.split(":")
        cmd("trainer tp %s %s %s" % (x, y, z)); cmd("trainer time %s %s freeze" % (h, m)); time.sleep(12)
        if extra.get("FREEZE"): print(cmd("native 015D 0.0f")); time.sleep(3)  # SET_TIME_SCALE 0: a still scene, so the two pictures can be compared pixel by pixel
        for rnd in range(3):
            for name, off in (("maxdir8", False), ("maxdir4", True)):
                if off: open(flag, "w").close()
                elif os.path.exists(flag): os.remove(flag)
                time.sleep(5); ps = []
                for i in range(5): ps.append(perf()); time.sleep(1)
                av = lambda k: sum(float(p[k]) for p in ps) / len(ps)
                print("AB %d %-6s fps=%.1f game_ms=%.1f worker_ms=%.1f gs_ms=%.1f draws=%.0f gs_draws=%.0f gs_verts=%.0f" % (rnd, name, av("game_fps"), av("game_ms"), av("worker_ms"), av("gs_ms"), av("draws"), av("gs_draws"), av("gs_verts")), flush=True)
                cmd("screenshot %s/ab_%d_%s.png" % (work, rnd, name)); time.sleep(1)
    if scen == "donut":
        cmd("key W down"); time.sleep(5); print(pos()); show("run", 3)
        cmd("key A down"); cmd("key Space down")
        for i in range(3): time.sleep(1.5); print(pos(), cmd("pad")); show("donut", 3)
        cmd("key W up"); cmd("key A up"); cmd("key Space up"); time.sleep(3); show("after", 3)
    if scen == "burnout":
        cmd("key W down"); cmd("key S down"); cmd("key Space down")
        time.sleep(1.5); show("burn", 5); cmd("screenshot %s/burn.png" % work); print(re.search(r"speed=\S+", cmd("timing")).group(0)); show("burn", 5)
        cmd("key W up"); cmd("key S up"); cmd("key Space up"); time.sleep(3); show("after", 3)
        cmd("key W down"); cmd("key A down"); cmd("key Space down"); time.sleep(1.5); show("donut", 8); print(re.search(r"speed=\S+", cmd("timing")).group(0))
        cmd("key W up"); cmd("key A up"); cmd("key Space up"); time.sleep(3); show("after2", 3)
    print(cmd("ctx"))
print("work", work)
