import AppKit
import CZpfm
import Darwin
import Zpfm

/// The managed scratch store of the core (zpfm_scratch.h): a session of this
/// process, leased until it is released. Exports, mail attachments and
/// recovery copies are item folders in it. No path of the store follows a
/// symbolic link below its base.
final class NativeScratch: @unchecked Sendable {
    static let flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC
    /// The store, resolved.
    let root: String
    private let session: OpaquePointer
    private let lock = NSLock()
    nonisolated(unsafe) private static var opened: NativeScratch?
    /// The session that made each item not yet discarded: an item goes
    /// through it, also after a newer session replaced it.
    nonisolated(unsafe) private static var makers: [String: NativeScratch] = [:]
    private static let openLock = NSLock()

    /// This process's session: opened on first use, and kept once it has
    /// opened. A failure is not kept: the next use tries again. One given as
    /// broken (its folder removed while 7zpfm runs) is replaced.
    private static func shared(replacing broken: NativeScratch? = nil) throws -> (NativeScratch, fresh: Bool)
    {
        if let opened, opened !== broken { return (opened, false) }
        let session = try NativeScratch(root: defaultRoot())
        opened = session
        return (session, true)
    }
    /// A new item folder of category ("exports", "mail" or "recovery") in this
    /// process's session; a kept session shown broken is replaced once, and
    /// any other failure is thrown with its reason. A store path is small
    /// bookkeeping: out of memory ends 7zpfm at the fatal exit, before any
    /// renewal.
    static func item(_ category: String) throws -> String {
        openLock.lock()
        defer { openLock.unlock() }
        return try exitingOnOutOfMemory {
            let (session, fresh) = try shared()
            do {
                let path = try session.create(category)
                makers[path] = session
                return path
            } catch let failure as Failure where !fresh && failure.broken {
                let (renewed, _) = try shared(replacing: session)
                let path = try renewed.create(category)
                makers[path] = renewed
                return path
            }
        }
    }
    /// Removes an item folder made by item(), with everything in it.
    static func discard(_ path: String) throws {
        openLock.lock()
        defer { openLock.unlock() }
        guard let session = makers[path] else {
            throw SettingsFailure(message: resultText(ZPFM_ERR_INVALID_ARG))
        }
        try session.discard(path)
        makers[path] = nil
    }
    /// Forgets an item folder something else removed (a copy the other
    /// program had, zpf_external_remove), touching nothing on disk.
    static func forget(_ path: String) {
        openLock.lock()
        defer { openLock.unlock() }
        makers[path] = nil
    }
    /// The store: 7zpfm-scratch-v1 in TMPDIR, as the core's own temporary
    /// folders are (Foundation's temporary directory ignores TMPDIR, and is
    /// the base only when it is not set), or ZPF_SCRATCH_ROOT.
    static func defaultRoot() throws -> String {
        let environment = ProcessInfo.processInfo.environment
        if let isolated = environment["ZPF_SCRATCH_ROOT"] { return isolated }
        let base =
            environment["TMPDIR"].flatMap { $0.isEmpty ? nil : $0 }
            ?? FileManager.default.temporaryDirectory.path
        // NSString's join drops the base's trailing "/" and gives "/name" at "/".
        return (base as NSString).appendingPathComponent("7zpfm-scratch-v1")
    }
    /// The base folder of a store, and the store's name in it.
    static func split(_ root: String) -> (base: String, leaf: String) {
        let path = root as NSString
        return (path.deletingLastPathComponent, path.lastPathComponent)
    }
    /// A store call's failure: its folder and reason (the result's words
    /// when the core gives none), and its result.
    struct Failure: Error, CustomStringConvertible {
        let result: Int64
        let description: String
        /// The session shown broken: its store or folder removed or replaced
        /// while 7zpfm runs (the session's own check), so a new one may work.
        var broken: Bool { result == ZPFM_ERR_NOT_FOUND || result == ZPFM_ERR_CHANGED }
    }
    /// A seam, nil until a test sets it: the result an item's making fails
    /// with before the store is asked, nil to ask it.
    nonisolated(unsafe) static var itemFailure: (() -> Int64?)?
    /// A store call with the lookup and a message buffer: a failure throws
    /// its folder and reason (Failure); out of memory, which has neither,
    /// its result (EngineError), for a caller that ends on it.
    static func check(
        _ call: (ZpfTextLookup?, UnsafeMutableRawPointer?, UnsafeMutablePointer<CChar>?, Int64) -> Int64
    ) throws {
        let lookup = NativeTextLookup()
        let (result, text) = try withExtendedLifetime(lookup) {
            try withEngineMessage { call(NativeTextLookup.callback, lookup.user, $0, $1) }
        }
        guard result == ZPFM_OK else {
            if result == ZPFM_ERR_NO_MEM { throw EngineError(code: result) }
            throw Failure(result: result, description: text.isEmpty ? resultText(result) : text)
        }
    }
    init(root: String) throws {
        let (base, leaf) = Self.split(root)
        var made: OpaquePointer?
        try withEngineTexts([base, leaf]) { text in
            try Self.check { zpf_scratch_open(text[0], text[1], &made, $0, $1, $2, $3) }
        }
        guard let made else { throw SettingsFailure(message: resultText(ZPFM_ERR_INTERNAL)) }
        // The store's resolved path, small bookkeeping: out of memory ends
        // 7zpfm at the fatal exit.
        let resolved = sizedText { zpf_scratch_root(made, $0, $1) }
        if resolved.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        guard resolved.result == ZPFM_OK else {
            zpf_scratch_close(made)
            throw SettingsFailure(message: resultText(resolved.result))
        }
        session = made
        self.root = resolved.text
    }
    deinit { zpf_scratch_close(session) }
    /// A new item folder of category ("exports", "mail" or "recovery").
    func create(_ category: String) throws -> String {
        let kinds = [
            "exports": ZPF_SCRATCH_EXPORTS, "mail": ZPF_SCRATCH_MAIL, "recovery": ZPF_SCRATCH_RECOVERY
        ]
        guard let kind = kinds[category] else {
            throw SettingsFailure(message: resultText(ZPFM_ERR_INVALID_ARG))
        }
        lock.lock()
        defer { lock.unlock() }
        // The whole path, in room the store's contract bounds (zpfm_scratch.h).
        return try withEngineMessage { path, capacity in
            try Self.check {
                Self.itemFailure?() ?? zpf_scratch_item(session, kind, path, capacity, $0, $1, $2, $3)
            }
        }.message
    }
    /// Removes an item folder this session made, with everything in it.
    func discard(_ path: String) throws {
        lock.lock()
        defer { lock.unlock() }
        try withEngineText(path) { path in
            try Self.check { zpf_scratch_discard(session, path, $0, $1, $2, $3) }
        }
    }

    /// Delete Temporary Files' list of one folder of a store (zpf_scratch_list).
    final class Listing {
        let list: OpaquePointer
        init(root: String, relative: String, column: Int64, descending: Bool, flags: Int64) throws {
            let (base, leaf) = NativeScratch.split(root)
            var made: OpaquePointer?
            try withEngineTexts([base, leaf, relative]) { text in
                try NativeScratch.check {
                    zpf_scratch_list_open(
                        text[0], text[1], text[2], column, descending ? 1 : 0, flags, &made, $0, $1, $2, $3)
                }
            }
            guard let made else { throw SettingsFailure(message: resultText(ZPFM_ERR_INTERNAL)) }
            list = made
        }
        deinit { zpf_scratch_list_close(list) }
        /// The list's own words, which need no listing: its title, filter,
        /// link refusal and Delete.
        static func word(_ what: Int64) -> String {
            coreText { zpf_scratch_list_text(nil, what, $0, $1, $2, $3) }
        }
        var count: Int { Int(zpf_scratch_list_count(list)) }
        func kind(_ row: Int) -> Int64 { zpf_scratch_list_row(list, Int64(row)) }
        func cell(_ row: Int, _ column: Int64) -> String {
            coreText { zpf_scratch_list_cell(list, Int64(row), column, $0, $1, $2, $3) }
        }
        /// Words to show: the last failure.
        func text(_ what: Int64) -> String { coreText { zpf_scratch_list_text(list, what, $0, $1, $2, $3) } }
        /// A seam, nil until a test sets it: the result the listed folder's
        /// read fails with before the core is asked.
        nonisolated(unsafe) static var folderFailure: Int64?
        /// The folder listed, its whole path ending in "/": a store path read
        /// in the list, outside any operation, so out of memory ends 7zpfm at
        /// the fatal exit; another failure throws.
        func folder() throws -> String {
            let read =
                Self.folderFailure.map { (text: "", result: $0) }
                ?? coreTextResult { zpf_scratch_list_text(list, ZPF_SCRATCH_TEXT_FOLDER, $0, $1, $2, $3) }
            if read.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
            guard read.result == ZPFM_OK else { throw SettingsFailure(message: resultText(read.result)) }
            return read.text
        }
        /// A folder to list: the one above, or the name of the one left
        /// (ZPF_SCRATCH_TEXT_PARENT, LEFT). Out of memory throws, rather
        /// than list the store's own level.
        func place(_ what: Int64) throws -> String {
            let read = coreTextResult { zpf_scratch_list_text(list, what, $0, $1, $2, $3) }
            guard read.result == ZPFM_OK else { throw SettingsFailure(message: resultText(read.result)) }
            return read.text
        }
        /// A seam, nil until a test sets it: the result a row's path read
        /// fails with before the core is asked.
        nonisolated(unsafe) static var pathFailure: Int64?
        /// A row's path relative to the store, or with full its whole path: a
        /// store path read in the list, outside any operation, so out of
        /// memory ends 7zpfm at the fatal exit, as folder()'s; another
        /// failure throws.
        func path(_ row: Int, full: Bool) throws -> String {
            let read =
                Self.pathFailure.map { (text: "", result: $0) }
                ?? coreTextResult { _, _, out, cap in
                    zpf_scratch_list_path(list, Int64(row), full ? 1 : 0, out, cap)
                }
            if read.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
            guard read.result == ZPFM_OK else { throw SettingsFailure(message: resultText(read.result)) }
            return read.text
        }
        /// The failure of the last call that gave result: the core's words,
        /// or the result's when it gave none (out of memory).
        func failure(_ result: Int64) -> String {
            let said = text(ZPF_SCRATCH_TEXT_FAILURE)
            return said.isEmpty ? resultText(result) : said
        }
        /// A row's Properties, read again, and how the reading went.
        func properties(_ row: Int) -> (text: String, result: Int64) {
            coreTextResult { zpf_scratch_list_properties(list, Int64(row), $0, $1, $2, $3) }
        }
        /// The rows selected and the one focused (-1 for none) with the rows
        /// named in select and the one named focus (zpf_scratch_list_focus).
        func focus(_ select: [String], _ focus: String?) throws -> (rows: IndexSet, focused: Int) {
            var rows = [Int64](repeating: 0, count: count), focused: Int64 = -1
            let selected = try withEngineTexts(select.map(Optional.some) + [focus]) { names in
                zpf_scratch_list_focus(
                    list, Array(names.dropLast()), Int64(select.count), names.last ?? nil, &rows, &focused)
            }
            guard selected >= 0 else { throw SettingsFailure(message: resultText(selected)) }
            return (IndexSet(rows.prefix(Int(selected)).map { Int($0) }), Int(focused))
        }
        func check(_ rows: [Int64]) -> Int64 { zpf_scratch_list_check(list, rows, Int64(rows.count)) }
        /// The questions' words, and how the wording went.
        func question(_ rows: [Int64], part: Int64) -> (text: String, result: Int64) {
            coreTextResult { zpf_scratch_list_question(list, rows, Int64(rows.count), part, $0, $1, $2, $3) }
        }
        func delete(_ rows: [Int64]) -> Int64 {
            let lookup = NativeTextLookup()
            return withExtendedLifetime(lookup) {
                zpf_scratch_list_delete(list, rows, Int64(rows.count), NativeTextLookup.callback, lookup.user)
            }
        }
    }
}

extension BrowserController {
    @objc func deleteTemporaryFiles() {
        // The list settings as the active panel has them, as Qt's.
        var options = ZpfPanelOptions()
        options.show_dots = active.showDots ? 1 : 0
        options.time_utc = active.timeUTC ? 1 : 0
        options.full_row = active.table.fullRow ? 1 : 0
        options.single_click = active.table.singleClick ? 1 : 0
        options.show_grid = active.table.gridStyleMask.isEmpty ? 0 : 1
        do {
            let list = try TemporaryFilesController(root: try NativeScratch.defaultRoot(), options: options)
            // Open Outside : 7-Zip: the panel opens the item (DIVERGENCES.md).
            if let path = list.run() { active.navigate(path, reach: ZPF_NAVIGATION_NEAREST) }
        } catch { TemporaryFilesController.tell(errorText(error)) }
    }
}

/// Delete Temporary Files' list, as upstream's (BrowseDialog2): keys on the
/// list as upstream's, the panel's for macOS: Return opens, Option+Return
/// shows Properties, Shift+Return opens a folder outside, the delete key goes
/// up, forward delete deletes, Command+R reads the list again, Shift+Command
/// with F3, F5 and F6 sorts by name, time and size, as View > Sort By's keys.
@MainActor final class TemporaryFilesTable: NSTableView {
    weak var owner: TemporaryFilesController?
    var singleClick = false, fullRow = true
    var hover: HoverSelect?
    override func mouseDown(with event: NSEvent) {
        hover?.pressed(event)
        // Single-click, as the panels: a second click is ignored, the first
        // having opened a folder.
        if singleClick && event.clickCount > 1 { return }
        let point = convert(event.locationInWindow, from: nil)
        let clicked = row(at: point)
        // Without Full row select only the Name cell takes a row, as
        // upstream's list; elsewhere is a click on the list's empty space.
        if !fullRow, clicked >= 0, column(at: point) != 0 {
            window?.makeFirstResponder(self)
            deselectAll(nil)
            return
        }
        if event.clickCount == 2, clicked >= 0 {
            window?.makeFirstResponder(self)
            selectRowIndexes(IndexSet(integer: clicked), byExtendingSelection: false)
            owner?.activate(event.modifierFlags)
            return
        }
        let flags = event.modifierFlags.intersection([.shift, .command, .control, .option])
        guard singleClick, clicked >= 0, event.clickCount == 1, flags.isEmpty || flags == .option else {
            super.mouseDown(with: event)
            return
        }
        window?.makeFirstResponder(self)
        selectRowIndexes(IndexSet(integer: clicked), byExtendingSelection: false)
        guard releasedOnRow(self, event, clicked) else { return }
        owner?.activate(event.modifierFlags)
    }
    override func keyDown(with event: NSEvent) {
        let key = event.charactersIgnoringModifiers ?? ""
        let flags = event.modifierFlags.intersection([.option, .command, .control, .shift])
        if event.keyCode == 51 && flags.isEmpty {
            owner?.goUp()
        } else if key == String(UnicodeScalar(NSDeleteFunctionKey)!) {
            owner?.deleteSelected()
        } else if key == "\r" || key == "\u{3}" {
            owner?.activate(event.modifierFlags)
        } else if flags == .command && key == "r" {
            owner?.refresh()
        } else if flags == [.shift, .command],
            let column = [
                String(UnicodeScalar(NSF3FunctionKey)!): ZPF_SCRATCH_COL_NAME,
                String(UnicodeScalar(NSF5FunctionKey)!): ZPF_SCRATCH_COL_MODIFIED,
                String(UnicodeScalar(NSF6FunctionKey)!): ZPF_SCRATCH_COL_SIZE
            ][key]
        {
            owner?.sort(column)
        } else {
            super.keyDown(with: event)
        }
    }
    override func menu(for event: NSEvent) -> NSMenu? {
        let clicked = row(at: convert(event.locationInWindow, from: nil))
        if clicked >= 0 && !selectedRowIndexes.contains(clicked) {
            selectRowIndexes(IndexSet(integer: clicked), byExtendingSelection: false)
        }
        return owner?.contextMenu()
    }
}

@MainActor
final class TemporaryFilesController: NSWindowController, NSTableViewDataSource, NSTableViewDelegate,
    NSWindowDelegate
{
    typealias Listing = NativeScratch.Listing
    let root: String
    private(set) var listing: Listing?
    /// The folder listed, relative to the store.
    private(set) var listed = ""
    /// The name of the row the listing focused (zpf_scratch_list_focus).
    private var listedFocus: String?
    private(set) var column = ZPF_SCRATCH_COL_MODIFIED
    private(set) var descending = false
    private let flags: Int64
    let table = TemporaryFilesTable()
    let deleteButton = NSButton(title: Listing.word(ZPF_SCRATCH_TEXT_DELETE), target: nil, action: nil)
    let refreshButton = NSButton(title: LM("&Refresh", fallback: "Refresh"), target: nil, action: nil)
    let parentButton = NSButton(title: "<--", target: nil, action: nil)
    let folderField = NSTextField(string: "")
    let filter = NSPopUpButton()
    let helpButton = NSButton(title: L("Help"), target: nil, action: nil)
    let closeButton = NSButton(title: L("Close"), target: nil, action: nil)
    /// The folder Open Outside : 7-Zip chose, for the panel.
    private(set) var chosen: String?
    /// The context menu's commands reach the list while it runs modally:
    /// AppKit sends a menu's actions then only to targets that say so.
    @objc var worksWhenModal: Bool { true }
    /// The list of the store at root, with the list settings of the panels
    /// (Show "..", the time in UTC, Full row select, Single-click, Show grid
    /// lines). A store that cannot be listed throws.
    init(root: String, options: ZpfPanelOptions = panelDefaults) throws {
        self.root = root
        flags =
            (options.show_dots != 0 ? ZPF_SCRATCH_LIST_DOTS : 0)
            | (options.time_utc != 0 ? ZPF_SCRATCH_LIST_UTC : 0)
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 820, height: 520),
            styleMask: [.titled, .closable, .resizable], backing: .buffered, defer: false)
        super.init(window: window)
        nativeSetWindowTitle(window, Listing.word(ZPF_SCRATCH_TEXT_TITLE))
        window.isReleasedWhenClosed = false
        window.delegate = self
        window.minSize = NSSize(width: 520, height: 300)
        table.owner = self
        table.singleClick = options.single_click != 0
        table.fullRow = options.full_row != 0
        if table.singleClick { table.hover = HoverSelect(rows: table, nameOnly: !table.fullRow) }
        if options.show_grid != 0 {
            table.gridStyleMask = [.solidVerticalGridLineMask, .solidHorizontalGridLineMask]
        }
        table.dataSource = self
        table.delegate = self
        table.allowsMultipleSelection = true
        table.usesAlternatingRowBackgroundColors = false
        for index in 0..<ZPF_SCRATCH_COLUMNS {
            let column = NSTableColumn(identifier: .init(String(index)))
            column.title = coreText { zpf_scratch_list_header(index, $0, $1, $2, $3) }
            // As wide as its title needs, at least upstream's width.
            column.width = max(
                index == ZPF_SCRATCH_COL_NAME ? 200 : 100, ceil(column.headerCell.cellSize.width))
            if [ZPF_SCRATCH_COL_SIZE, ZPF_SCRATCH_COL_FILES, ZPF_SCRATCH_COL_FOLDERS].contains(index) {
                column.headerCell.alignment = .right
            }
            table.addTableColumn(column)
        }
        // Listed once the table has its columns and data source, so the
        // first row is selected as upstream's.
        try reload("")
        let scroll = NSScrollView()
        scroll.documentView = table
        scroll.hasVerticalScroller = true
        scroll.hasHorizontalScroller = true
        folderField.isEditable = false
        folderField.isSelectable = true
        filter.addItem(withTitle: Listing.word(ZPF_SCRATCH_TEXT_FILTER))
        filter.isEnabled = false
        for (button, action) in [
            (deleteButton, #selector(deleteSelected)), (refreshButton, #selector(refresh)),
            (parentButton, #selector(goUp)), (helpButton, #selector(showHelp)),
            (closeButton, #selector(close))
        ] {
            button.target = self
            button.action = action
        }
        closeButton.keyEquivalent = "\u{1b}"
        let top = NSStackView(views: [deleteButton, refreshButton])
        let path = NSStackView(views: [parentButton, folderField])
        let bottom = NSStackView(views: [NSView(), helpButton, closeButton])
        for stack in [top, path, bottom] { stack.spacing = 8 }
        let content = window.contentView!
        for view in [top, path, scroll, filter, bottom] as [NSView] {
            view.translatesAutoresizingMaskIntoConstraints = false
            content.addSubview(view)
        }
        NSLayoutConstraint.activate([
            top.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 12),
            top.topAnchor.constraint(equalTo: content.topAnchor, constant: 12),
            path.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 12),
            path.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -12),
            path.topAnchor.constraint(equalTo: top.bottomAnchor, constant: 8),
            scroll.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 12),
            scroll.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -12),
            scroll.topAnchor.constraint(equalTo: path.bottomAnchor, constant: 8),
            scroll.bottomAnchor.constraint(equalTo: filter.topAnchor, constant: -8),
            filter.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 12),
            filter.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -12),
            filter.bottomAnchor.constraint(equalTo: bottom.topAnchor, constant: -8),
            bottom.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 12),
            bottom.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -12),
            bottom.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -12)
        ])
        window.initialFirstResponder = table
    }
    required init?(coder: NSCoder) { fatalError("Use init(root:)") }

    /// Lists relative, selecting the rows named and focusing focus; the rows
    /// as they were when it cannot be listed, the reason said by the caller.
    /// The folder's path is read as folder() reads it (out of memory, the
    /// fatal exit), never shown empty.
    func reload(_ relative: String, select: [String] = [], focus: String? = nil) throws {
        let next = try Listing(
            root: root, relative: relative, column: column, descending: descending, flags: flags)
        let (rows, focused) = try next.focus(select, focus)
        let folder = try next.folder()
        listing = next
        listed = relative
        table.reloadData()
        table.selectRowIndexes(rows, byExtendingSelection: false)
        listedFocus = focused >= 0 ? next.cell(focused, ZPF_SCRATCH_COL_NAME) : nil
        if focused >= 0 { table.scrollRowToVisible(focused) }
        folderField.stringValue = folder
        parentButton.isEnabled = !relative.isEmpty
    }
    /// A failure, in a box titled as the list is.
    func say(_ message: String) { Self.tell(message) }
    /// The same, with no list: one that could not be listed, or a failure
    /// that arrives after the list closed.
    static func tell(_ message: String) {
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = Listing.word(ZPF_SCRATCH_TEXT_TITLE)
        alert.informativeText = message
        alert.runModalDeclining()
    }
    var selectedNames: [String] {
        guard let listing else { return [] }
        return table.selectedRowIndexes.map { listing.cell($0, ZPF_SCRATCH_COL_NAME) }
    }
    /// The focused row's name: the selection's last row, or with nothing
    /// selected the row the listing focused (the first, after a Delete), as
    /// upstream's focus stays with no row selected; AppKit's table shows no
    /// focus apart from its selection.
    var focusedName: String? {
        guard let listing else { return nil }
        return table.selectedRow >= 0 ? listing.cell(table.selectedRow, ZPF_SCRATCH_COL_NAME) : listedFocus
    }
    /// The rows Delete and Properties take: ".." left out, in the list's order.
    var operated: [Int64] {
        guard let listing else { return [] }
        return table.selectedRowIndexes.filter { listing.kind($0) & ZPF_SCRATCH_ROW_PARENT == 0 }.map {
            Int64($0)
        }
    }

    func numberOfRows(in tableView: NSTableView) -> Int { listing?.count ?? 0 }
    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        guard let tableColumn, let column = Int64(tableColumn.identifier.rawValue), let listing else {
            return nil
        }
        let field = NSTextField(labelWithString: listing.cell(row, column))
        field.lineBreakMode = .byTruncatingTail
        if [ZPF_SCRATCH_COL_SIZE, ZPF_SCRATCH_COL_FILES, ZPF_SCRATCH_COL_FOLDERS].contains(column) {
            field.alignment = .right
        }
        return field
    }
    func tableView(_ tableView: NSTableView, didClick tableColumn: NSTableColumn) {
        if let column = Int64(tableColumn.identifier.rawValue) { sort(column) }
    }

    /// As upstream's: a click on the same column turns the order round;
    /// the folder is read again.
    func sort(_ clicked: Int64) {
        descending = zpf_scratch_list_sort_next(column, descending ? 1 : 0, clicked) != 0
        column = clicked
        refresh()
    }
    /// Reads the folder again, keeping the selection and the focus by name.
    @objc func refresh() {
        guard listing != nil else { return }
        do { try reload(listed, select: selectedNames, focus: focusedName) } catch { say(errorText(error)) }
    }
    /// The folder above, with the one left selected; nothing at the store.
    @objc func goUp() {
        guard let listing, !listed.isEmpty else { return }
        do {
            let left = try listing.place(ZPF_SCRATCH_TEXT_LEFT)
            try reload(try listing.place(ZPF_SCRATCH_TEXT_PARENT), select: [left], focus: left)
        } catch { say(errorText(error)) }
    }
    /// Return, a double click, or with Single-click one click, on one row:
    /// ".." goes up, a folder is entered (with Shift alone opened outside), a
    /// file opened outside, a link refused; with Option, Properties.
    func activate(_ modifiers: NSEvent.ModifierFlags) {
        guard let listing, table.selectedRowIndexes.count == 1 else { return }
        let row = table.selectedRow
        let kind = listing.kind(row)
        if kind & ZPF_SCRATCH_ROW_PARENT != 0 { return goUp() }
        if modifiers.contains(.option) { return showProperties() }
        if kind & ZPF_SCRATCH_ROW_LINK != 0 { return say(Listing.word(ZPF_SCRATCH_TEXT_LINK)) }
        let entered =
            !modifiers.contains(.shift) || modifiers.contains(.command) || modifiers.contains(.control)
        if kind & ZPF_SCRATCH_ROW_FOLDER != 0 && entered {
            do { try reload(try listing.path(row, full: false)) } catch { say(errorText(error)) }
            return
        }
        openOutside()
    }
    /// Delete, as upstream's: the question (No the default, as every Delete
    /// question here), then for mail attachments or recovery copies the
    /// second confirmation; a protected row refuses it all before.
    @objc func deleteSelected() {
        guard let listing else { return }
        let rows = operated
        let asked = listing.check(rows)
        if asked < 0 { return say(listing.failure(asked)) }
        guard asked != 0 else { return }
        let title = listing.question(rows, part: 0), body = listing.question(rows, part: 1)
        guard title.result == ZPFM_OK && body.result == ZPFM_OK else {
            say(listing.failure(title.result != ZPFM_OK ? title.result : body.result))
            return refresh()
        }
        let question = NSAlert()
        question.messageText = title.text
        question.informativeText = body.text
        question.addButton(withTitle: L("Yes")).keyEquivalent = ""
        question.addButton(withTitle: L("No")).keyEquivalent = "\r"
        question.addButton(withTitle: L("Cancel")).keyEquivalent = "\u{1b}"
        guard question.runModal() == .alertFirstButtonReturn else { return }
        if asked == ZPF_SCRATCH_ASK_KEPT {
            // No words, no second confirmation: nothing is deleted.
            let warning = listing.question(rows, part: 2)
            guard warning.result == ZPFM_OK else { return say(listing.failure(warning.result)) }
            let confirm = NSAlert()
            confirm.alertStyle = .warning
            confirm.messageText = Listing.word(ZPF_SCRATCH_TEXT_TITLE)
            confirm.informativeText = warning.text
            confirm.addButton(withTitle: L("Cancel")).keyEquivalent = "\r"
            confirm.addButton(withTitle: Listing.word(ZPF_SCRATCH_TEXT_DELETE)).keyEquivalent = ""
            guard confirm.runModalDeclining() == .alertSecondButtonReturn else { return }
        }
        // As upstream's: the first failure with its path, the list as it
        // was; done, the list read again keeping the names and the focus,
        // the first row focused alone when they have gone.
        let removed = listing.delete(rows)
        guard removed == ZPFM_OK else { return say(listing.failure(removed)) }
        refresh()
    }
    @objc func showProperties() {
        guard let listing, operated.count == 1 else { return }
        let read = listing.properties(Int(operated[0]))
        guard read.result == ZPFM_OK else {
            // ZPF: upstream shows an empty Properties box for an item that has gone
            say(listing.failure(read.result))
            return refresh()
        }
        let alert = NSAlert()
        alert.messageText = L("Properties")
        alert.informativeText = read.text
        alert.addButton(withTitle: L("OK"))
        alert.runModalDeclining()
    }
    /// The context menu's Properties: as upstream's menu, a link's are
    /// refused too (Option+Return shows them).
    @objc func menuProperties() {
        if let listing, operated.count == 1, listing.kind(Int(operated[0])) & ZPF_SCRATCH_ROW_LINK != 0 {
            return say(Listing.word(ZPF_SCRATCH_TEXT_LINK))
        }
        showProperties()
    }
    /// The selected item, or with none the folder listed: its whole path, or
    /// nil with a link refused.
    private func chosenPath() throws -> String? {
        guard let listing else { return nil }
        let rows = operated
        guard rows.count == 1 else { return String(try listing.folder().dropLast()) }
        if listing.kind(Int(rows[0])) & ZPF_SCRATCH_ROW_LINK != 0 {
            say(Listing.word(ZPF_SCRATCH_TEXT_LINK))
            return nil
        }
        return try listing.path(Int(rows[0]), full: true)
    }
    /// The selected item, or with none the folder listed, with the system's
    /// program for it; a link is refused.
    @objc func openOutside() {
        guard let listing else { return }
        do {
            guard let path = try chosenPath() else { return }
            let rows = operated
            let request = DesktopLaunchRequest(
                directory: (path as NSString).deletingLastPathComponent,
                name: (path as NSString).lastPathComponent,
                isFolder: rows.count != 1 || listing.kind(Int(rows[0])) & ZPF_SCRATCH_ROW_FOLDER != 0)
            // A failure after the list closed is said all the same.
            try request.launch { failure in
                if let failure { TemporaryFilesController.tell(failure) }
            }
        } catch { say(errorText(error)) }
    }
    /// Open Outside : 7-Zip: the list closes and the panel opens the item
    /// (DIVERGENCES.md: 7zFM starts a new window).
    @objc func openInPanel() {
        do {
            guard let path = try chosenPath() else { return }
            chosen = path
            NSApp.stopModal(withCode: .OK)
        } catch { say(errorText(error)) }
    }
    @objc func showHelp() {
        TopicHelp(title: Listing.word(ZPF_SCRATCH_TEXT_TITLE), topic: ZPF_HELP_TEMP).show()
    }
    @objc override func close() { NSApp.stopModal(withCode: .cancel) }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        close()
        return false
    }
    /// As upstream's: one row selected: Delete, then Open Outside, Open
    /// Outside : 7-Zip and Properties; none: those three, Properties
    /// unavailable; several: Delete alone.
    func contextMenu() -> NSMenu {
        let menu = NSMenu()
        menu.autoenablesItems = false
        let count = operated.count
        func item(_ title: String, _ action: Selector, enabled: Bool = true) {
            let entry = menu.addItem(withTitle: title, action: action, keyEquivalent: "")
            entry.target = self
            entry.isEnabled = enabled
        }
        let outside = LM("Open O&utside", fallback: "Open Outside")
        if count >= 1 { item(Listing.word(ZPF_SCRATCH_TEXT_DELETE), #selector(deleteSelected)) }
        if count <= 1 {
            if count == 1 { menu.addItem(.separator()) }
            item(outside, #selector(openOutside))
            item(outside + " : 7-Zip", #selector(openInPanel))
            menu.addItem(.separator())
            item(L("Properties"), #selector(menuProperties), enabled: count == 1)
        }
        return menu
    }
    /// Shows the list until it is closed: the folder Open Outside : 7-Zip
    /// chose, or nil.
    func run() -> String? {
        window?.center()
        window?.makeKeyAndOrderFront(nil)
        window?.makeFirstResponder(table)
        let response = NSApp.runModal(for: window!)
        window?.orderOut(nil)
        return response == .OK ? chosen : nil
    }
}

/// Help: the built-in topic (zpf_help_text) in an alert of its own, over the
/// window or alert that stays open.
@MainActor final class TopicHelp: NSObject, NSAlertDelegate {
    let title: String, topic: Int64
    init(title: String, topic: Int64) {
        self.title = title
        self.topic = topic
    }
    var text: String { HelpText.topic(topic) }
    func show() {
        let help = NSAlert()
        help.messageText = title
        help.informativeText = text
        help.addButton(withTitle: L("OK"))
        help.runModalDeclining()
    }
    func alertShowHelp(_ alert: NSAlert) -> Bool {
        show()
        return true
    }
}
