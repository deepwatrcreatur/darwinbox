"""Second, independent implementation of the wire protocol in ../README.md, for tests."""
import hashlib, hmac, os, socket, struct, time

(HELLO, AUTH, WELCOME, WINDOW_ADD, WINDOW_REMOVE, TITLE, FRAME, FRAME_ACK, RESIZE, FOCUS, KEY, POINTER,
 CLOSE, CLIPBOARD, PING, PONG, NOTE, TEST_OP, VISIBILITY) = range(1, 20)
CAPTURE, INPUT, CLIP, TEST = 1, 2, 4, 8
MAGIC = 0x31584244
HDR = struct.Struct("<IHHQII")


def read_full(s, n):
    b = bytearray(n)
    v = memoryview(b)
    o = 0
    while o < n:
        r = s.recv_into(v[o:])
        if r == 0:
            raise EOFError
        o += r
    return bytes(b)


def send(s, t, win=0, body=b""):
    s.sendall(HDR.pack(MAGIC, t, 0, win, len(body), 0) + body)


def recv(s):
    magic, t, _, win, n, _ = HDR.unpack(read_full(s, HDR.size))
    if magic != MAGIC:
        raise EOFError
    return t, win, read_full(s, n) if n else b""


def proof(token, label, ver, offered, requested, sn, cn):
    return hmac.new(token, label + struct.pack("<III", ver, offered, requested) + sn + cn, hashlib.sha256).digest()


def server_auth(s, token, offered):
    s.settimeout(5)
    sn = os.urandom(32)
    send(s, HELLO, 0, struct.pack("<II", 1, offered) + sn)
    magic, t, _, _, n, _ = HDR.unpack(read_full(s, HDR.size))
    if (magic, t, n) != (MAGIC, AUTH, 68):
        return None
    b = read_full(s, 68)
    req = struct.unpack_from("<I", b)[0]
    cn = b[4:36]
    if not hmac.compare_digest(b[36:], proof(token, b"dbx1-client", 1, offered, req, sn, cn)):
        return None
    send(s, WELCOME, 0, struct.pack("<I", offered & req) + proof(token, b"dbx1-server", 1, offered, req, sn, cn))
    s.settimeout(None)
    return offered & req


def connect(path, token, want):
    """Raw client. Raises EOFError if the server hangs up."""
    s = socket.socket(socket.AF_UNIX)
    s.settimeout(8)
    s.connect(path)
    _, _, b = recv(s)
    ver, offered = struct.unpack_from("<II", b)
    sn = b[8:]
    cn = os.urandom(32)
    send(s, AUTH, 0, struct.pack("<I", want) + cn + proof(token, b"dbx1-client", ver, offered, want, sn, cn))
    _, _, b = recv(s)
    if not hmac.compare_digest(b[4:], proof(token, b"dbx1-server", ver, offered, want, sn, cn)):
        raise ValueError("server proof")
    return s, struct.unpack_from("<I", b)[0]


def now():
    return time.clock_gettime_ns(time.CLOCK_MONOTONIC)
