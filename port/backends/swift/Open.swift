import AppKit
import CZpfm
import Zpfm

enum NativeOpenMode {
    case standard, inside, insideOne, insideParser, outside
    var isInside: Bool { self == .inside || self == .insideOne || self == .insideParser }
    var format: String {
        switch self {
        case .insideOne: "*"
        case .insideParser: "#"
        default: ""
        }
    }
    var value: Int64 {
        switch self {
        case .standard: ZPFM_OPEN_DEFAULT
        case .inside, .insideOne, .insideParser: ZPFM_OPEN_INSIDE
        case .outside: ZPFM_OPEN_OUTSIDE
        }
    }
    /// The command the core's gate answers for it.
    var symbol: String {
        switch self {
        case .standard: "IDM_OPEN"
        case .inside: "IDM_OPEN_INSIDE"
        case .insideOne: "IDM_OPEN_INSIDE_ONE"
        case .insideParser: "IDM_OPEN_INSIDE_PARSER"
        case .outside: "IDM_OPEN_OUTSIDE"
        }
    }
}

/// An Open the core's gate refused, by Enter or a double-click: what upstream's
/// keys say (zpf_command_refusal_text), or nothing.
struct NativeOpenRefused: Error, CustomStringConvertible {
    let description: String
}

private final class NavigationDelivery: @unchecked Sendable {
    // Exclusive transfer: created on the worker, consumed only on the main actor.
    let result: Result<(folder: Folder, reached: Route), Error>
    let prompts: Int
    init(_ result: Result<(folder: Folder, reached: Route), Error>, prompts: Int) {
        self.result = result
        self.prompts = prompts
    }
}

/// An item whose failure its own window has said (a copy that could not be
/// staged), with its result: nothing more is said of it.
struct NativeOpenSaid: Error {
    let code: Int64
}

/// More items than upstream opens at once (CPanel::OpenSelectedItems).
struct NativeTooManyItems: Error, CustomStringConvertible {
    var description: String { externalText(ZPF_EXTERNAL_TEXT_TOO_MANY) }
}

/// An item that did not open in the pane (NAVIGATE), with what the core says
/// about it (zpf_open_failure_text): nothing for a cancel and for Open Inside
/// on a file that is not an archive, upstream's "Wrong password?" for a
/// password declined after one failed (nothing then goes to another
/// application), else the reason with the engine's detail, the item named.
struct NativeOpenFailed: Error, CustomStringConvertible {
    let error: EngineError
    let path: String
    let steps: Int64, mode: Int64
    var description: String {
        // A failure the engine gave no detail for keeps its own words (a
        // contract's) after the reason.
        let detail =
            error.detail.isEmpty && error.description != L(String(cString: zpfm_strerror(error.code)))
            ? error.description : error.detail
        return
            engineWords([path, detail]) { text in
                coreText { zpf_open_failure_text(steps, mode, error.code, text[0], text[1], $0, $1, $2, $3) }
            }
    }
}

/// Runs one route open (zpfm_navigation.h) on a worker: the core opens and
/// asks for passwords itself; only the route (read, not changed while
/// the pane waits) and the request enter the worker, and the folder and the
/// route reached are handed over once, after all callbacks have ended.
private final class NavigationWorker: OperationWorker {
    let owner: NavigationController
    private(set) var requests = 0  // the questions asked
    init(owner: NavigationController) {
        self.owner = owner
        super.init(owner.progress) { [owner] in owner.requestPassword() }
    }
    /// The open's counters, with the window's own status and item.
    override func progress(
        _ files: Int64? = nil, _ bytes: Int64? = nil, _ doneFiles: Int64? = nil, _ doneBytes: Int64? = nil
    ) -> Int64 {
        let elapsed = owner.progress.clock.elapsed
        owner.progress.relay.post { [owner] in
            owner.progress.update(
                zpf_progress_update(
                    total: bytes ?? -1, completed: doneBytes ?? -1, packed: -1,
                    files: doneFiles ?? -1, files_total: files ?? -1, elapsed_ms: elapsed),
                status: owner.operation, path: owner.path)
        }
        return owner.progress.clock.wait()
    }
    func open(_ route: Route, _ request: RouteRequest) throws -> (folder: Folder, reached: Route) {
        guard progress() == ZPFM_OK else { throw NavigationController.cancelled }
        let engine = try Engine()
        var callbacks = self.callbacks().read
        return try route.open(request, in: engine, callbacks: &callbacks, prompts: &requests)
    }
}

@MainActor final class NavigationController {
    nonisolated let progress: ProgressController
    let path: String
    nonisolated let operation: String
    var passwordPrompt: (@MainActor () -> String?)?
    private(set) var passwordAlert: NSAlert?
    /// The question while it is shown.
    private(set) var passwordQuestion: PasswordQuestion?
    /// How many times the open asked for a password.
    private(set) var passwordPrompts = 0
    private var result: Result<(folder: Folder, reached: Route), Error>?
    private var started = false
    nonisolated static var cancelled: SettingsFailure { SettingsFailure(message: L("Opening cancelled.")) }
    /// How long an open runs before its window shows (ZPF_WAIT_WINDOW_MS), as
    /// upstream's in wait mode (ProgressDialog2.cpp, kCreateDelay): an open
    /// that ends sooner shows none. Tests show it at once.
    static var windowDelay = TimeInterval(ZPF_WAIT_WINDOW_MS) / 1000
    init(path: String, operation: String = L("Opening archive")) throws {
        self.path = path
        self.operation = operation
        progress = try ProgressController(operation: operation, navigation: true)
    }
    /// Upstream's password question (PasswordQuestion), kept while it is
    /// shown.
    func requestPassword() -> String? {
        if let passwordPrompt { return passwordPrompt() }
        return PasswordQuestion.ask { [self] question in
            passwordQuestion = question
            passwordAlert = question?.alert
        }
    }
    private func complete(_ delivery: NavigationDelivery) {
        if progress.confirmation != nil {
            // An open can finish while the Cancel confirmation is running.
            // Finishing the progress model first would make its later Yes a
            // no-op. Keep the result private until that choice is resolved.
            let timer = Timer(timeInterval: 0.02, repeats: false) { [self] _ in
                MainActor.assumeIsolated {
                    complete(delivery)
                }
            }
            RunLoop.main.add(timer, forMode: .common)
            RunLoop.main.add(timer, forMode: .modalPanel)
            return
        }
        // A window that failed for memory (an update it could not keep:
        // ProgressController.failure) ends the open as out of memory, never
        // as the cancel its worker saw; the pane says it as any open's
        // failure, once, as Qt's and GTK's opens end.
        let failed = progress.failure
        result =
            failed != ZPFM_OK
            ? .failure(EngineError(code: failed))
            : progress.info.cancelled == 0 ? delivery.result : .failure(Self.cancelled)
        passwordPrompts = delivery.prompts
        progress.finish()
    }
    func start(_ route: Route, _ request: RouteRequest) throws {
        guard !started else { throw SettingsFailure(message: L("Navigation has already started.")) }
        started = true
        let schedule = progress.scheduling
        let launched = startWorkerThread { [self] in
            let worker = NavigationWorker(owner: self)
            let delivery = NavigationDelivery(
                Result {
                    try schedule.withWorker { try worker.open(route, request) }
                }, prompts: worker.requests)
            // Modal loops must see completion after the worker has relinquished
            // scheduling and all callbacks. No worker access to the folder follows.
            RunLoop.main.perform(inModes: [.default, .modalPanel]) { [self] in
                MainActor.assumeIsolated {
                    complete(delivery)
                }
            }
        }
        // A worker that cannot start is the open's failure, with its reason.
        guard launched == ZPFM_OK else {
            throw SettingsFailure(message: coreText { zpf_result_text(launched, $0, $1, $2, $3) })
        }
    }
    func wait() throws -> (folder: Folder, reached: Route) {
        guard started else { throw SettingsFailure(message: L("Navigation has not started.")) }
        // Until the window shows only the open's own questions take input:
        // the main queue and the modal panel mode run, no event.
        let shows = Date().addingTimeInterval(Self.windowDelay)
        while result == nil, passwordQuestion == nil, Date() < shows {
            if !RunLoop.main.run(mode: .modalPanel, before: min(shows, Date().addingTimeInterval(0.01))) {
                Thread.sleep(forTimeInterval: 0.005)
            }
        }
        progress.run()
        guard let result else { throw SettingsFailure(message: L("Navigation ended without a result.")) }
        return try result.get()
    }
    func run(_ route: Route, _ request: RouteRequest) throws -> (folder: Folder, reached: Route) {
        try start(route, request)
        return try wait()
    }
}

struct DesktopLaunchRequest {
    let directory: String, name: String
    let isFolder: Bool
    var flat = false

    func command() throws -> (program: String, arguments: [String]) {
        guard directory.hasPrefix("/"), isEngineText(directory),
            // An item that exists: a '\' is a name byte, as the system takes it.
            try NameRules.valid(name, flat ? ZPF_NAME_PATH : ZPF_NAME_COMPONENT),
            Engine.capabilities & ZPFM_CAP_LAUNCH != 0
        else {
            throw SettingsFailure(message: L("Open Outside requires a safe filesystem name."))
        }
        _ = try RelativeOperationPath.containing(root: directory, name: name)
        let path = (directory as NSString).appendingPathComponent(name)
        _ = try NativeOpenSafety.check(name: name, path: path, purpose: ZPF_OPEN_PURPOSE_DESKTOP)
        // As upstream, the item is passed as it is: a link, a folder, a file.
        // Absolute path is one argv element; never evaluate shell syntax or
        // reinterpret a document name as an opener option.
        return ("/usr/bin/open", [path])
    }
    /// The opener's end: a failure says why, in its own words.
    @MainActor func launch(completion: @escaping @MainActor @Sendable (String?) -> Void) throws {
        let command = try command()
        try NativeOpenSafety.authorize(
            name: name, path: command.arguments.last, purpose: ZPF_OPEN_PURPOSE_DESKTOP)
        let shown = (name as NSString).lastPathComponent
        try NativeLaunch.run(
            program: command.program, arguments: command.arguments,
            directory: directory, desktop: true
        ) { end in
            completion(end.failure ?? (end.status == 0 ? nil : NativeLaunch.openerFailed(name: shown, end)))
        }
    }
}

/// Values, provider and archive identity are captured before any modal staging.
/// A changed selection or folder during that work cannot retarget the next item.
struct NativeOpenRequest {
    let source: String
    let targets: [PaneRow]
    let mode: NativeOpenMode
    let provider: Int64
    let identity: ArchiveReadIdentity?

    func destination(_ target: PaneRow) -> String {
        target.path.hasPrefix("/")
            ? target.path
            : source + (source.hasSuffix("/") ? "" : "/") + target.path
    }
    /// As upstream: more than 20 items open nothing; otherwise each is opened
    /// as the core's open plan says (zpf_open_plan), and with several, one that
    /// fails is reported (report) while the rest are still opened; out of
    /// memory ends the Open instead, even where 7zFM goes on (ends). A folder
    /// entered from several items is the last.
    @MainActor func run(
        navigate: (PaneRow) throws -> Void,
        external: (PaneRow, ArchiveReadIdentity?) throws -> Void,
        report: ((Error) -> Void)? = nil
    ) throws {
        guard zpf_open_selection_allowed(Int64(targets.count)) == 1 else { throw NativeTooManyItems() }
        for target in targets {
            let steps = engineResult([target.name]) {
                zpf_open_plan($0[0], mode.value, target.isFolder ? 1 : 0, Int64(targets.count))
            }
            // A name that could not be copied (out of memory: an archive's
            // names size it) says so, never taken for an invalid mode.
            guard steps >= 0 else {
                if steps != ZPFM_ERR_INVALID_ARG { throw EngineError(code: steps) }
                throw SettingsFailure(message: L("Invalid Open mode."))
            }
            do {
                try open(target, steps, navigate: navigate, external: external)
            } catch {
                guard let report, targets.count > 1, !Self.ends(error) else { throw error }
                report(error)
            }
            if steps & ZPF_OPEN_STEP_LAST != 0 { break }
        }
    }
    /// Whether an item's failure ends the Open, several items included:
    /// out of memory, inside the running Open (its staging, a safety check's
    /// or the plan's copy of a name), even where 7zFM goes on.
    static func ends(_ error: Error) -> Bool {
        let code =
            (error as? EngineError)?.code ?? (error as? NativeOpenFailed)?.error.code
            ?? (error as? NativeOpenSaid)?.code
        return code == ZPFM_ERR_NO_MEM
    }
    @MainActor private func open(
        _ target: PaneRow, _ steps: Int64,
        navigate: (PaneRow) throws -> Void,
        external: (PaneRow, ArchiveReadIdentity?) throws -> Void
    ) throws {
        // As upstream's IsVirus_Message: a disguised name is refused before it
        // is opened at all, even as an archive. Open Inside does not check.
        if steps & ZPF_OPEN_STEP_CHECK != 0 {
            _ = try NativeOpenSafety.check(name: target.name, path: nil, purpose: ZPF_OPEN_PURPOSE_TEXT)
        }
        if steps & ZPF_OPEN_STEP_NAVIGATE != 0 {
            do {
                try navigate(target)
                return
            } catch let error as EngineError
                where zpf_open_next(steps, mode.value, error.code) == ZPF_OPEN_NEXT_EXTERNAL
            {
                // Only absence of an archive format permits desktop fallback.
            } catch let error as EngineError {
                throw NativeOpenFailed(
                    error: error, path: destination(target), steps: steps, mode: mode.value)
            }
        }
        guard steps & ZPF_OPEN_STEP_EXTERNAL != 0 else { return }
        try external(target, identity)
    }
}

/// An item that does not open says why in a message box, as upstream's panel
/// does (CPanel::OpenFolder, OpenAsArc_Msg); a cancel says nothing. Tests
/// read the message themselves.
@MainActor enum NativeOpenFailure {
    static var show: @MainActor (String) -> Void = NativeStart.alert
    static func cancelled(_ error: Error) -> Bool {
        if let failure = error as? EngineError { return failure.code == ZPFM_ERR_ABORTED }
        return (error as? SettingsFailure)?.message == NavigationController.cancelled.message
    }
}

extension PaneController {
    /// "..", focused, goes up as the core's open plan says (zpf_open_plan:
    /// Open while it is selected, Open Inside, as upstream's OpenSelectedItems
    /// and OpenFocusedItemAsInternal).
    func parentGoesUp(_ mode: NativeOpenMode) -> Bool {
        guard dots, let folder, case let parent = folder.parentState(), parent.focused else { return false }
        let row = parent.selected ? ZPF_OPEN_PARENT_SELECTED : ZPF_OPEN_PARENT
        let steps = engineResult([".."]) { zpf_open_plan($0[0], mode.value, row, 1) }
        // The copy of "..", small: out of memory ends 7zpfm at the fatal exit,
        // never taken for "does not go up".
        if steps == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        return steps == ZPF_OPEN_STEP_UP
    }
    /// Open Outside on "..", selected alone: the folder above with the
    /// system's program, as the core's open plan says.
    private func openParentOutside(_ mode: NativeOpenMode) throws {
        guard let folder, folder.parentState().selected,
            engineResult([".."], { zpf_open_plan($0[0], mode.value, ZPF_OPEN_PARENT_SELECTED, 1) })
                == ZPF_OPEN_STEP_PARENT
        else { return }
        let above = try withEngineText(path) { shown in
            coreText { _, _, out, capacity in zpf_open_parent_folder(shown, out, capacity) }
        }
        guard !above.isEmpty else { return }
        let name = (above as NSString).lastPathComponent
        if above != "/" {
            try NativeOpenSafety.authorize(name: name, path: above, purpose: ZPF_OPEN_PURPOSE_DESKTOP)
        }
        try NativeLaunch.run(program: "/usr/bin/open", arguments: [above], directory: above, desktop: true) {
            [weak self] end in
            guard let failure = end.failure ?? (end.status == 0 ? nil : NativeLaunch.openerFailed(name: name, end))
            else { return }
            self?.reportOpenFailure(SettingsFailure(message: failure), mode)
        }
    }
    func openSelection(_ mode: NativeOpenMode) {
        table.cancelPendingOpen()
        // "..", focused, goes up as the core's open plan says (parentGoesUp);
        // with nothing operated Open Outside opens the folder above, while ".."
        // is selected, and nothing else opens. A count that cannot be read
        // (out of memory: an archive sizes it) is said, and nothing opens.
        if dots, let folder, folder.parentState().focused {
            if parentGoesUp(mode) {
                goUp()
                return
            }
            do {
                if try folder.selectionCount(ZPFM_SEL_OPERATED) == 0 {
                    try openParentOutside(mode)
                    return
                }
            } catch {
                reportOpenFailure(error, mode)
                return
            }
        }
        do {
            let request = try openRequest(mode)
            try request.run(
                navigate: { target in try self.navigateOpen(request, target: target) },
                external: { target, identity in
                    if let identity {
                        guard !target.isFolder else {
                            throw SettingsFailure(message: L("Open Outside requires an archive file."))
                        }
                        let controller = ArchiveExternalController(
                            request: try ArchiveExternalRequest(
                                identity: identity, source: request.source, name: target.name, edit: false),
                            desktop: true)
                        // This pane shows the archive as written, when it still shows it.
                        controller.didWriteback = { [weak self, source = request.source] in
                            if let self, self.path == source { self.reload() }
                        }
                        // A copy that could not be staged was reported by its
                        // window; its result goes to the selection, which out of
                        // memory ends.
                        if try !controller.run(), let staged = controller.staging, staged != ZPFM_OK {
                            throw NativeOpenSaid(code: staged)
                        }
                    } else {
                        try DesktopLaunchRequest(
                            directory: request.source, name: target.name, isFolder: target.isFolder,
                            flat: true
                        ).launch { [weak self] error in
                            if let error { self?.showError(error) }
                        }
                    }
                },
                report: { [weak self] in self?.reportOpenFailure($0, mode) })
        } catch { reportOpenFailure(error, mode) }
    }
    /// Says why an item did not open, as upstream does, once, in the core's
    /// words (zpf_open_failure_text); a cancel, Open Inside on a file that is
    /// not an archive, and a failure its window said (NativeOpenSaid), say
    /// nothing.
    func reportOpenFailure(_ error: Error, _ mode: NativeOpenMode = .standard) {
        guard !NativeOpenFailure.cancelled(error), !(error is NativeOpenSaid) else { return }
        if let refused = error as? NativeOpenRefused {
            if !refused.description.isEmpty { NativeOpenFailure.show(refused.description) }
            return
        }
        if let failed = error as? NativeOpenFailed {
            guard !NativeOpenFailure.cancelled(failed.error) else { return }
            let said = failed.description
            if !said.isEmpty { NativeOpenFailure.show(said) }
            return
        }
        if let failure = error as? EngineError,
            zpf_open_failure_silent(failure.code, mode.isInside ? 1 : 0) != 0
        {
            return
        }
        NativeOpenFailure.show(errorText(error))
    }
}

extension BrowserController {
    @objc func openItems() { active.openSelection(.standard) }
    @objc func openInside() { active.openSelection(.inside) }
    @objc func openInsideOne() { active.openSelection(.insideOne) }
    @objc func openInsideParser() { active.openSelection(.insideParser) }
    @objc func openOutside() { active.openSelection(.outside) }
}
