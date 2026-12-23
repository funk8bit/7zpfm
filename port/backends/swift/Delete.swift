import AppKit
import CZpfm
import Zpfm

enum DeleteMode: Sendable {
    case trash, permanent
    /// Shift deletes permanently; otherwise Options' "Use Trash" decides, a
    /// value that cannot be read leaving the Trash (zpf_delete_uses_trash).
    static func resolve(permanent: Bool) throws -> DeleteMode {
        zpf_delete_uses_trash(permanent ? 1 : 0) != 0 ? .trash : .permanent
    }
}

struct DeleteRequest: Sendable {
    let directory: String
    let names: [String]
    let mode: DeleteMode
    init(directory: String, names: [String], mode: DeleteMode, flat: Bool = false) throws {
        guard directory.hasPrefix("/"), isEngineText(directory), !names.isEmpty,
            Set(names).count == names.count,
            // An item may hold a '\', which the system allows: only typed names are refused one.
            try names.allSatisfy({ try NameRules.valid($0, flat ? ZPF_NAME_PATH : ZPF_NAME_COMPONENT) })
        else {
            throw SettingsFailure(message: L("Invalid filesystem deletion selection."))
        }
        self.directory = directory
        self.names = try RelativeOperationPath.topmost(names)
        self.mode = mode
    }
    /// What a move that threw gives the Trash run (zpf_trash_result): an engine
    /// failure's own result, out of memory included; any other failure, or a
    /// result that is not a failure, an internal one.
    static func trashResult(_ error: Error) -> Int64 {
        let code = (error as? EngineError)?.code ?? ZPFM_ERR_INTERNAL
        return code < 0 ? code : ZPFM_ERR_INTERNAL
    }
    // Both backends operate on literal leaf paths. Never resolve a selected link
    // to its target before handing it to Foundation or the no-follow core API.
    func execute(_ name: String) throws -> URL? {
        guard names.contains(name) else { throw SettingsFailure(message: L("Invalid deletion entry.")) }
        if mode == .trash {
            // The system's Trash takes the path: a Flat View item's folders
            // are walked first, never through a link.
            if name.contains("/") { _ = try RelativeOperationPath.containing(root: directory, name: name) }
            var destination: NSURL?
            let item = fileURL((directory as NSString).appendingPathComponent(name))
            do {
                try FileManager.default.trashItem(at: item, resultingItemURL: &destination)
            } catch {
                // The system's Trash takes no path it cannot take whole
                // (PATH_MAX, 1,024 bytes): said as the system says it.
                if item.path.utf8.count >= Int(PATH_MAX) {
                    throw SettingsFailure(message: systemErrorText(ENAMETOOLONG))
                }
                throw error
            }
            return destination as URL?
        }
        // Below the pane's folder, never through a link (zpf_mutate_path).
        var error: Int64 = 0
        let result = MutatePath.run(root: directory, operation: ZPFM_MUTATE_DELETE, name: name, error: &error)
        guard result == ZPFM_OK else { throw SettingsFailure(message: MutatePath.reason(result, error)) }
        return nil
    }
}

@MainActor final class DeleteController {
    let request: DeleteRequest
    nonisolated let progress: ProgressController
    private(set) var completed = 0
    private(set) var failure: String?
    /// The run's result: its worker's, or the window's failure (outcome).
    private(set) var result: Int64?
    var cancelled: Bool { result == ZPFM_ERR_ABORTED }
    private(set) var trashDestinations: [URL] = []
    /// Items left where they were, each with its reason; and whether a Cancel
    /// in the Trash question stopped the run.
    private(set) var skipped: [String] = []
    private(set) var trashStopped = false
    /// Asks about an item that could not be moved to the Trash (zpfm_trash.h),
    /// titled as the plan's run. Tests replace it.
    var trashQuestion: @MainActor (_ name: String, _ failure: String) -> (answer: Int64, all: Bool)
    /// Moves one item to the Trash (DeleteRequest.execute), on the worker:
    /// what it throws leaves the item where it was. Tests replace it.
    var trashMove: @Sendable (DeleteRequest, String) throws -> URL? = { try $0.execute($1) }
    private var started = false
    init(request: DeleteRequest, title: String = "") throws {
        self.request = request
        trashQuestion = { DeleteController.askTrash($0, $1, title: title) }
        progress = try ProgressController(titled: ZPF_OPERATION_DELETE)
        let limit = L(
            "Pause and Cancel take effect between selected items. A folder already in progress must finish first."
        )
        progress.pause.toolTip = limit
        progress.cancel.toolTip = limit
    }
    /// Upstream's question as Delete's plan words it (zpf_delete_question_text):
    /// one file, one folder or several items, worded for the Trash when the
    /// items go there, the folder and the names listed below it; No is the
    /// default (DIVERGENCES.md).
    static func confirmation(_ plan: CommandPlan, label: String) -> NSAlert {
        let alert = NSAlert()
        alert.messageText = plan.title
        alert.informativeText = plan.text
        alert.accessoryView = listedBelow(plan.path, label: label)
        // 7zFM's Yes, No and Cancel; Return is Yes for the Trash alone, and
        // Escape (Cancel) and window dismissal never authorize deletion. The
        // default is first (deletes).
        let yes = plan.step.flags & ZPF_DELETE_PLAN_YES != 0
        alert.addButton(withTitle: yes ? L("Yes") : L("No"))
        alert.addButton(withTitle: yes ? L("No") : L("Yes"))
        alert.addButton(withTitle: L("Cancel")).keyEquivalent = "\u{1b}"
        alert.layout()
        alert.buttons[0].keyEquivalent = "\r"
        alert.buttons[1].keyEquivalent = ""
        alert.window.defaultButtonCell = alert.buttons[0].cell as? NSButtonCell
        return alert
    }
    /// An item that could not be moved to the Trash, asked about as the
    /// desktop's file operation that upstream hands the selection to asks: Try
    /// Again, Skip or Cancel, and whether a Skip holds for the rest.
    static func askTrash(_ name: String, _ failure: String, title: String = "") -> (answer: Int64, all: Bool)
    {
        let alert = NSAlert()
        nativeSetWindowTitle(alert.window, title)
        alert.alertStyle = .warning
        alert.messageText = frontendText(ZPF_FRONTEND_TEXT_TRASH_FAILED, name)
        alert.informativeText = failure
        alert.addButton(withTitle: frontendText(ZPF_FRONTEND_TEXT_TRY_AGAIN))
        alert.addButton(withTitle: L("Skip"))
        alert.addButton(withTitle: L("Cancel")).keyEquivalent = "\u{1b}"
        alert.showsSuppressionButton = true
        alert.suppressionButton?.title = frontendText(ZPF_FRONTEND_TEXT_FOR_ALL_ITEMS)
        let response = alert.runModal()
        let all = alert.suppressionButton?.state == .on
        switch response {
        case .alertFirstButtonReturn: return (ZPF_TRASH_TRY_AGAIN, all)
        case .alertSecondButtonReturn: return (ZPF_TRASH_SKIP, all)
        default: return (ZPF_TRASH_CANCEL, all)
        }
    }
    func start() {
        guard !started else { return }
        started = true
        let request = request, schedule = progress.scheduling, move = trashMove
        let trash = request.mode == .trash
        let started = startWorkerThread { [self] in
            let worker = DeleteWorker(self, request, move)
            var code: Int64 = ZPFM_OK
            do {
                try schedule.withWorker { code = trash ? worker.trash(request) : worker.delete(request) }
            } catch {
                code = resultCode(error)
                worker.failures.list(errorText(error), failing: code, in: &worker.diagnostics)
            }
            let lines = worker.diagnostics, failures = worker.failures, done = worker.completed
            let moved = worker.destinations, left = worker.skipped, stopped = worker.stopped
            DispatchQueue.main.async { [self] in
                self.completed = done
                self.failure = trash || code >= ZPFM_OK || code == ZPFM_ERR_ABORTED ? nil : lines.last
                self.trashDestinations = moved
                self.skipped = left
                self.trashStopped = stopped
                // The item that stopped a permanent delete and each item left
                // where it was, with its reason; a failure the delete stopped at,
                // or one nothing listed explains, gets its own; nothing after a cancel.
                progress.addMessages(lines)
                if let line = failures.resultLine(code) { progress.addMessage(line) }
                result = progress.outcome(code)
                progress.finish()
            }
        }
        // A worker that cannot start ends the operation with its reason, once.
        if started != ZPFM_OK {
            failure = coreText { zpf_result_text(started, $0, $1, $2, $3) }
            progress.failToStart(started)
            result = progress.outcome(started)
        }
    }
    func run() {
        start()
        progress.run()
    }
}

/// A Delete's work on its thread: the permanent delete as the core runs it
/// (zpf_delete_items), or the Trash run (zpfm_trash.h), one item at a time,
/// Pause and Cancel between items.
private final class DeleteWorker: OperationWorker {
    unowned let owner: DeleteController
    let request: DeleteRequest
    let move: @Sendable (DeleteRequest, String) throws -> URL?
    var completed = 0
    var destinations: [URL] = []
    var skipped: [String] = []
    var stopped = false
    init(
        _ owner: DeleteController, _ request: DeleteRequest,
        _ move: @escaping @Sendable (DeleteRequest, String) throws -> URL?
    ) {
        self.owner = owner
        self.request = request
        self.move = move
        super.init(owner.progress)
    }
    /// Shows count of total and waits while paused; nonzero when cancelled.
    /// The status is the window's title unless given, as the desktop's file
    /// operation says.
    func progress(_ count: Int, of total: Int, path: String, status: String? = nil) -> Int64 {
        let elapsed = owner.progress.clock.elapsed
        owner.progress.relay.post { [owner] in
            owner.progress.update(
                zpf_progress_update(
                    total: -1, completed: -1, packed: -1, files: Int64(count), files_total: Int64(total),
                    elapsed_ms: elapsed), status: status ?? owner.progress.operation, path: path)
        }
        // Waits while paused, as upstream's CheckStop.
        return owner.progress.clock.wait()
    }
    /// The permanent delete's count (zpf_delete_items).
    override func engineProgress(_ total: Int64, _: Int64, _ done: Int64, _: Int64) -> Int64 {
        completed = Int(done)
        // Upstream's delete names neither a status nor an item (FSFolder.cpp).
        return progress(Int(done), of: Int(total), path: "", status: "")
    }
    override func event(_ kind: Int64, _ path: String, _ code: Int64) -> Int64 {
        failures.note(kind, path, code, in: &diagnostics) ?? ZPFM_OK
    }
    func delete(_ request: DeleteRequest) -> Int64 {
        var update = callbacks()
        return engineResult([request.directory] + request.names) { texts in
            let names = Array(texts.dropFirst())
            return zpf_delete_items(texts[0], names, Int64(names.count), &update)
        }
    }
    func trash(_ request: DeleteRequest) -> Int64 {
        var run = ZpfTrashRun()
        run.struct_size = Int64(MemoryLayout<ZpfTrashRun>.size)
        _ = zpf_trash_begin(&run, Int64(request.names.count))
        while zpf_trash_done(&run) == 0 {
            let name = request.names[Int(run.item)]
            if progress(completed, of: request.names.count, path: name) != ZPFM_OK { return ZPFM_ERR_ABORTED }
            do {
                if let destination = try move(request, name) { destinations.append(destination) }
                completed += 1
                _ = zpf_trash_result(&run, ZPFM_OK)
            } catch {
                // Out of memory, the core's or a Flat View folder walk's, ends
                // the run, reported, with nothing asked (zpfm_trash.h).
                let next = zpf_trash_result(&run, DeleteRequest.trashResult(error))
                if next < 0 { return next }
                let reason = (error as? SettingsFailure)?.message ?? errorText(error)
                // Each item left where it was is listed with its reason.
                guard next == ZPF_TRASH_ASK else {
                    skipped.append(name)
                    diagnostics.append(name + "\n" + reason)
                    continue
                }
                let (answer, all) = DispatchQueue.main.sync { [owner] in
                    MainActor.assumeIsolated { owner.trashQuestion(name, reason) }
                }
                if answer == ZPF_TRASH_SKIP {
                    skipped.append(name)
                    diagnostics.append(name + "\n" + reason)
                }
                _ = zpf_trash_answer(&run, answer, all ? 1 : 0)
            }
        }
        stopped = run.cancelled != 0
        // A Cancel in the question says nothing more, as a cancel; items left
        // where they were are not a failure of the run.
        return stopped ? ZPFM_ERR_ABORTED : ZPFM_OK
    }
}

extension BrowserController {
    /// The modifier keys held as a command is chosen, as upstream's
    /// IsKeyDown reads them (the scenario adapter holds its own).
    @MainActor static var heldModifiers: () -> NSEvent.ModifierFlags = { NSEvent.modifierFlags }
    /// As upstream's IDM_DELETE: Shift held as Delete is chosen (the menu or
    /// the toolbar button) deletes permanently.
    @objc func deleteItems() {
        deleteSelection(permanent: BrowserController.heldModifiers().contains(.shift))
    }
    @objc func permanentlyDeleteItems() { deleteSelection(permanent: true) }
    /// Delete as the core plans upstream's DeleteItems (zpf_command_plan): a
    /// refusal said, Tree view's question, the question with the folder and
    /// the names below it, the archive's delete, the Trash or a permanent
    /// delete, and the pane listed again.
    func deleteSelection(permanent: Bool) {
        let pane = active
        let flat = pane.pathNames, mutation = pane.archiveMutation
        do {
            try follow(try commandPlan(permanent ? "ZPF_PERMANENT_DELETE" : "IDM_DELETE", in: pane)) { plan in
                let archive = plan.step.what == ZPF_DELETE_PLAN_ARCHIVE
                switch plan.step.kind {
                case ZPF_PLAN_QUESTION where plan.step.flags & ZPF_DELETE_PLAN_HIDDEN != 0:
                    switch pane.askHiddenItems("IDM_DELETE") {
                    case .all?: return (ZPF_PLAN_YES, nil)
                    case .shown?: return (ZPF_PLAN_NO, nil)
                    case nil: return (ZPF_PLAN_CANCEL, nil)
                    }
                case ZPF_PLAN_QUESTION where plan.step.flags & ZPF_DELETE_PLAN_CONFIRM != 0:
                    let label =
                        mutation == nil ? L("Selected filesystem paths") : L("Selected archive members")
                    let yes = plan.step.flags & ZPF_DELETE_PLAN_YES != 0
                    switch DeleteController.confirmation(plan, label: label).runModal() {
                    case .alertFirstButtonReturn: return (yes ? ZPF_PLAN_YES : ZPF_PLAN_NO, nil)
                    case .alertSecondButtonReturn: return (yes ? ZPF_PLAN_NO : ZPF_PLAN_YES, nil)
                    default: return (ZPF_PLAN_CANCEL, nil)
                    }
                case ZPF_PLAN_QUESTION:
                    return (planMessage(plan), nil)
                default:
                    if archive {
                        guard let mutation else { throw EngineError(code: ZPFM_ERR_CHANGED) }
                        // Never recapture and retry a stale source under the same consent.
                        let controller = try ArchiveEditController(
                            request: ArchiveEditRequest(
                                identity: mutation, .delete(source: plan.path, names: plan.items)))
                        controller.run()
                        return (controller.result ?? ZPFM_ERR_INTERNAL, nil)
                    }
                    let request = try DeleteRequest(
                        directory: plan.path, names: plan.items,
                        mode: plan.step.what == ZPF_DELETE_PLAN_TRASH ? .trash : .permanent, flat: flat)
                    let controller = try DeleteController(request: request, title: plan.title)
                    controller.run()
                    // Failure/cancellation can follow completed entries or partial
                    // recursion: the pane is listed again whatever the result.
                    return (controller.result ?? ZPFM_ERR_INTERNAL, nil)
                }
            }
        } catch {
            let alert = NSAlert()
            alert.messageText = L("Cannot delete items")
            alert.informativeText = errorText(error)
            alert.runModalDeclining()
        }
    }
}
