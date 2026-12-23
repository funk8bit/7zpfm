import AppKit
import CZpfm
import Darwin
import Zpfm

/// macOS download quarantine for a new mail attachment, the rule the core
/// applies to extracted and copied output (zpf_attachment_quarantine): the
/// first quarantined input's value, a folder's items included and links
/// taken as themselves, at any path length, without the Gatekeeper approval
/// bits recorded for that input.
enum NativeQuarantine {
    /// A seam, nil until a test sets it: called on the walk's thread before
    /// each entry's cancelled.
    nonisolated(unsafe) static var polled: (() -> Void)?
    /// What the walk asks before each entry.
    private final class Poll {
        let cancelled: () -> Bool
        init(_ cancelled: @escaping () -> Bool) { self.cancelled = cancelled }
    }
    /// The value an attachment of the inputs takes, read while they are there
    /// (Delete files after compression removes them); nil for none. It walks
    /// every entry of an unquarantined folder: an operation's worker reads
    /// it, cancelled asked before each entry (true ends the walk,
    /// ZPFM_ERR_ABORTED). An input whose value or folder cannot be read
    /// throws why, rather than read as not quarantined.
    static func value(directory: String, names: [String], cancelled: @escaping () -> Bool) throws -> String? {
        // A value is at most 4,096 bytes and its NUL (zpfm_external.h); the item
        // that failed is written once, in the message room.
        var error: Int64 = 0
        let poll = Poll(cancelled)
        let ((result, text), item) = try withExtendedLifetime(poll) {
            try withEngineTexts([directory] + names) { texts in
                let list = Array(texts.dropFirst())
                return try withEngineMessage { failed, failedCapacity in
                    try withEngineMessage { value, valueCapacity in
                        zpf_attachment_quarantine(
                            texts[0], list, Int64(list.count), value, valueCapacity, failed, failedCapacity,
                            &error,
                            { user in
                                NativeQuarantine.polled?()
                                return Unmanaged<Poll>.fromOpaque(user!).takeUnretainedValue().cancelled()
                                    ? 1 : 0
                            }, Unmanaged.passUnretained(poll).toOpaque())
                    }
                }
            }
        }
        if result == ZPFM_ERR_ABORTED { throw EngineError(code: result, description: resultText(result)) }
        guard result > 0 else {
            throw EngineError(
                code: result,
                description: L(
                    "Cannot mark the attachment as downloaded content (%1).",
                    (item.isEmpty ? directory : item) + " : "
                        + (error != 0 ? systemErrorText(Int32(error)) : resultText(result))))
        }
        return text.isEmpty ? nil : text
    }
    static func mark(_ path: String, with value: String?) throws {
        guard let value else { return }
        var error: Int64 = 0
        let result = engineResult([path, value]) { zpf_attachment_quarantine_mark($0[0], $0[1], &error) }
        guard result == ZPFM_OK else {
            let why = error != 0 ? systemErrorText(Int32(error)) : resultText(result)
            throw SettingsFailure(
                message: L("Cannot mark the attachment as downloaded content (%1).", path + " : " + why))
        }
    }
}

/// Compose only. No recipients, send operation, mailto fallback or shell command.
@MainActor final class NativeMailComposer: NSObject, NSSharingServiceDelegate {
    private static var pending: [UUID: NativeMailComposer] = [:]
    private let token = UUID()
    let attachment: URL
    private let service: NSSharingService
    private let report: (String) -> Void
    private init(attachment: URL, service: NSSharingService, report: @escaping (String) -> Void) {
        self.attachment = attachment
        self.service = service
        self.report = report
    }
    static func compose(
        _ path: String, service: NSSharingService? = NSSharingService(named: .composeEmail),
        report: @escaping (String) -> Void
    ) throws {
        let url = fileURL(path)
        guard let service, service.canPerform(withItems: [url]) else {
            throw SettingsFailure(message: L("No attachment-capable mail composition service is available."))
        }
        let owner = NativeMailComposer(attachment: url, service: service, report: report)
        pending[owner.token] = owner
        service.delegate = owner
        service.recipients = []
        service.subject = url.lastPathComponent
        service.perform(withItems: [url])
        // Even successful dispatch cannot prove the lifetime of a compose
        // window: the attachment is kept for the mail program until Delete
        // Temporary Files removes it, once this session has ended.
    }
    /// As upstream's, a composed message says nothing.
    func sharingService(_ sharingService: NSSharingService, didShareItems items: [Any]) {
        Self.pending.removeValue(forKey: token)
    }
    func sharingService(_ sharingService: NSSharingService, didFailToShareItems items: [Any], error: Error) {
        report(
            L(
                "Mail composition failed or was cancelled: %1\nArchive retained at %2",
                String(describing: error.localizedDescription), String(describing: attachment.path)))
        Self.pending.removeValue(forKey: token)
    }
}

/// Whether the archive reached the mail program before the files were to be
/// deleted, and why not.
@MainActor final class MailHandoff {
    var asked = false
    var failure: Error?
}

extension BrowserController {
    /// Add to "name.7z" and "name.zip", and their Compress and email forms
    /// (the plan's ZPF_ADD_PLAN_DEFAULTS), run without the dialog, as
    /// upstream's, with the defaults of the format plan names. nil when a check
    /// refuses them.
    func quickCompression(_ plan: CommandPlan) throws -> CompressionRequest? {
        let model = try CompressionModel()
        try model.setSingleFile(plan.step.flags & ZPF_ADD_PLAN_SINGLE != 0)
        guard let index = try model.snapshot().fields[.format]?.values.firstIndex(of: plan.text) else {
            throw SettingsFailure(message: L("Compression is unavailable for this selection."))
        }
        try model.select(.format, index: Int64(index))
        if plan.step.flags & ZPF_ADD_PLAN_EMAIL == 0 {
            var draft = CompressionModel.Draft()
            draft.folder = plan.path
            draft.name = plan.name
            draft.command = ZPF_COMPRESS_QUICK
            guard try CompressionConsent(model: model, draft: draft).run() else { return nil }
        }
        // The name as proposed, as upstream's quick Add hands it to the update
        // (only the dialog trims a typed name); the core's check took the same.
        return CompressionRequest(
            destination: (plan.path as NSString).appendingPathComponent(plan.name),
            format: plan.text, properties: try model.properties(encrypt: false), volumes: nil, password: nil,
            updateMode: ZPF_ARCHIVE_MODE_ADD, pathMode: 0, deleteSources: false)
    }
    /// The 7-Zip submenu's Add to Archive, Compress and email and their quick
    /// forms (format "7z" or "zip"), as Add's plan runs them.
    func contextCompress(source: NativeContextSource, format: String?, email: Bool) throws {
        try source.validate()
        guard let pane = source.pane, let input = pane.compressionInput(),
            format == nil || format == "7z" || format == "zip"
        else { throw SettingsFailure(message: L("Compression is unavailable for this selection.")) }
        _ = try input.get()
        let symbol =
            format.map { "kCompressTo" + ($0 == "zip" ? "Zip" : "7z") + (email ? "Email" : "") }
            ?? (email ? "kCompressEmail" : "kCompress")
        try addPlan(symbol, in: pane, capture: source)
    }
    /// The attachment marked as the inputs were and handed to the mail program.
    func mailAttachment(_ path: String, quarantine: String?) throws {
        try NativeQuarantine.mark(path, with: quarantine)
        try NativeMailComposer.compose(path, service: mailServiceFactory()) { message in
            let alert = NSAlert()
            alert.messageText = L("Compress and email")
            alert.informativeText = message
            alert.runModalDeclining()
        }
    }
}
