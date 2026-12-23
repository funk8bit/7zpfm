import AppKit
import CZpfm
import Zpfm

/// Only the C scheduling handle crosses threads; that seam is explicitly thread-safe.
/// A dedicated worker must retain this owner through withWorker and join descendants
/// before returning. Never register the main/UI thread or a pooled dispatch thread.
final class OperationSchedule: @unchecked Sendable {
    private let handle: OpaquePointer
    /// The operation's clock, which its memory question ends the operation
    /// through (NativeMemoryRequest).
    private let clock: OperationClock
    /// A seam, nil until a test sets it: the result the open fails with
    /// before the core is asked.
    nonisolated(unsafe) static var openFailure: Int32?
    /// The job is small and has to be had: the core ends 7zpfm when it has
    /// no memory for one (zpfm_schedule.h), and a refused open is taken as
    /// that exit too, where the operation would run unscheduled.
    init(clock: OperationClock) {
        var value: OpaquePointer?
        let code = Self.openFailure ?? zpf_schedule_open(Int64(ZPF_SCHEDULE_ABI_VERSION), &value)
        guard code == 0, let value else { outOfMemoryExit() }
        handle = value
        self.clock = clock
    }
    deinit { zpf_schedule_close(handle) }
    /// A seam, nil until a test sets it: the result entering the job fails
    /// with before the core is asked (a worker's setup failing).
    nonisolated(unsafe) static var enterFailure: Int32?
    func withWorker<T>(_ body: () throws -> T) throws -> T {
        guard !Thread.isMainThread else { throw ProgressError.invalidInput }
        let code = Self.enterFailure ?? zpf_schedule_enter(handle)
        guard code == 0 else { throw ProgressError.core(code) }
        // A decoder over the memory limit asks, as upstream does (zpfm_memory.h).
        let memory = NativeMemoryRequest(clock: clock)
        zpf_memory_request_install(
            { user, request, answer in
                guard let user, let request, let answer else { return 1 }
                return Unmanaged<NativeMemoryRequest>.fromOpaque(user).takeUnretainedValue().answer(
                    request.pointee, answer)
            }, Unmanaged.passUnretained(memory).toOpaque())
        defer {
            zpf_memory_request_install(nil, nil)
            withExtendedLifetime(memory) {}
            zpf_schedule_leave()
            withExtendedLifetime(self) {}
        }
        return try body()
    }
    var info: zpf_schedule_info {
        var result = zpf_schedule_info()
        _ = zpf_schedule_get(handle, &result)
        return result
    }
    @discardableResult func setBackground(_ value: Bool) -> Int32 { zpf_schedule_set(handle, value ? 1 : 0) }
}

/// Worker-side progress delivery that never waits for the main actor. The newest
/// update replaces one not yet shown, and the main actor applies at most one per
/// interval. Pause and cancel come from the state ProgressController.refresh
/// mirrors, so a worker still sees either by its next callback. Prompts that need
/// an answer keep their synchronous main-actor turn.
final class ProgressRelay: @unchecked Sendable {
    typealias Update = @MainActor @Sendable () -> Void
    static let interval = 0.05
    private let lock = NSLock()
    private var pending: Update?
    private var scheduled = false
    private var delivered = 0.0
    private var paused = false, cancelled = false
    private var delivering = false  // Main actor only.

    /// Called by the worker. Returns the window's pause/cancel state; never
    /// blocks. Workers wait on the operation's clock instead (OperationClock).
    @discardableResult func post(_ update: @escaping Update) -> (paused: Bool, cancelled: Bool) {
        lock.lock()
        pending = update
        let schedule = !scheduled
        scheduled = true
        let delay = max(0, delivered + Self.interval - ProcessInfo.processInfo.systemUptime)
        let state = (paused: paused, cancelled: cancelled)
        lock.unlock()
        if schedule {
            DispatchQueue.main.asyncAfter(deadline: .now() + delay) { [self] in
                MainActor.assumeIsolated { deliver() }
            }
        }
        return state
    }
    @MainActor func deliver() {
        lock.lock()
        let update = pending
        pending = nil
        scheduled = false
        delivered = ProcessInfo.processInfo.systemUptime
        lock.unlock()
        delivering = true
        update?()
        delivering = false
    }
    @MainActor var isDelivering: Bool { delivering }
    /// Drops an undelivered update so it cannot overwrite a newer state.
    @MainActor func discard() {
        lock.lock()
        pending = nil
        lock.unlock()
    }
    @MainActor func mirror(paused: Bool, cancelled: Bool) {
        lock.lock()
        self.paused = paused
        self.cancelled = cancelled
        lock.unlock()
    }
}

/// A worker's own state, which the engine's callbacks reach from its coders'
/// threads too (their progress, SetRatioInfo): taken under one lock.
final class WorkerLock: @unchecked Sendable {
    private let lock = NSLock()
    func run<T>(_ body: () throws -> T) rethrows -> T {
        lock.lock()
        defer { lock.unlock() }
        return try body()
    }
}

/// What an operation's events, sizes and messages put in its progress window,
/// kept from the worker's thread until the window shows them
/// (ProgressController.show): the status, the item and the title's file name
/// as the core says each event changes them (zpf_operation_event_changes),
/// the latest sizes (zpf_archive_progress_install), and the messages listed
/// since, shown as they come, as upstream's window shows them.
final class ProgressEvents: @unchecked Sendable {
    private let lock = NSLock()
    private var status = "", item = "", title = ""
    private var sizes: ZpfArchiveProgress?
    private var pending: [String] = []
    /// An engine event (ZpfmUpdateCallbacks.event's kind, path and result).
    /// Returns ZPFM_ERR_NO_MEM, the window kept as it was, when the status's
    /// words, which hold an archive item's path, cannot be had for memory:
    /// that ends the operation, as a row's does (OperationClock.fail).
    @discardableResult func take(_ kind: Int64, _ path: String, _ result: Int64) -> Int64 {
        let changes = zpf_operation_event_changes(kind, result)
        guard changes > 0 else { return ZPFM_OK }
        let worded =
            changes & Int64(ZPF_EVENT_STATUS) != 0
            ? engineRead([path]) { p in
                coreTextResult { zpf_operation_event_status(kind, p[0], result, $0, $1, $2, $3) }
            }
            : (text: "", result: ZPFM_OK)
        if worded.result == ZPFM_ERR_NO_MEM { return ZPFM_ERR_NO_MEM }
        let words = worded.text
        lock.lock()
        if changes & Int64(ZPF_EVENT_STATUS) != 0 { status = words }
        if changes & Int64(ZPF_EVENT_ITEM) != 0 { item = path }
        if changes & Int64(ZPF_EVENT_TITLE) != 0 { title = path }
        lock.unlock()
        return ZPFM_OK
    }
    func observe(_ snapshot: ZpfArchiveProgress) {
        lock.lock()
        sizes = snapshot
        lock.unlock()
    }
    /// Messages to list now (each may hold several rows).
    func list<S: Sequence>(_ lines: S) where S.Element == String {
        lock.lock()
        pending.append(contentsOf: lines)
        lock.unlock()
    }
    /// What the window shows now, and the messages listed since; each
    /// message stays here until the window has listed it (drop).
    func take() -> (
        status: String, item: String, title: String, sizes: ZpfArchiveProgress?, messages: [String]
    ) {
        lock.lock()
        defer { lock.unlock() }
        return (status, item, title, sizes, pending)
    }
    /// Forgets the first count messages take gave, once the window lists them.
    func drop(_ count: Int) {
        lock.lock()
        pending.removeFirst(min(count, pending.count))
        lock.unlock()
    }
    /// The size observer for this (ZpfArchiveProgressFn); it never cancels.
    static let observer: ZpfArchiveProgressFn = { user, snapshot in
        if let user, let snapshot {
            Unmanaged<ProgressEvents>.fromOpaque(user).takeUnretainedValue().observe(snapshot.pointee)
        }
        return 0
    }
    /// Runs body with this as the thread's size observer, as every operation
    /// reports its sizes (SetRatioInfo).
    func observing<T>(_ body: () throws -> T) rethrows -> T {
        zpf_archive_progress_install(Self.observer, Unmanaged.passUnretained(self).toOpaque())
        defer { zpf_archive_progress_install(nil, nil) }
        return try body()
    }
}

/// An error as the user reads it: a system or Foundation error's localized
/// description, never its raw dump; 7zpfm's own errors as they describe
/// themselves.
func errorText(_ error: Error) -> String {
    switch error {
    case is CocoaError, is POSIXError, is URLError:
        return error.localizedDescription
    case let described as CustomStringConvertible where !(type(of: error) is NSError.Type):
        return described.description
    default:
        return error.localizedDescription
    }
}

/// The result a thrown error stands for, which an operation's worker keeps
/// as its own: an engine failure's code, a request failure's, or a
/// presentation helper's (zpfm_replace.h, zpfm_schedule.h: -1 an invalid
/// call, -2 a failed allocation, ZPFM_ERR_INVALID_ARG's and
/// ZPFM_ERR_NO_MEM's numbers); ZPFM_ERR_INTERNAL for an error that carries
/// none.
func resultCode(_ error: Error) -> Int64 {
    let code: Int64
    switch error {
    case let failure as EngineError: code = failure.code
    case let failure as CompressionRequest.Failure: code = failure.code
    case ReplaceError.core(let value), ProgressError.core(let value):
        code = value == -1 || value == -2 ? Int64(value) : ZPFM_ERR_INTERNAL
    default: code = ZPFM_ERR_INTERNAL
    }
    return code < 0 ? code : ZPFM_ERR_INTERNAL
}

/// What an operation lists in its progress window, in the core's words
/// (zpf_operation_event_text): each item with its reason, upstream's own
/// messages as they are, and the result's reason when the operation stopped at
/// it or nothing listed says it.
struct ListedFailures {
    private(set) var firstListed: Int64 = 0  // result of the first failure listed
    /// Whether an event could not be worded because memory ran out.
    private(set) var exhausted = false
    /// A seam, nil until a test sets it: the result an event's wording fails
    /// with before the core is asked (ZPFM_ERR_NO_MEM: its words could not
    /// be had).
    nonisolated(unsafe) static var wordingFailure: Int64?
    /// Lists an event in lines, and gives the engine's answer when the event
    /// needs no other: ZPFM_OK for the failures, MESSAGE and DATA_AFTER_END, which are
    /// notifications, not cancellation points; nil for the others. Once memory
    /// has run out every event answers ZPFM_ERR_ABORTED, so the operation stops
    /// where it can, and the window ends saying it ran out of memory.
    mutating func note(_ kind: Int64, _ path: String, _ code: Int64, in lines: inout [String]) -> Int64? {
        var first = firstListed
        let worded: (text: String, result: Int64)
        if let failure = Self.wordingFailure {
            worded = ("", failure)
        } else {
            worded = engineRead([path]) { item in
                coreTextResult { zpf_operation_event_text(&first, kind, item[0], code, $0, $1, $2, $3) }
            }
        }
        firstListed = first
        if worded.result == ZPFM_ERR_NO_MEM { exhausted = true }
        if !worded.text.isEmpty { lines.append(worded.text) }
        // A publication already complete is never turned into an abort.
        if exhausted && kind != ZPFM_UPDATE_COMMITTED { return ZPFM_ERR_ABORTED }
        let notification =
            kind == ZPFM_UPDATE_ERROR || kind == ZPFM_UPDATE_ITEM_ERROR || kind == ZPFM_UPDATE_ENCRYPTED_ERROR
            || kind == ZPFM_UPDATE_MESSAGE || kind == ZPFM_UPDATE_DATA_AFTER_END
        return notification ? ZPFM_OK : nil
    }
    /// Lists a reason the operation's own preparation gave (a worker that could
    /// not be prepared, a question that could not be asked), counted as the
    /// failure code, so the result says it only once.
    mutating func list(_ line: String, failing code: Int64, in lines: inout [String]) {
        lines.append(line)
        if firstListed == 0 { firstListed = code }
    }
    /// The result's own line: a failure the operation stopped at (it closed
    /// with it), one that nothing listed explains, or
    /// running out of memory, when an event could not be worded (the stop it
    /// caused says nothing). When even that cannot be worded, the reason is the
    /// core's own English.
    func resultLine(_ code: Int64) -> String? {
        let first = firstListed, said = exhausted ? ZPFM_ERR_NO_MEM : code
        let worded = coreTextResult { zpf_operation_result_text(exhausted ? 0 : first, said, $0, $1, $2, $3) }
        if worded.result == ZPFM_ERR_NO_MEM { return String(cString: zpfm_strerror(ZPFM_ERR_NO_MEM)) }
        return worded.text.isEmpty ? nil : worded.text
    }
}

/// Starts an operation's dedicated worker thread, detached, with an
/// autorelease pool: ZPFM_OK, or why the system would not start one (out of
/// memory, or upstream's "Can't create thread"), which the operation then
/// lists, as Qt's does. Its stack is a main thread's, 8 MiB, as Qt's workers
/// have on Linux (a thread's own default is 512 KiB): the folder walks below
/// a path of up to 1,024 names, the most the core reaches (os_edge.hpp,
/// kMaxNames), fit in it.
func startWorkerThread(_ body: @escaping @Sendable () -> Void) -> Int64 {
    final class Body {
        let run: @Sendable () -> Void
        init(_ run: @escaping @Sendable () -> Void) { self.run = run }
    }
    let box = Unmanaged.passRetained(Body(body))
    var attributes = pthread_attr_t()
    guard pthread_attr_init(&attributes) == 0 else {
        box.release()
        return ZPFM_ERR_NO_MEM
    }
    defer { pthread_attr_destroy(&attributes) }
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED)
    pthread_attr_setstacksize(&attributes, 8 << 20)
    var thread: pthread_t?
    let error = pthread_create(
        &thread, &attributes,
        { raw in
            let body = Unmanaged<Body>.fromOpaque(raw).takeRetainedValue()
            autoreleasepool { body.run() }
            return nil
        }, box.toOpaque())
    guard error == 0 else {
        box.release()
        return error == ENOMEM ? ZPFM_ERR_NO_MEM : ZPFM_ERR_THREAD
    }
    return ZPFM_OK
}

/// Keeps App Nap from throttling the process while an operation's work runs.
/// Idle system sleep stays allowed.
final class OperationActivity {
    private let token = ProcessInfo.processInfo.beginActivity(
        options: .userInitiatedAllowingIdleSystemSleep, reason: "7zpfm archive operation")
    deinit { ProcessInfo.processInfo.endActivity(token) }
}

/// The operation's clock, kept by the core's progress model
/// (zpf_progress_clock_*): the one part of the model a worker uses, from its
/// own thread. It keeps the model open while a worker holds it.
final class OperationClock: @unchecked Sendable {
    private let model: AnyObject
    private let handle: OpaquePointer?
    private let lock = NSLock()
    private var failed = ZPFM_OK
    init(model: AnyObject, handle: OpaquePointer?) {
        self.model = model
        self.handle = handle
    }
    /// Why the operation ends although nobody cancelled it, ZPFM_OK until
    /// then: out of memory in what its window was given (a row's or an
    /// update's text, which hold archive item paths: ProgressController) or
    /// in its memory question's words (NativeMemoryRequest), which ends the
    /// operation, reported, and 7zpfm goes on.
    var failure: Int64 {
        lock.lock()
        defer { lock.unlock() }
        return failed
    }
    /// Keeps code as failure (the first one stays): every wait and question
    /// then answers ZPFM_ERR_ABORTED, so the worker stops at its next
    /// callback. ponytail: a worker already waiting while paused stops only
    /// at Continue or Cancel, as GTK's and Qt's progress windows do.
    func fail(_ code: Int64) {
        lock.lock()
        if failed == ZPFM_OK { failed = code }
        lock.unlock()
    }
    /// The operation's time in milliseconds, as upstream's window counts it:
    /// not while paused, and every question counts.
    var elapsed: Int64 { zpf_progress_clock_elapsed(handle) }
    /// For a progress callback, as upstream's CheckStop: waits while the
    /// operation is paused; ZPFM_ERR_ABORTED once it is cancelled or failed.
    func wait() -> Int64 { failure != ZPFM_OK ? ZPFM_ERR_ABORTED : zpf_progress_clock_wait(handle) }
    /// Before a question: waits while the cancel question is open, not while
    /// paused; ZPFM_ERR_ABORTED once the operation is cancelled or failed.
    func ask() -> Int64 { failure != ZPFM_OK ? ZPFM_ERR_ABORTED : zpf_progress_clock_ask(handle) }
    /// ask without waiting, on the main actor just before the question: 1
    /// while the cancel question is open.
    func mayAsk() -> Int64 { failure != ZPFM_OK ? ZPFM_ERR_ABORTED : zpf_progress_clock_may_ask(handle) }
}

/// What a password question gave.
enum PasswordAnswer: Sendable {
    case answer(String)
    case declined  // its Cancel
    case cancelled  // not asked: the operation was cancelled
    case failed(Int64)  // not asked: why (memory ran out)
}

/// Called only from a dedicated operation worker: asks upstream's password
/// question on the main actor, at once, paused or not, as upstream asks it.
/// While the cancel question is open it waits for its answer; once the
/// operation is cancelled it is not asked. Its time counts
/// in the operation's, as upstream's.
func operationPassword(
    progress: ProgressController,
    prompt: @escaping @MainActor @Sendable () -> String?
) -> PasswordAnswer {
    precondition(!Thread.isMainThread)
    // The kind of question the engine asks, read on its thread, and how its
    // Show password starts; running out of memory ends the operation.
    let kind = zpf_password_question_kind()
    let shown = zpf_password_show_load(kind, zpfm_settings_get)
    guard shown >= 0 else { return .failed(shown) }
    while true {
        guard progress.clock.ask() == ZPFM_OK else { return .cancelled }
        let reply: PasswordAnswer? = DispatchQueue.main.sync {
            MainActor.assumeIsolated {
                // The cancel question can open between the wait and this
                // turn: the question then waits again.
                switch progress.clock.mayAsk() {
                case ZPFM_OK: break
                case 1: return nil
                default: return .cancelled
                }
                progress.relay.deliver()
                PasswordQuestion.pending = (kind, shown)
                defer { PasswordQuestion.pending = nil }
                guard let value = prompt() else { return .declined }
                return .answer(value)
            }
        }
        if let reply { return reply }
    }
}

/// A worker's answers to the engine's password questions, kept as C text
/// until the next one.
final class PasswordAnswers {
    private var text: UnsafeMutablePointer<CChar>?
    deinit { free(text) }
    /// The engine's password callback: ZPFM_OK with the answer,
    /// ZPF_PASSWORD_DECLINED for the question's Cancel, ZPFM_ERR_ABORTED once
    /// the operation is cancelled. The question refuses a NUL itself
    /// (askPassword); one from elsewhere is refused here.
    func read(
        _ out: UnsafeMutablePointer<UnsafePointer<CChar>?>?, progress: ProgressController,
        prompt: @escaping @MainActor @Sendable () -> String?
    ) -> Int64 {
        guard let out else { return ZPFM_ERR_INVALID_ARG }
        out.pointee = nil
        switch operationPassword(progress: progress, prompt: prompt) {
        case .cancelled: return ZPFM_ERR_ABORTED
        case .declined: return Int64(ZPF_PASSWORD_DECLINED)
        case .failed(let code): return code
        case .answer(let value):
            free(text)
            text = nil
            do {
                let copy = try engineTextCopy(value)
                text = copy
                out.pointee = UnsafePointer(copy)
                return ZPFM_OK
            } catch let error as EngineError {
                return error.code
            } catch {
                return ZPFM_ERR_INTERNAL
            }
        }
    }
}

/// What every operation's worker shares, made on the operation's own thread:
/// the engine's callbacks (callbacks()), which borrow it only until the engine
/// call that takes them returns, and which run one at a time, not all on that
/// thread: upstream's coder and decoder threads call some (docs/abi.md); its
/// password answers; and the failures and messages it lists. By default it
/// counts and lists as upstream's progress window does for an operation on
/// items; an operation whose window shows otherwise overrides progress or event.
class OperationWorker {
    /// The operation's progress window.
    let window: ProgressController
    let answers = PasswordAnswers()
    var failures = ListedFailures()
    var diagnostics: [String] = []
    /// How many of them the window lists already (listed as they come).
    var shown = 0
    /// The counters and messages, reached from coders' threads too.
    let guarded = WorkerLock()
    /// The operation's counters, kept between the engine's reports: an event
    /// or a question has none of its own (nil keeps the last).
    var counters = zpf_progress_update(
        total: -1, completed: -1, packed: -1, files: -1, files_total: -1, elapsed_ms: 0)
    /// Whether the window counts files; otherwise it counts only sizes.
    let countsFiles: Bool
    /// Whether the messages are listed as they come, as upstream's window
    /// lists them; otherwise the operation lists them all as it ends.
    let lists: Bool
    /// The password question; none for an operation that asks for none.
    private let prompt: (@MainActor @Sendable () -> String?)?
    init(
        _ window: ProgressController, countsFiles: Bool = true, lists: Bool = true,
        prompt: (@MainActor @Sendable () -> String?)? = nil
    ) {
        self.window = window
        self.countsFiles = countsFiles
        self.lists = lists
        self.prompt = prompt
    }
    /// The engine's progress report: its file and byte totals, and how many
    /// of each are done.
    func engineProgress(_ files: Int64, _ bytes: Int64, _ doneFiles: Int64, _ doneBytes: Int64) -> Int64 {
        countsFiles ? progress(files, bytes, doneFiles, doneBytes) : progress(nil, bytes, nil, doneBytes)
    }
    /// Shows the counters, then waits while paused, as upstream's CheckStop:
    /// nonzero once cancelled. Password, collision and event polls have no new
    /// counters: the last engine snapshot is kept while waiting, rather than
    /// blanking the statistics.
    func progress(
        _ files: Int64? = nil, _ bytes: Int64? = nil, _ doneFiles: Int64? = nil, _ doneBytes: Int64? = nil
    ) -> Int64 {
        var snapshot = guarded.run {
            if let files { counters.files_total = files }
            if let bytes { counters.total = bytes }
            if let doneFiles { counters.files = doneFiles }
            if let doneBytes { counters.completed = doneBytes }
            // The messages listed since, as the window lists them (upstream's 200 ms).
            if lists {
                window.events.list(diagnostics[shown...])
                shown = diagnostics.count
            }
            return counters
        }
        snapshot.elapsed_ms = window.clock.elapsed
        window.relay.post { [window, snapshot] in window.show(snapshot) }
        return window.clock.wait()
    }
    func readPassword(_ out: UnsafeMutablePointer<UnsafePointer<CChar>?>?) -> Int64 {
        // Never without a question: callbacks() then gives the engine no password callback.
        guard let prompt else { return ZPFM_ERR_INTERNAL }
        return answers.read(out, progress: window, prompt: prompt)
    }
    /// An engine event (ZpfmUpdateCallbacks.event's kind, path and result).
    func event(_ kind: Int64, _ path: String, _ code: Int64) -> Int64 {
        // Publication is already complete at COMMITTED; never turn it into an abort.
        if kind == ZPFM_UPDATE_COMMITTED { return ZPFM_OK }
        if let answer = note(kind, path, code) { return answer }
        return progress()
    }
    /// An event as the window shows it (the item, its step and the archive),
    /// and its failure, or upstream's own message, in the core's words
    /// (ListedFailures.note): the engine's answer when the event needs no
    /// other. The operation goes on.
    func note(_ kind: Int64, _ path: String, _ code: Int64) -> Int64? {
        if window.events.take(kind, path, code) == ZPFM_ERR_NO_MEM { window.clock.fail(ZPFM_ERR_NO_MEM) }
        return guarded.run { () -> Int64? in
            let answer = failures.note(kind, path, code, in: &diagnostics)
            if lists {
                window.events.list(diagnostics[shown...])
                shown = diagnostics.count
            }
            return answer
        }
    }
    /// The engine's callbacks, pointing at this worker; no password callback
    /// without a question.
    func callbacks() -> ZpfmUpdateCallbacks {
        var read = ZpfmReadCallbacks(
            struct_size: Int64(MemoryLayout<ZpfmReadCallbacks>.size),
            user: Unmanaged.passUnretained(self).toOpaque(),
            progress: { user, files, bytes, doneFiles, doneBytes in
                guard let user else { return ZPFM_ERR_INVALID_ARG }
                return Unmanaged<OperationWorker>.fromOpaque(user).takeUnretainedValue().engineProgress(
                    files, bytes, doneFiles, doneBytes)
            },
            password: { user, out in
                guard let user else { return ZPFM_ERR_INVALID_ARG }
                return Unmanaged<OperationWorker>.fromOpaque(user).takeUnretainedValue().readPassword(out)
            })
        if prompt == nil { read.password = nil }
        return ZpfmUpdateCallbacks(
            struct_size: Int64(MemoryLayout<ZpfmUpdateCallbacks>.size), read: read,
            event: { user, kind, path, code in
                guard let user else { return ZPFM_ERR_INVALID_ARG }
                return Unmanaged<OperationWorker>.fromOpaque(user).takeUnretainedValue().event(
                    kind, path.map { String(cString: $0) } ?? "", code)
            })
    }
}

/// Upstream's "Memory usage request": what a decoder over the memory limit asks.
struct NativeMemoryQuestion: Sendable {
    let required: Int64, limit: Int64, ram: Int64
    let archive: String, item: String
    let test: Bool
}
/// What the dialog's controls hold once Continue is pressed (ZpfMemoryChoice).
struct NativeMemoryReply: Sendable {
    var skip: Bool, save: Bool, limit: String, remember: Bool
}

/// A worker's memory request function for one operation. An answer the user
/// asks to repeat is given again, without asking, for the rest of it
/// (zpf_memory_request_answer).
final class NativeMemoryRequest: @unchecked Sendable {
    /// Asks on the main actor; nil is Cancel, a throw words that could not
    /// be had. Tests answer it themselves.
    @MainActor static var ask: (NativeMemoryQuestion) throws -> NativeMemoryReply? = {
        try NativeMemoryDialog.run($0)
    }
    private var kept = ZpfMemoryAnswer()
    /// The operation's clock, which a question that cannot be asked ends.
    private let clock: OperationClock
    init(clock: OperationClock) { self.clock = clock }
    func answer(_ request: ZpfMemoryRequest, _ out: UnsafeMutablePointer<ZpfMemoryAnswer>) -> Int64 {
        var request = request
        let asked = zpf_memory_request_answer(&request, nil, nil, &kept, out)
        guard asked == ZPF_MEMORY_ASK else { return asked == ZPFM_OK ? 0 : 1 }
        let question = NativeMemoryQuestion(
            required: request.required_gb, limit: request.limit_gb, ram: request.ram_gb,
            archive: request.archive.map { String(cString: $0) } ?? "",
            item: request.item.map { String(cString: $0) } ?? "", test: request.test != 0)
        let reply: NativeMemoryReply?
        do {
            reply = try DispatchQueue.main.sync { try MainActor.assumeIsolated { try Self.ask(question) } }
        } catch {
            // The question's words hold the archive's and item's names: their
            // failure (out of memory) ends the operation, reported, never a
            // question with default controls.
            clock.fail(resultCode(error))
            return 1
        }
        guard let reply else { return 1 }
        // The limit typed is a few characters: out of memory converting it
        // ends 7zpfm at the fatal exit, never a silent cancel; the dialog has
        // refused any other limit already.
        let answered = Self.answer(&request, reply, &kept, out)
        if answered == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        return answered == ZPFM_OK ? 0 : 1
    }
    /// reply as the core answers it: ZPFM_OK, or why its limit is refused.
    static func answer(
        _ request: UnsafePointer<ZpfMemoryRequest>, _ reply: NativeMemoryReply,
        _ kept: UnsafeMutablePointer<ZpfMemoryAnswer>, _ out: UnsafeMutablePointer<ZpfMemoryAnswer>
    ) -> Int64 {
        engineResult([reply.limit]) { limit in
            var choice = ZpfMemoryChoice(
                struct_size: Int64(MemoryLayout<ZpfMemoryChoice>.size), skip: reply.skip ? 1 : 0,
                save: reply.save ? 1 : 0, remember: reply.remember ? 1 : 0, limit: limit[0])
            return zpf_memory_request_answer(request, &choice, nil, kept, out)
        }
    }
}

/// Upstream's CMemDialog (MemDialog.rc) as an alert with its controls.
@MainActor enum NativeMemoryDialog {
    /// The request, for body, as the engine gave it (its archive's and item's
    /// names come from the engine).
    static func request<R>(_ question: NativeMemoryQuestion, _ body: (UnsafePointer<ZpfMemoryRequest>) -> R)
        throws
        -> R
    {
        try withEngineTexts([question.archive, question.item]) { names in
            var request = ZpfMemoryRequest(
                struct_size: Int64(MemoryLayout<ZpfMemoryRequest>.size), required_gb: question.required,
                limit_gb: question.limit, ram_gb: question.ram, archive: names[0], item: names[1],
                test: question.test ? 1 : 0)
            return body(&request)
        }
    }
    /// A seam, nil until a test sets it: the result the request's words fail
    /// with before the core is asked.
    static var wordsFailure: Int64?
    /// The core's words for the request, the unit beside its limit field, and
    /// the dialog's controls (zpf_memory_request_answer); a failure to have
    /// them (out of memory: they hold the archive's and item's names) is
    /// thrown, and the question is not asked.
    static func words(_ question: NativeMemoryQuestion) throws -> (
        text: String, unit: String, controls: ZpfMemoryDialog
    ) {
        if let wordsFailure { throw EngineError(code: wordsFailure) }
        var controls = ZpfMemoryDialog()
        controls.struct_size = Int64(MemoryLayout<ZpfMemoryDialog>.size)
        let (text, unit) = try request(question) { request in
            var kept = ZpfMemoryAnswer(), answer = ZpfMemoryAnswer()
            _ = zpf_memory_request_answer(request, nil, &controls, &kept, &answer)
            return (
                coreTextResult { zpf_memory_request_text(request, $0, $1, $2, $3) },
                coreTextResult { zpf_memory_request_unit_text(request, $0, $1, $2, $3) }
            )
        }
        for read in [text, unit] where read.result != ZPFM_OK { throw EngineError(code: read.result) }
        return (text.text, unit.text, controls)
    }
    static func text(_ question: NativeMemoryQuestion) throws -> String { try words(question).text }
    static func run(_ question: NativeMemoryQuestion) throws -> NativeMemoryReply? {
        let words = try words(question), shape = words.controls
        let alert = NSAlert()
        alert.messageText = L("Memory usage request")
        alert.informativeText = words.text
        let save = NSButton(
            checkboxWithTitle: L("Change allowed limit for next operations"), target: nil, action: nil)
        let limit = NSTextField(string: String(shape.initial))
        limit.formatter = NativeDigitsFormatter()
        limit.isEnabled = false
        limit.setAccessibilityLabel(L("Change allowed limit for next operations"))
        // Upstream's spin control (no UDS_WRAP) stops at its ends, as the
        // Options page's stepper does.
        let stepper = NSStepper()
        stepper.minValue = Double(shape.least)
        stepper.maxValue = Double(shape.most)
        stepper.valueWraps = false
        stepper.integerValue = Int(shape.initial)
        stepper.isEnabled = false
        let unit = NSTextField(labelWithString: words.unit)
        unit.identifier = NSUserInterfaceItemIdentifier("unit")
        let allow = NSButton(
            radioButtonWithTitle: LM("&Allow archive unpacking", fallback: "Allow archive unpacking"),
            target: nil,
            action: nil)
        let skip = NSButton(
            radioButtonWithTitle: LM("&Skip archive unpacking", fallback: "Skip archive unpacking"),
            target: nil,
            action: nil)
        (shape.fits != 0 ? allow : skip).state = .on
        let again = NSButton(
            checkboxWithTitle: LM(
                "&Repeat selected action for current operation",
                fallback: "Repeat selected action for current operation"),
            target: nil, action: nil)
        again.isHidden = shape.remember == 0
        for (control, name) in [
            (save, "save"), (limit, "limit"), (allow, "allow"), (skip, "skip"), (again, "remember")
        ] as [(NSView, String)] {
            control.identifier = NSUserInterfaceItemIdentifier(name)
        }
        let controls = NativeMemoryControls(
            save: save, limit: limit, stepper: stepper, allow: allow, skip: skip)
        save.target = controls
        save.action = #selector(NativeMemoryControls.changed(_:))
        stepper.target = controls
        stepper.action = #selector(NativeMemoryControls.changed(_:))
        allow.target = controls
        allow.action = #selector(NativeMemoryControls.changed(_:))
        skip.target = controls
        skip.action = #selector(NativeMemoryControls.changed(_:))
        limit.delegate = controls
        let group = NSBox()
        group.title = L("Action")
        let actions = NSStackView(views: [allow, skip, again])
        actions.orientation = .vertical
        actions.alignment = .leading
        group.hold(actions)
        let row = NSStackView(views: [limit, stepper, unit])
        let stack = NSStackView(views: [save, row, group])
        stack.orientation = .vertical
        stack.alignment = .leading
        limit.widthAnchor.constraint(equalToConstant: 60).isActive = true
        group.widthAnchor.constraint(greaterThanOrEqualToConstant: 380).isActive = true
        // As large as what it holds, the group's choices in every language included.
        let fitted = stack.fittingSize
        stack.frame = NSRect(x: 0, y: 0, width: max(400, fitted.width), height: fitted.height)
        alert.accessoryView = stack
        alert.addButton(withTitle: L("Continue"))
        alert.addButton(withTitle: L("Cancel")).keyEquivalent = "\u{1b}"
        alert.layout()
        while true {
            let response = withExtendedLifetime(controls) { alert.runModal() }
            guard response == .alertFirstButtonReturn else { return nil }
            // As upstream's Continue: a limit the core refuses is said and the
            // question stays.
            let reply = NativeMemoryReply(
                skip: skip.state == .on, save: save.state == .on, limit: limit.stringValue,
                remember: again.state == .on)
            // The names failing (out of memory) end the operation, as the
            // words' do; the limit typed is a few characters, and out of
            // memory converting it ends 7zpfm at the fatal exit.
            var kept = ZpfMemoryAnswer(), answer = ZpfMemoryAnswer()
            let parsed = try request(question) { NativeMemoryRequest.answer($0, reply, &kept, &answer) }
            if parsed == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
            guard parsed == ZPFM_OK else {
                let refusal = NSAlert()
                refusal.alertStyle = .warning
                refusal.messageText = L("Memory usage request")
                refusal.informativeText = resultText(parsed)
                refusal.addButton(withTitle: L("OK"))
                refusal.runModalDeclining()
                continue
            }
            return reply
        }
    }
}

/// Upstream's limit edits (MemDialog.rc's and the Settings page's, ES_NUMBER):
/// each takes digits alone, typed or pasted, as GTK's entry and Qt's spin box
/// take them; anything else is refused as it is typed.
final class NativeDigitsFormatter: Formatter {
    override func string(for obj: Any?) -> String? { (obj as? String) ?? (obj as? NSNumber)?.stringValue }
    override func getObjectValue(
        _ obj: AutoreleasingUnsafeMutablePointer<AnyObject?>?, for string: String,
        errorDescription error: AutoreleasingUnsafeMutablePointer<NSString?>?
    ) -> Bool {
        obj?.pointee = string as NSString
        return true
    }
    override func isPartialStringValid(
        _ partialString: String, newEditingString newString: AutoreleasingUnsafeMutablePointer<NSString?>?,
        errorDescription error: AutoreleasingUnsafeMutablePointer<NSString?>?
    ) -> Bool {
        partialString.utf8.allSatisfy { $0 >= UInt8(ascii: "0") && $0 <= UInt8(ascii: "9") }
    }
}

/// Keeps the dialog's limit field, stepper and action buttons in step: the
/// arrows step from the limit typed, as upstream's spin control reads its edit.
@MainActor final class NativeMemoryControls: NSObject, NSTextFieldDelegate {
    let save: NSButton, limit: NSTextField, stepper: NSStepper, allow: NSButton, skip: NSButton
    init(save: NSButton, limit: NSTextField, stepper: NSStepper, allow: NSButton, skip: NSButton) {
        self.save = save
        self.limit = limit
        self.stepper = stepper
        self.allow = allow
        self.skip = skip
    }
    @objc func changed(_ sender: NSControl) {
        limit.isEnabled = save.state == .on
        stepper.isEnabled = save.state == .on
        if sender === stepper { limit.integerValue = stepper.integerValue }
        if sender === allow { skip.state = .off }
        if sender === skip { allow.state = .off }
    }
    /// A limit typed that the field takes (zpf_memory_limit_parse) moves the
    /// stepper there, within its range. Out of memory copying the few
    /// characters typed ends 7zpfm at the fatal exit (outOfMemoryExit).
    func controlTextDidChange(_ notification: Notification) {
        var value: Int64 = 0
        let text = limit.currentEditor()?.string ?? limit.stringValue
        let result = engineResult([text]) { zpf_memory_limit_parse($0[0], &value) }
        if result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        guard result == ZPFM_OK else { return }
        stepper.doubleValue = min(max(Double(value), stepper.minValue), stepper.maxValue)
    }
}

enum ProgressError: Error, CustomStringConvertible {
    case invalidInput, core(Int32)
    var description: String {
        switch self {
        case .invalidInput: L("Invalid progress input.")
        case .core(let code): L("Cannot prepare progress controls (%1).", resultText(Int64(code)))
        }
    }
}

@MainActor final class ProgressWindow: NSWindow {
    var onCancel: (() -> Void)?
    override func cancelOperation(_ sender: Any?) { onCancel?() }
    override func keyDown(with event: NSEvent) {
        if event.keyCode == 53 {
            onCancel?()
            return
        }
        super.keyDown(with: event)
    }
}

/// A message list whose Edit > Copy (Command-C) copies rows, as upstream's
/// Ctrl+C does (ProgressDialog2.cpp CopyToClipboard): the text copyRows gives
/// for the selected rows, or for every row when none is selected, put on
/// the pasteboard it is given.
@MainActor final class CopyingTableView: NSTableView {
    var copyRows: (([Int64], NSPasteboard) -> Void)?
    /// The general pasteboard; tests give one of their own.
    var pasteboard = NSPasteboard.general
    @objc func copy(_ sender: Any?) { copyRows?(selectedRowIndexes.map { Int64($0) }, pasteboard) }
    /// Copy is offered while there are rows to copy. AppKit asks on the main
    /// thread, where the rows are; the runtime may ask elsewhere, and is told no.
    override func responds(to selector: Selector!) -> Bool {
        guard selector == #selector(copy(_:)) else { return super.responds(to: selector) }
        return Thread.isMainThread && MainActor.assumeIsolated { copyRows != nil && numberOfRows > 0 }
    }
    /// Right to left, the rows' start (the list's right) is brought into
    /// view once the list is laid out as wide as its columns
    /// (DiagnosticTable.fit): AppKit widens it, and lays its columns out
    /// right to left, only as it lays the window out (a window not yet
    /// shown included), and that layout leaves the list scrolled to its
    /// left, the rows' end. It scrolls sideways only.
    var startPending = false
    override func layout() {
        super.layout()
        guard startPending, visibleRect.width > 0, bounds.width >= tableColumns.reduce(0, { $0 + $1.width })
        else { return }
        startPending = false
        scroll(NSPoint(x: bounds.maxX - visibleRect.width, y: visibleRect.minY))
    }
}

@MainActor final class DiagnosticTable: NSObject, NSTableViewDataSource, NSTableViewDelegate {
    let table = CopyingTableView(), scroll = NSScrollView()
    let firstNumber: Int
    private(set) var rows: [String] = []
    /// The progress window's message numbers, one per row (zpf_progress_message_number):
    /// a message's first row has its number, its other rows none.
    private var numbers: [Int64] = []
    init(standalone: Bool) {
        firstNumber = standalone ? 0 : 1
        super.init()
        table.dataSource = self
        table.delegate = self
        table.allowsMultipleSelection = true
        table.allowsColumnReordering = false
        table.columnAutoresizingStyle = .lastColumnOnlyAutoresizingStyle
        for (name, title, width) in [("number", "", 45.0), ("message", L("Message"), 540.0)] {
            let column = NSTableColumn(identifier: NSUserInterfaceItemIdentifier(name))
            column.title = title
            column.width = width
            column.isEditable = false
            table.addTableColumn(column)
        }
        if !standalone { table.headerView = nil }
        table.setAccessibilityLabel(L("Diagnostic messages"))
        scroll.documentView = table
        scroll.hasVerticalScroller = true
        scroll.hasHorizontalScroller = true
    }
    /// The message column as wide as its widest message, as upstream's list
    /// (ProgressDialog2.cpp SetColumnWidthAuto) and Qt's and GTK's: never
    /// narrower, so each row shows whole and the list scrolls sideways past
    /// it, the column still filling a wider list, the rows' start in view.
    /// Each message is measured once, as it comes; from: the first row not
    /// yet measured.
    private let probe = NSTextField(labelWithString: "")
    private func fit(from: Int) {
        guard let column = table.tableColumn(withIdentifier: NSUserInterfaceItemIdentifier("message")) else {
            return
        }
        var widest = from == 0 ? 0 : column.minWidth
        for text in rows[from...] {
            probe.stringValue = text
            widest = max(widest, ceil(probe.cell?.cellSize.width ?? 0) + table.intercellSpacing.width)
        }
        // The width first, which widens the list with it: a minimum raised
        // past the width widens the column alone, the list staying as wide as
        // its view until that changes size, so a longer row arriving while
        // the window shows could not be scrolled to its end.
        let widened = column.width < widest
        if widened { column.width = widest }
        column.minWidth = widest
        guard widened else { return }
        // Right to left the rows begin at the list's right, which a wider
        // column leaves out of view: kept in view, as Qt's list keeps it,
        // once laid out (CopyingTableView.layout).
        if table.userInterfaceLayoutDirection == .rightToLeft {
            table.startPending = true
            table.needsLayout = true
        }
    }
    func setRows(_ values: [String], numbers: [Int64] = []) {
        guard rows != values || self.numbers != numbers else { return }
        let selected = table.selectedRowIndexes
        rows = values
        self.numbers = numbers
        fit(from: 0)
        table.reloadData()
        table.selectRowIndexes(
            selected.intersection(IndexSet(integersIn: 0..<rows.count)), byExtendingSelection: false)
    }
    /// Adds rows at the end; only they are read and laid out, so a list that
    /// grows one message at a time costs time in proportion to its length.
    func appendRows(_ values: [String], numbers: [Int64] = []) {
        guard !values.isEmpty else { return }
        let first = rows.count
        rows.append(contentsOf: values)
        self.numbers.append(contentsOf: numbers)
        fit(from: first)
        table.insertRows(at: IndexSet(integersIn: first..<rows.count), withAnimation: [])
    }
    func numberOfRows(in tableView: NSTableView) -> Int { rows.count }
    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let number =
            numbers.count == rows.count
            ? (numbers[row] > 0 ? String(numbers[row]) : "") : String(row + firstNumber)
        let text = tableColumn?.identifier.rawValue == "number" ? number : rows[row]
        let field = NSTextField(labelWithString: text)
        // A long path keeps its item's name in view, as Qt's list cuts it.
        field.lineBreakMode = .byTruncatingMiddle
        field.toolTip = text
        return field
    }
}

@MainActor final class MessagesController: NSWindowController, NSWindowDelegate {
    let messages = DiagnosticTable(standalone: true)
    let closeButton = NSButton(title: L("Close"), target: nil, action: nil)
    private var running = false
    init(rows: [String]) {
        let window = ProgressWindow(
            contentRect: NSRect(x: 0, y: 0, width: 680, height: 285),
            styleMask: [.titled, .closable, .resizable], backing: .buffered, defer: false)
        super.init(window: window)
        nativeSetWindowTitle(window, L("7-Zip: Diagnostic messages"))
        window.isReleasedWhenClosed = false
        window.minSize = NSSize(width: 400, height: 200)
        window.delegate = self
        window.onCancel = { [weak self] in self?.dismiss() }
        messages.setRows(rows)
        closeButton.target = self
        closeButton.action = #selector(dismiss)
        closeButton.keyEquivalent = "\r"
        PropertiesController.layout(window, messages.scroll, [closeButton])
    }
    required init?(coder: NSCoder) { fatalError("Use init(rows:)") }
    func run() {
        guard !running, let window else { return }
        running = true
        window.center()
        window.makeKeyAndOrderFront(nil)
        NSApp.runModal(for: window)
        running = false
        window.orderOut(nil)
    }
    @objc func dismiss() {
        if running { NSApp.stopModal() }
        window?.orderOut(nil)
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        dismiss()
        return false
    }
}

/// A list of names and values or a Test's summary box, in the core's words
/// (zpf_rows_copy_text): rows as part takes them, each a name and then its
/// value for ZPF_ROWS_COPY, one report for ZPF_ROWS_NAME and ZPF_ROWS_VALUE;
/// with the core's result (ZPFM_ERR_NO_MEM when it ran out of memory).
func rowsText(_ part: Int, _ rows: [String] = []) -> (text: String, result: Int64) {
    engineRead(rows) { text in
        text.withUnsafeBufferPointer { list in
            let count = Int64(part == Int(ZPF_ROWS_COPY) ? list.count / 2 : list.count)
            return coreTextResult { zpf_rows_copy_text(Int64(part), list.baseAddress, count, $0, $1, $2, $3) }
        }
    }
}

/// What a Test or hash shows once its window is done, as upstream shows it
/// (zpf_progress_results_shown): a Test's summary in an alert titled title,
/// a hash's "Checksum information" list, each report a name, a tab and its
/// value. Nothing for no reports.
@MainActor enum NativeResults {
    /// Shows a Test's summary, or why a hash's list cannot be shown;
    /// replaced by isolated tests.
    static var present: (NSAlert) -> Void = { _ = $0.runModalDeclining() }
    static func show(hash: Bool, title: String, reports: [String]) {
        guard !reports.isEmpty else { return }
        guard hash else {
            let alert = NSAlert()
            alert.window.identifier = NSUserInterfaceItemIdentifier("ZpfTestResults")
            alert.messageText = title
            alert.informativeText = reports.joined(separator: "\n")
            present(alert)
            return
        }
        // The list is sized by the items hashed and their names: a split that
        // fails (out of memory) shows no list, never a blank name or checksum
        // as a result, but its failure, and 7zpfm goes on.
        let split = ChecksumInformationController.split(reports)
        guard split.result == ZPFM_OK else {
            present(failureAlert(L("Checksum information"), split.result))
            return
        }
        ChecksumInformationController(rows: split.rows).run()
    }
}

/// An alert titled title saying code, a failure that left something
/// unshown (a progress window's row, a checksum list). Its words are small:
/// out of memory making them ends 7zpfm at the fatal exit (outOfMemoryExit);
/// any other failure says the core's English.
@MainActor func failureAlert(_ title: String, _ code: Int64) -> NSAlert {
    let words = coreTextResult { zpf_result_text(code, $0, $1, $2, $3) }
    if words.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
    let alert = NSAlert()
    alert.messageText = title
    alert.informativeText = words.result == ZPFM_OK ? words.text : String(cString: zpfm_strerror(code))
    return alert
}

/// A table that hands the Delete keys to its owner.
@MainActor final class DeletingTableView: NSTableView {
    var onDelete: (() -> Void)?
    override func keyDown(with event: NSEvent) {
        // Delete (backspace) and forward delete.
        if event.keyCode == 51 || event.keyCode == 117, let onDelete {
            onDelete()
            return
        }
        super.keyDown(with: event)
    }
}

/// Upstream's "Checksum information" (ListViewDialog): a name and a value on
/// each row. Copy takes the selected rows, each "name: value" and a line
/// break; Select All selects every row; Delete removes the selected rows.
@MainActor
final class ChecksumInformationController: NSWindowController, NSWindowDelegate,
    NSTableViewDataSource, NSTableViewDelegate
{
    let table = DeletingTableView(), scroll = NSScrollView()
    let okButton = NSButton(title: L("OK"), target: nil, action: nil)
    let cancelButton = NSButton(title: L("Cancel"), target: nil, action: nil)
    /// Each row's name and value, as the core splits each report.
    private(set) var rows: [(name: String, value: String)]
    private var running = false
    /// Each report's name and value as the core splits it, or no rows and
    /// the first split's failure (ZPFM_ERR_NO_MEM when it ran out of memory).
    static func split(_ reports: [String]) -> (rows: [(name: String, value: String)], result: Int64) {
        var rows: [(name: String, value: String)] = []
        for report in reports {
            let name = rowsText(Int(ZPF_ROWS_NAME), [report]), value = rowsText(Int(ZPF_ROWS_VALUE), [report])
            for part in [name, value] where part.result != ZPFM_OK { return ([], part.result) }
            rows.append((name.text, value.text))
        }
        return (rows, ZPFM_OK)
    }
    init(rows: [(name: String, value: String)]) {
        self.rows = rows
        let window = ProgressWindow(
            contentRect: NSRect(x: 0, y: 0, width: 680, height: 420),
            styleMask: [.titled, .closable, .resizable], backing: .buffered, defer: false)
        super.init(window: window)
        nativeSetWindowTitle(window, L("Checksum information"))
        window.isReleasedWhenClosed = false
        window.minSize = NSSize(width: 400, height: 200)
        window.delegate = self
        window.onCancel = { [weak self] in self?.dismiss() }
        for (name, width) in [("name", 260.0), ("value", 400.0)] {
            let column = NSTableColumn(identifier: NSUserInterfaceItemIdentifier(name))
            column.width = width
            column.isEditable = false
            table.addTableColumn(column)
        }
        table.headerView = nil
        table.allowsMultipleSelection = true
        table.columnAutoresizingStyle = .lastColumnOnlyAutoresizingStyle
        table.dataSource = self
        table.delegate = self
        table.setAccessibilityLabel(L("Checksum information"))
        scroll.documentView = table
        scroll.hasVerticalScroller = true
        scroll.hasHorizontalScroller = true
        table.onDelete = { [weak self] in self?.removeSelected() }
        okButton.target = self
        okButton.action = #selector(dismiss)
        okButton.keyEquivalent = "\r"
        cancelButton.target = self
        cancelButton.action = #selector(dismiss)
        cancelButton.keyEquivalent = "\u{1b}"
        PropertiesController.fit(table, rows)
        PropertiesController.layout(window, scroll, [cancelButton, okButton])
    }
    required init?(coder: NSCoder) { fatalError("Use init(rows:)") }
    /// Removes the selected rows, as upstream's Delete does.
    func removeSelected() {
        let selected = table.selectedRowIndexes
        guard !selected.isEmpty else { return }
        rows = rows.indices.filter { !selected.contains($0) }.map { rows[$0] }
        table.reloadData()
    }
    func numberOfRows(in tableView: NSTableView) -> Int { rows.count }
    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let text = tableColumn?.identifier.rawValue == "name" ? rows[row].name : rows[row].value
        // A value may be words ("9 bytes"): each on its own direction.
        let field = PropertiesController.cell(text, literal: false)
        field.lineBreakMode = .byTruncatingMiddle
        field.toolTip = text
        return field
    }
    /// The selected rows as upstream copies them (zpf_rows_copy_text), with
    /// the core's result.
    func copyText() -> (text: String, result: Int64) {
        rowsText(Int(ZPF_ROWS_COPY), table.selectedRowIndexes.flatMap { [rows[$0].name, rows[$0].value] })
    }
    @objc func copy(_ sender: Any?) {
        // Text that cannot be made (out of memory), or that the pasteboard
        // refuses, is said, not left uncopied in silence.
        let copied = copyText()
        let failure =
            copied.result == ZPFM_OK ? pasteboardCopy(copied.text, to: .general) : resultText(copied.result)
        guard let failure else { return }
        let alert = NSAlert()
        alert.messageText = L("Checksum information")
        alert.informativeText = failure
        alert.runModalDeclining()
    }
    func run() {
        guard !running, let window else { return }
        running = true
        window.center()
        window.makeKeyAndOrderFront(nil)
        NSApp.runModal(for: window)
        running = false
        window.orderOut(nil)
    }
    @objc func dismiss() {
        if running { NSApp.stopModal() }
        window?.orderOut(nil)
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        dismiss()
        return false
    }
}

/// Numeric contents must not participate in the grid's column sizing.
@MainActor private final class ProgressValue: NSTextField {
    override var intrinsicContentSize: NSSize {
        NSSize(width: NSView.noIntrinsicMetric, height: super.intrinsicContentSize.height)
    }
    /// The width its text needs whole.
    var textWidth: CGFloat { super.intrinsicContentSize.width }
}

/// Presentation only. The coordinator supplies active elapsed time and observes
/// paused/cancelled on the main actor. It calls finish only after worker acknowledgement.
@MainActor final class ProgressController: NSWindowController, NSWindowDelegate {
    private final class Model {
        let handle: OpaquePointer
        init() throws {
            var value: OpaquePointer?
            let code = zpf_progress_open(Int64(ZPF_PROGRESS_ABI_VERSION), &value)
            guard code == 0, let value else { throw ProgressError.core(code) }
            handle = value
        }
        deinit { zpf_progress_close(handle) }
    }
    private static let activeWork = NSHashTable<ProgressController>.weakObjects()
    static var hasActiveWork: Bool { activeWork.allObjects.contains { !$0.workFinished || $0.running } }
    private var workFinished = false
    private let dockLease = NativeDockLease()
    private var activity: OperationActivity? = OperationActivity()
    nonisolated let relay = ProgressRelay()
    /// What the operation's events show here (show).
    nonisolated let events = ProgressEvents()
    /// The operation's clock, for its worker.
    nonisolated let clock: OperationClock
    private let model: Model
    let scheduling: OperationSchedule
    let operation: String
    let labels: [NSTextField], values: [NSTextField]
    /// The least width of both value columns (refresh widens it).
    private var valueRoom: NSLayoutConstraint?
    let statistics: NSGridView
    /// The status, then the item on upstream's two lines (its folder, then its
    /// name), each shortened in its middle to the window's width.
    let status = NSTextField(labelWithString: ""), path = NSTextField(labelWithString: "")
    let name = NSTextField(labelWithString: "")
    private let determinateBar = NSProgressIndicator(), unknownBar = NSProgressIndicator()
    private let progressView = NSView()
    var bar: NSProgressIndicator { info.percent < 0 ? unknownBar : determinateBar }
    let messages = DiagnosticTable(standalone: false)
    /// Their words, states and the default are the core's (refresh).
    let background = NSButton(title: "", target: nil, action: nil)
    let pause = NSButton(title: "", target: nil, action: nil)
    let cancel = NSButton(title: "", target: nil, action: nil)
    private(set) var confirmation: NSAlert?
    private var running = false
    private var dismissed = false
    /// Shows the operation's title on the main window, or nil once its window
    /// has closed (zpf_progress_main_title_text).
    static var mainTitle: ((String?) -> Void)?
    private var deferredDismissal: Timer?
    /// Why the operation ended although nobody cancelled it, ZPFM_OK while
    /// it has not: out of memory in a row or an update this window could not
    /// keep (taken), or in the memory question's words. The worker stops at
    /// its next callback (OperationClock.fail); the finished window says it
    /// once and stays open until closed, its operation's result out of memory;
    /// an archive's open's window (navigation) leaves it to the open's pane.
    var failure: Int64 { clock.failure }
    /// The operation's result: code, its worker's, unless the window failed
    /// (failure), whose result it then is, never the cancel the worker saw.
    /// Taken once its rows are added, before finish.
    func outcome(_ code: Int64) -> Int64 { failure != ZPFM_OK ? failure : code }
    private var failureSaid = false
    /// Says the failure; replaced by isolated tests.
    static var present: (NSAlert) -> Void = { _ = $0.runModalDeclining() }

    init(operation: String, navigation: Bool = false) throws {
        self.operation = operation
        self.navigation = navigation
        let model = try Model()
        self.model = model
        clock = OperationClock(model: model, handle: zpf_progress_clock_of(model.handle))
        scheduling = OperationSchedule(clock: clock)
        let labels = (0..<Int(ZPF_P_FIELD_COUNT)).map {
            NSTextField(labelWithString: L(String(cString: zpf_progress_label(Int64($0)))))
        }
        let values: [NSTextField] = (0..<Int(ZPF_P_FIELD_COUNT)).map { _ in ProgressValue(labelWithString: "")
        }
        self.labels = labels
        self.values = values
        statistics = NSGridView(
            views: (0..<5).map { [labels[$0], values[$0], labels[$0 + 5], values[$0 + 5]] })
        let window = ProgressWindow(
            contentRect: NSRect(x: 0, y: 0, width: 680, height: 430),
            styleMask: [.titled, .closable, .resizable], backing: .buffered, defer: false)
        super.init(window: window)
        nativeLiteralField(path)
        nativeLiteralField(name)
        Self.activeWork.add(self)
        window.minSize = NSSize(width: 680, height: 430)
        window.isReleasedWhenClosed = false
        window.delegate = self
        window.onCancel = { [weak self] in self?.requestClose() }
        statistics.columnSpacing = 14
        statistics.rowSpacing = 6
        statistics.column(at: 0).xPlacement = .leading
        statistics.column(at: 1).xPlacement = .fill
        statistics.column(at: 2).xPlacement = .leading
        statistics.column(at: 3).xPlacement = .fill
        // Include currently hidden labels so availability changes cannot move
        // the columns. Values share the remaining width at every window size.
        statistics.column(at: 0).width = ceil(labels[0..<5].map { $0.intrinsicContentSize.width }.max()!)
        statistics.column(at: 2).width = ceil(labels[5..<10].map { $0.intrinsicContentSize.width }.max()!)
        values[0].widthAnchor.constraint(equalTo: values[5].widthAnchor).isActive = true
        for (i, field) in values.enumerated() {
            field.baseWritingDirection = .leftToRight
            field.alignment = .right
            field.lineBreakMode = .byTruncatingTail
            field.font = .monospacedDigitSystemFont(ofSize: NSFont.systemFontSize, weight: .regular)
            field.setAccessibilityLabel(labels[i].stringValue)
        }
        // The values' room, whatever the labels leave: a value as the core
        // usually words it (a time, a count of a count, a speed) whole, so
        // a window its labels fill grows; a longer one widens it (refresh).
        let room = ["00:00:00", "9999 / 9999", "9999 KB/s"].map { sample -> CGFloat in
            let probe = NSTextField(labelWithString: sample)
            probe.font = values[0].font
            return ceil(probe.intrinsicContentSize.width)
        }.max()!
        valueRoom = values[0].widthAnchor.constraint(greaterThanOrEqualToConstant: room)
        valueRoom?.isActive = true
        for line in [status, path, name] {
            line.lineBreakMode = .byTruncatingMiddle
            line.maximumNumberOfLines = 1
            line.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        }
        path.isSelectable = true
        name.isSelectable = true
        // As upstream's list: Command-C copies the rows (zpf_progress_messages_text).
        messages.table.copyRows = { [weak self] rows, pasteboard in
            guard let owner = self else { return }
            let handle = owner.model.handle
            let made = rows.withUnsafeBufferPointer { chosen in
                coreTextResult { _, _, out, capacity in
                    zpf_progress_messages_text(handle, chosen.baseAddress, Int64(chosen.count), out, capacity)
                }
            }
            // Text that cannot be made (out of memory), or that the
            // pasteboard refuses, is said, not left uncopied in silence.
            let failure =
                made.result == ZPFM_OK ? pasteboardCopy(made.text, to: pasteboard) : resultText(made.result)
            guard let failure else { return }
            let alert = NSAlert()
            alert.messageText = owner.operation
            alert.informativeText = failure
            alert.runModalDeclining()
        }
        // Separate native indicators avoid AppKit retaining an indeterminate
        // animation layer when an existing indicator switches to determinate.
        for indicator in [determinateBar, unknownBar] {
            indicator.style = .bar
            indicator.translatesAutoresizingMaskIntoConstraints = false
            indicator.toolTip = L("Known progress is also shown in the Dock; orange indicates pause.")
            progressView.addSubview(indicator)
            // The bar fills its 16-point row, within it: its own height (20)
            // would pass the row's edges; it draws the same.
            NSLayoutConstraint.activate([
                indicator.leadingAnchor.constraint(equalTo: progressView.leadingAnchor),
                indicator.trailingAnchor.constraint(equalTo: progressView.trailingAnchor),
                indicator.topAnchor.constraint(equalTo: progressView.topAnchor),
                indicator.bottomAnchor.constraint(equalTo: progressView.bottomAnchor)
            ])
        }
        determinateBar.isIndeterminate = false
        determinateBar.minValue = 0
        determinateBar.maxValue = 100
        unknownBar.isIndeterminate = true
        progressView.heightAnchor.constraint(equalToConstant: 16).isActive = true
        let buttons = NSStackView(views: [background, pause, cancel])
        buttons.spacing = 10
        for (button, action) in [
            (background, #selector(toggleBackground)), (pause, #selector(togglePause)),
            (cancel, #selector(requestClose))
        ] {
            button.target = self
            button.action = action
        }
        let content = window.contentView!
        for child in [statistics, status, path, name, progressView, messages.scroll, buttons] {
            child.translatesAutoresizingMaskIntoConstraints = false
            content.addSubview(child)
        }
        NSLayoutConstraint.activate([
            statistics.topAnchor.constraint(equalTo: content.topAnchor, constant: 16),
            statistics.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 16),
            statistics.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -16),
            status.topAnchor.constraint(equalTo: statistics.bottomAnchor, constant: 12),
            path.topAnchor.constraint(equalTo: status.bottomAnchor, constant: 6),
            name.topAnchor.constraint(equalTo: path.bottomAnchor, constant: 2),
            progressView.topAnchor.constraint(equalTo: name.bottomAnchor, constant: 10),
            messages.scroll.topAnchor.constraint(equalTo: progressView.bottomAnchor, constant: 10),
            messages.scroll.bottomAnchor.constraint(equalTo: buttons.topAnchor, constant: -12),
            messages.scroll.heightAnchor.constraint(greaterThanOrEqualToConstant: 70),
            buttons.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -16),
            buttons.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -16)
        ])
        for child in [status, path, name, progressView, messages.scroll] {
            child.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 16).isActive = true
            child.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -16).isActive = true
        }
        refresh()
        Self.opened?(self)
    }
    required init?(coder: NSCoder) { fatalError("Use init(operation:)") }
    var info: zpf_progress_info {
        var value = zpf_progress_info()
        _ = zpf_progress_get(model.handle, &value)
        return value
    }
    /// The model's result for a call whose texts could not become C strings:
    /// -2 for out of memory, -1 for any other refusal (a NUL).
    private static func refused(_ error: Error) -> Int32 {
        (error as? EngineError)?.code == ZPFM_ERR_NO_MEM ? -2 : -1
    }
    /// code, a model call's result, kept as the operation's failure when
    /// it is -2: the row or update it lost holds archive item paths, so out of
    /// memory there ends the operation, reported, never dropped
    /// with the operation going on.
    @discardableResult private func taken(_ code: Int32) -> Int32 {
        if code == -2 { clock.fail(ZPFM_ERR_NO_MEM) }
        return code
    }
    @discardableResult func update(_ value: zpf_progress_update, status: String, path: String) -> Int32 {
        // A direct main-actor update (such as a final snapshot) supersedes a pending worker one.
        if !relay.isDelivering { relay.discard() }
        var value = value
        let code: Int32
        do {
            code = try withEngineTexts([status, path]) { text in
                zpf_progress_update_set(model.handle, &value, text[0], text[1])
            }
        } catch {
            return taken(Self.refused(error))
        }
        taken(code)
        refresh()
        return code
    }
    /// What events holds, with value's counters (the sizes give only the
    /// unpacked and packed sizes: an operation's stages report them
    /// separately), and the messages listed since; then the window is
    /// refreshed.
    @discardableResult func show(_ value: zpf_progress_update) -> Int32 {
        if !relay.isDelivering { relay.discard() }
        let shown = events.take()
        var counted = value
        var code: Int32
        do {
            code = try withEngineTexts([shown.status, shown.item, shown.title]) { text in
                var set = zpf_progress_update_set(model.handle, &counted, text[0], text[1])
                if set == 0 { set = zpf_progress_title_name_set(model.handle, text[2]) }
                return set
            }
        } catch {
            code = Self.refused(error)
        }
        taken(code)
        if code == 0, let sizes = shown.sizes {
            code = taken(zpf_progress_compression_set(model.handle, sizes.input, sizes.output))
        }
        let listed = append(shown.messages)
        events.drop(listed.taken)
        if code == 0 { code = listed.code }
        refresh()
        return code
    }
    /// An operation's window (ZPF_OPERATION_*): its title and the rows it
    /// shows, as the core gives them (zpf_operation_title_text); method names
    /// a hash inside an archive.
    convenience init(titled operation: some BinaryInteger, method: String? = nil) throws {
        try self.init(operation: operationTitle(Int64(operation), method: method))
        var rows = Int64(ZPF_OPERATION_ROWS_COMPRESSION)
        _ = zpf_operation_title_text(Int64(operation), nil, &rows, nil, nil, nil, 0)
        if rows & Int64(ZPF_OPERATION_ROWS_COMPRESSION) == 0 { showCompressionInfo(false) }
    }
    /// Messages the events hold, listed now (at the end, before the result's);
    /// one the window cannot keep stays there with those after it.
    func listEvents() {
        let messages = events.take().messages
        guard !messages.isEmpty else { return }
        events.drop(append(messages).taken)
        refresh()
    }
    /// Upstream's ShowCompressionInfo (zpf_progress_compression_info_set).
    func showCompressionInfo(_ on: Bool) {
        _ = zpf_progress_compression_info_set(model.handle, on ? 1 : 0)
        refresh()
    }
    /// The rows the window lists.
    var messageRows: [String] { messages.rows }
    @discardableResult func addMessage(_ text: String) -> Int32 {
        addMessages([text])
    }
    /// A worker that could not start (startWorkerThread): its reason is the
    /// window's one row and the window is finished, as Qt's says it, once.
    /// A reason that cannot be worded for memory is the window's failure.
    func failToStart(_ code: Int64) {
        let reason = coreTextResult { zpf_result_text(code, $0, $1, $2, $3) }
        if reason.result == ZPFM_ERR_NO_MEM {
            clock.fail(ZPFM_ERR_NO_MEM)
        } else {
            addMessage(reason.text)
        }
        finish()
    }
    /// Adds each message, then refreshes once. The first failure is returned.
    @discardableResult func addMessages(_ texts: [String]) -> Int32 {
        let code = append(texts).code
        refresh()
        return code
    }
    /// Adds texts as rows, in order, up to the first the model cannot keep
    /// for memory (taken), which is not passed over; one C cannot take (a
    /// NUL) is. How many were taken (added or passed over), and the first
    /// failure.
    private func append(_ texts: [String]) -> (taken: Int, code: Int32) {
        var code: Int32 = 0
        for (index, text) in texts.enumerated() {
            let added: Int32
            do {
                added = try withEngineText(text) { zpf_progress_message_add(model.handle, $0) }
            } catch {
                added = Self.refused(error)
            }
            if code == 0 { code = added }
            if taken(added) == -2 { return (index, code) }
        }
        return (texts.count, code)
    }
    /// Told of each window as its operation has finished, as it then shows
    /// it (the scenario adapter's; none in the application).
    static var finished: ((ProgressController) -> Void)?
    /// Told of each window as it is made, before its operation starts (the
    /// scenario adapter's; none in the application).
    static var opened: ((ProgressController) -> Void)?
    /// The window of a navigation (an archive being opened), not of an
    /// operation run on items.
    var navigation = false
    @discardableResult func finish() -> Int32 {
        relay.deliver()
        let code = zpf_progress_finish(model.handle)
        workFinished = true
        activity = nil
        refresh()
        Self.finished?(self)
        return code
    }
    func refresh() {
        let state = info, schedule = scheduling.info
        relay.mirror(paused: state.paused != 0, cancelled: state.cancelled != 0)
        NativeDockProgress.shared.update(
            dockLease.id, percent: state.percent, paused: state.paused != 0, errors: state.messages > 0,
            ended: state.finished != 0 || state.cancelled != 0)
        for i in 0..<values.count {
            values[i].stringValue = String(cString: zpf_progress_value(model.handle, Int64(i)))
        }
        // Keep the completed and total counts together on the Files row.
        values[Int(ZPF_P_FILES)].stringValue += values[Int(ZPF_P_FILES_TOTAL)].stringValue
        // Which rows show, as upstream's window shows them: labels with blank
        // values while unknown (zpf_progress_field_shown).
        for i in 0..<values.count {
            let shown = zpf_progress_field_shown(model.handle, Int64(i)) == 1
            labels[i].isHidden = !shown
            values[i].isHidden = !shown
        }
        // A value longer than the room widens both value columns, and the
        // window with them, to show it whole; the room never narrows while
        // the window is open, so the columns move only then.
        let widest = values.compactMap { $0.isHidden ? nil : ($0 as? ProgressValue)?.textWidth }.max() ?? 0
        if let room = valueRoom, widest > room.constant { room.constant = ceil(widest) }
        for field in values { field.toolTip = field.stringValue }
        status.stringValue = String(cString: zpf_progress_status(model.handle))
        status.toolTip = status.stringValue
        let lines = String(cString: zpf_progress_path(model.handle)).split(
            separator: "\n", maxSplits: 1, omittingEmptySubsequences: false)
        path.stringValue = lines.first.map(String.init) ?? ""
        name.stringValue = lines.count > 1 ? String(lines[1]) : ""
        path.toolTip = path.stringValue + name.stringValue
        name.toolTip = path.toolTip
        unknownBar.stopAnimation(nil)
        unknownBar.isHidden = state.percent >= 0
        determinateBar.isHidden = state.percent < 0
        if state.percent < 0 && state.finished == 0 && window?.isVisible == true {
            unknownBar.startAnimation(nil)
        } else if state.percent >= 0 {
            determinateBar.doubleValue = Double(state.percent)
        }
        // The core's list only grows: read only the rows not yet shown.
        let shown = Int64(messages.rows.count)
        if state.messages < shown {
            messages.setRows(
                (0..<state.messages).map { String(cString: zpf_progress_message(model.handle, $0)) },
                numbers: (0..<state.messages).map { zpf_progress_message_number(model.handle, $0) })
        } else if state.messages > shown {
            messages.appendRows(
                (shown..<state.messages).map { String(cString: zpf_progress_message(model.handle, $0)) },
                numbers: (shown..<state.messages).map { zpf_progress_message_number(model.handle, $0) })
        }
        messages.scroll.isHidden = state.messages == 0
        // Upstream's title: "Paused", the percentage, "Background", the operation.
        let handle = model.handle, operation = operation, backgrounded: Int64 = schedule.state == 2 ? 1 : 0
        nativeSetWindowTitle(
            window,
            engineWords(operation) { name in
                coreText { zpf_progress_title_text(handle, name, backgrounded, $0, $1, $2, $3) }
            })
        if running {
            Self.mainTitle?(
                engineWords(operation) { name in
                    coreText { zpf_progress_main_title_text(handle, name, backgrounded, $0, $1, $2, $3) }
                })
        }
        // The buttons as upstream's window shows them (zpf_progress_buttons):
        // Background is the default while the operation runs, Close at the end.
        for (button, shown) in zip([background, pause, cancel], buttons(schedule)) {
            button.title = NativeLocalisation.caption(L(String(cString: shown.text)))
            button.isEnabled = shown.enabled != 0
            button.keyEquivalent = shown.preferred != 0 ? "\r" : ""
            button.isHidden = shown.shown == 0
        }
        background.toolTip =
            schedule.state < 0
            ? coreText { zpf_schedule_failure_text($0, $1, $2, $3) }
            : schedule.state == 0
                ? L("Background scheduling unavailable: no registered dedicated worker.")
                : L(
                    "macOS CPU scheduling: Background uses Mach precedence -10 for this operation and codec workers; Foreground restores precedence 0. I/O priority is unchanged."
                )
        // A failure (failure) is said once the operation has ended, in an
        // alert, not a row: rows are what the window could not keep. An
        // archive's open says it as its result, in its pane, as Qt's and
        // GTK's opens do (NavigationController): its window says nothing.
        let says = failure != ZPFM_OK && !navigation
        if says, state.finished != 0, !failureSaid {
            failureSaid = true
            Self.present(failureAlert(operation, failure))
        }
        // Closes with nothing listed, or after a confirmed cancel (core rule);
        // after a failure it says, not by itself, so it never closes in silence.
        if zpf_progress_closes(model.handle) != 0, !says || state.cancelled != 0 { dismiss() }
    }
    /// The window's buttons as the core gives them, none when it cannot.
    private func buttons(_ schedule: zpf_schedule_info) -> [zpf_progress_button] {
        var schedule = schedule
        var shown = [zpf_progress_button](repeating: zpf_progress_button(), count: Int(ZPF_P_BUTTON_COUNT))
        return zpf_progress_buttons(model.handle, &schedule, &shown) == 0 ? shown : []
    }
    @objc func togglePause() {
        _ = zpf_progress_pause(model.handle)
        refresh()
    }
    @objc func toggleBackground() {
        guard background.isEnabled else { return }
        scheduling.setBackground(scheduling.info.state == 1)
        refresh()
    }
    /// Cancel, Escape and the close button: the core's question while the
    /// operation runs, held while it asks; Close at the end (zpf_progress_buttons).
    @objc func requestClose() {
        let shown = buttons(scheduling.info)
        guard shown.count == Int(ZPF_P_BUTTON_COUNT), shown[Int(ZPF_P_BUTTON_CANCEL)].enabled != 0 else {
            return
        }
        guard let question = shown[Int(ZPF_P_BUTTON_CANCEL)].question else {
            dismiss()
            return
        }
        guard zpf_progress_cancel_begin(model.handle) == 0 else { return }
        let alert = NSAlert()
        alert.messageText = operation
        alert.informativeText = L(String(cString: question))
        for title in [L("Yes"), L("No"), L("Cancel")] { alert.addButton(withTitle: title) }
        alert.buttons[2].keyEquivalent = "\u{1b}"
        confirmation = alert
        refresh()
        let result = alert.runModal()
        _ = zpf_progress_cancel_resolve(model.handle, result == .alertFirstButtonReturn ? 1 : 0)
        confirmation = nil
        refresh()
    }
    private func dismiss() {
        guard !dismissed else { return }
        // A refresh worker can finish beneath an external-operation prompt.
        // stopModal always targets the innermost loop, not this controller.
        if running, NSApp.modalWindow !== window {
            guard deferredDismissal == nil else { return }
            let timer = Timer(timeInterval: 0.02, repeats: false) { [weak self] _ in
                MainActor.assumeIsolated {
                    self?.deferredDismissal = nil
                    self?.dismiss()
                }
            }
            deferredDismissal = timer
            RunLoop.main.add(timer, forMode: .common)
            RunLoop.main.add(timer, forMode: .modalPanel)
            return
        }
        deferredDismissal?.invalidate()
        deferredDismissal = nil
        dismissed = true
        if running { NSApp.stopModal() }
        window?.orderOut(nil)
    }
    func run() {
        guard !running, !dismissed, let window else { return }
        running = true
        window.center()
        window.makeKeyAndOrderFront(nil)
        refresh()
        NSApp.runModal(for: window)
        running = false
        Self.mainTitle?(nil)
        window.orderOut(nil)
    }
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        requestClose()
        return false
    }
}
