import AppKit
import CZpfm
import Zpfm

/// A press on row that ends on it within 4 points: a list dialog's single
/// click, taken as a pane takes its own (Pane.swift), on release.
@MainActor func releasedOnRow(_ table: NSTableView, _ event: NSEvent, _ row: Int) -> Bool {
    let start = event.locationInWindow
    while let next = table.window?.nextEvent(matching: [.leftMouseUp, .leftMouseDragged]) {
        guard next.type == .leftMouseUp else { continue }
        let end = next.locationInWindow
        return abs(end.x - start.x) + abs(end.y - start.y) < 4
            && table.row(at: table.convert(end, from: nil)) == row
    }
    return false
}

/// The Single-click option's selection on hover, upstream's
/// LVS_EX_TRACKSELECT: the row the pointer rests on is given to select, with
/// the keys held. The keyboard focus stays where it is. A row is taken once:
/// one pressed, or left by a key since, is not taken again until the pointer
/// has rested on another or left the list.
@MainActor final class HoverSelect: NSObject {
    private weak var view: NSView?
    private let row: (NSPoint) -> Int
    private let select: (Int, NSEvent.ModifierFlags) -> Void
    private var timer: Timer?
    private var point = NSPoint.zero
    private var at = -1
    /// row gives the row at a point of view, -1 for none.
    init(
        _ view: NSView, row: @escaping (NSPoint) -> Int,
        select: @escaping (Int, NSEvent.ModifierFlags) -> Void
    ) {
        self.view = view
        self.row = row
        self.select = select
        super.init()
        view.addTrackingArea(
            NSTrackingArea(
                rect: .zero, options: [.mouseMoved, .mouseEnteredAndExited, .activeInKeyWindow, .inVisibleRect],
                owner: self))
    }
    /// For a dialog's table of whole rows; nameOnly, only the first column's
    /// cells take a row (Full row select off).
    convenience init(rows table: NSTableView, nameOnly: Bool = false) {
        self.init(
            table,
            row: { [unowned table] in !nameOnly || table.column(at: $0) == 0 ? table.row(at: $0) : -1 },
            select: { [unowned table] row, held in
                if held.contains(.shift) {
                    let from = max(table.selectedRow, 0)
                    table.selectRowIndexes(
                        IndexSet(integersIn: min(from, row)...max(from, row)), byExtendingSelection: false)
                } else if held.contains(.command), table.isRowSelected(row) {
                    table.deselectRow(row)
                } else if !table.isRowSelected(row) {
                    table.selectRowIndexes(
                        IndexSet(integer: row), byExtendingSelection: held.contains(.command))
                }
            })
    }
    /// A press on the list, any button's: its row is taken.
    func pressed(_ event: NSEvent) {
        timer?.invalidate()
        if let view { at = row(view.convert(event.locationInWindow, from: nil)) }
    }
    @objc func mouseEntered(_ event: NSEvent) {}
    @objc func mouseExited(_ event: NSEvent) {
        timer?.invalidate()
        at = -1
    }
    @objc func mouseMoved(_ event: NSEvent) {
        // Not one sent again as the list changes under it.
        guard event.locationInWindow != point else { return }
        point = event.locationInWindow
        timer?.invalidate()
        // Windows' SPI_GETMOUSEHOVERTIME; never while a menu is open.
        let timer = Timer(timeInterval: 0.4, repeats: false) { [weak self] _ in
            MainActor.assumeIsolated { self?.rest() }
        }
        RunLoop.main.add(timer, forMode: .default)
        RunLoop.main.add(timer, forMode: .modalPanel)
        self.timer = timer
    }
    private func rest() {
        guard let view, view.window?.isKeyWindow == true, NSEvent.pressedMouseButtons == 0 else { return }
        let last = at
        at = row(view.convert(point, from: nil))
        if at >= 0, at != last { select(at, NSEvent.modifierFlags) }
    }
}

/// A list's Copy: text on pasteboard in place of what it held. Nil once it
/// is there; else the words that say the pasteboard refused it, for the
/// window to say, not to leave the Copy undone in silence.
@MainActor func pasteboardCopy(_ text: String, to pasteboard: NSPasteboard) -> String? {
    pasteboard.clearContents()
    return pasteboard.setString(text, forType: .string) ? nil : L("Cannot copy the text to the pasteboard.")
}

@MainActor final class PropertiesTable: NSTableView {
    weak var controller: PropertiesController?
    /// The Single-click option (FM/SingleClick): one click activates, as
    /// upstream's LVS_EX_ONECLICKACTIVATE and as a pane opens its row; with
    /// Option too (upstream's OnEnter).
    var singleClick = false
    var hover: HoverSelect?
    override func mouseDown(with event: NSEvent) {
        hover?.pressed(event)
        let clicked = row(at: convert(event.locationInWindow, from: nil))
        let flags = event.modifierFlags.intersection([.shift, .command, .control, .option])
        guard singleClick, clicked >= 0, event.clickCount == 1, flags.isEmpty || flags == .option else {
            super.mouseDown(with: event)
            return
        }
        window?.makeFirstResponder(self)
        selectRowIndexes(IndexSet(integer: clicked), byExtendingSelection: false)
        if releasedOnRow(self, event, clicked) { controller?.showDetail() }
    }
    override func keyDown(with event: NSEvent) {
        if event.modifierFlags.contains(.command), event.charactersIgnoringModifiers == "c" {
            controller?.copyRows()
            return
        }
        if event.keyCode == 36 || event.keyCode == 76 {
            controller?.showDetail()
            return
        }
        if event.keyCode == 53 {
            controller?.dismiss()
            return
        }
        super.keyDown(with: event)
    }
    @objc func copy(_ sender: Any?) { controller?.copyRows() }
    override func selectAll(_ sender: Any?) {
        selectRowIndexes(IndexSet(integersIn: 0..<numberOfRows), byExtendingSelection: false)
    }
}

/// All provider data is immutable Swift text. Detail edits never cross the seam.
@MainActor
final class PropertiesController: NSWindowController, NSWindowDelegate, NSTableViewDataSource,
    NSTableViewDelegate
{
    let rows: [PropertyRow]
    /// Each value as the window shows it (zpf_property_display_text).
    let shown: [String]
    let table = PropertiesTable()
    private(set) var detail: NSWindow?
    private(set) var detailText: NSTextView?
    init(rows: [PropertyRow], singleClick: Bool = false) throws {
        self.rows = rows
        shown = try rows.map { try Self.display($0.value) }
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 680, height: 430),
            styleMask: [.titled, .closable, .resizable], backing: .buffered, defer: false)
        super.init(window: window)
        nativeSetWindowTitle(window, L("Properties"))
        window.minSize = NSSize(width: 420, height: 240)
        window.isReleasedWhenClosed = false
        window.delegate = self
        table.controller = self
        table.singleClick = singleClick
        if singleClick { table.hover = HoverSelect(rows: table) }
        table.dataSource = self
        table.delegate = self
        table.allowsMultipleSelection = true
        table.allowsEmptySelection = true
        table.allowsColumnReordering = false
        table.columnAutoresizingStyle = .lastColumnOnlyAutoresizingStyle
        table.target = self
        table.doubleAction = #selector(showDetail)
        table.setAccessibilityLabel(L("Properties"))
        for (id, width) in [("name", 210.0), ("value", 420.0)] {
            let column = NSTableColumn(identifier: NSUserInterfaceItemIdentifier(id))
            column.title = ""
            column.width = width
            column.isEditable = false
            table.addTableColumn(column)
        }
        let scroll = NSScrollView()
        scroll.documentView = table
        scroll.hasVerticalScroller = true
        scroll.hasHorizontalScroller = true
        let ok = NSButton(title: L("OK"), target: self, action: #selector(dismiss))
        ok.keyEquivalent = "\r"
        let cancel = NSButton(title: L("Cancel"), target: self, action: #selector(dismiss))
        cancel.keyEquivalent = "\u{1b}"
        Self.fit(table, zip(rows.map(\.name), shown).map { (name: $0, value: $1) })
        Self.layout(window, scroll, [cancel, ok])
        window.initialFirstResponder = table
    }
    required init?(coder: NSCoder) { fatalError("Use init(rows:)") }
    /// A value as upstream's ListViewDialog shows it (zpf_property_display_text);
    /// without memory for it, the window does not open.
    static func display(_ text: String) throws -> String {
        let shown = try withEngineText(text) { text in
            coreTextResult { _, _, out, capacity in zpf_property_display_text(text, out, capacity) }
        }
        guard shown.result == ZPFM_OK else { throw SettingsFailure(message: resultText(shown.result)) }
        return shown.text
    }
    /// The two columns as upstream's ListViewDialog sizes them
    /// (SetColumnWidthAuto) and Qt's: each as wide as its widest text, as
    /// cell() shows it, so each row shows whole and the list scrolls
    /// sideways past it; the last column still fills a wider list (layout).
    static func fit(_ table: NSTableView, _ rows: [(name: String, value: String)]) {
        let probe = NSTextField(labelWithString: "")
        for (column, texts) in zip(table.tableColumns, [rows.map(\.name), rows.map(\.value)]) {
            var widest: CGFloat = 0
            for text in texts {
                probe.stringValue = text
                widest = max(widest, ceil(probe.cell?.cellSize.width ?? 0))
            }
            column.minWidth = widest + table.intercellSpacing.width
            column.width = column.minWidth
        }
    }
    static func layout(_ window: NSWindow, _ scroll: NSScrollView, _ buttons: [NSButton]) {
        guard let content = window.contentView else { return }
        let bar = NSStackView(views: buttons)
        bar.spacing = 8
        for child in [scroll, bar] {
            child.translatesAutoresizingMaskIntoConstraints = false
            content.addSubview(child)
        }
        NSLayoutConstraint.activate([
            scroll.topAnchor.constraint(equalTo: content.topAnchor, constant: 12),
            scroll.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 12),
            scroll.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -12),
            scroll.bottomAnchor.constraint(equalTo: bar.topAnchor, constant: -12),
            bar.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -12),
            bar.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -12)
        ])
        // The last column takes the room left, as its autoresizing keeps it:
        // the columns' widths and the table's own insets were wider than the
        // view, which right to left showed the values' first letters cut off.
        content.layoutSubtreeIfNeeded()
        (scroll.documentView as? NSTableView)?.sizeLastColumnToFit()
    }
    /// A cell's text at the row's leading edge, a value on its own direction:
    /// natural alignment would follow each text's first letter right to left.
    static func cell(_ text: String, literal: Bool) -> NSTextField {
        let field = NSTextField(labelWithString: text)
        field.alignment = nativeLeading
        if literal { field.baseWritingDirection = .leftToRight }
        return field
    }
    func numberOfRows(in tableView: NSTableView) -> Int { rows.count }
    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let name = tableColumn?.identifier.rawValue == "name"
        // A value is data: an LTR paragraph ("4 096", a date), as the panels'.
        let field = Self.cell(name ? rows[row].name : shown[row], literal: !name)
        field.lineBreakMode = .byTruncatingTail
        return field
    }
    /// The selected rows as upstream copies them (zpf_rows_copy_text), with
    /// the core's result.
    var selectedText: (text: String, result: Int64) {
        rowsText(Int(ZPF_ROWS_COPY), table.selectedRowIndexes.flatMap { [rows[$0].name, rows[$0].value] })
    }
    /// As upstream's ListViewDialog, also with nothing selected (an empty text).
    func copyRows(to pasteboard: NSPasteboard = .general) {
        // Text that cannot be made (out of memory), or that the pasteboard
        // refuses, is said, not left uncopied in silence.
        let copied = selectedText
        let failure =
            copied.result == ZPFM_OK ? pasteboardCopy(copied.text, to: pasteboard) : resultText(copied.result)
        guard let failure else { return }
        let alert = NSAlert()
        alert.messageText = L("Properties")
        alert.informativeText = failure
        alert.runModalDeclining()
    }
    func run() {
        guard let window else { return }
        window.center()
        window.makeKeyAndOrderFront(nil)
        NSApp.runModal(for: window)
        window.orderOut(nil)
    }
    @objc func dismiss() {
        NSApp.stopModal()
        window?.orderOut(nil)
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        dismiss()
        return false
    }
    @objc func showDetail() {
        // As upstream's ShowItemInfo, for one selected row only; one value at
        // a time, as upstream's modal EditDialog: a request while one shows
        // (a second press reaching the table) leaves it, its Close still
        // ending it.
        guard detail == nil, table.selectedRowIndexes.count == 1, let row = table.selectedRowIndexes.first,
            let window
        else {
            return
        }
        let sheet = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 540, height: 300),
            styleMask: [.titled, .resizable], backing: .buffered, defer: false)
        nativeSetWindowTitle(sheet, rows[row].name)
        // As upstream's EditDialog: the whole value, read-only, unwrapped
        // with scroll bars, and only a Close button.
        let text = NSTextView(frame: NSRect(x: 0, y: 0, width: 510, height: 230))
        text.isRichText = false
        text.isEditable = false
        text.string = rows[row].value
        text.isVerticallyResizable = true
        text.isHorizontallyResizable = true
        text.maxSize = NSSize(width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
        text.textContainer?.widthTracksTextView = false
        text.textContainer?.containerSize = NSSize(
            width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
        let scroll = NSScrollView()
        scroll.documentView = text
        scroll.hasVerticalScroller = true
        scroll.hasHorizontalScroller = true
        let close = NSButton(title: L("Close"), target: self, action: #selector(closeDetail))
        close.keyEquivalent = "\u{1b}"
        Self.layout(sheet, scroll, [close])
        detail = sheet
        detailText = text
        window.beginSheet(sheet)
    }
    @objc func closeDetail() {
        if let detail {
            window?.endSheet(detail)
            detail.orderOut(nil)
        }
        detail = nil
        detailText = nil
    }
}

extension BrowserController {
    func updatePropertiesAvailability() {
        guard operationButtons.count > 6 else { return }
        // The toolbar's commands, asked at once: the folder and the archive's
        // state are read once per change (zpf_command_gates). A disabled
        // button says why, in the core's words.
        let pane = active
        let symbols = [
            "kMenuCmdID_Toolbar_Add", "kMenuCmdID_Toolbar_Extract", "kMenuCmdID_Toolbar_Test", "IDM_COPY_TO",
            "IDM_MOVE_TO", "IDM_DELETE"
        ]
        let answers = pane.gates(symbols)
        // A provider that cannot be read offers them, which say why.
        let copies = pane.offers { try pane.filesystemDirectory } || ArchiveReadIdentity.copyAvailable
        let installed = [true, ArchiveReadIdentity.extractAvailable, true, copies, copies, true]
        let tips = [
            L("Add selected filesystem files and folders to an archive."),
            L(
                "Extract selected filesystem archives or selected members of an open archive. Filesystem directories are unavailable."
            ),
            L("Test selected archives or archive members"),
            L("Copy selected filesystem or archive items to an existing folder or writable archive folder."),
            L(
                "Move selected filesystem or writable archive items to an existing folder or writable archive folder."
            ),
            L(
                "Delete selected filesystem or writable archive items (confirmation required). Archive items are removed permanently."
            )
        ]
        for (index, symbol) in symbols.enumerated() {
            let answer = answers[symbol] ?? (Int64(ZPFM_OK), Int64(2), Int64(0))
            let enabled = answer.result == ZPFM_OK && answer.reason == 0 && installed[index]
            operationButtons[index].isEnabled = enabled
            operationButtons[index].toolTip =
                enabled
                ? tips[index]
                : answer.result != ZPFM_OK
                    ? resultText(answer.result)
                    : answer.reason == 0
                        ? L("Operation is not supported.") : Folder.gateText((answer.reason, answer.detail))
        }
        // An Add this frontend cannot take says why.
        if operationButtons[0].isEnabled, case .failure(let error)? = pane.compressionInput() {
            operationButtons[0].isEnabled = false
            operationButtons[0].toolTip = "\(error)"
        }
        operationButtons[6].isEnabled = active.canShowProperties
        operationButtons[6].toolTip =
            active.canShowProperties
            ? L("Properties (Option+Return)")
            : L("Properties requires an open folder and Properties capability.")
    }
    @objc func showProperties() {
        guard active.canShowProperties else { return }
        do {
            try PropertiesController(rows: active.propertyRows(), singleClick: active.table.singleClick).run()
        } catch {
            let alert = NSAlert()
            alert.messageText = L("Cannot open Properties")
            alert.informativeText = errorText(error)
            alert.runModalDeclining()
        }
    }
}
