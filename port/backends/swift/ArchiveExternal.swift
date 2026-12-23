import AppKit
import Darwin
import CZpfm
import Zpfm

/// Capture focus, source/view and mode before entering any modal loop. Member
/// names are opaque core NAME identities, not filesystem paths.
struct ArchiveExternalRequest: Sendable {
    let identity: ArchiveReadIdentity
    let source: String, name: String
    let edit: Bool
    init(identity: ArchiveReadIdentity, source: String, name: String, edit: Bool) throws {
        guard ArchiveReadIdentity.extractAvailable, Engine.capabilities & ZPFM_CAP_LAUNCH != 0,
            !name.isEmpty, isEngineText(name)
        else {
            throw SettingsFailure(message: L("Choose an archive file with a safe name to view or edit."))
        }
        _ = try NativeOpenSafety.check(name: name, path: nil, purpose: ZPF_OPEN_PURPOSE_TEXT)
        self.identity = identity
        self.source = source
        self.name = name
        self.edit = edit
    }
}

/// The core's words for one of its texts (launch/zpfm_external.h).
func externalText(_ what: Int64, _ argument: String = "") -> String {
    engineWords(argument) { argument in
        coreText { zpf_external_text(what, argument, $0, $1, $2, $3) }
    }
}

/// Why a view cannot take a copy back (zpf_operation_mutation_reason_text).
func externalReason(_ reason: Int64) -> String {
    coreText { zpf_operation_mutation_reason_text(reason, $0, $1, $2, $3) }
}

/// A call that words its failure in a message buffer: its result and the
/// message (empty for the archive's own failure, out of memory or an invalid
/// argument).
func wordedResult(
    _ call: (ZpfTextLookup?, UnsafeMutableRawPointer?, UnsafeMutablePointer<CChar>?, Int64) -> Int64
) -> (code: Int64, message: String) {
    let lookup = NativeTextLookup()
    let worded = withExtendedLifetime(lookup) {
        try? withEngineMessage { call(NativeTextLookup.callback, lookup.user, $0, $1) }
    }
    return worded.map { (code: $0.value, message: $0.message) } ?? (code: ZPFM_ERR_NO_MEM, message: "")
}

/// A copy of an archive member handed to another program, staged in a
/// recovery item of the scratch store (zpfm_external.h). Releasing it touches
/// nothing on disk: another process may still have the document.
final class ArchiveExternalFile: @unchecked Sendable {
    fileprivate let handle: OpaquePointer
    let directory: String, leaf: String
    var path: String { directory + "/" + leaf }

    /// The staged copy at path, in directory, both read from the handle.
    fileprivate init(handle: OpaquePointer, directory: String, path full: String) {
        self.handle = handle
        self.directory = directory
        // By bytes: a leaf that starts with a combining mark joins the "/"
        // before it into one Character.
        leaf = String(decoding: full.utf8.dropFirst(directory.utf8.count + 1), as: UTF8.self)
    }
    deinit { zpf_external_free(handle) }

    /// Removes the copy once the program has finished with it: only the copy
    /// as last read, then its folder when nothing else is in it. Its result
    /// and the failure's message (empty for none).
    func removed() -> (code: Int64, message: String) {
        let removed = wordedResult { zpf_external_remove(handle, $0, $1, $2, $3) }
        if removed.code == ZPFM_OK { NativeScratch.forget(directory) }
        return removed
    }
    /// As removed, a failure thrown.
    func remove() throws {
        let removed = removed()
        guard removed.code == ZPFM_OK else {
            throw SettingsFailure(
                message: removed.message.isEmpty ? resultText(removed.code) : removed.message)
        }
    }
    /// Discards a copy no program received (it is not kept for recovery).
    func discard() throws { try NativeScratch.discard(directory) }
}

/// A step of a copy's lifecycle. A failure is listed in its window, then
/// kept (the copy kept and named) for a read, or after cannot (the copy not
/// written back) for a write-back, a cancel too.
enum ArchiveExternalAction: Sendable {
    case stage
    case inspect(ArchiveExternalFile, kept: String = "")
    case writeback(ArchiveExternalFile, cannot: String = "")
}

private final class ArchiveExternalWorker: OperationWorker {
    let owner: ArchiveExternalOperation
    var file: ArchiveExternalFile?, state: Int64?
    let purpose: Int64
    init(_ owner: ArchiveExternalOperation) {
        self.owner = owner
        purpose = owner.keepExecute ? ZPF_OPEN_PURPOSE_DESKTOP : ZPF_OPEN_PURPOSE_TEXT
        super.init(owner.progress) { [owner] in owner.passwordPrompt() }
    }
    /// The member's sizes, with the window's own status and item.
    override func progress(
        _: Int64? = nil, _ bytes: Int64? = nil, _: Int64? = nil, _ done: Int64? = nil
    ) -> Int64 {
        let elapsed = owner.progress.clock.elapsed
        owner.progress.relay.post { [owner] in
            owner.progress.update(
                zpf_progress_update(
                    total: bytes ?? -1, completed: done ?? -1, packed: -1,
                    files: -1, files_total: -1, elapsed_ms: elapsed), status: owner.progress.operation,
                path: owner.request.name)
        }
        return owner.progress.clock.wait()
    }
    override func event(_ kind: Int64, _ path: String, _ code: Int64) -> Int64 {
        // Publication is already complete at COMMITTED; never turn it into an abort.
        if kind == ZPFM_UPDATE_COMMITTED { return ZPFM_OK }
        if let answer = failures.note(kind, path, code, in: &diagnostics) { return answer }
        return progress()
    }
    /// The lines of a step that failed: the core's message, or the result's
    /// reason when the step stopped at it or nothing listed says it; the
    /// step's result. A cancel says nothing; an abort an event that could not
    /// be worded caused (the run exhausted) is no cancel: it says out of
    /// memory, its result.
    func fail(_ code: Int64, _ message: String) -> Int64 {
        let exhausted = code == ZPFM_ERR_ABORTED && failures.exhausted
        guard code != ZPFM_ERR_ABORTED || exhausted else { return code }
        let code = exhausted ? ZPFM_ERR_NO_MEM : code
        if message.isEmpty || exhausted {
            if let line = failures.resultLine(code) { failures.list(line, failing: code, in: &diagnostics) }
        } else {
            for line in message.components(separatedBy: "\n") {
                failures.list(line, failing: code, in: &diagnostics)
            }
        }
        return code
    }
    func execute(_ request: ArchiveExternalRequest, action: ArchiveExternalAction) -> Int64 {
        var callbacks = self.callbacks()
        guard progress() == ZPFM_OK else { return ZPFM_ERR_ABORTED }
        switch action {
        case .stage:
            let directory: String
            do { directory = try NativeScratch.item("recovery") } catch {
                failures.list(
                    frontendText(ZPF_FRONTEND_TEXT_TEMP_FOLDER), failing: ZPFM_ERR_WRITE, in: &diagnostics)
                failures.list(errorText(error), failing: ZPFM_ERR_WRITE, in: &diagnostics)
                return ZPFM_ERR_WRITE
            }
            // A copy that never reached a program is not a recovery copy: a
            // staging that fails discards its folder, the one made here.
            func failed(_ code: Int64, _ message: String = "") -> Int64 {
                let code = fail(code, message)
                do { try NativeScratch.discard(directory) } catch {
                    failures.list(errorText(error), failing: ZPFM_ERR_WRITE, in: &diagnostics)
                }
                return code
            }
            var staged: OpaquePointer?
            let purpose = purpose
            let done: (code: Int64, message: String)
            if let failure = ArchiveExternalOperation.stageFailure[request.name] {
                done = (failure, "")
            } else {
                done = wordedResult { lookup, user, message, cap in
                    engineResult([request.name, directory]) { text in
                        request.identity.withHandle {
                            zpf_external_stage(
                                $0, text[0], text[1], purpose, &callbacks, &staged, lookup, user, message, cap
                            )
                        }
                    }
                }
            }
            guard done.code == ZPFM_OK, let staged else {
                return failed(done.code == ZPFM_OK ? ZPFM_ERR_INTERNAL : done.code, done.message)
            }
            // The copy's folder and path, both read before it is published: one
            // that cannot be read (out of memory) ends the staging with its
            // result, as the core's own failures do.
            func read(_ what: String, _ call: (UnsafeMutablePointer<CChar>?, Int64) -> Int64) -> (
                text: String, result: Int64
            ) {
                if let failure = ArchiveExternalOperation.readFailure, failure.read == what {
                    return ("", failure.code)
                }
                return sizedText(call)
            }
            let folder = read("folder") { zpf_external_folder(staged, $0, $1) }
            let path = read("path") { zpf_external_path(staged, $0, $1) }
            guard folder.result == ZPFM_OK, path.result == ZPFM_OK else {
                zpf_external_free(staged)
                return failed(folder.result != ZPFM_OK ? folder.result : path.result)
            }
            file = ArchiveExternalFile(handle: staged, directory: folder.text, path: path.text)
            return ZPFM_OK
        case let .inspect(staged, kept):
            var found: Int64 = 0
            let done = wordedResult {
                zpf_external_check(staged.handle, &callbacks.read, &found, $0, $1, $2, $3)
            }
            guard done.code == ZPFM_OK else {
                let code = fail(done.code, done.message)
                // The copy is kept; where, the window's last row.
                if code != ZPFM_ERR_ABORTED && !kept.isEmpty { diagnostics.append(kept) }
                return code
            }
            state = found
            return ZPFM_OK
        case let .writeback(staged, cannot):
            var reason: Int64 = 0
            let done = wordedResult { lookup, user, message, cap in
                engineResult([request.name]) { text in
                    request.identity.withHandle {
                        zpf_external_writeback(
                            staged.handle, $0, text[0], &callbacks, &reason, lookup, user, message, cap)
                    }
                }
            }
            guard done.code == ZPFM_OK else {
                // As upstream, an update that did not happen says so, a cancel
                // too, then why, as Qt's: these lines are not the reason.
                if !cannot.isEmpty { diagnostics += cannot.components(separatedBy: "\n") }
                return fail(
                    done.code,
                    done.code == ZPFM_ERR_NOT_SUPPORTED && done.message.isEmpty
                        ? externalReason(reason) : done.message)
            }
            return ZPFM_OK
        }
    }
}

@MainActor final class ArchiveExternalOperation {
    let request: ArchiveExternalRequest, action: ArchiveExternalAction
    nonisolated let progress: ProgressController
    /// Only a desktop open keeps the member's execute permission.
    nonisolated let keepExecute: Bool
    private(set) var result: Int64?, file: ArchiveExternalFile?, state: Int64?
    private(set) var diagnostics: [String] = []
    private var started = false
    var passwordPrompt: @MainActor () -> String? = VerifyController.askPassword
    /// A seam, empty until a test sets it: the result a member's staging
    /// fails with, by its name, before the core is asked.
    nonisolated(unsafe) static var stageFailure: [String: Int64] = [:]
    /// A seam, nil until a test sets it: the result a staged copy's read
    /// ("folder" or "path") fails with before the core is asked.
    nonisolated(unsafe) static var readFailure: (read: String, code: Int64)?
    init(request: ArchiveExternalRequest, action: ArchiveExternalAction, keepExecute: Bool = false) throws {
        self.request = request
        self.action = action
        self.keepExecute = keepExecute
        progress = try ProgressController(titled: ZPF_OPERATION_EXTERNAL)
    }
    func start() {
        guard !started else { return }
        started = true
        let request = request, action = action, schedule = progress.scheduling
        let started = startWorkerThread { [self] in
            let worker = ArchiveExternalWorker(self)
            let code: Int64
            do { code = try schedule.withWorker { worker.execute(request, action: action) } } catch {
                code = resultCode(error)
                worker.failures.list(errorText(error), failing: code, in: &worker.diagnostics)
            }
            let file = worker.file, state = worker.state, messages = worker.diagnostics
            DispatchQueue.main.async { [self] in
                self.file = file
                self.state = state
                diagnostics = messages
                progress.addMessages(diagnostics)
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

/// External applications may reuse a process or exit their launcher early.
/// Neither launcher exit nor releasing this object deletes recovery data.
@MainActor final class ArchiveExternalController {
    let request: ArchiveExternalRequest
    let desktop: Bool
    private(set) var file: ArchiveExternalFile?
    let prompts = ArchiveExternalPrompts()
    var confirmation: NSAlert? { prompts.confirmation }
    private(set) var finished = false
    private var started = false
    /// The staging's result once run has staged: ZPFM_OK, or why no copy was
    /// made (its window has said it).
    private(set) var staging: Int64?
    var willStage: (() -> Void)?
    /// After a successful write-back: the pane that launched the edit
    /// refreshes, when it still shows that archive.
    var didWriteback: (() -> Void)?
    // Allows an isolated document receiver in native lifecycle regressions.
    var launchConfigurationOverride: (program: String, arguments: [String])?
    init(request: ArchiveExternalRequest, desktop: Bool = false) {
        self.request = request
        self.desktop = desktop
    }
    func launchConfiguration() throws -> (program: String, arguments: [String]) {
        if let launchConfigurationOverride { return launchConfigurationOverride }
        return desktop ? ("/usr/bin/open", []) : try TextLaunchRequest.configuration(edit: request.edit)
    }
    @discardableResult func run() throws -> Bool {
        guard !started else { return false }
        started = true
        let configuration: (program: String, arguments: [String])
        do { configuration = try launchConfiguration() } catch {
            finished = true
            throw error
        }
        let operation = try ArchiveExternalOperation(request: request, action: .stage, keepExecute: desktop)
        willStage?()
        operation.run()
        staging = operation.result
        guard operation.result == ZPFM_OK, let file = operation.file else {
            finished = true
            return false
        }
        self.file = file
        if desktop {
            // Executables and scripts are confirmed before the system opens
            // them. A declined copy was never handed out and is removed.
            do {
                try NativeOpenSafety.authorize(
                    name: file.leaf, path: file.path, purpose: ZPF_OPEN_PURPOSE_DESKTOP)
            } catch {
                discard(file)
                finished = true
                throw error
            }
        }
        do {
            try TextLaunchRequest(directory: file.directory, name: file.leaf, edit: request.edit).launch(
                configuration: configuration, desktop: desktop
            ) { [self] end in
                // As upstream: an editor's exit status is not a failure; only a
                // desktop opener that could not open the file is, and then
                // nothing has the copy.
                if let failure = end.failure {
                    discard(file)
                    show(externalText(ZPF_EXTERNAL_TEXT_CANNOT_START) + "\n" + failure)
                    finished = true
                    return
                }
                // A program the opener started may have the copy all the same:
                // only the copy as staged goes, one changed meanwhile is kept
                // and named.
                if desktop && end.status != 0 {
                    show(NativeLaunch.openerFailed(name: file.leaf, end))
                    finishExternalUse(elapsed: -1, unopened: true)
                    return
                }
                finishExternalUse(elapsed: end.elapsed)
            }
            return true
        } catch {
            // A program that does not start leaves no copy, as upstream's.
            discard(file)
            show(externalText(ZPF_EXTERNAL_TEXT_CANNOT_START) + "\n" + errorText(error))
            finished = true
            return false
        }
    }
    /// Discards a copy no program has, saying a failure with its folder.
    private func discard(_ copy: ArchiveExternalFile) {
        do {
            try copy.discard()
            if file === copy { file = nil }
        } catch { show(errorText(error)) }
    }
    private func show(_ message: String) {
        let alert = NSAlert()
        alert.messageText = externalText(ZPF_EXTERNAL_TEXT_TITLE)
        alert.informativeText = message
        prompts.show(alert)
    }
    /// Once the program has ended, as the core plans it (ZPF_EXTERNAL): the
    /// notice, the copy read back, written into the view after upstream's
    /// question, the pane listed again, and the copy removed or kept.
    /// unopened: the opener could not open the copy.
    private func finishExternalUse(elapsed: Int64, unopened: Bool = false) {
        defer { finished = true }
        guard let file else { return }
        do {
            let plan = try CommandPlan(
                "ZPF_EXTERNAL", pane: 0, here: nil, path: request.source, there: nil,
                items: [request.name, file.path], flags: unopened ? ZPF_EXTERNAL_PLAN_UNOPENED : 0,
                result: elapsed)
            while plan.step.kind != ZPF_PLAN_DONE {
                var outcome: (Int64, String?) = (ZPFM_OK, nil)
                if plan.step.kind == ZPF_PLAN_DIALOG {
                    let answer = prompts.notice(
                        title: plan.title, message: plan.text, finished: plan.name,
                        check: plan.step.flags & ZPF_EXTERNAL_PLAN_SHOW_AGAIN != 0)
                    outcome = (answer.done ? ZPF_PLAN_OK : ZPF_PLAN_CANCEL, answer.cleared ? "hidden" : nil)
                } else if plan.step.kind == ZPF_PLAN_QUESTION && plan.step.what == ZPF_PLAN_ASK_OK {
                    let alert = NSAlert()
                    alert.messageText = plan.title
                    alert.informativeText = plan.text
                    prompts.show(alert)
                } else if plan.step.kind == ZPF_PLAN_QUESTION {
                    let decision = prompts.question(title: plan.title, message: plan.text)
                    outcome.0 = decision == 0 ? ZPF_PLAN_YES : decision == 1 ? ZPF_PLAN_NO : ZPF_PLAN_CANCEL
                } else if plan.step.kind == ZPF_PLAN_LIST {
                    didWriteback?()
                } else {
                    outcome = try run(plan, file)
                }
                try plan.next(outcome.0, outcome.1)
            }
        } catch { show(errorText(error)) }
    }
    /// A run step of the plan on file: its result, and a failure's message.
    private func run(_ plan: CommandPlan, _ file: ArchiveExternalFile) throws -> (Int64, String?) {
        switch plan.step.what {
        case ZPF_EXTERNAL_PLAN_CHECK:
            let inspect = try ArchiveExternalOperation(
                request: request, action: .inspect(file, kept: plan.text))
            inspect.run()
            let result = inspect.result ?? ZPFM_ERR_INTERNAL
            return (result == ZPFM_OK ? inspect.state ?? ZPFM_ERR_INTERNAL : result, nil)
        case ZPF_EXTERNAL_PLAN_WRITABLE:
            var reason: Int64 = 0
            let writable = request.identity.withHandle { zpf_external_writable($0, &reason) }
            return (writable < 0 ? writable : writable != 0 ? ZPF_OPERATION_MUTATION_WRITABLE : reason, nil)
        case ZPF_EXTERNAL_PLAN_WRITEBACK:
            let update = try ArchiveExternalOperation(
                request: request, action: .writeback(file, cannot: plan.text))
            update.run()
            return (update.result ?? ZPFM_ERR_INTERNAL, nil)
        default:
            let removed = file.removed()
            if removed.code == ZPFM_OK { self.file = nil }
            return (removed.code, removed.message)
        }
    }
}

/// Shared native acknowledgement/consent presentation. Keep Recovery is first,
/// including Return/Escape, and the modal monitor exists only for this window.
@MainActor final class ArchiveExternalPrompts {
    static let noticeKey = "FM/ShowExternalFileNotice"
    private(set) var confirmation: NSAlert?
    /// The external-file notice titled title, saying message: Keep Recovery,
    /// the default, and finished; with check, the explanation and "Show this
    /// next time", checked. done for finished; cleared when the check box was
    /// cleared.
    func notice(title: String, message: String, finished: String, check: Bool) -> (done: Bool, cleared: Bool)
    {
        var checkbox: NSButton?
        var accessory: NSView?
        if check {
            let box = NSButton(
                checkboxWithTitle: externalText(ZPF_EXTERNAL_TEXT_SHOW_AGAIN), target: nil, action: nil)
            box.state = .on
            let explanation = NSTextField(wrappingLabelWithString: externalText(ZPF_EXTERNAL_TEXT_EXPLAIN))
            explanation.preferredMaxLayoutWidth = 420
            let stack = NSStackView(views: [explanation, box])
            stack.orientation = .vertical
            stack.alignment = .leading
            stack.spacing = 10
            stack.setFrameSize(NSSize(width: 420, height: stack.fittingSize.height))
            checkbox = box
            accessory = stack
        }
        let result = choice(
            title: title, message: message, actions: [externalText(ZPF_EXTERNAL_TEXT_KEEP), finished],
            accessory: accessory)
        return (result == 1, checkbox?.state == .off)
    }
    func show(_ alert: NSAlert) {
        confirmation = alert
        defer { confirmation = nil }
        alert.runModalDeclining()
    }
    /// Upstream's Yes/No/Cancel question: Return answers Yes, Escape Cancel.
    /// Returns 0 for Yes, 1 for No, 2 for Cancel.
    func question(title: String, message: String) -> Int {
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = message
        for title in [L("Yes"), L("No"), L("Cancel")] { alert.addButton(withTitle: title) }
        alert.buttons[2].keyEquivalent = "\u{1b}"
        confirmation = alert
        defer { confirmation = nil }
        return alert.runModal().rawValue - NSApplication.ModalResponse.alertFirstButtonReturn.rawValue
    }
    func choice(title: String, message: String, actions: [String], accessory: NSView? = nil) -> Int {
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = message
        alert.accessoryView = accessory
        confirmation = alert
        defer { confirmation = nil }
        for title in actions { alert.addButton(withTitle: title) }
        alert.layout()
        alert.window.defaultButtonCell = alert.buttons[0].cell as? NSButtonCell
        for (index, button) in alert.buttons.enumerated() { button.keyEquivalent = index == 0 ? "\r" : "" }
        return alert.runModalDeclining().rawValue
            - NSApplication.ModalResponse.alertFirstButtonReturn.rawValue
    }
}

extension NSAlert {
    /// Runs the alert with Return, Enter and Escape all pressing its first
    /// button: a button's own key equivalent is one key. Every message with
    /// one button runs so, as Escape closes upstream's.
    @discardableResult func runModalDeclining() -> NSApplication.ModalResponse {
        let monitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) { event in
            let handled = MainActor.assumeIsolated {
                guard event.window === self.window,
                    event.modifierFlags.intersection([.command, .option, .control, .shift]).isEmpty,
                    [36, 76, 53].contains(event.keyCode)
                else { return false }
                self.buttons[0].performClick(nil)
                return true
            }
            return handled ? nil : event
        }
        defer { if let monitor { NSEvent.removeMonitor(monitor) } }
        return runModal()
    }
}
