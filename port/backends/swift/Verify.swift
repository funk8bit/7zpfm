import AppKit
import CZpfm
import Zpfm

enum VerifyError: Error, CustomStringConvertible {
    case invalidSelection, invalidMethod
    var description: String {
        switch self {
        case .invalidSelection: L("Invalid verification selection.")
        case .invalidMethod: L("Invalid checksum method.")
        }
    }
}

/// The CRC menus' methods in upstream's order, from the core's one table
/// (zpf_hash_method).
struct HashMethod: Sendable {
    let title: String
    let method: String
    static var all: [HashMethod] {
        var methods: [HashMethod] = []
        var method: UnsafePointer<CChar>?, label: UnsafePointer<CChar>?
        var index: Int64 = 0
        while zpf_hash_method(index, &method, &label) == ZPFM_OK, let method, let label {
            methods.append(.init(title: String(cString: label), method: String(cString: method)))
            index += 1
        }
        return methods
    }
}

/// Immutable operation inputs: never send the pane's context, folder or indices.
struct VerifyRequest: Sendable {
    let source: String
    let names: [String]
    let method: String
    let identity: ArchiveReadIdentity?
    let output: String?
    /// Generation into an existing checksum file merges into it, as upstream's update does.
    let merge: Bool
    let flat: Bool
    /// The window's operation, titled as upstream's (zpf_operation_title_text):
    /// a Test, also of a checksum file; Generate's checksum file; a hash,
    /// inside an archive titled with its method.
    var operation: Int {
        method == "Test" || method == "Checksum"
            ? ZPF_OPERATION_TEST
            : method == "Generate"
                ? ZPF_OPERATION_GENERATE : identity == nil ? ZPF_OPERATION_HASH : ZPF_OPERATION_HASH_ARCHIVE
    }
    /// Whether the results are a hash's "Checksum information", not a Test's summary.
    var hash: Bool { method != "Test" && method != "Checksum" }
    init(
        source: String, names: [String], method: String = "Test", output: String? = nil,
        merge: Bool = false, identity: ArchiveReadIdentity? = nil, flat: Bool = false
    ) throws {
        guard
            method == "Test" || method == "Checksum" || method == "Generate"
                || HashMethod.all.contains(where: { $0.method == method })
        else {
            throw VerifyError.invalidMethod
        }
        guard !source.isEmpty, isEngineText(source), !names.isEmpty,
            names.allSatisfy({ !$0.isEmpty && isEngineText($0) })
        else {
            throw VerifyError.invalidSelection
        }
        guard
            method == "Generate"
                ? (output?.hasPrefix("/") == true && output.map(isEngineText) == true)
                : (output == nil && !merge)
        else {
            throw VerifyError.invalidSelection
        }
        guard identity == nil || (method != "Checksum" && method != "Generate") else {
            throw VerifyError.invalidSelection
        }
        self.identity = identity
        self.flat = flat
        self.source = source
        self.names = names
        self.method = method
        self.output = output
        self.merge = merge
    }
}

/// Constructed and used exclusively on the dedicated worker. C callbacks borrow
/// this object only until verify returns; all borrowed text is copied immediately.
private final class VerifyWorker: OperationWorker {
    let owner: VerifyController
    var reports: [String] = []
    init(owner: VerifyController) {
        self.owner = owner
        super.init(owner.progress) { [owner] in owner.passwordPrompt() }
    }
    // As upstream does, list each input a hash leaves out, and a read failure.
    override func event(_ kind: Int64, _ path: String, _ code: Int64) -> Int64 {
        if let answer = note(kind, path, code) { return answer }
        return progress()
    }
    func verify(_ request: VerifyRequest) -> Int64 {
        let user = Unmanaged.passUnretained(self).toOpaque()
        var events = callbacks()
        let lookup = NativeTextLookup()
        return engineResult([request.source, request.method, request.output] + request.names) { texts in
            let source = texts[0], method = texts[1], output = texts[2]
            return Array(texts.dropFirst(3)).withUnsafeBufferPointer { names in
                let report: ZpfmReportFn = { user, text in
                    guard let text else { return }
                    Unmanaged<VerifyWorker>.fromOpaque(user!).takeUnretainedValue().reports.append(
                        String(cString: text))
                }
                let observe: ZpfArchiveProgressFn = { user, snapshot in
                    guard let user, let snapshot else { return 1 }
                    let worker = Unmanaged<VerifyWorker>.fromOpaque(user).takeUnretainedValue()
                    // Only the sizes, as Qt's observer: it may come from a coder's thread.
                    worker.owner.progress.events.observe(snapshot.pointee)
                    return worker.owner.progress.clock.wait() == ZPFM_OK ? 0 : 1
                }
                if let identity = request.identity {
                    return identity.verify(
                        names: names.baseAddress, count: Int64(names.count),
                        method: request.method, callbacks: &events, user: user, report: report,
                        progressUser: user, progress: observe)
                }
                if request.method == "Generate", request.output != nil {
                    if !request.flat {
                        return zpf_checksum_generate_direct_text(
                            source, names.baseAddress, Int64(names.count), output,
                            request.merge ? 1 : 0, &events, user, report, NativeTextLookup.callback,
                            lookup.user)
                    }
                    return zpf_checksum_generate_text(
                        source, names.baseAddress, Int64(names.count), output,
                        request.merge ? 1 : 0, &events, user, report, NativeTextLookup.callback,
                        lookup.user)
                }
                if request.method == "Checksum" {
                    if !request.flat {
                        return zpf_checksum_test_direct_text(
                            source, names.baseAddress, Int64(names.count), &events, user, report,
                            NativeTextLookup.callback, lookup.user)
                    }

                    return zpf_checksum_test_text(
                        source, names.baseAddress, Int64(names.count), &events, user, report,
                        NativeTextLookup.callback, lookup.user)
                }

                // One entry point for both frontends, in Flat View or not.
                if request.method == "Test" {
                    return zpf_verify_progress_text(
                        source, names.baseAddress, Int64(names.count), method,
                        &events, user, report, NativeTextLookup.callback, lookup.user, user, observe)
                }
                return zpf_verify_text(
                    source, names.baseAddress, Int64(names.count), method, &events, user, report,
                    NativeTextLookup.callback, lookup.user)
            }
        }
    }
}

@MainActor final class VerifyController {
    let request: VerifyRequest
    nonisolated let progress: ProgressController
    private(set) var result: Int64?
    private(set) var reports: [String] = []
    private var started = false
    var passwordPrompt: @MainActor () -> String? = VerifyController.askPassword
    init(request: VerifyRequest) throws {
        self.request = request
        // A hash of files on disk shows no compressed size or ratio (PanelCrc.cpp).
        progress = try ProgressController(titled: request.operation, method: request.method)
    }
    /// Upstream's password question (PasswordQuestion): the answer, or nil
    /// for its Cancel.
    static func askPassword() -> String? { PasswordQuestion.ask() }
    /// Why a password field refuses text, said to the user, or nil: every
    /// password field refuses a NUL, which the engine would cut the text at.
    @discardableResult static func passwordRefusal(_ value: String) -> String? {
        guard passwordHoldsNul(value) else { return nil }
        let message = frontendText(ZPF_FRONTEND_TEXT_PASSWORD_NUL)
        let refusal = NSAlert()
        refusal.alertStyle = .warning
        refusal.messageText = L("Enter password")
        refusal.informativeText = message
        refusal.addButton(withTitle: L("OK"))
        refusalAlert = refusal
        defer { refusalAlert = nil }
        refusal.runModalDeclining()
        return message
    }
    /// The refusal while it is shown.
    private(set) static var refusalAlert: NSAlert?
    func start() {
        guard !started else { return }
        started = true
        let request = request, schedule = progress.scheduling
        let started = startWorkerThread { [self] in
            let worker = VerifyWorker(owner: self)
            let code: Int64
            do {
                code = try schedule.withWorker { progress.events.observing { worker.verify(request) } }
            } catch {
                code = resultCode(error)
                worker.failures.list(errorText(error), failing: code, in: &worker.diagnostics)
            }
            let reports = worker.reports, diagnostics = worker.diagnostics, failures = worker.failures
            let shown = worker.shown
            // All synchronous callbacks and scheduling leave have completed.
            DispatchQueue.main.async { [self] in
                self.reports = reports
                progress.listEvents()
                progress.addMessages(Array(diagnostics[shown...]))
                if let line = failures.resultLine(code) { progress.addMessage(line) }
                // A row or an update the window could not keep, or the memory
                // question's words, ended the Test as out of memory.
                self.result = progress.outcome(code)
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
        // Like upstream, results with "Errors: N" follow a hash that left inputs
        // out; nothing follows a failure or a cancel. A Test's summary is titled
        // as the core titles it, on disk or in an archive.
        if let result, zpf_progress_results_shown(result) != 0 {
            NativeResults.show(
                hash: request.hash,
                title: rowsText(
                    Int(request.identity == nil ? ZPF_ROWS_TEST_TITLE : ZPF_ROWS_TEST_ARCHIVE_TITLE)
                ).text,
                reports: reports)
        }
    }
}

extension BrowserController {
    @objc func testArchives() {
        do {
            // A gate that could not be read (out of memory) is said below.
            guard try active.allowed("kMenuCmdID_Toolbar_Test") else { return }
            try VerifyController(request: active.verifyRequest()).run()
        } catch {
            let alert = NSAlert()
            alert.messageText = L("Cannot test archives")
            alert.informativeText = errorText(error)
            alert.runModalDeclining()
        }
    }
}

extension BrowserController {
    @objc func testChecksums() {
        guard active.canTestChecksums else { return }
        do { try VerifyController(request: active.verifyRequest(method: "Checksum")).run() } catch {
            let alert = NSAlert()
            alert.messageText = L("Cannot test checksum files")
            alert.informativeText = errorText(error)
            alert.runModalDeclining()
        }
    }
    @objc func calculateHash(_ sender: NSMenuItem) {
        guard active.canHash, let method = sender.representedObject as? String,
            HashMethod.all.contains(where: { $0.method == method })
        else { return }
        do { try VerifyController(request: active.verifyRequest(method: method)).run() } catch {
            let alert = NSAlert()
            alert.messageText = L("Cannot calculate checksum")
            alert.informativeText = errorText(error)
            alert.runModalDeclining()
        }
    }
}

/// Upstream's password question (PasswordDialog.rc: "Enter password",
/// "Enter password:", "&Show password") as an alert: the field, masked or
/// shown, and its Show password check box, which starts and is kept as the
/// core says for the kind of question the engine asks (zpf_password_show_load
/// and _save).
@MainActor final class PasswordQuestion: NSObject {
    /// The kind of the question asked now and how its Show password starts,
    /// which operationPassword reads on the engine's thread
    /// (zpf_password_question_kind, zpf_password_show_load).
    static var pending: (kind: Int64, shown: Int64)?
    /// The question while it is shown.
    private(set) static var shown: PasswordQuestion?
    let alert = NSAlert()
    let secure = NSSecureTextField(frame: NSRect(x: 0, y: 0, width: 320, height: 24))
    let plain = NSTextField(frame: NSRect(x: 0, y: 0, width: 320, height: 24))
    let show = NSButton(
        checkboxWithTitle: NativeLocalisation.caption(L("&Show password")), target: nil, action: nil)

    init(showing: Bool) {
        super.init()
        alert.messageText = L("Enter password")
        alert.informativeText = L("Enter password:")
        for field in [secure, plain] {
            field.setAccessibilityLabel(L("Password"))
            nativeLiteralField(field)
            field.widthAnchor.constraint(equalToConstant: 320).isActive = true
        }
        show.state = showing ? .on : .off
        show.target = self
        show.action = #selector(toggle)
        secure.isHidden = showing
        plain.isHidden = !showing
        let rows = NSStackView(views: [secure, plain, show])
        rows.orientation = .vertical
        rows.alignment = .leading
        rows.spacing = 8
        rows.detachesHiddenViews = true
        rows.frame = NSRect(x: 0, y: 0, width: 320, height: 52)
        alert.accessoryView = rows
        alert.addButton(withTitle: L("OK"))
        alert.addButton(withTitle: L("Cancel")).keyEquivalent = "\u{1b}"
        alert.window.initialFirstResponder = showing ? plain : secure
    }
    /// The field shown now.
    var field: NSTextField { show.state == .on ? plain : secure }
    /// The text typed, even if OK has not ended the field's editing yet.
    var value: String { field.currentEditor()?.string ?? field.stringValue }
    /// Shows or masks the password, its text moved to the field shown.
    @objc func toggle() {
        let reveal = show.state == .on
        let hiding = reveal ? secure : plain, showing = reveal ? plain : secure
        let text = hiding.currentEditor()?.string ?? hiding.stringValue
        alert.window.makeFirstResponder(nil)
        showing.stringValue = text
        hiding.stringValue = ""
        hiding.isHidden = true
        showing.isHidden = false
        alert.window.makeFirstResponder(showing)
    }
    /// Leaves no text behind in either field.
    func clear() {
        for field in [secure, plain] {
            field.currentEditor()?.string = ""
            field.stringValue = ""
        }
    }
    /// The Show password save's result instead of the core's, set by a test;
    /// nil leaves the core's.
    nonisolated(unsafe) static var saveFailure: Int64?
    /// Asks: the answer, or nil for its Cancel. A NUL is refused and the
    /// question shown again (ZPF_ARCHIVE_PASSWORD_NUL). As upstream, OK keeps
    /// a change of a reading question's check box; a failed save is ignored, as
    /// upstream ignores Save_ShowPassword's, but out of memory there, a
    /// settings save, ends 7zpfm at the fatal exit (outOfMemoryExit) before
    /// any answer is given. shownAs sees each question as it is shown.
    static func ask(_ shownAs: ((PasswordQuestion?) -> Void)? = nil) -> String? {
        let kind = pending?.kind ?? ZPF_PASSWORD_QUESTION_READ
        let loaded = pending?.shown ?? zpf_password_show_load(kind, zpfm_settings_get)
        var showing = loaded == 1
        while true {
            let question = PasswordQuestion(showing: showing)
            shown = question
            shownAs?(question)
            defer {
                question.clear()
                shown = nil
                shownAs?(nil)
            }
            let answered = question.alert.runModal() == .alertFirstButtonReturn
            showing = question.show.state == .on
            guard answered else { return nil }
            let value = question.value
            guard VerifyController.passwordRefusal(value) == nil else { continue }
            if loaded >= 0 {
                let saved =
                    saveFailure ?? zpf_password_show_save(kind, loaded, showing ? 1 : 0, zpfm_settings_set)
                if saved == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
            }
            return value
        }
    }
}
