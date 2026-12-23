import AppKit
import CZpfm
import UniformTypeIdentifiers
import Zpfm

/// Archive/virtual names are type hints only, never paths for a filesystem lookup.
enum PaneIconRequest: Equatable {
    case generic(folder: Bool)
    case file(String)
    case type(name: String, folder: Bool)

    @MainActor var image: NSImage? {
        switch self {
        case let .generic(folder):
            if #available(macOS 11.0, *) {
                return NSImage(
                    systemSymbolName: folder ? "folder" : "doc",
                    accessibilityDescription: folder ? L("Folder") : L("File"))
            }
            return NSImage(named: folder ? NSImage.folderName : NSImage.multipleDocumentsName)
        case let .file(path):
            return NSWorkspace.shared.icon(forFile: path)
        case let .type(name, folder):
            let ext = (name as NSString).pathExtension
            if #available(macOS 11.0, *) {
                let type: UTType = folder ? .folder : (UTType(filenameExtension: ext) ?? .data)
                return NSWorkspace.shared.icon(for: type)
            }
            return NSWorkspace.shared.icon(
                forFileType: folder ? NSFileTypeForHFSTypeCode(OSType(kGenericFolderIcon)) : ext)
        }
    }
}

@MainActor final class NativeColumnHeader: NSTableHeaderView {
    var makeMenu: (() -> NSMenu)?
    override func menu(for event: NSEvent) -> NSMenu? { makeMenu?() }
}

/// Keeps the column headings over their columns: from right to left AppKit
/// leaves the header behind when the vertical scroller comes or goes.
@MainActor final class PaneScrollView: NSScrollView {
    override func tile() {
        super.tile()
        alignHeader()
    }
    override func reflectScrolledClipView(_ clip: NSClipView) {
        super.reflectScrolledClipView(clip)
        alignHeader()
    }
    private func alignHeader() {
        guard let header = (documentView as? NSTableView)?.headerView?.superview as? NSClipView,
            header.bounds.minX != contentView.bounds.minX
        else { return }
        header.scroll(to: NSPoint(x: contentView.bounds.minX, y: header.bounds.minY))
    }
}

/// The path box's field editor takes no drop: files dropped on the box go to
/// its pane's folder, as upstream's path box belongs to its panel (the
/// window's delegate hands it to the boxes).
@MainActor final class NativePathFieldEditor: NSTextView {
    static let client = NSUserInterfaceItemIdentifier("zpfPanePath")
    override func updateDragTypeRegistration() { unregisterDraggedTypes() }
}

/// A view that takes files dropped on it outside the views that take them
/// themselves: a pane's path box and status line (a drop on the pane's
/// folder), and the window outside the panes, as upstream's drop target.
@MainActor final class NativeDropView: NSView {
    var operation: ((NSDraggingInfo) -> NSDragOperation)?
    var perform: ((NSDraggingInfo) -> Bool)?
    override func draggingEntered(_ sender: NSDraggingInfo) -> NSDragOperation { draggingUpdated(sender) }
    override func draggingUpdated(_ sender: NSDraggingInfo) -> NSDragOperation { operation?(sender) ?? [] }
    override func prepareForDragOperation(_ sender: NSDraggingInfo) -> Bool {
        !draggingUpdated(sender).isEmpty
    }
    override func performDragOperation(_ sender: NSDraggingInfo) -> Bool { perform?(sender) ?? false }
}

/// AppKit's automatic function-key matching can ignore Shift. Route the two
/// transfer keys explicitly so F5 and Shift+F5 remain distinct in either order.
@MainActor final class BrowserMenu: NSMenu {
    // NSMenu's event entry point lacks UI-actor annotation in the SDK. AppKit
    // invokes it on the main thread; enforce that before reading this weak link.
    nonisolated(unsafe) weak var browser: BrowserController?
    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        precondition(Thread.isMainThread)
        // In a path box the keys are its own, as upstream's box takes every key
        // but the window's (Help, Folders History, F9, Option+F1, Option+F2 and
        // the Command keys): no other command runs from it.
        let typedKey = event.charactersIgnoringModifiers ?? "", flags = event.modifierFlags
        if event.type == .keyDown, let browser,
            let typed = MainActor.assumeIsolated({ browser.pathBoxKeeps(typedKey, flags) })
        {
            return !typed
        }
        let key = event.charactersIgnoringModifiers ?? ""
        let placeKey =
            key.count == 1 && Int(key) != nil ? key : (event.characters(byApplyingModifiers: []) ?? "")
        let placeModifiers = event.modifierFlags.intersection([.option, .shift, .command, .control])
        // The right-hand Control key (the device-dependent flag), which
        // upstream takes as Alt for a bookmark's digit.
        let rightControl = event.modifierFlags.rawValue & 0x2000 != 0
        // A keypad digit with Option, Control or Command is no bookmark's key
        // and no view mode's: upstream's are the top row's virtual keys '0' to
        // '9'. The menus' own matching would take it as one.
        if event.type == .keyDown, event.modifierFlags.contains(.numericPad), key.count == 1, Int(key) != nil,
            !event.modifierFlags.intersection([.option, .control, .command]).isEmpty
        {
            return false
        }
        if event.type == .keyDown, let placesBrowser = browser,
            MainActor.assumeIsolated({
                placesBrowser.performPlacesKey(
                    placeKey, modifiers: placeModifiers, rightControl: rightControl)
            })
        {
            return true
        }
        let modifiers = event.modifierFlags.intersection([.shift, .control, .option, .command])
        // The press's row of the core's table (NativeKeys).
        let pressed = event.type == .keyDown ? NativeKeys.keys(event) : []
        let row = MainActor.assumeIsolated { NativeKeys.row(pressed) }
        let symbol = row?.symbol ?? ""
        // Option+F1 and Option+F2 (upstream's Alt+F1, Alt+F2), from the list
        // and the path box alike: a pane's path box.
        if symbol == "ZPF_PATH_LEFT" || symbol == "ZPF_PATH_RIGHT" {
            guard let browser else { return false }
            return MainActor.assumeIsolated {
                guard NSApp.modalWindow == nil else { return false }
                browser.focusPath(symbol == "ZPF_PATH_LEFT" ? 0 : 1)
                return true
            }
        }
        // Shift with numpad + and - is Select All and Deselect All, as
        // upstream's Shift+Grey + and - (PanelKey.cpp), never Select... and
        // Deselect..., which the menus' matching would take it for.
        if let row, row.key.name.hasPrefix("Grey"), symbol == "IDM_SELECT_ALL" || symbol == "IDM_DESELECT_ALL"
        {
            guard let browser else { return false }
            return MainActor.assumeIsolated {
                // As the menu items are offered (validateMenuItem).
                let item = NSMenuItem(
                    title: "",
                    action: symbol == "IDM_SELECT_ALL"
                        ? #selector(BrowserController.selectAllItems)
                        : #selector(BrowserController.deselectAllItems),
                    keyEquivalent: "")
                guard NSApp.modalWindow == nil, browser.validateMenuItem(item) else { return false }
                if symbol == "IDM_SELECT_ALL" { browser.selectAllItems() } else { browser.deselectAllItems() }
                return true
            }
        }
        // Shift+F4 is Create File, as upstream's list takes it (PanelKey.cpp):
        // the key no menu item takes, never F4's Edit.
        if let row, symbol == "IDM_CREATE_FILE", row.flags & ZPF_KEY_ROW_MAC_MENU == 0 {
            guard let browser else { return false }
            return MainActor.assumeIsolated {
                guard NSApp.modalWindow == nil, let item = browser.fileMenuItems["IDM_CREATE_FILE"] else {
                    return false
                }
                guard browser.validateMenuItem(item) else {
                    return browser.active.refusedByKey("IDM_CREATE_FILE")
                }
                browser.mutateName(item)
                return true
            }
        }
        // Command+Y is View, as F3: the key no menu item takes.
        if let row, symbol == "IDM_FILE_VIEW", row.flags & ZPF_KEY_ROW_MAC_MENU == 0 {
            guard let browser else { return false }
            return MainActor.assumeIsolated {
                guard NSApp.modalWindow == nil, let item = browser.fileMenuItems["IDM_FILE_VIEW"],
                    browser.validateMenuItem(item)
                else { return false }
                browser.viewFile()
                return true
            }
        }
        // The keys of the changes upstream's keys refuse in a box
        // (CheckBeforeUpdate), on a command the core's gate refuses: why, or
        // nothing, where AppKit would pass over the disabled item.
        if event.type == .keyDown, let browser,
            MainActor.assumeIsolated({ NSApp.modalWindow == nil && browser.refusedKey(key, modifiers) })
        {
            return true
        }
        // Copy To and Move To, and to the same folder (the core's table's F5,
        // F6, Shift+F5 and Shift+F6).
        guard ["IDM_COPY_TO", "IDM_MOVE_TO", "ZPF_COPY_SAME", "ZPF_MOVE_SAME"].contains(symbol) else {
            return super.performKeyEquivalent(with: event)
        }
        precondition(Thread.isMainThread)
        guard let browser else { return false }
        let move = symbol == "IDM_MOVE_TO" || symbol == "ZPF_MOVE_SAME"
        return MainActor.assumeIsolated {
            guard NSApp.modalWindow == nil else { return false }
            // Shift+F5 and Shift+F6, as upstream's OnCopy(move, copyToSame):
            // the Copy or Move dialog with the focused item's name.
            if symbol.hasPrefix("ZPF_") {
                let active = browser.active
                guard active.offers({ try move ? active.moveSameSource() : active.copySameSource() }) else {
                    return move && active.refusedByKey("IDM_MOVE_TO")
                }
                if move { browser.moveToSame() } else { browser.copyToSame() }
                return true
            }
            guard browser.active.offers({ try browser.active.transferSource(move: move) }) else {
                return move && browser.active.refusedByKey("IDM_MOVE_TO")
            }
            browser.transferItems(move: move)
            return true
        }
    }
}

struct PaneRow {
    let id: Int64
    let name: String
    let path: String
    let isFolder: Bool
    /// The listing's cells, and where the row's start among them; none for a
    /// row no listing read.
    var cells: PaneCells? = nil
    var firstCell = 0
    /// An archive item's name as the pane shows it, when it differs from its
    /// NAME (the identity syntax escapes '%': zpf_archive_name).
    var displayName: String? = nil
    /// With a display name, the label's own name as the pane shows it, read
    /// with the listing (a name that cannot be shown fails it).
    var ownShown: String? = nil
    /// A deleted item an archive or image still lists (kpidIsDeleted): red.
    var deleted = false
    /// Listed in Flat View: its NAME holds its folder below the pane's.
    var flat = false
    /// Tree view (zpfm_tree.h): the row's depth (-1 outside Tree view) and
    /// its ZPF_TREE_* flags.
    var depth = -1
    var treeFlags: Int64 = 0
    var shown: String { displayName ?? name }
    /// The name a row's label shows, as upstream's Name column: in Flat View
    /// without its folder, which the Path Prefix column shows. The NAME is cut
    /// at its last '/', which always separates two names there (a '/' inside
    /// an archive item's own name is %2F), and that name shown.
    var label: String {
        guard flat, let slash = name.lastIndex(of: "/") else { return shown }
        return ownShown ?? String(name[name.index(after: slash)...])
    }
    /// The text of the row's cell in the column of id; nil when not read.
    func value(_ id: Int64) -> String? {
        guard let cells, let column = cells.ids.firstIndex(of: id) else { return nil }
        return cells.texts[firstCell + column]
    }
}

/// A listing's cells (readRows): the columns it read, and every row's text
/// in each, row after row in one run (TextRun), not a container per row.
final class PaneCells {
    let ids: [Int64]
    let texts: TextRun
    init(_ ids: [Int64], rows: Int) {
        self.ids = ids
        texts = TextRun(reserving: rows * ids.count)
    }
}

/// A marked row that is not selected, tinted as upstream's (255, 192, 192).
@MainActor final class PaneRowView: NSTableRowView {
    var marked = false { didSet { if marked != oldValue { needsDisplay = true } } }
    static let tint = NSColor(red: 1, green: 192.0 / 255, blue: 192.0 / 255, alpha: 1)
    override func drawBackground(in dirtyRect: NSRect) {
        super.drawBackground(in: dirtyRect)
        guard marked, !isSelected else { return }
        Self.tint.setFill()
        bounds.fill()
    }
}

/// The panels' preferences before their first read: the core's defaults
/// (zpf_panel_options with no reader).
let panelDefaults: ZpfPanelOptions = {
    var options = ZpfPanelOptions()
    var failed: UnsafePointer<CChar>?
    _ = zpf_panel_options(nil, &options, &failed)
    return options
}()

/// AppKit supplies events; the core owns focus, range anchors and marked sets.
@MainActor final class PaneTable: NSTableView {
    weak var pane: PaneController?
    var singleClick = panelDefaults.single_click != 0
    var fullRow = panelDefaults.full_row != 0
    var alternativeSelection = panelDefaults.alternative != 0
    private func acceptsMouse(_ point: NSPoint) -> Bool {
        let column = column(at: point)
        return fullRow || (column >= 0 && tableColumns[column].identifier.rawValue == "name")
    }
    /// The list's selection on hover (PaneController.hoverRow).
    lazy var hover = HoverSelect(
        self,
        row: { [unowned self] in
            pane?.hovers == true && acceptsMouse($0) && disclosure(at: $0) == nil ? row(at: $0) : -1
        }, select: { [unowned self] in pane?.hoverRow($0, $1) })
    private var dragArmed = false
    private let band = PaneBand()
    /// The rows a band covers: their Name cells, the list view's items with
    /// Full row select off, or with it on the whole rows.
    private func bandRows(_ rect: NSRect) -> [Int64] {
        let range = rows(in: rect)
        let name = tableColumns.firstIndex { $0.identifier.rawValue == "name" } ?? 0
        return (range.location..<(range.location + range.length)).filter {
            (fullRow ? self.rect(ofRow: $0) : frameOfCell(atColumn: name, row: $0)).intersects(rect)
        }.map { Int64($0) }
    }
    private var deferredClick: Int?
    /// The deferred click may edit the name (PaneController.nameClicked).
    private var nameClick = false
    private var pressedRow = -1
    private var pressPoint = NSPoint.zero
    /// A press's pending open and its deferred click dropped: the rows they
    /// name change (a listing, a sort) or another action takes the press.
    func cancelPendingOpen() {
        pressedRow = -1
        deferredClick = nil
        pane?.dropNameClick()
        pane?.nameEdit?.end(false)
    }
    override func menu(for event: NSEvent) -> NSMenu? {
        pane?.nameEdit?.end(true)
        cancelPendingOpen()
        dragArmed = false
        window?.makeFirstResponder(self)
        return pane?.contextMenu(row: row(at: convert(event.locationInWindow, from: nil)))
    }
    /// As upstream's list (Windows'), the right button opens the context menu
    /// when it is released, which leaves it free to start a drag from a
    /// folder on disk, whose drop shows upstream's menu;
    /// Control-click opens it at once.
    private var rightPress: NSEvent?
    override func rightMouseDown(with event: NSEvent) {
        hover.pressed(event)
        pane?.nameEdit?.end(true)
        cancelPendingOpen()
        dragArmed = false
        rightPress = event
    }
    override func rightMouseDragged(with event: NSEvent) {
        guard let press = rightPress,
            abs(event.locationInWindow.x - press.locationInWindow.x)
                + abs(event.locationInWindow.y - press.locationInWindow.y) >= 4
        else { return }
        let index = row(at: convert(press.locationInWindow, from: nil))
        // "why we don't allow drag with rightButton from archive?" (PanelDrag.cpp):
        // where no drag starts, the release still shows the menu. A provider
        // that cannot be read starts the drag, which says why.
        guard let pane, pane.offers({ try pane.filesystemDirectory }), index >= 0 else { return }
        rightPress = nil
        window?.makeFirstResponder(self)
        _ = pane.contextMenu(row: index)
        NativeFileClipboard.shared.beginDrag(pane, view: self, event: event, right: true)
    }
    override func rightMouseUp(with event: NSEvent) {
        guard let press = rightPress else { return }
        rightPress = nil
        if let menu = menu(for: press) { NSMenu.popUpContextMenu(menu, with: event, for: self) }
    }
    override func mouseDown(with event: NSEvent) {
        hover.pressed(event)
        if event.modifierFlags.contains(.control) {
            if let menu = menu(for: event) { NSMenu.popUpContextMenu(menu, with: event, for: self) }
            return
        }
        pressedRow = -1
        dragArmed = false
        deferredClick = nil
        nameClick = false
        pane?.dropNameClick()
        // Tree view: a press on a disclosure triangle is the triangle's,
        // whichever view AppKit gives it to; it selects nothing.
        if let disclosure = disclosure(at: convert(event.locationInWindow, from: nil)) {
            window?.makeFirstResponder(self)
            pane?.activate?()
            disclosure.performClick(nil)
            return
        }
        // Ignore subsequent presses in a single-click multi-click sequence: the
        // first release may already have navigated to a different folder.
        if singleClick && event.clickCount > 1 { return }
        let focused = window?.firstResponder === self
        window?.makeFirstResponder(self)
        pane?.activate?()
        let point = convert(event.locationInWindow, from: nil)
        let index = row(at: point)
        // Blank space, and with Full row select off a cell outside Name: a
        // drag from there is the selection band.
        guard index >= 0, acceptsMouse(point) else {
            pane?.pressRow(-1, event.modifierFlags)
            if let pane { band.arm(pane, at: point, event.modifierFlags) }
            return
        }
        // ".." is not dragged.
        dragArmed = pane?.isParent(index) != true
        pressPoint = event.locationInWindow
        if singleClick && event.modifierFlags.intersection([.shift, .command, .control, .option]).isEmpty {
            pressedRow = index
            pressPoint = event.locationInWindow
        }
        let plain = event.modifierFlags.intersection([.shift, .command, .control]).isEmpty
        if plain && selectedRowIndexes.contains(index) && event.clickCount == 1 {
            deferredClick = index
            nameClick = focused && !singleClick && index == pane?.focusedRow
        } else {
            pane?.pressRow(index, event.modifierFlags)
        }
        if !singleClick && event.clickCount == 2 { pane?.openRow(index) }
    }
    /// The disclosure triangle at point (Tree view), if any.
    private func disclosure(at point: NSPoint) -> NSButton? {
        let index = row(at: point), column = column(at: point)
        guard pane?.treeShown == true, index >= 0, column >= 0,
            let cell = view(atColumn: column, row: index, makeIfNecessary: false)
        else { return nil }
        return cell.subviews.first {
            $0.identifier?.rawValue == "disclosure" && $0.frame.contains(cell.convert(point, from: self))
        } as? NSButton
    }
    override func mouseDragged(with event: NSEvent) {
        // The deferred click stays until the drag starts.
        pressedRow = -1
        if let pane, band.drag(event, in: self, pane, rows: bandRows) { return }
        guard dragArmed,
            abs(event.locationInWindow.x - pressPoint.x) + abs(event.locationInWindow.y - pressPoint.y) >= 4
        else { return }
        dragArmed = false
        deferredClick = nil
        if let pane { NativeFileClipboard.shared.beginDrag(pane, view: self, event: event) }
    }
    private func dropRow(_ sender: NSDraggingInfo) -> Int {
        row(at: convert(sender.draggingLocation, from: nil))
    }
    override func draggingEntered(_ sender: NSDraggingInfo) -> NSDragOperation { draggingUpdated(sender) }
    override func draggingUpdated(_ sender: NSDraggingInfo) -> NSDragOperation {
        guard let pane else { return [] }
        return NativeFileClipboard.shared.dragOperation(sender, pane: pane, row: dropRow(sender))
    }
    override func prepareForDragOperation(_ sender: NSDraggingInfo) -> Bool {
        !draggingUpdated(sender).isEmpty
    }
    override func performDragOperation(_ sender: NSDraggingInfo) -> Bool {
        guard let pane else { return false }
        return NativeFileClipboard.shared.drop(sender, pane: pane, row: dropRow(sender))
    }
    override func mouseUp(with event: NSEvent) {
        if band.end(pane) { return }
        dragArmed = false
        if let deferredClick {
            pane?.pressRow(deferredClick, [])
            if nameClick { pane?.nameClicked(deferredClick, at: pressPoint) }
        }
        deferredClick = nil
        let index = pressedRow
        pressedRow = -1
        let point = event.locationInWindow
        guard singleClick, index >= 0, event.clickCount == 1,
            event.modifierFlags.intersection([.shift, .command, .control, .option]).isEmpty,
            acceptsMouse(convert(point, from: nil)),
            row(at: convert(point, from: nil)) == index,
            abs(point.x - pressPoint.x) + abs(point.y - pressPoint.y) < 4
        else { return }
        pane?.openRow(index)
    }
    override func draw(_ dirtyRect: NSRect) {
        super.draw(dirtyRect)
        if let focus = pane?.focusedRow, focus >= 0, window?.firstResponder === self {
            NSColor.keyboardFocusIndicatorColor.setStroke()
            NSBezierPath(rect: rect(ofRow: focus).insetBy(dx: 1, dy: 1)).stroke()
        }
    }
    override func keyDown(with event: NSEvent) {
        pane?.dropNameClick()
        if pane?.handleKey(event) != true { super.keyDown(with: event) }
    }
    override func flagsChanged(with event: NSEvent) {
        pane?.shiftChanged(event)
        super.flagsChanged(with: event)
    }
    override func selectAll(_ sender: Any?) { pane?.applySelection(ZPFM_SEL_OP_SELECT_ALL, argument: 1) }
    /// A PC keyboard's Insert is the Help key here (keyCode 114), and the
    /// system marks its event with the Help mask, which NSApplication takes,
    /// with no other modifier, as a request for context help: the list never
    /// sees it. 7zpfm has no context help, so the mask is dropped as the event
    /// is dequeued and Insert reaches the list as upstream's (OnInsert).
    private static let helpKey: Any? = NSEvent.addLocalMonitorForEvents(matching: [.keyDown, .keyUp]) {
        event in
        guard event.keyCode == 114, event.modifierFlags.contains(.help) else { return event }
        return NSEvent.keyEvent(
            with: event.type, location: event.locationInWindow,
            modifierFlags: event.modifierFlags.subtracting(.help), timestamp: event.timestamp,
            windowNumber: event.windowNumber, context: nil, characters: event.characters ?? "",
            charactersIgnoringModifiers: event.charactersIgnoringModifiers ?? "", isARepeat: event.isARepeat,
            keyCode: event.keyCode)
    }
    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        _ = Self.helpKey
    }
}

@MainActor
final class PaneController: NSViewController, NSTableViewDataSource, NSTableViewDelegate, NSComboBoxDelegate {
    let engine: Engine
    var recordPlaces = true
    /// Auto Refresh's own listing, which the folders history does not count.
    var timerRefresh = false
    var settingsWarning = ""
    var folder: Folder? { didSet { refreshArchiveStatus() } }
    /// Whether the folder shown is listed flat.
    var flatView = false
    /// Tree view (zpfm_tree.h): the pane's expansions for the session (nil
    /// when they could not be kept; memory that runs out takes the fatal
    /// exit), and whether the folder shown is a tree (Volumes are listed as
    /// Details).
    let treeMade = Result { try exitingOnOutOfMemory { try Tree() } }
    var tree: Tree? { try? treeMade.get() }
    var treeShown = false
    /// Flat View for folders on disk and for archives (upstream's
    /// _flatModeForDisk and _flatModeForArc); the archive one is saved.
    var flatSettings = FlatSettings()
    /// Where the pane is, and the nested archives it holds: the core's route
    /// (zpfm_navigation.h); one that memory refuses takes the fatal exit.
    let route = try? exitingOnOutOfMemory { try Route() }
    var navigating = false
    /// How many times the last archive open asked for a password.
    var navigationPrompts = 0
    var refreshing = false
    var autoRefresh = true
    var refreshClosed = false
    var staleWarning = "", refreshSettingsWarning = "", refreshWatchWarning = ""
    /// Why the last refresh failed, for Command-R's box (reload).
    var refreshFailure: Error?
    var refreshCount = 0
    let refreshWatch = NativeRefreshWatch()
    var navigationPasswordPrompt: (@MainActor () -> String?)?
    var metadata: Metadata?
    var rows: [PaneRow] = []
    var path = ""
    var parentPath: String?
    var filesystemIcons = false
    var realIcons = panelDefaults.real_icons != 0 {
        didSet {
            guard realIcons != oldValue, isViewLoaded else { return }
            // Refresh decoration only: do not navigate or alter core selection/focus.
            table.reloadData(
                forRowIndexes: IndexSet(integersIn: 0..<displayCount),
                columnIndexes: IndexSet(integersIn: 0..<table.tableColumns.count))
            if !listMode.table { icons.refresh() }
        }
    }
    /// Show ".." item: changed, the folder is listed again, as upstream's
    /// RefreshAllPanels after Options.
    var showDots = panelDefaults.show_dots != 0 {
        didSet { if showDots != oldValue, folder != nil { _ = refreshSnapshot() } }
    }
    /// Upstream's ".." item is shown as row 0 (zpf_display_parent): the
    /// table's rows are ".." and then rows, the items.
    var dots = false
    /// The pane's view (zpfm_view.h): the columns and sort of the folder type
    /// shown, remembered per type and shared with the other pane through the
    /// store; taken with each folder the pane shows.
    var panelView: PanelView?
    var restoringSort = false
    /// A column resized or dragged: its arrangement goes to the view once the
    /// change settles, or before anything else reads the view.
    var arrangeTimer: Timer?
    var projecting = false
    var catalog: [MetadataColumn] = []
    var focusedRow = -1
    /// Rename's field in the list, and a click on a name waiting to be one.
    var nameEdit: NameEdit?
    var nameTimer: Timer?
    var renameClicked: (() -> Void)?
    var activate: (() -> Void)?
    var makeContextMenu: (() -> NSMenu)?
    var switchPane: (() -> Void)?
    /// Option+Up, and Option+Left or Option+Right: the other pane opens this
    /// pane's folder, or its focused folder (true).
    var otherPane: ((Bool) -> Void)?
    var stateChanged: (() -> Void)?
    var archiveMutation: ArchiveMutationIdentity?
    let table = PaneTable()
    let icons = PaneIconView(frame: .zero)
    let scroll = PaneScrollView()
    var listMode = NativeListMode.details
    let pathField = NSComboBox()
    let status = NSTextField(labelWithString: displayStatusText(nil, ZPF_DISPLAY_STATUS_COUNT))
    let selectedSize = NSTextField(labelWithString: "")
    let focusedSize = NSTextField(labelWithString: "")
    let focusedTime = NSTextField(labelWithString: "")
    let archiveViewStatus = NSTextField(labelWithString: L("* * Archive View *  *"))
    let up = NSButton(title: "", target: nil, action: nil)
    let capacity = NSTextField(labelWithString: L("Space unavailable"))
    /// The free-space line's reader (off the main thread), and the path its
    /// line is for (zpf_space_path's).
    let capacityReader = NativeCapacityReader()
    /// The marks shown tinted in alternative selection mode.
    var markedItems: Set<Int64> = []
    var capacityPath = ""
    var timePrecision = Int(panelDefaults.time_precision)
    var timeUTC = panelDefaults.time_utc != 0
    /// The route's address, read with the rest of a listing (publish).
    var routeAddress = ""
    /// The main window's title for the folder (ZPF_ROUTE_TITLE).
    var routeTitle = "7zpfm"
    /// The path box's list, as upstream's: each entry's path by its index,
    /// worked out each time the list drops down (CBN_DROPDOWN) and emptied once
    /// it closes.
    var addressPaths: [String] = []
    var textBeforeList = ""
    /// A pick being opened: Return's action that may follow is not a typed path.
    var pickPending = false

    init(engine: Engine) {
        self.engine = engine
        super.init(nibName: nil, bundle: nil)
        // Leave sizing to the split view so the pane follows window resizing.
        refreshWatch.blocked = { [weak self] in self?.refreshBlocked ?? true }
        refreshWatch.changed = { [weak self] in
            guard let self else { return }
            timerRefresh = true
            defer { timerRefresh = false }
            _ = refreshSnapshot()
        }
        loadAutoRefresh()
    }
    required init?(coder: NSCoder) { fatalError("Use init()") }

    override func loadView() {
        let root = NativeDropView(frame: NSRect(x: 0, y: 0, width: 900, height: 540))
        // A drop on the pane outside its list goes to its folder.
        root.operation = { [weak self] info in
            guard let self else { return [] }
            return NativeFileClipboard.shared.dragOperation(info, pane: self, row: -1, area: .pane)
        }
        root.perform = { [weak self] info in
            guard let self else { return false }
            return NativeFileClipboard.shared.drop(info, pane: self, row: -1, area: .pane)
        }
        root.registerForDraggedTypes(NativeFileClipboard.types)
        view = root
        view.autoresizingMask = [.width, .height]
        capacityReader.done = { [weak self] path, text in
            guard let self, path == self.capacityPath else { return }
            self.capacity.stringValue = text
            self.capacity.toolTip = text
        }
        pathField.setContentHuggingPriority(.defaultLow, for: .horizontal)
        pathField.identifier = NativePathFieldEditor.client
        pathField.placeholderString = L("Folder or archive path")
        pathField.setAccessibilityLabel(L("Current folder path"))
        nativeLiteralField(pathField)
        pathField.target = self
        pathField.action = #selector(go)
        pathField.delegate = self
        if #available(macOS 11.0, *) {
            up.image = NSImage(systemSymbolName: "arrow.up", accessibilityDescription: L("Up One Level"))
        } else {
            up.image = NSImage(named: NSImage.touchBarGoUpTemplateName)
        }
        up.toolTip = L("Up One Level (Backspace)")
        up.target = self
        up.action = #selector(goUp)
        let bar = NSStackView(views: [up, pathField])
        bar.orientation = .horizontal
        bar.spacing = 4
        table.toolTip = L(
            "Copy/Cut/Paste local files, directories and symbolic links. Option-Command-V moves copied files here. Files from other apps dropped onto a folder on disk, and any drop outside the panes, open Add to Archive. A 7zpfm drag goes onto a folder row, a volume or into the current folder; Option copies, Command moves; dragged with the right mouse button, a menu offers the choices. Remote URLs and special files are unavailable. Drag filesystem items to Dock Trash to move them to recoverable Trash without confirmation. Archive exports to other apps are Copy-only; original archive members cannot be moved to Trash. Published temporary files remain available to their receivers."
        )
        icons.toolTip = table.toolTip
        table.registerForDraggedTypes(NativeFileClipboard.types)
        icons.registerForDraggedTypes(NativeFileClipboard.types)
        table.pane = self
        _ = table.hover
        table.dataSource = self
        table.delegate = self
        table.allowsMultipleSelection = true
        table.allowsEmptySelection = true
        table.columnAutoresizingStyle = .noColumnAutoresizing
        let header = NativeColumnHeader(frame: NSRect(x: 0, y: 0, width: 0, height: 23))
        header.makeMenu = { [weak self] in self?.columnMenu() ?? NSMenu() }
        table.headerView = header
        table.usesAlternatingRowBackgroundColors = false
        table.setAccessibilityLabel(L("Files"))
        table.sortDescriptors = [NSSortDescriptor(key: "name", ascending: true)]
        icons.pane = self
        _ = icons.hover
        scroll.documentView = fileView
        scroll.hasVerticalScroller = true
        scroll.hasHorizontalScroller = true
        let listing = NSStackView(views: [scroll])
        listing.orientation = .vertical
        listing.alignment = .leading
        listing.spacing = 0
        scroll.widthAnchor.constraint(equalTo: listing.widthAnchor).isActive = true
        let parts = [status, selectedSize, focusedSize, focusedTime]
        let names = [L("Selection count"), L("Selected size"), L("Focused size"), L("Focused modified time")]
        let footer = NSStackView()
        footer.orientation = .horizontal
        footer.distribution = .fill
        footer.spacing = 4
        for (index, part) in parts.enumerated() {
            part.font = .systemFont(ofSize: 11)
            part.lineBreakMode = .byTruncatingTail
            part.setAccessibilityLabel(names[index])
            footer.addArrangedSubview(part)
            // Each part holds its whole text (the window grows to show it),
            // at least upstream's width for the first three.
            part.setContentCompressionResistancePriority(.defaultHigh, for: .horizontal)
            if index < 3 {
                let width = part.widthAnchor.constraint(equalToConstant: index == 0 ? 212 : 92)
                width.priority = .defaultHigh - 1
                width.isActive = true
                let divider = NSBox()
                divider.boxType = .separator
                footer.addArrangedSubview(divider)
                divider.widthAnchor.constraint(equalToConstant: 1).isActive = true
                divider.heightAnchor.constraint(equalToConstant: 18).isActive = true
            }
        }
        focusedTime.setContentHuggingPriority(.defaultLow, for: .horizontal)
        archiveViewStatus.font = .systemFont(ofSize: 11)
        archiveViewStatus.alignment = .right
        archiveViewStatus.setContentCompressionResistancePriority(.required, for: .horizontal)
        footer.addArrangedSubview(archiveViewStatus)
        refreshArchiveStatus()
        capacity.font = .systemFont(ofSize: 11)
        capacity.textColor = .secondaryLabelColor
        capacity.setAccessibilityLabel(L("Containing volume capacity"))
        for child in [bar, listing, footer, capacity] {
            child.translatesAutoresizingMaskIntoConstraints = false
            view.addSubview(child)
        }
        NSLayoutConstraint.activate([
            bar.topAnchor.constraint(equalTo: view.topAnchor, constant: 4),
            bar.leadingAnchor.constraint(equalTo: view.leadingAnchor, constant: 4),
            bar.trailingAnchor.constraint(equalTo: view.trailingAnchor, constant: -4),
            pathField.widthAnchor.constraint(greaterThanOrEqualToConstant: 100),
            listing.topAnchor.constraint(equalTo: bar.bottomAnchor, constant: 4),
            listing.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            listing.trailingAnchor.constraint(equalTo: view.trailingAnchor),
            footer.topAnchor.constraint(equalTo: listing.bottomAnchor, constant: 4),
            footer.leadingAnchor.constraint(equalTo: view.leadingAnchor, constant: 4),
            footer.trailingAnchor.constraint(equalTo: view.trailingAnchor, constant: -4),
            capacity.topAnchor.constraint(equalTo: footer.bottomAnchor, constant: 2),
            capacity.leadingAnchor.constraint(equalTo: view.leadingAnchor, constant: 4),
            capacity.trailingAnchor.constraint(equalTo: view.trailingAnchor, constant: -4),
            capacity.bottomAnchor.constraint(equalTo: view.bottomAnchor, constant: -4)
        ])
    }
}
