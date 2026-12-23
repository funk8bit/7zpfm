import AppKit
import CZpfm
import Zpfm

/// What OK has checked and asked: the operation's own values. Keep this only
/// for the operation lifetime: it contains a secret.
struct CompressionRequest: Sendable {
    var destination: String
    let format: String
    /// The engine properties of the choices (the core's projection).
    let properties: [CompressionModel.Parameter]
    let volumes: String?
    /// nil means no new encryption, not an empty C password.
    let password: String?
    let updateMode, pathMode: Int64
    let deleteSources: Bool
    var advancedChoices = CompressionAdvanced()

    struct Failure: Error, CustomStringConvertible {
        let message: String
        /// The engine result the failure stands for.
        var code = ZPFM_ERR_INVALID_ARG
        var description: String { message }
    }

    /// The archive path, as upstream's Add to Archive reads the typed name
    /// (shared core rule): relative to the folder, "." and ".." resolved by name,
    /// the format's extension added to a name without a dot, a trailing dot
    /// dropped. Never expands a tilde, variable or shell syntax. Missing folders
    /// on the way are made by the operation.
    static func destination(directory: String, archive: String, extension: String = "") throws -> String {
        let path: String?
        do {
            path = try Naming.archiveFinalPath(
                directory: directory.isEmpty ? nil : directory, name: archive, extension: `extension`)
        } catch {
            throw Failure(message: resultText(ZPFM_ERR_NO_MEM), code: ZPFM_ERR_NO_MEM)
        }
        guard let path else { throw Failure(message: incorrectPath) }
        return path
    }
    /// Upstream's "Incorrect archive path", in the core's words: a path refused
    /// before there is a draft (zpf_compress_check_text).
    static var incorrectPath: String {
        coreText { zpf_compress_check_text(nil, nil, Int64(ZPF_COMPRESS_CHECK_PATH), 1, $0, $1, $2, $3) }
    }
}

extension CompressionController {
    /// The update mode the controls allow, from the live fields even when their
    /// feedback is stale: one the format does not offer is the disabled
    /// control's Add. As upstream's, splitting keeps the mode chosen.
    func chosenUpdateMode() throws -> Int64 {
        let index = Int64(update.indexOfSelectedItem)
        guard (0...3).contains(index) else { throw CompressionModel.Failure.invalidSnapshot }
        let offered = choices.model.updateModes & (1 << index) != 0 && choices.model.updateModes & ~1 != 0
        return offered ? index : ZPF_ARCHIVE_MODE_ADD
    }
    /// The path mode chosen, for every format, as upstream's dialog offers it
    /// (a format that stores no folders keeps the file's name).
    func chosenPathMode() throws -> Int64 {
        let index = Int64(path.indexOfSelectedItem)
        guard (0...2).contains(index) else { throw CompressionModel.Failure.invalidSnapshot }
        return index
    }
    /// The model gets the Parameters text, Show Password and Encrypt file
    /// names from the live fields: they are among its remembered choices, and
    /// the checks and the properties read them there.
    func passFieldsToModel() throws {
        let model = choices.model
        try model.setParameters(parameters.currentEditor()?.string ?? parameters.stringValue)
        model.setFlag(Int32(ZPF_C_FLAG_SHOW_PASSWORD), choices.encryption.revealed)
        model.setFlag(Int32(ZPF_C_FLAG_ENCRYPT_HEADERS), choices.encryption.headers.state == .on)
    }
    /// The dialog's fields as OK's checks read them.
    func prepareDraft() throws -> CompressionModel.Draft {
        try passFieldsToModel()
        var draft = CompressionModel.Draft()
        draft.folder = directory.stringValue
        draft.name = archive.currentEditor()?.string ?? archive.stringValue
        let fields = choices.encryption.passwords
        draft.password = fields.password
        draft.reenter = fields.confirmation
        draft.volumes = try volumeDraft()
        draft.updateMode = try chosenUpdateMode()
        draft.deleteSources = delete.state == .on
        draft.command = email ? ZPF_COMPRESS_EMAIL : ZPF_COMPRESS_DIALOG
        return draft
    }

    /// The operation's values once OK's checks have passed. Does not dismiss, write settings, create files or schedule work.
    func prepareRequest() throws -> CompressionRequest {
        try passFieldsToModel()
        let snapshot = try choices.snapshot()
        guard let format = snapshot.fields[.format]?.selected else {
            throw CompressionModel.Failure.invalidSnapshot
        }
        let destination = try CompressionRequest.destination(
            directory: directory.stringValue,
            archive: archive.currentEditor()?.string ?? archive.stringValue,
            extension: CompressionController.archiveSuffix(for: format))
        let password = choices.encryption.passwords.password
        let encrypt = snapshot.info.capabilities & Int64(ZPF_C_ENCRYPT) != 0 && !password.isEmpty
        return CompressionRequest(
            destination: destination, format: format,
            properties: try choices.model.properties(encrypt: encrypt), volumes: try prepareVolumes(),
            password: encrypt ? password : nil, updateMode: try chosenUpdateMode(),
            pathMode: try chosenPathMode(), deleteSources: delete.state == .on,
            advancedChoices: try CompressionAdvanced(model: choices.model))
    }
}

extension CompressionRequest {
    /// Links are followed, as upstream's Add; stored as links only where the
    /// Options dialog's Store symbolic links is on for tar or wim.
    var linkPolicy: ZpfArchivePolicy {
        ZpfArchivePolicy(
            abi_version: ZPF_ARCHIVE_POLICY_LINKS_VERSION,
            struct_size: Int64(MemoryLayout<ZpfArchivePolicy>.size),
            skip_symbolic_links: 0, store_symbolic_links: advancedChoices.storeLinks ? 1 : 0)
    }

    /// All pointers are borrowed for body only; never retain them or launch async
    /// work here. Call on the worker.
    func withEngineOptions<T>(
        _ body: (ZpfArchiveOptions, ZpfArchiveAdvanced, Int64, UnsafePointer<CChar>?) throws -> T
    ) throws -> T {
        var storage: [UnsafeMutablePointer<CChar>] = []
        defer { storage.forEach { free($0) } }
        func copy(_ value: String?) throws -> UnsafePointer<CChar>? {
            guard let value else { return nil }
            let pointer: UnsafeMutablePointer<CChar>
            do { pointer = try engineTextCopy(value) } catch let error as EngineError {
                throw Failure(message: error.description, code: error.code)
            }
            storage.append(pointer)
            return UnsafePointer(pointer)
        }
        let formatText = try copy(format)
        let passwordText = try copy(password), sizes = try copy(volumes)
        let projected = try properties.map { property -> ZpfArchiveProperty in
            let name = try copy(property.name)
            switch property.value {
            case .number(let value):
                return ZpfArchiveProperty(name: name, type: ZPF_ARCHIVE_PROP_UINT, number: value, text: nil)
            case .text(let value):
                return ZpfArchiveProperty(
                    name: name, type: ZPF_ARCHIVE_PROP_TEXT, number: 0, text: try copy(value))
            }
        }
        var advanced = ZpfArchiveAdvanced()
        advanced.abi_version = 1
        advanced.struct_size = Int64(MemoryLayout<ZpfArchiveAdvanced>.size)
        advanced.delete_sources = deleteSources ? 1 : 0
        advanced.path_mode = pathMode
        advancedChoices.project(into: &advanced)
        return try projected.withUnsafeBufferPointer { buffer in
            let options = ZpfArchiveOptions(
                abi_version: ZPF_ARCHIVE_ABI_VERSION,
                struct_size: Int64(MemoryLayout<ZpfArchiveOptions>.size), format: formatText,
                // An existing archive is updated, as upstream's Add.
                replace: ZPF_ARCHIVE_EXISTING_UPDATE, password: passwordText, properties: buffer.baseAddress,
                property_count: Int64(buffer.count))
            return try body(options, advanced, updateMode, sizes)
        }
    }
}
