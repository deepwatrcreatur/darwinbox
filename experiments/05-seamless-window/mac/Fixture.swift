// Disposable test application: two titled windows with a machine-readable counter. It runs as a separate
// process so that capture crosses a process boundary. Commands arrive as JSON lines on stdin and results leave
// on stdout. It exits when stdin closes, so it cannot outlive the producer.
import AppKit

private let cell = 8, stripX = 64, stripUp = 40  // must match linux/presenter.c and test/synthetic_producer.py

private func emit(_ o: [String: Any]) {
    guard var d = try? JSONSerialization.data(withJSONObject: o, options: [.sortedKeys]) else { return }
    d.append(10); FileHandle.standardOutput.write(d)
}

final class FixtureView: NSView {
    var cells: [CALayer] = []
    let bar = CALayer()
    var counter: UInt32 = 0, inputSeq: UInt16 = 0, linkTicks = 0, link: CADisplayLink?
    @objc func linkTick() { linkTicks += 1 }  // what an app that draws from a display link would get

    init(checker: Bool) {
        super.init(frame: .zero)
        wantsLayer = true
        layer!.backgroundColor = CGColor(srgbRed: 32 / 255, green: 64 / 255, blue: 112 / 255, alpha: 1)
        if checker {  // window B: magenta and green, colours that never occur in window A
            layer!.backgroundColor = CGColor(srgbRed: 1, green: 0, blue: 1, alpha: 1)
            for i in 0..<64 {
                let s = CALayer(); s.backgroundColor = CGColor(srgbRed: 0, green: 1, blue: 0, alpha: 1)
                s.frame = CGRect(x: i * 80, y: 0, width: 40, height: 4000); layer!.addSublayer(s)
            }
        }
        let quiet = CALayer(); quiet.backgroundColor = .black
        quiet.frame = CGRect(x: stripX - cell, y: stripUp - cell - cell, width: 66 * cell, height: 3 * cell)
        layer!.addSublayer(quiet)
        for i in 0..<64 {
            let c = CALayer()
            c.frame = CGRect(x: stripX + i * cell, y: stripUp - cell, width: cell, height: cell)
            layer!.addSublayer(c); cells.append(c)
        }
        bar.backgroundColor = .white; layer!.addSublayer(bar)
        tick()
    }
    required init?(coder: NSCoder) { fatalError() }

    /// 8 sync bits, 32 counter bits, 16 input bits, 8 checksum bits; most significant first.
    func tick() {
        counter &+= 1
        let c = counter, s = UInt32(inputSeq)
        let sum = UInt8(truncatingIfNeeded: c ^ (c >> 8) ^ (c >> 16) ^ (c >> 24) ^ s ^ (s >> 8) ^ 0x5A)
        let bits = UInt64(0xA5) << 56 | UInt64(c) << 24 | UInt64(s) << 8 | UInt64(sum)
        CATransaction.begin(); CATransaction.setDisableActions(true)
        for i in 0..<64 { cells[i].backgroundColor = (bits >> (63 - UInt64(i))) & 1 == 1 ? .white : .black }
        bar.frame = CGRect(x: 64 + Int(c % 256), y: 64, width: 32, height: 32)
        CATransaction.commit()
    }

    override var acceptsFirstResponder: Bool { true }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
    private func got(_ kind: String, _ e: NSEvent, _ extra: [String: Any] = [:]) {
        inputSeq &+= 1; tick()  // draw at once so that the round trip can be timed from the picture alone
        var o: [String: Any] = ["ev": "recv", "kind": kind, "win": window?.windowNumber ?? 0, "seq": Int(inputSeq)]
        extra.forEach { o[$0] = $1 }
        emit(o)
    }
    private func pos(_ e: NSEvent) -> [String: Any] {
        ["x": Double(e.locationInWindow.x), "y": Double((window?.frame.height ?? 0) - e.locationInWindow.y)]
    }
    override func keyDown(with e: NSEvent) { got("keyDown", e, ["text": e.characters ?? "", "mods": Int(e.modifierFlags.rawValue >> 16)]) }
    override func keyUp(with e: NSEvent) { got("keyUp", e, ["text": e.characters ?? ""]) }
    override func mouseDown(with e: NSEvent) { got("mouseDown", e, pos(e)) }
    override func mouseUp(with e: NSEvent) { got("mouseUp", e, pos(e)) }
    override func mouseDragged(with e: NSEvent) { got("mouseDragged", e, pos(e)) }
    override func scrollWheel(with e: NSEvent) { got("scroll", e, ["dy": Double(e.scrollingDeltaY)]) }
}

final class Fixture: NSObject, NSApplicationDelegate, NSWindowDelegate {
    var windows: [NSWindow] = [], veto = false, sheet: NSWindow?
    let pasteboard = NSPasteboard(name: .init("dev.darwinbox.r05.\(getpid())"))  // never the user's general one
    var activity: NSObjectProtocol?
    let size: NSSize
    init(size: NSSize) { self.size = size }

    func make(_ title: String, _ origin: NSPoint, checker: Bool) {
        let w = FixtureWindow(contentRect: NSRect(origin: origin, size: size),
            styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        w.title = title; w.isReleasedWhenClosed = false; w.delegate = self
        w.contentMinSize = NSSize(width: 640, height: 400)
        let v = FixtureView(checker: checker); w.contentView = v
        w.makeFirstResponder(v); w.orderFrontRegardless(); windows.append(w)
        v.link = v.displayLink(target: v, selector: #selector(FixtureView.linkTick)); v.link!.add(to: .main, forMode: .common)
    }
    func applicationDidFinishLaunching(_: Notification) {
        activity = ProcessInfo.processInfo.beginActivity(options: [.userInitiated, .latencyCritical], reason: "fixture counter")
        make("Darwinbox fixture A", NSPoint(x: 80, y: 80), checker: false)
        make("Darwinbox fixture B", NSPoint(x: size.width > 1800 ? 160 : size.width + 160, y: 80), checker: true)
        let t = Timer(timeInterval: 1 / 60, repeats: true) { [unowned self] _ in
            for w in windows { (w.contentView as? FixtureView)?.tick() }
        }
        RunLoop.main.add(t, forMode: .common)
        Thread.detachNewThread {
            while let line = readLine() {
                guard let o = (try? JSONSerialization.jsonObject(with: Data(line.utf8))) as? [String: Any] else { continue }
                DispatchQueue.main.async { self.run(o) }
            }
            exit(0)
        }
    }

    func windowShouldClose(_ w: NSWindow) -> Bool { emit(["ev": "close", "win": w.windowNumber, "vetoed": veto]); return !veto }
    func windowWillClose(_ n: Notification) {  // drop the last reference: a retained window stays in the system's list
        let w = n.object as! NSWindow; (w.contentView as? FixtureView)?.link?.invalidate()
        DispatchQueue.main.async { self.windows.removeAll { $0 === w } }
    }
    func windowDidBecomeKey(_ n: Notification) { emit(["ev": "becameKey", "win": (n.object as! NSWindow).windowNumber]) }

    func run(_ o: [String: Any]) {
        let op = o["op"] as? String ?? "", n = o["win"] as? Int ?? 0
        guard let w = windows.first(where: { $0.windowNumber == n }), let v = w.contentView as? FixtureView else {
            emit(["ev": "noTarget", "op": op, "win": n]); return
        }
        let x = o["x"] as? Double ?? 0, y = o["y"] as? Double ?? 0
        let at = NSPoint(x: x, y: w.frame.height - y), t = ProcessInfo.processInfo.systemUptime
        func mouse(_ k: NSEvent.EventType) {
            if let e = NSEvent.mouseEvent(with: k, location: at, modifierFlags: [], timestamp: t, windowNumber: n,
                context: nil, eventNumber: 0, clickCount: 1, pressure: k == .leftMouseUp ? 0 : 1) { w.sendEvent(e) }
        }
        switch op {
        case "key":
            let s = o["text"] as? String ?? "", m = NSEvent.ModifierFlags(rawValue: UInt(o["mods"] as? Int ?? 0))
            if let e = NSEvent.keyEvent(with: o["down"] as? Bool == true ? .keyDown : .keyUp, location: .zero, modifierFlags: m,
                timestamp: t, windowNumber: n, context: nil, characters: s, charactersIgnoringModifiers: s, isARepeat: false,
                keyCode: 0) { w.sendEvent(e) }
        case "down": mouse(.leftMouseDown)
        case "up": mouse(.leftMouseUp)
        case "drag": mouse(.leftMouseDragged)
        case "scroll":
            if let c = CGEvent(scrollWheelEvent2Source: nil, units: .pixel, wheelCount: 1, wheel1: Int32(o["dy"] as? Double ?? 0),
                wheel2: 0, wheel3: 0), let e = NSEvent(cgEvent: c) { v.scrollWheel(with: e) }
        case "focus":
            w.orderFrontRegardless(); NSApp.activate(); w.makeKey()
            emit(["ev": "focus", "win": n, "isKey": w.isKeyWindow, "appActive": NSApp.isActive])
        case "resize":
            var f = w.frame; let top = f.maxY
            let c = w.contentRect(forFrameRect: NSRect(x: 0, y: 0, width: o["w"] as? Double ?? 0, height: o["h"] as? Double ?? 0))
            f.size = w.frameRect(forContentRect: NSRect(x: 0, y: 0, width: max(c.width, w.contentMinSize.width),
                height: max(c.height, w.contentMinSize.height))).size
            f.origin.y = top - f.height; w.setFrame(f, display: true)
            emit(["ev": "size", "win": n, "w": Int(w.frame.width), "h": Int(w.frame.height), "serial": o["serial"] as? Int ?? -1])
        case "close": w.performClose(nil)
        case "paste":
            pasteboard.clearContents(); pasteboard.setString(o["text"] as? String ?? "", forType: .string)
            emit(["ev": "pasted", "win": n, "text": pasteboard.string(forType: .string) ?? ""])
        case "copy":
            pasteboard.clearContents(); pasteboard.setString(o["text"] as? String ?? "", forType: .string)
            emit(["ev": "copied", "win": n, "text": pasteboard.string(forType: .string) ?? ""])
        // Test-only operations below.
        case "state":
            emit(["ev": "state", "win": n, "counter": Int(v.counter), "linkTicks": v.linkTicks, "t": nowNs(),
                "visible": w.occlusionState.contains(.visible), "mini": w.isMiniaturized, "hidden": NSApp.isHidden])
        case "cover":  // put the other window completely over this one
            guard let other = windows.first(where: { $0 !== w }) else { return }
            other.setFrame(w.frame.insetBy(dx: -40, dy: -40), display: true); other.order(.above, relativeTo: n)
            emit(["ev": "covered", "win": n, "counter": Int(v.counter), "contains": other.frame.contains(w.frame)])
        case "uncover":
            guard let other = windows.first(where: { $0 !== w }) else { return }
            other.setFrame(NSRect(origin: NSPoint(x: w.frame.maxX + 80, y: w.frame.minY), size: w.frame.size), display: true)
            emit(["ev": "uncovered", "win": n, "counter": Int(v.counter), "intersects": other.frame.intersects(w.frame)])
        case "minimize": w.miniaturize(nil)
        case "restore": w.deminiaturize(nil)
        case "hide": NSApp.hide(nil)
        case "unhide": NSApp.unhideWithoutActivation()
        case "title": w.title = o["text"] as? String ?? ""
        case "veto": veto = o["on"] as? Bool ?? false
        case "sheet":
            let s = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 360, height: 160), styleMask: [.titled], backing: .buffered, defer: false)
            s.title = "Darwinbox fixture sheet"; s.isReleasedWhenClosed = false; sheet = s
            w.beginSheet(s); emit(["ev": "sheet", "win": n, "sheetWin": s.windowNumber])
        case "endsheet": if let s = sheet { w.endSheet(s); s.close(); sheet = nil }
        case "menu":
            let m = NSMenu(title: "ctx"); m.addItem(withTitle: "Fixture item", action: nil, keyEquivalent: "")
            let stop = Timer(timeInterval: 1.5, repeats: false) { _ in m.cancelTracking() }
            RunLoop.main.add(stop, forMode: .common)
            m.popUp(positioning: nil, at: NSPoint(x: 100, y: 200), in: v); emit(["ev": "menuClosed", "win": n])
        default: emit(["ev": "unknownOp", "op": op])
        }
    }
}

/// Lets the 4K measurement window cover the whole display, menu bar included.
final class FixtureWindow: NSWindow {
    override func constrainFrameRect(_ r: NSRect, to s: NSScreen?) -> NSRect { r }
}

func runFixture(size: NSSize) -> Never {
    let app = NSApplication.shared, f = Fixture(size: size)
    app.setActivationPolicy(.accessory)  // no Dock icon, no menu bar takeover
    app.delegate = f
    withExtendedLifetime(f) { app.run() }
    exit(0)
}
