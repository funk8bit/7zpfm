import AppKit
import CZpfm
import Zpfm

/// An edit of an archive's items, as upstream's panel makes each: Rename,
/// Create Folder, Comment and Delete.
enum ArchiveEdit: Sendable, Equatable {
    case rename(name: String, value: String)
    case createFolder(value: String)
    /// The item's comment read (nil), or set to value.
    case comment(name: String, value: String?)
    /// Items of the archive the pane shows at source.
    case delete(source: String, names: [String])
    /// The progress window's title.
    var title: String {
        switch self {
        case .rename: operationTitle(Int64(ZPF_OPERATION_RENAME))
        case .createFolder: L("Create Folder")
        case .comment: operationTitle(Int64(ZPF_OPERATION_COMMENT))
        case .delete: operationTitle(Int64(ZPF_OPERATION_DELETE))
        }
    }
}

struct ArchiveEditRequest: Sendable {
    let identity: ArchiveMutationIdentity
    let edit: ArchiveEdit
    /// An edit the archive cannot take is refused before anything runs; the
    /// names of Rename and Create Folder are their plan's, checked already.
    init(identity: ArchiveMutationIdentity, _ edit: ArchiveEdit) throws {
        switch edit {
        case .rename, .createFolder:
            self.edit = edit
        case let .comment(name, value):
            // A comment the archive cannot take is refused in the core's words
            // (zpf_operation_comment_check).
            guard !name.isEmpty, isEngineText(name), ArchiveEditRequest.accepts(value ?? "") else {
                throw SettingsFailure(
                    message: coreText { zpf_operation_comment_refusal_text($0, $1, $2, $3) })
            }
            self.edit = edit
        case let .delete(_, names):
            guard !names.isEmpty, Set(names).count == names.count,
                names.allSatisfy({ !$0.isEmpty && isEngineText($0) })
            else {
                throw SettingsFailure(message: L("Invalid archive deletion selection."))
            }
            self.edit = edit
        }
        self.identity = identity
    }
    /// Whether an archive takes comment (zpf_operation_comment_check).
    static func accepts(_ comment: String) -> Bool {
        withEngineBytes(comment) { zpf_operation_comment_check($0, $1) == ZPFM_OK }
    }
}

/// Upstream's Comment dialog (ComboDialog): the item's comment on one line, in
/// the words of the plan's dialog step; checked, it takes only a comment an
/// archive takes, and says why in its error line, open.
@MainActor final class ArchiveCommentNameController: NSWindowController, NSWindowDelegate {
    let checked: Bool
    let field = NSTextField(), errorLabel = NSTextField(wrappingLabelWithString: "")
    let ok = NSButton(title: L("OK"), target: nil, action: nil)
    let cancel = NSButton(title: L("Cancel"), target: nil, action: nil)
    /// The text accepted with OK.
    private(set) var value: String?
    init(title: String, caption: String, initial: String, checked: Bool) {
        self.checked = checked
        let window = ProgressWindow(
            contentRect: NSRect(x: 0, y: 0, width: 520, height: 140),
            styleMask: [.titled, .closable, .resizable], backing: .buffered, defer: false)
        super.init(window: window)
        // Upstream's ComboDialog can be resized wider.
        window.minSize = window.frame.size
        nativeSetWindowTitle(window, title)
        window.isReleasedWhenClosed = false
        window.delegate = self
        window.onCancel = { [weak self] in self?.dismiss() }
        field.stringValue = initial
        // Right to left, edited text starts at the right, as Qt's and GTK's.
        field.alignment = nativeLeading
        field.usesSingleLineMode = true
        field.cell?.isScrollable = true
        field.lineBreakMode = .byClipping
        field.setAccessibilityLabel(L("Comment"))
        field.cell?.sendsActionOnEndEditing = false
        field.target = self
        field.action = #selector(submit)
        errorLabel.textColor = .systemRed
        ok.target = self
        ok.action = #selector(submit)
        ok.keyEquivalent = "\r"
        cancel.target = self
        cancel.action = #selector(dismiss)
        cancel.keyEquivalent = "\u{1b}"
        let buttons = NSStackView(views: [NSView(), cancel, ok])
        buttons.spacing = 8
        let rows: [NSView] = [
            NSTextField(labelWithString: NativeLocalisation.caption(caption)), field, errorLabel, buttons
        ]
        let stack = NSStackView(views: rows)
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 10
        stack.translatesAutoresizingMaskIntoConstraints = false
        window.contentView!.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: window.contentView!.leadingAnchor, constant: 16),
            stack.trailingAnchor.constraint(equalTo: window.contentView!.trailingAnchor, constant: -16),
            stack.topAnchor.constraint(equalTo: window.contentView!.topAnchor, constant: 16),
            stack.bottomAnchor.constraint(lessThanOrEqualTo: window.contentView!.bottomAnchor, constant: -16)
        ])
        for row in rows { row.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true }
        window.initialFirstResponder = field
    }
    required init?(coder: NSCoder) { fatalError("Use init(title:caption:initial:checked:)") }
    @objc func submit() {
        guard value == nil else { return }
        guard !checked || ArchiveEditRequest.accepts(field.stringValue) else {
            errorLabel.stringValue = coreText { zpf_operation_comment_refusal_text($0, $1, $2, $3) }
            return
        }
        value = field.stringValue
        dismiss()
    }
    /// The text accepted, or nil for Cancel.
    func run() -> String? {
        window!.center()
        window!.makeKeyAndOrderFront(nil)
        field.selectText(nil)
        NSApp.runModal(for: window!)
        window!.orderOut(nil)
        return value
    }
    @objc func dismiss() {
        NSApp.stopModal()
        window?.orderOut(nil)
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        dismiss()
        return false
    }
}

/// Delete's window counts sizes only, shows each item deleted, and those
/// repacked, as upstream's window shows them, and lists each failure as it
/// comes; the other edits' windows show their own status and item, and list
/// the failures once the edit ends.
private final class ArchiveEditWorker: OperationWorker {
    let request: ArchiveEditRequest
    /// The comment read.
    var loaded: String?
    init(_ owner: ArchiveEditController, _ request: ArchiveEditRequest) {
        self.request = request
        super.init(owner.progress, countsFiles: false) { [owner] in owner.passwordPrompt() }
    }
    override func progress(
        _ files: Int64? = nil, _ bytes: Int64? = nil, _ doneFiles: Int64? = nil, _ doneBytes: Int64? = nil
    ) -> Int64 {
        // A comment's status is the window's title.
        let status: String?, item: String
        switch request.edit {
        case let .rename(name, _): (status, item) = (L("Renaming"), name)
        case let .createFolder(value): (status, item) = (L("Creating folder"), value)
        case let .comment(name, _): (status, item) = (nil, name)
        case .delete: return super.progress(files, bytes, doneFiles, doneBytes)
        }
        let elapsed = window.clock.elapsed
        window.relay.post { [window] in
            window.update(
                zpf_progress_update(
                    total: bytes ?? -1, completed: doneBytes ?? -1, packed: -1,
                    files: -1, files_total: -1, elapsed_ms: elapsed), status: status ?? window.operation,
                path: item)
        }
        return window.clock.wait()
    }
    override func event(_ kind: Int64, _ path: String, _ code: Int64) -> Int64 {
        if case .delete = request.edit { return super.event(kind, path, code) }
        // Publication is already complete at COMMITTED; never turn it into an abort.
        if kind == ZPFM_UPDATE_COMMITTED { return ZPFM_OK }
        if let answer = failures.note(kind, path, code, in: &diagnostics) { return answer }
        return progress()
    }
    func execute() -> Int64 {
        let initial = progress()
        guard initial == ZPFM_OK else { return initial }
        var callbacks = self.callbacks()
        let identity = request.identity
        switch request.edit {
        case let .rename(name, value): return identity.rename(name, to: value, callbacks: &callbacks)
        case let .createFolder(value): return identity.createFolder(value, callbacks: &callbacks)
        case let .comment(name, nil):
            do {
                loaded = try identity.comment(name, callbacks: &callbacks.read)
                return ZPFM_OK
            } catch let error as EngineError { return error.code } catch { return ZPFM_ERR_INTERNAL }
        case let .comment(name, value?): return identity.setComment(name, value: value, callbacks: &callbacks)
        case let .delete(_, names): return identity.delete(names, callbacks: &callbacks)
        }
    }
}

/// Runs an archive edit on its own thread, in its progress window.
@MainActor final class ArchiveEditController {
    let request: ArchiveEditRequest
    nonisolated let progress: ProgressController
    private(set) var result: Int64?
    /// The comment read.
    private(set) var loaded: String?
    private var started = false
    var passwordPrompt: @MainActor () -> String? = VerifyController.askPassword
    init(request: ArchiveEditRequest) throws {
        self.request = request
        progress = try ProgressController(operation: request.edit.title)
    }
    func start() {
        guard !started else { return }
        started = true
        let request = request, schedule = progress.scheduling
        let started = startWorkerThread { [self] in
            let worker = ArchiveEditWorker(self, request)
            let code: Int64
            do {
                code = try schedule.withWorker { () -> Int64 in
                    // Delete's window shows the sizes too (SetRatioInfo).
                    guard case .delete = request.edit else { return worker.execute() }
                    return progress.events.observing { worker.execute() }
                }
            } catch {
                code = resultCode(error)
                worker.failures.list(errorText(error), failing: code, in: &worker.diagnostics)
            }
            let lines = worker.diagnostics, failures = worker.failures, shown = worker.shown
            let loaded = worker.loaded
            DispatchQueue.main.async { [self] in
                self.loaded = loaded
                // What Delete has not listed yet; the other edits list all theirs now.
                progress.listEvents()
                progress.addMessages(Array(lines[shown...]))
                if let line = failures.resultLine(code) { progress.addMessage(line) }
                result = progress.outcome(code)
                progress.finish()
            }
        }
        // A worker that cannot start ends the operation with its reason, once.
        if started != ZPFM_OK {
            progress.failToStart(started)
            result = progress.outcome(started)
        }
    }
    func run() {
        start()
        progress.run()
    }
}

extension BrowserController {
    /// Comment as the core plans it (zpf_command_plan, upstream's
    /// ChangeComment): the item's comment read (in an archive in its window,
    /// asking a password), the box in the plan's words, the comment set (on
    /// disk in the folder's descript.ion, a failure said once, titled as
    /// upstream's "Set Comment Error"), and the pane listed again, its marks
    /// and focus as they were.
    @objc func commentArchiveItem() {
        let pane = active, mutation = pane.archiveMutation
        do {
            try follow(try commandPlan("IDM_COMMENT", in: pane)) { plan in
                switch plan.step.kind {
                case ZPF_PLAN_QUESTION:
                    NameFailureAlert.show(plan.title, plan.text)
                    return (ZPF_PLAN_OK, nil)
                case ZPF_PLAN_DIALOG:
                    guard
                        let value = ArchiveCommentNameController(
                            title: plan.title, caption: plan.text, initial: plan.name,
                            checked: plan.step.flags & ZPF_COMMENT_PLAN_CHECKED != 0
                        ).run()
                    else { return (ZPF_PLAN_CANCEL, nil) }
                    // A comment the core cannot take is said once, and nothing is set.
                    guard isEngineText(value) else {
                        NameFailureAlert.show(
                            operation: ZPF_MUTATE_COMMENT, name: "", result: ZPFM_ERR_TEXT_NUL, error: 0)
                        return (ZPF_PLAN_CANCEL, nil)
                    }
                    return (ZPF_PLAN_OK, value)
                case _ where plan.step.what == ZPF_COMMENT_PLAN_SET:
                    var error: Int64 = 0
                    let result = MutatePath.setComment(
                        root: plan.path, name: plan.name, value: plan.text, error: &error)
                    if result != ZPFM_OK {
                        NameFailureAlert.show(
                            operation: ZPF_MUTATE_COMMENT, name: plan.name, result: result, error: error)
                    }
                    return (result, nil)
                default:
                    guard let mutation else { throw EngineError(code: ZPFM_ERR_CHANGED) }
                    let read = plan.step.what == ZPF_COMMENT_PLAN_READ
                    let controller = try ArchiveEditController(
                        request: ArchiveEditRequest(
                            identity: mutation, .comment(name: plan.name, value: read ? nil : plan.text)))
                    controller.run()
                    return (controller.result ?? ZPFM_ERR_INTERNAL, controller.loaded)
                }
            }
        } catch {
            NameFailureAlert.show(
                MutatePath.failure(
                    operation: ZPF_MUTATE_COMMENT, name: "", result: ZPFM_ERR_INTERNAL, error: 0
                ).0,
                errorText(error))
        }
    }
}
