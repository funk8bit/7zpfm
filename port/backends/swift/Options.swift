import AppKit
import CZpfm
import Zpfm

/// Values own their text; no borrowed settings storage survives a C call.
enum OptionValue: Equatable {
    case number(Int64, Int64)
    case text(String)
    func save(key: String) -> Int64 {
        var value = ZpfmSetting()
        switch self {
        case let .number(type, number):
            value.number = number
            return engineResult([key]) { zpfm_settings_set($0[0], type, &value) }
        case let .text(text):
            return engineResult([key, text]) { fields in
                value.text = fields[1]
                return zpfm_settings_set(fields[0], ZPFM_SETTING_STRING, &value)
            }
        }
    }
}

/// A row of the Options dialog (zpf_options_layout_row): a page, or one of
/// its controls with its settings key.
struct OptionsRow {
    let kind, id, name, label, key: String
    let type, value, least, group: Int64
    static let all: [OptionsRow] = (0..<zpf_options_layout_count()).compactMap { index in
        var row = ZpfOptionsRow()
        guard zpf_options_layout_row(index, &row) == ZPFM_OK else { return nil }
        let text = { (field: UnsafePointer<CChar>?) in field.map { String(cString: $0) } ?? "" }
        return OptionsRow(
            kind: text(row.kind), id: text(row.id), name: text(row.name), label: text(row.label),
            key: text(row.key), type: row.type, value: row.value, least: row.least, group: row.group)
    }
    /// The row of id, upstream's resource symbol.
    static func id(_ id: String) -> OptionsRow {
        all.first { $0.id == id }
            ?? OptionsRow(
                kind: "", id: id, name: "", label: "", key: "", type: 0, value: 0, least: 0, group: 0)
    }
    /// The controls of the page id, in its order.
    static func page(_ id: String) -> [OptionsRow] {
        guard let start = all.firstIndex(where: { $0.id == id }) else { return [] }
        return Array(all[(start + 1)...].prefix { $0.kind != "page" })
    }
    /// A check box with the row's words.
    @MainActor func checkbox() -> NSButton { NSButton(checkboxWithTitle: L(label), target: nil, action: nil) }
}

/// The writer zpf_settings_commit calls for each item of a page's changes, on
/// the thread that commits them: the controller's commit (the store's, or a
/// test's).
final class SettingsCommit {
    let commit: (String, OptionValue) -> Int64
    init(_ commit: @escaping (String, OptionValue) -> Int64) { self.commit = commit }
    static let set: ZpfSettingSet = { user, key, type, value in
        guard let user, let key, let value else { return ZPFM_ERR_INVALID_ARG }
        let owner = Unmanaged<SettingsCommit>.fromOpaque(user).takeUnretainedValue()
        let item: OptionValue =
            type == ZPFM_SETTING_STRING
            ? .text(String(cString: value.pointee.text)) : .number(type, value.pointee.number)
        return owner.commit(String(cString: key), item)
    }
}

@MainActor
final class OptionsController: NSWindowController, NSWindowDelegate, NSTextFieldDelegate,
    NSTabViewDelegate
{
    let tabs = NSTabView()
    let system: OptionsSystemPage
    let shell = OptionsShellPage()
    let language = OptionsLanguagePage()
    let memory = OptionsMemoryPage()
    let editor = OptionsEditorPage()
    /// The Folders page's controls (zpf_options_layout_row): the working
    /// folder's, saved together, and the Trash.
    static let folders = OptionsRow.page("IDD_FOLDERS")
    let modes = OptionsController.folders.filter { $0.kind == "radio" }.map { row in
        let button = NSButton(radioButtonWithTitle: L(row.label), target: nil, action: nil)
        button.tag = Int(row.value)
        return button
    }
    let path = NSTextField()
    let browse = NSButton(title: L("..."), target: nil, action: nil)
    let removable = OptionsRow.id("IDX_FOLDERS_WORK_FOR_REMOVABLE").checkbox()
    let trash = OptionsRow.id("ZPF_FOLDERS_USE_TRASH").checkbox()
    let errorLabel = NSTextField(wrappingLabelWithString: "")
    let ok = NSButton(title: L("OK"), target: nil, action: nil)
    let cancel = NSButton(title: L("Cancel"), target: nil, action: nil)
    let applyButton = NSButton(title: L("Apply"), target: nil, action: nil)
    let help = NSButton(title: L("Help"), target: nil, action: nil)
    private(set) var pending: [String: OptionValue] = [:]
    private(set) var readFailed = false
    // Tests may interpose a single failed commit; production always uses the C store.
    var commit: (String, OptionValue) -> Int64 = { $1.save(key: $0) }
    var didCommit: ((String, OptionValue) -> Void)?
    var selectedMode: Int { modes.first { $0.state == .on }?.tag ?? 0 }
    /// The working folder's field and its radio (Specified).
    static let pathRow = folders.first { $0.kind == "path" } ?? OptionsRow.id("IDE_FOLDERS_WORK_PATH")
    static let languageRow = OptionsRow.page("IDD_LANG").first { $0.kind == "language" } ?? OptionsRow.id("")
    /// Upstream's "Error in Lang file", shown the first time the Language page is.
    static var languageError: @MainActor (String, String) -> Void = { NativeStart.error($0, $1) }
    private var languageShown = false

    /// registration is the System page's: the running bundle's, or a test's.
    init(registration: NativeDesktopRegistration = NativeDesktopRegistration()) {
        system = OptionsSystemPage(registration: registration)
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 610, height: 690),
            styleMask: [.titled, .closable], backing: .buffered, defer: false)
        super.init(window: window)
        nativeSetWindowTitle(window, L("Options"))
        window.isReleasedWhenClosed = false
        window.delegate = self
        let content = window.contentView!
        // The pages in upstream's order (zpf_options_layout_row).
        for page in OptionsRow.all where page.kind == "page" {
            let tab = NSTabViewItem(identifier: page.label)
            tab.label = L(page.label)
            if page.id == "IDD_SYSTEM" {
                tab.view = padded(system.view)
            } else if page.id == "IDD_MENU" {
                tab.view = padded(shell.view)
            } else if page.id == "IDD_FOLDERS" {
                let row = NSStackView(views: [path, browse])
                row.spacing = 8
                let heading = Self.folders.first { $0.kind == "text" }?.label ?? ""
                path.setAccessibilityLabel(L(heading))
                path.cell?.isScrollable = true
                path.cell?.wraps = false
                path.widthAnchor.constraint(greaterThanOrEqualToConstant: 380).isActive = true
                let note = NSTextField(
                    wrappingLabelWithString:
                        L(
                            "Working-folder preferences apply to archive updates. Removable-only uses macOS volume information; fixed or unknown storage uses the output folder."
                        ))
                let deletionNote = NSTextField(
                    wrappingLabelWithString:
                        L(
                            "Unchecked: Delete permanently removes files after confirmation. Shift+Delete always requests permanent deletion. Trash failures never fall back to permanent deletion."
                        ))
                let stack = NSStackView(
                    views: [NSTextField(labelWithString: L(heading))] + modes + [
                        row, removable, note, trash, deletionNote
                    ])
                stack.orientation = .vertical
                stack.alignment = .leading
                stack.spacing = 10
                tab.view = padded(stack)
            } else if page.id == "IDD_SETTINGS" {
                tab.view = padded(memory.view)
            } else if page.id == "IDD_EDIT" {
                tab.view = padded(editor.view)
            } else if page.id == "IDD_LANG" {
                tab.view = padded(language.view)
            } else {
                // A page this dialog does not build is empty, as Qt's and GTK's.
                tab.view = NSView()
            }
            tabs.addTabViewItem(tab)
        }
        // The System page first, as upstream's sheet starts (nStartPage 0).
        tabs.selectTabViewItem(at: 0)
        tabs.delegate = self
        for button in modes {
            button.target = self
            button.action = #selector(modeChanged(_:))
        }
        nativeLiteralField(path)
        path.delegate = self
        language.changed = { [weak self] in self?.draft(Self.languageRow.key, .text($0)) }
        shell.changed = { [weak self] key, value in self?.draft(key, value) }
        system.changed = { [weak self] in self?.updateControls() }
        editor.changed = { [weak self] key, text in self?.draft(key, .text(text)) }
        memory.amount.delegate = self
        memory.changed = { [weak self] in
            guard let self else { return }
            self.draft(OptionsMemoryPage.key, self.memory.draft)
        }
        memory.panelChanged = { [weak self] key, enabled in
            self?.draft(key, .number(ZPFM_SETTING_BOOL, enabled ? 1 : 0))
        }
        browse.target = self
        browse.action = #selector(chooseFolder)
        removable.target = self
        removable.action = #selector(removableChanged)
        trash.target = self
        trash.action = #selector(trashChanged)
        ok.target = self
        ok.action = #selector(accept)
        ok.keyEquivalent = "\r"
        cancel.target = self
        cancel.action = #selector(dismiss)
        cancel.keyEquivalent = "\u{1b}"
        applyButton.target = self
        applyButton.action = #selector(applyChanges)
        applyButton.isEnabled = false
        help.target = self
        help.action = #selector(showHelp)
        errorLabel.textColor = .systemRed
        errorLabel.setAccessibilityLabel(L("Settings error"))
        let buttons = NSStackView(views: [help, cancel, applyButton, ok])
        buttons.spacing = 8
        for child in [tabs, errorLabel, buttons] {
            child.translatesAutoresizingMaskIntoConstraints = false
            content.addSubview(child)
        }
        NSLayoutConstraint.activate([
            tabs.topAnchor.constraint(equalTo: content.topAnchor, constant: 16),
            tabs.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 16),
            tabs.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -16),
            tabs.bottomAnchor.constraint(equalTo: errorLabel.topAnchor, constant: -12),
            errorLabel.leadingAnchor.constraint(equalTo: tabs.leadingAnchor),
            errorLabel.trailingAnchor.constraint(equalTo: tabs.trailingAnchor),
            errorLabel.heightAnchor.constraint(greaterThanOrEqualToConstant: 40),
            errorLabel.bottomAnchor.constraint(equalTo: buttons.topAnchor, constant: -12),
            buttons.trailingAnchor.constraint(equalTo: tabs.trailingAnchor),
            buttons.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -16)
        ])
        // The tab view as wide as its titles need, which a longer language
        // widens, and the window with it: AppKit lays the titles out within
        // the view's width, cut short where they do not fit. ponytail: the
        // titles are the tab view's own segmented control, as AppKit draws
        // them now; a tab view drawn otherwise is not widened.
        content.layoutSubtreeIfNeeded()
        if let titles = tabs.subviews.lazy.compactMap({ $0 as? NSSegmentedControl }).first {
            let lacking = titles.intrinsicContentSize.width - titles.bounds.width
            if lacking > 0 {
                tabs.widthAnchor.constraint(
                    greaterThanOrEqualToConstant: tabs.alignmentRect(forFrame: tabs.frame).width + lacking
                ).isActive = true
            }
        }
        load()
    }
    required init?(coder: NSCoder) { fatalError("Use init()") }
    private func padded(_ child: NSView) -> NSView {
        let view = NSView()
        child.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(child)
        NSLayoutConstraint.activate([
            child.leadingAnchor.constraint(equalTo: view.leadingAnchor, constant: 16),
            child.trailingAnchor.constraint(equalTo: view.trailingAnchor, constant: -16),
            child.topAnchor.constraint(equalTo: view.topAnchor, constant: 16),
            child.bottomAnchor.constraint(lessThanOrEqualTo: view.bottomAnchor, constant: -16)
        ])
        return view
    }
    /// A value as the page shows it, or nil for the default; one that cannot
    /// be read disables editing, in the core's words (zpf_settings_failure_text).
    private func read(_ key: String, _ type: Int64) -> SettingValue? {
        let value = SettingValue.read(key, type)
        let result = value.status
        if result == ZPFM_OK { return value }
        if result != ZPFM_ERR_NOT_FOUND { fail(ZPF_SETTINGS_FAILED_READ, key, result) }
        return nil
    }
    /// A numeric option: the value saved or the core's default (zpf_option),
    /// with upstream's load rules.
    private func number(_ key: String, noPath: Bool = false) -> Int64 {
        let type = (try? withEngineText(key) { zpf_option($0)?.pointee.type }) ?? ZPFM_SETTING_BOOL
        let value = SettingValue.read(key, type)
        var number: Int64 = 0
        let result = engineResult([key]) {
            zpf_option_number($0[0], value.status, value.number, noPath ? 1 : 0, &number)
        }
        if result != ZPFM_OK { fail(ZPF_SETTINGS_FAILED_READ, key, result) }
        return number
    }
    private func fail(_ failure: Int64, _ key: String, _ result: Int64) {
        if failure == ZPF_SETTINGS_FAILED_READ { readFailed = true }
        errorLabel.stringValue =
            engineWords(key) { key in
                coreText { zpf_settings_failure_text(failure, key, result, $0, $1, $2, $3) }
            }
    }
    private func load() {
        guard Engine.capabilities & ZPFM_CAP_SETTINGS != 0 else {
            readFailed = true
            errorLabel.stringValue = L("Settings capability unavailable.")
            updateControls()
            return
        }
        // As archive updates read them (NWorkDir::CInfo::Load): with no mode
        // saved, the defaults, a lone saved TempRemovableOnly included.
        var work = ZpfWorkDirOptions()
        var workFailed: UnsafePointer<CChar>?
        let workRead = zpf_work_dir_options(zpfm_settings_get, &work, &workFailed)
        if workRead != ZPFM_OK {
            fail(ZPF_SETTINGS_FAILED_READ, workFailed.map { String(cString: $0) } ?? "", workRead)
        }
        path.stringValue =
            work.path_saved != 0 ? read(Self.pathRow.key, Self.pathRow.type)?.text ?? "" : ""
        for button in modes { button.state = button.tag == Int(work.mode) ? .on : .off }
        removable.state = work.removable_only != 0 ? .on : .off
        trash.state = number(OptionsRow.id("ZPF_FOLDERS_USE_TRASH").key) != 0 ? .on : .off
        for check in memory.checks { check.box.state = number(check.row.key) != 0 ? .on : .off }
        memory.load(number(OptionsMemoryPage.key))
        shell.load { self.number($0) }
        for (index, row) in OptionsEditorPage.rows.enumerated() {
            editor.fields[index].stringValue = read(row.key, row.type)?.text ?? ""
        }
        language.load(read(Self.languageRow.key, Self.languageRow.type)?.text ?? "")
        if language.failure != ZPFM_OK { errorLabel.stringValue = resultText(language.failure) }
        updateControls()
    }
    func tabView(_ tabView: NSTabView, didSelect item: NSTabViewItem?) {
        guard item?.identifier as? String == OptionsRow.id("IDD_LANG").label, !languageShown else { return }
        languageShown = true
        if let error = language.loadError { Self.languageError(error.title, error.text) }
    }
    private func updateControls() {
        for button in modes + [removable, trash, ok] { button.isEnabled = !readFailed }
        path.isEnabled = !readFailed && selectedMode == Int(Self.pathRow.value)
        browse.isEnabled = path.isEnabled
        memory.updateControls(readable: !readFailed)
        editor.updateControls(readable: !readFailed)
        language.language.isEnabled = !readFailed && language.failure == ZPFM_OK
        shell.updateControls(readable: !readFailed)
        applyButton.isEnabled = !readFailed && (!pending.isEmpty || system.hasChanges)
    }
    private func draft(_ key: String, _ value: OptionValue) {
        guard !readFailed else { return }
        pending[key] = value
        updateControls()
    }
    /// Any Folders change saves the working folder's rows together, as
    /// upstream's OnApply.
    func draftFolder() {
        for row in Self.folders where row.group != 0 {
            switch row.kind {
            case "radio": draft(row.key, .number(row.type, Int64(selectedMode)))
            case "path": draft(row.key, .text(path.stringValue))
            default: draft(row.key, .number(row.type, removable.state == .on ? 1 : 0))
            }
        }
    }
    @objc func modeChanged(_ sender: NSButton) {
        guard !readFailed, modes.contains(sender) else { return }
        for button in modes { button.state = button === sender ? .on : .off }
        draftFolder()
    }
    func controlTextDidChange(_ obj: Notification) {
        if let field = obj.object as? NSTextField, field === memory.amount {
            memory.textChanged()
        } else if let field = obj.object as? NSTextField, field === path {
            draftFolder()
        }
    }
    @objc func removableChanged() {
        draftFolder()
    }
    @objc func trashChanged() {
        let row = OptionsRow.id("ZPF_FOLDERS_USE_TRASH")
        draft(row.key, .number(row.type, trash.state == .on ? 1 : 0))
    }
    @objc func chooseFolder() {
        guard browse.isEnabled else { return }
        let chooser = NSOpenPanel()
        // Upstream's instruction (IDS_FOLDERS_SET_WORK_PATH_TITLE), which an
        // open panel shows as its message.
        chooser.title = L("Specify a location for temporary archive files.")
        chooser.message = L("Specify a location for temporary archive files.")
        chooser.canChooseDirectories = true
        chooser.canChooseFiles = false
        chooser.allowsMultipleSelection = false
        // A folder can be made, as upstream's (MyBrowseForFolder).
        chooser.canCreateDirectories = true
        if !path.stringValue.isEmpty { chooser.directoryURL = fileURL(path.stringValue) }
        if chooser.runModal() == .OK, let url = chooser.url {
            path.stringValue = storedPath(url.path)
            draftFolder()
        }
    }
    @discardableResult func apply() -> Bool {
        guard !readFailed else { return false }
        if pending[OptionsMemoryPage.key] != nil, let error = memory.validationError {
            errorLabel.stringValue = error
            return false
        }
        // The page's changes in one commit (zpf_settings_commit): in key order,
        // stopping at the first failure; a text holding a NUL refuses them all.
        let entries = Array(pending)
        let texts = entries.map { entry -> String? in
            if case let .text(text) = entry.1 { return text }
            return nil
        }
        let writer = SettingsCommit(commit)
        var done = [Int64](repeating: 0, count: entries.count)
        var failed: Int64 = -1
        var failure: Int64 = 0
        // The keys are the program's own; the texts go with their lengths.
        let result = engineResult(entries.map { $0.0 }) { keys in
            withEngineByteList(texts) { values, lengths in
                let drafts = entries.indices.map { index -> ZpfSettingDraft in
                    var number: Int64 = 0
                    var type = ZPFM_SETTING_STRING
                    if case let .number(kind, value) = entries[index].1 {
                        type = kind
                        number = value
                    }
                    return ZpfSettingDraft(
                        key: keys[index], type: type, number: number, text: values[index],
                        length: lengths[index])
                }
                return zpf_settings_commit(
                    drafts, Int64(drafts.count), SettingsCommit.set,
                    Unmanaged.passUnretained(writer).toOpaque(),
                    &done, &failed, &failure)
            }
        }
        for (index, (key, value)) in entries.enumerated() where done[index] != 0 {
            pending.removeValue(forKey: key)
            didCommit?(key, value)
        }
        guard result == ZPFM_OK else {
            fail(failure, entries.indices.contains(Int(failed)) ? entries[Int(failed)].0 : "", result)
            updateControls()
            return false
        }
        // Then the System page's associations; the first failure is said and
        // the dialog stays open.
        if let error = system.apply() {
            errorLabel.stringValue = error
            updateControls()
            return false
        }
        errorLabel.stringValue = ""
        updateControls()
        return true
    }
    @objc func applyChanges() { apply() }
    @objc func accept() { if apply() { dismiss() } }
    @objc func dismiss() {
        NSApp.stopModal()
        window?.orderOut(nil)
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        dismiss()
        return false
    }
    func run() {
        window!.center()
        window!.makeKeyAndOrderFront(nil)
        NSApp.runModal(for: window!)
        window!.orderOut(nil)
    }
    @objc func showHelp() {
        let alert = NSAlert()
        alert.messageText = L("Options Help")
        alert.informativeText = [
            HelpText.topic(ZPF_HELP_OPTIONS),
            L(
                "OK saves and closes. Cancel discards unapplied edits. If saving fails, earlier changes may already be saved; review the error before retrying or cancelling."
            ),
            L(
                "Folders controls working folders for archive updates and whether Delete uses Trash. Shift+Delete always requests permanent deletion. Trash failures never fall back to permanent deletion."
            ),
            L(
                "Settings controls panel behavior and the RAR5/RAR7 dictionary request limit, not total application RAM."
            ),
            L(
                "Editor configures View/Edit (default TextEdit) and Diff. Archive files use recovery copies. For View/Edit, close the external file and confirm before writing changes back. Diff never writes changes back."
            ),
            L(
                "System lists 7-Zip's archive types and the application that opens each; a click on a row, Space or + changes it, applied by OK or Apply. A type goes back to the application that had it: macOS never leaves a type without one. The 7-Zip page sets 7zpfm's 7-Zip menus. Finder Services registration acts at once; their visibility is managed in System Settings. Zone.Id propagation is unavailable. Language saves an automatic or explicit catalogue preference, applied after restarting 7zpfm. Missing translations fall back to English."
            ),
            L("This built-in guide works offline. Help leaves your draft unchanged and never saves settings.")
        ].joined(separator: "\n\n")
        alert.addButton(withTitle: L("OK"))
        alert.runModalDeclining()
    }
}

extension BrowserController {
    @objc func showOptions() {
        guard Engine.capabilities & ZPFM_CAP_SETTINGS != 0 else { return }
        let controller = OptionsController()
        controller.didCommit = { [weak self] key, value in self?.applyPanelPreference(key, value) }
        controller.run()
    }
}
