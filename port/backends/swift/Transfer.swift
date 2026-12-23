import AppKit
import CZpfm
import Zpfm

struct TransferRequest: Sendable {
    /// The items' folder; nil for absolute paths (files from another program).
    let directory: String?
    let names: [String], destination: String, move: Bool
    let identity: ArchiveReadIdentity?
    let destinationIdentity: ArchiveReadIdentity?
    /// How the destination was read (ZPF_TARGET_*): a folder, one item's new
    /// path, a typed archive path the core opens, or the other panel's view.
    let kind: Int64
    /// Out of an archive into a folder, each item under its own name with what
    /// is inside it, as another program receives it (ZPFM_TRANSFER_OWN_NAMES).
    let ownNames: Bool
    init(
        directory: String, names given: [String], destination: String, move: Bool,
        identity: ArchiveReadIdentity? = nil,
        destinationIdentity: ArchiveReadIdentity? = nil, resolveArchiveDestination: Bool = false,
        otherPanel: Bool = false, flat: Bool = false, toName: Bool = false, ownNames: Bool = false
    ) throws {
        // An archive may hold one name twice: the core takes every item of a
        // member path, so a name selected twice is given once.
        var seen = Set<[UInt8]>()
        let names = identity == nil ? given : given.filter { seen.insert(Array($0.utf8)).inserted }
        guard directory.hasPrefix("/"), destination.hasPrefix("/"), isEngineText(directory),
            isEngineText(destination), !names.isEmpty,
            Set(names.map { Array($0.utf8) }).count == names.count,
            try names.allSatisfy({
                // Archive selections are member paths; the core checks them against the archive.
                // An item on disk may hold a '\', which the system allows (as upstream's copy
                // takes it off Windows): only typed names are refused one.
                try NameRules.valid($0, identity != nil || flat ? ZPF_NAME_PATH : ZPF_NAME_COMPONENT)
            })
        else {
            throw SettingsFailure(message: L("Choose an absolute destination folder and valid source items."))
        }
        // A nested archive changes only its own copy until it is left: the
        // engine refuses a move out of it (the menus' gate says so first).
        guard !move || identity == nil || !identity!.isNested else {
            throw SettingsFailure(message: L("This archive does not support moving selected items."))
        }
        guard !toName || (names.count == 1 && identity == nil && destinationIdentity == nil) else {
            throw SettingsFailure(message: L("Choose an absolute destination folder and valid source items."))
        }
        guard !ownNames || (identity != nil && destinationIdentity == nil && !move) else {
            throw SettingsFailure(message: L("Choose an absolute destination folder and valid source items."))
        }
        // The other panel's folder without an identity is the core's to read
        // (zpf_transfer_run): a folder on disk, or one inside an archive by
        // its path, as Qt's run reads it.
        self.kind =
            toName
            ? ZPF_TARGET_NAME
            : resolveArchiveDestination
                ? ZPF_TARGET_ARCHIVE
                : destinationIdentity != nil || otherPanel ? ZPF_TARGET_OTHER_PANEL : ZPF_TARGET_FOLDER
        self.identity = identity
        self.destinationIdentity = destinationIdentity
        self.directory = directory
        self.names = names
        self.destination = destination
        self.move = move
        self.ownNames = ownNames
    }
    /// Files from another program, by their absolute paths, which the core
    /// checked (zpf_transfer_sources_check): each copied under its own name.
    init(paths: [String], destination: String, move: Bool, destinationIdentity: ArchiveReadIdentity?) {
        directory = nil
        names = paths
        self.destination = destination
        self.move = move
        identity = nil
        self.destinationIdentity = destinationIdentity
        kind = destinationIdentity != nil ? ZPF_TARGET_OTHER_PANEL : ZPF_TARGET_FOLDER
        ownNames = false
    }
    static func isFilesystemDirectory(_ path: String) -> Bool {
        guard path.hasPrefix("/"), isEngineText(path) else { return false }
        var directory: ObjCBool = false
        return FileManager.default.fileExists(atPath: path, isDirectory: &directory) && directory.boolValue
    }
    /// The core's run (zpf_transfer_run): a typed archive path opened with its
    /// password asked for, the entry point chosen, each file that meets a
    /// file asked about; items an archive holds are replaced unasked.
    func execute(
        callbacks: UnsafePointer<ZpfmUpdateCallbacks>? = nil, ask: ZpfTransferAskFn? = nil,
        askUser: UnsafeMutableRawPointer? = nil
    ) -> Int64 {
        ArchiveReadIdentity.run(
            source: identity, directory: directory, names: names,
            destination: destinationIdentity, path: destination, kind: kind, move: move, callbacks: callbacks,
            ask: ask, askUser: askUser, ownNames: ownNames)
    }
}

/// The Copy and Move destination, read by the core as upstream's file manager
/// reads the dialog's text (zpfm_transfer_target.h).
struct TransferTarget {
    let kind: Int64, path: String
    /// nil when the core cannot read it; a text holding a NUL throws
    /// (ZPFM_ERR_TEXT_NUL).
    static func read(text: String, source: String, other: String?, items: [String], filesystem: Bool) throws
        -> TransferTarget?
    {
        guard !items.isEmpty else { return nil }
        return try withEngineTexts([text, source, other]) { fields in
            try withEngineTexts(items) { names in
                try names.withUnsafeBufferPointer { list in
                    var target = ZpfTransferTarget(
                        struct_size: Int64(MemoryLayout<ZpfTransferTarget>.size), text: fields[0],
                        source: fields[1], other: fields[2], items: list.baseAddress,
                        count: Int64(list.count),
                        filesystem: filesystem ? 1 : 0)
                    var kind: Int64 = 0
                    let read = sizedText { zpf_transfer_target(&target, &kind, $0, $1) }
                    if read.result == ZPFM_ERR_NO_MEM {
                        throw EngineError(code: read.result)
                    }
                    return read.result == ZPFM_OK && !read.text.isEmpty
                        ? TransferTarget(kind: kind, path: read.text) : nil
                }
            }
        }
    }
    /// What the dialog offers (zpf_transfer_offer): Copy to Same the item's
    /// name; else the other panel's folder ("" for Volumes); with one panel
    /// the panel's nearest real folder.
    static func offer(_ folder: String, other: String? = nil, item: String? = nil) -> String {
        engineWords([folder, other, item]) { text in
            sizedText { zpf_transfer_offer(text[0], text[1], text[2], $0, $1) }.text
        }
    }
    /// Why the dialog refuses a destination, in upstream's words; "" when the
    /// transfer takes it (zpf_transfer_refusal_text). Its words are the
    /// dialog's, outside any operation: out of memory ends 7zpfm at the fatal
    /// exit, and another failure is a refusal with its reason, never taken
    /// for none.
    static func refusal(kind: Int64, move: Bool, path: String, made: Int64) -> String {
        let worded = engineRead([path]) { path in
            coreTextResult { zpf_transfer_refusal_text(kind, move ? 1 : 0, path[0], made, $0, $1, $2, $3) }
        }
        if worded.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        return worded.result == ZPFM_OK ? worded.text : resultText(worded.result)
    }
}

@MainActor final class TransferDestinationController: NSWindowController, NSWindowDelegate, NSComboBoxDelegate
{
    let directory: String, names: [String], move: Bool
    let identity: ArchiveReadIdentity?
    let destinationIdentity: ArchiveReadIdentity?
    /// The other panel's folder; nil with one panel.
    let other: String?
    let flat: Bool
    /// The destination, listing the destinations used before (FM/CopyHistory).
    let field = NSComboBox()
    let ok = NSButton(title: L("OK"), target: nil, action: nil)
    let cancel = NSButton(title: L("Cancel"), target: nil, action: nil)
    let browse = NSButton(title: "...", target: nil, action: nil)
    /// The items' information, in the core's words (IDT_COPY_INFO): its
    /// counts and sizes (count), then, after a blank line, the folder and
    /// names (info).
    let count: NSTextField, info: NSTextField
    let history: PathHistory?
    private(set) var request: TransferRequest?
    /// Says why a destination cannot be used, as upstream's message box does;
    /// the dialog then closes. Tests answer it themselves.
    static var refuse: (String, String) -> Void = { title, message in
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = message
        alert.runModalDeclining()
    }
    init(
        directory: String, names: [String], destination: String, move: Bool,
        identity: ArchiveReadIdentity? = nil,
        destinationIdentity: ArchiveReadIdentity? = nil, flat: Bool = false, other: String? = nil,
        info: String = "", history: PathHistory? = nil
    ) {
        self.flat = flat
        self.history = history
        // The counts end at the first blank line; with none, a text that
        // starts on a new line is all names, any other all counts.
        let blank = info.range(of: "\n\n"), named = info.hasPrefix("\n")
        count = NSTextField(
            labelWithString: blank.map { String(info[..<$0.lowerBound]) } ?? (named ? "" : info))
        self.info = NSTextField(
            labelWithString: blank.map { String(info[$0.upperBound...]) }
                ?? (named ? String(info.dropFirst()) : ""))
        self.identity = identity
        self.destinationIdentity = destinationIdentity
        self.other = other
        self.directory = directory
        self.names = names
        self.move = move
        // Upstream's dialog can be resized (CopyDialog.rc).
        let window = ProgressWindow(
            contentRect: NSRect(x: 0, y: 0, width: 580, height: 200),
            styleMask: [.titled, .closable, .resizable], backing: .buffered, defer: false)
        super.init(window: window)
        nativeLiteralField(field)
        nativeSetWindowTitle(window, move ? L("Move") : L("Copy"))
        window.isReleasedWhenClosed = false
        window.delegate = self
        window.onCancel = { [weak self] in self?.dismiss() }
        field.usesSingleLineMode = true
        field.cell?.isScrollable = true
        field.lineBreakMode = .byClipping
        // As upstream's CBS_DROPDOWN: the history listed, nothing completed.
        field.usesDataSource = false
        field.completes = false
        field.numberOfVisibleItems = 20
        field.addItems(withObjectValues: history?.entries ?? [])
        field.stringValue = destination
        field.setAccessibilityLabel(L("Destination folder"))
        // No action: a combo box sends it for a pick from its list too. Return
        // in the box is OK's while its list is not dropped down.
        field.delegate = self
        ok.target = self
        ok.action = #selector(submit)
        ok.keyEquivalent = "\r"
        cancel.target = self
        cancel.action = #selector(dismiss)
        cancel.keyEquivalent = "\u{1b}"
        browse.target = self
        browse.action = #selector(chooseFolder)
        browse.setAccessibilityLabel(L("Specify a location for output folder"))
        // The count whole, the dialog as wide as it; names shown as they
        // are, line by line, never wrapped (SS_LEFTNOWORDWRAP).
        nativeLiteralField(count)
        count.isHidden = count.stringValue.isEmpty
        nativeLiteralField(self.info)
        self.info.lineBreakMode = .byClipping
        self.info.maximumNumberOfLines = 0
        self.info.isSelectable = true
        self.info.isHidden = self.info.stringValue.isEmpty
        // Clipped at its edge: a long name never widens the dialog, nor draws
        // past the label (AppKit clips no view to its bounds since macOS 14).
        self.info.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        if #available(macOS 14, *) { self.info.clipsToBounds = true }
        let destinationRow = NSStackView(views: [field, browse])
        destinationRow.spacing = 8
        field.setContentHuggingPriority(.defaultLow, for: .horizontal)
        let buttons = NSStackView(views: [NSView(), cancel, ok])
        buttons.spacing = 8
        let rows: [NSView] = [
            NSTextField(labelWithString: move ? L("Move to:") : L("Copy to:")), destinationRow, count,
            self.info, buttons
        ]
        let stack = NSStackView(views: rows)
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 10
        stack.translatesAutoresizingMaskIntoConstraints = false
        window.contentView!.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: window.contentView!.leadingAnchor, constant: 16),
            stack.trailingAnchor.constraint(equalTo: window.contentView!.trailingAnchor, constant: -16),
            stack.topAnchor.constraint(equalTo: window.contentView!.topAnchor, constant: 16),
            stack.bottomAnchor.constraint(lessThanOrEqualTo: window.contentView!.bottomAnchor, constant: -16)
        ])
        for row in rows { row.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true }
        window.initialFirstResponder = field
    }
    required init?(coder: NSCoder) { fatalError("Use init(directory:names:destination:move:)") }
    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        guard control === field, field.cell?.isAccessibilityExpanded() != true,
            selector == #selector(NSResponder.insertNewline(_:))
        else { return false }
        submit()
        return true
    }
    /// As upstream's "..." (OnButtonSetPath): a folder, from the text, which
    /// a new folder can be made in; the folder chosen ends in '/'.
    @objc func chooseFolder() {
        let panel = NSOpenPanel()
        panel.canChooseFiles = false
        panel.canChooseDirectories = true
        // Upstream's instruction, which an open panel shows as its message.
        panel.title = L("Specify a location for output folder")
        panel.message = L("Specify a location for output folder")
        panel.allowsMultipleSelection = false
        panel.canCreateDirectories = true
        let draft = field.currentEditor()?.string ?? field.stringValue
        if TransferRequest.isFilesystemDirectory(draft) { panel.directoryURL = fileURL(draft) }
        if panel.runModal() == .OK, let path = panel.url.map({ storedPath($0.path) }) {
            field.stringValue = path.hasSuffix("/") ? path : path + "/"
        }
    }
    @objc func submit() {
        guard request == nil else { return }
        let title = move ? L("Move") : L("Copy")
        let text = field.currentEditor()?.string ?? field.stringValue
        // The typed destination, read as upstream reads it, before any progress.
        // The read copies every selected name, so out of memory there refuses
        // the Copy in the core's words, and 7zpfm goes on.
        let read: TransferTarget?
        do {
            read = try TransferTarget.read(
                text: text, source: directory, other: other, items: names, filesystem: identity == nil)
        } catch {
            return refuse(title, String(describing: error))
        }
        guard let target = read else {
            return refuse(
                title, TransferTarget.refusal(kind: ZPF_TARGET_UNSUPPORTED, move: move, path: "", made: 0))
        }
        // Missing folders are made first; the core words a refusal, and a
        // folder that could not be made with its reason. A typed archive is
        // opened on the worker (a 7zpfm extension).
        var made = ZPFM_OK
        if target.kind == ZPF_TARGET_FOLDER || target.kind == ZPF_TARGET_NAME {
            made = engineResult([target.path]) { zpf_transfer_target_make(target.kind, $0[0]) }
            // The path's copies, here or in the core, out of memory: the
            // dialog's, outside any operation, at the fatal exit.
            if made == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        }
        let refusal = TransferTarget.refusal(kind: target.kind, move: move, path: target.path, made: made)
        guard refusal.isEmpty else { return refuse(title, refusal) }
        // As OnCopy, the destination read goes first in the history, before
        // anything is copied; out of memory there, the dialog's, outside any
        // operation, ends 7zpfm at the fatal exit, as Qt's and GTK's.
        do {
            try exitingOnOutOfMemory {
                try history?.saveCopy(text: text, count: names.count, kind: target.kind, path: target.path)
            }
        } catch {
            return refuse(title, errorText(error))
        }
        let retained = target.kind == ZPF_TARGET_OTHER_PANEL ? destinationIdentity : nil
        do {
            request = try TransferRequest(
                directory: directory, names: names, destination: target.path,
                move: move, identity: identity, destinationIdentity: retained,
                resolveArchiveDestination: target.kind == ZPF_TARGET_ARCHIVE,
                otherPanel: target.kind == ZPF_TARGET_OTHER_PANEL,
                flat: flat, toName: target.kind == ZPF_TARGET_NAME)
            dismiss()
        } catch { refuse(title, (error as? SettingsFailure)?.message ?? errorText(error)) }
    }
    private func refuse(_ title: String, _ message: String) {
        dismiss()
        Self.refuse(title, message)
    }
    func run() -> TransferRequest? {
        window!.center()
        window!.makeKeyAndOrderFront(nil)
        field.selectText(nil)
        NSApp.runModal(for: window!)
        window!.orderOut(nil)
        return request
    }
    @objc func dismiss() {
        NSApp.stopModal()
        window?.orderOut(nil)
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        dismiss()
        return false
    }
}

/// A transfer's work on its thread, its window counting sizes only. As
/// upstream does, each input left out and each failure that names its item is
/// listed with its reason, in the core's words; the transfer goes on. The
/// engine's closing event names nothing: the result's reason follows when the
/// transfer stopped at it, or nothing listed says it.
private final class TransferWorker: OperationWorker {
    let owner: TransferController
    /// Each item that failed, as its event names it (TransferController.failedItems).
    var failedItems: [(path: String, code: Int64)] = []
    init(_ owner: TransferController) {
        self.owner = owner
        super.init(owner.progress, countsFiles: false) { [owner] in owner.passwordPrompt() }
    }
    override func event(_ kind: Int64, _ path: String, _ code: Int64) -> Int64 {
        if kind == ZPFM_UPDATE_ITEM_ERROR || kind == ZPFM_UPDATE_ENCRYPTED_ERROR {
            guarded.run { failedItems.append((path, code)) }
        }
        return super.event(kind, path, code)
    }
    func collision(_ collision: UnsafePointer<ZpfTransferCollision>?) -> Int64 {
        guard let c = collision?.pointee else { return ZPFM_ERR_INVALID_ARG }
        let ready = progress()
        guard ready == ZPFM_OK else { return ready }
        let known = c.times_known != 0
        let existing = ReplaceFile(
            path: c.existing, size: c.existing_size, seconds: c.existing_time, known: known)
        let incoming = ReplaceFile(
            path: c.incoming, size: c.incoming_size, seconds: c.incoming_time, known: known)
        let answer = DispatchQueue.main.sync { [owner] in
            MainActor.assumeIsolated {
                owner.progress.relay.deliver()
                return owner.resolveCollision(existing: existing, incoming: incoming)
            }
        }
        // A question that could not be asked is listed with its reason.
        if let failure = answer.failure {
            guarded.run { failures.list(failure, failing: answer.answer, in: &diagnostics) }
        }
        return answer.answer
    }
    func execute(_ request: TransferRequest) -> Int64 {
        let initial = progress()
        guard initial == ZPFM_OK else { return initial }
        var update = callbacks()
        // One core run: a typed archive opened (its failures listed in the
        // core's words), an archive that takes nothing said why, each file
        // that meets a file asked about.
        return request.execute(
            callbacks: &update,
            ask: { user, collision in
                Unmanaged<TransferWorker>.fromOpaque(user!).takeUnretainedValue().collision(collision)
            }, askUser: Unmanaged.passUnretained(self).toOpaque())
    }
}

@MainActor final class TransferController {
    let request: TransferRequest
    nonisolated let progress: ProgressController
    private(set) var result: Int64?
    /// The rows the items listed, without the result's own line: what a
    /// drag's messages repeat.
    private(set) var itemRows: [String] = []
    /// Each file that met a file, as its path below the destination, and the
    /// answer it was given (ZPF_TRANSFER_*_ITEM): what a file promise reads
    /// to tell its own item's outcome.
    private(set) var answered: [(incoming: String, answer: Int64)] = []
    /// Each item that failed (ZPFM_UPDATE_ITEM_ERROR, _ENCRYPTED_ERROR): its
    /// path in the archive and its reason, which a file promise reads to tie
    /// a failure to its own item.
    private(set) var failedItems: [(path: String, code: Int64)] = []
    let replacement: ReplaceController
    private var started = false
    var passwordPrompt: @MainActor () -> String? = VerifyController.askPassword
    init(request: TransferRequest) throws {
        self.request = request
        progress = try ProgressController(titled: request.move ? ZPF_OPERATION_MOVE : ZPF_OPERATION_COPY)
        replacement = try ReplaceController()
    }
    /// A file that meets a file, asked with upstream's replace dialog; its
    /// "to all" answers hold for the rest of the operation. A question that
    /// cannot be asked gives its reason, and its result (out of memory too)
    /// ends the transfer.
    func resolveCollision(existing: ReplaceFile, incoming: ReplaceFile) -> (answer: Int64, failure: String?) {
        guard progress.info.cancelled == 0 else { return (ZPFM_ERR_ABORTED, nil) }
        do {
            try replacement.begin(existing: existing, incoming: incoming)
            let answer = zpf_replace_answer(replacement.run(), 0)
            answered.append((incoming.path, answer))
            return (answer, nil)
        } catch { return (resultCode(error), errorText(error)) }
    }
    func start() {
        guard !started else { return }
        started = true
        let request = request, schedule = progress.scheduling
        let started = startWorkerThread { [self] in
            let worker = TransferWorker(self)
            let code: Int64
            do {
                code = try schedule.withWorker { progress.events.observing { worker.execute(request) } }
            } catch {
                code = resultCode(error)
                worker.failures.list(errorText(error), failing: code, in: &worker.diagnostics)
            }
            let diagnostics = worker.diagnostics, failures = worker.failures, shown = worker.shown
            let failed = worker.failedItems
            DispatchQueue.main.async { [self] in
                failedItems = failed
                progress.listEvents()
                progress.addMessages(Array(diagnostics[shown...]))
                itemRows = progress.messageRows
                // As upstream does, the window stays open with the items left out
                // above, and a failure the transfer stopped at, or one nothing
                // listed explains, gets its reason.
                if let line = failures.resultLine(code) { progress.addMessage(line) }
                result = progress.outcome(code)
                progress.finish()
            }
        }
        // A worker that cannot start ends the operation with its reason, once.
        if started != ZPFM_OK {
            progress.failToStart(started)
            result = progress.outcome(started)
        }
    }
    func run() {
        start()
        progress.run()
    }
}

extension TransferRequest {
    /// Moving out of an archive removes the items from it (7zFM refuses such a
    /// move; DIVERGENCES.md), so it asks first, naming the archive that
    /// changes, in the core's words (zpf_transfer_move_out_text).
    @MainActor func moveOutConfirmation() -> NSAlert? {
        guard move, let identity else { return nil }
        let text = identity.moveOutText(count: names.count, part: 1)
        guard !text.isEmpty else { return nil }
        return Self.moveOutAlert(identity.moveOutText(count: names.count, part: 0), text)
    }
    /// The question titled title saying text, the items listed below it
    /// when given; Yes or No, No the default, as Qt and the Delete question
    /// ask.
    @MainActor static func moveOutAlert(_ title: String, _ text: String, items: String = "") -> NSAlert {
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = text
        if !items.isEmpty { alert.accessoryView = listedBelow(items, label: L("Selected archive members")) }
        alert.addButton(withTitle: L("No"))
        alert.addButton(withTitle: L("Yes"))
        alert.layout()
        alert.buttons[0].keyEquivalent = "\r"
        alert.buttons[1].keyEquivalent = ""
        alert.window.defaultButtonCell = alert.buttons[0].cell as? NSButtonCell
        return alert
    }
    /// Answers the question; true moves. Tests answer it themselves.
    @MainActor static var askMoveOut: (NSAlert) -> Bool = { $0.runModal() == .alertSecondButtonReturn }
    @MainActor func confirmMoveOut() -> Bool {
        guard let alert = moveOutConfirmation() else { return true }
        return Self.askMoveOut(alert)
    }
}

/// A box's list below its question, one item a line, read only.
@MainActor func listedBelow(_ text: String, label: String) -> NSView {
    let list = NSTextView(frame: NSRect(x: 0, y: 0, width: 420, height: 130))
    list.isEditable = false
    list.isSelectable = true
    list.font = .systemFont(ofSize: NSFont.systemFontSize)
    list.string = text
    list.setAccessibilityLabel(label)
    list.isVerticallyResizable = true
    list.textContainer?.widthTracksTextView = true
    let scroll = NSScrollView(frame: list.frame)
    scroll.documentView = list
    scroll.hasVerticalScroller = true
    return scroll
}

/// A message a command's plan says (ZPF_PLAN_QUESTION, ZPF_PLAN_ASK_OK): its
/// OK, as the plan takes it.
@MainActor func planMessage(_ plan: CommandPlan) -> Int64 {
    let alert = NSAlert()
    alert.messageText = plan.title
    alert.informativeText = plan.text
    alert.runModalDeclining()
    return ZPF_PLAN_OK
}

extension BrowserController {
    @objc func copyItems() { transferItems(move: false) }
    @objc func moveItems() { transferItems(move: true) }
    /// Copy to Same (Shift+F5): upstream's Copy dialog offering the focused
    /// item's name, read and run as Copy To is (OnCopy with copyToSame).
    @objc func copyToSame() { transferItems(move: false, copyToSame: true) }
    /// Move to Same (Shift+F6): upstream's Move dialog offering the focused
    /// item's name, to move or rename it (OnCopy with move and copyToSame).
    @objc func moveToSame() { transferItems(move: true, copyToSame: true) }
    /// Copy To, Move To, Copy to Same and Move to Same (Shift+F5 and
    /// Shift+F6: the dialog with the focused item's name), as the core plans
    /// upstream's OnCopy (zpf_command_plan): its questions, the dialog over
    /// its offer and information, the run, the panels it lists again and
    /// the marks it clears.
    func transferItems(move: Bool, copyToSame: Bool = false) {
        let pane = active
        // The source as this frontend runs it: its folder, and an archive
        // view's identity, where the gate allows the command.
        let source: (directory: String, identity: ArchiveReadIdentity?)
        let target: (directory: String, identity: ArchiveReadIdentity?)?
        do {
            if copyToSame {
                guard Engine.capabilities & ZPFM_CAP_TRANSFER != 0, try !move || pane.allowed("IDM_MOVE_TO")
                else { return }
                source = (pane.path, nil)
            } else {
                guard let selected = try pane.transferSource(move: move) else { return }
                source = (selected.directory, selected.identity)
            }
            target = try (twoPanels ? panes.first { $0 !== pane } : nil)?.transferDestination()
        } catch {
            // A gate, selection, item or identity that cannot be read is
            // said, and nothing starts.
            Self.sayTransferFailure(error)
            return
        }
        let symbol =
            copyToSame ? (move ? "ZPF_MOVE_SAME" : "ZPF_COPY_SAME") : (move ? "IDM_MOVE_TO" : "IDM_COPY_TO")
        var request: TransferRequest?
        do {
            try follow(try commandPlan(symbol, in: pane)) { plan in
                switch plan.step.kind {
                case ZPF_PLAN_QUESTION where plan.step.flags & ZPF_TRANSFER_PLAN_HIDDEN != 0:
                    // Tree view: a move asks about selected items in collapsed folders.
                    switch pane.askHiddenItems("IDM_MOVE_TO") {
                    case .all?: return (ZPF_PLAN_YES, nil)
                    case .shown?: return (ZPF_PLAN_NO, nil)
                    case nil: return (ZPF_PLAN_CANCEL, nil)
                    }
                case ZPF_PLAN_QUESTION where plan.step.flags & ZPF_TRANSFER_PLAN_MOVE_OUT != 0:
                    let alert = TransferRequest.moveOutAlert(plan.title, plan.text, items: plan.path)
                    return (TransferRequest.askMoveOut(alert) ? ZPF_PLAN_YES : ZPF_PLAN_NO, nil)
                case ZPF_PLAN_QUESTION:
                    return (planMessage(plan), nil)
                case ZPF_PLAN_DIALOG:
                    // The destinations used before (FM/CopyHistory), read before each
                    // dialog as upstream's ReadCopyHistory; out of memory, small
                    // settings outside any operation, ends 7zpfm at the fatal exit,
                    // as Qt's and GTK's.
                    let history: PathHistory
                    do { history = try exitingOnOutOfMemory { try PathHistory(ZPF_HISTORY_COPY) } } catch {
                        let alert = NSAlert()
                        alert.messageText = move ? L("Move") : L("Copy")
                        alert.informativeText = errorText(error)
                        alert.runModalDeclining()
                        return (ZPF_PLAN_CANCEL, nil)
                    }
                    request = TransferDestinationController(
                        directory: source.directory, names: plan.items, destination: plan.path, move: move,
                        identity: source.identity, destinationIdentity: target?.identity,
                        flat: pane.pathNames,
                        other: plan.name.isEmpty ? nil : plan.name, info: plan.text, history: history
                    ).run()
                    guard let request else { return (ZPF_PLAN_CANCEL, nil) }
                    return (ZPF_PLAN_OK, request.destination)
                default:
                    guard let request else { return (ZPFM_ERR_INTERNAL, nil) }
                    let transfer = try TransferController(request: request)
                    transfer.run()
                    return (transfer.result ?? ZPFM_ERR_INTERNAL, nil)
                }
            }
        } catch { Self.sayTransferFailure(error) }
    }
    static func sayTransferFailure(_ error: Error) {
        let alert = NSAlert()
        alert.messageText = L("Cannot transfer items")
        alert.informativeText = errorText(error)
        alert.runModalDeclining()
    }
}
