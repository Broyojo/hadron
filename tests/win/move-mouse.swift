// movemouse <x> <y> <seconds> <move|drag>: move the pointer in a small circle around (x, y) at 1 kHz.
import CoreGraphics
import Foundation
let a = CommandLine.arguments
let cx = Double(a[1])!, cy = Double(a[2])!, secs = Double(a[3])!, drag = a[4] == "drag"
let start = Date(); var i = 0.0
if drag { CGEvent(mouseEventSource: nil, mouseType: .leftMouseDown, mouseCursorPosition: CGPoint(x: cx + 40, y: cy), mouseButton: .left)!.post(tap: .cghidEventTap) }
while Date().timeIntervalSince(start) < secs {
    let p = CGPoint(x: cx + 40 * cos(i / 100), y: cy + 40 * sin(i / 100))
    let e = CGEvent(mouseEventSource: nil, mouseType: drag ? .leftMouseDragged : .mouseMoved, mouseCursorPosition: p, mouseButton: .left)!
    e.setIntegerValueField(.mouseEventDeltaX, value: Int64(-sin(i / 100) * 0.4 * 4))
    e.setIntegerValueField(.mouseEventDeltaY, value: Int64(cos(i / 100) * 0.4 * 4))
    e.post(tap: .cghidEventTap)
    i += 1; usleep(1000)
}
if drag { CGEvent(mouseEventSource: nil, mouseType: .leftMouseUp, mouseCursorPosition: CGPoint(x: cx + 40, y: cy), mouseButton: .left)!.post(tap: .cghidEventTap) }
print("posted \(Int(i)) events")
