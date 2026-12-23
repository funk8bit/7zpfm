import CZpfm

/// Owned compression presentation state. Keep each instance on one serial executor;
/// it is deliberately not Sendable. No files, preferences or worker jobs are created.
public final class CompressionModel {
    public enum Field: CaseIterable, Sendable {
        case format, level, method, dictionary, word, solid, threads, memoryLimit, cipher
        var id: Int32 {
            switch self {
            case .format: Int32(ZPF_C_FORMAT)
            case .level: Int32(ZPF_C_LEVEL)
            case .method: Int32(ZPF_C_METHOD)
            case .dictionary: Int32(ZPF_C_DICT)
            case .word: Int32(ZPF_C_WORD)
            case .solid: Int32(ZPF_C_SOLID)
            case .threads: Int32(ZPF_C_THREADS)
            case .memoryLimit: Int32(ZPF_C_MEM_LIMIT)
            case .cipher: Int32(ZPF_C_CIPHER)
            }
        }
    }
    public struct Choice: Equatable, Sendable {
        /// Stable source identities for persistence and dispatch. Never translated.
        public let values: [String]
        public let displayValues: [String]
        public let selectedIndex: Int
        public let enabled: Bool
        public var selected: String? {
            values.indices.contains(selectedIndex) ? values[selectedIndex] : nil
        }
    }
    public struct Info: Equatable, Sendable {
        public let capabilities: Int64
        public let compressBytes, decompressBytes, limitBytes, ramBytes: Int64
        public let threads, dictionary, word, solid: Int64
        public let compressText, decompressText: String
    }
    public struct Snapshot: Equatable, Sendable {
        public let fields: [Field: Choice]
        public let info: Info
    }
    public enum Failure: Error, Equatable, CustomStringConvertible {
        case core(Int32), invalidSnapshot
        case parameters(code: Int32, diagnostic: String)
        /// The core's own result (out of memory), in its words.
        case result(Int64)
        public var description: String {
            switch self {
            case .core(let code): L("Cannot update compression model (%1).", resultText(Int64(code)))
            case .invalidSnapshot: L("Invalid compression model snapshot.")
            case .parameters(_, let diagnostic): diagnostic
            case .result(let code): resultText(code)
            }
        }
    }
    /// The Add dialog's fields as OK's checks read them (ZpfCompressDraft).
    public struct Draft: Sendable {
        public var folder = "", name = ""
        public var password = "", reenter = ""
        public var volumes: String?
        public var updateMode: Int64 = 0
        public var deleteSources = false
        public var command = ZPF_COMPRESS_DIALOG
        public init() {}
    }
    /// One of OK's checks: a refusal or a question, with its words.
    public struct Step: Sendable {
        public let kind, check: Int64
        public let yes, cancel: Bool
        public let title, message: String
    }
    public struct Parameter: Equatable, Sendable {
        public enum Value: Equatable, Sendable { case number(Int64), text(String) }
        public let name: String
        public let value: Value
        public init(name: String, value: Value) {
            self.name = name
            self.value = value
        }
    }
    private final class ParameterSink {
        var values: [Parameter] = []
    }
    private let handle: OpaquePointer
    /// The model's calls a test can fail (failure).
    public enum Call: Sendable { case open, load, singleFile, select, choiceText, archiveName, optionsText }
    /// A seam, nil until a test sets it: the result a call fails with before
    /// the core is asked, nil to ask it.
    nonisolated(unsafe) public static var failure: ((Call) -> Int64?)?
    /// The model is the dialog's, outside any operation: out of memory ends
    /// 7zpfm at the fatal exit; any other failure is thrown.
    private static func checked(_ result: Int32) throws {
        if Int64(result) == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        guard result == 0 else { throw Failure.core(result) }
    }
    /// A text the dialog shows, read with its result: out of memory ends
    /// 7zpfm at the fatal exit; any other failure is thrown.
    private static func shown(_ read: (text: String, result: Int64)) throws -> String {
        if read.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        guard read.result == ZPFM_OK else { throw Failure.result(read.result) }
        return read.text
    }
    private static func failed(_ call: Call) -> (text: String, result: Int64)? {
        failure?(call).map { (text: "", result: $0) }
    }

    /// cpus 0 and ramBytes -1 take this machine's (the core reads them); out
    /// of memory ends 7zpfm at the fatal exit.
    public init(cpus: Int64 = 0, ramBytes: Int64 = -1) throws {
        var opened: OpaquePointer?
        let result =
            Self.failure?(.open).map { Int32($0) }
            ?? zpf_compress_open(Int64(ZPF_COMPRESS_ABI_VERSION), cpus, ramBytes, &opened)
        guard result == 0, let opened else {
            zpf_compress_close(opened)
            if Int64(result) == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
            throw Failure.core(result)
        }
        handle = opened
    }
    deinit { zpf_compress_close(handle) }

    /// The CPU count the model was opened with ("/ N" beside the threads).
    public var cpusText: String { String(cString: zpf_compress_cpus_text(handle)) }
    /// The update modes the selected format offers, bit (1 << mode).
    public var updateModes: Int64 { zpf_compress_update_modes(handle) }

    /// The remembered choices in upstream's values, each read on its own
    /// (zpf_compress_load): one that cannot be read keeps its default; out
    /// of memory, the dialog's settings outside any operation, ends 7zpfm at
    /// the fatal exit, as GTK's and Qt's dialogs do.
    public func load() {
        let result = Self.failure?(.load) ?? zpf_compress_load(handle, zpfm_settings_get)
        if result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
    }
    /// A seam, nil until a test sets it: the result the choices' save fails
    /// with before the core is asked.
    nonisolated(unsafe) public static var saveFailure: Int64?
    /// As upstream's dialog ignores the result of saving its choices, a
    /// failed save stops nothing; one out of memory, outside any operation,
    /// ends 7zpfm at the fatal exit.
    public func save() {
        let saved = Self.saveFailure ?? zpf_compress_save(handle, zpfm_settings_set)
        if saved == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
    }

    /// The Options dialog's choices as the model keeps them: the links and the
    /// access time for every format, the format's precision and times
    /// (zpf_compress_options); saved and read with the others.
    public func options() throws -> ZpfCompressOptions {
        var options = ZpfCompressOptions()
        options.struct_size = Int64(MemoryLayout<ZpfCompressOptions>.size)
        let result = zpf_compress_options(handle, &options)
        guard result == 0 else { throw Failure.core(result) }
        return options
    }
    /// OK of the Options dialog: the model keeps its choices.
    public func setOptions(_ options: ZpfCompressOptions) throws {
        var options = options
        let result = zpf_compress_set_options(handle, &options)
        guard result == 0 else { throw Failure.core(result) }
    }
    /// A click in the Options dialog, as the core takes it (a set box cleared
    /// puts its value back to the format's default).
    public func editOptions(_ options: inout ZpfCompressOptions, control: Int32, value: Int64) throws {
        let result = zpf_compress_options_edit(handle, &options, control, value)
        guard result == 0 else { throw Failure.core(result) }
    }
    /// What the Options dialog shows for the choices being edited: each
    /// control shown, enabled and checked (bit 1 << ZPF_OPT_*), the precisions
    /// listed and the one shown.
    public struct OptionsView: Equatable, Sendable {
        public let shown, enabled, checked: Int64
        public let precisions: [Int64]
        public let precisionSelected: Int
        public func shows(_ control: Int32) -> Bool { shown & (1 << Int64(control)) != 0 }
        public func enables(_ control: Int32) -> Bool { enabled & (1 << Int64(control)) != 0 }
        public func checks(_ control: Int32) -> Bool { checked & (1 << Int64(control)) != 0 }
    }
    public func optionsView(_ options: ZpfCompressOptions) throws -> OptionsView {
        var options = options
        var view = ZpfCompressOptionsView()
        view.struct_size = Int64(MemoryLayout<ZpfCompressOptionsView>.size)
        let result = zpf_compress_options_view(handle, &options, &view)
        guard result == 0 else { throw Failure.core(result) }
        let listed = withUnsafeBytes(of: view.precisions) { Array($0.bindMemory(to: Int64.self)) }
        return OptionsView(
            shown: view.shown, enabled: view.enabled, checked: view.checked,
            precisions: Array(listed.prefix(Int(view.precision_count))),
            precisionSelected: Int(view.precision_selected))
    }
    /// The summary beside Options, upstream's notation (zpf_compress_options_text);
    /// empty when nothing is set. Out of memory ends 7zpfm at the fatal exit.
    public var optionsSummary: String {
        get throws {
            try Self.shown(
                Self.failed(.optionsText) ?? sizedText { zpf_compress_options_text(handle, $0, $1) })
        }
    }
    /// The Options dialog's line naming what the times apply to ("Type: 7z");
    /// out of memory ends 7zpfm at the fatal exit.
    public var optionsInfo: String {
        get throws {
            try Self.shown(
                Self.failed(.optionsText)
                    ?? coreTextResult { zpf_compress_options_info_text(handle, $0, $1, $2, $3) })
        }
    }
    /// A precision's entry ("100 ns : Windows"), upstream's number; out of
    /// memory ends 7zpfm at the fatal exit.
    public static func precisionText(_ precision: Int64) throws -> String {
        try shown(
            failed(.optionsText) ?? coreTextResult { zpf_compress_precision_text(precision, $0, $1, $2, $3) })
    }
    /// What the run takes from the Options dialog (zpf_compress_advanced):
    /// fills value's times, links and access time; true when links are stored
    /// as links rather than followed.
    public func advanced(into value: inout ZpfArchiveAdvanced) throws -> Bool {
        var storeLinks: Int64 = 0
        let result = zpf_compress_advanced(handle, &value, &storeLinks)
        guard result == 0 else { throw Failure.core(result) }
        return storeLinks != 0
    }

    /// The Parameters field, which the model keeps for each format.
    public var parameters: String {
        zpf_compress_text(handle, Int32(ZPF_C_TEXT_PARAMETERS)).map { String(cString: $0) } ?? ""
    }
    public func setParameters(_ text: String) throws {
        // A text that cannot reach C whole is a parameters failure, in the core's words.
        guard isEngineText(text) else {
            throw Failure.parameters(
                code: Int32(ZPFM_ERR_TEXT_NUL), diagnostic: resultText(ZPFM_ERR_TEXT_NUL))
        }
        let result = try withEngineText(text) {
            zpf_compress_set_text(handle, Int32(ZPF_C_TEXT_PARAMETERS), $0)
        }
        guard result == 0 else { throw Failure.result(Int64(result)) }
    }
    /// Show Password and Encrypt file names, kept for every format.
    public func flag(_ flag: Int32) -> Bool { zpf_compress_flag(handle, flag) == 1 }
    public func setFlag(_ flag: Int32, _ value: Bool) {
        _ = zpf_compress_set_flag(handle, flag, value ? 1 : 0)
    }

    /// The format an archive path picked from the list selects (upstream's
    /// ArcPath_WasChanged, zpf_compress_format_for_path): its index among the
    /// formats, nil when it selects none; out of memory throws.
    public func formatForPath(_ path: String) throws -> Int? {
        guard isEngineText(path) else { return nil }
        var index: Int64 = -1
        let result = engineResult([path]) { zpf_compress_format_for_path(handle, $0[0], &index) }
        if result == ZPFM_ERR_NO_MEM { throw Failure.result(result) }
        return result == ZPFM_OK && index >= 0 ? Int(index) : nil
    }
    /// Browse's save dialog filters (zpf_compress_browse_filters): each one's
    /// label and patterns ("*.7z"; "*" for every file), and the one it opens
    /// with, the selected format's. Out of memory throws.
    public func browseFilters() throws -> (filters: [(label: String, patterns: [String])], initial: Int) {
        var count: Int64 = 0, initial: Int64 = 0
        let result = zpf_compress_browse_filters(handle, &count, &initial)
        guard result == ZPFM_OK else { throw Failure.result(result) }
        var filters: [(label: String, patterns: [String])] = []
        for index in 0..<count {
            let label = coreTextResult { zpf_compress_browse_filter_text(handle, index, 0, $0, $1, $2, $3) }
            let patterns = coreTextResult {
                zpf_compress_browse_filter_text(handle, index, 1, $0, $1, $2, $3)
            }
            for part in [label, patterns] where part.result != ZPFM_OK { throw Failure.result(part.result) }
            filters.append((label.text, patterns.text.split(separator: " ").map(String.init)))
        }
        return (filters, Int(initial))
    }
    /// The path Browse chose with a filter (zpf_compress_browse_path): the
    /// extension its format's filter adds, and the format it selects (an index
    /// among the formats, nil for none). Out of memory throws.
    public func browsePath(_ path: String, filter: Int) throws -> (path: String, format: Int?) {
        var format: Int64 = -1
        let chosen = try withEngineText(path) { path in
            sizedText { zpf_compress_browse_path(handle, path, Int64(filter), &format, $0, $1) }
        }
        guard chosen.result == ZPFM_OK, !chosen.text.isEmpty else {
            throw Failure.result(chosen.result < 0 ? chosen.result : ZPFM_ERR_INVALID_ARG)
        }
        return (chosen.text, format >= 0 ? Int(format) : nil)
    }
    /// The archive's name for the selected format (zpf_compress_archive_name):
    /// previous is the format left, nil when the dialog opens; original the one
    /// file's name. Out of memory, the texts' copies' or the name's, ends
    /// 7zpfm at the fatal exit; a text holding a NUL throws.
    public func archiveName(_ name: String, previous: String?, original: String?) throws -> String {
        try Self.shown(
            exitingOnOutOfMemory {
                try withEngineTexts([name, previous, original]) { text in
                    Self.failed(.archiveName)
                        ?? sizedText { zpf_compress_archive_name(handle, text[0], text[1], text[2], $0, $1) }
                }
            })
    }

    /// The engine properties of the choices (zpf_compress_properties_text),
    /// owned: a worker may keep them.
    public func properties(encrypt: Bool) throws -> [Parameter] {
        let sink = ParameterSink()
        let lookup = NativeTextLookup()
        let (status, message) = try withEngineMessage { diagnostic, capacity in
            zpf_compress_properties_text(
                handle, encrypt ? 1 : 0,
                { user, name, number, text in
                    guard let user, let name, let copiedName = String(validatingCString: name) else {
                        return -1
                    }
                    let value: Parameter.Value
                    if let text {
                        guard let copiedText = String(validatingCString: text) else { return -1 }
                        value = .text(copiedText)
                    } else {
                        value = .number(number)
                    }
                    Unmanaged<ParameterSink>.fromOpaque(user).takeUnretainedValue().values.append(
                        Parameter(name: copiedName, value: value))
                    return 0
                }, Unmanaged.passUnretained(sink).toOpaque(), diagnostic, capacity,
                NativeTextLookup.callback, lookup.user)
        }
        guard status == 0 else {
            throw Failure.parameters(
                code: status, diagnostic: message.isEmpty ? resultText(ZPFM_ERR_NO_MEM) : message)
        }
        return sink.values
    }

    /// The first of OK's checks from from that refuses or asks, with its
    /// words; nil when none does (zpf_compress_check).
    public func check(_ draft: Draft, from: Int64) throws -> Step? {
        // The passwords' bytes with their lengths: a NUL inside one is refused
        // by the core, not cut off here.
        return try withEngineTexts([draft.folder, draft.name, draft.volumes]) { text in
            let folder = text[0], name = text[1], volumes = text[2]
            return try withEngineBytes(draft.password) { password, passwordLength in
                try withEngineBytes(draft.reenter) { reenter, reenterLength in
                    var fields = ZpfCompressDraft(
                        abi_version: Int64(ZPF_COMPRESS_ABI_VERSION),
                        struct_size: Int64(MemoryLayout<ZpfCompressDraft>.size), folder: folder,
                        name: name,
                        password: password, reenter: reenter,
                        password_length: passwordLength,
                        reenter_length: reenterLength, volumes: volumes,
                        update_mode: draft.updateMode, delete_sources: draft.deleteSources ? 1 : 0,
                        command: draft.command)
                    return try step(&fields, from: from)
                }
            }
        }
    }
    private func step(_ fields: inout ZpfCompressDraft, from: Int64) throws -> Step? {
        var step = ZpfCompressStep()
        let result = zpf_compress_check(handle, &fields, from, &step)
        guard result == ZPFM_OK else { throw Failure.result(result) }
        guard step.kind != ZPF_COMPRESS_DONE else { return nil }
        func words(_ part: Int64) throws -> String {
            let text = withUnsafePointer(to: fields) { draft in
                coreTextResult { zpf_compress_check_text(handle, draft, step.check, part, $0, $1, $2, $3) }
            }
            guard text.result == ZPFM_OK else { throw Failure.result(text.result) }
            return text.text
        }
        return Step(
            kind: step.kind, check: step.check, yes: step.yes != 0, cancel: step.cancel != 0,
            title: try words(0), message: try words(1))
    }

    /// Set selection eligibility before restoring saved format choices. Out
    /// of memory ends 7zpfm at the fatal exit.
    public func setSingleFile(_ single: Bool) throws {
        try Self.checked(
            Self.failure?(.singleFile).map { Int32($0) }
                ?? zpf_compress_set_single_file(handle, single ? 1 : 0))
    }

    /// Choice indices belong to the current field snapshot. Any successful mutation
    /// may reset dependent fields; fetch a fresh snapshot before projecting controls.
    /// Out of memory ends 7zpfm at the fatal exit.
    public func select(_ field: Field, index: Int64) throws {
        try Self.checked(
            Self.failure?(.select).map { Int32($0) } ?? zpf_compress_select(handle, field.id, index))
    }
    /// Validates against the current format/method without changing the model.
    /// Returned values own all callback strings and may be retained by a worker.
    /// Revalidate after changing choices. A nonempty custom draft makes the
    /// ordinary model memory estimate inapplicable (the C extension's contract).
    public func parameters(_ draft: String) throws -> [Parameter] {
        guard isEngineText(draft) else {
            throw Failure.parameters(
                code: Int32(ZPFM_ERR_TEXT_NUL), diagnostic: resultText(ZPFM_ERR_TEXT_NUL))
        }
        let sink = ParameterSink()
        let lookup = NativeTextLookup()
        // The core accepts at most 4096 input bytes; this also leaves room for
        // its diagnostic prefix when an entire offending token is included.
        let (status, message) = try withEngineText(draft) { input in
            try withEngineMessage { diagnostic, capacity in
                zpf_compress_parameters_text(
                    handle, input,
                    { user, name, number, text in
                        guard let user, let name, let copiedName = String(validatingCString: name) else {
                            return -1
                        }
                        let value: Parameter.Value
                        if let text {
                            guard let copiedText = String(validatingCString: text) else { return -1 }
                            value = .text(copiedText)
                        } else {
                            value = .number(number)
                        }
                        Unmanaged<ParameterSink>.fromOpaque(user).takeUnretainedValue().values.append(
                            Parameter(name: copiedName, value: value))
                        return 0
                    }, Unmanaged.passUnretained(sink).toOpaque(), diagnostic, capacity,
                    NativeTextLookup.callback, lookup.user)
            }
        }
        guard status == 0 else {
            throw Failure.parameters(
                code: status, diagnostic: message.isEmpty ? L("Cannot copy compression parameters.") : message
            )
        }
        return sink.values
    }
    /// Copies every borrowed string before returning. Old snapshots remain valid
    /// after further choices or destruction of the model. A choice text out of
    /// memory ends 7zpfm at the fatal exit.
    public func snapshot() throws -> Snapshot {
        var fields: [Field: Choice] = [:]
        for field in Field.allCases {
            var count: Int64 = 0, selected: Int64 = 0, enabled: Int64 = 0
            let result = zpf_compress_field(handle, field.id, &count, &selected, &enabled)
            guard result == 0 else { throw Failure.core(result) }
            guard let length = Int(exactly: count), length >= 0,
                let index = Int(exactly: selected),
                (length == 0 ? index == 0 : (0..<length).contains(index))
            else {
                throw Failure.invalidSnapshot
            }
            var values: [String] = [], displayValues: [String] = []
            for i in 0..<length {
                values.append(try Self.copy(zpf_compress_choice(handle, field.id, Int64(i))))
                displayValues.append(
                    try Self.shown(
                        Self.failed(.choiceText)
                            ?? coreTextResult {
                                zpf_compress_choice_text(handle, field.id, Int64(i), $0, $1, $2, $3)
                            }))
            }
            fields[field] = Choice(
                values: values, displayValues: displayValues, selectedIndex: index, enabled: enabled != 0)
        }
        var info = zpf_compress_info()
        let result = zpf_compress_info_get(handle, &info)
        guard result == 0 else { throw Failure.core(result) }
        guard info.abi_version == Int64(ZPF_COMPRESS_ABI_VERSION) else { throw Failure.invalidSnapshot }
        return Snapshot(
            fields: fields,
            info: Info(
                capabilities: info.caps,
                compressBytes: info.compress_bytes, decompressBytes: info.decompress_bytes,
                limitBytes: info.limit_bytes, ramBytes: info.ram_bytes, threads: info.threads,
                dictionary: info.dictionary, word: info.word, solid: info.solid,
                compressText: try Self.copy(info.compress_text),
                decompressText: try Self.copy(info.decompress_text)))
    }
    private static func copy(_ pointer: UnsafePointer<CChar>?) throws -> String {
        guard let pointer, let value = String(validatingCString: pointer) else {
            throw Failure.invalidSnapshot
        }
        return value
    }
}
