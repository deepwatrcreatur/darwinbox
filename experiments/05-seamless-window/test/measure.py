#!/usr/bin/env python3
"""Copied-frame baseline for one window size: warm up, then repeated runs. Prints R08 CSV rows (docs/research/benchmarks.md).

Only window A counts. B is closed first, because even an unshown second capture stream slows readback at 4K. With DBX_SECOND=1
B stays open on another host workspace: it uses no link bandwidth, but the Mac still captures it.
"""
import argparse, os, platform, time
import dbx1 as P
from harness import Presenter, Sway, Tunnel, frames, pct

ap = argparse.ArgumentParser()
for o in ("--presenter", "--vpointer", "--socket", "--token", "--work", "--size"):
    ap.add_argument(o, required=True)
ap.add_argument("--mac", action="store_true")
ap.add_argument("--tunnel", default="")
a = ap.parse_args()
WARM, SECONDS, RUNS = (int(os.environ.get(k, d)) for k, d in (("DBX_WARM", 30), ("DBX_SECONDS", 60), ("DBX_RUNS", 3)))
SECOND = os.environ.get("DBX_SECOND") == "1"
A, B = "Darwinbox fixture A", "Darwinbox fixture B"
CSV = a.work + f"/measure-{a.size}.csv"
COLUMNS = ("run_id date backend host_cpu host_gpu linux_kernel darwin_build revision compositor logical_w logical_h buffer_w buffer_h output_w "
           "output_h hz scale workload sample_count p50_ms p95_ms p99_ms dropped_frames copy_count bridge_p95_ms cpu_pct gpu_pct notes").split()


def cpu(pid):
    with open(f"/proc/{pid}/stat") as f:
        v = f.read().rsplit(")", 1)[1].split()
    return (int(v[11]) + int(v[12])) / os.sysconf("SC_CLK_TCK")


def model():
    with open("/proc/cpuinfo") as f:
        return next(x.split(":", 1)[1].strip() for x in f if x.startswith("model name"))


tun = Tunnel(a.tunnel, a.socket)
sw = Sway(a.work, a.vpointer)
runs = []
try:
    p = Presenter(a.presenter, a.socket, a.token, CSV, ("--input",), sw.env)
    ids = {o["title"]: o["win"] for o in p.wait(2, 0, 30, ev="add")}
    p.wait(2, 0, 30, ev="mapped")
    t = sw.toplevels()
    sw.do(t[B], "move container to workspace 2" if SECOND else "kill")
    sw.do(t[A], "move absolute position 0 0")
    time.sleep(WARM)
    for _ in range(RUNS):
        m, t0, c0 = p.mark(), P.now(), cpu(p.p.pid)
        time.sleep(SECONDS)
        t1, c1 = P.now(), cpu(p.p.pid)
        s = p.find(m, ev="stats")
        runs.append((t0, t1, 100 * (c1 - c0) / SECONDS, s, p.find(ev="pong")[-1]))
    p.quit()
finally:
    sw.stop()
    tun.stop()

rows, mine = frames(CSV), int(ids[A], 16)
rows = [r for r in rows if r["win"] == mine]
print(",".join(COLUMNS))
for i, (t0, t1, pc, s, pong) in enumerate(runs, 1):
    r = sorted((r for r in rows if r["present"] and t0 <= r["present"] < t1), key=lambda r: r["present"])
    if len(r) < 2:
        print(f"# run {i}: only {len(r)} presented frames")
        continue
    ms = lambda x, y: [(q[y] - q[x]) / 1e6 for q in r]
    gap = [(y["present"] - x["present"]) / 1e6 for x, y in zip(r, r[1:])]
    # Guest times are mapped to this clock with the fastest ping; the error is at most half of that round trip.
    off, err = pong["offset_ns"], pong["best_rtt_us"] / 2000
    bridge = [(q["commit"] - (q["g_handled"] - off)) / 1e6 for q in r]
    first, last = r[0], r[-1]
    dropped = last["dropped"] - first["dropped"]
    captured = last["captured"] - first["captured"]
    guest = [o for o in s if "cpu_s" in o]
    gcpu = 100 * (guest[-1]["cpu_s"] - guest[0]["cpu_s"]) / ((guest[-1]["t"] - guest[0]["t"]) / 1e9) if len(guest) > 1 else None
    w = [guest[0].get("writer"), guest[-1].get("writer")] if guest else [None]
    writer = ""
    if all(w):
        d = {k: w[1][k] - w[0][k] for k in w[0]}
        writer = f"per frame in producer: pixel lock {d['lock_ms'] / max(1, d['sent']):.1f} ms, socket write {d['write_ms'] / max(1, d['sent']):.1f} ms; "
    secs = (last["present"] - first["present"]) / 1e9
    mbps = sum(q["h"] * q["w"] * 4 for q in r) * 8 / secs / 1e6
    f = lambda v: f"p50 {pct(v, 50):.2f} p95 {pct(v, 95):.2f}"
    notes = (f"p50/p95/p99 are intervals between presented frames; presented {len(r) / secs:.1f} fps of {captured / secs:.1f} captured; {mbps:.0f} Mbit/s; "
             f"bridge = capture callback to host commit with clock error up to {err:.2f} ms: {f(bridge)}; guest queue and pixel lock {f(ms('g_handled', 'g_sent'))}; "
             f"receive {f(ms('header', 'done'))}; wait for commit {f(ms('done', 'commit'))}; commit to present {f(ms('commit', 'present'))}; "
             f"{writer}producer cpu {'null' if gcpu is None else f'{gcpu:.0f}%'}; copy_count = socket to wl_shm in presenter only; headless output")
    q = r[-1]
    v = dict(run_id=f"r05-{'mac' if a.mac else 'synthetic'}-{a.size}-{i}", date=time.strftime("%Y-%m-%d"),
             backend="reference Mac per-window capture, rex tunnel" if a.mac else "synthetic producer, local socket",
             host_cpu=model(), host_gpu=os.environ.get("DBX_GPU", "null"), linux_kernel=platform.release(),
             darwin_build=os.environ.get("DBX_DARWIN", "null") if a.mac else "null", revision=os.environ.get("DBX_REV", "null"),
             compositor="sway 1.12 headless", logical_w=q["w"], logical_h=q["h"], buffer_w=q["w"], buffer_h=q["h"], output_w=3840, output_h=2160, hz=60, scale=1,
             workload="fixture counter at 60 Hz" + (", second window also captured" if SECOND else ""), sample_count=len(gap), p50_ms=f"{pct(gap, 50):.2f}", p95_ms=f"{pct(gap, 95):.2f}", p99_ms=f"{pct(gap, 99):.2f}",
             dropped_frames=dropped, copy_count=1, bridge_p95_ms=f"{pct(bridge, 95):.2f}", cpu_pct=f"{pc:.1f}", gpu_pct="null", notes=notes)
    print(",".join(f'"{v[c]}"' if "," in str(v[c]) else str(v[c]) for c in COLUMNS), flush=True)
