// Reference-Mac producer. See ../README.md. It captures only windows of the fixture process it starts itself.
import AppKit
import CryptoKit
import ScreenCaptureKit

setvbuf(stdout, nil, _IOLBF, 0)
signal(SIGPIPE, SIG_IGN)
func say(_ s: String) { FileHandle.standardError.write(Data((s + "\n").utf8)) }

final class FixtureProcess {
    private let p = Process(), input = Pipe(), output = Pipe(), queue = DispatchQueue(label: "fixture-in")
    var pid: pid_t { p.processIdentifier }
    var onEvent: (([String: Any]) -> Void)?

    init(size: String) throws {
        p.executableURL = Bundle.main.executableURL; p.arguments = ["fixture", size]
        p.standardInput = input; p.standardOutput = output
        try p.run()
        Thread.detachNewThread { [self] in
            var buf = Data()
            while true {
                let d = output.fileHandleForReading.availableData
                if d.isEmpty { return }
                buf += d
                while let i = buf.firstIndex(of: 10) {
                    if let o = (try? JSONSerialization.jsonObject(with: buf[buf.startIndex..<i])) as? [String: Any] { onEvent?(o) }
                    buf = Data(buf[(i + 1)...])
                }
            }
        }
    }
    func send(_ o: [String: Any]) {
        guard var d = try? JSONSerialization.data(withJSONObject: o) else { return }
        d.append(10); queue.async { [self] in try? input.fileHandleForWriting.write(contentsOf: d) }
    }
    func stop() { p.terminate(); p.waitUntilExit() }
}

/// Prints permission state and the result of real window discovery. No prompt is requested, and nothing
/// about other applications is printed except how many windows were visible to this process.
func check() async -> Int32 {
    print("screenCapture=\(CGPreflightScreenCaptureAccess()) postEvent=\(CGPreflightPostEventAccess()) accessibility=\(AXIsProcessTrusted())")
    guard CGPreflightScreenCaptureAccess() else { print("RESULT blocked: Screen Recording is not granted; not calling ScreenCaptureKit"); return 3 }
    do {
        let c = try await SCShareableContent.excludingDesktopWindows(true, onScreenWindowsOnly: true)
        print("RESULT authorized: SCShareableContent returned \(c.windows.count) windows, \(c.displays.count) displays"); return 0
    } catch let e as NSError { print("RESULT denied: \(e.domain) \(e.code)"); return 3 }
}

func serve(_ a: [String]) throws -> Never {
    func opt(_ n: String) -> String? { a.firstIndex(of: n).flatMap { $0 + 1 < a.count ? a[$0 + 1] : nil } }
    guard let dir = opt("--dir") else { say("usage: producer serve --dir PRIVATE_DIR [--size WxH] [--allow-input] [--allow-clipboard] [--test-ops] [--ttl SECONDS]"); exit(2) }
    var st = stat()
    guard lstat(dir, &st) == 0, st.st_mode & S_IFMT == S_IFDIR, st.st_uid == getuid(), st.st_mode & 0o077 == 0 else { say("refusing: --dir must be a directory of mine with mode 0700"); exit(2) }
    guard CGPreflightScreenCaptureAccess() else { say("blocked: Screen Recording is not granted"); exit(3) }
    let tokenPath = dir + "/token"
    guard lstat(tokenPath, &st) == 0, st.st_mode & S_IFMT == S_IFREG, st.st_uid == getuid(), st.st_mode & 0o077 == 0,
        let token = FileManager.default.contents(atPath: tokenPath), token.count == 32 else { say("refusing: token must be 32 bytes, mode 0600"); exit(2) }
    unlink(tokenPath)  // it lives only in memory from here on
    let key = SymmetricKey(data: token)
    var offered = Cap.capture
    if a.contains("--allow-input") { offered |= Cap.input }
    if a.contains("--allow-clipboard") { offered |= Cap.clipboard }
    if a.contains("--test-ops") { offered |= Cap.testOps }

    let path = dir + "/producer.sock"
    unlink(path)
    let l = socket(AF_UNIX, SOCK_STREAM, 0)
    var addr = sockaddr_un(); addr.sun_family = sa_family_t(AF_UNIX)
    guard path.utf8.count < MemoryLayout.size(ofValue: addr.sun_path) else { say("socket path too long"); exit(2) }
    withUnsafeMutableBytes(of: &addr.sun_path) { $0.copyBytes(from: path.utf8) }
    umask(0o077)
    guard withUnsafePointer(to: &addr, { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { bind(l, $0, socklen_t(MemoryLayout<sockaddr_un>.size)) } }) == 0,
        listen(l, 1) == 0 else { say("bind failed: \(errno)"); exit(1) }

    let app = try FixtureProcess(size: opt("--size") ?? "800x560")
    func quit(_ why: String) -> Never { say("stopping: \(why)"); app.stop(); unlink(path); exit(0) }
    let ttl = Int(opt("--ttl") ?? "1800") ?? 1800
    DispatchQueue.global().asyncAfter(deadline: .now() + .seconds(ttl)) { quit("time limit") }
    var sources: [DispatchSourceSignal] = []
    for s in [SIGTERM, SIGINT, SIGHUP] {
        signal(s, SIG_IGN)
        let src = DispatchSource.makeSignalSource(signal: s, queue: .global()); src.setEventHandler { quit("signal \(s)") }; src.resume(); sources.append(src)
    }
    say("ready offered=\(offered)")
    while true {
        let c = accept(l, nil, nil)
        if c < 0 { continue }
        var uid = uid_t(), gid = gid_t()
        guard getpeereid(c, &uid, &gid) == 0, uid == getuid() else { say("rejected peer uid"); close(c); continue }
        guard let granted = authenticate(c, token: key, offered: offered), granted & Cap.capture != 0 else {
            say("rejected: authentication failed"); close(c); sleep(1); continue
        }
        say("session granted=\(granted)")
        Session(fd: c, caps: granted, app: app).run()
    }
}

let args = Array(CommandLine.arguments.dropFirst())
switch args.first {
case "fixture":
    let p = (args.count > 1 ? args[1] : "800x560").split(separator: "x").compactMap { Double($0) }
    runFixture(size: NSSize(width: p.first ?? 800, height: p.last ?? 560))
case "check": exit(await check())
case "serve": Thread.detachNewThread { try! serve(args) }; while true { try await Task.sleep(for: .seconds(3600)) }
default: say("usage: producer check | serve ..."); exit(2)
}
