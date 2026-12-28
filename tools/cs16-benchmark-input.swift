import AppKit
import CoreGraphics
import Foundation

let arguments = CommandLine.arguments
guard arguments.count >= 2, let pid = Int32(arguments[1]) else { exit(2) }
let deadline = Date().addingTimeInterval(15)
var ready = false
while Date() < deadline {
    if let windows = CGWindowListCopyWindowInfo(.optionOnScreenOnly, kCGNullWindowID) as? [[String: Any]] {
        ready = windows.contains { window in
            guard (window[kCGWindowOwnerPID as String] as? Int32) == pid,
                  let bounds = window[kCGWindowBounds as String] as? [String: CGFloat]
            else { return false }
            return (bounds["Width"] ?? 0) > 400 && (bounds["Height"] ?? 0) > 300
        }
    }
    if ready { break }
    usleep(50000)
}
guard ready, let app = NSRunningApplication(processIdentifier: pid), app.activate() else { exit(1) }
let focusDeadline = Date().addingTimeInterval(3)
while !app.isActive && Date() < focusDeadline { usleep(50000) }
guard app.isActive else { exit(1) }
let eventSource = CGEventSource(stateID: .hidSystemState)
// No event may reach another app: the game must be the active app before
// every synthetic key or mouse event, and a mouse event (which goes to
// whatever is under the pointer) also needs the topmost window at its
// position to be the game's.
func gameOnTop(at point: CGPoint? = nil) -> Bool {
    guard app.isActive else { return false }
    guard let point = point else { return true }
    guard let windows = CGWindowListCopyWindowInfo(.optionOnScreenOnly, kCGNullWindowID) as? [[String: Any]] else { return false }
    for window in windows {
        guard (window[kCGWindowLayer as String] as? Int) == 0,
              let bounds = window[kCGWindowBounds as String] as? [String: CGFloat],
              CGRect(x: bounds["X"] ?? 0, y: bounds["Y"] ?? 0, width: bounds["Width"] ?? 0, height: bounds["Height"] ?? 0).contains(point)
        else { continue }
        return (window[kCGWindowOwnerPID as String] as? Int32) == pid
    }
    return false
}
func releaseAll() {
    // Key-ups go to the game only (postToPid), so they are safe when it lost focus.
    for code: CGKeyCode in [13, 1, 49, 15] {
        CGEvent(keyboardEventSource: eventSource, virtualKey: code, keyDown: false)?.postToPid(pid)
    }
}
func key(_ code: CGKeyCode, _ down: Bool) {
    if down && !gameOnTop() { releaseAll(); exit(1) }
    let event = CGEvent(keyboardEventSource: eventSource, virtualKey: code, keyDown: down)
    event?.flags = []
    event?.postToPid(pid)
}
if arguments.count >= 4 && arguments[2] == "--stress", let seconds = Double(arguments[3]) {
    let source = CGEventSource(stateID: .hidSystemState)
    if let windows = CGWindowListCopyWindowInfo(.optionOnScreenOnly, kCGNullWindowID) as? [[String: Any]],
       let window = windows.first(where: { ($0[kCGWindowOwnerPID as String] as? Int32) == pid && (($0[kCGWindowBounds as String] as? [String: CGFloat])?["Height"] ?? 0) > 300 }),
       let bounds = window[kCGWindowBounds as String] as? [String: CGFloat] {
        CGWarpMouseCursorPosition(CGPoint(x: (bounds["X"] ?? 0) + (bounds["Width"] ?? 0) / 2,
                                         y: (bounds["Y"] ?? 0) + (bounds["Height"] ?? 0) / 2))
    }
    // An even turn, one step each millisecond as a 1000 Hz mouse sends it, so that any
    // unevenness in the picture is the game's own.
    if arguments.contains("--turn") {
        let place = CGEvent(source: nil)?.location ?? .zero
        let turn = Thread {
            var base = mach_timebase_info_data_t()
            mach_timebase_info(&base)
            let step = 1_000_000 * UInt64(base.denom) / UInt64(base.numer)
            var policy = thread_time_constraint_policy_data_t(period: UInt32(step), computation: UInt32(step / 4),
                                                              constraint: UInt32(step / 2), preemptible: 1)
            _ = withUnsafeMutablePointer(to: &policy) {
                $0.withMemoryRebound(to: integer_t.self, capacity: 4) {
                    thread_policy_set(mach_thread_self(), UInt32(THREAD_TIME_CONSTRAINT_POLICY), $0, 4)
                }
            }
            var next = mach_absolute_time(), last = next, sent = 0, late = 0, longest: UInt64 = 0
            while true {
                next += step
                mach_wait_until(next)
                // looked at by the main thread before every key, too
                if sent % 64 == 0 && !app.isActive { continue }
                let event = CGEvent(mouseEventSource: source, mouseType: .mouseMoved, mouseCursorPosition: place, mouseButton: .left)
                event?.setIntegerValueField(.mouseEventDeltaX, value: 1)
                event?.post(tap: .cghidEventTap)
                let time = mach_absolute_time()
                if sent > 0 { longest = max(longest, time - last); late += time - last > 3 * step ? 1 : 0 }
                last = time
                sent += 1
                if sent % 5000 == 0 { print("turn: \(sent) steps sent, \(late) more than 3 ms apart, at most \(Double(longest) / Double(step)) ms") }
            }
        }
        turn.qualityOfService = .userInteractive
        turn.start()
    }
    let started = Date()
    var held: CGKeyCode = 13
    var tick = 0
    key(held, true)
    defer { key(13, false); key(49, false); key(1, false); key(15, false) }
    while Date().timeIntervalSince(started) < seconds {
        if !gameOnTop() { releaseAll(); exit(1) }
        let next: CGKeyCode = Int(Date().timeIntervalSince(started)) % 8 < 4 ? 13 : 1
        if next != held { key(held, false); held = next; key(held, true) }
        if tick % 8 == 0 { key(49, true); usleep(50000); key(49, false) }
        if tick % 24 == 0 { key(15, true); key(15, false) }
        let position = CGEvent(source: nil)?.location ?? .zero
        for type in [CGEventType.leftMouseDown, .leftMouseUp] {
            if !arguments.contains("--no-fire") {
                if !gameOnTop(at: position) { releaseAll(); exit(1) }
                CGEvent(mouseEventSource: source, mouseType: type, mouseCursorPosition: position, mouseButton: .left)?.post(tap: .cghidEventTap)
            }
            usleep(75000)
        }
        tick += 1
    }
} else {
    for value in arguments.dropFirst(2) {
        guard let code = CGKeyCode(value) else { exit(2) }
        key(code, true); usleep(50000); key(code, false); usleep(500000)
    }
}
