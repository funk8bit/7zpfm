import AppKit
import UniformTypeIdentifiers
import CoreServices
import CZpfm
import Zpfm

struct NativeDesktopRequest {
    let command: String
    let paths: [String]
    /// Items of several folders, or Add's one named twice
    /// (ZPF_CLI_SELECTION_ITEMS): paths, as the core cleans them, go to the
    /// action (Add's as a drop's, the archive in folder, the first's;
    /// Extract's into folder; Test's named below folder, the one above them
    /// all).
    let several: Bool
    let folder: String
    /// The file manager's selection, as the core takes it for every frontend
    /// (zpf_cli_desktop_selection): a known action; Extract and Test leave out
    /// what has gone, as upstream's do; local items, none twice but Add's (of
    /// several folders, as upstream's shell extension hands them on); for
    /// Open, Extract and Test none a special file (Add lists one and leaves it
    /// out); Open one item that is not a folder.
    init(command: String, urls: [URL]) throws {
        var given: [String] = []
        for url in urls {
            guard url.isFileURL, url.host == nil || url.host == "" || url.host == "localhost",
                url.query == nil, url.fragment == nil, isEngineText(url.path), url.path.hasPrefix("/")
            else {
                throw SettingsFailure(message: L("Only local file URLs are supported."))
            }
            // Each name as its folder stores it: the system delivers a composed
            // letter decomposed, and a pane's rows are matched by their bytes.
            given.append(storedPath(url.path))
        }
        var keep = [Int64](repeating: 0, count: given.count)
        var index: Int64 = -1
        // The folder, in room its contract bounds (PATH_MAX + 1, zpfm_cli.h),
        // as GTK and Qt give it: a longer one is ZPFM_ERR_NAME_TOO_LONG.
        let (result, folder) = try withEngineTexts([command] + given) { texts in
            let list = Array(texts.dropFirst())
            return try withEngineMessage(capacity: Int64(PATH_MAX) + 1) { folder, capacity in
                zpf_cli_desktop_selection(texts[0], list, Int64(list.count), &keep, &index, folder, capacity)
            }
        }
        guard result >= 0 else { throw SettingsFailure(message: resultText(result)) }
        let several = result == ZPF_CLI_SELECTION_ITEMS
        guard result == ZPF_CLI_SELECTION_OK || several else {
            let named = given.indices.contains(Int(index)) ? given[Int(index)] : nil
            throw SettingsFailure(
                message: try withEngineTexts([named]) { named in
                    coreText { zpf_cli_selection_text(result, named[0], $0, $1, $2, $3) }
                })
        }
        // Each item where the core found it: its name starts at keep[i] - 1
        // and runs to the next '/'.
        let base = folder
        var paths: [String] = []
        for (i, at) in keep.enumerated() where at > 0 {
            // Several folders: the path as the core cleans it.
            if several {
                let item = try withEngineTexts([given[i]]) { path in
                    sizedText { zpf_cli_desktop_item(path[0], $0, $1) }
                }
                guard item.result == ZPFM_OK else { throw SettingsFailure(message: resultText(item.result)) }
                paths.append(item.text)
                continue
            }
            let name = Array(given[i].utf8)[Int(at - 1)...].prefix { $0 != UInt8(ascii: "/") }
            paths.append((base == "/" ? "" : base) + "/" + String(decoding: name, as: UTF8.self))
        }
        self.command = command
        self.paths = paths
        self.several = several
        self.folder = base
    }
}

/// Services return promptly to Finder. A main-run-loop drain starts interactive
/// operations only when no modal dialog/worker owns the browser. Requests retain
/// file identities, so a queued selection cannot silently change before dispatch.
@MainActor final class NativeDesktopRouter: NSObject {
    struct Pending {
        let request: NativeDesktopRequest
        let stamps: [ClipboardFileStamp]
    }
    private var queue: [Pending] = []
    private var timer: Timer?
    private var dispatching = false
    var ready: () -> Bool = { false }
    var execute: (NativeDesktopRequest) throws -> Void = { _ in }
    var report: (String) -> Void = { _ in }
    var pendingCount: Int { queue.count }
    func enqueue(_ request: NativeDesktopRequest) throws {
        try enqueue([request])
    }
    func enqueue(_ requests: [NativeDesktopRequest]) throws {
        guard !requests.isEmpty, queue.count + requests.count <= 64 else {
            throw SettingsFailure(message: L("Too many pending desktop requests."))
        }
        let pending = try requests.map { request in
            Pending(request: request, stamps: try request.paths.map { try ClipboardFileStamp($0) })
        }
        queue.append(contentsOf: pending)
        if timer == nil {
            let timer = Timer(timeInterval: 0.1, repeats: true) { [weak self] _ in
                MainActor.assumeIsolated { self?.drain() }
            }
            self.timer = timer
            RunLoop.main.add(timer, forMode: .common)
        }
    }
    func drain() {
        guard !dispatching, !queue.isEmpty, ready(), NSApp.modalWindow == nil,
            !ProgressController.hasActiveWork
        else { return }
        dispatching = true
        let pending = queue.removeFirst()
        defer {
            dispatching = false
            if queue.isEmpty {
                timer?.invalidate()
                timer = nil
            }
        }
        do {
            guard try pending.request.paths.map({ try ClipboardFileStamp($0) }) == pending.stamps else {
                throw SettingsFailure(message: L("Desktop selection changed before the action could start."))
            }
            try execute(pending.request)
        } catch { report(errorText(error)) }
    }
    func stop() {
        timer?.invalidate()
        timer = nil
        queue.removeAll()
    }
    @objc func archiveAction(
        _ pasteboard: NSPasteboard, userData: String, error: AutoreleasingUnsafeMutablePointer<NSString?>
    ) {
        do {
            // Finder uses the legacy filename list as well as modern file URLs.
            let urls: [URL]
            if let names = pasteboard.propertyList(
                forType: NSPasteboard.PasteboardType("NSFilenamesPboardType")) as? [String]
            {
                guard names.allSatisfy({ $0.hasPrefix("/") && isEngineText($0) }) else {
                    throw SettingsFailure(message: L("Only absolute local file paths are supported."))
                }
                urls = names.map { fileURL($0) }
            } else {
                guard let items = pasteboard.pasteboardItems, !items.isEmpty else {
                    throw SettingsFailure(message: L("No files were supplied by the service."))
                }
                urls = try items.map {
                    guard let text = $0.string(forType: .fileURL), let url = URL(string: text) else {
                        throw SettingsFailure(message: L("The service selection contains a non-file item."))
                    }
                    return url
                }
            }
            try enqueue(NativeDesktopRequest(command: userData, urls: urls))
        } catch let failure { error.pointee = errorText(failure) as NSString }
    }
}

extension BrowserController {
    func performDesktop(_ request: NativeDesktopRequest) throws {
        let pane = active
        // Items of several folders, or Add's one named twice: their paths to
        // the action, as upstream's shell extension hands them to
        // CompressFiles (a drop's, the archive in the first's folder),
        // ExtractArchives (into the first's folder) and TestArchives (named
        // below the folder above them all).
        if request.several {
            switch request.command {
            case "test":
                let below = request.folder == "/" ? 1 : request.folder.utf8.count + 1
                try VerifyController(
                    request: VerifyRequest(
                        source: request.folder,
                        names: request.paths.map {
                            String(decoding: Array($0.utf8).dropFirst(below), as: UTF8.self)
                        })
                ).run()
            case "extract", "here", "extract_to":
                let symbol =
                    request.command == "extract"
                    ? "kExtract" : request.command == "here" ? "kExtractHere" : "kExtractTo"
                try extract(symbol, in: pane, archives: request.paths)
            default:
                let symbol =
                    request.command == "add"
                    ? "kCompress" : request.command == "quick_7z" ? "kCompressTo7z" : "kCompressToZip"
                try addPlan(symbol, in: pane, capture: nil, dropped: (request.paths, request.folder, nil))
            }
            view.window?.makeKeyAndOrderFront(nil)
            NSApp.activate(ignoringOtherApps: true)
            return
        }
        let parent = (request.paths[0] as NSString).deletingLastPathComponent
        // Native event paths are physical paths, never saved virtual routes.
        try pane.navigateChecked(parent, flat: false)
        guard let folder = pane.folder else { throw VerifyError.invalidSelection }
        try folder.select(ZPFM_SEL_OP_SELECT_ALL, 0)
        for path in request.paths {
            let name = (path as NSString).lastPathComponent
            guard let row = pane.rows.first(where: { Data($0.name.utf8) == Data(name.utf8) }) else {
                throw SettingsFailure(message: L("Desktop selection is no longer available: %1", path))
            }
            try folder.select(ZPFM_SEL_OP_CTRL_CLICK, row.id)
        }
        try pane.syncSelection()
        let source = try NativeContextSource(pane)
        try source.validate()
        switch request.command {
        case "open":
            let path = request.paths[0]
            do {
                try pane.navigateChecked(path, reach: ZPF_NAVIGATION_START, flat: false)
            } catch {
                // As upstream's file manager does for the archive it starts with,
                // say why; the pane stays at the folder holding it.
                if let message = NativeStart.failure(path, error, prompts: pane.navigationPrompts) {
                    launchFailure(message)
                }
            }
        case "add":
            guard let input = pane.compressionInput() else { throw VerifyError.invalidSelection }
            _ = try input.get()
            addItems()
        case "quick_7z", "quick_zip":
            try contextCompress(source: source, format: String(request.command.dropFirst(6)), email: false)
        case "extract":
            guard pane.canExtract else { throw VerifyError.invalidSelection }
            // The desktop's Extract is upstream's shell-extension command, as the
            // 7-Zip submenu's.
            extract("kExtract")
        case "here", "extract_to":
            guard pane.canExtract else { throw VerifyError.invalidSelection }
            try contextExtract(source: source, separate: request.command == "extract_to")
        case "test":
            guard try pane.allowed("kMenuCmdID_Toolbar_Test") else { throw VerifyError.invalidSelection }
            testArchives()
        default: throw VerifyError.invalidSelection
        }
        view.window?.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
    }
}

/// Launch Services' answer to a default application request.
@MainActor final class NativeAnswer {
    var error: Error?
    var done = false
}

struct NativeArchiveType {
    let identifier: String
}

/// OS side effects are behind injectable boundaries. Inventory and query never
/// register the app or change a default; only an explicit Options button does.
@MainActor final class NativeDesktopRegistration {
    static let identifier = "org.7zpfm"
    /// Upstream's System page rows (zpf_desktop_archive_*): each extension
    /// with the type 7zpfm declares for it.
    static let archives: [(ext: String, uti: String)] = {
        var list: [(String, String)] = []
        while let ext = zpf_desktop_archive_extension(Int64(list.count)),
            let uti = zpf_desktop_archive_uti(Int64(list.count))
        {
            list.append((String(cString: ext), String(cString: uti)))
        }
        return list
    }()
    /// The type macOS gives files of an extension, and whether it is an
    /// archive or a disk image; nil for none it declares. Tests give their own.
    var resolve: (String) -> (identifier: String, archive: Bool)? = { ext in
        if #available(macOS 11.0, *) {
            guard let type = UTType(filenameExtension: ext), type.isDeclared else { return nil }
            return (type.identifier, type.conforms(to: .archive) || type.conforms(to: .diskImage))
        }
        guard
            let type = UTTypeCreatePreferredIdentifierForTag(
                kUTTagClassFilenameExtension, ext as CFString, nil)?
                .takeRetainedValue() as String?, !type.hasPrefix("dyn.")
        else { return nil }
        return (
            type,
            UTTypeConformsTo(type as CFString, "public.archive" as CFString)
                || UTTypeConformsTo(type as CFString, "public.disk-image" as CFString)
        )
    }
    let application: URL?
    var register: (URL) throws -> Void = { url in
        let code = LSRegisterURL(url as CFURL, true)
        guard code == noErr else {
            throw SettingsFailure(message: L("Application registration failed (%1).", String(code)))
        }
    }
    var query: (NativeArchiveType) -> URL? = { type in
        if #available(macOS 12.0, *), let contentType = UTType(type.identifier) {
            return NSWorkspace.shared.urlForApplication(toOpen: contentType)
        }
        guard
            let identifier = LSCopyDefaultRoleHandlerForContentType(type.identifier as CFString, .all)?
                .takeRetainedValue()
        else { return nil }
        return NSWorkspace.shared.urlForApplication(withBundleIdentifier: identifier as String)
    }
    var setDefault: (URL, NativeArchiveType, @escaping @MainActor (Error?) -> Void) -> Void = {
        url, type, done in
        if #available(macOS 12.0, *), let contentType = UTType(type.identifier) {
            NSWorkspace.shared.setDefaultApplication(at: url, toOpen: contentType) { error in
                DispatchQueue.main.async { done(error) }
            }
        } else {
            guard let identifier = Bundle(url: url)?.bundleIdentifier else {
                done(NSError(domain: NSOSStatusErrorDomain, code: Int(paramErr)))
                return
            }
            let code = LSSetDefaultRoleHandlerForContentType(
                type.identifier as CFString, .all, identifier as CFString)
            done(code == noErr ? nil : NSError(domain: NSOSStatusErrorDomain, code: Int(code)))
        }
    }
    var updateServices: () -> Void = { NSUpdateDynamicServices() }
    /// How long Apply waits for Launch Services' answer to each change.
    var answerTime: TimeInterval = 10
    var registered: (URL) -> Bool = { url in
        let urls =
            LSCopyApplicationURLsForBundleIdentifier(identifier as CFString, nil)?.takeRetainedValue()
            as? [URL] ?? []
        return urls.contains { $0.standardizedFileURL == url.standardizedFileURL }
    }
    init(application: URL? = NativeDesktopRegistration.currentApplication) { self.application = application }
    static var currentApplication: URL? {
        let bundle = Bundle.main
        return bundle.bundleIdentifier == identifier && bundle.bundleURL.pathExtension == "app"
            ? bundle.bundleURL : nil
    }
    /// The System page's rows as macOS types their files: a row 7zpfm can
    /// open has its type (the one 7zpfm declares, or any archive or disk
    /// image type); another kind of file's, or none, says why. holder is the
    /// application that opens it now.
    func rows() -> [(ext: String, type: NativeArchiveType?, refusal: String?, holder: URL?)] {
        let imported = imports()
        return Self.archives.map { ext, uti in
            // A type this application imports counts before Launch Services
            // has read the bundle (one replaced in place): Apply registers it.
            guard let found = resolve(ext) ?? imported[ext].map({ ($0, true) }) else {
                return (ext, nil, L("macOS declares no type for .%1 files.", ext), nil)
            }
            guard found.identifier == uti || found.archive else {
                return (ext, nil, frontendText(ZPF_FRONTEND_TEXT_FILE_TYPE, ext, found.identifier), nil)
            }
            let type = NativeArchiveType(identifier: found.identifier)
            return (ext, type, nil, query(type))
        }
    }
    /// The types the application's bundle imports (UTImportedTypeDeclarations),
    /// by extension in lower case.
    func imports() -> [String: String] {
        guard let application,
            let info = NSDictionary(
                contentsOf: application.appendingPathComponent("Contents/Info.plist")),
            let declarations = info["UTImportedTypeDeclarations"] as? [[String: Any]]
        else { return [:] }
        var found: [String: String] = [:]
        for declaration in declarations {
            guard let identifier = declaration["UTTypeIdentifier"] as? String,
                let tags = declaration["UTTypeTagSpecification"] as? [String: Any]
            else { continue }
            let extensions = tags["public.filename-extension"]
            for ext in extensions as? [String] ?? (extensions as? String).map({ [$0] }) ?? [] {
                found[ext.lowercased()] = found[ext.lowercased()] ?? identifier
            }
        }
        return found
    }
    func isOurs(_ url: URL) -> Bool {
        Bundle(url: url)?.bundleIdentifier == Self.identifier
    }
    /// An application as the System page names it.
    func name(_ url: URL?) -> String {
        guard let url else { return "" }
        let shown = FileManager.default.displayName(atPath: url.path)
        return shown.hasSuffix(".app") ? String(shown.dropLast(4)) : shown
    }
    /// Makes application type's default (7zpfm registered first), waiting
    /// for Launch Services' answer: its failure's words, nil when it went
    /// through.
    func setDefaultAndWait(_ application: URL, _ type: NativeArchiveType, register registering: Bool)
        -> String?
    {
        if registering {
            do { try register(application) } catch { return errorText(error) }
        }
        let answer = NativeAnswer()
        setDefault(application, type) { error in
            answer.error = error
            answer.done = true
        }
        // An answer after the limit may still take effect, as the words say.
        let limit = Date(timeIntervalSinceNow: answerTime)
        while !answer.done && Date() < limit {
            RunLoop.current.run(mode: .default, before: Date(timeIntervalSinceNow: 0.05))
        }
        guard answer.done else { return L("macOS did not answer in time; the default may not have changed.") }
        return answer.error.map { errorText($0) }
    }
    func registerServices() throws {
        guard let application else {
            throw SettingsFailure(message: L("Run the 7zpfm application bundle to register Finder Services."))
        }
        try register(application)
        updateServices()
        guard registered(application) else {
            throw SettingsFailure(message: L("macOS has not registered this application location."))
        }
    }
    var serviceStatus: String {
        guard let application else {
            return L("Run the 7zpfm application bundle to register Finder Services.")
        }
        return registered(application)
            ? L(
                "Application registered. Finder Services visibility is managed in System Settings > Keyboard > Keyboard Shortcuts > Services."
            ) : L("This application location is not registered with macOS.")
    }
}
