import AppKit
import CZpfm
import UniformTypeIdentifiers
import Zpfm

/// The shared core open-safety policy (zpfm_open_safety.h) with macOS type
/// classification. Disguised names are refused; executables and scripts need
/// confirmation before the system opens them. The core words both.
enum NativeOpenSafety {
    /// Executable, script, application and Terminal types. The content type
    /// of what the path leads to is used when it exists, otherwise the name's
    /// extension.
    static func nativeExecutable(name: String, path: String?) -> Bool {
        let ext = (name as NSString).pathExtension
        if #available(macOS 11.0, *) {
            var type: UTType?
            if let path {
                type =
                    try? fileURL(path).resolvingSymlinksInPath()
                    .resourceValues(forKeys: [.contentTypeKey]).contentType
            }
            if type == nil && !ext.isEmpty { type = UTType(filenameExtension: ext) }
            guard let type else { return false }
            let launchers: [UTType] = [.executable, .script, .unixExecutable, .shellScript, .application]
            return launchers.contains { type.conforms(to: $0) }
                || type.identifier.hasPrefix("com.apple.terminal.")
        } else {
            guard !ext.isEmpty,
                let tag = UTTypeCreatePreferredIdentifierForTag(
                    kUTTagClassFilenameExtension, ext as CFString, nil)
            else { return false }
            let identifier = tag.takeRetainedValue()
            let launchers = [
                "public.executable", "public.script", "public.unix-executable",
                "public.shell-script", "com.apple.application"
            ]
            return launchers.contains { UTTypeConformsTo(identifier, $0 as CFString) }
                || (identifier as String).hasPrefix("com.apple.terminal.")
        }
    }

    /// Throws for a disguised name. Returns the question to ask when the item
    /// needs confirmation, else nil. The mode is that of what the system opens:
    /// a link's target's, so a link to a document is one.
    static func question(name: String, path: String?, purpose: Int64) throws -> String? {
        let native: Int64 =
            purpose == ZPF_OPEN_PURPOSE_DESKTOP && nativeExecutable(name: name, path: path) ? 1 : 0
        var reasons: Int64 = 0
        let decision = engineResult([name, path]) { text in
            zpf_open_safety_path(text[0], purpose, text[1], native, &reasons)
        }
        // A check that fails (out of memory: a copy of the name or path) is
        // thrown with its code, which ends an Open of several items.
        guard decision >= 0 else { throw EngineError(code: decision, description: resultText(decision)) }
        guard decision != ZPF_OPEN_ALLOW else { return nil }
        // A refusal or question that cannot be worded (out of memory) says why
        // rather than showing nothing.
        let worded = try withEngineText(name) { name in
            coreTextResult { zpf_open_safety_text(name, decision, reasons, $0, $1, $2, $3) }
        }
        guard worded.result == ZPFM_OK else {
            throw EngineError(code: worded.result, description: resultText(worded.result))
        }
        if decision == ZPF_OPEN_REFUSE { throw SettingsFailure(message: worded.text) }
        return worded.text
    }
    /// Throws for a disguised name. Returns true when the item needs confirmation.
    static func check(name: String, path: String?, purpose: Int64) throws -> Bool {
        try question(name: name, path: path, purpose: purpose) != nil
    }

    /// Replaced by isolated tests. The default asks with Cancel as the default.
    @MainActor static var confirm: (String) -> Bool = { message in
        let alert = NSAlert()
        alert.alertStyle = .warning
        alert.messageText = L("Open")
        alert.informativeText = message
        alert.addButton(withTitle: L("Cancel")).keyEquivalent = "\r"
        alert.addButton(withTitle: L("Open")).keyEquivalent = ""
        return alert.runModalDeclining() == .alertSecondButtonReturn
    }

    /// Throws when the item is refused or the user declines to open it.
    @MainActor static func authorize(name: String, path: String?, purpose: Int64) throws {
        guard let message = try question(name: name, path: path, purpose: purpose) else { return }
        guard confirm(message) else { throw NativeOpenSafety.declined }
    }

    static var declined: SettingsFailure { SettingsFailure(message: L("Opening cancelled.")) }
}

struct TextLaunchRequest {
    let directory: String
    let name: String
    let edit: Bool
    var flat = false

    /// The words of a configured command, without a shell (zpf_command_split):
    /// a leading quoted program and its arguments, or else the whole text as
    /// the program. Out of memory, outside any operation, ends 7zpfm at the
    /// fatal exit (outOfMemoryExit); any other failure says its reason.
    static func arguments(_ command: String) throws -> [String] {
        let split = try exitingOnOutOfMemory {
            try withEngineText(command) { command in
                sizedWords { zpf_command_split(command, $0, $1, &$2) }
            }
        }
        if split.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        guard split.result == ZPFM_OK else { throw SettingsFailure(message: resultText(split.result)) }
        return split.words
    }
    /// A configured command (zpf_command_read: 0 View, 1 Editor, 2 Diff),
    /// with the platform's default: TextEdit. Empty for an empty Diff.
    static func read(_ which: Int64) throws -> [String] {
        let read = try words(which)
        guard read.result == ZPFM_OK else {
            throw ProgramNotStarted(
                read.result == ZPFM_ERR_NOT_FOUND
                    ? externalText(ZPF_EXTERNAL_TEXT_NO_PROGRAM) : resultText(read.result))
        }
        return read.words
    }
    /// The same command's words with the read's own result, which says
    /// why there are none. Out of memory, a configured command read outside
    /// any operation, ends 7zpfm at the fatal exit (outOfMemoryExit).
    static func words(_ which: Int64) throws -> (words: [String], result: Int64) {
        let search = ProcessInfo.processInfo.environment["PATH"] ?? "/usr/bin:/bin"
        let read = try exitingOnOutOfMemory {
            try withEngineText(search) { search in
                sizedWords { zpf_command_read(which, nil, search, $0, $1, &$2) }
            }
        }
        if read.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
        return read
    }
    static func configuration(edit: Bool) throws -> (program: String, arguments: [String]) {
        try Self.resolve(read(edit ? 1 : 0), paths: [])
    }
    func command(configuration: (program: String, arguments: [String])? = nil) throws -> (
        program: String, arguments: [String]
    ) {
        guard directory.hasPrefix("/"), isEngineText(directory),
            // An item that exists: a '\' is a name byte, as the system takes it.
            try NameRules.valid(name, flat ? ZPF_NAME_PATH : ZPF_NAME_COMPONENT),
            Engine.capabilities & ZPFM_CAP_LAUNCH != 0,
            engineResult([name], { zpfm_launch_policy($0[0], edit ? ZPFM_OPEN_EDIT : ZPFM_OPEN_VIEW) })
                == ZPFM_LAUNCH_EXTERNAL
        else {
            throw SettingsFailure(message: L("View/Edit requires a safe filesystem file name."))
        }
        _ = try RelativeOperationPath.containing(root: directory, name: name)
        let path = (directory as NSString).appendingPathComponent(name)
        _ = try NativeOpenSafety.check(name: name, path: path, purpose: ZPF_OPEN_PURPOSE_TEXT)
        // As upstream, the file is passed as it is, for the program to read.
        let invocation = try configuration ?? Self.configuration(edit: edit)
        return (invocation.program, invocation.arguments + [path])
    }
    static func resolve(_ arguments: [String], paths: [String]) throws -> (
        program: String, arguments: [String]
    ) {
        var words = arguments
        guard !words.isEmpty else { throw ProgramNotStarted(externalText(ZPF_EXTERNAL_TEXT_NO_PROGRAM)) }
        let executable = words.removeFirst()
        if executable.hasPrefix("/"), fileURL(executable).pathExtension.lowercased() == "app" {
            try NativeLaunch.validateApplication(executable)
            return (executable, words + paths)
        }
        let search = ProcessInfo.processInfo.environment["PATH"] ?? "/usr/bin:/bin"
        let found =
            engineRead([executable, search]) { text in
                sizedText { zpf_command_program(text[0], text[1], $0, $1) }
            }
        // One found that is not an executable regular file is not found
        // (zpf_command_program). The program's or PATH's copy that cannot be
        // had, a configured command read before anything is staged, ends
        // 7zpfm at the fatal exit; any other failure says its reason.
        guard found.result == ZPFM_OK, case let program = found.text, !program.isEmpty else {
            if found.result == ZPFM_ERR_NO_MEM { outOfMemoryExit() }
            let why =
                found.result < 0 && found.result != ZPFM_ERR_NOT_FOUND
                ? resultText(found.result) : systemErrorText(ENOENT)
            throw ProgramNotStarted(why + " : " + executable)
        }
        return (program, words + paths)
    }
    @MainActor func launch(
        configuration: (program: String, arguments: [String])? = nil, desktop: Bool = false,
        completion: @escaping @MainActor @Sendable (NativeProgramEnd) -> Void
    ) throws {
        let invocation = try command(configuration: configuration)
        try NativeLaunch.run(
            program: invocation.program, arguments: invocation.arguments,
            directory: directory, desktop: desktop, completion: completion)
    }
}

/// A configured program that cannot be started, said as upstream says it,
/// "Cannot start editor.", with why, and nothing around it.
struct ProgramNotStarted: Error, CustomStringConvertible {
    let description: String
    init(_ why: String) { description = externalText(ZPF_EXTERNAL_TEXT_CANNOT_START) + "\n" + why }
}

/// How another program ended: its exit status (0 for an application bundle
/// that took the documents), what a desktop opener wrote to its error output
/// (at most 4 KiB), how long it ran (-1 when its end is not known: a bundle
/// that took the documents, or /usr/bin/open that handed them on), and why a
/// bundle could not take them.
struct NativeProgramEnd: Sendable {
    var status: Int32 = 0
    var said = ""
    var elapsed: Int64 = -1
    var failure: String?
}

// One shell-free launcher. Bundles receive open-document events, while standalone
// tools receive literal argv. A successful launcher exit is never document closure.
enum NativeLaunch {
    static func isExecutable(_ path: String) -> Bool {
        guard
            let attributes = try? FileManager.default.attributesOfItem(
                atPath: fileURL(path).resolvingSymlinksInPath().path),
            attributes[.type] as? FileAttributeType == .typeRegular
        else { return false }
        return FileManager.default.isExecutableFile(atPath: path)
    }
    static func validateApplication(_ path: String) throws {
        let url = fileURL(path)
        guard (try? url.resourceValues(forKeys: [.isApplicationKey]))?.isApplication == true,
            let bundle = Bundle(url: url),
            bundle.infoDictionary?["CFBundlePackageType"] as? String == "APPL",
            let identifier = bundle.bundleIdentifier, !identifier.isEmpty,
            let executable = bundle.executableURL, isExecutable(executable.path)
        else {
            throw SettingsFailure(
                message: L(
                    "Invalid or missing application bundle: %1. Choose an application with an executable.",
                    path))
        }
    }
    /// Whether the program hands the documents to an application and returns
    /// (/usr/bin/open without -W or --wait-apps): its end tells nothing of
    /// the application's.
    static func handsOff(_ program: String, _ arguments: [String]) -> Bool {
        guard program == "/usr/bin/open" else { return false }
        for argument in arguments {
            if argument == "--args" { break }  // the application's own
            if argument == "--wait-apps" { return false }
            if argument.hasPrefix("-"), !argument.hasPrefix("--"), argument.contains("W") { return false }
        }
        return true
    }
    /// What a desktop opener that failed says (zpf_external_opener_text).
    static func openerFailed(name: String, _ end: NativeProgramEnd) -> String {
        engineWords([name, end.said]) { text in
            coreText { zpf_external_opener_text(text[0], Int64(end.status), text[1], $0, $1, $2, $3) }
        }
    }
    /// Runs a program on documents. desktop: the system's opener, whose
    /// error output is kept to say why it failed.
    @MainActor static func run(
        program: String, arguments: [String], directory: String,
        documentCount: Int = 1, desktop: Bool = false,
        completion: @escaping @MainActor @Sendable (NativeProgramEnd) -> Void
    ) throws {
        try start(program, arguments, directory, documentCount, desktop, completion)
    }
    /// Starts the program. Replaced by isolated tests, which record what would
    /// have been handed to the system instead.
    @MainActor static var start:
        @MainActor (
            _ program: String, _ arguments: [String], _ directory: String, _ documentCount: Int,
            _ desktop: Bool,
            _ completion: @escaping @MainActor @Sendable (NativeProgramEnd) -> Void
        ) throws -> Void = system
    @MainActor static func system(
        _ program: String, _ arguments: [String], _ directory: String, _ documentCount: Int, _ desktop: Bool,
        _ completion: @escaping @MainActor @Sendable (NativeProgramEnd) -> Void
    ) throws {
        if fileURL(program).pathExtension.lowercased() == "app" {
            try validateApplication(program)
            guard documentCount > 0, arguments.count >= documentCount else {
                throw SettingsFailure(message: L("Application launch requires document paths."))
            }
            let documents = arguments.suffix(documentCount).map { fileURL($0) }
            let configuration = NSWorkspace.OpenConfiguration()
            configuration.arguments = Array(arguments.dropLast(documentCount))
            // Arguments only apply to a new instance. Deliver all documents to
            // that instance, independently of the app's command-line interface.
            configuration.createsNewApplicationInstance = true
            configuration.promptsUserIfNeeded = false
            configuration.addsToRecentItems = false
            NSWorkspace.shared.open(
                documents, withApplicationAt: fileURL(program),
                configuration: configuration
            ) { _, error in
                let failure = error.map {
                    L("Cannot open application %1: %2", program, $0.localizedDescription)
                }
                // Startup completion is not document closure: its end is not known.
                RunLoop.main.perform(inModes: [.default, .modalPanel]) {
                    MainActor.assumeIsolated { completion(NativeProgramEnd(failure: failure)) }
                }
            }
            return
        }
        let process = Process()
        process.executableURL = fileURL(program)
        process.arguments = arguments
        process.currentDirectoryURL = fileURL(directory)
        process.standardInput = FileHandle.nullDevice
        process.standardOutput = FileHandle.nullDevice
        // A desktop opener's own reason, kept to say why it failed.
        let output = SaidOutput()
        if desktop {
            let pipe = Pipe()
            pipe.fileHandleForReading.readabilityHandler = { handle in output.add(handle.availableData) }
            process.standardError = pipe
        } else {
            process.standardError = FileHandle.nullDevice
        }
        let began = Date()
        let unknownEnd = Self.handsOff(program, arguments)
        process.terminationHandler = { child in
            let pipe = child.standardError as? Pipe
            pipe?.fileHandleForReading.readabilityHandler = nil
            if let pipe { output.add(pipe.fileHandleForReading.readDataToEndOfFile()) }
            let end = NativeProgramEnd(
                status: child.terminationReason == .exit ? child.terminationStatus : -1, said: output.text,
                elapsed: unknownEnd ? -1 : Int64(Date().timeIntervalSince(began) * 1000), failure: nil)
            // Completion may open modal progress whose worker synchronously
            // calls the main queue. Enter through the run loop, not a main-
            // executor job that would prevent that queue from being reentered.
            RunLoop.main.perform(inModes: [.default, .modalPanel]) {
                MainActor.assumeIsolated { completion(end) }
            }
        }
        try process.run()
    }
}

/// At most 4 KiB of a program's error output.
private final class SaidOutput: @unchecked Sendable {
    private let lock = NSLock()
    private var data = Data()
    func add(_ more: Data) {
        lock.lock()
        defer { lock.unlock() }
        data.append(more.prefix(max(0, 4096 - data.count)))
    }
    var text: String {
        lock.lock()
        defer { lock.unlock() }
        return String(decoding: data, as: UTF8.self)
    }
}

extension BrowserController {
    @objc func viewFile() { launchText(edit: false) }
    @objc func editFile() { launchText(edit: true) }
    private func launchText(edit: Bool) {
        let pane = active
        // As upstream's EditItem, View counts the totals of the folders among
        // the operated items first, whatever is focused, and opens nothing
        // once it has (the core's open plan, ZPF_OPEN_STEP_TOTALS). A focused
        // item that cannot be read is said, never planned as none.
        let focused: PaneRow?
        do { focused = try pane.focusedItem() } catch {
            pane.showError(L("Cannot start viewer/editor: %1", errorText(error)))
            return
        }
        let steps = engineResult([focused?.name ?? ""]) {
            zpf_open_plan($0[0], edit ? ZPFM_OPEN_EDIT : ZPFM_OPEN_VIEW, focused?.isFolder == true ? 1 : 0, 1)
        }
        if steps > 0 && steps & ZPF_OPEN_STEP_TOTALS != 0 && pane.countOperatedFolders() { return }
        // A provider that cannot be read is said; nothing starts.
        let archive: Bool
        do { archive = try pane.launchesArchiveText() } catch {
            pane.showError(L("Cannot start viewer/editor: %1", errorText(error)))
            return
        }
        if archive {
            do {
                let request = try pane.archiveTextLaunchRequest(edit: edit)
                let controller = ArchiveExternalController(request: request)
                // The pane that launched the edit shows the archive as written.
                controller.didWriteback = { [weak pane] in
                    if let pane, pane.path == request.source { pane.reload() }
                }
                try controller.run()
            } catch let error as ProgramNotStarted {
                pane.showError(error.description)
            } catch { pane.showError(L("Cannot open archive file: %1", errorText(error))) }
            return
        }
        do {
            // A provider or focus that cannot be read is said; nothing starts.
            guard let request = try pane.textLaunchRequest(edit: edit) else { return }
            // As upstream: an editor's exit status is not a failure.
            try request.launch { [weak pane] end in
                if let failure = end.failure { pane?.showError(failure) }
            }
        } catch let error as ProgramNotStarted {
            pane.showError(error.description)
        } catch { pane.showError(L("Cannot start viewer/editor: %1", errorText(error))) }
    }
}
