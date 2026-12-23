import AppKit
import Darwin
import CZpfm
import Zpfm

/// Lexical paths are preserved (including dangling links). Never resolve the
/// leaf through Foundation's file-reference URL or symlink convenience APIs.
struct ClipboardFileStamp: Equatable {
    let device: Int64, inode: Int64, mode: Int64, size: Int64
    let modifiedSeconds: Int64, modifiedNanos: Int64, changedSeconds: Int64, changedNanos: Int64
    /// The item itself (a link not followed) through the core's edge, at any
    /// path length (zpf_os_stamp); nil when it is not there. One that cannot
    /// be examined throws the system's reason.
    fileprivate static func examine(_ path: String, absence: UnsafeMutablePointer<Int32>? = nil) throws
        -> ZpfPathStamp?
    {
        var stamp = ZpfPathStamp()
        stamp.struct_size = Int64(MemoryLayout<ZpfPathStamp>.size)
        var error: Int64 = 0
        let result = engineResult([path]) { zpf_os_stamp($0[0], &stamp, &error) }
        // Out of memory is not the item's failure: it ends what stamps it.
        if result == ZPFM_ERR_NO_MEM { throw EngineError(code: result) }
        if result == 0 {
            absence?.pointee = Int32(error)  // ENOENT, or ENOTDIR: a folder above is a file
            return nil
        }
        guard result > 0 else {
            throw SettingsFailure(
                message: path + "\n" + (error != 0 ? systemErrorText(Int32(error)) : resultText(result)))
        }
        return stamp
    }
    init(_ path: String) throws {
        // A path that is not there gives the system's reason too. A special
        // file is stamped as any item is: the operation lists it and leaves it
        // out (zpf_transfer_sources_check, zpf_cli_desktop_selection).
        var why: Int32 = ENOENT
        guard let value = try Self.examine(path, absence: &why) else {
            throw SettingsFailure(message: path + "\n" + systemErrorText(why))
        }
        self.init(stamp: value)
    }
    private init(stamp value: ZpfPathStamp) {
        device = value.device
        inode = value.inode
        mode = value.mode
        size = value.size
        modifiedSeconds = value.modified_seconds
        modifiedNanos = value.modified_nanos
        changedSeconds = value.changed_seconds
        changedNanos = value.changed_nanos
    }
    /// A dropped or pasted path's stamp; nil when it has gone, which the copy
    /// leaves out and lists, as upstream's does ("Cannot find the file").
    /// Examined once: one that goes meanwhile is gone, not a failure.
    static func current(_ path: String) throws -> ClipboardFileStamp? {
        try examine(path).map { ClipboardFileStamp(stamp: $0) }
    }
}

@MainActor final class NativeFileSelection {
    let directory: String, identity: ArchiveReadIdentity?, flat: Bool
    /// An item's file where its export writes it: an archive's as the core's
    /// copy out writes it (Naming.archiveWritten: a '/' inside a name as
    /// '_'); a folder's item as it is named. A name that cannot be converted
    /// (out of memory) is thrown: the export's failure, nothing published.
    func exported(_ name: String) throws -> String {
        try identity == nil ? name : Naming.archiveWritten(name)
    }
    /// An item's own name as the pane shows it, for the clipboard's text.
    func shownLeaf(_ name: String) throws -> String {
        let leaf = (name as NSString).lastPathComponent
        return try identity == nil ? leaf : Naming.archiveShown(leaf)
    }
    private(set) var names: [String]
    /// Tree view: a drag holding selected items hidden in collapsed folders
    /// (their count), asked about when this app drops it as a move, and the
    /// items shown, which No moves; other programs are offered a copy only.
    var hidden: Int64 = 0
    var shownNames: [String] = []
    /// The items shown only (No to Tree view's question).
    func takeShown() {
        names = shownNames
        hidden = 0
    }
    let directories: Set<String>
    let token = UUID().uuidString
    var consumed = false
    /// Whether a drop of it in this process listed nothing: only then are the
    /// source's marks cleared (upstream's KillSelection after a drag).
    var clean = true
    /// Whether it was dropped in this process (on a pane or the window): an
    /// archive's items another program asks for (a file promise) are not.
    var droppedHere = false
    /// A drag made with the right mouse button: its drop shows upstream's menu.
    var right = false
    private let stamps: [String: ClipboardFileStamp]
    private let trashParents: [String: ClipboardFileStamp]
    let canTrash: Bool
    /// Stamps are kept for the Dock Trash only, which removes the items.
    /// which: Tree view's answer about hidden items (a Cut's).
    init(pane: PaneController, cut: Bool, _ which: PaneController.HiddenItems = .all) throws {
        guard let source = try pane.transferSource(move: cut, smart: false, which) else {
            throw SettingsFailure(message: L("Select transferable items in a current folder."))
        }
        directory = source.directory
        identity = source.identity
        flat = pane.pathNames
        canTrash = source.identity == nil && pane.canDelete
        // Folders among the items, hidden ones (Tree view) included.
        directories = Set(
            try pane.operatedRows(
                pane.selection(which == .shown ? ZPF_SEL_OPERATED_SHOWN : ZPFM_SEL_OPERATED)
            )
            .filter(\.isFolder).map(\.name))
        // Flat parent+child selections are one operation, not two exports
        // (zpf_names_topmost).
        names = try RelativeOperationPath.topmost(source.names)
        if identity == nil {
            var captured: [String: ClipboardFileStamp] = [:]
            for name in names {
                captured[name] = try ClipboardFileStamp((directory as NSString).appendingPathComponent(name))
            }
            stamps = captured
            var parents: [String: ClipboardFileStamp] = [:]
            for name in names {
                for parent in Self.folders(above: (directory as NSString).appendingPathComponent(name))
                where parents[parent] == nil {
                    parents[parent] = try ClipboardFileStamp(parent)
                }
            }
            trashParents = parents
        } else {
            stamps = [:]
            trashParents = [:]
        }
    }
    /// The folders path is in, its own first, up to the root's child: the
    /// chain a Trash run checks for the item at path.
    private static func folders(above path: String) -> [String] {
        var folders: [String] = []
        var parent = (path as NSString).deletingLastPathComponent
        while parent != "/" && !parent.isEmpty {
            folders.append(parent)
            parent = (parent as NSString).deletingLastPathComponent
        }
        return folders
    }
    /// A Copy's or Cut's items as the core's plan took them (zpf_command_plan).
    init(directory: String, identity: ArchiveReadIdentity?, names: [String], flat: Bool) {
        self.directory = directory
        self.identity = identity
        self.names = names
        self.flat = flat
        directories = []
        stamps = [:]
        trashParents = [:]
        canTrash = false
    }
    /// A Cut is used once, and an archive's items need the archive as it was;
    /// files on disk are pasted as they are now, as upstream's drag copies
    /// what is there at the drop (a file that has gone is listed by the copy).
    /// An archive's check that fails is thrown, never "changed".
    var current: Bool { get throws { try !consumed && identity?.isCurrent != false } }
    func validate() throws {
        guard try current else {
            throw SettingsFailure(message: frontendText(ZPF_FRONTEND_TEXT_SOURCE_CHANGED))
        }
    }
    /// Dock Trash is explicit consent for recoverable removal, irrespective of
    /// Options/UseTrash. Consume once before touching paths or entering callbacks.
    /// File-URL moves are destination-owned and never enter this method. An item
    /// that cannot be moved is asked about (zpfm_trash.h); what was left is
    /// thrown as one message after the rest was moved. Out of memory ends the
    /// run, nothing asked and later items left: what was left, then why.
    @discardableResult func trash(
        move: (DeleteRequest, String) throws -> URL? = { try $0.execute($1) },
        ask: (_ name: String, _ failure: String) -> (answer: Int64, all: Bool) = {
            name, failure in MainActor.assumeIsolated { DeleteController.askTrash(name, failure) }
        }
    ) throws -> [URL] {
        guard !consumed else { return [] }
        consumed = true
        guard identity == nil else {
            throw SettingsFailure(
                message: L(
                    "Archive members cannot be moved to Trash. Dragging an archive exports copies; the original members are retained."
                ))
        }
        guard canTrash else {
            throw SettingsFailure(message: L("Moving these items to Trash is unavailable."))
        }
        let request = try DeleteRequest(
            directory: directory, names: names, mode: .trash, flat: flat)
        var destinations: [URL] = [], skipped: [String] = []
        var run = ZpfTrashRun()
        run.struct_size = Int64(MemoryLayout<ZpfTrashRun>.size)
        _ = zpf_trash_begin(&run, Int64(names.count))
        while zpf_trash_done(&run) == 0 {
            let name = names[Int(run.item)]
            do {
                // Compare parent identity, not timestamps (earlier removals change
                // the directory). This also rejects replaced path components:
                // the item's own folders, not the other items'.
                for path in Self.folders(above: (directory as NSString).appendingPathComponent(name)) {
                    let now = try ClipboardFileStamp(path)
                    guard let old = trashParents[path], now.device == old.device, now.inode == old.inode,
                        now.mode == old.mode
                    else {
                        throw SettingsFailure(message: L("Source folder changed. Select the source again."))
                    }
                }
                // An item that is not there, or not the one captured, has
                // changed; out of memory is not a change.
                let now: ClipboardFileStamp?
                do {
                    now = try ClipboardFileStamp((directory as NSString).appendingPathComponent(name))
                } catch let failure as EngineError {
                    throw failure
                } catch { now = nil }
                guard let old = stamps[name], now == old else {
                    throw SettingsFailure(message: L("Source changed. Select it again: %1", name))
                }
                if let destination = try move(request, name) { destinations.append(destination) }
                _ = zpf_trash_result(&run, ZPFM_OK)
            } catch {
                let reason = (error as? SettingsFailure)?.message ?? errorText(error)
                let next = zpf_trash_result(&run, DeleteRequest.trashResult(error))
                if next < 0 {
                    skipped.append(reason)
                    break
                }
                guard next == ZPF_TRASH_ASK else {
                    skipped.append(name + "\n" + reason)
                    continue
                }
                let (answer, all) = ask(name, reason)
                if answer == ZPF_TRASH_SKIP { skipped.append(name + "\n" + reason) }
                _ = zpf_trash_answer(&run, answer, all ? 1 : 0)
            }
        }
        // Each item left where it was, with its reason; nothing more.
        if !skipped.isEmpty { throw SettingsFailure(message: skipped.joined(separator: "\n")) }
        return destinations
    }
    func request(to destination: (directory: String, identity: ArchiveReadIdentity?), move: Bool) throws
        -> TransferRequest
    {
        try validate()
        return try TransferRequest(
            directory: directory, names: names, destination: destination.directory, move: move,
            identity: identity, destinationIdentity: destination.identity, flat: flat)
    }
}

/// Export directories outlive pasteboard ownership AND process exit: a
/// receiver can still read the URLs after either. Delete Temporary Files
/// removes them once their session has ended (DIVERGENCES.md); one that was
/// never published is removed at once.
@MainActor final class NativeExportLease {
    let directory: String
    private(set) var published = false
    private var discarded = false
    init() throws {
        directory = try NativeScratch.item("exports")
    }
    /// The items, in the item itself, as Qt's and upstream's temporary folder
    /// hold them.
    var files: String { directory }
    func publish() throws {
        published = true
    }
    /// Removes an export that was never published, with everything in it; one
    /// that cannot be removed says why.
    func discardUnpublished() {
        guard !published, !discarded else { return }
        discarded = true
        do {
            try NativeScratch.discard(directory)
        } catch {
            // Said once the caller's work is over: a drag's last promise
            // discards from inside a main-queue block.
            let message = frontendText(ZPF_FRONTEND_TEXT_REMOVE_FOLDER, errorText(error))
            DispatchQueue.main.async {
                MainActor.assumeIsolated {
                    let alert = NSAlert()
                    alert.messageText = L("File clipboard and drag/drop")
                    alert.informativeText = message
                    alert.runModalDeclining()
                }
            }
        }
    }
}

/// A file of 7zpfm's own drag, as its URL writes it, with the drag's mark:
/// "left" or "right" for the mouse button, so that another 7zpfm instance
/// takes it as upstream takes a drag from 7-Zip in any process (its
/// registered "7-Zip::SetTargetFolder"): copied or moved, not made an archive.
/// The mark chooses only between those two, after the user's own drop.
final class NativeDragURL: NSObject, NSPasteboardWriting, @unchecked Sendable {
    static let type = NSPasteboard.PasteboardType("org.7zpfm.drag")
    let url: NSURL
    let button: String
    init(_ url: URL, right: Bool) {
        self.url = url as NSURL
        button = right ? "right" : "left"
    }
    func writableTypes(for pasteboard: NSPasteboard) -> [NSPasteboard.PasteboardType] {
        url.writableTypes(for: pasteboard) + [Self.type]
    }
    func writingOptions(forType type: NSPasteboard.PasteboardType, pasteboard: NSPasteboard)
        -> NSPasteboard.WritingOptions
    {
        type == Self.type ? [] : url.writingOptions(forType: type, pasteboard: pasteboard)
    }
    func pasteboardPropertyList(forType type: NSPasteboard.PasteboardType) -> Any? {
        type == Self.type ? button : url.pasteboardPropertyList(forType: type)
    }
}

@MainActor final class NativeFileClipboard: NSObject, NSDraggingSource {
    static let tokenType = NSPasteboard.PasteboardType("org.7zpfm.private-file-selection")
    static let dragType = NativeDragURL.type
    static let shared = NativeFileClipboard()
    /// The pasteboard Edit's Copy, Cut and Paste take when given none: the
    /// general one; tests give one of their own.
    static var board = NSPasteboard.general
    static let types: [NSPasteboard.PasteboardType] =
        [.fileURL, tokenType, dragType, .URL]
        + NSFilePromiseReceiver.readableDraggedTypes.map { NSPasteboard.PasteboardType($0) }
    private var clipboard:
        (selection: NativeFileSelection, revision: Int, cut: Bool, board: NSPasteboard.Name)?
    private var dragging: NativeFileSelection?
    private weak var dragPane: PaneController?
    /// The pane this process's drag in progress came from.
    var dragSourcePane: PaneController? { dragging != nil ? dragPane : nil }
    private weak var dragSession: AnyObject?
    /// Starts AppKit's drag session for a drag's items, from view: the session,
    /// which its end names (dragEnded). Tests run the drop themselves.
    static var startSession: (NSView, [NSDraggingItem], NSEvent, NativeFileClipboard) -> AnyObject = {
        view, items, event, source in
        view.beginDraggingSession(with: items, event: event, source: source)
    }
    private var promises: [NativeArchivePromise] = []
    private var dragLease: NativeExportLease?
    private(set) var busy = false
    var observeDragEnd: ((NSDragOperation) -> Void)?
    /// While a drag's own copy runs (an export, a promise, a drop onto a
    /// folder on disk in this app), the rows its progress window lists, shown
    /// again once it is done (dragMessages).
    var dragRows: [String]?
    /// While a promise's copy runs, the answers its files that met files were
    /// given (TransferController.answered).
    var dragAnswers: [(incoming: String, answer: Int64)]?
    /// And the items that failed (TransferController.failedItems).
    var dragFailures: [(path: String, code: Int64)]?
    /// The rows of the export made as the drag began, and of its drop in this
    /// app, shown when it ends.
    private var exportRows: [String] = []
    /// A transfer in its progress window, as Copy To runs it, its rows and
    /// answers kept for the drag that runs it.
    static let windowedTransfer: (TransferRequest) throws -> Int64 = { request in
        let controller = try TransferController(request: request)
        controller.run()
        NativeFileClipboard.shared.dragRows?.append(contentsOf: controller.itemRows)
        NativeFileClipboard.shared.dragAnswers?.append(contentsOf: controller.answered)
        NativeFileClipboard.shared.dragFailures?.append(contentsOf: controller.failedItems)
        return controller.result ?? ZPFM_ERR_INTERNAL
    }
    // Use the same progress/replacement worker as Copy To, including for promises.
    var runTransfer: (TransferRequest) throws -> Int64 = NativeFileClipboard.windowedTransfer
    /// Upstream's "7-Zip: Diagnostic messages" after a drag whose copies listed
    /// messages (PanelDrag.cpp); nothing for none.
    func dragMessages(_ rows: [String]) {
        guard !rows.isEmpty else { return }
        MessagesController(rows: rows).run()
    }
    /// A failure its progress window has shown already: nothing more is said.
    struct Reported: Error { let code: Int64 }
    /// A transfer that left inputs out has listed them in its progress window;
    /// its positive result is returned, a failure thrown (said once, there).
    @discardableResult func execute(_ request: TransferRequest) throws -> Int64 {
        let code = try runTransfer(request)
        // A cancel says nothing, as upstream's does.
        guard code != ZPFM_ERR_ABORTED else { throw CancellationError() }
        guard code >= ZPFM_OK else { throw Reported(code: code) }
        return code
    }
    func error(_ error: Error) {
        guard !(error is CancellationError), !(error is Reported) else { return }
        let alert = NSAlert()
        alert.messageText = L("File clipboard and drag/drop")
        alert.informativeText = errorText(error)
        alert.runModalDeclining()
    }
    /// The local files on board; checked as the core checks them unless
    /// checked is false (Paste is offered for local files, and the paste says
    /// why it cannot take them).
    static func urls(_ board: NSPasteboard, checked: Bool = true) throws -> [URL] {
        guard let items = board.pasteboardItems, !items.isEmpty else {
            throw SettingsFailure(message: L("No local file URLs on the pasteboard."))
        }
        var urls: [URL] = []
        for item in items {
            guard let text = item.string(forType: .fileURL), let url = URL(string: text),
                url.isFileURL, url.host == nil || url.host == "" || url.host == "localhost",
                url.query == nil, url.fragment == nil, isEngineText(url.path), url.path.hasPrefix("/"),
                url.path != "/"
            else {
                throw SettingsFailure(
                    message: L("Only local file URLs are supported; remote URLs are unavailable."))
            }
            urls.append(fileURL(url.path))
        }
        // The paths as the core checks them for every frontend
        // (zpf_transfer_sources_check): never cleaned, none twice, no two with
        // one name, no folder with an item below it (a special file is kept,
        // for the copy to list and leave out).
        guard checked else { return urls }
        let paths = urls.map(\.path)
        var index: Int64 = -1, error: Int64 = 0
        let reason = engineResult(paths) { list in
            zpf_transfer_sources_check(list, Int64(list.count), &index, &error)
        }
        guard reason >= 0 else { throw SettingsFailure(message: resultText(reason)) }
        guard reason == ZPF_SOURCES_OK else {
            let path = paths.indices.contains(Int(index)) ? paths[Int(index)] : ""
            throw SettingsFailure(
                message: try withEngineText(path) { path in
                    coreText { zpf_transfer_sources_text(reason, path, error, $0, $1, $2, $3) }
                })
        }
        return urls
    }
    /// keepingWhatWasMade: a drag's, which goes on with what an export that
    /// failed made (its window has listed the rest); a cancel still ends it,
    /// and so does out of memory, which its window has said: nothing it made
    /// is kept.
    func export(_ selection: NativeFileSelection, keepingWhatWasMade: Bool = false) throws
        -> NativeExportLease
    {
        try selection.validate()
        let lease = try NativeExportLease()
        do {
            do {
                try execute(selection.request(to: (lease.files, nil), move: false))
            } catch let failure as Reported where keepingWhatWasMade && failure.code != ZPFM_ERR_NO_MEM {}
            try selection.validate()
            return lease
        } catch {
            lease.discardUnpublished()
            throw error
        }
    }
    /// The names of selection that lease's export made, a link as itself, at
    /// any depth (a Flat View item keeps its folders), each examined once:
    /// one not there is left out; one that cannot be examined is thrown with
    /// the system's reason, and a name whose file cannot be named or whose
    /// path cannot be copied (out of memory) is thrown.
    private func made(_ selection: NativeFileSelection, in lease: NativeExportLease) throws -> [String] {
        try selection.names.filter {
            try ClipboardFileStamp.examine(lease.files + "/" + selection.exported($0)) != nil
        }
    }
    /// A box a clipboard command's plan says (ZPF_PLAN_ASK_OK), titled title.
    /// Tests answer it themselves.
    static var say: (_ title: String, _ text: String) -> Void = { title, text in
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = text
        alert.runModalDeclining()
    }
    /// A step's work that throws: said, and its failure given to the plan.
    private func attempt(_ body: () throws -> (Int64, String?)) -> (Int64, String?) {
        do { return try body() } catch {
            self.error(error)
            return (ZPFM_ERR_INVALID_ARG, nil)
        }
    }
    /// Copy and Cut as the core plans them (zpf_command_plan): Tree view's
    /// question for Cut, an archive's items exported for other programs (this
    /// app pastes from the archive itself), and the pasteboard written unless
    /// another program replaced it meanwhile.
    func copy(_ pane: PaneController, cut: Bool, board: NSPasteboard = NativeFileClipboard.board) throws {
        guard !busy else { return }
        guard let source = try pane.transferSource(move: cut, smart: false), let folder = pane.folder else {
            throw SettingsFailure(message: L("Select transferable items in a current folder."))
        }
        busy = true
        defer { busy = false }
        let revision = board.changeCount
        var export: String?
        let plan = try CommandPlan(
            cut ? "IDM_EDIT_CUT" : "IDM_EDIT_COPY", pane: 0, here: folder, path: pane.path, there: nil)
        while plan.step.kind != ZPF_PLAN_DONE {
            var outcome: (Int64, String?) = (ZPFM_OK, nil)
            if plan.step.kind == ZPF_PLAN_QUESTION && plan.step.flags & ZPF_CLIPBOARD_PLAN_HIDDEN != 0 {
                switch pane.askHiddenItems("IDM_EDIT_CUT") {
                case .all?: outcome.0 = ZPF_PLAN_YES
                case .shown?: outcome.0 = ZPF_PLAN_NO
                case nil: outcome.0 = ZPF_PLAN_CANCEL
                }
            } else if plan.step.kind == ZPF_PLAN_QUESTION {
                Self.say(plan.title, plan.text)
            } else if plan.step.what == ZPF_CLIPBOARD_PLAN_STAGE {
                do {
                    export = try NativeScratch.item("exports")
                    outcome.1 = export
                } catch { outcome = (ZPFM_ERR_WRITE, errorText(error)) }
            } else if plan.step.what == ZPF_CLIPBOARD_PLAN_EXPORT {
                outcome = attempt {
                    let request = try TransferRequest(
                        directory: source.directory, names: plan.items, destination: plan.name, move: false,
                        identity: source.identity, flat: pane.pathNames)
                    return (try runTransfer(request), nil)
                }
            } else if plan.step.what == ZPF_CLIPBOARD_PLAN_DISCARD {
                do { try NativeScratch.discard(plan.path) } catch {
                    outcome = (ZPFM_ERR_WRITE, errorText(error))
                }
            } else if board.changeCount != revision {
                outcome.0 = ZPF_CLIPBOARD_PLAN_REPLACED
            } else {
                // Other programs read the files, an archive's where its export
                // wrote them; Copy's names go as text too (DIVERGENCES.md).
                let selection = NativeFileSelection(
                    directory: source.directory, identity: source.identity, names: plan.items,
                    flat: pane.pathNames)
                let root = export ?? source.directory
                // A file whose name cannot be had (out of memory) ends the
                // export before anything is written: the plan says why.
                do {
                    let items = try selection.names.map { name -> NSPasteboardItem in
                        let item = NSPasteboardItem()
                        item.setString(
                            fileURL((root as NSString).appendingPathComponent(try selection.exported(name)))
                                .absoluteString,
                            forType: .fileURL)
                        item.setString(selection.token, forType: Self.tokenType)
                        return item
                    }
                    if !plan.text.isEmpty { items.first?.setString(plan.text, forType: .string) }
                    board.clearContents()
                    if board.writeObjects(items) {
                        clipboard = (selection, board.changeCount, cut, board.name)
                    } else {
                        outcome = (ZPFM_ERR_WRITE, L("Cannot publish files to the pasteboard."))
                    }
                } catch {
                    outcome = ((error as? EngineError)?.code ?? ZPFM_ERR_INTERNAL, errorText(error))
                }
            }
            try plan.next(outcome.0, outcome.1)
        }
    }
    private func owned(_ board: NSPasteboard) -> NativeFileSelection? {
        guard let saved = clipboard, saved.board == board.name, saved.revision == board.changeCount,
            board.pasteboardItems?.allSatisfy({ $0.string(forType: Self.tokenType) == saved.selection.token })
                == true
        else { return nil }
        return saved.selection
    }
    func destination(_ pane: PaneController, row: Int = -1) throws -> (
        directory: String, identity: ArchiveReadIdentity?
    ) {
        // In Volumes a volume's row takes a drop, into the volume, as
        // upstream's highlighted drive.
        if pane.path == "zpfm:volumes", let volume = pane.item(at: row) { return (volume.path, nil) }
        guard let current = try pane.transferDestination() else {
            throw SettingsFailure(message: L("This folder cannot accept files."))
        }
        // A folder row takes a drop only on disk, as upstream's (an archive
        // takes it into its current folder): nothing is opened to decide.
        // ".." takes none (PanelDrag.cpp): its row is no item.
        guard current.identity == nil, let folder = pane.item(at: row), folder.isFolder else {
            return current
        }
        return ((current.directory as NSString).appendingPathComponent(folder.name), nil)
    }
    /// Paste as the core plans it (zpf_command_plan): what the pasteboard
    /// holds, read here, into the pane's folder, this app's own Copy or Cut
    /// from its source; after a complete move the pasteboard cleared, never a
    /// newer one. True when every item went (a move kept no source).
    @discardableResult func paste(
        _ pane: PaneController, board: NSPasteboard = NativeFileClipboard.board, forceMove: Bool = false
    )
        throws -> Bool
    {
        guard !busy else { throw SettingsFailure(message: L("A file transfer is already running.")) }
        let selection = owned(board)
        // Another program's files, each name as its folder stores it.
        let paths = selection == nil ? try Self.urls(board, checked: false).map { storedPath($0.path) } : []
        let moving = forceMove || (selection != nil && clipboard?.cut == true)
        let target = try destination(pane)
        guard let folder = pane.folder else { return false }
        busy = true
        defer { busy = false }
        let revision = board.changeCount
        var complete = false
        let plan = try CommandPlan(
            "IDM_EDIT_PASTE", pane: 0, here: folder, path: pane.path, there: nil,
            items: selection?.names ?? paths,
            flags: (selection != nil ? ZPF_PASTE_PLAN_OWN : 0) | (moving ? ZPF_PASTE_PLAN_MOVE : 0))
        while plan.step.kind != ZPF_PLAN_DONE {
            var outcome: (Int64, String?) = (ZPFM_OK, nil)
            if plan.step.kind == ZPF_PLAN_QUESTION && plan.step.flags & ZPF_PASTE_PLAN_MOVE_OUT != 0 {
                let alert = TransferRequest.moveOutAlert(plan.title, plan.text, items: plan.path)
                outcome.0 = TransferRequest.askMoveOut(alert) ? ZPF_PLAN_YES : ZPF_PLAN_NO
            } else if plan.step.kind == ZPF_PLAN_QUESTION {
                Self.say(plan.title, plan.text)
            } else if plan.step.kind == ZPF_PLAN_LIST {
                pane.reload()
            } else if let selection, plan.step.what == ZPF_PASTE_PLAN_SOURCE {
                // The archive a move out of it changes.
                outcome = (
                    try selection.current ? ZPFM_OK : ZPFM_ERR_CHANGED,
                    try selection.identity?.text(ZPF_OPERATION_IDENTITY_PHYSICAL)
                )
            } else if plan.step.what == ZPF_PASTE_PLAN_CLEAR {
                if revision == board.changeCount {
                    board.clearContents()
                    clipboard = nil
                }
            } else {
                outcome = attempt {
                    let request =
                        try selection?.request(to: target, move: moving)
                        ?? TransferRequest(
                            paths: plan.items, destination: target.directory, move: moving,
                            destinationIdentity: target.identity)
                    // Used once, before any worker or modal callback.
                    if moving { selection?.consumed = true }
                    let code = try runTransfer(request)
                    complete = code >= ZPFM_OK && code != ZPFM_COMPLETED_SOURCES_RETAINED
                    return (code, nil)
                }
            }
            try plan.next(outcome.0, outcome.1)
        }
        return complete
    }
    func canPaste(_ pane: PaneController, board: NSPasteboard = NativeFileClipboard.board) -> Bool {
        guard !busy, pane.offers({ try pane.transferDestination() }) else { return false }
        // An archive's check that fails offers Paste, which says why.
        if let selected = owned(board) { return pane.offers { try selected.current ? true : nil } }
        return (try? Self.urls(board, checked: false)) != nil
    }
    /// The paths a drag brings: this app's own selection, or the pasteboard's.
    private func dragPaths(_ info: NSDraggingInfo, own: NativeFileSelection?) -> [String] {
        if let own { return own.names.map { (own.directory as NSString).appendingPathComponent($0) } }
        return (try? Self.urls(info.draggingPasteboard, checked: false))?.map(\.path) ?? []
    }
    /// Why another program's files fail the core's check
    /// (zpf_transfer_sources_check) for policy, nil when it takes them: a copy
    /// or a move takes them only when they pass; a drop that makes an archive
    /// leaves their names to Add's run, as upstream's 7zG, and the right
    /// button's menu checks them once Copy or Move is chosen. refusal is the
    /// check's answer, kept for the drag (dropSource).
    private func unchecked(_ refusal: Error?, own: NativeFileSelection?, policy: Int64) -> Error? {
        guard own == nil, policy & (ZPF_DROP_ADD | ZPF_DROP_MENU) == 0 else { return nil }
        return refusal
    }
    /// Another program's files a drag brings, decoded as it enters and kept
    /// while it moves, as Qt's dragFiles keeps them: a pointer move does not
    /// decode every path again. Whether they are local files, and why the
    /// core's check refuses them (nil when it takes them). made: the drop,
    /// which decodes them again.
    private var foreignCache: (drag: Int, local: Bool, refusal: Error?)?
    private func foreignFiles(_ info: NSDraggingInfo, made: Bool) -> (local: Bool, refusal: Error?) {
        if !made, let cached = foreignCache, cached.drag == info.draggingSequenceNumber {
            return (cached.local, cached.refusal)
        }
        let board = info.draggingPasteboard
        let local = (try? Self.urls(board, checked: false)) != nil
        var refusal: Error?
        if local {
            do { _ = try Self.urls(board) } catch { refusal = error }
        }
        foreignCache = (info.draggingSequenceNumber, local, refusal)
        return (local, refusal)
    }
    /// Whether every dragged item is on the destination's volume, worked out
    /// once per drag and destination (zpf_transfer_same_volume).
    private var volumeCache: (drag: Int, destination: String, same: Int64)?
    private func sameVolume(_ info: NSDraggingInfo, own: NativeFileSelection?, destination: String) -> Int64 {
        if let cached = volumeCache, cached.drag == info.draggingSequenceNumber,
            cached.destination == destination
        {
            return cached.same
        }
        let paths = dragPaths(info, own: own)
        // Paths that cannot reach C whole are not on any volume.
        let answer =
            paths.isEmpty
            ? 0
            : engineResult(paths + [destination]) { list in
                zpf_transfer_same_volume(list, Int64(list.count - 1), list[list.count - 1])
            }
        let same: Int64 = answer == ZPFM_ERR_TEXT_NUL ? 0 : answer
        volumeCache = (info.draggingSequenceNumber, destination, same)
        return same
    }
    /// Where a drop is: over a pane's list (its rows count), over the rest of
    /// a pane (its path box, status line), or over the window outside the
    /// panes, which the focused pane takes (during a drag from one pane, the
    /// other).
    enum DropArea { case list, pane, window }
    /// A drop as upstream's CDropTarget decides it (zpf_transfer_drop):
    /// another program's files onto a folder on disk, and any drop on the
    /// window, make an archive; a 7zpfm drag (another instance's too) is
    /// copied or moved, Option copying, Command moving (both: refused, as a
    /// link would be); with neither, items on the destination's volume move,
    /// others are copied; onto an archive always a copy into its current
    /// folder, asked first; a drag made with the right button offers
    /// upstream's menu; the pane it came from takes none, but on the window.
    /// nil when the pane takes no drop. made: the drop was made (a pane whose
    /// provider cannot be read takes none, said once made).
    private func dropRequest(
        _ info: NSDraggingInfo, pane: PaneController, row: Int, area: DropArea, own: NativeFileSelection?,
        made: Bool
    ) -> DropDecision? {
        let volumes = pane.path == "zpfm:volumes"
        // Whether the pane takes items (the paste gate): an archive that
        // cannot change takes none, though a drop on the window over it still
        // makes an archive elsewhere.
        // One whose gate (an archive's write state among what it reads) or
        // identity cannot be read takes none either, its failure kept
        // (unread): the drop is refused, and says why once made (refuses).
        let current: (directory: String, identity: ArchiveReadIdentity?)?, unread: Error?
        do {
            current = try pane.transferDestination()
            unread = nil
        } catch {
            current = nil
            // A volume's row takes a drop whatever the gate says.
            unread = volumes ? nil : error
        }
        guard volumes || current != nil || unread != nil || area == .window else { return nil }
        let archive: Bool
        if let current {
            archive = current.identity != nil
        } else if volumes {
            archive = false
        } else {
            // So is one whose provider cannot be read: refused, quietly while
            // dragged over, said once made.
            do { archive = try pane.filesystemDirectory == nil } catch {
                if made { self.error(error) }
                return nil
            }
        }
        let rowItem = area == .list && !archive && unread == nil ? pane.item(at: row) : nil
        let folderRow = rowItem.map { volumes || $0.isFolder } ?? false
        let target: String? =
            volumes
            ? (folderRow ? rowItem?.path : nil)
            : folderRow
                ? ((current?.directory ?? "") as NSString).appendingPathComponent(rowItem?.name ?? "")
                : current?.directory
        let flags = Self.modifierFlags()
        let mask = info.draggingSourceOperationMask
        // Some AppKit versions filter Command-drag to the legacy generic bit.
        let allowed =
            (mask.contains(.copy) ? ZPF_DROP_ALLOW_COPY : 0)
            | (mask.contains(.move) || mask.contains(.generic) ? ZPF_DROP_ALLOW_MOVE : 0)
        let marked = info.draggingPasteboard.pasteboardItems?.first?.string(forType: Self.dragType)
        var request = ZpfDropRequest(
            struct_size: Int64(MemoryLayout<ZpfDropRequest>.size),
            target: archive ? ZPF_DROP_ON_ARCHIVE : volumes ? ZPF_DROP_ON_VOLUMES : ZPF_DROP_ON_FOLDER,
            window: area == .window ? 1 : 0, folder_row: folderRow ? 1 : 0,
            own: own != nil || marked != nil ? 1 : 0, right: (own?.right ?? (marked == "right")) ? 1 : 0,
            key: zpf_transfer_drop_key(flags.contains(.option) ? 1 : 0, flags.contains(.command) ? 1 : 0, 0),
            allowed: allowed, same_volume: 0, source_panel: own != nil && dragPane === pane ? 1 : 0)
        if !archive, area != .window, let target {
            request.same_volume = sameVolume(info, own: own, destination: target)
        }
        return (request, target, volumes || current != nil, unread)
    }
    /// A drop's request, where it goes, whether the pane takes items, and why
    /// it takes none when its state cannot be read (dropRequest).
    private typealias DropDecision = (request: ZpfDropRequest, target: String?, takes: Bool, unread: Error?)
    /// ZPF: upstream asks to copy into an archive it cannot change and then
    /// fails: such an archive takes no copy, a drop on the window over it
    /// still makes an archive.
    private func refused(_ policy: Int64, takes: Bool) -> Bool {
        policy < 0 || policy & ZPF_DROP_REFUSE != 0
            || (!takes
                && (policy & ZPF_DROP_CONFIRM != 0
                    || (policy & ZPF_DROP_MENU != 0 && policy & ZPF_DROP_MENU_COPY_TO != 0)))
    }
    /// Whether drop is refused: as refused decides, and always onto a pane
    /// (not the window) whose state cannot be read. made: the drop was made,
    /// and one refused only for that state says why, once; the drag over it
    /// stays quiet.
    private func refuses(_ drop: DropDecision, _ policy: Int64, made: Bool) -> Bool {
        guard refused(policy, takes: drop.takes) || (drop.unread != nil && drop.request.window == 0) else {
            return false
        }
        if made, let unread = drop.unread, !refused(policy, takes: true) { self.error(unread) }
        return true
    }
    /// The drag's own selection when it comes from this process, and whether
    /// the pane takes it at all; another program's files are taken when they
    /// are local, refusal saying why the core's check refuses them
    /// (foreignFiles). made: the drop.
    private func dropSource(_ info: NSDraggingInfo, pane: PaneController, made: Bool)
        -> (own: NativeFileSelection?, ok: Bool, refusal: Error?)
    {
        guard !busy else { return (nil, false, nil) }
        let own = info.draggingSource as? NativeFileClipboard === self ? dragging : nil
        if own == nil {
            let files = foreignFiles(info, made: made)
            return (own, files.local, files.refusal)
        }
        // An archive's check that fails takes the drag: the drop's plan checks
        // it again (ZPF_DROP_PLAN_SOURCE) and says why.
        if own?.consumed == true || (try? own?.identity?.isCurrent) == false { return (own, false, nil) }
        return (own, true, nil)
    }
    func dragOperation(_ info: NSDraggingInfo, pane: PaneController, row: Int, area: DropArea = .list)
        -> NSDragOperation
    {
        let source = dropSource(info, pane: pane, made: false)
        guard source.ok,
            var drop = dropRequest(info, pane: pane, row: row, area: area, own: source.own, made: false)
        else { return [] }
        let policy = zpf_transfer_drop(&drop.request)
        guard !refuses(drop, policy, made: false),
            unchecked(source.refusal, own: source.own, policy: policy) == nil
        else { return [] }
        return policy & ZPF_DROP_MOVE != 0 ? .move : .copy
    }
    /// The modifier keys a drop is made with: Option and Command for upstream's
    /// Ctrl and Shift. Tests give their own.
    static var modifierFlags: () -> NSEvent.ModifierFlags = { NSEvent.modifierFlags }
    /// Upstream's question before a drop copies into an archive's folder, in
    /// the words of the drop's plan, title and text; only Yes copies. Tests
    /// answer it themselves.
    static var confirmArchiveDrop: (_ folder: String, _ title: String, _ text: String) -> Bool = {
        _, title, text in
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = text
        alert.addButton(withTitle: L("Yes"))
        alert.addButton(withTitle: L("No"))
        alert.addButton(withTitle: L("Cancel")).keyEquivalent = "\u{1b}"
        return alert.runModal() == .alertFirstButtonReturn
    }
    /// Upstream's menu for a drop made with the right mouse button
    /// (Drag_OnContextMenu): the ZPF_DROP_MENU_* items of policy, then Cancel.
    /// The item chosen, 0 for Cancel. Tests answer it themselves.
    static var chooseDropMenu: (Int64) -> Int64 = { policy in
        final class Choice: NSObject {
            var item: Int64 = 0
            @objc func choose(_ sender: NSMenuItem) { item = Int64(sender.tag) }
        }
        let choice = Choice()
        let menu = NSMenu()
        menu.autoenablesItems = false
        for item in [ZPF_DROP_MENU_COPY, ZPF_DROP_MENU_MOVE, ZPF_DROP_MENU_COPY_TO, ZPF_DROP_MENU_ADD]
        where policy & item != 0 {
            let entry = NSMenuItem(
                title: coreText { zpf_transfer_drop_menu_text(item, $0, $1, $2, $3) },
                action: #selector(Choice.choose(_:)), keyEquivalent: "")
            entry.tag = Int(item)
            entry.target = choice
            menu.addItem(entry)
        }
        menu.addItem(.separator())
        let cancel = NSMenuItem(
            title: coreText { zpf_transfer_drop_menu_text(0, $0, $1, $2, $3) },
            action: #selector(Choice.choose(_:)), keyEquivalent: "")
        cancel.target = choice
        menu.addItem(cancel)
        menu.popUp(positioning: nil, at: NSEvent.mouseLocation, in: nil)
        return choice.item
    }
    func drop(_ info: NSDraggingInfo, pane: PaneController, row: Int, area: DropArea = .list) -> Bool {
        let source = dropSource(info, pane: pane, made: true)
        guard source.ok,
            var drop = dropRequest(info, pane: pane, row: row, area: area, own: source.own, made: true)
        else { return false }
        var policy = zpf_transfer_drop(&drop.request)
        guard !refuses(drop, policy, made: true) else { return false }
        if let why = unchecked(source.refusal, own: source.own, policy: policy) {
            self.error(why)
            return false
        }
        if policy & ZPF_DROP_MENU != 0 {
            let item = Self.chooseDropMenu(policy)
            policy = zpf_transfer_drop_choice(&drop.request, item)
            guard item == 0 || !refuses(drop, policy, made: true) else { return false }
            if item != 0, let why = unchecked(source.refusal, own: source.own, policy: policy) {
                self.error(why)
                return false
            }
        }
        do {
            return try follow(
                info, pane: pane, own: source.own, policy: policy, into: drop.target ?? "", takes: drop.takes)
        } catch {
            self.error(error)
            return false
        }
    }
    /// What follows a drop's decision, as the core plans it (ZPF_DROP): this
    /// app's drag run from its source (the pane it came from), its archive
    /// items exported for Add, which opens once the drop has returned, the
    /// questions, the copy or move into the folder into, and whether the drop
    /// is taken. takes: whether the pane takes items; one that takes none (a
    /// drop on the window over it) is not read again.
    private func follow(
        _ info: NSDraggingInfo, pane: PaneController, own: NativeFileSelection?, policy: Int64, into: String,
        takes: Bool
    )
        throws -> Bool
    {
        guard let folder = pane.folder else { return false }
        let board = info.draggingPasteboard
        let paths = own == nil ? try Self.urls(board, checked: false).map { storedPath($0.path) } : []
        let current = takes ? try pane.transferDestination() : nil
        busy = true
        defer { busy = false }
        let plan = try CommandPlan(
            "ZPF_DROP", pane: 0, here: folder, path: into, there: own != nil ? dragPane?.folder : nil,
            items: own?.names ?? paths, flags: own != nil ? ZPF_DROP_PLAN_OWN : 0, result: policy)
        var taken = false
        var add: (paths: [String], folder: String?, own: Bool)?
        while plan.step.kind != ZPF_PLAN_DONE {
            var outcome: (Int64, String?) = (ZPFM_OK, nil)
            if plan.step.kind == ZPF_PLAN_QUESTION && plan.step.flags & ZPF_DROP_PLAN_HIDDEN != 0 {
                switch pane.askHiddenItems("ZPF_DROP_MOVE", hidden: own?.hidden ?? 0) {
                case .all?: outcome.0 = ZPF_PLAN_YES
                case .shown?: outcome.0 = ZPF_PLAN_NO
                case nil: outcome.0 = ZPF_PLAN_CANCEL
                }
            } else if plan.step.kind == ZPF_PLAN_QUESTION && plan.step.what == ZPF_PLAN_ASK_YES_NO_CANCEL {
                outcome.0 = Self.confirmArchiveDrop(into, plan.title, plan.text) ? ZPF_PLAN_YES : ZPF_PLAN_NO
            } else if plan.step.kind == ZPF_PLAN_QUESTION {
                Self.say(plan.title, plan.text)
            } else if plan.step.kind == ZPF_PLAN_LIST {
                pane.reload()
                // Into an archive's view the keyboard goes to its list, the
                // add made or not, as upstream's CopyFromNoAsk leaves it
                // (SetFocusToList).
                if current?.identity != nil {
                    pane.activate?()
                    pane.view.window?.makeFirstResponder(pane.fileView)
                }
            } else if plan.step.what == ZPF_DROP_PLAN_TAKE {
                // Cancel in the drop menu, Add's files, a copy or move made: the
                // drop is made here, and the drag's end knows it.
                taken = true
                own?.droppedHere = true
            } else if plan.step.what == ZPF_DROP_PLAN_STAGE {
                do { outcome.1 = try NativeScratch.item("exports") } catch {
                    outcome = (ZPFM_ERR_WRITE, errorText(error))
                }
            } else if plan.step.what == ZPF_DROP_PLAN_DISCARD {
                do { try NativeScratch.discard(plan.path) } catch {
                    outcome = (ZPFM_ERR_WRITE, errorText(error))
                }
            } else if plan.step.what == ZPF_DROP_PLAN_ADD {
                // The export is kept, as a drag's, until Delete Temporary
                // Files: an archive made inside it is never removed with it.
                add = (
                    plan.items, plan.path.isEmpty ? nil : plan.path, plan.step.flags & ZPF_DROP_PLAN_OWN != 0
                )
            } else if let own, plan.step.what == ZPF_DROP_PLAN_SOURCE {
                outcome.0 = try own.current ? ZPFM_OK : ZPFM_ERR_CHANGED
            } else if let own, plan.step.what == ZPF_DROP_PLAN_EXPORT {
                outcome = attempt {
                    let request = try TransferRequest(
                        directory: own.directory, names: plan.items, destination: plan.name, move: false,
                        identity: own.identity, flat: own.flat)
                    return (try runTransfer(request), nil)
                }
            } else {
                outcome = attempt {
                    // The pane's archive view when the items go into its folder.
                    let identity = current?.directory == plan.path ? current?.identity : nil
                    let move = plan.step.flags & ZPF_DROP_PLAN_MOVE != 0
                    let request =
                        try own.map {
                            try TransferRequest(
                                directory: $0.directory, names: plan.items, destination: plan.path,
                                move: move,
                                identity: $0.identity, destinationIdentity: identity, flat: $0.flat)
                        }
                        ?? TransferRequest(
                            paths: plan.items, destination: plan.path, move: move,
                            destinationIdentity: identity)
                    // Used once, before any worker or modal callback.
                    if move { own?.consumed = true }
                    own?.droppedHere = true
                    // A drag onto a folder on disk is copied by its source in
                    // upstream's, which shows the copy's rows again in
                    // "Diagnostic messages" once the drag ends (PanelDrag.cpp,
                    // CopyTo with its Messages); into an archive the target
                    // copies, without them.
                    let collecting = own != nil && own === dragging && identity == nil
                    if collecting { dragRows = [] }
                    defer {
                        if collecting {
                            exportRows += dragRows ?? []
                            dragRows = nil
                        }
                    }
                    let code = try runTransfer(request)
                    own?.clean = code == ZPFM_OK
                    return (code, nil)
                }
            }
            try plan.next(outcome.0, outcome.1)
        }
        guard taken else { return false }
        if let add {
            // Once the drop is done, as upstream's Add runs apart from the drop:
            // the program the files came from is not held while the dialog is
            // open. A run loop's block, not the main queue's: the Add's own work
            // calls back on the main queue while its windows run.
            // Tree view: this app's drag holding hidden items asks before
            // Delete files after compression; No adds and deletes the shown ones.
            let hidden =
                add.own
                ? own.flatMap { selection in
                    selection.hidden > 0
                        ? (
                            count: selection.hidden,
                            shown: selection.shownNames.map {
                                (selection.directory as NSString).appendingPathComponent($0)
                            }
                        )
                        : nil
                } : nil
            RunLoop.main.perform(inModes: [.default]) { [weak pane] in
                MainActor.assumeIsolated {
                    addDroppedFiles(add.paths, folder: add.folder, reload: pane, hidden: hidden)
                }
            }
        }
        return true
    }
    /// right: a drag made with the right mouse button, whose drop shows
    /// upstream's menu.
    func beginDrag(_ pane: PaneController, view: NSView, event: NSEvent, right: Bool = false) {
        guard !busy, dragging == nil else { return }
        do {
            let selection = try NativeFileSelection(pane: pane, cut: false)
            selection.right = right
            // Tree view: whether a move of it asks about hidden items when it
            // is dropped (on disk, where a drag can move). A count that cannot
            // be read makes no drag, said.
            if try pane.filesystemDirectory != nil, let folder = pane.folder {
                selection.hidden = try folder.treeQuestion("ZPF_DROP_MOVE")
                if selection.hidden > 0 {
                    let shown = try folder.selection(ZPF_SEL_OPERATED_SHOWN)
                    selection.shownNames = try RelativeOperationPath.topmost(
                        pane.operatedRows(shown).map(\.name))
                }
            }
            let eager = zpf_archive_drag_compatibility() != 0
            var writers: [NSPasteboardWriting] = []
            exportRows = []
            if selection.identity != nil && !eager {
                // One extraction for the whole drag, as upstream extracts once per drag.
                let shared = NativeDragExport(selection: selection, owner: self)
                promises = try selection.names.map { try NativeArchivePromise(export: shared, name: $0) }
                writers = promises.map(\.provider)
            } else {
                var files = selection.names
                if selection.identity != nil {
                    busy = true
                    // The export's rows are the drag's messages.
                    dragRows = []
                    defer {
                        busy = false
                        exportRows = dragRows ?? []
                        dragRows = nil
                    }
                    // As upstream's drop takes what its copy made, an export that
                    // failed or left items out goes on with what it made, as a
                    // promise's copy does; one that made nothing, was cancelled
                    // or ran out of memory ends the drag.
                    let lease = try export(selection, keepingWhatWasMade: true)
                    // Its files, named as the export wrote them, before it is
                    // published: a name that cannot be had (out of memory) or
                    // a file that cannot be examined ends the drag, said, as
                    // an export that made nothing does.
                    do {
                        files = try made(selection, in: lease).map { try selection.exported($0) }
                        guard !files.isEmpty else { throw Reported(code: ZPFM_ERR_DATA) }
                    } catch {
                        lease.discardUnpublished()
                        throw error
                    }
                    try lease.publish()
                    dragLease = lease
                }
                let root = dragLease?.files ?? selection.directory
                writers = files.map {
                    NativeDragURL(fileURL((root as NSString).appendingPathComponent($0)), right: right)
                }
            }
            let point = view.convert(event.locationInWindow, from: nil)
            let items = writers.enumerated().map { index, writer in
                let item = NSDraggingItem(pasteboardWriter: writer)
                item.setDraggingFrame(
                    NSRect(x: point.x + CGFloat(index * 3), y: point.y, width: 32, height: 32),
                    contents: PaneIconRequest.generic(folder: false).image)
                return item
            }
            dragging = selection
            dragPane = pane
            dragSession = Self.startSession(view, items, event, self)
        } catch {
            dragging = nil
            promises = []
            dragLease = nil
            self.error(error)
            let rows = exportRows
            exportRows = []
            dragMessages(rows)
        }
    }
    func draggingSession(_ session: NSDraggingSession, sourceOperationMaskFor context: NSDraggingContext)
        -> NSDragOperation
    {
        operationMask(for: context)
    }
    /// What the drag offers in this context.
    func operationMask(for context: NSDraggingContext) -> NSDragOperation {
        // Archive export, including promises, is always Copy-only outside this app;
        // so are hidden items (Tree view): other programs move without asking.
        if dragging?.identity != nil { return .copy }
        if context == .outsideApplication, (dragging?.hidden ?? 0) > 0 { return .copy }
        // Some AppKit versions filter Command-drag to the legacy generic bit.
        // Our receiver maps that legacy bit to an explicit Command-Move request.
        return dragging?.canTrash == true ? [.copy, .move, .generic, .delete] : [.copy, .move, .generic]
    }
    func draggingSession(_ session: NSDraggingSession, endedAt point: NSPoint, operation: NSDragOperation) {
        dragEnded(session, operation: operation)
    }
    /// The drag's session has ended with operation (none: no drop).
    func dragEnded(_ session: AnyObject, operation: NSDragOperation) {
        guard session === dragSession else { return }
        dragSession = nil
        observeDragEnd?(operation)
        let selection = dragging, pane = dragPane
        let promised = promises.first?.export
        // File URL destinations own moves. A reported move is never permission
        // to delete here; Escape/no-drop therefore cannot remove any originals.
        let refreshFiles = dragging?.identity == nil
        dragging = nil
        dragLease = nil
        // Archive exports are Copy-only. Reloading during a promise's modal
        // extraction would nest an unrelated archive navigation worker.
        dragPane = nil
        // Promise callbacks may arrive after endedAt. Their providers keep the
        // delegates alive through userInfo; completed callbacks break that cycle.
        // So do promises no one asks for: a drag that dropped nothing, or one
        // this app took itself.
        if operation.isEmpty || operation == .delete || selection?.droppedHere == true {
            promises.forEach { $0.provider.userInfo = nil }
        }
        promises = []
        // What the drag's export listed, shown again (a promise's own copy
        // shows its rows once it is written).
        let rows = exportRows
        exportRows = []
        dragMessages(rows)
        // No selection is recaptured here. Focus/navigation changes cannot retarget
        // the operation; immutable paths and captured identities own the request.
        if operation == .delete {
            // The Dock Trash is a Delete: the pane is listed again.
            do { _ = try selection?.trash() } catch { self.error(error) }
            if refreshFiles { pane?.reload() }
        } else if !operation.isEmpty, let pane, let selection {
            // The drag's end as the core plans it (ZPF_DRAG_END): after a drop
            // that went through and listed nothing, the drag's own copy (its
            // export) included, upstream clears the marks of the panel the drag
            // came from; nothing else is listed again. An archive's items
            // another program asks for (its promises) leave them to their
            // copies.
            let same = pane.path == selection.directory, pending = promised != nil && !selection.droppedHere
            if let promised, pending, same { promised.dragEnded(pane) }
            let flags =
                ZPF_DRAG_END_DROPPED | (pending ? ZPF_DRAG_END_PENDING : 0)
                | (selection.clean ? ZPF_DRAG_END_CLEAN : 0) | (rows.isEmpty ? 0 : ZPF_DRAG_END_LISTED)
                | (same ? ZPF_DRAG_END_SAME : 0)
            do {
                let plan = try CommandPlan(
                    "ZPF_DRAG_END", pane: 0, here: nil, path: "", there: nil, flags: flags)
                while plan.step.kind != ZPF_PLAN_DONE {
                    if plan.step.kind == ZPF_PLAN_MARKS { pane.clearMarks() }
                    try plan.next(ZPFM_OK)
                }
            } catch { self.error(error) }
        }
    }
}

/// One extraction for all of a drag's file promises, as upstream extracts once
/// per drag (one progress window, one password question, one list of
/// failures): the first promise to be written under its own name extracts
/// every promise not written yet straight into the receiver's folder, each
/// item under its own name with what is inside it (a Flat View item without
/// its folders, ZPFM_TRANSFER_OWN_NAMES), through the core's transfer (staged
/// once there, its free space checked, each link checked where it is
/// published, nothing partial left); each promise to that folder is answered
/// by its own item's outcome. AppKit hands the receiver's URLs over one at a
/// time, so a later promise may be wanted elsewhere: one under another name is
/// extracted alone, under its own name, into a private folder beside it and
/// moved there; one under its own name in another folder is extracted there
/// alone. Either way the own-name copy the whole extraction made of it where
/// nothing was is removed, as the receiver did not ask for it (discard).
@MainActor final class NativeDragExport {
    let selection: NativeFileSelection
    unowned let owner: NativeFileClipboard
    /// The whole extraction: its folder, each promise's own outcome there,
    /// and each item it made where nothing was, as the copy left it.
    private var whole:
        (folder: String, outcomes: [String: Result<Void, Error>], made: [String: ClipboardFileStamp])?
    /// The promises not written yet, and whether a written one failed or
    /// listed anything.
    private var unwritten: Set<String>
    private var listed = false
    /// The pane the drag came from, once the drag has ended with a drop
    /// elsewhere: its marks are cleared when every promise is written and none
    /// failed or listed anything, as upstream's KillSelection after its drag's
    /// copy.
    private weak var ended: PaneController?
    init(selection: NativeFileSelection, owner: NativeFileClipboard) {
        self.selection = selection
        self.owner = owner
        unwritten = Set(selection.names)
    }
    func dragEnded(_ pane: PaneController) {
        ended = pane
        settle()
    }
    private func settle() {
        guard unwritten.isEmpty, let pane = ended else { return }
        ended = nil
        if !listed && pane.path == selection.directory { pane.clearMarks() }
    }
    /// A copy that ran out of memory ended there: nothing it made is handed
    /// over.
    private static func outOfMemory(_ error: Error?) -> Bool {
        (error as? NativeFileClipboard.Reported)?.code == ZPFM_ERR_NO_MEM
            || (error as? EngineError)?.code == ZPFM_ERR_NO_MEM
    }
    /// Writes name's promise at url.
    func write(_ name: String, to url: URL) -> Result<Void, Error> {
        let folder = url.deletingLastPathComponent().path
        // The receiver's URL may spell the promise's own name anew ("é" as
        // "e" and U+0301, which == takes as equal): the name made is the
        // promise's own; one the receiver chose is made as its URL spells it.
        // A name that cannot be had (out of memory) fails the promise.
        let own: String
        do { own = (try selection.exported(name) as NSString).lastPathComponent } catch {
            listed = true
            unwritten.remove(name)
            settle()
            return .failure(error)
        }
        let leaf = url.lastPathComponent == own ? own : url.lastPathComponent
        // As upstream's drag: what this copy lists is shown again once it is
        // done, after the promise is answered (the receiver does not wait on it).
        let previous = owner.dragRows
        owner.dragRows = []
        defer {
            let rows = owner.dragRows ?? []
            owner.dragRows = previous
            if !rows.isEmpty {
                listed = true
                DispatchQueue.main.async { [owner] in MainActor.assumeIsolated { owner.dragMessages(rows) } }
            }
            unwritten.remove(name)
            settle()
        }
        if leaf == own && whole == nil {
            // A promise written elsewhere already is not extracted again here.
            let extraction = extract(selection.names.filter(unwritten.contains), into: folder)
            whole = (folder, extraction.outcomes, extraction.made)
        }
        let made: Result<Void, Error>
        if leaf != own {
            made = Result { try alone(name, own: own, as: leaf, in: folder) }
        } else if let whole, whole.folder == folder, let outcome = whole.outcomes[name] {
            made = outcome
        } else {
            made =
                extract([name], into: folder).outcomes[name] ?? .failure(EngineError(code: ZPFM_ERR_INTERNAL))
        }
        if let whole, whole.folder != folder || leaf != own { discard(name, own: own, in: whole.folder) }
        if case .failure = made { listed = true }
        return made
    }
    /// names extracted into folder, each under its own name: each name's
    /// outcome, and each item the copy made where nothing was, as it left it.
    /// After a copy that went through, every item is written but one an
    /// answer put aside (Skip, or Rename of the incoming file, at its name or
    /// inside it: its URL holds what was there, or a part of it). An item
    /// whose failure the copy listed (its own path in the archive, or one
    /// inside it) fails with it, kept as the copy wrote it, as upstream's
    /// drop takes what its copy made. After a copy that failed or left items
    /// out, any other item is written when the copy made it or put it over
    /// what was there; one the copy never reached fails with the copy's
    /// failure. After a cancel or out of memory none is.
    private func extract(_ names: [String], into folder: String)
        -> (outcomes: [String: Result<Void, Error>], made: [String: ClipboardFileStamp])
    {
        do {
            try selection.validate()
            // Each item's own file, and what was there before the copy.
            let owns = try names.map { try (selection.exported($0) as NSString).lastPathComponent }
            let before = try owns.map {
                try ClipboardFileStamp.current((folder as NSString).appendingPathComponent($0))
            }
            let previous = (owner.dragAnswers, owner.dragFailures)
            owner.dragAnswers = []
            owner.dragFailures = []
            var failure: Error?, code = ZPFM_OK
            do {
                code = try owner.execute(
                    TransferRequest(
                        directory: selection.directory, names: names, destination: folder, move: false,
                        identity: selection.identity, flat: selection.flat, ownNames: true))
            } catch { failure = error }
            let answers = owner.dragAnswers ?? [], failures = owner.dragFailures ?? []
            (owner.dragAnswers, owner.dragFailures) = previous
            if let failure, failure is CancellationError || Self.outOfMemory(failure) { throw failure }
            let aside = Set(
                answers.filter {
                    $0.answer == ZPF_TRANSFER_SKIP_ITEM || $0.answer == ZPF_TRANSFER_RENAME_ITEM
                }
                .map { String($0.incoming.prefix { $0 != "/" }) })
            let damaged = try tied(failures, to: names)
            var outcomes: [String: Result<Void, Error>] = [:], made: [String: ClipboardFileStamp] = [:]
            for (index, name) in names.enumerated() {
                let now = Result {
                    try ClipboardFileStamp.current((folder as NSString).appendingPathComponent(owns[index]))
                }
                if before[index] == nil, case .success(let stamp?) = now { made[name] = stamp }
                outcomes[name] = Result {
                    if aside.contains(owns[index]) { throw EngineError(code: ZPFM_ERR_EXISTS) }
                    if let reason = damaged[name] { throw EngineError(code: reason) }
                    guard failure != nil || code != ZPFM_OK else { return }
                    let stamp = try now.get()
                    guard stamp != nil, stamp != before[index] else {
                        throw failure ?? EngineError(code: ZPFM_ERR_NOT_FOUND)
                    }
                }
            }
            return (outcomes, made)
        } catch {
            return (
                Dictionary(names.map { ($0, Result<Void, Error>.failure(error)) }) { first, _ in first }, [:]
            )
        }
    }
    /// Each of names' own failure among a copy's failed items: the first
    /// whose path in the archive is the item's (the view's folder and its
    /// name, each part as the pane shows it, as upstream names it) or inside
    /// it. A failure that names no item (a damaged block after the items) is
    /// tied to none.
    private func tied(_ failures: [(path: String, code: Int64)], to names: [String]) throws -> [String: Int64]
    {
        guard !failures.isEmpty, let identity = selection.identity else { return [:] }
        func shown(_ path: String) throws -> [String] {
            try path.split(separator: "/").map { try Naming.archiveShown(String($0)) }
        }
        let base = try shown(identity.text(ZPF_OPERATION_IDENTITY_DIRECTORY))
        var reasons: [String: Int64] = [:]
        for name in names {
            let item = try (base + shown(name)).joined(separator: "/")
            reasons[name] = failures.first { $0.path == item || $0.path.hasPrefix(item + "/") }?.code
        }
        return reasons
    }
    /// The own-name copy of name the whole extraction made in folder where
    /// nothing was, removed once the receiver asked for name elsewhere: only
    /// while it is as the copy left it (never what was there, nor what was put
    /// there since), never through a link (zpf_mutate_path). One that cannot
    /// be examined or removed is listed with the drag's messages.
    private func discard(_ name: String, own: String, in folder: String) {
        guard let made = whole?.made.removeValue(forKey: name) else { return }
        do {
            guard try ClipboardFileStamp.current((folder as NSString).appendingPathComponent(own)) == made
            else { return }
            var system: Int64 = 0
            let result = MutatePath.run(
                root: folder, operation: ZPFM_MUTATE_DELETE, name: own, error: &system)
            guard result == ZPFM_OK else {
                throw SettingsFailure(
                    message: MutatePath.failure(
                        operation: ZPFM_MUTATE_DELETE, name: (folder as NSString).appendingPathComponent(own),
                        result: result, error: system
                    ).1)
            }
        } catch { owner.dragRows?.append(errorText(error)) }
    }
    /// name extracted alone under its own name into a private folder beside
    /// folder (the same volume), then moved to leaf by the name's bytes
    /// (zpf_mutate_move; FileManager's move spells it anew), never replacing
    /// anything. It keeps its depth below the folder, so a link the core's
    /// writer kept inside the private folder stays inside the receiver's. The
    /// private folder is removed, and a failure to remove it is said. What a
    /// copy that failed made (a damaged item kept as written) is moved there
    /// too, as a whole extraction leaves it in the folder and upstream's drop
    /// takes what its copy made, and the promise fails with the copy's
    /// failure, this item's alone; after a cancel nothing is, as a cancelled
    /// export ends the drag, nor after out of memory, which ends the copy. A
    /// failure to move it is the promise's, the copy's being listed.
    private func alone(_ name: String, own: String, as leaf: String, in folder: String) throws {
        try selection.validate()
        let stage = (folder as NSString).appendingPathComponent(".zpf-promise-" + UUID().uuidString)
        try FileManager.default.createDirectory(atPath: stage, withIntermediateDirectories: false)
        do {
            let item = stage + "/" + own
            func place() throws {
                var system: Int64 = 0
                let result = MutatePath.move(
                    from: item, to: (folder as NSString).appendingPathComponent(leaf), error: &system)
                guard result == ZPFM_OK else {
                    throw SettingsFailure(
                        message: MutatePath.failure(
                            operation: ZPFM_MUTATE_RENAME, name: leaf, result: result, error: system
                        ).1)
                }
            }
            do {
                try owner.execute(
                    TransferRequest(
                        directory: selection.directory, names: [name], destination: stage, move: false,
                        identity: selection.identity, flat: selection.flat, ownNames: true))
            } catch let failure where !(failure is CancellationError) && !Self.outOfMemory(failure) {
                guard try ClipboardFileStamp.current(item) != nil else { throw failure }
                try place()
                throw failure
            }
            try place()
        } catch {
            do { try FileManager.default.removeItem(atPath: stage) } catch let removal {
                throw SettingsFailure(
                    message: String(describing: error) + "\n" + removal.localizedDescription)
            }
            throw error
        }
        try FileManager.default.removeItem(atPath: stage)
    }
}

@MainActor final class NativeArchivePromise: NSObject, NSFilePromiseProviderDelegate {
    nonisolated private static let writes: OperationQueue = {
        let queue = OperationQueue()
        queue.maxConcurrentOperationCount = 1
        queue.name = "org.7zpfm.archive-promises"
        return queue
    }()
    private final class WriteResult: @unchecked Sendable {
        // Written by the main run loop, read only after the semaphore signals.
        var value: Result<Void, Error>?
    }
    let export: NativeDragExport, name: String
    /// The file it promises, named as the export writes it.
    let fileName: String
    var selection: NativeFileSelection { export.selection }
    lazy var provider: NSFilePromiseProvider = {
        let provider = NSFilePromiseProvider(
            fileType: selection.directories.contains(name) ? "public.folder" : "public.data", delegate: self)
        provider.userInfo = self
        return provider
    }()
    /// A name whose file cannot be named (out of memory) is thrown: the drag
    /// does not start.
    init(export: NativeDragExport, name: String) throws {
        self.export = export
        self.name = name
        fileName = (try export.selection.exported(name) as NSString).lastPathComponent
    }
    /// A promise alone, with an extraction of its own.
    convenience init(selection: NativeFileSelection, name: String, owner: NativeFileClipboard) throws {
        try self.init(export: NativeDragExport(selection: selection, owner: owner), name: name)
    }
    func filePromiseProvider(_ filePromiseProvider: NSFilePromiseProvider, fileNameForType fileType: String)
        -> String
    {
        fileName
    }
    nonisolated func operationQueue(for filePromiseProvider: NSFilePromiseProvider) -> OperationQueue {
        Self.writes
    }
    nonisolated func filePromiseProvider(
        _ filePromiseProvider: NSFilePromiseProvider, writePromiseTo url: URL,
        completionHandler: @escaping (Error?) -> Void
    ) {
        let written = WriteResult(), ready = DispatchSemaphore(value: 0)
        // A modal transfer entered from OperationQueue.main prevents its worker
        // from servicing synchronous main-queue progress/password callbacks.
        // Enter it from the run loop, outside the main dispatch drain. Default
        // mode also keeps another promise from nesting in an active modal job.
        RunLoop.main.perform(inModes: [.default]) { [self] in
            MainActor.assumeIsolated {
                written.value = export.write(name, to: url)
                ready.signal()
            }
        }
        ready.wait()
        var result: Error?
        if case .failure(let error)? = written.value { result = error }
        completionHandler(result)
        DispatchQueue.main.async { [self] in provider.userInfo = nil }
    }
}

extension PaneController: NSUserInterfaceValidations {
    func validateUserInterfaceItem(_ item: NSValidatedUserInterfaceItem) -> Bool {
        if item.action == #selector(cut(_:)) {
            return !NativeFileClipboard.shared.busy && offers { try transferSource(move: true, smart: false) }
        }
        if item.action == #selector(copy(_:)) {
            return !NativeFileClipboard.shared.busy
                && offers { try transferSource(move: false, smart: false) }
        }
        if item.action == #selector(paste(_:)) || item.action == #selector(movePaste(_:)) {
            return NativeFileClipboard.shared.canPaste(self)
        }
        return true
    }
    @objc func cut(_ sender: Any?) { fileCopy(cut: true) }
    @objc func copy(_ sender: Any?) { fileCopy(cut: false) }
    @objc func movePaste(_ sender: Any?) {
        do { try NativeFileClipboard.shared.paste(self, forceMove: true) } catch {
            NativeFileClipboard.shared.error(error)
        }
    }
    @objc func paste(_ sender: Any?) {
        do { try NativeFileClipboard.shared.paste(self) } catch { NativeFileClipboard.shared.error(error) }
    }
    func fileCopy(cut: Bool) {
        do { try NativeFileClipboard.shared.copy(self, cut: cut) } catch {
            NativeFileClipboard.shared.error(error)
        }
    }
}

extension PaneTable: NSMenuItemValidation {
    @objc func cut(_ sender: Any?) { pane?.cut(sender) }
    @objc func copy(_ sender: Any?) { pane?.copy(sender) }
    @objc func paste(_ sender: Any?) { pane?.paste(sender) }
    @objc func movePaste(_ sender: Any?) { pane?.movePaste(sender) }
    func validateMenuItem(_ menuItem: NSMenuItem) -> Bool {
        pane?.validateUserInterfaceItem(menuItem) ?? false
    }
}
extension PaneIconView: NSMenuItemValidation {
    @objc func cut(_ sender: Any?) { pane?.cut(sender) }
    @objc func copy(_ sender: Any?) { pane?.copy(sender) }
    @objc func paste(_ sender: Any?) { pane?.paste(sender) }
    @objc func movePaste(_ sender: Any?) { pane?.movePaste(sender) }
    func validateMenuItem(_ menuItem: NSMenuItem) -> Bool {
        pane?.validateUserInterfaceItem(menuItem) ?? false
    }
}
