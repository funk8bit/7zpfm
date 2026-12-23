import AppKit
import CZpfm
import Zpfm

/// Preview by default; explicit source configuration enables validated submission.
@MainActor final class CompressionController: NSWindowController, NSWindowDelegate, NSComboBoxDelegate {
    let directory = NSTextField(labelWithString: "")
    /// The archive's name, listing the archives used before (Compression/ArcHistory).
    let archive = NSComboBox()
    /// The archive's name as typed or last shown, which a list pick whose
    /// format is not chosen puts back: the list shows its entry first.
    private var shownName = ""
    private var history: PathHistory?
    let browse = NSButton(title: "...", target: nil, action: nil)
    let choices: CompressionChoices
    let hardwareThreads: NSTextField
    let volumes = NSComboBox()
    let volumeDiagnostic = NSTextField(wrappingLabelWithString: "")
    let parameters = NSTextField(string: "")
    let parameterDiagnostic = NSTextField(wrappingLabelWithString: "")
    let advanced = NSButton(title: LD("Options"), target: nil, action: nil)
    /// What Options sets, as upstream's summary beside the button.
    let optionsSummary = NSTextField(labelWithString: "")
    let update = NSPopUpButton(), path = NSPopUpButton()
    let optionsTitle = NSTextField(labelWithString: LD("Options"))
    let sfx = NSButton(checkboxWithTitle: LD("Create SF&X archive"), target: nil, action: nil)
    let delete = NSButton(checkboxWithTitle: LD("Delete files after compression"), target: nil, action: nil)
    let ok = NSButton(title: L("OK"), target: nil, action: nil)
    let cancel = NSButton(title: L("Cancel"), target: nil, action: nil)
    let help = NSButton(title: L("Help"), target: nil, action: nil)
    let notice = NSTextField(wrappingLabelWithString: "")
    var advancedController: CompressionAdvancedController?
    /// Compress and email: no volumes, and the archive is made elsewhere.
    var email = false {
        didSet {
            // The model offers no volumes for it (ZPF_C_FLAG_EMAIL).
            choices.model.setFlag(Int32(ZPF_C_FLAG_EMAIL), email)
            refreshVolumeFeedback()
        }
    }
    private var modal = false
    private var source: CompressionSource?
    /// The source's one file name (gzip, bzip2 and xz take it), read once.
    private var singleFileName: String?
    private var submitting = false
    private(set) var submittedOperation: CompressionOperationController?
    private(set) var consent: CompressionConsent?
    // Tests inject the chooser result; the real Browse action uses the same projection.
    var transformSubmission: ((CompressionRequest) throws -> CompressionRequest)?
    /// Once OK has passed its checks, the items the request acts on, which may
    /// be fewer (Tree view's question before Delete files after compression);
    /// nil ends the command, the dialog closed.
    var reviseSource: ((CompressionRequest, CompressionSource) throws -> CompressionSource?)?
    /// Browse's chooser: the path it starts at, the filters' labels and the
    /// one selected; the path and the filter chosen, nil for Cancel.
    var chooseArchive: ((URL, [String], Int) -> (URL, Int)?)?

    /// archiveURL: the folder and the proposed name, with the extension of
    /// the format it was proposed for (7z). cpus 0 and ramBytes -1 take this
    /// machine's.
    init(archiveURL: URL, cpus: Int64 = 0, ramBytes: Int64 = -1) throws {
        let right = NSStackView()
        right.orientation = .vertical
        right.alignment = .leading
        right.spacing = 12
        choices = try CompressionChoices(cpus: cpus, ramBytes: ramBytes, encryptionContainer: right)
        hardwareThreads = NSTextField(labelWithString: choices.model.cpusText)
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 890, height: 680),
            styleMask: [.titled, .closable], backing: .buffered, defer: false)
        super.init(window: window)
        for field in [directory, archive, volumes, parameters] { nativeLiteralField(field) }
        nativeSetWindowTitle(window, LD("Add to Archive"))
        window.delegate = self
        window.isReleasedWhenClosed = false
        projectArchive(archiveURL)
        archive.setAccessibilityLabel(LD("&Archive:"))
        // As upstream's CBS_DROPDOWN: the history listed, nothing completed.
        archive.usesDataSource = false
        archive.completes = false
        archive.numberOfVisibleItems = 20
        archive.delegate = self
        window.initialFirstResponder = archive
        for field in [
            archive, parameters, choices.encryption.password, choices.encryption.reenter,
            choices.encryption.visiblePassword, choices.encryption.visibleReenter
        ] {
            field.usesSingleLineMode = true
            field.cell?.isScrollable = true
            field.cell?.sendsActionOnEndEditing = false
            field.target = self
            field.action = #selector(submit)
        }
        // The archive box's action is a pick from its list, which a combo box
        // sends once it shows the entry; Return is OK's
        // (control(_:textView:doCommandBy:)).
        archive.action = #selector(archivePicked)
        browse.target = self
        browse.action = #selector(browseArchive)
        browse.setAccessibilityLabel(L("Browse for archive destination"))
        update.addItems(withTitles: [
            LD("Add and replace files"), LD("Update and add files"), LD("Freshen existing files"),
            LD("Synchronize files")
        ])
        path.addItems(withTitles: [LD("Relative pathnames"), LD("Full pathnames"), LD("Absolute pathnames")])
        func row(_ caption: String, _ control: NSView) -> NSStackView {
            control.setAccessibilityLabel(caption)
            let stack = NSStackView(views: [NSTextField(labelWithString: caption), control])
            stack.spacing = 10
            return stack
        }
        // No "Compress shared files": macOS always reads files that other programs
        // have open for writing, which is all that upstream option does
        // (docs/limitations.md).
        let options = NSStackView(views: [optionsTitle, sfx, delete])
        options.orientation = .vertical
        options.alignment = .leading
        options.spacing = 8
        optionsTitle.font = .boldSystemFont(ofSize: NSFont.systemFontSize)
        right.insertArrangedSubview(row(LD("&Update mode:"), update), at: 0)
        right.insertArrangedSubview(row(LD("Path mode:"), path), at: 1)
        right.insertArrangedSubview(options, at: 2)
        // Upstream's presets (zpf_volume_size_choice); text after a size's unit is ignored.
        volumes.addItems(withObjectValues: [""] + FilePartsDestinationController.presets)
        volumes.stringValue = ""
        volumes.isEditable = true
        volumes.widthAnchor.constraint(equalToConstant: 492).isActive = true
        volumes.setAccessibilityLabel(LD("Split to &volumes, bytes:"))
        volumes.delegate = self
        volumes.target = self
        volumes.action = #selector(volumeChoiceChanged)
        volumeDiagnostic.textColor = .systemRed
        volumeDiagnostic.setAccessibilityLabel(L("Volume size validation"))
        volumeDiagnostic.widthAnchor.constraint(equalToConstant: 492).isActive = true
        volumeDiagnostic.maximumNumberOfLines = 2
        volumeDiagnostic.heightAnchor.constraint(equalToConstant: 32).isActive = true
        parameters.setAccessibilityLabel(LD("Parameters:"))
        parameters.delegate = self
        parameters.widthAnchor.constraint(equalToConstant: 492).isActive = true
        parameterDiagnostic.textColor = .systemRed
        parameterDiagnostic.setAccessibilityLabel(L("Parameter validation"))
        parameterDiagnostic.widthAnchor.constraint(equalToConstant: 492).isActive = true
        // Keep the two-column composition stable, even for long core diagnostics.
        // Its three lines, the last truncated: a truncating line break mode
        // would draw one line only.
        parameterDiagnostic.maximumNumberOfLines = 3
        parameterDiagnostic.cell?.truncatesLastVisibleLine = true
        parameterDiagnostic.heightAnchor.constraint(equalToConstant: 48).isActive = true
        (choices.controls[.threads]!.superview as! NSStackView).addArrangedSubview(hardwareThreads)
        let left = NSStackView(views: [
            choices,
            NSTextField(labelWithString: LD("Split to &volumes, bytes:")), volumes, volumeDiagnostic,
            NSTextField(labelWithString: LD("Parameters:")), parameters, parameterDiagnostic,
            NSStackView(views: [advanced, optionsSummary])
        ])
        left.orientation = .vertical
        left.alignment = .leading
        left.spacing = 10
        let columns = NSStackView(views: [left, right])
        columns.alignment = .top
        columns.spacing = 24
        let nameRow = NSStackView(views: [NSTextField(labelWithString: LD("&Archive:")), archive, browse])
        nameRow.spacing = 10
        archive.widthAnchor.constraint(greaterThanOrEqualToConstant: 680).isActive = true
        sfx.isEnabled = false
        sfx.toolTip = LD("No portable self-extracting module is available.")
        for button in [advanced, ok] {
            button.isEnabled = false
            button.toolTip = L("Not available in this macOS preview.")
        }
        help.target = self
        help.action = #selector(showHelp)
        help.toolTip = L("Read built-in compression guidance. No internet connection is required.")
        cancel.target = self
        cancel.action = #selector(dismiss)
        cancel.keyEquivalent = "\u{1b}"
        let buttons = NSStackView(views: [ok, cancel, help])
        buttons.spacing = 8
        let outer = NSStackView(views: [directory, nameRow, columns, notice, buttons])
        outer.orientation = .vertical
        outer.alignment = .leading
        outer.spacing = 14
        notice.widthAnchor.constraint(equalTo: columns.widthAnchor).isActive = true
        let content = window.contentView!
        outer.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(outer)
        NSLayoutConstraint.activate([
            outer.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 20),
            outer.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -20),
            outer.topAnchor.constraint(equalTo: content.topAnchor, constant: 20),
            outer.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -20)
        ])
        window.setContentSize(content.fittingSize)
        window.center()
        choices.didRefresh = { [weak self] in
            self?.refreshAdvanced()
            self?.refreshParameterFeedback()
            self?.refreshVolumeFeedback()
        }
        choices.didFail = { [weak self] in self?.ok.isEnabled = false }
        refreshParameterFeedback()
        refreshVolumeFeedback()
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) has not been implemented") }

    @objc func showHelp() {
        let alert = NSAlert()
        alert.messageText = L("Add to Archive Help")
        // What both frontends say first (zpf_help_text), then this guide's own.
        alert.informativeText =
            HelpText.topic(ZPF_HELP_ADD) + "\n\n"
            + L(
                "Choose the destination with Archive or Browse. Format controls the available methods, dictionary, threads and encryption. Memory figures are estimates. Self-extracting archives are unavailable.\n\nUpdate mode decides how existing entries are replaced or retained. Synchronize files can remove entries missing from the selected input. Review destination and source choices before confirming.\n\nSplit to volumes accepts sizes such as 10M or 1G; the last size repeats. Volumes are always new: an existing archive or volume set is not updated. ZIP volumes are not spanned-disk ZIP.\n\nParameters passes each word to the compression after the dialog's own settings; the compression refuses what it does not take. Options sets how links and times are stored; its choices are remembered.\n\nPasswords are not saved. OK validates choices and requests any required confirmation before saving non-secret preferences and preparing compression. Cancel discards unapplied choices. Published output may remain after cancellation or failure; Delete files after compression can remove source files after success.\n\nThis built-in guide works offline. Help leaves your draft unchanged and never starts compression. Preview dialogs keep OK unavailable."
            )
        alert.addButton(withTitle: L("OK"))
        alert.runModalDeclining()
    }

    /// An archive picked from the list, as upstream's CBN_SELCHANGE: the format
    /// its extension names (ArcPath_WasChanged), then its folder and name
    /// (SetArcPathFields), in place of the entry the list put there. A format
    /// that is not chosen puts the name back as it was.
    @objc func archivePicked() {
        guard let history, history.entries.indices.contains(archive.indexOfSelectedItem) else { return }
        let path = history.entries[archive.indexOfSelectedItem]
        do {
            if let format = try choices.model.formatForPath(path), !choices.chooseFormat(format) {
                archive.abortEditing()
                archive.stringValue = shownName
                return
            }
        } catch {
            notice.stringValue = L("Cannot prepare compression: %1", errorText(error))
            archive.abortEditing()
            archive.stringValue = shownName
            return
        }
        showArchivePath(path)
    }
    /// Its folder and name, as upstream's SetArcPathFields
    /// (zpf_compress_path_parts).
    private func showArchivePath(_ path: String) {
        archive.abortEditing()
        do {
            let parts = try withEngineText(path) { text in
                try [Int64(0), 1].map { part in
                    let made = coreTextResult { _, _, out, capacity in
                        zpf_compress_path_parts(text, part, out, capacity)
                    }
                    guard made.result == ZPFM_OK else { throw EngineError(code: made.result) }
                    return made.text
                }
            }
            directory.stringValue = parts[0]
            archive.stringValue = parts[1]
            shownName = parts[1]
        } catch {
            notice.stringValue = L("Cannot prepare compression: %1", errorText(error))
        }
    }
    func control(_ control: NSControl, textView: NSTextView, doCommandBy commandSelector: Selector) -> Bool {
        // Return in a combo box is OK's while its list is not dropped down.
        guard control === volumes || control === archive,
            (control as? NSComboBox)?.cell?.isAccessibilityExpanded() != true,
            commandSelector == #selector(NSResponder.insertNewline(_:))
        else {
            return false
        }
        submit()
        return true
    }
    func controlTextDidChange(_ notification: Notification) {
        guard let field = notification.object as? NSTextField else { return }
        if field === parameters {
            // The model keeps each format's text, so a format change keeps what
            // was typed (upstream's SaveOptionsInMem reads the field first).
            do {
                try choices.model.setParameters(parameters.currentEditor()?.string ?? parameters.stringValue)
                refreshParameterFeedback()
            } catch {
                refreshParameterFeedback()
                showParameterDiagnostic(errorText(error))
            }
        }
        if field === volumes { refreshVolumeFeedback() }
        if field === archive { shownName = archive.currentEditor()?.string ?? archive.stringValue }
    }
    func controlTextDidEndEditing(_ notification: Notification) {
        controlTextDidChange(notification)
    }
    /// Feedback only: future request preparation must validate again against the
    /// final model. Do not cache successful values or commit preferences here.
    func refreshParameterFeedback() {
        let draft = parameters.currentEditor()?.string ?? parameters.stringValue
        var diagnostic = ""
        do {
            _ = try choices.parameters(draft)
        } catch CompressionModel.Failure.parameters(_, let message) {
            diagnostic = message
        } catch {
            diagnostic = L("Cannot validate compression parameters: %1", errorText(error))
        }
        showParameterDiagnostic(diagnostic)
    }
    private func showParameterDiagnostic(_ diagnostic: String) {
        parameterDiagnostic.stringValue = diagnostic
        parameterDiagnostic.toolTip = diagnostic.isEmpty ? nil : diagnostic
        parameterDiagnostic.setAccessibilityValue(diagnostic)
    }

    private func projectArchive(_ url: URL) {
        guard url.isFileURL else { return }
        let folder = url.deletingLastPathComponent().path
        directory.stringValue = folder.hasSuffix("/") ? folder : folder + "/"
        archive.stringValue = url.lastPathComponent
        shownName = url.lastPathComponent
    }
    /// The archive extension of a format (the core's table), never the format's
    /// name. The format's name is the dialog's: out of memory copying it ends
    /// 7zpfm at the fatal exit.
    static func archiveSuffix(for format: String) throws -> String {
        let suffix = try exitingOnOutOfMemory { try withEngineText(format) { zpf_archive_extension($0) } }
        guard let suffix else { throw CompressionModel.Failure.invalidSnapshot }
        return String(cString: suffix)
    }
    /// The archive's name after a format change, as upstream's SetArchiveName2
    /// (shared core rule): gzip, bzip2 and xz name it after the one file, the
    /// others take the extension of the format; the format's own Parameters
    /// text is shown. Only explicit format actions in an enabled submission
    /// rename the draft; acceptance never rewrites it. Out of memory ends
    /// 7zpfm at the fatal exit (in the model); the old name is never kept.
    func formatChanged(previous: String?) throws {
        parameters.abortEditing()
        parameters.stringValue = choices.model.parameters
        refreshParameterFeedback()
        guard source != nil else { return }
        var name = archive.currentEditor()?.string ?? archive.stringValue
        // When the dialog opens, the proposal (made for 7z) gives its stem, as
        // 7zFM proposes the name without an extension (CreateArchiveName); a
        // name of another extension is the caller's own and is kept.
        if previous == nil {
            guard name.lowercased().hasSuffix(".7z") else { return }
            name.removeLast(3)
        }
        let renamed = try choices.model.archiveName(name, previous: previous, original: singleFileName)
        archive.abortEditing()
        archive.stringValue = renamed
        shownName = renamed
    }
    @objc private func browseArchive() {
        let name = archive.currentEditor()?.string ?? archive.stringValue
        // As upstream's Browse, an incorrect archive path is reported first;
        // the panel starts at the name as typed, made whole.
        let initial: URL
        let filters: (filters: [(label: String, patterns: [String])], initial: Int)
        do {
            initial = fileURL(
                try CompressionRequest.destination(
                    directory: directory.stringValue, archive: name, extension: ""))
            filters = try choices.model.browseFilters()
        } catch {
            // "Incorrect archive path", or out of memory.
            let alert = NSAlert()
            alert.alertStyle = .warning
            alert.messageText = LD("Add to Archive")
            alert.informativeText = errorText(error)
            alert.runModalDeclining()
            return
        }
        let chosen: (URL, Int)?
        if let chooseArchive {
            chosen = chooseArchive(initial, filters.filters.map(\.label), filters.initial)
        } else {
            chosen = CompressionBrowse.run(
                initial: initial, filters: filters.filters, selected: filters.initial)
        }
        guard let (selected, filter) = chosen, selected.isFileURL else { return }
        // The extension its format's filter adds, and the format it selects,
        // as the history's pick: the format first, then the folder and name.
        do {
            let browsed = try choices.model.browsePath(storedPath(selected.path), filter: filter)
            // A format that is not chosen leaves the draft as it was.
            if let format = browsed.format, !choices.chooseFormat(format) { return }
            showArchivePath(browsed.path)
        } catch {
            notice.stringValue = L("Cannot prepare compression: %1", errorText(error))
        }
    }
    /// Configure before presenting: the selection, then the remembered
    /// choices (upstream's values, read by the core), and the name the format
    /// gives. singleFileName: the one file's name, which gzip, bzip2 and xz
    /// take (Add's plan), nil for several items or a folder. No output or
    /// preference writes occur here.
    func configureSubmission(source: CompressionSource, singleFileName: String? = nil) throws {
        self.source = nil
        submittedOperation = nil
        ok.isEnabled = false
        self.singleFileName = singleFileName
        try choices.setSingleFile(singleFileName != nil)
        // The remembered choices and archives out of memory, small settings
        // outside any operation, end 7zpfm at the fatal exit, as GTK's and
        // Qt's dialogs do, never advice to reset settings.
        choices.model.load()
        history = try exitingOnOutOfMemory { try PathHistory(ZPF_HISTORY_ARCHIVE) }
        let proposed = archive.stringValue
        archive.removeAllItems()
        archive.addItems(withObjectValues: history?.entries ?? [])
        archive.stringValue = proposed
        try choices.restore([:])
        choices.didChangeFormat = { [weak self] previous in try self?.formatChanged(previous: previous) }
        self.source = source
        choices.encryption.reveal(choices.model.flag(Int32(ZPF_C_FLAG_SHOW_PASSWORD)))
        choices.encryption.headers.state = choices.model.flag(Int32(ZPF_C_FLAG_ENCRYPT_HEADERS)) ? .on : .off
        try formatChanged(previous: nil)
        advanced.target = self
        advanced.action = #selector(editAdvanced)
        advanced.isEnabled = true
        advanced.toolTip = nil
        refreshAdvanced()
        ok.target = self
        ok.action = #selector(submit)
        ok.keyEquivalent = "\r"
        ok.toolTip = nil
        ok.isEnabled = true
    }

    /// OK: the core's checks and questions, then the request; the choices are
    /// saved, as upstream's OK saves them, and the dialog closes. A refusal or
    /// a question answered anything but Yes keeps it open.
    @objc func submit() {
        guard !submitting, ok.isEnabled, let source, submittedOperation == nil else { return }
        submitting = true
        defer {
            submitting = false
            consent = nil
        }
        do {
            let confirmation = CompressionConsent(model: choices.model, draft: try prepareDraft())
            consent = confirmation
            guard try confirmation.run(), self.source != nil else { return }
            // As upstream's OK, once its checks have passed, the archive's path,
            // as typed, goes first in the history.
            try history?.saveArchive(
                folder: directory.stringValue, name: archive.currentEditor()?.string ?? archive.stringValue)
            let draft = try prepareRequest()
            let request = try transformSubmission?(draft) ?? draft
            var revised: CompressionSource? = source
            if let reviseSource { revised = try reviseSource(request, source) }
            guard let chosen = revised else {
                close()
                return
            }
            let operation = try CompressionOperationController(
                authorization: CompressionAuthorization(source: chosen, request: request))
            // No scheduling or engine execution occurs until the caller runs it.
            choices.model.save()
            close()
            submittedOperation = operation
        } catch {
            notice.stringValue = L("Cannot prepare compression: %1", errorText(error))
        }
    }

    func runSubmission() -> CompressionOperationController? {
        guard source != nil, ok.isEnabled, !modal else { return nil }
        submittedOperation = nil
        run()
        defer { submittedOperation = nil }
        return submittedOperation
    }

    @objc func dismiss() { close() }
    override func close() {
        source = nil
        submittedOperation = nil
        ok.isEnabled = false
        advanced.isEnabled = false
        choices.encryption.clearSecrets()
        if modal {
            NSApp.stopModal()
            modal = false
        }
        super.close()
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        close()
        return false
    }
    func run() {
        guard !modal, let window else { return }
        modal = true
        window.makeKeyAndOrderFront(nil)
        NSApp.runModal(for: window)
        choices.encryption.clearSecrets()
    }
}

/// Browse's save panel, as upstream's save dialog: the core's filters in a
/// pop-up (the selected format's first), whose patterns the panel's list
/// follows. macOS's panel asks before it replaces a file (docs/limitations.md).
@MainActor final class CompressionBrowse: NSObject, NSOpenSavePanelDelegate {
    let filters: [(label: String, patterns: [String])]
    let popup = NSPopUpButton()
    weak var panel: NSSavePanel?

    init(filters: [(label: String, patterns: [String])], selected: Int) {
        self.filters = filters
        super.init()
        popup.addItems(withTitles: filters.map(\.label))
        if filters.indices.contains(selected) { popup.selectItem(at: selected) }
        popup.target = self
        popup.action = #selector(filterChosen)
        popup.setAccessibilityLabel(L("Save as type:"))
    }

    static func run(initial: URL, filters: [(label: String, patterns: [String])], selected: Int) -> (
        URL, Int
    )? {
        let browse = CompressionBrowse(filters: filters, selected: selected)
        let panel = NSSavePanel()
        browse.panel = panel
        panel.title = LD("Browse")
        panel.directoryURL = initial.deletingLastPathComponent()
        panel.nameFieldStringValue = initial.lastPathComponent
        panel.canCreateDirectories = true
        panel.delegate = browse
        let row = NSStackView(views: [NSTextField(labelWithString: L("Save as type:")), browse.popup])
        row.spacing = 8
        row.edgeInsets = NSEdgeInsets(top: 8, left: 8, bottom: 8, right: 8)
        panel.accessoryView = row
        let response = withExtendedLifetime(browse) { panel.runModal() }
        guard response == .OK, let url = panel.url else { return nil }
        return (url, browse.popup.indexOfSelectedItem)
    }

    @objc func filterChosen() { panel?.validateVisibleColumns() }

    /// Folders, and the files the chosen filter's patterns name ("*" every one).
    func panel(_ sender: Any, shouldEnable url: URL) -> Bool {
        guard filters.indices.contains(popup.indexOfSelectedItem) else { return true }
        let patterns = filters[popup.indexOfSelectedItem].patterns
        if patterns.contains("*") || (try? url.resourceValues(forKeys: [.isDirectoryKey]).isDirectory) == true
        {
            return true
        }
        let name = url.lastPathComponent.lowercased()
        return patterns.contains { pattern in
            pattern.hasPrefix("*.") && name.hasSuffix(String(pattern.dropFirst()).lowercased())
        }
    }
}
