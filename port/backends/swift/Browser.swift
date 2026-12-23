import AppKit
import CZpfm
import UniformTypeIdentifiers
import Zpfm

/// One frame toolbar above one or two independently owned panes/status bars.
@MainActor final class BrowserController: NSViewController {
    let panes: [PaneController]
    let split = NativeSplitView(frame: .zero)
    private(set) var activeIndex = 0
    private(set) var twoPanels = false
    private(set) var operationButtons: [NSButton] = []
    var active: PaneController { panes[activeIndex] }
    var mailServiceFactory: () -> NSSharingService? = { NSSharingService(named: .composeEmail) }
    /// Says why the path 7zpfm was opened with did not open.
    var launchFailure: @MainActor (String) -> Void = NativeStart.alert
    var contextFileMenu: NSMenu?
    /// How many 7-Zip entries the File menu starts with (insertSevenZip).
    var fileSevenZipCount = 0
    /// The File menu's items by upstream's command symbol (IDM_*).
    private(set) var fileMenuItems: [String: NSMenuItem] = [:]
    private let toolbar = NSStackView()
    private var toolbarHeight: NSLayoutConstraint?
    var archiveToolbar = true
    var standardToolbar = true
    var buttonText = true
    var largeButtons = false
    /// The window's frame as it was before it was zoomed, its normal one
    /// (upstream's rcNormalPosition), saved while it stays zoomed (saveSession).
    var normalFrame: NSRect?
    private var progressTitle: String?

    init(engine: Engine) {
        panes = [PaneController(engine: engine), PaneController(engine: engine)]
        super.init(nibName: nil, bundle: nil)
        ProgressController.mainTitle = { [weak self] title in
            self?.progressTitle = title
            self?.showTitle()
        }
        // AppDelegate sets the startup size; controller preferences constrain resizing.
        for index in panes.indices {
            panes[index].makeContextMenu = { [weak self] in self?.makePaneContextMenu() ?? NSMenu() }
            panes[index].activate = { [weak self] in self?.activatePane(index) }
            panes[index].stateChanged = { [weak self] in
                self?.updatePropertiesAvailability()
                self?.showTitle()
            }
            panes[index].renameClicked = { [weak self] in
                guard let self else { return }
                mutateName(.rename, in: panes[index], clicked: true)
            }
            panes[index].switchPane = { [weak self] in self?.focusOtherPane() }
            panes[index].otherPane = { [weak self] sub in self?.openInOtherPane(from: index, sub: sub) }
        }
    }
    required init?(coder: NSCoder) { fatalError("Use init()") }
    override func viewDidAppear() {
        super.viewDidAppear()
        // The active pane's list has the focus, as upstream's panel starts
        // with it; never the path box AppKit would choose as the first field.
        view.window?.initialFirstResponder = active.fileView
        view.window?.makeFirstResponder(active.fileView)
        for pane in panes {
            pane.refreshClosed = false
            pane.refreshWatch.observeClose(view.window) { [weak pane] in pane?.closeRefresh() }
            pane.rebuildWatches()
        }
    }
    /// The pane a drop on the window outside the panes goes to, as the core
    /// gives it (zpf_transfer_drop_panel): the focused one, or during a drag
    /// from one pane the other (upstream's TargetPanelIndex).
    private func windowDropPane() -> PaneController {
        let source = NativeFileClipboard.shared.dragSourcePane.flatMap { pane in
            panes.firstIndex(where: { $0 === pane })
        }
        let index = zpf_transfer_drop_panel(
            Int64(panes.firstIndex(where: { $0 === active }) ?? 0),
            source.map { Int64($0) } ?? ZPF_DROP_NO_PANEL,
            twoPanels ? 1 : 0)
        return panes.indices.contains(Int(index)) ? panes[Int(index)] : active
    }
    override func loadView() {
        let root = NativeDropView(frame: NSRect(x: 0, y: 0, width: 1100, height: 650))
        // Files dropped on the window outside the panes make an archive, as
        // upstream's drop on its window.
        root.operation = { [weak self] info in
            guard let self else { return [] }
            return NativeFileClipboard.shared.dragOperation(
                info, pane: self.windowDropPane(), row: -1, area: .window)
        }
        root.perform = { [weak self] info in
            guard let self else { return false }
            return NativeFileClipboard.shared.drop(info, pane: self.windowDropPane(), row: -1, area: .window)
        }
        root.registerForDraggedTypes(NativeFileClipboard.types)
        view = root
        toolbar.orientation = .horizontal
        toolbar.spacing = 4
        toolbarHeight = toolbar.heightAnchor.constraint(equalToConstant: 52)
        toolbarHeight?.isActive = true
        // The buttons' words as the core lays them out for every frontend.
        let titles = (0..<zpf_toolbar_layout_count()).map { index in
            var row = ZpfToolbarRow()
            return zpf_toolbar_layout_row(index, &row) == ZPFM_OK ? L(String(cString: row.words)) : ""
        }
        for (index, title) in titles.enumerated() {
            let button = NSButton(title: title, target: nil, action: nil)
            button.image = NativeToolbarIcons.image(index)
            button.imagePosition = .imageAbove
            button.bezelStyle = .regularSquare
            button.isBordered = false
            button.isEnabled = false
            button.toolTip = L("%1 is unavailable in this macOS preview.", title)
            button.setAccessibilityLabel(title)
            toolbar.addArrangedSubview(button)
            operationButtons.append(button)
        }
        operationButtons[0].target = self
        operationButtons[0].action = #selector(addItems)
        operationButtons[1].target = self
        operationButtons[1].action = #selector(extractItems)
        operationButtons[2].target = self
        operationButtons[2].action = #selector(testArchives)
        operationButtons[3].target = self
        operationButtons[3].action = #selector(copyItems)
        operationButtons[4].target = self
        operationButtons[4].action = #selector(moveItems)
        operationButtons[5].target = self
        operationButtons[5].action = #selector(deleteItems)
        operationButtons[6].target = self
        operationButtons[6].action = #selector(showProperties)
        updatePropertiesAvailability()
        split.isVertical = true
        split.dividerStyle = .thin
        for pane in panes { addChild(pane) }
        split.addArrangedSubview(panes[0].view)
        for child in [toolbar, split] {
            child.translatesAutoresizingMaskIntoConstraints = false
            view.addSubview(child)
        }
        NSLayoutConstraint.activate([
            toolbar.topAnchor.constraint(equalTo: view.topAnchor, constant: 4),
            toolbar.leadingAnchor.constraint(equalTo: view.leadingAnchor, constant: 6),
            toolbar.trailingAnchor.constraint(lessThanOrEqualTo: view.trailingAnchor, constant: -6),
            split.topAnchor.constraint(equalTo: toolbar.bottomAnchor, constant: 4),
            split.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            split.trailingAnchor.constraint(equalTo: view.trailingAnchor),
            split.bottomAnchor.constraint(equalTo: view.bottomAnchor)
        ])
    }
    func start(_ path: String) {
        _ = view
        panes[0].navigate(path)
        panes[1].navigate(path)
        activatePane(0)
        reloadPanelPreferences()
    }
    func activatePane(_ index: Int) {
        guard panes.indices.contains(index), index == activeIndex || twoPanels else { return }
        activeIndex = index
        updatePropertiesAvailability()
        showTitle()
    }
    /// Upstream's title: the active pane's folder, or an operation's while its
    /// window is open. A folder's title is data, already isolated:
    /// nativeSetWindowTitle is for words.
    func showTitle() {
        if let progressTitle {
            nativeSetWindowTitle(view.window, progressTitle)
        } else {
            view.window?.title = active.routeTitle
        }
    }
    /// Both panes, or the active one alone: upstream keeps the focused panel
    /// in one-panel mode (App.cpp), and the layout's current pane is it.
    func applyLayout(twoPanels two: Bool, current: Int) {
        let current = panes.indices.contains(current) ? current : 0
        for pane in panes where pane.view.superview === split {
            split.removeArrangedSubview(pane.view)
            pane.view.removeFromSuperview()
        }
        twoPanels = two
        activeIndex = current
        if two {
            split.addArrangedSubview(panes[0].view)
            split.addArrangedSubview(panes[1].view)
        } else {
            split.addArrangedSubview(panes[current].view)
        }
        updatePropertiesAvailability()
        showTitle()
    }
    /// Tab: the other pane's list; with one pane nothing, as upstream's OnTab.
    func focusOtherPane() {
        guard twoPanels else { return }
        activatePane(1 - activeIndex)
        view.window?.makeFirstResponder(active.fileView)
    }
    /// Option+Up: the other pane opens this pane's folder, as a bookmark opens
    /// (upstream's OnSetSameFolder: BindToPathAndRefresh); Option+Left and
    /// Option+Right: the focused folder (OnSetSubFolder). With one pane
    /// nothing.
    func openInOtherPane(from index: Int, sub: Bool) {
        guard twoPanels, panes.indices.contains(index) else { return }
        let from = panes[index], to = panes[1 - index]
        if sub {
            to.openSubFolder(of: from)
        } else if from.folder != nil {
            to.navigate(from.path, reach: ZPF_NAVIGATION_NEAREST)
        }
    }
    /// F9: the other pane comes back on its side, or goes, leaving the active
    /// pane showing, as upstream's.
    @objc func togglePanels() {
        split.preservingFraction = true
        defer { split.preservingFraction = false }
        twoPanels.toggle()
        let other = panes[1 - activeIndex]
        if twoPanels {
            if activeIndex == 0 {
                split.addArrangedSubview(other.view)
            } else {
                split.insertArrangedSubview(other.view, at: 0)
            }
            view.layoutSubtreeIfNeeded()
            split.applyFraction()
        } else {
            split.removeArrangedSubview(other.view)
            other.view.removeFromSuperview()
        }
        other.setShown(twoPanels)
        view.window?.makeFirstResponder(active.fileView)
    }
    @objc func refresh() { active.reload() }
    @objc func toggleFlatView() {
        do { try active.setFlatView(!active.flatSetting) } catch {
            // Cancel in the listing's window says nothing, as every cancel.
            guard !NativeOpenFailure.cancelled(error) else { return }
            active.showError(L("Cannot change Flat View: %1", errorText(error)))
        }
    }
    @objc func parentFolder() { active.goUp() }
    @objc func root() { active.navigate("zpfm:volumes") }
    @objc func address() { active.focusAddress(drop: false) }
    /// Whether a pane's path box, or a name edited in its list, having the
    /// keyboard focus, keeps a key (its
    /// characters without modifiers, and its modifier flags), a command's key
    /// elsewhere: nil when not (the menus take it), true when the
    /// box types it (a digit with Option), false when it ends there (a
    /// function key other than Help (F1), F9, Folders History (Option+F12),
    /// Option+F1 and Option+F2; a digit with Control). Command keys stay the
    /// menus'.
    func pathBoxKeeps(_ key: String, _ flags: NSEvent.ModifierFlags) -> Bool? {
        guard let editor = view.window?.firstResponder as? NSText,
            let pane = panes.first(where: {
                editor.delegate === $0.pathField || $0.nameEdit.map { editor.delegate === $0.field } == true
            })
        else { return nil }
        let modifiers = flags.intersection([.shift, .control, .option, .command])
        guard !modifiers.contains(.command), let scalar = key.unicodeScalars.first else { return nil }
        // Return (and Enter) ends the typing: not Open's, Open Outside's nor
        // Properties'.
        if key == "\r" || key == "\u{3}" { return true }
        // A name edited keeps every other but the function keys.
        if pane.nameEdit != nil, editor.delegate !== pane.pathField {
            return !(UInt32(NSF1FunctionKey)...UInt32(NSF12FunctionKey)).contains(scalar.value)
        }
        if (0x30...0x39).contains(scalar.value) {
            return modifiers.contains(.control) ? false : modifiers.contains(.option) ? true : nil
        }
        // + - and * are text in the box, not the list's selection keys (the
        // menus' Select..., Deselect..., Invert and by type).
        if key == "+" || key == "-" || key == "*" { return !modifiers.contains(.control) }
        // Forward Delete edits the box, and Control+Z is the box's own, as
        // upstream's box keeps Delete and Ctrl+Z: not Delete's nor Comment's.
        if scalar.value == UInt32(NSDeleteFunctionKey) || (key == "z" && modifiers == .control) {
            return true
        }
        guard (UInt32(NSF1FunctionKey)...UInt32(NSF12FunctionKey)).contains(scalar.value) else { return nil }
        // The window's keys the box passes on (the core's table's
        // ZPF_KEY_ROW_PATH_BOX: Help, F9, Folders History, Option+F1 and F2).
        let number = Int(scalar.value) - Int(NSF1FunctionKey) + 1
        let row = NativeKeys.row(NativeKeys.Key(name: "F\(number)", modifiers: modifiers))
        return (row?.flags ?? 0) & ZPF_KEY_ROW_PATH_BOX != 0 ? nil : false
    }
    /// Option+F1 and Option+F2 (upstream's SetFocusToPath): the left or right
    /// pane's path box, its list dropped down; with one pane the pane shown.
    func focusPath(_ index: Int) {
        let target = twoPanels ? index : activeIndex
        activatePane(target)
        panes[target].focusAddress(drop: true)
    }
    @objc func selectAllItems() { active.applySelection(ZPFM_SEL_OP_SELECT_ALL, argument: 1) }
    @objc func deselectAllItems() { active.applySelection(ZPFM_SEL_OP_SELECT_ALL, argument: 0) }
    @objc func invertSelection() { active.applySelection(ZPFM_SEL_OP_INVERT) }
    @objc func selectPattern(_ sender: NSMenuItem) {
        let alert = NSAlert()
        let selecting = sender.tag == 1
        alert.messageText = selecting ? L("Select") : L("Deselect")
        alert.informativeText = L("Mask:")
        let field = NSTextField(frame: NSRect(x: 0, y: 0, width: 280, height: 24))
        field.stringValue = "*"
        alert.accessoryView = field
        alert.addButton(withTitle: L("OK"))
        alert.addButton(withTitle: L("Cancel")).keyEquivalent = "\u{1b}"
        alert.window.initialFirstResponder = field
        if alert.runModal() == .alertFirstButtonReturn {
            active.selectMask(field.stringValue, select: selecting)
        }
    }
    @objc func toolbarOption(_ sender: NSMenuItem) {
        switch sender.tag {
        case 0: archiveToolbar.toggle()
        case 1: standardToolbar.toggle()
        case 2: largeButtons.toggle()
        default: buttonText.toggle()
        }
        updateToolbar()
        // Saved at once, as upstream's SaveToolbarChanges; one that cannot be
        // saved is kept until 7zpfm closes, and said.
        let result = zpf_toolbars_save(zpfm_settings_set, &toolbarSettings)
        if result != ZPFM_OK {
            active.showError(displayNotSaved("FM/Toolbars", result))
        }
    }
    /// FM/Toolbars in upstream's bits (zpf_toolbars_load).
    var toolbarSettings: ZpfToolbars {
        get {
            ZpfToolbars(
                archive: archiveToolbar ? 1 : 0, standard: standardToolbar ? 1 : 0,
                large: largeButtons ? 1 : 0,
                text: buttonText ? 1 : 0)
        }
        set {
            archiveToolbar = newValue.archive != 0
            standardToolbar = newValue.standard != 0
            largeButtons = newValue.large != 0
            buttonText = newValue.text != 0
        }
    }
    func updateToolbar() {
        toolbarHeight?.constant = largeButtons ? 76 : 52
        for (index, button) in operationButtons.enumerated() {
            button.isHidden = index < 3 ? !archiveToolbar : !standardToolbar
            button.imagePosition = buttonText ? .imageAbove : .imageOnly
            button.image = NativeToolbarIcons.image(index, size: largeButtons ? 48 : 24)
            if #available(macOS 11.0, *) {
                button.controlSize = largeButtons ? .large : .regular
            } else {
                button.controlSize = .regular
            }
        }
    }
    func installMenus(_ menu: NSMenu) {
        (menu as? BrowserMenu)?.browser = self
        func item(
            _ title: String, _ action: Selector, _ key: String = "",
            _ modifiers: NSEvent.ModifierFlags = .command
        ) -> NSMenuItem {
            let result = NSMenuItem(title: title, action: action, keyEquivalent: key)
            result.keyEquivalentModifierMask = modifiers
            result.target = self
            return result
        }
        // A command's item, its key the core's table's (NativeKeys).
        func command(_ title: String, _ action: Selector, _ symbol: String) -> NSMenuItem {
            let (key, modifiers) = NativeKeys.menuKey(symbol)
            return item(title, action, key, modifiers)
        }
        let file = NSMenu(title: LM("&File", fallback: "File"))
        contextFileMenu = file
        file.delegate = self
        // The File menu's items by upstream's symbol; added below in upstream's
        // order (IDM_MENU), as the core lays it out for every frontend.
        var fileItems: [String: NSMenuItem] = [:]
        fileItems["IDM_OPEN"] = command(LM("&Open", fallback: "Open"), #selector(openItems), "IDM_OPEN")
        fileItems["IDM_OPEN_INSIDE"] = command(
            LM("Open &Inside", fallback: "Open Inside"), #selector(openInside), "IDM_OPEN_INSIDE")
        fileItems["IDM_OPEN_INSIDE_ONE"] = item(L("Open Inside *"), #selector(openInsideOne))
        fileItems["IDM_OPEN_INSIDE_PARSER"] = item(L("Open Inside #"), #selector(openInsideParser))
        fileItems["IDM_OPEN_OUTSIDE"] = command(
            LM("Open O&utside", fallback: "Open Outside"), #selector(openOutside), "IDM_OPEN_OUTSIDE")
        let add = item(L("Add to Archive…"), #selector(addItems))
        fileItems["ZPF_ADD"] = add
        let extract = item(L("Extract…"), #selector(extractItems))
        extract.toolTip = L(
            "Extract selected filesystem archives or selected members of an open archive. Filesystem directories are unavailable."
        )
        fileItems["ZPF_EXTRACT"] = extract
        for edit in [false, true] {
            let row = command(
                edit ? LM("&Edit", fallback: "Edit") : LM("&View", fallback: "View"),
                edit ? #selector(editFile) : #selector(viewFile), edit ? "IDM_FILE_EDIT" : "IDM_FILE_VIEW")
            row.toolTip = L(
                "Open the focused file with the configured text application. Archive files use a recovery copy and require confirmation before writeback."
            )
            fileItems[edit ? "IDM_FILE_EDIT" : "IDM_FILE_VIEW"] = row
        }
        let diff = NSMenuItem(
            title: LM("Di&ff", fallback: "Diff"), action: #selector(diffFiles), keyEquivalent: "")
        diff.target = self
        diff.toolTip = L(
            "Compare two files using the Diff command in Options > Editor. Archive inputs use recovery copies without writeback."
        )
        fileItems["IDM_DIFF"] = diff
        fileItems["IDM_PROPERTIES"] = command(
            LM("P&roperties", fallback: "Properties"), #selector(showProperties), "IDM_PROPERTIES")
        // Each method titled by its row in upstream's menu (resource.rc, the
        // core's layout), whose label is the core's table's, in the user's
        // language as Qt's and GTK's File menus show them.
        let hashes = NSMenu(title: L("CRC"))
        for method in HashMethod.all {
            let row = item(Self.menuTitle(method.title), #selector(calculateHash(_:)))
            row.representedObject = method.method
            hashes.addItem(row)
        }
        let hashRoot = NSMenuItem(title: L("CRC"), action: nil, keyEquivalent: "")
        hashRoot.submenu = hashes
        fileItems["CRC"] = hashRoot
        for operation in NameMutation.allCases {
            let row = command(operation.title, #selector(mutateName(_:)), operation.symbol)
            row.tag = Int(operation.rawValue)
            row.toolTip =
                operation == .file
                ? L("Filesystem folders only.")
                : L("Available in filesystem folders and writable archive contexts supported by the core.")
            fileItems[operation.symbol] = row
        }
        let link = item(LM("&Link...", fallback: "Link…"), #selector(createLink))
        link.toolTip = L(
            "Create a symbolic or hard link from one filesystem item. Existing destinations are never replaced; archive and Volumes contexts are unavailable."
        )
        fileItems["IDM_LINK"] = link
        // Alternate streams are not supported (docs/limitations.md): shown
        // disabled, as on Linux.
        fileItems["IDM_ALT_STREAMS"] = NSMenuItem(
            title: LM("&Alternate streams", fallback: "Alternate streams"), action: nil, keyEquivalent: "")
        fileItems["IDM_COMMENT"] = command(
            LM("Comme&nt...", fallback: "Comment…"), #selector(commentArchiveItem), "IDM_COMMENT")
        for permanent in [false, true] {
            let row = command(
                permanent ? L("Permanently Delete") : LM("&Delete", fallback: "Delete"),
                permanent ? #selector(permanentlyDeleteItems) : #selector(deleteItems),
                permanent ? "ZPF_PERMANENT_DELETE" : "IDM_DELETE")
            row.toolTip =
                permanent
                ? L("Permanently delete selected filesystem or writable archive items after confirmation.")
                : L(
                    "Delete selected filesystem or writable archive items after confirmation. Filesystem items follow the Trash preference; archive items are removed permanently."
                )
            fileItems[permanent ? "ZPF_PERMANENT_DELETE" : "IDM_DELETE"] = row
        }
        for (tag, title) in [
            LM("&Split file...", fallback: "Split File…"), LM("Com&bine files...", fallback: "Combine Files…")
        ].enumerated() {
            let row = item(title, #selector(fileParts(_:)))
            row.tag = tag
            row.toolTip = L(
                "One filesystem file only. Existing output is never replaced; a file left incomplete is removed."
            )
            fileItems[tag == 0 ? "IDM_SPLIT" : "IDM_COMBINE"] = row
        }
        let copySame = command(L("Copy to Same…"), #selector(copyToSame), "ZPF_COPY_SAME")
        copySame.toolTip = L(
            "Copy the focused filesystem item to a new name in the same folder. Archive members are unavailable."
        )
        fileItems["ZPF_COPY_SAME"] = copySame
        let moveSame = command(L("Move to Same…"), #selector(moveToSame), "ZPF_MOVE_SAME")
        moveSame.toolTip = L(
            "Move the focused filesystem item to a new name in the same folder. Archive members are unavailable."
        )
        fileItems["ZPF_MOVE_SAME"] = moveSame
        for move in [false, true] {
            let row = command(
                move ? LM("&Move To...", fallback: "Move To…") : LM("&Copy To...", fallback: "Copy To…"),
                move ? #selector(moveItems) : #selector(copyItems), move ? "IDM_MOVE_TO" : "IDM_COPY_TO")
            row.toolTip =
                move
                ? L(
                    "Move selected filesystem or writable archive items to an existing folder or writable archive folder."
                )
                : L(
                    "Copy selected filesystem or archive items to an existing folder or writable archive folder."
                )
            fileItems[move ? "IDM_MOVE_TO" : "IDM_COPY_TO"] = row
        }
        // macOS also lists in its menu bar what upstream offers only as a key
        // or a toolbar button (DIVERGENCES.md): Copy to Same after Copy To, Move
        // to Same after Move To, Permanently Delete after Delete, Add and
        // Extract where Exit is, which macOS keeps in the application menu as
        // Quit.
        var depth = 0, inFile = false
        for index in 0..<zpf_menu_layout_count() {
            var row = ZpfMenuRow()
            guard zpf_menu_layout_row(index, &row) == ZPFM_OK,
                let kind = row.kind.map({ String(cString: $0) }),
                let symbol = row.symbol.map({ String(cString: $0) })
            else { continue }
            if kind == "popup" {
                if depth == 0 { inFile = symbol == "IDM_FILE" }
                depth += 1
                if inFile && depth == 2, let crc = fileItems["CRC"] { file.addItem(crc) }
                continue
            }
            if kind == "end" {
                depth -= 1
                continue
            }
            guard inFile, depth == 1 else { continue }
            if kind == "separator" {
                if file.items.last?.isSeparatorItem == false { file.addItem(.separator()) }
                continue
            }
            if symbol == "IDCLOSE" {
                for extra in ["ZPF_ADD", "ZPF_EXTRACT"] { fileItems[extra].map { file.addItem($0) } }
                // Command+W, 7zFM's Ctrl+W: the last window closed ends
                // 7zpfm, as Exit does.
                file.addItem(.separator())
                let (key, modifiers) = NativeKeys.menuKey("IDCLOSE")
                let close = NSMenuItem(
                    title: L("Close Window"), action: #selector(NSWindow.performClose(_:)), keyEquivalent: key
                )
                close.keyEquivalentModifierMask = modifiers
                close.identifier = .init("ZPF_CLOSE_WINDOW")
                file.addItem(close)
                continue
            }
            fileItems[symbol].map { file.addItem($0) }
            Self.fileFollowing[symbol].flatMap { fileItems[$0] }.map { file.addItem($0) }
        }
        while file.items.last?.isSeparatorItem == true { file.removeItem(at: file.items.count - 1) }
        fileMenuItems = fileItems
        let selection = NSMenu(title: L("Selection"))
        selection.addItem(
            command(LM("Select &All", fallback: "Select All"), #selector(selectAllItems), "IDM_SELECT_ALL"))
        selection.addItem(command(L("Deselect All"), #selector(deselectAllItems), "IDM_DESELECT_ALL"))
        selection.addItem(
            command(
                LM("&Invert Selection", fallback: "Invert Selection"), #selector(invertSelection),
                "IDM_INVERT_SELECTION"))
        for (title, tag) in [
            (LM("Select...", fallback: "Select…"), 1), (LM("Deselect...", fallback: "Deselect…"), 0)
        ] {
            let row = command(title, #selector(selectPattern), tag == 1 ? "IDM_SELECT" : "IDM_DESELECT")
            row.tag = tag
            selection.addItem(row)
        }
        for (title, tag) in [(L("Select by Type"), 1), (L("Deselect by Type"), 0)] {
            let row = command(
                title, #selector(selectType(_:)), tag == 1 ? "IDM_SELECT_BY_TYPE" : "IDM_DESELECT_BY_TYPE")
            row.tag = tag
            selection.addItem(row)
        }
        let viewMenu = NSMenu(title: LM("&View", fallback: "View"))
        // Upstream's Ctrl+1 to Ctrl+4 (Ctrl+5 Tree view) as Command-1 to
        // Command-5, and its Ctrl+F3 to Ctrl+F7 below as Shift-Command: macOS
        // takes Control-F3 (the Dock) and Command-F5 (VoiceOver) itself.
        // Their titles are the core's: the layout's four, Tree view the own
        // table's.
        for mode in NativeListMode.allCases {
            let symbol = mode.symbol
            let row = command(
                mode == .tree ? Self.ownTitle(symbol) : Self.layoutTitle(symbol), #selector(listMode(_:)),
                symbol)
            row.tag = mode.rawValue
            viewMenu.addItem(row)
        }
        // Tree view's Expand All and Collapse All, for the focused folder,
        // with no key (DIVERGENCES.md), and the Sort By rows' columns and the
        // Time submenu's rows, as the core lays them out.
        viewMenu.addItem(item(Self.ownTitle("ZPF_TREE_EXPAND_ALL"), #selector(expandAll)))
        viewMenu.addItem(item(Self.ownTitle("ZPF_TREE_COLLAPSE_ALL"), #selector(collapseAll)))
        let sortMenu = NSMenu(title: L("Sort By"))
        let timeMenu = NSMenu(title: "")
        for own in Self.ownRows {
            switch own.kind {
            case "sort":
                let row = command(Self.layoutTitle(own.symbol), #selector(sortBy(_:)), own.symbol)
                row.representedObject = NSNumber(value: own.id)
                sortMenu.addItem(row)
            case "time", "utc":
                // A level's title is the time now (refreshTimeMenu).
                let row = item(own.label, #selector(timeFormat(_:)))
                row.tag = Int(own.id)
                row.representedObject = own.kind
                timeMenu.addItem(row)
            default: continue
            }
        }
        let sortRoot = NSMenuItem(title: L("Sort By"), action: nil, keyEquivalent: "")
        sortRoot.submenu = sortMenu
        viewMenu.addItem(sortRoot)
        let timeRoot = NSMenuItem(title: "", action: nil, keyEquivalent: "")
        timeRoot.submenu = timeMenu
        viewMenu.addItem(timeRoot)
        viewMenu.delegate = self
        refreshTimeMenu(viewMenu)
        viewMenu.addItem(
            command(LM("&2 Panels", fallback: "2 Panels"), #selector(togglePanels), "IDM_VIEW_TWO_PANELS"))
        viewMenu.addItem(item(L("Flat View"), #selector(toggleFlatView)))
        viewMenu.addItem(command(LM("&Refresh", fallback: "Refresh"), #selector(refresh), "IDM_VIEW_REFRESH"))
        viewMenu.addItem(item(L("Auto Refresh"), #selector(toggleAutoRefresh), ""))
        viewMenu.addItem(item(L("Up One Level"), #selector(parentFolder)))
        viewMenu.addItem(item(L("Open Root Folder"), #selector(root)))
        viewMenu.addItem(command(L("Folder Address"), #selector(address), "ZPF_PATH"))
        viewMenu.addItem(
            command(
                LM("Folders History...", fallback: "Folders History…"), #selector(showFoldersHistory),
                "IDM_FOLDERS_HISTORY"))
        let toolbarMenu = NSMenu(title: L("Toolbars"))
        for (index, title) in [
            L("Archive Toolbar"), L("Standard Toolbar"), L("Large Buttons"), L("Show Buttons Text")
        ].enumerated() {
            let row = item(title, #selector(toolbarOption))
            row.tag = index
            toolbarMenu.addItem(row)
        }
        let toolbars = NSMenuItem(title: L("Toolbars"), action: nil, keyEquivalent: "")
        toolbars.submenu = toolbarMenu
        viewMenu.addItem(toolbars)
        let tools = NSMenu(title: LM("&Tools", fallback: "Tools"))
        tools.addItem(item(LM("&Options...", fallback: "Options…"), #selector(showOptions)))
        tools.addItem(item(LM("&Benchmark", fallback: "Benchmark"), #selector(showBenchmark)))
        tools.addItem(
            item(
                LM("Delete Temporary Files...", fallback: "Delete Temporary Files…"),
                #selector(deleteTemporaryFiles)))
        for submenu in [file, selection, viewMenu, makeFavoritesMenu(), tools] {
            let root = NSMenuItem(title: submenu.title, action: nil, keyEquivalent: "")
            root.submenu = submenu
            menu.addItem(root)
        }
        installHelpMenu(in: menu)
    }
}

extension BrowserController {
    /// The macOS File menu's own commands, after the command each follows
    /// (DIVERGENCES.md: the macOS File menu lists more commands).
    static let fileFollowing = [
        "IDM_COPY_TO": "ZPF_COPY_SAME", "IDM_MOVE_TO": "ZPF_MOVE_SAME", "IDM_DELETE": "ZPF_PERMANENT_DELETE"
    ]
    /// 7zpfm's own menu rows, which upstream's layout lacks (zpf_menu_own_row).
    struct OwnRow {
        let kind, place, symbol, label: String
        let id: Int64
    }
    static let ownRows: [OwnRow] = (0..<zpf_menu_own_count()).compactMap { index in
        var row = ZpfMenuOwnRow()
        guard zpf_menu_own_row(index, &row) == ZPFM_OK, let kind = row.kind, let place = row.place,
            let symbol = row.symbol, let label = row.label
        else { return nil }
        return OwnRow(
            kind: String(cString: kind), place: String(cString: place), symbol: String(cString: symbol),
            label: String(cString: label), id: row.id)
    }
    /// A menu label in the user's words, without its mnemonic.
    static func menuTitle(_ label: String) -> String {
        LM(label, fallback: NativeLocalisation.caption(label))
    }
    /// The title of the own row of symbol.
    static func ownTitle(_ symbol: String) -> String {
        ownRows.first { $0.symbol == symbol }.map { menuTitle($0.label) } ?? ""
    }
    /// The title of the layout's row of symbol (zpf_menu_layout_row).
    static func layoutTitle(_ symbol: String) -> String {
        for index in 0..<zpf_menu_layout_count() {
            var row = ZpfMenuRow()
            if zpf_menu_layout_row(index, &row) == ZPFM_OK, let named = row.symbol, let label = row.label,
                String(cString: named) == symbol
            {
                return menuTitle(String(cString: label))
            }
        }
        return ""
    }
    @objc func sortBy(_ sender: NSMenuItem) {
        if let id = sender.representedObject as? NSNumber { active.sortBy(id.int64Value) }
    }
    /// As upstream, the Time submenu is titled with today's date and shows each
    /// precision as the current time printed with it.
    func refreshTimeMenu(_ menu: NSMenu) {
        guard
            let root = menu.items.first(where: {
                $0.submenu?.items.first?.action == #selector(timeFormat(_:))
            }),
            let times = root.submenu
        else { return }
        // As upstream's (MyLoadMenu.cpp): each level shows the current time,
        // the submenu titled with today's date (zpf_time_menu_text).
        func now(_ level: Int) -> String {
            let utc: Int64 = active.timeUTC ? 1 : 0
            return sizedText { zpf_time_menu_text(Int64(level), 0, utc, $0, $1) }.text
        }
        root.title = now(0)
        times.title = root.title
        for row in times.items where row.representedObject as? String == "time" { row.title = now(row.tag) }
    }
    /// The choice applies until 7zpfm closes, saved or not, as upstream keeps
    /// it (zpf_time_format_choose); one that cannot be saved is said.
    @objc func timeFormat(_ sender: NSMenuItem) {
        let utc = sender.representedObject as? String == "utc"
        let key = utc ? "FM/TimeUTC" : "FM/TimePrecision"
        let result = engineResult([key]) {
            zpf_time_format_choose(
                zpfm_settings_set, $0[0], utc ? (active.timeUTC ? 0 : 1) : Int64(sender.tag))
        }
        reloadPanelPreferences()
        if result != ZPFM_OK {
            active.showError(displayNotSaved(key, result))
        }
    }
    /// A View menu choice taken but not saved (ZPF_SETTINGS_FAILED_DISPLAY).
    func displayNotSaved(_ key: String, _ result: Int64) -> String {
        engineWords(key) { key in
            coreText { zpf_settings_failure_text(ZPF_SETTINGS_FAILED_DISPLAY, key, result, $0, $1, $2, $3) }
        }
    }
    @objc func selectType(_ sender: NSMenuItem) { active.selectType(sender.tag == 1) }
    @objc func listMode(_ sender: NSMenuItem) {
        if let mode = NativeListMode(rawValue: sender.tag) { active.setListMode(mode) }
    }
    @objc func expandAll() {
        if let row = active.focusedTreeRow { active.changeTree(row: row, expand: true, all: true) }
    }
    @objc func collapseAll() {
        if let row = active.focusedTreeRow { active.changeTree(row: row, expand: false, all: true) }
    }
}
extension BrowserController: NSMenuItemValidation {
    /// A change's key (the core's table's ZPF_KEY_ROW_REFUSAL rows: Delete,
    /// Shift+Delete, F2, F6, Shift+F6, F7, Command-N, Control-Z) on its File
    /// menu item while the item is disabled: the core's gate's refusal said as
    /// upstream's keys say it, or nothing. False when the key is no such
    /// item's, or the gate lets the command run (the item is disabled for
    /// another reason).
    func refusedKey(_ key: String, _ modifiers: NSEvent.ModifierFlags) -> Bool {
        for row in NativeKeys.rows where row.flags & ZPF_KEY_ROW_REFUSAL != 0 {
            guard let item = fileMenuItems[row.symbol], !item.keyEquivalent.isEmpty,
                item.keyEquivalent == key,
                item.keyEquivalentModifierMask.intersection([.shift, .control, .option, .command])
                    == modifiers,
                !validateMenuItem(item)
            else { continue }
            // 7zpfm's own commands are gated as the command they vary.
            let gated = ["ZPF_PERMANENT_DELETE": "IDM_DELETE", "ZPF_MOVE_SAME": "IDM_MOVE_TO"]
            return active.refusedByKey(gated[row.symbol] ?? row.symbol)
        }
        return false
    }
    func validateMenuItem(_ menuItem: NSMenuItem) -> Bool {
        // Modal event routing still asks AppKit to validate the main menu. Do
        // not enter the engine while an operation may be waiting on this thread.
        guard !ProgressController.hasActiveWork else { return false }
        // An item without a command (Alternate streams) is not available.
        guard menuItem.action != nil else { return false }
        if menuItem.action == #selector(setFavorite(_:)) || menuItem.action == #selector(openFavorite(_:)) {
            return validatePlaceItem(menuItem)
        }
        if menuItem.action == #selector(showFoldersHistory) { return placesReady }
        if menuItem.action == #selector(toggleAutoRefresh) {
            menuItem.state = active.autoRefresh ? .on : .off
            return true
        }
        if menuItem.action == #selector(sortBy(_:)) {
            guard let id = menuItem.representedObject as? NSNumber else { return false }
            menuItem.state = active.sortSnapshot.column == id.int64Value ? .on : .off
            return active.canSort(id.int64Value)
        }
        if menuItem.action == #selector(timeFormat(_:)) {
            menuItem.state =
                (menuItem.representedObject as? String == "utc"
                    ? active.timeUTC : menuItem.tag == active.timePrecision) ? .on : .off
            return true
        }
        if menuItem.action == #selector(selectType(_:)) {
            return active.focusedRow >= 0
        }
        // The four list modes as the core gates them, a folder shown (a pane
        // has none before its first listing, or while it opens one); Tree
        // view, a fifth, while a folder shows, as Qt's and GTK's.
        if menuItem.action == #selector(listMode(_:)) {
            menuItem.state = active.listMode.rawValue == menuItem.tag ? .on : .off
            guard let mode = NativeListMode(rawValue: menuItem.tag) else { return false }
            return mode == .tree ? !active.navigating && active.folder != nil : active.allows(mode.symbol)
        }
        if menuItem.action == #selector(expandAll) || menuItem.action == #selector(collapseAll) {
            return active.focusedTreeRow != nil
        }
        if menuItem.action == #selector(openItems) { return active.canOpen(.standard) }
        if menuItem.action == #selector(openInside) { return active.canOpen(.inside) }
        if menuItem.action == #selector(openInsideOne) { return active.canOpen(.insideOne) }
        if menuItem.action == #selector(openInsideParser) { return active.canOpen(.insideParser) }
        if menuItem.action == #selector(openOutside) { return active.canOpen(.outside) }
        if menuItem.action == #selector(addItems) { return active.compressionSource() != nil }
        if menuItem.action == #selector(extractItems) { return active.canExtract }
        if menuItem.action == #selector(commentArchiveItem) { return active.canComment }
        // As upstream, Diff is offered whenever it is configured.
        if menuItem.action == #selector(diffFiles) {
            menuItem.isHidden = !DiffRequest.configured
            return !menuItem.isHidden && active.allows("IDM_DIFF", flags: ZPFM_CMD_DIFF_CONFIGURED)
        }
        if menuItem.action == #selector(viewFile) {
            return active.operatedFoldersOnDisk || active.offers { try active.textLaunchRequest(edit: false) }
                || active.canLaunchArchiveText
        }
        if menuItem.action == #selector(editFile) {
            return active.offers { try active.textLaunchRequest(edit: true) } || active.canLaunchArchiveText
        }
        // A capture that cannot be read offers its command, which says why.
        if menuItem.action == #selector(copyItems) {
            return active.offers { try active.transferSource(move: false) }
        }
        if menuItem.action == #selector(moveItems) {
            return active.offers { try active.transferSource(move: true) }
        }
        if menuItem.action == #selector(createLink) { return active.offers { try active.linkSource() } }
        if menuItem.action == #selector(copyToSame) { return active.offers { try active.copySameSource() } }
        if menuItem.action == #selector(moveToSame) { return active.offers { try active.moveSameSource() } }
        if menuItem.action == #selector(fileParts(_:)) {
            return active.offers { try active.filePartsSource(split: menuItem.tag == 0) }
        }
        if menuItem.action == #selector(deleteItems) || menuItem.action == #selector(permanentlyDeleteItems) {
            return active.canDelete
        }
        if menuItem.action == #selector(mutateName(_:)) {
            guard let operation = NameMutation(rawValue: Int64(menuItem.tag)) else { return false }
            return active.canMutate(operation)
        }
        if menuItem.action == #selector(calculateHash(_:)) {
            return active.canHash
                && HashMethod.all.contains { $0.method == menuItem.representedObject as? String }
        }
        if menuItem.action == #selector(showOptions) { return Engine.capabilities & ZPFM_CAP_SETTINGS != 0 }
        if menuItem.action == #selector(showBenchmark) {
            return Engine.capabilities & ZPFM_CAP_BENCHMARK != 0
        }
        if menuItem.action == #selector(showProperties) { return active.canShowProperties }
        if menuItem.action == #selector(togglePanels) { menuItem.state = twoPanels ? .on : .off }
        if menuItem.action == #selector(toolbarOption) {
            menuItem.state =
                [archiveToolbar, standardToolbar, largeButtons, buttonText][menuItem.tag] ? .on : .off
        }
        if menuItem.action == #selector(toggleFlatView) {
            menuItem.state = active.flatSetting ? .on : .off
            return active.canFlatView
        }
        if menuItem.action == #selector(parentFolder) { return active.up.isEnabled }
        return true
    }
}
