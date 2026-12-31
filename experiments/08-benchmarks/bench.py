#!/usr/bin/env python3
"""Runs fsbench in a private headless sway and prints one CSV row per run. Schema and method: README.md."""
import csv, glob, itertools, json, os, platform, re, signal, subprocess, sys, threading, time
from math import ceil

HERE = os.path.dirname(os.path.abspath(__file__))
R05 = os.path.join(HERE, "../05-seamless-window/results/2026-12-31-metrics.csv")
BASE = ("run_id date backend host_cpu host_gpu linux_kernel darwin_build revision compositor logical_w logical_h buffer_w buffer_h output_w "
        "output_h hz scale workload sample_count p50_ms p95_ms p99_ms dropped_frames copy_count bridge_p95_ms cpu_pct gpu_pct notes").split()
EXTRA = ("evidence render_mode buffer_path gpu_driver format modifier import_result exporter_device compositor_device cpu_copies gpu_copies "
         "device_migrations presented_fps missed_intervals commit_present_p50_ms commit_present_p95_ms input_samples input_present_p50_ms "
         "input_present_p95_ms input_present_p99_ms client_gpu_p50_ms client_gpu_p95_ms client_gpu_ms_per_frame compositor_gpu_ms_per_frame compositor_cpu_pct "
         "client_rss_mib compositor_rss_mib gpu_mhz gpu_temp_c cpu_temp_c gpu_power_w host_other_cpu_pct stripe_contrast rescale_p50_ms rescale_p95_ms").split()
WARM, SECONDS, RUNS = (int(os.environ.get(k, d)) for k, d in (("DBX_WARM", 30), ("DBX_SECONDS", 60), ("DBX_RUNS", 3)))
RES = {"1080p": (1920, 1080), "1440p": (2560, 1440), "4k": (3840, 2160)}
SCALES = (1, 1.25, 1.5, 1.75, 2)
GPUS = {  # who draws, who composites. Both are pinned: the loader's own choice on a two-GPU host is easy to miss.
    "amd": ("amdgpu", "amdgpu"), "nvidia": ("nvidia", "nvidia"), "cross": ("nvidia", "amdgpu")}
NAMES = {"amdgpu": "AMD Radeon integrated (RAPHAEL_MENDOCINO)", "nvidia": "NVIDIA Tesla P40"}
VENDOR = {"amdgpu": "50_mesa", "nvidia": "10_nvidia"}
SMI = "/run/current-system/sw/bin/nvidia-smi"
MISSED_MS = 25  # 1.5 frames at 60 Hz
HZ = os.sysconf("SC_CLK_TCK")


def configs():
    """name, outputs [(w, h, scale)], clients [(options, output index)], workload, render mode, optional key of GPUS"""
    def one(r, s, *opts):
        return [(*RES[r], s)], [(opts, 0)]
    for r in RES:
        for s in SCALES:
            yield f"{r}-{int(s * 100)}-scroll", *one(r, s, "--input"), "scroll", "exact"
    for s in (1.25, 1.5, 1.75):
        yield f"4k-{int(s * 100)}-scroll-2x", *one("4k", s, "--input", "--oversample"), "scroll", "oversample 2x"
    for s in SCALES:
        yield f"4k-{int(s * 100)}-resize", *one("4k", s, "--resize", f"{int(3840 / s)}x{int(2160 / s)}"), "resize", "exact"
    for s in (1, 1.5, 2):
        yield f"4k-{int(s * 100)}-scroll-shm", *one("4k", s, "--input", "--shm"), "scroll", "exact"
    yield "4k-150-scroll-shm-2x", *one("4k", 1.5, "--input", "--shm", "--oversample"), "scroll", "oversample 2x"
    yield "4k-150-typing", *one("4k", 1.5, "--input", "--typing"), "typing", "exact"
    for g in ("nvidia", "cross"):
        yield f"4k-150-scroll-{g}", *one("4k", 1.5, "--input"), "scroll", "exact", g
        yield f"4k-150-scroll-2x-{g}", *one("4k", 1.5, "--input", "--oversample"), "scroll", "oversample 2x", g
    yield "4k-100-scroll-shm-nvidia", *one("4k", 1, "--input", "--shm"), "scroll", "exact", "nvidia"  # R05's unpinned compositor ran on this GPU
    pair = [(*RES["4k"], 1.5), (*RES["1440p"], 1.25)]
    yield "mixed-4k150-1440p125-scroll", pair, [((), 0), ((), 1)], "scroll", "exact"
    yield "mixed-4k150-1440p125-scroll-2x", pair, [(("--oversample",), 0), (("--oversample",), 1)], "scroll", "oversample 2x"
    yield "mixed-4k150-1440p125-move", pair, [((), 0)], "move", "exact"


def read(path, default=None):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return default


def pct(v, q):
    v = sorted(v)
    return v[min(len(v) - 1, int(q / 100 * len(v)))] if v else None


def gpu_paths():
    """sysfs of the AMD GPU, which sway picks by default on this host"""
    for d in glob.glob("/sys/class/drm/card[0-9]/device"):
        if "DRIVER=amdgpu" in read(d + "/uevent", ""):
            return d, (glob.glob(d + "/hwmon/hwmon*") or [""])[0]
    return "", ""


GPU, GPUMON = gpu_paths()
CPUMON = next((d for d in glob.glob("/sys/class/hwmon/hwmon*") if read(d + "/name") == "k10temp"), "")


def node(driver):
    return next((f"/dev/dri/{os.path.basename(d)}" for d in glob.glob("/sys/class/drm/renderD*") if f"DRIVER={driver}\n" in read(d + "/device/uevent", "") + "\n"), None)


def egl(driver):
    return {"__EGL_VENDOR_LIBRARY_FILENAMES": f"/run/opengl-driver/share/glvnd/egl_vendor.d/{VENDOR[driver]}.json"}


def device(pid):
    """GPU a process really uses, from its open files"""
    fds = {os.readlink(f) for f in glob.glob(f"/proc/{pid}/fd/*") if os.path.islink(f)}
    return "nvidia" if "/dev/nvidia0" in fds else "amdgpu" if node("amdgpu") in fds else "cpu"


def cpu_threads(pid):
    out = {}
    for t in glob.glob(f"/proc/{pid}/task/*/stat"):
        s = read(t)
        if s:
            name, v = s.split("(", 1)[1].rsplit(")", 1)
            v = v.split()
            out[t.split("/")[4]] = (name, (int(v[11]) + int(v[12])) / HZ)
    return out


def cpu(pid):  # includes threads that have ended
    v = read(f"/proc/{pid}/stat").rsplit(")", 1)[1].split()
    return (int(v[11]) + int(v[12])) / HZ


def cpu_all():
    v = [int(x) for x in read("/proc/stat").split("\n", 1)[0].split()[1:9]]
    return (sum(v) - v[3] - v[4]) / HZ


def gpu_ns(pid):
    """GPU graphics time of one process from amdgpu's fdinfo; each DRM client is counted once"""
    seen = {}
    for f in glob.glob(f"/proc/{pid}/fdinfo/*"):
        s = read(f, "")
        i, n = re.search(r"drm-client-id:\s*(\d+)", s), re.search(r"drm-engine-gfx:\s*(\d+) ns", s)
        if i and n:
            seen[i[1]] = max(seen.get(i[1], 0), int(n[1]))
    return sum(seen.values()) if seen else None


def rss(pid):
    return int(re.search(r"VmRSS:\s*(\d+)", read(f"/proc/{pid}/status"))[1]) / 1024


class Sampler:
    """Device state twice per second. Device load includes the user's own desktop."""
    KEYS = dict(busy=(GPU + "/gpu_busy_percent", 1), mhz=(GPUMON + "/freq1_input", 1e6), temp=(GPUMON + "/temp1_input", 1e3),
                watt=(GPUMON + "/power1_input", 1e6), cpu_temp=(CPUMON + "/temp1_input", 1e3))

    def __init__(s, driver="amdgpu"):
        s.rows, s.end, s.driver = [], threading.Event(), driver
        s.t = threading.Thread(target=s.loop, daemon=True)
        s.t.start()

    def loop(s):
        while not s.end.wait(.5):
            r = {}
            for k, (p, d) in s.KEYS.items():
                v = read(p)
                if v:
                    r[k] = float(v) / d
            if s.driver == "nvidia":
                q = subprocess.run([SMI, "--query-gpu=utilization.gpu,clocks.gr,temperature.gpu,power.draw", "--format=csv,noheader,nounits"], capture_output=True, text=True)
                r.update(zip(("busy", "mhz", "temp", "watt"), map(float, q.stdout.split(","))))
            s.rows.append((time.monotonic_ns(), r))

    def mean(s, k, t0, t1):
        v = [r[k] for t, r in s.rows if t0 <= t < t1 and k in r]
        return sum(v) / len(v) if v else None


class Sway:
    def __init__(s, work, outputs, driver="amdgpu"):
        s.rt, conf, x = os.path.join(work, "rt"), os.path.join(work, "sway.conf"), 0
        os.makedirs(s.rt, 0o700, exist_ok=True)
        for f in os.listdir(s.rt):
            os.unlink(os.path.join(s.rt, f))
        with open(conf, "w") as f:
            f.write("xwayland disable\ndefault_border none\ndefault_floating_border none\nfocus_follows_mouse no\nfloating_maximum_size -1 x -1\n"
                    'for_window [app_id="fsbench-resize"] floating enable\n')
            for i, (w, h, scale) in enumerate(outputs, 1):
                f.write(f"output HEADLESS-{i} mode --custom {w}x{h}@60Hz position {x} 0 scale {scale}\n")
                x += ceil(w / scale)
        drop = ("WAYLAND_DISPLAY", "DISPLAY", "SWAYSOCK", "DBUS_SESSION_BUS_ADDRESS")
        s.env = {k: v for k, v in os.environ.items() if k not in drop}
        s.env.update(egl(driver), WLR_RENDER_DRM_DEVICE=node(driver), XDG_CACHE_HOME=os.path.join(work, "cache"), XDG_RUNTIME_DIR=s.rt, WLR_BACKENDS="headless", WLR_LIBINPUT_NO_DEVICES="1", WLR_HEADLESS_OUTPUTS=str(len(outputs)), WLR_RENDERER="gles2",
                     WLR_SCENE_DISABLE_DIRECT_SCANOUT="1")  # else the headless output "scans out" client buffers and compositing is never measured
        s.log = open(os.path.join(work, "sway.log"), "w")
        s.p = subprocess.Popen(["sway", "-d", "-c", conf] if os.environ.get("DBX_DEBUG") else ["sway", "-c", conf], env=s.env, stdout=s.log, stderr=s.log)
        for _ in range(100):
            f = os.listdir(s.rt)
            w = [x for x in f if x.startswith("wayland-") and not x.endswith(".lock")]
            i = [x for x in f if x.startswith("sway-ipc")]
            if w and i:
                break
            time.sleep(.1)
        else:
            s.stop()
            raise RuntimeError("sway did not start")
        s.env.update(WAYLAND_DISPLAY=w[0], SWAYSOCK=os.path.join(s.rt, i[0]))
        time.sleep(.5)
        got = {o["name"]: (o["current_mode"]["width"], o["current_mode"]["height"], round(o["scale"], 4)) for o in s.msg("-t", "get_outputs")}
        want = {f"HEADLESS-{i}": o for i, o in enumerate(outputs, 1)}
        if got != want:
            s.stop()
            raise RuntimeError(f"outputs {got}, expected {want}")

    def msg(s, *a):
        return json.loads(subprocess.run(["swaymsg", "-r", *a], env=s.env, capture_output=True, text=True, check=True).stdout)

    def stop(s):
        s.p.terminate()
        s.p.wait(10)
        s.log.close()


def frames(path):
    with open(path) as f:
        return [{k: int(v) for k, v in r.items()} for r in csv.DictReader(f)]


def start(work, sw, opts, out, i, debug=False):
    env = dict(sw.env, WAYLAND_DEBUG="client") if debug else sw.env
    log = open(f"{work}/client{i}.log", "w")
    return subprocess.Popen([f"{work}/fsbench", "--frames", f"{work}/frames{i}.csv", "--output", f"HEADLESS-{out + 1}", *opts], env=env, stdout=log, stderr=log)


def halt(p):
    if p.poll() is None:
        p.terminate()
    if p.wait(10):
        raise RuntimeError(f"fsbench exit {p.returncode}")


def probe(work, sw, opts, out):
    """What is really attached: read the buffer parameters from a one-second protocol trace, outside the measurement."""
    p = start(work, sw, opts, out, "-probe", True)
    time.sleep(1.5)
    halt(p)
    s = read(f"{work}/client-probe.log")
    m = re.search(r"zwp_linux_buffer_params_v1[#@]\d+\.add\(fd \d+, 0, \d+, \d+, (\d+), (\d+)\)", s)
    f = re.search(r"buffer_params_v1[#@]\d+\.create(?:_immed)?\((?:new id wl_buffer[#@]\d+, )?\d+, \d+, (\d+), \d+\)", s)
    if m and f:
        return "dmabuf", int(f[1]).to_bytes(4, "little").decode(), f"0x{int(m[1]) << 32 | int(m[2]):016x}", "accepted"
    return ("wl_shm", "XRGB8888", "linear", "null") if "wl_shm_pool" in s else ("unknown", None, None, None)


def stripes(work, sw, i):
    """Mean step between neighbouring output pixels where the client drew one-pixel black and white stripes. 1 = nothing was resampled."""
    subprocess.run(["grim", "-t", "ppm", "-o", f"HEADLESS-{i}", f"{work}/shot.ppm"], env=sw.env, check=True)
    with open(f"{work}/shot.ppm", "rb") as f:
        assert f.readline() == b"P6\n"
        w, h = map(int, f.readline().split())
        f.readline()
        f.seek(h // 2 * w * 3, 1)
        row = f.read(100 * 3)[::3]
    os.unlink(f"{work}/shot.ppm")
    return (w, h), sum(abs(a - b) for a, b in zip(row, row[1:])) / 255 / (len(row) - 1)


def git_rev():
    r = lambda *a: subprocess.run(["git", "-C", HERE, *a], capture_output=True, text=True).stdout.strip()
    return r("rev-parse", "--short", "HEAD") + ("-dirty" if r("status", "--porcelain", "--", "fsbench.c", "bench.py", "run.sh") else "")


def model():
    return re.search(r"model name\s*: (.*)", read("/proc/cpuinfo"))[1].strip()


def fmt(v, d=2):
    return "null" if v is None else v if isinstance(v, str) else str(v) if isinstance(v, int) else f"{v:.{d}f}"


def measure(work, emit, name, outputs, clients, workload, mode, gpu="amd"):
    draws, composites = GPUS[gpu]
    sw, sam, procs, windows, moves = Sway(work, outputs, composites), Sampler(composites), [], [], []
    try:
        sw.env.update(egl(draws), **({"__NV_PRIME_RENDER_OFFLOAD": "1"} if gpu == "cross" else {}))  # without it NVIDIA's EGL refuses another GPU's compositor
        path, fourcc, modifier, imported = probe(work, sw, *clients[0])
        for i, (opts, out) in enumerate(clients):
            procs.append(start(work, sw, opts, out, i))
        time.sleep(1)
        shm = "--shm" in clients[0][0]
        used = device(procs[0].pid), device(sw.p.pid)
        if used != ("cpu" if shm else draws, composites):
            raise RuntimeError(f"wrong GPU: {used}")
        snap = lambda: (time.monotonic_ns(), cpu_all(), cpu(sw.p.pid), [cpu(p.pid) for p in procs], gpu_ns(sw.p.pid), [gpu_ns(p.pid) for p in procs],
                        cpu_threads(sw.p.pid), cpu_threads(procs[0].pid))
        time.sleep(WARM)
        for _ in range(RUNS):
            a, k = snap(), 0
            while (left := a[0] + SECONDS * 10**9 - time.monotonic_ns()) > 0:
                if workload != "move":
                    time.sleep(left / 1e9)
                    continue
                time.sleep(2)
                k += 1
                t = time.monotonic_ns()
                sw.msg(f'[app_id="fsbench"] move container to output HEADLESS-{len(moves) % 2 == 0 and 2 or 1}')
                moves.append((t, outputs[len(moves) % 2 == 0 and 1 or 0]))
            windows.append((a, snap(), rss(sw.p.pid), [rss(p.pid) for p in procs]))
        contrast = [stripes(work, sw, out + 1) for _, out in clients] if workload in ("scroll", "typing") else []
        for (size, _), (_, out) in zip(contrast, clients):
            assert all(abs(x - y) <= 1 for x, y in zip(size, outputs[out])), (size, outputs[out])  # grim rounds the logical size
        for p in procs:
            halt(p)
        logs = [frames(f"{work}/frames{i}.csv") for i in range(len(clients))]
        head = dict(x.split("=", 1) for x in read(f"{work}/client0.log").splitlines() if re.match(r"(renderer|version)=", x))
    finally:
        for p in procs:
            if p.poll() is None:
                p.kill()
        sam.end.set()
        sw.stop()
    cuts = [m[0] for m in moves] + [float("inf")]
    for run, (a, b, sway_rss, crss) in enumerate(windows, 1):
        secs = (b[0] - a[0]) / 1e9
        mine = [[f for f in l if a[0] <= f["commit"] < b[0]] for l in logs]
        total = sum(map(len, mine))
        rescale = []
        for (t, o), end in zip(moves, cuts[1:]):  # request to first frame presented at the new output's scale
            if a[0] <= t < b[0]:
                hit = [f["present"] for f in logs[0] if t < f["commit"] < end and f["present"] and f["scale120"] == round(o[2] * 120) and f["bw"] == round(o[0])]
                rescale += [(hit[0] - t) / 1e6] if hit else []
        for i, (opts, out) in enumerate(clients):
            shown = sorted((f for f in mine[i] if f["present"]), key=lambda f: f["present"])
            gap = [(y["present"] - x["present"]) / 1e6 for x, y in zip(shown, shown[1:])]
            c2p = [(f["present"] - f["commit"]) / 1e6 for f in shown]
            i2p = [(f["present"] - f["click"]) / 1e6 for f in shown if f["click"]]
            draw = [f["gpu_ns"] / 1e6 for f in mine[i] if f["gpu_ns"] >= 0]
            big = max(shown, key=lambda f: f["bw"] * f["bh"])
            avg = sum(f["bw"] * f["bh"] for f in shown) / len(shown)
            top = lambda x, y: ", ".join(f"{n} {100 * c / secs:.1f}%" for n, c in sorted(((y[t][0], y[t][1] - x.get(t, (0, 0))[1]) for t in y), key=lambda v: -v[1])[:3] if c > 0)
            per = lambda x, y, n: None if x is None or y is None else (y - x) / 1e6 / max(1, n)
            known = (b[2] - a[2]) + sum(y - x for x, y in zip(a[3], b[3]))
            w, h, s = outputs[out]
            first = sorted(f["present"] for f in logs[i] if f["present"])
            cold = [(y - x) / 1e6 for x, y in zip(first, first[1:]) if y < first[0] + 5e9]
            notes = [f"mean buffer {avg / 1e6:.2f} Mpx", f"compositor threads: {top(a[6], b[6])}",
                     f"first 5 s after start, not in the percentiles: p95 {pct(cold, 95):.1f} ms, max {max(cold):.1f} ms"]
            if i == 0:
                notes.append(f"client threads: {top(a[7], b[7])}")
            if len(clients) > 1:
                notes.append(f"window {i + 1} of {len(clients)}, all visible; compositor columns cover both outputs")
            if workload == "move":
                notes.append(f"{len(rescale)} moves between outputs; output columns are for the first output")
            v = dict(run_id=f"r08-{name}{f'-w{i + 1}' if len(clients) > 1 else ''}-{run}", date=time.strftime("%Y-%m-%d"), backend="native Linux client",
                     host_cpu=model(), host_gpu=" + ".join(NAMES[d] for d in dict.fromkeys(x for x in used if x != "cpu")), linux_kernel=platform.release(), revision=REV,
                     compositor="sway 1.12 headless gles2", logical_w=big["lw"], logical_h=big["lh"], buffer_w=big["bw"], buffer_h=big["bh"], output_w=w, output_h=h, hz=60,
                     scale=fmt(s), workload=workload, sample_count=len(gap), p50_ms=pct(gap, 50), p95_ms=pct(gap, 95), p99_ms=pct(gap, 99),
                     dropped_frames=sum(f["discarded"] for f in mine[i]), copy_count=2 if shm else None if gpu == "cross" else 0, cpu_pct=100 * (b[3][i] - a[3][i]) / secs,
                     gpu_pct=sam.mean("busy", a[0], b[0]), notes="; ".join(notes), evidence="locally reproduced", render_mode=mode, buffer_path=path,
                     gpu_driver=head.get("version", "null"), format=fourcc, modifier=modifier, import_result=imported,
                     exporter_device=used[0], compositor_device=used[1], cpu_copies=2 if shm else None if gpu == "cross" else 0,
                     gpu_copies=None if shm or gpu == "cross" else 0, device_migrations=1 if gpu == "cross" else 0,
                     presented_fps=len(gap) / ((shown[-1]["present"] - shown[0]["present"]) / 1e9), missed_intervals=sum(g > MISSED_MS for g in gap),
                     commit_present_p50_ms=pct(c2p, 50), commit_present_p95_ms=pct(c2p, 95), input_samples=len(i2p) if "--input" in opts else None,
                     input_present_p50_ms=pct(i2p, 50), input_present_p95_ms=pct(i2p, 95), input_present_p99_ms=pct(i2p, 99),
                     client_gpu_p50_ms=pct(draw, 50), client_gpu_p95_ms=pct(draw, 95), client_gpu_ms_per_frame=per(a[5][i], b[5][i], len(mine[i])),
                     compositor_gpu_ms_per_frame=per(a[4], b[4], total / len(clients)), compositor_cpu_pct=100 * (b[2] - a[2]) / secs,
                     client_rss_mib=crss[i], compositor_rss_mib=sway_rss, gpu_mhz=sam.mean("mhz", a[0], b[0]), gpu_temp_c=sam.mean("temp", a[0], b[0]),
                     cpu_temp_c=sam.mean("cpu_temp", a[0], b[0]), gpu_power_w=sam.mean("watt", a[0], b[0]), host_other_cpu_pct=100 * (b[1] - a[1] - known) / secs,
                     stripe_contrast=contrast[i][1] if contrast else None, rescale_p50_ms=pct(rescale, 50), rescale_p95_ms=pct(rescale, 95))
            emit(v)


def writer(f):
    w = csv.writer(f, lineterminator="\n")
    w.writerow(BASE + EXTRA)
    def emit(v):
        assert not set(v) - set(BASE + EXTRA), set(v) - set(BASE + EXTRA)
        w.writerow([fmt(v.get(c)) for c in BASE + EXTRA])
        f.flush()
    return emit


def environment():
    print(f"date: {time.strftime('%Y-%m-%d')}\ncpu: {model()}\nkernel: {platform.release()}")
    print("cpu governor / preference:", read("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"), "/", read("/sys/devices/system/cpu/cpu0/cpufreq/energy_performance_preference"))
    print("gpu clock policy:", read(GPU + "/power_dpm_force_performance_level"), "\ngpu dedicated memory MiB:", int(read(GPU + "/mem_info_vram_total", "0")) >> 20)
    print("memory clock states:", read(GPU + "/pp_dpm_mclk", "").replace("\n", "; "))
    for c in sorted(glob.glob("/sys/class/drm/card*-*")):
        if read(c + "/status") == "connected":
            print("connected output:", c.split("-", 1)[1], "preferred mode", read(c + "/modes").split("\n")[0])
    nv = subprocess.run([SMI, "--query-gpu=name,driver_version", "--format=csv,noheader"], capture_output=True, text=True).stdout.strip()
    print("second gpu, no display attached:", nv or "none")
    print("sway:", subprocess.run(["sway", "--version"], capture_output=True, text=True).stdout.strip())
    s, t0, c0 = Sampler(), time.monotonic_ns(), cpu_all()
    time.sleep(30)
    t1 = time.monotonic_ns()
    s.end.set()
    print("30 s without a benchmark: " + ", ".join(f"{k} {fmt(s.mean(k, t0, t1), 1)}" for k in Sampler.KEYS) + f", host cpu {100 * (cpu_all() - c0) / (t1 - t0) * 1e9:.0f}% of one core")


BLOCKED = [  # run_id, backend, scale list, mode, reason. Never fill these with estimates.
    ("physical-4k-tv", "native Linux client, physical 4K TV", SCALES, "exact", "needs a client window and scale changes on the user's own session; operator approval required"),
    ("physical-benq-32", "native Linux client, BenQ 32-inch monitor", SCALES, "exact", "monitor not connected to this host; model, mode and refresh unknown"),
    ("mac-full-desktop", "reference Mac full desktop", (1, 2), None, "no full-desktop capture or HiDPI mode run; reference display is 30 Hz at 1x"),
    ("copy-bridge-scaled", "reference Mac per-window capture", SCALES[1:], None, "R05 presenter maps frames 1:1 at scale 1 only"),
    ("hosted-cpu", "hosted macOS CPU path", (1,), None, "hosted kernel not booted (R01)"),
    ("hosted-gpu", "hosted macOS GPU path", SCALES, None, "hosted kernel not booted (R01); no per-window export upstream (R03)"),
    ("hosted-shared-buffer", "hosted macOS shared buffer", SCALES, None, "no DMA-BUF export upstream (R03)"),
]


def merge(paths):
    emit = writer(sys.stdout)
    for p in paths:
        with open(p) as f:
            for r in csv.DictReader(f):
                emit(r)
    with open(R05) as f:
        for r in csv.DictReader(f):
            mac = r["backend"].startswith("reference Mac")
            emit(dict(r, evidence="locally reproduced (R05)", render_mode="exact", buffer_path="wl_shm", format="XRGB8888", modifier="linear", device_migrations=None,
                      notes=("CONFOUNDER: guest display is 30 Hz; " if mac else "") + "copied from R05, presenter-only copy count; " + r["notes"]))
    for i, backend, scales, mode, why in BLOCKED:
        for s in scales:
            emit(dict(run_id=f"r08-blocked-{i}-{int(s * 100)}", date=time.strftime("%Y-%m-%d"), backend=backend, scale=fmt(s), render_mode=mode, evidence="blocked/unknown", notes=why))


if __name__ == "__main__":
    signal.signal(signal.SIGTERM, lambda *_: sys.exit("terminated"))  # so that the compositor is stopped too
    what, args = sys.argv[1], sys.argv[2:]
    if what == "merge":
        merge(args)
        sys.exit()
    work, names = args[1], args[2:]
    if what == "env":
        environment()
        sys.exit()
    REV = git_rev()
    if what == "smoke":
        WARM, SECONDS, RUNS = 3, 8, 1
        names = names or ["4k-150-scroll", "4k-150-resize", "mixed"]
    emit, failed = writer(sys.stdout), False
    for c in configs():
        if not names or any(n in c[0] for n in names):
            print(time.strftime("%H:%M:%S"), c[0], file=sys.stderr, flush=True)
            try:
                measure(work, emit, *c)
            except (RuntimeError, OSError, subprocess.SubprocessError, ValueError, AssertionError) as e:
                failed = True
                print(f"FAILED {c[0]}: {e!r}", file=sys.stderr, flush=True)
    sys.exit(failed)
