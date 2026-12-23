import AppKit
import CZpfm
import Zpfm

/// Copied dialog input for one archive/view. Contains no borrowed C pointers.
/// The folder is read as the core reads the dialog's fields; the worker makes
/// it, and extraction stays confined beneath it, except for what Absolute
/// pathnames puts at its stored location.
struct ExtractRequest: Sendable {
    let destination: String
    let pathMode: Int64
    let overwriteMode: Int64
    let eliminateDuplicate: Bool
    /// A folder name the operation derived (Extract to "name/" in an archive's
    /// view), made beneath the destination without following a link.
    let leaf: String?
    private let password: String

    /// base is the folder the dialog proposed, which a relative folder is
    /// taken against; name is added when split.
    init(
        base: String, directory: String, name: String, split: Bool, pathMode: Int64,
        overwriteMode: Int64, eliminateDuplicate: Bool, password: String, leaf: String? = nil
    ) throws {
        guard !passwordHoldsNul(password) else {
            throw SettingsFailure(message: frontendText(ZPF_FRONTEND_TEXT_PASSWORD_NUL))
        }
        // A name that is not used (no separate folder) is ignored, as upstream's.
        for text in [directory] + (split ? [name] : []) where !isEngineText(text) {
            throw EngineError(code: ZPFM_ERR_TEXT_NUL)
        }
        guard (0...2).contains(pathMode), (0...4).contains(overwriteMode) else {
            throw SettingsFailure(
                message: L("Cannot prepare extraction (%1).", resultText(ZPFM_ERR_INVALID_ARG)))
        }
        let read = ExtractDestination.destination(base: base, directory: directory, name: split ? name : nil)
        guard let path = read.path else {
            throw SettingsFailure(message: L("Cannot prepare extraction (%1).", resultText(read.result)))
        }
        destination = path
        self.leaf = leaf
        self.pathMode = pathMode
        self.overwriteMode = overwriteMode
        self.eliminateDuplicate = eliminateDuplicate
        self.password = password
    }

    /// The password pointer and options are borrowed only for this synchronous call.
    /// A worker supplies its own collision context; no callback state is persisted.
    func withOptions<T>(
        user: UnsafeMutableRawPointer? = nil, collision: ZpfExtractCollisionFn? = nil,
        outside: ZpfExtractOutsideFn? = nil,
        _ body: (inout ZpfExtractOptions) throws -> T
    ) throws -> T {
        try withEngineText(password) { secret in
            var options = ZpfExtractOptions()
            options.abi_version = ZPF_EXTRACT_OPTIONS_VERSION
            options.struct_size = Int64(MemoryLayout<ZpfExtractOptions>.size)
            options.path_mode = pathMode
            options.overwrite_mode = overwriteMode
            options.eliminate_duplicate = eliminateDuplicate ? 1 : 0
            options.password = password.isEmpty ? nil : secret
            options.user = user
            options.collision = collision
            options.outside = outside
            return try body(&options)
        }
    }
}

/// Historical preview by default; workers must configure confined choices before use.
@MainActor final class ExtractController: NSWindowController, NSWindowDelegate, NSTextFieldDelegate {
    enum Failure: Error, CustomStringConvertible {
        case invalidText, core(Int32)
        var description: String {
            switch self {
            case .invalidText: return resultText(ZPFM_ERR_INVALID_ARG)
            case let .core(code): return L("Cannot prepare extraction (%1).", resultText(Int64(code)))
            }
        }
    }
    private final class Model {
        let handle: OpaquePointer
        init(directory: String, name: String) throws {
            var opened: OpaquePointer?
            let result =
                try ExtractController.modelFailure
                ?? withEngineTexts([directory, name]) { text in
                    zpf_extract_open(Int64(ZPF_EXTRACT_ABI_VERSION), text[0], text[1], &opened)
                }
            // The dialog's model out of memory, outside any operation: the
            // fatal exit.
            if Int64(result) == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
            guard result == 0, let opened else { throw Failure.core(result) }
            handle = opened
        }
        deinit { zpf_extract_close(handle) }
    }
    /// A seam, nil until a test sets it: the result the model's open, or a
    /// text's set, fails with before the core is asked.
    nonisolated(unsafe) static var modelFailure: Int32?
    /// A seam, nil until a test sets it: the result the choices' save fails
    /// with before the core is asked.
    nonisolated(unsafe) static var saveFailure: Int64?
    private let model: Model
    /// The folder proposed, which a relative folder is taken against.
    private let base: String
    let directoryLabel = NSTextField(labelWithString: LE("E&xtract to:"))
    /// The folder, listing the folders extracted to before (Extraction/PathHistory).
    let directory = NSComboBox(), name = NSTextField()
    private var history: PathHistory?
    let browse = NSButton(title: "...", target: nil, action: nil)
    let split = NSButton(checkboxWithTitle: "", target: nil, action: nil)
    let pathLabel = NSTextField(labelWithString: LE("Path mode:"))
    let pathMode = NSPopUpButton()
    let overwriteLabel = NSTextField(labelWithString: LE("Overwrite mode:"))
    let overwriteMode = NSPopUpButton()
    let eliminate = NSButton(
        checkboxWithTitle: LE("Eliminate duplication of root folder"), target: nil, action: nil)
    let passwordBox = NSBox()
    let password = NSSecureTextField(), visiblePassword = NSTextField()
    let showPassword = NSButton(checkboxWithTitle: LE("Show Password"), target: nil, action: nil)
    let security = NSButton(checkboxWithTitle: LE("Restore file security"), target: nil, action: nil)
    let errorLabel = NSTextField(wrappingLabelWithString: "")
    let ok = NSButton(title: L("OK"), target: nil, action: nil)
    let cancel = NSButton(title: L("Cancel"), target: nil, action: nil)
    let help = NSButton(title: L("Help"), target: nil, action: nil)
    private var source: ExtractSource?
    private var batchFiles: [String]?
    private(set) var submittedOperations: [ExtractOperationController] = []
    var submittedOperation: ExtractOperationController? { submittedOperations.first }
    private var running = false
    private(set) var confined = false
    private(set) var preferencesReadable = false

    /// title is the window's, as Extract's plan words it (zpf_command_plan).
    init(title: String, directory: String, name: String) throws {
        guard isEngineText(title) else { throw EngineError(code: ZPFM_ERR_TEXT_NUL) }
        model = try Model(directory: directory, name: name)
        base = directory
        var info = zpf_extract_info()
        let result = zpf_extract_info_get(model.handle, &info)
        guard result == 0, info.abi_version == Int64(ZPF_EXTRACT_ABI_VERSION) else {
            throw Failure.core(result)
        }
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 740, height: 425),
            styleMask: [.titled, .closable], backing: .buffered, defer: false)
        super.init(window: window)
        for field in [self.directory, self.name, password, visiblePassword] { nativeLiteralField(field) }
        nativeSetWindowTitle(window, title)
        window.isReleasedWhenClosed = false
        window.delegate = self
        self.directory.stringValue = directory
        self.name.stringValue = name
        self.directory.setAccessibilityLabel(L("Extract to"))
        self.name.setAccessibilityLabel(LE("Separate destination folder name"))
        split.setAccessibilityLabel(LE("Separate destination folder name"))
        password.setAccessibilityLabel(LE("Password"))
        visiblePassword.setAccessibilityLabel(LE("Password"))
        pathMode.setAccessibilityLabel(L("Path mode"))
        overwriteMode.setAccessibilityLabel(L("Overwrite mode"))
        // As upstream's CBS_DROPDOWN: the history listed, nothing completed.
        self.directory.usesDataSource = false
        self.directory.completes = false
        self.directory.numberOfVisibleItems = 16
        for field in [self.directory, self.name, password, visiblePassword] {
            field.cell?.sendsActionOnEndEditing = false
            // The folder's box has no action: a combo box sends it for a pick
            // from its list too. Return in it is OK's while its list is not
            // dropped down (control(_:textView:doCommandBy:)).
            if field !== self.directory {
                field.target = self
                field.action = #selector(submit)
            }
            field.delegate = self
            field.usesSingleLineMode = true
            field.cell?.isScrollable = true
            field.cell?.wraps = false
        }
        for (control, option) in [(pathMode, ZPF_E_PATH_MODE), (overwriteMode, ZPF_E_OVERWRITE_MODE)] {
            var index: Int64 = 0
            while let text = zpf_extract_choice(Int32(option), index) {
                control.addItem(withTitle: L(String(cString: text)))
                index += 1
            }
            control.selectItem(at: Int(try value(option)))
            control.tag = Int(option)
            control.target = self
            control.action = #selector(choiceChanged(_:))
        }
        for (button, option) in [
            (split, ZPF_E_SPLIT), (eliminate, ZPF_E_ELIM_DUP),
            (showPassword, ZPF_E_SHOW_PASSWORD), (security, ZPF_E_SECURITY)
        ] {
            button.state = try value(option) != 0 ? .on : .off
            button.tag = Int(option)
            button.target = self
            button.action = #selector(checkChanged(_:))
        }
        // A presentation-model capability cannot enable unimplemented native dispatch.
        ok.isEnabled = false
        security.isEnabled = false
        ok.toolTip = L("Extraction worker integration is pending.")
        help.target = self
        help.action = #selector(showHelp)
        help.toolTip = L("Read built-in extraction guidance. No internet connection is required.")
        security.toolTip = L("Windows file security restoration is unavailable on macOS.")
        browse.target = self
        browse.action = #selector(chooseDirectory)
        cancel.target = self
        cancel.action = #selector(dismiss)
        cancel.keyEquivalent = "\u{1b}"
        errorLabel.textColor = .systemRed
        errorLabel.setAccessibilityLabel(L("Extract error"))
        visiblePassword.isHidden = true
        passwordBox.title = LE("Password")
        let passwordStack = NSStackView(views: [password, visiblePassword, showPassword])
        passwordStack.orientation = .vertical
        passwordStack.alignment = .leading
        passwordStack.spacing = 8
        passwordStack.detachesHiddenViews = true
        let passwordContent = passwordBox.contentView!
        passwordStack.translatesAutoresizingMaskIntoConstraints = false
        passwordContent.addSubview(passwordStack)
        NSLayoutConstraint.activate([
            passwordBox.widthAnchor.constraint(equalToConstant: 320),
            passwordBox.heightAnchor.constraint(equalToConstant: 125),
            passwordStack.leadingAnchor.constraint(equalTo: passwordContent.leadingAnchor, constant: 8),
            passwordStack.trailingAnchor.constraint(equalTo: passwordContent.trailingAnchor, constant: -8),
            passwordStack.topAnchor.constraint(equalTo: passwordContent.topAnchor, constant: 8),
            passwordStack.bottomAnchor.constraint(
                lessThanOrEqualTo: passwordContent.bottomAnchor, constant: -8)
        ])
        for field in [password, visiblePassword] {
            field.widthAnchor.constraint(equalToConstant: 280).isActive = true
        }
        let destinationRow = NSStackView(views: [self.directory, browse])
        destinationRow.spacing = 8
        let nameRow = NSStackView(views: [split, self.name])
        nameRow.spacing = 6
        let left = NSStackView(views: [nameRow, pathLabel, pathMode, eliminate, overwriteLabel, overwriteMode]
        )
        left.orientation = .vertical
        left.alignment = .leading
        left.spacing = 10
        let right = NSStackView(views: [passwordBox, security])
        right.orientation = .vertical
        right.alignment = .leading
        right.spacing = 18
        let columns = NSStackView(views: [left, right])
        columns.alignment = .top
        columns.spacing = 24
        let buttons = NSStackView(views: [ok, cancel, help])
        buttons.spacing = 8
        let buttonRow = NSStackView(views: [NSView(), buttons])
        let layout = NSStackView(views: [
            directoryLabel, destinationRow, columns, errorLabel, buttonRow
        ])
        layout.orientation = .vertical
        layout.alignment = .leading
        layout.spacing = 12
        let content = window.contentView!
        layout.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(layout)
        // The left column's width, below its check box's resistance to
        // compression: a longer language widens the column, and the window
        // with it, rather than cutting the box's title short.
        let leftWidth = left.widthAnchor.constraint(equalToConstant: 350)
        leftWidth.priority = .defaultHigh - 1
        NSLayoutConstraint.activate([
            layout.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 20),
            layout.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -20),
            layout.topAnchor.constraint(equalTo: content.topAnchor, constant: 20),
            layout.bottomAnchor.constraint(lessThanOrEqualTo: content.bottomAnchor, constant: -16),
            destinationRow.widthAnchor.constraint(equalTo: layout.widthAnchor),
            columns.widthAnchor.constraint(equalTo: layout.widthAnchor),
            leftWidth,
            nameRow.widthAnchor.constraint(equalTo: left.widthAnchor),
            pathMode.widthAnchor.constraint(equalTo: left.widthAnchor),
            overwriteMode.widthAnchor.constraint(equalTo: left.widthAnchor),
            errorLabel.widthAnchor.constraint(equalTo: layout.widthAnchor),
            buttonRow.widthAnchor.constraint(equalTo: layout.widthAnchor)
        ])
        window.initialFirstResponder = self.directory
    }
    @objc func showHelp() {
        let alert = NSAlert()
        alert.messageText = L("Extract Help")
        // What both frontends say first (zpf_help_text), then this guide's own.
        alert.informativeText =
            HelpText.topic(ZPF_HELP_EXTRACT) + "\n\n"
            + L(
                "Full pathnames keep the folder tree and No pathnames uses file names only; both stay inside the selected destination. Absolute pathnames writes files stored with their original locations to those locations, after asking when that is outside the destination. Windows file security restoration is unavailable.\n\nSelect the separate-folder checkbox to add the displayed folder name. A * in the folder is replaced by each archive's name, so several archives each get their own folder. Eliminate duplication removes one enclosing folder when its name matches the destination.\n\nAsk prompts on conflicts. Overwrite replaces files; Skip keeps existing files. Auto rename renames the incoming file; Auto rename existing files renames the old file.\n\nPasswords are used only for this operation and are not saved. OK saves non-secret choices and prepares extraction; Cancel discards unapplied choices. Completed files and empty folders may remain after cancellation or failure. In a batch, an archive that cannot be opened is listed and the next is extracted; a cancellation stops the batch.\n\nThis built-in guide works offline. Help leaves your draft unchanged and never starts extraction. Preview dialogs keep OK unavailable."
            )
        alert.addButton(withTitle: L("OK"))
        alert.runModalDeclining()
    }
    /// Explicit production opt-in; preview callers keep disabled execution controls.
    func configureSubmission(identity: ArchiveReadIdentity, names: [String]?) throws {
        try configureSubmission(source: .retained(identity, names))
    }
    func configureSubmission(source: ExtractSource) throws {
        self.source = nil
        batchFiles = nil
        submittedOperations = []
        ok.isEnabled = false
        try source.validate()
        try configureConfinedChoices()
        self.source = source
        ok.target = self
        ok.action = #selector(submit)
        ok.keyEquivalent = "\r"
        ok.toolTip = nil
        ok.isEnabled = true
    }
    /// One dialog, independent per-archive operations. No source probing or writes.
    func configureBatch(files: [String]) throws {
        source = nil
        batchFiles = nil
        submittedOperations = []
        ok.isEnabled = false
        guard files.count > 1 else { throw Failure.invalidText }
        for path in files { try ExtractSource.file(path).validate() }
        try configureSubmission(source: .file(files[0]))
        batchFiles = files
    }
    @objc func submit() {
        guard ok.isEnabled, let source, submittedOperations.isEmpty else { return }
        do {
            // As upstream's OK, the folder typed or picked goes first in the
            // history before the destination is read (a folder that then
            // fails is kept too); out of memory ends 7zpfm at the fatal exit.
            try saveHistory()
            let requests: [ExtractOperationRequest]
            if let batchFiles {
                // One operation for every archive; a '*' in the folder is each
                // archive's name, which the core fills in once it has opened.
                requests = [
                    try ExtractOperationRequest(
                        source: .files(batchFiles, folders: nil), options: prepareRequest())
                ]
            } else {
                requests = [try ExtractOperationRequest(source: source, options: prepareRequest())]
            }
            let operations = try requests.map { try ExtractOperationController(request: $0) }
            // All drafts and controllers exist before any preference write. Workers
            // remain unstarted until the caller runs them in order.
            try saveConfinedChoices()
            submittedOperations = operations
            dismiss()
        } catch {
            errorLabel.stringValue =
                (error as? SettingsFailure)?.message
                ?? L("Cannot prepare extraction (%1).", errorText(error))
        }
    }
    func runOperationsSubmission() -> [ExtractOperationController] {
        guard source != nil, ok.isEnabled else { return [] }
        submittedOperations = []
        run()
        let operations = submittedOperations
        submittedOperations = []
        return operations
    }
    func runSubmission() -> ExtractOperationController? {
        // Single-operation callers must not silently discard a batch.
        guard batchFiles == nil else { return nil }
        return runOperationsSubmission().first
    }
    /// This prepares choices only. It never enables execution or writes preferences.
    func configureConfinedChoices() throws {
        source = nil
        batchFiles = nil
        submittedOperations = []
        ok.isEnabled = false
        confined = true
        preferencesReadable = false
        // Upstream's remembered values, each read on its own: one that
        // cannot be read keeps its default. Out of memory, small settings
        // outside any operation, ends 7zpfm at the fatal exit, as Qt's and
        // GTK's dialogs do, never advice to reset settings.
        let loaded = zpf_extract_load(model.handle, zpfm_settings_get)
        if loaded == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        guard loaded == ZPFM_OK else { throw Failure.core(Int32(truncatingIfNeeded: loaded)) }
        // The folders extracted to before, listed below the proposed folder,
        // which stays the text.
        do {
            history = try PathHistory(ZPF_HISTORY_EXTRACT)
        } catch let error as EngineError where error.code == ZPFM_ERR_NO_MEM {
            outOfMemoryExit()
        }
        let proposed = directory.stringValue
        directory.removeAllItems()
        directory.addItems(withObjectValues: history?.entries ?? [])
        directory.stringValue = proposed
        pathMode.selectItem(at: Int(try value(ZPF_E_PATH_MODE)))
        overwriteMode.selectItem(at: Int(try value(ZPF_E_OVERWRITE_MODE)))
        split.state = try value(ZPF_E_SPLIT) != 0 ? .on : .off
        eliminate.state = try value(ZPF_E_ELIM_DUP) != 0 ? .on : .off
        showPassword.state = try value(ZPF_E_SHOW_PASSWORD) != 0 ? .on : .off
        password.isHidden = showPassword.state == .on
        visiblePassword.isHidden = showPassword.state != .on
        name.isHidden = split.state != .on
        // The folder box as upstream's dialog opens: the folder, or with
        // the separate folder off the whole path, the archive's folder
        // included.
        let opening = ExtractDestination.opening(
            folder: proposed, name: try text(ZPF_E_NAME), split: try value(ZPF_E_SPLIT) != 0)
        guard let path = opening.path else {
            throw Failure.core(Int32(truncatingIfNeeded: opening.result))
        }
        try setText(ZPF_E_DIRECTORY, path)
        preferencesReadable = true
        errorLabel.stringValue = ""
    }
    /// Call only after operation validation. A failure leaves the draft and window intact.
    func saveConfinedChoices() throws {
        guard confined, preferencesReadable else { throw Failure.core(-1) }
        // As upstream's dialog ignores the result of saving its choices
        // (ExtractDialog.cpp), a failed save is not reported; one out of
        // memory, outside any operation, ends 7zpfm at the fatal exit before
        // the operations are published.
        let saved = ExtractController.saveFailure ?? zpf_extract_save(model.handle, zpfm_settings_set)
        if saved == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        errorLabel.stringValue = ""
    }
    /// The folder typed or picked, with the separate folder's name, first in
    /// the history; the core decides whether the entry chosen last is still
    /// picked. Out of memory, outside any operation, ends 7zpfm at the fatal
    /// exit, as the choices' save does.
    private func saveHistory() throws {
        guard let history else { return }
        try exitingOnOutOfMemory {
            try history.saveExtract(
                directory: directory.currentEditor()?.string ?? directory.stringValue,
                name: split.state == .on ? (name.currentEditor()?.string ?? name.stringValue) : nil,
                picked: directory.indexOfSelectedItem)
        }
    }
    /// Copies the current draft only. Does not save choices, create directories,
    /// accept the dialog, or retain a source identity. Validate the source separately.
    func prepareRequest(name overrideName: String? = nil, split overrideSplit: Bool? = nil) throws
        -> ExtractRequest
    {
        guard confined, preferencesReadable else {
            throw SettingsFailure(
                message: L("Load confined extraction choices before preparing an operation."))
        }
        // Read controls directly to include edits whose delegate notification has
        // not yet arrived (for example, pressing OK while a field is being edited).
        return try ExtractRequest(
            base: base, directory: directory.currentEditor()?.string ?? directory.stringValue,
            name: overrideName ?? name.currentEditor()?.string ?? name.stringValue,
            split: try overrideSplit ?? (value(ZPF_E_SPLIT) != 0), pathMode: try value(ZPF_E_PATH_MODE),
            overwriteMode: try value(ZPF_E_OVERWRITE_MODE),
            eliminateDuplicate: try value(ZPF_E_ELIM_DUP) != 0,
            password: showPassword.state == .on
                ? (visiblePassword.currentEditor()?.string ?? visiblePassword.stringValue)
                : (password.currentEditor()?.string ?? password.stringValue))
    }
    required init?(coder: NSCoder) { fatalError("Use init(title:directory:name:)") }
    func control(_ control: NSControl, textView: NSTextView, doCommandBy selector: Selector) -> Bool {
        guard control === directory, directory.cell?.isAccessibilityExpanded() != true,
            selector == #selector(NSResponder.insertNewline(_:))
        else { return false }
        submit()
        return true
    }
    func value(_ option: Int) throws -> Int64 {
        guard (0..<ZPF_E_OPTION_COUNT).contains(option) else { throw Failure.core(-1) }
        var value: Int64 = 0
        let result = zpf_extract_get(model.handle, Int32(option), &value)
        guard result == 0 else { throw Failure.core(result) }
        return value
    }
    func text(_ field: Int) throws -> String {
        guard (0..<ZPF_E_TEXT_COUNT).contains(field) else { throw Failure.core(-1) }
        guard let borrowed = zpf_extract_text(model.handle, Int32(field)),
            let text = String(validatingCString: borrowed)
        else {
            throw Failure.invalidText
        }
        return text
    }
    func setText(_ field: Int, _ text: String) throws {
        guard (0..<ZPF_E_TEXT_COUNT).contains(field) else { throw Failure.core(-1) }
        let result =
            try ExtractController.modelFailure
            ?? withEngineText(text) { zpf_extract_set_text(model.handle, Int32(field), $0) }
        // The model out of memory keeps its old text, which the extraction
        // would then read: the fatal exit.
        if Int64(result) == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        guard result == 0 else { throw Failure.core(result) }
        switch field {
        case ZPF_E_DIRECTORY: directory.stringValue = text
        case ZPF_E_NAME: name.stringValue = text
        case ZPF_E_PASSWORD:
            // Do not duplicate plaintext into the hidden field.
            if showPassword.state == .on {
                visiblePassword.stringValue = text
                password.stringValue = ""
            } else {
                password.stringValue = text
                visiblePassword.stringValue = ""
            }
        default: break
        }
        errorLabel.stringValue = ""
    }
    func controlTextDidChange(_ notification: Notification) {
        guard let field = notification.object as? NSTextField else { return }
        let key: Int
        if field === directory {
            key = ZPF_E_DIRECTORY
        } else if field === name {
            key = ZPF_E_NAME
        } else if field === password || field === visiblePassword {
            key = ZPF_E_PASSWORD
        } else {
            return
        }
        let typed = field.stringValue
        do { try setText(key, typed) } catch {
            field.stringValue = (try? text(key)) ?? ""
            // Every password field refuses a NUL in the same words.
            errorLabel.stringValue =
                key == ZPF_E_PASSWORD && passwordHoldsNul(typed)
                ? frontendText(ZPF_FRONTEND_TEXT_PASSWORD_NUL) : String(describing: error)
        }
    }
    @objc func choiceChanged(_ sender: NSPopUpButton) {
        guard sender === pathMode || sender === overwriteMode else { return }
        let result = zpf_extract_set(model.handle, Int32(sender.tag), Int64(sender.indexOfSelectedItem))
        if result != 0 {
            errorLabel.stringValue = L("Cannot apply extraction choice (%1).", resultText(Int64(result)))
        }
    }
    @objc func checkChanged(_ sender: NSButton) {
        guard [split, eliminate, showPassword].contains(sender) else { return }
        let result = zpf_extract_set(model.handle, Int32(sender.tag), sender.state == .on ? 1 : 0)
        guard result == 0 else {
            errorLabel.stringValue = L("Cannot apply extraction choice (%1).", resultText(Int64(result)))
            return
        }
        name.isHidden = split.state != .on
        if sender === showPassword {
            let reveal = sender.state == .on
            // The text of the field being hidden moves to the one shown.
            let hiding = reveal ? password : visiblePassword
            let text = hiding.currentEditor()?.string ?? hiding.stringValue
            // End field editing before hiding it so the field editor cannot retain visible text.
            window?.makeFirstResponder(sender)
            password.isHidden = reveal
            visiblePassword.isHidden = !reveal
            do { try setText(ZPF_E_PASSWORD, text) } catch {
                // The password stays in its field, shown or hidden as before,
                // and the reason is said.
                sender.state = reveal ? .off : .on
                _ = zpf_extract_set(model.handle, Int32(ZPF_E_SHOW_PASSWORD), reveal ? 0 : 1)
                password.isHidden = !reveal
                visiblePassword.isHidden = reveal
                errorLabel.stringValue = errorText(error)
            }
        }
    }
    /// Upstream's "..." (MyBrowseForFolder): its instruction, starting at the
    /// box's folder; it can make a folder.
    @objc func chooseDirectory() {
        let picker = NSOpenPanel()
        picker.title = L("Specify a location for extracted files.")
        picker.message = L("Specify a location for extracted files.")
        picker.canChooseDirectories = true
        picker.canChooseFiles = false
        picker.allowsMultipleSelection = false
        picker.canCreateDirectories = true
        if directory.stringValue.hasPrefix("/") {
            picker.directoryURL = fileURL(directory.stringValue)
        }
        if picker.runModal() == .OK, let url = picker.url {
            do { try setText(ZPF_E_DIRECTORY, storedPath(url.path)) } catch {
                errorLabel.stringValue = L("Cannot use the selected directory.")
            }
        }
    }
    @objc func dismiss() {
        source = nil
        batchFiles = nil
        ok.isEnabled = false
        window?.makeFirstResponder(nil)
        // Clear operation-local text on every dismissal: both fields, and the
        // model's copy, which an empty text always replaces. Nothing is
        // allocated on either side, so the reset cannot fail: the empty text
        // is a NUL on the stack, not a copy (withEngineText's can run out of
        // memory), and the core's empty string needs no storage.
        // This is not a secure-memory erasure guarantee.
        password.stringValue = ""
        visiblePassword.stringValue = ""
        let empty: CChar = 0
        _ = withUnsafePointer(to: empty) { zpf_extract_set_text(model.handle, Int32(ZPF_E_PASSWORD), $0) }
        if running { NSApp.stopModal() }
        window?.orderOut(nil)
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        dismiss()
        return false
    }
    func run() {
        guard !running, let window else { return }
        running = true
        window.center()
        window.makeKeyAndOrderFront(nil)
        NSApp.runModal(for: window)
        running = false
        dismiss()
    }
}
