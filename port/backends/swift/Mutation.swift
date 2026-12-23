import AppKit
import CZpfm
import Zpfm

enum NameMutation: Int64, CaseIterable {
    case rename = 0, folder = 2, file = 3
    /// The File menu's label; the box's words are its plan's.
    var title: String {
        switch self {
        case .rename: L("Rename")
        case .folder: L("Create Folder")
        case .file: L("Create File")
        }
    }
    var symbol: String {
        switch self {
        case .rename: "IDM_RENAME"
        case .folder: "IDM_CREATE_FOLDER"
        case .file: "IDM_CREATE_FILE"
        }
    }
    /// A step of the plan's run on disk (ZPF_NAME_PLAN_RUN): below the pane's
    /// folder, never through a link (zpf_mutate_path), a Flat View item in a
    /// subfolder, a nested new folder, a rename into a folder beside the item.
    /// A failure is said once, titled as upstream's.
    @MainActor static func run(_ plan: CommandPlan) -> Int64 {
        var error: Int64 = 0
        let result = MutatePath.run(
            root: plan.path, operation: plan.step.flags, name: plan.name,
            newName: plan.text.isEmpty ? nil : plan.text, error: &error)
        if result != ZPFM_OK {
            NameFailureAlert.show(operation: plan.step.flags, name: plan.name, result: result, error: error)
        }
        return result
    }
}

/// A failed Rename, Create Folder, Create File or Comment, and what their
/// plans say, once after the box closed, titled as upstream's. Tests replace
/// it.
@MainActor enum NameFailureAlert {
    static var show: (_ title: String, _ message: String) -> Void = { title, message in
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = title
        alert.informativeText = message
        alert.addButton(withTitle: L("OK"))
        alert.runModalDeclining()
    }
    static func show(operation: Int64, name: String, result: Int64, error: Int64) {
        let (title, message) = MutatePath.failure(
            operation: operation, name: name, result: result, error: error)
        show(title, message)
    }
}

/// Upstream's box for a name (ComboDialog), in the words of the plan's dialog
/// step: its title, caption and proposal. The core checks the names.
@MainActor final class NameMutationController: NSWindowController, NSWindowDelegate {
    let field = NSTextField()
    let ok = NSButton(title: L("OK"), target: nil, action: nil)
    let cancel = NSButton(title: L("Cancel"), target: nil, action: nil)
    /// The name accepted with OK.
    private(set) var value: String?
    init(title: String, caption: String, value: String) {
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 480, height: 180),
            styleMask: [.titled, .closable, .resizable], backing: .buffered, defer: false)
        super.init(window: window)
        // Upstream's ComboDialog can be resized wider.
        window.minSize = window.frame.size
        nativeSetWindowTitle(window, title)
        window.isReleasedWhenClosed = false
        window.delegate = self
        field.usesSingleLineMode = true
        field.cell?.isScrollable = true
        field.stringValue = value
        // Right to left, edited text starts at the right, as Qt's and GTK's.
        field.alignment = nativeLeading
        field.setAccessibilityLabel(L("Name"))
        field.cell?.sendsActionOnEndEditing = false
        field.target = self
        field.action = #selector(submit)
        ok.target = self
        ok.action = #selector(submit)
        ok.keyEquivalent = "\r"
        cancel.target = self
        cancel.action = #selector(dismiss)
        cancel.keyEquivalent = "\u{1b}"
        let label = NSTextField(labelWithString: caption)
        let buttons = NSStackView(views: [cancel, ok])
        buttons.spacing = 8
        let content = window.contentView!
        for child in [label, field, buttons] {
            child.translatesAutoresizingMaskIntoConstraints = false
            content.addSubview(child)
        }
        NSLayoutConstraint.activate([
            label.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 16),
            label.topAnchor.constraint(equalTo: content.topAnchor, constant: 16),
            field.leadingAnchor.constraint(equalTo: label.leadingAnchor),
            field.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -16),
            field.topAnchor.constraint(equalTo: label.bottomAnchor, constant: 8),
            buttons.topAnchor.constraint(greaterThanOrEqualTo: field.bottomAnchor, constant: 16),
            buttons.trailingAnchor.constraint(equalTo: field.trailingAnchor),
            buttons.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -16)
        ])
        window.initialFirstResponder = field
    }
    required init?(coder: NSCoder) { fatalError("Use init(title:caption:value:)") }
    /// The name accepted, or nil for Cancel.
    func run() -> String? {
        window!.center()
        window!.makeKeyAndOrderFront(nil)
        field.selectText(nil)
        NSApp.runModal(for: window!)
        window!.orderOut(nil)
        return value
    }
    /// As upstream, the box closes before the change runs.
    @objc func submit() {
        guard value == nil else { return }
        value = field.stringValue
        dismiss()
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

/// Rename's field, over the name in the list as upstream's list edits it
/// (LVS_EDITLABELS): Enter, Tab or leaving it renames, Escape keeps the name,
/// and so does a name left as it was. A list made again under it ends it.
@MainActor final class NameEdit: NSObject, NSTextFieldDelegate {
    let field = NSTextField()
    private weak var pane: PaneController?
    private let shown: String
    private var ended: (@MainActor (String) -> Void)?
    /// ended: called once the event that ended the edit is done, a click on
    /// another row included, with the name typed.
    init(_ name: String, over label: NSTextField, in pane: PaneController,
        ended: @escaping @MainActor (String) -> Void
    ) {
        self.pane = pane
        shown = name
        self.ended = ended
        super.init()
        let list = pane.fileView
        field.font = label.font
        field.isBezeled = false
        field.isBordered = true
        field.focusRingType = .none
        field.usesSingleLineMode = true
        field.cell?.isScrollable = true
        field.stringValue = name
        field.alignment = pane.listMode == .large ? .center : nativeLeading
        field.setAccessibilityLabel(L("Name"))
        field.delegate = self
        let place = list.convert(label.bounds, from: label), height = field.fittingSize.height
        field.frame = NSRect(
            x: place.minX - 3, y: pane.listMode == .large ? place.minY : place.midY - height / 2,
            width: max(place.width + 6, 90), height: height)
        list.addSubview(field)
        field.scrollToVisible(field.bounds)
        list.window?.makeFirstResponder(field)
        NotificationCenter.default.addObserver(
            self, selector: #selector(windowLeft), name: NSWindow.didResignKeyNotification,
            object: list.window)
    }
    @objc private func windowLeft() { end(true, toList: true) }
    /// Ends the edit, renaming or not; to the list when a key ended it.
    func end(_ rename: Bool, toList: Bool = false) {
        guard let ended else { return }
        self.ended = nil
        let name = field.currentEditor()?.string ?? field.stringValue
        field.delegate = nil
        if toList, let list = pane?.fileView { list.window?.makeFirstResponder(list) }
        field.removeFromSuperview()
        pane?.nameEdit = nil
        guard rename, name != shown else { return }
        RunLoop.main.perform(inModes: [.default]) { MainActor.assumeIsolated { ended(name) } }
    }
    func controlTextDidEndEditing(_ notification: Notification) { end(true) }
    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        switch selector {
        case #selector(NSResponder.cancelOperation(_:)): end(false, toList: true)
        case #selector(NSResponder.insertNewline(_:)),
            #selector(NSResponder.insertNewlineIgnoringFieldEditor(_:)),
            #selector(NSResponder.insertTab(_:)), #selector(NSResponder.insertBacktab(_:)):
            end(true, toList: true)
        default: return false
        }
        return true
    }
}

extension PaneController {
    /// The row Rename acts on: the focused item's, or with none focused the
    /// one item selected or marked (the gate's rule).
    private var nameRow: Int? {
        if item(at: focusedRow) != nil { return focusedRow }
        return (0..<displayCount).first { row in
            item(at: row).map { table.selectedRowIndexes.contains(row) || markedItems.contains($0.id) }
                ?? false
        }
    }
    /// The label showing a row's name, scrolled into view.
    private func nameLabel(_ row: Int) -> NSTextField? {
        guard listMode.table else {
            icons.reveal(row)
            icons.layoutSubtreeIfNeeded()
            return icons.item(at: IndexPath(item: row, section: 0))?.textField
        }
        guard let column = table.tableColumns.firstIndex(where: { $0.identifier.rawValue == "name" })
        else { return nil }
        table.scrollRowToVisible(row)
        let cell = table.view(atColumn: column, row: row, makeIfNecessary: true) as? NSTableCellView
        cell?.superview?.layoutSubtreeIfNeeded()
        return cell?.textField
    }
    /// Edits the name of Rename's item in the list.
    func editName(_ name: String, ended: @escaping @MainActor (String) -> Void) {
        dropNameClick()
        nameEdit?.end(false)
        guard let row = nameRow, let label = nameLabel(row) else { return }
        nameEdit = NameEdit(name, over: label, in: self, ended: ended)
    }
    /// A click on the name of the one item selected, focused in a list that
    /// already had the keyboard, edits the name once it is no double click, as
    /// upstream's list does. Any other press, key or listing drops it.
    func nameClicked(_ row: Int, at point: NSPoint) {
        guard row == focusedRow, item(at: row) != nil, table.selectedRowIndexes == [row],
            let label = nameLabel(row)
        else { return }
        // In Details the text itself, not the rest of its cell.
        var text = label.bounds
        if listMode.table { text.size.width = min(text.width, label.attributedStringValue.size().width + 4) }
        guard text.contains(label.convert(point, from: nil)) else { return }
        nameTimer?.invalidate()
        // In every mode, to pass where a menu or a box is open by then.
        let timer = Timer(timeInterval: NSEvent.doubleClickInterval, repeats: false) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self, RunLoop.main.currentMode == .default, NSApp.keyWindow === self.fileView.window
                else { return }
                self.renameClicked?()
            }
        }
        RunLoop.main.add(timer, forMode: .common)
        nameTimer = timer
    }
    func dropNameClick() {
        nameTimer?.invalidate()
        nameTimer = nil
    }
}

extension BrowserController {
    /// Rename, Create Folder and Create File as the core plans them
    /// (zpf_command_plan, upstream's RenameFile, CreateFolder and CreateFile):
    /// Rename's name edited in the list, the Creates' in the box in the plan's
    /// words, then the change.
    @objc func mutateName(_ sender: NSMenuItem) {
        guard let operation = NameMutation(rawValue: Int64(sender.tag)) else { return }
        mutateName(operation, in: active)
    }
    /// clicked: a click on the name, which a refusal ignores, as upstream's.
    func mutateName(_ operation: NameMutation, in pane: PaneController, clicked: Bool = false) {
        let mutation = pane.archiveMutation
        do {
            let plan = try commandPlan(operation.symbol, in: pane)
            guard operation == .rename, plan.step.kind == ZPF_PLAN_DIALOG else {
                if !clicked { runName(operation, plan, mutation) }
                return
            }
            pane.editName(plan.name) { [weak self] name in
                self?.runName(operation, plan, mutation, typed: name)
            }
        } catch { nameFailure(operation, error) }
    }
    private func nameFailure(_ operation: NameMutation, _ error: Error) {
        NameFailureAlert.show(
            MutatePath.failure(
                operation: operation.rawValue, name: "", result: ZPFM_ERR_INTERNAL, error: 0
            ).0,
            errorText(error))
    }
    /// The plan to its end, typed the name edited in the list: the change (on
    /// disk below the pane's folder; in an archive on its retained view, its
    /// window listing a failure), and the pane listed again with the item the
    /// plan focuses.
    private func runName(
        _ operation: NameMutation, _ plan: CommandPlan, _ mutation: ArchiveMutationIdentity?,
        typed: String? = nil
    ) {
        do {
            try follow(plan) { plan in
                switch plan.step.kind {
                case ZPF_PLAN_QUESTION:
                    NameFailureAlert.show(plan.title, plan.text)
                    return (ZPF_PLAN_OK, nil)
                case ZPF_PLAN_DIALOG:
                    guard
                        let value = typed
                            ?? NameMutationController(
                                title: plan.title, caption: plan.text, value: plan.name
                            )
                            .run()
                    else { return (ZPF_PLAN_CANCEL, nil) }
                    // A name the core cannot take is said once, and nothing runs.
                    guard isEngineText(value) else {
                        NameFailureAlert.show(
                            operation: operation.rawValue, name: "", result: ZPFM_ERR_TEXT_NUL, error: 0)
                        return (ZPF_PLAN_CANCEL, nil)
                    }
                    return (ZPF_PLAN_OK, value)
                case _ where plan.step.what == ZPF_NAME_PLAN_ARCHIVE:
                    guard let mutation else { throw EngineError(code: ZPFM_ERR_CHANGED) }
                    let edit: ArchiveEdit =
                        plan.step.flags == ZPFM_MUTATE_RENAME
                        ? .rename(name: plan.name, value: plan.text) : .createFolder(value: plan.name)
                    let controller = try ArchiveEditController(
                        request: ArchiveEditRequest(identity: mutation, edit))
                    controller.run()
                    return (controller.result ?? ZPFM_ERR_INTERNAL, nil)
                default:
                    return (NameMutation.run(plan), nil)
                }
            }
        } catch { nameFailure(operation, error) }
    }
}
