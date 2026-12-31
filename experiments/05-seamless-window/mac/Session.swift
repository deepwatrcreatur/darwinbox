// One authenticated client: window discovery, ScreenCaptureKit streams, bounded frame queues, input routing.
import AppKit
import CoreMedia
import ScreenCaptureKit

struct Frame { let pixels: CVPixelBuffer; let id, shown, handled: UInt64; let generation: UInt32 }

final class Window: NSObject, SCStreamOutput, SCStreamDelegate {
    let id: UInt64, native: CGWindowID
    unowned let session: Session
    var title: String, width: Int, height: Int, stream: SCStream?, onscreen = true, answered: UInt64 = 0
    // All guarded by session.lock.
    var pending: [Frame] = [], inflight = 0, captured: UInt32 = 0, dropped: UInt32 = 0, mismatched = 0, idle = 0
    var maxPending = 0, nextFrame: UInt64 = 1, generation: UInt32 = 0, lastFrameGeneration: UInt32 = 0

    init(id: UInt64, native: CGWindowID, title: String, width: Int, height: Int, session: Session) {
        self.id = id; self.native = native; self.title = title; self.width = width; self.height = height; self.session = session
    }

    func configuration() -> SCStreamConfiguration {
        let c = SCStreamConfiguration()
        c.width = width; c.height = height  // backing scale 1 on the reference display; see README limits
        c.pixelFormat = kCVPixelFormatType_32BGRA; c.colorSpaceName = CGColorSpace.sRGB
        c.minimumFrameInterval = CMTime(value: 1, timescale: 120)  // do not beat against the 60 Hz source
        c.queueDepth = 8; c.showsCursor = false; c.scalesToFit = false
        c.ignoreShadowsSingleWindow = true; c.capturesAudio = false
        return c
    }

    func stream(_: SCStream, didOutputSampleBuffer sb: CMSampleBuffer, of _: SCStreamOutputType) {
        let handled = nowNs()
        guard let info = (CMSampleBufferGetSampleAttachmentsArray(sb, createIfNecessary: false) as? [[SCStreamFrameInfo: Any]])?.first,
            let raw = info[.status] as? Int, let status = SCFrameStatus(rawValue: raw) else { return }
        guard status == .complete, let px = sb.imageBuffer else {
            session.lock.lock(); idle += 1; session.lock.unlock(); return
        }
        var tb = mach_timebase_info_data_t(); mach_timebase_info(&tb)
        let shown = (info[.displayTime] as? UInt64 ?? 0) * UInt64(tb.numer) / UInt64(tb.denom)
        var content = CGRect.zero
        if let d = info[.contentRect] as? NSDictionary { content = CGRect(dictionaryRepresentation: d) ?? .zero }
        session.lock.lock(); defer { session.lock.unlock() }
        // While a resize settles, ScreenCaptureKit can deliver the old size, or new content in an old buffer.
        guard CVPixelBufferGetWidth(px) == width, CVPixelBufferGetHeight(px) == height,
            abs(content.width - CGFloat(width)) < 1, abs(content.height - CGFloat(height)) < 1 else { mismatched += 1; return }
        lastFrameGeneration = generation; captured += 1
        pending.append(Frame(pixels: px, id: nextFrame, shown: shown, handled: handled, generation: generation))
        nextFrame += 1
        if pending.count > Session.queueLimit { pending.removeFirst(); dropped += 1 }  // drop oldest
        maxPending = max(maxPending, pending.count)
        session.lock.signal()
    }

    func stream(_: SCStream, didStopWithError e: Error) {
        let n = e as NSError
        session.note(["ev": "streamStopped", "win": String(id, radix: 16), "domain": n.domain, "code": n.code])
        // Losing the permission ends the window rather than leaving a stale picture on the client.
        if n.domain == SCStreamErrorDomain && n.code == SCStreamError.Code.userDeclined.rawValue { session.remove(self, reason: 2) }
    }
}

final class Session {
    static let queueLimit = 2, inflightLimit = 2, controlLimit = 512
    let fd: Int32, caps: UInt32, app: FixtureProcess
    let lock = NSCondition()
    private var control: [Data] = [], windows: [Window] = [], dead = false
    private var held: [String: [String: Any]] = [:]  // pressed keys and buttons, released on blur or disconnect
    private var retired = Set<CGWindowID>(), reported = Set<CGWindowID>(), adding = Set<CGWindowID>(), missing: [CGWindowID: Int] = [:]
    private var inputRefused = 0
    private var sentFrames = 0, lockNs: UInt64 = 0, writeNs: UInt64 = 0, waitNs: UInt64 = 0  // where the writer spends its time

    init(fd: Int32, caps: UInt32, app: FixtureProcess) { self.fd = fd; self.caps = caps; self.app = app }

    // MARK: outgoing
    func send(_ d: Data) {
        lock.lock(); defer { lock.unlock() }
        if control.count >= Session.controlLimit { dead = true; shutdown(fd, SHUT_RDWR) } else { control.append(d) }
        lock.signal()
    }
    func note(_ o: [String: Any]) {
        if let d = try? JSONSerialization.data(withJSONObject: o, options: [.sortedKeys]) { send(message(.note, d)) }
    }
    private func writer() {
        var turn = 0
        while true {
            lock.lock()
            var frame: (Window, Frame)?, ctrl: [Data] = []
            while true {
                if dead { lock.unlock(); return }
                ctrl = control; control.removeAll()
                for i in 0..<windows.count {
                    let w = windows[(turn + i) % windows.count]
                    if w.inflight < Session.inflightLimit, !w.pending.isEmpty {
                        frame = (w, w.pending.removeFirst()); w.inflight += 1; turn += i + 1; break
                    }
                }
                if !ctrl.isEmpty || frame != nil { break }
                let t = nowNs(); lock.wait(); waitNs += nowNs() - t
            }
            let counts = frame.map { ($0.0.dropped, $0.0.captured) }
            lock.unlock()
            for d in ctrl where !writeFull(fd, d) { fail(); return }
            if let (w, f) = frame, !write(w, f, counts!.0, counts!.1) { fail(); return }
        }
    }
    /// Writes straight from the capture surface: no intermediate copy in this process.
    private func write(_ w: Window, _ f: Frame, _ dropped: UInt32, _ captured: UInt32) -> Bool {
        let t0 = nowNs()
        CVPixelBufferLockBaseAddress(f.pixels, .readOnly); defer { CVPixelBufferUnlockBaseAddress(f.pixels, .readOnly) }
        let t1 = nowNs()
        let stride = CVPixelBufferGetBytesPerRow(f.pixels), h = CVPixelBufferGetHeight(f.pixels)
        var d = header(.frame, win: w.id, len: frameMetaSize + stride * h)
        d.put(f.id); d.put(f.shown); d.put(f.handled); d.put(nowNs())
        d.put(UInt32(CVPixelBufferGetWidth(f.pixels))); d.put(UInt32(h)); d.put(UInt32(stride)); d.put(f.generation)
        d.put(dropped); d.put(captured)
        guard let base = CVPixelBufferGetBaseAddress(f.pixels) else { return false }
        let done = writeFull(fd, d) && writeFull(fd, base, stride * h)
        lock.lock(); sentFrames += 1; lockNs += t1 - t0; writeNs += nowNs() - t1; lock.unlock()
        return done
    }
    private func fail() { lock.lock(); dead = true; lock.signal(); lock.unlock(); shutdown(fd, SHUT_RDWR) }

    // MARK: window discovery
    private func poll() {
        // Filtered to the authorized process before anything else looks at the list; other apps' titles are never kept.
        let all = (CGWindowListCopyWindowInfo([.optionAll], kCGNullWindowID) as? [[String: Any]] ?? [])
            .filter { ($0[kCGWindowOwnerPID as String] as? Int32) == app.pid }
        var seen = Set<CGWindowID>()
        for i in all {
            guard let n = i[kCGWindowNumber as String] as? CGWindowID,
                let b = i[kCGWindowBounds as String] as? NSDictionary, let r = CGRect(dictionaryRepresentation: b) else { continue }
            seen.insert(n); missing[n] = 0
            let onscreen = i[kCGWindowIsOnscreen as String] as? Bool ?? false, layer = i[kCGWindowLayer as String] as? Int ?? 0
            let title = i[kCGWindowName as String] as? String ?? ""
            lock.lock(); let known = windows.first { $0.native == n }; let busy = adding.contains(n) || retired.contains(n); lock.unlock()
            if let w = known {
                if w.title != title { w.title = title; send(message(.title, win: w.id, Data(title.utf8.prefix(1024)))) }
                if w.onscreen != onscreen {  // hidden, minimized, on another Space, or closed but still retained by the app
                    w.onscreen = onscreen
                    var d = Data(); d.put(UInt32(onscreen ? 1 : 0)); send(message(.visibility, win: w.id, d))
                    if !onscreen { lock.lock(); w.pending.removeAll(); lock.unlock(); release(win: Int(n)) }
                }
                if onscreen { resized(w, Int(r.width), Int(r.height), serial: nil) }
            } else if onscreen, !busy {
                if layer == 0, !title.isEmpty, r.width >= 64, r.height >= 64 {
                    lock.lock(); adding.insert(n); lock.unlock(); add(n, title, r)
                } else if reported.insert(n).inserted {
                    note(["ev": "unsupportedTransient", "layer": layer, "w": Int(r.width), "h": Int(r.height), "title": title])
                }
            }
        }
        lock.lock(); let gone = windows.filter { !seen.contains($0.native) }; lock.unlock()
        for w in gone { missing[w.native, default: 0] += 1; if missing[w.native]! >= 2 { remove(w, reason: 1) } }
    }

    private func add(_ native: CGWindowID, _ title: String, _ r: CGRect) {
        SCShareableContent.getExcludingDesktopWindows(true, onScreenWindowsOnly: true) { [weak self] content, error in
            guard let self else { return }
            defer { self.lock.lock(); self.adding.remove(native); self.lock.unlock() }
            if let e = error as NSError? { self.note(["ev": "discoveryFailed", "domain": e.domain, "code": e.code]); return }
            guard let sc = content?.windows.first(where: { $0.windowID == native && $0.owningApplication?.processID == self.app.pid }) else { return }
            let w = Window(id: UInt64.random(in: 1...UInt64.max), native: native, title: title, width: Int(r.width), height: Int(r.height), session: self)
            let s = SCStream(filter: SCContentFilter(desktopIndependentWindow: sc), configuration: w.configuration(), delegate: w)
            do { try s.addStreamOutput(w, type: .screen, sampleHandlerQueue: DispatchQueue(label: "capture", qos: .userInteractive)) } catch { return }
            w.stream = s
            self.lock.lock()
            if self.dead { self.lock.unlock(); return }
            self.windows.append(w)
            var d = Data(); d.put(UInt32(w.width)); d.put(UInt32(w.height)); d += Data(title.utf8.prefix(1024))
            self.control.append(message(.windowAdd, win: w.id, d)); self.lock.signal(); self.lock.unlock()
            s.startCapture { e in
                if let e = e as NSError? {
                    self.note(["ev": "captureFailed", "domain": e.domain, "code": e.code]); self.remove(w, reason: 2)
                }
            }
        }
    }

    func remove(_ w: Window, reason: UInt32) {
        lock.lock()
        guard let i = windows.firstIndex(where: { $0 === w }) else { lock.unlock(); return }
        windows.remove(at: i); retired.insert(w.native); w.pending.removeAll()
        held = held.filter { ($0.value["win"] as? Int) != Int(w.native) }
        lock.unlock()
        var d = Data(); d.put(reason); send(message(.windowRemove, win: w.id, d))
        w.stream?.stopCapture { _ in }
    }

    /// serial is set when the client asked for this size; nil when the guest changed it by itself.
    private func resized(_ w: Window, _ width: Int, _ height: Int, serial: UInt32?) {
        lock.lock()
        // The polled list can still hold the old bounds just after the app confirmed new ones.
        if serial == nil, nowNs() - w.answered < 300_000_000 { lock.unlock(); return }
        if serial != nil { w.answered = nowNs() }
        let changed = w.width != width || w.height != height
        if let serial { w.generation = serial }
        if changed { w.width = width; w.height = height; w.pending.removeAll() }
        lock.unlock()
        if changed { w.stream?.updateConfiguration(w.configuration()) { [weak self] e in
            if let e = e as NSError? { self?.note(["ev": "reconfigureFailed", "code": e.code]) }
        } }
        if let serial { note(["ev": "resized", "win": String(w.id, radix: 16), "w": width, "h": height, "serial": Int(serial)]) }
    }

    // MARK: incoming
    private func find(_ id: UInt64) -> Window? { lock.lock(); defer { lock.unlock() }; return windows.first { $0.id == id } }
    private func release(win: Int?) {
        lock.lock(); let all = held.filter { win == nil || ($0.value["win"] as? Int) == win }; all.keys.forEach { held[$0] = nil }; lock.unlock()
        for (_, o) in all { app.send(o) }
        if !all.isEmpty { FileHandle.standardError.write(Data("released \(all.count) held inputs\n".utf8)) }
    }

    private func handle(_ t: Msg, _ id: UInt64, _ b: Data) -> Bool {
        if t == .ping {
            guard let echo = b.get(0, UInt64.self) else { return false }
            var d = Data(); d.put(echo); d.put(nowNs()); send(message(.pong, d)); return true
        }
        // A message can race with a window's removal, so an unknown ID is ignored rather than fatal.
        guard let w = find(id) else { return true }
        var o: [String: Any] = ["win": Int(w.native)]
        // Enforced here, not on the client: input is dropped unless this side granted it.
        let needsInput: [Msg] = [.focus, .key, .pointer, .closeRequest, .resize]
        if needsInput.contains(t), caps & Cap.input == 0 {
            inputRefused += 1
            if inputRefused == 1 { note(["ev": "inputRefused"]) }
            return true
        }
        switch t {
        case .frameAck: lock.lock(); w.inflight = max(0, w.inflight - 1); lock.signal(); lock.unlock()
        case .resize:
            guard let width = b.get(0, UInt32.self), let height = b.get(4, UInt32.self), let serial = b.get(8, UInt32.self),
                (1...8192).contains(width), (1...8192).contains(height) else { return false }
            o["op"] = "resize"; o["w"] = Int(width); o["h"] = Int(height); o["serial"] = Int(serial); app.send(o)
        case .focus:
            guard let on = b.get(0, UInt32.self) else { return false }
            if on == 0 { release(win: Int(w.native)) } else { o["op"] = "focus"; app.send(o) }
        case .key:
            guard let code = b.get(0, UInt32.self), let down = b.get(4, UInt32.self), let mods = b.get(8, UInt32.self), b.count <= 44 else { return false }
            var f = 0  // wire: 1 shift, 2 control, 4 alt, 8 super -> NSEvent modifier flags
            for (bit, flag) in [(1, 1 << 17), (2, 1 << 18), (4, 1 << 19), (8, 1 << 20)] where Int(mods) & bit != 0 { f |= flag }
            o["op"] = "key"; o["down"] = down != 0; o["mods"] = f; o["text"] = String(decoding: b.dropFirst(12), as: UTF8.self)
            hold("k\(code)", o, down != 0, up: ["down": false]); app.send(o)
        case .pointer:
            guard let kind = b.get(0, UInt32.self), let x = b.get(4, Int32.self), let y = b.get(8, Int32.self), let v = b.get(12, Int32.self) else { return false }
            o["x"] = Double(x) / 256; o["y"] = Double(y) / 256
            switch kind {  // 0 motion, 1 left button, 2 vertical scroll
            case 0:
                lock.lock(); let dragging = held["b\(w.native)"] != nil; lock.unlock()
                guard dragging else { return true }  // hover is not forwarded
                o["op"] = "drag"
            case 1: o["op"] = v != 0 ? "down" : "up"; hold("b\(w.native)", o, v != 0, up: ["op": "up"])
            case 2: o["op"] = "scroll"; o["dy"] = Double(v) / 256
            default: return true
            }
            app.send(o)
        case .closeRequest: o["op"] = "close"; app.send(o)
        case .clipboard:
            guard caps & Cap.clipboard != 0 else { note(["ev": "clipboardRefused"]); return true }
            o["op"] = "paste"; o["text"] = String(decoding: b, as: UTF8.self); app.send(o)
        case .testOp:
            guard caps & Cap.testOps != 0, let j = (try? JSONSerialization.jsonObject(with: b)) as? [String: Any] else { return true }
            if j["op"] as? String == "composite" { composite(w) } else { app.send(j.merging(o) { $1 }) }
        default: return false
        }
        return true
    }
    /// Control for the occlusion test: composite only the fixture's own windows in their real stacking order, crop to
    /// this window's frame, and report how much of it shows window B's colours. The picture never leaves this function.
    private func composite(_ w: Window) {
        SCShareableContent.getExcludingDesktopWindows(true, onScreenWindowsOnly: true) { [weak self] content, _ in
            guard let self, let content, let me = content.windows.first(where: { $0.windowID == w.native }), let d = content.displays.first else { return }
            let mine = content.windows.filter { $0.owningApplication?.processID == self.app.pid }
            let c = SCStreamConfiguration(); c.sourceRect = me.frame.offsetBy(dx: -d.frame.minX, dy: -d.frame.minY)
            c.width = Int(me.frame.width); c.height = Int(me.frame.height); c.showsCursor = false; c.colorSpaceName = CGColorSpace.sRGB
            c.pixelFormat = kCVPixelFormatType_32BGRA
            SCScreenshotManager.captureSampleBuffer(contentFilter: SCContentFilter(display: d, including: mine), configuration: c) { sb, _ in
                guard let px = sb?.imageBuffer else { self.note(["ev": "composite", "failed": true]); return }
                CVPixelBufferLockBaseAddress(px, .readOnly); defer { CVPixelBufferUnlockBaseAddress(px, .readOnly) }
                let h = CVPixelBufferGetHeight(px), width = CVPixelBufferGetWidth(px), row = CVPixelBufferGetBytesPerRow(px)
                guard let p = CVPixelBufferGetBaseAddress(px)?.assumingMemoryBound(to: UInt8.self) else { return }
                var b = 0, a = 0
                for y in 0..<h { for x in 0..<width {
                    let q = p + y * row + x * 4, B = q[0], G = q[1], R = q[2]
                    if (R > 180 && G < 80 && B > 180) || (G > 180 && R < 80 && B < 80) { b += 1 }
                    if abs(Int(R) - 32) < 12, abs(Int(G) - 64) < 12, abs(Int(B) - 112) < 12 { a += 1 }
                } }
                self.note(["ev": "composite", "win": String(w.id, radix: 16), "pixels": width * h, "bColoured": b, "aColoured": a])
            }
        }
    }
    private func hold(_ k: String, _ o: [String: Any], _ down: Bool, up: [String: Any]) {
        lock.lock(); held[k] = down ? o.merging(up) { $1 } : nil; lock.unlock()
    }

    private func fromApp(_ o: [String: Any]) {
        var o = o
        let native = o["win"] as? Int ?? 0
        lock.lock(); let w = windows.first { Int($0.native) == native }; lock.unlock()
        if o["ev"] as? String == "size", let w, let width = o["w"] as? Int, let height = o["h"] as? Int {
            resized(w, width, height, serial: (o["serial"] as? Int).flatMap { UInt32(exactly: $0) }); return
        }
        o["win"] = w.map { String($0.id, radix: 16) } ?? "none"  // native IDs stay on this side
        o.removeValue(forKey: "sheetWin")
        if o["ev"] as? String == "copied" {
            if caps & Cap.clipboard != 0, let w, let s = o["text"] as? String { send(message(.clipboard, win: w.id, Data(s.utf8.prefix(maxControl)))) }
            o.removeValue(forKey: "text")
        }
        note(o)
    }
    private func stats() {
        var u = rusage(); getrusage(RUSAGE_SELF, &u)
        let cpu = Double(u.ru_utime.tv_sec + u.ru_stime.tv_sec) + Double(u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e6
        lock.lock()
        let ws = windows.map { ["win": String($0.id, radix: 16), "captured": Int($0.captured), "dropped": Int($0.dropped), "pending": $0.pending.count,
            "maxPending": $0.maxPending, "inflight": $0.inflight, "mismatched": $0.mismatched, "idle": $0.idle] as [String: Any] }
        let spent = ["sent": sentFrames, "lock_ms": Int(lockNs / 1_000_000), "write_ms": Int(writeNs / 1_000_000), "wait_ms": Int(waitNs / 1_000_000)]
        lock.unlock()
        note(["ev": "stats", "writer": spent, "cpu_s": cpu, "maxrss_mb": Int(u.ru_maxrss >> 20), "t": nowNs(), "windows": ws])
    }

    /// Runs until the client leaves. Returns only after streams are stopped and held input is released.
    func run() {
        app.onEvent = { [weak self] in self?.fromApp($0) }
        let w = Thread { self.writer() }; w.start()
        let done = DispatchSemaphore(value: 0)
        let p = Thread {
            var n = 0
            while true {
                self.lock.lock(); let stop = self.dead; self.lock.unlock()
                if stop { done.signal(); return }
                self.poll(); n += 1; if n % 10 == 0 { self.stats() }
                usleep(100_000)
            }
        }
        p.start()
        while let h = readFull(fd, headerSize), h.get(0, UInt32.self) == wireMagic, let raw = h.get(4, UInt16.self), let t = Msg(rawValue: raw),
            let id = h.get(8, UInt64.self), let len = h.get(16, UInt32.self), len <= maxControl,
            let body = len == 0 ? Data() : readFull(fd, Int(len)), handle(t, id, body) {}
        fail(); done.wait()
        app.onEvent = nil; release(win: nil)
        lock.lock(); let ws = windows; windows.removeAll(); lock.unlock()
        let g = DispatchGroup()
        for w in ws { g.enter(); w.stream?.stopCapture { _ in g.leave() } }
        let clean = g.wait(timeout: .now() + 5) == .success
        close(fd)
        FileHandle.standardError.write(Data("session closed: \(ws.count) streams stopped, clean=\(clean), input refused=\(inputRefused)\n".utf8))
    }
}
