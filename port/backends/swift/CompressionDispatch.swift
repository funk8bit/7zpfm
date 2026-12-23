import AppKit
import CZpfm
import Zpfm

extension BrowserController {
    @objc func addItems() {
        // Readiness is checked again by the worker; later navigation cannot
        // retarget the plan, which reads the selection as it is made.
        // Items that cannot be read say why; nothing starts.
        guard let input = active.compressionInput() else { return }
        do {
            _ = try input.get()
            try addPlan("kMenuCmdID_Toolbar_Add", in: active, capture: NativeContextSource(active))
        } catch {
            sayAddFailure(error)
        }
    }
    func sayAddFailure(_ error: Error) {
        let alert = NSAlert()
        alert.messageText = L("Cannot add items to archive")
        alert.informativeText = errorText(error)
        alert.runModalDeclining()
    }
    /// Add's plan (zpf_command_plan), as the core gives it for every frontend:
    /// symbol's for pane's operated items, or a drop's (dropped: its paths, the
    /// folder the archive is proposed in, and the count and paths shown of
    /// this app's drag holding items hidden in collapsed folders). The dialog
    /// or upstream's defaults, Tree view's question, Compress and email's
    /// attachment, the run, the mail program and the pane listed again; what
    /// the plan says, in a box. capture: the selection the command was chosen
    /// for, checked again before the run.
    func addPlan(
        _ symbol: String, in pane: PaneController?, capture: NativeContextSource?,
        dropped: (paths: [String], folder: String, hidden: (count: Int64, shown: [String])?)? = nil
    ) throws {
        let plan: CommandPlan
        if let dropped {
            let index = pane.flatMap { pane in panes.firstIndex { $0 === pane } } ?? activeIndex
            plan = try CommandPlan(
                symbol, pane: index, here: nil, path: dropped.folder, there: nil, items: dropped.paths)
        } else {
            guard let pane else { return }
            plan = try commandPlan(symbol, in: pane)
        }
        // A drop's paths below the folder the plan names them from.
        let below = { (all: [String], folder: String) in
            all.map {
                String(
                    decoding: Array($0.utf8).dropFirst(folder == "/" ? 1 : folder.utf8.count + 1),
                    as: UTF8.self)
            }
        }
        // The items a run adds: the drop's, the pane's operated items, or with
        // Tree view's No the shown ones.
        let items = { (folder: String, shown: Bool) throws -> CompressionSource in
            if let dropped {
                return try CompressionSource(directory: folder, names: below(dropped.paths, folder))
            }
            guard let pane,
                let rows = shown
                    ? try pane.operated(ZPFM_SEL_OPERATED, .shown)
                    : try pane.folder?.selection(
                        ZPFM_SEL_OPERATED)
            else { throw SettingsFailure(message: L("Compression is unavailable for this selection.")) }
            return try CompressionSource(directory: folder, names: pane.operatedRows(rows).map(\.name))
        }
        var submitted: CompressionOperationController?
        var defaults: CompressionRequest?
        var quarantine: String?
        let handoff = MailHandoff()
        try follow(plan) { plan in
            let step = plan.step
            if step.kind == ZPF_PLAN_QUESTION && step.flags & ZPF_ADD_PLAN_DELETING != 0 {
                // Tree view's question, asked only before Delete files after
                // compression.
                guard let pane, submitted?.authorization.request.deleteSources == true else {
                    return (ZPF_PLAN_YES, nil)
                }
                switch pane.askHiddenItems("ZPF_ADD_DELETE_AFTER") {
                case .all?: return (ZPF_PLAN_YES, nil)
                case .shown?: return (ZPF_PLAN_NO, nil)
                case nil: return (ZPF_PLAN_CANCEL, nil)
                }
            }
            if step.kind == ZPF_PLAN_QUESTION {
                // In a box, as Qt's: a later error would replace the status line.
                let alert = NSAlert()
                alert.alertStyle = .warning
                alert.messageText = plan.title
                alert.informativeText = plan.text
                alert.runModalDeclining()
                return (ZPF_PLAN_OK, nil)
            }
            if step.kind == ZPF_PLAN_DIALOG && step.what == ZPF_ADD_PLAN_DEFAULTS {
                defaults = try quickCompression(plan)
                return (defaults == nil ? ZPF_PLAN_CANCEL : ZPF_PLAN_OK, nil)
            }
            if step.kind == ZPF_PLAN_DIALOG {
                // The machine's CPUs and memory are the core's to read; the
                // name proposed for 7z follows the format the dialog restores.
                let dialog = try CompressionController(archiveURL: fileURL(plan.path))
                dialog.email = step.flags & ZPF_ADD_PLAN_EMAIL != 0
                try dialog.configureSubmission(
                    source: items(plan.text, false),
                    singleFileName: step.flags & ZPF_ADD_PLAN_SINGLE != 0 ? plan.name : nil)
                nativeSetWindowTitle(dialog.window, plan.title)
                if let capture {
                    dialog.transformSubmission = { draft in
                        try capture.validateArchive()
                        return draft
                    }
                }
                if let dropped, let hidden = dropped.hidden {
                    // The drop's own question before Delete files after
                    // compression; No adds and deletes the shown ones.
                    dialog.reviseSource = { [weak pane] request, chosen in
                        guard request.deleteSources else { return chosen }
                        guard let pane,
                            let which = pane.askHiddenItems("ZPF_ADD_DELETE_AFTER", hidden: hidden.count),
                            which == .all || !hidden.shown.isEmpty
                        else { return nil }
                        return which == .all
                            ? chosen
                            : try CompressionSource(
                                directory: chosen.directory, names: below(hidden.shown, chosen.directory))
                    }
                }
                submitted = dialog.runSubmission()
                guard let submitted else { return (ZPF_PLAN_CANCEL, nil) }
                return (ZPF_PLAN_OK, submitted.authorization.request.destination)
            }
            guard step.kind == ZPF_PLAN_RUN else { return (ZPFM_OK, nil) }
            switch step.what {
            case ZPF_ADD_PLAN_ATTACH:
                // Made as upstream makes it in a temporary folder.
                do { return (ZPFM_OK, try NativeScratch.item("mail")) } catch {
                    return (ZPFM_ERR_WRITE, errorText(error))
                }
            case ZPF_ADD_PLAN_MAIL:
                // Handed out before the files were deleted: the mail program
                // has it, whatever the run returned after.
                if handoff.asked {
                    return handoff.failure.map { (ZPFM_ERR_NOT_FOUND, errorText($0)) } ?? (ZPFM_OK, nil)
                }
                guard step.flags & ZPF_ADD_PLAN_MADE != 0 else { return (ZPFM_ERR_NOT_FOUND, nil) }
                do {
                    try mailAttachment(plan.path, quarantine: quarantine)
                    return (ZPFM_OK, nil)
                } catch { return (ZPFM_ERR_NOT_FOUND, errorText(error)) }
            case ZPF_ADD_PLAN_DISCARD:
                do {
                    try NativeScratch.discard(plan.path)
                    return (ZPFM_OK, nil)
                } catch { return (ZPFM_ERR_WRITE, errorText(error)) }
            default: break
            }
            let operation: CompressionOperationController
            let path = plan.path
            do {
                guard var request = submitted?.authorization.request ?? defaults else {
                    throw EngineError(code: ZPFM_ERR_INTERNAL)
                }
                // The dialog's operation, unless the plan names other items
                // (Tree view's No) or another path (the attachment).
                if let submitted, step.flags & ZPF_ADD_PLAN_SHOWN == 0, request.destination == path {
                    operation = submitted
                } else {
                    request.destination = path
                    let source =
                        step.flags & ZPF_ADD_PLAN_SHOWN != 0
                        ? try items(plan.name, true)
                        : try submitted?.authorization.source ?? items(plan.name, false)
                    operation = try CompressionOperationController(
                        authorization: CompressionAuthorization(source: source, request: request))
                }
                try capture?.validateArchive()
                if step.flags & ZPF_ADD_PLAN_MAIL_FIRST != 0 {
                    // The run reads the attachment's quarantine, the inputs'
                    // as they are before the archive is made, under its
                    // window. The archive goes to the mail program before
                    // any file is deleted.
                    operation.beforeDelete = { [self] value in
                        handoff.asked = true
                        do {
                            try mailAttachment(path, quarantine: value)
                            return true
                        } catch {
                            handoff.failure = error
                            return false
                        }
                    }
                }
            } catch {
                sayAddFailure(error)
                return (ZPFM_ERR_INVALID_ARG, nil)
            }
            operation.run()
            quarantine = operation.quarantine
            return (operation.result ?? ZPFM_ERR_INTERNAL, nil)
        }
    }
}

/// Add to Archive for dropped files (absolute paths, of one folder or
/// several), the archive proposed in folder (nil: the first file's, never the
/// temporary folder: zpf_transfer_drop_folder), as upstream's
/// CompressDropFiles: each item stored under its own name, two of one name
/// refused. The pane the archive went into is listed again.
/// hidden: this app's drag holding selected items hidden in collapsed folders
/// (Tree view), their count and the paths of the items shown, asked about
/// before Delete files after compression.
@MainActor func addDroppedFiles(
    _ paths: [String], folder: String?, reload pane: PaneController?,
    hidden: (count: Int64, shown: [String])? = nil
) {
    guard let first = paths.first else { return }
    do {
        // The scratch store counts as the temporary folder: 7zpfm's own
        // archive items are dropped from an export there.
        let scratch = try? NativeScratch.defaultRoot()
        let placed = try withEngineTexts([folder, first, scratch]) { text in
            coreTextResult { _, _, out, capacity in
                zpf_transfer_drop_folder(text[0], text[1], text[2], out, capacity)
            }
        }
        guard placed.result == ZPFM_OK, !placed.text.isEmpty else {
            throw SettingsFailure(
                message: resultText(placed.result == ZPFM_OK ? ZPFM_ERR_INTERNAL : placed.result))
        }
        guard let browser = pane?.parent as? BrowserController else { return }
        try browser.addPlan(
            "kMenuCmdID_Toolbar_Add", in: pane, capture: nil, dropped: (paths, placed.text, hidden))
    } catch {
        let alert = NSAlert()
        alert.messageText = L("Cannot add items to archive")
        alert.informativeText = errorText(error)
        alert.runModalDeclining()
    }
}
