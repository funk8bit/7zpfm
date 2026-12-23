import AppKit
import CZpfm
import Zpfm

/// What OK has checked and asked, for these owned values only, never a later
/// dialog draft. No filesystem identity is retained: the core reopens and
/// checks the inputs and the destination when it runs. Keep this (including its
/// password) only for the operation lifetime.
struct CompressionAuthorization: Sendable {
    let source: CompressionSource
    let request: CompressionRequest

    func withEngineOptions<T>(
        _ body: (ZpfArchiveOptions, ZpfArchiveAdvanced, Int64, UnsafePointer<CChar>?) throws -> T
    ) throws -> T {
        try request.withEngineOptions(body)
    }
}

/// OK's checks and questions, in the core's order (upstream's, then 7zpfm's
/// own): a refusal says why and keeps the dialog open, and so does a question
/// answered anything but Yes, as upstream's small-volume question.
@MainActor final class CompressionConsent {
    let model: CompressionModel
    let draft: CompressionModel.Draft
    private(set) var confirmation: NSAlert?
    private(set) var currentCheck: Int64?
    private var running = false

    init(model: CompressionModel, draft: CompressionModel.Draft) {
        self.model = model
        self.draft = draft
    }

    /// A refusal has OK; a question Yes and No (and Cancel), its default first.
    func alert(for step: CompressionModel.Step) -> NSAlert {
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = step.title
        alert.informativeText = step.message
        if step.kind == ZPF_COMPRESS_REFUSE {
            alert.addButton(withTitle: L("OK"))
            return alert
        }
        for title in step.yes ? [L("Yes"), L("No")] : [L("No"), L("Yes")] {
            alert.addButton(withTitle: title)
        }
        if step.cancel { alert.addButton(withTitle: L("Cancel")) }
        return alert
    }

    /// Return and Enter press the default button (the first, or the one whose
    /// key equivalent Return is) and Escape declines, scoped to this alert:
    /// AppKit gives Escape only to a button named Cancel, and its default cell
    /// alone does not reliably take Return.
    private func present(_ alert: NSAlert) -> NSApplication.ModalResponse {
        let preset = alert.buttons.first(where: { $0.keyEquivalent == "\r" }) ?? alert.buttons.first
        let decline =
            alert.buttons.first(where: { $0.title == L("Cancel") })
            ?? alert.buttons.first(where: { $0.title == L("No") }) ?? alert.buttons.first
        let monitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) { event in
            let handled = MainActor.assumeIsolated { () -> Bool in
                guard event.window === alert.window,
                    event.modifierFlags.intersection([.command, .option, .control, .shift]).isEmpty
                else { return false }
                switch event.keyCode {
                case 36, 76: preset?.performClick(nil)
                case 53: decline?.performClick(nil)
                default: return false
                }
                return true
            }
            return handled ? nil : event
        }
        defer { if let monitor { NSEvent.removeMonitor(monitor) } }
        return alert.runModal()
    }

    /// True when every check passed and every question was answered Yes. No settings writes, engine work or worker
    /// scheduling; each call asks anew.
    func run() throws -> Bool {
        guard !running else { return false }
        running = true
        defer {
            running = false
            confirmation = nil
            currentCheck = nil
        }
        var from: Int64 = 0
        while let step = try model.check(draft, from: from) {
            let alert = alert(for: step)
            confirmation = alert
            currentCheck = step.check
            let response = present(alert)
            confirmation = nil
            currentCheck = nil
            if step.kind == ZPF_COMPRESS_REFUSE { return false }
            let index = response.rawValue - NSApplication.ModalResponse.alertFirstButtonReturn.rawValue
            guard alert.buttons.indices.contains(index) else { return false }
            guard alert.buttons[index].title == L("Yes") else { return false }
            from = step.check + 1
        }
        return true
    }
}
