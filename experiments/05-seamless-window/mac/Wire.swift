// Wire format and authentication. The normative description is ../README.md#wire-protocol.
import CryptoKit
import Foundation

let wireMagic: UInt32 = 0x3158_4244  // "DBX1", little endian
let headerSize = 24, frameMetaSize = 56, maxControl = 65536

enum Msg: UInt16 {
    case hello = 1, auth, welcome, windowAdd, windowRemove, title, frame, frameAck
    case resize, focus, key, pointer, closeRequest, clipboard, ping, pong, note, testOp, visibility
}

enum Cap {
    static let capture: UInt32 = 1, input: UInt32 = 2, clipboard: UInt32 = 4, testOps: UInt32 = 8
}

extension Data {
    mutating func put<T: FixedWidthInteger>(_ v: T) {
        Swift.withUnsafeBytes(of: v.littleEndian) { append(contentsOf: $0) }
    }
    /// Bounds-checked read. Returns nil instead of trapping on a short message from the peer.
    func get<T: FixedWidthInteger>(_ off: Int, _: T.Type) -> T? {
        guard off >= 0, off + MemoryLayout<T>.size <= count else { return nil }
        return withUnsafeBytes { T(littleEndian: $0.loadUnaligned(fromByteOffset: off, as: T.self)) }
    }
}

func header(_ t: Msg, win: UInt64 = 0, len: Int) -> Data {
    var d = Data(capacity: headerSize)
    d.put(wireMagic); d.put(t.rawValue); d.put(UInt16(0)); d.put(win); d.put(UInt32(len)); d.put(UInt32(0))
    return d
}
func message(_ t: Msg, win: UInt64 = 0, _ body: Data = Data()) -> Data { header(t, win: win, len: body.count) + body }

func nowNs() -> UInt64 { clock_gettime_nsec_np(CLOCK_UPTIME_RAW) }  // the clock behind mach_absolute_time

func readFull(_ fd: Int32, _ n: Int) -> Data? {
    var d = Data(count: n), off = 0
    while off < n {
        let r = d.withUnsafeMutableBytes { read(fd, $0.baseAddress! + off, n - off) }
        if r < 0 && errno == EINTR { continue }
        if r <= 0 { return nil }  // EOF, error, or the handshake's receive timeout
        off += r
    }
    return d
}
func writeFull(_ fd: Int32, _ p: UnsafeRawPointer, _ n: Int) -> Bool {
    var off = 0
    while off < n {
        let r = write(fd, p + off, n - off)
        if r < 0 && errno == EINTR { continue }
        if r <= 0 { return false }
        off += r
    }
    return true
}
func writeFull(_ fd: Int32, _ d: Data) -> Bool { d.withUnsafeBytes { writeFull(fd, $0.baseAddress!, d.count) } }

func randomBytes(_ n: Int) -> Data {
    var g = SystemRandomNumberGenerator()
    return Data((0..<n).map { _ in UInt8.random(in: 0...255, using: &g) })
}

/// Server side of the mutual challenge-response. The token itself never crosses the connection.
/// Returns the granted capabilities, or nil after any failure.
func authenticate(_ fd: Int32, token: SymmetricKey, offered: UInt32) -> UInt32? {
    var tv = timeval(tv_sec: 5, tv_usec: 0)
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, socklen_t(MemoryLayout<timeval>.size))
    let serverNonce = randomBytes(32)
    var hello = Data(); hello.put(UInt32(1)); hello.put(offered); hello += serverNonce
    guard writeFull(fd, message(.hello, hello)),
        let h = readFull(fd, headerSize), h.get(0, UInt32.self) == wireMagic,
        h.get(4, UInt16.self) == Msg.auth.rawValue, h.get(16, UInt32.self) == 68,
        let body = readFull(fd, 68), let requested = body.get(0, UInt32.self)
    else { return nil }
    let clientNonce = body.subdata(in: 4..<36), proof = body.subdata(in: 36..<68)
    var transcript = Data(); transcript.put(UInt32(1)); transcript.put(offered); transcript.put(requested)
    transcript += serverNonce; transcript += clientNonce
    // isValidAuthenticationCode compares in constant time.
    guard HMAC<SHA256>.isValidAuthenticationCode(
        proof, authenticating: Data("dbx1-client".utf8) + transcript, using: token) else { return nil }
    let granted = offered & requested
    var w = Data(); w.put(granted)
    w += Data(HMAC<SHA256>.authenticationCode(for: Data("dbx1-server".utf8) + transcript, using: token))
    guard writeFull(fd, message(.welcome, w)) else { return nil }
    tv.tv_sec = 6  // the client pings every second; silence means a dead tunnel
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, socklen_t(MemoryLayout<timeval>.size))
    return granted
}
