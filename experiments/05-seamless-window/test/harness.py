"""Private headless compositor plus a presenter under test. Nothing here touches the user's own session."""
import csv, json, os, signal, subprocess, threading, time


class Presenter:
    def __init__(s, exe, sock, token, frames=None, opts=(), env=None):
        cmd = [exe, "--socket", sock, "--token", token, *opts] + (["--frames", frames] if frames else [])
        s.p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env=env)
        s.log, s.cv = [], threading.Condition()
        s.raw = open(frames + ".log", "w", buffering=1) if frames else None
        threading.Thread(target=s._read, daemon=True).start()

    def _read(s):
        for line in s.p.stdout:
            if s.raw:
                s.raw.write(line)
            try:
                o = json.loads(line)
            except ValueError:
                o = {"ev": "unparsed", "line": line}
            if o.get("ev") == "note":
                o = {"t_note": o["t"], **o["note"]}
            with s.cv:
                s.log.append(o)
                s.cv.notify_all()
        with s.cv:
            s.log.append({"ev": "eof"})
            s.cv.notify_all()

    def mark(s):
        with s.cv:
            return len(s.log)

    def find(s, since=0, **k):
        with s.cv:
            return [o for o in s.log[since:] if all(o.get(a) == b for a, b in k.items())]

    def wait(s, n=1, since=0, timeout=10, **k):
        end = time.monotonic() + timeout
        with s.cv:
            while True:
                r = [o for o in s.log[since:] if all(o.get(a) == b for a, b in k.items())]
                if len(r) >= n:
                    return r
                if time.monotonic() >= end:
                    raise AssertionError(f"timeout waiting for {n}x {k}; have {len(r)}; tail {s.log[-4:]}")
                s.cv.wait(max(0, end - time.monotonic()))

    def cmd(s, line):
        s.p.stdin.write(line + "\n")
        s.p.stdin.flush()

    def op(s, win, **k):
        s.cmd(f"op {win} {json.dumps(k)}")

    def quit(s):
        if s.p.poll() is None:
            s.cmd("quit")
        rc = s.p.wait(10)
        s.wait(ev="eof")
        return rc


class Sway:
    """wlroots headless output of 3840x2160 at 60 Hz with a virtual seat."""

    def __init__(s, work, vpointer):
        rt, cfg = os.path.join(work, "rt"), os.path.join(work, "sway.conf")
        os.makedirs(rt, 0o700, exist_ok=True)
        for f in os.listdir(rt):  # sockets of an earlier compositor in this work directory
            os.unlink(os.path.join(rt, f))
        with open(cfg, "w") as f:
            f.write("""xwayland disable
output HEADLESS-1 mode --custom 3840x2160@60Hz position 0 0 scale 1
default_floating_border none
default_border none
focus_follows_mouse no
floating_maximum_size -1 x -1
for_window [app_id="dev.darwinbox.bridge"] floating enable
""")
        drop = ("WAYLAND_DISPLAY", "DISPLAY", "SWAYSOCK", "DBUS_SESSION_BUS_ADDRESS")
        s.env = {k: v for k, v in os.environ.items() if k not in drop}
        s.env.update(XDG_RUNTIME_DIR=rt, WLR_BACKENDS="headless", WLR_LIBINPUT_NO_DEVICES="1",
                     WLR_RENDERER=os.environ.get("DBX_RENDERER", "gles2"))
        s.log = open(os.path.join(work, "sway.log"), "w")
        s.p = subprocess.Popen(["sway", "-c", cfg], env=s.env, stdout=s.log, stderr=s.log)
        for _ in range(100):
            f = os.listdir(rt)
            w = [x for x in f if x.startswith("wayland-") and not x.endswith(".lock")]
            i = [x for x in f if x.startswith("sway-ipc")]
            if w and i:
                break
            time.sleep(.1)
        else:
            raise RuntimeError("sway did not start")
        s.env.update(WAYLAND_DISPLAY=w[0], SWAYSOCK=os.path.join(rt, i[0]))
        # Keep one virtual keyboard and pointer connected so that the seat always has both capabilities.
        s.vk = subprocess.Popen(["wtype", "-s", "100000000"], env=s.env)
        s.vp = subprocess.Popen([vpointer], env=s.env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        assert s.vp.stdout.readline() == "ready\n"

    def msg(s, *a):
        return json.loads(subprocess.run(["swaymsg", "-r", *a], env=s.env, capture_output=True, text=True, check=True).stdout)

    def toplevels(s):
        out = {}

        def walk(n):
            if n.get("app_id") == "dev.darwinbox.bridge":
                out[n["name"]] = n
            for c in n.get("nodes", []) + n.get("floating_nodes", []):
                walk(c)
        walk(s.msg("-t", "get_tree"))
        return out

    def do(s, con, c):
        r = s.msg(f"[con_id={con['id']}] {c}")
        assert all(x["success"] for x in r), r

    def ptr(s, line):
        s.vp.stdin.write(line + "\n")
        s.vp.stdin.flush()
        assert s.vp.stdout.readline() == "ok\n"

    def at(s, x, y):
        s.ptr(f"move {int(x)} {int(y)} 3840 2160")

    def type(s, *a):
        subprocess.run(["wtype", *a], env=s.env, check=True)

    def stop(s):
        for k in (s.vk, s.vp, s.p):
            k.terminate()
            k.wait(10)
        s.log.close()


class Tunnel:
    """`rex forward new` in the foreground, or nothing when cmd is empty."""

    def __init__(s, cmd, sock):
        s.cmd, s.sock, s.p = cmd, sock, None
        s.start()

    def start(s):
        if not s.cmd:
            return
        s.p = subprocess.Popen(["bash", "-c", "exec " + s.cmd], start_new_session=True)
        for _ in range(150):
            if os.path.exists(s.sock):
                return
            time.sleep(.1)
        raise RuntimeError("tunnel did not come up")

    def stop(s):
        if s.p:
            os.killpg(s.p.pid, signal.SIGINT)
            s.p.wait(15)
            s.p = None


def frames(path):
    """Rows of the presenter's CSV. Window IDs become integers."""
    with open(path) as f:
        return [{k: int(v, 16 if k == "win" else 10) for k, v in r.items()} for r in csv.DictReader(f)]


def pct(v, q):
    v = sorted(v)
    return v[min(len(v) - 1, int(q / 100 * len(v)))] if v else None
