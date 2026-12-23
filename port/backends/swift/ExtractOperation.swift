import AppKit
import CZpfm
import Zpfm

/// A filesystem file is opened at execution, like the portable adapter. An
/// already-open archive instead retains its exact source/view and copied names.
enum ExtractSource: Sendable {
    case retained(ArchiveReadIdentity, [String]?)
    case file(String)
    /// Several archive files in one operation; folders are their own output
    /// folders below the destination (nil: all into the destination).
    case files([String], folders: [String]?)

    func validate() throws {
        guard ArchiveReadIdentity.extractAvailable else {
            throw SettingsFailure(message: L("Confined extraction is unavailable."))
        }
        switch self {
        case let .retained(_, names):
            guard
                names == nil
                    || (!names!.isEmpty && names!.allSatisfy({ !$0.isEmpty && isEngineText($0) }))
            else {
                throw SettingsFailure(message: L("Choose a retained archive view and a nonempty selection."))
            }
        case let .file(path):
            guard try NameRules.valid(path, ZPF_NAME_ABSOLUTE) else {
                throw SettingsFailure(
                    message: L("Choose an absolute archive file path without dot or parent components."))
            }
        case let .files(paths, folders):
            guard !paths.isEmpty, try paths.allSatisfy({ try NameRules.valid($0, ZPF_NAME_ABSOLUTE) }) else {
                throw SettingsFailure(
                    message: L("Choose an absolute archive file path without dot or parent components."))
            }
            guard
                folders == nil
                    || (folders!.count == paths.count
                        && folders!.allSatisfy({
                            !$0.isEmpty && $0 != "." && $0 != ".." && !$0.contains("/") && isEngineText($0)
                        }))
            else {
                throw SettingsFailure(
                    message: L("Enter a relative folder name without empty, dot or parent components."))
            }
        }
    }
}

struct ExtractOperationRequest: Sendable {
    let source: ExtractSource
    let options: ExtractRequest
    var names: [String]? {
        if case let .retained(_, names) = source { return names }
        return nil
    }
    init(source: ExtractSource, options: ExtractRequest) throws {
        try source.validate()
        self.source = source
        self.options = options
    }
    init(identity: ArchiveReadIdentity, names: [String]?, options: ExtractRequest) throws {
        try self.init(source: .retained(identity, names), options: options)
    }
}

/// Created and used only on the dedicated worker. Callback pointers never escape
/// the synchronous core call; main-actor presentation receives copied strings.
private final class ExtractWorker: OperationWorker {
    let owner: ExtractOperationController
    init(_ owner: ExtractOperationController) {
        self.owner = owner
        super.init(owner.progress) { [owner] in owner.passwordPrompt() }
    }
    func collision(_ collision: UnsafePointer<ZpfExtractCollision>?) -> Int64 {
        guard let c = collision?.pointee, let path = c.path, let existing = c.existing else {
            return ZPFM_ERR_INVALID_ARG
        }
        let clash = ExtractCollision(
            path: String(cString: path), existing: String(cString: existing),
            incomingDirectory: c.incoming_directory != 0,
            existingDirectory: c.existing_directory != 0, existingSize: c.existing_size,
            incomingSize: c.incoming_size, existingTime: c.existing_time, incomingTime: c.incoming_time)
        let ready = progress()
        guard ready == ZPFM_OK else { return ready }
        // As upstream's, the question's time counts in the operation's.
        let decision = DispatchQueue.main.sync { [owner] in
            MainActor.assumeIsolated {
                owner.progress.relay.deliver()
                return owner.resolveCollision(clash)
            }
        }
        // A question that could not be asked is listed with its reason.
        if let failure = decision.failure {
            guarded.run { failures.list(failure, failing: decision.answer, in: &diagnostics) }
        }
        return decision.answer
    }
    /// What absolute paths put outside the chosen folder, asked before
    /// anything is written.
    func outside(_ text: UnsafePointer<CChar>?) -> Int64 {
        guard let text else { return ZPFM_ERR_INVALID_ARG }
        let said = String(cString: text)
        return DispatchQueue.main.sync { [owner] in
            MainActor.assumeIsolated {
                owner.progress.relay.deliver()
                guard owner.progress.info.cancelled == 0 else { return 0 }
                return ExtractOperationController.askOutside(said) ? 1 : 0
            }
        }
    }
    func execute(_ request: ExtractOperationRequest) -> Int64 {
        let ready = progress()
        guard ready == ZPFM_OK else { return ready }
        let destination = request.options.destination
        let user = Unmanaged.passUnretained(self).toOpaque()
        let lookup = NativeTextLookup()
        var callbacks = self.callbacks()
        let extracted = Result {
            try request.options.withOptions(
                user: user,
                collision: { user, collision, all in
                    // The native Replace model remembers decisions for this invocation.
                    // Keep the extraction core's policy unset so that model stays authoritative.
                    all?.pointee = 0
                    return Unmanaged<ExtractWorker>.fromOpaque(user!).takeUnretainedValue().collision(
                        collision)
                },
                outside: { user, text in
                    Unmanaged<ExtractWorker>.fromOpaque(user!).takeUnretainedValue().outside(text)
                }
            ) { options in
                switch request.source {
                case let .retained(identity, names):
                    // Made here, as the core makes every extraction's folder; a
                    // failure is listed in upstream's words.
                    return identity.extract(
                        names: names, destination: destination,
                        options: &options, callbacks: &callbacks, into: true, leaf: request.options.leaf)
                case let .file(path):
                    // One archive goes through the batch, as Qt runs it: the folder
                    // is made once the archive has opened.
                    return engineResult([path, destination]) { text in
                        var archives: [UnsafePointer<CChar>?] = [text[0]]
                        return zpf_extract_batch_text(
                            &archives, 1, text[1], nil, &options, &callbacks, NativeTextLookup.callback,
                            lookup.user)
                    }
                case let .files(paths, folders):
                    // One operation, as upstream runs several archives: one that does not
                    // open is listed and the next is extracted.
                    return engineResult([destination] + paths) { texts in
                        let target = texts[0], archives = Array(texts.dropFirst())
                        return engineResult(folders ?? []) { leaves in
                            archives.withUnsafeBufferPointer { items in
                                leaves.withUnsafeBufferPointer { names in
                                    zpf_extract_batch_text(
                                        items.baseAddress, Int64(items.count), target,
                                        folders == nil ? nil : names.baseAddress, &options, &callbacks,
                                        NativeTextLookup.callback, lookup.user)
                                }
                            }
                        }
                    }
                }
            }
        }
        // A password that cannot become a C string (out of memory) is the run's result.
        switch extracted {
        case .success(let result): return result
        case .failure(let error): return resultCode(error)
        }
    }
}

/// One existing name met while extracting, copied out of the engine's question.
struct ExtractCollision: Sendable {
    let path: String, existing: String
    let incomingDirectory: Bool, existingDirectory: Bool
    let existingSize: Int64, incomingSize: Int64, existingTime: Int64, incomingTime: Int64
}

@MainActor final class ExtractOperationController {
    let request: ExtractOperationRequest
    nonisolated let progress: ProgressController
    let replacement: ReplaceController
    private(set) var result: Int64?
    private(set) var diagnostics: [String] = []
    private var started = false
    var passwordPrompt: @MainActor () -> String? = VerifyController.askPassword
    init(request: ExtractOperationRequest) throws {
        self.request = request
        progress = try ProgressController(titled: ZPF_OPERATION_EXTRACT)
        replacement = try ReplaceController()
    }
    /// Whether to extract although files go outside the chosen folder; Cancel
    /// is the default.
    static func askOutside(_ text: String) -> Bool {
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = L("Extract")
        alert.informativeText = text
        alert.addButton(withTitle: L("Cancel")).keyEquivalent = "\r"
        alert.addButton(withTitle: L("Extract")).keyEquivalent = ""
        return alert.runModalDeclining() == .alertSecondButtonReturn
    }
    /// The answer for a clash, and why the question could not be asked when it
    /// could not, its result (out of memory too) ending the extraction.
    func resolveCollision(_ clash: ExtractCollision) -> (answer: Int64, failure: String?) {
        guard progress.info.cancelled == 0 else { return (ZPFM_ERR_ABORTED, nil) }
        do {
            // Both files' sizes and times come from the engine, as upstream's
            // question shows them; a folder has no size.
            let existing = ReplaceFile(
                path: clash.existing + (clash.existingDirectory ? "/" : ""), size: clash.existingSize,
                seconds: clash.existingTime, known: true)
            let incoming = ReplaceFile(
                path: clash.path + (clash.incomingDirectory ? "/" : ""), size: clash.incomingSize,
                seconds: clash.incomingTime, known: true)
            try replacement.begin(existing: existing, incoming: incoming)
            return (zpf_replace_answer(replacement.run(), 1), nil)
        } catch { return (resultCode(error), errorText(error)) }
    }
    func start() {
        guard !started else { return }
        started = true
        let request = request, schedule = progress.scheduling
        let started = startWorkerThread { [self] in
            let worker = ExtractWorker(self)
            let code: Int64
            do {
                code = try schedule.withWorker { progress.events.observing { worker.execute(request) } }
            } catch {
                code = resultCode(error)
                worker.failures.list(errorText(error), failing: code, in: &worker.diagnostics)
            }
            let messages = worker.diagnostics, failures = worker.failures, shown = worker.shown
            DispatchQueue.main.async { [self] in
                diagnostics = messages
                // Failing items are listed above with their reasons and counted
                // as errors, as upstream lists them. A stop gets its reason.
                if let line = failures.resultLine(code) { diagnostics.append(line) }
                progress.listEvents()
                progress.addMessages(Array(diagnostics[shown...]))
                result = progress.outcome(code)
                // Scheduling has left and every diagnostic is visible before finish.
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

// Capture the exact view and operated names before entering the dialog's modal
// loop. Later navigation or selection changes cannot retarget the worker.
extension BrowserController {
    /// Extract (menu and toolbar), upstream's CPanel::ExtractArchives: in an
    /// archive's view it is Copy To.
    @objc func extractItems() {
        extract("kMenuCmdID_Toolbar_Extract")
    }
    func extract(_ symbol: String) {
        do {
            if symbol == "kMenuCmdID_Toolbar_Extract", try active.filesystemDirectory == nil {
                copyItems()
                return
            }
            try extract(symbol, in: active)
        } catch {
            let alert = NSAlert()
            alert.messageText = L("Cannot extract items")
            alert.informativeText = errorText(error)
            alert.runModalDeclining()
        }
    }
    /// The plan of symbol for pane, as the core makes it (zpf_command_plan),
    /// with the other panel's folder when both show.
    func commandPlan(_ symbol: String, in pane: PaneController) throws -> CommandPlan {
        let index = panes.firstIndex { $0 === pane } ?? activeIndex
        guard let folder = pane.folder else { throw VerifyError.invalidSelection }
        return try CommandPlan(
            symbol, pane: index, here: folder, path: pane.path,
            there: twoPanels ? panes[1 - index].folder : nil)
    }
    /// Each step of plan to its end: perform does a box's, a dialog's or a
    /// run's and gives its result and text; each panel the plan names is
    /// listed again, with the item it names focused, and its marks cleared
    /// where the plan says.
    func follow(_ plan: CommandPlan, _ perform: (CommandPlan) throws -> (Int64, String?)) throws {
        while plan.step.kind != ZPF_PLAN_DONE {
            var outcome: (Int64, String?) = (ZPFM_OK, nil)
            let panel = Int(plan.step.panel)
            if plan.step.kind == ZPF_PLAN_LIST {
                if panes.indices.contains(panel) {
                    panes[panel].reload(
                        focus: plan.name.isEmpty ? nil : plan.name,
                        created: plan.step.flags & ZPF_PLAN_LIST_ALONE != 0)
                }
            } else if plan.step.kind == ZPF_PLAN_MARKS {
                if panes.indices.contains(panel) { panes[panel].clearMarks() }
            } else {
                outcome = try perform(plan)
            }
            try plan.next(outcome.0, outcome.1)
        }
    }
    /// Extract's plan (symbol: the toolbar's, or the 7-Zip submenu's kExtract,
    /// kExtractHere or kExtractTo): the dialog it names, the run into the
    /// folder it gives, the panel it lists again. archives: the desktop
    /// action's archives of several folders (absolute,
    /// zpf_cli_desktop_selection's ITEMS), the plan's items, in place of the
    /// pane's.
    func extract(_ symbol: String, in pane: PaneController, archives: [String]? = nil) throws {
        guard archives != nil || pane.canExtract else { return }
        let files = try archives ?? pane.extractFiles()
        let source: ExtractSource
        if let files {
            source = .file(files[0])
        } else {
            let retained = try pane.extractSource()
            source = .retained(retained.identity, retained.names)
        }
        var operations: [ExtractOperationController] = []
        let index = panes.firstIndex { $0 === pane } ?? activeIndex
        let made =
            try archives.map {
                try CommandPlan(symbol, pane: index, here: nil, path: "", there: nil, items: $0)
            } ?? commandPlan(symbol, in: pane)
        try follow(made) { plan in
            if plan.step.kind == ZPF_PLAN_DIALOG {
                let dialog = try ExtractController(title: plan.title, directory: plan.path, name: plan.name)
                if plan.step.flags & ZPF_EXTRACT_PLAN_BATCH != 0, let files {
                    try dialog.configureBatch(files: files)
                } else {
                    try dialog.configureSubmission(source: source)
                }
                operations = dialog.runOperationsSubmission()
                // The folder the dialog's fields name, which its operations go into.
                guard let first = operations.first else { return (ZPF_PLAN_CANCEL, nil) }
                return (ZPF_PLAN_OK, first.request.options.destination)
            }
            guard plan.step.kind == ZPF_PLAN_RUN else { return (ZPFM_OK, nil) }
            if operations.isEmpty {
                // Without a dialog: upstream's defaults, into the folder the plan
                // names, and the folder Extract to "name/" makes beneath it.
                let leaf = plan.name
                let options = try ExtractRequest(
                    base: plan.path, directory: plan.path, name: "", split: false, pathMode: 0,
                    overwriteMode: 0,
                    eliminateDuplicate: plan.step.flags & ZPF_EXTRACT_PLAN_ELIM_DUP != 0, password: "",
                    leaf: files == nil && !leaf.isEmpty ? leaf : nil)
                let input =
                    files.map { ExtractSource.files($0, folders: leaf.isEmpty ? nil : [leaf]) } ?? source
                operations = [
                    try ExtractOperationController(
                        request: ExtractOperationRequest(source: input, options: options))
                ]
            }
            var result = ZPFM_OK
            for operation in operations {
                operation.run()
                result = operation.result ?? ZPFM_ERR_INTERNAL
                if result != ZPFM_OK { break }
            }
            return (result, nil)
        }
    }
}
