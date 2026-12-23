import AppKit
import CZpfm
import Zpfm

/// The C callbacks run synchronously on this dedicated worker, the progress and
/// size reports from coders' threads too (its state under guarded). Borrowed
/// strings are copied before delivery to the main actor; no dialog/model crosses
/// threads.
private final class CompressionWorker: OperationWorker {
    let owner: CompressionOperationController
    /// Compress and email: given the attachment's quarantine, the archive
    /// handed to the mail program before any file is deleted (Delete files
    /// after compression); false keeps every file.
    let handOut: (@MainActor @Sendable (String?) -> Bool)?
    /// Compress and email: the attachment's quarantine, read before the
    /// archive is made.
    var quarantine: String?
    init(_ owner: CompressionOperationController, handOut: (@MainActor @Sendable (String?) -> Bool)?) {
        self.owner = owner
        self.handOut = handOut
        super.init(owner.progress) { [owner] in owner.passwordPrompt() }
    }
    /// The run's last step before anything is deleted (before_delete), on
    /// the main thread as a question is asked.
    func beforeDelete() -> Int64 {
        guard let handOut else { return 0 }
        let value = quarantine
        let handed = DispatchQueue.main.sync { [owner] in
            MainActor.assumeIsolated {
                owner.progress.relay.deliver()
                return handOut(value)
            }
        }
        return handed ? 0 : 1
    }
    override func event(_ kind: Int64, _ value: String, _ code: Int64) -> Int64 {
        // Publication cannot be cancelled retroactively.
        if kind == ZPFM_UPDATE_COMMITTED { return ZPFM_OK }
        // The status, the item and the archive an event shows, in upstream's
        // words, and each event in the core's words, as every progress window
        // lists it.
        if let answer = note(kind, value, code) { return answer }
        switch kind {
        case ZPF_ARCHIVE_SINGLE_FILE_REQUIRED, ZPF_ARCHIVE_VOLUME_INCOMPLETE, ZPF_ARCHIVE_SOURCE_RETAINED:
            return ZPFM_OK
        default: break
        }
        return progress()
    }
    func execute(_ authorization: CompressionAuthorization) -> Int64 {
        let ready = progress()
        guard ready == ZPFM_OK else { return ready }
        do {
            if handOut != nil {
                // Compress and email: the attachment's quarantine is the
                // inputs' as they are before the archive is made (Delete
                // files after compression removes them), read here under the
                // window, as upstream's Add reads its sources on its update
                // thread; Cancel and Pause take effect between the entries a
                // folder's walk reads. An input whose value cannot be read
                // stops the run before anything is made; a cancel says nothing.
                let source = authorization.source, clock = window.clock
                do {
                    quarantine = try NativeQuarantine.value(
                        directory: source.directory, names: source.names,
                        cancelled: { clock.wait() != ZPFM_OK })
                } catch let error as EngineError where error.code == ZPFM_ERR_ABORTED { return error.code }
            }
            let user = Unmanaged.passUnretained(self).toOpaque()
            var callbacks = self.callbacks()
            return try authorization.source.withInputs { source, names, count in
                try authorization.withEngineOptions { options, advanced, mode, sizes in
                    var options = options, advanced = advanced
                    var policy = authorization.request.linkPolicy
                    if handOut != nil {
                        advanced.before_delete = { user, _ in
                            Unmanaged<CompressionWorker>.fromOpaque(user!).takeUnretainedValue()
                                .beforeDelete()
                        }
                        advanced.before_delete_user = user
                    }
                    return engineResult([authorization.request.destination]) { text in
                        let destination = text[0]
                        return zpf_archive_run_advanced_progress(
                            source, destination, names, count, &options, &policy,
                            mode, sizes, &advanced, &callbacks, user,
                            { user, borrowed in
                                guard let user, let borrowed else { return ZPFM_ERR_INVALID_ARG }
                                let worker = Unmanaged<CompressionWorker>.fromOpaque(user)
                                    .takeUnretainedValue()
                                // Only the sizes, as Qt's observer: it may come from a
                                // coder's thread.
                                worker.owner.progress.events.observe(borrowed.pointee)
                                return worker.owner.progress.clock.wait() == ZPFM_OK ? 0 : 1
                            })
                    }
                }
            }
        } catch {
            // The reason, and the result it stands for (out of memory too: the
            // source list's copies, sized by the selection, end the Add).
            let code = resultCode(error)
            failures.list(errorText(error), failing: code, in: &diagnostics)
            return code
        }
    }
}

/// An unstarted worker consumes only captured consent. Submission must commit
/// preferences separately after validation, then run and refresh both panes on
/// every result. Filesystem identities are reopened at execution, not retained.
@MainActor final class CompressionOperationController {
    let authorization: CompressionAuthorization
    nonisolated let progress: ProgressController
    private(set) var result: Int64?
    private(set) var diagnostics: [String] = []
    private var started = false
    var passwordPrompt: @MainActor () -> String? = VerifyController.askPassword
    /// Compress and email: the run reads the attachment's quarantine first,
    /// and asks this, given it, once the archive is made, before any file is
    /// deleted: whether the archive reached the mail program.
    var beforeDelete: (@MainActor @Sendable (String?) -> Bool)?
    /// Compress and email: the attachment's quarantine the run read, nil
    /// for none.
    private(set) var quarantine: String?
    init(authorization: CompressionAuthorization) throws {
        self.authorization = authorization
        progress = try ProgressController(titled: ZPF_OPERATION_COMPRESS)
    }
    func start() {
        guard !started else { return }
        started = true
        let authorization = authorization, schedule = progress.scheduling, handOut = beforeDelete
        let started = startWorkerThread { [self] in
            let worker = CompressionWorker(self, handOut: handOut)
            let code: Int64
            do { code = try schedule.withWorker { worker.execute(authorization) } } catch {
                code = resultCode(error)
                worker.failures.list(errorText(error), failing: code, in: &worker.diagnostics)
            }
            let messages = worker.diagnostics, failures = worker.failures, shown = worker.shown
            let value = worker.quarantine
            DispatchQueue.main.async { [self] in
                diagnostics = messages
                quarantine = value
                // As upstream's: the rows say what was left out; a failure the
                // Add stopped at, or one nothing listed explains, gets its reason.
                if let line = failures.resultLine(code) { diagnostics.append(line) }
                progress.listEvents()
                progress.addMessages(Array(diagnostics[shown...]))
                result = progress.outcome(code)
                // withWorker has left; publish all diagnostics before acknowledgement.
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
