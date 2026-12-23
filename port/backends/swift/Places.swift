import AppKit
import CZpfm
import Zpfm

/// Bookmarks and history hold plain paths, as upstream's (its
/// _currentFolderPrefix): a location inside an archive is its path, reopened
/// as a typed path is. An entry an earlier build saved as an encoded
/// "zpfm:place:" route is shown as unavailable and does not open (the core
/// refuses it).
enum NativePlace {
    /// A stored place as the core captions it (zpf_places_caption): a path
    /// longer than 100 UTF-16 units keeps its first and last 50, "-" when
    /// empty; the volume list and an entry that does not open by name in the
    /// user's words. kind says which it is.
    static func caption(_ value: String, kind: inout Int64) -> String? {
        var named = ZPF_PLACE_PATH
        let read = try? withEngineText(value) { value in
            coreTextResult { zpf_places_caption(value, &named, $0, $1, $2, $3) }
        }
        kind = named
        guard let read, read.result == ZPFM_OK, !read.text.isEmpty else { return nil }
        return read.text
    }
    /// A stored place in the user's words: a path as it is (the history
    /// lists it whole), the volume list and an entry that does not open by
    /// name as the core words them.
    static func label(_ value: String) -> String {
        var kind = ZPF_PLACE_PATH
        let text = caption(value, kind: &kind)
        return kind == ZPF_PLACE_PATH ? value : text ?? value
    }
    /// The Favorites menu's caption (zpf_places_caption).
    static func caption(_ value: String) -> String {
        var kind = ZPF_PLACE_PATH
        return caption(value, kind: &kind) ?? label(value)
    }
}

@MainActor extension PaneController {
    /// Every listing is a visit, as upstream's LoadFullPathAndShow, except
    /// Auto Refresh's (RefreshListCtrl with CalledFromTimer) and a hidden
    /// pane's; the route decides (zpf_route_visit).
    func recordPlaceVisit(_ event: Int64) -> String? {
        guard Engine.placesAvailable, let route else { return nil }
        do { try route.visit(event, in: engine) } catch {
            return frontendText(ZPF_FRONTEND_TEXT_SAVE_FOLDER_HISTORY, errorText(error))
        }
        return nil
    }
    /// The pane hidden (2 Panels, or hidden before its first listing at
    /// start) or shown again: upstream creates a panel, and lists it, when 2
    /// Panels first shows it.
    func setShown(_ shown: Bool) {
        guard recordPlaces else { return }
        if let error = recordPlaceVisit(shown ? ZPF_ROUTE_VISIT_SHOWN : ZPF_ROUTE_VISIT_HIDDEN) {
            showError(error)
        }
    }
    func openPlace(_ value: String) {
        do {
            try navigateChecked(value.isEmpty ? "zpfm:volumes" : value, reach: ZPF_NAVIGATION_NEAREST)
        } catch {
            // Cancel in the listing's window says nothing.
            if !NativeOpenFailure.cancelled(error) {
                showError(frontendText(ZPF_FRONTEND_TEXT_OPEN_SAVED, errorText(error)))
            }
        }
    }
}

@MainActor extension BrowserController {
    /// A bookmark's key: Option (upstream's Alt) or the right-hand Control
    /// key (its Right Ctrl) with a digit opens it, with Shift sets it.
    func performPlacesKey(_ base: String, modifiers: NSEvent.ModifierFlags, rightControl: Bool = false)
        -> Bool
    {
        let option = modifiers == .option || modifiers == [.option, .shift]
        let control = rightControl && (modifiers == .control || modifiers == [.control, .shift])
        guard option || control else { return false }
        guard base.count == 1, let slot = Int(base), (0..<10).contains(slot) else { return false }
        // NSMenu can ignore Shift while matching; distinguish open/set explicitly.
        guard placesReady else { return false }
        let item = NSMenuItem()
        item.tag = slot
        if modifiers.contains(.shift) { setFavorite(item) } else { openFavorite(item) }
        return true
    }
    var placesReady: Bool {
        Engine.placesAvailable && active.folder != nil && !active.navigating && NSApp.modalWindow == nil
    }
    /// The Favorites menu as upstream's: its layout's title and "Add folder
    /// to Favorites as" submenu (zpf_menu_layout_row), then the core's rows
    /// for each bookmark (zpf_places_menu_row): the submenu's setter and,
    /// after the separator, the opener, each with its key.
    func makeFavoritesMenu() -> NSMenu {
        let menu = NSMenu(title: Self.layoutTitle("IDM_FAVORITES")),
            setters = NSMenu(title: Self.layoutTitle("IDM_ADD_TO_FAVORITES"))
        let root = NSMenuItem(title: setters.title, action: nil, keyEquivalent: "")
        root.submenu = setters
        menu.addItem(root)
        menu.addItem(.separator())
        func row(_ kind: Int64, _ slot: Int, action: Selector, identifier: String) -> NSMenuItem {
            // An opener is "-" until the menu shows the bookmark (validatePlaceItem).
            var key: UnsafePointer<CChar>?
            let title =
                (try? withEngineText("") { empty in
                    coreText {
                        zpf_places_menu_row(
                            kind, Int64(slot), kind == ZPF_PLACES_MENU_SET ? nil : empty, &key, $0, $1, $2, $3
                        )
                    }
                }) ?? ""
            let shortcut = key.flatMap { NativeKeys.parse(String(cString: $0)) }
            let item = NSMenuItem(title: title, action: action, keyEquivalent: shortcut?.name ?? "")
            item.keyEquivalentModifierMask = shortcut?.modifiers ?? []
            item.target = self
            item.tag = slot
            item.identifier = .init(identifier + String(slot))
            return item
        }
        for slot in 0..<Int(ZPFM_BOOKMARK_COUNT) {
            setters.addItem(
                row(ZPF_PLACES_MENU_SET, slot, action: #selector(setFavorite(_:)), identifier: "bookmarkSet"))
            menu.addItem(
                row(
                    ZPF_PLACES_MENU_OPEN, slot, action: #selector(openFavorite(_:)),
                    identifier: "bookmarkOpen"))
        }
        return menu
    }
    func validatePlaceItem(_ item: NSMenuItem) -> Bool {
        do {
            guard placesReady else { return false }
            let values = try active.engine.places(ZPFM_PLACES_BOOKMARKS)
            guard values.count == 10, values.indices.contains(item.tag) else { return false }
            if item.action == #selector(openFavorite(_:)) {
                item.title = NativePlace.caption(values[item.tag])
                item.toolTip = NativePlace.label(values[item.tag])
            }
            // Set saves the pane's path whatever its state, from the menu as
            // from its keys, as upstream's SetBookmark (PanelFolderChange.cpp).
            return true
        } catch {
            item.toolTip = frontendText(ZPF_FRONTEND_TEXT_FAVOURITES, errorText(error))
            return false
        }
    }
    @objc func setFavorite(_ sender: NSMenuItem) {
        guard placesReady else { return }
        do { try active.engine.savePlace(active.path, slot: sender.tag) } catch {
            active.showError(
                frontendText(ZPF_FRONTEND_TEXT_SAVE_BOOKMARK, String(sender.tag), errorText(error)))
        }
    }
    @objc func openFavorite(_ sender: NSMenuItem) {
        guard placesReady else { return }
        do {
            let values = try active.engine.places(ZPFM_PLACES_BOOKMARKS)
            guard values.indices.contains(sender.tag) else { return }
            active.openPlace(values[sender.tag])
        } catch { active.showError(L("Could not read favourites: %1", errorText(error))) }
    }
    @objc func showFoldersHistory() {
        guard placesReady else { return }
        let pane = active
        do {
            let picker = try FoldersHistoryController(
                engine: pane.engine, singleClick: pane.table.singleClick)
            if let value = picker.run() { pane.openPlace(value) }
        } catch { pane.showError(frontendText(ZPF_FRONTEND_TEXT_READ_FOLDER_HISTORY, errorText(error))) }
    }
}

@MainActor final class FoldersHistoryTable: NSTableView {
    weak var owner: FoldersHistoryController?
    /// The Single-click option (FM/SingleClick): one click opens the entry,
    /// as upstream's LVS_EX_ONECLICKACTIVATE and as a pane opens its row; with
    /// Option it shows the entry (upstream's OnEnter).
    var singleClick = false
    var hover: HoverSelect?
    override func mouseDown(with event: NSEvent) {
        hover?.pressed(event)
        let clicked = row(at: convert(event.locationInWindow, from: nil))
        if event.clickCount == 2, clicked >= 0 {
            window?.makeFirstResponder(self)
            selectRowIndexes(IndexSet(integer: clicked), byExtendingSelection: false)
            // As upstream's OnEnter: with Option held the entry is shown.
            if event.modifierFlags.contains(.option) { owner?.showDetails() } else { owner?.accept() }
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
        if flags == .option { owner?.showDetails() } else { owner?.accept() }
    }
    override func keyDown(with event: NSEvent) {
        let key = event.charactersIgnoringModifiers ?? ""
        let flags = event.modifierFlags.intersection([.option, .command, .control, .shift])
        if key == "\u{7f}" || key == String(UnicodeScalar(NSDeleteFunctionKey)!) {
            owner?.deleteRows()
            return
        }
        if flags == .command && key == "c" {
            owner?.copyRows()
            return
        }
        if key == "\r" || key == "\u{3}" {
            if flags == .option { owner?.showDetails() } else if flags.isEmpty { owner?.accept() }
            return
        }
        super.keyDown(with: event)
    }
    @objc func copy(_ sender: Any?) { owner?.copyRows() }
}

@MainActor final class FoldersHistoryWindow: NSWindow {
    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        let flags = event.modifierFlags.intersection([.option, .command, .control, .shift])
        if flags == .option, ["\r", "\u{3}"].contains(event.charactersIgnoringModifiers ?? ""),
            let table = firstResponder as? FoldersHistoryTable
        {
            table.owner?.showDetails()
            return true
        }
        return super.performKeyEquivalent(with: event)
    }
}

@MainActor final class FoldersHistoryController: NSWindowController, NSTableViewDataSource, NSWindowDelegate {
    let engine: Engine
    var values: [String]
    private var changed = false
    private(set) var result: String?
    let table = FoldersHistoryTable()
    /// The general pasteboard; tests give one of their own.
    var pasteboard = NSPasteboard.general
    let errorLabel = NSTextField(wrappingLabelWithString: "")
    let ok = NSButton(title: L("OK"), target: nil, action: nil)
    let cancel = NSButton(title: L("Cancel"), target: nil, action: nil)
    init(engine: Engine, singleClick: Bool = false) throws {
        self.engine = engine
        values = try engine.places(ZPFM_PLACES_HISTORY)
        let window = FoldersHistoryWindow(
            contentRect: NSRect(x: 0, y: 0, width: 640, height: 420),
            styleMask: [.titled, .closable, .resizable], backing: .buffered, defer: false)
        super.init(window: window)
        nativeSetWindowTitle(window, L("Folders History"))
        window.isReleasedWhenClosed = false
        window.delegate = self
        window.minSize = NSSize(width: 440, height: 260)
        table.owner = self
        table.singleClick = singleClick
        if singleClick { table.hover = HoverSelect(rows: table) }
        table.dataSource = self
        table.headerView = nil
        table.allowsMultipleSelection = true
        table.setAccessibilityLabel(L("Folders History"))
        let column = NSTableColumn(identifier: .init("path"))
        column.width = 1600
        table.addTableColumn(column)
        table.target = self
        table.doubleAction = #selector(accept)
        let scroll = NSScrollView()
        scroll.documentView = table
        scroll.hasVerticalScroller = true
        scroll.hasHorizontalScroller = true
        // Upstream's ListViewDialog: OK and Cancel; Delete, Copy and the entry's
        // details are keys on the list (Delete, Command+C, Option+Return).
        ok.target = self
        ok.action = #selector(accept)
        ok.keyEquivalent = "\r"
        cancel.target = self
        cancel.action = #selector(reject)
        cancel.keyEquivalent = "\u{1b}"
        let buttons = NSStackView(views: [NSView(), cancel, ok])
        buttons.spacing = 8
        errorLabel.textColor = .systemRed
        let content = window.contentView!
        for v in [scroll, errorLabel, buttons] {
            v.translatesAutoresizingMaskIntoConstraints = false
            content.addSubview(v)
        }
        NSLayoutConstraint.activate([
            scroll.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 12),
            scroll.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -12),
            scroll.topAnchor.constraint(equalTo: content.topAnchor, constant: 12),
            scroll.bottomAnchor.constraint(equalTo: errorLabel.topAnchor, constant: -8),
            errorLabel.leadingAnchor.constraint(equalTo: scroll.leadingAnchor),
            errorLabel.trailingAnchor.constraint(equalTo: scroll.trailingAnchor),
            errorLabel.bottomAnchor.constraint(equalTo: buttons.topAnchor, constant: -8),
            buttons.leadingAnchor.constraint(equalTo: scroll.leadingAnchor),
            buttons.trailingAnchor.constraint(equalTo: scroll.trailingAnchor),
            buttons.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -12)
        ])
        table.reloadData()
        if !values.isEmpty { table.selectRowIndexes(IndexSet(integer: 0), byExtendingSelection: false) }
        window.initialFirstResponder = table
    }
    required init?(coder: NSCoder) { fatalError("Use init(engine:)") }
    func numberOfRows(in tableView: NSTableView) -> Int { values.count }
    func tableView(_ tableView: NSTableView, objectValueFor tableColumn: NSTableColumn?, row: Int) -> Any? {
        NativePlace.label(values[row])
    }
    @objc func deleteRows() {
        let selected = table.selectedRowIndexes, row = table.selectedRow
        for index in selected.reversed() { values.remove(at: index) }
        changed = changed || !selected.isEmpty
        table.reloadData()
        if !values.isEmpty {
            table.selectRowIndexes(
                IndexSet(integer: max(0, min(row, values.count - 1))), byExtendingSelection: false)
        }
    }
    @objc func copyRows() {
        // What each row shows, as upstream's CopyToClipboard (ListViewDialog.cpp);
        // a pasteboard that refuses it is said.
        let text = table.selectedRowIndexes.map { NativePlace.label(values[$0]) + "\n" }.joined()
        if let failure = pasteboardCopy(text, to: pasteboard) { errorLabel.stringValue = failure }
    }
    @objc func showDetails() {
        guard table.selectedRowIndexes.count == 1 else { return }
        // Upstream's EditDialog, untitled for a one-column list.
        let alert = NSAlert()
        alert.messageText = ""
        let scroll = NSScrollView(frame: NSRect(x: 0, y: 0, width: 500, height: 220))
        let text = NSTextView(frame: scroll.bounds)
        text.isEditable = false
        // A long entry scrolls sideways, unwrapped, as upstream's IDE_EDIT
        // (WS_HSCROLL).
        let unbounded = CGFloat.greatestFiniteMagnitude
        text.isHorizontallyResizable = true
        text.autoresizingMask = [.width, .height]
        text.maxSize = NSSize(width: unbounded, height: unbounded)
        text.textContainer?.widthTracksTextView = false
        text.textContainer?.containerSize = NSSize(width: unbounded, height: unbounded)
        text.string = NativePlace.label(values[table.selectedRow])
        scroll.documentView = text
        scroll.hasVerticalScroller = true
        scroll.hasHorizontalScroller = true
        alert.accessoryView = scroll
        // Upstream's EditDialog: read-only, with only a Close button.
        alert.addButton(withTitle: L("Close"))
        alert.runModalDeclining()
    }
    /// OK changes the history kept, which Exit saves, as upstream's; one that
    /// cannot be kept (out of memory) is said and the window stays.
    @objc func accept() {
        do {
            if changed { try engine.replaceHistory(values) }
            result = values.indices.contains(table.selectedRow) ? values[table.selectedRow] : nil
            NSApp.stopModal(withCode: .OK)
        } catch { errorLabel.stringValue = errorText(error) }
    }
    @objc func reject() {
        result = nil
        NSApp.stopModal(withCode: .cancel)
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        reject()
        return false
    }
    func run() -> String? {
        window?.center()
        window?.makeKeyAndOrderFront(nil)
        window?.makeFirstResponder(table)
        let response = NSApp.runModal(for: window!)
        window?.orderOut(nil)
        return response == .OK ? result : nil
    }
}
