import AppKit
import CZpfm
import Zpfm

struct DiffRequest: Sendable {
    struct Input: Sendable {
        let directory: String, name: String
        let identity: ArchiveReadIdentity?
        /// A folder of an archive, which cannot be handed over.
        let folder: Bool
        init(directory: String, name: String, identity: ArchiveReadIdentity? = nil, folder: Bool = false) {
            self.directory = directory
            self.name = name
            self.identity = identity
            self.folder = folder
        }
        func path() throws -> String {
            guard identity == nil else {
                throw SettingsFailure(message: L("Archive Diff inputs must be staged before launch."))
            }
            // A name relative to the folder, as Flat View gives it.
            // Items that exist: a '\' is a name byte, as the system takes it.
            guard directory.hasPrefix("/"), isEngineText(directory),
                try NameRules.valid(name, ZPF_NAME_PATH)
            else {
                throw SettingsFailure(message: L("Diff requires safe filesystem file names."))
            }
            // As upstream does, the item is passed as it is, for the tool to
            // read: a folder, a link, or a path that has gone.
            let path = (directory as NSString).appendingPathComponent(name)
            _ = try NativeOpenSafety.check(name: name, path: path, purpose: ZPF_OPEN_PURPOSE_TEXT)
            return path
        }
    }
    let inputs: [Input]
    var hasArchives: Bool { inputs.contains { $0.identity != nil } }
    /// A seam, nil until a test sets it: the result the Diff command's read
    /// fails with before the core is asked.
    nonisolated(unsafe) static var readFailure: Int64?
    /// The configured Diff command's words (zpf_command_read): none when Diff
    /// is not configured. A settings store that cannot be read gives none, as
    /// upstream's registry read does; any other failure says why, but out of
    /// memory, a setting's read outside any operation, which ends 7zpfm at
    /// the fatal exit (outOfMemoryExit).
    static func words() throws -> [String] {
        var read: (words: [String], result: Int64) = ([], readFailure ?? ZPFM_OK)
        if readFailure == nil { read = try exitingOnOutOfMemory { try TextLaunchRequest.words(2) } }
        if read.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        guard read.result == ZPFM_OK else { throw ProgramNotStarted(resultText(read.result)) }
        return read.words
    }
    /// What configured answered last: a read that fails leaves it.
    nonisolated(unsafe) private static var lastConfigured = false
    /// Whether a Diff program is configured, as the menus show Diff. A read
    /// that fails says neither: the answer stays the last read's, and Diff
    /// says why when it runs (diffFiles).
    static var configured: Bool {
        guard Engine.capabilities & ZPFM_CAP_LAUNCH != 0 else { return false }
        if let words = try? words() { lastConfigured = !words.isEmpty }
        return lastConfigured
    }
    static func configuration() throws -> (program: String, arguments: [String]) {
        try TextLaunchRequest.resolve(words(), paths: [])
    }
    func command(configuration: (program: String, arguments: [String])? = nil) throws -> (
        program: String, arguments: [String]
    ) {
        guard inputs.count == 2, Engine.capabilities & ZPFM_CAP_LAUNCH != 0 else {
            throw SettingsFailure(message: L("Diff requires two filesystem files."))
        }
        let invocation = try configuration ?? Self.configuration()
        return (invocation.program, invocation.arguments + (try inputs.map { try $0.path() }))
    }
    /// As upstream's, the tool's exit status is not read: a diff tool exits
    /// non-zero when the files differ.
    @MainActor func launch(
        configuration: (program: String, arguments: [String])? = nil,
        completion: @escaping @MainActor @Sendable (NativeProgramEnd) -> Void
    ) throws {
        let invocation = try command(configuration: configuration)
        try NativeLaunch.run(
            program: invocation.program, arguments: invocation.arguments,
            directory: inputs[0].directory, documentCount: 2, completion: completion)
    }
}

extension BrowserController {
    /// The pair as upstream's CApp::DiffFiles makes it (zpf_diff_pair): two
    /// selected items; or one and, with two panels, the other pane's one, or
    /// else the same relative name there, its last component when only this
    /// pane is in Flat View. nil when there is no pair (zpf_diff_pair's
    /// NOT_FOUND); a selection, a name or the pair that cannot be read or
    /// copied throws (out of memory too: an archive sizes the names), and
    /// nothing is paired: the other panel's failure is no empty selection.
    /// So does a provider or an archive's identity that cannot be read, and
    /// an input's type (diffInput): none of them is "no pair".
    func diffRequest() throws -> DiffRequest? {
        let pane = active
        guard let rows = try pane.diffRows() else { return nil }
        let other = twoPanels ? panes[1 - activeIndex] : nil
        let otherRows = try other?.diffRows() ?? []
        let names = rows.map(\.name), otherNames = otherRows.map(\.name)
        var panel: Int64 = 0
        // The second name at any length: the size it needs, then the name.
        let paired = try withEngineTexts(names + otherNames) { pointers in
            pointers.withUnsafeBufferPointer { all in
                sizedText {
                    zpf_diff_pair(
                        Int64(names.count), all.baseAddress, pane.pathNames ? 1 : 0,
                        other == nil ? -1 : Int64(otherNames.count),
                        all.baseAddress.map { $0 + names.count }, other?.pathNames == true ? 1 : 0, &panel,
                        $0,
                        $1)
                }
            }
        }
        if paired.result == ZPFM_ERR_NOT_FOUND { return nil }
        guard paired.result == ZPFM_OK else { throw EngineError(code: paired.result) }
        guard !paired.text.isEmpty, let first = try pane.diffInput(names[0], known: rows) else { return nil }
        let name = paired.text
        // The items' types from the rows read once; only a name neither panel
        // operates on is looked up.
        let second =
            try panel == 0 ? pane.diffInput(name, known: rows) : other?.diffInput(name, known: otherRows)
        guard let input = second else { return nil }
        return DiffRequest(inputs: [first, input])
    }
    @objc func diffFiles() {
        let pane = active
        // The setting could not be read: why, whatever the menus last showed;
        // else, with no words, it is not configured.
        let configured: Bool
        do { configured = try !DiffRequest.words().isEmpty } catch {
            pane.showError(
                error is ProgramNotStarted
                    ? errorText(error) : L("Cannot start Diff: %1", errorText(error)))
            return
        }
        guard configured, Engine.capabilities & ZPFM_CAP_LAUNCH != 0 else {
            pane.showError(L("Diff requires a configured external program and a filesystem or archive panel"))
            return
        }
        let request: DiffRequest
        do {
            guard let paired = try diffRequest() else {
                pane.showError(externalText(ZPF_EXTERNAL_TEXT_NO_PAIR))
                return
            }
            request = paired
        } catch {
            pane.showError(L("Cannot start Diff: %1", errorText(error)))
            return
        }
        // Only a file of an archive is handed over: a folder would give all
        // its files. Nothing is extracted for it.
        if let folder = request.inputs.first(where: \.folder) {
            pane.showError(externalText(ZPF_EXTERNAL_TEXT_NOT_FILE) + " : " + folder.name)
            return
        }
        do {
            if request.hasArchives {
                try ArchiveDiffController(request: request).run()
                return
            }
            try request.launch { [weak pane] end in
                if let failure = end.failure { pane?.showError(failure) }
            }
        } catch let error as ProgramNotStarted {
            pane.showError(error.description)
        } catch { pane.showError(L("Cannot start Diff: %1", errorText(error))) }
    }
}

// Refresh even hidden items before presentation, including after an Options commit.
extension BrowserController: NSMenuDelegate {
    func menuNeedsUpdate(_ menu: NSMenu) {
        // 7zFM's File menu starts with the 7-Zip entries (CreateFileMenu),
        // built again each time it opens.
        if menu === contextFileMenu {
            for _ in 0..<min(fileSevenZipCount, menu.numberOfItems) { menu.removeItem(at: 0) }
            fileSevenZipCount = insertSevenZip(into: menu, at: 0, extended: Self.shiftHeld())
        }
        refreshTimeMenu(menu)
        guard !ProgressController.hasActiveWork else { return }
        updatePropertiesAvailability()
        // As upstream, Diff is offered whenever it is configured; without a pair
        // it says what it needs.
        if let item = menu.items.first(where: { $0.action == #selector(diffFiles) }) {
            item.isHidden = !DiffRequest.configured
            item.isEnabled = !item.isHidden
        }
    }
}
