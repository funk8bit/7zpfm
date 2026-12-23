import AppKit
import CZpfm
import Zpfm

/// Immutable popup source. Row indices never survive a nested modal dialog.
/// The items are taken as they are when an entry is chosen, as upstream's
/// context menu hands them to 7zG and as Qt's menu takes them: a 7-Zip entry
/// chosen after the pane moved, its selection changed or its archive was
/// replaced since the popup is refused, as the core decides it for every
/// frontend (zpf_context_source_check). A source that cannot be captured (the
/// operated items or the core's record unread, out of memory included) is
/// thrown with its reason: nothing runs without one, and a menu's 7-Zip
/// entries say why (insertSevenZip).
@MainActor final class NativeContextSource {
    weak var pane: PaneController?
    let path: String, names: [String]
    let identity: ArchiveReadIdentity?
    /// The core's record of the folder and its operated items; none while
    /// the pane shows no folder.
    let source: ContextSource?
    init(_ pane: PaneController) throws {
        self.pane = pane
        path = pane.path
        let selected = try pane.folder?.selection(ZPFM_SEL_OPERATED) ?? []
        names = try pane.operatedRows(selected).map(\.name)
        // An archive's identity, none on disk or in Volumes: a provider or an
        // identity that cannot be read is no "not an archive", which would
        // leave validateArchive nothing to check; an archive changed since
        // it was opened has none, as before (validate refuses it). Out of
        // memory in the provider read, which is small, ends 7zpfm at the
        // fatal exit (outOfMemoryExit); in the identity, which an archive's
        // names size, it is thrown.
        let provider = try pane.folder.map { folder in
            try exitingOnOutOfMemory { try folder.property(ZPFM_FOLDER_PROP_PROVIDER) }
        }
        let archive = provider.map {
            [Property.signed(ZPFM_PROVIDER_ARCHIVE_ROOT), .signed(ZPFM_PROVIDER_ARCHIVE_INSIDE)].contains($0)
        }
        identity = try archive == true ? pane.folder?.unchangedArchiveIdentity() : nil
        source = try pane.folder?.contextSource()
    }
    /// The refusal of an entry chosen too late, in the core's words.
    static var stale: SettingsFailure {
        SettingsFailure(message: coreText { zpf_context_source_text($0, $1, $2, $3) })
    }
    func validate() throws {
        guard let pane, let source, !pane.navigating else { throw Self.stale }
        let result = source.check(pane.folder)
        if result == ZPFM_ERR_CHANGED { throw Self.stale }
        if result != ZPFM_OK { throw SettingsFailure(message: resultText(result)) }
    }
}

extension NativeContextSource {
    /// What Add to Archive checks once its dialog is past: an archive source
    /// still the one listed. The items are added as they are when it runs,
    /// as upstream's and Qt's Add take them. A check that fails is thrown.
    func validateArchive() throws {
        guard try identity?.isCurrent != false else {
            throw SettingsFailure(message: L("Archive source changed. Select it again."))
        }
    }
}

/// A context menu's entry: a 7-Zip entry with what it is for, or one of the
/// File menu's commands (original), which runs on the pane as it is and has
/// no source.
@MainActor final class NativeContextCommand {
    let source: NativeContextSource?, command: String
    let original: NSMenuItem?
    init(_ source: NativeContextSource?, _ command: String, original: NSMenuItem? = nil) {
        self.source = source
        self.command = command
        self.original = original
    }
}

extension PaneController {
    func contextMenu(row: Int? = nil) -> NSMenu? {
        activate?()
        if let row, (0..<displayCount).contains(row), !table.selectedRowIndexes.contains(row) {
            selectRow(row)
        }
        return makeContextMenu?()
    }
    /// The context menu from the keyboard (the core's table's ZPF_CONTEXT_MENU
    /// keys), at the focused row.
    func contextKey(_ event: NSEvent) -> Bool {
        guard let menu = contextMenu() else { return false }
        let source: NSView = listMode.table ? table : icons
        let point =
            listMode.table && focusedRow >= 0
            ? NSPoint(x: table.visibleRect.minX + 30, y: table.rect(ofRow: focusedRow).midY)
            : NSPoint(x: source.visibleRect.minX + 30, y: source.visibleRect.minY + 30)
        guard let window = source.window else { return false }
        // Convert explicitly to screen coordinates: table/collection views are
        // flipped, while the screen popup anchor is unambiguous.
        let screen = window.convertPoint(toScreen: source.convert(point, to: nil))
        menu.popUp(positioning: nil, at: screen, in: nil)
        return true
    }
}

extension BrowserController {
    /// Shift held as a menu opens: upstream's extended verbs. Tests give
    /// their own.
    static var shiftHeld: () -> Bool = { NSEvent.modifierFlags.contains(.shift) }
    /// The 7-Zip entries as the 7-Zip page sets them (upstream's
    /// QueryContextMenu, composed by the core), inserted in menu from index:
    /// in a "7-Zip" submenu when Cascaded, else after a separator in menu
    /// itself; CRC SHA after the submenu unless the page asks for it inside.
    /// Returns how many items it inserted: none when nothing applies, as
    /// upstream's; a disabled "7-Zip" submenu saying why when what the
    /// entries are for could not be captured or the entries could not be
    /// composed, out of memory included.
    @discardableResult func insertSevenZip(into menu: NSMenu, at index: Int, extended: Bool) -> Int {
        let page = ContextMenuPage.load()
        var at = index
        func place(_ item: NSMenuItem) {
            menu.insertItem(item, at: at)
            at += 1
        }
        let seven = NSMenu(title: "7-Zip")
        seven.autoenablesItems = false
        let root = NSMenuItem(title: "7-Zip", action: nil, keyEquivalent: "")
        root.submenu = seven
        // Icons in context menu: 7zpfm's icon on each entry and on the
        // "7-Zip" submenu.
        var icon: NSImage?
        if page.icons, let image = NSApp.applicationIconImage?.copy() as? NSImage {
            image.size = NSSize(width: 16, height: 16)
            icon = image
        }
        // Entries that could not be prepared: the disabled submenu says why,
        // and nothing can run.
        func unprepared(_ why: String) -> Int {
            root.image = icon
            root.isEnabled = false
            root.toolTip = why
            place(root)
            return at - index
        }
        let source: NativeContextSource
        do { source = try NativeContextSource(active) } catch { return unprepared(errorText(error)) }
        // Upstream's submenu, as the core composes it for every frontend: an
        // entry is shown only where it applies and the 7-Zip page asks for it.
        let composed: (entries: [SevenZipEntry], result: Int64) =
            active.navigating || active.folder == nil
            ? ([], ZPFM_OK) : active.folder!.sevenZipMenu(page, extended: extended)
        if composed.entries.isEmpty && composed.result == ZPFM_OK { return 0 }
        if composed.result != ZPFM_OK { return unprepared(resultText(composed.result)) }
        if page.cascaded {
            root.image = icon
            place(root)
        } else {
            place(.separator())
        }
        func put(_ item: NSMenuItem, outside: Bool) {
            item.image = icon
            if page.cascaded && !outside { seven.addItem(item) } else { place(item) }
        }
        var submenu: NSMenu?
        // The selection's Add input, read once for every Add entry, as the
        // toolbar reads it.
        let addInput = active.compressionInput()
        for entry in composed.entries {
            if entry.level == 0
                && (entry.command == ZPF_SEVENZIP_CRC
                    || (entry.command == ZPF_SEVENZIP_OPEN_AS && entry.argument.isEmpty))
            {
                let child = NSMenu(title: entry.label)
                child.autoenablesItems = false
                let item = NSMenuItem(title: entry.label, action: nil, keyEquivalent: "")
                item.submenu = child
                put(item, outside: entry.outside)
                submenu = child
                continue
            }
            if entry.level > 0 && submenu == nil { continue }
            if entry.command == ZPF_SEVENZIP_SEPARATOR {
                if entry.level > 0 { submenu?.addItem(.separator()) }
                continue
            }
            let command: String
            switch entry.command {
            case ZPF_SEVENZIP_OPEN: command = "open"
            case ZPF_SEVENZIP_OPEN_AS: command = "open_" + entry.argument
            case ZPF_SEVENZIP_EXTRACT: command = "extract"
            case ZPF_SEVENZIP_EXTRACT_HERE: command = "here"
            case ZPF_SEVENZIP_EXTRACT_TO: command = "extract_to"
            case ZPF_SEVENZIP_TEST: command = "test"
            case ZPF_SEVENZIP_ADD: command = "add"
            case ZPF_SEVENZIP_EMAIL: command = "email"
            case ZPF_SEVENZIP_ADD_TO: command = "quick_" + entry.argument
            case ZPF_SEVENZIP_EMAIL_TO: command = "email_" + entry.argument
            case ZPF_SEVENZIP_HASH: command = "hash_" + entry.argument
            case ZPF_SEVENZIP_GENERATE: command = "generate"
            case ZPF_SEVENZIP_CHECKSUM_TEST: command = "checksum_test"
            default: continue
            }
            let item = NSMenuItem(title: entry.label, action: #selector(invokeContext(_:)), keyEquivalent: "")
            item.target = self
            item.representedObject = NativeContextCommand(source, command)
            item.isEnabled = true
            // An Add this frontend cannot take says why.
            if ["add", "email"].contains(command) || command.hasPrefix("quick_")
                || command.hasPrefix("email_"),
                case .failure(let error)? = addInput
            {
                item.isEnabled = false
                item.toolTip = "\(error)"
            }
            if entry.level > 0 {
                item.image = icon
                submenu?.addItem(item)
            } else {
                put(item, outside: entry.outside)
            }
        }
        return at - index
    }
    /// The pane's context menu as the core lays it out for every frontend
    /// (zpf_context_layout_row): the 7-Zip entries, the File menu's commands
    /// without Exit (with the macOS File menu's own after theirs), and in
    /// Tree view Expand All and Collapse All.
    func makePaneContextMenu() -> NSMenu {
        let menu = NSMenu()
        menu.autoenablesItems = false
        func copied(_ old: NSMenuItem) -> NSMenuItem {
            if old.isSeparatorItem { return .separator() }
            let item = NSMenuItem(title: old.title, action: nil, keyEquivalent: "")
            if let sub = old.submenu {
                let copy = NSMenu(title: sub.title)
                copy.autoenablesItems = false
                sub.items.forEach { copy.addItem(copied($0)) }
                item.submenu = copy
            } else {
                item.action = #selector(invokeContext(_:))
                item.target = self
                item.representedObject = NativeContextCommand(nil, "file", original: old)
                item.isEnabled = validateMenuItem(old)
                item.isHidden = old.isHidden
            }
            return item
        }
        for index in 0..<max(0, zpf_context_layout_count()) {
            var row = ZpfContextRow()
            guard zpf_context_layout_row(index, &row) == ZPFM_OK, let kind = row.kind, let named = row.symbol,
                row.tree == 0 || active.treeShown
            else { continue }
            let symbol = String(cString: named)
            switch String(cString: kind) {
            case "sevenzip": insertSevenZip(into: menu, at: menu.numberOfItems, extended: Self.shiftHeld())
            case "separator": menu.addItem(.separator())
            // The File menu's one submenu, CRC.
            case "popup": fileMenuItems["CRC"].map { menu.addItem(copied($0)) }
            default:
                if row.tree != 0 {
                    let item = NSMenuItem(
                        title: Self.ownTitle(symbol),
                        action: symbol == "ZPF_TREE_EXPAND_ALL"
                            ? #selector(expandAll) : #selector(collapseAll),
                        keyEquivalent: "")
                    item.target = self
                    item.isEnabled = active.focusedTreeRow != nil
                    menu.addItem(item)
                    continue
                }
                for name in [symbol] + (Self.fileFollowing[symbol].map { [$0] } ?? []) {
                    fileMenuItems[name].map { menu.addItem(copied($0)) }
                }
            }
        }
        return menu
    }
    @objc func invokeContext(_ sender: NSMenuItem) {
        guard sender.isEnabled, let action = sender.representedObject as? NativeContextCommand else { return }
        do {
            // The File menu's commands run as their menu items do, on the pane
            // as it is, as upstream's (ExecuteFileCommand) and Qt's.
            if let old = action.original {
                guard validateMenuItem(old), let selector = old.action else { return }
                NSApp.sendAction(selector, to: self, from: old)
                return
            }
            guard let source = action.source, active === source.pane else {
                throw NativeContextSource.stale
            }
            try source.validate()
            let command = action.command
            switch command {
            case "add": addItems()
            case "extract": extract("kExtract")
            case "test": testArchives()
            case "checksum_test": testChecksums()
            case "generate": contextGenerateChecksum(source: source)
            case "here", "extract_to":
                try contextExtract(source: source, separate: command == "extract_to")
            case "open": active.openSelection(.inside)
            case "email": try contextCompress(source: source, format: nil, email: true)
            default:
                if command.hasPrefix("hash_") {
                    let item = NSMenuItem()
                    item.representedObject = String(command.dropFirst(5))
                    calculateHash(item)
                } else if command.hasPrefix("quick_") || command.hasPrefix("email_") {
                    try contextCompress(
                        source: source, format: String(command.dropFirst(6)),
                        email: command.hasPrefix("email_"))
                } else if command.hasPrefix("open_"), let name = source.names.first,
                    let pane = source.pane, pane.path == source.path
                {
                    // Open archive with a type: the item opened from the pane's
                    // folder, as Open Inside opens it.
                    let format = String(command.dropFirst(5))
                    try pane.move(
                        .child(name, folder: false, format: format, flat: pane.flatSettings),
                        shown: (source.path as NSString).appendingPathComponent(name))
                }
            }
        } catch { active.showError(errorText(error)) }
    }
    func contextExtract(source: NativeContextSource, separate: Bool) throws {
        try source.validate()
        guard let pane = source.pane, pane.canExtract else { return }
        try source.validateArchive()
        // Beside the archive; Extract to "name/" into the folder the plan names.
        try extract(separate ? "kExtractTo" : "kExtractHere", in: pane)
    }
    func contextGenerateChecksum(source: NativeContextSource) {
        do {
            let request = try active.verifyRequest(method: "SHA256")
            try source.validateArchive()
            guard let pane = source.pane else { return }
            // As upstream's "SHA-256 -> name.sha256", written at once where the
            // plan names, an existing checksum file merged without a question.
            try follow(try commandPlan("kHash_Generate_SHA256", in: pane)) { plan in
                let output = try VerifyRequest(
                    source: request.source, names: request.names, method: "Generate", output: plan.path,
                    merge: plan.step.flags & ZPF_GENERATE_PLAN_MERGE != 0, flat: request.flat)
                try VerifyController(request: output).run()
                return (ZPFM_OK, nil)
            }
        } catch { active.showError(errorText(error)) }
    }
}
