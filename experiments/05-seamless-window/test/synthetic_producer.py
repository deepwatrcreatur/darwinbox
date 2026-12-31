#!/usr/bin/env python3
"""Linux stand-in for the Mac producer: same protocol, generated pictures. Proves nothing about macOS."""
import argparse, collections, json, os, random, socket, struct, sys, threading, time
import dbx1 as P

ap = argparse.ArgumentParser()
ap.add_argument("--dir", required=True)
ap.add_argument("--size", default="800x560")
a = ap.parse_args()
W0, H0 = map(int, a.size.split("x"))
with open(a.dir + "/token", "rb") as f:
    token = f.read()
os.unlink(a.dir + "/token")


class Win:
    def __init__(s, title, b):
        s.id = random.getrandbits(63) | 1
        s.title, s.b, s.counter, s.seq, s.veto, s.gen = title, b, 0, 0, False, 0
        s.size(W0, H0)
        s.reset()

    def reset(s):
        s.q = collections.deque()
        s.inflight = s.dropped = s.captured = s.maxp = 0
        s.nid = 1

    def size(s, w, h):
        s.w, s.h = max(w, 640), max(h, 428)
        row = (b"\xff\x00\xff\xff" * 40 + b"\x00\xff\x00\xff" * 40) * (s.w // 80 + 1) if s.b else b"\x70\x40\x20\xff" * s.w
        s.pic = bytearray(row[:s.w * 4] * s.h)

    def render(s):
        """Same strip as the Mac fixture: 8 sync, 32 counter, 16 input and 8 checksum bits."""
        s.counter += 1
        c, q = s.counter, s.seq
        total = (c ^ c >> 8 ^ c >> 16 ^ c >> 24 ^ q ^ q >> 8 ^ 0x5A) & 0xFF
        bits = 0xA5 << 56 | c << 24 | q << 8 | total
        strip = b"".join((b"\xff\xff\xff\xff" if bits >> (63 - i) & 1 else b"\0\0\0\xff") * 8 for i in range(64))
        for y in range(s.h - 40, s.h - 32):
            o = (y * s.w + 64) * 4
            s.pic[o:o + len(strip)] = strip
        return bytes(s.pic)


wins = [Win("Darwinbox fixture A", False), Win("Darwinbox fixture B", True)]
cv = threading.Condition()  # guards everything above and below
ctrl = collections.deque()
conn = None


def say(*x):
    print(*x, file=sys.stderr, flush=True)


def push(t, w=0, b=b""):
    with cv:
        ctrl.append((t, w, b))
        cv.notify_all()


def note(**k):
    push(P.NOTE, 0, json.dumps(k).encode())


def tick(w):
    f = (w.nid, P.now(), w.w, w.h, w.gen, w.render())
    w.nid += 1
    w.captured += 1
    w.q.append(f)
    if len(w.q) > 2:  # drop oldest
        w.q.popleft()
        w.dropped += 1
    w.maxp = max(w.maxp, len(w.q))
    cv.notify_all()


def ticker():
    n, t = 0, time.monotonic()
    while True:
        t = max(t + 1 / 60, time.monotonic() - .1)
        time.sleep(max(0, t - time.monotonic()))
        n += 1
        with cv:
            if conn:
                for w in wins:
                    tick(w)
        if conn and n % 60 == 0:
            note(ev="stats", cpu_s=time.process_time(), t=P.now(), windows=[
                dict(win=f"{w.id:x}", captured=w.captured, dropped=w.dropped, pending=len(w.q), maxPending=w.maxp, inflight=w.inflight)
                for w in wins])


def writer(s):
    turn = 0
    try:
        while conn is s:
            with cv:
                while conn is s and not ctrl and not any(w.q and w.inflight < 2 for w in wins):
                    cv.wait(.5)
                messages, frame = list(ctrl), None
                ctrl.clear()
                for i in range(len(wins)):
                    w = wins[(turn + i) % len(wins)]
                    if w.q and w.inflight < 2:
                        frame = (w, w.q.popleft(), w.dropped, w.captured)
                        w.inflight += 1
                        turn += i + 1
                        break
            for t, i, b in messages:
                P.send(s, t, i, b)
            if frame:
                w, (i, t, fw, fh, g, px), dropped, captured = frame
                s.sendall(P.HDR.pack(P.MAGIC, P.FRAME, 0, w.id, 56 + len(px), 0)
                          + struct.pack("<QQQQIIIIII", i, t, t, P.now(), fw, fh, fw * 4, g, dropped, captured))
                s.sendall(px)
    except OSError:
        pass


def session(s, caps):
    global conn, wins
    held = {}

    def got(w, kind, **k):
        with cv:
            w.seq = (w.seq + 1) & 0xFFFF
            tick(w)
        note(ev="recv", kind=kind, win=f"{w.id:x}", seq=w.seq, **k)

    with cv:
        ctrl.clear()
        for w in wins:
            w.reset()
            w.id = random.getrandbits(63) | 1
            ctrl.append((P.WINDOW_ADD, w.id, struct.pack("<II", w.w, w.h) + w.title.encode()))
        conn = s
    threading.Thread(target=writer, args=(s,), daemon=True).start()
    try:
        while True:
            t, i, b = P.recv(s)
            if t == P.PING:
                push(P.PONG, 0, b + struct.pack("<Q", P.now()))
                continue
            w = next((w for w in wins if w.id == i), None)
            if not w:
                continue
            if t in (P.RESIZE, P.FOCUS, P.KEY, P.POINTER, P.CLOSE) and not caps & P.INPUT:
                note(ev="inputRefused")
                continue
            if t == P.FRAME_ACK:
                with cv:
                    w.inflight -= 1
                    cv.notify_all()
            elif t == P.RESIZE:
                x, y, g = struct.unpack("<III", b)
                with cv:
                    w.q.clear()
                    w.size(x, y)
                    w.gen = g
                    tick(w)
            elif t == P.FOCUS and not struct.unpack("<I", b)[0]:
                held.clear()
            elif t == P.KEY:
                code, down, _ = struct.unpack_from("<III", b)
                held[code] = 1
                if not down:
                    held.pop(code)
                got(w, "keyDown" if down else "keyUp", text=b[12:].decode())
            elif t == P.POINTER:
                k, x, y, v = struct.unpack("<Iiii", b)
                if k == 1:
                    held["b"] = 1
                    if not v:
                        held.pop("b")
                if k == 1 or (k == 0 and "b" in held):
                    got(w, "mouseDragged" if k == 0 else "mouseDown" if v else "mouseUp", x=x / 256, y=y / 256)
                if k == 2:
                    got(w, "scroll", dy=v / 256)
            elif t == P.CLOSE:
                note(ev="close", win=f"{i:x}", vetoed=w.veto)
                if not w.veto:
                    with cv:
                        wins = [x for x in wins if x is not w]
                    push(P.WINDOW_REMOVE, i, struct.pack("<I", 1))
            elif t == P.CLIPBOARD:
                if caps & P.CLIP:
                    note(ev="pasted", win=f"{i:x}", text=b.decode())
                else:
                    note(ev="clipboardRefused")
            elif t == P.TEST_OP and caps & P.TEST:
                o = json.loads(b)
                if o["op"] == "veto":
                    w.veto = o["on"]
                if o["op"] in ("hide", "unhide"):
                    push(P.VISIBILITY, i, struct.pack("<I", o["op"] == "unhide"))
                if o["op"] == "resize":
                    with cv:
                        w.q.clear()
                        w.size(o["w"], o["h"])
                        tick(w)
                if o["op"] == "title":
                    push(P.TITLE, i, o["text"].encode())
                if o["op"] == "copy" and caps & P.CLIP:
                    push(P.CLIPBOARD, i, o["text"].encode())
    except (EOFError, OSError):
        pass
    if held:
        say(f"released {len(held)} held inputs")
    with cv:
        conn = None
        cv.notify_all()
    s.close()
    say("session closed")


os.umask(0o077)
listener = socket.socket(socket.AF_UNIX)
listener.bind(a.dir + "/producer.sock")
listener.listen(1)
threading.Thread(target=ticker, daemon=True).start()
say("ready")
while True:
    c, _ = listener.accept()
    caps = None
    try:
        caps = P.server_auth(c, token, 15)
    except (EOFError, OSError):
        pass
    if caps is None:
        say("rejected: authentication failed")
        c.close()
        time.sleep(1)
        continue
    say(f"session granted={caps}")
    session(c, caps)
