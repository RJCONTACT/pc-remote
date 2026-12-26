// A plain text window in the middle of the screen, always on top, for the Mac test to click and type in
import AppKit
let app = NSApplication.shared
app.setActivationPolicy(.regular)
// Copy, paste, select all and undo reach a Mac app through its Edit menu
let bar = NSMenu(), item = NSMenuItem(), edit = NSMenu(title: "Edit")
for (t, s, k) in [("Undo", "undo:", "z"), ("Copy", "copy:", "c"), ("Paste", "paste:", "v"), ("Select All", "selectAll:", "a")] {
    edit.addItem(withTitle: t, action: Selector((s)), keyEquivalent: k)
}
bar.addItem(NSMenuItem()); bar.addItem(item); item.submenu = edit
bar.items[0].submenu = NSMenu()
app.mainMenu = bar
let w = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 700, height: 400), styleMask: [.titled], backing: .buffered, defer: false)
let v = NSTextView(frame: NSRect(x: 0, y: 0, width: 700, height: 400))
v.allowsUndo = true; v.isRichText = false; v.font = .systemFont(ofSize: 24)
v.isAutomaticSpellingCorrectionEnabled = false; v.isAutomaticTextReplacementEnabled = false; v.isAutomaticTextCompletionEnabled = false
w.title = "Test pad"; w.contentView = v; w.level = .floating
w.setFrameOrigin(NSPoint(x: NSScreen.main!.frame.midX - 350, y: NSScreen.main!.frame.midY - 200))
w.makeKeyAndOrderFront(nil)
app.activate(ignoringOtherApps: true)
app.run()
