import AppKit
import CZpfm
import Zpfm

/// The System page's list: Space and Return go to the page first, as
/// upstream's OnListKeyDown takes them.
@MainActor final class AssociationTable: NSTableView {
    var keyPressed: ((NSEvent) -> Bool)?
    override func keyDown(with event: NSEvent) {
        if keyPressed?(event) != true { super.keyDown(with: event) }
    }
}

/// The System page, as upstream's: its rows (7z.dll's extensions) as macOS
/// types their files, who opens each now; a click on a row's cell, Space,
/// Return or "+" (the selection, or every row) toggles as upstream's
/// ChangeState, held until Apply; Cancel drops it. A type goes back to the
/// application that had it, as Launch Services leaves no type without one.
@MainActor final class OptionsSystemPage: NSObject, NSTableViewDataSource, NSTableViewDelegate {
    struct Row {
        let ext: String
        let type: NativeArchiveType?
        /// Why 7zpfm cannot open it, when another kind of file has the extension.
        let refusal: String?
        let holder: URL?
    }
    let view = NSStackView()
    let table = AssociationTable()
    let user = NSButton(title: "+", target: nil, action: nil)
    let allUsers = NSButton(title: "+", target: nil, action: nil)
    let status = NSTextField(wrappingLabelWithString: "")
    let registration: NativeDesktopRegistration
    private(set) var rows: [Row] = []
    /// Each row's cell as Apply would leave it and as it was, with its
    /// type's group (zpf_association_choose, zpf_association_apply).
    private(set) var cells: [ZpfAssociationRow] = []
    /// A row's cell changed: the page has something to apply.
    var changed: (() -> Void)?
    /// A seam, nil until a test sets it: the result zpf_association_choose
    /// and zpf_association_apply give instead, neither run.
    static var coreFailure: Int64?
    var hasChanges: Bool { cells.contains { $0.cell.state != $0.was.state } }

    init(registration: NativeDesktopRegistration = NativeDesktopRegistration()) {
        self.registration = registration
        super.init()
        view.orientation = .vertical
        view.alignment = .leading
        view.spacing = 10
        user.target = self
        user.action = #selector(toggleSelection)
        user.isEnabled = registration.application != nil
        user.setAccessibilityLabel(L("Associate for current user"))
        allUsers.isEnabled = false
        allUsers.toolTip = L("All-user associations are unavailable on macOS.")
        allUsers.setAccessibilityLabel(L("Associate for all users"))
        let heading = NSStackView(views: [
            NSTextField(labelWithString: L("Associate 7-Zip with:")), user, allUsers
        ])
        heading.spacing = 12
        view.addArrangedSubview(heading)
        let name = NSUserName()
        for (id, title, width) in [
            ("type", L("Type"), 120.0), ("user", name.isEmpty ? L("Current User") : name, 210.0),
            ("all", L("All users"), 150.0)
        ] {
            let column = NSTableColumn(identifier: NSUserInterfaceItemIdentifier(id))
            column.title = title
            column.width = width
            table.addTableColumn(column)
        }
        table.dataSource = self
        table.delegate = self
        table.allowsMultipleSelection = true
        table.target = self
        table.action = #selector(clicked)
        table.keyPressed = { [weak self] event in self?.key(event) ?? false }
        table.setAccessibilityLabel(L("Built-in archive types"))
        let scroll = NSScrollView()
        scroll.documentView = table
        scroll.hasVerticalScroller = true
        scroll.borderType = .bezelBorder
        scroll.translatesAutoresizingMaskIntoConstraints = false
        view.addArrangedSubview(scroll)
        scroll.widthAnchor.constraint(equalTo: view.widthAnchor).isActive = true
        scroll.heightAnchor.constraint(equalToConstant: 380).isActive = true
        view.addArrangedSubview(status)
        status.widthAnchor.constraint(equalTo: view.widthAnchor).isActive = true
        for row in registration.rows() {
            let state =
                row.holder == nil
                ? ZPF_ASSOCIATION_CLEAR
                : registration.isOurs(row.holder!) ? ZPF_ASSOCIATION_SEVENZIP : ZPF_ASSOCIATION_OTHER
            let cell = ZpfAssociationCell(
                state: state, other: state == ZPF_ASSOCIATION_OTHER ? 1 : 0, initial: state)
            // Rows of one file type are one association (lzh and lha): the
            // first row's index is their group.
            let group = row.type.map { type in
                rows.firstIndex { $0.type?.identifier == type.identifier } ?? rows.count
            }
            rows.append(Row(ext: row.ext, type: row.type, refusal: row.refusal, holder: row.holder))
            cells.append(ZpfAssociationRow(cell: cell, was: cell, group: Int64(group ?? -1)))
        }
        table.reloadData()
    }
    /// A click's rows, or the selection (every row with none selected),
    /// with their types' other rows, as upstream's ChangeState
    /// (zpf_association_choose). No row that could change is nothing to say;
    /// out of memory, a dialog's, ends 7zpfm at the fatal exit
    /// (outOfMemoryExit); another failure is said.
    func toggle(_ chosen: [Int] = []) {
        guard registration.application != nil else { return }
        let indices = (chosen.isEmpty ? Array(table.selectedRowIndexes) : chosen).map(Int64.init)
        let chose =
            Self.coreFailure
            ?? zpf_association_choose(&cells, Int64(cells.count), indices, Int64(indices.count), 0)
        if chose == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        guard chose == ZPFM_OK else {
            if chose != ZPFM_ERR_NOT_FOUND { status.stringValue = resultText(chose) }
            return
        }
        table.reloadData(
            forRowIndexes: IndexSet(integersIn: 0..<rows.count), columnIndexes: IndexSet(integersIn: 0..<3))
        changed?()
    }
    @objc func toggleSelection() { toggle() }
    @objc func clicked() {
        // A click without a modifier key on a row's user cell toggles that row.
        guard table.clickedRow >= 0, table.clickedColumn == 1,
            NSEvent.modifierFlags.intersection([.shift, .command, .option, .control]).isEmpty
        else { return }
        toggle([table.clickedRow])
    }
    private func key(_ event: NSEvent) -> Bool {
        guard event.modifierFlags.intersection([.command, .option, .control]).isEmpty else { return false }
        switch event.charactersIgnoringModifiers {
        case " ", "\r", "\u{3}":
            // Space, Return and the keypad's Enter.
            toggle()
            return true
        case "*" where event.modifierFlags.contains(.numericPad):
            // The keypad's "*" selects every row, as upstream's.
            table.selectAll(nil)
            return true
        case "+", "-", "/":
            // All users, which macOS does not have.
            return true
        default: return false
        }
    }
    /// The rows' changes, made: 7zpfm the default, or the type handed back
    /// to the application that had it. Every row is tried, as upstream's
    /// OnApply, and a row that failed shows its old state again
    /// (zpf_association_apply). The first failure's words, nil when they
    /// all went through; a failure before any row was tried is said in the
    /// core's words, and its out of memory, a dialog's, ends 7zpfm at the
    /// fatal exit (outOfMemoryExit).
    func apply() -> String? {
        // The states as the page shows them, read while the core holds cells.
        final class Setter {
            let page: OptionsSystemPage
            let states: [Int64]
            var first: String?
            init(_ page: OptionsSystemPage, _ states: [Int64]) {
                self.page = page
                self.states = states
            }
        }
        let setter = Setter(self, cells.map(\.cell.state))
        let set: ZpfAssociationSet = { user, list, n, done in
            guard let user, let list, let done else { return ZPFM_ERR_INVALID_ARG }
            let setter = Unmanaged<Setter>.fromOpaque(user).takeUnretainedValue()
            return MainActor.assumeIsolated {
                let page = setter.page
                for k in 0..<Int(n) {
                    let index = Int(list[k])
                    let row = page.rows[index]
                    let application = page.registration.application
                    let target =
                        setter.states[index] == ZPF_ASSOCIATION_SEVENZIP ? application : row.holder
                    guard let type = row.type, let application, let target else { continue }
                    if let error = page.registration.setDefaultAndWait(
                        target, type, register: target == application)
                    {
                        setter.first = setter.first ?? error
                    } else {
                        done[k] = 1
                    }
                }
                return setter.first == nil ? ZPFM_OK : ZPFM_ERR_IO
            }
        }
        let applied =
            Self.coreFailure
            ?? withExtendedLifetime(setter) {
                zpf_association_apply(
                    &cells, Int64(cells.count), set, Unmanaged.passUnretained(setter).toOpaque())
            }
        if applied == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        table.reloadData(
            forRowIndexes: IndexSet(integersIn: 0..<rows.count), columnIndexes: IndexSet(integersIn: 0..<3))
        let failure = setter.first ?? (applied == ZPFM_OK ? nil : resultText(applied))
        status.stringValue = failure ?? ""
        return failure
    }
    func numberOfRows(in tableView: NSTableView) -> Int { rows.count }
    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        guard rows.indices.contains(row) else { return nil }
        let entry = rows[row], cell = cells[row].cell
        let text: String
        switch tableColumn?.identifier.rawValue {
        case "type": text = entry.ext
        case "user":
            text =
                cell.state == ZPF_ASSOCIATION_SEVENZIP
                ? "7zpfm"
                : cell.state == ZPF_ASSOCIATION_OTHER ? registration.name(entry.holder) : ""
        default: text = ""
        }
        let field = NSTextField(labelWithString: text)
        field.lineBreakMode = .byTruncatingTail
        field.textColor = entry.type == nil ? .disabledControlTextColor : .labelColor
        field.toolTip = entry.refusal
        return field
    }
}
