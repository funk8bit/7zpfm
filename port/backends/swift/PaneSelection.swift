import AppKit
import CZpfm
import UniformTypeIdentifiers
import Zpfm

// The pane's selection and status line: the marks and focus the core keeps, as
// the list shows them, and the parts of the status line.
@MainActor extension PaneController {
    func selectType(_ select: Bool) {
        do {
            try folder?.selectType(select: select, alternative: table.alternativeSelection)
            try syncSelection()
        } catch { showError(L("Cannot select by type: %1", errorText(error))) }
    }
    func refreshArchiveStatus() {
        let provider = try? folder?.property(ZPFM_FOLDER_PROP_PROVIDER)
        archiveViewStatus.isHidden =
            provider != .signed(ZPFM_PROVIDER_ARCHIVE_ROOT)
            && provider != .signed(ZPFM_PROVIDER_ARCHIVE_INSIDE)
    }
    func showError(_ message: String) {
        status.textColor = .systemRed
        let visible =
            settingsWarning.isEmpty || message.contains(settingsWarning)
            ? message : settingsWarning + " " + message
        status.stringValue = visible
        status.toolTip = visible
    }
    func selection(_ kind: Int64) throws -> Set<Int64> { try folder?.selection(kind) ?? [] }
    func syncSelection() throws {
        defer { stateChanged?() }
        refreshArchiveStatus()
        guard let folder else { return }
        defer { requestSpace() }
        // The table shows the OS selection, as upstream's list; in alternative
        // selection mode the marks are tinted (upstream's OnCustomDraw), and the
        // separate outline shows keyboard focus.
        let marked = try folder.selection(ZPFM_SEL_OS)
        markedItems = table.alternativeSelection ? try folder.selection(ZPFM_SEL_MARKED) : []
        let focus = try folder.focus()
        let parent = dots ? folder.parentState() : (focused: false, selected: false)
        let shift = dots ? 1 : 0
        focusedRow = parent.focused ? 0 : rows.firstIndex { $0.id == focus }.map { $0 + shift } ?? -1
        var selectedRows = IndexSet(rows.indices.filter { marked.contains(rows[$0].id) }.map { $0 + shift })
        if parent.selected { selectedRows.insert(0) }
        projecting = true
        table.selectRowIndexes(selectedRows, byExtendingSelection: false)
        projecting = false
        table.enumerateAvailableRowViews { view, row in
            (view as? PaneRowView)?.marked = item(at: row).map { markedItems.contains($0.id) } ?? false
            let color = textColor(row)
            for column in 0..<view.numberOfColumns {
                (view.view(atColumn: column) as? NSTableCellView)?.textField?.textColor = color
            }
        }
        table.needsDisplay = true
        if !listMode.table { icons.sync() }
        // The parts upstream's Refresh_StatusBar shows (zpf_display_status) and
        // the words around them (zpf_display_status_text): the count, the
        // operated items' size, and the focused item's size and time to the
        // second while anything is selected. A refresh's warning stays in the
        // count's place, as Qt's, and a read that failed is said after it,
        // out of memory as such (the operated items size it), the size labels
        // empty; the selection stands.
        var parts: ZpfDisplayStatus?
        var failure = ""
        do { parts = try folder.displayStatus() } catch {
            failure = frontendText(ZPF_FRONTEND_TEXT_UPDATE_DISPLAY, errorText(error))
        }
        let warning =
            refreshWarning.isEmpty
            ? settingsWarning
            : settingsWarning.isEmpty || refreshWarning.contains(settingsWarning)
                ? refreshWarning : settingsWarning + " " + refreshWarning
        let said = [warning, failure].filter { !$0.isEmpty }.joined(separator: " ")
        status.textColor = said.isEmpty ? .secondaryLabelColor : .systemRed
        status.stringValue = displayStatusText(parts, ZPF_DISPLAY_STATUS_COUNT, warning: said)
        status.toolTip = status.stringValue
        selectedSize.stringValue = parts.map { displayStatusText($0, ZPF_DISPLAY_STATUS_SIZE) } ?? ""
        focusedSize.stringValue = parts.map { $0.focused != 0 ? Self.grouped($0.focused_size) : "" } ?? ""
        focusedTime.stringValue = parts.map { $0.focused != 0 ? date($0.focused_time, level: 2) : "" } ?? ""
        for label in [selectedSize, focusedSize, focusedTime] { label.toolTip = label.stringValue }
    }
    /// Asks for the free-space line of the path the core gives
    /// (zpf_space_path); another path's line goes until this one's read
    /// returns.
    private func requestSpace() {
        let next = folder.map { route?.spacePath($0) ?? "" } ?? ""
        if next != capacityPath {
            capacityPath = next
            capacity.stringValue = ""
        }
        capacityReader.request(next)
    }
    /// Every mark cleared, as a command clears what it acted on (upstream's
    /// KillSelection): in Tree view the hidden items' too.
    func clearMarks() {
        do {
            try folder?.clearMarks(alternative: table.alternativeSelection)
            try syncSelection()
        } catch { showError(L("Cannot select: %1", errorText(error))) }
    }
    func applySelection(_ op: Int64, argument: Int64 = 0) {
        guard Engine.capabilities & ZPFM_CAP_SELECTION != 0 else {
            showError(L("Selection unavailable"))
            return
        }
        do {
            if op == ZPFM_SEL_OP_SELECT_ALL || op == ZPFM_SEL_OP_INVERT {
                try folder?.marks(op, argument, alternative: table.alternativeSelection)
            } else {
                try folder?.select(op, argument)
            }
            try syncSelection()
        } catch { showError(L("Cannot select: %1", errorText(error))) }
    }
    /// A table row selected as a click selects it.
    func selectRow(_ index: Int, op: Int64 = ZPFM_SEL_OP_CLICK) {
        if isParent(index) {
            pressRow(index, [])
        } else {
            guard let item = item(at: index) else { return }
            if table.alternativeSelection && (op == ZPFM_SEL_OP_CLICK || op == ZPFM_SEL_OP_MOVE) {
                guard let folder else { return }
                do {
                    try folder.moveFocusOnly(item.id)
                    try syncSelection()
                } catch { showError(frontendText(ZPF_FRONTEND_TEXT_MOVE_FOCUS, errorText(error))) }
            } else {
                applySelection(op, argument: item.id)
            }
        }
        if listMode.table { table.scrollRowToVisible(index) } else { icons.reveal(index) }
    }
    func selectMask(_ mask: String, select: Bool) {
        do {
            try folder?.selectMask(mask, select: select, alternative: table.alternativeSelection)
            try syncSelection()
        } catch { showError(L("Cannot select: %1", errorText(error))) }
    }
    func tableViewSelectionDidChange(_ notification: Notification) {
        // Accessibility or a programmatic selection, the icon view's too: the
        // rows the list selects, ".." included, as upstream's OnItemChanged
        // takes them (zpf_display_native): the marks follow outside
        // alternative selection mode; the focus and the anchor stay.
        guard !projecting, let folder else { return }
        do {
            try folder.displayNative(
                table.selectedRowIndexes.map { Int64($0) }, alternative: table.alternativeSelection)
            try syncSelection()
        } catch { showError(L("Cannot select: %1", errorText(error))) }
    }
    /// A left press on a display row, or -1 for blank space and, with Full row
    /// select off, a cell outside Name, as upstream's list takes it
    /// (zpf_display_press).
    /// Whether a row is selected as the pointer rests on it.
    var hovers: Bool { table.singleClick && nameEdit == nil }
    /// The row the pointer rests on, as a click on it, and with nothing held
    /// as a right press, which keeps a selection the row is in and changes no
    /// mark.
    func hoverRow(_ index: Int, _ flags: NSEvent.ModifierFlags) {
        if !table.alternativeSelection, !flags.isDisjoint(with: [.shift, .command, .control]) {
            pressRow(index, flags)
            return
        }
        if !table.selectedRowIndexes.contains(index) { selectRow(index) }
    }
    func pressRow(_ index: Int, _ flags: NSEvent.ModifierFlags) {
        guard let folder else { return }
        var modifiers: Int64 = 0
        if flags.contains(.shift) { modifiers |= ZPF_KEY_SHIFT }
        if flags.contains(.command) || flags.contains(.control) { modifiers |= ZPF_KEY_CTRL }
        do {
            try folder.displayPress(Int64(index), modifiers, alternative: table.alternativeSelection)
            try syncSelection()
        } catch { showError(L("Cannot select: %1", errorText(error))) }
    }
    /// Upstream's colours (OnCustomDraw), worked out again whenever the marks
    /// or the selection change: a deleted item in red, black on a marked
    /// row's tint, the system's otherwise (a selected row's included).
    func textColor(_ row: Int) -> NSColor {
        guard let item = item(at: row) else { return .labelColor }
        if item.deleted { return NSColor(red: 1, green: 0, blue: 0, alpha: 1) }
        if markedItems.contains(item.id) && !table.selectedRowIndexes.contains(row) { return .black }
        return .labelColor
    }
}
