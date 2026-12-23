import AppKit
import CZpfm
import UniformTypeIdentifiers
import Zpfm

// The pane's operations: the core's command gates and what each command acts
// on in the pane.
@MainActor extension PaneController {
    var canShowProperties: Bool { folder != nil && Engine.capabilities & ZPFM_CAP_PROPERTIES != 0 }
    /// The core names a nested level by its path in the outer archive.
    func propertyRows() throws -> [PropertyRow] {
        guard let folder else { return [] }
        return try folder.properties()
    }
    // Validate the original retained snapshot, never recapture from the display
    // path. No archive reopening or password prompts during command validation.
    /// An archive changed since it was opened (CHANGED) is stale; a provider
    /// or an archive's identity that cannot be read or checked throws, never
    /// "stale": out of memory in the provider read, which is small, ends
    /// 7zpfm at the fatal exit (outOfMemoryExit); in the identity, which an
    /// archive's names size, it is thrown.
    var operationSourceCurrent: Bool {
        get throws {
            guard let folder else { return false }
            let provider = try exitingOnOutOfMemory { try folder.property(ZPFM_FOLDER_PROP_PROVIDER) }
            if provider == .signed(ZPFM_PROVIDER_FS) || provider == .signed(ZPFM_PROVIDER_VOLUMES) {
                return true
            }
            return try folder.unchangedArchiveIdentity()?.isCurrent == true
        }
    }
    /// Whether a command can run in this pane, as the core decides it for
    /// every frontend (zpf_command_gate); nothing is opened to decide.
    func gate(_ symbol: String, flags: Int64 = 0) -> (result: Int64, reason: Int64, detail: Int64) {
        guard !navigating, let folder else { return (ZPFM_OK, 3, 0) }
        return folder.gate(symbol, flags: flags)
    }
    func allows(_ symbol: String, flags: Int64 = 0) -> Bool { gate(symbol, flags: flags).reason == 0 }
    /// Whether a menu or a key offers a command whose capture answers nil
    /// for a refusal: a capture that fails is no refusal, and is offered,
    /// so that the command says why.
    func offers<T>(_ capture: () throws -> T?) -> Bool {
        do { return try capture() != nil } catch { return true }
    }
    /// allows, for a command about to run: a gate that could not be read
    /// (out of memory) throws its failure, to be said, where a refusal is
    /// false, as the disabled menu item.
    func allowed(_ symbol: String, flags: Int64 = 0) throws -> Bool {
        let answer = gate(symbol, flags: flags)
        guard answer.result == ZPFM_OK else { throw EngineError(code: answer.result) }
        return answer.reason == 0
    }
    /// What a key, Enter or a double-click says when the gate refuses its
    /// command, as upstream's keys say it (zpf_command_refusal_text); empty for
    /// a refusal the key passes over, as a disabled menu item does. A gate
    /// that could not be read says its own failure (out of memory).
    func refusalText(_ symbol: String, _ refused: (result: Int64, reason: Int64, detail: Int64)) -> String {
        guard refused.result == ZPFM_OK else { return resultText(refused.result) }
        return engineWords(symbol) { symbol in
            coreText { zpf_command_refusal_text(symbol, refused.reason, refused.detail, $0, $1, $2, $3) }
        }
    }
    /// A key on a command the gate refuses says why, or nothing; false when
    /// the command can run.
    func refusedByKey(_ symbol: String) -> Bool {
        let refused = gate(symbol)
        guard refused.reason != 0 else { return false }
        let said = refusalText(symbol, refused)
        if !said.isEmpty { NativeStart.alert(said) }
        return true
    }
    /// Several commands at once (zpf_command_gates), as the toolbar asks.
    func gates(_ symbols: [String]) -> [String: (result: Int64, reason: Int64, detail: Int64)] {
        guard !navigating, let folder else {
            return Dictionary(
                uniqueKeysWithValues: symbols.map { ($0, (Int64(ZPFM_OK), Int64(3), Int64(0))) })
        }
        return folder.gates(symbols)
    }
    var canTest: Bool { allows("kMenuCmdID_Toolbar_Test") }
    var canHash: Bool { allows("IDM_CRC32") }
    var canTestChecksums: Bool { allows("ZPF_CHECKSUM_TEST") }
    /// Test and the hashes act on every item when none is selected (upstream's
    /// Get_ItemIndices_OperSmart); the checksum-file commands on the selection.
    /// Out of memory in the provider read, which is small, ends 7zpfm at the
    /// fatal exit (outOfMemoryExit).
    func verifyRequest(method: String = "Test") throws -> VerifyRequest {
        let symbol =
            method == "Test"
            ? "kMenuCmdID_Toolbar_Test" : method == "Checksum" ? "ZPF_CHECKSUM_TEST" : "IDM_CRC32"
        guard try allowed(symbol), let folder else { throw VerifyError.invalidSelection }
        let selected = try folder.selection(
            method == "Checksum" ? ZPFM_SEL_OPERATED : ZPFM_SEL_OPERATED_SMART)
        let provider = try exitingOnOutOfMemory { try folder.property(ZPFM_FOLDER_PROP_PROVIDER) }
        let identity = provider == .signed(ZPFM_PROVIDER_FS) ? nil : try folder.archiveReadIdentity()
        return try VerifyRequest(
            source: path, names: operatedRows(selected).map(\.name), method: method,
            identity: identity, flat: pathNames)
    }
    /// The folder on disk the pane shows; nil away from disk. A provider
    /// that cannot be read throws, never "not on disk"; out of memory there,
    /// small, ends 7zpfm at the fatal exit (outOfMemoryExit).
    var filesystemDirectory: String? {
        get throws {
            guard let folder,
                try exitingOnOutOfMemory({ try folder.property(ZPFM_FOLDER_PROP_PROVIDER) })
                    == .signed(ZPFM_PROVIDER_FS)
            else { return nil }
            return path
        }
    }
    /// View or Edit on disk: the focused file; nil where the command does
    /// not run (the gate, away from disk, a folder or no item focused). A
    /// gate, provider or focus read that fails throws, to be said; out of
    /// memory in the provider or focus, both small, ends 7zpfm at the fatal
    /// exit (outOfMemoryExit).
    func textLaunchRequest(edit: Bool) throws -> TextLaunchRequest? {
        guard try allowed(edit ? "IDM_FILE_EDIT" : "IDM_FILE_VIEW"), let folder else { return nil }
        let provider = try exitingOnOutOfMemory { try folder.property(ZPFM_FOLDER_PROP_PROVIDER) }
        guard provider == .signed(ZPFM_PROVIDER_FS) else { return nil }
        let focus = try exitingOnOutOfMemory { try folder.focus() }
        guard let row = rows.first(where: { $0.id == focus }), !row.isFolder else { return nil }
        return TextLaunchRequest(directory: path, name: row.name, edit: edit, flat: pathNames)
    }
    /// Whether View or Edit acts on an archive's item; a provider that
    /// cannot be read throws (filesystemDirectory).
    func launchesArchiveText() throws -> Bool {
        try allows("IDM_FILE_VIEW") && ArchiveReadIdentity.extractAvailable && filesystemDirectory == nil
    }
    /// launchesArchiveText, as a menu asks it: a provider that cannot be
    /// read offers View and Edit, which say why.
    var canLaunchArchiveText: Bool { offers { try launchesArchiveText() ? true : nil } }
    /// View or Edit in an archive: the focused item; no item focused is
    /// refused. A provider or focus read that fails throws, never "no item";
    /// out of memory in the focus read, which is small, ends 7zpfm at the
    /// fatal exit (outOfMemoryExit).
    func archiveTextLaunchRequest(edit: Bool) throws -> ArchiveExternalRequest {
        let refused = SettingsFailure(message: L("Choose a focused archive file to view or edit."))
        guard try launchesArchiveText(), let folder else { throw refused }
        let focus = try exitingOnOutOfMemory { try folder.focus() }
        guard let row = rows.first(where: { $0.id == focus }) else { throw refused }
        return try ArchiveExternalRequest(
            identity: folder.archiveReadIdentity(), source: path, name: row.name, edit: edit)
    }
    // File type/format detection belongs to the worker's core open, not an
    // extension whitelist or a blocking archive probe during menu validation.
    /// Add's input where the core offers Add (in Flat View, items of folders
    /// below too), or why this frontend cannot take the operated items.
    /// The operated items that cannot be read are a failure, with its reason.
    func compressionInput() -> Result<CompressionSource, Error>? {
        guard allows("kMenuCmdID_Toolbar_Add"), let folder else { return nil }
        do {
            guard let directory = try filesystemDirectory else { return nil }
            let selected = try folder.selection(ZPFM_SEL_OPERATED)
            guard !selected.isEmpty else { return nil }
            return .success(
                try CompressionSource(directory: directory, names: operatedRows(selected).map(\.name)))
        } catch { return .failure(error) }
    }
    func compressionSource() -> CompressionSource? { try? compressionInput()?.get() }
    /// The selected files on disk Extract opens; nil where there are none,
    /// or a folder among them. Items that cannot be read throw.
    func extractFiles() throws -> [String]? {
        guard ArchiveReadIdentity.extractAvailable, let directory = try filesystemDirectory, let folder else {
            return nil
        }
        let selected = try folder.selection(ZPFM_SEL_OPERATED)
        guard !selected.isEmpty else { return nil }
        let operated = try operatedRows(selected)
        guard operated.allSatisfy({ !$0.isFolder }) else { return nil }
        return operated.map { (directory as NSString).appendingPathComponent($0.name) }
    }
    func extractFile() throws -> String? {
        guard let files = try extractFiles(), files.count == 1 else { return nil }
        return files[0]
    }
    /// Upstream's Extract: the selected files on disk, never a folder, with no
    /// list of extensions (the 7-Zip submenu's); in an archive's view every
    /// item when none is selected.
    var canExtract: Bool { allows("kMenuCmdID_Toolbar_Extract") && ArchiveReadIdentity.extractAvailable }
    func extractSource() throws -> (identity: ArchiveReadIdentity, names: [String]) {
        guard try operationSourceCurrent, canExtract, try filesystemDirectory == nil, let folder else {
            throw VerifyError.invalidSelection
        }
        let names = try operatedRows(folder.selection(ZPFM_SEL_OPERATED_SMART)).map(\.name)
        guard !names.isEmpty else { throw VerifyError.invalidSelection }
        return (try folder.archiveReadIdentity(), names)
    }
    /// Copy To and Move To act on every item when none is selected (upstream's
    /// Get_ItemIndices_OperSmart); smart false takes the selection (Cut,
    /// Copy and a drag).
    /// which: Tree view's answer about hidden items (askHiddenItems).
    /// nil where the command does not run; the gate, the selection, an item
    /// or the archive's identity that cannot be read throws, to be said (out
    /// of memory too: an archive sizes them).
    func transferSource(move: Bool, smart: Bool = true, _ which: HiddenItems = .all) throws -> (
        directory: String, names: [String], identity: ArchiveReadIdentity?
    )? {
        let symbol =
            smart ? (move ? "IDM_MOVE_TO" : "IDM_COPY_TO") : (move ? "IDM_EDIT_CUT" : "IDM_EDIT_COPY")
        guard try allowed(symbol), let folder else { return nil }
        let selected = try operated(smart ? ZPFM_SEL_OPERATED_SMART : ZPFM_SEL_OPERATED, which)
        guard !selected.isEmpty else { return nil }
        let names = try operatedRows(selected).map(\.name)
        if let directory = try filesystemDirectory { return (directory, names, nil) }
        guard ArchiveReadIdentity.copyAvailable else { return nil }
        return (path, names, try folder.archiveReadIdentity())
    }
    /// Whether this pane takes items (a paste or a drop, which brings files
    /// too), as the core decides Paste for every frontend: nothing is opened
    /// to decide. A gate that cannot be read (an archive's write state among
    /// what it reads) or an archive's identity that cannot be read throws,
    /// never "takes none".
    func transferDestination() throws -> (directory: String, identity: ArchiveReadIdentity?)? {
        guard try allowed("IDM_EDIT_PASTE", flags: ZPFM_CMD_CLIPBOARD_FILES) else { return nil }
        if let directory = try filesystemDirectory { return (directory, nil) }
        guard ArchiveReadIdentity.copyAvailable, let folder else { return nil }
        return (path, try folder.archiveReadIdentity())
    }
    /// The item Copy to Same acts on: the focused one, as the panel lists it
    /// (a Flat View item's path below the panel's folder), as upstream's OnCopy.
    /// A provider or focus read that fails throws; out of memory there, both
    /// small, ends 7zpfm at the fatal exit (outOfMemoryExit).
    func copySameSource() throws -> String? {
        guard Engine.capabilities & ZPFM_CAP_TRANSFER != 0, let folder else { return nil }
        let provider = try exitingOnOutOfMemory { try folder.property(ZPFM_FOLDER_PROP_PROVIDER) }
        guard provider == .signed(ZPFM_PROVIDER_FS) else { return nil }
        let focus = try exitingOnOutOfMemory { try folder.focus() }
        guard focus >= 0, let row = rows.first(where: { $0.id == focus }) else { return nil }
        return row.name
    }
    /// The item Move to Same acts on: Copy to Same's, where Move To is
    /// allowed; a gate that cannot be read throws.
    func moveSameSource() throws -> String? {
        try allowed("IDM_MOVE_TO") ? copySameSource() : nil
    }
    /// The file Split or Combine acts on, and its name as the panel shows it.
    /// The gate, the selection or its item that cannot be read throws.
    func filePartsSource(split: Bool) throws -> (path: String, name: String)? {
        guard try allowed(split ? "IDM_SPLIT" : "IDM_COMBINE"), let folder else { return nil }
        let selected = try folder.selection(ZPFM_SEL_OPERATED)
        guard selected.count == 1, let row = try operatedRows(selected).first else { return nil }
        return ((path as NSString).appendingPathComponent(row.name), row.name)
    }
    /// Whether Rename, Create Folder or Create File can run here: on disk, or
    /// in an archive on its retained view; Rename on the focused item. A
    /// provider that cannot be read offers it, which says why.
    func canMutate(_ operation: NameMutation) -> Bool {
        guard folder != nil, allows(operation.symbol),
            offers({ try filesystemDirectory }) || archiveMutation != nil
        else { return false }
        return operation != .rename || offers { try focusedItem() }
    }
    /// The item Rename and Comment act on: the focused one (upstream's
    /// GetFocusedItem), or with none focused the one operated item (the
    /// core's gate rule; 7zFM always focuses an item after a listing); nil
    /// for neither. A read that fails throws, no item; out of memory in the
    /// focus read, which is small, ends 7zpfm at the fatal exit
    /// (outOfMemoryExit).
    func focusedItem() throws -> PaneRow? {
        guard let folder else { return nil }
        let focus = try exitingOnOutOfMemory { try folder.focus() }
        if focus >= 0 { return rows.first(where: { $0.id == focus }) }
        guard try folder.selectionCount(ZPFM_SEL_OPERATED) == 1 else { return nil }
        let operated = try folder.selection(ZPFM_SEL_OPERATED)
        return rows.first(where: { operated.contains($0.id) })
    }
    /// Whether Comment can run here: on disk (the folder's descript.ion), or
    /// in an archive on its retained view, on the focused item. A focused
    /// item or a provider that cannot be read offers it, which says why.
    var canComment: Bool {
        allows("IDM_COMMENT") && (offers { try filesystemDirectory } || archiveMutation != nil)
            && offers { try focusedItem() }
    }
    var canDelete: Bool { allows("IDM_DELETE") }
}

extension PaneController {
    /// The items Diff pairs in this pane (zpf_diff_pair): its operated items
    /// in upstream's order, folders too; nil where the source is no longer
    /// current. The provider, the archive's identity, the selection or an
    /// item that cannot be read throws, as diffInput's reads do.
    func diffRows() throws -> [PaneRow]? {
        guard try operationSourceCurrent else { return nil }
        return try operatedRows(selection(ZPFM_SEL_OPERATED))
    }
    /// An input by name in this pane's folder: on the filesystem as it is,
    /// whether or not it is there, as upstream passes it; in an archive a copy
    /// to stage, which fails with its reason when the name is not there. A
    /// folder of an archive is marked: it cannot be staged; its type is
    /// known's (the operated items diffRows gave), or else asked of the
    /// folder's items (isFolder(named:)). nil in Volumes, or where the
    /// source is no longer current. The provider, the archive's identity or
    /// an item that cannot be read throws, never "no input": out of memory
    /// in the provider read, which is small, ends 7zpfm at the fatal exit
    /// (outOfMemoryExit); in the identity, which an archive's names size, it
    /// is thrown.
    func diffInput(_ name: String, known: [PaneRow] = []) throws -> DiffRequest.Input? {
        guard let folder else { return nil }
        let provider = try exitingOnOutOfMemory { try folder.property(ZPFM_FOLDER_PROP_PROVIDER) }
        if provider == .signed(ZPFM_PROVIDER_FS) { return .init(directory: path, name: name) }
        guard ArchiveReadIdentity.extractAvailable,
            [Property.signed(ZPFM_PROVIDER_ARCHIVE_ROOT), .signed(ZPFM_PROVIDER_ARCHIVE_INSIDE)].contains(
                provider)
        else { return nil }
        guard let identity = try folder.unchangedArchiveIdentity(), try identity.isCurrent else { return nil }
        let directory = try known.first(where: { $0.name == name })?.isFolder ?? isFolder(named: name)
        return .init(directory: path, name: name, identity: identity, folder: directory)
    }
}

extension PaneController {
    /// Open on an item: a folder entered, a file opened as an archive with
    /// the request's mode, inside an archive as a nested level.
    func navigateOpen(_ request: NativeOpenRequest, target: PaneRow) throws {
        // A request acts in the folder the pane showed when it was made; an
        // archive changed since is opened again as it now is (zpf_route_open).
        guard path == request.source else { throw EngineError(code: ZPFM_ERR_CHANGED) }
        // Volumes are entered by their path.
        let name = path == "zpfm:volumes" ? request.destination(target) : target.name
        // A folder is entered whatever the mode: Open Inside * and # enter it
        // as Open Inside does (OpenFocusedItemAsInternal).
        try move(
            .child(
                name, folder: target.isFolder, format: target.isFolder ? "" : request.mode.format,
                flat: flatSettings),
            shown: request.destination(target))
    }
    /// The items an Open command acts on: Open Inside's focused row, or the
    /// operated items in upstream's order, those hidden in collapsed folders
    /// (Tree view) too (operatedRows); nil for none. More than Open takes
    /// (NativeOpenRequest.run) are refused before any is read. A read that
    /// fails throws; out of memory in the focus read, which is small, ends
    /// 7zpfm at the fatal exit (outOfMemoryExit).
    func openTargets(_ mode: NativeOpenMode) throws -> [PaneRow]? {
        guard let folder else { return nil }
        if mode.isInside {
            let focus = try exitingOnOutOfMemory { try folder.focus() }
            return rows.first(where: { $0.id == focus }).map { [$0] }
        }
        let count = try folder.selectionCount(ZPFM_SEL_OPERATED)
        guard count > 0 else { return nil }
        guard zpf_open_selection_allowed(count) == 1 else { throw NativeTooManyItems() }
        return try operatedRows(folder.selection(ZPFM_SEL_OPERATED))
    }
    /// Whether an Open command has items, as a menu asks it, nothing read
    /// past the count: the focused row (Open Inside), or any operated item.
    /// A read that fails offers the command, which says why.
    private func hasOpenTargets(_ mode: NativeOpenMode) -> Bool {
        guard let folder else { return false }
        if mode.isInside {
            return offers { () throws -> PaneRow? in
                let focus = try folder.focus()
                return rows.first(where: { $0.id == focus })
            }
        }
        return offers { try folder.selectionCount(ZPFM_SEL_OPERATED) > 0 ? true : nil }
    }
    /// The Open commands' gate, the core's for every frontend (Open with
    /// several items hands the files out and enters the first folder, as
    /// upstream's zpf_open_plan; only Open Outside refuses an archive's folder).
    /// A source that cannot be read offers the command, which says why.
    func canOpen(_ mode: NativeOpenMode) -> Bool {
        let symbol = mode.symbol
        // "..", where Open goes up (parentGoesUp), as the gate offers it.
        if parentGoesUp(mode) { return allows(symbol) }
        // Nothing operated: the gate offers Open Outside on "..", selected.
        if case .outside = mode,
            offers({ try folder?.selectionCount(ZPFM_SEL_OPERATED) == 0 ? true : nil })
        {
            return allows(symbol)
        }
        guard offers({ try operationSourceCurrent ? true : nil }), allows(symbol), hasOpenTargets(mode) else {
            return false
        }
        return offers { try filesystemDirectory } || ArchiveReadIdentity.extractAvailable
    }
    /// canOpen's source read again, its failure thrown, to be said.
    func openRequest(_ mode: NativeOpenMode) throws -> NativeOpenRequest {
        guard canOpen(mode), try operationSourceCurrent,
            try filesystemDirectory != nil || ArchiveReadIdentity.extractAvailable,
            let targets = try openTargets(mode), let folder,
            case .signed(let provider) = try folder.property(ZPFM_FOLDER_PROP_PROVIDER)
        else {
            // A refusal of the core's gate is said as upstream's keys say it.
            let refused = gate(mode.symbol)
            if refused.reason != 0 { throw NativeOpenRefused(description: refusalText(mode.symbol, refused)) }
            throw SettingsFailure(message: L("Choose items that support this Open command."))
        }
        let archive = [ZPFM_PROVIDER_ARCHIVE_ROOT, ZPFM_PROVIDER_ARCHIVE_INSIDE].contains(provider)
        return NativeOpenRequest(
            source: path, targets: targets, mode: mode, provider: provider,
            identity: archive ? try folder.archiveReadIdentity() : nil)
    }
}
