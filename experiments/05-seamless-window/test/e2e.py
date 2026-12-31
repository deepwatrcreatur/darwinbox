#!/usr/bin/env python3
"""Behaviour tests. The same steps run against the synthetic producer and the reference Mac."""
import argparse, os, struct, subprocess, sys, time
import dbx1 as P
from harness import Presenter, Sway, Tunnel, frames, pct

ap = argparse.ArgumentParser()
for o in ("--presenter", "--vpointer", "--socket", "--token", "--work"):
    ap.add_argument(o, required=True)
ap.add_argument("--mac", action="store_true")
ap.add_argument("--tunnel", default="")
a = ap.parse_args()
A, B = "Darwinbox fixture A", "Darwinbox fixture B"
CSV = a.work + "/frames.csv"
ALL = ("--input", "--clipboard", "--test-ops", "--scan", "--retries", "12")
results, occ, vis, lat = [], [], [], []
p = None        # the presenter under test
ident = {}      # title -> opaque ID in the current session
first_a = None  # window A's ID in the first session
sheet_at = None


def ok(name, cond, detail=""):
    results.append(bool(cond))
    print(f"{'PASS' if cond else 'FAIL'}  {name}{f'  {detail}' if detail != '' else ''}", flush=True)


def say(kind, name, what):
    print(f"{kind}  {name}: {what}", flush=True)


def new_ids(since=0):
    global ident
    ident = {o["title"]: o["win"] for o in p.wait(2, since, 20, ev="add")}
    p.wait(2, since, 20, ev="mapped")


def settle():
    """Two windows side by side, so that both keep getting frame callbacks."""
    for _ in range(50):
        t = sw.toplevels()
        if len(t) == 2:
            break
        time.sleep(.1)
    sw.do(t[A], "move absolute position 100 100")
    sw.do(t[B], "move absolute position 2000 100")
    time.sleep(.5)


def rect(title):
    return sw.toplevels()[title]["rect"]


def con(title, command):
    sw.do(sw.toplevels()[title], command)


def state(win):
    m = p.mark()
    p.op(win, op="state")
    return p.wait(ev="state", win=win, since=m)[0]


def auth():
    bad = a.work + "/bad"
    with open(os.open(bad, os.O_CREAT | os.O_WRONLY, 0o600), "wb") as f:
        f.write(bytes(32))
    q = Presenter(a.presenter, a.socket, bad, env=sw.env)
    rc = q.p.wait(15)
    ok("wrong token is rejected and nothing is mapped",
       rc == 4 and q.find(ev="rejected") and not q.find(ev="add") and not sw.toplevels())
    os.chmod(bad, 0o644)
    r = subprocess.run([a.presenter, "--socket", a.socket, "--token", bad], env=sw.env, capture_output=True)
    ok("token file readable by others is refused", r.returncode == 1)
    time.sleep(1.2)
    with open(a.token, "rb") as f:
        s, caps = P.connect(a.socket, f.read(), P.CAPTURE)
    win, notes, end = None, [], time.time() + 15
    while time.time() < end and not any(b"Refused" in n for n in notes):
        t, w, b = P.recv(s)
        if t == P.WINDOW_ADD and not win:
            win = w
            P.send(s, P.KEY, w, struct.pack("<III", 30, 1, 0) + b"a")
        if t == P.NOTE:
            notes.append(b)
    s.close()
    ok("producer refuses input that was not granted",
       caps == P.CAPTURE and any(b"inputRefused" in n for n in notes) and not any(b'"recv"' in n for n in notes))
    time.sleep(.5)


def two_windows():
    global p, first_a
    p = Presenter(a.presenter, a.socket, a.token, CSV, ALL, sw.env)
    new_ids()
    first_a = int(ident[A], 16)
    settle()
    t = sw.toplevels()
    ok("two independent xdg_toplevels with the guest titles", set(t) == {A, B} and t[A]["id"] != t[B]["id"],
       {k: (v["rect"]["width"], v["rect"]["height"]) for k, v in t.items()})
    ok("two distinct opaque IDs", len(set(ident.values())) == 2)


def occlusion():
    """R04 falsification test: cover A with patterned B on the guest while the host shows both."""
    if not a.mac:
        return say("INFO", "occlusion", "not applicable to the synthetic producer")
    w = ident[A]
    time.sleep(1)
    for name, op, done, seconds in (("uncovered", None, None, 5), ("covered", "cover", "covered", 10),
                                    ("uncovered again", "uncover", "uncovered", 5)):
        if op:
            m = p.mark()
            p.op(w, op=op)
            e = p.wait(ev=done, since=m)[0]
            say("INFO", f"occlusion/{name}", {k: e[k] for k in ("contains", "intersects") if k in e})
            time.sleep(.5)
        s0, t0 = state(w), P.now()
        time.sleep(seconds)
        m = p.mark()
        p.op(w, op="composite")
        c = p.wait(ev="composite", since=m)[0]
        bp, ap_ = 100 * c["bColoured"] / c["pixels"], 100 * c["aColoured"] / c["pixels"]
        ok(f"occlusion/{name}: guest desktop control", bp > 90 and ap_ == 0 if op == "cover" else bp == 0 and ap_ > 80,
           f"A's desktop area shows {bp:.1f}% B colours and {ap_:.1f}% A background")
        occ.append((name, s0, state(w), t0, P.now()))


def resize():
    w = ident[A]
    before = rect(B)

    def to(x, y):
        m = p.mark()
        con(A, f"resize set {x} px {y} px")
        p.wait(ev="resizeShown", win=w, since=m)
        time.sleep(1)  # sway may send width and height as two configures
        return p.find(m, ev="resizeShown", win=w)[-1]

    for x, y in ((1000, 760), (900, 700)):
        r = to(x, y)
        q = rect(A)
        ok(f"host resize to {x}x{y} reaches the guest and comes back",
           (r["w"], r["h"]) == (x, y) == (q["width"], q["height"]), f"{r['ms']} ms")
    q = rect(B)
    ok("the other window keeps its size", (q["width"], q["height"]) == (before["width"], before["height"]))
    r = to(300, 200)
    ok("guest minimum size wins", r["w"] >= 640 and r["h"] >= 400, (r["w"], r["h"]))
    to(1000, 760)
    m = p.mark()
    p.op(ident[B], op="resize", w=940, h=700)
    time.sleep(2)
    q = rect(B)
    ok("a resize by the guest itself is followed, not fought", (q["width"], q["height"]) == (940, 700) and not p.find(m, ev="resizeSent"),
       (q["width"], q["height"]))
    n, m = len(p.find(ev="resizeSent")), p.mark()
    for i in range(20):
        con(A, f"resize set {1010 + i * 10} px 760 px")
    time.sleep(2)
    n = len(p.find(ev="resizeSent")) - n
    last = p.find(m, ev="resizeShown")[-1]["w"]
    # Sway can lose the last scripted size: it adopts the client's previous size instead of sending its own (seen with
    # WAYLAND_DEBUG). What the bridge owes is that guest and host agree on whatever was configured last.
    ok("after a burst of 20 resizes guest and host agree", last == rect(A)["width"] >= 1180 and n <= 20, f"{n} requests, last {last}, asked 1200")
    to(1000, 760)


def keys():
    for title, text in ((A, "hi"), (B, "Z")):
        m = p.mark()
        con(title, "focus")
        if title == B or not p.find(ev="focus", win=ident[A], on=1):
            p.wait(ev="focus", win=ident[title], on=1, since=m)
        time.sleep(.3)
        m = p.mark()
        sw.type(text)
        p.wait(len(text), m, ev="recv", kind="keyDown")
        time.sleep(.3)
        r = p.find(m, ev="recv", kind="keyDown")
        ok(f"keys reach only {title}", [x["text"] for x in r] == list(text) and {x["win"] for x in r} == {ident[title]})
    if a.mac:
        f = [o for o in p.find(ev="focus") if "isKey" in o]
        say("INFO", "guest activation", f"{len(f)} requests, isKey={[o['isKey'] for o in f]}, appActive={[o['appActive'] for o in f]}")


def pointer():
    for title in (A, B):
        r = rect(title)
        for fx, fy in ((.5, .5), (.1, .2), (.9, .7)):
            x, y = int(r["width"] * fx), int(r["height"] * fy)
            sw.at(r["x"] + x, r["y"] + y)
            m = p.mark()
            sw.ptr("down")
            sw.ptr("up")
            d = p.wait(ev="recv", kind="mouseDown", since=m)[0]
            p.wait(ev="recv", kind="mouseUp", since=m)
            ok(f"click lands on {title} at ({x},{y})",
               d["win"] == ident[title] and abs(d["x"] - x) <= 1.5 and abs(d["y"] - y) <= 1.5, (d["x"], d["y"]))
    m = p.mark()
    sw.ptr("down")
    sw.at(r["x"] + 300, r["y"] + 200)
    sw.ptr("up")
    ok("drag", p.wait(ev="recv", kind="mouseDragged", since=m))
    m = p.mark()
    sw.ptr("scroll 15")
    ok("scroll", p.wait(ev="recv", kind="scroll", since=m)[0]["dy"] != 0, p.find(m, kind="scroll", ev="recv")[0]["dy"])


def latency():
    """Input to changed picture, on one clock: the fixture draws the number of inputs it has received."""
    w, r = ident[A], rect(A)
    sw.at(r["x"] + 300, r["y"] + 200)
    for i in range(100):
        m = p.mark()
        sw.ptr("down" if i % 2 == 0 else "up")
        s = p.wait(ev="sent", win=w, since=m)[0]
        n = p.wait(ev="recv", win=w, since=m)[0]
        lat.append((n["seq"], s["t"], n["t_note"]))
        time.sleep(.043)


def clipboard():
    con(A, "focus")
    time.sleep(.3)
    subprocess.run(["wl-copy", "host to guest ✓"], env=sw.env, check=True, timeout=5)
    time.sleep(.3)
    ok("focus alone sends no clipboard", not p.find(ev="clipboardSent"))
    m = p.mark()
    sw.type("-M", "ctrl", "v", "-m", "ctrl")
    ok("Ctrl+V sends host text", p.wait(ev="pasted", since=m)[0]["text"] == "host to guest ✓")
    m = p.mark()
    p.op(ident[A], op="copy", text="guest to host ✓")
    p.wait(ev="clipboardOffered", since=m)
    time.sleep(.3)
    r = subprocess.run(["wl-paste", "-n"], env=sw.env, capture_output=True, text=True, timeout=5)
    ok("guest text reaches the host", r.stdout == "guest to host ✓")
    p.cmd("clipboard off")
    time.sleep(.2)
    left = subprocess.run(["wl-paste", "-n"], env=sw.env, capture_output=True, text=True, timeout=5).stdout
    ok("revoking consent withdraws the guest text", "guest to host" not in left)
    m = p.mark()
    p.op(ident[A], op="copy", text="after revocation")
    p.wait(ev="clipboardIgnored", since=m)
    sw.type("-M", "ctrl", "v", "-m", "ctrl")
    time.sleep(.5)
    ok("revoked consent stops both directions", not p.find(m, ev="pasted") and not p.find(m, ev="clipboardSent"))


def identity():
    w = ident[A]
    p.op(w, op="title", text="Renamed ✓")
    p.wait(ev="title", win=w)
    time.sleep(.3)
    ok("title change keeps the window", set(sw.toplevels()) == {"Renamed ✓", B})
    p.op(w, op="title", text=A)
    time.sleep(.5)
    for off, on in (("minimize", "restore"), ("hide", "unhide")) if a.mac else (("hide", "unhide"),):
        m = p.mark()
        p.op(w, op=off)
        time.sleep(2)
        s, t0, gone = state(w) if a.mac else {}, P.now(), A not in sw.toplevels()
        time.sleep(2)
        t1 = P.now()
        p.op(w, op=on)
        time.sleep(2)
        t2 = P.now()
        time.sleep(1)
        vis.append((off, t0, t1, t2, P.now()))
        ok(f"{off} removes the toplevel and {on} brings it back with the same ID", gone and A in sw.toplevels()
           and not p.find(m, ev="add") and not p.find(m, ev="remove"), {k: s.get(k) for k in ("visible", "mini", "hidden")})
    settle()


def transients():
    global sheet_at
    if not a.mac:
        return
    w, m = ident[A], p.mark()
    p.op(w, op="sheet")
    time.sleep(2)
    sheet_at = (P.now() - 10**9, P.now())
    strip = lambda l: [{k: v for k, v in o.items() if k in ("layer", "w", "h", "title")} for o in l]
    say("DATA", "sheet", {"extra toplevels": strip(p.find(m, ev="add")), "reported": strip(p.find(m, ev="unsupportedTransient"))})
    p.op(w, op="endsheet")
    time.sleep(1)
    ok("dismissed sheet leaves no toplevel", set(sw.toplevels()) == {A, B})
    m = p.mark()
    p.op(w, op="menu")
    time.sleep(2.5)
    r = p.find(m, ev="unsupportedTransient")
    say("DATA", "context menu", strip(r))
    ok("context menu is reported, not mapped", r and not p.find(m, ev="add"))


def backpressure():
    m = p.mark()
    d0 = sum(x["dropped"] for x in p.wait(ev="stats", since=m)[-1]["windows"])
    p.cmd("stall 3000")
    time.sleep(5)
    s = p.find(ev="stats")
    d = sum(x["dropped"] for x in s[-1]["windows"]) - d0
    q = max(x["maxPending"] for o in s for x in o["windows"])
    f = max(x["inflight"] for o in s for x in o["windows"])
    ok("stalled client: at most 2 queued and 2 in flight, oldest dropped", q <= 2 and f <= 2 and d > 100,
       f"dropped {d}, max queue {q}, max in flight {f}")


def host_occlusion():
    sw.msg("workspace 2")
    time.sleep(3)
    n = [x["inflight"] for x in p.find(ev="stats")[-1]["windows"] if x["win"] in ident.values()]
    sw.msg("workspace 1")
    time.sleep(1)
    ok("windows hidden on the host stop the transfer", all(x == 2 for x in n), f"in flight {n}")


def recovery():
    r = rect(A)
    sw.at(r["x"] + 200, r["y"] + 200)
    fds, old = len(os.listdir(f"/proc/{p.p.pid}/fd")), set(ident.values())
    sw.ptr("down")
    time.sleep(.3)
    m = p.mark()
    p.cmd("drop")
    d = p.wait(ev="disconnected", since=m)[0]
    sw.ptr("up")
    ok("disconnect removes both toplevels", d["destroyed"] == 2)
    new_ids(m)
    c = p.wait(ev="connected", since=m)[0]
    ok("reconnect creates new IDs", not old & set(ident.values()), f"connected after {(c['t'] - d['t']) / 1e6:.0f} ms")
    settle()
    time.sleep(1)
    n = len(os.listdir(f"/proc/{p.p.pid}/fd"))
    ok("no descriptor leak after reconnect", n <= fds, (fds, n))


def tunnel_loss():
    if not a.tunnel:
        return
    m = p.mark()
    tun.stop()
    d = p.wait(ev="disconnected", since=m, timeout=15)[0]
    time.sleep(.3)
    ok("tunnel loss removes both toplevels", d["destroyed"] == 2 and not sw.toplevels(), d["why"])
    tun.start()
    new_ids(m)
    ok("session recovers with a new tunnel", True)
    settle()


def close():
    w = ident[A]
    p.op(w, op="veto", on=True)
    time.sleep(.3)
    m = p.mark()
    con(A, "kill")
    v = p.wait(ev="close", since=m)[0]["vetoed"]
    time.sleep(1)
    ok("guest can veto a close", v and A in sw.toplevels())
    p.op(w, op="veto", on=False)
    time.sleep(.3)
    m = p.mark()
    con(A, "kill")
    time.sleep(1.5)
    how = "destroyed" if p.find(m, ev="remove", win=w) else "off screen, still retained by the app" if p.find(m, ev="visibility", win=w, on=0) else "?"
    ok("accepted close removes only that window", set(sw.toplevels()) == {B}, how)


def finish():
    rc = p.quit()
    e = p.find(ev="exit")[0]
    ok("clean exit, no toplevel left", rc == 0 and not sw.toplevels(), {k: e[k] for k in ("commits", "replaced", "nobuf", "maxrss_mb")})
    f = frames(CSV)
    by = {}
    for r in f:
        by.setdefault(r["win"], []).append(r)
    stale = 0
    for v in by.values():
        c = [r["counter"] for r in sorted(v, key=lambda r: r["frame"]) if r["strip"]]
        stale += sum(y < x for x, y in zip(c, c[1:]))
    ok("no stale frame replay", stale == 0, f"{len(f)} frames, {sum(r['strip'] for r in f)} decoded")
    mine = [r for r in f if r["win"] == first_a]

    def between(t0, t1):
        return [r for r in mine if t0 <= r["done"] <= t1]

    for name, s0, s1, t0, t1 in occ:
        r = between(t0, t1)
        c = {x["counter"] for x in r if x["strip"]}
        b, n, u = sum(x["bcolor"] for x in r), sum(x["nonuniform"] for x in r), sum(not x["strip"] for x in r)
        say("DATA", f"occlusion/{name}", f"guest visible={s1['visible']}, fixture counter +{s1['counter'] - s0['counter']}, displayLink "
            f"+{s1['linkTicks'] - s0['linkTicks']}, frames {len(r)}, distinct counters {len(c)}, undecoded {u}, B-coloured pixels {b}, non-A pixels {n}")
        ok(f"occlusion/{name}: A keeps updating with no foreign pixel", len(c) >= 10 and not (b or n or u))
    if occ:
        ctl = max(r["bcolor"] for r in f if r["win"] != first_a)
        ok("detector control: B's own frames contain B colours", ctl > 100000, f"{ctl} pixels")
    for off, t0, t1, t2, t3 in vis:
        say("DATA", off, f"frames in 2 s while off {len(between(t0, t1))}, in 1 s after return {len(between(t2, t3))}")
    if sheet_at:
        r = between(*sheet_at)
        say("DATA", "sheet on parent", f"frames {len(r)}, sizes {sorted({(x['w'], x['h']) for x in r})}, non-A pixels in last {r[-1]['nonuniform'] if r else None}")
    rt = [(n - s) / 1e6 for _, s, n in lat]
    seen = sorted((r for r in mine if r["strip"] and r["present"]), key=lambda r: r["present"])
    pic = []
    for q, s, _ in lat:
        r = next((r for r in seen if r["seq"] >= q), None)
        if r:
            pic.append((r["present"] - s) / 1e6)
    for name, v in (("input to guest receipt note", rt), ("input to presented picture", pic)):
        if v:
            say("DATA", f"{name}, n={len(v)}", f"p50 {pct(v, 50):.1f}, p95 {pct(v, 95):.1f}, p99 {pct(v, 99):.1f} ms")


tun = Tunnel(a.tunnel, a.socket)
sw = Sway(a.work, a.vpointer)
try:
    for step in (auth, two_windows, occlusion, resize, keys, pointer, latency, clipboard, identity, transients,
                 backpressure, host_occlusion, recovery, tunnel_loss, close, finish):
        try:
            step()
        except Exception as e:
            ok(step.__name__, False, f"{type(e).__name__}: {str(e)[:700]}")
finally:
    if p and p.p.poll() is None:
        p.p.kill()
    sw.stop()
    tun.stop()
bad = results.count(False)
print(f"RESULT  {len(results) - bad} passed, {bad} failed")
sys.exit(bad > 0)
