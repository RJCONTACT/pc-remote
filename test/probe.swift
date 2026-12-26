// Prints what the Mac test needs to check: "x y", or the text in the focused box
import AppKit
if CommandLine.arguments.count > 1 {
    var v: CFTypeRef?, t: CFTypeRef?
    if let a = NSWorkspace.shared.frontmostApplication { AXUIElementCopyAttributeValue(AXUIElementCreateApplication(a.processIdentifier), "AXFocusedUIElement" as CFString, &v) }
    if let e = v { AXUIElementCopyAttributeValue(e as! AXUIElement, "AXValue" as CFString, &t) }
    print(t as? String ?? "nothing focused in \(NSWorkspace.shared.frontmostApplication?.localizedName ?? "?")")
} else { let p = CGEvent(source: nil)!.location; print(Int(p.x), Int(p.y)) }
