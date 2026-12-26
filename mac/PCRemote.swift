// PC Remote - Mac side. The same job as pc/pcremote.c: it listens on your home network and turns
// messages from the phone into mouse and keyboard input. The messages are identical, so one phone app fits both.
//
// Figma analogy: the phone app is the design, this file is the prototype wiring.
import SwiftUI
import AppKit
import ApplicationServices
import Carbon.HIToolbox
import CommonCrypto
import CryptoKit
import ServiceManagement
import SystemConfiguration

let port: UInt16 = 48765
let store = UserDefaults.standard

// MARK: - Input

/// Everything here is called with Server.lock held, so one message is handled at a time.
final class Input {
    private let source = CGEventSource(stateID: .hidSystemState)
    private var held = [false, false, false]              // left, right, middle: pressed by the phone right now
    private var lastDown = (time: 0.0, at: CGPoint.zero, button: -1, count: 0)

    init() { source?.localEventsSuppressionInterval = 0 }  // your own mouse keeps working while the phone is used

    // Screens: each one is a Frame placed on one big canvas, measured from the top left
    func screens() -> [CGRect] {
        var ids = [CGDirectDisplayID](repeating: 0, count: 8), n: UInt32 = 0
        CGGetActiveDisplayList(8, &ids, &n)
        return ids.prefix(Int(n)).map(CGDisplayBounds).sorted { ($0.minX, $0.minY) < ($1.minX, $1.minY) }
    }
    static func canvas(_ s: [CGRect]) -> CGRect { s.dropFirst().reduce(s.first ?? .zero) { $0.union($1) } }

    /// Screens of different sizes leave empty corners on the canvas: snap to the nearest screen
    private func onScreen(_ p: CGPoint, _ all: [CGRect]) -> CGPoint {
        func snap(_ r: CGRect) -> CGPoint { CGPoint(x: min(max(p.x, r.minX), r.maxX - 1), y: min(max(p.y, r.minY), r.maxY - 1)) }
        func far(_ q: CGPoint) -> CGFloat { hypot(q.x - p.x, q.y - p.y) }
        return all.map(snap).min { far($0) < far($1) } ?? p
    }
    private var here: CGPoint { CGEvent(source: nil)?.location ?? .zero }

    private func move(to target: CGPoint, _ all: [CGRect]) {
        let from = here, p = onScreen(target, all)
        let (type, button): (CGEventType, CGMouseButton) = held[0] ? (.leftMouseDragged, .left)
            : held[1] ? (.rightMouseDragged, .right) : held[2] ? (.otherMouseDragged, .center) : (.mouseMoved, .left)
        guard let e = CGEvent(mouseEventSource: source, mouseType: type, mouseCursorPosition: p, mouseButton: button) else { return }
        e.setIntegerValueField(.mouseEventDeltaX, value: Int64(p.x - from.x))
        e.setIntegerValueField(.mouseEventDeltaY, value: Int64(p.y - from.y))
        e.post(tap: .cghidEventTap)
    }
    func point(screen: Int, _ nx: Double, _ ny: Double) {
        let all = screens(); guard !all.isEmpty else { return }
        let r = screen >= 1 && screen <= all.count ? all[screen - 1] : Input.canvas(all), half = r.width / 2
        let x = min(max(r.midX + nx * half, r.minX), r.maxX - 1), y = min(max(r.midY + ny * half, r.minY), r.maxY - 1)
        move(to: CGPoint(x: x, y: y), all)
    }
    func nudge(_ dx: Int, _ dy: Int) { let p = here; move(to: CGPoint(x: p.x + Double(dx), y: p.y + Double(dy)), screens()) }

    func button(_ b: Int, _ down: Bool) {
        guard (0...2).contains(b), held[b] != down else { return }
        held[b] = down
        let p = here, now = ProcessInfo.processInfo.systemUptime
        if down {                                         // macOS wants to be told that this is click 2 of a double click
            let again = b == lastDown.button && now - lastDown.time < NSEvent.doubleClickInterval
                && hypot(p.x - lastDown.at.x, p.y - lastDown.at.y) < 5
            lastDown = (now, p, b, again ? lastDown.count + 1 : 1)
        }
        let types: [[CGEventType]] = [[.leftMouseUp, .leftMouseDown], [.rightMouseUp, .rightMouseDown], [.otherMouseUp, .otherMouseDown]]
        let e = CGEvent(mouseEventSource: source, mouseType: types[b][down ? 1 : 0], mouseCursorPosition: p,
                        mouseButton: [.left, .right, .center][b])
        e?.setIntegerValueField(.mouseEventClickState, value: Int64(max(1, lastDown.count)))
        e?.post(tap: .cghidEventTap)
    }
    func releaseAll() { for b in 0..<3 { button(b, false) } }

    /// The phone counts as Windows does (120 = one notch). That is about 100 points of scrolling.
    func scroll(_ v: Int, _ h: Int) {
        CGEvent(scrollWheelEvent2Source: source, units: .pixel, wheelCount: 2,
                wheel1: Int32(Double(v) * 0.8), wheel2: Int32(Double(-h) * 0.8), wheel3: 0)?.post(tap: .cghidEventTap)
    }

    func key(_ code: Int, _ flags: CGEventFlags = []) {
        for down in [true, false] {
            let e = CGEvent(keyboardEventSource: source, virtualKey: CGKeyCode(code), keyDown: down)
            e?.flags = flags
            e?.post(tap: .cghidEventTap)
        }
    }
    /// Shortcuts go by letter, and letters sit on different keys on other keyboard layouts
    private func letter(_ c: String) -> Int {
        var found = ["a": kVK_ANSI_A, "c": kVK_ANSI_C, "v": kVK_ANSI_V, "z": kVK_ANSI_Z, "l": kVK_ANSI_L, "q": kVK_ANSI_Q, "[": kVK_ANSI_LeftBracket][c] ?? 0
        let find = {
            guard let s = TISCopyCurrentASCIICapableKeyboardLayoutInputSource()?.takeRetainedValue(),
                  let raw = TISGetInputSourceProperty(s, kTISPropertyUnicodeKeyLayoutData) else { return }
            let data = Unmanaged<CFData>.fromOpaque(raw).takeUnretainedValue() as Data
            data.withUnsafeBytes { b in
                guard let layout = b.bindMemory(to: UCKeyboardLayout.self).baseAddress else { return }
                for k in 0..<50 {
                    var dead: UInt32 = 0, n = 0, out = [UniChar](repeating: 0, count: 4)
                    UCKeyTranslate(layout, UInt16(k), UInt16(kUCKeyActionDown), 0, UInt32(LMGetKbdType()), 1, &dead, 4, &n, &out)
                    if String(utf16CodeUnits: out, count: n) == c { found = k; return }
                }
            }
        }
        if Thread.isMainThread { find() } else { DispatchQueue.main.sync(execute: find) }   // Apple allows this only there
        return found
    }
    /// Volume and play are "media keys", which macOS sends as a different kind of event
    private func media(_ k: Int) {
        for state in [0xA, 0xB] {                          // down, up
            NSEvent.otherEvent(with: .systemDefined, location: .zero, modifierFlags: .init(rawValue: UInt(state) << 8), timestamp: 0,
                               windowNumber: 0, context: nil, subtype: 8, data1: k << 16 | state << 8, data2: -1)?.cgEvent?.post(tap: .cghidEventTap)
        }
    }
    private func open(_ paths: String...) {
        if let p = paths.first(where: { FileManager.default.fileExists(atPath: $0) }) { NSWorkspace.shared.open(URL(fileURLWithPath: p)) }
    }

    /// The same numbers as KEYS in pcremote.c, with what a Mac calls each one
    func press(_ k: Int) {
        switch k {
        case 0: key(kVK_UpArrow)
        case 1: key(kVK_DownArrow)
        case 2: key(kVK_LeftArrow)
        case 3: key(kVK_RightArrow)
        case 4: key(kVK_Return)
        case 5: key(letter("["), .maskCommand)             // Back, in Safari, Chrome and Finder
        case 6: open("/System/Applications/Apps.app", "/System/Applications/Launchpad.app")
        case 7: open("/System/Applications/Mission Control.app")
        case 8: key(kVK_Escape)
        case 9: media(7)
        case 10: media(1)
        case 11: media(0)
        case 12: media(16)
        case 13: key(kVK_Tab)
        case 14: key(letter("a"), .maskCommand)
        case 15: key(letter("c"), .maskCommand)
        case 16: key(letter("v"), .maskCommand)
        case 17: key(letter("z"), .maskCommand)
        case 18: key(letter("l"), .maskCommand)
        case 19: key(kVK_ForwardDelete)
        case 20: key(kVK_Delete)
        default: break
        }
    }
    func type(_ text: String) {
        for c in text {
            if c == "\r\n" || c == "\n" { key(kVK_Return); continue }
            if c == "\t" { key(kVK_Tab); continue }
            let units = String(c).unicodeScalars.filter { $0.value >= 32 && $0.value != 127 && $0.value != 0x200B }.flatMap { Array(String($0).utf16) }
            guard !units.isEmpty else { continue }
            for down in [true, false] {
                let e = CGEvent(keyboardEventSource: source, virtualKey: 0, keyDown: down)
                e?.flags = []
                e?.keyboardSetUnicodeString(stringLength: units.count, unicodeString: units)
                e?.post(tap: .cghidEventTap)
            }
        }
    }
    func lock() { key(letter("q"), [.maskCommand, .maskControl]) }
    func sleep() { _ = try? Process.run(URL(fileURLWithPath: "/usr/bin/pmset"), arguments: ["sleepnow"]) }
}

// MARK: - Text box detection
// Runs only just after the phone clicks or presses a key, never in a loop, so it costs nothing when idle.

/// 0 = not a text box, 1 = text box, 2 = password box
func textBox() -> Int {
    func get(_ e: AXUIElement, _ a: String) -> CFTypeRef? { var v: CFTypeRef?; return AXUIElementCopyAttributeValue(e, a as CFString, &v) == .success ? v : nil }
    var focus: CFTypeRef?
    if let app = NSWorkspace.shared.frontmostApplication {
        let a = AXUIElementCreateApplication(app.processIdentifier)
        AXUIElementSetMessagingTimeout(a, 1)
        AXUIElementSetAttributeValue(a, "AXManualAccessibility" as CFString, kCFBooleanTrue)   // Chrome-based apps describe themselves only when asked
        focus = get(a, kAXFocusedUIElementAttribute)
    }
    if focus == nil { focus = get(AXUIElementCreateSystemWide(), kAXFocusedUIElementAttribute) }
    guard let f = focus, CFGetTypeID(f) == AXUIElementGetTypeID() else { return 0 }
    let e = f as! AXUIElement
    AXUIElementSetMessagingTimeout(e, 1)
    guard let role = get(e, kAXRoleAttribute) as? String, ["AXTextField", "AXTextArea", "AXComboBox"].contains(role) else { return 0 }
    var can: DarwinBoolean = false
    AXUIElementIsAttributeSettable(e, kAXValueAttribute as CFString, &can)
    guard can.boolValue, get(e, kAXEnabledAttribute) as? Bool ?? true else { return 0 }
    return get(e, kAXSubroleAttribute) as? String == "AXSecureTextField" ? 2 : 1
}

// MARK: - The encrypted connection

/// AES-GCM both ways, each with its own key and a counter
final class Channel {
    let fd: Int32
    private let rx, tx: SymmetricKey
    private var rn: UInt64 = 0, tn: UInt64 = 0
    private let sending = NSLock()
    init(fd: Int32, rx: SymmetricKey, tx: SymmetricKey) { self.fd = fd; self.rx = rx; self.tx = tx }

    private static func nonce(_ n: UInt64) -> AES.GCM.Nonce {
        try! AES.GCM.Nonce(data: [0, 0, 0, 0] + withUnsafeBytes(of: n.bigEndian, Array.init))
    }
    @discardableResult func send(_ text: String) -> Bool {
        sending.lock(); defer { sending.unlock() }
        guard let box = try? AES.GCM.seal(Array(text.utf8), using: tx, nonce: Channel.nonce(tn)) else { return false }
        tn += 1
        let n = box.ciphertext.count + 16
        return sendAll(fd, [UInt8(n >> 8), UInt8(n & 255)] + box.ciphertext + box.tag)
    }
    func open(_ frame: [UInt8]) -> [UInt8]? {
        defer { rn += 1 }
        guard let box = try? AES.GCM.SealedBox(nonce: Channel.nonce(rn), ciphertext: frame.dropLast(16), tag: frame.suffix(16)),
              let d = try? AES.GCM.open(box, using: rx) else { return nil }
        return Array(d)
    }
}
func sendAll(_ fd: Int32, _ b: [UInt8]) -> Bool {
    var at = 0
    while at < b.count {
        let n = b.withUnsafeBytes { Darwin.send(fd, $0.baseAddress! + at, b.count - at, 0) }
        if n <= 0 { return false }
        at += n
    }
    return true
}
func receive(_ fd: Int32, _ count: Int) -> [UInt8]? {
    var b = [UInt8](repeating: 0, count: count), at = 0
    while at < count {
        let n = b.withUnsafeMutableBytes { recv(fd, $0.baseAddress! + at, count - at, 0) }
        if n <= 0 { return nil }
        at += n
    }
    return b
}
func address(_ ip: UInt32, _ port: UInt16) -> sockaddr_in {
    var a = sockaddr_in()
    a.sin_len = UInt8(MemoryLayout<sockaddr_in>.size); a.sin_family = sa_family_t(AF_INET)
    a.sin_port = port.bigEndian; a.sin_addr.s_addr = ip
    return a
}
func withAddress<T>(_ a: inout sockaddr_in, _ f: (UnsafeMutablePointer<sockaddr>, inout socklen_t) -> T) -> T {
    var n = socklen_t(MemoryLayout<sockaddr_in>.size)
    return withUnsafeMutablePointer(to: &a) { $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { f($0, &n) } }
}

final class Server {
    var changed: () -> Void = {}                           // tells the window to refresh
    private let lock = NSRecursiveLock()                   // protects everything below
    private let input = Input()
    private var master = SymmetricKey(size: .bits256)
    private var active: Channel?                           // the one phone in control
    private var clients = 0
    private(set) var peer: String?
    private(set) var code = ""
    private let id: String
    private let looks = DispatchQueue(label: "look")
    private var lookNo = 0
    let name = ((SCDynamicStoreCopyComputerName(nil, nil) as String?) ?? "Mac").replacingOccurrences(of: "\t", with: " ")

    init() { id = Server.setting("Id", 16, fresh: false); newCode(fresh: false) }

    // Settings
    private static func setting(_ key: String, _ n: Int, fresh: Bool) -> String {
        if !fresh, let v = store.string(forKey: key), v.count == n { return v }
        let set = Array("ABCDEFGHJKLMNPQRSTUVWXYZ23456789")   // 32 letters, no 0 O 1 I
        var random = SystemRandomNumberGenerator()
        let v = String((0..<n).map { _ in set[Int(random.next() & 31)] })
        store.set(v, forKey: key)
        return v
    }
    func newCode(fresh: Bool) {
        let c = Server.setting("Code", 8, fresh: fresh), salt = Array("pc-remote-v1".utf8)
        var k = [UInt8](repeating: 0, count: 32)
        CCKeyDerivationPBKDF(CCPBKDFAlgorithm(kCCPBKDF2), c, 8, salt, salt.count, CCPseudoRandomAlgorithm(kCCPRFHmacAlgSHA256), 100_000, &k, 32)
        lock.lock(); defer { lock.unlock() }
        master = SymmetricKey(data: k); code = c
        if fresh, let a = active { shutdown(a.fd, SHUT_RDWR) }
    }

    // Listening
    func start() -> Bool {
        let s = socket(AF_INET, SOCK_STREAM, 0), u = socket(AF_INET, SOCK_DGRAM, 0)
        var yes: Int32 = 1, a = address(INADDR_ANY, port)
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &yes, 4)   // reopen at once after quitting
        guard withAddress(&a, { bind(s, $0, $1) }) == 0, listen(s, 8) == 0, withAddress(&a, { bind(u, $0, $1) }) == 0 else { return false }
        Thread.detachNewThread { [self] in
            while true {
                let c = accept(s, nil, nil)
                if c < 0 { usleep(200_000); continue }
                lock.lock(); let full = clients >= 16; if !full { clients += 1 }; lock.unlock()
                if full { close(c) } else { Thread.detachNewThread { self.serve(c) } }
            }
        }
        // Answers "is there a computer here?" so you never have to type an address
        Thread.detachNewThread { [self] in
            let reply = Array("PCR1!\t\(id)\t\(name)".utf8)
            var b = [UInt8](repeating: 0, count: 64)
            while true {
                var from = sockaddr_in()
                withAddress(&from) { p, n in
                    let got = recvfrom(u, &b, 64, 0, p, &n)
                    if got < 0 { usleep(50_000) } else if got == 5, b.prefix(5).elementsEqual("PCR1?".utf8) { _ = sendto(u, reply, reply.count, 0, p, n) }
                }
            }
        }
        return true
    }

    /// 0 = fine, 1 = locked, 2 = not allowed to control this Mac yet. A Mac adds 10, which is how the phone knows it is one.
    private func blocked() -> Int {
        let s = CGSessionCopyCurrentDictionary() as? [String: Any]
        if s?["CGSSessionScreenIsLocked"] as? Bool == true { return 11 }
        return AXIsProcessTrusted() ? 10 : 12
    }
    private func info(_ kind: String) -> String {
        let all = input.screens(), size = { (r: CGRect) in "\(Int(r.width)),\(Int(r.height))" }
        return ([kind, name, String(blocked()), size(Input.canvas(all))] + all.map(size)).joined(separator: "\t")
    }

    private func serve(_ fd: Int32) {
        var one: Int32 = 1, wait = timeval(tv_sec: 5, tv_usec: 0)   // the phone pings every 1.5 s
        setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, 4)
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, 4)
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &wait, socklen_t(MemoryLayout<timeval>.size))
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &wait, socklen_t(MemoryLayout<timeval>.size))
        var mine: Channel?
        defer {
            lock.lock()
            if let m = mine, active === m { input.releaseAll(); active = nil; peer = nil }   // never leave a click stuck down
            clients -= 1
            close(fd)
            lock.unlock()
            if mine != nil { DispatchQueue.main.async(execute: changed) }
        }
        guard let hi = receive(fd, 20), hi.prefix(4).elementsEqual("PCR1".utf8) else { return }
        let me = Array("PCR1".utf8) + (0..<16).map { _ in UInt8.random(in: 0...255) }
        guard sendAll(fd, me) else { return }
        lock.lock(); let secret = master; lock.unlock()
        func derive(_ label: String) -> SymmetricKey {
            SymmetricKey(data: Data(HMAC<SHA256>.authenticationCode(for: Array(label.utf8) + hi.dropFirst(4) + me.dropFirst(4), using: secret)))
        }
        let ch = Channel(fd: fd, rx: derive("c2s"), tx: derive("s2c"))
        while true {
            guard let l = receive(fd, 2) else { return }
            let n = Int(l[0]) << 8 | Int(l[1])
            guard n >= 17, n <= 9000, mine != nil || n == 18, let frame = receive(fd, n) else { return }   // the first message has one valid size
            guard let m = ch.open(frame) else {
                if mine == nil { Thread.sleep(forTimeInterval: 1); _ = sendAll(fd, [0, 0]) }   // wrong pairing code
                return
            }
            if mine == nil {
                guard m[0] == UInt8(ascii: "H") else { return }
                var a = sockaddr_in(), text = [CChar](repeating: 0, count: 64)
                _ = withAddress(&a) { getpeername(fd, $0, &$1) }
                inet_ntop(AF_INET, &a.sin_addr, &text, 64)
                lock.lock()
                guard secret == master else { lock.unlock(); return }   // the code was changed while this phone was joining
                let old = active
                input.releaseAll(); active = ch; mine = ch; peer = String(cString: text)
                lock.unlock()
                old?.send("G")                              // newest phone wins; tell the old one
                DispatchQueue.main.async(execute: changed)
                guard ch.send(info("W")) else { return }
                continue
            }
            if m[0] == UInt8(ascii: "P") { guard ch.send(info("O")) else { return }; continue }
            lock.lock()
            if active === ch { handle(m) }                 // replaced: ignore it until it hangs up
            lock.unlock()
        }
    }

    /// One message from the phone -> one action on the Mac
    private func handle(_ m: [UInt8]) {
        func i16(_ i: Int) -> Int { Int(Int16(bitPattern: UInt16(m[i]) << 8 | UInt16(m[i + 1]))) }
        func i32(_ i: Int) -> Double { Double(Int32(bitPattern: UInt32(m[i]) << 24 | UInt32(m[i + 1]) << 16 | UInt32(m[i + 2]) << 8 | UInt32(m[i + 3]))) }
        switch (Character(UnicodeScalar(m[0])), m.count) {
        case ("M", 10): input.point(screen: Int(m[1]), i32(2) / 1e6, i32(6) / 1e6)
        case ("R", 5): input.nudge(i16(1), i16(3))
        case ("B", 3): input.button(Int(m[1]), m[2] != 0); if m[1] == 0 && m[2] == 0 { lookSoon() }
        case ("S", 5): input.scroll(i16(1), i16(3))
        case ("K", 2): input.press(Int(m[1])); if m[1] < 9 || m[1] == 13 || m[1] == 18 { lookSoon() }
        case ("T", _):
            input.type(String(decoding: m.dropFirst(), as: UTF8.self))
            if m.contains(10) { lookSoon() }
        case ("D", 3): for _ in 0..<max(0, min(i16(1), 4000)) { input.press(20) }
        case ("X", _): input.releaseAll()
        case ("Z", 2):
            input.releaseAll()
            if m[1] == 0 { input.lock() } else if m[1] == 1 { input.sleep() }
        default: break
        }
    }

    /// Waits for things to settle, then looks twice: web pages can be slow to move focus
    private func lookSoon() {
        lookNo += 1; let no = lookNo; var was = -1
        for delay in [0.3, 0.8] {
            looks.asyncAfter(deadline: .now() + delay) { [self] in
                lock.lock(); let current = no == lookNo, a = active; lock.unlock()
                guard current, let a else { return }       // another click restarted the wait
                let now = textBox()
                if now != was { a.send("E\(now)") }
                was = now
            }
        }
    }
}

/// This Mac's address on the network
func myAddress() -> String {
    let u = socket(AF_INET, SOCK_DGRAM, 0); defer { close(u) }
    var to = address(inet_addr("8.8.8.8"), 9), me = sockaddr_in(), text = [CChar](repeating: 0, count: 64)
    guard withAddress(&to, { connect(u, $0, $1) }) == 0, withAddress(&me, { getsockname(u, $0, &$1) }) == 0 else { return "No network" }
    inet_ntop(AF_INET, &me.sin_addr, &text, 64)             // connect on UDP sends nothing
    return String(cString: text)
}

// MARK: - Window and menu bar icon

final class Model: ObservableObject {
    let server = Server()
    @Published var title = ""
    @Published var code = ""
    @Published var ip = ""
    @Published var allowed = true
    @Published var atLogin = false
    func refresh() {
        let t = server.peer.map { "Phone connected (\($0))" } ?? "Waiting for your phone"
        let c = server.code.prefix(4) + " " + server.code.suffix(4), i = myAddress(), ok = AXIsProcessTrusted()
        let login = SMAppService.mainApp.status == .enabled
        if t != title { title = t }; if c != code { code = String(c) }; if i != ip { ip = i }
        if ok != allowed { allowed = ok }; if login != atLogin { atLogin = login }
    }
    func setLogin(_ on: Bool) {
        do { if on { try SMAppService.mainApp.register() } else { try SMAppService.mainApp.unregister() } }
        catch { let a = NSAlert(); a.messageText = "Couldn’t change Open at Login"; a.informativeText = "Move PC Remote to the Applications folder and try again."; a.runModal() }
        refresh()
    }
    func newCode() {
        let a = NSAlert()
        a.messageText = "Make a new code?"
        a.informativeText = "Your phone will need the new code to connect again."
        a.addButton(withTitle: "Make New Code"); a.addButton(withTitle: "Cancel")
        if a.runModal() == .alertFirstButtonReturn { server.newCode(fresh: true); refresh() }
    }
    func allow() {
        AXIsProcessTrustedWithOptions([kAXTrustedCheckOptionPrompt.takeUnretainedValue() as String: true] as CFDictionary)
        NSWorkspace.shared.open(URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility")!)
    }
}

/// Apple's own controls and text styles, so it follows light, dark and accessibility settings by itself.
/// Solid surfaces only: no materials.
struct MainView: View {
    @ObservedObject var model: Model
    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text(model.title).font(.title2.weight(.semibold)).accessibilityAddTraits(.isHeader)
            card {
                Text("Pairing code").foregroundStyle(.secondary)
                Text(model.code).font(.system(size: 40, weight: .semibold)).foregroundStyle(.blue).textSelection(.enabled)
                Text("This Mac’s address: \(model.ip)").textSelection(.enabled)
            }
            if !model.allowed {
                card {
                    Text("Let PC Remote control this Mac").fontWeight(.semibold)
                    Text("In System Settings, under Privacy & Security, open Accessibility and turn on PC Remote.")
                        .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
                    Button("Open System Settings…", action: model.allow).buttonStyle(.borderedProminent).tint(.blue).padding(.top, 4)
                }
            }
            Text("Open PC Remote on your phone and type the code once. Both must be on the same router.\n\nIf macOS asks about incoming connections, allow them. Closing this window keeps the remote running in the menu bar.")
                .foregroundStyle(.secondary).fixedSize(horizontal: false, vertical: true)
            HStack {
                Toggle("Open at Login", isOn: Binding(get: { model.atLogin }, set: model.setLogin)).toggleStyle(.checkbox)
                Spacer()
                Button("New Code…", action: model.newCode)
            }.padding(.top, 6)
        }
        .padding(20).frame(width: 400).background(Color(nsColor: .windowBackgroundColor))
    }
    private func card<C: View>(@ViewBuilder _ content: () -> C) -> some View {
        VStack(alignment: .leading, spacing: 4, content: content)
            .padding(12).frame(maxWidth: .infinity, alignment: .leading)
            .background(RoundedRectangle(cornerRadius: 10, style: .continuous).fill(Color.primary.opacity(0.05)))
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate, NSMenuDelegate {
    private let model = Model()
    private var window: NSWindow!, item: NSStatusItem!, timer: Timer?

    func applicationDidFinishLaunching(_ n: Notification) {
        let e = NSAppleEventManager.shared().currentAppleEvent
        let atLogin = e?.paramDescriptor(forKeyword: AEKeyword(keyAEPropData))?.enumCodeValue == OSType(keyAELaunchedAsLogInItem)
        guard model.server.start() else {
            let a = NSAlert(); a.messageText = "Port 48765 is already in use"; a.informativeText = "Another program is using it, or PC Remote is already open. Close it and try again."
            a.runModal(); NSApp.terminate(nil); return
        }
        model.server.changed = { [weak self] in self?.refresh() }
        let host = NSHostingController(rootView: MainView(model: model))
        host.sizingOptions = .preferredContentSize             // the window fits its content, like Hug contents
        window = NSWindow(contentViewController: host)
        window.title = "PC Remote"; window.styleMask = [.titled, .closable, .miniaturizable]; window.isReleasedWhenClosed = false
        item = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
        let menu = NSMenu(); menu.delegate = self
        menu.addItem(withTitle: "", action: nil, keyEquivalent: "")
        menu.addItem(.separator())
        menu.addItem(withTitle: "Open PC Remote", action: #selector(show), keyEquivalent: "").target = self
        menu.addItem(withTitle: "Quit PC Remote", action: #selector(NSApplication.terminate), keyEquivalent: "q")
        item.menu = menu
        mainMenu(); refresh()
        timer = .scheduledTimer(withTimeInterval: 2, repeats: true) { [weak self] _ in if self?.window.isVisible == true { self?.model.refresh() } }
        timer?.tolerance = 1
        window.center()
        if !atLogin { show() }
    }
    private func refresh() {
        model.refresh()
        let on = model.server.peer != nil
        item.button?.image = NSImage(systemSymbolName: on ? "cursorarrow.rays" : "cursorarrow", accessibilityDescription: on ? "PC Remote, phone connected" : "PC Remote, waiting for phone")
    }
    func menuNeedsUpdate(_ menu: NSMenu) { refresh(); menu.items[0].title = model.title }
    @objc private func show() { model.refresh(); NSApp.activate(ignoringOtherApps: true); window.makeKeyAndOrderFront(nil) }
    func applicationShouldHandleReopen(_ a: NSApplication, hasVisibleWindows: Bool) -> Bool { show(); return true }

    /// Not visible for a menu bar app, but it makes Command-W, Command-C and Command-Q work
    private func mainMenu() {
        let bar = NSMenu()
        for (title, action, k) in [("Close", #selector(NSWindow.performClose), "w"), ("Copy", #selector(NSText.copy(_:)), "c"), ("Quit", #selector(NSApplication.terminate), "q")] {
            let top = NSMenuItem(), m = NSMenu(title: title)
            m.addItem(withTitle: title, action: action, keyEquivalent: k); top.submenu = m; bar.addItem(top)
        }
        NSApp.mainMenu = bar
    }
}

@main struct Main {
    static let delegate = AppDelegate()
    static func main() {
        NSApplication.shared.delegate = delegate
        NSApplication.shared.setActivationPolicy(.accessory)   // lives in the menu bar, not the Dock
        NSApplication.shared.run()
    }
}
