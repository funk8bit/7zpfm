import AppKit
import CZpfm
import Zpfm

/// Its window counts sizes only and shows each item the update is at; each
/// failure the update names is listed, as Qt's window lists it, once the
/// update ends.
private final class ArchiveLevelWorker: OperationWorker {
    init(_ owner: ArchiveLevelUpdateController) {
        super.init(owner.progress, countsFiles: false, lists: false) { [owner] in owner.passwordPrompt() }
    }
    /// The level's copy written into its parent, or with folder, a recovery
    /// item, kept there: its result and the kept copy's new path.
    func execute(_ identity: ArchiveReadIdentity, keepingIn folder: String?) -> (Int64, String?) {
        let initial = progress()
        guard initial == ZPFM_OK else { return (initial, nil) }
        var callbacks = self.callbacks()
        guard let folder else { return (identity.updateParent(callbacks: &callbacks), nil) }
        return identity.keep(in: folder, callbacks: &callbacks.read)
    }
}

/// Writes a nested level's copy into its parent, with progress; or, with
/// keepingIn, keeps the copy in that recovery item after a failed update,
/// off the main thread, as onto another filesystem the archive is copied
/// whole. A keep that fails lists nothing: the plan says where the copy is.
@MainActor final class ArchiveLevelUpdateController {
    let identity: ArchiveReadIdentity
    let name: String
    let keepingIn: String?
    nonisolated let progress: ProgressController
    private(set) var result: Int64?
    private(set) var kept: String?
    private var started = false
    var passwordPrompt: @MainActor () -> String? = VerifyController.askPassword
    init(identity: ArchiveReadIdentity, name: String, keepingIn: String? = nil) throws {
        self.identity = identity
        self.name = name
        self.keepingIn = keepingIn
        progress = try ProgressController(operation: externalText(ZPF_EXTERNAL_TEXT_UPDATE_TITLE))
    }
    func run() {
        guard !started else { return }
        started = true
        let identity = identity, folder = keepingIn, schedule = progress.scheduling
        let started = startWorkerThread { [self] in
            let worker = ArchiveLevelWorker(self)
            var code: Int64, path: String?
            do {
                (code, path) = try schedule.withWorker {
                    progress.events.observing { worker.execute(identity, keepingIn: folder) }
                }
            } catch {
                code = resultCode(error)
                worker.failures.list(errorText(error), failing: code, in: &worker.diagnostics)
            }
            let lines = folder == nil ? worker.diagnostics : [], failures = worker.failures
            let done = code, moved = path
            DispatchQueue.main.async { [self] in
                kept = moved
                progress.addMessages(lines)
                // A cancel says nothing, as upstream's does.
                if folder == nil, let line = failures.resultLine(done) { progress.addMessage(line) }
                result = progress.outcome(done)
                progress.finish()
            }
        }
        // A worker that cannot start ends the operation with its reason, once.
        if started != ZPFM_OK {
            progress.failToStart(started)
            result = progress.outcome(started)
        }
        progress.run()
    }
}

/// What upstream's panel shows after it opens an archive with a level it could
/// not open, such as a member that is not of the type its name says
/// (PanelItemOpen.cpp): an error box, as plain text. Tests read it themselves.
@MainActor enum NativeOpenErrors {
    static var show: (String) -> Void = { text in
        let alert = NSAlert()
        alert.alertStyle = .critical
        alert.messageText = text
        alert.addButton(withTitle: L("OK"))
        alert.runModalDeclining()
    }
}

/// Leaving nested archives, as the core plans upstream's
/// OpenParentArchiveFolder (zpf_route_leave_plan): the question about each
/// changed level, Yes and No only, as upstream's Cancel also leaves it; the
/// update into the level above in its window; a recovery item for a copy
/// whose update failed, which the plan keeps and names, with why no item was
/// made and an item that could not be removed.
@MainActor enum NativeArchiveLevels {
    /// Answers the question; true updates. Tests answer it themselves.
    static var ask: (NSAlert) -> Bool = { $0.runModal() == .alertFirstButtonReturn }
    static var report: (NSAlert) -> Void = { _ = $0.runModalDeclining() }
    /// The tests' seam, nil in the application: the plan fails with this
    /// result before its first question, as out of memory reading a level
    /// would.
    static var planFailure: Int64?
    /// The count innermost levels route leaves; a plan that cannot go on
    /// (out of memory) throws.
    static func leave(_ route: Route, count: Int) throws {
        if let planFailure { throw EngineError(code: planFailure) }
        let plan = try CommandPlan(leaving: route, count: count)
        while plan.step.kind != ZPF_PLAN_DONE {
            var outcome: (Int64, String?) = (ZPFM_OK, nil)
            if plan.step.kind == ZPF_PLAN_QUESTION && plan.step.what == ZPF_PLAN_ASK_OK {
                let failure = NSAlert()
                failure.alertStyle = .critical
                failure.messageText = plan.title
                failure.informativeText = plan.text
                report(failure)
                outcome.0 = ZPF_PLAN_OK
            } else if plan.step.kind == ZPF_PLAN_QUESTION {
                let alert = NSAlert()
                alert.messageText = plan.title
                alert.informativeText = plan.text
                alert.addButton(withTitle: L("Yes"))
                alert.addButton(withTitle: L("No"))
                outcome.0 = ask(alert) ? ZPF_PLAN_YES : ZPF_PLAN_NO
            } else if plan.step.what == ZPF_LEAVE_PLAN_RECOVERY {
                // Delete Temporary Files lists it; the plan says where the copy
                // went, or why no item was made (out of memory: its fatal exit).
                do { outcome.1 = try NativeScratch.item("recovery") } catch {
                    outcome = ((error as? EngineError)?.code ?? ZPFM_ERR_WRITE, errorText(error))
                }
            } else if plan.step.what == ZPF_LEAVE_PLAN_DISCARD {
                // One that cannot be removed stays in the store: the plan says so.
                do { try NativeScratch.discard(plan.path) } catch {
                    outcome = ((error as? EngineError)?.code ?? ZPFM_ERR_WRITE, errorText(error))
                }
            } else if plan.step.what == ZPF_LEAVE_PLAN_KEEP {
                outcome = update(route, plan, keepingIn: plan.path)
            } else {
                outcome = update(route, plan)
            }
            try plan.next(outcome.0, outcome.1)
        }
    }
    /// The level the plan names written into the one above as its copy now
    /// is; one that cannot start gives why. With keepingIn, the level's copy
    /// kept in that recovery item on the worker, its new path given.
    private static func update(_ route: Route, _ plan: CommandPlan, keepingIn folder: String? = nil)
        -> (Int64, String?)
    {
        do {
            guard let level = try route.level(Int(plan.step.flags)).identity else {
                return (ZPFM_ERR_INTERNAL, resultText(ZPFM_ERR_INTERNAL))
            }
            let controller = try ArchiveLevelUpdateController(
                identity: folder == nil ? try level.current() : level, name: plan.name, keepingIn: folder)
            controller.run()
            return (controller.result ?? ZPFM_ERR_INTERNAL, controller.kept)
        } catch {
            return ((error as? EngineError)?.code ?? ZPFM_ERR_INTERNAL, errorText(error))
        }
    }
}
