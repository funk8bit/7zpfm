// The suite's interface checks for macOS: uitests FOLDER PROGRAM 7Z, built and
// run by tests/run uitests.
//
// PROGRAM, the executable in a built 7zpfm.app, is worked with keys and the
// mouse as a person does, on the real screen, since macOS has no private one.
// FOLDER is on a disk image of its own, so that what goes to the Trash goes to
// that disk's; the settings and temporary files are there too. The controls are
// found through accessibility; what they did is read from the files, or from
// the window's controls, never from a picture. No key is sent unless 7zpfm is
// in front. Prints one line per check, as actions.cpp does, and exits 1 if any
// failed.
import AppKit
import ApplicationServices
import Carbon.HIToolbox

struct Problem: Error { let text: String }

// Accessibility, read plainly.

typealias Node = AXUIElement

func attribute(_ node: Node, _ name: String) -> CFTypeRef? {
    var value: CFTypeRef?
    return AXUIElementCopyAttributeValue(node, name as CFString, &value) == .success ? value : nil
}
func words(_ node: Node, _ name: String) -> String { attribute(node, name) as? String ?? "" }
func nodes(_ node: Node, _ name: String) -> [Node] { attribute(node, name) as? [Node] ?? [] }
func box(_ node: Node) -> CGRect {
    var rect = CGRect.zero
    if let value = attribute(node, "AXFrame") { AXValueGetValue(value as! AXValue, .cgRect, &rect) }
    return rect
}
func walk(_ node: Node, _ visit: (Node) -> Bool) -> Node? {
    if visit(node) { return node }
    for child in nodes(node, "AXChildren").prefix(300) {
        if let found = walk(child, visit) { return found }
    }
    return nil
}
/// What a control says: its title, label or text.
func said(_ node: Node) -> [String] {
    ["AXTitle", "AXDescription", "AXValue"].map {
        words(node, $0).replacingOccurrences(of: "…", with: "...")
    }.filter { !$0.isEmpty }
}

final class Checks {
    let base: String, program: String, sevenZip: String
    let disk: String, out: String, settings: String
    let files = FileManager.default
    var app: pid_t = 0
    var ended: Int32?  // the application's exit code, or its signal below 0
    var failed = false

    init(_ base: String, _ program: String, _ sevenZip: String) throws {
        (self.base, self.program, self.sevenZip) = (base, program, sevenZip)
        (disk, out, settings) = (base + "/disk", base + "/out-folder", base + "/7zpfm.conf")
        for folder in [disk, out, base + "/tmp"] {
            try files.createDirectory(atPath: folder, withIntermediateDirectories: true)
        }
    }

    // The program and its windows.

    var element: Node { AXUIElementCreateApplication(app) }
    func start(_ arguments: String...) throws {
        // Not Process, which gives it a process group of its own: run ends this one's whole.
        let environment = ProcessInfo.processInfo.environment.merging(
            ["ZPF_KV_FILE": settings, "TMPDIR": base + "/tmp"]) { $1 }
        var words = ([program] + arguments).map { strdup($0) } + [nil]
        var set = environment.map { strdup("\($0)=\($1)") } + [nil]
        defer { (words + set).forEach { free($0) } }
        let result = posix_spawn(&app, program, nil, nil, &words, &set)
        guard result == 0 else { throw Problem(text: "cannot start \(program): \(String(cString: strerror(result)))") }
        ended = nil
        _ = try need("a window") { self.windows().first }
        pause(0.7)
    }
    func running() -> Bool {
        var status: Int32 = 0
        if app != 0 && ended == nil && waitpid(app, &status, WNOHANG) == app {
            ended = status & 0x7f == 0 ? status >> 8 & 0xff : -(status & 0x7f)
        }
        return app != 0 && ended == nil
    }
    /// Quits as a person does; returns the exit code, or nil if it stays.
    func close() -> Int32? {
        try? escape()
        try? key("cmd+q")
        if holds(8, { !running() }) { return ended }
        kill(app, SIGKILL)
        _ = holds { !running() }
        return nil
    }
    /// The windows, the one with the keys first.
    func windows() -> [Node] {
        let all = nodes(element, "AXWindows")
        guard let focused = attribute(element, "AXFocusedWindow") else { return all }
        return [focused as! Node] + all.filter { !CFEqual($0, focused) }
    }
    func titles() -> [String] { windows().map { words($0, "AXTitle") } }
    /// The control with that name, the front window's first.
    func find(_ name: String, _ roles: String...) -> Node? {
        for window in windows() {
            if let node = walk(window, { roles.contains(words($0, "AXRole")) && said($0).contains(name) }) { return node }
        }
        return nil
    }
    func listed(_ name: String) -> Node? { find(name, "AXStaticText", "AXTextField", "AXImage", "AXGroup", "AXCell") }
    /// Everything the front window says.
    func text() -> String {
        var all: [String] = []
        if let window = windows().first {
            _ = walk(window) {
                all += said($0)
                return false
            }
        }
        return all.joined(separator: " ")
    }
    func pause(_ seconds: Double) { RunLoop.current.run(until: Date(timeIntervalSinceNow: seconds)) }
    func wait<T>(_ seconds: Double = 6, _ what: () -> T?) -> T? {
        let end = Date(timeIntervalSinceNow: seconds)
        repeat {
            if let got = what() { return got }
            pause(0.05)
        } while Date() < end
        return nil
    }
    func holds(_ seconds: Double = 6, _ what: () -> Bool) -> Bool { wait(seconds) { what() ? true : nil } != nil }
    func need<T>(_ name: String, _ what: () -> T?) throws -> T {
        guard let got = wait(6, what) else { throw Problem(text: "no \(name); windows: \(titles())") }
        return got
    }

    // Keys and the mouse, sent only while 7zpfm is in front.

    func front() throws {
        func isFront() -> Bool { attribute(element, "AXFrontmost") as? Bool == true }
        if isFront() { return }
        AXUIElementSetAttributeValue(element, "AXFrontmost" as CFString, kCFBooleanTrue)
        if !holds(3, isFront) { throw Problem(text: "another application is in front; leave the computer alone while this runs") }
        pause(0.3)
    }
    let named: [String: Int] = [
        "return": kVK_Return, "escape": kVK_Escape, "tab": kVK_Tab, "delete": kVK_ForwardDelete, "down": kVK_DownArrow,
        "right": kVK_RightArrow, "f1": kVK_F1, "f4": kVK_F4, "f5": kVK_F5, "f9": kVK_F9
    ]
    /// The keys that type each character without modifiers in the present keyboard layout.
    lazy var typed: [String: Int] = {
        var keys: [String: Int] = [:]
        let source = TISCopyCurrentASCIICapableKeyboardLayoutInputSource().takeRetainedValue()
        guard let property = TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData) else { return keys }
        let data = Unmanaged<CFData>.fromOpaque(property).takeUnretainedValue() as Data
        data.withUnsafeBytes { bytes in
            let layout = bytes.bindMemory(to: UCKeyboardLayout.self).baseAddress!
            for code in 0..<50 {
                var dead: UInt32 = 0, length = 0, units = [UniChar](repeating: 0, count: 4)
                UCKeyTranslate(
                    layout, UInt16(code), UInt16(kUCKeyActionDisplay), 0, UInt32(LMGetKbdType()),
                    UInt32(kUCKeyTranslateNoDeadKeysMask), &dead, 4, &length, &units)
                keys[String(utf16CodeUnits: units, count: length)] = code
            }
        }
        return keys
    }()
    func key(_ keys: String, after: Double = 0.15) throws {
        var parts = keys.components(separatedBy: "+")
        let last = parts.removeLast()
        guard let code = named[last] ?? typed[last] else { throw Problem(text: "the keyboard layout has no key \(last)") }
        let flags: [String: CGEventFlags] = [
            "cmd": .maskCommand, "shift": .maskShift, "alt": .maskAlternate, "ctrl": .maskControl
        ]
        var held = parts.reduce(CGEventFlags()) { $0.union(flags[$1]!) }
        if named[last] != nil && !["return", "escape", "tab"].contains(last) { held.insert(.maskSecondaryFn) }
        try front()
        for down in [true, false] {
            let event = CGEvent(keyboardEventSource: nil, virtualKey: CGKeyCode(code), keyDown: down)!
            event.flags = held
            event.post(tap: .cghidEventTap)
        }
        pause(after)
    }
    /// Replaces the text of the field that has the keys.
    func fill(_ text: String) throws {
        try key("cmd+a")
        try front()
        for character in text {
            for down in [true, false] {
                let event = CGEvent(keyboardEventSource: nil, virtualKey: 0, keyDown: down)!
                let units = Array(String(character).utf16)
                event.flags = []
                event.keyboardSetUnicodeString(stringLength: units.count, unicodeString: units)
                event.post(tap: .cghidEventTap)
            }
            pause(0.008)
        }
        pause(0.2)
    }
    func mouse(_ type: CGEventType, _ at: CGPoint, right: Bool = false) {
        let event = CGEvent(mouseEventSource: nil, mouseType: type, mouseCursorPosition: at, mouseButton: right ? .right : .left)!
        event.flags = []
        event.post(tap: .cghidEventTap)
        pause(0.03)
    }
    func click(_ at: CGPoint, right: Bool = false) throws {
        try front()
        mouse(.mouseMoved, at)
        mouse(right ? .rightMouseDown : .leftMouseDown, at, right: right)
        mouse(right ? .rightMouseUp : .leftMouseUp, at, right: right)
        pause(0.3)
    }
    func drag(_ from: CGPoint, _ to: CGPoint) throws {
        try front()
        mouse(.mouseMoved, from)
        mouse(.leftMouseDown, from)
        pause(0.2)
        for step in 1...20 {
            let part = CGFloat(step) / 20
            mouse(.leftMouseDragged, CGPoint(x: from.x + (to.x - from.x) * part, y: from.y + (to.y - from.y) * part))
        }
        pause(0.4)
        mouse(.leftMouseDragged, CGPoint(x: to.x + 2, y: to.y + 1))
        pause(0.3)
        mouse(.leftMouseUp, CGPoint(x: to.x + 2, y: to.y + 1))
        pause(0.6)
    }
    func middle(_ node: Node) -> CGPoint { CGPoint(x: box(node).midX, y: box(node).midY) }
    /// The place of an item's name in the list.
    func row(_ name: String) throws -> CGPoint {
        let node = try need("item \(name)") { self.listed(name) }
        return CGPoint(x: box(node).minX + 15, y: box(node).midY)
    }
    func press(_ name: String) throws {
        let node = try need("control \(name)") {
            self.find(name, "AXButton", "AXCheckBox", "AXRadioButton", "AXMenuButton", "AXMenuItem")
                .flatMap { attribute($0, "AXEnabled") as? Bool == true ? $0 : nil }
        }
        try click(middle(node))
    }
    /// Chooses a command of the menu bar.
    func menu(_ title: String, _ command: String) throws {
        let bar = try need("menu bar") { attribute(self.element, "AXMenuBar").map { $0 as! Node } }
        let top = try need("menu \(title)") { nodes(bar, "AXChildren").first { said($0).contains(title) } }
        try click(middle(top))
        let item = try need("command \(command)") {
            walk(top) { words($0, "AXRole") == "AXMenuItem" && said($0).contains(command) && box($0).height > 0 }
        }
        try click(middle(item))
    }
    func dialog(_ title: String) throws {
        _ = try need("window \(title)") {
            self.titles().contains { $0.contains(title) } || self.windows().count > 1 && self.text().contains(title) ? true : nil
        }
        pause(0.4)
    }
    func escape() throws {
        for _ in 0..<6 where windows().count > 1 { try key("escape", after: 0.4) }
    }
    func go(_ folder: String) throws {
        try key("cmd+l")
        try fill(folder)
        try key("return", after: 0.7)
    }
    /// A place low in the right-hand panel.
    func otherPanel() throws -> CGPoint {
        let window = box(try need("window") { self.windows().last })
        return CGPoint(x: window.minX + window.width * 3 / 4, y: window.maxY - 140)
    }

    // The checks' own tools.

    func write(_ name: String, _ data: Data) throws {
        let path = disk + "/" + name
        try files.createDirectory(
            atPath: (path as NSString).deletingLastPathComponent, withIntermediateDirectories: true)
        try data.write(to: URL(fileURLWithPath: path))
    }
    func write(_ name: String, _ text: String) throws { try write(name, Data(text.utf8)) }
    func read(_ path: String) -> String? { files.contents(atPath: path).map { String(decoding: $0, as: UTF8.self) } }
    func exists(_ path: String) -> Bool { files.fileExists(atPath: path) }
    func names(_ folder: String) -> [String] { ((try? files.contentsOfDirectory(atPath: folder)) ?? []).sorted() }
    func random(_ count: Int) -> Data {
        var data = Data(count: count)
        data.withUnsafeMutableBytes { arc4random_buf($0.baseAddress!, count) }
        return data
    }
    @discardableResult func stock(_ arguments: String...) throws -> String {
        let process = Process(), pipe = Pipe()
        process.executableURL = URL(fileURLWithPath: sevenZip)
        process.arguments = arguments
        process.standardOutput = pipe
        process.standardError = FileHandle.nullDevice
        try process.run()
        let data = pipe.fileHandleForReading.readDataToEndOfFile()
        process.waitUntilExit()
        return String(decoding: data, as: UTF8.self)
    }
    /// Writes a setting (core/models/kv_file_zpfm.cpp).
    func set(_ name: String, _ value: String) throws {
        func hex(_ text: String) -> String { text.utf8.map { String(format: "%02x", $0) }.joined() }
        var lines = (read(settings) ?? "# zpf-kv-2\n").split(separator: "\n").map(String.init)
        let first = lines.removeFirst()
        lines = lines.filter { !$0.hasPrefix(hex(name) + "=") } + ["\(hex(name))=\(hex(value))"]
        try ([first] + lines.sorted()).map { $0 + "\n" }.joined().write(toFile: settings, atomically: true, encoding: .utf8)
    }
    func check(_ name: String, _ text: String, _ good: Bool, _ got: @autoclosure () -> Any = "") {
        print("\(good ? "ok  " : "FAIL")  \(name.padding(toLength: max(22, name.count), withPad: " ", startingAt: 0)) macOS: \(text)")
        if !good {
            failed = true
            print(String("      got \(got()); windows \(titles())".prefix(400)))
        }
    }

    func run() -> Bool {
        let parts: [(String, () throws -> Void)] = [
            ("archives", archives), ("files", copies), ("questions", questions), ("menus", menus), ("drags", drags),
            ("editing", editing), ("cancelling", cancelling), ("views", views)
        ]
        for (name, part) in parts {
            do { try part() } catch {  // one part that cannot go on does not stop the rest
                check("uitests", "\(name) went to its end", false, (error as? Problem)?.text ?? "\(error)")
            }
            if running() {
                let code = close()
                check("FM.FILE.EXIT", "closes after \(name)", code == 0, code.map { "exit \($0)" } ?? "still running")
            }
        }
        return !failed
    }

    // The checks. Each part starts the program itself.

    func archives() throws {
        let data = random(200_000), archive = out + "/made.7z"
        try write("source/first.txt", "first")
        try write("source/deep/data.bin", data)
        try write("source/closed.txt", "closed")
        try write("secret.txt", "secret")
        chmod(disk + "/source/closed.txt", 0)
        try stock("a", disk + "/locked.7z", "-ppass", "-mhe=on", disk + "/secret.txt")
        try start(disk)
        check("FM.START.PATH", "opens the folder it is given", wait { self.listed("source") } != nil)
        try click(row("source"))
        try press("Add")
        try dialog("Add to Archive")
        try fill(archive)
        try press("OK")
        _ = holds(15) { exists(archive) }
        pause(0.8)
        let told = text(), listing = try stock("l", "-ba", archive)
        check("FM.ADD.RUN", "Add makes an archive", listing.contains("data.bin") && listing.contains("first.txt"), listing)
        if geteuid() != 0 {  // root reads every file
            check(
                "FM.DLG.MESSAGES", "Add names a file it cannot read, and leaves it out",
                told.contains("closed.txt") && !listing.contains("closed.txt"), (told, listing))
        }
        try escape()
        try go(out)
        try click(row("made.7z"))
        try press("Extract")
        try dialog("Extract")
        try fill(out + "/extracted")
        try press("OK")
        check(
            "FM.EXTRACT.RUN", "Extract gives the same bytes",
            holds(15) { files.contents(atPath: out + "/extracted/made/source/deep/data.bin") == data }, names(out))
        try escape()
        try go(disk + "/locked.7z")
        try dialog("assword")
        try fill("pass")
        try key("return", after: 0.5)
        check(
            "FM.DLG.PASSWORD", "a password opens an archive with encrypted names",
            holds { listed("secret.txt") != nil && listed("source") == nil }, text())
    }

    func copies() throws {
        try write("letter.txt", "new")
        try files.createDirectory(atPath: out + "/files", withIntermediateDirectories: true)
        try "old".write(toFile: out + "/files/letter.txt", atomically: true, encoding: .utf8)
        try start(disk)
        for (answer, want) in [("No", "old"), ("Yes", "new")] {
            try click(row("letter.txt"))
            try key("f5")
            try dialog("Copy")
            try fill(out + "/files/")
            try key("return", after: 0.6)
            try press(answer)
            pause(0.6)
            let got = read(out + "/files/letter.txt")
            check("FM.DLG.REPLACE", "Copy To asks before it replaces: \(answer)", got == want, got ?? "no file")
            try escape()
        }
        // The clipboard is the user's: what it held is put back.
        let board = NSPasteboard.general
        let held = (board.pasteboardItems ?? []).map { item in
            item.types.compactMap { type in item.data(forType: type).map { (type, $0) } }
        }
        defer {
            board.clearContents()
            board.writeObjects(held.map { kept in
                let item = NSPasteboardItem()
                for (type, data) in kept { item.setData(data, forType: type) }
                return item
            })
        }
        try click(row("letter.txt"))
        try key("cmd+c", after: 0.4)
        try go(out)
        try key("cmd+v")
        check(
            "FM.EDIT.CLIPBOARD", "copies a file and pastes it in another folder",
            holds { read(out + "/letter.txt") == "new" }, names(out))
        try escape()
    }

    func questions() throws {
        try start(disk)
        for (name, keys, how) in [
            ("FM.FILE.DELETE", "delete", "Delete"), ("FM.FILE.DELETE_PERMANENT", "shift+delete", "Shift+Delete")
        ] {
            try write("a.txt", "x")
            try click(row("a.txt"))
            try key(keys)
            try dialog("Delete")
            try key("return", after: 0.8)
            // Yes is the default for the Trash, which gives files back, and No for what cannot be undone.
            let trash = "\(base)/.Trashes/\(getuid())"
            check(
                name, "\(how), then Return, " + (how == "Delete" ? "moves it to the Trash" : "keeps the file"),
                exists(disk + "/a.txt") != (how == "Delete") && names(trash).contains("a.txt") == (how == "Delete"),
                (names(disk), names(trash)))
            try? files.removeItem(atPath: trash + "/a.txt")
            try escape()
            try write("a.txt", "x")
            try click(row("a.txt"))
            try key(keys)
            try dialog("Delete")
            try press("Yes")
            _ = holds { !exists(disk + "/a.txt") }
            let kept = names(trash).contains("a.txt")
            check(
                name, "\(how), then Yes, " + (how == "Delete" ? "moves it to the Trash" : "deletes it"),
                !exists(disk + "/a.txt") && kept == (how == "Delete"), (names(disk), names(trash)))
            try? files.removeItem(atPath: trash + "/a.txt")
            try escape()
        }
    }

    func menus() throws {
        try write("other.txt", "o")
        try write("inner.txt", "inner")
        try stock("a", disk + "/packed.7z", disk + "/inner.txt")
        try files.removeItem(atPath: disk + "/inner.txt")
        try start(disk)
        try click(row("other.txt"))
        try click(row("packed.7z"), right: true)
        try key("escape", after: 0.4)
        try key("delete", after: 0.6)
        let told = text(), right = told.contains("packed.7z") && !told.contains("other.txt")
        check("FM.CTX.FILE_MENU", "a right-click selects the item it is on, not the one selected before", right, told)
        try escape()
        guard right else { return }  // the menu's commands below would act on another item
        try click(row("packed.7z"), right: true)
        try press("7-Zip")
        try press("Extract Here")
        check(
            "FM.CTX.EXTRACT_HERE", "7-Zip > Extract Here extracts beside the archive",
            holds { read(disk + "/inner.txt") == "inner" }, names(disk))
    }

    func drags() throws {
        try write("moved.txt", "moved")
        try write("added.txt", "added")
        try stock("a", out + "/box.7z", disk + "/other.txt")
        try files.createDirectory(atPath: out + "/drop", withIntermediateDirectories: true)
        try start(disk)
        try key("f9", after: 0.6)
        try key("tab")
        try go(out + "/drop")
        try drag(row("moved.txt"), otherPanel())
        check(
            "FM.PANEL.DND", "drags a file to the other panel", holds { read(out + "/drop/moved.txt") == "moved" },
            names(out + "/drop"))
        try escape()
        try click(otherPanel())
        try go(out + "/box.7z")
        try drag(row("added.txt"), otherPanel())
        try dialog("Confirm")
        let before = try stock("l", "-ba", out + "/box.7z")
        try press("Yes")
        check(
            "FM.ADD.INTO_ARCHIVE", "drags a file into an open archive, after asking",
            !before.contains("added.txt")
                && holds { (try? stock("l", "-ba", out + "/box.7z"))?.contains("added.txt") == true })
        try escape()
        try key("f9", after: 0.5)
    }

    func editing() throws {
        let editor = base + "/editor"
        try "#!/bin/sh\necho edited >> \"$1\"\ntouch '\(base)/edited'\nsleep 2.5\n".write(
            toFile: editor, atomically: true, encoding: .utf8)
        chmod(editor, 0o755)
        try set("FM/Editor", editor)
        try stock("a", out + "/edit.7z", disk + "/other.txt")
        try start(out + "/edit.7z")
        try click(row("other.txt"))
        try key("f4")
        _ = holds { exists(base + "/edited") }
        pause(3)  // the editor ends
        if find("Finished Using File", "AXButton") != nil { try press("Finished Using File") }
        try dialog("Update")
        try press("Yes")
        check(
            "FM.FILE.EDIT", "a file edited in another program is updated in its archive",
            holds { (try? stock("e", "-so", out + "/edit.7z", "other.txt"))?.contains("edited") == true })
    }

    func cancelling() throws {
        try write("large.bin", random(96 << 20))
        try set("Compression/Options/7z/NumThreads", "1")  // slow enough to be cancelled
        try files.createDirectory(atPath: out + "/cancel", withIntermediateDirectories: true)
        try start(disk)
        try click(row("large.bin"))
        try press("Add")
        try dialog("Add to Archive")
        try fill(out + "/cancel/large.7z")
        try press("OK")
        try press("Pause")
        check("FM.DLG.PROGRESS", "Pause pauses", wait { self.find("Continue", "AXButton") } != nil, text())
        try press("Continue")
        try press("Cancel")
        try press("Yes")
        _ = holds { find("Pause", "AXButton") == nil }
        pause(0.8)
        check(
            "FM.DLG.PROGRESS", "Cancel leaves no archive and no part of one", names(out + "/cancel").isEmpty,
            names(out + "/cancel"))
        try escape()
        try files.removeItem(atPath: disk + "/large.bin")
    }

    func views() throws {
        try start(disk)
        var lists: [Int] = []
        for mode in 1...5 {
            try key("cmd+\(mode)", after: 0.5)
            if wait(3, { self.listed("other.txt") }) != nil { lists.append(mode) }
        }
        check("FM.VIEW.MODES", "the four view modes and Tree View list the files", lists.count == 5, lists)
        try key("cmd+4", after: 0.4)
        try menu("Tools", "Options...")
        try dialog("Options")
        try press("Settings")
        try press("Show \"..\" item")
        try press("OK")
        check("FM.OPT.DISPLAY", "a setting made in Options takes effect", wait { self.listed("..") } != nil)
        try key("f9", after: 0.5)
        try go(disk + "/source")
        _ = close()
        try start()
        var panels = 0
        _ = walk(windows()[0]) {
            if said($0).contains("Up One Level") { panels += 1 }
            return false
        }
        check(
            "FM.START.RESTORE", "a new start restores the panels, the folder and the setting",
            panels == 2 && listed("first.txt") != nil && listed("..") != nil, (panels, text()))
        _ = close()
        try set("Lang", "ar")
        try start(disk)
        let bar = attribute(element, "AXMenuBar").map { nodes($0 as! Node, "AXChildren").flatMap(said) } ?? []
        check(
            "ZPF.LANG.START", "starts in Arabic",
            bar.contains { $0.contains("ملف") } && !bar.contains("Favorites"), bar)
    }
}

setvbuf(stdout, nil, _IOLBF, 0)
let arguments = CommandLine.arguments
let session = CGSessionCopyCurrentDictionary() as? [String: Any]
if session == nil || session?["CGSSessionScreenIsLocked"] as? Bool == true {
    print("skip  uitests                needs a user logged in and the screen unlocked")
    exit(0)
}
// Asks macOS to show its own question the first time.
if !AXIsProcessTrustedWithOptions([kAXTrustedCheckOptionPrompt.takeUnretainedValue() as String: true] as CFDictionary) {
    print("skip  uitests                needs Accessibility for the program that runs it, such as Terminal:")
    print("      System Settings > Privacy & Security > Accessibility; allow it, then run this again")
    exit(0)
}
guard arguments.count == 4 else {
    print("usage: tests/run uitests [PROGRAM...]")
    exit(2)
}
let pointer = CGEvent(source: nil)?.location
let good = try Checks(arguments[1], arguments[2], arguments[3]).run()
if let pointer { CGWarpMouseCursorPosition(pointer) }
exit(good ? 0 : 1)
