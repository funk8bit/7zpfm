import AppKit
import CZpfm
import UniformTypeIdentifiers
import Zpfm

// The pane's list and model: where it is (its route and the moves between
// folders), the items it lists, their columns and sort, the list modes, and
// the table's rows and cells.
@MainActor extension PaneController {
    /// Items named by their paths below the pane's folder, as Flat View and
    /// Tree view name them (zpfm_flat.h).
    var pathNames: Bool { flatView || treeShown }
    /// The setting that applies where the pane is: the archive one in an
    /// archive, else the disk one (Volumes too); the menu's check.
    var flatSetting: Bool {
        var settings = flatSettings
        return route?.flatSetting(&settings) ?? settings.disk
    }
    /// In Volumes too, where it sets the disk setting, as upstream's drives
    /// folder keeps the mode.
    /// Not in Tree view, where it does not apply (its setting kept).
    /// In an archive whatever its identity says, as upstream's and GTK's: one
    /// changed since it was listed is listed again as it now is, as Refresh
    /// lists it.
    var canFlatView: Bool { !navigating && !path.isEmpty && listMode != .tree }
    func iconRequest(for item: PaneRow) -> PaneIconRequest {
        // ".." is no item: a folder's icon, as upstream's.
        if !realIcons || item.id == Self.parentItem.id { return .generic(folder: item.isFolder) }
        if filesystemIcons {
            return .file(
                item.path.hasPrefix("/") ? item.path : (path as NSString).appendingPathComponent(item.path))
        }
        return .type(name: item.name, folder: item.isFolder)
    }
    var displayCount: Int { rows.count + (dots ? 1 : 0) }
    func isParent(_ row: Int) -> Bool { dots && row == 0 }
    /// The item a table row shows; nil for ".." and past the end.
    func item(at row: Int) -> PaneRow? {
        let index = row - (dots ? 1 : 0)
        return rows.indices.contains(index) && row >= 0 ? rows[index] : nil
    }
    /// What a table row shows: ".." (no item: id -1) or an item.
    static let parentItem: PaneRow = {
        // Its Name alone; out of memory for two bytes ends 7zpfm.
        let cells = PaneCells([ZPF_META_Name], rows: 1)
        do { try cells.texts.append("..") } catch { outOfMemoryExit() }
        return PaneRow(id: -1, name: "..", path: "", isFolder: true, cells: cells)
    }()
    func displayed(_ row: Int) -> PaneRow? { isParent(row) ? Self.parentItem : item(at: row) }
    private var sortID: Int64 { panelView?.sortState.id ?? ZPF_META_Name }
    private var ascending: Int64 { panelView?.sortState.ascending ?? ZPFM_SORT_ASC }
    var sortSnapshot: NativeSort { NativeSort(column: sortID, ascending: ascending == ZPFM_SORT_ASC) }
    /// What the pane saves as its folder when 7zpfm closes: in an archive, the
    /// folder holding it, as upstream's CApp::Save (ZPF_ROUTE_RESTORE).
    /// The folder saved for the next start (ZPF_ROUTE_RESTORE); out of memory
    /// is thrown.
    func restorePath() throws -> String { folder == nil ? "" : try route?.text(ZPF_ROUTE_RESTORE) ?? "" }
    /// The operated items in upstream's order (CPanel::Get_ItemIndices_Selected):
    /// by their index in the folder, not as the list shows them. One pass:
    /// the rows are looked up by item, never searched per item (an archive
    /// chooses the count). All or none: an item that cannot be read throws
    /// its failure, out of memory included (an archive sizes its name), so
    /// no request acts on part of the selection.
    func operatedRows(_ selected: Set<Int64>) throws -> [PaneRow] {
        let shown = Dictionary(uniqueKeysWithValues: rows.map { ($0.id, $0) })
        // In Tree view selected items can be hidden in collapsed folders: no
        // row shows them, the folder still lists them.
        return try selected.sorted().map { id in try shown[id] ?? hiddenRow(id) }
    }
    /// An item no row shows (hidden in a collapsed folder), by its NAME. Its
    /// NAME, its type or its shown name that cannot be read throws.
    private func hiddenRow(_ id: Int64) throws -> PaneRow {
        guard let folder else { throw EngineError(code: ZPFM_ERR_CHANGED) }
        guard let name = string(try folder.itemProperty(id, ZPFM_ITEM_PROP_NAME)) else {
            throw EngineError(code: ZPFM_ERR_INTERNAL)
        }
        let directory = try folder.itemProperty(id, ZPFM_ITEM_PROP_IS_FOLDER) == .boolean(true)
        let shown = try filesystemDirectory == nil ? Naming.archiveShown(name) : name
        return PaneRow(
            id: id, name: name, path: name, isFolder: directory,
            displayName: shown == name ? nil : shown, flat: true)
    }
    /// Whether the item of this name is a folder, asked of the folder's items:
    /// in Tree view one hidden in a collapsed folder has no row, and is a
    /// folder still. A name no item has is no folder. The count, a NAME or
    /// the type that cannot be read throws, never "no folder", out of memory
    /// included (the scan is sized by the archive); one scan, past the rows
    /// shown, which callers make once per request (diffInput's known).
    func isFolder(named name: String) throws -> Bool {
        if let row = rows.first(where: { $0.name == name }) { return row.isFolder }
        guard let folder else { return false }
        let count = try folder.itemCount()
        guard count > rows.count else { return false }
        let shown = Set(rows.map(\.id))
        for id in 0..<count where !shown.contains(id) {
            if string(try folder.itemProperty(id, ZPFM_ITEM_PROP_NAME)) == name {
                return try folder.itemProperty(id, ZPFM_ITEM_PROP_IS_FOLDER) == .boolean(true)
            }
        }
        return false
    }
    var fileView: NSView { listMode.table ? table : icons }
    func setListMode(_ mode: NativeListMode) {
        _ = view
        let hadFocus = view.window?.firstResponder === fileView
        table.cancelPendingOpen()
        let previous = listMode
        listMode = mode
        // Into Tree view or out of it the folder is listed again, its marks
        // and focus kept; one that cannot be listed so keeps the mode, and
        // says why.
        if (mode == .tree) != (previous == .tree), let folder {
            do {
                try move(.refresh(flat: flatSettings), shown: path, state: try folder.displayState())
            } catch {
                listMode = previous
                // A declined password says nothing, as a cancel.
                if !NativeOpenFailure.cancelled(error) {
                    showError(frontendText(ZPF_FRONTEND_TEXT_OPEN, path, errorText(error)))
                }
                stateChanged?()
                return
            }
        }
        // A collection changing axes must start from the new viewport, not
        // inherit the previous layout's document height or scroll origin.
        scroll.contentView.scroll(to: .zero)
        scroll.documentView = fileView
        scroll.hasHorizontalScroller = mode.table || mode == .list
        scroll.hasVerticalScroller = mode != .list
        scroll.tile()
        view.layoutSubtreeIfNeeded()
        if !mode.table {
            icons.frame = NSRect(origin: .zero, size: scroll.contentSize)
            icons.refresh()
            icons.layoutSubtreeIfNeeded()
        }
        // The first item and column: above zero under a header, and at the
        // right end from right to left.
        let clip = scroll.contentView
        var start = clip.bounds
        start.origin.x = fileView.userInterfaceLayoutDirection == .rightToLeft ? fileView.frame.maxX : 0
        start.origin.y = -scroll.contentSize.height
        clip.scroll(to: clip.constrainBoundsRect(start).origin)
        scroll.reflectScrolledClipView(clip)
        if hadFocus { view.window?.makeFirstResponder(fileView) }
        if focusedRow >= 0 {
            if mode.table { table.scrollRowToVisible(focusedRow) } else { icons.reveal(focusedRow) }
        }
        stateChanged?()
    }
    private func string(_ value: Property) -> String? {
        if case .text(let text) = value { return text }
        return nil
    }
    /// A size as upstream's panel shows it (zpf_display_size): "1 234 567".
    static func grouped(_ bytes: UInt64) -> String {
        displaySize(bytes) ?? String(bytes)
    }
    /// A time as upstream's panel shows it (zpf_display_time): the Time menu's
    /// level, or the one given, capped by the value's precision; 'Z' in UTC.
    func date(_ ticks: UInt64, precision: Int64 = 0, tail: Int64 = 0, level: Int? = nil) -> String {
        displayTime(
            ticks, precision: precision, tail: tail, level: Int64(level ?? timePrecision), utc: timeUTC)
    }
    func reloadDisplay() throws {
        guard let folder, let metadata else { return }
        rows = try readRows(
            folder, metadata, catalog, path == "zpfm:volumes", flat: flatView, tree: treeShown)
        table.cancelPendingOpen()
        projecting = true
        table.reloadData()
        if !listMode.table { icons.refresh() }
        projecting = false
        try syncSelection()
    }
    /// The View menu's sort: upstream's SortItemsWithPropID (zpf_view_sort).
    func sortBy(_ id: Int64) {
        guard canSort(id) else { return }
        performSort(id)
    }
    func canSort(_ id: Int64) -> Bool {
        guard folder != nil else { return false }
        // Type sorts by the names' extensions whether or not a column holds them.
        if id == ZPF_META_NoProperty || id == ZPF_META_Name || id == ZPF_META_Extension {
            return true
        }
        return catalog.contains { $0.id == id && $0.sortable }
    }
    /// Sorts by id as upstream's header click and View menu do: the column
    /// sorted by is reversed, another starts in its direction (zpf_view_sort);
    /// the header then shows what the view did.
    private func performSort(_ id: Int64) {
        guard let folder, let panelView else { return }
        flushArrangement()
        do {
            let saved = try panelView.sort(folder, id)
            let order = try folder.order()
            let byID = Dictionary(uniqueKeysWithValues: rows.map { ($0.id, $0) })
            rows = order.compactMap { byID[$0] }
            table.cancelPendingOpen()
            projecting = true
            table.reloadData()
            if !listMode.table { icons.refresh() }
            projecting = false
            showSortIndicator()
            try syncSelection()
            if saved != ZPFM_OK { showError(frontendText(ZPF_FRONTEND_TEXT_SAVE_DISPLAY)) }
        } catch {
            showSortIndicator()
            showError(frontendText(ZPF_FRONTEND_TEXT_SORT, errorText(error)))
        }
    }
    private func showSortIndicator() {
        restoringSort = true
        table.sortDescriptors = [NSSortDescriptor(key: key(sortID), ascending: ascending == ZPFM_SORT_ASC)]
        restoringSort = false
    }
    private func readRows(
        _ source: Folder, _ meta: Metadata, _ columns: [MetadataColumn], _ volume: Bool, flat: Bool = false,
        tree: Bool = false
    ) throws -> [PaneRow] {
        let provider = try source.property(ZPFM_FOLDER_PROP_PROVIDER)
        let archive =
            provider == .signed(ZPFM_PROVIDER_ARCHIVE_ROOT)
            || provider == .signed(ZPFM_PROVIDER_ARCHIVE_INSIDE)
        // Every cell and item read through one storage, and every row's
        // cells kept in one run (PaneCells), for the listing.
        let storage = TextStorage()
        let order = try source.order()
        let cells = PaneCells(columns.map(\.id), rows: order.count)
        return try order.map { index in
            let name = string(try source.itemProperty(index, ZPFM_ITEM_PROP_NAME, in: storage)) ?? ""
            let child =
                volume
                ? (string(try source.itemProperty(index, ZPFM_ITEM_PROP_PATH, in: storage)) ?? name) : name
            let directory =
                try source.itemProperty(index, ZPFM_ITEM_PROP_IS_FOLDER, in: storage) == .boolean(true)
            // As the pane shows it, and in Flat View its label's own name: a
            // name that cannot be shown (out of memory) fails the listing.
            let shown = try archive ? Naming.archiveShown(name) : name
            // Each cell as the core words it: sizes grouped, times at the Time
            // menu's level (zpf_metadata_get, zpf_display_time). A cell that
            // cannot be read says why, as Qt's; Name shows the row's name as
            // the row shows it. Out of memory, in a text the archive sizes,
            // fails the listing: it is not shown, and the caller says so.
            let first = cells.texts.count
            for column in columns {
                do {
                    let value = try meta.value(index, column.id, in: storage)
                    if value.kind == ZPF_META_TIME {
                        try cells.texts.appendTime(
                            UInt64(bitPattern: value.number), precision: value.precision,
                            tail: value.nanosecond_tail, level: Int64(timePrecision), utc: timeUTC)
                    } else {
                        try cells.texts.append(value.display)
                    }
                } catch let failure as EngineError where failure.code != ZPFM_ERR_NO_MEM {
                    try cells.texts.append(
                        column.id == ZPF_META_Name
                            ? shown : L("Cannot read metadata: %1", resultText(failure.code)))
                }
            }
            var own: String?
            if archive, shown != name, let slash = name.lastIndex(of: "/") {
                own = try Naming.archiveShown(String(name[name.index(after: slash)...]))
            }
            let deleted =
                try archive
                && source.itemProperty(index, ZPFM_ITEM_PROP_IS_DELETED, in: storage) == .boolean(true)
            // Tree view: the row's depth and indicator (zpf_tree_item).
            let place = tree ? source.treeItem(index) : nil
            return PaneRow(
                id: index, name: name, path: child, isFolder: directory, cells: cells, firstCell: first,
                displayName: shown == name ? nil : shown, ownShown: own, deleted: deleted, flat: flat || tree,
                depth: place.map { Int($0.depth) } ?? -1, treeFlags: place?.flags ?? 0)
        }
    }
    private func key(_ id: Int64) -> String {
        switch id {
        case ZPF_META_Name: return "name"
        case ZPF_META_Size: return "size"
        case ZPF_META_MTime: return "modified"
        default: return String(id)
        }
    }
    func columnMenu() -> NSMenu {
        let menu = NSMenu(title: L("Columns"))
        menu.autoenablesItems = false
        for field in catalog where field.id != ZPF_META_IsDir {
            let item = NSMenuItem(
                title: field.caption, action: #selector(toggleColumn(_:)), keyEquivalent: "")
            item.target = self
            item.representedObject = NSNumber(value: field.id)
            item.state = table.tableColumn(withIdentifier: .init(key(field.id))) == nil ? .off : .on
            item.isEnabled = field.id != ZPF_META_Name
            menu.addItem(item)
        }
        return menu
    }
    /// The column menu's choice (zpf_view_toggle): a column shown goes after
    /// the last one; hiding the one sorted by sorts by Name ascending.
    @objc func toggleColumn(_ sender: NSMenuItem) {
        guard let id = (sender.representedObject as? NSNumber)?.int64Value,
            id != ZPF_META_Name, id != ZPF_META_IsDir,
            catalog.contains(where: { $0.id == id }), let folder, let panelView
        else { return }
        activate?()
        flushArrangement()
        table.cancelPendingOpen()
        do {
            let saved = try panelView.toggle(folder, id)
            let shown = try viewColumns(panelView)
            let order = try folder.order()
            let byID = Dictionary(uniqueKeysWithValues: rows.map { ($0.id, $0) })
            rows = order.compactMap { byID[$0] }
            projecting = true
            configureColumns(catalog, shown)
            showSortIndicator()
            table.reloadData()
            if !listMode.table { icons.refresh() }
            projecting = false
            try syncSelection()
            if saved != ZPFM_OK {
                showError(frontendText(ZPF_FRONTEND_TEXT_COLUMNS_FAILED, resultText(saved)))
            }
        } catch {
            projecting = false
            showError(L("Cannot update columns: %1", errorText(error)))
        }
    }
    /// The shown columns as the table shows them now, with their widths
    /// (zpf_view_arrange), as upstream reads them from its list when it saves.
    private func arrangeColumns() {
        arrangeTimer?.invalidate()
        arrangeTimer = nil
        guard let panelView, !projecting else { return }
        let shown = table.tableColumns.compactMap { column -> ZpfViewColumn? in
            guard let field = catalog.first(where: { key($0.id) == column.identifier.rawValue }) else {
                return nil
            }
            return ZpfViewColumn(id: field.id, visible: 1, width: Int64(max(1, column.width.rounded())))
        }
        do {
            let saved = try panelView.arrange(shown)
            if saved != ZPFM_OK {
                showError(frontendText(ZPF_FRONTEND_TEXT_COLUMNS_FAILED, resultText(saved)))
            }
        } catch {
            showError(frontendText(ZPF_FRONTEND_TEXT_COLUMNS_FAILED, errorText(error)))
        }
    }
    private func scheduleArrangement() {
        guard !projecting, panelView != nil else { return }
        arrangeTimer?.invalidate()
        arrangeTimer = Timer.scheduledTimer(withTimeInterval: 0.4, repeats: false) { [weak self] _ in
            MainActor.assumeIsolated { self?.arrangeColumns() }
        }
    }
    /// A resize or a drag not yet given to the view is given now.
    func flushArrangement() {
        if arrangeTimer != nil { arrangeColumns() }
    }
    // A width the user drags in the header; AppKit's own resizing of the
    // columns with the window is not a choice to keep.
    func tableViewColumnDidResize(_ notification: Notification) {
        if (table.headerView?.resizedColumn ?? -1) >= 0 { scheduleArrangement() }
    }
    func tableViewColumnDidMove(_ notification: Notification) { scheduleArrangement() }
    /// The view's columns in its order and widths (zpf_view_columns), read
    /// before the table's are removed. The folder type's columns are small:
    /// out of memory ends 7zpfm at the fatal exit (outOfMemoryExit), never a
    /// header left empty; any other failure is thrown.
    private func viewColumns(_ view: PanelView) throws -> [ZpfViewColumn] {
        try exitingOnOutOfMemory { try view.columns() }
    }
    /// The columns the view shows (viewColumns), in its order and widths.
    private func configureColumns(_ columns: [MetadataColumn], _ shown: [ZpfViewColumn]) {
        for column in table.tableColumns { table.removeTableColumn(column) }
        for entry in shown where entry.visible != 0 {
            guard let field = columns.first(where: { $0.id == entry.id }) else { continue }
            let column = NSTableColumn(identifier: NSUserInterfaceItemIdentifier(key(field.id)))
            column.title = field.caption
            column.minWidth = NativeColumnWidth.minimum
            column.maxWidth = NativeColumnWidth.maximum
            column.width = CGFloat(entry.width)
            // Every header takes a click; one the core cannot sort by says so.
            column.sortDescriptorPrototype = NSSortDescriptor(key: key(field.id), ascending: true)
            table.addTableColumn(column)
        }
    }
    /// A path, opened as upstream binds a panel to it: `reach` is
    /// ZPF_NAVIGATION_NEAREST or ZPF_NAVIGATION_START (zpfm_navigation.h);
    /// without it the path opens exactly or not at all.
    @discardableResult func navigate(_ destination: String, reach: Int64? = nil) -> Bool {
        // A path holding a NUL is refused, worded once, rather than opened
        // as the text before it.
        guard isEngineText(destination) else {
            pathField.stringValue = addressText
            showError(resultText(ZPFM_ERR_TEXT_NUL))
            return false
        }
        do {
            try navigateChecked(destination, reach: reach)
            return true
        } catch {
            pathField.stringValue = addressText
            // A declined password says nothing, as a cancel.
            if !NativeOpenFailure.cancelled(error) {
                showError(
                    frontendText(ZPF_FRONTEND_TEXT_OPEN, String(describing: destination), errorText(error)))
            }
            return false
        }
    }
    /// Option+Left and Option+Right (upstream's OnSetSubFolder): the pane
    /// opens the focused folder of peer, the other pane, from a copy of
    /// peer's route (zpf_route_copy), so a folder inside an archive peer has
    /// open is reached as peer shows it. Nothing when peer's focused item is
    /// no folder, as upstream.
    func openSubFolder(of peer: PaneController) {
        guard let peerRoute = peer.route, let peerFolder = peer.folder else { return }
        var target = ""
        do {
            // The focused item when it is a folder (a volume in Volumes), as
            // the core takes it; none: nothing happens, as upstream.
            guard let path = try peerRoute.focusedFolder(peerFolder) else { return }
            target = path
            try move(
                .path(target, reach: ZPF_NAVIGATION_EXACT, flat: flatSettings), shown: target,
                from: try peerRoute.copy())
        } catch {
            pathField.stringValue = addressText
            // A declined password says nothing, as a cancel.
            if !NativeOpenFailure.cancelled(error) {
                showError(frontendText(ZPF_FRONTEND_TEXT_OPEN, String(describing: target), errorText(error)))
            }
        }
    }
    // Preserve the exact failure code for default Open's no-format fallback.
    // Explicit password refusal, I/O and corrupt-data errors do not fall back.
    /// flat: the disk setting from here on, as the folder is shown (a desktop
    /// selection is chosen from the folder's own items).
    func navigateChecked(_ destination: String, reach: Int64? = nil, flat: Bool? = nil) throws {
        var settings = flatSettings
        if let flat { settings.disk = flat }
        try move(.path(destination, reach: reach ?? ZPF_NAVIGATION_EXACT, flat: settings), shown: destination)
        flatSettings = settings
    }
    /// Moves the pane as the request says (zpfm_navigation.h). The levels it
    /// leaves are asked about first, innermost first (NativeArchiveLevels); an
    /// open that may read an archive, or lists a Flat View, runs on a worker
    /// with progress and the password question; a failure leaves the pane as
    /// it was. state marks and focuses the new listing.
    /// from: the route to open the request from instead of the pane's (a copy
    /// of the other pane's); the levels the pane leaves are its own.
    func move(_ request: RouteRequest, shown: String, state: DisplayState? = nil, from: Route? = nil) throws {
        _ = view
        // Flat View does not apply in Tree view (zpf_list_mode_flat).
        let request = request.inListMode(Int64(listMode.rawValue))
        guard let route else { throw SettingsFailure(message: resultText(ZPFM_ERR_INTERNAL)) }
        guard !navigating else { throw SettingsFailure(message: L("This pane is already opening a folder.")) }
        navigating = true
        // What the toolbar and menus offer is asked again once the pane has
        // finished opening (the core answers nothing while it navigates).
        defer {
            navigating = false
            stateChanged?()
        }
        // A leave that cannot go on (out of memory) stops the move here,
        // before anything opens: the levels stay held and shown, and the
        // caller says why, as for any move that fails.
        try leaveArchiveLevels(try route.leaving(request))
        // A refresh stays where it is, already watched, as in Qt: arming a
        // stream for its own entries would replace Flat View's or Tree view's
        // and list the folder again.
        if request.kind != ZPF_ROUTE_GO_REFRESH { armWatch(for: request) }
        // A failure leaves the pane as it was: so are its watches.
        var reachedFolder = false
        defer { if !reachedFolder { rebuildWatches() } }
        let opened: (folder: Folder, reached: Route)
        let source = from ?? route
        let archive = try source.readsArchive(request)
        if archive {
            let controller = try NavigationController(path: shown)
            controller.passwordPrompt = navigationPasswordPrompt
            defer { navigationPrompts = controller.passwordPrompts }
            opened = try controller.run(source, request)
        } else if request.flat.disk {
            // A Flat View listing on disk shows its window once it has taken
            // half a second, with Cancel alone, as Tree view's changes and
            // View's folder totals (DIVERGENCES.md; 7zFM lists with no window):
            // Cancel leaves the pane as it was, and nothing is said.
            let scan = NativeTotalsScan()
            scan.title = L("Flat View")
            scan.detail = shown
            scan.delay = NativeTotalsScan.listingDelay
            var prompts = 0
            defer { navigationPrompts = prompts }
            opened = try scan.run { callbacks in
                try source.open(request, in: engine, callbacks: callbacks, prompts: &prompts)
            }
        } else {
            var prompts = 0
            defer { navigationPrompts = prompts }
            opened = try source.open(request, in: engine, callbacks: nil, prompts: &prompts)
        }
        // Every listing is a visit, as upstream's LoadFullPathAndShow, except
        // Auto Refresh's (RefreshListCtrl with CalledFromTimer).
        try publish(opened.folder, reached: opened.reached, state: state, visit: !timerRefresh)
        reachedFolder = true
    }
    /// The address, as upstream's: the path with a '/' at its end, and the
    /// volumes in the core's word (ZPF_FRONTEND_TEXT_VOLUMES).
    var addressText: String {
        guard folder != nil else { return "" }
        return routeAddress.isEmpty && path == "zpfm:volumes"
            ? frontendText(ZPF_FRONTEND_TEXT_VOLUMES) : routeAddress
    }
    /// Stage all values before replacing a working pane: the listing, its
    /// columns and sort are read first, so a failure leaves the pane as it was.
    private func publish(_ next: Folder, reached: Route, state: DisplayState?, visit: Bool) throws {
        guard let route else { throw SettingsFailure(message: resultText(ZPFM_ERR_INTERNAL)) }
        let nextFlat = reached.flat
        // In Tree view the folder is listed as a tree first, before its
        // columns and sort: with the folders the pane expanded there, and
        // those holding the selected items a refresh keeps (zpf_tree_list).
        // Volumes are listed as Details; any other failure ends the move.
        // The folders it lists again show the listing's panel once they take
        // a while, as an expansion does (changeTree): its Cancel leaves the
        // pane as it was, and nothing is said.
        var nextTree = false
        if listMode == .tree {
            let tree = try treeMade.get()
            let location = try reached.text(ZPF_ROUTE_PATH)
            let scan = NativeTotalsScan()
            scan.title = L("Tree View")
            scan.detail = location
            scan.delay = NativeTotalsScan.listingDelay
            nextTree = try scan.cancelling { cancel, data in
                try tree.list(location, next, state: state, cancel: cancel, data: data)
            }
        }
        let nextMeta = try next.metadata()
        let nextCatalog = try nextMeta.columns()
        // The view for the folder: its type's columns and sort, the folder
        // sorted by it (zpf_view_open).
        flushArrangement()
        let nextView = try PanelView.open(panelView, next)
        let nextColumns = try viewColumns(nextView)
        // Upstream's ".." item, with the option on in a folder that has a
        // parent; then the marks and focus the move leaves, after the sort.
        // A folder listed afresh focuses its first row, as upstream's empty
        // CSelectedState (zpf_display_restore).
        let parent = try reached.text(ZPF_ROUTE_PARENT)
        let nextDots = showDots && !parent.isEmpty
        try next.displayParent(nextDots)
        try next.restore(state, alternative: table.alternativeSelection)
        let provider = try next.property(ZPFM_FOLDER_PROP_PROVIDER)
        let nextRows = try readRows(
            next, nextMeta, nextCatalog, provider == .signed(ZPFM_PROVIDER_VOLUMES), flat: nextFlat,
            tree: nextTree)
        // The archive's identity, which every change checks: a capture that
        // fails (out of memory) fails the listing, said as every failure.
        let nextMutation =
            provider == .signed(ZPFM_PROVIDER_ARCHIVE_ROOT)
                || provider == .signed(ZPFM_PROVIDER_ARCHIVE_INSIDE)
            ? try next.archiveMutationIdentity() : nil
        // The route's texts, read before anything changes (out of memory
        // leaves the pane as it was).
        let previousArchive = folder == nil ? "" : try route.text(ZPF_ROUTE_ARCHIVE)
        let nextPath = try reached.text(ZPF_ROUTE_PATH)
        let nextAddress = try reached.text(ZPF_ROUTE_ADDRESS)
        let nextTitle = try reached.text(ZPF_ROUTE_TITLE)
        let archive = try reached.text(ZPF_ROUTE_ARCHIVE)
        defer { stateChanged?() }
        try route.adopt(reached)
        archiveMutation = nextMutation
        flatView = nextFlat
        treeShown = nextTree
        folder = next
        metadata = nextMeta
        catalog = nextCatalog
        panelView = nextView
        table.cancelPendingOpen()
        filesystemIcons = provider == .signed(ZPFM_PROVIDER_FS)
        path = nextPath
        routeAddress = nextAddress
        routeTitle = nextTitle
        parentPath = parent.isEmpty ? nil : parent
        rows = nextRows
        dots = nextDots
        // As upstream's RefreshListCtrl: Auto Refresh leaves the box, and any
        // text being typed in it, alone.
        if visit { pathField.stringValue = addressText }
        up.isEnabled = parentPath != nil
        projecting = true
        configureColumns(catalog, nextColumns)
        showSortIndicator()
        table.reloadData()
        if !listMode.table { icons.refresh() }
        projecting = false
        // Every listing, Refresh's, Flat View's and Tree view's alike, says
        // why its folder is empty when it could not be listed
        // (zpf_navigation_unlisted), as Qt's and GTK's.
        let unlisted = next.unlisted
        staleWarning =
            unlisted == 0
            ? "" : frontendText(ZPF_FRONTEND_TEXT_OPEN, path, L(String(cString: zpfm_strerror(unlisted))))
        try syncSelection()
        let placesError =
            recordPlaces ? recordPlaceVisit(visit ? ZPF_ROUTE_VISIT_LISTED : ZPF_ROUTE_VISIT_TIMER) : nil
        // Publish the visit before arming the new watch; settings may
        // themselves live in the folder shown.
        rebuildWatches()
        if let placesError { showError(placesError) }
        // As upstream's panel does once it has opened an archive, say what
        // could not be opened inside it; not again while it stays open.
        if !archive.isEmpty, archive != previousArchive, !previousArchive.hasPrefix(archive + "/") {
            let text = next.openErrors
            if !text.isEmpty { NativeOpenErrors.show(text) }
        }
    }
    /// Leaving nested archives asks, innermost first, as upstream asks when it
    /// closes a level (NativeArchiveLevels). The core releases a level when the
    /// pane no longer shows it, discarding a modified copy the user did not
    /// update (zpf_route_leave). A plan that cannot go on (out of memory)
    /// throws: the levels not yet left stay as they were, and the move or
    /// the close that leaves them stops.
    func leaveArchiveLevels(_ count: Int) throws {
        guard let route, count > 0 else { return }
        try NativeArchiveLevels.leave(route, count: count)
    }
    /// Every level the pane shows, as when it closes.
    func leaveAllArchiveLevels() throws { try leaveArchiveLevels(route?.depth ?? 0) }
    /// Sets the setting where the pane is and shows the folder again, as
    /// upstream's ChangeFlatMode; in Volumes, which lists nothing flat, only
    /// the setting changes. A folder that cannot be shown so keeps the
    /// setting as it was, and throws.
    func setFlatView(_ enabled: Bool) throws {
        guard canFlatView, let folder, let route else {
            throw SettingsFailure(message: L("Flat View is unavailable here."))
        }
        var next = flatSettings
        if route.flatSetting(&next) != enabled { _ = route.flatSetting(&next, toggle: true) }
        if path == "zpfm:volumes" {
            flatSettings = next
            stateChanged?()
            return
        }
        try move(.refresh(flat: next), shown: path, state: try folder.displayState())
        flatSettings = next
    }
    func numberOfRows(in tableView: NSTableView) -> Int { displayCount }
    func tableView(_ tableView: NSTableView, rowViewForRow row: Int) -> NSTableRowView? {
        let view = PaneRowView()
        view.marked = item(at: row).map { markedItems.contains($0.id) } ?? false
        return view
    }
    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        // "..": its name and a folder's icon in Name, the rest empty
        // (PanelListNotify.cpp).
        guard let item = displayed(row) else { return nil }
        let field = catalog.first { key($0.id) == tableColumn?.identifier.rawValue }
        let value = field.flatMap { item.value($0.id) } ?? ""
        let cell = NSTableCellView()
        let label = NSTextField(labelWithString: value)
        label.textColor = textColor(row)
        label.baseWritingDirection = .leftToRight
        label.lineBreakMode = .byTruncatingTail
        label.toolTip = value
        label.translatesAutoresizingMaskIntoConstraints = false
        cell.addSubview(label)
        cell.textField = label
        var leading = cell.leadingAnchor
        if field?.id == ZPF_META_Name {
            // Tree view: the name indented by its depth, with AppKit's
            // disclosure triangle on a folder that expands, as an outline
            // view's; ".." stays first, above the tree, with none.
            var indent: CGFloat = 2
            if treeShown {
                let level = CGFloat(max(item.depth, 0))
                if item.treeFlags & ZPF_TREE_EXPANDABLE != 0 {
                    let disclosure = NSButton(
                        title: "", target: self, action: #selector(disclosureClicked(_:)))
                    disclosure.bezelStyle = .disclosure
                    disclosure.setButtonType(.pushOnPushOff)
                    disclosure.state = item.treeFlags & ZPF_TREE_EXPANDED != 0 ? .on : .off
                    disclosure.refusesFirstResponder = true
                    disclosure.identifier = NSUserInterfaceItemIdentifier("disclosure")
                    disclosure.tag = row
                    disclosure.translatesAutoresizingMaskIntoConstraints = false
                    cell.addSubview(disclosure)
                    NSLayoutConstraint.activate([
                        disclosure.leadingAnchor.constraint(
                            equalTo: cell.leadingAnchor, constant: level * Self.treeIndentation),
                        disclosure.centerYAnchor.constraint(equalTo: cell.centerYAnchor),
                        disclosure.widthAnchor.constraint(equalToConstant: Self.treeIndentation)
                    ])
                }
                indent = (level + 1) * Self.treeIndentation + 2
            }
            let icon = NSImageView()
            icon.image =
                (isParent(row) ? PaneIconRequest.generic(folder: true) : iconRequest(for: item)).image
            icon.translatesAutoresizingMaskIntoConstraints = false
            cell.addSubview(icon)
            cell.imageView = icon
            NSLayoutConstraint.activate([
                icon.leadingAnchor.constraint(equalTo: cell.leadingAnchor, constant: indent),
                icon.centerYAnchor.constraint(equalTo: cell.centerYAnchor),
                icon.widthAnchor.constraint(equalToConstant: 16),
                icon.heightAnchor.constraint(equalToConstant: 16)
            ])
            leading = icon.trailingAnchor
        }
        NSLayoutConstraint.activate([
            label.leadingAnchor.constraint(equalTo: leading, constant: 4),
            label.trailingAnchor.constraint(equalTo: cell.trailingAnchor, constant: -4),
            label.centerYAnchor.constraint(equalTo: cell.centerYAnchor)
        ])
        if field?.id == ZPF_META_Size || field?.id == ZPF_META_PackSize { label.alignment = .right }
        return cell
    }
    /// One level's indentation in Tree view, as an outline view's.
    static let treeIndentation: CGFloat = 16
    /// A disclosure triangle pressed: its folder expands or collapses, with
    /// Option everything below it.
    @objc func disclosureClicked(_ sender: NSButton) {
        activate?()
        view.window?.makeFirstResponder(table)
        guard let item = item(at: sender.tag) else { return }
        changeTree(
            row: sender.tag, expand: item.treeFlags & ZPF_TREE_EXPANDED == 0,
            all: NSApp.currentEvent?.modifierFlags.contains(.option) == true)
    }
    /// A header click: upstream's rule decides the direction, not the
    /// descriptor AppKit flipped (performSort).
    func tableView(_ tableView: NSTableView, sortDescriptorsDidChange oldDescriptors: [NSSortDescriptor]) {
        guard !restoringSort, let descriptor = table.sortDescriptors.first, folder != nil,
            let id = descriptor.key == key(ZPF_META_NoProperty)
                ? ZPF_META_NoProperty : catalog.first(where: { key($0.id) == descriptor.key })?.id
        else { return }
        guard canSort(id) else {
            showSortIndicator()
            showError(frontendText(ZPF_FRONTEND_TEXT_SORT, resultText(ZPFM_ERR_NOT_SUPPORTED)))
            return
        }
        performSort(id)
    }
}
