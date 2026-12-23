import AppKit
import Zpfm

/// AppKit's default direction follows the bundle's localization, whereas our
/// shared TS catalogues follow the saved Lang preference. New native views and
/// system dialogs must inherit the direction of the catalogue actually loaded.
@MainActor final class NativeApplication: NSApplication {
    // AppKit also queries direction from its asynchronous image-preparation
    // queue. Read only the lock-protected catalogue snapshot, never UI state.
    nonisolated override var userInterfaceLayoutDirection: NSUserInterfaceLayoutDirection {
        NativeLocalisation.shared.isRightToLeft ? .rightToLeft : .leftToRight
    }
    override init() {
        super.init()
        _ = Self.naturalDirection
    }
    required init?(coder: NSCoder) {
        super.init(coder: coder)
        _ = Self.naturalDirection
    }
    /// AppKit takes the natural direction of text (a label's natural
    /// alignment, a paragraph without a letter that gives its own) from the
    /// bundle's localization, which the override above does not reach: a
    /// label wider than its words kept them at the left right to left. The
    /// application's default (no language named) follows the catalogue
    /// loaded, as AppKit gives it when that language is the system's; fields
    /// of data keep their own LTR base (nativeLiteralField). ponytail: one
    /// class method of NSParagraphStyle replaced, once per process; RtlSmoke
    /// fails if AppKit stops consulting it.
    private static let naturalDirection: Void = {
        let selector = #selector(NSParagraphStyle.defaultWritingDirection(forLanguage:))
        guard let method = class_getClassMethod(NSParagraphStyle.self, selector) else { return }
        typealias Lookup = @convention(c) (AnyObject, Selector, NSString?) -> NSWritingDirection
        let original = unsafeBitCast(method_getImplementation(method), to: Lookup.self)
        let followed: @convention(block) (AnyObject, NSString?) -> NSWritingDirection = { type, language in
            language == nil && NativeLocalisation.shared.isRightToLeft
                ? .rightToLeft : original(type, selector, language)
        }
        method_setImplementation(method, imp_implementationWithBlock(followed))
    }()
}

/// Paths, commands and numbers have a stable LTR paragraph base in either UI
/// direction. Unicode's bidi algorithm still shapes RTL runs; no control bytes
/// are inserted into data that the user can edit, select, copy or pass to core.
@MainActor func nativeLiteralField(_ field: NSTextField) {
    field.baseWritingDirection = .leftToRight
    field.alignment = .left
}

/// Every window's title, as Qt's and GTK's zpfSetWindowTitle set theirs:
/// right to left, one whose first letter is left to right before its
/// right-to-left words is marked to read right to left (nativeWindowTitle).
/// The project's tests fail on a window title set anywhere else; a file
/// chooser's, which shows none, is not a window title.
@MainActor func nativeSetWindowTitle(_ window: NSWindow?, _ text: String) {
    window?.title = nativeWindowTitle(text)
}

/// The catalogue's leading edge, for text AppKit would align by its own first
/// letter (a table's cells) or, while it is edited, at the left.
@MainActor var nativeLeading: NSTextAlignment {
    NSApp.userInterfaceLayoutDirection == .rightToLeft ? .right : .left
}

@MainActor final class AppDelegate: NSObject, NSApplicationDelegate, NSWindowDelegate {
    let desktop = NativeDesktopRouter()
    var window: NSWindow?
    var browser: BrowserController?
    var savedOnClose = false
    /// The path 7zpfm was opened with (NativeCommandLine).
    var launchPath: String?
    /// Shows a box the start says once the window shows (a settings file
    /// that is corrupted or cannot be read, among them); replaced by tests.
    static var settingsWarning: @MainActor (String) -> Void = { NativeStart.alert($0) }
    /// Upstream's "Error in Lang file" for the language's catalogue that is there but
    /// not loaded, or a catalogue folder not listed, with why (said at startup: DIVERGENCES.md).
    static var languageWarning: @MainActor (String, String) -> Void = { NativeStart.error($0, $1) }
    /// The window's engine; replaced by tests (an engine that memory refuses).
    static var engine: @MainActor () throws -> Engine = { try Engine() }
    func applicationDidFinishLaunching(_ notification: Notification) {
        do {
            // Memory that runs out at the start ends 7zpfm at the fatal exit.
            let pane = try BrowserController(engine: exitingOnOutOfMemory { try Self.engine() })
            // Publish the complete menu before showing a window or restoring
            // folders, which can perform slow I/O or present modal dialogs.
            let menu = NativeApplicationMenus.make()
            pane.installMenus(menu)
            NSApp.mainMenu = menu
            let window = NSWindow(
                contentRect: NSRect(x: 0, y: 0, width: 1100, height: 650),
                styleMask: [.titled, .closable, .miniaturizable, .resizable],
                backing: .buffered, defer: false)
            window.isReleasedWhenClosed = false
            window.delegate = self
            nativeSetWindowTitle(window, "7zpfm")
            window.contentViewController = pane
            window.setContentSize(NSSize(width: 1100, height: 650))
            window.minSize = NSSize(width: 700, height: 300)
            window.center()
            window.makeKeyAndOrderFront(nil)
            self.window = window
            browser = pane
            // What the start says once the window shows: that the store
            // could not read every value, or cannot be saved, and a saved
            // folder that did not open; then the language's catalogue or folder.
            let start = pane.restore(launchPath: launchPath)
            if start?.ends == true {
                NSApp.terminate(nil)
                return
            }
            start?.finish(say: { pane.active.showError($0) }, tell: Self.settingsWarning)
            if let error = NativeLocalisation.shared.loadError {
                Self.languageWarning(error.title, error.text)
            }
            desktop.ready = { [weak self] in self?.browser != nil }
            desktop.execute = { [weak self] request in try self?.browser?.performDesktop(request) }
            desktop.report = { [weak self] message in self?.browser?.active.showError(message) }
            NSApp.servicesProvider = desktop
            NSApp.activate(ignoringOtherApps: true)
        } catch {
            let alert = NSAlert()
            alert.messageText = L("Cannot start 7zpfm")
            alert.informativeText = errorText(error)
            alert.runModalDeclining()
            NSApp.terminate(nil)
        }
    }
    func application(_ sender: NSApplication, openFiles filenames: [String]) {
        do {
            let requests = try filenames.map {
                try NativeDesktopRequest(command: "open", urls: [fileURL($0)])
            }
            try desktop.enqueue(requests)
            sender.reply(toOpenOrPrint: .success)
        } catch {
            sender.reply(toOpenOrPrint: .failure)
            let alert = NSAlert()
            alert.messageText = L("Cannot open document")
            alert.informativeText = errorText(error)
            alert.runModalDeclining()
        }
    }
    func applicationWillTerminate(_ notification: Notification) {
        desktop.stop()
        NativeDockProgress.shared.reset()
    }
    /// As upstream's, settings that cannot be saved do not stop the window
    /// closing; a store that cannot be saved is said at startup.
    func saveSettings() {
        guard let browser else { return }
        browser.saveSession()
    }
    /// Closing leaves each pane's nested archives, asking about each changed
    /// one. False when a leave could not go on (out of memory), said in its
    /// pane: the window stays open and 7zpfm goes on, the levels held and
    /// shown, since ending would delete a changed copy unasked.
    func leaveArchiveLevels() -> Bool {
        for pane in browser?.panes ?? [] {
            do { try pane.leaveAllArchiveLevels() } catch {
                pane.showError(errorText(error))
                return false
            }
        }
        return true
    }
    /// The panes' path boxes edit with a field editor that takes no drop.
    private lazy var pathEditor: NativePathFieldEditor = {
        let editor = NativePathFieldEditor()
        editor.isFieldEditor = true
        return editor
    }()
    func windowWillReturnFieldEditor(_ sender: NSWindow, to client: Any?) -> Any? {
        (client as? NSView)?.identifier == NativePathFieldEditor.client ? pathEditor : nil
    }
    /// A window about to be zoomed keeps the frame it leaves as its normal
    /// one (BrowserController.normalFrame).
    func windowShouldZoom(_ window: NSWindow, toFrame newFrame: NSRect) -> Bool {
        if !window.isZoomed { browser?.normalFrame = window.frame }
        return true
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        guard leaveArchiveLevels() else { return false }
        saveSettings()
        savedOnClose = true
        return true
    }
    /// Quit, from the menu, the Dock or a logout, is refused while an
    /// operation runs or its window shows (ProgressController.hasActiveWork,
    /// as the desktop intake waits on it): ending would stop the worker short
    /// of its result and report. The operation's own Cancel ends it.
    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        guard !ProgressController.hasActiveWork else { return .terminateCancel }
        if !savedOnClose {
            guard leaveArchiveLevels() else { return .terminateCancel }
            saveSettings()
        }
        return .terminateNow
    }
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
}

@MainActor enum NativeApplicationMenus {
    static func make() -> NSMenu {
        let menu = BrowserMenu()
        let application = NSMenuItem()
        let submenu = NSMenu()
        AboutController.installMenu(in: submenu)
        let services = NSMenu(title: L("Services"))
        let servicesItem = NSMenuItem(title: L("Services"), action: nil, keyEquivalent: "")
        servicesItem.submenu = services
        submenu.addItem(servicesItem)
        NSApp.servicesMenu = services
        submenu.addItem(
            withTitle: L("Quit 7zpfm"), action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        application.submenu = submenu
        menu.addItem(application)
        // The responder chain routes text fields to NSText and file views to their pane.
        let edit = NSMenuItem()
        let editMenu = NSMenu(title: L("Edit"))
        editMenu.addItem(withTitle: L("Cut"), action: #selector(NSText.cut(_:)), keyEquivalent: "x")
        editMenu.addItem(withTitle: L("Copy"), action: #selector(NSText.copy(_:)), keyEquivalent: "c")
        editMenu.addItem(withTitle: L("Paste"), action: #selector(NSText.paste(_:)), keyEquivalent: "v")
        let moveHere = editMenu.addItem(
            withTitle: L("Move Items Here"), action: #selector(PaneController.movePaste(_:)),
            keyEquivalent: "v")
        moveHere.keyEquivalentModifierMask = [.command, .option]
        editMenu.addItem(
            withTitle: L("Select All"), action: #selector(NSText.selectAll(_:)), keyEquivalent: "a")
        edit.submenu = editMenu
        menu.addItem(edit)
        return menu
    }
}
