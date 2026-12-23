import AppKit
import CZpfm
import UniformTypeIdentifiers
import Zpfm

// The pane's keys and its path box: the list's keys, the path box and its
// list, Up, and a row's activation.
@MainActor extension PaneController {
    func handleKey(_ event: NSEvent) -> Bool {
        // The list's keys of the core's table (NativeKeys); the list control's
        // own below (listKey).
        let symbol = NativeKeys.symbol(event) ?? ""
        switch symbol {
        case "ZPF_CONTEXT_MENU": return contextKey(event)
        case "IDM_SELECT_ALL": applySelection(ZPFM_SEL_OP_SELECT_ALL, argument: 1)
        case "IDM_DESELECT_ALL": applySelection(ZPFM_SEL_OP_SELECT_ALL, argument: 0)
        case "IDM_VIEW_REFRESH": reload()
        case "ZPF_PATH": focusAddress(drop: false)
        case "IDM_OPEN_INSIDE": openSelection(.inside)
        case "IDM_OPEN_PARENT_FOLDER": goUp()
        // Option (upstream's Alt) with Up, Left or Right: the other pane
        // (OnSetSameFolder, OnSetSubFolder); the focus stays.
        case "ZPF_SAME_FOLDER", "ZPF_SUB_FOLDER": otherPane?(symbol == "ZPF_SUB_FOLDER")
        case "IDM_OPEN": openSelection(.standard)
        case "IDM_OPEN_OUTSIDE": openSelection(.outside)
        case "ZPF_SWITCH_PANEL": switchPane?()
        // Upstream's keys on a PC keyboard: Ctrl+Insert copies and Shift+Insert
        // pastes; neither toggles the selection.
        case "IDM_EDIT_COPY":
            if !NativeFileClipboard.shared.busy && offers({ try transferSource(move: false, smart: false) }) {
                copy(nil)
            }
        case "IDM_EDIT_PASTE":
            if NativeFileClipboard.shared.canPaste(self) { paste(nil) }
        case "IDM_INVERT_SELECTION": applySelection(ZPFM_SEL_OP_INVERT)
        // \ and / (main or keypad) open the root, by the character typed, as
        // upstream's list takes them (Panel.cpp, CMyListView: WM_CHAR).
        case "IDM_OPEN_ROOT_FOLDER": navigate("zpfm:volumes")
        default:
            // Insert with Option, or with more than one modifier, does nothing.
            if event.keyCode == 114 && !event.modifierFlags.intersection([.control, .shift, .option]).isEmpty
            {
                return true
            }
            return listKey(event)
        }
        return true
    }
    /// Shift itself going down (key codes 56 and 60, the left and the right
    /// one) ends alternative selection mode's run, as upstream's VK_SHIFT
    /// (zpf_display_key).
    func shiftChanged(_ event: NSEvent) {
        guard table.alternativeSelection, event.keyCode == 56 || event.keyCode == 60,
            event.modifierFlags.contains(.shift), let folder
        else { return }
        var geometry = ZpfListGeometry()
        geometry.struct_size = Int64(MemoryLayout<ZpfListGeometry>.size)
        do { _ = try folder.displayKey(ZPF_KEY_SHIFT_PRESSED, 0, geometry) } catch {
            showError(L("Cannot select: %1", errorText(error)))
        }
    }
    /// A key on the list, as upstream's list control takes it
    /// (zpf_display_key): the arrows, Home, End, PageUp, PageDown, Space and
    /// Insert, with what the view shows.
    private func listKey(_ event: NSEvent) -> Bool {
        let keys: [UInt16: Int64] = [
            126: ZPF_KEY_UP, 125: ZPF_KEY_DOWN, 123: ZPF_KEY_LEFT, 124: ZPF_KEY_RIGHT, 115: ZPF_KEY_HOME,
            119: ZPF_KEY_END, 116: ZPF_KEY_PAGE_UP, 121: ZPF_KEY_PAGE_DOWN, 49: ZPF_KEY_SPACE,
            114: ZPF_KEY_INSERT
        ]
        guard let key = keys[event.keyCode], let folder else { return false }
        var modifiers: Int64 = 0
        if event.modifierFlags.contains(.shift) { modifiers |= ZPF_KEY_SHIFT }
        // Upstream's Ctrl with a move key (the focus moves alone) is
        // Option+Command, and its Ctrl+Space (the toggle) Option+Space: macOS
        // keeps Control with the arrows (Mission Control, Spaces) and Command
        // with Space (Spotlight) for itself (DIVERGENCES.md). Control, and
        // Command with Space, still count where the system leaves them;
        // Command alone with a move key is the key alone, as a Mac's lists
        // take it.
        let flags = event.modifierFlags
        let ctrl =
            flags.contains(.control)
            || (key == ZPF_KEY_SPACE
                ? flags.contains(.command) || flags.contains(.option)
                : flags.isSuperset(of: [.option, .command]))
        if ctrl { modifiers |= ZPF_KEY_CTRL }
        var geometry = ZpfListGeometry()
        geometry.struct_size = Int64(MemoryLayout<ZpfListGeometry>.size)
        geometry.mode = Int64(listMode.rawValue)
        geometry.stride = listMode.table ? 1 : Int64(icons.stride)
        geometry.page = Int64(icons.page)
        geometry.rtl = view.userInterfaceLayoutDirection == .rightToLeft ? 1 : 0
        geometry.alternative = table.alternativeSelection ? 1 : 0
        if listMode.table {
            // The first and last fully visible rows.
            let visible = table.visibleRect, range = table.rows(in: visible)
            var first = range.location, last = range.location + range.length - 1
            if first < last && !visible.contains(table.rect(ofRow: first)) { first += 1 }
            if last > first && !visible.contains(table.rect(ofRow: last)) { last -= 1 }
            geometry.first = Int64(first)
            geometry.last = Int64(last)
        }
        // In Tree view Right and Left expand and collapse, go in and up
        // (zpf_tree_key), listing a folder as an expansion does.
        if treeShown && (key == ZPF_KEY_LEFT || key == ZPF_KEY_RIGHT) {
            // A focus that cannot be read is said; the key changes nothing.
            let name: String
            do { name = try focusedName } catch {
                showError(L("Cannot select: %1", errorText(error)))
                return true
            }
            // Only a collapsed folder focused is listed (expanded) by a key.
            let collapsed = item(at: focusedRow).map {
                $0.treeFlags & ZPF_TREE_EXPANDABLE != 0 && $0.treeFlags & ZPF_TREE_EXPANDED == 0
            }
            let show = changeTree(name, lists: collapsed ?? false) { cancel, data in
                try tree?.key(folder, key, modifiers, geometry, cancel: cancel, data: data) ?? -1
            }
            if let show, (0..<displayCount).contains(Int(show)) { table.scrollRowToVisible(Int(show)) }
            return true
        }
        do {
            guard let show = try folder.displayKey(key, modifiers, geometry) else { return false }
            try syncSelection()
            if (0..<displayCount).contains(Int(show)) {
                if listMode.table {
                    table.scrollRowToVisible(Int(show))
                } else {
                    icons.reveal(Int(show))
                }
            }
        } catch { showError(L("Cannot select: %1", errorText(error))) }
        return true
    }
    /// Return in the path box: what is typed opens as upstream's
    /// BindToPathAndRefresh opens it (text that is no absolute path leaves
    /// Volumes shown: the core).
    @objc func go() {
        guard !pickPending else { return }
        activate?()
        openAddress(pathField.stringValue)
    }
    /// A path typed or picked: the list takes the focus once it opens; the box
    /// shows the folder shown either way.
    func openAddress(_ path: String) {
        if navigate(path, reach: ZPF_NAVIGATION_NEAREST) { view.window?.makeFirstResponder(fileView) }
    }
    /// The path box takes the focus, its text selected, and with drop its list
    /// drops down (upstream's SetFocusToPath: Option+F1, Option+F2).
    func focusAddress(drop: Bool) {
        view.window?.makeFirstResponder(pathField)
        if drop { pathField.cell?.setAccessibilityExpanded(true) }
    }
    func comboBoxWillPopUp(_ notification: Notification) {
        guard notification.object as? NSComboBox === pathField else { return }
        textBeforeList = pathField.stringValue
        var entries: [(kind: Int64, indent: Int, label: String, path: String)] = []
        do {
            let list = try (route ?? Route()).addressList()
            entries = list.entries
            if list.volumes != ZPFM_OK {
                showError(
                    frontendText(
                        ZPF_FRONTEND_TEXT_OPEN, frontendText(ZPF_FRONTEND_TEXT_VOLUMES),
                        resultText(list.volumes)))
            }
        } catch {
            showError(
                frontendText(
                    ZPF_FRONTEND_TEXT_OPEN, frontendText(ZPF_FRONTEND_TEXT_VOLUMES), errorText(error)))
        }
        pathField.removeAllItems()
        // Each entry one indent deeper than the one above, two spaces each, as
        // upstream's list without icons.
        pathField.addItems(
            withObjectValues: entries.map { entry in
                String(repeating: "  ", count: entry.indent) + entry.label
            })
        addressPaths = entries.map(\.path)
        pathField.stringValue = textBeforeList
    }
    func comboBoxWillDismiss(_ notification: Notification) {
        guard notification.object as? NSComboBox === pathField else { return }
        // What closed the list: Return, Enter or a click in the list (its own
        // window, a child of the pane's) picks the entry chosen, as upstream's
        // CBN_SELENDOK; Escape or a click elsewhere does not.
        let index = pathField.indexOfSelectedItem
        var picked: String?
        if addressPaths.indices.contains(index), let event = NSApp.currentEvent {
            switch event.type {
            case .keyDown:
                if event.keyCode == 36 || event.keyCode == 76 { picked = addressPaths[index] }
            case .leftMouseDown, .leftMouseUp:
                let list = event.window
                if list != nil, view.window?.childWindows?.contains(where: { $0 === list }) == true {
                    picked = addressPaths[index]
                }
            default: break
            }
        }
        if picked == nil { pathField.stringValue = textBeforeList }
        pickPending = picked != nil
        DispatchQueue.main.async { [weak self] in
            guard let self else { return }
            if let picked {
                pickPending = false
                activate?()
                openAddress(picked)
            }
            guard pathField.cell?.isAccessibilityExpanded() != true else { return }
            let text = pathField.stringValue
            pathField.removeAllItems()
            addressPaths = []
            pathField.stringValue = text
        }
    }
    /// Upstream's keys in the box (CMyComboBoxEdit::OnMessage): Escape puts the
    /// address back and returns to the list, Tab returns to this pane's list.
    /// While the list is open they are the list's.
    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        guard control === pathField, pathField.cell?.isAccessibilityExpanded() != true else { return false }
        switch selector {
        case #selector(NSResponder.cancelOperation(_:)):
            pathField.stringValue = addressText
            view.window?.makeFirstResponder(fileView)
            return true
        case #selector(NSResponder.insertTab(_:)), #selector(NSResponder.insertBacktab(_:)):
            view.window?.makeFirstResponder(fileView)
            return true
        default:
            return false
        }
    }
    /// Up, as upstream's OpenParentFolder: the item it leaves is focused.
    @objc func goUp() {
        activate?()
        guard let parentPath, let route else { return }
        do {
            let focus = try route.text(ZPF_ROUTE_UP_FOCUS)
            try move(
                .parent(flat: flatSettings), shown: parentPath,
                state: try DisplayState.named(focus, alternative: table.alternativeSelection))
        } catch {
            pathField.stringValue = addressText
            // Cancel in the listing's window says nothing.
            if !NativeOpenFailure.cancelled(error) {
                showError(frontendText(ZPF_FRONTEND_TEXT_OPEN, parentPath, errorText(error)))
            }
        }
    }
    func openRow(_ index: Int) {
        guard (0..<displayCount).contains(index) else { return }
        table.cancelPendingOpen()
        // Mouse dispatch already projected its selection. Direct row activation
        // also establishes focus, without clearing an existing operated set; a
        // focused row that is not selected (a fresh listing's) is selected.
        if focusedRow != index || !table.selectedRowIndexes.contains(index) {
            selectRow(index, op: ZPFM_SEL_OP_MOVE)
        }
        openSelection(.standard)
    }
}

/// The core's key table (zpf_key_layout_row) as macOS takes it: each row's
/// macOS key in the table's words ("Shift+Ctrl+F3"), Ctrl being Command and
/// Control the Control key.
@MainActor enum NativeKeys {
    struct Key: Equatable, Sendable {
        let name: String
        let modifiers: NSEvent.ModifierFlags
    }
    struct Row: Sendable {
        let key: Key
        let symbol: String
        let flags: Int64
        /// The modifiers the key may be held with too (mac_also).
        let also: NSEvent.ModifierFlags
    }
    static let rows: [Row] = (0..<zpf_key_layout_count()).compactMap { index in
        var row = ZpfKeyRow()
        guard zpf_key_layout_row(index, &row) == ZPFM_OK, let mac = row.mac, let symbol = row.symbol,
            let key = parse(String(cString: mac))
        else { return nil }
        let also = row.mac_also.flatMap { modifiers(String(cString: $0)) } ?? []
        return Row(key: key, symbol: String(cString: symbol), flags: row.flags, also: also)
    }
    /// The words' key: the name after the last "+" ("+" itself in "Alt++"); a
    /// numpad key in the menu's words ("Shift+[Grey +]") named "Grey+".
    static func parse(_ words: String) -> Key? {
        guard !words.isEmpty else { return nil }
        if let grey = words.range(of: "Grey") {
            guard let character = words[grey.upperBound...].first(where: { "+-*".contains($0) }),
                let held = modifiers(words[..<grey.lowerBound].replacingOccurrences(of: "[", with: ""))
            else { return nil }
            return Key(name: "Grey" + String(character), modifiers: held)
        }
        var parts = words.components(separatedBy: "+")
        var name = parts.removeLast()
        if name.isEmpty, parts.last == "" {
            parts.removeLast()
            name = "+"
        }
        guard let held = modifiers(parts.joined(separator: "+")) else { return nil }
        return Key(name: name, modifiers: held)
    }
    /// "Shift+Ctrl" as modifiers ("" none), nil for a word that names none.
    static func modifiers(_ words: String) -> NSEvent.ModifierFlags? {
        var result: NSEvent.ModifierFlags = []
        for part in words.split(separator: "+") {
            switch part {
            case "Shift": result.insert(.shift)
            case "Ctrl": result.insert(.command)
            case "Control": result.insert(.control)
            case "Alt": result.insert(.option)
            default: return nil
            }
        }
        return result
    }
    /// The keys a press may be: a named key with its modifiers; a character
    /// with Command or Control as the key gives it, any other as it is typed;
    /// the numpad's + - and * its Grey key first.
    nonisolated static func keys(_ event: NSEvent) -> [Key] {
        let names: [UInt16: String] = [
            36: "Enter", 76: "Enter", 48: "Tab", 51: "Backspace", 117: "Del", 114: "Ins", 116: "PgUp",
            121: "PgDn",
            126: "Up", 125: "Down", 123: "Left", 124: "Right", 122: "F1", 120: "F2", 99: "F3", 118: "F4",
            96: "F5",
            97: "F6", 98: "F7", 100: "F8", 101: "F9", 109: "F10", 103: "F11", 111: "F12"
        ]
        // A function key by its character too, as AppKit's own matching
        // takes it (an event made with no key code).
        let scalar = event.charactersIgnoringModifiers?.unicodeScalars.first.map { Int($0.value) } ?? 0
        let functions: [Int: String] = [
            NSDeleteFunctionKey: "Del", NSPageUpFunctionKey: "PgUp", NSPageDownFunctionKey: "PgDn",
            NSUpArrowFunctionKey: "Up", NSDownArrowFunctionKey: "Down", NSLeftArrowFunctionKey: "Left",
            NSRightArrowFunctionKey: "Right", NSHelpFunctionKey: "Ins", NSInsertFunctionKey: "Ins"
        ]
        let function =
            (NSF1FunctionKey...NSF12FunctionKey).contains(scalar)
            ? "F\(scalar - NSF1FunctionKey + 1)" : functions[scalar]
        let modifiers = event.modifierFlags.intersection([.shift, .control, .option, .command])
        if let name = names[event.keyCode] ?? function { return [Key(name: name, modifiers: modifiers)] }
        let command = !modifiers.isDisjoint(with: [.command, .control])
        guard let typed = command ? event.charactersIgnoringModifiers : event.characters, typed.count == 1
        else { return [] }
        let key = Key(name: typed.uppercased(), modifiers: command ? modifiers : [])
        if event.modifierFlags.contains(.numericPad), "+-*".contains(typed) {
            return [Key(name: "Grey" + typed, modifiers: modifiers), key]
        }
        return [key]
    }
    /// The row that writes the key, or else one whose key it is held with
    /// modifiers the row allows too.
    static func row(_ key: Key) -> Row? {
        rows.first { $0.key == key }
            ?? rows.first {
                $0.key.name == key.name && key.modifiers.isSuperset(of: $0.key.modifiers)
                    && $0.also.isSuperset(of: key.modifiers.subtracting($0.key.modifiers))
            }
    }
    static func row(_ keys: [Key]) -> Row? { keys.lazy.compactMap { row($0) }.first }
    static func symbol(_ event: NSEvent) -> String? { row(keys(event))?.symbol }
    /// A menu item's key equivalent and modifiers (ZPF_KEY_ROW_MAC_MENU), none
    /// when the table gives the command none.
    static func menuKey(_ symbol: String) -> (String, NSEvent.ModifierFlags) {
        guard let row = rows.first(where: { $0.symbol == symbol && $0.flags & ZPF_KEY_ROW_MAC_MENU != 0 })
        else { return ("", []) }
        let name = row.key.name
        let functions: [String: Int] = [
            "Del": NSDeleteFunctionKey, "PgUp": NSPageUpFunctionKey, "PgDn": NSPageDownFunctionKey,
            "Up": NSUpArrowFunctionKey, "Down": NSDownArrowFunctionKey, "Left": NSLeftArrowFunctionKey,
            "Right": NSRightArrowFunctionKey, "Ins": NSInsertFunctionKey
        ]
        let fKey =
            name.count > 1 && name.hasPrefix("F")
            ? Int(name.dropFirst()).map { NSF1FunctionKey + $0 - 1 } : nil
        let key =
            name == "Enter"
            ? "\r"
            : name == "Tab"
                ? "\t"
                : name == "Backspace"
                    ? "\u{8}"
                    : (functions[name] ?? fKey).flatMap { UnicodeScalar($0) }.map { String($0) }
                        ?? name.lowercased()
        return (key, row.key.modifiers)
    }
}
