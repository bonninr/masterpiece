// mouse size | list <pid> | click <x> <y>: the screen, the windows front to back, a press of the left button
import Cocoa
let a = CommandLine.arguments
func post(_ t: CGEventType, _ p: CGPoint) { CGEvent(mouseEventSource: nil, mouseType: t, mouseCursorPosition: p, mouseButton: .left)?.post(tap: .cghidEventTap) }
if a[1] == "size" { let r = CGDisplayBounds(CGMainDisplayID()); print(Int(r.width), Int(r.height)) }
if a[1] == "click" {
  let p = CGPoint(x: Double(a[2])!, y: Double(a[3])!)
  post(.mouseMoved, p); usleep(200_000); post(.leftMouseDown, p); usleep(90_000); post(.leftMouseUp, p); usleep(150_000)
}
if a[1] == "list" {
  let all = CGWindowListCopyWindowInfo([.optionOnScreenOnly, .excludeDesktopElements], kCGNullWindowID) as? [[String: Any]] ?? []
  for w in all {
    let b = w[kCGWindowBounds as String] as? [String: Any] ?? [:]
    func n(_ k: String) -> Int { Int((b[k] as? NSNumber)?.doubleValue ?? 0) }
    let layer = (w[kCGWindowLayer as String] as? NSNumber)?.intValue ?? 0, pid = (w[kCGWindowOwnerPID as String] as? NSNumber)?.intValue ?? 0
    if layer >= 20 && layer != 101 { continue }
    print("\(pid)|\(layer)|\(n("X"))|\(n("Y"))|\(n("Width"))|\(n("Height"))|\(w[kCGWindowOwnerName as String] as? String ?? "")|\(w[kCGWindowName as String] as? String ?? "")")
  }
}
