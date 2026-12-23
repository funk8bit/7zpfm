import AppKit
import CZpfm
import Zpfm

/// Both inputs are captured before staging starts. Archive snapshots use the
/// same private staging worker as View/Edit, but Diff never invokes writeback.
@MainActor final class ArchiveDiffController {
    let request: DiffRequest
    let prompts = ArchiveExternalPrompts()
    private(set) var staged: [(request: ArchiveExternalRequest, file: ArchiveExternalFile)] = []
    private(set) var finished = false
    private var started = false
    var willStage: (() -> Void)?
    var confirmation: NSAlert? { prompts.confirmation }
    init(request: DiffRequest) { self.request = request }

    func run() throws {
        guard !started else { return }
        started = true
        guard request.inputs.count == 2, request.hasArchives else {
            finished = true
            throw SettingsFailure(
                message: L("Choose two Diff inputs, including at least one archive member."))
        }
        do {
            // Validate configuration before extracting, and retain it throughout
            // modal work. A later settings edit cannot change this invocation.
            let configuration = try DiffRequest.configuration()
            // A name on disk is checked before anything is staged.
            for input in request.inputs where input.identity == nil { _ = try input.path() }
            var inputs: [DiffRequest.Input] = []
            for input in request.inputs {
                guard let identity = input.identity else {
                    inputs.append(input)
                    continue
                }
                let captured = try ArchiveExternalRequest(
                    identity: identity, source: input.directory,
                    name: input.name, edit: false)
                let operation = try ArchiveExternalOperation(request: captured, action: .stage)
                willStage?()
                operation.run()
                guard operation.result == ZPFM_OK, let file = operation.file else {
                    // Its window said why; no program received the earlier copy.
                    discardAll()
                    finished = true
                    return
                }
                staged.append((captured, file))
                inputs.append(.init(directory: file.directory, name: file.leaf))
            }
            try DiffRequest(inputs: inputs).launch(configuration: configuration) { [self] end in
                if let failure = end.failure {
                    discardAll()
                    show(externalText(ZPF_EXTERNAL_TEXT_CANNOT_START) + "\n" + failure)
                    finished = true
                    return
                }
                finishExternalUse(elapsed: end.elapsed)
            }
        } catch {
            finished = true
            if staged.isEmpty { throw error }
            // A program that does not start leaves no copy, as upstream's.
            discardAll()
            show(externalText(ZPF_EXTERNAL_TEXT_CANNOT_START) + "\n" + errorText(error))
        }
    }
    /// Discards the copies no program received, saying a failure.
    private func discardAll() {
        var kept: [(request: ArchiveExternalRequest, file: ArchiveExternalFile)] = []
        for item in staged {
            do { try item.file.discard() } catch {
                kept.append(item)
                show(errorText(error))
            }
        }
        staged = kept
    }
    private func show(_ message: String) {
        let alert = NSAlert()
        alert.messageText = externalText(ZPF_EXTERNAL_TEXT_DIFF_TITLE)
        alert.informativeText = message
        prompts.show(alert)
    }
    /// Once the tool has ended, as the core plans Diff's copies
    /// (ZPF_EXTERNAL_PLAN_DIFF): the notice, each copy read back, a change
    /// asked about, nothing written back, and each copy read removed or kept.
    private func finishExternalUse(elapsed: Int64) {
        defer { finished = true }
        do {
            let plan = try CommandPlan(
                "ZPF_EXTERNAL", pane: 0, here: nil, path: "", there: nil, items: staged.map { $0.file.path },
                flags: ZPF_EXTERNAL_PLAN_DIFF, result: elapsed)
            while plan.step.kind != ZPF_PLAN_DONE {
                var outcome: (Int64, String?) = (ZPFM_OK, nil)
                let item = staged.first { $0.file.path == plan.path }
                if plan.step.kind == ZPF_PLAN_DIALOG && plan.step.what == ZPF_EXTERNAL_PLAN_MODIFIED {
                    let choice = prompts.choice(
                        title: plan.title, message: plan.text,
                        actions: [externalText(ZPF_EXTERNAL_TEXT_KEEP), plan.name])
                    outcome.0 = choice == 1 ? ZPF_PLAN_OK : ZPF_PLAN_CANCEL
                } else if plan.step.kind == ZPF_PLAN_DIALOG {
                    let answer = prompts.notice(
                        title: plan.title, message: plan.text, finished: plan.name,
                        check: plan.step.flags & ZPF_EXTERNAL_PLAN_SHOW_AGAIN != 0)
                    outcome = (answer.done ? ZPF_PLAN_OK : ZPF_PLAN_CANCEL, answer.cleared ? "hidden" : nil)
                } else if plan.step.kind == ZPF_PLAN_QUESTION {
                    show(plan.text)
                } else if let item, plan.step.what == ZPF_EXTERNAL_PLAN_CHECK {
                    let inspect = try ArchiveExternalOperation(
                        request: item.request, action: .inspect(item.file, kept: plan.text))
                    inspect.run()
                    let result = inspect.result ?? ZPFM_ERR_INTERNAL
                    outcome.0 = result == ZPFM_OK ? inspect.state ?? ZPFM_ERR_INTERNAL : result
                } else if let item {
                    let removed = item.file.removed()
                    if removed.code == ZPFM_OK { staged.removeAll { $0.file === item.file } }
                    outcome = (removed.code, removed.message)
                }
                try plan.next(outcome.0, outcome.1)
            }
        } catch { show(errorText(error)) }
    }
}
