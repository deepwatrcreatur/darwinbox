#!/usr/bin/env python3
"""An authenticated but malformed producer. The presenter must hang up cleanly every time: no crash, no window left."""
import argparse, os, random, socket, struct, sys, threading
import dbx1 as P
from harness import Presenter, Sway

ap = argparse.ArgumentParser()
for o in ("--presenter", "--vpointer", "--work"):
    ap.add_argument(o, required=True)
a = ap.parse_args()
token = os.urandom(32)
with open(os.open(a.work + "/htoken", os.O_CREAT | os.O_WRONLY, 0o600), "wb") as f:
    f.write(token)


def add(i=1, title=b"x", w=640, h=480):
    return P.HDR.pack(P.MAGIC, P.WINDOW_ADD, 0, i, 8 + len(title), 0) + struct.pack("<II", w, h) + title


def frame(w, h, stride, n=None, i=1):
    n = 56 + stride * h if n is None else n
    return P.HDR.pack(P.MAGIC, P.FRAME, 0, i, n & 0xFFFFFFFF, 0) + struct.pack("<QQQQIIIIII", 1, 0, 0, 0, w, h, stride, 0, 0, 0)


def raw(t, body=b"", i=1, n=None):
    return P.HDR.pack(P.MAGIC, t, 0, i, len(body) if n is None else n, 0) + body


R = random.Random(5)
good = add() + frame(16, 16, 64) + bytes(1024)
cases = {
    "bad magic": b"\0" * 24, "unknown type": raw(99), "oversized control": raw(P.NOTE, n=1 << 31), "duplicate window": add() + add(),
    "window id 0": add(0), "17 windows": b"".join(add(i) for i in range(1, 18)), "short window add": raw(P.WINDOW_ADD, b"abc"),
    "zero size frame": add() + frame(0, 0, 0), "huge frame": add() + frame(1 << 16, 1 << 16, 1 << 18), "stride too small": add() + frame(64, 64, 64),
    "stride overflow": add() + frame(8192, 8192, 0xFFFFFFFC), "length mismatch": add() + frame(16, 16, 64, 57), "unaligned stride": add() + frame(16, 16, 65),
    "frame for unknown window": frame(16, 16, 64, i=7) + bytes(1024), "invalid utf-8 titles": b"".join(add(i, t) for i, t in enumerate((b"\xff\xfe", b"\xed\xa0\x80", b"\xf0\x80", b"a\0b\nc", b"\xc3" * 1025), 1)),
    "removed during frame": add() + frame(16, 16, 64) + bytes(100), "six unacknowledged frames": good + (frame(16, 16, 64) + bytes(1024)) * 5,
    "size changes every frame": add() + b"".join(frame(w, 16, w * 4) + bytes(w * 64) for w in (16, 900, 17)),
    "hide, frame, show, remove": good + raw(P.VISIBILITY, struct.pack("<I", 0)) + frame(16, 16, 64) + bytes(1024) + raw(P.VISIBILITY, struct.pack("<I", 1)) + raw(P.WINDOW_REMOVE, struct.pack("<I", 1)),
    "bad pong": raw(P.PONG, b"1"), "bad visibility": add() + raw(P.VISIBILITY, b""), "clipboard without consent": good + raw(P.CLIPBOARD, b"x"),
}
cases.update({f"random {i}": good + bytes(R.randrange(256) for _ in range(R.randrange(1, 4000))) for i in range(10)})
cases.update({f"mutated {i}": bytes(b if R.random() > .02 else R.randrange(256) for b in good * 2) for i in range(20)})

sw, bad = Sway(a.work, a.vpointer), 0
try:
    for n, (name, data) in enumerate(cases.items()):
        path = f"{a.work}/h{n}.sock"
        l = socket.socket(socket.AF_UNIX); l.bind(path); l.listen(1)

        def serve():
            c, _ = l.accept()
            try:
                assert P.server_auth(c, token, 15) is not None
                c.sendall(data); c.settimeout(.4)
                while c.recv(65536): pass
            except OSError: pass
            c.close(); l.close()
        t = threading.Thread(target=serve); t.start()
        q = Presenter(a.presenter, path, a.work + "/htoken", opts=("--input", "--scan"), env=sw.env)
        rc = q.p.wait(20); t.join(); q.wait(ev="eof")
        fine = rc == 4 and q.find(ev="disconnected") and not q.find(ev="waylandError") and not sw.toplevels()
        bad += not fine
        if not fine or not name.startswith(("random", "mutated")):
            print(f"{'PASS' if fine else 'FAIL'}  {name}: {[o['why'] for o in q.find(ev='disconnected')]}{'' if fine else f' rc={rc} {q.log[-3:]}'}")
finally:
    sw.stop()
print(f"RESULT  {len(cases) - bad} passed, {bad} failed")
sys.exit(bad > 0)
